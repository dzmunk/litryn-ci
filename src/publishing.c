#include "publishing.h"
#include "color_value.h"
#include "effect_raster.h"
#include "layout_unit.h"
#include "library.h"
#include "litryn/syntax.h"
#include "litryn/vector.h"
#include "presentation_value.h"
#include "problem_text.h"
#include "publishing_internal.h"
#include "root_declaration.h"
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

static unsigned long long gcd_ull(unsigned long long a, unsigned long long b)
{
    while (b)
    {
        const unsigned long long t = a % b;
        a = b;
        b = t;
    }
    return a;
}

/* n/d inches in `unit` (LITRYN_PUBLISHING_UNIT_*, not DERIVED) as a decimal of at most `places`
 * digits after the point (`14pt`, `5.5mm`); -2 when it is no such decimal or past the range. */
static int unit_decimal(char *out, size_t size, const char *prefix, const char *sign,
                        unsigned long long n, unsigned long long d, unsigned unit, unsigned places)
{
    /* Units per inch as a ratio: in 1, mm 127/5, cm 127/50, pt 72, pc 6. */
    static const unsigned long long per[][2] = {{1, 1},    {1, 1},  {127, 5},
                                                {127, 50}, {72, 1}, {6, 1}};
    static const char *const names[] = {"in", "in", "mm", "cm", "pt", "pc"};
    if (!d || unit >= sizeof(names) / sizeof(names[0]))
    {
        return -2;
    }
    unsigned long long a = per[unit][0];
    unsigned long long b = per[unit][1];
    unsigned long long g = gcd_ull(n, b);
    n /= g ? g : 1;
    b /= g ? g : 1;
    g = gcd_ull(a, d);
    a /= g;
    d /= g;
    if ((a && n > ULLONG_MAX / a) || d > ULLONG_MAX / b)
    {
        return -2;
    }
    n *= a;
    d *= b;
    g = gcd_ull(n, d);
    if (g > 1)
    {
        n /= g;
        d /= g;
    }
    if (!d)
    {
        return -2;
    }
    /* d terminates in base ten within `places` digits exactly when scale is a multiple of it. */
    unsigned long long scale = 1;
    unsigned digits = 0;
    while (scale % d && digits < places && scale <= ULLONG_MAX / 10)
    {
        scale *= 10;
        ++digits;
    }
    if (scale % d || n % d > ULLONG_MAX / (scale / d))
    {
        return -2;
    }
    if (!digits)
    {
        return snprintf(out, size, "%s%s%llu%s", prefix, sign, n / d, names[unit]);
    }
    return snprintf(out, size, "%s%s%llu.%0*llu%s", prefix, sign, n / d, (int)digits,
                    n % d * (scale / d), names[unit]);
}

/* A length the editor writes (LANGUAGE §4): in the unit the person typed (`unit`) when the value
 * is a decimal in it; otherwise, as for a length the editor derives, in points when it is a whole
 * or decimal number of them (`36pt`, `10.5pt`), else in millimetres when a decimal of them (a
 * value made from metric lengths: `5.5mm`), else in inches when a decimal (`0.123in`), else as the
 * exact quotient (`1in / 7`). No value is rounded for presentation. */
int litryn_publish_length_text(char *out, size_t size, const char *prefix, bool negative,
                               unsigned long long numerator, unsigned long long denominator,
                               unsigned unit)
{
    static const unsigned derived[][2] = {{LITRYN_PUBLISHING_UNIT_PT, 4},
                                          {LITRYN_PUBLISHING_UNIT_MM, 3},
                                          {LITRYN_PUBLISHING_UNIT_IN, 9}};
    const char *sign = negative ? "-" : "";
    int n = unit != LITRYN_PUBLISHING_UNIT_DERIVED
                ? unit_decimal(out, size, prefix, sign, numerator, denominator, unit, 6)
                : -2;
    for (size_t i = 0; n == -2 && i < sizeof(derived) / sizeof(derived[0]); ++i)
    {
        n = unit_decimal(out, size, prefix, sign, numerator, denominator, derived[i][0],
                         derived[i][1]);
    }
    return n != -2 ? n
                   : snprintf(out, size, "%s%s%lluin / %llu", prefix, sign, numerator, denominator);
}

/* A length as an explanation shows it, never written to source: in inches, a decimal when one
 * (`0.75in`), else the exact quotient (`1in / 3`). */
int litryn_publish_inch_spelling(char *out, size_t size, const char *prefix, bool negative,
                                 unsigned long long numerator, unsigned long long denominator)
{
    const int n = unit_decimal(out, size, prefix, negative ? "-" : "", numerator, denominator,
                               LITRYN_PUBLISHING_UNIT_IN, 9);
    return n != -2 ? n
                   : snprintf(out, size, "%s%s%lluin / %llu", prefix, negative ? "-" : "",
                              numerator, denominator);
}

/* A length the editor derives (litryn_publish_length_text with no unit typed). */
int litryn_publish_inches(char *out, size_t size, const char *prefix, bool negative,
                          unsigned long long numerator, unsigned long long denominator)
{
    return litryn_publish_length_text(out, size, prefix, negative, numerator, denominator,
                                      LITRYN_PUBLISHING_UNIT_DERIVED);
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
    if (missing & (1u << LITRYN_PUBLISHING_INDENT_AFTER))
    {
        resolved->indent_after = declared->indent_after;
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
    litryn_authored_node_info n;
    TRY(node(c, h, &n));
    for (size_t i = 0; i < n.origin_count; ++i)
    {
        litryn_authored_origin o;
        TRY(litryn_authored_result_origin(c->authored, h, i, &o));
        if (o.role == LITRYN_AUTHORED_ORIGIN_WHOLE)
        {
            *out = o;
            return LITRYN_OK;
        }
    }
    return LITRYN_ERROR_INVALID_ARGUMENT;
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
        case LITRYN_AUTHORED_LOWERING_DOCUMENT_WRONG_SITE:
            return LITRYN_PUBLISHING_HINT_DOCUMENT_SITE;
        case LITRYN_AUTHORED_LOWERING_CONFIGURATION_CONFLICT:
            return LITRYN_PUBLISHING_HINT_DOCUMENT_TWICE;
        case LITRYN_AUTHORED_LOWERING_CONFIGURATION_ARGUMENT:
        case LITRYN_AUTHORED_LOWERING_STYLE_ARGUMENT:
            return LITRYN_PUBLISHING_HINT_POSITIONAL;
        case LITRYN_AUTHORED_LOWERING_CONFIGURATION_DUPLICATE:
        case LITRYN_AUTHORED_LOWERING_STYLE_DUPLICATE:
            return LITRYN_PUBLISHING_HINT_OPTION_TWICE;
        case LITRYN_AUTHORED_LOWERING_HEADING_SITE:
            return LITRYN_PUBLISHING_HINT_HEADING_SITE;
        case LITRYN_AUTHORED_LOWERING_LISTING_SITE:
            return LITRYN_PUBLISHING_HINT_LISTING_SITE;
        case LITRYN_AUTHORED_LOWERING_BLOCK_SITE:
            return LITRYN_PUBLISHING_HINT_BLOCK_SITE;
        case LITRYN_AUTHORED_LOWERING_CHILD_SITE:
            return LITRYN_PUBLISHING_HINT_PART_SITE;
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

/* A well-formed statement refused for what its lowering found inside it (a heading or a \\block
 * not alone in its paragraph, LANGUAGE §12) stands at that command, as that problem: the report's
 * origin moves to the first lowering issue down the path of nodes holding issues, its hint is
 * that issue's, and both stay as they were when that path ends without one. A refusal's reading,
 * uncharged like the origin it replaces. */
litryn_result litryn_publish_lowering_issue_at(collector *c, litryn_authored_handle h)
{
    for (;;)
    {
        litryn_authored_node_info n;
        TRY(node(c, h, &n));
        for (size_t i = 0; i < n.issue_count; ++i)
        {
            litryn_authored_issue issue;
            TRY(litryn_authored_result_issue(c->authored, h, i, &issue));
            if (issue.domain == LITRYN_AUTHORED_ISSUE_LOWERING && issue.has_origin)
            {
                c->report.origin = issue.origin;
                c->report.hint = litryn_publishing_lowering_hint(issue.code);
                return LITRYN_OK;
            }
        }
        litryn_authored_handle next = litryn_authored_handle_null();
        for (size_t i = 0; i < n.child_count + n.entry_count; ++i)
        {
            litryn_authored_handle child;
            if (i < n.child_count)
            {
                TRY(litryn_authored_result_child(c->authored, h, i, &child));
            }
            else
            {
                litryn_authored_entry e;
                TRY(litryn_authored_result_entry(c->authored, h, i - n.child_count, &e));
                child = e.target;
            }
            litryn_authored_node_info m;
            if (litryn_authored_handle_is_valid(child) && node(c, child, &m) == LITRYN_OK &&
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
    TRY(node(c, h, out));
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
    const artwork_instance *in = (const artwork_instance *)c->instances.data + c->scope;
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

/* Whether syntax names a problem of node `h` (`n` its node) itself. */
static litryn_result syntax_names(collector *c, litryn_authored_handle h,
                                  const litryn_authored_node_info *n, bool *out)
{
    *out = false;
    for (size_t i = 0; i < n->issue_count && !*out; ++i)
    {
        litryn_authored_issue issue;
        TRY(litryn_authored_result_issue(c->authored, h, i, &issue));
        *out = issue.domain == LITRYN_AUTHORED_ISSUE_SYNTAX;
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
        bool unread = false;
        if (target.kind == LITRYN_AUTHORED_INVALID_ARGUMENT ||
            target.kind == LITRYN_AUTHORED_INVALID_FIELD)
        {
            TRY(syntax_names(c, e.target, &target, &unread));
        }
        if (unread)
        {
            continue; /* What syntax found in error between options is not written: it names it. */
        }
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
        for (size_t k = 0; styles[at].library && k < styles[at].library->typed_count; ++k)
        {
            set |= 1u << styles[at].library->typed[k].kind;
        }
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
litryn_result litryn_publish_shade_rows(collector *c)
{
    litryn_publishing *m = c->model;
    litryn_publishing_node *nodes = m->nodes.data;
    const litryn_publishing_owner *owners = m->owners.data;
    const litryn_publishing_graphic *graphics = m->graphics.data;
    const litryn_publishing_image *images = m->images.data;
    const litryn_publishing_resource *resources = m->resources.data;
    for (size_t i = 0; i < m->nodes.length; ++i)
    {
        litryn_publishing_effect *e =
            litryn_publish_effect_mut(m, i); /* The neutral effect is not shaded. */
        if (nodes[i].kind != LITRYN_PUBLISHING_NODE_GROUP || !e ||
            !litryn_publishing_effect_shaded(e))
        {
            continue;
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
                     n->kind == LITRYN_PUBLISHING_NODE_FRAME ||
                     n->kind == LITRYN_PUBLISHING_NODE_TEXT)
            {
                /* Artwork instances have their own transforms. Text covers by
                 * its glyph outlines and stroke. Paint bounds both after layout. */
                e->shade_paint_bounds = true;
                continue;
            }
            else if (n->kind == LITRYN_PUBLISHING_NODE_GRAPHIC)
            {
                const litryn_publishing_graphic *g = &graphics[n->object];
                if (!(g->paints & LITRYN_PUBLISHING_FILLED) &&
                    !(g->paints & LITRYN_PUBLISHING_STROKED))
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
                    litryn_publish_signed_units((q & 1u ? extent.hi : extent.lo)[0].as.length,
                                                &x) == LITRYN_OK
                        ? litryn_publish_signed_units((q & 2u ? extent.hi : extent.lo)[1].as.length,
                                                      &y)
                        : LITRYN_ERROR_LIMIT;
                /* Widened by a stroke's reach before the map, so turned with it. */
                x += corner == LITRYN_OK ? (q & 1u ? reach : -reach) : 0;
                y += corner == LITRYN_OK ? (q & 2u ? reach : -reach) : 0;
                if (corner != LITRYN_OK ||
                    litryn_affine_apply(&n->world, x, y, &px, &py) != LITRYN_OK ||
                    px < -(INT64_C(1) << 44) || px > (INT64_C(1) << 44) ||
                    py < -(INT64_C(1) << 44) || py > (INT64_C(1) << 44))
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
            continue; /* Nothing painted, or bounded and sized per occurrence at paint. */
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
            const litryn_result planned =
                litryn_effect_plan(e->shade_bounds, e->feather_units, &grid);
            if (planned == LITRYN_ERROR_LIMIT)
            {
                return hinted(c, e->feather_binding, LITRYN_PUBLISHING_HINT_EFFECT_SIZE);
            }
            TRY(planned);
        }
    }
    return LITRYN_OK;
}

static litryn_result collect(collector *c)
{
    litryn_publishing *m = c->model;
    /* Every document builds this graph, at any number of authored nodes (DEVELOPMENT "No artificial
     * limits"): its work is one walk of the declarations and their bodies. */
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
    /* \document belongs to the main file (LANGUAGE §7, Includes). */
    litryn_authored_node_info document;
    TRY(node(c, litryn_authored_result_root(c->authored), &document));
    for (size_t i = 0; i < document.reference_count; ++i)
    {
        litryn_authored_reference reference;
        TRY(litryn_authored_result_reference(c->authored, litryn_authored_result_root(c->authored),
                                             i, &reference));
        litryn_authored_origin standing;
        if (reference.kind == LITRYN_AUTHORED_REFERENCE_DOCUMENT_CONFIGURATION &&
            litryn_publish_whole(c, reference.target, &standing) == LITRYN_OK &&
            standing.source_entry != litryn_authored_result_main_entry(c->authored))
        {
            return hinted(c, standing, LITRYN_PUBLISHING_HINT_INCLUDED_DOCUMENT);
        }
    }
    TRY(litryn_publish_root_configuration(c));
    litryn_authored_handle root;
    TRY(litryn_authored_result_root_content(c->authored, &root));
    litryn_authored_node_info info;
    TRY(node(c, root, &info));
    bool setup = false;
    size_t includes = 0;
    for (size_t i = 0; i < info.child_count; ++i)
    {
        litryn_authored_handle h;
        litryn_authored_node_info n;
        TRY(litryn_authored_result_child(c->authored, root, i, &h));
        if (omitted(c, h))
        {
            continue; /* Left out: as if not written. */
        }
        TRY(node(c, h, &n));
        /* A root child of an included file (LANGUAGE §7, Includes) stands in its own bytes. */
        litryn_authored_origin standing = {0};
        if (n.origin_count)
        {
            TRY(litryn_authored_result_origin(c->authored, h, 0, &standing));
        }
        const bool included =
            standing.source_entry != litryn_authored_result_main_entry(c->authored);
        bool declaration = litryn_authored_handle_equal(h, m->configuration);
        if (included && !declaration)
        {
            /* A used library's `\\artwork`, read in its names (litryn_publish_library_declared). */
            TRY(library_entry(c, standing.source_entry, &declaration));
        }
        if (!declaration && n.kind == LITRYN_AUTHORED_LUA && !setup)
        {
            declaration = setup = true;
        }
        if (!declaration && n.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            const char *command = "";
            bool simple;
            TRY(litryn_publish_simple_name(c, h, &command, &simple));
            if (simple && (!strcmp(command, "frame") || !strcmp(command, "image") ||
                           litryn_publish_drawn_name(command) || !strcmp(command, "group")))
            {
                return litryn_publish_root_object(c, h);
            }
            if (simple && !strcmp(command, "document"))
            {
                /* The first \\document configures; each later one is left out (LANGUAGE §7). */
                return litryn_publish_included_refusal(
                    c, h,
                    included ? LITRYN_PUBLISHING_HINT_INCLUDED_DOCUMENT
                             : LITRYN_PUBLISHING_HINT_DOCUMENT_TWICE);
            }
            /* The files a document includes were spliced after their \include by composition
             * (litryn_library_book_compose); the graph reads what they hold, never the call. */
            includes += simple && !strcmp(command, "include");
            declaration = simple && litryn_root_declaration_name(command);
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
        if (!declaration)
        {
            /* Decided here, from the node alone: nothing was evaluated or registered. */
            litryn_authored_origin unowned;
            TRY(litryn_publish_whole(c, h, &unowned));
            return hinted(c, unowned, litryn_publish_root_content_hint(c, h, &n));
        }
        TRY(litryn_vector_append(&m->declarations, &i, 1));
    }
    if (includes && (c->module || includes + 1 + c->libraries !=
                                      litryn_authored_result_source_count(c->authored)))
    {
        /* Uncomposed: built without the files it includes, it would drop their pages. A library
         * includes none: its admission refuses an \\include first. */
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_publish_text_chunks(c));
    TRY(litryn_publish_collect_names(c));
    /* `house.margin` reads a library and `card.width` a record: a value and a library may not
     * share a name (LANGUAGE §12, "Names"). */
    const litryn_publishing_use *libraries = m->uses.data;
    for (size_t i = 0; i < m->uses.length; ++i)
    {
        const size_t named = litryn_publish_cfind(c, &m->values, libraries[i].library);
        if (named != SIZE_MAX)
        {
            return hinted(c, ((const litryn_publishing_value *)m->values.data)[named].declaration,
                          LITRYN_PUBLISHING_HINT_DECLARATION_NAME);
        }
    }
    /* Every value resolves, used or not, so a broken one is located where it stands; a library's
     * fields first, which a value may read (`house.card.width * 2`). */
    TRY(litryn_publish_merge_library_fields(c));
    for (size_t i = 0; i < m->values.length; ++i)
    {
        c->names_read = 0;
        TRY(litryn_publish_value_resolve(c, i));
        if (litryn_publish_value_word(c, i))
        {
            return hinted(c, ((const litryn_publishing_value *)m->values.data)[i].declaration,
                          LITRYN_PUBLISHING_HINT_WORD_NAME);
        }
    }
    TRY(litryn_publish_command_choices(c));
    TRY(litryn_publish_lua_text_calls(c));
    if (litryn_authored_handle_is_valid(c->paper_value))
    {
        /* The paper's colour (LANGUAGE §5): any colour, a shared one included; `paper` itself
         * is white here. */
        TRY(litryn_publish_whole(c, c->paper_value, &m->paper_origin));
        litryn_color_evaluation e;
        TRY(litryn_publish_color_required(c, c->paper_value, &e));
        m->paper_rgb = e.rgb;
        m->paper_set = true;
        litryn_authored_node_info spelled;
        TRY(node(c, c->paper_value, &spelled));
        if (spelled.kind == LITRYN_AUTHORED_SYMBOL)
        {
            TRY(litryn_publish_name(c, c->paper_value, &m->paper_name));
        }
    }
    {
        /* The document's footnote area (LANGUAGE "Notes"), which every text owner inherits. */
        litryn_publishing_note_area written;
        TRY(litryn_publish_note_area_field(c, c->document_note_rule, c->document_note_space,
                                           &written));
        m->document_notes = litryn_publish_note_defaults();
        litryn_publish_note_area_over(&m->document_notes, &written);
    }
    /* The document's baseline grid and its start (LANGUAGE §8), which read shared values. */
    for (unsigned start = 0; start < 2; ++start)
    {
        if (litryn_authored_handle_is_valid(c->document_grid[start]))
        {
            TRY(litryn_publish_baseline_grid(c, start, c->document_grid[start]));
        }
    }
    for (size_t i = 0; i < m->values.length; ++i)
    {
        TRY(litryn_publish_record_fields(c, i));
    }
    litryn_publish_drop_outline_uses(c);
    const size_t *declared = m->declarations.data;
    /* Styles first: an object reads its style wherever that is declared (LANGUAGE §6). */
    for (size_t pass = 0; pass < 2; ++pass)
    {
        for (size_t d = 0; d < m->declarations.length; ++d)
        {
            litryn_authored_handle h;
            litryn_authored_node_info n;
            TRY(litryn_authored_result_child(c->authored, root, declared[d], &h));
            TRY(node(c, h, &n));
            if (n.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION ||
                litryn_authored_handle_equal(h, m->configuration))
            {
                continue;
            }
            const char *command = "";
            TRY(litryn_publish_name(c, h, &command));

            struct entry
            {
                const char *name;
                litryn_vector *items;
                size_t max;
                litryn_result (*append)(collector *, litryn_authored_handle);
            };
            const struct entry entries[] = {
                {"page", &m->pages, SIZE_MAX, litryn_publish_page},
                {"paginate", &m->sequences, SIZE_MAX, litryn_publish_sequence_declaration},
                {"story", &m->stories, SIZE_MAX, litryn_publish_story},
                {"style", &m->styles, SIZE_MAX, litryn_publish_named_style},
                {"artwork", &m->owners, SIZE_MAX, litryn_publish_artwork_declaration},
                {"spread", &m->pages, SIZE_MAX, litryn_publish_spread_declaration}};
            size_t at = 0;
            while (at < sizeof(entries) / sizeof(entries[0]) && strcmp(command, entries[at].name))
            {
                ++at;
            }
            if (at == sizeof(entries) / sizeof(entries[0]) ||
                (pass == 0) != (entries[at].items == &m->styles))
            {
                continue; /* Collected above, read where it is used, or in the other pass. */
            }
            if (entries[at].items->length >= entries[at].max)
            {
                return LITRYN_ERROR_LIMIT;
            }
            TRY(entries[at].append(c, h));
        }
    }

    /* New declarations follow the last declaration. */
    size_t insertion = litryn_source_length(m->source);
    for (size_t d = m->declarations.length; d-- > 0;)
    {
        litryn_authored_handle last;
        litryn_authored_origin o;
        TRY(litryn_authored_result_child(c->authored, root, declared[d], &last));
        TRY(litryn_publish_whole(c, last, &o));
        if (o.source_entry == 0) /* The main file's own: an included file's are not its bytes. */
        {
            insertion = o.start + o.length;
            break;
        }
    }
    m->frames_close = m->graphics_close = insertion;
    if (!c->module)
    {
        TRY(litryn_publish_element_paragraphs(c));
        TRY(litryn_publish_figure_images(c));
        TRY(litryn_publish_generated_pictures(c, true));
    }
    TRY(litryn_publish_finish_graph(c));
    TRY(litryn_publish_bind_owners(m));
    if (c->report.outcome == LITRYN_PUBLISHING_READY && !c->module)
    {
        TRY(litryn_publish_collect_warnings(c));
    }
    if (c->report.outcome != LITRYN_PUBLISHING_READY)
    {
        return LITRYN_OK;
    }
    TRY(litryn_publish_build_semantics(c));
    if (c->module)
    {
        return LITRYN_OK;
    }
    /* Each inline format with nothing in it, which its text's reading found. */
    const litryn_authored_origin *empty = m->semantics.empty_bodies.data;
    for (size_t i = 0; i < m->semantics.empty_bodies.length; ++i)
    {
        TRY(litryn_publish_warn(c, LITRYN_PUBLISHING_WARNING_EMPTY_BODY, empty[i]));
    }
    const litryn_semantic_entry *entries = m->semantics.entries.data;
    for (size_t i = 0; m->semantics.pictureless && i < m->semantics.entries.length; ++i)
    {
        if (entries[i].pictureless)
        {
            TRY(litryn_publish_warn(c, LITRYN_PUBLISHING_WARNING_NO_PICTURE, entries[i].origin));
        }
    }
    if (m->semantics.empty_bodies.length || m->semantics.pictureless)
    {
        litryn_publish_sort_warnings(m);
    }
    return LITRYN_OK;
}

/* Materializing frame columns (page_geometry.h litryn_publishing_column_materialize): exact
 * rational edges, each rounded ties-even once. The graph computes every column when it is built
 * (columns_build); text layout, pagination, wraps, glyph geometry and capture read the result
 * thousands of times a publication. */
static litryn_result column_exact(litryn_quantity left, litryn_quantity right,
                                  litryn_authored_operator op, litryn_quantity *out)
{
    litryn_quantity_outcome outcome;
    TRY(litryn_quantity_binary(left, right, op, &outcome, out));
    if (outcome == LITRYN_QUANTITY_OVERFLOW)
    {
        return LITRYN_ERROR_LIMIT;
    }
    return outcome == LITRYN_QUANTITY_EVALUATED ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* An edge in layout units, either sign: a frame may stand off its page's top left. */
static litryn_result column_coordinate(litryn_quantity q, int64_t *out)
{
    if (q.kind != LITRYN_QUANTITY_LENGTH || !litryn_quantity_is_valid(q) ||
        q.as.length.em.numerator)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!q.as.length.absolute.numerator)
    {
        *out = 0;
        return LITRYN_OK;
    }
    litryn_quantity_length magnitude = q.as.length;
    magnitude.absolute.negative = false;
    TRY(litryn_layout_from_length(magnitude, out));
    *out = q.as.length.absolute.negative ? -*out : *out;
    return LITRYN_OK;
}

static litryn_result column_compute(const litryn_publishing *p, size_t frame, size_t column,
                                    litryn_publishing_column_edges *out)
{
    const litryn_publishing_frame *f = (const litryn_publishing_frame *)p->frames.data + frame;
    litryn_quantity q[LITRYN_PUBLISHING_FRAME_LENGTHS];
    for (size_t i = 0; i < LITRYN_PUBLISHING_FRAME_LENGTHS; ++i)
    {
        q[i] = (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = f->lengths[i]};
    }
    litryn_quantity scalar = {.kind = LITRYN_QUANTITY_SCALAR, .as.scalar = {2, 1, false}};
    litryn_quantity used;
    litryn_quantity width;
    litryn_quantity step;
    litryn_quantity left;
    litryn_quantity top;
    litryn_quantity bottom;
    TRY(column_exact(q[LITRYN_PUBLISHING_INSET], scalar, LITRYN_AUTHORED_OPERATOR_MULTIPLY, &used));
    TRY(column_exact(q[LITRYN_PUBLISHING_WIDTH], used, LITRYN_AUTHORED_OPERATOR_SUBTRACT, &width));
    scalar.as.scalar.numerator = f->columns - 1;
    TRY(column_exact(q[LITRYN_PUBLISHING_GUTTER], scalar, LITRYN_AUTHORED_OPERATOR_MULTIPLY,
                     &used));
    TRY(column_exact(width, used, LITRYN_AUTHORED_OPERATOR_SUBTRACT, &width));
    scalar.as.scalar.numerator = f->columns;
    TRY(column_exact(width, scalar, LITRYN_AUTHORED_OPERATOR_DIVIDE, &width));
    TRY(column_exact(q[LITRYN_PUBLISHING_X], q[LITRYN_PUBLISHING_INSET],
                     LITRYN_AUTHORED_OPERATOR_ADD, &left));
    if (column)
    {
        /* Column zero has no offset. An unused gutter must not introduce an
         * overflowing intermediate for an otherwise representable box. */
        TRY(column_exact(width, q[LITRYN_PUBLISHING_GUTTER], LITRYN_AUTHORED_OPERATOR_ADD, &step));
        scalar.as.scalar.numerator = column;
        TRY(column_exact(step, scalar, LITRYN_AUTHORED_OPERATOR_MULTIPLY, &used));
        TRY(column_exact(left, used, LITRYN_AUTHORED_OPERATOR_ADD, &left));
    }
    TRY(column_exact(q[LITRYN_PUBLISHING_Y], q[LITRYN_PUBLISHING_INSET],
                     LITRYN_AUTHORED_OPERATOR_ADD, &top));
    TRY(column_exact(q[LITRYN_PUBLISHING_Y], q[LITRYN_PUBLISHING_HEIGHT],
                     LITRYN_AUTHORED_OPERATOR_ADD, &bottom));
    TRY(column_exact(bottom, q[LITRYN_PUBLISHING_INSET], LITRYN_AUTHORED_OPERATOR_SUBTRACT,
                     &bottom));
    litryn_publishing_column_edges box = {
        .page = f->page,
        .side = f->page < p->pages.length
                    ? ((const litryn_publishing_page *)p->pages.data)[f->page].side
                    : 0};
    TRY(column_coordinate(left, &box.left));
    {
        /* A frame's columns share one measure, the column width rounded once rather than each
         * edge: balancing moves a line between them unchanged, and a story set in them has one
         * measure, which the paragraph composer's uniform route needs. */
        int64_t measure;
        TRY(column_coordinate(width, &measure));
        if (box.left > 0 && measure > INT64_MAX - box.left)
        {
            return LITRYN_ERROR_LIMIT;
        }
        box.right = box.left + measure;
    }
    TRY(column_coordinate(top, &box.top));
    TRY(column_coordinate(bottom, &box.bottom));
    if (f->shaped)
    {
        /* A shaped frame's box is its outline's bounds where its origin stands (LANGUAGE §5):
         * x and y place the origin, the bounds start shape_box from it. */
        const int64_t dx = f->shape_box[0];
        const int64_t dy = f->shape_box[1];
        if ((dx > 0 && (box.left > INT64_MAX - dx || box.right > INT64_MAX - dx)) ||
            (dx < 0 && (box.left < INT64_MIN - dx || box.right < INT64_MIN - dx)) ||
            (dy > 0 && (box.top > INT64_MAX - dy || box.bottom > INT64_MAX - dy)) ||
            (dy < 0 && (box.top < INT64_MIN - dy || box.bottom < INT64_MIN - dy)))
        {
            return LITRYN_ERROR_LIMIT;
        }
        box.left += dx;
        box.right += dx;
        box.top += dy;
        box.bottom += dy;
        if (f->along)
        {
            /* A path frame's one line, unbent: from its bounds' top
             * left, its reach wide and LITRYN_PUBLISHING_ALONG_EXTENT high. */
            const int64_t measure = f->along_end - f->along_start;
            if (measure <= 0 || box.left > INT64_MAX - measure ||
                box.top > INT64_MAX - LITRYN_PUBLISHING_ALONG_EXTENT)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            box.right = box.left + measure;
            box.bottom = box.top + LITRYN_PUBLISHING_ALONG_EXTENT;
        }
    }
    if (box.left >= box.right || box.top >= box.bottom)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = box;
    return LITRYN_OK;
}

static bool rational_same(litryn_quantity_rational a, litryn_quantity_rational b)
{
    return a.numerator == b.numerator && a.denominator == b.denominator && a.negative == b.negative;
}

/* Whether column_compute gives frames a and b the same boxes but for their page: neither shaped,
 * the same columns and the same written lengths, as written. */
static bool columns_same(const litryn_publishing_frame *a, const litryn_publishing_frame *b)
{
    if (a->shaped || b->shaped || a->columns != b->columns)
    {
        return false;
    }
    static const size_t read[] = {LITRYN_PUBLISHING_X,     LITRYN_PUBLISHING_Y,
                                  LITRYN_PUBLISHING_WIDTH, LITRYN_PUBLISHING_HEIGHT,
                                  LITRYN_PUBLISHING_INSET, LITRYN_PUBLISHING_GUTTER};
    for (size_t i = 0; i < sizeof(read) / sizeof(*read); ++i)
    {
        const litryn_quantity_length x = a->lengths[read[i]];
        const litryn_quantity_length y = b->lengths[read[i]];
        if (!rational_same(x.absolute, y.absolute) || !rational_same(x.em, y.em))
        {
            return false;
        }
    }
    return true;
}

/* Every frame's columns, in frame order: column_first[frame] is its first. A column that refuses
 * keeps its refusal for its queries; the graph itself does not refuse. The frames of a flow's
 * pages repeat a few boxes (a left and a right page's): a frame whose boxes one of the last few
 * computed frames gives takes them, with its own page. */
static litryn_result columns_build(litryn_publishing *p)
{
    const litryn_publishing_frame *frames = p->frames.data;
    size_t total = 0;
    TRY(litryn_vector_reserve_exact(&p->column_first, p->frames.length));
    for (size_t i = 0; i < p->frames.length; ++i)
    {
        if (frames[i].columns > SIZE_MAX - total)
        {
            return LITRYN_ERROR_LIMIT;
        }
        TRY(litryn_vector_append(&p->column_first, &total, 1));
        total += frames[i].columns;
    }
    TRY(litryn_vector_reserve_exact(&p->column_edges, total));
    const size_t *first = p->column_first.data;
    size_t computed[4] = {SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX};
    size_t next = 0;
    for (size_t i = 0; i < p->frames.length; ++i)
    {
        size_t same = SIZE_MAX;
        for (size_t c = 0; c < 4 && same == SIZE_MAX; ++c)
        {
            same = computed[c] != SIZE_MAX && columns_same(&frames[computed[c]], &frames[i])
                       ? computed[c]
                       : SIZE_MAX;
        }
        for (size_t k = 0; k < frames[i].columns; ++k)
        {
            litryn_publishing_column_edges e = {0};
            if (same != SIZE_MAX)
            {
                e = ((const litryn_publishing_column_edges *)p->column_edges.data)[first[same] + k];
                if (e.status == LITRYN_OK)
                {
                    e.page = frames[i].page;
                    e.side =
                        frames[i].page < p->pages.length
                            ? ((const litryn_publishing_page *)p->pages.data)[frames[i].page].side
                            : 0;
                }
            }
            else
            {
                e.status = column_compute(p, i, k, &e);
            }
            TRY(litryn_vector_append(&p->column_edges, &e, 1));
        }
        if (same == SIZE_MAX)
        {
            computed[next] = i;
            next = (next + 1) % 4;
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_publishing_column_edges_at(const litryn_publishing *p, size_t frame,
                                                size_t column, litryn_publishing_column_edges *out)
{
    if (!p || !out || frame >= p->frames.length || frame >= p->column_first.length ||
        column >= ((const litryn_publishing_frame *)p->frames.data)[frame].columns)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = ((const litryn_publishing_column_edges *)
                p->column_edges.data)[((const size_t *)p->column_first.data)[frame] + column];
    return LITRYN_OK;
}

void litryn_publishing_destroy(litryn_publishing *p)
{
    if (p && p->borrowed)
    {
        if (p->left_out)
        {
            litryn_deallocate(p->allocator, p->left_out, p->left_out_count, 1);
        }
        litryn_deallocate(p->allocator, p, sizeof(*p), _Alignof(litryn_publishing));
    }
    else if (p)
    {
        litryn_semantic_index_destroy(&p->semantics);
        litryn_held_names_destroy(&p->names);
        litryn_command_manifest_destroy(p->commands);
        litryn_vector_destroy(&p->column_first);
        litryn_vector_destroy(&p->column_edges);
        const litryn_publishing_use *uses = p->uses.data;
        for (size_t i = 0; i < p->uses.length; ++i)
        {
            litryn_library_module_release((litryn_library_module *)uses[i].module);
        }
        litryn_vector_destroy(&p->uses);
        litryn_vector_destroy(&p->fonts);
        litryn_vector_destroy(&p->values);
        litryn_vector_destroy(&p->value_uses);
        litryn_vector_destroy(&p->warnings);
        litryn_publish_text_chunks_destroy(&p->text_chunks);
        litryn_vector_destroy(&p->problems);
        litryn_vector_destroy(&p->missing);
        if (p->left_out)
        {
            litryn_deallocate(p->allocator, p->left_out, p->left_out_count, 1);
        }
        litryn_vector_destroy(&p->value_bindings);
        litryn_vector_destroy(&p->placements);
        litryn_vector_destroy(&p->placement_overrides);
        litryn_vector_destroy(&p->inputs);
        litryn_vector_destroy(&p->page_gaps);
        litryn_vector_destroy(&p->identity);
        litryn_vector_destroy(&p->hyphenate_exceptions);
        litryn_vector_destroy(&p->spots);
        litryn_vector_destroy(&p->element_paragraphs);
        litryn_vector_destroy(&p->use_arguments);
        litryn_vector_destroy(&p->input_strings);
        litryn_vector_destroy(&p->strings);
        litryn_vector_destroy(&p->input_reads);
        litryn_vector_destroy(&p->lua_readings);
        litryn_vector_destroy(&p->path_segments);
        litryn_vector_destroy(&p->outline_spans);
        litryn_tab_table_destroy(&p->tab_lists);
        litryn_stop_table_destroy(&p->stop_lists);
        litryn_vector_destroy(&p->shapes);
        litryn_vector_destroy(&p->layers);
        litryn_vector_destroy(&p->document_layers);
        litryn_vector_destroy(&p->layer_names);
        litryn_vector_destroy(&p->non_printing);
        litryn_vector_destroy(&p->placement_layers);
        litryn_vector_destroy(&p->nodes);
        litryn_vector_destroy(&p->effects);
        litryn_vector_destroy(&p->wraps);
        litryn_vector_destroy(&p->gradients);
        litryn_vector_destroy(&p->line_parts);
        litryn_vector_destroy(&p->corner_parts);
        litryn_vector_destroy(&p->owners);
        litryn_vector_destroy(&p->declarations);
        litryn_vector_destroy(&p->sequences);
        litryn_vector_destroy(&p->resources);
        litryn_vector_destroy(&p->images);
        litryn_vector_destroy(&p->graphics);
        litryn_vector_destroy(&p->frame_paints);
        litryn_vector_destroy(&p->styled_paints);
        litryn_vector_destroy(&p->box_edges);
        litryn_vector_destroy(&p->style_objects);
        litryn_vector_destroy(&p->furniture);
        litryn_vector_destroy(&p->instances);
        litryn_vector_destroy(&p->places);
        litryn_vector_destroy(&p->anchor_wraps);
        litryn_vector_destroy(&p->styles);
        litryn_vector_destroy(&p->frames);
        litryn_vector_destroy(&p->stories);
        litryn_vector_destroy(&p->pages);
        litryn_deallocate(p->allocator, p, sizeof(*p), _Alignof(litryn_publishing));
    }
}

/* What a build leaves out (LANGUAGE "Problems and their stand-ins"): the nodes, each with its
 * problem, and per authored node whether it is hidden, itself or with what holds it. */
typedef struct left_out_set
{
    litryn_vector nodes;    /* litryn_authored_handle */
    litryn_vector problems; /* litryn_publishing_problem, one per node */
    /* The files a left-out node named missing or differing from its pin
     * (litryn_publishing_dependency), once each, their texts held in `text`. */
    litryn_vector missing;
    litryn_held_text text;
    unsigned char *hidden;
    size_t count;
} left_out_set;

/* A length option `key` of left-out call `h` written as an exact length, which reads without the
 * graph: false where it is not written so or does not read. */
static litryn_result left_out_length(collector *c, litryn_authored_handle h, const char *key,
                                     int64_t *units, bool *read)
{
    const litryn_authored_result *a = c->authored;
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(a, h, &n));
    *read = false;
    for (size_t i = 0; n.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION && i < n.entry_count; ++i)
    {
        litryn_authored_entry e;
        litryn_authored_node_info binding;
        TRY(litryn_authored_result_entry(a, h, i, &e));
        TRY(litryn_authored_result_node(a, e.target, &binding));
        litryn_authored_name spelled;
        size_t segments = 0;
        litryn_authored_origin o;
        if (e.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT || binding.kind != LITRYN_AUTHORED_BINDING ||
            binding.entry_count != 1 ||
            litryn_authored_result_name(a, e.target, &spelled) != LITRYN_OK ||
            litryn_authored_result_name_segment_count(a, spelled, &segments) != LITRYN_OK ||
            segments != 1 || litryn_authored_result_name_segment(a, spelled, 0, &o) != LITRYN_OK ||
            o.length != strlen(key))
        {
            continue;
        }
        char word[16];
        TRY(litryn_authored_result_copy_origin(a, &o, c->model->id, c->model->source, word));
        if (memcmp(word, key, o.length))
        {
            continue;
        }
        litryn_authored_entry value;
        TRY(litryn_authored_result_entry(a, e.target, 0, &value));
        litryn_quantity_evaluation q;
        const litryn_result evaluated = litryn_quantity_evaluate(
            c->model->allocator, c->model->source, c->model->id, a, value.target, NULL, &q);
        if (evaluated == LITRYN_ERROR_OUT_OF_MEMORY)
        {
            return evaluated;
        }
        /* What does not read (a value syntax found missing) is not read. */
        *read = evaluated == LITRYN_OK && q.outcome == LITRYN_QUANTITY_EVALUATED &&
                !q.contextual_units && q.value.kind == LITRYN_QUANTITY_LENGTH &&
                !q.value.as.length.em.numerator &&
                litryn_publish_signed_units(q.value.as.length, units) == LITRYN_OK;
        return LITRYN_OK;
    }
    return LITRYN_OK;
}

/* Each left-out object of a declared page's tree is marked there (LANGUAGE "Problems and their
 * stand-ins"): the box its x, y, width and height give, read as exact lengths where they are
 * written so, in what holds it, else the point its x and y give (zero where unread), as the
 * page's coordinates bound it. */
static litryn_result left_out_marks(collector *c, const left_out_set *set)
{
    litryn_publishing *m = c->model;
    const left_out_place *places = c->left_out_places.data;
    const litryn_authored_handle *units = set->nodes.data;
    litryn_publishing_problem *problems = m->problems.data;
    for (size_t k = 0; k < set->nodes.length && k < m->problems.length; ++k)
    {
        size_t at = 0;
        while (at < c->left_out_places.length && places[at].object.index != units[k].index)
        {
            ++at;
        }
        if (at == c->left_out_places.length)
        {
            continue;
        }
        static const char *const keys[] = {"x", "y", "width", "height"};
        int64_t v[4] = {0};
        bool read[4];
        for (size_t i = 0; i < 4; ++i)
        {
            /* What cannot be read leaves that length unread: the mark never refuses the graph. */
            const litryn_result r = left_out_length(c, units[k], keys[i], &v[i], &read[i]);
            if (r == LITRYN_ERROR_OUT_OF_MEMORY)
            {
                return r;
            }
            read[i] = r == LITRYN_OK && read[i];
            v[i] = read[i] ? v[i] : 0;
        }
        const bool box = read[2] && read[3] && v[2] > 0 && v[3] > 0 && v[0] <= INT64_MAX - v[2] &&
                         v[1] <= INT64_MAX - v[3];
        const int64_t corners[4][2] = {{v[0], v[1]},
                                       {box ? v[0] + v[2] : v[0], v[1]},
                                       {v[0], box ? v[1] + v[3] : v[1]},
                                       {box ? v[0] + v[2] : v[0], box ? v[1] + v[3] : v[1]}};
        const litryn_affine content =
            places[at].parent < m->nodes.length
                ? ((const litryn_publishing_node *)m->nodes.data)[places[at].parent].content
                : litryn_affine_identity();
        litryn_i64 bounds[4] = {INT64_MAX, INT64_MAX, INT64_MIN, INT64_MIN};
        bool placed = true;
        for (size_t i = 0; i < 4 && placed; ++i)
        {
            int64_t x;
            int64_t y;
            placed =
                litryn_affine_apply(&content, corners[i][0], corners[i][1], &x, &y) == LITRYN_OK;
            bounds[0] = placed && x < bounds[0] ? x : bounds[0];
            bounds[1] = placed && y < bounds[1] ? y : bounds[1];
            bounds[2] = placed && x > bounds[2] ? x : bounds[2];
            bounds[3] = placed && y > bounds[3] ? y : bounds[3];
        }
        if (placed)
        {
            problems[k].marked = true;
            problems[k].mark_owner = places[at].owner;
            problems[k].mark_page = problems[k].mark_frame = SIZE_MAX;
            memcpy(problems[k].mark, bounds, sizeof(bounds));
        }
    }
    return LITRYN_OK;
}

static litryn_result
build(litryn_allocator allocator, const litryn_source *source, litryn_source_id id,
      const litryn_authored_result *authored, const litryn_publishing_occurrences *occurrences,
      const litryn_library_bank *libraries, bool module, litryn_publishing_lua_values *lua,
      const litryn_publishing_pictures *pictures, const left_out_set *left_out,
      const litryn_publishing_derivation *derive, litryn_publishing_report *out)
{
    if (!litryn_allocator_is_valid(allocator) || !source || !authored || !out ||
        (occurrences && occurrences->count && !occurrences->counts))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_authored_result_validate_source(authored, 0, id, source));
    litryn_publishing *p = NULL;
    TRY(litryn_allocate(allocator, sizeof(*p), _Alignof(litryn_publishing), (void **)&p));
    *p = (litryn_publishing){.allocator = allocator,
                             .cmyk_profile = "",
                             .source = source,
                             .authored = authored,
                             .id = id,
                             .libraries = libraries,
                             .revision = litryn_source_revision(source),
                             .configuration = litryn_authored_handle_null(),
                             .reading_order = litryn_authored_handle_null(),
                             .document_style = SIZE_MAX,
                             .document_style_id = "",
                             .paper_name = ""};
    litryn_held_names_init(&p->names, allocator);
    collector c = {.model = p,
                   .decorations = litryn_authored_handle_null(),
                   .paper_value = litryn_authored_handle_null(),
                   .document_note_rule = litryn_authored_handle_null(),
                   .document_note_space = litryn_authored_handle_null(),
                   .document_grid = {litryn_authored_handle_null(), litryn_authored_handle_null()},
                   .document_base = litryn_authored_handle_null(),
                   .scope = SIZE_MAX,
                   .bound_read = SIZE_MAX,
                   .authored = authored,
                   .module = module,
                   .lua = lua,
                   .pictures = pictures,
                   .derive = derive,
                   .left_out = left_out ? left_out->hidden : NULL,
                   .left_out_count = left_out ? left_out->count : 0,
                   .occurrences = occurrences,
                   /* The graph spans the whole document: only its depth is fixed (DEVELOPMENT "No
                      artificial limits"). */
                   .budget = {.max_visits = SIZE_MAX,
                              .max_bytes = SIZE_MAX,
                              .max_records = SIZE_MAX,
                              .max_depth = LITRYN_PUBLISHING_EVALUATION_DEPTH,
                              .max_logical = SIZE_MAX,
                              .max_persistent_empty = SIZE_MAX}};
    litryn_result status = litryn_semantic_index_init(&p->semantics, allocator);
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&p->pages, allocator, sizeof(litryn_publishing_page),
                                    _Alignof(litryn_publishing_page));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&p->stories, allocator, sizeof(litryn_publishing_story),
                                    _Alignof(litryn_publishing_story));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&p->frames, allocator, sizeof(litryn_publishing_frame),
                                    _Alignof(litryn_publishing_frame));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&p->styles, allocator, sizeof(litryn_publishing_style),
                                    _Alignof(litryn_publishing_style));
    }

    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&p->furniture, allocator, sizeof(litryn_publishing_furniture),
                                    _Alignof(litryn_publishing_furniture));
    }

    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&p->instances, allocator, sizeof(litryn_publishing_instance),
                                    _Alignof(litryn_publishing_instance));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&p->places, allocator, sizeof(litryn_publishing_text_place),
                                    _Alignof(litryn_publishing_text_place));
    }
    if (status == LITRYN_OK)
    {
        status =
            litryn_vector_init(&p->anchor_wraps, allocator, sizeof(litryn_publishing_anchor_wrap),
                               _Alignof(litryn_publishing_anchor_wrap));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&p->graphics, allocator, sizeof(litryn_publishing_graphic),
                                    _Alignof(litryn_publishing_graphic));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&p->frame_paints, allocator, sizeof(litryn_publishing_graphic),
                                    _Alignof(litryn_publishing_graphic));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&p->styled_paints, allocator, sizeof(litryn_publishing_graphic),
                                    _Alignof(litryn_publishing_graphic));
    }
    if (status == LITRYN_OK)
    {
        status =
            litryn_vector_init(&p->box_edges, allocator, sizeof(litryn_publishing_stroke_edges),
                               _Alignof(litryn_publishing_stroke_edges));
    }
    if (status == LITRYN_OK)
    {
        status =
            litryn_vector_init(&p->style_objects, allocator, sizeof(litryn_publishing_style_object),
                               _Alignof(litryn_publishing_style_object));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&p->images, allocator, sizeof(litryn_publishing_image),
                                    _Alignof(litryn_publishing_image));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&p->uses, allocator, sizeof(litryn_publishing_use),
                                    _Alignof(litryn_publishing_use));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&p->resources, allocator, sizeof(litryn_publishing_resource),
                                    _Alignof(litryn_publishing_resource));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&p->sequences, allocator, sizeof(litryn_publishing_sequence),
                                    _Alignof(litryn_publishing_sequence));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&p->declarations, allocator, sizeof(size_t), _Alignof(size_t));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&p->owners, allocator, sizeof(litryn_publishing_owner),
                                    _Alignof(litryn_publishing_owner));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&p->nodes, allocator, sizeof(litryn_publishing_node),
                                    _Alignof(litryn_publishing_node));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&p->effects, allocator, sizeof(litryn_publishing_effect),
                                    _Alignof(litryn_publishing_effect));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&p->wraps, allocator, sizeof(litryn_publishing_wrap),
                                    _Alignof(litryn_publishing_wrap));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&p->gradients, allocator, sizeof(litryn_publishing_gradients),
                                    _Alignof(litryn_publishing_gradients));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&p->line_parts, allocator, sizeof(litryn_publishing_line_part),
                                    _Alignof(litryn_publishing_line_part));
    }
    if (status == LITRYN_OK)
    {
        status =
            litryn_vector_init(&p->corner_parts, allocator, sizeof(litryn_publishing_corner_part),
                               _Alignof(litryn_publishing_corner_part));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&p->shapes, allocator, sizeof(litryn_publishing_shape),
                                    _Alignof(litryn_publishing_shape));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&p->path_segments, allocator, sizeof(litryn_path_segment),
                                    _Alignof(litryn_path_segment));
    }
    if (status == LITRYN_OK)
    {
        status =
            litryn_vector_init(&p->outline_spans, allocator, sizeof(uint32_t), _Alignof(uint32_t));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_tab_table_init(&p->tab_lists, allocator);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_stop_table_init(&p->stop_lists, allocator);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&p->placements, allocator, sizeof(litryn_publishing_placement),
                                    _Alignof(litryn_publishing_placement));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&p->placement_overrides, allocator,
                                    sizeof(litryn_publishing_placement_override),
                                    _Alignof(litryn_publishing_placement_override));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&p->inputs, allocator, sizeof(litryn_publishing_input),
                                    _Alignof(litryn_publishing_input));
    }
    if (status == LITRYN_OK)
    {
        status =
            litryn_vector_init(&p->use_arguments, allocator, sizeof(litryn_publishing_use_argument),
                               _Alignof(litryn_publishing_use_argument));
    }
    if (status == LITRYN_OK)
    {
        status =
            litryn_vector_init(&p->input_strings, allocator, sizeof(litryn_publishing_input_string),
                               _Alignof(litryn_publishing_input_string));
    }
    if (status == LITRYN_OK)
    {
        /* Offset zero is the empty string, every string's before one is held. */
        status = litryn_vector_init(&p->strings, allocator, 1, 1);
        if (status == LITRYN_OK)
        {
            status = litryn_vector_append(&p->strings, "", 1);
        }
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&p->input_reads, allocator, sizeof(litryn_authored_origin),
                                    _Alignof(litryn_authored_origin));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&p->column_first, allocator, sizeof(size_t), _Alignof(size_t));
    }
    if (status == LITRYN_OK)
    {
        status =
            litryn_vector_init(&p->column_edges, allocator, sizeof(litryn_publishing_column_edges),
                               _Alignof(litryn_publishing_column_edges));
    }
    if (status == LITRYN_OK)
    {
        status =
            litryn_vector_init(&p->lua_readings, allocator, sizeof(litryn_publishing_lua_reading),
                               _Alignof(litryn_publishing_lua_reading));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&p->page_gaps, allocator, sizeof(page_gap), _Alignof(page_gap));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&p->identity, allocator, 1, 1);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&p->hyphenate_exceptions, allocator, 1, 1);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&p->element_paragraphs, allocator, sizeof(element_paragraph),
                                    _Alignof(element_paragraph));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&p->spots, allocator, sizeof(litryn_spot_ink),
                                    _Alignof(litryn_spot_ink));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&p->layers, allocator, sizeof(litryn_publishing_layer),
                                    _Alignof(litryn_publishing_layer));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&p->document_layers, allocator, sizeof(const char *),
                                    _Alignof(const char *));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&p->layer_names, allocator, sizeof(layer_name),
                                    _Alignof(layer_name));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&p->non_printing, allocator, sizeof(bool), _Alignof(bool));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&p->placement_layers, allocator, sizeof(unsigned),
                                    _Alignof(unsigned));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&p->fonts, allocator, sizeof(litryn_publishing_font),
                                    _Alignof(litryn_publishing_font));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&p->values, allocator, sizeof(litryn_publishing_value),
                                    _Alignof(litryn_publishing_value));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&p->value_uses, allocator, sizeof(litryn_publishing_value_use),
                                    _Alignof(litryn_publishing_value_use));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&p->warnings, allocator, sizeof(litryn_publishing_warning),
                                    _Alignof(litryn_publishing_warning));
    }
    if (status == LITRYN_OK)
    {
        status =
            litryn_vector_init(&p->text_chunks, allocator, sizeof(litryn_publishing_text_chunks),
                               _Alignof(litryn_publishing_text_chunks));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&c.graph_nodes, allocator, sizeof(litryn_authored_handle),
                                    _Alignof(litryn_authored_handle));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&p->value_bindings, allocator,
                                    sizeof(litryn_publishing_value_binding),
                                    _Alignof(litryn_publishing_value_binding));
    }
    if (status == LITRYN_OK)
    {
        /* Declarations are data: value functions in fields read them without running Lua. */
        litryn_command_manifest_report commands;
        status = litryn_command_manifest_collect(
            allocator, source, id, authored,
            (litryn_command_manifest_limits){.commands = SIZE_MAX,
                                             .schema = {.fields = 1024,
                                                        .bytes = 1048576,
                                                        .visits = 1048576,
                                                        .depth = 1024,
                                                        .storage_bytes = 4194304}},
            &commands);
        p->commands = status == LITRYN_OK ? commands.result : NULL;
        /* A \\command that cannot be declared as written is its problem (3420), and one named
         * like another a name taken (3168), at what it names: evaluation would refuse the whole
         * document there. */
        if (status == LITRYN_OK &&
            (commands.outcome == LITRYN_COMMAND_MANIFEST_NAME ||
             commands.outcome == LITRYN_COMMAND_MANIFEST_DUPLICATE ||
             commands.outcome == LITRYN_COMMAND_MANIFEST_LIMIT) &&
            commands.origin.length)
        {
            litryn_authored_origin at = commands.origin;
            litryn_authored_origin named;
            if (litryn_authored_handle_is_valid(commands.subject) &&
                litryn_publish_whole(&c, commands.subject, &named) == LITRYN_OK)
            {
                at = named;
            }
            status = hinted(&c, at,
                            commands.outcome == LITRYN_COMMAND_MANIFEST_DUPLICATE
                                ? LITRYN_PUBLISHING_HINT_DECLARATION_NAME
                                : LITRYN_PUBLISHING_HINT_COMMAND_DECLARATION);
        }
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&c.figure_sites, allocator, sizeof(figure_site),
                                    _Alignof(figure_site));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&c.element_sites, allocator, sizeof(litryn_authored_handle),
                                    _Alignof(litryn_authored_handle));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&c.drawn_sites, allocator, sizeof(litryn_authored_handle),
                                    _Alignof(litryn_authored_handle));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&c.tree_calls, allocator, sizeof(litryn_authored_handle),
                                    _Alignof(litryn_authored_handle));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&c.margin_text_uses, allocator, sizeof(margin_text_use),
                                    _Alignof(margin_text_use));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&c.use_sites, allocator, sizeof(litryn_authored_handle),
                                    _Alignof(litryn_authored_handle));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&c.repeated, allocator, sizeof(litryn_authored_origin),
                                    _Alignof(litryn_authored_origin));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&c.fragments, allocator, sizeof(litryn_library_fragment),
                                    _Alignof(litryn_library_fragment));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&c.generated_uses, allocator, sizeof(generated_use),
                                    _Alignof(generated_use));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&c.style_offsets, allocator, sizeof(size_t), _Alignof(size_t));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&c.style_marks, allocator, 1, 1);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&c.style_seen, allocator, 1, 1);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&c.object_read, allocator, 1, 1);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&c.spelled_reads, allocator, sizeof(spelled_read),
                                    _Alignof(spelled_read));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&c.instances, allocator, sizeof(artwork_instance),
                                    _Alignof(artwork_instance));
    }
    if (status == LITRYN_OK)
    {
        status =
            litryn_vector_init(&c.bound, allocator, sizeof(bound_input), _Alignof(bound_input));
    }
    if (status == LITRYN_OK)
    {
        status =
            litryn_vector_init(&c.choices, allocator, sizeof(choice_entry), _Alignof(choice_entry));
    }
    if (status == LITRYN_OK)
    {
        status =
            litryn_vector_init(&c.given_reads, allocator, sizeof(given_read), _Alignof(given_read));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&c.left_out_places, allocator, sizeof(left_out_place),
                                    _Alignof(left_out_place));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&c.standing, allocator, sizeof(litryn_publishing_problem),
                                    _Alignof(litryn_publishing_problem));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&c.missing, allocator, sizeof(litryn_publishing_dependency),
                                    _Alignof(litryn_publishing_dependency));
    }
    if (status == LITRYN_OK)
    {
        status = collect(&c);
    }
    litryn_vector_destroy(&c.figure_sites);
    litryn_vector_destroy(&c.element_sites);
    litryn_vector_destroy(&c.drawn_sites);
    litryn_vector_destroy(&c.tree_calls);
    litryn_vector_destroy(&c.use_sites);
    litryn_vector_destroy(&c.margin_text_uses);
    litryn_vector_destroy(&c.repeated);
    for (size_t f = 0; f < c.fragments.length; ++f)
    {
        litryn_library_fragment_destroy((litryn_library_fragment *)c.fragments.data + f);
    }
    litryn_vector_destroy(&c.fragments);
    litryn_vector_destroy(&c.generated_uses);
    litryn_vector_destroy(&c.style_offsets);
    litryn_vector_destroy(&c.style_marks);
    litryn_vector_destroy(&c.style_seen);
    litryn_vector_destroy(&c.object_read);
    litryn_vector_destroy(&c.spelled_reads);
    litryn_vector_destroy(&c.instances);
    litryn_vector_destroy(&c.bound);
    litryn_vector_destroy(&c.choices);
    litryn_vector_destroy(&c.given_reads);
    for (size_t t = 0; t < 8; ++t)
    {
        if (c.ids[t].slots)
        {
            litryn_deallocate(allocator, c.ids[t].slots, c.ids[t].capacity * sizeof(size_t),
                              _Alignof(size_t));
        }
    }
    if (status == LITRYN_ERROR_INVALID_ARGUMENT && c.report.outcome >= LITRYN_PUBLISHING_STRUCTURE)
    {
        litryn_publish_nested_setup(&c);
        status = LITRYN_OK;
    }
    litryn_vector_destroy(&c.graph_nodes);
    if (status == LITRYN_OK && c.lua_missed && (!c.lua || !c.lua->stand_ins) &&
        c.report.outcome != LITRYN_PUBLISHING_DEPENDENCY)
    {
        /* A stand-in reached the graph, and anything refused after it may be its doing: the
         * first call without a value stands for all of them until they have one. */
        c.report = (litryn_publishing_report){.outcome = LITRYN_PUBLISHING_UNSUPPORTED,
                                              .origin = c.lua_miss,
                                              .hint = LITRYN_PUBLISHING_HINT_LUA_TRUST};
    }
    if (status == LITRYN_OK && c.report.outcome == LITRYN_PUBLISHING_READY && left_out &&
        left_out->hidden)
    {
        status = litryn_vector_init(&p->problems, allocator, sizeof(litryn_publishing_problem),
                                    _Alignof(litryn_publishing_problem));
        if (status == LITRYN_OK && left_out->problems.length)
        {
            status = litryn_vector_append(&p->problems, left_out->problems.data,
                                          left_out->problems.length);
        }
        if (status == LITRYN_OK)
        {
            status = left_out_marks(&c, left_out);
        }
        if (status == LITRYN_OK)
        {
            status = litryn_allocate(allocator, left_out->count, 1, (void **)&p->left_out);
        }
        if (status == LITRYN_OK)
        {
            memcpy(p->left_out, left_out->hidden, left_out->count);
            p->left_out_count = left_out->count;
        }
    }
    if (status == LITRYN_OK && c.report.outcome == LITRYN_PUBLISHING_READY && c.standing.length)
    {
        if (!p->problems.element_size)
        {
            status = litryn_vector_init(&p->problems, allocator, sizeof(litryn_publishing_problem),
                                        _Alignof(litryn_publishing_problem));
        }
        status = status == LITRYN_OK
                     ? litryn_vector_append(&p->problems, c.standing.data, c.standing.length)
                     : status;
    }
    if (status == LITRYN_OK && c.report.outcome == LITRYN_PUBLISHING_READY &&
        ((left_out && left_out->missing.length) || c.missing.length))
    {
        status = litryn_vector_init(&p->missing, allocator, sizeof(litryn_publishing_dependency),
                                    _Alignof(litryn_publishing_dependency));
        const litryn_publishing_dependency *found =
            left_out && left_out->missing.length ? left_out->missing.data : NULL;
        for (size_t k = 0; status == LITRYN_OK && found && k < left_out->missing.length; ++k)
        {
            status = litryn_publish_missing_add(&p->missing, &p->names.text, found + k);
        }
        found = c.missing.data;
        for (size_t k = 0; status == LITRYN_OK && k < c.missing.length; ++k)
        {
            status = litryn_publish_missing_add(&p->missing, &p->names.text, found + k);
        }
    }
    if (status == LITRYN_OK && c.report.outcome == LITRYN_PUBLISHING_READY)
    {
        status = columns_build(p);
    }
    /* A refusal's texts, held in the graph while it was built, are the report's own. */
    litryn_publishing_report report = c.report;
    /* Charge what each attempt produced, even if a stand-in causes
     * another attempt. The semantic index owns its entries separately. */
    report.work.made = litryn_stage_sum(report.text_items_made, c.budget.records);
    report.work.made = litryn_stage_sum(report.work.made, p->semantics.entries.length);
    report.work.walked = c.budget.visits;
    litryn_held_text_init(&report.text, allocator);
    if (status == LITRYN_OK && c.report.outcome != LITRYN_PUBLISHING_READY)
    {
        status = litryn_publishing_dependency_hold(&report.text, &c.report.dependency,
                                                   &report.dependency);
    }
    if (status == LITRYN_OK && c.report.outcome == LITRYN_PUBLISHING_READY)
    {
        report.result = p;
    }
    else
    {
        litryn_publishing_destroy(p);
    }
    litryn_vector_destroy(&c.left_out_places);
    litryn_vector_destroy(&c.standing);
    litryn_vector_destroy(&c.missing);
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

/* The whole of node `h`, or a zero-length origin where it has none. */
static litryn_result whole_of(const litryn_authored_result *a, litryn_authored_handle h,
                              litryn_authored_origin *out)
{
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(a, h, &n));
    *out = (litryn_authored_origin){.start = SIZE_MAX};
    for (size_t i = 0; i < n.origin_count; ++i)
    {
        litryn_authored_origin o;
        TRY(litryn_authored_result_origin(a, h, i, &o));
        if (o.role == LITRYN_AUTHORED_ORIGIN_WHOLE)
        {
            *out = o;
            break;
        }
    }
    return LITRYN_OK;
}

bool litryn_publish_holds(litryn_authored_origin outer, litryn_authored_origin inner)
{
    return outer.start != SIZE_MAX && outer.source_entry == inner.source_entry &&
           outer.start <= inner.start && inner.start - outer.start <= outer.length &&
           inner.length <= outer.length - (inner.start - outer.start);
}

/* What a refusal at `at` leaves out, by its problem's stand-in class (LANGUAGE "Problems and their
 * stand-ins"), found down the nodes holding `at` from the file root: an option, the innermost
 * argument or field of a call or record, or item of a list, holding it; a declaration, the root
 * statement holding it; an object, the innermost call of a page tree's body holding it, else that
 * root statement. Null when nothing holds it. */
/* What stands in for a problem the graph finds: its class's, but bytes no UTF-8 holds, which in a
 * value are that value's error, its option left out (LANGUAGE "Problems and their stand-ins"). */
static litryn_problem_class graph_problem_class(litryn_publishing_hint hint)
{
    return hint == LITRYN_PUBLISHING_HINT_MALFORMED_TEXT
               ? LITRYN_PROBLEM_CLASS_OPTION
               : litryn_problem_class_of(LITRYN_PUBLISHING_HINT_PROBLEM_BASE + (unsigned)hint);
}

static litryn_result left_out_unit(const litryn_authored_result *a, litryn_problem_class kind,
                                   litryn_authored_origin at, bool statements,
                                   litryn_authored_handle stop, litryn_authored_handle *out)
{
    *out = litryn_authored_handle_null();
    litryn_authored_handle h;
    TRY(litryn_authored_result_root_content(a, &h));
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(a, h, &n));
    bool statement = true; /* `h`'s children are root statements. */
    bool body = false;     /* `h` is a body: a content argument or what it holds. */
    litryn_authored_kind held = n.kind;
    for (;;)
    {
        litryn_authored_handle next = litryn_authored_handle_null();
        bool next_body = false;
        for (size_t i = 0;
             i < n.child_count + n.entry_count && !litryn_authored_handle_is_valid(next); ++i)
        {
            litryn_authored_handle child;
            bool in_body = body;
            if (i < n.child_count)
            {
                TRY(litryn_authored_result_child(a, h, i, &child));
            }
            else
            {
                litryn_authored_entry e;
                TRY(litryn_authored_result_entry(a, h, i - n.child_count, &e));
                child = e.target;
                in_body = e.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT;
            }
            litryn_authored_origin o;
            if (litryn_authored_handle_is_valid(child) && whole_of(a, child, &o) == LITRYN_OK &&
                litryn_publish_holds(o, at))
            {
                next = child;
                next_body = in_body;
            }
        }
        if (!litryn_authored_handle_is_valid(next) || next.index == stop.index)
        {
            return LITRYN_OK; /* `stop` is never its own unit: what holds it is. */
        }
        litryn_authored_node_info m;
        TRY(litryn_authored_result_node(a, next, &m));
        if (statement && statements)
        {
            *out = next; /* A declaration, and an object's last resort. */
            if (kind == LITRYN_PROBLEM_CLASS_DECLARATION)
            {
                return LITRYN_OK;
            }
            if (kind == LITRYN_PROBLEM_CLASS_OPTION)
            {
                *out = litryn_authored_handle_null();
            }
        }
        else
        {
            const bool argument =
                (m.kind == LITRYN_AUTHORED_BINDING ||
                 m.kind == LITRYN_AUTHORED_POSITIONAL_ARGUMENT) &&
                (held == LITRYN_AUTHORED_CONSTRUCT_INVOCATION || held == LITRYN_AUTHORED_RECORD);
            if ((kind == LITRYN_PROBLEM_CLASS_OPTION &&
                 (argument || held == LITRYN_AUTHORED_SEQUENCE)) ||
                (kind == LITRYN_PROBLEM_CLASS_OBJECT && next_body &&
                 m.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION))
            {
                *out = next;
            }
        }
        statement = false;
        body = next_body && m.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION;
        held = m.kind;
        h = next;
        n = m;
    }
}

/* Marks `h` and everything it holds hidden. */
static litryn_result hide(const litryn_authored_result *a, litryn_authored_handle h,
                          left_out_set *set, litryn_allocator allocator)
{
    litryn_vector stack;
    TRY(litryn_vector_init(&stack, allocator, sizeof(litryn_authored_handle),
                           _Alignof(litryn_authored_handle)));
    litryn_result r = litryn_vector_append(&stack, &h, 1);
    while (r == LITRYN_OK && stack.length)
    {
        const litryn_authored_handle top =
            ((const litryn_authored_handle *)stack.data)[--stack.length];
        litryn_authored_node_info n;
        r = top.index < set->count ? litryn_authored_result_node(a, top, &n)
                                   : LITRYN_ERROR_INVALID_ARGUMENT;
        if (r != LITRYN_OK)
        {
            break;
        }
        set->hidden[top.index] = 1;
        for (size_t i = 0; r == LITRYN_OK && i < n.child_count + n.entry_count; ++i)
        {
            litryn_authored_handle child;
            if (i < n.child_count)
            {
                r = litryn_authored_result_child(a, top, i, &child);
            }
            else
            {
                litryn_authored_entry e;
                r = litryn_authored_result_entry(a, top, i - n.child_count, &e);
                child = e.target;
            }
            if (r == LITRYN_OK && litryn_authored_handle_is_valid(child))
            {
                r = litryn_vector_append(&stack, &child, 1);
            }
        }
    }
    litryn_vector_destroy(&stack);
    return r;
}

/* Whether syntax found a problem in `h` or what it holds. */
static litryn_result syntax_within(const litryn_authored_result *a, litryn_authored_handle h,
                                   litryn_allocator allocator, bool *out)
{
    *out = false;
    litryn_vector stack;
    TRY(litryn_vector_init(&stack, allocator, sizeof(litryn_authored_handle),
                           _Alignof(litryn_authored_handle)));
    litryn_result r = litryn_vector_append(&stack, &h, 1);
    while (r == LITRYN_OK && stack.length && !*out)
    {
        const litryn_authored_handle top =
            ((const litryn_authored_handle *)stack.data)[--stack.length];
        litryn_authored_node_info n;
        r = litryn_authored_result_node(a, top, &n);
        for (size_t i = 0; r == LITRYN_OK && i < n.issue_count && !*out; ++i)
        {
            litryn_authored_issue issue;
            r = litryn_authored_result_issue(a, top, i, &issue);
            *out = r == LITRYN_OK && issue.domain == LITRYN_AUTHORED_ISSUE_SYNTAX;
        }
        for (size_t i = 0; r == LITRYN_OK && i < n.child_count + n.entry_count; ++i)
        {
            litryn_authored_handle child;
            if (i < n.child_count)
            {
                r = litryn_authored_result_child(a, top, i, &child);
            }
            else
            {
                litryn_authored_entry e;
                r = litryn_authored_result_entry(a, top, i - n.child_count, &e);
                child = e.target;
            }
            if (r == LITRYN_OK && litryn_authored_handle_is_valid(child))
            {
                r = litryn_vector_append(&stack, &child, 1);
            }
        }
    }
    litryn_vector_destroy(&stack);
    return r;
}

/* Allocates the set's nodes once. */
static litryn_result left_out_init(left_out_set *set, litryn_allocator allocator)
{
    if (set->hidden)
    {
        return LITRYN_OK;
    }
    TRY(litryn_allocate(allocator, set->count ? set->count : 1, 1, (void **)&set->hidden));
    memset(set->hidden, 0, set->count ? set->count : 1);
    TRY(litryn_vector_init(&set->nodes, allocator, sizeof(litryn_authored_handle),
                           _Alignof(litryn_authored_handle)));
    TRY(litryn_vector_init(&set->missing, allocator, sizeof(litryn_publishing_dependency),
                           _Alignof(litryn_publishing_dependency)));
    return litryn_vector_init(&set->problems, allocator, sizeof(litryn_publishing_problem),
                              _Alignof(litryn_publishing_problem));
}

/* Whether a build refused for a file that is missing or differs from its pin, which stands in as
 * any file's problem does (LANGUAGE "Problems and their stand-ins"); an \include's is the book's.
 */
static bool missing_file(const litryn_publishing_report *r)
{
    return r->outcome == LITRYN_PUBLISHING_DEPENDENCY && !r->dependency.include &&
           (r->dependency.kind == LITRYN_PUBLISHING_DEPENDENCY_MISSING ||
            r->dependency.kind == LITRYN_PUBLISHING_DEPENDENCY_PIN);
}

/* Appends `d`, its texts held in `text`, to `missing` unless a file of that path and kind is
 * there. */
litryn_result litryn_publish_missing_add(litryn_vector *missing, litryn_held_text *text,
                                         const litryn_publishing_dependency *d)
{
    const litryn_publishing_dependency *held = missing->data;
    for (size_t i = 0; i < missing->length; ++i)
    {
        if (held[i].kind == d->kind &&
            !strcmp(held[i].path ? held[i].path : "", d->path ? d->path : ""))
        {
            return LITRYN_OK;
        }
    }
    litryn_publishing_dependency copy = *d;
    TRY(litryn_publishing_dependency_hold(text, d, &copy));
    return litryn_vector_append(missing, &copy, 1);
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

/* What syntax found missing (a value, an argument between two commas) owns no bytes and reads as
 * not written: syntax names it. A document syntax found nothing in is not walked. */
static litryn_result missing_nodes(const litryn_authored_result *a, litryn_allocator allocator,
                                   left_out_set *set, size_t *visited)
{
    litryn_authored_handle root;
    litryn_authored_node_info n;
    if (!a || litryn_authored_result_root_content(a, &root) != LITRYN_OK ||
        litryn_authored_result_node(a, root, &n) != LITRYN_OK ||
        !(n.flags & (LITRYN_AUTHORED_NODE_HAS_ISSUES | LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES)))
    {
        return LITRYN_OK;
    }
    for (litryn_authored_handle h = litryn_authored_handle_null();
         litryn_authored_result_next_node(a, &h);)
    {
        *visited = litryn_stage_sum(*visited, 1);
        TRY(litryn_authored_result_node(a, h, &n));
        if (n.kind == LITRYN_AUTHORED_MISSING)
        {
            TRY(left_out_init(set, allocator));
            set->hidden[h.index] = 1;
        }
    }
    return LITRYN_OK;
}

/* A document's graph with each problem outside its text standing in (LANGUAGE "Problems and their
 * stand-ins"): a refusal whose problem is an option's, a declaration's or an object's leaves out
 * what it is in, and the graph is built again without it, until it is built or a refusal leaves
 * nothing out. Each build leaves out one more node, so the builds end. A document with no such
 * problem is built once. */
/* An element's id two elements share, written as the subject of `call`: the smallest thing to
 * leave out, so the later element keeps its text and loses only its id. Null when its first
 * argument is no subject within `at`. */
/* The text a page tree's body holds at exactly the bytes `at` (LANGUAGE §3; 3010): what is left
 * out of that body, the page and the rest of it kept; null when no text node is those bytes. */
static litryn_result tree_text(const litryn_authored_result *a, litryn_authored_origin at,
                               litryn_authored_handle *out)
{
    *out = litryn_authored_handle_null();
    litryn_authored_handle h;
    TRY(litryn_authored_result_root_content(a, &h));
    for (;;)
    {
        litryn_authored_node_info n;
        TRY(litryn_authored_result_node(a, h, &n));
        litryn_authored_handle next = litryn_authored_handle_null();
        for (size_t i = 0;
             i < n.child_count + n.entry_count && !litryn_authored_handle_is_valid(next); ++i)
        {
            litryn_authored_handle child;
            if (i < n.child_count)
            {
                TRY(litryn_authored_result_child(a, h, i, &child));
            }
            else
            {
                litryn_authored_entry e;
                TRY(litryn_authored_result_entry(a, h, i - n.child_count, &e));
                child = e.target;
            }
            litryn_authored_origin o;
            if (litryn_authored_handle_is_valid(child) && whole_of(a, child, &o) == LITRYN_OK &&
                litryn_publish_holds(o, at))
            {
                next = child;
            }
        }
        if (!litryn_authored_handle_is_valid(next))
        {
            return LITRYN_OK;
        }
        litryn_authored_node_info m;
        TRY(litryn_authored_result_node(a, next, &m));
        litryn_authored_origin o;
        TRY(whole_of(a, next, &o));
        if ((m.kind == LITRYN_AUTHORED_TEXT || m.kind == LITRYN_AUTHORED_PARAGRAPH) &&
            o.start == at.start && o.length == at.length)
        {
            *out = next;
            return LITRYN_OK;
        }
        h = next;
    }
}

static litryn_result duplicate_id(const litryn_authored_result *a, litryn_authored_handle call,
                                  litryn_authored_origin at, litryn_authored_handle *out)
{
    *out = litryn_authored_handle_null();
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(a, call, &n));
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(a, call, i, &e));
        if (e.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT)
        {
            continue;
        }
        litryn_authored_node_info m;
        litryn_authored_origin o;
        TRY(litryn_authored_result_node(a, e.target, &m));
        TRY(whole_of(a, e.target, &o));
        if (m.kind == LITRYN_AUTHORED_POSITIONAL_ARGUMENT && litryn_publish_holds(at, o))
        {
            *out = e.target;
        }
        return LITRYN_OK;
    }
    return LITRYN_OK;
}

static litryn_result build_standing(litryn_allocator allocator, const litryn_source *source,
                                    litryn_source_id id, const litryn_authored_result *authored,
                                    const litryn_publishing_occurrences *occurrences,
                                    const litryn_library_bank *libraries,
                                    litryn_publishing_lua_values *values,
                                    const litryn_publishing_pictures *pictures,
                                    const litryn_publishing_derivation *derive,
                                    litryn_publishing_report *out)
{
    left_out_set set = {.count = authored ? litryn_authored_result_node_count(authored) : 0};
    litryn_held_text_init(&set.text, allocator);
    litryn_stage_count previous_work = {0};
    size_t previous_text = 0;
    litryn_result r = missing_nodes(authored, allocator, &set, &previous_work.walked);
    if (r == LITRYN_OK)
    {
        r = build(allocator, source, id, authored, occurrences, libraries, false, values, pictures,
                  set.hidden ? &set : NULL, derive, out);
    }
    while (r == LITRYN_OK && out->outcome != LITRYN_PUBLISHING_READY &&
           (out->outcome != LITRYN_PUBLISHING_DEPENDENCY || missing_file(out)) &&
           out->hint != LITRYN_PUBLISHING_HINT_LUA_TRUST)
    {
        /* A refusal naming no problem of its own stands in only where syntax names it, and a call
         * not in its form (3324) always: what holds the bytes is left out, an option, else an
         * object or declaration. */
        const bool unplaced =
            out->hint == LITRYN_PUBLISHING_HINT_NONE || out->hint == LITRYN_PUBLISHING_HINT_FORM;
        const litryn_problem_class kind =
            unplaced ? LITRYN_PROBLEM_CLASS_OPTION : graph_problem_class(out->hint);
        if (kind != LITRYN_PROBLEM_CLASS_OPTION && kind != LITRYN_PROBLEM_CLASS_DECLARATION &&
            kind != LITRYN_PROBLEM_CLASS_OBJECT && kind != LITRYN_PROBLEM_CLASS_FILE)
        {
            break;
        }
        /* A declaration's problem in a page tree's body is its object's, which is left out; a
         * file's is what names the file: an option (a profile's), else an object or a
         * declaration. */
        litryn_authored_handle unit = litryn_authored_handle_null();
        if (kind == LITRYN_PROBLEM_CLASS_FILE)
        {
            r = left_out_unit(authored, LITRYN_PROBLEM_CLASS_OPTION, out->origin, true,
                              litryn_authored_handle_null(), &unit);
        }
        if (r == LITRYN_OK && !litryn_authored_handle_is_valid(unit))
        {
            r = left_out_unit(authored,
                              kind == LITRYN_PROBLEM_CLASS_DECLARATION ||
                                      kind == LITRYN_PROBLEM_CLASS_FILE
                                  ? LITRYN_PROBLEM_CLASS_OBJECT
                                  : kind,
                              out->origin, true, litryn_authored_handle_null(), &unit);
        }
        if (r == LITRYN_OK && out->hint == LITRYN_PUBLISHING_HINT_TREE_CHILD)
        {
            /* Text in a page tree's body: that text alone. */
            litryn_authored_handle text;
            r = tree_text(authored, out->origin, &text);
            unit = r == LITRYN_OK && litryn_authored_handle_is_valid(text) ? text : unit;
        }
        if (r == LITRYN_OK && out->hint == LITRYN_PUBLISHING_HINT_ELEMENT_ID &&
            !litryn_authored_handle_is_valid(unit))
        {
            /* An id two elements share: the later one's id is left out, its problem at the id. */
            litryn_authored_handle call;
            r = left_out_unit(authored, LITRYN_PROBLEM_CLASS_OBJECT, out->origin, true,
                              litryn_authored_handle_null(), &call);
            if (r == LITRYN_OK && litryn_authored_handle_is_valid(call))
            {
                r = duplicate_id(authored, call, out->origin, &unit);
            }
            if (r == LITRYN_OK && litryn_authored_handle_is_valid(unit))
            {
                r = whole_of(authored, unit, &out->origin);
            }
        }
        bool named = out->hint != LITRYN_PUBLISHING_HINT_NONE;
        if (r == LITRYN_OK && unplaced && !litryn_authored_handle_is_valid(unit))
        {
            /* In no option: the object, or else the declaration, holding it. */
            r = left_out_unit(authored, LITRYN_PROBLEM_CLASS_OBJECT, out->origin, true,
                              litryn_authored_handle_null(), &unit);
        }
        if (r == LITRYN_OK && kind == LITRYN_PROBLEM_CLASS_OPTION && set.hidden &&
            litryn_authored_handle_is_valid(unit) && set.hidden[unit.index])
        {
            /* An item its list's reader does not leave out: the option holding the list. */
            r = left_out_unit(authored, kind, out->origin, true, unit, &unit);
        }
        if (r == LITRYN_OK && !named && litryn_authored_handle_is_valid(unit))
        {
            r = syntax_within(authored, unit, allocator, &named);
        }
        if (r != LITRYN_OK || !named || !litryn_authored_handle_is_valid(unit) ||
            (set.hidden && set.hidden[unit.index]))
        {
            break; /* Nothing to leave out, or what holds it is out already: it refuses. */
        }
        litryn_publishing_problem problem = {
            .outcome = out->outcome, .hint = out->hint, .origin = out->origin};
        r = whole_of(authored, unit, &problem.left_out);
        /* What is refused for an option or item of its own left out (a rectangle without the
         * height written as `2`, a story whose only frame names none) is that option's problem:
         * the whole is left out with it, one problem. */
        size_t within = set.problems.length;
        for (size_t k = 0;
             r == LITRYN_OK && within == set.problems.length && k < set.problems.length; ++k)
        {
            const litryn_publishing_problem *earlier =
                (const litryn_publishing_problem *)set.problems.data + k;
            /* A call not in its form left out as an option of what holds it is that option. */
            within = (graph_problem_class(earlier->hint) == LITRYN_PROBLEM_CLASS_OPTION ||
                      earlier->hint == LITRYN_PUBLISHING_HINT_FORM) &&
                             litryn_publish_holds(problem.left_out, earlier->left_out)
                         ? k
                         : within;
        }
        if (r == LITRYN_OK)
        {
            r = left_out_init(&set, allocator);
        }
        if (r == LITRYN_OK)
        {
            r = hide(authored, unit, &set, allocator);
        }
        if (r == LITRYN_OK && missing_file(out))
        {
            r = litryn_publish_missing_add(&set.missing, &set.text, &out->dependency);
        }
        if (r == LITRYN_OK && within < set.problems.length)
        {
            ((litryn_authored_handle *)set.nodes.data)[within] = unit;
            ((litryn_publishing_problem *)set.problems.data)[within].left_out = problem.left_out;
        }
        else if (r == LITRYN_OK)
        {
            r = litryn_vector_append(&set.nodes, &unit, 1);
            if (r == LITRYN_OK)
            {
                r = litryn_vector_append(&set.problems, &problem, 1);
            }
        }
        if (r == LITRYN_OK)
        {
            litryn_stage_count_add(&previous_work, &out->work);
            previous_text = litryn_stage_sum(previous_text, out->text_items_made);
            litryn_publishing_report_destroy(out); /* Refused: what it holds is its texts. */
            r = build(allocator, source, id, authored, occurrences, libraries, false, values,
                      pictures, &set, derive, out);
        }
    }
    if (r == LITRYN_OK && out->outcome != LITRYN_PUBLISHING_READY &&
        out->outcome != LITRYN_PUBLISHING_DEPENDENCY && set.problems.length)
    {
        /* The rest cannot be built without what was left out: the document refuses at its first
         * problem, as it would with none standing in; at its first missing file when one is, which
         * its host may still supply. */
        const litryn_publishing_problem *first = set.problems.data;
        litryn_stage_count_add(&previous_work, &out->work);
        previous_text = litryn_stage_sum(previous_text, out->text_items_made);
        litryn_publishing_report_destroy(out);
        *out = (litryn_publishing_report){
            .outcome = first->outcome, .origin = first->origin, .hint = first->hint};
        litryn_held_text_init(&out->text, allocator);
        for (size_t k = 0; k < set.problems.length && set.missing.length; ++k)
        {
            if (first[k].outcome == LITRYN_PUBLISHING_DEPENDENCY)
            {
                out->outcome = first[k].outcome;
                out->origin = first[k].origin;
                out->hint = first[k].hint;
                r = litryn_publishing_dependency_hold(
                    &out->text, (const litryn_publishing_dependency *)set.missing.data,
                    &out->dependency);
                break;
            }
        }
        if (r != LITRYN_OK)
        {
            litryn_publishing_report_destroy(out);
        }
    }
    if (set.hidden)
    {
        litryn_deallocate(allocator, set.hidden, set.count ? set.count : 1, 1);
    }
    litryn_vector_destroy(&set.nodes);
    litryn_vector_destroy(&set.problems);
    litryn_vector_destroy(&set.missing);
    litryn_held_text_destroy(&set.text);
    if (r == LITRYN_OK)
    {
        litryn_stage_count_add(&out->work, &previous_work);
        out->text_items_made = litryn_stage_sum(out->text_items_made, previous_text);
    }
    return r;
}

litryn_result litryn_publishing_call_in_text(const litryn_authored_result *authored,
                                             litryn_authored_origin at, litryn_authored_handle *out)
{
    return left_out_unit(authored, LITRYN_PROBLEM_CLASS_OBJECT, at, false,
                         litryn_authored_handle_null(), out);
}

litryn_result litryn_publishing_call_around(const litryn_authored_result *authored,
                                            litryn_authored_handle call,
                                            litryn_authored_handle *out)
{
    *out = litryn_authored_handle_null();
    litryn_authored_origin at;
    TRY(whole_of(authored, call, &at));
    return left_out_unit(authored, LITRYN_PROBLEM_CLASS_OBJECT, at, false, call, out);
}

litryn_result litryn_publishing_option_at(const litryn_authored_result *authored,
                                          litryn_authored_origin at, litryn_authored_handle *out)
{
    TRY(litryn_publishing_call_in_text(authored, at, out));
    if (litryn_authored_handle_is_valid(*out))
    {
        *out = litryn_authored_handle_null();
        return LITRYN_OK;
    }
    return left_out_unit(authored, LITRYN_PROBLEM_CLASS_OPTION, at, true,
                         litryn_authored_handle_null(), out);
}

litryn_result litryn_publishing_leaving_out(litryn_allocator allocator,
                                            const litryn_publishing *base,
                                            const litryn_authored_handle *nodes, size_t count,
                                            litryn_publishing **out)
{
    if (!base || base->borrowed || !base->authored || (count && !nodes) || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = NULL;
    left_out_set set = {.count = litryn_authored_result_node_count(base->authored)};
    TRY(litryn_allocate(allocator, set.count ? set.count : 1, 1, (void **)&set.hidden));
    memset(set.hidden, 0, set.count ? set.count : 1);
    if (base->left_out)
    {
        memcpy(set.hidden, base->left_out,
               base->left_out_count < set.count ? base->left_out_count : set.count);
    }
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        r = hide(base->authored, nodes[i], &set, allocator);
    }
    litryn_publishing *view = NULL;
    if (r == LITRYN_OK)
    {
        r = litryn_allocate(allocator, sizeof(*view), _Alignof(litryn_publishing), (void **)&view);
    }
    if (r != LITRYN_OK)
    {
        litryn_deallocate(allocator, set.hidden, set.count ? set.count : 1, 1);
        return r;
    }
    *view = *base;
    view->allocator = allocator;
    view->left_out = set.hidden;
    view->left_out_count = set.count ? set.count : 1;
    view->borrowed = base;
    *out = view;
    return LITRYN_OK;
}

bool litryn_publishing_omits(const litryn_publishing *p, litryn_authored_handle h)
{
    return p && p->left_out && h.index < p->left_out_count && p->left_out[h.index];
}

litryn_result litryn_publishing_build_module(litryn_allocator allocator,
                                             const litryn_source *source, litryn_source_id id,
                                             const litryn_authored_result *authored,
                                             litryn_publishing_report *out)
{
    return build(allocator, source, id, authored, NULL, NULL, true, NULL, NULL, NULL, NULL, out);
}

litryn_result litryn_publishing_build_libraries(litryn_allocator allocator,
                                                const litryn_source *source, litryn_source_id id,
                                                const litryn_authored_result *authored,
                                                const litryn_publishing_occurrences *occurrences,
                                                const litryn_library_bank *libraries,
                                                litryn_publishing_report *out)
{
    return build_standing(allocator, source, id, authored, occurrences, libraries, NULL, NULL, NULL,
                          out);
}

litryn_result litryn_publishing_build_values(
    litryn_allocator allocator, const litryn_source *source, litryn_source_id id,
    const litryn_authored_result *authored, const litryn_publishing_occurrences *occurrences,
    const litryn_library_bank *libraries, litryn_publishing_lua_values *values,
    const litryn_publishing_pictures *pictures, const litryn_publishing_derivation *from,
    litryn_publishing_report *out)
{
    return build_standing(allocator, source, id, authored, occurrences, libraries, values, pictures,
                          from, out);
}

const litryn_publishing_text_chunks *litryn_publishing_text_chunks_of(const litryn_publishing *p,
                                                                      size_t *count)
{
    *count = p ? p->text_chunks.length : 0;
    return p ? p->text_chunks.data : NULL;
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

litryn_result litryn_publishing_get(const litryn_publishing *p, litryn_publishing_view *out)
{
    if (!p || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out =
        (litryn_publishing_view){.owners = p->owners.data,
                                 .owner_count = p->owners.length,
                                 .nodes = p->nodes.data,
                                 .node_count = p->nodes.length,
                                 .effects = p->effects.data,
                                 .effect_count = p->effects.length,
                                 .wraps = p->wraps.data,
                                 .wrap_count = p->wraps.length,
                                 .gradients = p->gradients.data,
                                 .gradient_count = p->gradients.length,
                                 .line_parts = p->line_parts.data,
                                 .line_part_count = p->line_parts.length,
                                 .corner_parts = p->corner_parts.data,
                                 .corner_part_count = p->corner_parts.length,
                                 .stops = &p->stop_lists,
                                 .layers = p->layers.data,
                                 .layer_count = p->layers.length,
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
                                 .pages = p->pages.data,
                                 .stories = p->stories.data,
                                 .frames = p->frames.data,
                                 .styles = p->styles.data,
                                 .document_style = p->document_style,
                                 .document_style_origin = p->document_style_origin,
                                 .page_count = p->pages.length,
                                 .story_count = p->stories.length,
                                 .frame_count = p->frames.length,
                                 .style_count = p->styles.length,
                                 .furniture = p->furniture.data,
                                 .instances = p->instances.data,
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
                                 .source_story_count = p->source_story_count,
                                 .source_frame_count = p->source_frame_count,
                                 .grown_count = p->grown_count,
                                 .furniture_count = p->furniture.length,
                                 .instance_count = p->instances.length,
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
                                 .values = p->values.data,
                                 .value_count = p->values.length - p->field_count,
                                 .fields = (const litryn_publishing_value *)p->values.data +
                                           (p->values.length - p->field_count),
                                 .field_count = p->field_count,
                                 .inputs = p->inputs.data,
                                 .input_count = p->inputs.length,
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

litryn_result litryn_publishing_bind(const litryn_publishing *p, const litryn_source *source,
                                     litryn_source_id id, const litryn_authored_result *authored,
                                     size_t story, litryn_authored_handle *out)
{
    if (!p || !out || source != p->source || authored != p->authored || id.value != p->id.value ||
        litryn_source_revision(source) != p->revision || story >= p->stories.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_authored_result_validate_source(authored, 0, id, source));
    *out = ((const litryn_publishing_story *)p->stories.data)[story].body;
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
    const litryn_publishing_story *s =
        story < p->stories.length ? (const litryn_publishing_story *)p->stories.data + story : NULL;
    if (!s || !s->instance || s->instance > p->instances.length)
    {
        return LITRYN_OK;
    }
    const litryn_publishing_instance *repeated =
        (const litryn_publishing_instance *)p->instances.data + (s->instance - 1);
    if (repeated->placement >= p->placements.length)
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

bool litryn_publishing_element_paragraph(const litryn_publishing *p, litryn_authored_handle node,
                                         litryn_publishing_paragraph *out)
{
    const element_paragraph *items = p ? p->element_paragraphs.data : NULL;
    for (size_t i = 0; p && i < p->element_paragraphs.length; ++i)
    {
        if (litryn_authored_handle_equal(items[i].node, node))
        {
            *out = items[i].paragraph;
            return true;
        }
    }
    return false;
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
