#include "publishing.h"
#include "color_value.h"
#include "command_names.h"
#include "effect_raster.h"
#include "library.h"
#include "litryn/syntax.h"
#include "litryn/vector.h"
#include "presentation_value.h"
#include "problem_text.h"
#include "publishing_internal.h"
#include "source_length.h"
#include "value_matrix.h"
#include <limits.h>
#include <stdio.h>
#include <string.h>

litryn_publishing_part_view litryn_publishing_parts_read(const litryn_publishing_parts *parts)
{
    return (litryn_publishing_part_view){
        .gradients = &parts->gradients, .line = &parts->line, .corner = &parts->corner};
}

/* Graphic `g`'s parts in graph `m`, held beside it: a copy of each of its rows. */
void litryn_publish_parts_held(const litryn_publishing *m, const litryn_publishing_graphic *g,
                               litryn_publishing_parts *out)
{
    const litryn_publishing_part_view v = parts_of(m, g);
    out->gradients = *v.gradients;
    out->line = *v.line;
    out->corner = *v.corner;
}

/* A part's row: a new one unless it is the neutral part (`all` makes one anyway); *row one more
 * than it, else zero. A part equal to the neutral one but for its padding takes a row that reads
 * the same. */
litryn_result litryn_publish_part_row(litryn_vector *rows, const void *part, const void *neutral,
                                      size_t bytes, bool all, size_t *row)
{
    *row = 0;
    if (!all && !memcmp(part, neutral, bytes))
    {
        return LITRYN_OK;
    }
    TRY(litryn_vector_append(rows, part, 1));
    *row = rows->length;
    return LITRYN_OK;
}

/* Graphic `g`'s rows in graph `m` for the parts held in `parts`. */
litryn_result litryn_publish_part_rows(litryn_publishing *m, const litryn_publishing_parts *parts,
                                       litryn_publishing_graphic *g)
{
    TRY(litryn_publish_part_row(&m->gradients, &parts->gradients, &no_gradients,
                                sizeof(no_gradients), false, &g->gradients));
    TRY(litryn_publish_part_row(&m->line_parts, &parts->line, &no_line_part, sizeof(no_line_part),
                                false, &g->line_part));
    return litryn_publish_part_row(&m->corner_parts, &parts->corner, &no_corner_part,
                                   sizeof(no_corner_part), false, &g->corner_part);
}

int litryn_publish_layer_name_order(const void *a, const void *b)
{
    const layer_name *x = a;
    const layer_name *y = b;
    const int order = strcmp(x->name, y->name);
    return order ? order : x->index < y->index ? -1 : x->index > y->index;
}

/* Document layer `named`'s index, or the layer count when no layer is so named: found among the
 * layers sorted by name. */
size_t litryn_publish_document_layer(const litryn_publishing *m, const char *named)
{
    const layer_name *sorted = m->layer_names.data;
    size_t low = 0;
    size_t high = m->layer_names.length;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        const int order = strcmp(sorted[middle].name, named);
        if (!order)
        {
            return sorted[middle].index;
        }
        if (order < 0)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    return m->document_layers.length;
}

/* A length as an explanation shows it, never written to source: in inches, a decimal when one
 * (`0.75in`), else the exact quotient (`1in / 3`). */
int litryn_publish_inch_spelling(char *out, size_t size, const char *prefix, bool negative,
                                 unsigned long long numerator, unsigned long long denominator)
{
    const int n = litryn_form_decimal(out, size, prefix, negative ? "-" : "", numerator,
                                      denominator, LITRYN_PUBLISHING_UNIT_IN, 9);
    return n != -2 ? n
                   : snprintf(out, size, "%s%s%lluin / %llu", prefix, negative ? "-" : "",
                              numerator, denominator);
}

static bool below(litryn_quantity_rational part)
{
    return part.negative && part.numerator;
}

litryn_result litryn_publishing_first_hangs(const litryn_publishing_paragraph *p,
                                            litryn_publishing_hang *out)
{
    *out = (litryn_publishing_hang){0};
    const litryn_quantity_length first = p->first_indent;
    /* A drop cap's paragraph takes no first indent. */
    if (!(p->specified & (1u << LITRYN_PUBLISHING_FIRST_INDENT)) ||
        (!below(first.absolute) && !below(first.em)) ||
        ((p->specified & (1u << LITRYN_PUBLISHING_DROP_CAP)) && p->drop_cap))
    {
        return LITRYN_OK;
    }
    /* No start indent (an unset one is no valid quantity) leaves nothing to hang into. */
    const litryn_quantity_length start = p->start_indent;
    if (!start.absolute.numerator && !start.em.numerator)
    {
        out->past = true;
        return LITRYN_OK;
    }
    const litryn_quantity x = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = start};
    const litryn_quantity y = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = first};
    litryn_quantity sum;
    litryn_quantity_outcome outcome;
    TRY(litryn_quantity_binary(x, y, LITRYN_AUTHORED_OPERATOR_ADD, &outcome, &sum));
    if (outcome != LITRYN_QUANTITY_EVALUATED)
    {
        out->past = true;
        return LITRYN_OK;
    }
    out->sum = sum.as.length;
    const bool parts[2] = {below(out->sum.absolute), below(out->sum.em)};
    const bool above =
        (!parts[0] && out->sum.absolute.numerator) || (!parts[1] && out->sum.em.numerator);
    out->by_size = (parts[0] || parts[1]) && above;
    out->past = (parts[0] || parts[1]) && !above;
    return LITRYN_OK;
}

void litryn_publish_inherit_paragraph(litryn_publishing_paragraph *resolved,
                                      const litryn_publishing_paragraph *declared)
{
    const unsigned missing = declared->specified & ~resolved->specified;
    for (size_t field = 0; field < LITRYN_PUBLISHING_PARAGRAPH_LENGTHS; ++field)
    {
        if (missing & (1u << field))
        {
            resolved->lengths[field] = declared->lengths[field];
        }
    }
    if (missing & (1u << LITRYN_PUBLISHING_START_INDENT))
    {
        resolved->start_indent = declared->start_indent;
    }
    if (missing & (1u << LITRYN_PUBLISHING_FIRST_INDENT))
    {
        resolved->first_indent = declared->first_indent;
    }
    if (missing & (1u << LITRYN_PUBLISHING_END_INDENT))
    {
        resolved->end_indent = declared->end_indent;
    }
    if (missing & (1u << LITRYN_PUBLISHING_TAB_SIZE))
    {
        resolved->tab_size = declared->tab_size;
    }
    if (missing & (1u << LITRYN_PUBLISHING_TAB_STOPS))
    {
        resolved->tab_stops = declared->tab_stops;
    }
    if (missing & (1u << LITRYN_PUBLISHING_DROP_CAP))
    {
        resolved->drop_cap = declared->drop_cap;
    }
    if (missing & (1u << LITRYN_PUBLISHING_DROP_CAP_LETTERS))
    {
        resolved->drop_cap_letters = declared->drop_cap_letters;
    }
    if (missing & (1u << LITRYN_PUBLISHING_DROP_CAP_STYLE))
    {
        resolved->drop_cap_style = declared->drop_cap_style;
    }
    if (missing & (1u << LITRYN_PUBLISHING_SPLIT))
    {
        resolved->split = declared->split;
    }
    if (missing & (1u << LITRYN_PUBLISHING_SPLIT_GUTTER))
    {
        resolved->split_gutter = declared->split_gutter;
    }
    if (missing & (1u << LITRYN_PUBLISHING_SPAN))
    {
        resolved->span = declared->span;
    }
    if (missing & (1u << LITRYN_PUBLISHING_FIRST_LINE_STYLE))
    {
        resolved->first_line_style = declared->first_line_style;
    }
    if (missing & (1u << LITRYN_PUBLISHING_BASELINE_GRID_ALIGN))
    {
        resolved->baseline_grid_align = declared->baseline_grid_align;
    }
    if (missing & (1u << LITRYN_PUBLISHING_MARKER))
    {
        memcpy(resolved->marker, declared->marker, sizeof(resolved->marker));
    }
    if (missing & (1u << LITRYN_PUBLISHING_MARKER_GAP))
    {
        resolved->marker_gap = declared->marker_gap;
    }
    litryn_publishing_paragraph_hyphenation(resolved, declared, missing);
    if (missing & (1u << LITRYN_PUBLISHING_BREAK_BEFORE))
    {
        resolved->break_before = declared->break_before;
    }
    if (missing & (1u << LITRYN_PUBLISHING_KEEP_WITH_NEXT))
    {
        resolved->keep_with_next = declared->keep_with_next;
    }
    if (missing & (1u << LITRYN_PUBLISHING_KEEP_TOGETHER))
    {
        resolved->keep_together = declared->keep_together;
    }
    if (missing & (1u << LITRYN_PUBLISHING_INDENT_NEXT))
    {
        resolved->indent_next = declared->indent_next;
    }
    if (missing & (1u << LITRYN_PUBLISHING_BALANCE_LINES))
    {
        resolved->balance_lines = declared->balance_lines;
    }
    if (missing & (1u << LITRYN_PUBLISHING_ORPHANS))
    {
        resolved->orphans = declared->orphans;
    }
    if (missing & (1u << LITRYN_PUBLISHING_WIDOWS))
    {
        resolved->widows = declared->widows;
    }
    resolved->specified |= missing;
}

litryn_result litryn_publish_whole(collector *c, litryn_authored_handle h,
                                   litryn_authored_origin *out)
{
    TRY(litryn_flow_charge(&c->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
    return litryn_authored_result_whole(c->authored, h, out);
}

/* refuse() at the whole of node `h`, the bytes it judges. */
litryn_result litryn_publish_refuse_at(collector *c, litryn_publishing_outcome outcome,
                                       litryn_authored_handle h, litryn_publishing_hint hint)
{
    TRY(litryn_publish_whole(c, h, &c->report.origin));
    return refuse(c, outcome, hint);
}

const char *litryn_publishing_warning_message(litryn_publishing_warning_kind kind)
{
    return litryn_problem_text(LITRYN_PUBLISHING_WARNING_BASE + (unsigned)kind);
}

litryn_publishing_hint litryn_publishing_lowering_hint(litryn_u32 code)
{
    switch (code)
    {
        case LITRYN_AUTHORED_LOWERING_PLACE:
            return LITRYN_PUBLISHING_HINT_COMMAND_PLACE;
        case LITRYN_AUTHORED_LOWERING_CONFIGURATION_CONFLICT:
            return LITRYN_PUBLISHING_HINT_DOCUMENT_TWICE;
        case LITRYN_AUTHORED_LOWERING_CONFIGURATION_ARGUMENT:
        case LITRYN_AUTHORED_LOWERING_STYLE_ARGUMENT:
            return LITRYN_PUBLISHING_HINT_POSITIONAL;
        case LITRYN_AUTHORED_LOWERING_CONFIGURATION_DUPLICATE:
        case LITRYN_AUTHORED_LOWERING_STYLE_DUPLICATE:
            return LITRYN_PUBLISHING_HINT_OPTION_TWICE;
        case LITRYN_AUTHORED_LOWERING_ANCHORED_SITE:
            return LITRYN_PUBLISHING_HINT_ANCHORED_SITE;
        case LITRYN_AUTHORED_LOWERING_ROW_BLANK_LINE:
            return LITRYN_PUBLISHING_HINT_ROW_BLANK_LINE;
        case LITRYN_AUTHORED_LOWERING_SUBJECT_TWICE:
            return LITRYN_PUBLISHING_HINT_SUBJECT_TWICE;
        case LITRYN_AUTHORED_LOWERING_MATH_NAME:
            return LITRYN_PUBLISHING_HINT_MATH_NAME;
        case LITRYN_AUTHORED_LOWERING_MATH_FORM:
            return LITRYN_PUBLISHING_HINT_MATH_FORM;
        case LITRYN_AUTHORED_LOWERING_MATH_ALIGN:
            return LITRYN_PUBLISHING_HINT_MATH_ALIGN;
        case LITRYN_AUTHORED_LOWERING_MATH_DEPTH:
            return LITRYN_PUBLISHING_HINT_MATH_DEPTH;
        case LITRYN_AUTHORED_LOWERING_MATH_BYTES:
            return LITRYN_PUBLISHING_HINT_MALFORMED_TEXT;
        default:
            return LITRYN_PUBLISHING_HINT_FORM;
    }
}

const char *litryn_publishing_hint_message(litryn_publishing_hint hint)
{
    return hint == LITRYN_PUBLISHING_HINT_NONE
               ? NULL
               : litryn_problem_text(LITRYN_PUBLISHING_HINT_PROBLEM_BASE + (unsigned)hint);
}

litryn_result litryn_publishing_lowering_issue(const litryn_authored_result *authored,
                                               litryn_authored_handle h, litryn_authored_origin *at,
                                               litryn_publishing_hint *hint)
{
    for (;;)
    {
        litryn_authored_node_info n;
        TRY(litryn_authored_result_node(authored, h, &n));
        for (size_t i = 0; i < n.issue_count; ++i)
        {
            litryn_authored_issue issue;
            TRY(litryn_authored_result_issue(authored, h, i, &issue));
            if (issue.domain == LITRYN_AUTHORED_ISSUE_LOWERING && issue.has_origin)
            {
                *at = issue.origin;
                *hint = litryn_publishing_lowering_hint(issue.code);
                return LITRYN_OK;
            }
        }
        litryn_authored_handle next = litryn_authored_handle_null();
        for (size_t i = 0; i < n.child_count + n.entry_count; ++i)
        {
            litryn_authored_handle child;
            if (i < n.child_count)
            {
                TRY(litryn_authored_result_child(authored, h, i, &child));
            }
            else
            {
                litryn_authored_entry e;
                TRY(litryn_authored_result_entry(authored, h, i - n.child_count, &e));
                child = e.target;
            }
            litryn_authored_node_info m;
            if (litryn_authored_handle_is_valid(child) &&
                litryn_authored_result_node(authored, child, &m) == LITRYN_OK &&
                (m.flags &
                 (LITRYN_AUTHORED_NODE_HAS_ISSUES | LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES)))
            {
                next = child;
                break;
            }
        }
        if (!litryn_authored_handle_is_valid(next))
        {
            return LITRYN_OK;
        }
        h = next;
    }
}

/* A well-formed statement refused for what its lowering found inside it (a heading or a \\block
 * not alone in its paragraph, LANGUAGE §12) stands at that command, as that problem. A refusal's
 * reading, uncharged like the origin it replaces. */
litryn_result litryn_publish_lowering_issue_at(collector *c, litryn_authored_handle h)
{
    return litryn_publishing_lowering_issue(c->authored, h, &c->report.origin, &c->report.hint);
}

/* Whether a declaration reads as written despite the problems it holds (LANGUAGE "Problems and
 * their stand-ins"): those in its descendants stand in where they are, and a closer of its own that
 * is missing closes it at its recovery point; its syntax diagnostic names that problem. */
static litryn_result stands_as_written(collector *c, litryn_authored_handle h,
                                       const litryn_authored_node_info *n, bool *out)
{
    /* A missing closer marks its node in error too, which its own issue then names. */
    const litryn_u32 tolerated = LITRYN_AUTHORED_NODE_INCOMPLETE | LITRYN_AUTHORED_NODE_HAS_ISSUES |
                                 LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES |
                                 (n->issue_count ? LITRYN_AUTHORED_NODE_ERROR : 0u);
    *out = !(n->flags & ~tolerated);
    for (size_t i = 0; *out && i < n->issue_count; ++i)
    {
        litryn_authored_issue issue;
        TRY(litryn_authored_result_issue(c->authored, h, i, &issue));
        *out = issue.domain == LITRYN_AUTHORED_ISSUE_SYNTAX &&
               issue.code == (litryn_u32)LITRYN_SYNTAX_DIAG_MISSING;
    }
    return LITRYN_OK;
}

litryn_result litryn_publish_kind(collector *c, litryn_authored_handle h,
                                  litryn_authored_kind expected, litryn_authored_node_info *out)
{
    TRY(itself(c, h, out));
    TRY(litryn_publish_whole(c, h, &c->report.origin));
    bool as_written = false;
    if (out->kind == expected && (out->flags || out->issue_count))
    {
        TRY(stands_as_written(c, h, out, &as_written));
    }
    if (out->kind != expected || ((out->flags || out->issue_count) && !as_written))
    {
        const litryn_u32 issues =
            LITRYN_AUTHORED_NODE_HAS_ISSUES | LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES;
        /* The call not in its form, unless lowering names what is wrong inside it. */
        litryn_authored_origin call;
        if (litryn_publish_whole(c, h, &call) == LITRYN_OK)
        {
            c->report.origin = call;
        }
        c->report.hint = LITRYN_PUBLISHING_HINT_FORM;
        if (out->kind == expected && (out->flags & issues) && !(out->flags & ~issues))
        {
            TRY(litryn_publish_lowering_issue_at(c, h));
        }
        return refuse(c, LITRYN_PUBLISHING_STRUCTURE, c->report.hint);
    }
    return LITRYN_OK;
}

static litryn_result part_met(collector *c, body_parts *parts)
{
    litryn_authored_node_info n;
    if (!parts->begun)
    {
        TRY(litryn_publish_kind(c, parts->body, LITRYN_AUTHORED_CONTENT, &n));
        parts->begun = true;
    }
    while (parts->item >= parts->items)
    {
        TRY(litryn_authored_result_next_child(c->authored, parts->body, parts->child,
                                              &parts->part));
        if (!litryn_authored_handle_is_valid(parts->part))
        {
            return LITRYN_OK;
        }
        ++parts->child;
        TRY(node(c, parts->part, &n));
        if (n.kind != LITRYN_AUTHORED_PARAGRAPH || omitted(c, parts->part))
        {
            return LITRYN_OK;
        }
        parts->paragraph = parts->part;
        parts->item = 0;
        parts->items = n.child_count;
    }
    return litryn_authored_result_child(c->authored, parts->paragraph, parts->item++, &parts->part);
}

litryn_result litryn_publish_next_part(collector *c, body_parts *parts)
{
    TRY(part_met(c, parts));
    const bool met = litryn_authored_handle_is_valid(parts->part);
    parts->left_out |= met && omitted(c, parts->part);
    return LITRYN_OK;
}

litryn_result litryn_publish_list(collector *c, litryn_authored_handle h, litryn_authored_list *out)
{
    TRY(litryn_authored_list_read(c->authored, h, out));
    if (!out->bare)
    {
        litryn_authored_node_info n;
        TRY(litryn_publish_kind(c, h, LITRYN_AUTHORED_SEQUENCE, &n));
    }
    return LITRYN_OK;
}

/* The names `parts` joined, held once in the graph's names. */
litryn_result litryn_publish_held_join(litryn_publishing *m, const char *const *parts, size_t count,
                                       const char **out)
{
    size_t length = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const size_t part = strlen(parts[i]);
        if (part > SIZE_MAX - length)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        length += part;
    }
    char small[256];
    char *bytes = small;
    if (length > sizeof(small))
    {
        TRY(litryn_allocate(m->allocator, length, 1, (void **)&bytes));
    }
    size_t at = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const size_t part = strlen(parts[i]);
        memcpy(bytes + at, parts[i], part);
        at += part;
    }
    const litryn_result r = held_name(m, bytes, length, out);
    if (bytes != small)
    {
        litryn_deallocate(m->allocator, bytes, length, 1);
    }
    return r;
}

/* A generated name, `prefix` and then `n`, held once in the graph's names (`#3`, `frame2`). */
litryn_result litryn_publish_held_numbered(litryn_publishing *m, const char *prefix, size_t n,
                                           const char **out)
{
    char digits[24];
    char *at = digits + sizeof(digits) - 1;
    *at = 0;
    do
    {
        *--at = (char)('0' + n % 10);
        n /= 10;
    } while (n);
    const char *parts[] = {prefix, at};
    return litryn_publish_held_join(m, parts, 2, out);
}

/* The bytes of `segments` of a name, joined by dots, held once in the graph's names. */
litryn_result litryn_publish_held_segments(collector *c, litryn_authored_name n, size_t count,
                                           const char **out)
{
    size_t length = 0;
    for (size_t k = 0; k < count; ++k)
    {
        litryn_authored_origin segment;
        TRY(litryn_authored_result_name_segment(c->authored, n, k, &segment));
        if (!segment.length)
        {
            return refuse(c, LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_NAME_FORM);
        }
        if (segment.length > SIZE_MAX - 1 - length)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        TRY(litryn_flow_charge(&c->budget, LITRYN_FLOW_LIMIT_BYTES, segment.length));
        length += (k != 0) + segment.length;
    }
    char small[256];
    char *bytes = small;
    if (length > sizeof(small))
    {
        TRY(litryn_allocate(c->model->allocator, length, 1, (void **)&bytes));
    }
    litryn_result r = LITRYN_OK;
    size_t at = 0;
    for (size_t k = 0; r == LITRYN_OK && k < count; ++k)
    {
        litryn_authored_origin segment;
        r = litryn_authored_result_name_segment(c->authored, n, k, &segment);
        if (r == LITRYN_OK && k)
        {
            bytes[at++] = '.';
        }
        if (r == LITRYN_OK)
        {
            r = litryn_authored_result_copy_origin(c->authored, &segment, c->model->id,
                                                   c->model->source, bytes + at);
            at += segment.length;
        }
    }
    if (r == LITRYN_OK)
    {
        r = held_name(c->model, bytes, length, out);
    }
    if (bytes != small)
    {
        litryn_deallocate(c->model->allocator, bytes, length, 1);
    }
    return r;
}

/* Inside an artwork, a bare name of one of its inputs written as a value reads as what the
 * instance being read binds it to (LANGUAGE §12 "Inputs"), so every reader of a name, a `\\let`
 * value's or a word's, reads an input as it reads that. An element's own id is never an input. */
static litryn_result bound_name(collector *c, litryn_authored_handle h, const char **out)
{
    if (c->scope == SIZE_MAX || c->own_ids)
    {
        return LITRYN_OK;
    }
    const artwork_instance *in =
        (const artwork_instance *)c->model->artwork_instances.data + c->scope;
    const bound_input *b = (const bound_input *)c->bound.data + in->first;
    const litryn_publishing_input *inputs = c->model->inputs.data;
    for (size_t k = 0; k < in->count; ++k)
    {
        if (strcmp(inputs[b[k].input].id, *out))
        {
            continue;
        }
        litryn_authored_node_info n;
        TRY(node(c, h, &n));
        if (n.kind == LITRYN_AUTHORED_SYMBOL)
        {
            c->bound_read = b[k].input;
            TRY(litryn_publish_whole(c, h, &c->bound_read_at));
            *out = b[k].as;
            if (in->owner == in->artwork)
            {
                TRY(litryn_vector_append(&c->model->input_reads, &c->bound_read_at, 1));
            }
            else if (b[k].given.length)
            {
                const given_read read = {.bound = in->first + k, .at = c->bound_read_at};
                TRY(litryn_vector_append(&c->given_reads, &read, 1));
            }
        }
        return LITRYN_OK;
    }
    return LITRYN_OK;
}

const litryn_command_manifest *litryn_publishing_commands(const litryn_publishing *p, size_t k)
{
    const litryn_publishing_use *uses = p->uses.data;
    return k ? litryn_library_module_view(uses[k - 1].module).manifest : p->commands;
}

litryn_result litryn_publishing_setup(const litryn_publishing *graph,
                                      const litryn_authored_result *authored,
                                      litryn_authored_handle *out)
{
    *out = graph ? graph->setup : litryn_authored_handle_null();
    if (graph)
    {
        return LITRYN_OK;
    }
    litryn_authored_handle root;
    litryn_authored_node_info info = {0};
    litryn_result s = litryn_authored_result_root_content(authored, &root);
    s = s == LITRYN_OK ? litryn_authored_result_node(authored, root, &info) : s;
    const size_t count = info.child_count;
    for (size_t i = 0; s == LITRYN_OK && i < count && !litryn_authored_handle_is_valid(*out); ++i)
    {
        litryn_authored_handle child;
        s = litryn_authored_result_child(authored, root, i, &child);
        s = s == LITRYN_OK ? litryn_authored_result_node(authored, child, &info) : s;
        if (s == LITRYN_OK && info.kind == LITRYN_AUTHORED_LUA)
        {
            *out = child;
        }
    }
    return s;
}

const char *litryn_publishing_library_at(const litryn_publishing *p, litryn_authored_origin at)
{
    const litryn_publishing_use *uses = p ? p->uses.data : NULL;
    for (size_t i = 0; uses && at.source_entry && i < p->uses.length; ++i)
    {
        if (uses[i].artworks == at.source_entry)
        {
            return uses[i].library;
        }
    }
    return NULL;
}

litryn_result litryn_publishing_library_name(const litryn_publishing *p, litryn_authored_origin at,
                                             litryn_spelling *name)
{
    const char *library = strchr(name->bytes, '.') ? NULL : litryn_publishing_library_at(p, at);
    if (!library)
    {
        return LITRYN_OK;
    }
    const size_t a = strlen(library);
    const size_t b = name->length;
    char *end = NULL;
    TRY(litryn_spelling_extend(name, a + 1, &end));
    memmove(name->bytes + a + 1, name->bytes, b);
    memcpy(name->bytes, library, a);
    name->bytes[a] = '.';
    return LITRYN_OK;
}

/* A declared name written at `h` in a library's artwork (LANGUAGE §7 "Project-local libraries"),
 * read in that library's names: `rust` there is `house.rust`, `\\dot` is `\\house.dot`. */
litryn_result litryn_publish_library_declared(collector *c, litryn_authored_handle h,
                                              const char **out)
{
    if (!c->libraries)
    {
        return LITRYN_OK;
    }
    litryn_authored_origin at;
    TRY(litryn_publish_whole(c, h, &at));
    const char *library = strchr(*out, '.') ? NULL : litryn_publishing_library_at(c->model, at);
    if (!library)
    {
        return LITRYN_OK;
    }
    const char *parts[] = {library, ".", *out};
    return litryn_publish_held_join(c->model, parts, 3, out);
}

/* Whether the library whose artwork stands at `at` declares a value or a style `spelled`: in its
 * artwork that name is the library's even where it is spelled like one of the language's words. */
litryn_result litryn_publish_library_declares(const litryn_publishing *p, litryn_authored_origin at,
                                              const char *spelled, bool *out)
{
    *out = false;
    const litryn_publishing_use *uses = p->uses.data;
    for (size_t u = 0; at.source_entry && u < p->uses.length; ++u)
    {
        if (!uses[u].module || uses[u].artworks != at.source_entry)
        {
            continue;
        }
        litryn_publishing_view declared;
        TRY(litryn_publishing_get(litryn_library_module_view(uses[u].module).graph, &declared));
        for (size_t i = 0; !*out && i < declared.value_count; ++i)
        {
            *out = !strcmp(declared.values[i].id, spelled);
        }
        for (size_t i = 0; !*out && i < declared.style_count; ++i)
        {
            *out = !strcmp(declared.styles[i].id, spelled);
        }
        return LITRYN_OK;
    }
    return LITRYN_OK;
}

/* A bare name read where a value or a style may stand: in a library's artwork a name the library
 * declares, and any other that is none of the language's words, is the library's
 * (litryn_publish_library_declared); a word and a hidden value an input is bound to stay as they
 * are. */
static litryn_result library_reference(collector *c, litryn_authored_handle h, const char **out)
{
    if ((*out)[0] == '#' || !c->libraries)
    {
        return LITRYN_OK;
    }
    if (litryn_value_word(*out, strlen(*out)))
    {
        litryn_authored_origin at;
        TRY(litryn_publish_whole(c, h, &at));
        bool declared;
        TRY(litryn_publish_library_declares(c->model, at, *out, &declared));
        if (!declared)
        {
            return LITRYN_OK;
        }
    }
    return litryn_publish_library_declared(c, h, out);
}

/* Whether a root child stands in a used library's bytes: an `\\artwork` composition spliced after
 * its `\\use` (litryn_library_book_compose), which `\\use` row then records. */
static litryn_result library_entry(collector *c, litryn_u32 entry, bool *out)
{
    *out = false;
    litryn_authored_source_entry source;
    TRY(litryn_authored_result_source(c->authored, entry, &source));
    litryn_publishing_use *uses = c->model->uses.data;
    for (size_t i = 0; i < c->model->uses.length; ++i)
    {
        if (uses[i].module &&
            litryn_library_module_view(uses[i].module).source_id.value == source.id.value)
        {
            if (uses[i].artworks == UINT32_MAX)
            {
                uses[i].artworks = entry;
                ++c->libraries;
            }
            *out = uses[i].artworks == entry;
            return LITRYN_OK;
        }
    }
    return LITRYN_OK;
}

/* A bare name `h` an input of words stands for (a `\\choice` of words, or `true` or `false`): the
 * word it is bound to, which a reader of words written in place reads as written there
 * (`*found`); false for any other name. */
litryn_result litryn_publish_bound_word(collector *c, litryn_authored_handle h, const char **out,
                                        bool *found)
{
    *found = false;
    if (c->scope == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    litryn_authored_node_info n;
    TRY(node(c, h, &n));
    if (n.kind != LITRYN_AUTHORED_SYMBOL)
    {
        return LITRYN_OK;
    }
    const litryn_publishing_report held = c->report;
    const size_t read = c->bound_read;
    c->bound_read = SIZE_MAX;
    const litryn_result named = litryn_publish_name(c, h, out);
    if (named == LITRYN_OK && c->bound_read != SIZE_MAX)
    {
        const unsigned char kind =
            ((const litryn_publishing_input *)c->model->inputs.data)[c->bound_read].kind;
        *found = kind == LITRYN_PUBLISHING_INPUT_CHOICE || kind == LITRYN_PUBLISHING_INPUT_BOOLEAN;
    }
    if (c->bound_read == SIZE_MAX)
    {
        c->bound_read = read;
    }
    if (named == LITRYN_ERROR_INVALID_ARGUMENT)
    {
        c->report = held; /* A qualified name: no input's. */
        return LITRYN_OK;
    }
    c->report.origin = held.origin;
    return named;
}

litryn_result litryn_publish_name(collector *c, litryn_authored_handle h, const char **out)
{
    litryn_authored_name n;
    size_t count;
    TRY(litryn_authored_result_name(c->authored, h, &n));
    TRY(litryn_authored_result_name_segment_count(c->authored, n, &count));
    if (count != 1)
    {
        return litryn_publish_refuse_at(c, LITRYN_PUBLISHING_UNSUPPORTED, h,
                                        LITRYN_PUBLISHING_HINT_NAME_FORM);
    }
    TRY(litryn_publish_held_segments(c, n, 1, out));
    return bound_name(c, h, out);
}

litryn_result litryn_publish_symbol(collector *c, litryn_authored_handle h, const char **out)
{
    litryn_authored_node_info n;
    TRY(litryn_publish_kind(c, h, LITRYN_AUTHORED_SYMBOL, &n));
    return litryn_publish_name(c, h, out);
}

/* A reference that may name something a \use brought in: `id` or `house.id`. Only references
 * use this: declared ids stay single segments, so a qualified id can only be a library's. */
litryn_result litryn_publish_qualified_symbol(collector *c, litryn_authored_handle h,
                                              const char **out)
{
    litryn_authored_node_info info;
    TRY(litryn_publish_kind(c, h, LITRYN_AUTHORED_SYMBOL, &info));
    litryn_authored_name n;
    size_t count;
    TRY(litryn_authored_result_name(c->authored, h, &n));
    TRY(litryn_authored_result_name_segment_count(c->authored, n, &count));
    if (count < 2)
    {
        const size_t read = c->bound_read;
        c->bound_read = SIZE_MAX;
        TRY(litryn_publish_name(c, h, out));
        const bool bound = c->bound_read != SIZE_MAX;
        c->bound_read = bound ? c->bound_read : read;
        return bound ? LITRYN_OK : library_reference(c, h, out);
    }
    /* `house.body`, `card.width` or a library record's field, `house.card.width`. */
    return litryn_publish_held_segments(c, n, count, out);
}

/* A command written with a qualified name, `\\house.lens(...)`: its name, dotted, when it has two
 * segments or more; `*qualified` false otherwise. */
litryn_result litryn_publish_qualified_call(collector *c, litryn_authored_handle h,
                                            const char **out, bool *qualified)
{
    litryn_authored_name n;
    size_t count;
    *qualified = false;
    TRY(litryn_authored_result_name(c->authored, h, &n));
    TRY(litryn_authored_result_name_segment_count(c->authored, n, &count));
    if (count < 2)
    {
        return LITRYN_OK;
    }
    for (size_t k = 0; k < count; ++k)
    {
        litryn_authored_origin segment;
        TRY(litryn_authored_result_name_segment(c->authored, n, k, &segment));
        if (!segment.length)
        {
            return LITRYN_OK;
        }
    }
    TRY(litryn_publish_held_segments(c, n, count, out));
    *qualified = true;
    return LITRYN_OK;
}

/* A style a paragraph option names (`drop-cap-style:`, `first-line-style:`), held in the graph's
 * names; NULL for none. */
litryn_result litryn_publish_paragraph_style_name(collector *c, litryn_authored_handle h,
                                                  const char **into)
{
    const char *name = "";
    TRY(litryn_publish_qualified_symbol(c, h, &name));
    *into = name[0] ? name : NULL;
    return LITRYN_OK;
}

litryn_result litryn_publish_binding_value(collector *c, litryn_authored_entry e,
                                           litryn_authored_entry_kind expected,
                                           litryn_authored_handle *out)
{
    litryn_authored_node_info binding;
    TRY(litryn_publish_kind(c, e.target, LITRYN_AUTHORED_BINDING, &binding));
    if (e.kind != expected || binding.entry_count != 1)
    {
        return refuse(c, LITRYN_PUBLISHING_STRUCTURE, LITRYN_PUBLISHING_HINT_FORM);
    }
    TRY(litryn_authored_result_entry(c->authored, e.target, 0, &e));
    litryn_authored_node_info value;
    TRY(node(c, e.target, &value));
    if (e.kind != LITRYN_AUTHORED_ENTRY_VALUE || value.kind == LITRYN_AUTHORED_MISSING)
    {
        /* A missing value is refused at its option, where syntax names it. */
        return refuse(c, LITRYN_PUBLISHING_STRUCTURE, LITRYN_PUBLISHING_HINT_FORM);
    }
    *out = e.target;
    return LITRYN_OK;
}

/* Keep both the argument record used by field planners and the complete
 * declaration used by object deletion/reordering. Both refer to original bytes. */
litryn_result litryn_publish_declaration_origins(collector *c, litryn_authored_handle h,
                                                 litryn_authored_origin *record,
                                                 litryn_authored_origin *declaration)
{
    TRY(litryn_publish_whole(c, h, declaration));
    *record = *declaration;
    litryn_authored_node_info n;
    TRY(node(c, h, &n));
    if (n.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        for (size_t i = 0; i < n.origin_count; ++i)
        {
            litryn_authored_origin o;
            TRY(litryn_authored_result_origin(c->authored, h, i, &o));
            if (o.role == LITRYN_AUTHORED_ORIGIN_ARGUMENT_LIST)
            {
                *record = o;
                return LITRYN_OK;
            }
        }
        /* A declaration or use may be written with no options (they are omitted, never written
         * empty): its record is the empty point after its name, where a field is written with its
         * own parentheses. */
        for (size_t i = 0; i < n.origin_count; ++i)
        {
            litryn_authored_origin o;
            TRY(litryn_authored_result_origin(c->authored, h, i, &o));
            if (o.role == LITRYN_AUTHORED_ORIGIN_NAME)
            {
                *record = (litryn_authored_origin){.source_entry = o.source_entry,
                                                   .start = o.start + o.length,
                                                   .role = LITRYN_AUTHORED_ORIGIN_ARGUMENT_LIST};
                return LITRYN_OK;
            }
        }
        return refuse(c, LITRYN_PUBLISHING_STRUCTURE, LITRYN_PUBLISHING_HINT_FORM);
    }
    return LITRYN_OK;
}

litryn_result litryn_publish_declaration_body(collector *c, litryn_authored_handle h,
                                              litryn_authored_handle *body)
{
    litryn_authored_node_info n;
    TRY(node(c, h, &n));
    *body = litryn_authored_handle_null();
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
            if (litryn_authored_handle_is_valid(*body))
            {
                return refuse(c, LITRYN_PUBLISHING_STRUCTURE, LITRYN_PUBLISHING_HINT_FORM);
            }
            TRY(litryn_publish_kind(c, e.target, LITRYN_AUTHORED_CONTENT, &n));
            *body = e.target;
            /* n above describes Content; the enclosing iteration remains bounded
             * by its own invocation inventory. */
            TRY(node(c, h, &n));
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_publish_fields(collector *c, litryn_authored_handle h,
                                    const char *const *names, size_t count, size_t required,
                                    litryn_authored_handle *values)
{
    litryn_authored_node_info n;
    TRY(node(c, h, &n));
    const bool declaration = n.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION;
    TRY(litryn_publish_kind(
        c, h, declaration ? LITRYN_AUTHORED_CONSTRUCT_INVOCATION : LITRYN_AUTHORED_RECORD, &n));
    bool content = false;
    for (size_t i = 0; i < count; ++i)
    {
        values[i] = litryn_authored_handle_null();
    }
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(c->authored, h, i, &e));
        if (omitted(c, e.target))
        {
            continue; /* Left out: as if not written. */
        }
        if (declaration && e.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
        {
            if (content)
            {
                return refuse(c, LITRYN_PUBLISHING_STRUCTURE, LITRYN_PUBLISHING_HINT_FORM);
            }
            content = true;
            size_t at = 0;
            while (at < count && strcmp(names[at], "body"))
            {
                ++at;
            }
            if (at < count)
            {
                if (litryn_authored_handle_is_valid(values[at]))
                {
                    return litryn_publish_refuse_at(c, LITRYN_PUBLISHING_DUPLICATE, e.target,
                                                    LITRYN_PUBLISHING_HINT_OPTION_TWICE);
                }
                values[at] = e.target;
            }
            else
            {
                const char *command = "";
                TRY(litryn_publish_name(c, h, &command));
                if (strcmp(command, "page") && strcmp(command, "group") &&
                    strcmp(command, "artwork") && strcmp(command, "spread"))
                {
                    return refuse(c, LITRYN_PUBLISHING_STRUCTURE, LITRYN_PUBLISHING_HINT_FORM);
                }
            }
            continue;
        }
        litryn_authored_handle value;
        litryn_authored_node_info target;
        TRY(node(c, e.target, &target));
        if (declaration && e.kind == LITRYN_AUTHORED_ENTRY_ARGUMENT &&
            target.kind != LITRYN_AUTHORED_BINDING)
        {
            /* The subject, written first without its name: the slot spelled "*name". */
            size_t at = 0;
            while (at < count && names[at][0] != '*')
            {
                ++at;
            }
            if (i != 0 || at == count || target.kind != LITRYN_AUTHORED_POSITIONAL_ARGUMENT ||
                target.entry_count != 1)
            {
                /* A value with no name past the subject is that option's problem. */
                litryn_authored_origin unnamed;
                TRY(litryn_publish_whole(c, e.target, &unnamed));
                return target.kind == LITRYN_AUTHORED_POSITIONAL_ARGUMENT
                           ? hinted(c, unnamed, LITRYN_PUBLISHING_HINT_POSITIONAL)
                           : refuse(c, LITRYN_PUBLISHING_STRUCTURE, LITRYN_PUBLISHING_HINT_FORM);
            }
            litryn_authored_entry inner;
            TRY(litryn_authored_result_entry(c->authored, e.target, 0, &inner));
            values[at] = inner.target;
            continue;
        }
        TRY(litryn_publish_binding_value(
            c, e, declaration ? LITRYN_AUTHORED_ENTRY_ARGUMENT : LITRYN_AUTHORED_ENTRY_FIELD,
            &value));
        const char *spelling = "";
        TRY(litryn_publish_name(c, e.target, &spelling));
        if (declaration && !strcmp(spelling, "body"))
        {
            return refuse(c, LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_BODY_OPTION);
        }
        /* A subject is written first without its name (LANGUAGE §2): its name is no option. */
        size_t at = 0;
        while (at < count && (names[at][0] == '*' || strcmp(names[at], spelling)))
        {
            ++at;
        }
        if (at == count)
        {
            const char *owner = "";
            if (declaration)
            {
                TRY(litryn_publish_name(c, h, &owner));
            }
            litryn_authored_origin spelled;
            TRY(litryn_publish_whole(c, e.target, &spelled));
            const litryn_result refused = hinted(c, spelled, LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION);
            /* A subject written twice is that problem (3330), not an unknown option. */
            TRY(litryn_publish_lowering_issue_at(c, e.target));
            return refused;
        }
        if (litryn_authored_handle_is_valid(values[at]))
        {
            return litryn_publish_refuse_at(c, LITRYN_PUBLISHING_DUPLICATE, e.target,
                                            LITRYN_PUBLISHING_HINT_OPTION_TWICE);
        }
        values[at] = value;
    }
    for (size_t i = 0; i < required; ++i)
    {
        if (!litryn_authored_handle_is_valid(values[i]))
        {
            /* A call lacks an option (3412), its call left out; a record value a field (3416),
             * its option or list item left out. */
            return litryn_publish_refuse_at(c, LITRYN_PUBLISHING_STRUCTURE, h,
                                            declaration ? LITRYN_PUBLISHING_HINT_OPTION_REQUIRED
                                                        : LITRYN_PUBLISHING_HINT_FIELD_REQUIRED);
        }
    }
    return LITRYN_OK;
}

/* Whether style `at` of `styles` (with its base chain) can be a first line's style (LANGUAGE
 * §4): it sets some text the line can take, what shaping and paint read, and never the language,
 * which chose the paragraph's breaks, nor lines drawn under or over the text. */
bool litryn_publish_first_line_admits(const litryn_publishing_style *styles, size_t count,
                                      size_t at)
{
    const unsigned takes =
        (1u << LITRYN_PRESENTATION_FAMILY) | (1u << LITRYN_PRESENTATION_SIZE) |
        (1u << LITRYN_PRESENTATION_STRONG) | (1u << LITRYN_PRESENTATION_EMPHASIS) |
        (1u << LITRYN_PRESENTATION_COLOR) | (1u << LITRYN_PRESENTATION_TRACKING) |
        (((1u << (LITRYN_PRESENTATION_STYLISTIC_SETS + 1)) - 1) &
         ~((1u << LITRYN_PRESENTATION_CAPS) - 1)) |
        (((1u << (LITRYN_PRESENTATION_SLANT + 1)) - 1) &
         ~((1u << LITRYN_PRESENTATION_BASELINE_SHIFT) - 1)) |
        (1u << LITRYN_PRESENTATION_FEATURES);
    unsigned set = 0;
    for (size_t depth = 0; at < count && depth < count; ++depth) /* A chain is acyclic. */
    {
        set |= styles[at].property_specified;
        at = styles[at].base;
    }
    return (set & takes) && !(set & ~takes);
}

/* Shadows and glows (LANGUAGE §5), exactly or not at all: a shaded group holds only what its
 * raster covers (filled and stroked shapes, images, placed SVGs, frames' text, artworks' uses and
 * groups of them, clipped, masked, at an opacity and with effects of their own); a placed PDF page,
 * whose content nothing reads, is refused. In a page's body inside groups that at most move it,
 * its leaves' bounds, in its parent's coordinates and a 1200th of an inch wider each way than any
 * rounding paint does, are kept for paint, and each effect's grid is within the raster's
 * arithmetic (LITRYN_EFFECT_SIDE pixels a side); its memory is the document's, charged as paint
 * computes it; what the graph cannot bound (text, a use, a group's own effects) paint bounds
 * where it draws it (`shade_paint_bounds`); anywhere else (an artwork's uses, a flow's page, a
 * turned or scaled parent) paint draws each occurrence in page space and bounds and sizes it there
 * (`shade_device`). Every refusal is located at the option. */
static litryn_result shade_row(collector *c, size_t i)
{
    litryn_publishing *m = c->model;
    litryn_publishing_node *nodes = m->nodes.data;
    const litryn_publishing_owner *owners = m->owners.data;
    const litryn_publishing_graphic *graphics = m->graphics.data;
    const litryn_publishing_image *images = m->images.data;
    const litryn_publishing_resource *resources = m->resources.data;
    litryn_publishing_effect *e =
        litryn_publish_effect_mut(m, i); /* The neutral effect is not shaded. */
    if (nodes[i].kind != LITRYN_PUBLISHING_NODE_GROUP || !e || !litryn_publishing_effect_shaded(e))
    {
        return LITRYN_OK;
    }
    const litryn_authored_origin at =
        e->shade[LITRYN_PUBLISHING_SHADOW].present ? e->shade[LITRYN_PUBLISHING_SHADOW].binding
        : e->shade[LITRYN_PUBLISHING_GLOW].present ? e->shade[LITRYN_PUBLISHING_GLOW].binding
                                                   : e->feather_binding;
    const litryn_affine parent =
        nodes[i].parent == SIZE_MAX ? litryn_affine_identity() : nodes[nodes[i].parent].content;
    /* One raster in the parent's coordinates serves a group in a page's body that its parents
     * at most move; any other is drawn per occurrence in page space at paint. */
    e->shade_device = owners[nodes[i].owner].kind != LITRYN_PUBLISHING_OWNER_PAGE ||
                      !litryn_affine_is_translation(&parent);
    e->shade_paint_bounds = false;
    int64_t box[4] = {INT64_MAX, INT64_MAX, INT64_MIN, INT64_MIN};
    for (size_t k = i; k < nodes[i].end; ++k)
    {
        const litryn_publishing_node *n = &nodes[k];
        bool drawn = n->kind == LITRYN_PUBLISHING_NODE_GROUP;
        int64_t reach = 0; /* How far a stroke paints beyond its outline, in its own units. */
        if (n->kind == LITRYN_PUBLISHING_NODE_GROUP && k != i &&
            litryn_publishing_effect_shaded(litryn_publish_effect_of(m, n)))
        {
            /* Effects of its own inside the group's, which paint beyond its leaves: their
             * pixels or copies are content, bounded at paint. */
            e->shade_paint_bounds = true;
        }
        else if (n->kind == LITRYN_PUBLISHING_NODE_INSTANCE ||
                 n->kind == LITRYN_PUBLISHING_NODE_FRAME || n->kind == LITRYN_PUBLISHING_NODE_TEXT)
        {
            /* Artwork instances have their own transforms. Text covers by
             * its glyph outlines and stroke. Paint bounds both after layout. */
            e->shade_paint_bounds = true;
            continue;
        }
        else if (n->kind == LITRYN_PUBLISHING_NODE_GRAPHIC)
        {
            const litryn_publishing_graphic *g = &graphics[n->object];
            if (!(g->paints & LITRYN_PUBLISHING_FILLED) && !(g->paints & LITRYN_PUBLISHING_STROKED))
            {
                continue; /* Paints nothing. */
            }
            /* A stroke with a width, its pen round or not (the raster maps a skewed one). */
            drawn = !(g->paints & LITRYN_PUBLISHING_STROKED) ||
                    (litryn_publish_stroke_reach(m, g, &reach) && reach > 0);
        }
        else if (n->kind == LITRYN_PUBLISHING_NODE_IMAGE)
        {
            /* An image covers by its pixels, a PNG that can be transparent by its alpha (which
             * a hard shade copies as a mask), a placed SVG by its drawing, clipped to its
             * window; a placed PDF page's content is read by nothing. */
            const litryn_publishing_resource *r = &resources[images[n->object].resource];
            drawn = litryn_publish_resource_pixels(r) || litryn_publish_resource_drawing(r);
        }
        if (!drawn)
        {
            return hinted(c, at, LITRYN_PUBLISHING_HINT_EFFECT_CONTENT);
        }
        if (n->kind == LITRYN_PUBLISHING_NODE_GROUP || e->shade_device)
        {
            continue; /* Bounded at paint, in page space. */
        }
        exact_box extent;
        TRY(litryn_publish_leaf_extent(c, nodes, k, &extent));
        for (size_t q = 0; extent.any && q < 4; ++q)
        {
            int64_t x = 0;
            int64_t y = 0;
            int64_t px;
            int64_t py;
            const litryn_result corner =
                litryn_publish_signed_units((q & 1u ? extent.hi : extent.lo)[0].as.length, &x) ==
                        LITRYN_OK
                    ? litryn_publish_signed_units((q & 2u ? extent.hi : extent.lo)[1].as.length, &y)
                    : LITRYN_ERROR_LIMIT;
            /* Widened by a stroke's reach before the map, so turned with it. */
            x += corner == LITRYN_OK ? (q & 1u ? reach : -reach) : 0;
            y += corner == LITRYN_OK ? (q & 2u ? reach : -reach) : 0;
            if (corner != LITRYN_OK ||
                litryn_affine_apply(&n->world, x, y, &px, &py) != LITRYN_OK ||
                px < -(INT64_C(1) << 44) || px > (INT64_C(1) << 44) || py < -(INT64_C(1) << 44) ||
                py > (INT64_C(1) << 44))
            {
                return hinted(c, at, LITRYN_PUBLISHING_HINT_EFFECT_SIZE);
            }
            box[0] = px < box[0] ? px : box[0];
            box[1] = py < box[1] ? py : box[1];
            box[2] = px > box[2] ? px : box[2];
            box[3] = py > box[3] ? py : box[3];
        }
    }
    memset(e->shade_bounds, 0, sizeof(e->shade_bounds));
    if (box[0] > box[2] || e->shade_device)
    {
        return LITRYN_OK; /* Nothing painted, or bounded and sized per occurrence at paint. */
    }
    /* Raster space is the parent's children's: the page moved back by `parent`. */
    const int64_t slack = LITRYN_AFFINE_ONE / 1200 + 1;
    const int64_t moved[2] = {parent.e, parent.f};
    for (size_t k = 0; k < 4; ++k)
    {
        e->shade_bounds[k] = box[k] - moved[k % 2] + (k < 2 ? -slack : slack);
    }
    for (unsigned which = 0; which < LITRYN_PUBLISHING_SHADES; ++which)
    {
        if (!e->shade[which].present || e->shade[which].hard)
        {
            continue; /* A hard shade is vector: no pixels. */
        }
        litryn_effect_grid grid;
        const litryn_result planned =
            litryn_effect_plan(e->shade_bounds, e->shade[which].blur_units, &grid);
        if (planned == LITRYN_ERROR_LIMIT)
        {
            return hinted(c, e->shade[which].binding, LITRYN_PUBLISHING_HINT_EFFECT_SIZE);
        }
        TRY(planned);
    }
    if (e->has_feather)
    {
        litryn_effect_grid grid;
        const litryn_result planned = litryn_effect_plan(e->shade_bounds, e->feather_units, &grid);
        if (planned == LITRYN_ERROR_LIMIT)
        {
            return hinted(c, e->feather_binding, LITRYN_PUBLISHING_HINT_EFFECT_SIZE);
        }
        TRY(planned);
    }
    return LITRYN_OK;
}

litryn_result litryn_publish_shade_rows(collector *c)
{
    for (size_t i = 0; i < c->model->nodes.length; ++i)
    {
        TRY(litryn_publish_past(c, shade_row(c, i)));
    }
    return LITRYN_OK;
}

/* A root \\include, `h`. The file it takes in was spliced behind it by composition
 * (litryn_library_book_compose); the graph reads what that holds, never the call. One that took
 * none is refused as the book says, and so left out. */
static litryn_result include_statement(collector *c, litryn_authored_handle h)
{
    const litryn_library_unread *const all = c->model->unread.data;
    const size_t count = c->model->unread.length;
    litryn_authored_origin whole;
    TRY(litryn_publish_whole(c, h, &whole));
    for (size_t i = 0; i < count; ++i)
    {
        const size_t at = (c->unread + i) % count;
        if (all[at].whole.source_entry == whole.source_entry && all[at].whole.start == whole.start)
        {
            c->unread = at + 1;
            c->report.origin = all[at].at;
            c->report.dependency = all[at].dependency;
            return refuse(c, all[at].outcome, all[at].hint);
        }
    }
    ++c->includes;
    return LITRYN_OK;
}

/* Root statement `i`, node `h`: what may stand there (LANGUAGE §3) is among the declarations, a
 * `\\use`, `\\let` or `\\font` read. */
static litryn_result root_statement(collector *c, litryn_authored_handle h, size_t i)
{
    litryn_publishing *m = c->model;
    if (omitted(c, h))
    {
        return LITRYN_OK; /* Left out: as if not written. */
    }
    litryn_authored_node_info n;
    TRY(node(c, h, &n));
    /* A root child of an included file (LANGUAGE §7, Includes) stands in its own bytes. */
    litryn_authored_origin standing = {0};
    if (n.origin_count)
    {
        TRY(litryn_authored_result_origin(c->authored, h, 0, &standing));
    }
    const bool included = standing.source_entry != litryn_authored_result_main_entry(c->authored);
    bool declaration = litryn_authored_handle_equal(h, m->configuration);
    if (included && !declaration)
    {
        /* A used library's `\\artwork`, read in its names (litryn_publish_library_declared). */
        TRY(library_entry(c, standing.source_entry, &declaration));
    }
    if (!declaration && n.kind == LITRYN_AUTHORED_LUA && !c->setup)
    {
        declaration = c->setup = true;
    }
    if (!declaration && n.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        const char *command = "";
        bool simple;
        TRY(litryn_publish_simple_name(c, h, &command, &simple));
        if (simple && !strcmp(command, "document"))
        {
            /* The main file's first \\document configures; every other is left out (LANGUAGE §7).
             */
            return litryn_publish_included_refusal(c, h,
                                                   included
                                                       ? LITRYN_PUBLISHING_HINT_INCLUDED_DOCUMENT
                                                       : LITRYN_PUBLISHING_HINT_DOCUMENT_TWICE);
        }
        if (simple && !strcmp(command, "include"))
        {
            TRY(include_statement(c, h));
        }
        const litryn_built_in_command *built_in =
            simple ? litryn_command_find((const unsigned char *)command, strlen(command)) : NULL;
        declaration = built_in && ((unsigned)built_in->stands & litryn_command_root().stands) != 0;
        if (declaration && !strcmp(command, "use"))
        {
            TRY(litryn_publish_use_declaration(c, h));
        }
        if (declaration && !strcmp(command, "let"))
        {
            TRY(litryn_publish_value_declaration(c, h));
        }
        if (declaration && !strcmp(command, "font"))
        {
            TRY(litryn_publish_font_declaration(c, h));
        }
    }
    return declaration ? litryn_vector_append(&m->declarations, &i, 1)
                       : litryn_publish_root_content(c, h, &n);
}

/* Value `at` resolves, used or not, so a broken one is located where it stands. */
static litryn_result value_alone(collector *c, litryn_authored_handle h, size_t at)
{
    (void)h;
    if (litryn_publish_value_out(c, at))
    {
        return LITRYN_OK; /* Left out: as if not written. */
    }
    c->names_read = 0;
    TRY(litryn_publish_value_resolve(c, at));
    const litryn_value_row *option = litryn_publish_value_word(c, at);
    const litryn_publishing_value *v = (const litryn_publishing_value *)c->model->values.data + at;
    return option ? word_name(c, v->declaration, option) : LITRYN_OK;
}

/* The paper's colour (LANGUAGE §5), `value`: any colour, a shared one included; `paper` itself is
 * white here. */
static litryn_result document_paper(collector *c, litryn_authored_handle value, size_t i)
{
    (void)i;
    litryn_publishing *m = c->model;
    if (!litryn_authored_handle_is_valid(value) || omitted(c, value))
    {
        return LITRYN_OK;
    }
    TRY(litryn_publish_whole(c, value, &m->paper_origin));
    litryn_color_evaluation e;
    TRY(litryn_publish_color_required(c, value, &e));
    m->paper_rgb = e.rgb;
    m->paper_set = true;
    litryn_authored_node_info spelled;
    TRY(node(c, value, &spelled));
    return spelled.kind == LITRYN_AUTHORED_SYMBOL ? litryn_publish_name(c, value, &m->paper_name)
                                                  : LITRYN_OK;
}

/* The document's footnote area (LANGUAGE "Notes"), which every text owner inherits. */
static litryn_result document_notes(collector *c, litryn_authored_handle h, size_t i)
{
    (void)h;
    (void)i;
    const litryn_authored_handle none = litryn_authored_handle_null();
    litryn_publishing_note_area written;
    TRY(litryn_publish_note_area_field(
        c, omitted(c, c->document_note_rule) ? none : c->document_note_rule,
        omitted(c, c->document_note_space) ? none : c->document_note_space, &written));
    c->model->document_notes = litryn_publish_note_defaults();
    litryn_publish_note_area_over(&c->model->document_notes, &written);
    return LITRYN_OK;
}

/* The document's baseline grid, or with `start` where it starts (LANGUAGE §8), `value`. */
static litryn_result document_grid(collector *c, litryn_authored_handle value, size_t start)
{
    return litryn_authored_handle_is_valid(value) && !omitted(c, value)
               ? litryn_publish_baseline_grid(c, (unsigned)start, value)
               : LITRYN_OK;
}

static litryn_result value_fields(collector *c, litryn_authored_handle h, size_t at)
{
    (void)h;
    return litryn_publish_value_out(c, at) ? LITRYN_OK : litryn_publish_record_fields(c, at);
}

/* The declarations that add pages, texts and artworks, each with its reader. */
static const struct
{
    const char *name;
    litryn_result (*append)(collector *, litryn_authored_handle);
} declarations_read[] = {{"page", litryn_publish_page},
                         {"paginate", litryn_publish_sequence_declaration},
                         {"story", litryn_publish_story},
                         {"artwork", litryn_publish_artwork_declaration},
                         {"spread", litryn_publish_spread_declaration}};

#define DECLARATIONS_READ (sizeof(declarations_read) / sizeof(*declarations_read))

static size_t declaration_reader(const char *command)
{
    size_t at = 0;
    while (at < DECLARATIONS_READ && strcmp(command, declarations_read[at].name))
    {
        ++at;
    }
    return at;
}

bool litryn_publish_declares(const char *command)
{
    return declaration_reader(command) < DECLARATIONS_READ;
}

static litryn_result declaration_read(collector *c, litryn_authored_handle h, size_t i)
{
    (void)i;
    const char *command = "";
    if (omitted(c, h))
    {
        return LITRYN_OK; /* Left out: as if not written. */
    }
    TRY(litryn_publish_name(c, h, &command));
    return declarations_read[declaration_reader(command)].append(c, h);
}

litryn_result litryn_publish_declaration(collector *c, litryn_authored_handle h)
{
    return litryn_publish_node_unit(c, declaration_read, h, 0);
}

static litryn_result style_read(collector *c, litryn_authored_handle h, size_t i)
{
    (void)i;
    return omitted(c, h) ? LITRYN_OK : litryn_publish_named_style(c, h);
}

litryn_result litryn_publish_style_statement(collector *c, litryn_authored_handle h)
{
    return litryn_publish_node_unit(c, style_read, h, 0);
}

static litryn_result collect(collector *c)
{
    litryn_publishing *m = c->model;
    /* Every document builds this graph, at any number of authored nodes (DEVELOPMENT "No artificial
     * limits"): its work is one walk of the declarations and their bodies. */
    if (!c->builds->text_read)
    {
        TRY(litryn_publish_text_chunks(c, true));
        TRY(litryn_publish_leave_out_unwritten(c));
    }
    c->producer_defaults = litryn_publish_sequence_defaults();
    m->document_width = c->producer_defaults.lengths[LITRYN_PUBLISHING_SEQUENCE_WIDTH];
    m->document_height = c->producer_defaults.lengths[LITRYN_PUBLISHING_SEQUENCE_HEIGHT];
    c->document_decorations = litryn_authored_handle_null();
    c->inherited_decorations = litryn_authored_handle_null();
    for (size_t k = 0; k < 2; ++k)
    {
        c->document_margin_texts[k] = litryn_authored_handle_null();
        for (size_t level = 0; level < LITRYN_MARGIN_TEXT_LEVELS; ++level)
        {
            c->margin_texts[level][k] = litryn_authored_handle_null();
        }
    }
    TRY(litryn_publish_root_configuration(c));
    TRY(litryn_publishing_setup(NULL, c->authored, &m->setup));
    litryn_authored_handle root;
    TRY(litryn_authored_result_root_content(c->authored, &root));
    litryn_authored_node_info info;
    TRY(node(c, root, &info));
    for (size_t i = 0; i < info.child_count; ++i)
    {
        litryn_authored_handle h;
        TRY(litryn_authored_result_child(c->authored, root, i, &h));
        TRY(litryn_publish_node_unit(c, root_statement, h, i));
    }
    TRY(litryn_publish_stage(c, LITRYN_OK));
    if (c->includes && (c->module || c->includes + 1 + c->libraries !=
                                         litryn_authored_result_file_count(c->authored)))
    {
        /* Uncomposed: built without the files it includes, it would drop their pages. A library
         * includes none: its admission refuses an \\include first. */
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    m->has_lua = litryn_publish_lua_declared(m, false);
    m->outside.lua_stands_in = m->outside.lua_stands_in && m->has_lua;
    TRY(litryn_publish_stage(c, litryn_publish_collect_names(c)));
    /* `house.margin` reads a library and `card.width` a record: a value and a library may not
     * share a name (LANGUAGE §12, "Names"). */
    for (size_t i = 0; i < m->uses.length; ++i)
    {
        const char *library = ((const litryn_publishing_use *)m->uses.data)[i].library;
        const size_t named = litryn_publish_value_called(c, library, strlen(library));
        if (named != SIZE_MAX)
        {
            const litryn_publishing_value *v = (const litryn_publishing_value *)m->values.data;
            TRY(litryn_publish_past(
                c, hinted(c, v[named].declaration, LITRYN_PUBLISHING_HINT_DECLARATION_NAME)));
        }
    }
    TRY(litryn_publish_stage(c, LITRYN_OK));
    /* Every value resolves; a library's fields are there first, which a value may read
     * (`house.card.width * 2`). */
    TRY(litryn_publish_merge_library_fields(c));
    for (size_t i = 0; i < m->values.length; ++i)
    {
        TRY(litryn_publish_unit(c, ((litryn_publishing_value *)m->values.data)[i].declaration,
                                value_alone, litryn_authored_handle_null(), i));
    }
    TRY(litryn_publish_stage(c, LITRYN_OK));
    TRY(litryn_publish_command_choices(c));
    TRY(litryn_publish_lua_text_calls(c));
    c->asked = &c->settings_asked;
    TRY(litryn_publish_unit(c, m->document_whole, document_paper, c->paper_value, 0));
    TRY(litryn_publish_unit(c, m->document_whole, document_notes, litryn_authored_handle_null(),
                            0));
    for (size_t start = 0; start < 2; ++start)
    {
        TRY(litryn_publish_unit(c, m->document_whole, document_grid, c->document_grid[start],
                                start));
    }
    c->asked = NULL;
    TRY(c->asked_status);
    for (size_t i = 0; i < m->values.length; ++i)
    {
        TRY(litryn_publish_unit(c, ((litryn_publishing_value *)m->values.data)[i].declaration,
                                value_fields, litryn_authored_handle_null(), i));
    }
    TRY(litryn_publish_stage(c, LITRYN_OK));
    litryn_publish_drop_outline_uses(c);
    /* Styles first: an object reads its style wherever that is declared (LANGUAGE §6). */
    TRY(litryn_publish_declaration_rows(c, root, info.child_count));
    TRY(litryn_publish_closes(c));
    if (!c->module)
    {
        TRY(litryn_publish_stage(c, litryn_publish_element_paragraphs(c)));
        TRY(litryn_publish_stage(c, litryn_publish_figure_images(c)));
        TRY(litryn_publish_stage(c, litryn_publish_generated_pictures(c, true)));
    }
    TRY(litryn_publish_stage(c, litryn_publish_finish_graph(c)));
    TRY(litryn_publish_bind_owners(m));
    if (c->report.outcome == LITRYN_PUBLISHING_READY && !c->module)
    {
        TRY(litryn_publish_stage(c, litryn_publish_collect_warnings(c)));
    }
    if (c->report.outcome != LITRYN_PUBLISHING_READY)
    {
        return LITRYN_OK;
    }
    TRY(litryn_publish_asked(c));
    return litryn_publish_index(c);
}

litryn_result litryn_publish_closes(collector *c)
{
    litryn_publishing *m = c->model;
    const size_t *declarations = m->declarations.data;
    litryn_authored_handle root;
    TRY(litryn_authored_result_root_content(c->authored, &root));
    /* New declarations follow the last declaration. */
    size_t insertion = litryn_source_length(m->source);
    for (size_t d = m->declarations.length; d-- > 0;)
    {
        litryn_authored_handle last;
        litryn_authored_origin o;
        TRY(litryn_authored_result_child(c->authored, root, declarations[d], &last));
        TRY(litryn_publish_whole(c, last, &o));
        if (o.source_entry == 0) /* The main file's own: an included file's are not its bytes. */
        {
            insertion = o.start + o.length;
            break;
        }
    }
    m->frames_close = m->graphics_close = insertion;
    return LITRYN_OK;
}

litryn_result litryn_publish_index(collector *c)
{
    litryn_publishing *m = c->model;
    TRY(litryn_publish_build_semantics(c));
    if (c->module)
    {
        return LITRYN_OK;
    }
    /* Each inline format with nothing in it, which its text's reading found. */
    litryn_semantic_records_cursor records = {0};
    litryn_authored_origin empty;
    bool warned = m->semantics.pictureless;
    while (litryn_semantic_next_empty(&m->semantics, &records, &empty))
    {
        TRY(litryn_publish_warn(c, LITRYN_PUBLISHING_WARNING_EMPTY_BODY, empty));
        warned = true;
    }
    litryn_semantic_cursor figures =
        litryn_semantic_from(&m->semantics, 0, 1u << LITRYN_SEMANTIC_FIGURE);
    const litryn_semantic_entry *figure = NULL;
    while (m->semantics.pictureless && (figure = litryn_semantic_next(&figures)) != NULL)
    {
        if (figure->pictureless)
        {
            TRY(litryn_publish_warn(c, LITRYN_PUBLISHING_WARNING_NO_PICTURE,
                                    litryn_semantic_origin(&m->semantics, figure)));
        }
    }
    if (warned)
    {
        litryn_publish_sort_warnings(m);
    }
    return LITRYN_OK;
}

litryn_publishing *litryn_publishing_retain(litryn_publishing *p)
{
    ++p->shared;
    return p;
}

litryn_result litryn_publish_view(litryn_allocator allocator, const litryn_publishing *base,
                                  litryn_publishing **out)
{
    TRY(litryn_allocate(allocator, sizeof(**out), _Alignof(litryn_publishing), (void **)out));
    **out = *base;
    (*out)->allocator = allocator;
    /* A view is also a holder. Its rows must stay put during its whole life. */
    (*out)->borrowed = litryn_publishing_retain((litryn_publishing *)base);
    (*out)->shared = 0;
    return LITRYN_OK;
}

void litryn_publishing_destroy(litryn_publishing *p)
{
    if (p && p->shared)
    {
        --p->shared;
    }
    else if (p && p->borrowed)
    {
        if (p->stand)
        {
            litryn_publish_text_view_free(p);
        }
        else
        {
            litryn_deallocate(p->allocator, p->left_out, p->left_out_count, 1);
        }
        litryn_publishing_destroy(p->borrowed);
        litryn_deallocate(p->allocator, p, sizeof(*p), _Alignof(litryn_publishing));
    }
    else if (p)
    {
        litryn_semantic_index_destroy(&p->semantics);
        litryn_publish_rows_destroy(p->rows);
        litryn_held_names_destroy(&p->names);
        litryn_held_names_destroy(&p->asked_names);
        litryn_command_manifest_destroy(p->commands);
        litryn_publish_inputs_drop(p);
        litryn_publish_tables_destroy(p);
        litryn_publish_text_chunks_destroy(&p->text_chunks);
        litryn_publish_page_chunks_destroy(p);
        litryn_tab_table_destroy(&p->tab_lists);
        litryn_vector_destroy(&p->unread);
        litryn_stop_table_destroy(&p->stop_lists);
        litryn_authored_result_destroy(p->read);
        if (p->left_out)
        {
            litryn_deallocate(p->allocator, p->left_out, p->left_out_count, 1);
        }
        litryn_deallocate(p->allocator, p, sizeof(*p), _Alignof(litryn_publishing));
    }
}

_Static_assert(LITRYN_COMMAND_MANIFEST_MAX_LEVELS == LITRYN_PUBLISHING_EVALUATION_DEPTH,
               "what a declaration may nest is what evaluating a call of it takes");

/* The problem of a `\\command` that cannot be declared as written, at what of it is wrong. */
static litryn_result command_refused(collector *c, litryn_authored_handle declaration, size_t i)
{
    (void)declaration;
    const litryn_command_refusal *const found =
        (const litryn_command_refusal *)c->commands_refused.data + i;
    litryn_authored_origin at;
    TRY(litryn_publish_whole(
        c, litryn_authored_handle_is_valid(found->subject) ? found->subject : found->declaration,
        &at));
    switch (found->outcome)
    {
        case LITRYN_COMMAND_MANIFEST_DUPLICATE:
            return hinted(c, at, LITRYN_PUBLISHING_HINT_DECLARATION_NAME);
        case LITRYN_COMMAND_MANIFEST_NAME:
        case LITRYN_COMMAND_MANIFEST_LIMIT:
            return hinted(c, at, LITRYN_PUBLISHING_HINT_COMMAND_DECLARATION);
        default:
            return hinted(c, at, LITRYN_PUBLISHING_HINT_COMMAND_FORM);
    }
}

/* The document's `\\command`s, read as data: value functions in fields read them without running
 * Lua. One that cannot be declared as written is left out. */
static litryn_result command_declarations(collector *c)
{
    litryn_publishing *m = c->model;
    litryn_command_manifest_report r;
    TRY(litryn_command_manifest_collect(m->allocator, m->source, m->id, m->authored,
                                        &c->commands_refused, &r));
    m->commands = r.result;
    const litryn_command_refusal *const found = c->commands_refused.data;
    for (size_t i = 0; i < c->commands_refused.length; ++i)
    {
        if (!omitted(c, found[i].declaration))
        {
            TRY(litryn_publish_node_unit(c, command_refused, found[i].declaration, i));
        }
    }
    return LITRYN_OK;
}

void litryn_publish_reader(collector *out, litryn_publishing *p, const graph_source *from,
                           graph_builds *b)
{
    *out =
        (collector){.model = p,
                    .decorations = litryn_authored_handle_null(),
                    .paper_value = litryn_authored_handle_null(),
                    .document_note_rule = litryn_authored_handle_null(),
                    .document_note_space = litryn_authored_handle_null(),
                    .document_grid = {litryn_authored_handle_null(), litryn_authored_handle_null()},
                    .document_base = litryn_authored_handle_null(),
                    .scope = SIZE_MAX,
                    .bound_read = SIZE_MAX,
                    .authored = from->authored,
                    .module = from->module,
                    .lua = from->lua,
                    .pictures = from->pictures,
                    .derive = from->derive,
                    .builds = b,
                    .occurrences = from->occurrences,
                    /* The graph spans the whole document: only its depth is fixed (DEVELOPMENT "No
                       artificial limits"). */
                    .budget = {.max_visits = SIZE_MAX,
                               .max_bytes = SIZE_MAX,
                               .max_records = SIZE_MAX,
                               .max_depth = LITRYN_PUBLISHING_EVALUATION_DEPTH,
                               .max_logical = SIZE_MAX,
                               .max_persistent_empty = SIZE_MAX}};
}

void litryn_publish_charges(const collector *c, bool kept, litryn_publishing_report *out)
{
    const litryn_publishing *p = c->model;
    litryn_publishing_report report = c->report;
    /* Charge what each attempt produced, even if a stand-in causes
     * another attempt. The semantic index owns its entries separately. */
    report.work.made = litryn_stage_sum(report.work.made, report.text_items_made);
    report.work.made = litryn_stage_sum(report.work.made, c->budget.records);
    report.entries_numbered = p->semantics.made;
    report.work.made = litryn_stage_sum(report.work.made, report.entries_numbered);
    report.work.compared = litryn_stage_sum(report.work.compared, p->semantics.compared);
    report.work.walked = litryn_stage_sum(report.work.walked, c->budget.visits);
    if (!kept)
    {
        report.work.made = litryn_stage_sum(report.work.made, p->layer_runs.length);
        report.work.made = litryn_stage_sum(report.work.made, p->insertions.length);
        report.work.made = litryn_stage_sum(report.work.made, p->page_boundaries.length);
    }
    *out = report;
}

/* One build of the graph without what `b` leaves out: the graph, or what it refuses. What it leaves
 * out itself is in `b`, and the graph then no reading of the document without it. */
static litryn_result build_once(const graph_source *from, graph_builds *b,
                                litryn_publishing_report *out)
{
    const litryn_allocator allocator = from->allocator;
    litryn_publishing *p = NULL;
    TRY(litryn_allocate(allocator, sizeof(*p), _Alignof(litryn_publishing), (void **)&p));
    *p = (litryn_publishing){.allocator = allocator,
                             .cmyk_profile = "",
                             .source = from->source,
                             .authored = from->authored,
                             .id = from->id,
                             .libraries = from->libraries,
                             .outside = {.files = litryn_library_bank_generation(from->libraries),
                                         .lua_stands_in = from->lua && from->lua->stand_ins},
                             .revision = litryn_source_revision(from->source),
                             .configuration = litryn_authored_handle_null(),
                             .reading_order = litryn_authored_handle_null(),
                             .document_style = SIZE_MAX,
                             .document_style_id = "",
                             .paper_name = "",
                             .text_chunks = b->text_chunks};
    p->setup = litryn_authored_handle_null();
    b->text_chunks = (litryn_vector){0};
    if (from->derive && from->derive->rows)
    {
        /* The rows it takes name what they named. */
        litryn_held_names_share(&p->names, &from->derive->last->names);
    }
    else
    {
        litryn_held_names_init(&p->names, allocator);
    }
    litryn_held_names_init(&p->asked_names, allocator);
    collector c;
    litryn_publish_reader(&c, p, from, b);
    litryn_result status = litryn_semantic_index_init(&p->semantics, allocator);
    status = status == LITRYN_OK ? litryn_tab_table_init(&p->tab_lists, allocator) : status;
    status = status == LITRYN_OK ? litryn_publish_unread_keep(p, from->book) : status;
    status = status == LITRYN_OK ? litryn_stop_table_init(&p->stop_lists, allocator) : status;
    status = status == LITRYN_OK ? litryn_publish_tables_init(&c, false) : status;
    /* Offset zero is the empty string, every string's before one is held. */
    status = status == LITRYN_OK ? litryn_vector_append(&p->strings, "", 1) : status;
    status = status == LITRYN_OK ? command_declarations(&c) : status;
    status = status == LITRYN_OK ? collect(&c) : status;
    const bool told = c.ended || c.stood_in; /* What it refused is left out already. */
    if (status == LITRYN_ERROR_INVALID_ARGUMENT && !told &&
        c.report.outcome >= LITRYN_PUBLISHING_STRUCTURE)
    {
        status = litryn_publish_name_refusal(&c);
    }
    if ((b->noted != b->began || b->apart) && (status == LITRYN_OK || told))
    {
        /* What it left out, the next build reads the document without; and of pictures spelled
         * alike it draws one again. */
        c.report.outcome = LITRYN_PUBLISHING_STRUCTURE;
        status = LITRYN_OK;
    }
    if (status == LITRYN_OK && c.lua_missed && (!c.lua || !c.lua->stand_ins) &&
        c.report.outcome != LITRYN_PUBLISHING_DEPENDENCY)
    {
        /* A stand-in reached the graph, and anything refused after it may be its doing: the
         * first call without a value stands for all of them until they have one. */
        c.report = (litryn_publishing_report){.outcome = LITRYN_PUBLISHING_UNSUPPORTED,
                                              .origin = c.lua_miss,
                                              .hint = LITRYN_PUBLISHING_HINT_LUA_TRUST};
    }
    if (status == LITRYN_OK && c.report.outcome == LITRYN_PUBLISHING_READY)
    {
        status = litryn_publish_keep_left_out(&c);
        status = status == LITRYN_OK ? litryn_publish_placed_columns(p) : status;
        status = status == LITRYN_OK ? litryn_publish_rows_stand(&c) : status;
    }
    /* A refusal's texts, held in the graph while it was built, are the report's own. */
    litryn_publishing_report report;
    litryn_publish_charges(&c, false, &report);
    litryn_held_text_init(&report.text, allocator);
    if (status == LITRYN_OK && c.report.outcome != LITRYN_PUBLISHING_READY)
    {
        status = litryn_publishing_dependency_hold(&report.text, &c.report.dependency,
                                                   &report.dependency);
    }
    litryn_publish_collector_destroy(&c);
    if (status == LITRYN_OK && c.report.outcome == LITRYN_PUBLISHING_READY)
    {
        report.result = p;
        report.origin = (litryn_authored_origin){0};
    }
    else
    {
        b->text_chunks = p->text_chunks;
        p->text_chunks = (litryn_vector){0};
        status = status == LITRYN_OK ? litryn_publish_keep_drawn(b, p) : status;
        litryn_publishing_destroy(p);
    }
    if (status == LITRYN_OK)
    {
        *out = report;
    }
    else
    {
        litryn_held_text_destroy(&report.text);
    }
    return status;
}

litryn_result litryn_publishing_dependency_hold(litryn_held_text *text,
                                                const litryn_publishing_dependency *from,
                                                litryn_publishing_dependency *out)
{
    if (!text || !from || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_dependency held = *from;
    TRY(litryn_held_text_copy(text, from->path, &held.path));
    TRY(litryn_held_text_copy(text, from->chain, &held.chain));
    *out = held;
    return LITRYN_OK;
}

void litryn_publishing_report_destroy(litryn_publishing_report *report)
{
    if (report)
    {
        litryn_publishing_destroy(report->result);
        litryn_held_text_destroy(&report->text);
        *report = (litryn_publishing_report){0};
    }
}

/* The rest of the document cannot be built without what was left out: it refuses at its first
 * problem, as it would with none standing in; at its first missing file when one is, which its host
 * may still supply. */
static litryn_result refuse_at_first(const graph_builds *b, litryn_publishing_report *out)
{
    const litryn_publishing_problem *first = b->problems.data;
    size_t k = 0;
    while (b->missing.length && k < b->problems.length &&
           first[k].outcome != LITRYN_PUBLISHING_DEPENDENCY)
    {
        ++k;
    }
    const bool file = b->missing.length && k < b->problems.length;
    first += file ? k : 0;
    litryn_publishing_report_destroy(out);
    *out = (litryn_publishing_report){
        .outcome = first->outcome, .origin = first->origin, .hint = first->hint};
    litryn_held_text_init(&out->text, b->allocator);
    return file ? litryn_publishing_dependency_hold(
                      &out->text, (const litryn_publishing_dependency *)b->missing.data,
                      &out->dependency)
                : LITRYN_OK;
}

/* A document's graph with each problem outside its text standing in (LANGUAGE "Problems and their
 * stand-ins"): a refusal whose problem is an option's, a declaration's or an object's leaves out
 * what it is in, and the graph is built again without it. A stage of the build goes on past what it
 * leaves out (litryn_publish_unit), so it finds all that is wrong with what it reads, and the build
 * ends behind it. How often a document is built thus follows how many stages meet a problem, not
 * how many problems there are; one with none is built once. */
static litryn_result build(const graph_source *from, litryn_publishing_report *out)
{
    if (!litryn_allocator_is_valid(from->allocator) || !from->source || !from->authored || !out ||
        (from->occurrences && from->occurrences->count && !from->occurrences->counts))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_authored_result_validate_source(from->authored, 0, from->id, from->source));
    graph_builds b;
    litryn_result r =
        litryn_publish_builds_init(&b, from->allocator, from->authored, from->pictures, from->lua);
    litryn_publishing_report made = {0};
    r = r == LITRYN_OK ? litryn_publish_take(from, &b, &made) : r;
    if (r != LITRYN_OK || made.result)
    {
        litryn_publish_builds_destroy(&b);
        if (r == LITRYN_OK)
        {
            *out = made;
        }
        return r;
    }

    litryn_authored_result *noted = NULL;
    r = litryn_authored_reads_begin(from->authored, &noted);
    if (r == LITRYN_OK && from->derive && from->derive->rows)
    {
        /* What the taken declarations asked when they were read. */
        r = litryn_authored_reads_keep(noted, from->derive->last->read,
                                       from->derive->same ? NULL : &from->derive->reading);
    }
    graph_source asked = *from;
    asked.authored = noted ? noted : from->authored;
    b.of = asked.authored;
    litryn_stage_count work = made.work;
    size_t text = made.text_items_made;
    size_t entries = 0;
    size_t builds = 0;
    for (bool again = r == LITRYN_OK; again;)
    {
        litryn_publishing_report_destroy(&made);
        ++builds;
        b.began = b.noted;
        b.apart = false;
        r = build_once(&asked, &b, &made);
        if (r != LITRYN_OK)
        {
            break;
        }
        litryn_stage_count_add(&work, &made.work);
        text = litryn_stage_sum(text, made.text_items_made);
        entries = litryn_stage_sum(entries, made.entries_numbered);
        const bool refused = made.outcome != LITRYN_PUBLISHING_READY && !b.apart;
        litryn_authored_handle unit = litryn_authored_handle_null();
        if (refused && b.noted == b.began)
        {
            r = litryn_publish_leave_out(&b, &made, &unit);
        }
        again = r == LITRYN_OK && (b.noted != b.began || b.apart);
        if (r == LITRYN_OK && !again && refused && made.outcome != LITRYN_PUBLISHING_DEPENDENCY &&
            b.problems.length)
        {
            r = refuse_at_first(&b, &made);
        }
    }
    litryn_publish_builds_destroy(&b);
    r = r == LITRYN_OK && noted ? litryn_authored_reads_end(noted) : r;
    if (r == LITRYN_OK && made.result)
    {
        made.result->read = noted;
        made.result->authored = made.result->semantics.authored = from->authored;
        noted = NULL;
    }
    litryn_authored_result_destroy(noted);
    if (r != LITRYN_OK)
    {
        litryn_publishing_report_destroy(&made);
        return r;
    }
    made.work = work;
    made.text_items_made = text;
    made.entries_numbered = entries;
    made.builds = builds;
    *out = made;
    return LITRYN_OK;
}

litryn_result litryn_publishing_build_module(litryn_allocator allocator,
                                             const litryn_source *source, litryn_source_id id,
                                             const litryn_authored_result *authored,
                                             litryn_publishing_report *out)
{
    const graph_source from = {
        .allocator = allocator, .source = source, .id = id, .authored = authored, .module = true};
    return build(&from, out);
}

litryn_result litryn_publishing_build_libraries(litryn_allocator allocator,
                                                const litryn_source *source, litryn_source_id id,
                                                const litryn_authored_result *authored,
                                                const litryn_publishing_occurrences *occurrences,
                                                const litryn_library_bank *libraries,
                                                litryn_publishing_report *out)
{
    return litryn_publishing_build_values(allocator, source, id, authored, occurrences, libraries,
                                          NULL, NULL, NULL, NULL, out);
}

litryn_result litryn_publishing_build_values(
    litryn_allocator allocator, const litryn_source *source, litryn_source_id id,
    const litryn_authored_result *authored, const litryn_publishing_occurrences *occurrences,
    const litryn_library_bank *libraries, const litryn_library_book *book,
    litryn_publishing_lua_values *values, const litryn_publishing_pictures *pictures,
    const litryn_publishing_derivation *derive, litryn_publishing_report *out)
{
    if (!out || (derive && derive->last && derive->give))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_publishing *last = !derive ? NULL : derive->give ? *derive->give : derive->last;
    graph_basis basis = {.verify = derive && derive->verify};
    litryn_result r = LITRYN_OK;
    if (last && source && authored && last->source == source && last->id.value == id.value)
    {
        const bool same =
            last->revision == litryn_source_revision(source) && last->authored == authored;
        basis.same = same ? last : NULL;
        if (!same)
        {
            r = litryn_authored_reads_follow(last->read, authored, source, &basis.reading);
        }
        if (r == LITRYN_OK && (same || basis.reading.stated))
        {
            /* The index still compares its entries when a declaration
             * changed. With no trusted edit map it reads every text. */
            basis.semantics = last->semantics.numbers;
            if (same || basis.reading.items)
            {
                basis.texts = litryn_publishing_text_chunks_of(last, &basis.count);
            }
            if (same || basis.reading.stands)
            {
                basis.pages = last->page_chunks;
            }
            if ((same || basis.reading.items) && litryn_publish_rows_follow(last) && !pictures &&
                last->libraries == libraries && litryn_publish_unread_same(last, book) &&
                last->outside.files == litryn_library_bank_generation(libraries) &&
                litryn_authored_result_has_locators(authored))
            {
                basis.last = last;
                basis.rows = last->rows;
            }
        }
    }
    const graph_source from = {.allocator = allocator,
                               .source = source,
                               .id = id,
                               .authored = authored,
                               .occurrences = occurrences,
                               .libraries = libraries,
                               .book = book,
                               .lua = values,
                               .pictures = pictures,
                               .derive = derive ? &basis : NULL,
                               .give = derive ? derive->give : NULL};
    if (r == LITRYN_OK)
    {
        litryn_publish_lua_read(values);
        litryn_publishing_report made = {0};
        r = build(&from, &made);
        if (r == LITRYN_OK && made.result && (!made.builds || basis.rows) && basis.verify)
        {
            /* The verifier gets no previous graph and no prior chunks.
             * It answers only from the same source and supplied values. */
            graph_source cold = from;
            cold.derive = NULL;
            cold.give = NULL;
            litryn_publishing_report check = {0};
            r = build(&cold, &check);
            if (r == LITRYN_OK && !litryn_publish_same_rows(made.result, check.result))
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            litryn_publishing_report_destroy(&check);
        }
        if (r == LITRYN_OK && made.result && !made.result->layout_known)
        {
            r = litryn_publish_inputs_keep(made.result, &from, &made.work.walked);
        }
        if (r == LITRYN_OK)
        {
            made.work.walked = litryn_stage_sum(made.work.walked, basis.reading.visited);
            *out = made;
        }
        else
        {
            litryn_publishing_report_destroy(&made);
        }
    }
    litryn_authored_followed_destroy(&basis.reading);
    return r;
}

const litryn_publishing_text_chunks *litryn_publishing_text_chunks_of(const litryn_publishing *p,
                                                                      size_t *count)
{
    *count = p ? p->text_chunks.length : 0;
    return p ? p->text_chunks.data : NULL;
}

litryn_result litryn_publishing_text_origins(const litryn_publishing *p,
                                             const litryn_authored_result *authored,
                                             litryn_vector *out)
{
    const litryn_publishing_text_chunks *texts = p->text_chunks.data;
    for (size_t i = 0; i < p->text_chunks.length; ++i)
    {
        const size_t text = out->length;
        litryn_publishing_text_origin place = {0};
        litryn_authored_handle node = texts[i].body;
        size_t from = 0;
        while (litryn_authored_handle_is_valid(node))
        {
            TRY(litryn_authored_result_whole(authored, node, &place.at));
            TRY(litryn_vector_append(out, &place, 1));
            node = litryn_publish_text_child(texts + i, LITRYN_PUBLISH_TEXT_OUTSIDE, &from);
        }
        ((litryn_publishing_text_origin *)out->data)[text].children = out->length - text - 1;
    }
    return LITRYN_OK;
}

unsigned litryn_publishing_sequence_capacity(const litryn_publishing_view *view,
                                             size_t sequence_index)
{
    if (!view || sequence_index >= view->sequence_count)
    {
        return 0;
    }
    return litryn_publishing_flow_capacity(view->sequences[sequence_index].occurrences,
                                           view->page_count);
}

unsigned litryn_publishing_flow_capacity(unsigned current, size_t page_count)
{
    /* A first capacity: the current occurrences and a quarter more, at least sixteen. Sizing
     * doubles it while the flow fills it and is still overset (DEVELOPMENT "No artificial limits"):
     * no page ceiling. */
    const size_t room = page_count < LITRYN_PUBLISHING_PAGE_NUMBERS
                            ? LITRYN_PUBLISHING_PAGE_NUMBERS - page_count
                            : 0;
    const size_t slack = current / 4 > 16 ? current / 4 : 16;
    return current + (unsigned)(slack < room ? slack : room);
}

const litryn_publishing_style *litryn_publishing_style_sets(const litryn_publishing_view *view,
                                                            size_t at,
                                                            litryn_presentation_property property)
{
    for (; at < view->style_count; at = view->styles[at].base)
    {
        const litryn_publishing_style *const s = &view->styles[at];
        bool sets = !s->library && ((s->property_specified >> property) & 1);
        for (size_t i = 0; s->library && i < s->library->typed_count; ++i)
        {
            sets = sets || s->library->typed[i].kind == property;
        }
        if (sets)
        {
            return s;
        }
    }
    return NULL;
}

litryn_result litryn_publishing_get(const litryn_publishing *p, litryn_publishing_view *out)
{
    if (!p || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_wrap_sources sources = p->object_wraps;
    sources.blocks |= p->anchor_pages.length != 0;
    *out =
        (litryn_publishing_view){.owners = p->owners.data,
                                 .owner_count = p->owners.length,
                                 .nodes = p->nodes.data,
                                 .node_count = p->nodes.length,
                                 .effects = p->effects.data,
                                 .effect_count = p->effects.length,
                                 .wraps = p->wraps.data,
                                 .wrap_count = p->wraps.length,
                                 .wrap_sources = sources,
                                 .gradients = p->gradients.data,
                                 .gradient_count = p->gradients.length,
                                 .line_parts = p->line_parts.data,
                                 .line_part_count = p->line_parts.length,
                                 .corner_parts = p->corner_parts.data,
                                 .corner_part_count = p->corner_parts.length,
                                 .line_ends = p->line_ends.data,
                                 .line_end_count = p->line_ends.length,
                                 .stops = &p->stop_lists,
                                 .layer_rows = p->layers.data,
                                 .layer_row_count = p->layers.length,
                                 .layer_count = p->layer_count,
                                 .document_layers = p->document_layers.data,
                                 .identity = {(const char *)p->identity.data + p->identity_at[0],
                                              (const char *)p->identity.data + p->identity_at[1],
                                              (const char *)p->identity.data + p->identity_at[2],
                                              (const char *)p->identity.data + p->identity_at[3]},
                                 .identity_length = {p->identity_length[0], p->identity_length[1],
                                                     p->identity_length[2], p->identity_length[3]},
                                 .date = p->date,
                                 .document_origin = p->document_whole,
                                 .hyphenate_exceptions = p->hyphenate_exceptions.data,
                                 .hyphenate_exceptions_length = p->hyphenate_exceptions.length,
                                 .identity_origin = {p->identity_origin[0], p->identity_origin[1],
                                                     p->identity_origin[2], p->identity_origin[3]},
                                 .document_layer_count = p->document_layers.length,
                                 .default_layer = p->default_layer,
                                 .non_printing_layers = p->non_printing.data,
                                 .placement_layers = p->placement_layers.data,
                                 .placement_layer_count = p->placement_layers.length,
                                 .source_graphic_count = p->source_graphic_count,
                                 .source_image_count = p->source_image_count,
                                 .sequences = p->sequences.data,
                                 .sequence_count = p->sequences.length,
                                 .resources = p->resources.data,
                                 .resource_count = p->resources.length,
                                 .uses = p->uses.data,
                                 .use_count = p->uses.length,
                                 .libraries = p->libraries,
                                 .outside = p->outside,
                                 .order = p,
                                 .insertions = p->insertions.data,
                                 .insertion_count = p->insertions.length,
                                 .stories = p->stories.data,
                                 .styles = p->styles.data,
                                 .document_style = p->document_style,
                                 .document_style_origin = p->document_style_origin,
                                 .page_count = p->page_count,
                                 .story_count = litryn_publish_story_count(p),
                                 .frame_count = litryn_publish_frame_count(p),
                                 .style_count = p->styles.length,
                                 .furniture = p->furniture.data,
                                 .instances = p->instances.data,
                                 .copy_runs = p->copy_runs.data,
                                 .graphics = p->graphics.data,
                                 .graphic_count = p->graphics.length,
                                 .frame_paints = p->frame_paints.data,
                                 .frame_paint_count = p->frame_paints.length,
                                 .box_edges = p->box_edges.data,
                                 .box_edge_count = p->box_edges.length,
                                 .style_objects = p->style_objects.data,
                                 .style_object_count = p->style_objects.length,
                                 .images = p->images.data,
                                 .image_count = p->images.length,
                                 .written_story_count = p->stories.length,
                                 .single_story_count = p->stand ? 1 : p->single_story_count,
                                 .source_frame_count = p->source_frame_count,
                                 .generated_frame_count = p->generated_frame_count,
                                 .grown_count = p->grown_count,
                                 .furniture_count = p->furniture.length,
                                 .instance_count = p->instances.length,
                                 .copy_run_count = p->copy_runs.length,
                                 .copy_count = p->copy_count,
                                 .text_uses = p->text_uses,
                                 .places = p->places.data,
                                 .place_count = p->places.length,
                                 .anchor_wraps = p->anchor_wraps.data,
                                 .anchor_wrap_count = p->anchor_wraps.length,
                                 .shapes = p->shapes.data,
                                 .shape_count = p->shapes.length,
                                 .path_segments = p->path_segments.data,
                                 .path_segment_count = p->path_segments.length,
                                 .outline_spans = p->outline_spans.data,
                                 .outline_span_count = p->outline_spans.length,
                                 .placements = p->placements.data,
                                 .placement_count = p->placements.length,
                                 .placement_overrides = p->placement_overrides.data,
                                 .placement_override_count = p->placement_overrides.length,
                                 .fonts = p->fonts.data,
                                 .font_count = p->fonts.length,
                                 .families = p->families.data,
                                 .family_count = p->families.length,
                                 .math_fonts = p->math_fonts.data,
                                 .math_font_count = p->math_fonts.length,
                                 .family_names = p->family_names.data,
                                 .family_name_count = p->family_names.length,
                                 .languages = p->languages.data,
                                 .language_count = p->languages.length,
                                 .holds = p->holds,
                                 .values = p->values.data,
                                 .value_count = p->values.length - p->field_count,
                                 .fields = (const litryn_publishing_value *)p->values.data +
                                           (p->values.length - p->field_count),
                                 .field_count = p->field_count,
                                 .inputs = p->inputs.data,
                                 .input_count = p->inputs.length,
                                 .choices = p->choices.data,
                                 .choice_count = p->choices.length,
                                 .use_arguments = p->use_arguments.data,
                                 .use_argument_count = p->use_arguments.length,
                                 .input_strings = p->input_strings.data,
                                 .input_string_count = p->input_strings.length,
                                 .strings = p->strings.data,
                                 .value_uses = p->value_uses.data,
                                 .value_use_count = p->value_uses.length,
                                 .lua_readings = p->lua_readings.data,
                                 .lua_reading_count = p->lua_readings.length,
                                 .warnings = p->warnings.data,
                                 .warning_count = p->warnings.length,
                                 .problems = p->problems.data,
                                 .problem_count = p->problems.length,
                                 .missing = p->missing.data,
                                 .missing_count = p->missing.length,
                                 .value_bindings = p->value_bindings.data,
                                 .value_binding_count = p->value_bindings.length,
                                 .spots = p->spots.data,
                                 .spot_count = p->spots.length,
                                 .spots_disputed = p->spots_disputed,
                                 .cmyk_profile_origin = p->cmyk_profile_origin,
                                 .baseline_grid = p->baseline_grid,
                                 .baseline_grid_start = p->baseline_grid_start,
                                 .paper_set = p->paper_set,
                                 .paper_rgb = p->paper_rgb,
                                 .paper_origin = p->paper_origin,
                                 .slug_origin = p->slug_origin,
                                 .page_width = p->document_width,
                                 .page_height = p->document_height,
                                 .source_id = p->id,
                                 .revision = p->revision};
    out->cmyk_profile = p->cmyk_profile;
    memcpy(out->cmyk_profile_digest, p->cmyk_profile_digest, sizeof(out->cmyk_profile_digest));
    out->paper_name = p->paper_name;
    memcpy(out->document_margins, p->document_margins, sizeof(out->document_margins));
    return LITRYN_OK;
}

litryn_result litryn_publishing_check_source(const litryn_publishing *p,
                                             const litryn_source *source, litryn_source_id id,
                                             const litryn_authored_result *authored)
{
    if (!p || source != p->source || authored != p->authored || id.value != p->id.value ||
        litryn_source_revision(source) != p->revision)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return litryn_authored_result_validate_source(authored, 0, id, source);
}

litryn_result litryn_publishing_bind(const litryn_publishing *p, const litryn_source *source,
                                     litryn_source_id id, const litryn_authored_result *authored,
                                     size_t story, litryn_authored_handle *out)
{
    if (!p || !out || story >= litryn_publish_story_count(p))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_publishing_check_source(p, source, id, authored));
    *out = litryn_publishing_story_at(p, story).definition->body;
    return LITRYN_OK;
}

/* The bytes a node spans: from its first origin to its last, in its one file; `found` false
 * when it has none. */
static litryn_result node_whole(const litryn_authored_result *authored, litryn_authored_handle h,
                                litryn_authored_origin *out, bool *found)
{
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(authored, h, &n));
    size_t start = SIZE_MAX;
    size_t end = 0;
    *found = false;
    for (size_t i = 0; i < n.origin_count; ++i)
    {
        litryn_authored_origin o;
        TRY(litryn_authored_result_origin(authored, h, i, &o));
        if (*found && o.source_entry != out->source_entry)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        out->source_entry = o.source_entry;
        start = o.start < start ? o.start : start;
        end = o.start + o.length > end ? o.start + o.length : end;
        *found = true;
    }
    out->start = *found ? start : 0;
    out->length = *found ? end - start : 0;
    return LITRYN_OK;
}

/* Whether `node` is a bare call with a one-segment name, `name`, written in the own text of the
 * artwork frame whose repeated text story `story` is; `*instance` is that text's instance. */
static litryn_result frame_text_call(const litryn_publishing *p, const litryn_source *source,
                                     litryn_source_id id, const litryn_authored_result *authored,
                                     size_t story, litryn_authored_handle node,
                                     litryn_spelling *name,
                                     const litryn_publishing_instance **instance)
{
    *instance = NULL;
    const litryn_publishing_story_view located = litryn_publishing_story_at(p, story);
    const litryn_publishing_story *s = located.definition;
    const litryn_publishing_instance *repeated = located.copy.text;
    if (!repeated || repeated->placement >= p->placements.length)
    {
        return LITRYN_OK;
    }
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(authored, node, &info));
    if (info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION || info.entry_count || info.child_count ||
        info.reference_count)
    {
        return LITRYN_OK;
    }
    litryn_authored_construct_info call;
    TRY(litryn_authored_result_construct(authored, node, &call));
    size_t segments = 0;
    if (call.core_form != LITRYN_AUTHORED_CORE_NONE || !call.complete || !call.has_name)
    {
        return LITRYN_OK;
    }
    TRY(litryn_authored_result_name_segment_count(authored, call.name, &segments));
    litryn_authored_origin spelled;
    if (segments != 1)
    {
        return LITRYN_OK;
    }
    TRY(litryn_authored_result_name_segment(authored, call.name, 0, &spelled));
    /* Written in the frame's own text: a use's body it shows lies outside it. */
    litryn_authored_origin text = {0};
    litryn_authored_origin at = {0};
    bool found = false;
    TRY(node_whole(authored, s->body, &text, &found));
    TRY(found ? node_whole(authored, node, &at, &found) : LITRYN_OK);
    if (!found || at.source_entry != text.source_entry || at.start < text.start ||
        at.start + at.length > text.start + text.length)
    {
        return LITRYN_OK;
    }
    char *bytes = NULL;
    TRY(litryn_spelling_extend(name, spelled.length, &bytes));
    TRY(litryn_authored_result_copy_origin(authored, &spelled, id, source, bytes));
    *instance = repeated;
    return LITRYN_OK;
}

litryn_result litryn_publishing_text_body(const litryn_publishing *p, const litryn_source *source,
                                          litryn_source_id id,
                                          const litryn_authored_result *authored, size_t story,
                                          litryn_authored_handle node, bool *out,
                                          litryn_authored_handle *shown)
{
    if (!p || !authored || !out || !shown)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = false;
    *shown = litryn_authored_handle_null();
    litryn_spelling name;
    litryn_spelling_init(&name, p->allocator);
    const litryn_publishing_instance *instance = NULL;
    const litryn_result read =
        frame_text_call(p, source, id, authored, story, node, &name, &instance);
    const bool body = read == LITRYN_OK && instance && !strcmp(name.bytes, "body");
    litryn_spelling_destroy(&name);
    if (!body)
    {
        return read;
    }
    *out = true;
    *shown = ((const litryn_publishing_placement *)p->placements.data)[instance->placement].body;
    return LITRYN_OK;
}

litryn_result litryn_publishing_text_input(const litryn_publishing *p, const litryn_source *source,
                                           litryn_source_id id,
                                           const litryn_authored_result *authored, size_t story,
                                           litryn_authored_handle node, bool *out,
                                           const char **text)
{
    if (!p || !authored || !out || !text)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = false;
    *text = NULL;
    litryn_spelling name;
    litryn_spelling_init(&name, p->allocator);
    const litryn_publishing_instance *instance = NULL;
    const litryn_result read =
        frame_text_call(p, source, id, authored, story, node, &name, &instance);
    if (read != LITRYN_OK || !instance)
    {
        litryn_spelling_destroy(&name);
        return read;
    }
    /* The inputs are its declared artwork's, whichever instance of it the use draws. */
    const size_t artwork = litryn_publish_declared_artwork(
        p, ((const litryn_publishing_placement *)p->placements.data)[instance->placement].artwork);
    const litryn_publishing_input *inputs = p->inputs.data;
    for (size_t k = 0; k < p->inputs.length; ++k)
    {
        if (inputs[k].owner != artwork || inputs[k].kind != LITRYN_PUBLISHING_INPUT_STRING ||
            strcmp(inputs[k].id, name.bytes))
        {
            continue;
        }
        /* The use's or decoration's own, the last read; else the default. */
        const char *strings = p->strings.data;
        *text = strings + inputs[k].string;
        const litryn_publishing_input_string *given = p->input_strings.data;
        for (size_t i = 0; i < p->input_strings.length; ++i)
        {
            if (given[i].placement == instance->placement && given[i].input == k)
            {
                *text = strings + given[i].string;
            }
        }
        *out = true;
        break;
    }
    litryn_spelling_destroy(&name);
    return LITRYN_OK;
}

const element_paragraph *litryn_publish_element_paragraph_of(const litryn_publishing *p,
                                                             litryn_authored_handle node)
{
    const element_paragraph *items = p->element_paragraphs.data;
    size_t low = 0;
    size_t high = p->element_paragraphs.length;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        low = items[middle].node.index < node.index ? middle + 1 : low;
        high = items[middle].node.index < node.index ? high : middle;
    }
    return low < p->element_paragraphs.length && litryn_authored_handle_equal(items[low].node, node)
               ? items + low
               : NULL;
}

bool litryn_publishing_element_paragraph(const litryn_publishing *p, litryn_authored_handle node,
                                         litryn_publishing_paragraph *out)
{
    const element_paragraph *item = p ? litryn_publish_element_paragraph_of(p, node) : NULL;
    *out = item ? item->paragraph : *out;
    return item != NULL;
}

litryn_result litryn_publishing_for_styles(const litryn_publishing *p, const char *command,
                                           unsigned level, const char *kind, size_t *out,
                                           size_t capacity, size_t *count)
{
    if (!p || !command || !kind || !count || (capacity && !out))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_publishing_style *styles = p->styles.data;
    *count = 0;
    /* An item's styles: its `for: \\item` styles, then its list's, which they come before
     * whatever its list's name (LANGUAGE §6 "Matching"). */
    const bool item = !strcmp(command, "list");
    for (size_t i = p->styles.length; item && i-- > 0;)
    {
        if (!strcmp(styles[i].for_command, "item"))
        {
            if (*count < capacity)
            {
                size_t at = *count;
                while (at > 0 && styles[out[at - 1]].library && !styles[i].library)
                {
                    out[at] = out[at - 1];
                    --at;
                }
                out[at] = i;
            }
            ++*count;
        }
    }
    const size_t items = *count;
    for (size_t i = p->styles.length; i-- > 0;)
    {
        const litryn_publishing_style *s = &styles[i];
        if (strcmp(s->for_command, command) || (s->for_level && s->for_level != level) ||
            (s->for_kind[0] && strcmp(s->for_kind, kind)))
        {
            continue;
        }
        if (*count < capacity)
        {
            /* Insert in order: more specific first, then the document's own, then later. */
            size_t at = *count < capacity ? *count : capacity - 1;
            while (at > items)
            {
                const litryn_publishing_style *before = &styles[out[at - 1]];
                const bool ahead =
                    before->specificity > s->specificity ||
                    (before->specificity == s->specificity && (!before->library || s->library));
                if (ahead)
                {
                    break;
                }
                out[at] = out[at - 1];
                --at;
            }
            out[at] = i;
        }
        ++*count;
    }
    return LITRYN_OK;
}

litryn_result litryn_publishing_named_style(const litryn_publishing *p, const litryn_source *source,
                                            litryn_source_id id,
                                            const litryn_authored_result *authored,
                                            const char *name, size_t *style,
                                            litryn_publishing_paragraph *paragraph)
{
    if (!p || !source || source != p->source || authored != p->authored ||
        id.value != p->id.value || litryn_source_revision(source) != p->revision || !name || !style)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_authored_result_validate_source(authored, 0, id, source));
    const size_t named = find(&p->styles, name);
    if (named == SIZE_MAX)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (paragraph)
    {
        /* The chain is acyclic (graph admission), so the walk ends. */
        const litryn_publishing_style *styles = p->styles.data;
        litryn_publishing_paragraph resolved = {0};
        for (size_t at = named; at != SIZE_MAX; at = styles[at].base)
        {
            litryn_publish_inherit_paragraph(&resolved, &styles[at].paragraph);
        }
        *paragraph = resolved;
    }
    *style = named;
    return LITRYN_OK;
}
