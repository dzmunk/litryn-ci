/* Source plans for objects: uses, edges, corners and boxes, the baseline grid, document identity
 * and layers, decorations, graphics and images. */
#include "color_value.h"
#include "library.h"
#include "litryn/vector.h"
#include "publishing_internal.h"
#include "source_form.h"
#include "source_length.h"
#include <limits.h>
#include <stdio.h>
#include <string.h>

litryn_result litryn_publishing_use_input(const litryn_publishing *p, const litryn_source *source,
                                          litryn_source_id id, litryn_u64 revision,
                                          const char *node, const char *input,
                                          const char *expression, size_t expression_length,
                                          char *bytes, size_t capacity, litryn_source_edit *out,
                                          bool compact)
{
    if (!litryn_publish_mutation_source(p, source, id, revision) || !node || !input || !bytes ||
        !out || (expression_length && (!expression || memchr(expression, 0, expression_length))))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t at = litryn_publish_node_named(p, node);
    const litryn_publishing_node *nodes = p->nodes.data;
    if (at == SIZE_MAX || nodes[at].kind != LITRYN_PUBLISHING_NODE_INSTANCE ||
        nodes[at].object >= p->placements.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t placement = nodes[at].object;
    const litryn_publishing_placement *row =
        (const litryn_publishing_placement *)p->placements.data + placement;
    const litryn_publishing_input *inputs = p->inputs.data;
    size_t k = 0;
    const size_t artwork = litryn_publish_declared_artwork(p, row->artwork);
    while (k < p->inputs.length && (inputs[k].owner != artwork || strcmp(inputs[k].id, input)))
    {
        ++k;
    }
    /* Its `width:` or `height:` too (LANGUAGE §5 "Placed pictures size alike"), which no input is
     * named. */
    const unsigned side = !strcmp(input, "width") ? 1u : !strcmp(input, "height") ? 2u : 0u;
    /* A use's call is read whole once its artwork is known; a use in another file of a book is
     * edited in its own session. */
    if (!row->use || (k == p->inputs.length && !side) || !row->options.start ||
        row->options.source_entry)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    compact = litryn_form_compact(source, revision, row->options, compact);
    litryn_authored_origin written = {0};
    const litryn_publishing_use_argument *given = p->use_arguments.data;
    for (size_t a = 0; !side && a < p->use_arguments.length; ++a)
    {
        written = given[a].placement == placement && given[a].input == k ? given[a].value : written;
    }
    written = side && row->sized == side ? row->size_value : written;
    if (side && row->sized && row->sized != side && expression_length)
    {
        /* One length scales a use: the other's binding becomes this one, in one edit. */
        TRY(litryn_publish_no_comment(source, revision, row->size_value));
        litryn_authored_origin binding;
        TRY(litryn_publish_option_binding(source, revision, side == 1u ? "height" : "width",
                                          row->size_value, &binding));
        const char *const colon = compact ? ":" : ": ";
        const size_t length = strlen(input) + strlen(colon) + expression_length;
        if (length > capacity)
        {
            return LITRYN_ERROR_LIMIT;
        }
        memcpy(bytes, input, strlen(input));
        memcpy(bytes + strlen(input), colon, strlen(colon));
        memcpy(bytes + strlen(input) + strlen(colon), expression, expression_length);
        *out = (litryn_source_edit){.start = binding.start,
                                    .delete_length = binding.length,
                                    .insert = bytes,
                                    .insert_length = length};
        return litryn_publish_mutation_size(source, out, 1);
    }
    *out = (litryn_source_edit){.start = row->options.start, .insert = bytes};
    const litryn_authored_origin list = row->options;
    if (written.length)
    {
        TRY(litryn_publish_no_comment(source, revision, written));
    }
    if (!expression_length)
    {
        /* Its default again: the binding goes, and with the last one its parentheses. */
        if (!written.length)
        {
            return LITRYN_OK;
        }
        litryn_authored_origin binding;
        litryn_authored_origin gone;
        TRY(litryn_publish_option_binding(source, revision, input, written, &binding));
        const litryn_result removed =
            litryn_publish_binding_removal(source, revision, binding, &gone);
        if (removed == LITRYN_ERROR_INVALID_ARGUMENT)
        {
            bool blank = false;
            TRY(litryn_publish_blank_span(source, revision, list.start + 1,
                                          binding.start - list.start - 1, &blank));
            const size_t end = binding.start + binding.length;
            bool after = false;
            TRY(litryn_publish_blank_span(source, revision, end, list.start + list.length - 1 - end,
                                          &after));
            if (!blank || !after)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            gone = list;
        }
        else
        {
            TRY(removed);
        }
        TRY(litryn_publish_no_comment(source, revision, gone));
        *out = (litryn_source_edit){.start = gone.start, .delete_length = gone.length};
        return litryn_publish_mutation_size(source, out, 1);
    }
    if (written.length)
    {
        /* Replaced whole, unless it is already that. */
        if (expression_length > capacity)
        {
            return LITRYN_ERROR_LIMIT;
        }
        bool same = written.length == expression_length;
        for (size_t i = 0; same && i < expression_length; ++i)
        {
            char byte = 0;
            TRY(litryn_publish_source_byte(source, revision, written.start + i, &byte));
            same = byte == expression[i];
        }
        if (same)
        {
            return LITRYN_OK;
        }
        memcpy(bytes, expression, expression_length);
        *out = (litryn_source_edit){.start = written.start,
                                    .delete_length = written.length,
                                    .insert = bytes,
                                    .insert_length = expression_length};
        return litryn_publish_mutation_size(source, out, 1);
    }
    /* Not given yet: after the last option, or in a list of its own right after the name. */
    size_t where = list.start;
    bool first = !list.length;
    if (list.length)
    {
        where = list.start + list.length - 1;
        char byte = 0;
        while (where > list.start)
        {
            TRY(litryn_publish_source_byte(source, revision, where - 1, &byte));
            if (!litryn_publish_source_space(byte))
            {
                break;
            }
            --where;
        }
        TRY(litryn_publish_no_comment(
            source, revision,
            (litryn_authored_origin){.start = where, .length = list.start + list.length - where}));
        first = byte == ',' || byte == '(';
    }
    const char *const open = !list.length ? "(" : first ? "" : compact ? "," : ", ";
    const char *const colon = compact ? ":" : ": ";
    const char *const close = !list.length ? ")" : "";
    const size_t name_length = strlen(input);
    const size_t length =
        strlen(open) + name_length + strlen(colon) + expression_length + strlen(close);
    if (expression_length > capacity || length > capacity)
    {
        return LITRYN_ERROR_LIMIT;
    }
    size_t used = 0;
    const char *const parts[] = {open, input, colon};
    for (size_t i = 0; i < 3; ++i)
    {
        memcpy(bytes + used, parts[i], strlen(parts[i]));
        used += strlen(parts[i]);
    }
    memcpy(bytes + used, expression, expression_length);
    used += expression_length;
    memcpy(bytes + used, close, strlen(close));
    *out = (litryn_source_edit){.start = where, .insert = bytes, .insert_length = length};
    return litryn_publish_mutation_size(source, out, 1);
}

litryn_result litryn_publishing_use_place(const litryn_publishing *p, const litryn_source *source,
                                          litryn_source_id id, litryn_u64 revision,
                                          const char *page, const char *artwork, const char *inputs,
                                          size_t length, char *bytes, size_t capacity,
                                          litryn_source_edit *out, bool compact)
{
    if (!litryn_publish_mutation_source(p, source, id, revision) || !page || !artwork || !bytes ||
        !out || (length && (!inputs || inputs[length - 1])))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_publishing_owner *owners = p->owners.data;
    size_t art = SIZE_MAX;
    for (size_t i = 0; i < p->owners.length && art == SIZE_MAX; ++i)
    {
        art = owners[i].kind == LITRYN_PUBLISHING_OWNER_ARTWORK && !owners[i].instance &&
                      !strcmp(owners[i].id, artwork)
                  ? i
                  : SIZE_MAX;
    }
    if (art == SIZE_MAX || !litryn_publish_mutation_page(p, page))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* The call: `\name`, or `\name(input: expression, …)` with what each input is given. */
    const char *const colon = compact ? ":" : ": ";
    const char *const comma = compact ? "," : ", ";
    const size_t name = strlen(artwork);
    size_t needed = 1 + name + 2;
    for (size_t at = 0; at < length;)
    {
        const size_t key = strlen(inputs + at);
        const size_t value = at + key + 1 < length ? strlen(inputs + at + key + 1) : 0;
        if (!key || !value || at + key + 1 >= length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* An input of the artwork, given once. */
        const litryn_publishing_input *rows = p->inputs.data;
        size_t k = 0;
        while (k < p->inputs.length && (rows[k].owner != art || strcmp(rows[k].id, inputs + at)))
        {
            ++k;
        }
        for (size_t before = 0; k < p->inputs.length && before < at;)
        {
            k = strcmp(inputs + before, inputs + at) ? k : p->inputs.length;
            before += strlen(inputs + before) + 1;
            before += strlen(inputs + before) + 1;
        }
        if (k == p->inputs.length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        needed += key + strlen(colon) + value + strlen(comma);
        at += key + 1 + value + 1;
    }
    char *record = NULL;
    TRY(litryn_allocate(p->allocator, needed, 1, (void **)&record));
    size_t used = 0;
    record[used++] = '\\';
    memcpy(record + used, artwork, name);
    used += name;
    for (size_t at = 0; at < length;)
    {
        const char *key = inputs + at;
        const char *value = key + strlen(key) + 1;
        const char *const parts[] = {at ? comma : "(", key, colon, value};
        for (size_t i = 0; i < 4; ++i)
        {
            memcpy(record + used, parts[i], strlen(parts[i]));
            used += strlen(parts[i]);
        }
        at = (size_t)(value - inputs) + strlen(value) + 1;
    }
    if (length)
    {
        record[used++] = ')';
    }
    size_t start = 0;
    litryn_vector placed;
    litryn_result r = litryn_vector_init(&placed, p->allocator, 1, 1);
    r = r == LITRYN_OK ? litryn_publish_object_insertion(p, litryn_publish_page_index(p, page),
                                                         record, used, &placed, &start)
                       : r;
    litryn_deallocate(p->allocator, record, needed, 1);
    if (r == LITRYN_OK && placed.length > capacity)
    {
        r = LITRYN_ERROR_LIMIT; /* The caller's room. */
    }
    if (r == LITRYN_OK)
    {
        memcpy(bytes, placed.data, placed.length);
        *out =
            (litryn_source_edit){.start = start, .insert = bytes, .insert_length = placed.length};
    }
    litryn_vector_destroy(&placed);
    TRY(r);
    return litryn_publish_mutation_size(source, out, 1);
}

bool litryn_publishing_paint_named(const litryn_publishing *p, const char *value)
{
    if (!p || !value)
    {
        return false;
    }
    const size_t named = find(&p->values, value);
    const litryn_publishing_value *values = p->values.data;
    return !strcmp(value, "none") ||
           (named != SIZE_MAX ? values[named].kind == LITRYN_PUBLISHING_VALUE_COLOR ||
                                    values[named].kind == LITRYN_PUBLISHING_VALUE_GRADIENT
                              : litryn_color_release(value, NULL, NULL));
}

/* `text` with `length` bytes at `at` replaced by `insert`, in place, within `capacity`. */
static litryn_result splice(char *text, size_t *used, size_t capacity, size_t at, size_t length,
                            const char *insert)
{
    const size_t added = strlen(insert);
    if (at > *used || length > *used - at || *used - length + added >= capacity)
    {
        return LITRYN_ERROR_LIMIT;
    }
    memmove(text + at + added, text + at + length, *used - at - length);
    memcpy(text + at, insert, added);
    *used = *used - length + added;
    text[*used] = 0;
    return LITRYN_OK;
}

#define DEFAULT_LINE "black" /* The default line (LANGUAGE §5), written as a paint. */

/* One edge of a box's own stroke (litryn_publishing_box_edit, fields 4 to 11): edge `k`'s paint,
 * or with `width` its width. On a stroke written by edge the edge's own line changes as the
 * stroke's does (a paint replaced, or added to its record; a width merged into it; `none` the edge
 * written `none`), and an edge not written gains the change after the others. A stroke written as
 * one line becomes the record of its four edges, each that line as written, the changed one with
 * the change spliced into its copy; with no stroke written, the stroke is the record of that edge
 * alone, which merges by name with what its style gives (LANGUAGE "Records and lines"). A line's
 * name, as the stroke or the edge, is the relationship's. `outlined`: a drawn shape without a
 * fill, which draws the default line where no stroke is written (LANGUAGE §5): that line is
 * written out as black. Removing an edge is part_removal's. */
/* What an edge's plan spells its edits in, alive until the plan is finished: its value as
 * written, the changed line, a part added to a record, and the option or record written. */
typedef struct edge_room
{
    char *spelled, *line, *changed, *added, *text;
    size_t changed_size, added_size, text_size;
} edge_room;

static litryn_result edge_plan(const litryn_publishing *p, const litryn_source *source,
                               litryn_u64 revision, const litryn_publishing_graphic *g,
                               bool outlined, size_t k, bool width, const char *value, char *bytes,
                               size_t capacity, litryn_publishing_graphic_plan *out, bool compact,
                               edge_room room)
{
    static const char *const names[4] = {"top", "right", "bottom", "left"};
    const litryn_publishing_line_part *lp = parts_of(p, g).line;
    const bool none = !strcmp(value, "none");
    litryn_u64 tenths = 0;
    if (width ? !litryn_publish_points_word(value, &tenths)
              : !litryn_publishing_paint_named(p, value))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    char *const spelled = room.spelled;
    snprintf(spelled, strlen(value) + 3, width ? "%spt" : "%s", value);
    litryn_publishing_graphic_plan plan = {0};
    char *const text = room.text;
    const litryn_authored_origin stroke = g->stroke_value;
    if (stroke.length)
    {
        comment_scan scan = {0};
        TRY(litryn_source_visit(source, revision, stroke.start, stroke.length,
                                litryn_publish_scan_comment, &scan));
        if (scan.found)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if ((g->paints & LITRYN_PUBLISHING_STROKED) && !stroke.length && !outlined)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* A library style's stroke: no text of this file. */
    }
    if (g->edges && lp->named)
    {
        return LITRYN_ERROR_RELATIONSHIP; /* Edges named with \\let: edit them there. */
    }
    /* What this box writes itself: an edge is its own where its binding is in its text (what its
     * style gives has none). */
    const litryn_publishing_stroke_edges *row =
        g->edges ? (const litryn_publishing_stroke_edges *)p->box_edges.data + g->edges - 1 : NULL;
    bool own_edges = false;
    for (size_t j = 0; row && j < 4; ++j)
    {
        own_edges |= row->edge[j].binding.length != 0;
    }
    if (own_edges)
    {
        const litryn_publishing_stroke_edge *e = &row->edge[k];
        const bool written = e->binding.length != 0;
        bool record = false;
        for (size_t part = 0; part < LITRYN_LINE_PARTS; ++part)
        {
            record |= e->bindings[part].length != 0;
        }
        if (width)
        {
            /* Its width, merged into its line as a stroke's is; an edge not written gains its
             * width alone, after the others. */
            if (!written)
            {
                snprintf(text, room.text_size, compact ? ",%s:(width:%s)" : ", %s: (width: %s)",
                         names[k], spelled);
                size_t last = 0;
                for (size_t j = 0; j < 4; ++j)
                {
                    const litryn_authored_origin b = row->edge[j].binding;
                    last = b.length && b.start + b.length > last ? b.start + b.length : last;
                }
                TRY(litryn_publish_object_plan_add(plan.edits, &plan.count, 12,
                                                   (litryn_authored_origin){.start = last}, text,
                                                   strlen(text)));
                TRY(litryn_publish_object_plan_finish(source, plan.edits, plan.count, bytes,
                                                      capacity));
                *out = plan;
                return LITRYN_OK;
            }
            if (!e->line.painted)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const litryn_publishing_graphic one = {.id = "",
                                                   .page_id = "",
                                                   .kind = LITRYN_PUBLISHING_RECTANGLE,
                                                   .shape = SIZE_MAX,
                                                   .node = g->node,
                                                   .whole = g->whole,
                                                   .paints = LITRYN_PUBLISHING_STROKED,
                                                   .stroke_value = e->value};
            litryn_publishing_line_part line = {.line = e->line, .named = e->named};
            memcpy(line.bindings, e->bindings, sizeof(line.bindings));
            memcpy(line.parts, e->parts, sizeof(line.parts));
            return litryn_publish_line_part_edit(p, source, revision, &one, &line, 1, value, bytes,
                                                 capacity, out, compact, true);
        }
        if (none && !written)
        {
            *out = plan; /* That edge is not drawn already. */
            return LITRYN_OK;
        }
        if (none)
        {
            /* The edge written `none`, whatever line it had. */
            bool same = false;
            TRY(litryn_publish_value_is(source, revision, e->value, "none", &same));
            if (!same)
            {
                TRY(litryn_publish_object_plan_add(plan.edits, &plan.count, 12, e->value, "none",
                                                   4));
            }
        }
        else if (!written)
        {
            /* After the last edge written. */
            size_t last = 0;
            for (size_t j = 0; j < 4; ++j)
            {
                const litryn_authored_origin b = row->edge[j].binding;
                last = (row->written >> j & 1u) && b.start + b.length > last ? b.start + b.length
                                                                             : last;
            }
            snprintf(text, room.text_size, compact ? ",%s:%s" : ", %s: %s", names[k], spelled);
            TRY(litryn_publish_object_plan_add(plan.edits, &plan.count, 12,
                                               (litryn_authored_origin){.start = last}, text,
                                               strlen(text)));
        }
        else if (e->named)
        {
            return LITRYN_ERROR_RELATIONSHIP; /* A line's name is the whole line: edit its \\let. */
        }
        else if (record && !e->parts[0].length)
        {
            /* A record without its paint gains it, first. */
            snprintf(text, room.text_size, compact ? "paint:%s," : "paint: %s, ", spelled);
            TRY(litryn_publish_object_plan_add(
                plan.edits, &plan.count, 12, (litryn_authored_origin){.start = e->value.start + 1},
                text, strlen(text)));
        }
        else
        {
            const litryn_authored_origin paint = record ? e->parts[0] : e->value;
            bool same = false;
            TRY(litryn_publish_value_is(source, revision, paint, spelled, &same));
            if (!same)
            {
                TRY(litryn_publish_object_plan_add(plan.edits, &plan.count, 12, paint, spelled,
                                                   strlen(spelled)));
            }
        }
    }
    else if (!stroke.length && !outlined && none)
    {
        *out = plan; /* No edge drawn already. */
        return LITRYN_OK;
    }
    else if (!stroke.length && !outlined)
    {
        /* No stroke written: the edge alone, merging with what its style gives. */
        snprintf(text, room.text_size,
                 width ? (compact ? "(%s:(width:%s))" : "(%s: (width: %s))")
                       : (compact ? "(%s:%s)" : "(%s: %s)"),
                 names[k], spelled);
        TRY(litryn_publish_box_option(source, revision, g->whole, "stroke", stroke, text, false,
                                      compact, text + room.text_size / 2, room.text_size / 2,
                                      &plan));
    }
    else
    {
        /* One line, written `stroke` bytes: each edge that line, the changed one changed. */
        if (lp->named && !none)
        {
            return LITRYN_ERROR_RELATIONSHIP; /* A line's name is the whole line: edit its \\let. */
        }
        char *const line = room.line;
        size_t used = stroke.length;
        TRY(litryn_source_copy(source, revision, stroke.start, stroke.length, line));
        line[used] = 0;
        if (!used)
        {
            used = strlen(DEFAULT_LINE);
            memcpy(line, DEFAULT_LINE, used + 1);
        }
        bool record = false;
        size_t last = 0;
        for (size_t part = 0; part < LITRYN_LINE_PARTS; ++part)
        {
            const litryn_authored_origin b = lp->bindings[part];
            record |= b.length != 0;
            last = b.length && b.start + b.length > last ? b.start + b.length : last;
        }
        char *const changed = room.changed;
        size_t length = used;
        memcpy(changed, line, used + 1);
        const litryn_authored_origin part = lp->parts[width ? 1 : 0];
        if (none)
        {
            /* The edge written `none`, the others the line. */
            memcpy(changed, "none", 5);
            length = 4;
        }
        else if (part.length)
        {
            if (width && litryn_publishing_reads_value(p, part))
            {
                return LITRYN_ERROR_RELATIONSHIP; /* A width reading a shared value. */
            }
            TRY(splice(changed, &length, room.changed_size, part.start - stroke.start, part.length,
                       spelled));
        }
        else if (record)
        {
            /* The part added to the record: a paint first, a width last. */
            char *const added = room.added;
            snprintf(added, room.added_size,
                     width ? (compact ? ",width:%s" : ", width: %s")
                           : (compact ? "paint:%s," : "paint: %s, "),
                     spelled);
            TRY(splice(changed, &length, room.changed_size, width ? last - stroke.start : 1, 0,
                       added));
        }
        else
        {
            /* A bare paint: replaced, or its record gains the width. */
            const int n = width
                              ? snprintf(changed, room.changed_size,
                                         compact ? "(paint:%s,width:" : "(paint: %s, width: ", line)
                              : 0;
            const size_t spelled_length = strlen(spelled);
            if (n < 0 || (size_t)n + spelled_length + 1 >= room.changed_size)
            {
                return LITRYN_ERROR_LIMIT;
            }
            memmove(changed + n, spelled, spelled_length);
            length = (size_t)n + spelled_length;
            if (width)
            {
                changed[length++] = ')';
            }
            changed[length] = 0;
        }
        /* Already so: the line as it is, or its width the default it draws. */
        if ((length == used && !memcmp(changed, line, used)) ||
            (width && tenths == 10000 && !part.length))
        {
            *out = plan; /* That edge is already so. */
            return LITRYN_OK;
        }
        size_t at = 0;
        text[at++] = '(';
        for (size_t j = 0; j < 4; ++j)
        {
            const int n = snprintf(text + at, room.text_size - at,
                                   at > 1 ? (compact ? ",%s:%s" : ", %s: %s")
                                          : (compact ? "%s:%s" : "%s: %s"),
                                   names[j], j == k ? changed : line);
            if (n < 0 || (size_t)n >= room.text_size - at - 2)
            {
                return LITRYN_ERROR_LIMIT;
            }
            at += (size_t)n;
        }
        text[at++] = ')';
        text[at++] = 0;
        TRY(litryn_publish_box_option(source, revision, g->whole, "stroke", stroke, text, false,
                                      compact, text + at, room.text_size - at, &plan));
    }
    TRY(litryn_publish_object_plan_finish(source, plan.edits, plan.count, bytes, capacity));
    *out = plan;
    return LITRYN_OK;
}

static litryn_result edge_edit(const litryn_publishing *p, const litryn_source *source,
                               litryn_u64 revision, const litryn_publishing_graphic *g,
                               bool outlined, size_t k, bool width, const char *value, char *bytes,
                               size_t capacity, litryn_publishing_graphic_plan *out, bool compact)
{
    /* Room for the value and the stroke's line however long (DEVELOPMENT "No artificial
     * limits"): the line copied, changed, and written for each of the four edges. */
    const size_t length = strlen(value);
    const size_t line = g->stroke_value.length ? g->stroke_value.length : strlen(DEFAULT_LINE);
    if (length > (SIZE_MAX - 4096) / 32 || line > (SIZE_MAX - 4096) / 32)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    edge_room room = {.changed_size = 512 + length + line,
                      .added_size = 96 + length,
                      .text_size = 1024 + 12 * length + 8 * line};
    litryn_spelling held;
    litryn_spelling_init(&held, p->allocator);
    litryn_result r = litryn_spelling_extend(
        &held, length + 3 + line + 1 + room.changed_size + room.added_size + room.text_size,
        &room.spelled);
    if (r == LITRYN_OK)
    {
        room.line = room.spelled + length + 3;
        room.changed = room.line + line + 1;
        room.added = room.changed + room.changed_size;
        room.text = room.added + room.added_size;
        r = edge_plan(p, source, revision, g, outlined, k, width, value, bytes, capacity, out,
                      compact, room);
    }
    litryn_spelling_destroy(&held);
    return r;
}

/* Corner k's radius (litryn_publishing_box_edit, field 33 + k): `value` points written as a width
 * is, `0` square, written `0pt` so that it stands over a radius its style gives. A record written
 * here changes that corner's part: replaced, or added after its last part; one length becomes the
 * record of the four corners, the others that length as written; with none written the option is
 * a record of that corner alone. With `remove` the corner's part goes instead (the option with its
 * last part), and one length becomes the record of the other three. A record named with \\let, or
 * a corner reading a shared value, is the relationship's; a comment in what changes refuses; an
 * equal value is no edit. */
static litryn_result corner_edit(const litryn_publishing *p, const litryn_source *source,
                                 litryn_u64 revision, const litryn_publishing_graphic *g,
                                 unsigned k, const char *value, bool remove, char *bytes,
                                 size_t capacity, litryn_publishing_graphic_plan *out, bool compact)
{
    const litryn_publishing_corner_part *cp = parts_of(p, g).corner;
    litryn_u64 tenths = 0;
    const bool zero = remove;
    if (k > 3 || (!remove && strcmp(value, "0") && !litryn_publish_points_word(value, &tenths)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_authored_origin written = cp->value;
    bool parted = false; /* A record written here, whose parts read values one by one. */
    for (size_t i = 0; i < 4; ++i)
    {
        parted |= cp->bindings[i].length != 0;
    }
    if (written.length && !parted && litryn_publishing_reads_value(p, written))
    {
        return LITRYN_ERROR_RELATIONSHIP;
    }
    if (written.length)
    {
        comment_scan scan = {0};
        TRY(litryn_source_visit(source, revision, written.start, written.length,
                                litryn_publish_scan_comment, &scan));
        if (scan.found)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    /* Equal to the radius it has, however written: no edit. */
    if (remove)
    {
        value = "0";
    }
    const litryn_quantity_length now =
        cp->corner.form ? cp->corner.radius[k] : (litryn_quantity_length){0};
    if (!remove && !now.em.numerator && (now.absolute.denominator || !now.absolute.numerator) &&
        (now.absolute.numerator
             ? tenths && now.absolute.numerator <= UINT64_MAX / 720000u &&
                   tenths <= UINT64_MAX / now.absolute.denominator &&
                   now.absolute.numerator * 720000u == tenths * now.absolute.denominator
             : !tenths))
    {
        *out = (litryn_publishing_graphic_plan){0};
        return LITRYN_OK;
    }
    char spelled[POINTS_BYTES];
    snprintf(spelled, sizeof(spelled), "%spt", value);
    litryn_publishing_graphic_plan plan = {0};
    char added[POINTS_BYTES + 32];
    char record[4 * (64 + 32)];
    char scratch[sizeof(added) + 16 + LITRYN_FORM_AFTER_SIZE];
    if (parted)
    {
        size_t parts = 0;
        size_t last = 0;
        for (size_t i = 0; i < 4; ++i)
        {
            const size_t end = cp->bindings[i].start + cp->bindings[i].length;
            parts += cp->bindings[i].length != 0;
            last = cp->bindings[i].length && end > last ? end : last;
        }
        const litryn_authored_origin part = cp->parts[k];
        if (!parts || (part.length && litryn_publishing_reads_value(p, part)))
        {
            return LITRYN_ERROR_RELATIONSHIP; /* Edited at its \\let. */
        }
        if (part.length && !zero)
        {
            bool same = false;
            TRY(litryn_publish_value_is(source, revision, part, spelled, &same));
            if (!same)
            {
                TRY(litryn_publish_object_plan_add(plan.edits, &plan.count, 12, part, spelled,
                                                   strlen(spelled)));
            }
        }
        else if (part.length)
        {
            /* The part goes, and with the last one the option. */
            litryn_authored_origin binding = cp->bindings[k];
            litryn_authored_origin gone;
            if (parts == 1)
            {
                TRY(litryn_publish_option_binding(source, revision, "corner", written, &binding));
            }
            TRY(litryn_publish_binding_removal(source, revision, binding, &gone));
            TRY(litryn_publish_object_plan_add(plan.edits, &plan.count, 12, gone, NULL, 0));
        }
        else if (!zero)
        {
            snprintf(added, sizeof(added), compact ? ",%s:%s" : ", %s: %s", corner_names[k],
                     spelled);
            TRY(litryn_publish_object_plan_add(plan.edits, &plan.count, 12,
                                               (litryn_authored_origin){.start = last}, added,
                                               strlen(added)));
        }
    }
    else if (written.length)
    {
        /* One length for every corner: the record of the four, the others that length. */
        char length[64];
        if (written.length >= sizeof(length))
        {
            return LITRYN_ERROR_LIMIT;
        }
        TRY(litryn_source_copy(source, revision, written.start, written.length, length));
        length[written.length] = 0;
        size_t used = 0;
        record[used++] = '(';
        for (size_t i = 0; i < 4; ++i)
        {
            if (i == k && zero)
            {
                continue;
            }
            const int n =
                snprintf(record + used, sizeof(record) - used, compact ? "%s%s:%s" : "%s%s: %s",
                         used == 1 ? ""
                         : compact ? ","
                                   : ", ",
                         corner_names[i], i == k ? spelled : length);
            if (n < 0 || (size_t)n >= sizeof(record) - used)
            {
                return LITRYN_ERROR_LIMIT;
            }
            used += (size_t)n;
        }
        record[used++] = ')';
        TRY(litryn_publish_object_plan_add(plan.edits, &plan.count, 12, written, record, used));
    }
    else if (!zero)
    {
        /* None written: that corner's record. */
        snprintf(added, sizeof(added), compact ? "(%s:%s)" : "(%s: %s)", corner_names[k], spelled);
        TRY(litryn_publish_box_option(source, revision, g->whole, "corner", written, added, false,
                                      compact, scratch, sizeof(scratch), &plan));
    }
    TRY(litryn_publish_object_plan_finish(source, plan.edits, plan.count, bytes, capacity));
    *out = plan;
    return LITRYN_OK;
}

/* Fields 0 to 11 and 33 + k (litryn_publishing_box_edit) of the box `g`: a source frame's own
 * paint, a rectangle, or a style's paragraph box; `outlined` as edge_plan says. `none` and `0` are
 * written as values, standing over what a style gives (LANGUAGE "Records and lines"); taking a
 * part away is part_removal's. */
static litryn_result box_field_edit(const litryn_publishing *p, const litryn_source *source,
                                    litryn_u64 revision, const litryn_publishing_graphic *g,
                                    bool outlined, unsigned field, const char *value, char *bytes,
                                    size_t capacity, litryn_publishing_graphic_plan *out,
                                    bool compact)
{
    compact = litryn_form_compact(source, revision, g->whole, compact);
    if (field >= 33)
    {
        return corner_edit(p, source, revision, g, field - 33, value, false, bytes, capacity, out,
                           compact);
    }
    const litryn_publishing_part_view parts = parts_of(p, g);
    litryn_publishing_graphic_plan plan = {0};
    const bool none = !strcmp(value, "none");
    if (field >= 4)
    {
        return edge_edit(p, source, revision, g, outlined, (field - 4) % 4, field >= 8, value,
                         bytes, capacity, out, compact);
    }
    if (field == 2)
    {
        /* The stroke's width, merged into it as the shape inspector's width is. */
        return litryn_publish_line_part_edit(p, source, revision, g, parts_of(p, g).line, 1, value,
                                             bytes, capacity, out, compact, true);
    }
    if (field == 3)
    {
        /* `corner:` one length in points, `0` written `0pt`. */
        litryn_u64 tenths = 0;
        const bool zero = !strcmp(value, "0");
        if (!zero && !litryn_publish_points_word(value, &tenths))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (parts.corner->value.length && litryn_publishing_reads_value(p, parts.corner->value))
        {
            return LITRYN_ERROR_RELATIONSHIP;
        }
        if (zero && !parts.corner->value.length)
        {
            *out = plan; /* Square already. */
            return LITRYN_OK;
        }
        /* What the plan's edits point at, alive until it is finished. */
        char scratch[POINTS_BYTES + 32];
        char spelled[POINTS_BYTES];
        snprintf(spelled, sizeof(spelled), "%spt", value);
        TRY(litryn_publish_box_option(source, revision, g->whole, "corner", parts.corner->value,
                                      spelled, false, compact, scratch, sizeof(scratch), &plan));
        TRY(litryn_publish_object_plan_finish(source, plan.edits, plan.count, bytes, capacity));
        *out = plan;
        return LITRYN_OK;
    }
    {
        /* A paint by name: a colour (or, as a fill or a whole stroke, a gradient) declared with
         * \\let, a built-in colour, or `none`, written as the option's value. */
        const size_t named = find(&p->values, value);
        const litryn_publishing_value *values = p->values.data;
        const bool gradient =
            named != SIZE_MAX && values[named].kind == LITRYN_PUBLISHING_VALUE_GRADIENT;
        const bool known =
            none || (named != SIZE_MAX ? values[named].kind == LITRYN_PUBLISHING_VALUE_COLOR ||
                                             (gradient && field <= 1)
                                       : litryn_color_release(value, NULL, NULL));
        if (!known)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (field != 0 && g->edges)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* A stroke by edge is edited edge by edge. */
        }
        if (field != 0 && parts.line->named)
        {
            return LITRYN_ERROR_RELATIONSHIP; /* A line's name is the whole line: edit its \\let. */
        }
        if (none && !(field ? g->stroke_value : g->color_value).length && !(field && outlined))
        {
            *out = plan; /* Nothing painted already. */
            return LITRYN_OK;
        }
        /* What the plan's edits point at, alive until it is finished: room for the paint's name
         * however long, and the option it is written in. */
        litryn_spelling room;
        litryn_spelling_init(&room, p->allocator);
        char *scratch = NULL;
        const size_t length = strlen(value);
        litryn_result r = length > SIZE_MAX - 32 ? LITRYN_ERROR_OVERFLOW : LITRYN_OK;
        const size_t size = r == LITRYN_OK ? length + 32 : 0;
        r = r == LITRYN_OK ? litryn_spelling_extend(&room, size, &scratch) : r;
        bool record = false;
        for (size_t k = 0; field != 0 && k < LITRYN_LINE_PARTS; ++k)
        {
            record |= parts.line->bindings[k].length != 0;
        }
        if (r == LITRYN_OK && field == 0)
        {
            r = litryn_publish_box_option(source, revision, g->whole, "fill", g->color_value, value,
                                          false, compact, scratch, size, &plan);
        }
        else if (r == LITRYN_OK && record && !none && !parts.line->parts[0].length)
        {
            /* A record without its paint gains it, first. */
            const int n = snprintf(scratch, size, compact ? "paint:%s," : "paint: %s, ", value);
            r = litryn_publish_object_plan_add(
                plan.edits, &plan.count, 12,
                (litryn_authored_origin){.start = g->stroke_value.start + 1}, scratch, (size_t)n);
        }
        else if (r == LITRYN_OK && record && !none)
        {
            r = litryn_publish_box_option(source, revision, g->whole, "paint", parts.line->parts[0],
                                          value, false, compact, scratch, size, &plan);
        }
        else if (r == LITRYN_OK)
        {
            r = litryn_publish_box_option(source, revision, g->whole, "stroke", g->stroke_value,
                                          value, false, compact, scratch, size, &plan);
        }
        r = r == LITRYN_OK
                ? litryn_publish_object_plan_finish(source, plan.edits, plan.count, bytes, capacity)
                : r;
        litryn_spelling_destroy(&room);
        TRY(r);
    }
    *out = plan;
    return LITRYN_OK;
}

/* The binding `binding` taken out of the record it lies in; with `alone`, the record's only part,
 * `outer` instead, the binding the record is the value of. */
static litryn_result part_gone(const litryn_source *source, litryn_u64 revision,
                               litryn_authored_origin binding, bool alone,
                               litryn_authored_origin outer, litryn_publishing_graphic_plan *plan)
{
    litryn_authored_origin gone;
    TRY(litryn_publish_binding_removal(source, revision, alone ? outer : binding, &gone));
    return litryn_publish_object_plan_add(plan->edits, &plan->count, 12, gone, NULL, 0);
}

/* Whether `part` is written inside `value`, not in a declaration `value` names. */
static bool within(litryn_authored_origin part, litryn_authored_origin value)
{
    return part.length && part.source_entry == value.source_entry && part.start >= value.start &&
           part.start + part.length <= value.start + value.length;
}

/* How many of `count` bindings are written. */
static size_t written_count(const litryn_authored_origin *bindings, size_t count)
{
    size_t n = 0;
    for (size_t i = 0; i < count; ++i)
    {
        n += bindings[i].length != 0;
    }
    return n;
}

/* What an empty value removes (litryn_publishing_box_edit, litryn_publishing_scope_box_edit): the
 * box's own part for `field`, where it writes it, which leaves the part to what its style gives,
 * else the default (LANGUAGE "Records and lines"). Field 0 is the fill, 3 the corner, written
 * whole; 1 and 2 the paint and width of a stroke written as one line; 4 + k and 8 + k edge k's
 * paint and width (top, right, bottom, left); 33 + k corner k. A part goes from its record, and
 * with the record's last part the record: an edge from the stroke, the stroke from the box. A
 * part the box does not write itself refuses: nothing here takes it away. */
static litryn_result part_removal(const litryn_publishing *p, const litryn_source *source,
                                  litryn_u64 revision, const litryn_publishing_graphic *g,
                                  unsigned field, char *bytes, size_t capacity,
                                  litryn_publishing_graphic_plan *out, bool compact)
{
    compact = litryn_form_compact(source, revision, g->whole, compact);
    const litryn_publishing_part_view parts = parts_of(p, g);
    const litryn_publishing_line_part *lp = parts.line;
    const litryn_publishing_stroke_edges *row =
        g->edges ? (const litryn_publishing_stroke_edges *)p->box_edges.data + g->edges - 1 : NULL;
    size_t edges = 0;
    for (size_t k = 0; row && k < 4; ++k)
    {
        edges += row->edge[k].binding.length != 0;
    }
    litryn_publishing_graphic_plan plan = {0};
    litryn_authored_origin option = {0};
    litryn_authored_origin whole = {0};
    const char *name = field == 0 ? "fill" : field == 3 || field >= 33 ? "corner" : "stroke";
    const litryn_authored_origin written = field == 0                  ? g->color_value
                                           : field == 3 || field >= 33 ? parts.corner->value
                                                                       : g->stroke_value;
    if (!written.length || g->whole.source_entry)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* Not written here. */
    }
    TRY(litryn_publish_no_comment(source, revision, written));
    TRY(litryn_publish_option_binding(source, revision, name, written, &whole));
    if (field == 0 || field == 3)
    {
        option = whole;
    }
    else if (field >= 33)
    {
        const litryn_publishing_corner_part *cp = parts.corner;
        const size_t k = field - 33;
        const size_t count = written_count(cp->bindings, 4);
        if (!count)
        {
            /* One length: the record of the other three. */
            return corner_edit(p, source, revision, g, (unsigned)k, "0", true, bytes, capacity, out,
                               compact);
        }
        if (!cp->bindings[k].length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (!within(cp->bindings[k], written))
        {
            return LITRYN_ERROR_RELATIONSHIP;
        }
        TRY(part_gone(source, revision, cp->bindings[k], count == 1, whole, &plan));
    }
    else if (field <= 2)
    {
        /* A stroke written as one line: its paint, or its width. A record's parts are written
         * here; a paint alone or a line's name (\\let) goes whole, the parts it names being the
         * relationship's. */
        size_t count = 0;
        for (size_t i = 0; i < LITRYN_LINE_PARTS; ++i)
        {
            count += within(lp->bindings[i], written);
        }
        if (g->edges || (field == 1 && count && !lp->bindings[0].length))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (field == 2 && !within(lp->bindings[1], written))
        {
            return lp->bindings[1].length ? LITRYN_ERROR_RELATIONSHIP
                                          : LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (field == 2)
        {
            return litryn_publish_line_part_edit(p, source, revision, g, lp, 1, "", bytes, capacity,
                                                 out, compact, false);
        }
        if (count <= 1)
        {
            option = whole; /* A paint alone, or a line's name: the stroke goes. */
        }
        else
        {
            return litryn_publish_line_part_edit(p, source, revision, g, lp, 0, "", bytes, capacity,
                                                 out, compact, false);
        }
    }
    else
    {
        /* Edge k's paint or width. */
        const size_t k = (field - 4) % 4;
        const bool width = field >= 8;
        const litryn_publishing_stroke_edge *e = row ? &row->edge[k] : NULL;
        if (!e || !e->binding.length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (!within(e->binding, written))
        {
            return LITRYN_ERROR_RELATIONSHIP;
        }
        const size_t count = written_count(e->bindings, LITRYN_LINE_PARTS);
        if ((width && !e->bindings[1].length) || (!width && count && !e->bindings[0].length))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (count > 1)
        {
            /* A part of the edge's record, as a stroke's: a paint left alone becomes the edge. */
            const litryn_publishing_graphic one = {.id = "",
                                                   .page_id = "",
                                                   .kind = LITRYN_PUBLISHING_RECTANGLE,
                                                   .shape = SIZE_MAX,
                                                   .node = g->node,
                                                   .whole = g->whole,
                                                   .paints = LITRYN_PUBLISHING_STROKED,
                                                   .stroke_value = e->value};
            litryn_publishing_line_part line = {.line = e->line, .named = e->named};
            memcpy(line.bindings, e->bindings, sizeof(line.bindings));
            memcpy(line.parts, e->parts, sizeof(line.parts));
            return litryn_publish_line_part_edit(p, source, revision, &one, &line, width ? 1 : 0,
                                                 "", bytes, capacity, out, compact, false);
        }
        else
        {
            TRY(part_gone(source, revision, e->binding, edges == 1, whole, &plan));
        }
    }
    if (option.length)
    {
        litryn_authored_origin gone;
        TRY(litryn_publish_binding_removal(source, revision, option, &gone));
        TRY(litryn_publish_object_plan_add(plan.edits, &plan.count, 12, gone, NULL, 0));
    }
    TRY(litryn_publish_object_plan_finish(source, plan.edits, plan.count, bytes, capacity));
    *out = plan;
    return LITRYN_OK;
}

static litryn_result styled_part_edit(const litryn_publishing *p, const litryn_source *source,
                                      litryn_u64 revision, const litryn_publishing_graphic *g,
                                      const litryn_publishing_graphic *styled, unsigned field,
                                      const char *value, char *bytes, size_t capacity,
                                      litryn_publishing_graphic_plan *out, bool compact);

/* A change of an option a source frame or a rectangle takes from its object style (LANGUAGE
 * §6): checked over the style's value as written there, then the part changed written as the
 * object's own option, merging by name with the style's; a change taking it away writes `none`
 * (a corner `0pt`). The style, and every other object it styles, stay as they are.
 * A style's value in another file of the book refuses; any other option is box_field_edit's. */
static litryn_result styled_box_edit(const litryn_publishing *p, const litryn_source *source,
                                     litryn_u64 revision, const litryn_publishing_graphic *g,
                                     unsigned field, const char *value, char *bytes,
                                     size_t capacity, litryn_publishing_graphic_plan *out,
                                     bool compact)
{
    const unsigned option = field == 0                  ? LITRYN_PUBLISHING_STYLED_FILL
                            : field == 3 || field >= 33 ? LITRYN_PUBLISHING_STYLED_CORNER
                                                        : LITRYN_PUBLISHING_STYLED_STROKE;
    if (!g->styled || !(g->styled_options & option) || g->styled > p->styled_paints.length)
    {
        const litryn_publishing_node *nodes = p->nodes.data;
        const bool outlined = g->node != SIZE_MAX &&
                              nodes[g->node].kind == LITRYN_PUBLISHING_NODE_GRAPHIC &&
                              !(g->paints & LITRYN_PUBLISHING_FILLED) &&
                              !(g->styled_options & LITRYN_PUBLISHING_STYLED_STROKE);
        return box_field_edit(p, source, revision, g, outlined, field, value, bytes, capacity, out,
                              compact);
    }
    return styled_part_edit(p, source, revision, g,
                            (const litryn_publishing_graphic *)p->styled_paints.data + g->styled -
                                1,
                            field, value, bytes, capacity, out, compact);
}

/* The object `g`'s own option for `field`, which its style's paint `styled` gives: the change is
 * checked as made to the style's value, then only the part changed is written on the object (a
 * side, an edge, a corner or a line's part; `none` or `0pt` takes it away), merging by name with
 * the style's, which with the style's other parts stays as it is. */
static litryn_result styled_part_edit(const litryn_publishing *p, const litryn_source *source,
                                      litryn_u64 revision, const litryn_publishing_graphic *g,
                                      const litryn_publishing_graphic *styled, unsigned field,
                                      const char *value, char *bytes, size_t capacity,
                                      litryn_publishing_graphic_plan *out, bool compact)
{
    const unsigned option = field == 0                  ? LITRYN_PUBLISHING_STYLED_FILL
                            : field == 3 || field >= 33 ? LITRYN_PUBLISHING_STYLED_CORNER
                                                        : LITRYN_PUBLISHING_STYLED_STROKE;
    const litryn_authored_origin v = option == LITRYN_PUBLISHING_STYLED_FILL ? styled->color_value
                                     : option == LITRYN_PUBLISHING_STYLED_CORNER
                                         ? parts_of(p, styled).corner->value
                                         : styled->stroke_value;
    const char *name = option == LITRYN_PUBLISHING_STYLED_FILL     ? "fill"
                       : option == LITRYN_PUBLISHING_STYLED_CORNER ? "corner"
                                                                   : "stroke";
    if (!v.length || v.source_entry || g->whole.source_entry)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    compact = litryn_form_compact(source, revision, g->whole, compact);
    char planned[1024];
    litryn_publishing_graphic_plan plan = {0};
    TRY(box_field_edit(p, source, revision, styled, false, field, value, planned, sizeof(planned),
                       &plan, compact));
    if (!plan.count)
    {
        *out = plan; /* Already that. */
        return LITRYN_OK;
    }
    /* Only the part changed, merging by name with the style's (LANGUAGE "Records and lines"):
     * room for the value however long, the part's record round it, and the option it is
     * written in. */
    static const char *const edges[4] = {"top", "right", "bottom", "left"};
    const bool width = field == 2 || (field >= 8 && field <= 11);
    const bool corner = field >= 33;
    const size_t length = strlen(value);
    if (length > SIZE_MAX / 2 - 64 - LITRYN_FORM_AFTER_SIZE)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const size_t size = length + 64 + LITRYN_FORM_AFTER_SIZE;
    litryn_spelling room;
    litryn_spelling_init(&room, p->allocator);
    char *part = NULL;
    litryn_result r = litryn_spelling_extend(&room, 2 * size, &part);
    char *scratch = part + size;
    const char *unit = width || field == 3 || corner ? "pt" : "";
    const char *colon = compact ? ":" : ": ";
    if (r == LITRYN_OK && field == 2)
    {
        snprintf(part, size, "(width%s%s%s)", colon, value, unit);
    }
    else if (r == LITRYN_OK && field >= 4 && field <= 7)
    {
        snprintf(part, size, "(%s%s%s)", edges[field - 4], colon, value);
    }
    else if (r == LITRYN_OK && width)
    {
        snprintf(part, size, "(%s%s(width%s%s%s))", edges[field - 8], colon, colon, value, unit);
    }
    else if (r == LITRYN_OK && corner)
    {
        snprintf(part, size, "(%s%s%s%s)", corner_names[field - 33], colon, value, unit);
    }
    else if (r == LITRYN_OK)
    {
        snprintf(part, size, "%s%s", value, unit);
    }
    litryn_publishing_graphic_plan written = {0};
    r = r == LITRYN_OK ? litryn_publish_option_add(source, revision, g->whole, name, part, compact,
                                                   scratch, size, &written)
                       : r;
    r = r == LITRYN_OK ? litryn_publish_object_plan_finish(source, written.edits, written.count,
                                                           bytes, capacity)
                       : r;
    litryn_spelling_destroy(&room);
    TRY(r);
    *out = written;
    return LITRYN_OK;
}

litryn_result litryn_publishing_box_edit(const litryn_publishing *p, const litryn_source *source,
                                         litryn_source_id id, litryn_u64 revision, const char *box,
                                         unsigned field, const char *value, char *bytes,
                                         size_t capacity, litryn_publishing_graphic_plan *out,
                                         bool compact)
{
    if (!litryn_publish_mutation_source(p, source, id, revision) || !box || !value || !bytes ||
        !out || (field > 11 && (field < 16 || field == 30 || field == 31 || field > 40)) ||
        (!value[0] && field == 32))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (field == 32)
    {
        /* A source frame's `column-rule:` (LANGUAGE §5) as a paint by name, a built-in colour
         * or a colour or gradient declared with \\let, which replaces the line written there;
         * `none` removes it. */
        const size_t at = find(&p->frames, box);
        const litryn_publishing_frame *f =
            at < p->source_frame_count ? (const litryn_publishing_frame *)p->frames.data + at
                                       : NULL;
        if (!f || f->generated || f->instance || f->node == SIZE_MAX || !f->own_origin.length ||
            f->own_origin.source_entry)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const bool remove = !strcmp(value, "none");
        bool named = remove || litryn_color_release(value, NULL, NULL);
        const litryn_publishing_value *values = p->values.data;
        for (size_t k = 0; !named && k < p->values.length; ++k)
        {
            named = !strcmp(values[k].id, value) &&
                    (values[k].kind == LITRYN_PUBLISHING_VALUE_COLOR ||
                     values[k].kind == LITRYN_PUBLISHING_VALUE_GRADIENT);
        }
        if (!named || (remove && !f->rule_value.length))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* Room for the paint's name however long, and the option it is written in. */
        litryn_spelling room;
        litryn_spelling_init(&room, p->allocator);
        const size_t length = strlen(value);
        const size_t more = 32 + LITRYN_FORM_AFTER_SIZE;
        char *scratch = NULL;
        litryn_publishing_graphic_plan plan = {0};
        litryn_result r = length > SIZE_MAX - more
                              ? LITRYN_ERROR_OVERFLOW
                              : litryn_spelling_extend(&room, length + more, &scratch);
        r = r == LITRYN_OK ? litryn_publish_box_option(source, revision, f->own_origin,
                                                       "column-rule", f->rule_value, value, remove,
                                                       compact, scratch, length + more, &plan)
                           : r;
        r = r == LITRYN_OK
                ? litryn_publish_object_plan_finish(source, plan.edits, plan.count, bytes, capacity)
                : r;
        litryn_spelling_destroy(&room);
        TRY(r);
        *out = plan;
        return LITRYN_OK;
    }
    /* A source frame by its id, with its own paint or an empty one; or a rectangle by its `#N`;
     * or, 16 fields on, a style's paragraph box (LANGUAGE §6) by the style's name. */
    litryn_publishing_graphic own = {
        .id = "", .page_id = "", .kind = LITRYN_PUBLISHING_RECTANGLE, .shape = SIZE_MAX};
    const litryn_publishing_graphic *g = NULL;
    const litryn_publishing_style *style = NULL;
    const size_t shape = litryn_publish_leaf_named(p, LITRYN_PUBLISHING_NODE_GRAPHIC, box);
    if ((field >= 16 && field <= 29) || field >= 37)
    {
        /* Corner k of a style's box is field 37 + k, its frame's or rectangle's 33 + k. */
        field -= field >= 37 ? 4 : 16;
        const size_t at = find(&p->styles, box);
        style = at == SIZE_MAX ? NULL : (const litryn_publishing_style *)p->styles.data + at;
        if (!style || style->library || style->whole.source_entry)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* A library's style is edited in its source. */
        }
        if (style->paint_box)
        {
            own = ((const litryn_publishing_graphic *)p->frame_paints.data)[style->paint_box - 1];
        }
        own.node = SIZE_MAX;
        own.whole = style->whole;
        g = &own;
    }
    else if (shape != SIZE_MAX)
    {
        g = (const litryn_publishing_graphic *)p->graphics.data + shape;
        /* Its whole stroke's paint, a rectangle's or an ellipse's (the shape inspector's Stroke);
         * a rectangle's corner and edges; its fill and width have the shape's own commands. */
        const bool stroke = field == 1 && (g->kind == LITRYN_PUBLISHING_RECTANGLE ||
                                           g->kind == LITRYN_PUBLISHING_ELLIPSE);
        if ((field < 3 && !stroke) || (!stroke && g->kind != LITRYN_PUBLISHING_RECTANGLE) ||
            g->shape != SIZE_MAX || g->node == SIZE_MAX || g->whole.source_entry)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    else
    {
        const size_t at = find(&p->frames, box);
        const litryn_publishing_frame *f =
            at < p->source_frame_count ? (const litryn_publishing_frame *)p->frames.data + at
                                       : NULL;
        if (!f || f->generated || f->instance || f->node == SIZE_MAX || !f->own_origin.length ||
            f->own_origin.source_entry)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (f->paint_box)
        {
            own = ((const litryn_publishing_graphic *)p->frame_paints.data)[f->paint_box - 1];
        }
        own.node = f->node;
        own.whole = f->own_origin;
        g = &own;
    }
    if (field == 12 || field == 13)
    {
        litryn_publishing_graphic_plan plan = {0};
        /* What the plan's edits point at, alive until it is finished. */
        char scratch[POINTS_BYTES + 32];
        char spelled[POINTS_BYTES];
        /* A style's box inset, one length in points; its box-width, `column`, `text` or a length
         * in points; empty, the option written there taken away. */
        const bool inset = field == 12;
        const litryn_authored_origin written =
            style->box_values[inset ? LITRYN_PUBLISHING_BOX_INSET : LITRYN_PUBLISHING_BOX_WIDTH];
        litryn_u64 tenths = 0;
        const bool remove = !value[0];
        if (remove && !written.length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Not written here. */
        }
        const bool word = !inset && (!strcmp(value, "text") || !strcmp(value, "column"));
        if (!remove && !word && !(inset && !strcmp(value, "0")) &&
            (!litryn_publish_points_word(value, &tenths) || (!inset && !tenths)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (!remove && written.length && litryn_publishing_reads_value(p, written))
        {
            return LITRYN_ERROR_RELATIONSHIP;
        }
        snprintf(spelled, sizeof(spelled), word ? "%s" : "%spt", value);
        TRY(litryn_publish_box_option(source, revision, g->whole, inset ? "inset" : "box-width",
                                      written, spelled, remove, compact, scratch, sizeof(scratch),
                                      &plan));
        TRY(litryn_publish_object_plan_finish(source, plan.edits, plan.count, bytes, capacity));
        *out = plan;
        return LITRYN_OK;
    }
    if (!value[0])
    {
        return part_removal(p, source, revision, g, field, bytes, capacity, out, compact);
    }
    return styled_box_edit(p, source, revision, g, field, value, bytes, capacity, out, compact);
}

litryn_result litryn_publishing_scope_box_edit(const litryn_publishing *p,
                                               const litryn_source *source, litryn_source_id id,
                                               litryn_u64 revision, litryn_authored_handle scope,
                                               const char *style, unsigned field, const char *value,
                                               char *bytes, size_t capacity,
                                               litryn_publishing_graphic_plan *out, bool compact)
{
    if (!litryn_publish_mutation_source(p, source, id, revision) || !value || !bytes || !out ||
        field == 0 || field == 3 || field > 11)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Its options' list: a field goes after its subject, as a style's does. */
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(p->authored, scope, &n));
    litryn_authored_origin list;
    TRY(litryn_form_list(p->authored, scope, &list));
    if (n.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION || !list.length || list.source_entry)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_graphic own = {.kind = LITRYN_PUBLISHING_RECTANGLE, .shape = SIZE_MAX};
    const element_paragraph *items = p->element_paragraphs.data;
    for (size_t i = 0; i < p->element_paragraphs.length; ++i)
    {
        if (litryn_authored_handle_equal(items[i].node, scope) && items[i].paint_box)
        {
            own = ((const litryn_publishing_graphic *)p->frame_paints.data)[items[i].paint_box - 1];
        }
    }
    own.node = SIZE_MAX;
    own.whole = list;
    if (!value[0])
    {
        return part_removal(p, source, revision, &own, field, bytes, capacity, out, compact);
    }
    /* A stroke its style draws and the paragraph does not: the paragraph writes only the part
     * changed, over the rest of what the style draws. */
    const size_t at = style ? find(&p->styles, style) : SIZE_MAX;
    const litryn_publishing_style *named =
        at == SIZE_MAX ? NULL : (const litryn_publishing_style *)p->styles.data + at;
    const litryn_publishing_graphic *styled =
        named && named->paint_box
            ? (const litryn_publishing_graphic *)p->frame_paints.data + named->paint_box - 1
            : NULL;
    if (!own.stroke_value.length && styled && styled->stroke_value.length)
    {
        if (named->library || named->whole.source_entry)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* A library's style is edited in its source. */
        }
        return styled_part_edit(p, source, revision, &own, styled, field, value, bytes, capacity,
                                out, compact);
    }
    return box_field_edit(p, source, revision, &own, false, field, value, bytes, capacity, out,
                          compact);
}

litryn_result litryn_publishing_box_spelling(const litryn_publishing *p, unsigned option,
                                             const char *value, const char **name,
                                             litryn_spelling *spelling)
{
    /* The host names `option` from this list (tools/editor_protocol.py). */
    static const char *const box_options[] = {"fill", "corner", "inset", "box-width"};
    _Static_assert(sizeof(box_options) / sizeof(*box_options) == LITRYN_PUBLISHING_BOX_OPTIONS,
                   "a box option each");
    if (!p || option >= LITRYN_PUBLISHING_BOX_OPTIONS || !value || !name || !spelling)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *name = box_options[option];
    if (!value[0])
    {
        return LITRYN_OK; /* Nothing typed: the paragraph's own option goes. */
    }
    if (!option)
    {
        /* A paint by name: `none`, a built-in colour, or a colour or gradient declared with
         * \let. */
        if (!strcmp(value, "none"))
        {
            return litryn_spelling_add(spelling, value);
        }
        bool named = litryn_color_release(value, NULL, NULL);
        const litryn_publishing_value *values = p->values.data;
        for (size_t k = 0; !named && k < p->values.length; ++k)
        {
            named = !strcmp(values[k].id, value) &&
                    (values[k].kind == LITRYN_PUBLISHING_VALUE_COLOR ||
                     values[k].kind == LITRYN_PUBLISHING_VALUE_GRADIENT);
        }
        if (!named)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        return litryn_spelling_add(spelling, value);
    }
    /* A corner or an inset in points, `0` written `0pt`; a box-width `column`, `text` or a
     * positive length in points. Each is written as typed, standing over what a style gives. */
    litryn_u64 tenths = 0;
    const bool word = option == 3 && (!strcmp(value, "text") || !strcmp(value, "column"));
    const bool zero = option < 3 && !strcmp(value, "0");
    if (!word && !zero && (!litryn_publish_points_word(value, &tenths) || !tenths))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_spelling_add(spelling, value));
    return word ? LITRYN_OK : litryn_spelling_add(spelling, "pt");
}

/* The baseline grid's increment or start (LANGUAGE §4) from whole points to six decimals,
 * `12` or `12.5`, written `12pt`: a positive increment, a start from zero. Equal is no edit. */
static litryn_result baseline_grid_edit(const litryn_publishing *p, const litryn_source *source,
                                        litryn_u64 revision, bool start, const char *value,
                                        size_t length, char *bytes, size_t capacity,
                                        litryn_source_edit *out)
{
    litryn_u64 numerator = 0;
    litryn_u64 denominator = 1;
    size_t decimals = 0;
    bool point = false;
    for (size_t i = 0; i < length; ++i)
    {
        if (value[i] == '.' && !point && i && i + 1 < length)
        {
            point = true;
            continue;
        }
        if (value[i] < '0' || value[i] > '9' || numerator > UINT64_C(100000000000) ||
            (point && ++decimals > 6))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        numerator = numerator * 10 + (litryn_u64)(value[i] - '0');
        denominator *= point ? 10 : 1;
    }
    if (!length || (!start && !numerator))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Points to inches, in lowest terms, against the current value. */
    litryn_u64 a = numerator;
    litryn_u64 b = denominator * 72;
    while (b)
    {
        const litryn_u64 r = a % b;
        a = b;
        b = r;
    }
    const litryn_quantity_length current = start ? p->baseline_grid_start : p->baseline_grid;
    const litryn_u64 n = numerator ? numerator / a : 0;
    const litryn_u64 d = numerator ? denominator * 72 / a : 1;
    if (p->baseline_grid_origin[start].length &&
        (current.absolute.numerator
             ? current.absolute.numerator == n && current.absolute.denominator == d
             : !n))
    {
        *out = (litryn_source_edit){0};
        return LITRYN_OK;
    }
    char spelling[48];
    const int written = snprintf(spelling, sizeof(spelling), "%.*spt", (int)length, value);
    if (written < 0 || (size_t)written >= sizeof(spelling))
    {
        return LITRYN_ERROR_LIMIT;
    }
    const char *name = start ? "baseline-grid-start" : "baseline-grid";
    if (p->document_record.length || p->document_record.start)
    {
        return litryn_publish_field_edit(source, revision, p->document_record,
                                         p->baseline_grid_origin[start], name, spelling, bytes,
                                         capacity, out);
    }
    char declaration[96];
    const int n2 = snprintf(declaration, sizeof(declaration), "\\document(%s: %s)", name, spelling);
    if (n2 < 0 || (size_t)n2 >= sizeof(declaration))
    {
        return LITRYN_ERROR_LIMIT;
    }
    return litryn_publish_declaration_edit(p, source, revision, declaration, (size_t)n2, bytes,
                                           capacity, out);
}

litryn_result litryn_publishing_frame_text_option(const litryn_publishing *p,
                                                  const litryn_source *source, litryn_source_id id,
                                                  litryn_u64 revision, const char *frame,
                                                  unsigned field, const char *value, char *bytes,
                                                  size_t capacity,
                                                  litryn_publishing_graphic_plan *out, bool compact)
{
    if (!litryn_publish_mutation_source(p, source, id, revision) || !frame || !value || !bytes ||
        !out || field > 1)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t at = find(&p->frames, frame);
    const litryn_publishing_frame *f =
        at < p->source_frame_count ? (const litryn_publishing_frame *)p->frames.data + at : NULL;
    if (!f || f->generated || f->instance || f->along || f->node == SIZE_MAX ||
        !f->own_origin.length || f->own_origin.source_entry)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Each field's words, its default first; a first baseline's length in points. */
    static const char *const words[2][4] = {{"top", "center", "bottom", "justify"},
                                            {"ascent", "cap-height", "x-height", "leading"}};
    size_t chosen = 4;
    for (size_t j = 0; j < 4 && chosen == 4; ++j)
    {
        chosen = !strcmp(value, words[field][j]) ? j : chosen;
    }
    char spelled[POINTS_BYTES]; /* A word above or points. */
    litryn_u64 tenths = 0;
    if (chosen == 4 && (!field || !litryn_publish_points_word(value, &tenths)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    snprintf(spelled, sizeof(spelled), chosen == 4 ? "%spt" : "%s", value);
    const litryn_authored_origin written = field ? f->baseline_value : f->align_value;
    const litryn_authored_origin binding = field ? f->baseline_binding : f->align_binding;
    if (written.length && litryn_publishing_reads_value(p, written))
    {
        return LITRYN_ERROR_RELATIONSHIP;
    }
    if (written.length)
    {
        comment_scan scan = {0};
        TRY(litryn_source_visit(source, revision, binding.start, binding.length,
                                litryn_publish_scan_comment, &scan));
        if (scan.found)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    litryn_publishing_graphic_plan plan = {0};
    char scratch[POINTS_BYTES + 32];
    TRY(litryn_publish_box_option(source, revision, f->own_origin,
                                  field ? "first-baseline" : "vertical-align", written, spelled,
                                  chosen == 0, compact, scratch, sizeof(scratch), &plan));
    TRY(litryn_publish_object_plan_finish(source, plan.edits, plan.count, bytes, capacity));
    *out = plan;
    return LITRYN_OK;
}

/* The \\document is the book's main file's, and in an included file's session another file's:
 * its options are edited, or a \\document written, only in the main file's own session. */
static bool document_elsewhere(const litryn_publishing *p)
{
    return p->document_record.source_entry != 0 ||
           litryn_authored_result_main_entry(p->authored) != 0;
}

/* \\document(paper-color:) or (slug:) from Properties (LANGUAGE §5, §7): the paper's colour
 * is a declared colour's name or a built-in other than `paper`, the slug exact inches written
 * `Nin` on every edge; empty removes the option. One edit, one Undo step. */
static litryn_result paper_box_edit(const litryn_publishing *p, const litryn_source *source,
                                    litryn_u64 revision, bool slug, const char *value,
                                    size_t length, char *bytes, size_t capacity,
                                    litryn_source_edit *out)
{
    const litryn_authored_origin written = slug ? p->slug_origin : p->paper_origin;
    const litryn_authored_origin binding = slug ? p->slug_binding : p->paper_binding;
    if (!length)
    {
        if (!written.length)
        {
            *out = (litryn_source_edit){0};
            return LITRYN_OK;
        }
        litryn_authored_origin gone;
        TRY(litryn_publish_binding_removal(source, revision, binding, &gone));
        litryn_source_edit edit = {.start = gone.start, .delete_length = gone.length};
        TRY(litryn_publish_mutation_size(source, &edit, 1));
        *out = edit;
        return LITRYN_OK;
    }
    if (slug)
    {
        /* Decimal inches: digits with at most one point and six decimals. */
        size_t decimals = 0;
        bool point = false;
        for (size_t i = 0; i < length; ++i)
        {
            if (value[i] == '.' && !point && i && i + 1 < length)
            {
                point = true;
            }
            else if (value[i] < '0' || value[i] > '9' || (point && ++decimals > 6))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
    }
    /* The paint's name however long, or the slug's inches; then, with no \\document record, its
     * declaration. */
    litryn_spelling spelling;
    litryn_spelling declaration;
    litryn_spelling_init(&spelling, p->allocator);
    litryn_spelling_init(&declaration, p->allocator);
    litryn_result r = litryn_spelling_append(&spelling, value, length);
    r = r == LITRYN_OK && slug ? litryn_spelling_add(&spelling, "in") : r;
    if (r == LITRYN_OK && !slug)
    {
        const size_t named = find(&p->values, spelling.bytes);
        const bool declared =
            named != SIZE_MAX && ((const litryn_publishing_value *)p->values.data)[named].kind ==
                                     LITRYN_PUBLISHING_VALUE_COLOR;
        if (!declared &&
            (strlen(spelling.bytes) != length ||
             !litryn_color_release(spelling.bytes, NULL, NULL) || !strcmp(spelling.bytes, "paper")))
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    bool same = false;
    if (r == LITRYN_OK && !written.source_entry)
    {
        r = litryn_publish_source_is(source, revision, written, spelling.bytes, spelling.length,
                                     &same);
    }
    if (r == LITRYN_OK && same)
    {
        *out = (litryn_source_edit){0};
    }
    else if (r == LITRYN_OK && written.length && litryn_publishing_reads_value(p, written) && slug)
    {
        r = LITRYN_ERROR_RELATIONSHIP;
    }
    else if (r == LITRYN_OK && (p->document_record.length || p->document_record.start))
    {
        r = litryn_publish_field_edit(source, revision, p->document_record, written,
                                      slug ? "slug" : "paper-color", spelling.bytes, bytes,
                                      capacity, out);
    }
    else if (r == LITRYN_OK)
    {
        const char *const parts[] = {"\\document(", slug ? "slug" : "paper-color", ": ",
                                     spelling.bytes, ")"};
        for (size_t k = 0; r == LITRYN_OK && k < sizeof(parts) / sizeof(*parts); ++k)
        {
            r = litryn_spelling_add(&declaration, parts[k]);
        }
        r = r == LITRYN_OK
                ? litryn_publish_declaration_edit(p, source, revision, declaration.bytes,
                                                  declaration.length, bytes, capacity, out)
                : r;
    }
    litryn_spelling_destroy(&declaration);
    litryn_spelling_destroy(&spelling);
    return r;
}

/* Text that stands between braces as written: one line whose braces pair, `\\` escaping the
 * character after it. */
static bool margin_text_fits(const char *text, size_t length)
{
    size_t depth = 0;
    for (size_t i = 0; i < length; ++i)
    {
        const unsigned char b = (unsigned char)text[i];
        if (b < 0x20 || b == 0x7f)
        {
            return false;
        }
        if (b == '\\')
        {
            if (++i == length || (unsigned char)text[i] < 0x20)
            {
                return false;
            }
        }
        else if (b == '{')
        {
            ++depth;
        }
        else if (b == '}' && !depth--)
        {
            return false;
        }
    }
    return !depth;
}

/* The written `header:` or `footer:` of the owner litryn_publishing_margin_text_edit names, with
 * the record its option is in; NULL when it names none an editor writes to. */
static const litryn_publishing_margin_written *margin_owner(const litryn_publishing *p,
                                                            const char *owner, unsigned field,
                                                            litryn_authored_origin *record,
                                                            bool *page)
{
    *page = false;
    if (!*owner)
    {
        *record = p->document_record;
        return document_elsewhere(p) ? NULL : &p->document_margins[field];
    }
    const size_t flow = find(&p->sequences, owner);
    const litryn_publishing_margin_written *now = NULL;
    if (flow != SIZE_MAX)
    {
        const litryn_publishing_sequence *t =
            (const litryn_publishing_sequence *)p->sequences.data + flow;
        now = &t->margin_written[field];
        *record = t->whole;
    }
    const litryn_publishing_page *pages = p->pages.data;
    for (size_t i = 0; i < p->pages.length && !now; ++i)
    {
        if (pages[i].sequence == SIZE_MAX && pages[i].opening != LITRYN_PUBLISHING_PAGE_BLANK &&
            !strcmp(pages[i].own_id, owner))
        {
            now = &pages[i].margin_written[field];
            *record = pages[i].own_origin;
            *page = true;
        }
    }
    /* A producer of another file of the book is that file's to edit. */
    return now && (record->length || record->start) && !record->source_entry ? now : NULL;
}

/* The value litryn_publishing_margin_text_edit writes: `{text}`, `none`, or a record of the keys.
 */
static litryn_result margin_spelling(litryn_spelling *out, const unsigned char *kinds,
                                     const char *const *texts, const size_t *lengths, bool keyed,
                                     size_t mark_slot, size_t *mark)
{
    static const char *const keys[LITRYN_PUBLISHING_MARGIN_SLOTS] = {"", "first", "left", "right",
                                                                     "rest"};
    litryn_result r = keyed ? litryn_spelling_add(out, "(") : LITRYN_OK;
    bool first = true;
    for (size_t k = keyed ? 1 : 0; r == LITRYN_OK && k < LITRYN_PUBLISHING_MARGIN_SLOTS; ++k)
    {
        if (!kinds[k])
        {
            continue;
        }
        if (keyed)
        {
            r = first ? r : litryn_spelling_add(out, ", ");
            r = r == LITRYN_OK ? litryn_spelling_add(out, keys[k]) : r;
            r = r == LITRYN_OK ? litryn_spelling_add(out, ": ") : r;
            first = false;
        }
        if (kinds[k] == LITRYN_PUBLISHING_MARGIN_NONE)
        {
            r = r == LITRYN_OK ? litryn_spelling_add(out, "none") : r;
        }
        else
        {
            r = r == LITRYN_OK ? litryn_spelling_add(out, "{") : r;
            r = r == LITRYN_OK ? litryn_spelling_append(out, texts[k], lengths[k]) : r;
            *mark = k == mark_slot ? out->length : *mark;
            r = r == LITRYN_OK ? litryn_spelling_add(out, "}") : r;
        }
    }
    return r == LITRYN_OK && keyed ? litryn_spelling_add(out, ")") : r;
}

/* As litryn_publishing_margin_text_edit, and `*mark` the source position after slot `mark_slot`'s
 * text once edited (SIZE_MAX for none: no such text, or no edit). */
static litryn_result margin_text_edit(const litryn_publishing *p, const litryn_source *source,
                                      litryn_u64 revision, const char *owner, unsigned field,
                                      const unsigned char *kinds, const char *const *texts,
                                      const size_t *lengths, char *bytes, size_t capacity,
                                      litryn_source_edit *out, size_t mark_slot, size_t *mark)
{
    *mark = SIZE_MAX;
    litryn_authored_origin record = {0};
    bool page = false;
    const litryn_publishing_margin_written *now = margin_owner(p, owner, field, &record, &page);
    if (!now)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Slot 0 alone, or keys alone: `first` not on a designed page, `left` and `right` with a
     * binding (LANGUAGE "Headers and footers"). */
    bool keyed = false, any = false;
    for (size_t k = 0; k < LITRYN_PUBLISHING_MARGIN_SLOTS; ++k)
    {
        if (kinds[k] > LITRYN_PUBLISHING_MARGIN_TEXT ||
            (kinds[k] == LITRYN_PUBLISHING_MARGIN_TEXT &&
             (!texts[k] || !margin_text_fits(texts[k], lengths[k]))) ||
            (kinds[k] && ((k == 1 && page) || ((k == 2 || k == 3) && !p->binding))))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        keyed |= k > 0 && kinds[k];
        any |= kinds[k] != 0;
    }
    if (keyed && kinds[0])
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const char *name = field ? "footer" : "header";
    if (!any)
    {
        if (!now->value.length)
        {
            *out = (litryn_source_edit){0};
            return LITRYN_OK;
        }
        litryn_authored_origin binding;
        litryn_authored_origin gone;
        TRY(litryn_publish_option_binding(source, revision, name, now->value, &binding));
        TRY(litryn_publish_option_removal(source, revision, binding, &gone));
        litryn_source_edit edit = {.start = gone.start, .delete_length = gone.length};
        TRY(litryn_publish_mutation_size(source, &edit, 1));
        *out = edit;
        return LITRYN_OK;
    }
    litryn_spelling spelling;
    litryn_spelling_init(&spelling, p->allocator);
    size_t marked = SIZE_MAX;
    litryn_result r = margin_spelling(&spelling, kinds, texts, lengths, keyed, mark_slot, &marked);
    /* Unchanged is no edit. */
    bool same = false;
    if (r == LITRYN_OK && now->value.length == spelling.length)
    {
        char *written = NULL;
        r = litryn_allocate(p->allocator, spelling.length, 1, (void **)&written);
        if (r == LITRYN_OK)
        {
            r = litryn_source_copy(source, revision, now->value.start, now->value.length, written);
            same = r == LITRYN_OK && !memcmp(written, spelling.bytes, spelling.length);
            litryn_deallocate(p->allocator, written, spelling.length, 1);
        }
    }
    if (r == LITRYN_OK && same)
    {
        *out = (litryn_source_edit){0};
    }
    else if (r == LITRYN_OK && (record.length || record.start))
    {
        r = litryn_publish_field_edit(source, revision, record, now->value, name, spelling.bytes,
                                      bytes, capacity, out);
    }
    else if (r == LITRYN_OK)
    {
        /* No \\document yet: one, with this option. */
        litryn_spelling declaration;
        litryn_spelling_init(&declaration, p->allocator);
        r = litryn_spelling_add(&declaration, "\\document(");
        r = r == LITRYN_OK ? litryn_spelling_add(&declaration, name) : r;
        r = r == LITRYN_OK ? litryn_spelling_add(&declaration, ": ") : r;
        r = r == LITRYN_OK ? litryn_spelling_append(&declaration, spelling.bytes, spelling.length)
                           : r;
        r = r == LITRYN_OK ? litryn_spelling_add(&declaration, ")") : r;
        r = r == LITRYN_OK
                ? litryn_publish_declaration_edit(p, source, revision, declaration.bytes,
                                                  declaration.length, bytes, capacity, out)
                : r;
        litryn_spelling_destroy(&declaration);
    }
    /* The value stands once in what is inserted: the mark is that far into it. */
    const char *inserted = r == LITRYN_OK ? out->insert : NULL;
    for (size_t i = 0; inserted && marked != SIZE_MAX && i + spelling.length <= out->insert_length;
         ++i)
    {
        if (!memcmp(inserted + i, spelling.bytes, spelling.length))
        {
            *mark = out->start + i + marked;
            break;
        }
    }
    litryn_spelling_destroy(&spelling);
    return r;
}

litryn_result litryn_publishing_margin_text_edit(const litryn_publishing *p,
                                                 const litryn_source *source, litryn_source_id id,
                                                 litryn_u64 revision, const char *owner,
                                                 unsigned field, const unsigned char *kinds,
                                                 const char *const *texts, const size_t *lengths,
                                                 char *bytes, size_t capacity,
                                                 litryn_source_edit *out)
{
    if (!litryn_publish_mutation_source(p, source, id, revision) || !owner || field > 1 || !kinds ||
        !texts || !lengths || !bytes || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t mark;
    return margin_text_edit(p, source, revision, owner, field, kinds, texts, lengths, bytes,
                            capacity, out, SIZE_MAX, &mark);
}

litryn_result litryn_publishing_margin_text_typed(const litryn_publishing *p,
                                                  const litryn_source *source, litryn_source_id id,
                                                  litryn_u64 revision, size_t page, unsigned field,
                                                  const char *text, size_t length, char *bytes,
                                                  size_t capacity, litryn_source_edit *out,
                                                  size_t *at)
{
    litryn_publishing_view v;
    if (!litryn_publish_mutation_source(p, source, id, revision) || field > 1 || !text || !length ||
        !bytes || !out || !at || litryn_publishing_get(p, &v) != LITRYN_OK ||
        page >= v.page_count ||
        litryn_publishing_page_definition_at(v.order, page)->opening ==
            LITRYN_PUBLISHING_PAGE_BLANK)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_publishing_page_view on_place = litryn_publishing_page_at(v.order, page);
    const litryn_publishing_page *on = on_place.definition;
    const unsigned shown = litryn_publishing_margin_shown(&v, page, field);
    const unsigned level = shown ? (shown - 1u) / LITRYN_PUBLISHING_MARGIN_SLOTS : 0u;
    /* The owner writing what the page shows (litryn_publishing_margin_shown's level): the paginate
     * it is written in, its own (its \\page or the paginate making it); else the document. */
    const litryn_publishing_sequence *flow = NULL;
    const bool own_page = shown && level == 2 && on->sequence == SIZE_MAX;
    if (shown && level == 1)
    {
        if (!on->inserted || on->inserted > v.sequence_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        flow = &v.sequences[on->inserted - 1];
    }
    else if (shown && level == 2 && !own_page)
    {
        flow = &v.sequences[on->sequence];
    }
    const char *owner = flow ? flow->id : own_page ? on_place.id : "";
    const litryn_publishing_margin_written *w = flow       ? &flow->margin_written[field]
                                                : own_page ? &on->margin_written[field]
                                                           : &v.document_margins[field];
    size_t slot = shown ? (shown - 1u) % LITRYN_PUBLISHING_MARGIN_SLOTS : 0;
    if (!shown)
    {
        /* Keys written and none of them the page's: the key of its kind. */
        const bool keyed = w->kinds[1] || w->kinds[2] || w->kinds[3] || w->kinds[4];
        const bool first = on_place.occurrence == 1 || on->opening == LITRYN_PUBLISHING_PAGE_OPENED;
        slot = !keyed ? 0 : first ? 1 : 4;
    }
    unsigned char kinds[LITRYN_PUBLISHING_MARGIN_SLOTS];
    const char *texts[LITRYN_PUBLISHING_MARGIN_SLOTS];
    size_t lengths[LITRYN_PUBLISHING_MARGIN_SLOTS];
    for (size_t k = 0; k < LITRYN_PUBLISHING_MARGIN_SLOTS; ++k)
    {
        if (w->kinds[k] == LITRYN_PUBLISHING_MARGIN_OTHER)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        kinds[k] = w->kinds[k];
        texts[k] = w->spelled[k] ? w->spelled[k] : "";
        lengths[k] = strlen(texts[k]);
    }
    /* Text shown is typed into where it stands. */
    if (kinds[slot] == LITRYN_PUBLISHING_MARGIN_TEXT && lengths[slot])
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    kinds[slot] = LITRYN_PUBLISHING_MARGIN_TEXT;
    texts[slot] = text;
    lengths[slot] = length;
    TRY(margin_text_edit(p, source, revision, owner, field, kinds, texts, lengths, bytes, capacity,
                         out, slot, at));
    return *at == SIZE_MAX ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK;
}

litryn_result litryn_publishing_document_identity(const litryn_publishing *p,
                                                  const litryn_source *source, litryn_source_id id,
                                                  litryn_u64 revision, unsigned field,
                                                  const char *value, size_t length, char *bytes,
                                                  size_t capacity, litryn_source_edit *out)
{
    static const char *const names[7] = {
        "title",        "author",        "description",        "keywords",
        "cmyk-profile", "baseline-grid", "baseline-grid-start"};
    if (!litryn_publish_mutation_source(p, source, id, revision) || field > 9 ||
        (!value && length) || !bytes || !out || document_elsewhere(p))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (field == 9)
    {
        /* A \\document with the exceptions, as spelled. */
        static const char head[] = "\\document(hyphenate-exceptions: (";
        if (p->document_record.length || p->document_record.start || length <= sizeof(head) ||
            memcmp(value, head, sizeof(head) - 1))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        return litryn_publish_declaration_edit(p, source, revision, value, length, bytes, capacity,
                                               out);
    }
    if (field >= 7)
    {
        return paper_box_edit(p, source, revision, field == 8, value, length, bytes, capacity, out);
    }
    if (field >= 5)
    {
        return baseline_grid_edit(p, source, revision, field == 6, value, length, bytes, capacity,
                                  out);
    }
    /* No value (keywords of commas and spaces alone): the option goes, as an empty one reads as
     * none. */
    bool empty = field < 4;
    for (size_t i = 0; empty && i < length; ++i)
    {
        empty = field == 3 && (value[i] == ' ' || value[i] == ',');
    }
    if (empty)
    {
        const litryn_authored_origin written = p->identity_origin[field];
        if (!written.length)
        {
            *out = (litryn_source_edit){0};
            return LITRYN_OK;
        }
        litryn_authored_origin binding;
        litryn_authored_origin gone;
        TRY(litryn_publish_option_binding(source, revision, names[field], written, &binding));
        TRY(litryn_publish_option_removal(source, revision, binding, &gone));
        litryn_source_edit edit = {.start = gone.start, .delete_length = gone.length};
        TRY(litryn_publish_mutation_size(source, &edit, 1));
        *out = edit;
        return LITRYN_OK;
    }
    if (field == 4)
    {
        /* The CMYK profile (LANGUAGE §5): a project path, the file supplied like any other. */
        if (!length || !litryn_profile_path_valid((const unsigned char *)value, length))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (strlen(p->cmyk_profile) == length && !memcmp(p->cmyk_profile, value, length))
        {
            *out = (litryn_source_edit){0};
            return LITRYN_OK;
        }
    }
    /* Unchanged is no edit: keywords compare as the joined list they read as. */
    else if (p->identity_length[field] == length &&
             (!length ||
              !memcmp((const char *)p->identity.data + p->identity_at[field], value, length)))
    {
        *out = (litryn_source_edit){0};
        return LITRYN_OK;
    }
    /* The value as source writes it, whole however long: a string, or "a, b" as the list
     * ["a", "b"], each keyword trimmed, empty ones dropped. */
    litryn_spelling spelling;
    litryn_spelling_init(&spelling, p->allocator);
    litryn_result r = LITRYN_OK;
    if (field < 3 || field == 4)
    {
        r = litryn_form_string(&spelling, value, length);
    }
    else
    {
        r = litryn_spelling_add(&spelling, "[");
        bool first = true;
        size_t items = 0;
        for (size_t at = 0; r == LITRYN_OK && at <= length;)
        {
            size_t end = at;
            while (end < length && value[end] != ',')
            {
                ++end;
            }
            size_t from = at;
            size_t to = end;
            while (from < to && value[from] == ' ')
            {
                ++from;
            }
            while (to > from && value[to - 1] == ' ')
            {
                --to;
            }
            if (to > from)
            {
                r = first ? r : litryn_spelling_add(&spelling, ", ");
                r = r == LITRYN_OK ? litryn_form_string(&spelling, value + from, to - from) : r;
                first = false;
                ++items;
            }
            at = end + 1;
        }
        r = r == LITRYN_OK ? litryn_spelling_add(&spelling, "]") : r;
        /* One keyword stands alone, as the editor writes every one-item list (LANGUAGE "Values").
         */
        if (r == LITRYN_OK && items == 1)
        {
            memmove(spelling.bytes, spelling.bytes + 1, spelling.length - 2);
            spelling.length -= 2;
            spelling.bytes[spelling.length] = 0;
        }
    }
    /* A \\document without options has a zero-length list at the end of its name. */
    if (r == LITRYN_OK && (p->document_record.length || p->document_record.start))
    {
        r = litryn_publish_field_edit(source, revision, p->document_record,
                                      field == 4 ? p->cmyk_profile_origin
                                                 : p->identity_origin[field],
                                      names[field], spelling.bytes, bytes, capacity, out);
        litryn_spelling_destroy(&spelling);
        return r;
    }
    /* No \\document yet: one, with this field. */
    litryn_spelling declaration;
    litryn_spelling_init(&declaration, p->allocator);
    r = r == LITRYN_OK ? litryn_spelling_add(&declaration, "\\document(") : r;
    r = r == LITRYN_OK ? litryn_spelling_add(&declaration, names[field]) : r;
    r = r == LITRYN_OK ? litryn_spelling_add(&declaration, ": ") : r;
    r = r == LITRYN_OK ? litryn_spelling_append(&declaration, spelling.bytes, spelling.length) : r;
    r = r == LITRYN_OK ? litryn_spelling_add(&declaration, ")") : r;
    r = r == LITRYN_OK ? litryn_publish_declaration_edit(p, source, revision, declaration.bytes,
                                                         declaration.length, bytes, capacity, out)
                       : r;
    litryn_spelling_destroy(&declaration);
    litryn_spelling_destroy(&spelling);
    return r;
}

litryn_result litryn_publishing_document_non_printing(const litryn_publishing *p,
                                                      const litryn_source *source,
                                                      litryn_source_id id, litryn_u64 revision,
                                                      const size_t *layers, size_t count,
                                                      char *bytes, size_t capacity,
                                                      litryn_source_edit *out)
{
    const size_t declared = p ? p->document_layers.length : 0;
    if (!litryn_publish_mutation_source(p, source, id, revision) || !bytes || !out || !declared ||
        (count && !layers) || count > declared || document_elsewhere(p))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* The layers wanted, a flag each; each named once. */
    bool *wanted = NULL;
    TRY(litryn_allocate(p->allocator, declared * sizeof(bool), _Alignof(bool), (void **)&wanted));
    memset(wanted, 0, declared * sizeof(bool));
    litryn_result r = LITRYN_OK;
    for (size_t k = 0; r == LITRYN_OK && k < count; ++k)
    {
        r = layers[k] < declared && !wanted[layers[k]] ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
        if (r == LITRYN_OK)
        {
            wanted[layers[k]] = true;
        }
    }
    if (r == LITRYN_OK && !memcmp(wanted, p->non_printing.data, declared * sizeof(bool)))
    {
        *out = (litryn_source_edit){0};
    }
    else if (r == LITRYN_OK && !count)
    {
        /* None: the field goes, with its separator; layers: and default-layer: always remain. */
        litryn_authored_origin gone;
        r = litryn_publish_binding_removal(source, revision, p->non_printing_binding, &gone);
        litryn_source_edit edit = {.start = gone.start, .delete_length = gone.length};
        r = r == LITRYN_OK ? litryn_publish_mutation_size(source, &edit, 1) : r;
        if (r == LITRYN_OK)
        {
            *out = edit;
        }
    }
    else if (r == LITRYN_OK)
    {
        const char *const *names = p->document_layers.data;
        litryn_spelling spelling;
        litryn_spelling_init(&spelling, p->allocator);
        r = litryn_spelling_add(&spelling, "[");
        for (size_t k = 0; r == LITRYN_OK && k < declared; ++k)
        {
            if (wanted[k])
            {
                r = spelling.length > 1 ? litryn_spelling_add(&spelling, ", ") : r;
                r = r == LITRYN_OK ? litryn_spelling_add(&spelling, names[k]) : r;
            }
        }
        r = r == LITRYN_OK ? litryn_spelling_add(&spelling, "]") : r;
        /* One layer stands alone, as the editor writes every one-item list (LANGUAGE "Values"). */
        if (r == LITRYN_OK && count == 1)
        {
            memmove(spelling.bytes, spelling.bytes + 1, spelling.length - 2);
            spelling.length -= 2;
            spelling.bytes[spelling.length] = 0;
        }
        r = r == LITRYN_OK ? litryn_publish_field_edit(source, revision, p->document_record,
                                                       p->non_printing_origin, "non-printing",
                                                       spelling.bytes, bytes, capacity, out)
                           : r;
        litryn_spelling_destroy(&spelling);
    }
    litryn_deallocate(p->allocator, wanted, declared * sizeof(bool), _Alignof(bool));
    return r;
}

/* A list of `items` decorations spelled in brackets, `*used` bytes in room for four, as the editor
 * writes it: one item alone, as in every list (LANGUAGE "Values"), and `none` for no item. */
void litryn_publish_decorations_spelled(char *list, size_t *used, size_t items)
{
    if (items == 1)
    {
        memmove(list, list + 1, *used - 2);
        *used -= 2;
    }
    else if (!items)
    {
        memcpy(list, "none", 4);
        *used = 4;
    }
}

/* What a decorations plan spells, alive until it is finished: the list it writes, the list
 * written and the one wanted without white space, and the option inserted; `size` bytes each, the
 * option's more. */
typedef struct decorations_room
{
    char *encoded, *written, *wanted, *inserted;
    size_t size;
} decorations_room;

static litryn_result decorations_plan(const litryn_publishing *p, const litryn_source *source,
                                      litryn_u64 revision, const char *owner_id,
                                      const char *const *artworks, size_t count, char *bytes,
                                      size_t capacity, litryn_publishing_frame_plan *out,
                                      decorations_room room)
{
    /* A declared page, or a flow: generated pages take theirs from the flow. */
    litryn_authored_origin value = {0};
    litryn_authored_origin whole = {0};
    const size_t page = litryn_publish_page_index(p, owner_id);
    const size_t flow = page == SIZE_MAX ? find(&p->sequences, owner_id) : SIZE_MAX;
    if (page != SIZE_MAX)
    {
        const litryn_publishing_page *row = litryn_publishing_page_definition_at(p, page);
        if (row->sequence != SIZE_MAX || row->opening == LITRYN_PUBLISHING_PAGE_BLANK)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        value = row->decorations_origin;
        whole = row->own_origin;
    }
    else if (flow != SIZE_MAX)
    {
        const litryn_publishing_sequence *row =
            (const litryn_publishing_sequence *)p->sequences.data + flow;
        value = row->decorations_origin;
        whole = row->whole;
    }
    else
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Another file of the book's owner is edited there; artworks are named across the book. */
    if (whole.source_entry)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    char *const encoded = room.encoded;
    size_t used = 0;
    encoded[used++] = '[';
    for (size_t i = 0; i < count; ++i)
    {
        const size_t length = artworks[i] ? strlen(artworks[i]) : 0;
        if (!length || litryn_publish_artwork_named(p, artworks[i]) == SIZE_MAX)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (used + length + 3 >= room.size)
        {
            return LITRYN_ERROR_LIMIT;
        }
        if (i)
        {
            encoded[used++] = ',';
            encoded[used++] = ' ';
        }
        memcpy(encoded + used, artworks[i], length);
        used += length;
    }
    encoded[used++] = ']';
    litryn_publish_decorations_spelled(encoded, &used, count);
    unsigned char opening = 0;
    if (value.length)
    {
        TRY(litryn_source_copy(source, revision, value.start, 1, &opening));
    }
    /* The plan keeps pointers to these bytes until it is finished: both live to the end. */
    static const char prefix[] = ", decorations: ";
    char *const inserted = room.inserted;
    litryn_publishing_frame_plan plan = {0};
    if (value.length)
    {
        /* A record by page (`first:`, `rest:`) is edited in source, never flattened here. */
        if (opening == '(')
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        comment_scan scan = {0};
        TRY(litryn_source_visit(source, revision, value.start, value.length,
                                litryn_publish_scan_comment, &scan));
        if (scan.found)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* The same list, however spaced, is no edit. */
        char *const written = room.written;
        size_t kept = 0;
        for (size_t k = 0; k < value.length && kept < room.size; ++k)
        {
            unsigned char byte = 0;
            TRY(litryn_source_copy(source, revision, value.start + k, 1, &byte));
            if (byte != ' ' && byte != '\t' && byte != '\n' && byte != '\r')
            {
                written[kept++] = (char)byte;
            }
        }
        size_t compact = 0;
        char *const wanted = room.wanted;
        for (size_t k = 0; k < used; ++k)
        {
            if (encoded[k] != ' ')
            {
                wanted[compact++] = encoded[k];
            }
        }
        /* The same items are no edit: one alone or in brackets, none as `none` or `[]`. */
        const char *same = written;
        const char *asked = wanted;
        if (kept >= 2 && written[0] == '[' && written[kept - 1] == ']')
        {
            ++same;
            kept -= 2;
        }
        if (!kept)
        {
            same = "none";
            kept = 4;
        }
        if (compact >= 2 && wanted[0] == '[' && wanted[compact - 1] == ']')
        {
            ++asked;
            compact -= 2;
        }
        if (kept == compact && !memcmp(same, asked, compact))
        {
            return litryn_publish_frame_plan_finish(p, plan, bytes, capacity, out);
        }
        TRY(litryn_publish_frame_plan_add(&plan, value.start, value.length, encoded, used));
    }
    else if (count)
    {
        /* Last in the argument list, so a positional subject stays first; after a trailing
         * comma, no second one. A producer written without options, `\\paginate{…}`, takes a new
         * list after its name. */
        if (!whole.length && whole.start)
        {
            static const char open[] = "(decorations: ";
            memcpy(inserted, open, sizeof(open) - 1);
            memcpy(inserted + sizeof(open) - 1, encoded, used);
            inserted[sizeof(open) - 1 + used] = ')';
            TRY(litryn_publish_frame_plan_add(&plan, whole.start, 0, inserted,
                                              sizeof(open) + used));
            return litryn_publish_frame_plan_finish(p, plan, bytes, capacity, out);
        }
        if (whole.length < 2)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        size_t at = whole.start + whole.length - 1;
        unsigned char last = 0;
        for (size_t k = at; k > whole.start + 1; --k)
        {
            TRY(litryn_source_copy(source, revision, k - 1, 1, &last));
            if (last != ' ' && last != '\t' && last != '\n' && last != '\r')
            {
                break;
            }
        }
        const size_t skip = last == ',' || last == '(' || last == 0 ? 2 : 0;
        memcpy(inserted, prefix + skip, sizeof(prefix) - 1 - skip);
        memcpy(inserted + sizeof(prefix) - 1 - skip, encoded, used);
        TRY(litryn_publish_frame_plan_add(&plan, at, 0, inserted,
                                          sizeof(prefix) - 1 - skip + used));
    }
    return litryn_publish_frame_plan_finish(p, plan, bytes, capacity, out);
}

litryn_result litryn_publishing_owner_decorations(const litryn_publishing *p,
                                                  const litryn_source *source, litryn_source_id id,
                                                  litryn_u64 revision, const char *owner_id,
                                                  const char *const *artworks, size_t count,
                                                  char *bytes, size_t capacity,
                                                  litryn_publishing_frame_plan *out)
{
    if (!litryn_publish_mutation_source(p, source, id, revision) || !owner_id ||
        (count && !artworks) || !bytes || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Room for the list however long its names (DEVELOPMENT "No artificial limits"): the list
     * written is compared within as many bytes as the list wanted takes. */
    size_t size = 64;
    for (size_t i = 0; i < count; ++i)
    {
        const size_t length = artworks[i] ? strlen(artworks[i]) : 0;
        if (length > SIZE_MAX / 8 - 2 - size)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        size += length + 2;
    }
    decorations_room room = {.size = size};
    litryn_spelling held;
    litryn_spelling_init(&held, p->allocator);
    litryn_result r = litryn_spelling_extend(&held, 4 * size + 32, &room.encoded);
    if (r == LITRYN_OK)
    {
        room.written = room.encoded + size;
        room.wanted = room.written + size;
        room.inserted = room.wanted + size;
        r = decorations_plan(p, source, revision, owner_id, artworks, count, bytes, capacity, out,
                             room);
    }
    litryn_spelling_destroy(&held);
    return r;
}

/* A field at the end of an artwork frame's text (LANGUAGE §8), for its repeated text: field 0 a
 * running head, `\\ref(\\heading(level: k))` (level 0 any heading; which 1 first, 2 last; show 1
 * number, 2 title, 3 label-title, 0 the label, written as no option), field 1 the page count.
 * `frame` names the artwork's text frame, empty for its first. Text wrapped in one \\block takes it
 * at the end of the block's body, in the block's style; a `\\body` is text like any, the field
 * after it. Refused: no such artwork or text frame, or one not written in braces. A space separates
 * the field from text before it. */
litryn_result litryn_publishing_decoration_field(const litryn_publishing *p,
                                                 const litryn_source *source, litryn_source_id id,
                                                 litryn_u64 revision, const char *artwork,
                                                 const char *frame, unsigned field, unsigned level,
                                                 unsigned which, unsigned show, char *bytes,
                                                 size_t capacity, litryn_source_edit *out)
{
    if (!litryn_publish_mutation_source(p, source, id, revision) || !artwork || !frame ||
        field > 1 || level > 6 || which > 2 || show > 3 ||
        (field == 1 && (level || which || show)) || !bytes || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t owner = litryn_publish_artwork_named(p, artwork);
    if (owner == SIZE_MAX)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_publishing_owner *art = (const litryn_publishing_owner *)p->owners.data + owner;
    const litryn_publishing_node *nodes = p->nodes.data;
    const litryn_publishing_furniture *items = p->furniture.data;
    const litryn_publishing_story *stories = p->stories.data;
    const litryn_publishing_story *story = NULL;
    for (size_t i = art->first; i < art->end; ++i)
    {
        if (nodes[i].kind == LITRYN_PUBLISHING_NODE_TEXT &&
            (!frame[0] || !strcmp(nodes[i].id, frame)))
        {
            story = stories + items[nodes[i].object].story;
            break;
        }
    }
    if (!story || story->declaration.source_entry || story->text.source_entry ||
        story->text_body.source_entry)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Insert inside a block wrapping all the text, otherwise in the frame's text. */
    const litryn_authored_origin body = story->text_body.length ? story->text_body : story->text;
    const size_t end = story->declaration.start + story->declaration.length;
    unsigned char ends[2] = {0, 0};
    unsigned char before = 0;
    if (body.length < 2 || body.start < story->declaration.start || body.start > end ||
        body.length > end - body.start || end > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_source_copy(source, revision, body.start, 1, &ends[0]));
    TRY(litryn_source_copy(source, revision, body.start + body.length - 1, 1, &ends[1]));
    TRY(litryn_source_copy(source, revision, body.start + body.length - 2, 1, &before));
    if (ends[0] != '{' || ends[1] != '}')
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const bool spaced = before == '{' || before == ' ' || before == '\t' || before == '\n';
    static const char *const whiches[] = {"", ", which: first", ", which: last"};
    static const char *const shows[] = {"", ", show: number", ", show: title",
                                        ", show: label-title"};
    char kind[24] = "\\heading";
    if (level)
    {
        snprintf(kind, sizeof(kind), "\\heading(level: %u)", level);
    }
    const int n = field == 1 ? snprintf(bytes, capacity, "%s\\page-count", spaced ? "" : " ")
                             : snprintf(bytes, capacity, "%s\\ref(%s%s%s)", spaced ? "" : " ", kind,
                                        whiches[which], shows[show]);
    if (n < 0 || (size_t)n >= capacity)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = (litryn_source_edit){
        .start = body.start + body.length - 1, .insert = bytes, .insert_length = (size_t)n};
    return LITRYN_OK;
}

litryn_result litryn_publish_object_plan_add(litryn_source_edit *edits, size_t *count,
                                             size_t capacity, litryn_authored_origin origin,
                                             const char *bytes, size_t length)
{
    if (*count == capacity)
    {
        return LITRYN_ERROR_LIMIT;
    }
    size_t at = *count;
    while (at && edits[at - 1].start > origin.start)
    {
        edits[at] = edits[at - 1];
        --at;
    }
    edits[at] = (litryn_source_edit){.start = origin.start,
                                     .delete_length = origin.length,
                                     .insert = bytes,
                                     .insert_length = length};
    ++*count;
    return LITRYN_OK;
}

litryn_result litryn_publish_object_plan_finish(const litryn_source *source,
                                                litryn_source_edit *edits, size_t count,
                                                char *bytes, size_t capacity)
{
    size_t total = 0;
    for (size_t i = 0; i < count; ++i)
    {
        if (edits[i].insert_length > capacity - total)
        {
            return LITRYN_ERROR_LIMIT;
        }
        total += edits[i].insert_length;
    }
    TRY(litryn_publish_mutation_size(source, edits, count));
    total = 0;
    for (size_t i = 0; i < count; ++i)
    {
        if (edits[i].insert_length)
        {
            memcpy(bytes + total, edits[i].insert, edits[i].insert_length);
            edits[i].insert = bytes + total;
            total += edits[i].insert_length;
        }
    }
    return LITRYN_OK;
}

/* Moving an object to another page moves its declaration, with the planned value edits
 * applied, to the end of the target's body: one removal and one insertion. Comments inside
 * it move with it. */
static litryn_result object_relocation(const litryn_publishing *p,
                                       litryn_authored_origin declaration, size_t current_page,
                                       size_t target_page, litryn_source_edit *edits, size_t *count,
                                       size_t capacity, litryn_vector *placed)
{
    if (current_page == target_page)
    {
        return LITRYN_OK;
    }
    /* The declaration as the planned edits leave it, whole: its bytes and what they insert. */
    const size_t end = declaration.start + declaration.length;
    size_t room = declaration.length;
    for (size_t i = 0; i < *count; ++i)
    {
        if (edits[i].insert_length > SIZE_MAX - room)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        room += edits[i].insert_length;
    }
    char *moved = NULL;
    TRY(litryn_allocate(p->allocator, room ? room : 1, 1, (void **)&moved));
    size_t used = 0;
    size_t at = declaration.start;
    size_t kept = 0;
    litryn_source_edit outside[14];
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && i < *count; ++i)
    {
        const litryn_source_edit *edit = edits + i;
        if (edit->start < declaration.start || edit->start >= end)
        {
            outside[kept++] = *edit;
            continue;
        }
        if (edit->start < at || edit->delete_length > end - edit->start)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT; /* Planned edits are ordered, within it. */
            break;
        }
        const size_t gap = edit->start - at;
        r = litryn_source_copy(p->source, p->revision, at, gap, moved + used);
        used += gap;
        if (edit->insert_length)
        {
            memcpy(moved + used, edit->insert, edit->insert_length);
            used += edit->insert_length;
        }
        at = edit->start + edit->delete_length;
    }
    r = r == LITRYN_OK ? litryn_source_copy(p->source, p->revision, at, end - at, moved + used) : r;
    used += end - at;
    litryn_authored_origin gone;
    r = r == LITRYN_OK ? litryn_publish_removal(p->source, p->revision, declaration, &gone) : r;
    litryn_authored_origin origin = {0};
    r = r == LITRYN_OK
            ? litryn_publish_object_insertion(p, target_page, moved, used, placed, &origin.start)
            : r;
    litryn_deallocate(p->allocator, moved, room ? room : 1, 1);
    TRY(r);
    *count = 0;
    for (size_t i = 0; i < kept; ++i)
    {
        const litryn_authored_origin span = {.start = outside[i].start,
                                             .length = outside[i].delete_length};
        TRY(litryn_publish_object_plan_add(edits, count, capacity, span, outside[i].insert,
                                           outside[i].insert_length));
    }
    TRY(litryn_publish_object_plan_add(edits, count, capacity, gone, NULL, 0));
    return litryn_publish_object_plan_add(edits, count, capacity, origin, placed->data,
                                          placed->length);
}

/* The colour of a shape whose paint is written nowhere: a box's, path's or outline's `fill:`, a
 * line's `stroke:` with the width asked when that changed (`widened`), or the paint its stroke
 * record lacks. `color` is the colour and `width` the line's width asked; the edit's bytes stand in
 * `scratch`. */
static litryn_result unpainted_color(const litryn_source *source, litryn_u64 revision,
                                     const litryn_publishing_graphic *g, bool line, bool widened,
                                     const char *color, const char *width, bool compact,
                                     char *scratch, size_t size,
                                     litryn_publishing_graphic_plan *plan)
{
    const litryn_authored_origin stroke = g->stroke_value;
    char spelled[256];
    int n;
    if (line && stroke.length)
    {
        TRY(litryn_publish_no_comment(source, revision, stroke));
        n = snprintf(scratch, size, compact ? "paint:%s," : "paint: %s, ", color);
        return n < 0 || (size_t)n >= size
                   ? LITRYN_ERROR_LIMIT
                   : litryn_publish_object_plan_add(
                         plan->edits, &plan->count, 12,
                         (litryn_authored_origin){.start = stroke.start + 1}, scratch, (size_t)n);
    }
    n = line && widened
            ? snprintf(spelled, sizeof(spelled),
                       compact ? "(paint:%s,width:%s)" : "(paint: %s, width: %s)", color, width)
            : snprintf(spelled, sizeof(spelled), "%s", color);
    if (n < 0 || (size_t)n >= sizeof(spelled))
    {
        return LITRYN_ERROR_LIMIT;
    }
    return litryn_publish_box_option(source, revision, g->whole, line ? "stroke" : "fill",
                                     (litryn_authored_origin){0}, spelled, false, compact, scratch,
                                     size, plan);
}

/* How `lengths`, a call's, are written, `count` of them at least its x, y, width and height (or a
 * line's run): `units` takes each one's unit, and as `given` they settle there from `before`, its
 * lengths now (NULL for a new call), whose values stand at `origins` in `list`. */
static litryn_result settled_lengths(const litryn_source *source, litryn_u64 revision,
                                     litryn_form_given given, bool run,
                                     const litryn_quantity_length *before,
                                     const litryn_authored_origin *origins,
                                     litryn_authored_origin list, litryn_quantity_length *lengths,
                                     unsigned *units, size_t count)
{
    for (size_t i = 0; i < count; ++i)
    {
        units[i] = before ? litryn_form_unit(source, revision, origins[i], list)
                          : litryn_form_new_unit(given);
    }
    litryn_form_box box = {.given = given, .run = run};
    for (size_t i = 0; i < 4; ++i)
    {
        box.before[i] = before ? before + i : NULL;
        box.units[i] = units[i];
    }
    return litryn_form_settle_box(&box, lengths);
}

/* `placed` takes the one insertion an edit makes, as long as its indentation needs; the plan
 * points into it until it is copied into `bytes`. */
static litryn_result graphic_edit(const litryn_publishing *p, const litryn_source *source,
                                  litryn_source_id id, litryn_u64 revision,
                                  litryn_publishing_graphic_operation operation,
                                  const litryn_publishing_graphic *request, char *bytes,
                                  size_t capacity, litryn_publishing_graphic_plan *out,
                                  bool compact, litryn_form_given given, litryn_vector *placed,
                                  const litryn_publishing_graphic *free)
{
    if (!litryn_publish_mutation_source(p, source, id, revision) || !request || !bytes || !out ||
        operation > LITRYN_PUBLISHING_GRAPHIC_UPDATE ||
        operation < LITRYN_PUBLISHING_GRAPHIC_CREATE ||
        (free && operation != LITRYN_PUBLISHING_GRAPHIC_UPDATE))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Its id and page as asked for, no name ("" or NULL) read as empty. */
    litryn_publishing_graphic named = *request;
    named.id = named.id ? named.id : "";
    named.page_id = named.page_id ? named.page_id : "";
    request = &named;
    /* A new shape is created with an empty key, an existing one has its own. */
    /* A free shape in text (free_graphic_move) is the one spelled where it stands, its origins
     * there: no id and no page of its own. */
    const bool create = operation == LITRYN_PUBLISHING_GRAPHIC_CREATE;
    if ((!free && create == (request->id[0] != 0)) ||
        (create && (request->rgb[0] || request->rgb[1] || request->rgb[2])))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t at =
        create || free ? SIZE_MAX
                       : litryn_publish_leaf_named(p, LITRYN_PUBLISHING_NODE_GRAPHIC, request->id);
    const litryn_publishing_graphic *graphics = p->graphics.data;
    const litryn_publishing_graphic *current = free ? free : at == SIZE_MAX ? NULL : graphics + at;
    compact = current ? litryn_form_compact(source, revision, current->whole, compact) : compact;
    const litryn_publishing_line_ends *const ends =
        current && current->ends
            ? (const litryn_publishing_line_ends *)p->line_ends.data + current->ends - 1
            : NULL;
    for (size_t i = 0; ends && i < 4; ++i)
    {
        if (ends->end[i / 2].object[0] && !same_length(request->lengths[i], current->lengths[i]))
        {
            return LITRYN_ERROR_RELATIONSHIP; /* The object that end goes to places it. */
        }
    }
    for (size_t i = 0; current && current->area && i < 4; ++i)
    {
        if (!same_length(request->lengths[i], current->lengths[i]))
        {
            return LITRYN_ERROR_RELATIONSHIP; /* Its geometry is its page's box (`area:`). */
        }
    }
    if (create == (current != NULL) ||
        (current && ((const litryn_publishing_node *)p->nodes.data)[current->node]
                        .whole.source_entry)) /* Another file of the book's: edited there. */
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (current &&
        litryn_publish_effect_of(p, (const litryn_publishing_node *)p->nodes.data + current->node)
            ->arranged &&
        (!same_length(request->lengths[0], current->lengths[0]) ||
         !same_length(request->lengths[1], current->lengths[1])))
    {
        return LITRYN_ERROR_RELATIONSHIP; /* Its place is its group's arrangement. */
    }
    if ((!free && !litryn_publish_mutation_page(p, request->page_id)) ||
        (current && current->kind != request->kind) || request->kind == LITRYN_PUBLISHING_PATH)
    {
        /* A path's outline is its source's segments: it moves with the page tree's translate. */
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const bool line = request->kind == LITRYN_PUBLISHING_LINE;
    unsigned units[5];
    TRY(settled_lengths(source, revision, given, line && !free, current ? current->lengths : NULL,
                        current ? current->origins : NULL,
                        current ? current->whole : (litryn_authored_origin){0}, named.lengths,
                        units, 5));
    /* What the request asks for: its geometry, and a line's stroke at its width. */
    litryn_publishing_graphic asked = *request;
    asked.shape = SIZE_MAX;
    asked.paints = line ? LITRYN_PUBLISHING_STROKED : 0u;
    TRY(litryn_publish_graphic_geometry(&asked));
    const size_t target_page =
        free ? current->page : litryn_publish_page_index(p, request->page_id);

    litryn_publishing_graphic_plan plan = {0};
    char encoded[5][128];
    char color[LITRYN_COLOR_SPELLED];
    char record[1024];
    char added[300] = {0};
    char listed[sizeof(added) + 4 + LITRYN_FORM_AFTER_SIZE];
    size_t added_length = 0;
    char stroke_tail[160];
    char scratch[512];
    const size_t lengths = line ? 5 : 4;
    const bool shaped = current && current->shape != SIZE_MAX;
    /* A colour for a shape whose paint is written nowhere, its defaults drawing it: its `fill:`,
     * or a line's `stroke:`, is written. */
    const bool recolors = current && memcmp(request->rgb, current->rgb, sizeof(request->rgb)) != 0;
    const bool paints = recolors && !current->color_value.length &&
                        !(current->styled_options & LITRYN_PUBLISHING_STYLED) &&
                        !(line && parts_of(p, current).line->named);
    if (current && target_page != current->page &&
        !litryn_affine_is_identity(
            &((const litryn_publishing_node *)p->nodes.data)[current->node].world))
    {
        /* Page coordinates and the group's differ: Layers moves it within its own space. */
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_color_spell((litryn_u32)(request->rgb[0] << 16 | request->rgb[1] << 8 | request->rgb[2]),
                       color);
    if (recolors && !paints)
    {
        TRY(litryn_publish_no_comment(source, revision, current->color_value));
        if (!current->color_value.length || !current->rgb_written)
        {
            return LITRYN_ERROR_RELATIONSHIP; /* A name, a grey, a tint: it is its value's. */
        }
    }
    bool recolored = !recolors || paints;
    for (size_t i = 0; i < 5; ++i)
    {
        if ((i == 4 && lengths == 4) || (shaped && i >= 2))
        {
            continue;
        }
        bool equal = false;
        litryn_authored_origin origin = {0};
        const litryn_quantity_length value = request->lengths[i];
        TRY(litryn_form_length(
            encoded[i], sizeof(encoded[i]), value,
            given == LITRYN_FORM_EXACT ? LITRYN_PUBLISHING_UNIT_DERIVED : units[i], units[i]));
        if (current)
        {
            TRY(litryn_quantity_equal(
                (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = value},
                (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = current->lengths[i]},
                &equal));
            origin = current->origins[i];
        }
        if (current && !equal)
        {
            comment_scan scan = {0};
            TRY(litryn_source_visit(source, revision, origin.start, origin.length,
                                    litryn_publish_scan_comment, &scan));
            if (scan.found)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            if (litryn_publishing_reads_value(p, origin))
            {
                return LITRYN_ERROR_RELATIONSHIP;
            }
            if (!origin.length && i == 4)
            {
                /* A line's width written nowhere: its stroke gains one (LANGUAGE §5). */
                const litryn_authored_origin paint = current->color_value;
                const litryn_authored_origin stroke = current->stroke_value;
                if (!stroke.length && paints)
                {
                    continue; /* Written with its paint (unpainted_color). */
                }
                if (!stroke.length)
                {
                    const int more = snprintf(
                        added + added_length, sizeof(added) - added_length,
                        compact ? "stroke:(width:%s)," : "stroke: (width: %s), ", encoded[4]);
                    if (more < 0 || (size_t)more >= sizeof(added) - added_length)
                    {
                        return LITRYN_ERROR_LIMIT;
                    }
                    added_length += (size_t)more;
                    continue;
                }
                if (!paint.length)
                {
                    return LITRYN_ERROR_RELATIONSHIP; /* A record with neither part. */
                }
                const bool bare = paint.start == stroke.start && paint.length == stroke.length;
                if (bare && !recolored)
                {
                    /* The bare colour and the width asked become one record. */
                    const int whole =
                        snprintf(scratch, sizeof(scratch),
                                 compact ? "(paint:%s,width:%s)" : "(paint: %s, width: %s)", color,
                                 encoded[4]);
                    if (whole < 0 || (size_t)whole >= sizeof(scratch))
                    {
                        return LITRYN_ERROR_LIMIT;
                    }
                    recolored = true;
                    TRY(litryn_publish_object_plan_add(plan.edits, &plan.count, 12, paint, scratch,
                                                       (size_t)whole));
                    continue;
                }
                const int tail = snprintf(stroke_tail, sizeof(stroke_tail),
                                          compact ? ",width:%s%s" : ", width: %s%s", encoded[4],
                                          bare ? ")" : "");
                if (tail < 0 || (size_t)tail >= sizeof(stroke_tail))
                {
                    return LITRYN_ERROR_LIMIT;
                }
                if (bare)
                {
                    /* A bare paint becomes the record's paint. */
                    const char *prefix = compact ? "(paint:" : "(paint: ";
                    TRY(litryn_publish_object_plan_add(
                        plan.edits, &plan.count, 12, (litryn_authored_origin){.start = paint.start},
                        prefix, strlen(prefix)));
                }
                TRY(litryn_publish_object_plan_add(
                    plan.edits, &plan.count, 12,
                    (litryn_authored_origin){.start = paint.start + paint.length}, stroke_tail,
                    (size_t)tail));
                continue;
            }
            if (!origin.length && i < 2)
            {
                /* A painted shape's omitted origin: a new field, first in the list. */
                const int more = snprintf(added + added_length, sizeof(added) - added_length,
                                          "%s%s%s%s", i ? "y" : "x", litryn_form_colon(compact),
                                          encoded[i], litryn_form_comma(compact));
                if (more < 0 || (size_t)more >= sizeof(added) - added_length)
                {
                    return LITRYN_ERROR_LIMIT;
                }
                added_length += (size_t)more;
                continue;
            }
            TRY(litryn_publish_object_plan_add(plan.edits, &plan.count, 12, origin, encoded[i],
                                               strlen(encoded[i])));
        }
    }
    if (!recolored)
    {
        TRY(litryn_publish_object_plan_add(plan.edits, &plan.count, 12, current->color_value, color,
                                           strlen(color)));
    }
    if (paints)
    {
        if (added_length && !current->whole.length)
        {
            return LITRYN_ERROR_RELATIONSHIP; /* Two options for a shape that has no list. */
        }
        TRY(unpainted_color(source, revision, current, line,
                            !same_length(request->lengths[4], current->lengths[4]), color,
                            encoded[4], compact, scratch, sizeof(scratch), &plan));
    }
    if (added_length)
    {
        /* Each added option ends with its separator, the last with what its place asks. */
        litryn_form_place place;
        TRY(litryn_publish_next_option(source, revision, current->whole, compact, &place));
        added_length -= strlen(litryn_form_comma(compact));
        const int n = snprintf(listed, sizeof(listed), "%s%.*s%s", place.before, (int)added_length,
                               added, place.after);
        if (n < 0 || (size_t)n >= sizeof(listed))
        {
            return LITRYN_ERROR_LIMIT;
        }
        TRY(litryn_publish_object_plan_add(plan.edits, &plan.count, 12,
                                           (litryn_authored_origin){.start = place.start}, listed,
                                           (size_t)n));
    }
    if (current && !free)
    {
        TRY(object_relocation(p, current->declaration, current->page, target_page, plan.edits,
                              &plan.count, 12, placed));
    }
    else if (!current)
    {
        /* Drawn unpainted, as their defaults draw them: `\\rectangle` and `\\ellipse` with
         * their black outline, a line with its black stroke, at its width when not 1pt. */
        const char *eol = litryn_form_line_ending(p->source, p->revision);
        const litryn_quantity_length point = {
            .absolute = {1, LITRYN_PUBLISHING_STROKE_WIDTH_DENOMINATOR, false},
            .em = {0, 1, false}};
        char stroke[192] = {0};
        int n = 0;
        if (line && !same_length(request->lengths[4], point))
        {
            n = snprintf(stroke, sizeof(stroke), ",%s  stroke: (width: %s)", eol, encoded[4]);
        }
        if (n < 0 || (size_t)n >= sizeof(stroke))
        {
            return LITRYN_ERROR_LIMIT;
        }
        n = line ? snprintf(record, sizeof(record),
                            "\\line(%s  x: %s, y: %s, to: (x: %s, y: %s)%s%s)", eol, encoded[0],
                            encoded[1], encoded[2], encoded[3], stroke, eol)
                 : snprintf(record, sizeof(record),
                            "\\%s(%s  x: %s, y: %s, width: %s, height: %s%s)",
                            request->kind == LITRYN_PUBLISHING_ELLIPSE ? "ellipse" : "rectangle",
                            eol, encoded[0], encoded[1], encoded[2], encoded[3], eol);
        if (n < 0 || (size_t)n >= sizeof(record))
        {
            return LITRYN_ERROR_LIMIT;
        }
        size_t generated_length = (size_t)n;
        if (compact)
        {
            TRY(litryn_publish_format_generated_options(
                p->allocator, record, generated_length, sizeof(record),
                litryn_form_line_ending(p->source, p->revision), true, &generated_length));
        }
        litryn_authored_origin origin = {0};
        TRY(litryn_publish_object_insertion(p, target_page, record, generated_length, placed,
                                            &origin.start));
        TRY(litryn_publish_object_plan_add(plan.edits, &plan.count, 12, origin, placed->data,
                                           placed->length));
    }

    TRY(litryn_publish_object_plan_finish(source, plan.edits, plan.count, bytes, capacity));
    *out = plan;
    return LITRYN_OK;
}

litryn_result litryn_publishing_graphic_edit(const litryn_publishing *p,
                                             const litryn_source *source, litryn_source_id id,
                                             litryn_u64 revision,
                                             litryn_publishing_graphic_operation operation,
                                             const litryn_publishing_graphic *request, char *bytes,
                                             size_t capacity, litryn_publishing_graphic_plan *out,
                                             bool compact, litryn_form_given given)
{
    if (!p)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_vector placed;
    TRY(litryn_vector_init(&placed, p->allocator, 1, 1));
    const litryn_result r = graphic_edit(p, source, id, revision, operation, request, bytes,
                                         capacity, out, compact, given, &placed, NULL);
    litryn_vector_destroy(&placed);
    return r;
}

/* A length's exact inches, worked on as a number (litryn_publish_exact_step): a drawn line's
 * group in text, a free object's drag. */
static litryn_quantity drag_number(litryn_quantity_rational value)
{
    return (litryn_quantity){.kind = LITRYN_QUANTITY_SCALAR, .as.scalar = value};
}

/* A call the editor writes free in text: `\command(`, its subject when it has one (a picture's
 * file), each `name: value` spaced and parted as the one writer of source forms writes options
 * (source_form.h), and `)`, on one line as a call in text is written. Its length in *length; LIMIT
 * when `size` bytes do not hold it. */
static litryn_result free_call(char *out, size_t size, const char *command, const char *subject,
                               const char *const names[], const char *const values[], size_t count,
                               size_t *length)
{
    int n = snprintf(out, size, "\\%s(%s", command, subject);
    size_t used = n < 0 ? SIZE_MAX : (size_t)n;
    for (size_t i = 0; used < size && i < count; ++i)
    {
        n = snprintf(out + used, size - used, "%s%s%s%s",
                     i || subject[0] ? litryn_form_comma(false) : "", names[i],
                     litryn_form_colon(false), values[i]);
        used = n < 0 ? SIZE_MAX : used + (size_t)n;
    }
    n = used < size ? snprintf(out + used, size - used, ")") : -1;
    if (n < 0 || (size_t)n >= size - used)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *length = used + (size_t)n;
    return LITRYN_OK;
}

/* An object's call written into text at `spot`, on a line of its own there when it asks for one,
 * the plan's one edit among `room`, checked and finished into `bytes`, and where the call then
 * starts: where a shape drawn and a picture placed on a paginate's page go (EDITOR_APP "Drawing on
 * a paginate's page"). */
static litryn_result free_insertion(const litryn_publishing *p, const litryn_source *source,
                                    litryn_u64 revision, const litryn_form_spot *spot,
                                    const char *call, size_t length, litryn_source_edit *edits,
                                    size_t *count, size_t room, char *bytes, size_t capacity,
                                    size_t *start)
{
    litryn_vector line;
    size_t lead = 0;
    TRY(litryn_vector_init(&line, p->allocator, 1, 1));
    litryn_result r = spot->own
                          ? litryn_form_line(source, revision, p->allocator, spot->at, spot->at,
                                             spot->deeper, call, length, &line, &lead)
                          : litryn_form_put(&line, call, length);
    r = r == LITRYN_OK ? litryn_publish_object_plan_add(edits, count, room,
                                                        (litryn_authored_origin){.start = spot->at},
                                                        line.data, line.length)
                       : r;
    r = r == LITRYN_OK ? litryn_publish_object_plan_finish(source, edits, *count, bytes, capacity)
                       : r;
    litryn_vector_destroy(&line);
    *start = r == LITRYN_OK ? spot->at + lead : *start;
    return r;
}

/* A new object's offsets from the line the text put there. A drawing settles both edges of the
 * box together, so keep its exact start until then. Other commands give the size separately. */
static litryn_result free_corner(litryn_form_given given, litryn_quantity_length lengths[2])
{
    if (given == LITRYN_FORM_DRAGGED)
    {
        return LITRYN_OK;
    }
    const unsigned unit = litryn_form_new_unit(given);
    TRY(litryn_form_settle(LITRYN_FORM_DRAGGED, unit, NULL, false, &lengths[0]));
    return litryn_form_settle(LITRYN_FORM_DRAGGED, unit, NULL, false, &lengths[1]);
}

/* One side of the group holding a line in text that does not run right of and below its start
 * (LANGUAGE "Anchored objects", 3310), along which the line runs `run`, either sign: its `size`,
 * the run's length or, where the line runs straight along the other side, its stroke's `width`;
 * how far `inside` it the line starts, the run's length when it runs back and half the stroke's
 * width more on a straight side; and how far `before` the corner of the run's box the group
 * starts, that half. When drawing, the group allows whole ruler steps on each side of the line
 * so the stroke itself can stay exactly as given. */
static litryn_result line_side(litryn_quantity_rational run, litryn_quantity_rational width,
                               unsigned ruler, litryn_quantity *size, litryn_quantity *inside,
                               litryn_quantity *before)
{
    const litryn_quantity none = drag_number((litryn_quantity_rational){0, 1, false});
    const litryn_quantity length =
        drag_number((litryn_quantity_rational){run.numerator, run.denominator, false});
    const litryn_quantity stroke = drag_number(width);
    bool straight = false;
    TRY(litryn_publish_exact_less(length, stroke, &straight));
    *before = none;
    *size = length;
    if (straight)
    {
        TRY(litryn_publish_exact_step(stroke, drag_number((litryn_quantity_rational){1, 2, false}),
                                      LITRYN_AUTHORED_OPERATOR_MULTIPLY, before));
        if (ruler != LITRYN_PUBLISHING_UNIT_DERIVED)
        {
            litryn_quantity_length half = {.absolute = before->as.scalar, .em = {0, 1, false}};
            litryn_u64 steps = 0;
            TRY(litryn_form_step_count(ruler, half, true, &steps));
            TRY(litryn_form_steps(ruler, steps, &half));
            *before = drag_number(half.absolute);
        }
        TRY(litryn_publish_exact_step(*before, *before, LITRYN_AUTHORED_OPERATOR_ADD, size));
    }
    return litryn_publish_exact_step(run.negative ? length : none, *before,
                                     LITRYN_AUTHORED_OPERATOR_ADD, inside);
}

litryn_result litryn_publishing_free_graphic(const litryn_publishing *p,
                                             const litryn_source *source, litryn_source_id id,
                                             litryn_u64 revision,
                                             const litryn_publishing_graphic *request,
                                             const litryn_form_spot *spot, char *bytes,
                                             size_t capacity, litryn_publishing_graphic_plan *out,
                                             litryn_form_given given, size_t *start)
{
    if (!p || !litryn_publish_mutation_source(p, source, id, revision) || !request || !spot ||
        !bytes || !out || !start || spot->at > litryn_source_length(source) ||
        (request->kind != LITRYN_PUBLISHING_RECTANGLE &&
         request->kind != LITRYN_PUBLISHING_ELLIPSE && request->kind != LITRYN_PUBLISHING_LINE) ||
        request->rgb[0] || request->rgb[1] || request->rgb[2])
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const bool line = request->kind == LITRYN_PUBLISHING_LINE;
    /* A shape's size, right of and below its top left: a shape in text has its natural size, the
     * far corner of its bounds (LANGUAGE "Anchored objects"). A line's run goes any way but
     * nowhere, its stroke some width. */
    for (size_t i = 0; i < 5; ++i)
    {
        const litryn_quantity_length v = request->lengths[i];
        const bool size = i == 2 || i == 3 ? !line : i == 4 && line;
        if (!litryn_quantity_length_valid(v) || v.em.numerator ||
            (size && (v.absolute.negative || !v.absolute.numerator)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    /* Its box, as drawn, settles with the size of a line's run, which then goes its own way. */
    litryn_quantity_length lengths[5];
    memcpy(lengths, request->lengths, sizeof(lengths));
    lengths[2].absolute.negative = lengths[3].absolute.negative = false;
    TRY(free_corner(given, lengths));
    unsigned units[5];
    TRY(settled_lengths(source, revision, given, line, NULL, NULL, (litryn_authored_origin){0},
                        lengths, units, 5));
    litryn_quantity_rational run[2];
    for (size_t k = 0; k < 2; ++k)
    {
        litryn_quantity_rational *const size = &lengths[k + 2].absolute;
        size->negative = request->lengths[k + 2].absolute.negative && size->numerator;
        run[k] = *size;
    }
    if (line && !run[0].numerator && !run[1].numerator)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    char encoded[5][128];
    for (size_t i = 0; i < 5; ++i)
    {
        TRY(litryn_form_length(encoded[i], sizeof(encoded[i]), lengths[i],
                               LITRYN_PUBLISHING_UNIT_DERIVED, units[i]));
    }
    /* Drawn unpainted, as their defaults draw them (litryn_publishing_graphic_edit): a line at
     * its width when not 1pt. A line's run and stroke are records of their own options. */
    const char *const colon = litryn_form_colon(false);
    char to[300];
    char stroke[160];
    const litryn_quantity_length point = {
        .absolute = {1, LITRYN_PUBLISHING_STROKE_WIDTH_DENOMINATOR, false}, .em = {0, 1, false}};
    const int ran = snprintf(to, sizeof(to), "(x%s%s%sy%s%s)", colon, encoded[2],
                             litryn_form_comma(false), colon, encoded[3]);
    const int stroked = snprintf(stroke, sizeof(stroke), "(width%s%s)", colon, encoded[4]);
    if (ran < 0 || (size_t)ran >= sizeof(to) || stroked < 0 || (size_t)stroked >= sizeof(stroke))
    {
        return LITRYN_ERROR_LIMIT;
    }
    const char *const names[] = {"anchor", "x", "y", line ? "to" : "width",
                                 line ? "stroke" : "height"};
    const char *const values[] = {"free", encoded[0], encoded[1], line ? to : encoded[2],
                                  line ? stroke : encoded[3]};
    const char *const command = line                                         ? "line"
                                : request->kind == LITRYN_PUBLISHING_ELLIPSE ? "ellipse"
                                                                             : "rectangle";
    const size_t stroked_at = line && same_length(request->lengths[4], point) ? 4 : 5;
    char record[1024];
    size_t length = 0;
    if (!line || (!run[0].negative && run[0].numerator && !run[1].negative && run[1].numerator))
    {
        TRY(free_call(record, sizeof(record), command, "", names, values, stroked_at, &length));
    }
    else
    {
        /* Held in a group sized to it, as edits/line_group.ts writes one: the group takes the
         * line's place in the text, the line its look, from where it starts inside the group. */
        litryn_quantity side[6];
        for (size_t k = 0; k < 2; ++k)
        {
            litryn_quantity before;
            const unsigned ruler =
                given == LITRYN_FORM_DRAGGED ? units[k] : LITRYN_PUBLISHING_UNIT_DERIVED;
            TRY(line_side(run[k], lengths[4].absolute, ruler, &side[k + 2], &side[k + 4], &before));
            TRY(litryn_publish_exact_step(drag_number(lengths[k].absolute), before,
                                          LITRYN_AUTHORED_OPERATOR_SUBTRACT, &side[k]));
        }
        char spelled[6][128];
        for (size_t i = 0; i < 6; ++i)
        {
            TRY(litryn_form_length(
                spelled[i], sizeof(spelled[i]),
                (litryn_quantity_length){.absolute = side[i].as.scalar, .em = {0, 1, false}},
                LITRYN_PUBLISHING_UNIT_DERIVED, units[0]));
        }
        const char *const group_names[] = {"anchor", "x", "y", "width", "height"};
        const char *const group_values[] = {"free", spelled[0], spelled[1], spelled[2], spelled[3]};
        /* Its stroke first, when written, and then its place, as a line turned so is written. */
        const size_t plain = stroked_at == 4;
        const char *const line_names[] = {"stroke", "x", "y", "to"};
        const char *const line_values[] = {stroke, spelled[4], spelled[5], to};
        size_t inner = 0;
        TRY(free_call(record, sizeof(record), "group", "", group_names, group_values, 5, &length));
        if (length + 1 >= sizeof(record))
        {
            return LITRYN_ERROR_LIMIT;
        }
        record[length++] = '{';
        TRY(free_call(record + length, sizeof(record) - length, "line", "", line_names + plain,
                      line_values + plain, 4 - plain, &inner));
        length += inner;
        if (length + 1 >= sizeof(record))
        {
            return LITRYN_ERROR_LIMIT;
        }
        record[length++] = '}';
    }
    litryn_publishing_graphic_plan plan = {0};
    TRY(free_insertion(p, source, revision, spot, record, length, plan.edits, &plan.count, 12,
                       bytes, capacity, start));
    *out = plan;
    return LITRYN_OK;
}

/* `origin` moved `shift` bytes on, an empty one kept empty. */
static litryn_authored_origin shifted(litryn_authored_origin origin, size_t from, size_t to)
{
    if (origin.length || origin.start)
    {
        origin.start = origin.start - from + to;
    }
    return origin;
}

/* A free object's grip is a displacement in inches. Work on the exact absolute
 * coefficients, including the scale and the projection of a line's endpoint.
 * Only the final positions and sizes are lengths again. */
static litryn_result drag_dot(const litryn_quantity a[2], const litryn_quantity b[2],
                              litryn_quantity *out)
{
    litryn_quantity x;
    litryn_quantity y;
    TRY(litryn_publish_exact_step(a[0], b[0], LITRYN_AUTHORED_OPERATOR_MULTIPLY, &x));
    TRY(litryn_publish_exact_step(a[1], b[1], LITRYN_AUTHORED_OPERATOR_MULTIPLY, &y));
    return litryn_publish_exact_step(x, y, LITRYN_AUTHORED_OPERATOR_ADD, out);
}

/* Shift constrains a line's endpoint along the original line. */
static litryn_result drag_along(const litryn_quantity size[2], litryn_quantity delta[2])
{
    litryn_quantity dot;
    litryn_quantity square;
    litryn_quantity factor;
    TRY(drag_dot(delta, size, &dot));
    TRY(drag_dot(size, size, &square));
    TRY(litryn_publish_exact_step(dot, square, LITRYN_AUTHORED_OPERATOR_DIVIDE, &factor));
    for (size_t k = 0; k < 2; ++k)
    {
        TRY(litryn_publish_exact_step(size[k], factor, LITRYN_AUTHORED_OPERATOR_MULTIPLY,
                                      &delta[k]));
    }
    return LITRYN_OK;
}

/* The larger scale of the held axes, applied to both axes. Preserve each
 * crossing, so a box dragged through its opposite side still lands there. */
static litryn_result drag_proportions(const unsigned side[2], const litryn_quantity size[2],
                                      litryn_quantity extent[2])
{
    litryn_quantity factor = drag_number((litryn_quantity_rational){0, 1, false});
    for (size_t k = 0; k < 2; ++k)
    {
        if (side[k])
        {
            litryn_quantity scale;
            TRY(litryn_publish_exact_step(extent[k], size[k], LITRYN_AUTHORED_OPERATOR_DIVIDE,
                                          &scale));
            scale.as.scalar.negative = false;
            litryn_quantity_order order;
            TRY(litryn_quantity_compare(factor, scale, &order));
            if (order.outcome != LITRYN_QUANTITY_EVALUATED)
            {
                return LITRYN_ERROR_LIMIT;
            }
            if (order.order < 0)
            {
                factor = scale;
            }
        }
    }
    for (size_t k = 0; k < 2; ++k)
    {
        const bool reversed = extent[k].as.scalar.negative;
        TRY(litryn_publish_exact_step(size[k], factor, LITRYN_AUTHORED_OPERATOR_MULTIPLY,
                                      &extent[k]));
        extent[k].as.scalar.negative = reversed;
    }
    return LITRYN_OK;
}

litryn_result litryn_publishing_free_drag(size_t grip, litryn_publishing_free_kind kind,
                                          const litryn_quantity_length delta[2],
                                          litryn_quantity_length box[4])
{
    const unsigned side[2] = {(unsigned)(grip & 3u), (unsigned)((grip >> 2) & 3u)};
    const bool centered = (grip & 16u) != 0;
    const bool proportional = (grip & 32u) != 0;
    const bool line = kind == LITRYN_PUBLISHING_FREE_LINE;
    if (!box || !delta || grip > 63 || side[0] == 3 || side[1] == 3 || (grip && !(grip & 15u)) ||
        (line && side[0] != side[1]) ||
        (!line && kind != LITRYN_PUBLISHING_FREE_SCALE && kind != LITRYN_PUBLISHING_FREE_BOX))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_quantity step[2];
    litryn_quantity size[2];
    litryn_quantity extent[2];
    for (size_t k = 0; k < 2; ++k)
    {
        if (!litryn_quantity_length_valid(box[k]) || box[k].em.numerator ||
            !litryn_quantity_length_valid(delta[k]) || delta[k].em.numerator ||
            (grip && !side[k] && delta[k].absolute.numerator))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        step[k] = drag_number(delta[k].absolute);
        if (grip)
        {
            const litryn_quantity_length s = box[k + 2];
            if (!litryn_quantity_length_valid(s) || s.em.numerator || s.absolute.negative ||
                !s.absolute.numerator)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            size[k] = drag_number(s.absolute);
        }
    }
    if (line && proportional)
    {
        TRY(drag_along(size, step));
    }
    for (size_t k = 0; grip && k < 2; ++k)
    {
        if (centered)
        {
            TRY(litryn_publish_exact_step(step[k], step[k], LITRYN_AUTHORED_OPERATOR_ADD,
                                          &step[k]));
        }
        const litryn_authored_operator op =
            side[k] == 1 ? LITRYN_AUTHORED_OPERATOR_SUBTRACT : LITRYN_AUTHORED_OPERATOR_ADD;
        TRY(litryn_publish_exact_step(size[k], step[k], op, &extent[k]));
        if (!extent[k].as.scalar.numerator || (line && extent[k].as.scalar.negative))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (grip && !line && (proportional || kind == LITRYN_PUBLISHING_FREE_SCALE))
    {
        TRY(drag_proportions(side, size, extent));
    }
    litryn_quantity position[2];
    for (size_t k = 0; k < 2; ++k)
    {
        const litryn_quantity start = drag_number(box[k].absolute);
        if (!grip)
        {
            TRY(litryn_publish_exact_step(start, step[k], LITRYN_AUTHORED_OPERATOR_ADD,
                                          &position[k]));
            continue;
        }
        const bool reversed = extent[k].as.scalar.negative;
        extent[k].as.scalar.negative = false;
        /* An unheld axis keeps its center. Otherwise the opposite edge stays
         * fixed, even when it becomes the other side of the new box. */
        if (centered || !side[k] || (side[k] == 1 && !reversed))
        {
            litryn_quantity change;
            TRY(litryn_publish_exact_step(size[k], extent[k], LITRYN_AUTHORED_OPERATOR_SUBTRACT,
                                          &change));
            if (centered || !side[k])
            {
                const litryn_quantity half = drag_number((litryn_quantity_rational){1, 2, false});
                TRY(litryn_publish_exact_step(change, half, LITRYN_AUTHORED_OPERATOR_MULTIPLY,
                                              &change));
            }
            TRY(litryn_publish_exact_step(start, change, LITRYN_AUTHORED_OPERATOR_ADD,
                                          &position[k]));
        }
        else if (reversed)
        {
            TRY(litryn_publish_exact_step(start, side[k] == 1 ? size[k] : extent[k],
                                          side[k] == 1 ? LITRYN_AUTHORED_OPERATOR_ADD
                                                       : LITRYN_AUTHORED_OPERATOR_SUBTRACT,
                                          &position[k]));
        }
        else
        {
            position[k] = start;
        }
    }
    for (size_t k = 0; k < 2; ++k)
    {
        box[k].absolute = position[k].as.scalar;
        if (grip)
        {
            box[k + 2].absolute = extent[k].as.scalar;
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_publishing_free_graphic_move(
    const litryn_publishing *p, const litryn_source *source, litryn_source_id id,
    litryn_u64 revision, size_t at, const litryn_authored_origin place_origins[2],
    const litryn_quantity_length place[2], const litryn_quantity_length delta[2], size_t grip,
    char *bytes, size_t capacity, litryn_publishing_graphic_plan *out, litryn_form_given given)
{
    if (!p || !litryn_publish_mutation_source(p, source, id, revision) || !place_origins ||
        !place || !delta || !bytes || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* The drawn shape spelled at `at`: shapes spelled alike share one artwork
     * (litryn_publish_draw_site), whose origins are its first spelling's, the same bytes on from
     * each. */
    const size_t limit = litryn_source_length(source);
    const litryn_publishing_owner *owners = p->owners.data;
    const litryn_publishing_node *nodes = p->nodes.data;
    const litryn_publishing_graphic *graphics = p->graphics.data;
    const litryn_publishing_graphic *shape = NULL;
    size_t from = 0;
    for (size_t i = 0; i < p->owners.length && !shape; ++i)
    {
        const litryn_publishing_owner *o = &owners[i];
        const litryn_authored_origin whole = o->whole;
        if (!o->drawn[0] || o->called || whole.source_entry || !whole.length ||
            o->end != o->first + 1 || o->first >= p->nodes.length ||
            nodes[o->first].kind != LITRYN_PUBLISHING_NODE_GRAPHIC ||
            nodes[o->first].object >= p->graphics.length || whole.length > limit ||
            at > limit - whole.length || whole.start > limit - whole.length)
        {
            continue;
        }
        bool same = true;
        for (size_t k = 0; k < whole.length && same; ++k)
        {
            char a = 0;
            char b = 0;
            TRY(litryn_publish_source_byte(source, revision, whole.start + k, &a));
            TRY(litryn_publish_source_byte(source, revision, at + k, &b));
            same = a == b;
        }
        if (same)
        {
            shape = &graphics[nodes[o->first].object];
            from = whole.start;
        }
    }
    if (!shape || shape->kind == LITRYN_PUBLISHING_PATH || shape->shape != SIZE_MAX)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_graphic here = *shape;
    here.whole = shifted(here.whole, from, at);
    here.declaration = shifted(here.declaration, from, at);
    here.color_value = shifted(here.color_value, from, at);
    here.stroke_value = shifted(here.stroke_value, from, at);
    for (size_t i = 0; i < 5; ++i)
    {
        here.origins[i] = shifted(here.origins[i], from, at);
    }
    for (size_t k = 0; k < 2; ++k)
    {
        const litryn_authored_origin o = place_origins[k];
        if (o.source_entry || (o.length && (o.start <= at || o.start - at >= here.whole.length ||
                                            o.length > here.whole.length - (o.start - at))))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        here.origins[k] = o;
        here.lengths[k] = place[k];
    }
    litryn_publishing_graphic request = here;
    request.id = "";
    request.page_id = "";
    const litryn_publishing_free_kind kind = shape->kind == LITRYN_PUBLISHING_LINE
                                                 ? LITRYN_PUBLISHING_FREE_LINE
                                                 : LITRYN_PUBLISHING_FREE_BOX;
    TRY(litryn_publishing_free_drag(grip, kind, delta, request.lengths));
    litryn_vector placed;
    TRY(litryn_vector_init(&placed, p->allocator, 1, 1));
    const litryn_result r =
        graphic_edit(p, source, id, revision, LITRYN_PUBLISHING_GRAPHIC_UPDATE, &request, bytes,
                     capacity, out, false, given, &placed, &here);
    litryn_vector_destroy(&placed);
    return r;
}

/* One named field of a declaration: replace its value, delete its binding (text NULL), or add it
 * to `missing`, spelled at the record's start. A comment in anything replaced refuses. */
litryn_result litryn_publish_source_byte(const litryn_source *source, litryn_u64 revision,
                                         size_t at, char *out)
{
    return litryn_source_copy(source, revision, at, 1, out);
}

bool litryn_publish_source_space(char byte)
{
    return byte == ' ' || byte == '\t' || byte == '\r' || byte == '\n';
}

/* A binding and one separating comma: the one before it, or for a first binding the one after and
 * the space to the next. One written on its list's opening line takes the one space an editor adds
 * it with (litryn_publish_option_add), so that taken out it leaves the bytes it was added to. */
litryn_result litryn_publish_binding_removal(const litryn_source *source, litryn_u64 revision,
                                             litryn_authored_origin binding,
                                             litryn_authored_origin *out)
{
    size_t start = binding.start;
    char byte = 0;
    while (start)
    {
        TRY(litryn_publish_source_byte(source, revision, start - 1, &byte));
        if (!litryn_publish_source_space(byte))
        {
            break;
        }
        --start;
    }
    if (start && byte == ',')
    {
        *out = (litryn_authored_origin){.start = start - 1,
                                        .length = binding.start + binding.length - start + 1};
        return LITRYN_OK;
    }
    size_t end = binding.start + binding.length;
    const size_t limit = litryn_source_length(source);
    while (end < limit)
    {
        TRY(litryn_publish_source_byte(source, revision, end, &byte));
        if (!litryn_publish_source_space(byte))
        {
            break;
        }
        ++end;
    }
    if (end == limit || byte != ',')
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    ++end;
    const bool opening = start == binding.start;
    while (end < limit)
    {
        TRY(litryn_publish_source_byte(source, revision, end, &byte));
        if (!litryn_publish_source_space(byte) || (opening && byte != ' '))
        {
            break;
        }
        ++end;
        if (opening)
        {
            break;
        }
    }
    *out = (litryn_authored_origin){.start = binding.start, .length = end - binding.start};
    return LITRYN_OK;
}

/* A declaration's option removed (`\\paginate(column-balance: true){…}`): as
 * litryn_publish_binding_removal, and where it is the list's one option, the list goes with it, as
 * its body or line end ends the name. Only a declaration's own list: a record's one field or an
 * inline call's options keep litryn_publish_binding_removal's refusal. */
litryn_result litryn_publish_option_removal(const litryn_source *source, litryn_u64 revision,
                                            litryn_authored_origin binding,
                                            litryn_authored_origin *out)
{
    if (litryn_publish_binding_removal(source, revision, binding, out) == LITRYN_OK)
    {
        return LITRYN_OK;
    }
    size_t start = binding.start;
    char byte = 0;
    while (start)
    {
        TRY(litryn_publish_source_byte(source, revision, start - 1, &byte));
        if (!litryn_publish_source_space(byte))
        {
            break;
        }
        --start;
    }
    if (!start || byte != '(')
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t end = binding.start + binding.length;
    const size_t limit = litryn_source_length(source);
    for (; end < limit; ++end)
    {
        TRY(litryn_publish_source_byte(source, revision, end, &byte));
        if (!litryn_publish_source_space(byte))
        {
            break;
        }
    }
    if (end == limit || byte != ')')
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_authored_origin){.start = start - 1, .length = end + 1 - (start - 1)};
    return LITRYN_OK;
}

typedef struct field_change
{
    const litryn_publishing *graph;
    const litryn_source *source;
    litryn_u64 revision;
    litryn_source_edit *edits;
    size_t *count, capacity;
    char *missing;
    size_t *missing_length, missing_capacity;
    bool compact; /* The transaction's generated-source format, for an inserted field. */
} field_change;

static litryn_result change_field(const field_change *f, const char *field,
                                  litryn_authored_origin value, litryn_authored_origin binding,
                                  const char *text)
{
    const litryn_authored_origin scope = text ? value : binding;
    if (scope.length)
    {
        comment_scan scan = {0};
        TRY(litryn_source_visit(f->source, f->revision, scope.start, scope.length,
                                litryn_publish_scan_comment, &scan));
        if (scan.found)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (litryn_publishing_reads_value(f->graph, scope))
        {
            return LITRYN_ERROR_RELATIONSHIP;
        }
    }
    if (!text)
    {
        if (!binding.length)
        {
            return LITRYN_OK;
        }
        litryn_authored_origin gone;
        TRY(litryn_publish_binding_removal(f->source, f->revision, binding, &gone));
        return litryn_publish_object_plan_add(f->edits, f->count, f->capacity, gone, NULL, 0);
    }
    if (value.length)
    {
        return litryn_publish_object_plan_add(f->edits, f->count, f->capacity, value, text,
                                              strlen(text));
    }
    const int added =
        snprintf(f->missing + *f->missing_length, f->missing_capacity - *f->missing_length,
                 f->compact ? "%s:%s," : "%s: %s, ", field, text);
    if (added < 0 || (size_t)added >= f->missing_capacity - *f->missing_length)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *f->missing_length += (size_t)added;
    return LITRYN_OK;
}

static litryn_result image_request_check(const litryn_publishing_image *q)
{
    if (q->specified > LITRYN_PUBLISHING_IMAGE_HEIGHT_SET)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* At most one length; a box is a group's. */
    }
    for (size_t i = 0; i < 4; ++i)
    {
        const bool used = i < 2 || (q->specified & (i == 2 ? LITRYN_PUBLISHING_IMAGE_WIDTH_SET
                                                           : LITRYN_PUBLISHING_IMAGE_HEIGHT_SET));
        if (!used)
        {
            continue;
        }
        const litryn_quantity value = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = q->lengths[i]};
        if (!litryn_quantity_is_valid(value) || q->lengths[i].em.numerator ||
            (i >= 2 && (q->lengths[i].absolute.negative || !q->lengths[i].absolute.numerator)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    return LITRYN_OK;
}

bool litryn_publish_lengths_equal(litryn_quantity_length a, litryn_quantity_length b)
{
    bool equal = false;
    return litryn_quantity_equal((litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = a},
                                 (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = b},
                                 &equal) == LITRYN_OK &&
           equal;
}

/* An image edit's room: its file's spelling and a new record, sized by the caller to the paths and
 * declaration it may hold, and the record placed or moved, as long as its indentation needs. */
typedef struct image_room
{
    char *file_text, *record;
    size_t file_size, record_size;
    litryn_vector placed;
} image_room;

/* Room for the longest path an image may name, and for its declaration when it moves, whole
 * (DEVELOPMENT "No artificial limits"), released by image_room_close. */
static litryn_result image_room_open(const litryn_publishing *p, image_room *room)
{
    size_t longest = LITRYN_PUBLISHING_RESOURCE_PATH_SIZE;
    const litryn_publishing_resource *resources = p->resources.data;
    for (size_t i = 0; i < p->resources.length; ++i)
    {
        const size_t n = strlen(resources[i].path);
        longest = n > longest ? n : longest;
    }
    if (longest > SIZE_MAX / 8)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    *room = (image_room){.file_size = longest + 3, .record_size = 1024 + longest};
    char *block = NULL;
    TRY(litryn_allocate(p->allocator, room->file_size + room->record_size, 1, (void **)&block));
    room->file_text = block;
    room->record = block + room->file_size;
    const litryn_result r = litryn_vector_init(&room->placed, p->allocator, 1, 1);
    if (r != LITRYN_OK)
    {
        litryn_deallocate(p->allocator, block, room->file_size + room->record_size, 1);
    }
    return r;
}

static void image_room_close(const litryn_publishing *p, image_room *room)
{
    litryn_vector_destroy(&room->placed);
    litryn_deallocate(p->allocator, room->file_text, room->file_size + room->record_size, 1);
}

const char *litryn_publishing_image_path(const litryn_publishing *p,
                                         const litryn_publishing_image *request,
                                         char acquired[LITRYN_PUBLISHING_RESOURCE_PATH_SIZE])
{
    acquired[0] = 0;
    const litryn_publishing_resource *resources = p->resources.data;
    size_t found = 0;
    while (found < p->resources.length && memcmp(resources[found].digest, request->digest, 32))
    {
        ++found;
    }
    const char *located = acquired;
    if (found < p->resources.length)
    {
        located = resources[found].path;
    }
    else
    {
        litryn_publishing_resource_path(request->digest, request->format, acquired,
                                        LITRYN_PUBLISHING_RESOURCE_PATH_SIZE);
    }
    return located;
}

/* The file an image names for `request`'s bytes, quoted into `file_text` (`size` bytes): the path
 * this document already gives those bytes, else the one the editor gives bytes it acquires
 * (litryn_publishing_resource_path), which `acquired` then holds. */
static litryn_result image_file(const litryn_publishing *p, const litryn_publishing_image *request,
                                char acquired[LITRYN_PUBLISHING_RESOURCE_PATH_SIZE],
                                char *file_text, size_t size)
{
    const char *located = litryn_publishing_image_path(p, request, acquired);
    const int quoted = snprintf(file_text, size, "\"%s\"", located);
    return quoted < 0 || (size_t)quoted >= size ? LITRYN_ERROR_LIMIT : LITRYN_OK;
}

static litryn_result image_edit(const litryn_publishing *p, const litryn_source *source,
                                litryn_source_id id, litryn_u64 revision,
                                litryn_publishing_image_operation operation,
                                const litryn_publishing_image *request, char *bytes,
                                size_t capacity, litryn_publishing_image_plan *out, bool compact,
                                litryn_form_given given, image_room *room)
{
    if (!litryn_publish_mutation_source(p, source, id, revision) || !request || !bytes || !out ||
        operation < LITRYN_PUBLISHING_IMAGE_CREATE || operation > LITRYN_PUBLISHING_IMAGE_UPDATE)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Its id and page as asked for, no name ("" or NULL) read as empty. */
    litryn_publishing_image named = *request;
    named.id = named.id ? named.id : "";
    named.page_id = named.page_id ? named.page_id : "";
    request = &named;
    /* A new image is asked for with an empty key, an existing one has its own. */
    const bool create = operation == LITRYN_PUBLISHING_IMAGE_CREATE;
    if (create == (request->id[0] != 0))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t at = litryn_publish_leaf_named(p, LITRYN_PUBLISHING_NODE_IMAGE, request->id);
    const litryn_publishing_image *images = p->images.data;
    const litryn_publishing_image *current = at == SIZE_MAX ? NULL : images + at;
    compact = current ? litryn_form_compact(source, revision, current->whole, compact) : compact;
    if ((operation == LITRYN_PUBLISHING_IMAGE_CREATE) != (current == NULL) ||
        (current && (current->whole.source_entry || current->declaration.source_entry)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* Or another file of the book's: edited there. */
    }
    if (current &&
        litryn_publish_effect_of(p, (const litryn_publishing_node *)p->nodes.data + current->node)
            ->arranged &&
        (!same_length(request->lengths[0], current->lengths[0]) ||
         !same_length(request->lengths[1], current->lengths[1])))
    {
        return LITRYN_ERROR_RELATIONSHIP; /* Its place is its group's arrangement. */
    }
    size_t target_page = SIZE_MAX;

    if (!litryn_publish_mutation_page(p, request->page_id))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(image_request_check(request));
    target_page = litryn_publish_page_index(p, request->page_id);

    litryn_publishing_image_plan plan = {0};
    char encoded[4][128] = {{0}};
    char *const file_text = room->file_text;
    file_text[0] = 0;
    char pin_text[67] = {0};
    char *const record = room->record;
    litryn_vector *const placed = &room->placed;
    char missing[1024] = {0};
    size_t missing_length = 0;
    static const unsigned bits[] = {0, 0, LITRYN_PUBLISHING_IMAGE_WIDTH_SET,
                                    LITRYN_PUBLISHING_IMAGE_HEIGHT_SET};
    /* Of its width and height the one it states follows its place; the other is its picture's. */
    litryn_form_box box = {.given = given};
    unsigned units[4];
    for (size_t i = 0; i < 4; ++i)
    {
        units[i] = current ? litryn_form_unit(source, revision, current->origins[i], current->whole)
                           : litryn_form_new_unit(given);
        box.units[i] =
            !bits[i] || (request->specified & bits[i]) ? units[i] : LITRYN_PUBLISHING_UNIT_DERIVED;
        box.before[i] =
            current && (!bits[i] || (current->specified & bits[i])) ? current->lengths + i : NULL;
    }
    TRY(litryn_form_settle_box(&box, named.lengths));
    for (size_t i = 0; i < 4; ++i)
    {
        if (box.units[i] != LITRYN_PUBLISHING_UNIT_DERIVED)
        {
            TRY(litryn_form_length(
                encoded[i], sizeof(encoded[i]), request->lengths[i],
                given == LITRYN_FORM_EXACT ? LITRYN_PUBLISHING_UNIT_DERIVED : units[i], units[i]));
        }
    }
    /* The file: one this document already names for these bytes, or the path the editor gives
     * bytes it acquires. A pinned image keeps a pin, of its new bytes. */
    if (!current || memcmp(current->digest, request->digest, sizeof(request->digest)))
    {
        TRY(image_file(p, request, plan.acquired, file_text, room->file_size));
        pin_text[0] = '"';
        for (size_t b = 0; b < 32; ++b)
        {
            snprintf(pin_text + 1 + 2 * b, 3, "%02x", request->digest[b]);
        }
        pin_text[65] = '"';
        pin_text[66] = 0;
    }
    if (current && target_page != current->page &&
        !litryn_affine_is_identity(
            &((const litryn_publishing_node *)p->nodes.data)[current->node].world))
    {
        /* Page coordinates and the group's differ: Layers moves it within its own space. */
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (current)
    {
        const field_change f = {.graph = p,
                                .source = source,
                                .revision = revision,
                                .edits = plan.edits,
                                .count = &plan.count,
                                .capacity = 14,
                                .missing = missing,
                                .missing_length = &missing_length,
                                .missing_capacity = sizeof(missing),
                                .compact = compact};
        static const char *const names[] = {"x", "y", "width", "height"};
        for (size_t i = 0; i < 4; ++i)
        {
            const bool wanted = !bits[i] || (request->specified & bits[i]);
            const bool has = !bits[i] || (current->specified & bits[i]);
            if (wanted && has &&
                litryn_publish_lengths_equal(request->lengths[i], current->lengths[i]))
            {
                continue;
            }
            if (wanted || has)
            {
                TRY(change_field(&f, names[i], current->origins[i], current->bindings[i],
                                 wanted ? encoded[i] : NULL));
            }
        }
        if (file_text[0])
        {
            TRY(change_field(&f, "file", current->file, current->file, file_text));
            if (current->pinned)
            {
                TRY(change_field(&f, "sha256", current->pin, current->pin_binding, pin_text));
            }
        }
    }
    else
    {
        const char *eol = litryn_form_line_ending(p->source, p->revision);
        char sizes[300] = {0};
        const int sized =
            snprintf(sizes, sizeof(sizes), "%s%s%s%s",
                     (request->specified & LITRYN_PUBLISHING_IMAGE_WIDTH_SET) ? ", width: " : "",
                     (request->specified & LITRYN_PUBLISHING_IMAGE_WIDTH_SET) ? encoded[2] : "",
                     (request->specified & LITRYN_PUBLISHING_IMAGE_HEIGHT_SET) ? ", height: " : "",
                     (request->specified & LITRYN_PUBLISHING_IMAGE_HEIGHT_SET) ? encoded[3] : "");
        if (sized < 0 || (size_t)sized >= sizeof(sizes))
        {
            return LITRYN_ERROR_LIMIT;
        }
        const int n = snprintf(record, room->record_size, "\\image(%s  %s,%s  x: %s, y: %s%s)", eol,
                               file_text, eol, encoded[0], encoded[1], sizes);
        if (n < 0 || (size_t)n + strlen(eol) >= room->record_size)
        {
            return LITRYN_ERROR_LIMIT;
        }
        size_t generated_length = (size_t)n;
        /* The closing parenthesis stands on its own line, as every generated record's does. */
        record[generated_length - 1] = 0;
        generated_length += (size_t)snprintf(record + generated_length - 1,
                                             room->record_size - generated_length + 1, "%s)", eol) -
                            1;
        if (compact)
        {
            TRY(litryn_publish_format_generated_options(
                p->allocator, record, generated_length, room->record_size,
                litryn_form_line_ending(p->source, p->revision), true, &generated_length));
        }
        litryn_authored_origin origin = {0};
        TRY(litryn_publish_object_insertion(p, target_page, record, generated_length, placed,
                                            &origin.start));
        TRY(litryn_publish_object_plan_add(plan.edits, &plan.count, 14, origin, placed->data,
                                           placed->length));
    }
    if (missing_length)
    {
        litryn_form_place first;
        TRY(litryn_publish_next_option(source, revision, current->whole, compact, &first));
        missing_length -= strlen(litryn_form_comma(compact));
        const size_t before = strlen(first.before);
        const size_t after = strlen(first.after);
        if (before + after >= sizeof(missing) - missing_length)
        {
            return LITRYN_ERROR_LIMIT;
        }
        memmove(missing + before, missing, missing_length);
        memcpy(missing, first.before, before);
        memcpy(missing + before + missing_length, first.after, after + 1);
        TRY(litryn_publish_object_plan_add(plan.edits, &plan.count, 14,
                                           (litryn_authored_origin){.start = first.start}, missing,
                                           before + missing_length + after));
    }
    if (current && operation == LITRYN_PUBLISHING_IMAGE_UPDATE)
    {
        TRY(object_relocation(p, current->declaration, current->page, target_page, plan.edits,
                              &plan.count, 14, placed));
    }
    TRY(litryn_publish_object_plan_finish(source, plan.edits, plan.count, bytes, capacity));
    *out = plan;
    return LITRYN_OK;
}

litryn_result litryn_publishing_image_edit(const litryn_publishing *p, const litryn_source *source,
                                           litryn_source_id id, litryn_u64 revision,
                                           litryn_publishing_image_operation operation,
                                           const litryn_publishing_image *request, char *bytes,
                                           size_t capacity, litryn_publishing_image_plan *out,
                                           bool compact, litryn_form_given given)
{
    if (!p)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    image_room room;
    TRY(image_room_open(p, &room));
    const litryn_result r = image_edit(p, source, id, revision, operation, request, bytes, capacity,
                                       out, compact, given, &room);
    image_room_close(p, &room);
    return r;
}

litryn_result litryn_publishing_free_image(const litryn_publishing *p, const litryn_source *source,
                                           litryn_source_id id, litryn_u64 revision,
                                           const litryn_publishing_image *request,
                                           const litryn_form_spot *spot, char *bytes,
                                           size_t capacity, litryn_publishing_image_plan *out,
                                           litryn_form_given given, size_t *start)
{
    if (!p || !litryn_publish_mutation_source(p, source, id, revision) || !request || !spot ||
        !bytes || !out || !start || spot->at > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(image_request_check(request));
    /* Its x and y from its anchor line, and the width or height asked for: neither, its natural
     * size. */
    const size_t sized = (request->specified & LITRYN_PUBLISHING_IMAGE_WIDTH_SET)    ? 2
                         : (request->specified & LITRYN_PUBLISHING_IMAGE_HEIGHT_SET) ? 3
                                                                                     : 0;
    litryn_quantity_length lengths[4];
    memcpy(lengths, request->lengths, sizeof(lengths));
    TRY(free_corner(given, lengths));
    const unsigned unit = litryn_form_new_unit(given);
    const unsigned none = LITRYN_PUBLISHING_UNIT_DERIVED;
    const litryn_form_box box = {
        .given = given, .units = {unit, unit, sized == 2 ? unit : none, sized == 3 ? unit : none}};
    TRY(litryn_form_settle_box(&box, lengths));
    char encoded[3][128];
    for (size_t i = 0; i < (sized ? 3u : 2u); ++i)
    {
        TRY(litryn_form_length(encoded[i], sizeof(encoded[i]), lengths[i < 2 ? i : sized], none,
                               unit));
    }
    const char *const names[] = {"anchor", "x", "y", sized == 3 ? "height" : "width"};
    const char *const values[] = {"free", encoded[0], encoded[1], encoded[2]};
    image_room room;
    TRY(image_room_open(p, &room));
    litryn_publishing_image_plan plan = {0};
    size_t length = 0;
    litryn_result r = image_file(p, request, plan.acquired, room.file_text, room.file_size);
    r = r == LITRYN_OK ? free_call(room.record, room.record_size, "image", room.file_text, names,
                                   values, sized ? 4 : 3, &length)
                       : r;
    r = r == LITRYN_OK ? free_insertion(p, source, revision, spot, room.record, length, plan.edits,
                                        &plan.count, 14, bytes, capacity, start)
                       : r;
    image_room_close(p, &room);
    if (r == LITRYN_OK)
    {
        *out = plan;
    }
    return r;
}
