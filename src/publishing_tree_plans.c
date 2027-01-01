/* Source plans for the page tree: moves, groups, renames, copies, shades, wraps, settings and
 * images in frames. */
#include "color_value.h"
#include "command_names.h"
#include "integer_ratio.h"
#include "litryn/vector.h"
#include "object_options.h"
#include "publishing_internal.h"
#include "source_form.h"
#include "source_length.h"
#include "value_matrix.h"
#include <limits.h>
#include <stdio.h>
#include <string.h>

void litryn_publishing_arrange_plan_destroy(litryn_publishing_arrange_plan *plan)
{
    if (plan)
    {
        litryn_vector_destroy(&plan->edits);
        litryn_vector_destroy(&plan->bytes);
        litryn_vector_destroy(&plan->file_edits);
        litryn_vector_destroy(&plan->file_entries);
        *plan = (litryn_publishing_arrange_plan){0};
    }
}

/* Edits being staged in one reservation, so each may borrow stable plan storage. It holds any
 * plan: inserted bytes are moved source bytes plus a bounded spelling per node. */
typedef struct tree_stage
{
    const litryn_publishing *p;
    litryn_allocator allocator; /* Scratch sized to the tree; only the outer stage sets it. */
    litryn_u64 revision;
    litryn_vector edits, bytes;
    size_t reserved;
    litryn_publishing_tree_refusal *refusal;
    const litryn_publishing_node *nodes;
    const litryn_publishing_owner *owners;
    bool compact; /* The transaction's generated-source format. */
    litryn_form_given given;
    /* What the first coordinate of each unit moved by, across and down, and the units that have:
     * what moves together keeps its distances (tree_shift). */
    litryn_quantity_length shift[2][LITRYN_PUBLISHING_UNIT_COUNT];
    unsigned shifted[2];
    /* A book's other files (litryn_publishing_tree_request.files), and their edits by entry. */
    const litryn_source *const *files;
    size_t file_count;
    litryn_vector file_edits, file_entries;
    litryn_vector mentions; /* Of the object a rename names (litryn_semantic_mention). */
    /* What a group written or taken away moves in or out with it: `until` 0 for nothing. */
    litryn_form_lines lines;
} tree_stage;

static litryn_result tree_refuse(tree_stage *t, litryn_publishing_tree_refusal refusal)
{
    *t->refusal = refusal;
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

static litryn_result tree_edit(tree_stage *t, size_t start, size_t length, const char *text,
                               size_t count)
{
    const size_t offset = t->bytes.length;
    if (count > t->reserved - offset)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (count)
    {
        TRY(litryn_vector_append(&t->bytes, text, count));
    }
    const litryn_source_edit edit = {.start = start,
                                     .delete_length = length,
                                     .insert = count ? (const char *)t->bytes.data + offset : NULL,
                                     .insert_length = count};
    return litryn_vector_append(&t->edits, &edit, 1);
}

/* Source order for a stage's edits; at one place an insertion goes before what is removed there,
 * so a binding written where another went is one replacement, not an overlap. */
static bool tree_edit_after(litryn_source_edit a, litryn_source_edit b)
{
    return a.start > b.start || (a.start == b.start && a.delete_length && !b.delete_length);
}

/* The Source holding an origin's bytes and its revision: the session's own, or another file of
 * the book; NULL when the request carries no such file. */
static const litryn_source *tree_file(const tree_stage *t, litryn_u32 entry, litryn_u64 *revision)
{
    if (!entry)
    {
        *revision = t->revision;
        return t->p->source;
    }
    if (entry > t->file_count || !t->files[entry - 1])
    {
        return NULL;
    }
    *revision = litryn_source_revision(t->files[entry - 1]);
    return t->files[entry - 1];
}

/* Replaces an origin's bytes in whichever file of a book holds them: another file's edit joins
 * the book transaction (LANGUAGE §7), so only a rename of the session's own record
 * makes one. */
static litryn_result tree_edit_origin(tree_stage *t, litryn_authored_origin at, const char *text,
                                      size_t count)
{
    if (!at.source_entry)
    {
        return tree_edit(t, at.start, at.length, text, count);
    }
    litryn_u64 revision = 0;
    const litryn_source *file = tree_file(t, at.source_entry, &revision);
    if (!file)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_INCLUDED);
    }
    const size_t length = litryn_source_length(file);
    const size_t offset = t->bytes.length;
    if (at.start > length || at.length > length - at.start)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (count > t->reserved - offset)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (count)
    {
        TRY(litryn_vector_append(&t->bytes, text, count));
    }
    const litryn_source_edit edit = {.start = at.start,
                                     .delete_length = at.length,
                                     .insert = count ? (const char *)t->bytes.data + offset : NULL,
                                     .insert_length = count};
    TRY(litryn_vector_reserve(&t->file_entries, t->file_entries.length + 1));
    TRY(litryn_vector_append(&t->file_edits, &edit, 1));
    return litryn_vector_append(&t->file_entries, &at.source_entry, 1);
}

/* The other files' edits by file, then offset; within a file none overlaps another. */
static litryn_result tree_finish_files(tree_stage *t)
{
    litryn_source_edit *edits = t->file_edits.data;
    litryn_u32 *entries = t->file_entries.data;
    for (size_t i = 1; i < t->file_edits.length; ++i)
    {
        const litryn_source_edit edit = edits[i];
        const litryn_u32 entry = entries[i];
        size_t j = i;
        while (j && (entries[j - 1] > entry ||
                     (entries[j - 1] == entry && tree_edit_after(edits[j - 1], edit))))
        {
            edits[j] = edits[j - 1];
            entries[j] = entries[j - 1];
            --j;
        }
        edits[j] = edit;
        entries[j] = entry;
    }
    for (size_t i = 1; i < t->file_edits.length; ++i)
    {
        if (entries[i - 1] == entries[i] &&
            edits[i - 1].start + edits[i - 1].delete_length > edits[i].start)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    return LITRYN_OK;
}

static litryn_result tree_finish(tree_stage *t, litryn_publishing_arrange_plan *out)
{
    litryn_source_edit *edits = t->edits.data;
    for (size_t i = 1; i < t->edits.length; ++i)
    {
        const litryn_source_edit edit = edits[i];
        size_t j = i;
        while (j && tree_edit_after(edits[j - 1], edit))
        {
            edits[j] = edits[j - 1];
            --j;
        }
        edits[j] = edit;
    }
    if (t->lines.until)
    {
        TRY(litryn_form_move_lines(t->p->source, t->p->revision, t->p->authored, t->allocator,
                                   &t->lines, 1, &t->edits));
        edits = t->edits.data;
    }
    for (size_t i = 1; i < t->edits.length; ++i)
    {
        if (edits[i - 1].start + edits[i - 1].delete_length > edits[i].start)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    /* An insertion and what follows it at the same place are one edit: a Source edit starts past
     * the one before it. The bytes are joined in the reserved storage, so no address moves. */
    size_t kept = 0;
    for (size_t i = 0; i < t->edits.length; ++i)
    {
        if (kept && edits[kept - 1].start == edits[i].start && !edits[kept - 1].delete_length)
        {
            const size_t first = edits[kept - 1].insert_length;
            const size_t count = first + edits[i].insert_length;
            const size_t offset = t->bytes.length;
            if (count > t->reserved - offset)
            {
                return LITRYN_ERROR_LIMIT;
            }
            TRY(litryn_vector_append(&t->bytes, edits[kept - 1].insert, first));
            TRY(litryn_vector_append(&t->bytes, edits[i].insert, edits[i].insert_length));
            edits[kept - 1] = (litryn_source_edit){.start = edits[i].start,
                                                   .delete_length = edits[i].delete_length,
                                                   .insert = (const char *)t->bytes.data + offset,
                                                   .insert_length = count};
        }
        else
        {
            edits[kept++] = edits[i];
        }
    }
    t->edits.length = kept;
    /* Abutting removals are one edit, so their inverse is one insertion rather than two at the
     * same offset. */
    kept = 0;
    for (size_t i = 0; i < t->edits.length; ++i)
    {
        if (kept && !edits[i].insert_length && !edits[kept - 1].insert_length &&
            edits[kept - 1].start + edits[kept - 1].delete_length == edits[i].start)
        {
            edits[kept - 1].delete_length += edits[i].delete_length;
        }
        else
        {
            edits[kept++] = edits[i];
        }
    }
    t->edits.length = kept;
    TRY(litryn_publish_mutation_size(t->p->source, edits, t->edits.length));
    TRY(tree_finish_files(t));
    *out = (litryn_publishing_arrange_plan){.edits = t->edits,
                                            .bytes = t->bytes,
                                            .file_edits = t->file_edits,
                                            .file_entries = t->file_entries};
    return LITRYN_OK;
}

/* A node's id must exist; a derived row (generated page, frame or copy, spelled @...) never
 * names a tree node, so it refuses with that reason instead of "unknown". */
static litryn_result tree_node_named(tree_stage *t, const char *id, size_t *out)
{
    *out = litryn_publish_node_named(t->p, id);
    if (*out == SIZE_MAX)
    {
        return tree_refuse(t, id[0] == '@' ? LITRYN_PUBLISHING_TREE_DERIVED
                                           : LITRYN_PUBLISHING_TREE_UNKNOWN);
    }
    /* A decoration is its owner's `decorations:` entry, not a declaration of its own, and a
     * spread's children over one of its pages are the spread's. */
    if (t->nodes[*out].kind == LITRYN_PUBLISHING_NODE_INSTANCE)
    {
        const litryn_publishing_placement *row =
            (const litryn_publishing_placement *)t->p->placements.data + t->nodes[*out].object;
        if (!row->use || !litryn_authored_handle_is_valid(row->call))
        {
            return tree_refuse(t, LITRYN_PUBLISHING_TREE_DERIVED);
        }
    }
    return LITRYN_OK;
}

static litryn_result tree_no_comment(tree_stage *t, litryn_authored_origin origin)
{
    comment_scan scan = {0};
    litryn_u64 revision = 0;
    const litryn_source *file = tree_file(t, origin.source_entry, &revision);
    if (!file)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_INCLUDED);
    }
    TRY(litryn_source_visit(file, revision, origin.start, origin.length,
                            litryn_publish_scan_comment, &scan));
    return scan.found ? tree_refuse(t, LITRYN_PUBLISHING_TREE_COMMENT) : LITRYN_OK;
}

static unsigned tree_subtree_depth(const tree_stage *t, size_t at)
{
    unsigned depth = t->nodes[at].depth;
    for (size_t i = at; i < t->nodes[at].end; ++i)
    {
        if (t->nodes[i].depth > depth)
        {
            depth = t->nodes[i].depth;
        }
    }
    return depth - t->nodes[at].depth;
}

/* An exact Ratio or Scalar spelled for source: a terminating decimal, or an exact quotient. */
int litryn_publish_exact_number(char *out, size_t size, litryn_quantity_rational value,
                                const char *unit, litryn_u64 factor)
{
    const char *sign = value.negative ? "-" : "";
    litryn_u64 whole = 0;
    litryn_u64 rest = 0;
    if (litryn_integer_product_ratio(value.numerator, factor, value.denominator, &whole, &rest) !=
        LITRYN_OK)
    {
        return -1;
    }
    if (!rest)
    {
        return snprintf(out, size, "%s%llu%s", sign, (unsigned long long)whole, unit);
    }
    char digits[32];
    size_t count = 0;
    for (litryn_u64 r = rest; r && count < 18; ++count)
    {
        litryn_u64 q = 0;
        litryn_u64 next = 0;
        if (litryn_integer_product_ratio(r, 10, value.denominator, &q, &next) != LITRYN_OK)
        {
            return -1;
        }
        digits[count] = (char)('0' + q);
        r = next;
        if (!r)
        {
            ++count;
            digits[count] = 0;
            return snprintf(out, size, "%s%llu.%s%s", sign, (unsigned long long)whole, digits,
                            unit);
        }
    }
    /* No terminating decimal in reach: the exact quotient, 100% / 3 for one third. */
    if (factor && value.numerator > UINT64_MAX / factor)
    {
        return -1;
    }
    return snprintf(out, size, "%s%llu%s / %llu", sign,
                    (unsigned long long)(value.numerator * factor), unit,
                    (unsigned long long)value.denominator);
}

/* A length written where `was` stands, or added where that is empty, in the options `list`: in
 * the unit that call uses (litryn_form_unit). */
static litryn_result tree_spell_length(tree_stage *t, litryn_quantity_length value,
                                       litryn_authored_origin was, litryn_authored_origin list,
                                       char *out, size_t size)
{
    const unsigned unit = litryn_form_unit(t->p->source, t->revision, was, list);
    return litryn_form_length(out, size, value,
                              t->given == LITRYN_FORM_EXACT ? LITRYN_PUBLISHING_UNIT_DERIVED : unit,
                              unit);
}

/* A node's option and its separator; its list's only option goes with the parentheses, which
 * nothing needs to end the name: `\\group(opacity: 50%){…}` becomes `\\group{…}`. Only blanks may
 * stand between them, so no comment goes with it. */
static litryn_result tree_binding_removal(const tree_stage *t, litryn_authored_origin binding,
                                          litryn_authored_origin *out)
{
    const litryn_result r = litryn_publish_binding_removal(t->p->source, t->revision, binding, out);
    if (r != LITRYN_ERROR_INVALID_ARGUMENT)
    {
        return r;
    }
    size_t open = binding.start;
    char byte = 0;
    while (open)
    {
        TRY(litryn_publish_source_byte(t->p->source, t->revision, open - 1, &byte));
        if (!litryn_publish_source_space(byte))
        {
            break;
        }
        --open;
    }
    size_t close = binding.start + binding.length;
    const size_t limit = litryn_source_length(t->p->source);
    char after = 0;
    while (close < limit)
    {
        TRY(litryn_publish_source_byte(t->p->source, t->revision, close, &after));
        if (!litryn_publish_source_space(after))
        {
            break;
        }
        ++close;
    }
    if (!open || byte != '(' || close == limit || after != ')')
    {
        return r;
    }
    *out = (litryn_authored_origin){.start = open - 1, .length = close + 1 - (open - 1)};
    return LITRYN_OK;
}

/* One field of a node's argument list: replace the binding, delete it (text NULL), or insert it
 * first in the list. `whole` is the list's own origin, from its opening parenthesis. */
static litryn_result tree_set_binding(tree_stage *t, litryn_authored_origin whole,
                                      litryn_authored_origin binding, const char *field,
                                      const char *text)
{
    if (binding.length && litryn_publishing_reads_value(t->p, binding))
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_RELATIONSHIP);
    }
    char spelled[720];
    if (text)
    {
        char value[640];
        size_t value_length = strlen(text);
        if (value_length >= sizeof(value))
        {
            return LITRYN_ERROR_LIMIT;
        }
        memcpy(value, text, value_length + 1);
        const bool compact = litryn_form_compact(t->p->source, t->revision, whole, t->compact);
        if (compact)
        {
            value[litryn_form_tight(value, value_length)] = 0;
        }
        /* Into an empty option list, `()`, with no separator after it; with no list at all, in
         * a list of its own. A list this plan already removed with its last option counts as
         * none: the new one stands where it stood. */
        bool removed = false;
        const litryn_source_edit *planned = t->edits.data;
        for (size_t i = 0; whole.length && !binding.length && i < t->edits.length; ++i)
        {
            removed = removed || (planned[i].delete_length && planned[i].start == whole.start);
        }
        const litryn_authored_origin list = {.start = whole.start,
                                             .length = removed ? 0 : whole.length};
        litryn_form_place place = {.before = "", .after = ""};
        TRY(binding.length
                ? LITRYN_OK
                : litryn_publish_next_option(t->p->source, t->revision, list, compact, &place));
        const int n = snprintf(spelled, sizeof(spelled), "%s%s%s%s%s", place.before, field,
                               litryn_form_colon(compact), value, place.after);
        if (n < 0 || (size_t)n >= sizeof(spelled))
        {
            return LITRYN_ERROR_LIMIT;
        }
        if (binding.length)
        {
            TRY(tree_no_comment(t, binding));
            return tree_edit(t, binding.start, binding.length, spelled, (size_t)n);
        }
        return tree_edit(t, place.start, 0, spelled, (size_t)n);
    }
    if (!binding.length)
    {
        return LITRYN_OK;
    }
    TRY(tree_no_comment(t, binding));
    litryn_authored_origin gone;
    TRY(tree_binding_removal(t, binding, &gone));
    return tree_edit(t, gone.start, gone.length, NULL, 0);
}

static litryn_quantity_length negated(litryn_quantity_length value)
{
    value.absolute.negative = value.absolute.numerator && !value.absolute.negative;
    value.em.negative = value.em.numerator && !value.em.negative;
    return value;
}

static litryn_result add_lengths(tree_stage *t, litryn_quantity_length a, litryn_quantity_length b,
                                 litryn_quantity_length *sum)
{
    const litryn_quantity x = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = a};
    const litryn_quantity y = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = b};
    litryn_quantity result;
    litryn_quantity_outcome outcome;
    TRY(litryn_quantity_binary(x, y, LITRYN_AUTHORED_OPERATOR_ADD, &outcome, &result));
    if (outcome != LITRYN_QUANTITY_EVALUATED)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_GEOMETRY);
    }
    *sum = result.as.length;
    return LITRYN_OK;
}

/* One coordinate moved by `delta` across (axis 0) or down, as it is written (litryn_form_settle):
 * `was` its value's place in `list`. The first of each unit settles, and the others written in
 * that unit move as far, so what moves together keeps its distances. */
static litryn_result tree_shift(tree_stage *t, unsigned axis, litryn_authored_origin was,
                                litryn_authored_origin list, litryn_quantity_length value,
                                litryn_quantity_length delta, litryn_quantity_length *sum)
{
    TRY(add_lengths(t, value, delta, sum));
    if (t->given == LITRYN_FORM_EXACT || !delta.absolute.numerator)
    {
        return LITRYN_OK;
    }
    const unsigned unit = litryn_form_unit(t->p->source, t->revision, was, list);
    if (t->shifted[axis] & (1u << unit))
    {
        TRY(add_lengths(t, value, t->shift[axis][unit], sum));
        return litryn_form_fits(*sum, unit)
                   ? LITRYN_OK
                   : litryn_form_settle(LITRYN_FORM_DRAGGED, unit, NULL, false, sum);
    }
    TRY(litryn_form_settle(t->given, unit, &value, false, sum));
    TRY(add_lengths(t, *sum, negated(value), &t->shift[axis][unit]));
    t->shifted[axis] |= 1u << unit;
    return LITRYN_OK;
}

static bool tree_moves(litryn_quantity_length delta)
{
    return delta.absolute.numerator || delta.em.numerator;
}

/* Add a delta to one written coordinate. A frame's stays nonnegative; a graphic's or image's may go
 * negative. */
static litryn_result tree_coordinate(tree_stage *t, litryn_authored_origin whole,
                                     litryn_authored_origin origin, unsigned axis,
                                     litryn_quantity_length value, litryn_quantity_length delta,
                                     bool may_be_negative, litryn_quantity_length *sum)
{
    TRY(tree_shift(t, axis, origin, whole, value, delta, sum));
    if (sum->absolute.negative && !may_be_negative)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_GEOMETRY);
    }
    if (!tree_moves(delta))
    {
        return LITRYN_OK; /* One that does not move keeps its spelling. */
    }
    char text[128];
    TRY(tree_spell_length(t, *sum, origin, whole, text, sizeof(text)));
    if (litryn_publishing_reads_value(t->p, origin))
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_RELATIONSHIP);
    }
    TRY(tree_no_comment(t, origin));
    return tree_edit(t, origin.start, origin.length, text, strlen(text));
}

/* A `y` of `text` written after the `x` standing at `x` in `list`: a place reads across, then
 * down. */
static litryn_result tree_y_after(tree_stage *t, litryn_authored_origin list,
                                  litryn_authored_origin x, const char *text)
{
    const bool compact = litryn_form_compact(t->p->source, t->revision, list, t->compact);
    char spelled[160];
    const int n = snprintf(spelled, sizeof(spelled), "%sy%s%s", litryn_form_comma(compact),
                           litryn_form_colon(compact), text);
    if (n < 0 || (size_t)n >= sizeof(spelled))
    {
        return LITRYN_ERROR_LIMIT;
    }
    return tree_edit(t, x.start + x.length, 0, spelled, (size_t)n);
}

/* A leaf's x and y moved by `delta` (LANGUAGE §12: either may go unstated, as
 * 0). A stated one is rewritten where it stands and one that does not move stays as it is; an
 * unstated `y` goes after a stated `x`, and any other unstated ones that move are written together
 * in one insertion where the options of `list`, its option list, start, after a subject, so a
 * subject stays first and a plan's edits keep distinct starts. */
static litryn_result tree_move_xy(tree_stage *t, litryn_authored_origin list,
                                  const litryn_authored_origin origins[2],
                                  const litryn_quantity_length at[2],
                                  const litryn_quantity_length delta[2], bool may_be_negative,
                                  litryn_quantity_length sum[2])
{
    const bool compact = litryn_form_compact(t->p->source, t->revision, list, t->compact);
    char added[300];
    size_t used = 0;
    for (unsigned axis = 0; axis < 2; ++axis)
    {
        if (origins[axis].length)
        {
            TRY(tree_coordinate(t, list, origins[axis], axis, at[axis], delta[axis],
                                may_be_negative, &sum[axis]));
            continue;
        }
        TRY(tree_shift(t, axis, origins[axis], list, at[axis], delta[axis], &sum[axis]));
        if (sum[axis].absolute.negative && !may_be_negative)
        {
            return tree_refuse(t, LITRYN_PUBLISHING_TREE_GEOMETRY);
        }
        if (!tree_moves(delta[axis]))
        {
            continue; /* An axis it does not state and that does not move stays unstated. */
        }
        char text[128];
        TRY(tree_spell_length(t, sum[axis], origins[axis], list, text, sizeof(text)));
        if (axis && origins[0].length)
        {
            TRY(tree_y_after(t, list, origins[0], text));
            continue;
        }
        const int n = snprintf(added + used, sizeof(added) - used, "%s%s%s%s",
                               used ? litryn_form_comma(compact) : "", axis ? "y" : "x",
                               litryn_form_colon(compact), text);
        if (n < 0 || (size_t)n >= sizeof(added) - used)
        {
            return LITRYN_ERROR_LIMIT;
        }
        used += (size_t)n;
    }
    if (!used)
    {
        return LITRYN_OK;
    }
    if (!list.length)
    {
        /* No option list (the point after its name): one of their own. */
        char own[320];
        const int n = snprintf(own, sizeof(own), "(%s)", added);
        if (n < 0 || (size_t)n >= sizeof(own))
        {
            return LITRYN_ERROR_LIMIT;
        }
        return tree_edit(t, list.start, 0, own, (size_t)n);
    }
    /* Where its options start, after a subject (as a new field goes, litryn_publish_field_edit):
     * parsed, so a comment is never written into. Before `)` when the subject is all the list
     * holds. */
    litryn_form_place place;
    TRY(litryn_publish_next_option(t->p->source, t->revision, list, compact, &place));
    char spelled[320 + LITRYN_FORM_AFTER_SIZE];
    const int n = snprintf(spelled, sizeof(spelled), "%s%s%s", place.before, added, place.after);
    if (n < 0 || (size_t)n >= sizeof(spelled))
    {
        return LITRYN_ERROR_LIMIT;
    }
    return tree_edit(t, place.start, 0, spelled, (size_t)n);
}

/* Several bindings removed in one transaction: a run of them separated only by one comma and
 * blanks goes as one span, so neighbours never claim the same separator twice. */
static litryn_result tree_set_arrange(tree_stage *t, const litryn_publishing_node *node,
                                      const litryn_publishing_tree_request *q);

static litryn_result tree_remove_bindings(tree_stage *t, const litryn_authored_origin *bindings,
                                          size_t count)
{
    litryn_authored_origin present[8];
    size_t n = 0;
    for (size_t i = 0; i < count && n < 8; ++i)
    {
        if (!bindings[i].length)
        {
            continue;
        }
        if (litryn_publishing_reads_value(t->p, bindings[i]))
        {
            return tree_refuse(t, LITRYN_PUBLISHING_TREE_RELATIONSHIP);
        }
        TRY(tree_no_comment(t, bindings[i]));
        size_t at = n++;
        while (at && present[at - 1].start > bindings[i].start)
        {
            present[at] = present[at - 1];
            --at;
        }
        present[at] = bindings[i];
    }
    for (size_t i = 0; i < n;)
    {
        litryn_authored_origin span = present[i];
        size_t next = i + 1;
        while (next < n)
        {
            size_t commas = 0;
            bool separate = true;
            for (size_t at = span.start + span.length; at < present[next].start; ++at)
            {
                char byte = 0;
                TRY(litryn_publish_source_byte(t->p->source, t->revision, at, &byte));
                commas += byte == ',';
                separate = separate && (byte == ',' || litryn_publish_source_space(byte));
            }
            if (!separate || commas != 1)
            {
                break;
            }
            span.length = present[next].start + present[next].length - span.start;
            ++next;
        }
        litryn_authored_origin gone;
        TRY(tree_binding_removal(t, span, &gone));
        TRY(tree_edit(t, gone.start, gone.length, NULL, 0));
        i = next;
    }
    return LITRYN_OK;
}

/* A group's `x` and `y` (LANGUAGE §5): each replaced where written; written together, `x: …,
 * y: …`, where neither is, so two insertions never share a place. */
static litryn_result tree_set_position(tree_stage *t, const litryn_publishing_node *node,
                                       const char *x, const char *y)
{
    const litryn_publishing_effect *e = litryn_publish_effect_of(t->p, node);
    if (!x && !y)
    {
        const litryn_authored_origin both[2] = {e->x_binding, e->y_binding};
        return tree_remove_bindings(t, both, 2);
    }
    /* With no `y` written, it follows `x` in the one edit: written alone, or after the `x` it
     * replaces, so `x` stays first and no insertion shares the replaced binding's place. */
    if (!e->y_binding.length && x && y)
    {
        char both[300];
        const int n = snprintf(both, sizeof(both), "%s, y: %s", x, y);
        if (n < 0 || (size_t)n >= sizeof(both))
        {
            return LITRYN_ERROR_LIMIT;
        }
        return tree_set_binding(t, node->whole, e->x_binding, "x", both);
    }
    TRY(tree_set_binding(t, node->whole, e->x_binding, "x", x));
    return tree_set_binding(t, node->whole, e->y_binding, "y", y);
}

static litryn_result tree_group_translate(tree_stage *t, const litryn_publishing_node *node,
                                          litryn_quantity_length dx, litryn_quantity_length dy)
{
    const litryn_publishing_effect *e = litryn_publish_effect_of(t->p, node);
    if (e->area)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_RELATIONSHIP); /* Its page's box. */
    }
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    const litryn_authored_origin was[2] = {e->x_binding, e->y_binding};
    const litryn_quantity_length delta[2] = {dx, dy};
    char text[2][128];
    for (unsigned axis = 0; axis < 2; ++axis)
    {
        litryn_quantity_length sum;
        TRY(tree_shift(t, axis, was[axis], node->whole,
                       e->has_translate ? e->translate[axis] : zero, delta[axis], &sum));
        TRY(tree_spell_length(t, sum, was[axis], node->whole, text[axis], sizeof(text[axis])));
    }
    if (tree_moves(dx) && tree_moves(dy))
    {
        return tree_set_position(t, node, text[0], text[1]);
    }
    /* One axis alone: the other stays as it is written, or unwritten. */
    if (tree_moves(dy) && was[0].length && !was[1].length)
    {
        return tree_y_after(t, node->whole, was[0], text[1]);
    }
    return tree_moves(dx)   ? tree_set_binding(t, node->whole, was[0], "x", text[0])
           : tree_moves(dy) ? tree_set_binding(t, node->whole, was[1], "y", text[1])
                            : LITRYN_OK;
}

/* The same delta to one subtree, each thing moved exactly once: its own x and y, never its
 * contents. A group with an effect moves as one, by its own `translate`, and stops the descent:
 * its clip, mask and children stay in its coordinates. */
static litryn_result tree_translate_subtree(tree_stage *t, size_t first, litryn_quantity_length dx,
                                            litryn_quantity_length dy)
{
    const size_t end = t->nodes[first].end;
    for (size_t at = first; at < end; ++at)
    {
        const litryn_publishing_node *node = t->nodes + at;
        litryn_quantity_length sum[2];
        if (node->label)
        {
            continue; /* It stands at its line, and goes where that goes. */
        }
        if (node->kind == LITRYN_PUBLISHING_NODE_GROUP)
        {
            if (!litryn_publishing_effect_is_neutral(litryn_publish_effect_of(t->p, node)))
            {
                TRY(tree_group_translate(t, node, dx, dy));
                at = node->end - 1;
            }
        }
        else if (node->kind == LITRYN_PUBLISHING_NODE_INSTANCE &&
                 ((const litryn_publishing_placement *)t->p->placements.data)[node->object].use)
        {
            /* A use moves by its own x and y, like a frame. */
            const litryn_publishing_placement *row =
                (const litryn_publishing_placement *)t->p->placements.data + node->object;
            const litryn_quantity_length delta[2] = {dx, dy};
            TRY(tree_move_xy(t, node->whole, row->at_origins, row->at, delta, true, sum));
        }
        else if (node->kind == LITRYN_PUBLISHING_NODE_INSTANCE ||
                 litryn_publish_effect_of(t->p, node)->has_rotate ||
                 litryn_publish_effect_of(t->p, node)->has_scale ||
                 litryn_publish_effect_of(t->p, node)->has_skew ||
                 litryn_publish_effect_of(t->p, node)->has_matrix)
        {
            /* Its x and y are inside its own turn or scale. The delta is in its parent's
             * coordinates, for it as for a group: `translate` is the field that means that. */
            TRY(tree_group_translate(t, node, dx, dy));
        }
        else if (node->kind == LITRYN_PUBLISHING_NODE_FRAME)
        {
            const litryn_publishing_frame *row =
                (const litryn_publishing_frame *)t->p->frames.data + node->object;
            if (row->area)
            {
                return tree_refuse(t, LITRYN_PUBLISHING_TREE_RELATIONSHIP); /* Its page's box. */
            }
            const litryn_quantity_length delta[2] = {dx, dy};
            TRY(tree_move_xy(t, row->own_origin, row->origins + LITRYN_PUBLISHING_X,
                             row->lengths + LITRYN_PUBLISHING_X, delta, false, sum));
        }
        else if (node->kind == LITRYN_PUBLISHING_NODE_GRAPHIC)
        {
            const litryn_publishing_graphic *row =
                (const litryn_publishing_graphic *)t->p->graphics.data + node->object;
            litryn_publishing_graphic proposed = *row;
            if (row->area)
            {
                return tree_refuse(t, LITRYN_PUBLISHING_TREE_RELATIONSHIP); /* Its page's box. */
            }
            const litryn_publishing_line_ends *ends = t->p->line_ends.data;
            if (row->ends && ends[row->ends - 1].end[0].object[0])
            {
                continue; /* It starts at an object, and goes where that goes. */
            }
            const litryn_quantity_length delta[2] = {dx, dy};
            TRY(tree_move_xy(t, row->whole, row->origins, row->lengths, delta, true, sum));
            /* A line's `to:` is in its own coordinates (LANGUAGE §12): it moves with x, y. */
            proposed.lengths[0] = sum[0];
            proposed.lengths[1] = sum[1];
            if (litryn_publish_graphic_geometry(&proposed) != LITRYN_OK)
            {
                return tree_refuse(t, LITRYN_PUBLISHING_TREE_GEOMETRY);
            }
        }
        else if (node->kind == LITRYN_PUBLISHING_NODE_IMAGE)
        {
            const litryn_publishing_image *row =
                (const litryn_publishing_image *)t->p->images.data + node->object;
            const litryn_quantity_length delta[2] = {dx, dy};
            TRY(tree_move_xy(t, row->whole, row->origins, row->lengths, delta, true, sum));
        }
        else
        {
            /* Repeated text has no geometry of its own to move. */
            return tree_refuse(t, LITRYN_PUBLISHING_TREE_DERIVED);
        }
    }
    return LITRYN_OK;
}

/* The exact translation from `from`'s children to `to`'s, through their common ancestor, or a
 * refusal when a rotate or scale lies between them. SIZE_MAX is the body itself. */
static litryn_result tree_space_delta(tree_stage *t, size_t from, size_t to,
                                      litryn_quantity_length out[2], bool *out_translation)
{
    *out_translation = true;
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    out[0] = out[1] = zero;
    const size_t ends[2] = {from, to};
    /* The first of `from`'s ancestors that is also `to`'s: both walks are bounded by the group
     * depth, so no table sized to the tree is needed. */
    size_t common = from;
    for (; common != SIZE_MAX; common = t->nodes[common].parent)
    {
        size_t at = to;
        while (at != SIZE_MAX && at != common)
        {
            at = t->nodes[at].parent;
        }
        if (at == common)
        {
            break;
        }
    }
    for (size_t side = 0; side < 2; ++side)
    {
        for (size_t at = ends[side]; at != common; at = t->nodes[at].parent)
        {
            const litryn_publishing_effect *e = litryn_publish_effect_of(t->p, &t->nodes[at]);
            if (e->has_rotate || e->has_scale || e->has_skew || e->has_matrix ||
                e->fit != LITRYN_PUBLISHING_FIT_NONE)
            {
                *out_translation = false;
                return LITRYN_OK;
            }
            if (!e->has_translate)
            {
                continue;
            }
            for (size_t axis = 0; axis < 2; ++axis)
            {
                const litryn_quantity_length step =
                    side ? negated(e->translate[axis]) : e->translate[axis];
                TRY(add_lengths(t, out[axis], step, &out[axis]));
            }
        }
    }
    return LITRYN_OK;
}

/* The declaration's bytes with a stage's edits applied, in source order. */
static litryn_result tree_stage_splice(tree_stage *t, tree_stage *stage, size_t at, char **out,
                                       size_t *out_length, size_t *capacity)
{
    const litryn_publishing_node *node = t->nodes + at;
    const size_t length = node->declaration.length;
    litryn_result r = LITRYN_OK;
    size_t total = length;
    const litryn_source_edit *edits = stage->edits.data;
    for (size_t i = 0; r == LITRYN_OK && i < stage->edits.length; ++i)
    {
        total += edits[i].insert_length;
    }
    char *bytes = NULL;
    if (r == LITRYN_OK)
    {
        /* Edits go in source order, as tree_finish would put them. */
        litryn_source_edit *sorted = stage->edits.data;
        for (size_t i = 1; i < stage->edits.length; ++i)
        {
            const litryn_source_edit edit = sorted[i];
            size_t j = i;
            while (j && tree_edit_after(sorted[j - 1], edit))
            {
                sorted[j] = sorted[j - 1];
                --j;
            }
            sorted[j] = edit;
        }
        r = litryn_allocate(t->bytes.allocator, total, 1, (void **)&bytes);
    }
    if (r == LITRYN_OK)
    {
        size_t written = 0;
        size_t cursor = node->declaration.start;
        const size_t limit = node->declaration.start + length;
        for (size_t i = 0; r == LITRYN_OK && i <= stage->edits.length; ++i)
        {
            const size_t next = i < stage->edits.length ? edits[i].start : limit;
            if (next < cursor || next > limit)
            {
                /* Every edit a stage makes lies in its node's declaration, a clip's shape too:
                 * one outside it is a staging fault, never a document's refusal. */
                r = LITRYN_ERROR_INVALID_ARGUMENT;
                break;
            }
            r = litryn_source_copy(t->p->source, t->revision, cursor, next - cursor,
                                   bytes + written);
            written += next - cursor;
            if (i < stage->edits.length && r == LITRYN_OK)
            {
                if (edits[i].insert_length)
                {
                    memcpy(bytes + written, edits[i].insert, edits[i].insert_length);
                    written += edits[i].insert_length;
                }
                cursor = next + edits[i].delete_length;
            }
        }
        if (r == LITRYN_OK)
        {
            *out = bytes;
            *out_length = written;
            *capacity = total;
            bytes = NULL;
        }
        else
        {
            litryn_deallocate(t->bytes.allocator, bytes, total, 1);
        }
    }
    return r;
}

/* The names a copy gives the nodes of one tree. */
typedef struct copy_names
{
    /* By node row from `first`, `count` rows; NULL where nothing is renamed. */
    const char **names;
    size_t first, count;
    const char **chosen; /* Names this plan gave, for uniqueness. */
    size_t used;
    litryn_held_text text; /* The names, however long. */
} copy_names;

/* Whether nothing a copy could meet is called `name`: a node, an owner, a page, story, frame,
 * style, paginate, drawn shape or image, or a name this plan already gave. */
static bool copy_name_free(const tree_stage *t, const copy_names *c, const char *name)
{
    const litryn_publishing *p = t->p;
    if (litryn_publish_node_named(t->p, name) != SIZE_MAX)
    {
        return false;
    }
    for (size_t i = 0; i < p->owners.length; ++i)
    {
        if (!strcmp(t->owners[i].id, name))
        {
            return false;
        }
    }
    const litryn_vector *const tables[7] = {&p->pages,     &p->stories,  &p->frames, &p->styles,
                                            &p->sequences, &p->graphics, &p->images};
    for (size_t i = 0; i < 7; ++i)
    {
        if (find(tables[i], name) != SIZE_MAX)
        {
            return false;
        }
    }
    for (size_t i = 0; i < c->used; ++i)
    {
        if (!strcmp(c->chosen[i], name))
        {
            return false;
        }
    }
    return true;
}

/* A new name for node `at`: `base` with the first free `-N` from `first`, a `-N` it already ends
 * with replaced. */
static litryn_result numbered_name(tree_stage *t, copy_names *c, size_t at, const char *base,
                                   size_t first)
{
    size_t stem = strlen(base);
    size_t digits = stem;
    while (digits && base[digits - 1] >= '0' && base[digits - 1] <= '9')
    {
        --digits;
    }
    if (digits > 1 && digits < stem && base[digits - 1] == '-')
    {
        stem = digits - 1;
    }
    litryn_spelling id;
    litryn_spelling_init(&id, t->bytes.allocator);
    litryn_result r = litryn_spelling_append(&id, base, stem);
    for (size_t n = first; r == LITRYN_OK && n <= c->count + c->used + 2 + t->p->nodes.length; ++n)
    {
        char suffix[24];
        snprintf(suffix, sizeof(suffix), "-%zu", n);
        litryn_spelling_cut(&id, stem);
        r = litryn_spelling_add(&id, suffix);
        if (r == LITRYN_OK && litryn_publish_object_id(id.bytes) && copy_name_free(t, c, id.bytes))
        {
            const char *held = NULL;
            r = litryn_held_text_hold(&c->text, id.bytes, id.length, &held);
            if (r == LITRYN_OK)
            {
                c->names[at - c->first] = held;
                c->chosen[c->used++] = held;
            }
            litryn_spelling_destroy(&id);
            return r;
        }
    }
    litryn_spelling_destroy(&id);
    TRY(r);
    return tree_refuse(t, LITRYN_PUBLISHING_TREE_NOT_COPYABLE);
}

static litryn_result copy_name(tree_stage *t, copy_names *c, size_t at)
{
    return numbered_name(t, c, at, t->nodes[at].id, 2);
}

static litryn_result copy_names_init(tree_stage *t, copy_names *c, size_t owner)
{
    const size_t rows = t->owners[owner].end - t->owners[owner].first;
    *c = (copy_names){.first = t->owners[owner].first, .count = rows};
    if (!rows)
    {
        return LITRYN_OK;
    }
    if (rows > SIZE_MAX / 2 / sizeof(const char *))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    void *names = NULL;
    TRY(litryn_allocate(t->bytes.allocator, 2 * rows * sizeof(const char *), _Alignof(const char *),
                        &names));
    c->names = names;
    c->chosen = c->names + rows;
    for (size_t i = 0; i < 2 * rows; ++i)
    {
        c->names[i] = NULL;
    }
    litryn_held_text_init(&c->text, t->bytes.allocator);
    return LITRYN_OK;
}

static void copy_names_destroy(tree_stage *t, copy_names *c)
{
    if (c->names)
    {
        litryn_deallocate(t->bytes.allocator, (void *)c->names, 2 * c->count * sizeof(const char *),
                          _Alignof(const char *));
        litryn_held_text_destroy(&c->text);
    }
    *c = (copy_names){0};
}

static litryn_result copy_renames(tree_stage *t, const copy_names *c, size_t at,
                                  const litryn_quantity_length delta[2]);

/* Node `at`'s declaration as it is to stand elsewhere, through a stage of its own: moved by
 * `delta`, and as a copy every name in it as `names` gives it (NULL: its own). The caller frees
 * `*out` (`*capacity` bytes). */
static litryn_result tree_moved_bytes(tree_stage *t, size_t at,
                                      const litryn_quantity_length delta[2],
                                      const copy_names *names, char **out, size_t *out_length,
                                      size_t *capacity)
{
    tree_stage inner = {.p = t->p,
                        .revision = t->revision,
                        .refusal = t->refusal,
                        .nodes = t->nodes,
                        .owners = t->owners,
                        .compact = t->compact,
                        .given = t->given,
                        .reserved = 16384};
    /* Room for every new name, its own and at each end of a line, so each edit's bytes stay where
     * they are. */
    for (size_t k = at; names && k < t->nodes[at].end; ++k)
    {
        const char *name = names->names[k - names->first];
        const size_t uses = 1 + 2 * t->p->line_ends.length;
        const size_t size = name ? strlen(name) : 0;
        if (size > (SIZE_MAX - inner.reserved) / uses)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        inner.reserved += size * uses;
    }
    TRY(litryn_vector_init(&inner.edits, t->bytes.allocator, sizeof(litryn_source_edit),
                           _Alignof(litryn_source_edit)));
    litryn_result r = litryn_vector_init(&inner.bytes, t->bytes.allocator, 1, 1);
    r = r == LITRYN_OK ? litryn_vector_reserve(&inner.bytes, inner.reserved) : r;
    if (r == LITRYN_OK && (tree_moves(delta[0]) || tree_moves(delta[1])))
    {
        r = tree_translate_subtree(&inner, at, delta[0], delta[1]);
    }
    if (r == LITRYN_OK && names)
    {
        r = copy_renames(&inner, names, at, delta);
    }
    if (r == LITRYN_OK)
    {
        r = tree_stage_splice(t, &inner, at, out, out_length, capacity);
    }
    litryn_vector_destroy(&inner.edits);
    litryn_vector_destroy(&inner.bytes);
    return r;
}

/* Eleven decimals are finer than half a Q31.32 last place, so this reads back to the same bits. */
static int fixed_decimal(char *out, size_t size, int64_t value, const char *unit)
{
    const litryn_u64 magnitude = value < 0 ? (litryn_u64)0 - (litryn_u64)value : (litryn_u64)value;
    const litryn_u64 fraction = magnitude & UINT64_C(0xffffffff);
    litryn_u64 digits = 0;
    litryn_u64 rest = 0;
    if (litryn_integer_product_ratio(fraction, UINT64_C(100000000000), UINT64_C(1) << 32, &digits,
                                     &rest) != LITRYN_OK)
    {
        return -1;
    }
    digits += rest >= UINT64_C(1) << 31 ? 1u : 0u;
    litryn_u64 whole = magnitude >> 32;
    if (digits == UINT64_C(100000000000))
    {
        digits = 0;
        ++whole;
    }
    char tail[16];
    int width = snprintf(tail, sizeof(tail), "%011llu", (unsigned long long)digits);
    while (width > 0 && tail[width - 1] == '0')
    {
        tail[--width] = 0;
    }
    return snprintf(out, size, "%s%llu%s%s%s", value < 0 ? "-" : "", (unsigned long long)whole,
                    width ? "." : "", tail, unit);
}

/* The moved declaration with one `matrix:` standing for its old transform in its new parent, so
 * new parent * matrix keeps its world map within what Q31.32 can hold. */
static litryn_result tree_moved_matrix(tree_stage *t, size_t at, size_t parent, char **out,
                                       size_t *out_length, size_t *capacity)
{
    const litryn_publishing_node *node = t->nodes + at;
    if (node->kind != LITRYN_PUBLISHING_NODE_GROUP)
    {
        /* Only a group holds a matrix (LANGUAGE §5): a leaf kept only by one refuses. */
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_COORDINATES);
    }
    /* Its new parent's children's coordinates, through that parent's fit. */
    const litryn_affine to =
        parent == SIZE_MAX ? litryn_affine_identity() : t->nodes[parent].content;
    litryn_affine inverse;
    litryn_affine local = litryn_affine_identity();
    litryn_affine check = litryn_affine_identity();
    litryn_result status = litryn_affine_invert(&to, &inverse);
    if (status == LITRYN_OK)
    {
        status = litryn_affine_multiply(&inverse, &node->world, &local);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_affine_multiply(&to, &local, &check);
    }
    if (status != LITRYN_OK && status != LITRYN_ERROR_LIMIT)
    {
        return status;
    }
    /* A result a viewer could tell apart from the old map is genuinely unsupported. */
    const int64_t reach = INT64_C(1) << 12;
    const int64_t was[6] = {node->world.a, node->world.b, node->world.c,
                            node->world.d, node->world.e, node->world.f};
    const int64_t now[6] = {check.a, check.b, check.c, check.d, check.e, check.f};
    bool close = status == LITRYN_OK;
    for (size_t i = 0; close && i < 6; ++i)
    {
        close = now[i] - was[i] <= reach && was[i] - now[i] <= reach;
    }
    int64_t det = 0;
    if (!close || litryn_affine_determinant(&local, &det) != LITRYN_OK || !det)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_COORDINATES);
    }
    char text[640];
    char part[6][64];
    const int64_t values[6] = {local.a, local.b, local.c, local.d, local.e, local.f};
    for (size_t i = 0; i < 6; ++i)
    {
        const int n = fixed_decimal(part[i], sizeof(part[i]), values[i], i < 4 ? "" : "in");
        if (n < 0 || (size_t)n >= sizeof(part[i]))
        {
            return LITRYN_ERROR_LIMIT;
        }
    }
    const int n = snprintf(text, sizeof(text), "[%s, %s, %s, %s, %s, %s]", part[0], part[1],
                           part[2], part[3], part[4], part[5]);
    if (n < 0 || (size_t)n >= sizeof(text))
    {
        return LITRYN_ERROR_LIMIT;
    }
    tree_stage inner = {.p = t->p,
                        .revision = t->revision,
                        .refusal = t->refusal,
                        .nodes = t->nodes,
                        .owners = t->owners,
                        .compact = t->compact,
                        .given = t->given,
                        .reserved = 16384};
    TRY(litryn_vector_init(&inner.edits, t->bytes.allocator, sizeof(litryn_source_edit),
                           _Alignof(litryn_source_edit)));
    litryn_result r = litryn_vector_init(&inner.bytes, t->bytes.allocator, 1, 1);
    r = r == LITRYN_OK ? litryn_vector_reserve(&inner.bytes, inner.reserved) : r;
    const litryn_publishing_effect *e = litryn_publish_effect_of(t->p, node);
    const litryn_authored_origin gone[5] = {e->x_binding, e->y_binding, e->rotate_binding,
                                            e->scale_binding, e->origin_binding};
    if (r == LITRYN_OK)
    {
        r = tree_remove_bindings(&inner, gone, 5);
    }
    if (r == LITRYN_OK)
    {
        r = tree_set_binding(&inner, node->whole, e->matrix_binding, "matrix", text);
    }
    if (r == LITRYN_OK)
    {
        r = tree_stage_splice(t, &inner, at, out, out_length, capacity);
    }
    litryn_vector_destroy(&inner.edits);
    litryn_vector_destroy(&inner.bytes);
    return r;
}

/* Reorder within siblings, or reparent within one body. A node keeps its bytes, so coordinates
 * and comments inside it are unchanged; comment lines around it stay where they are. With no
 * `before` it lands last among the target's children: frontmost in that container. */
static litryn_result tree_move(tree_stage *t, size_t at, const char *target, const char *before)
{
    const litryn_publishing_node *node = t->nodes + at;
    size_t parent = SIZE_MAX;
    if (target[0])
    {
        TRY(tree_node_named(t, target, &parent));
        if (t->nodes[parent].kind != LITRYN_PUBLISHING_NODE_GROUP)
        {
            return tree_refuse(t, LITRYN_PUBLISHING_TREE_NOT_GROUP);
        }
        if (t->nodes[parent].owner != node->owner)
        {
            /* Other pages, other occurrences, and an artwork's body from a page's. */
            return tree_refuse(t, LITRYN_PUBLISHING_TREE_CROSS_OWNER);
        }
        if (parent >= at && parent < node->end)
        {
            return tree_refuse(t, LITRYN_PUBLISHING_TREE_CYCLE);
        }
    }
    size_t next = SIZE_MAX;
    if (before[0])
    {
        TRY(tree_node_named(t, before, &next));
        if (t->nodes[next].owner != node->owner || t->nodes[next].parent != parent)
        {
            return tree_refuse(t, LITRYN_PUBLISHING_TREE_NOT_SIBLINGS);
        }
        if (next == at)
        {
            return LITRYN_OK;
        }
    }
    if (parent != node->parent)
    {
        if (parent != SIZE_MAX &&
            t->nodes[parent].depth + 1 + tree_subtree_depth(t, at) >= LITRYN_PUBLISHING_GROUP_DEPTH)
        {
            return tree_refuse(t, LITRYN_PUBLISHING_TREE_DEPTH);
        }
        /* A fitted group would fit it with the rest, so where it lands could not be kept. */
        for (size_t up = parent; up != SIZE_MAX; up = t->nodes[up].parent)
        {
            if (litryn_publish_effect_of(t->p, &t->nodes[up])->fit != LITRYN_PUBLISHING_FIT_NONE)
            {
                return tree_refuse(t, LITRYN_PUBLISHING_TREE_COORDINATES);
            }
        }
        /* A fitted group it leaves must keep something to fit, as for Delete. */
        for (size_t up = node->parent; up != SIZE_MAX; up = t->nodes[up].parent)
        {
            if (litryn_publish_effect_of(t->p, &t->nodes[up])->fit == LITRYN_PUBLISHING_FIT_NONE)
            {
                continue;
            }
            bool kept = false;
            for (size_t k = up + 1; !kept && k < t->nodes[up].end; ++k)
            {
                kept =
                    (k < at || k >= node->end) && t->nodes[k].kind != LITRYN_PUBLISHING_NODE_GROUP;
            }
            if (!kept)
            {
                return tree_refuse(t, LITRYN_PUBLISHING_TREE_EFFECT);
            }
        }
    }
    /* Already there: the node's next sibling is the requested place. */
    const size_t range_end = parent == SIZE_MAX ? t->owners[node->owner].end : t->nodes[parent].end;
    if (parent == node->parent &&
        ((next != SIZE_MAX && node->end == next) || (next == SIZE_MAX && node->end == range_end)))
    {
        return LITRYN_OK;
    }
    /* Coordinates follow the object into another space. A translation stays readable on its x and
     * y; anything more keeps the object's world appearance with a matrix of its own. */
    litryn_quantity_length delta[2];
    bool translation = true;
    TRY(tree_space_delta(t, node->parent, parent, delta, &translation));
    size_t length = node->declaration.length;
    size_t moved_capacity = length;
    char *moved = NULL;
    litryn_result r = LITRYN_OK;
    if (!translation)
    {
        TRY(tree_moved_matrix(t, at, parent, &moved, &length, &moved_capacity));
    }
    else if (delta[0].absolute.numerator || delta[1].absolute.numerator)
    {
        TRY(tree_moved_bytes(t, at, delta, NULL, &moved, &length, &moved_capacity));
    }
    else
    {
        TRY(litryn_allocate(t->bytes.allocator, length, 1, (void **)&moved));
        r = litryn_source_copy(t->p->source, t->revision, node->declaration.start, length, moved);
    }
    litryn_authored_origin gone = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_publish_removal(t->p->source, t->revision, node->declaration, &gone);
    }
    if (r == LITRYN_OK)
    {
        r = tree_edit(t, gone.start, gone.length, NULL, 0);
    }
    const char *eol = litryn_form_line_ending(t->p->source, t->p->revision);
    if (r == LITRYN_OK && next != SIZE_MAX)
    {
        const litryn_authored_origin place = t->nodes[next].declaration;
        char *indent = NULL;
        size_t width = 0;
        bool blank = false;
        r = litryn_form_indent(t->p->source, t->p->revision, t->bytes.allocator, place.start,
                               &indent, &width, &blank);
        litryn_vector placed;
        litryn_vector_init(&placed, t->bytes.allocator, 1, 1);
        r = r == LITRYN_OK ? litryn_form_put(&placed, moved, length) : r;
        r = r == LITRYN_OK && blank ? litryn_form_put(&placed, eol, strlen(eol)) : r;
        r = r == LITRYN_OK && blank ? litryn_form_put(&placed, indent, width) : r;
        r = r == LITRYN_OK ? tree_edit(t, place.start, 0, placed.data, placed.length) : r;
        litryn_vector_destroy(&placed);
        litryn_form_indent_release(t->bytes.allocator, indent, width);
    }
    else if (r == LITRYN_OK)
    {
        const litryn_authored_origin declaration =
            parent == SIZE_MAX ? t->owners[node->owner].declaration : t->nodes[parent].declaration;
        const litryn_authored_origin body =
            parent == SIZE_MAX ? t->owners[node->owner].body : t->nodes[parent].body;
        litryn_vector placed;
        litryn_vector_init(&placed, t->bytes.allocator, 1, 1);
        size_t start = 0;
        r = litryn_form_body_insertion(t->p->source, t->p->revision, t->p->allocator, declaration,
                                       body, moved, length, false, &placed, &start);
        r = r == LITRYN_OK ? tree_edit(t, start, 0, placed.data, placed.length) : r;
        litryn_vector_destroy(&placed);
    }
    litryn_deallocate(t->bytes.allocator, moved, moved_capacity, 1);
    return r;
}

/* `\\group`, with these options if any, written round the siblings from `from` to `to`: it opens
 * where the first stood and closes on a line of its own at that indentation, however wide, and the
 * lines they stand on go two spaces deeper with them. Siblings that start in the middle of a line
 * stay on it, the braces beside them. */
static litryn_result tree_enclose(tree_stage *t, size_t from, size_t to, const char *options)
{
    const char *const eol = litryn_form_line_ending(t->p->source, t->p->revision);
    char *indent = NULL;
    size_t width = 0;
    bool blank = false;
    TRY(litryn_form_indent(t->p->source, t->p->revision, t->allocator, from, &indent, &width,
                           &blank));
    litryn_vector text;
    litryn_result r = litryn_vector_init(&text, t->allocator, 1, 1);
    r = r == LITRYN_OK ? litryn_form_put(&text, "\\group", 6) : r;
    if (r == LITRYN_OK && options)
    {
        r = litryn_form_put(&text, "(", 1);
        r = r == LITRYN_OK ? litryn_form_put(&text, options, strlen(options)) : r;
        r = r == LITRYN_OK ? litryn_form_put(&text, ")", 1) : r;
    }
    r = r == LITRYN_OK ? litryn_form_put(&text, "{", 1) : r;
    r = r == LITRYN_OK && blank ? litryn_form_put(&text, eol, strlen(eol)) : r;
    r = r == LITRYN_OK && blank ? litryn_form_put(&text, indent, width + 2) : r;
    r = r == LITRYN_OK ? tree_edit(t, from, 0, text.data, text.length) : r;
    text.length = 0;
    r = r == LITRYN_OK && blank ? litryn_form_put(&text, eol, strlen(eol)) : r;
    r = r == LITRYN_OK && blank ? litryn_form_put(&text, indent, width) : r;
    r = r == LITRYN_OK ? litryn_form_put(&text, "}", 1) : r;
    r = r == LITRYN_OK ? tree_edit(t, to, 0, text.data, text.length) : r;
    litryn_vector_destroy(&text);
    litryn_form_indent_release(t->allocator, indent, width);
    if (r == LITRYN_OK && blank)
    {
        t->lines = (litryn_form_lines){.from = from,
                                       .until = to,
                                       .was = from - width,
                                       .width = width,
                                       .kept = width,
                                       .put = "  ",
                                       .put_length = 2};
    }
    return r;
}

/* Contiguous direct siblings of one body get one new parent; nothing between them changes but the
 * indentation of their lines, so geometry and leaf order are exactly preserved. */
static litryn_result tree_group_action(tree_stage *t, const litryn_publishing_tree_request *q)
{
    if (!q->count)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_EMPTY);
    }
    size_t first = SIZE_MAX;
    size_t last = 0;
    size_t parent = 0;
    size_t owner = 0;
    for (size_t i = 0; i < q->count; ++i)
    {
        size_t at;
        TRY(tree_node_named(t, q->ids[i], &at));
        if (!i)
        {
            parent = t->nodes[at].parent;
            owner = t->nodes[at].owner;
        }
        if (t->nodes[at].parent != parent || t->nodes[at].owner != owner)
        {
            return tree_refuse(t, LITRYN_PUBLISHING_TREE_NOT_SIBLINGS);
        }
        for (size_t k = 0; k < i; ++k)
        {
            /* One node, by its id and by `#N` alike. */
            if (litryn_publish_node_named(t->p, q->ids[k]) == at)
            {
                return tree_refuse(t, LITRYN_PUBLISHING_TREE_DUPLICATE);
            }
        }
        first = at < first ? at : first;
        last = at > last ? at : last;
    }
    /* Exactly the selected siblings between first and last, nothing skipped. */
    size_t siblings = 0;
    for (size_t at = first; at <= last; at = t->nodes[at].end)
    {
        ++siblings;
    }
    if (siblings != q->count)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_NONCONTIGUOUS);
    }
    const litryn_authored_origin from = t->nodes[first].declaration;
    const litryn_authored_origin to = t->nodes[last].declaration;
    unsigned deepest = 0;
    for (size_t at = first; at <= last; at = t->nodes[at].end)
    {
        const unsigned depth = tree_subtree_depth(t, at);
        deepest = depth > deepest ? depth : deepest;
    }
    if (t->nodes[first].depth + 1 + deepest >= LITRYN_PUBLISHING_GROUP_DEPTH)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_DEPTH);
    }
    /* A new group is made with no id: it is `#N` of the next revision. */
    if (q->name[0])
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_NAME_INVALID);
    }
    return tree_enclose(t, from.start, to.start + to.length, NULL);
}

/* Bytes of `count` spaces or tabs and at most one line ending from `at`, for a delimiter that
 * leaves with its line. */
static litryn_result tree_blank_after(const tree_stage *t, size_t at, size_t *out)
{
    const size_t length = litryn_source_length(t->p->source);
    size_t used = 0;
    char byte = 0;
    while (at + used < length)
    {
        TRY(litryn_source_copy(t->p->source, t->revision, at + used, 1, &byte));
        if (byte != ' ' && byte != '\t')
        {
            break;
        }
        ++used;
    }
    if (at + used == length || (byte != '\n' && byte != '\r'))
    {
        *out = 0; /* More on this line: the delimiter leaves alone. */
        return LITRYN_OK;
    }
    if (byte == '\r' && at + used + 1 < length)
    {
        char next = 0;
        TRY(litryn_source_copy(t->p->source, t->revision, at + used + 1, 1, &next));
        used += next == '\n';
    }
    ++used;
    /* And the next line's indentation, which the opener's own now provides. */
    while (at + used < length)
    {
        TRY(litryn_source_copy(t->p->source, t->revision, at + used, 1, &byte));
        if (byte != ' ' && byte != '\t')
        {
            break;
        }
        ++used;
    }
    *out = used;
    return LITRYN_OK;
}

/* The lines group `at` holds after `from` and before `until`, for its own indentation: as deep as
 * its first child that starts a line stands in it now, what is deeper keeping its place. A group in
 * the middle of a line has no indentation to give. */
static litryn_result tree_ungroup_lines(tree_stage *t, size_t at, size_t from, size_t until)
{
    char *inner = NULL;
    size_t width = 0;
    size_t was = 0;
    bool blank = false;
    for (size_t child = at + 1; child < t->nodes[at].end && !blank; child = t->nodes[child].end)
    {
        litryn_form_indent_release(t->allocator, inner, width);
        inner = NULL;
        TRY(litryn_form_indent(t->p->source, t->p->revision, t->allocator,
                               t->nodes[child].declaration.start, &inner, &width, &blank));
        was = t->nodes[child].declaration.start - width;
    }
    char *own = NULL;
    size_t own_width = 0;
    bool starts = false;
    litryn_result r = LITRYN_OK;
    if (blank)
    {
        r = litryn_form_indent(t->p->source, t->p->revision, t->allocator,
                               t->nodes[at].declaration.start, &own, &own_width, &starts);
    }
    if (r == LITRYN_OK && starts)
    {
        t->lines = (litryn_form_lines){.from = from, .until = until, .was = was, .width = width};
    }
    if (r == LITRYN_OK && starts && own_width <= width && !memcmp(inner, own, own_width))
    {
        t->lines.kept = own_width;
    }
    else if (r == LITRYN_OK && starts)
    {
        t->lines.put = (const char *)t->bytes.data + t->bytes.length;
        t->lines.put_length = own_width;
        r = own_width > t->reserved - t->bytes.length
                ? LITRYN_ERROR_LIMIT
                : litryn_vector_append(&t->bytes, own, own_width);
    }
    litryn_form_indent_release(t->allocator, own, own_width);
    litryn_form_indent_release(t->allocator, inner, width);
    return r;
}

/* Children replace the group at its position, in order and at its indentation. Comments in its
 * braces stay between them, now in the parent; a comment in its argument list would be lost, so
 * that refuses. */
static litryn_result tree_ungroup(tree_stage *t, size_t at)
{
    const litryn_publishing_node *node = t->nodes + at;
    if (node->kind != LITRYN_PUBLISHING_NODE_GROUP)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_NOT_GROUP);
    }
    /* A translation can pass to the children exactly; nothing else has a flat form. */
    const litryn_publishing_effect *e = litryn_publish_effect_of(t->p, node);
    if (!litryn_publishing_effect_is_translation(e))
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_EFFECT);
    }
    if (e->has_translate &&
        (e->translate[0].absolute.numerator || e->translate[1].absolute.numerator))
    {
        for (size_t child = at + 1; child < node->end; child = t->nodes[child].end)
        {
            TRY(tree_translate_subtree(t, child, e->translate[0], e->translate[1]));
        }
    }
    const litryn_authored_origin header = {
        .start = node->declaration.start, .length = node->body.start + 1 - node->declaration.start};
    TRY(tree_no_comment(t, header));
    /* A child deeper than the bound can only get shallower: no depth check is needed. */
    size_t after = 0;
    TRY(tree_blank_after(t, header.start + header.length, &after));
    const size_t close = node->body.start + node->body.length - 1;
    if (header.start + header.length + after > close)
    {
        /* Empty braces with only whitespace: the whole declaration goes. */
        litryn_authored_origin gone;
        TRY(litryn_publish_removal(t->p->source, t->revision, node->declaration, &gone));
        return tree_edit(t, gone.start, gone.length, NULL, 0);
    }
    TRY(tree_edit(t, header.start, header.length + after, NULL, 0));
    TRY(tree_ungroup_lines(t, at, header.start + header.length + after, close));
    /* The closing brace leaves with its blank line, as its line ending precedes it. */
    size_t width;
    bool blank;
    TRY(litryn_form_indent_width(t->p->source, t->p->revision, close, &width, &blank));
    size_t start = close - width;
    size_t length = width + 1;
    if (blank && start)
    {
        char byte = 0;
        TRY(litryn_source_copy(t->p->source, t->revision, start - 1, 1, &byte));
        if (byte == '\n' || byte == '\r')
        {
            char earlier = 0;
            const bool pair = byte == '\n' && start > 1 &&
                              litryn_source_copy(t->p->source, t->revision, start - 2, 1,
                                                 &earlier) == LITRYN_OK &&
                              earlier == '\r';
            start -= pair ? 2 : 1;
            length += pair ? 2 : 1;
        }
    }
    else if (!blank)
    {
        start = close;
        length = 1;
    }
    return tree_edit(t, start, length, NULL, 0);
}

/* One end of a line, by its tree row, and the object it is tied to. */
typedef struct line_tie
{
    size_t line, object;
    const litryn_publishing_line_ends *ends;
    unsigned end; /* 0 where the line starts, 1 where it ends. */
} line_tie;

/* Every end of a line that is tied to an object, in `out`, which the caller destroys: a line's two
 * stand side by side. */
static litryn_result tree_ties(const tree_stage *t, litryn_vector *out)
{
    const litryn_publishing *p = t->p;
    const litryn_publishing_line_ends *rows = p->line_ends.data;
    const litryn_publishing_graphic *graphics = p->graphics.data;
    litryn_vector names;
    TRY(litryn_vector_init(out, t->bytes.allocator, sizeof(line_tie), _Alignof(line_tie)));
    TRY(litryn_vector_init(&names, t->bytes.allocator, sizeof(object_name), _Alignof(object_name)));
    litryn_result r = p->line_ends.length ? litryn_publish_object_names(p, &names) : LITRYN_OK;
    const object_name *named = names.data;
    for (size_t i = 0; r == LITRYN_OK && i < p->line_ends.length; ++i)
    {
        const size_t at = rows[i].graphic;
        const size_t line =
            at < p->graphics.length && graphics[at].ends == i + 1 ? graphics[at].node : SIZE_MAX;
        for (unsigned k = 0; r == LITRYN_OK && line != SIZE_MAX && k < 2; ++k)
        {
            const size_t found = rows[i].end[k].object[0]
                                     ? litryn_publish_object_named(
                                           named, names.length, litryn_publish_name_space(p, line),
                                           rows[i].end[k].object)
                                     : SIZE_MAX;
            const line_tie tie = {.line = line,
                                  .object = found == SIZE_MAX ? found : named[found].node,
                                  .ends = &rows[i],
                                  .end = k};
            r = found == SIZE_MAX ? LITRYN_OK : litryn_vector_append(out, &tie, 1);
        }
    }
    litryn_vector_destroy(&names);
    return r;
}

/* A tied end names its object anew. */
static litryn_result tie_renamed(tree_stage *t, const line_tie *tie, const char *name)
{
    const litryn_publishing_line_end *end = &tie->ends->end[tie->end];
    const size_t length = strlen(end->object);
    const litryn_authored_origin at = {
        .source_entry = end->value.source_entry, .start = end->value.start, .length = length};
    litryn_u64 revision = 0;
    const litryn_source *file = tree_file(t, at.source_entry, &revision);
    bool written = false;
    if (!file)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_INCLUDED);
    }
    TRY(end->value.length < length
            ? LITRYN_OK
            : litryn_publish_source_is(file, revision, at, end->object, length, &written));
    return written ? tree_edit_origin(t, at, name, strlen(name))
                   : tree_refuse(t, LITRYN_PUBLISHING_TREE_RELATIONSHIP);
}

/* The options of an object's `call` changed (litryn_object_options_plan). */
static litryn_result object_options(tree_stage *t, litryn_authored_handle call, const char *subject,
                                    const litryn_option_change *changes, size_t count,
                                    const litryn_object_shown *shown)
{
    litryn_object_edits plan;
    litryn_result r = litryn_object_options_plan(t->bytes.allocator, t->p->source, t->p->id,
                                                 t->revision, t->p->authored, call, subject,
                                                 changes, count, shown, &plan, t->compact);
    for (size_t k = 0; r == LITRYN_OK && k < plan.count; ++k)
    {
        const litryn_source_edit edit = plan.edits[k];
        r = tree_edit(t, edit.start, edit.delete_length, edit.insert, edit.insert_length);
    }
    litryn_object_edits_destroy(&plan);
    return r;
}

/* A line's or its object's options changed together (litryn_object_options_plan). */
static litryn_result line_options(tree_stage *t, litryn_authored_handle call, const char *subject,
                                  const litryn_option_change *changes, size_t count)
{
    const litryn_object_shown shown = {0};
    const litryn_result r = object_options(t, call, subject, changes, count, &shown);
    return r == LITRYN_ERROR_RELATIONSHIP ? tree_refuse(t, LITRYN_PUBLISHING_TREE_RELATIONSHIP)
           : r == LITRYN_ERROR_INVALID_ARGUMENT
               ? tree_refuse(t, LITRYN_PUBLISHING_TREE_VALUE_INVALID)
               : r;
}

/* Two places or lengths of a line as its options write them, moved by `delta`, each to the nearest
 * step of the unit its call uses, or of a new object's where it is `made` or writes no length. */
static litryn_result line_places(tree_stage *t, bool made, litryn_authored_origin list,
                                 const int64_t at[2], const litryn_quantity_length delta[2],
                                 char out[2][128])
{
    const unsigned fresh = litryn_form_new_unit(LITRYN_FORM_DRAGGED);
    const unsigned unit = made ? fresh
                               : litryn_form_unit_or(t->p->source, t->revision,
                                                     (litryn_authored_origin){0}, list, fresh);
    for (size_t axis = 0; axis < 2; ++axis)
    {
        litryn_quantity place;
        TRY(litryn_publish_units_length(at[axis], &place));
        const litryn_quantity by = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = delta[axis]};
        TRY(litryn_publish_exact_step(place, by, LITRYN_AUTHORED_OPERATOR_ADD, &place));
        TRY(litryn_form_settle(LITRYN_FORM_DRAGGED, unit, NULL, false, &place.as.length));
        TRY(litryn_form_length(out[axis], sizeof(out[axis]), place.as.length, unit, unit));
    }
    return LITRYN_OK;
}

/* The line at `line` stays where it is drawn, moved by `delta`, without the objects its `loose`
 * ends are tied to: each of those ends is written as a place. */
static litryn_result line_freed(tree_stage *t, size_t line, const bool loose[2],
                                const litryn_quantity_length delta[2])
{
    const litryn_publishing_node *node = t->nodes + line;
    const litryn_publishing_graphic *g =
        (const litryn_publishing_graphic *)t->p->graphics.data + node->object;
    const litryn_publishing_line_ends *ends =
        (const litryn_publishing_line_ends *)t->p->line_ends.data + g->ends - 1;
    const litryn_line_value *l = &parts_of(t->p, g).line->line;
    const litryn_quantity_length none[2] = {{.absolute = {0, 1, false}, .em = {0, 1, false}},
                                            {.absolute = {0, 1, false}, .em = {0, 1, false}}};
    int64_t start[2];
    int64_t run[2];
    int64_t width = 0;
    TRY(litryn_publish_signed_units(g->lengths[4], &width));
    for (size_t axis = 0; axis < 2; ++axis)
    {
        TRY(litryn_publish_signed_units(g->lengths[axis], &start[axis]));
        TRY(litryn_publish_signed_units(g->lengths[2 + axis], &run[axis]));
    }
    /* Beside an object the line makes room for its head, and its run is measured from where the
     * object ends. */
    const int64_t head = litryn_path_head_reach(l->start, width);
    const bool tied = ends->end[0].object[0] && !loose[0];
    if (tied && head)
    {
        int64_t length = 0;
        const int64_t zero[2] = {0, 0};
        const int64_t drawn[2] = {run[0], run[1]};
        TRY(litryn_path_length(run[0], run[1], &length));
        TRY(litryn_path_between(zero, drawn, length + head, length ? length : 1, run));
    }
    char at[2][128];
    char to[2][128];
    char record[280];
    litryn_option_change changes[4];
    size_t count = 0;
    TRY(line_places(t, false, g->whole, start, delta, at));
    TRY(line_places(t, false, g->whole, run, none, to));
    const int n = snprintf(record, sizeof(record), "(x: %s, y: %s)", to[0], to[1]);
    if (n < 0 || (size_t)n >= sizeof(record))
    {
        return LITRYN_ERROR_LIMIT;
    }
    for (size_t axis = 0; loose[0] && axis < 2; ++axis)
    {
        changes[count++] = (litryn_option_change){.name = axis ? "y" : "x",
                                                  .spelling = (const unsigned char *)at[axis],
                                                  .length = strlen(at[axis])};
    }
    if (loose[1] || (loose[0] && head && !ends->end[1].object[0]))
    {
        changes[count++] = (litryn_option_change){
            .name = "to", .spelling = (const unsigned char *)record, .length = (size_t)n};
    }
    return count ? line_options(t, node->call, NULL, changes, count) : LITRYN_OK;
}

/* What a copy calls its objects, at each object and at the ends of its lines: an end tied to an
 * object the copy doesn't hold is a place, where the line is drawn. */
static litryn_result copy_renames(tree_stage *t, const copy_names *c, size_t at,
                                  const litryn_quantity_length delta[2])
{
    for (size_t k = at; k < t->nodes[at].end; ++k)
    {
        const char *name = c->names[k - c->first];
        TRY(name ? tree_edit(t, t->nodes[k].id_origin.start, t->nodes[k].id_origin.length, name,
                             strlen(name))
                 : LITRYN_OK);
    }
    litryn_vector ties;
    litryn_result r = tree_ties(t, &ties);
    const line_tie *tie = ties.data;
    for (size_t i = 0; r == LITRYN_OK && i < ties.length; ++i)
    {
        const bool more = i + 1 < ties.length && tie[i + 1].line == tie[i].line;
        bool loose[2] = {false, false};
        for (size_t k = i; tie[i].line >= at && tie[i].line < t->nodes[at].end && k <= i + more;
             ++k)
        {
            const size_t row = tie[k].object - c->first;
            const char *name = row < c->count ? c->names[row] : NULL;
            loose[tie[k].end] = !name;
            r = r == LITRYN_OK && name ? tie_renamed(t, &tie[k], name) : r;
        }
        r = r == LITRYN_OK && (loose[0] || loose[1]) ? line_freed(t, tie[i].line, loose, delta) : r;
        i += more;
    }
    litryn_vector_destroy(&ties);
    return r;
}

/* The lines that stay when objects go: each end tied to one that does is written where it is
 * drawn. */
static litryn_result tree_delete_ties(tree_stage *t, const bool *removed_node)
{
    const litryn_quantity_length none[2] = {{.absolute = {0, 1, false}, .em = {0, 1, false}},
                                            {.absolute = {0, 1, false}, .em = {0, 1, false}}};
    litryn_vector ties;
    litryn_result r = tree_ties(t, &ties);
    const line_tie *tie = ties.data;
    for (size_t i = 0; r == LITRYN_OK && i < ties.length; ++i)
    {
        const bool more = i + 1 < ties.length && tie[i + 1].line == tie[i].line;
        bool loose[2] = {false, false};
        for (size_t k = i; k <= i + more; ++k)
        {
            loose[tie[k].end] = removed_node[tie[k].object];
        }
        if ((loose[0] || loose[1]) && !removed_node[tie[i].line])
        {
            r = t->nodes[tie[i].line].declaration.source_entry
                    ? tree_refuse(t, LITRYN_PUBLISHING_TREE_INCLUDED)
                    : line_freed(t, tie[i].line, loose, none);
        }
        i += more;
    }
    litryn_vector_destroy(&ties);
    return r;
}

/* Rename an id and every reference to it, or nothing. Next links are the only references to a
 * frame's id. */
/* Where the text names the object a rename changes, when that is one it can name; refused where the
 * text has the new name. */
static litryn_result tree_mentions(tree_stage *t, const litryn_publishing_tree_request *q,
                                   const litryn_source *source, litryn_source_id id)
{
    const size_t at = q->action == LITRYN_PUBLISHING_TREE_RENAME && q->authored && q->count == 1
                          ? litryn_publish_node_named(t->p, q->ids[0])
                          : SIZE_MAX;
    if (at == SIZE_MAX || !t->nodes[at].id[0] || litryn_publish_name_space(t->p, at) != SIZE_MAX ||
        !strcmp(t->nodes[at].id, q->name))
    {
        return LITRYN_OK;
    }
    bool taken = false;
    TRY(litryn_semantic_mentions(source, id, q->authored, t->nodes[at].id, q->name, &t->mentions,
                                 &taken));
    return taken ? tree_refuse(t, LITRYN_PUBLISHING_TREE_NAME_TAKEN) : LITRYN_OK;
}

static litryn_result tree_rename(tree_stage *t, size_t at, const char *wanted_name)
{
    const litryn_publishing_node *node = t->nodes + at;
    /* An object with no id has no name to change, like a derived row: a rename writes none. */
    if (!node->id[0] || !node->id_origin.length)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_DERIVED);
    }
    if (!litryn_publish_object_id(wanted_name))
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_NAME_INVALID);
    }
    if (!strcmp(node->id, wanted_name))
    {
        return LITRYN_OK;
    }
    /* The ids in an artwork are its own. */
    const size_t space = litryn_publish_name_space(t->p, at);
    for (size_t i = 0; i < t->p->nodes.length; ++i)
    {
        if (!strcmp(t->nodes[i].id, wanted_name) && litryn_publish_name_space(t->p, i) == space)
        {
            return tree_refuse(t, LITRYN_PUBLISHING_TREE_NAME_TAKEN);
        }
    }
    const size_t length = strlen(wanted_name);
    TRY(tree_no_comment(t, node->id_origin));
    TRY(tree_edit(t, node->id_origin.start, node->id_origin.length, wanted_name, length));
    const litryn_semantic_mention *mentions = t->mentions.data;
    for (size_t i = 0; i < t->mentions.length; ++i)
    {
        TRY(mentions[i].declares ? LITRYN_OK
                                 : tree_edit_origin(t, mentions[i].at, wanted_name, length));
    }
    if (node->kind == LITRYN_PUBLISHING_NODE_FRAME)
    {
        /* Its entry in its story's `through:` list follows the name, in any file of a book. */
        const litryn_publishing_frame *frames = t->p->frames.data;
        for (size_t i = 0; i < t->p->source_frame_count; ++i)
        {
            if (!strcmp(frames[i].own_id, node->id) && frames[i].listed.length)
            {
                TRY(tree_no_comment(t, frames[i].listed));
                TRY(tree_edit_origin(t, frames[i].listed, wanted_name, length));
            }
        }
    }
    litryn_vector ties;
    litryn_result r = tree_ties(t, &ties);
    const line_tie *tie = ties.data;
    for (size_t i = 0; r == LITRYN_OK && i < ties.length; ++i)
    {
        r = tie[i].object == at ? tie_renamed(t, &tie[i], wanted_name) : LITRYN_OK;
    }
    litryn_vector_destroy(&ties);
    return r;
}

/* Whether two origins are one reference's bytes, collected more than once. */
static bool same_reference(litryn_authored_origin a, litryn_authored_origin b)
{
    return a.source_entry == b.source_entry && a.start == b.start;
}

static bool tree_book(const litryn_publishing *p);

/* Where a placement spells its artwork's name: a use or a decoration written as a call,
 * `\\litryn_publish_name(…)`, after its backslash; a decoration's entry, `[name]`, is the name. */
static litryn_result placement_name(tree_stage *t, const litryn_publishing_placement *row,
                                    const char *id, litryn_authored_origin *out)
{
    *out = row->artwork_origin;
    if (!litryn_authored_handle_is_valid(row->call))
    {
        return LITRYN_OK;
    }
    const size_t size = strlen(id);
    litryn_u64 revision = 0;
    const litryn_source *file = tree_file(t, out->source_entry, &revision);
    if (!file)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_INCLUDED);
    }
    char slash = 0;
    bool named = false;
    if (out->length < size + 1 ||
        litryn_source_copy(file, revision, out->start, 1, &slash) != LITRYN_OK || slash != '\\')
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_publish_source_is(file, revision,
                                 (litryn_authored_origin){.start = out->start + 1, .length = size},
                                 id, size, &named));
    if (!named)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_authored_origin){
        .source_entry = out->source_entry, .start = out->start + 1, .length = size};
    return LITRYN_OK;
}

/* Whether a file's bytes call `\\id` anywhere but where a placement of it stands: a figure names
 * an artwork from story Content, which this graph does not index. */
static litryn_result artwork_named_elsewhere(tree_stage *t, litryn_u32 entry, const char *id,
                                             bool *named)
{
    const litryn_publishing *p = t->p;
    litryn_u64 revision = 0;
    const litryn_source *file = tree_file(t, entry, &revision);
    if (!file)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_INCLUDED);
    }
    litryn_vector whole;
    TRY(litryn_vector_init(&whole, t->bytes.allocator, 1, 1));
    const size_t bytes = litryn_source_length(file);
    litryn_result r = litryn_vector_reserve(&whole, bytes + 1);
    if (r == LITRYN_OK)
    {
        r = litryn_source_copy(file, revision, 0, bytes, whole.data);
    }
    if (r == LITRYN_OK)
    {
        /* Source bytes are arbitrary, so this walks their length and never stops at a NUL. */
        const char *text = whole.data;
        const size_t size = strlen(id);
        const litryn_publishing_placement *placements = p->placements.data;
        for (size_t at = 0; !*named && size < bytes && at < bytes - size; ++at)
        {
            if (text[at] != '\\' || memcmp(text + at + 1, id, size))
            {
                continue;
            }
            const size_t end = at + 1 + size;
            const int next = end < bytes ? (unsigned char)text[end] : -1;
            const int after = end + 1 < bytes ? (unsigned char)text[end + 1] : -1;
            if (next >= 0 && litryn_name_continues(next, after))
            {
                continue;
            }
            bool placed = false;
            for (size_t i = 0; i < p->placements.length && !placed; ++i)
            {
                placed = !placements[i].spread &&
                         litryn_authored_handle_is_valid(placements[i].call) &&
                         placements[i].artwork_origin.source_entry == entry &&
                         placements[i].artwork_origin.start == at;
            }
            *named = !placed;
        }
    }
    litryn_vector_destroy(&whole);
    return r;
}

/* An outline or artwork has no tree row: its name and every reference, together. An outline's
 * are its `\\let` name, where it is drawn or joins a boolean as a command, and clips naming it;
 * an artwork's its declaration's id, every use and decoration naming it, and every mask. A figure
 * names an artwork from story Content, which this graph does not index, so such a name refuses.
 * In a book (LANGUAGE §7) the declaration is the session's own and its references in every
 * file follow it in one book transaction. A body collected more than once holds one reference:
 * each is edited once. */
static litryn_result tree_rename_declared(tree_stage *t, const char *id, const char *wanted_name)
{
    const litryn_publishing *p = t->p;
    if (!litryn_publish_object_id(wanted_name) || built_in_command(wanted_name))
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_NAME_INVALID);
    }
    const size_t length = strlen(wanted_name);
    const size_t shape = litryn_publish_shape_named(p, id);
    const size_t artwork = litryn_publish_artwork_named(p, id);
    const litryn_publishing_node *nodes = t->nodes;
    if (shape != SIZE_MAX && ((const litryn_publishing_shape *)p->shapes.data)[shape].imported)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_DERIVED); /* A library's: edit the library. */
    }
    if (shape != SIZE_MAX)
    {
        /* One namespace for declarations, and no word of an option reading an outline's name
         * (LANGUAGE §12 "Names"). */
        if (litryn_value_word_of_kind(LITRYN_VALUE_GEOMETRY, wanted_name))
        {
            return tree_refuse(t, LITRYN_PUBLISHING_TREE_NAME_INVALID);
        }
        if (find(&p->values, wanted_name) != SIZE_MAX ||
            litryn_publish_artwork_named(p, wanted_name) != SIZE_MAX)
        {
            return tree_refuse(t, LITRYN_PUBLISHING_TREE_NAME_TAKEN);
        }
        const litryn_publishing_shape *rows = p->shapes.data;
        if (rows[shape].id_origin.source_entry)
        {
            return tree_refuse(t, LITRYN_PUBLISHING_TREE_INCLUDED); /* Renamed in its own file. */
        }
        TRY(tree_no_comment(t, rows[shape].id_origin));
        TRY(tree_edit(t, rows[shape].id_origin.start, rows[shape].id_origin.length, wanted_name,
                      length));
        for (size_t i = 0; i < p->shapes.length; ++i)
        {
            bool seen = rows[i].use != shape;
            for (size_t k = 0; !seen && k < i; ++k)
            {
                seen =
                    rows[k].use == shape && same_reference(rows[k].use_origin, rows[i].use_origin);
            }
            if (!seen)
            {
                TRY(tree_edit_origin(t, rows[i].use_origin, wanted_name, length));
            }
        }
        for (size_t i = 0; i < p->nodes.length; ++i)
        {
            bool seen = litryn_publish_effect_of(t->p, &nodes[i])->clip != shape ||
                        !litryn_publish_effect_of(t->p, &nodes[i])->clip_id[0];
            for (size_t k = 0; !seen && k < i; ++k)
            {
                seen = litryn_publish_effect_of(t->p, &nodes[k])->clip == shape &&
                       litryn_publish_effect_of(t->p, &nodes[k])->clip_id[0] &&
                       same_reference(litryn_publish_effect_of(t->p, &nodes[k])->clip_origin,
                                      litryn_publish_effect_of(t->p, &nodes[i])->clip_origin);
            }
            if (!seen)
            {
                TRY(tree_edit_origin(t, litryn_publish_effect_of(t->p, &nodes[i])->clip_origin,
                                     wanted_name, length));
            }
        }
        /* A frame's `shape:` or `along:` naming it, on a page or in an artwork. */
        const litryn_publishing_frame *frames = p->frames.data;
        for (size_t i = 0; i < p->frames.length; ++i)
        {
            bool seen = !frames[i].shaped || strcmp(frames[i].shape_id, id);
            for (size_t k = 0; !seen && k < i; ++k)
            {
                seen = frames[k].shaped && !strcmp(frames[k].shape_id, id) &&
                       same_reference(frames[k].shape_origin, frames[i].shape_origin);
            }
            if (!seen)
            {
                TRY(tree_edit_origin(t, frames[i].shape_origin, wanted_name, length));
            }
        }
        const litryn_publishing_furniture *furniture = p->furniture.data;
        for (size_t i = 0; i < p->furniture.length; ++i)
        {
            const litryn_publishing_outline_fields *o = &furniture[i].outline;
            bool seen = !o->shaped || strcmp(o->shape_id, id);
            for (size_t k = 0; !seen && k < i; ++k)
            {
                seen = furniture[k].outline.shaped && !strcmp(furniture[k].outline.shape_id, id) &&
                       same_reference(furniture[k].outline.shape_origin, o->shape_origin);
            }
            for (size_t k = 0; !seen && k < p->frames.length; ++k)
            {
                seen = frames[k].shaped && !strcmp(frames[k].shape_id, id) &&
                       same_reference(frames[k].shape_origin, o->shape_origin);
            }
            if (!seen)
            {
                TRY(tree_edit_origin(t, o->shape_origin, wanted_name, length));
            }
        }
        const litryn_publishing_graphic *graphics = p->graphics.data;
        for (size_t i = 0; i < p->source_graphic_count; ++i)
        {
            bool seen = graphics[i].shape != shape || !graphics[i].name.length;
            for (size_t k = 0; !seen && k < i; ++k)
            {
                seen = graphics[k].shape == shape && graphics[k].name.length &&
                       same_reference(graphics[k].name, graphics[i].name);
            }
            if (!seen)
            {
                TRY(tree_edit_origin(t, graphics[i].name, wanted_name, length));
            }
        }
        return LITRYN_OK;
    }
    if (artwork == SIZE_MAX)
    {
        return tree_refuse(t, id[0] == '@' ? LITRYN_PUBLISHING_TREE_DERIVED
                                           : LITRYN_PUBLISHING_TREE_UNKNOWN);
    }
    if (litryn_publish_artwork_named(p, wanted_name) != SIZE_MAX ||
        litryn_publish_shape_named(p, wanted_name) != SIZE_MAX)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_NAME_TAKEN);
    }
    const litryn_publishing_owner *owner = t->owners + artwork;
    /* An artwork's id is the first field the declaration's own bytes spell. */
    if (!owner->id_origin.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (owner->id_origin.source_entry || owner->whole.source_entry)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_INCLUDED); /* Renamed in its own file. */
    }
    /* A figure's picture uses an artwork from story Content, `\\group(…){\\name}`, which this
     * graph does not index: refuse rather than leave it dangling, in any file of a book. A use
     * in a page tree and a decoration are the graph's own. */
    if (tree_book(p) && !t->file_count)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_INCLUDED);
    }
    bool named = false;
    for (size_t entry = 0; !named && entry <= t->file_count; ++entry)
    {
        TRY(artwork_named_elsewhere(t, (litryn_u32)entry, id, &named));
    }
    if (named)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_REFERENCED);
    }
    for (size_t i = 0; i < p->nodes.length; ++i)
    {
        bool seen = litryn_publish_effect_of(t->p, &nodes[i])->mask != artwork;
        for (size_t k = 0; !seen && k < i; ++k)
        {
            seen = litryn_publish_effect_of(t->p, &nodes[k])->mask == artwork &&
                   same_reference(litryn_publish_effect_of(t->p, &nodes[k])->mask_origin,
                                  litryn_publish_effect_of(t->p, &nodes[i])->mask_origin);
        }
        if (!seen)
        {
            TRY(tree_edit_origin(t, litryn_publish_effect_of(t->p, &nodes[i])->mask_origin,
                                 wanted_name, length));
        }
    }
    const litryn_publishing_placement *placements = p->placements.data;
    for (size_t i = 0; i < p->placements.length; ++i)
    {
        bool seen = litryn_publish_declared_artwork(p, placements[i].artwork) != artwork ||
                    placements[i].spread;
        for (size_t k = 0; !seen && k < i; ++k)
        {
            seen = litryn_publish_declared_artwork(p, placements[k].artwork) == artwork &&
                   !placements[k].spread &&
                   same_reference(placements[k].artwork_origin, placements[i].artwork_origin);
        }
        litryn_authored_origin name;
        if (!seen)
        {
            TRY(placement_name(t, placements + i, id, &name));
            TRY(tree_edit_origin(t, name, wanted_name, length));
        }
    }
    return tree_edit(t, owner->id_origin.start, owner->id_origin.length, wanted_name, length);
}

/* A set of selected tree nodes: exact, with no node and its ancestor together. */
static litryn_result tree_selection(tree_stage *t, const litryn_publishing_tree_request *q,
                                    size_t *out)
{
    if (!q->count)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_EMPTY);
    }
    for (size_t i = 0; i < q->count; ++i)
    {
        TRY(tree_node_named(t, q->ids[i], &out[i]));
        for (size_t k = 0; k < i; ++k)
        {
            if (out[k] == out[i])
            {
                return tree_refuse(t, LITRYN_PUBLISHING_TREE_DUPLICATE);
            }
            if ((out[i] > out[k] && out[i] < t->nodes[out[k]].end) ||
                (out[k] > out[i] && out[k] < t->nodes[out[i]].end))
            {
                return tree_refuse(t, LITRYN_PUBLISHING_TREE_ANCESTOR);
            }
        }
    }
    return LITRYN_OK;
}

/* The same delta to every placed object in the selection, each translated exactly once. One
 * invalid member refuses the whole move. */
static litryn_result tree_translate(tree_stage *t, const litryn_publishing_tree_request *q,
                                    const size_t *selected)
{
    const litryn_quantity dx = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = q->dx};
    const litryn_quantity dy = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = q->dy};
    if (!litryn_quantity_is_valid(dx) || !litryn_quantity_is_valid(dy) || q->dx.em.numerator ||
        q->dy.em.numerator)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_GEOMETRY);
    }
    if (!q->dx.absolute.numerator && !q->dy.absolute.numerator)
    {
        return LITRYN_OK;
    }
    for (size_t s = 0; s < q->count; ++s)
    {
        /* An arranged child stands where its group's arrangement puts it: move the group. */
        if (litryn_publish_effect_of(t->p, &t->nodes[selected[s]])->arranged)
        {
            return tree_refuse(t, LITRYN_PUBLISHING_TREE_COORDINATES);
        }
    }
    for (size_t s = 0; s < q->count; ++s)
    {
        TRY(tree_translate_subtree(t, selected[s], q->dx, q->dy));
    }
    return LITRYN_OK;
}

static bool only_group_child(const tree_stage *t, size_t at)
{
    const litryn_publishing_node *n = t->nodes + at;
    return n->parent != SIZE_MAX && t->nodes[n->parent].kind == LITRYN_PUBLISHING_NODE_GROUP &&
           n->parent + 1 == at && n->end == t->nodes[n->parent].end;
}

/* LITRYN_PUBLISHING_TREE_COPY: the shape's or image's whole declaration (its command, options and
 * any body, a path's segments or a boolean's shapes), moved as a move by (dx, dy) would move it
 * (tree_moved_bytes), inserted after it on a line of its own, at its indentation when nothing
 * else precedes it on its line. */
static litryn_result tree_copy(tree_stage *t, const litryn_publishing_tree_request *q)
{
    size_t at = 0;
    TRY(q->count == 1 ? tree_node_named(t, q->ids[0], &at)
                      : tree_refuse(t, LITRYN_PUBLISHING_TREE_EMPTY));
    const litryn_publishing_node *node = t->nodes + at;
    const litryn_authored_origin declaration = node->declaration;
    if (node->kind != LITRYN_PUBLISHING_NODE_GRAPHIC && node->kind != LITRYN_PUBLISHING_NODE_IMAGE)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_NOT_SHARED);
    }
    if (declaration.source_entry)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_INCLUDED);
    }
    if (!declaration.length)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_DERIVED);
    }
    if (litryn_publish_effect_of(t->p, node)->arranged)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_COORDINATES);
    }
    /* A fitted or cropped picture's window stays with the original. Adding a child
     * inside it would change the bounds used to fit the original picture. */
    litryn_authored_origin after = declaration;
    if (node->kind == LITRYN_PUBLISHING_NODE_IMAGE && only_group_child(t, at))
    {
        const litryn_publishing_node *group = t->nodes + node->parent;
        const litryn_publishing_effect *effect = litryn_publish_effect_of(t->p, group);
        if (effect->fit != LITRYN_PUBLISHING_FIT_NONE || effect->clip_bounds)
        {
            if (group->generated || !group->declaration.length ||
                group->declaration.source_entry != declaration.source_entry)
            {
                return tree_refuse(t, LITRYN_PUBLISHING_TREE_DERIVED);
            }
            if (group->parent == SIZE_MAX && group->layer != LITRYN_PUBLISHING_LAYER_DEFAULT)
            {
                return tree_refuse(t, LITRYN_PUBLISHING_TREE_LAYERED);
            }
            if (effect->arranged)
            {
                return tree_refuse(t, LITRYN_PUBLISHING_TREE_COORDINATES);
            }
            after = group->declaration;
        }
    }
    const litryn_quantity dx = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = q->dx};
    const litryn_quantity dy = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = q->dy};
    if (!litryn_quantity_is_valid(dx) || !litryn_quantity_is_valid(dy) || q->dx.em.numerator ||
        q->dy.em.numerator)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_GEOMETRY);
    }
    size_t length = 0;
    size_t capacity = 0;
    char *moved = NULL;
    const litryn_quantity_length delta[2] = {q->dx, q->dy};
    copy_names names;
    TRY(copy_names_init(t, &names, node->owner));
    litryn_result r = LITRYN_OK;
    for (size_t k = at; r == LITRYN_OK && k < node->end; ++k)
    {
        r = t->nodes[k].id[0] && t->nodes[k].id_origin.length ? copy_name(t, &names, k) : LITRYN_OK;
    }
    r = r == LITRYN_OK ? tree_moved_bytes(t, at, delta, &names, &moved, &length, &capacity) : r;
    copy_names_destroy(t, &names);
    char *indent = NULL;
    size_t width = 0;
    bool blank = false;
    r = r == LITRYN_OK ? litryn_form_indent(t->p->source, t->p->revision, t->bytes.allocator,
                                            after.start, &indent, &width, &blank)
                       : r;
    const char *eol = litryn_form_line_ending(t->p->source, t->p->revision);
    litryn_vector placed;
    litryn_vector_init(&placed, t->bytes.allocator, 1, 1);
    r = r == LITRYN_OK ? litryn_form_put(&placed, eol, strlen(eol)) : r;
    r = r == LITRYN_OK && blank ? litryn_form_put(&placed, indent, width) : r;
    r = r == LITRYN_OK ? litryn_form_put(&placed, moved, length) : r;
    r = r == LITRYN_OK ? tree_edit(t, after.start + after.length, 0, placed.data, placed.length)
                       : r;
    litryn_vector_destroy(&placed);
    litryn_form_indent_release(t->bytes.allocator, indent, width);
    if (moved)
    {
        litryn_deallocate(t->bytes.allocator, moved, capacity, 1);
    }
    return r;
}

static bool tree_length_valid(litryn_quantity_length value)
{
    return litryn_quantity_is_valid(
               (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = value}) &&
           !value.em.numerator;
}

/* `shadow:` or `glow:` with one part changed (litryn_publishing_tree_field SHADOW and GLOW): the
 * parts as written, each kept in its own bytes, the changed one spelled anew or left out, in the
 * order paint, offset, blur, opacity; a paint alone is written alone, and no part at all is the
 * default paint. */
static litryn_result tree_shade(tree_stage *t, const litryn_publishing_node *node, unsigned which,
                                const litryn_publishing_tree_request *q, char *text, size_t size)
{
    const litryn_publishing_shade *s = &litryn_publish_effect_of(t->p, node)->shade[which];
    const litryn_authored_origin list = node->whole;
    const unsigned part = q->specified;
    if (part > 4 || (which == LITRYN_PUBLISHING_GLOW && part == 1))
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_GEOMETRY);
    }
    if (!s->present && q->clear)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_GEOMETRY); /* Nothing written to clear. */
    }
    char parts[4][288] = {{0}}; /* The longest, an offset: two 127-byte lengths and 19 more. */
    for (unsigned k = 0; s->present && k < 4; ++k)
    {
        /* The part's whole `key: value`, or a paint written alone. */
        const litryn_authored_origin at = s->record ? s->parts[k]
                                          : k       ? (litryn_authored_origin){0}
                                                    : s->value;
        if (!at.length)
        {
            continue;
        }
        if (at.length + 8 >= sizeof(parts[k]))
        {
            return LITRYN_ERROR_LIMIT;
        }
        const size_t prefix =
            s->record ? 0 : (size_t)snprintf(parts[k], sizeof(parts[k]), "paint: ");
        TRY(litryn_source_copy(t->p->source, t->revision, at.start, at.length, parts[k] + prefix));
        parts[k][prefix + at.length] = 0;
    }
    if (part == 4)
    {
        if (s->present)
        {
            return tree_refuse(t, LITRYN_PUBLISHING_TREE_GEOMETRY);
        }
    }
    else if (q->clear)
    {
        parts[part][0] = 0;
    }
    else
    {
        char a[128] = {0};
        char b[128] = {0};
        switch (part)
        {
            case 0:
            {
                const litryn_publishing_value *values = t->p->values.data;
                bool named = q->name[0] && litryn_color_release(q->name, NULL, NULL);
                /* Any colour by name, or a gradient for a blurred shade (a hard one has no
                 * pixels for it to span). */
                for (size_t k = 0; q->name[0] && !named && k < t->p->values.length; ++k)
                {
                    named = !strcmp(values[k].id, q->name) &&
                            (values[k].kind == LITRYN_PUBLISHING_VALUE_COLOR ||
                             (values[k].kind == LITRYN_PUBLISHING_VALUE_GRADIENT &&
                              !(s->present && s->hard)));
                }
                if (q->name[0] && !named)
                {
                    return tree_refuse(t, LITRYN_PUBLISHING_TREE_GEOMETRY);
                }
                if (q->name[0] && strlen(q->name) + 8 >= sizeof(parts[0]))
                {
                    return LITRYN_ERROR_LIMIT; /* As a part written longer than its record. */
                }
                if (q->name[0])
                {
                    snprintf(parts[0], sizeof(parts[0]), "paint: %s", q->name);
                }
                else
                {
                    char color[LITRYN_COLOR_SPELLED];
                    litryn_color_spell((litryn_u32)(q->rgb[0] << 16 | q->rgb[1] << 8 | q->rgb[2]),
                                       color);
                    snprintf(parts[0], sizeof(parts[0]), "paint: %s", color);
                }
                break;
            }
            case 1:
                if (!tree_length_valid(q->dx) || !tree_length_valid(q->dy))
                {
                    return tree_refuse(t, LITRYN_PUBLISHING_TREE_GEOMETRY);
                }
                TRY(tree_spell_length(t, q->dx, s->parts[1], list, a, sizeof(a)));
                TRY(tree_spell_length(t, q->dy, s->parts[1], list, b, sizeof(b)));
                snprintf(parts[1], sizeof(parts[1]), "offset: (x: %s, y: %s)", a, b);
                break;
            case 2: /* Zero too: a hard shade. */
                if (!tree_length_valid(q->width) || q->width.absolute.negative)
                {
                    return tree_refuse(t, LITRYN_PUBLISHING_TREE_GEOMETRY);
                }
                TRY(tree_spell_length(t, q->width, s->parts[2], list, a, sizeof(a)));
                snprintf(parts[2], sizeof(parts[2]), "blur: %s", a);
                break;
            default:
                if (!q->ratio[0].denominator ||
                    !litryn_publish_rational_within(q->ratio[0], 0, 1, 1, 1) ||
                    litryn_publish_exact_number(a, sizeof(a), q->ratio[0], "%", 100) < 0)
                {
                    return tree_refuse(t, LITRYN_PUBLISHING_TREE_GEOMETRY);
                }
                snprintf(parts[3], sizeof(parts[3]), "opacity: %s", a);
                break;
        }
    }
    unsigned written = 0;
    for (unsigned k = 0; k < 4; ++k)
    {
        written += parts[k][0] != 0;
    }
    if (!written)
    {
        snprintf(text, size, "%s", which == LITRYN_PUBLISHING_GLOW ? "white" : "black");
        return LITRYN_OK;
    }
    if (written == 1 && parts[0][0])
    {
        /* The paint's value, after its key as it is written. */
        const char *value = strchr(parts[0], ':') + 1;
        while (*value == ' ' || *value == '\t' || *value == '\n')
        {
            ++value;
        }
        snprintf(text, size, "%s", value);
        return LITRYN_OK;
    }
    size_t used = 0;
    text[used++] = '(';
    for (unsigned k = 0, n = 0; k < 4; ++k)
    {
        if (!parts[k][0])
        {
            continue;
        }
        const int w = snprintf(text + used, size - used, "%s%s", n++ ? ", " : "", parts[k]);
        if (w < 0 || (size_t)w >= size - used)
        {
            return LITRYN_ERROR_LIMIT;
        }
        used += (size_t)w;
    }
    if (used + 2 > size)
    {
        return LITRYN_ERROR_LIMIT;
    }
    text[used++] = ')';
    text[used] = 0;
    return LITRYN_OK;
}

/* An object option set or removed: tree_set_binding, but a new one on an image goes after its
 * subject, which stays first. */
static litryn_result object_binding(tree_stage *t, const litryn_publishing_node *node,
                                    litryn_authored_origin whole, litryn_authored_origin binding,
                                    const char *field, const char *text)
{
    if (node->kind != LITRYN_PUBLISHING_NODE_IMAGE || binding.length || !text ||
        node->object >= t->p->images.length)
    {
        return tree_set_binding(t, whole, binding, field, text);
    }
    const litryn_authored_origin file =
        ((const litryn_publishing_image *)t->p->images.data)[node->object].file;
    if (!file.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const bool compact = litryn_form_compact(t->p->source, t->revision, whole, t->compact);
    litryn_spelling added;
    litryn_spelling_init(&added, t->allocator);
    litryn_result r = litryn_spelling_add(&added, litryn_form_comma(compact));
    r = r == LITRYN_OK ? litryn_spelling_add(&added, field) : r;
    r = r == LITRYN_OK ? litryn_spelling_add(&added, litryn_form_colon(compact)) : r;
    r = r == LITRYN_OK ? litryn_spelling_add(&added, text) : r;
    if (r == LITRYN_OK)
    {
        r = tree_edit(t, file.start + file.length, 0, added.bytes, added.length);
    }
    litryn_spelling_destroy(&added);
    return r;
}

/* A node's options as its source writes them: its own list, or its `decorations:` entry's. */
static litryn_result node_options(const litryn_publishing *p, const litryn_publishing_node *node,
                                  litryn_authored_origin *options,
                                  const litryn_publishing_placement **placement)
{
    const litryn_publishing_placement *placed = NULL;
    if (node->kind == LITRYN_PUBLISHING_NODE_INSTANCE)
    {
        const litryn_publishing_placement *rows = p->placements.data;
        if (!rows || node->object >= p->placements.length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        placed = &rows[node->object];
    }
    *options = placed && !placed->use ? placed->options : node->whole;
    if (placement)
    {
        *placement = placed;
    }
    return LITRYN_OK;
}

litryn_result litryn_publishing_wrap_gap_text(const litryn_publishing *p, size_t at, char *out,
                                              size_t size)
{
    if (!p || at >= p->nodes.length || !out || !size)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_publishing_node *const node = (const litryn_publishing_node *)p->nodes.data + at;
    const litryn_publishing_wrap *const wrap = litryn_publish_wrap_of(p, node);
    const litryn_publishing_edges *const gap = &wrap->gap;
    out[0] = 0;
    if (!gap->set)
    {
        return LITRYN_OK;
    }
    litryn_authored_origin list;
    TRY(node_options(p, node, &list, NULL));
    const unsigned unit = wrap->gap_value.source_entry || list.source_entry
                              ? LITRYN_PUBLISHING_UNIT_PT
                              : litryn_form_unit(p->source, p->revision, wrap->gap_value, list);
    return litryn_publish_edges_text(gap, LITRYN_PUBLISHING_UNIT_DERIVED, unit, out, size);
}

litryn_result litryn_publish_edges_text(const litryn_publishing_edges *edges, unsigned asked,
                                        unsigned unit, char *out, size_t size)
{
    bool alike = edges->set == 0xfu;
    for (size_t e = 1; alike && e < 4; ++e)
    {
        alike = litryn_quantity_length_same(edges->v[e], edges->v[0]);
    }
    size_t used = 0;
    for (unsigned e = 0; e < (alike ? 1u : LITRYN_PUBLISHING_EDGE_COUNT); ++e)
    {
        if (!((edges->set >> e) & 1u))
        {
            continue;
        }
        char length[128];
        TRY(litryn_form_length(length, sizeof(length), edges->v[e], asked, unit));
        const int n = alike ? snprintf(out, size, "%s", length)
                            : snprintf(out + used, size - used, "%s%s: %s", used ? ", " : "(",
                                       litryn_publishing_edge_name(e), length);
        if (n < 0 || (size_t)n + 2 > size - used)
        {
            return LITRYN_ERROR_LIMIT;
        }
        used += (size_t)n;
    }
    if (!alike)
    {
        out[used] = ')';
        out[used + 1] = 0;
    }
    return LITRYN_OK;
}

static bool wrap_field(litryn_publishing_tree_field field)
{
    return field == LITRYN_PUBLISHING_TREE_FIELD_WRAP ||
           field == LITRYN_PUBLISHING_TREE_FIELD_WRAP_GAP ||
           field == LITRYN_PUBLISHING_TREE_FIELD_WRAP_SIDE;
}

/* A page object's or a decoration's text wrap, written as an object's in text is
 * (litryn_object_options_plan). A decoration named bare, `folio`, becomes a call as it gains one,
 * `\\folio(wrap: bounds)`. */
static litryn_result tree_wrap(tree_stage *t, const litryn_publishing_node *node,
                               const litryn_publishing_tree_request *q)
{
    const bool gap = q->field == LITRYN_PUBLISHING_TREE_FIELD_WRAP_GAP;
    const bool side = q->field == LITRYN_PUBLISHING_TREE_FIELD_WRAP_SIDE;
    if (node->kind != LITRYN_PUBLISHING_NODE_GROUP && node->kind != LITRYN_PUBLISHING_NODE_IMAGE &&
        node->kind != LITRYN_PUBLISHING_NODE_GRAPHIC &&
        node->kind != LITRYN_PUBLISHING_NODE_INSTANCE)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_NOT_SHARED);
    }
    if (q->specified > (gap ? LITRYN_PUBLISHING_EDGE_COUNT : 0u))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const char *const name = gap ? "wrap-gap" : side ? "wrap-side" : "wrap";
    const char *const value = q->clear ? "" : q->name;
    const litryn_publishing_placement *placed;
    litryn_authored_origin before;
    TRY(node_options(t->p, node, &before, &placed));
    if (placed && !litryn_authored_handle_is_valid(placed->call))
    {
        const litryn_authored_origin at = placed->artwork_origin;
        if (!*value || !strcmp(value, "none") || q->specified)
        {
            return *value && q->specified ? tree_refuse(t, LITRYN_PUBLISHING_TREE_EFFECT)
                                          : LITRYN_OK;
        }
        const char *const pieces[] = {"(", name, litryn_form_colon(t->compact), value, ")"};
        litryn_spelling list;
        litryn_spelling_init(&list, t->allocator);
        litryn_result r = at.length ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
        for (size_t k = 0; r == LITRYN_OK && k < sizeof(pieces) / sizeof(*pieces); ++k)
        {
            r = litryn_spelling_add(&list, pieces[k]);
        }
        r = r == LITRYN_OK ? tree_edit(t, at.start, 0, "\\", 1) : r;
        r = r == LITRYN_OK ? tree_edit(t, at.start + at.length, 0, list.bytes, list.length) : r;
        litryn_spelling_destroy(&list);
        return r;
    }
    const litryn_publishing_wrap *const w = litryn_publish_wrap_of(t->p, node);
    const litryn_authored_origin written = gap ? w->gap_value : side ? w->side_value : w->value;
    if (written.length && !q->specified && litryn_publishing_reads_value(t->p, written))
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_RELATIONSHIP);
    }
    const litryn_option_change change = {
        .name = name,
        .part = q->specified ? litryn_publishing_edge_name(q->specified - 1) : NULL,
        .spelling = *value ? (const unsigned char *)value : NULL,
        .length = strlen(value)};
    const litryn_object_shown shown = {.styled = w->styled};
    const litryn_result r =
        object_options(t, placed ? placed->call : node->call, NULL, &change, 1, &shown);
    if (r == LITRYN_ERROR_RELATIONSHIP)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_RELATIONSHIP);
    }
    if (r == LITRYN_ERROR_INVALID_ARGUMENT)
    {
        /* A comment among the options the change takes out: before the last of them. */
        const litryn_authored_origin *const own[] = {&w->binding, &w->gap_binding,
                                                     &w->side_binding};
        before.length = 0;
        for (size_t k = 0; k < sizeof(own) / sizeof(*own); ++k)
        {
            const size_t end = own[k]->start + own[k]->length;
            before.length = own[k]->length && end - before.start > before.length
                                ? end - before.start
                                : before.length;
        }
        TRY(tree_no_comment(t, before));
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_VALUE_INVALID);
    }
    return r;
}

/* A line's option that says how it goes or where its label stands, or its label, or NULL. */
static const char *line_field(litryn_publishing_tree_field field)
{
    static const char *const names[] = {"route",      "turn-at",     "corner", "label-at",
                                        "label-side", "label-style", "label"};
    return field >= LITRYN_PUBLISHING_TREE_FIELD_ROUTE &&
                   field <= LITRYN_PUBLISHING_TREE_FIELD_LABEL
               ? names[field - LITRYN_PUBLISHING_TREE_FIELD_ROUTE]
               : NULL;
}

static litryn_result tree_line(tree_stage *t, const litryn_publishing_node *node, const char *name,
                               const char *value)
{
    const litryn_publishing_graphic *g =
        node->kind == LITRYN_PUBLISHING_NODE_GRAPHIC
            ? (const litryn_publishing_graphic *)t->p->graphics.data + node->object
            : NULL;
    if (!g || g->kind != LITRYN_PUBLISHING_LINE)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_NOT_SHARED);
    }
    const litryn_publishing_line_ends *const ends =
        g->ends ? (const litryn_publishing_line_ends *)t->p->line_ends.data + g->ends - 1 : NULL;
    litryn_authored_origin written = {0};
    TRY(litryn_semantic_option_origin(t->p->source, t->p->id, t->p->authored, node->call, name,
                                      &written));
    if (written.length && litryn_publishing_reads_value(t->p, written))
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_RELATIONSHIP);
    }
    const litryn_option_change change = {.name = name,
                                         .spelling = *value ? (const unsigned char *)value : NULL,
                                         .length = strlen(value)};
    const litryn_object_shown shown = {.routed = ends && ends->routed};
    const litryn_result r = object_options(t, node->call, NULL, &change, 1, &shown);
    return r == LITRYN_ERROR_INVALID_ARGUMENT ? tree_refuse(t, LITRYN_PUBLISHING_TREE_VALUE_INVALID)
           : r == LITRYN_ERROR_RELATIONSHIP   ? tree_refuse(t, LITRYN_PUBLISHING_TREE_RELATIONSHIP)
                                              : r;
}

/* The sizes a frame takes from its text, or the edge it grows from. */
static litryn_result tree_auto_size(tree_stage *t, const litryn_publishing_node *node,
                                    const litryn_publishing_tree_request *q)
{
    static const char *const sizes[] = {"none", "width", "height", "both"};
    const litryn_publishing_frame *f =
        node->kind == LITRYN_PUBLISHING_NODE_FRAME && node->object < t->p->source_frame_count
            ? (const litryn_publishing_frame *)t->p->frames.data + node->object
            : NULL;
    if (!f || node->generated)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_DERIVED);
    }
    if (f->area || f->shaped)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_RELATIONSHIP); /* Its page's box, its shape. */
    }
    const bool was_up = f->fit.grow == LITRYN_PUBLISHING_GROW_UP;
    unsigned taken = (f->fit.wide ? 1u : 0u) | (f->fit.grow ? 2u : 0u);
    bool up = was_up;
    if (q->field == LITRYN_PUBLISHING_TREE_FIELD_GROW)
    {
        up = !q->clear;
        if (!(taken & 2u) || (up && strcmp(q->name, "up")))
        {
            return tree_refuse(t, LITRYN_PUBLISHING_TREE_VALUE_INVALID);
        }
    }
    else
    {
        taken = 0;
        while (taken < 4 && strcmp(q->clear ? sizes[0] : q->name, sizes[taken]))
        {
            ++taken;
        }
        if (taken == 4)
        {
            return tree_refuse(t, LITRYN_PUBLISHING_TREE_VALUE_INVALID);
        }
        up = up && (taken & 2u);
    }
    litryn_option_change changes[4];
    char spelled[LITRYN_PUBLISHING_HEIGHT + 1][64];
    size_t count = 0;
    litryn_quantity_length values[LITRYN_PUBLISHING_HEIGHT + 1];
    memcpy(values, f->lengths, sizeof(values));
    for (unsigned i = LITRYN_PUBLISHING_Y; i <= LITRYN_PUBLISHING_HEIGHT; ++i)
    {
        const unsigned bit = i - LITRYN_PUBLISHING_Y; /* 1 its width, 2 its height. */
        const bool was = bit && ((bit == 1 ? f->fit.wide : f->fit.grow) != 0);
        if (bit ? was == ((taken & bit) != 0) : up == was_up)
        {
            continue;
        }
        const unsigned unit =
            litryn_form_unit_or(t->p->source, t->revision, f->origins[i], f->own_origin,
                                litryn_form_new_unit(LITRYN_FORM_DRAGGED));
        if (bit && was)
        {
            /* The first step that holds the text. */
            static const litryn_quantity_length none = {.absolute = {0, 1, false},
                                                        .em = {0, 1, false}};
            TRY(litryn_form_settle(LITRYN_FORM_REACHED, unit, &none, true, &values[i]));
        }
        else if (!bit)
        {
            /* Its bottom, written as its y where it grows up. */
            litryn_quantity edge;
            TRY(litryn_publish_exact_step(as_length(f->lengths[LITRYN_PUBLISHING_Y]),
                                          as_length(f->lengths[LITRYN_PUBLISHING_HEIGHT]),
                                          LITRYN_AUTHORED_OPERATOR_ADD, &edge));
            values[i] = up ? edge.as.length : values[i];
            TRY(litryn_form_settle(LITRYN_FORM_DRAGGED, unit, NULL, false, &values[i]));
        }
        if (litryn_publishing_reads_value(t->p, f->origins[i]))
        {
            return tree_refuse(t, LITRYN_PUBLISHING_TREE_RELATIONSHIP);
        }
        static const char *const names[] = {"x", "y", "width", "height"};
        const bool out = bit && !was;
        TRY(litryn_form_length(spelled[i], sizeof(spelled[i]), values[i], unit, unit));
        changes[count++] =
            (litryn_option_change){.name = names[i],
                                   .spelling = out ? NULL : (const unsigned char *)spelled[i],
                                   .length = out ? 0 : strlen(spelled[i]),
                                   .first = true};
    }
    if (up != was_up || (!(taken & 2u) && f->fit.grow_binding.length))
    {
        changes[count++] =
            (litryn_option_change){.name = "grow",
                                   .spelling = up ? (const unsigned char *)"up" : NULL,
                                   .length = up ? 2 : 0};
    }
    if (!count)
    {
        return LITRYN_OK;
    }
    litryn_vector text;
    litryn_source_edit edit = {0};
    TRY(litryn_vector_init(&text, t->bytes.allocator, 1, 1));
    litryn_result r =
        litryn_options_plan(t->bytes.allocator, t->p->source, t->p->id, t->revision, t->p->authored,
                            node->call, NULL, changes, count, &text, &edit, t->compact);
    r = r == LITRYN_OK
            ? tree_edit(t, edit.start, edit.delete_length, edit.insert, edit.insert_length)
        : r == LITRYN_ERROR_RELATIONSHIP ? tree_refuse(t, LITRYN_PUBLISHING_TREE_RELATIONSHIP)
                                         : r;
    litryn_vector_destroy(&text);
    return r;
}

/* New options follow a positional subject. The field name is native vocabulary,
 * the value can be any length. */
static litryn_result tree_add_option(tree_stage *t, const litryn_publishing_node *node,
                                     const char *name, const char *value)
{
    const size_t length = strlen(value);
    if (length > SIZE_MAX - 16 - strlen(name))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    litryn_publishing_graphic_plan plan = {0};
    litryn_spelling bytes;
    litryn_spelling_init(&bytes, t->allocator);
    char *text = NULL;
    litryn_result r = litryn_spelling_extend(&bytes, length + 16 + strlen(name), &text);
    if (r == LITRYN_OK)
    {
        r = litryn_publish_option_add(t->p->source, t->revision, node->whole, name, value,
                                      t->compact, text, bytes.capacity, &plan);
    }
    if (r == LITRYN_OK)
    {
        const litryn_source_edit edit = plan.edits[0];
        r = tree_edit(t, edit.start, edit.delete_length, edit.insert, edit.insert_length);
    }
    litryn_spelling_destroy(&bytes);
    return r;
}

/* Replace the string alone, preserving the file, units, comments and other bindings.
 * Quoting an arbitrary caption can grow the spelling, including when it contains quotes. */
static litryn_result image_alt(tree_stage *t, const litryn_publishing_node *node,
                               const litryn_publishing_tree_request *q)
{
    if (node->kind != LITRYN_PUBLISHING_NODE_IMAGE || node->generated ||
        t->owners[node->owner].kind != LITRYN_PUBLISHING_OWNER_PAGE)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_DERIVED);
    }
    const litryn_publishing_image *image =
        (const litryn_publishing_image *)t->p->images.data + node->object;
    if (q->clear)
    {
        return tree_set_binding(t, node->whole, image->alt_binding, "alt", NULL);
    }
    if (image->alt_binding.length)
    {
        if (!image->alt_value.length || litryn_publishing_reads_value(t->p, image->alt_value))
        {
            return tree_refuse(t, LITRYN_PUBLISHING_TREE_RELATIONSHIP);
        }
        if (!strcmp((const char *)t->p->strings.data + image->alt, q->name))
        {
            return LITRYN_OK;
        }
    }
    litryn_spelling quoted;
    litryn_spelling_init(&quoted, t->allocator);
    litryn_result r = litryn_form_string(&quoted, q->name, strlen(q->name));
    if (r == LITRYN_OK)
    {
        r = image->alt_binding.length
                ? tree_edit(t, image->alt_value.start, image->alt_value.length, quoted.bytes,
                            quoted.length)
                : object_binding(t, node, node->whole, image->alt_binding, "alt", quoted.bytes);
    }
    litryn_spelling_destroy(&quoted);
    return r;
}

/* An object's own style, never a selector's. Replace only the authored name. On
 * insertion the frame id or the image's file stays first. */
static litryn_result tree_style(tree_stage *t, const litryn_publishing_node *node,
                                const litryn_publishing_tree_request *q)
{
    if (node->generated ||
        (node->kind != LITRYN_PUBLISHING_NODE_FRAME &&
         node->kind != LITRYN_PUBLISHING_NODE_GRAPHIC &&
         node->kind != LITRYN_PUBLISHING_NODE_IMAGE && node->kind != LITRYN_PUBLISHING_NODE_GROUP &&
         node->kind != LITRYN_PUBLISHING_NODE_INSTANCE))
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_DERIVED);
    }
    if (node->own_style && (!node->style_binding.length || !node->style_value.length))
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_DERIVED);
    }
    if (q->clear)
    {
        return tree_set_binding(t, node->whole, node->style_binding, "style", NULL);
    }
    const size_t named = find(&t->p->styles, q->name);
    if (!q->name[0] || strchr(q->name, '#') || named == SIZE_MAX)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_UNKNOWN);
    }
    if (node->own_style == named + 1)
    {
        return LITRYN_OK;
    }
    const size_t length = strlen(q->name);
    if (node->own_style)
    {
        TRY(tree_no_comment(t, node->style_value));
        return tree_edit(t, node->style_value.start, node->style_value.length, q->name, length);
    }
    if (node->kind == LITRYN_PUBLISHING_NODE_IMAGE)
    {
        return object_binding(t, node, node->whole, node->style_binding, "style", q->name);
    }
    return tree_add_option(t, node, "style", q->name);
}

/* Wrap node `at` in a new group with these options, in the coordinates it has now. */
static litryn_result tree_wrap_node(tree_stage *t, size_t at, const char *options)
{
    const litryn_publishing_node *node = t->nodes + at;
    if (node->depth + 1 >= LITRYN_PUBLISHING_GROUP_DEPTH)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_DEPTH);
    }
    const litryn_authored_origin whole = node->declaration;
    return tree_enclose(t, whole.start, whole.start + whole.length, options);
}

/* Object Properties writes ordinary group options. Preserve every existing pivot, including
 * an implicit (0,0) on a group already turned, skewed or scaled. A first turn or scale gets
 * an explicit center in this edit so later changes of the child's bounds never move it. */
static litryn_result tree_transform(tree_stage *t, size_t at, const litryn_publishing_node *node,
                                    litryn_authored_origin binding, const char *field,
                                    const char *value, bool needs_pivot)
{
    const litryn_publishing_node *leaf = t->nodes + at;
    const bool wrap = leaf == node;
    if (!value)
    {
        return binding.length ? tree_set_binding(t, node->whole, binding, field, NULL) : LITRYN_OK;
    }
    if (wrap && leaf->parent == SIZE_MAX && leaf->layer != LITRYN_PUBLISHING_LAYER_DEFAULT)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_LAYERED);
    }
    const litryn_publishing_effect *e = litryn_publish_effect_of(t->p, node);
    char options[720];
    const char *prefix = wrap ? field : "";
    const char *separator = wrap ? ": " : "";
    int length;
    if (needs_pivot && !e->has_origin && !e->has_rotate && !e->has_scale && !e->has_skew)
    {
        litryn_quantity_length center[2];
        if (litryn_publish_object_center(t->p, leaf, e, center) != LITRYN_OK)
        {
            return tree_refuse(t, LITRYN_PUBLISHING_TREE_GEOMETRY);
        }
        /* In the unit of what turns: the group's options, or the object's it is written round. */
        const litryn_authored_origin none = {0};
        char x[128];
        char y[128];
        TRY(tree_spell_length(t, center[0], none, node->whole, x, sizeof(x)));
        TRY(tree_spell_length(t, center[1], none, node->whole, y, sizeof(y)));
        length = snprintf(options, sizeof(options), "%s%s%s, origin: (x: %s, y: %s)", prefix,
                          separator, value, x, y);
    }
    else
    {
        length = snprintf(options, sizeof(options), "%s%s%s", prefix, separator, value);
    }
    if (length < 0 || (size_t)length >= sizeof(options))
    {
        return LITRYN_ERROR_LIMIT;
    }
    return wrap ? tree_wrap_node(t, at, options)
                : tree_set_binding(t, node->whole, binding, field, options);
}

/* One composition field of a visual object: its canonical spelling, or its removal. A value the
 * graph would refuse refuses here, so no plan commits source that cannot build. */
static litryn_result tree_set(tree_stage *t, size_t at, const litryn_publishing_tree_request *q)
{
    const litryn_publishing_node *node = t->nodes + at;
    const bool transform = q->action == LITRYN_PUBLISHING_TREE_TRANSFORM;
    if (transform)
    {
        if ((q->field != LITRYN_PUBLISHING_TREE_FIELD_ROTATION &&
             q->field != LITRYN_PUBLISHING_TREE_FIELD_SCALE &&
             q->field != LITRYN_PUBLISHING_TREE_FIELD_OPACITY &&
             q->field != LITRYN_PUBLISHING_TREE_FIELD_BLEND &&
             q->field != LITRYN_PUBLISHING_TREE_FIELD_FEATHER &&
             q->field != LITRYN_PUBLISHING_TREE_FIELD_SHADOW &&
             q->field != LITRYN_PUBLISHING_TREE_FIELD_GLOW) ||
            (node->kind != LITRYN_PUBLISHING_NODE_FRAME &&
             node->kind != LITRYN_PUBLISHING_NODE_GRAPHIC &&
             node->kind != LITRYN_PUBLISHING_NODE_IMAGE))
        {
            return tree_refuse(t, LITRYN_PUBLISHING_TREE_EFFECT);
        }
        if (node->generated || t->owners[node->owner].kind != LITRYN_PUBLISHING_OWNER_PAGE ||
            (node->kind == LITRYN_PUBLISHING_NODE_FRAME &&
             node->object >= t->p->source_frame_count))
        {
            return tree_refuse(t, LITRYN_PUBLISHING_TREE_DERIVED);
        }
        if (litryn_publish_effect_of(t->p, node)->arranged)
        {
            return tree_refuse(t, LITRYN_PUBLISHING_TREE_COORDINATES);
        }
        if (only_group_child(t, at))
        {
            node = t->nodes + node->parent;
        }
    }
    if (q->field == LITRYN_PUBLISHING_TREE_FIELD_ALT)
    {
        return image_alt(t, node, q);
    }
    if (q->field == LITRYN_PUBLISHING_TREE_FIELD_WRAP_IGNORE)
    {
        if (node->kind != LITRYN_PUBLISHING_NODE_FRAME || node->generated ||
            node->object >= t->p->source_frame_count)
        {
            return tree_refuse(t, LITRYN_PUBLISHING_TREE_DERIVED);
        }
        const litryn_publishing_frame *f =
            (const litryn_publishing_frame *)t->p->frames.data + node->object;
        if (f->generated || f->instance || f->node != at || f->own_origin.source_entry ||
            !f->own_origin.length || (f->wrap_ignore && !f->wrap_ignore_binding.length))
        {
            return tree_refuse(t, LITRYN_PUBLISHING_TREE_DERIVED);
        }
        if (q->clear)
        {
            return tree_set_binding(t, f->own_origin, f->wrap_ignore_binding, "wrap-ignore", NULL);
        }
        if (f->wrap_ignore)
        {
            return LITRYN_OK;
        }
        if (!f->wrap_ignore_binding.length)
        {
            return tree_add_option(t, node, "wrap-ignore", "true");
        }
        if (!f->wrap_ignore_value.length ||
            litryn_publishing_reads_value(t->p, f->wrap_ignore_value))
        {
            return tree_refuse(t, LITRYN_PUBLISHING_TREE_RELATIONSHIP);
        }
        TRY(tree_no_comment(t, f->wrap_ignore_value));
        return tree_edit(t, f->wrap_ignore_value.start, f->wrap_ignore_value.length, "true", 4);
    }
    if (q->field == LITRYN_PUBLISHING_TREE_FIELD_STYLE)
    {
        return tree_style(t, node, q);
    }
    if (q->field == LITRYN_PUBLISHING_TREE_FIELD_AUTO_SIZE ||
        q->field == LITRYN_PUBLISHING_TREE_FIELD_GROW)
    {
        return tree_auto_size(t, node, q);
    }
    if (wrap_field(q->field))
    {
        return tree_wrap(t, node, q);
    }
    if (line_field(q->field))
    {
        const bool label = q->field == LITRYN_PUBLISHING_TREE_FIELD_LABEL;
        return tree_line(t, node, line_field(q->field), q->clear ? "" : label ? "true" : q->name);
    }
    const litryn_publishing_effect *e = litryn_publish_effect_of(t->p, node);
    if (node->kind != LITRYN_PUBLISHING_NODE_GROUP && node->kind != LITRYN_PUBLISHING_NODE_FRAME &&
        node->kind != LITRYN_PUBLISHING_NODE_IMAGE && node->kind != LITRYN_PUBLISHING_NODE_GRAPHIC)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_NOT_GROUP);
    }
    /* A leaf places and paints; transform, clip, mask and opacity are a group's (LANGUAGE
     * §5). TRANSFORM supplies the missing group in the same plan. */
    if (!transform && node->kind != LITRYN_PUBLISHING_NODE_GROUP)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_NOT_GROUP);
    }
    if (!q->clear)
    {
        /* What the request spells must be a value: a zero denominator is no number. */
        const bool lengths = q->field == LITRYN_PUBLISHING_TREE_FIELD_POSITION ||
                             q->field == LITRYN_PUBLISHING_TREE_FIELD_ORIGIN ||
                             (q->field == LITRYN_PUBLISHING_TREE_FIELD_CLIP && !q->name[0]);
        const bool ratios = q->field == LITRYN_PUBLISHING_TREE_FIELD_ROTATION ||
                            q->field == LITRYN_PUBLISHING_TREE_FIELD_SCALE ||
                            q->field == LITRYN_PUBLISHING_TREE_FIELD_SKEW ||
                            q->field == LITRYN_PUBLISHING_TREE_FIELD_OPACITY;
        if ((lengths && (!tree_length_valid(q->dx) || !tree_length_valid(q->dy))) ||
            ((q->field == LITRYN_PUBLISHING_TREE_FIELD_BOX ||
              (q->field == LITRYN_PUBLISHING_TREE_FIELD_CLIP && !q->name[0])) &&
             (!tree_length_valid(q->width) || !tree_length_valid(q->height))) ||
            (ratios &&
             (!q->ratio[0].denominator || ((q->field == LITRYN_PUBLISHING_TREE_FIELD_SCALE ||
                                            q->field == LITRYN_PUBLISHING_TREE_FIELD_SKEW) &&
                                           !q->ratio[1].denominator))))
        {
            return tree_refuse(t, LITRYN_PUBLISHING_TREE_GEOMETRY);
        }
    }
    /* A matrix stands instead of the named operations, so it has to go before they can be set. */
    if (e->has_matrix && !q->clear &&
        (q->field == LITRYN_PUBLISHING_TREE_FIELD_POSITION ||
         q->field == LITRYN_PUBLISHING_TREE_FIELD_ROTATION ||
         q->field == LITRYN_PUBLISHING_TREE_FIELD_SCALE ||
         q->field == LITRYN_PUBLISHING_TREE_FIELD_SKEW ||
         q->field == LITRYN_PUBLISHING_TREE_FIELD_ORIGIN))
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_COORDINATES);
    }
    if (q->field == LITRYN_PUBLISHING_TREE_FIELD_MATRIX)
    {
        return q->clear ? tree_set_binding(t, node->whole, e->matrix_binding, "matrix", NULL)
                        : tree_refuse(t, LITRYN_PUBLISHING_TREE_GEOMETRY);
    }
    char text[640] = {0};
    bool remove_field = q->clear;
    const char *value = text; /* The value written: `text`, or a clip's or mask's name whole. */
    char a[128];
    char b[128];
    const litryn_quantity_rational *r = q->ratio;
    litryn_authored_origin binding = {0};
    const char *field = NULL;
    switch (q->field)
    {
        case LITRYN_PUBLISHING_TREE_FIELD_POSITION:
            if (q->clear)
            {
                return tree_set_position(t, node, NULL, NULL);
            }
            TRY(tree_spell_length(t, q->dx, e->x_binding, node->whole, a, sizeof(a)));
            TRY(tree_spell_length(t, q->dy, e->y_binding, node->whole, b, sizeof(b)));
            return tree_set_position(t, node, a, b);
        case LITRYN_PUBLISHING_TREE_FIELD_ORIGIN:
            field = "origin";
            binding = e->origin_binding;
            if (!q->clear)
            {
                TRY(tree_spell_length(t, q->dx, binding, node->whole, a, sizeof(a)));
                TRY(tree_spell_length(t, q->dy, binding, node->whole, b, sizeof(b)));
                snprintf(text, sizeof(text), "(x: %s, y: %s)", a, b);
            }
            break;
        case LITRYN_PUBLISHING_TREE_FIELD_ROTATION:
            /* The request carries the source's turn: counter-clockwise degrees (LANGUAGE). */
            field = "rotation";
            binding = e->rotate_binding;
            if (!q->clear)
            {
                litryn_quantity_rational magnitude = r[0];
                magnitude.negative = false;
                if (!litryn_publish_rational_within(magnitude, 0, 1, 360, 1) ||
                    litryn_publish_exact_number(text, sizeof(text), r[0], "deg", 1) < 0)
                {
                    return tree_refuse(t, LITRYN_PUBLISHING_TREE_GEOMETRY);
                }
            }
            break;
        case LITRYN_PUBLISHING_TREE_FIELD_SKEW:
            field = "skew";
            binding = e->skew_binding;
            if (!q->clear)
            {
                for (size_t axis = 0; axis < 2; ++axis)
                {
                    litryn_quantity_rational magnitude = r[axis];
                    magnitude.negative = false;
                    if (!litryn_publish_rational_within(magnitude, 0, 1, 90, 1) ||
                        magnitude.numerator / magnitude.denominator >= 90)
                    {
                        return tree_refuse(t, LITRYN_PUBLISHING_TREE_GEOMETRY);
                    }
                }
                if (litryn_publish_exact_number(a, sizeof(a), r[0], "deg", 1) < 0 ||
                    litryn_publish_exact_number(b, sizeof(b), r[1], "deg", 1) < 0)
                {
                    return tree_refuse(t, LITRYN_PUBLISHING_TREE_GEOMETRY);
                }
                if (r[1].numerator)
                {
                    snprintf(text, sizeof(text), "(x: %s, y: %s)", a, b);
                }
                else
                {
                    snprintf(text, sizeof(text), "%s", a);
                }
            }
            break;
        case LITRYN_PUBLISHING_TREE_FIELD_SCALE:
            field = "scale";
            binding = e->scale_binding;
            if (!q->clear)
            {
                litryn_quantity_rational x = r[0];
                litryn_quantity_rational y = r[1];
                x.negative = y.negative = false;
                if (!litryn_publish_rational_within(x, 1, 100, 100, 1) ||
                    !litryn_publish_rational_within(y, 1, 100, 100, 1) ||
                    litryn_publish_exact_number(a, sizeof(a), r[0], "%", 100) < 0 ||
                    litryn_publish_exact_number(b, sizeof(b), r[1], "%", 100) < 0)
                {
                    return tree_refuse(t, LITRYN_PUBLISHING_TREE_GEOMETRY);
                }
                if (!strcmp(a, b))
                {
                    snprintf(text, sizeof(text), "%s", a);
                }
                else
                {
                    snprintf(text, sizeof(text), "(x: %s, y: %s)", a, b);
                }
            }
            break;
        case LITRYN_PUBLISHING_TREE_FIELD_OPACITY:
            field = "opacity";
            binding = e->opacity_binding;
            if (!q->clear && (!litryn_publish_rational_within(r[0], 0, 1, 1, 1) ||
                              litryn_publish_exact_number(text, sizeof(text), r[0], "%", 100) < 0))
            {
                return tree_refuse(t, LITRYN_PUBLISHING_TREE_GEOMETRY);
            }
            break;
        case LITRYN_PUBLISHING_TREE_FIELD_CLIP:
            field = "clip";
            binding = e->clip_binding;
            if (q->clear)
            {
                break;
            }
            if (!strcmp(q->name, "bounds"))
            {
                /* The group's own box, which it must have. */
                if (!e->has_box)
                {
                    return tree_refuse(t, LITRYN_PUBLISHING_TREE_EFFECT);
                }
                snprintf(text, sizeof(text), "bounds");
            }
            else if (!strcmp(q->name, "outline"))
            {
                /* Its children's combined outline: the build says when they have none. */
                snprintf(text, sizeof(text), "outline");
            }
            else if (q->name[0])
            {
                if (litryn_publish_shape_named(t->p, q->name) == SIZE_MAX)
                {
                    return tree_refuse(t, LITRYN_PUBLISHING_TREE_UNKNOWN);
                }
                value = q->name;
            }
            else
            {
                char rect[4][128];
                const litryn_quantity_length box[4] = {q->dx, q->dy, q->width, q->height};
                for (size_t i = 0; i < 4; ++i)
                {
                    if (i >= 2 && (box[i].absolute.negative || !box[i].absolute.numerator))
                    {
                        return tree_refuse(t, LITRYN_PUBLISHING_TREE_GEOMETRY);
                    }
                    TRY(tree_spell_length(t, box[i], e->clip_binding, node->whole, rect[i],
                                          sizeof(rect[i])));
                }
                snprintf(text, sizeof(text), "\\rectangle(x: %s, y: %s, width: %s, height: %s)",
                         rect[0], rect[1], rect[2], rect[3]);
            }
            break;
        case LITRYN_PUBLISHING_TREE_FIELD_MASK:
            field = "mask";
            binding = e->mask_binding;
            if (!q->clear)
            {
                const size_t art = litryn_publish_artwork_named(t->p, q->name);
                if (art == SIZE_MAX)
                {
                    return tree_refuse(t, LITRYN_PUBLISHING_TREE_UNKNOWN);
                }
                if (t->owners[node->owner].kind == LITRYN_PUBLISHING_OWNER_ARTWORK &&
                    (art == node->owner ||
                     litryn_publish_artwork_reaches(t->p, art, node->owner, 0)))
                {
                    return tree_refuse(t, LITRYN_PUBLISHING_TREE_CYCLE);
                }
                value = q->name;
            }
            break;
        case LITRYN_PUBLISHING_TREE_FIELD_BOX:
            if (q->clear)
            {
                /* What needs the box goes with it. */
                const litryn_authored_origin gone[5] = {
                    e->width_binding, e->height_binding, e->fit_binding, e->content_align_binding,
                    e->clip_bounds ? e->clip_binding : (litryn_authored_origin){0}};
                return tree_remove_bindings(t, gone, 5);
            }
            if (q->width.absolute.negative || !q->width.absolute.numerator ||
                q->height.absolute.negative || !q->height.absolute.numerator)
            {
                return tree_refuse(t, LITRYN_PUBLISHING_TREE_GEOMETRY);
            }
            TRY(tree_spell_length(t, q->width, e->width_binding, node->whole, a, sizeof(a)));
            TRY(tree_spell_length(t, q->height, e->height_binding, node->whole, b, sizeof(b)));
            if (!e->width_binding.length && !e->height_binding.length)
            {
                snprintf(text, sizeof(text), "%s, height: %s", a, b);
                return tree_set_binding(t, node->whole, e->width_binding, "width", text);
            }
            TRY(tree_set_binding(t, node->whole, e->width_binding, "width", a));
            return tree_set_binding(t, node->whole, e->height_binding, "height", b);
        case LITRYN_PUBLISHING_TREE_FIELD_FIT:
            if (q->clear)
            {
                /* Content-align places only what fitting scales. */
                const litryn_authored_origin gone[2] = {e->fit_binding, e->content_align_binding};
                return tree_remove_bindings(t, gone, 2);
            }
            if (!e->has_box || (strcmp(q->name, "contain") && strcmp(q->name, "cover") &&
                                strcmp(q->name, "stretch")))
            {
                return tree_refuse(t, !e->has_box ? LITRYN_PUBLISHING_TREE_EFFECT
                                                  : LITRYN_PUBLISHING_TREE_GEOMETRY);
            }
            field = "fit";
            binding = e->fit_binding;
            snprintf(text, sizeof(text), "%s", q->name);
            break;
        case LITRYN_PUBLISHING_TREE_FIELD_CONTENT_ALIGN:
        {
            field = "content-align";
            binding = e->content_align_binding;
            if (q->clear)
            {
                break;
            }
            if (litryn_publish_place_named(q->name) == 9)
            {
                return tree_refuse(t, LITRYN_PUBLISHING_TREE_GEOMETRY);
            }
            if (e->fit == LITRYN_PUBLISHING_FIT_NONE && !e->arrange)
            {
                return tree_refuse(t, LITRYN_PUBLISHING_TREE_EFFECT);
            }
            snprintf(text, sizeof(text), "%s", q->name);
            break;
        }
        case LITRYN_PUBLISHING_TREE_FIELD_ARRANGE:
        case LITRYN_PUBLISHING_TREE_FIELD_COLUMNS:
        case LITRYN_PUBLISHING_TREE_FIELD_ROWS:
        case LITRYN_PUBLISHING_TREE_FIELD_GAP:
            return tree_set_arrange(t, node, q);
        case LITRYN_PUBLISHING_TREE_FIELD_BLEND:
        {
            field = "blend";
            binding = e->blend_binding;
            if (q->clear)
            {
                break;
            }
            bool known = false;
            for (unsigned k = 0; k < LITRYN_PUBLISHING_BLEND_COUNT; ++k)
            {
                known = known || !strcmp(q->name, litryn_publish_litryn_publishing_blend_name(k));
            }
            if (!known)
            {
                return tree_refuse(t, LITRYN_PUBLISHING_TREE_GEOMETRY);
            }
            snprintf(text, sizeof(text), "%s", q->name);
            break;
        }
        case LITRYN_PUBLISHING_TREE_FIELD_SHADOW:
        case LITRYN_PUBLISHING_TREE_FIELD_GLOW:
        {
            /* One part, merged: the option itself goes only when `specified` is 4. */
            const unsigned which = q->field == LITRYN_PUBLISHING_TREE_FIELD_GLOW
                                       ? LITRYN_PUBLISHING_GLOW
                                       : LITRYN_PUBLISHING_SHADOW;
            field = which == LITRYN_PUBLISHING_GLOW ? "glow" : "shadow";
            binding = e->shade[which].binding;
            if (q->clear && q->specified == 4)
            {
                break;
            }
            TRY(tree_shade(t, node, which, q, text, sizeof(text)));
            remove_field = false; /* Removing one part rewrites the remaining effect. */
            break;
        }
        case LITRYN_PUBLISHING_TREE_FIELD_FEATHER:
            /* A positive length in `width`. */
            field = "feather";
            binding = e->feather_binding;
            if (q->clear)
            {
                break;
            }
            if (!tree_length_valid(q->width) || q->width.absolute.negative ||
                !q->width.absolute.numerator)
            {
                return tree_refuse(t, LITRYN_PUBLISHING_TREE_GEOMETRY);
            }
            TRY(tree_spell_length(t, q->width, binding, node->whole, text, sizeof(text)));
            break;
        default:
            return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (transform)
    {
        const bool pivot = q->field == LITRYN_PUBLISHING_TREE_FIELD_ROTATION ||
                           q->field == LITRYN_PUBLISHING_TREE_FIELD_SCALE;
        return tree_transform(t, at, node, binding, field, remove_field ? NULL : value, pivot);
    }
    return tree_set_binding(t, node->whole, binding, field, remove_field ? NULL : value);
}

/* The group a crop or fit may edit in place: its own transform at most a translation, no mask, and
 * no clip but its box; anything else stays exactly as it is around a new group. */
static bool image_group_editable(const litryn_publishing_effect *e)
{
    return !e->has_rotate && !e->has_scale && !e->has_skew && !e->has_origin && !e->has_matrix &&
           e->mask == SIZE_MAX && !e->mask_id[0] && !e->mask_inline &&
           ((e->clip == SIZE_MAX && !e->clip_id[0]) || e->clip_bounds);
}

litryn_result litryn_publishing_image_frame_get(const litryn_publishing *p, size_t image,
                                                litryn_publishing_image_frame *out)
{
    if (!p || !out || image >= p->images.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_publishing_image *row = (const litryn_publishing_image *)p->images.data + image;
    const litryn_publishing_node *nodes = p->nodes.data;
    if (row->node >= p->nodes.length || row->resource >= p->resources.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_publishing_node *leaf = nodes + row->node;
    litryn_publishing_image_frame frame = {.parent = SIZE_MAX, .group = SIZE_MAX};
    if (leaf->parent != SIZE_MAX && leaf->parent + 1 == row->node &&
        nodes[leaf->parent].end == row->node + 1 &&
        nodes[leaf->parent].kind == LITRYN_PUBLISHING_NODE_GROUP)
    {
        frame.parent = leaf->parent;
        if (image_group_editable(litryn_publish_effect_of(p, &nodes[leaf->parent])))
        {
            frame.group = leaf->parent;
        }
    }
    litryn_quantity_length size[2];
    TRY(litryn_publishing_image_size(
        row, (const litryn_publishing_resource *)p->resources.data + row->resource, size));
    frame.placed[0] = row->lengths[0];
    frame.placed[1] = row->lengths[1];
    frame.placed[2] = size[0];
    frame.placed[3] = size[1];
    const litryn_publishing_effect *e =
        frame.group == SIZE_MAX ? NULL : litryn_publish_effect_of(p, &nodes[frame.group]);
    if (e && e->fit != LITRYN_PUBLISHING_FIT_NONE)
    {
        /* Where the fit puts it: scale times the rectangle, then the offset, exactly. */
        for (size_t axis = 0; axis < 2; ++axis)
        {
            const litryn_quantity scale = {.kind = LITRYN_QUANTITY_SCALAR,
                                           .as.scalar = e->fit_scale[axis]};
            litryn_quantity start;
            litryn_quantity extent;
            TRY(litryn_publish_exact_step(as_length(row->lengths[axis]), scale,
                                          LITRYN_AUTHORED_OPERATOR_MULTIPLY, &start));
            TRY(litryn_publish_exact_step(start, as_length(e->fit_offset[axis]),
                                          LITRYN_AUTHORED_OPERATOR_ADD, &start));
            TRY(litryn_publish_exact_step(as_length(size[axis]), scale,
                                          LITRYN_AUTHORED_OPERATOR_MULTIPLY, &extent));
            frame.placed[axis] = start.as.length;
            frame.placed[axis + 2] = extent.as.length;
        }
    }
    memcpy(frame.window, frame.placed, sizeof(frame.window));
    if (e && e->has_box)
    {
        frame.window[0] = frame.window[1] =
            (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
        frame.window[2] = e->box[0];
        frame.window[3] = e->box[1];
    }
    *out = frame;
    return LITRYN_OK;
}

/* The image a tool acts on: a source image this revision placed, whose own placement no shared
 * value or artwork input gives. */
static litryn_result tree_image(tree_stage *t, const litryn_publishing_tree_request *q, size_t *row,
                                litryn_publishing_image_frame *frame)
{
    if (q->count != 1)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_EMPTY);
    }
    size_t at;
    TRY(tree_node_named(t, q->ids[0], &at));
    const litryn_publishing_node *node = t->nodes + at;
    if (node->kind != LITRYN_PUBLISHING_NODE_IMAGE)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_NOT_SHARED);
    }
    if (node->object >= t->p->source_image_count)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_DERIVED);
    }
    *row = node->object;
    return litryn_publishing_image_frame_get(t->p, node->object, frame);
}

/* The image's own x, y and width, replacing what is written (a height gives way to the width),
 * or x and y alone when `width` is NULL. */
static litryn_result tree_image_place(tree_stage *t, const litryn_publishing_image *row,
                                      const litryn_quantity_length place[2],
                                      const litryn_quantity_length *width)
{
    char text[3][128];
    for (size_t axis = 0; axis < 2; ++axis)
    {
        if (litryn_publish_lengths_equal(place[axis], row->lengths[axis]))
        {
            continue;
        }
        TRY(tree_spell_length(t, place[axis], row->origins[axis], row->whole, text[axis],
                              sizeof(text[axis])));
        if (litryn_publishing_reads_value(t->p, row->bindings[axis]))
        {
            return tree_refuse(t, LITRYN_PUBLISHING_TREE_RELATIONSHIP);
        }
        TRY(tree_no_comment(t, row->origins[axis]));
        TRY(tree_edit(t, row->origins[axis].start, row->origins[axis].length, text[axis],
                      strlen(text[axis])));
    }
    if (!width)
    {
        return LITRYN_OK;
    }
    if (width->absolute.negative || !width->absolute.numerator)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_GEOMETRY);
    }
    TRY(tree_spell_length(t, *width, row->origins[2], row->whole, text[2], sizeof(text[2])));
    if (row->specified == LITRYN_PUBLISHING_IMAGE_WIDTH_SET)
    {
        if (litryn_publish_lengths_equal(*width, row->lengths[2]))
        {
            return LITRYN_OK;
        }
        if (litryn_publishing_reads_value(t->p, row->bindings[2]))
        {
            return tree_refuse(t, LITRYN_PUBLISHING_TREE_RELATIONSHIP);
        }
        TRY(tree_no_comment(t, row->origins[2]));
        return tree_edit(t, row->origins[2].start, row->origins[2].length, text[2],
                         strlen(text[2]));
    }
    if (row->specified == LITRYN_PUBLISHING_IMAGE_HEIGHT_SET)
    {
        return tree_set_binding(t, row->whole, row->bindings[3], "width", text[2]);
    }
    /* After y, which every image writes. */
    const bool compact = litryn_form_compact(t->p->source, t->revision, row->whole, t->compact);
    char spelled[160];
    const int n = snprintf(spelled, sizeof(spelled), "%swidth%s%s", litryn_form_comma(compact),
                           litryn_form_colon(compact), text[2]);
    if (n < 0 || (size_t)n >= sizeof(spelled))
    {
        return LITRYN_ERROR_LIMIT;
    }
    return tree_edit(t, row->bindings[1].start + row->bindings[1].length, 0, spelled, (size_t)n);
}

/* A group's fields for a tool, as one plan: each written one replaced or removed where it stands.
 * The new ones go together into the first replaced binding, `x: 2in, clip: bounds`, or in place of
 * the first removed one, or else first in its list, so no two edits share a place. `values` is
 * parallel to `names`; NULL removes. */
static litryn_result tree_group_fields(tree_stage *t, const litryn_publishing_node *group,
                                       const char *const *names,
                                       const litryn_authored_origin *bindings,
                                       const char *const *values, size_t count);

/* ARRANGE, COLUMNS, ROWS and GAP (LANGUAGE §5): one edit of the group's options. */
static litryn_result tree_set_arrange(tree_stage *t, const litryn_publishing_node *node,
                                      const litryn_publishing_tree_request *q)
{
    const litryn_publishing_effect *e = litryn_publish_effect_of(t->p, node);
    const char *names[4] = {"arrange", "columns", "rows", "gap"};
    const litryn_authored_origin bindings[4] = {e->arrange_binding, e->columns_binding,
                                                e->rows_binding, e->gap_binding};
    /* Unchanged unless said: the written spellings stand. */
    const char *values[4] = {"", "", "", ""};
    char count[32];
    char gap[128];
    const bool grid = e->arrange == LITRYN_PUBLISHING_ARRANGE_GRID;
    switch (q->field)
    {
        case LITRYN_PUBLISHING_TREE_FIELD_ARRANGE:
            if (q->clear)
            {
                return tree_remove_bindings(t, bindings, 4);
            }
            if (strcmp(q->name, "row") && strcmp(q->name, "column") && strcmp(q->name, "grid"))
            {
                return tree_refuse(t, LITRYN_PUBLISHING_TREE_GEOMETRY);
            }
            values[0] = q->name;
            if (strcmp(q->name, "grid"))
            {
                values[1] = values[2] = NULL;
            }
            else if (!grid || !e->arrange_count)
            {
                values[1] = "2";
                values[2] = NULL;
            }
            break;
        case LITRYN_PUBLISHING_TREE_FIELD_COLUMNS:
        case LITRYN_PUBLISHING_TREE_FIELD_ROWS:
        {
            const litryn_quantity_rational r = q->ratio[0];
            if (!grid || q->clear)
            {
                return tree_refuse(t, LITRYN_PUBLISHING_TREE_EFFECT);
            }
            if (r.negative || r.denominator != 1 || !r.numerator || r.numerator > 65535)
            {
                return tree_refuse(t, LITRYN_PUBLISHING_TREE_GEOMETRY);
            }
            snprintf(count, sizeof(count), "%llu", (unsigned long long)r.numerator);
            const bool rows = q->field == LITRYN_PUBLISHING_TREE_FIELD_ROWS;
            values[rows ? 2 : 1] = count;
            values[rows ? 1 : 2] = NULL;
            break;
        }
        default:
            if (!e->arrange)
            {
                return tree_refuse(t, LITRYN_PUBLISHING_TREE_EFFECT);
            }
            if (q->clear || !q->width.absolute.numerator)
            {
                values[3] = NULL;
                break;
            }
            if (q->width.absolute.negative)
            {
                return tree_refuse(t, LITRYN_PUBLISHING_TREE_GEOMETRY);
            }
            TRY(tree_spell_length(t, q->width, e->gap_binding, node->whole, gap, sizeof(gap)));
            values[3] = gap;
            break;
    }
    /* Only what changes: an empty spelling keeps the field as written. */
    const char *changed_names[4];
    litryn_authored_origin changed_bindings[4];
    const char *changed_values[4];
    size_t changed = 0;
    for (size_t k = 0; k < 4; ++k)
    {
        if (values[k] && !values[k][0])
        {
            continue;
        }
        if (!values[k] && !bindings[k].length)
        {
            continue;
        }
        changed_names[changed] = names[k];
        changed_bindings[changed] = bindings[k];
        changed_values[changed++] = values[k];
    }
    return tree_group_fields(t, node, changed_names, changed_bindings, changed_values, changed);
}

static litryn_result tree_group_fields(tree_stage *t, const litryn_publishing_node *group,
                                       const char *const *names,
                                       const litryn_authored_origin *bindings,
                                       const char *const *values, size_t count)
{
    /* A group placed by `area:` has its page's box: no x, y, width or height beside it. */
    for (size_t i = 0; litryn_publish_effect_of(t->p, group)->area && i < count; ++i)
    {
        if (values[i] && (!strcmp(names[i], "x") || !strcmp(names[i], "y") ||
                          !strcmp(names[i], "width") || !strcmp(names[i], "height")))
        {
            return tree_refuse(t, LITRYN_PUBLISHING_TREE_RELATIONSHIP);
        }
    }
    /* The new fields, `a: 1, b: 2`, the first without its name. */
    char added[1024] = {0};
    size_t used = 0;
    const char *first = NULL;
    for (size_t i = 0; i < count; ++i)
    {
        if (!values[i] || bindings[i].length)
        {
            continue;
        }
        const int n =
            first ? snprintf(added + used, sizeof(added) - used, ", %s: %s", names[i], values[i])
                  : snprintf(added, sizeof(added), "%s", values[i]);
        if (n < 0 || (size_t)n >= sizeof(added) - used)
        {
            return LITRYN_ERROR_LIMIT;
        }
        first = first ? first : names[i];
        used += (size_t)n;
    }
    size_t carrier = count;
    for (size_t i = 0; first && carrier == count && i < count; ++i)
    {
        carrier = values[i] && bindings[i].length ? i : carrier;
    }
    for (size_t i = 0; first && carrier == count && i < count; ++i)
    {
        carrier = !values[i] && bindings[i].length ? i : carrier;
    }
    litryn_authored_origin gone[8] = {{0}};
    size_t removed = 0;
    for (size_t i = 0; i < count; ++i)
    {
        if (!bindings[i].length)
        {
            continue;
        }
        if (i == carrier)
        {
            char joined[1200];
            const int n =
                values[i] ? snprintf(joined, sizeof(joined), "%s, %s: %s", values[i], first, added)
                          : snprintf(joined, sizeof(joined), "%s", added);
            if (n < 0 || (size_t)n >= sizeof(joined))
            {
                return LITRYN_ERROR_LIMIT;
            }
            TRY(tree_set_binding(t, group->whole, bindings[i], values[i] ? names[i] : first,
                                 joined));
        }
        else if (values[i])
        {
            TRY(tree_set_binding(t, group->whole, bindings[i], names[i], values[i]));
        }
        else if (removed < 8)
        {
            gone[removed++] = bindings[i];
        }
    }
    TRY(tree_remove_bindings(t, gone, removed));
    return first && carrier == count
               ? tree_set_binding(t, group->whole, (litryn_authored_origin){0}, first, added)
               : LITRYN_OK;
}

/* A crop's lengths as its group and its image write them (litryn_form_settle): the window's where
 * the group stands (one made anew: where the image does), in that call's unit, then the image's
 * inside it, x, y and width. What the change left in place, the image behind a moved edge or the
 * window round a moved image, stays there exactly. */
static litryn_result tree_settle_crop(tree_stage *t, const litryn_publishing_image *image,
                                      const litryn_publishing_image_frame *frame,
                                      const litryn_publishing_tree_request *q,
                                      litryn_quantity_length window[4],
                                      litryn_quantity_length place[3])
{
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    const litryn_quantity_length asked[4] = {q->dx, q->dy, q->width, q->height};
    litryn_quantity_length start[4] = {zero, zero, zero, zero}; /* Of the crop's coordinates. */
    litryn_authored_origin was[4] = {{0}};
    litryn_authored_origin list = image->whole;
    if (frame->group != SIZE_MAX)
    {
        const litryn_publishing_effect *e = litryn_publish_effect_of(t->p, &t->nodes[frame->group]);
        list = t->nodes[frame->group].whole;
        was[0] = e->x_binding;
        was[1] = e->y_binding;
        was[2] = e->width_binding;
        was[3] = e->height_binding;
        start[0] = e->has_translate ? e->translate[0] : zero;
        start[1] = e->has_translate ? e->translate[1] : zero;
    }
    litryn_quantity_length before[4];
    litryn_form_box how = {.given = t->given};
    for (size_t k = 0; k < 4; ++k)
    {
        TRY(add_lengths(t, start[k], frame->window[k], &before[k]));
        TRY(add_lengths(t, start[k], asked[k], &window[k]));
        how.before[k] = &before[k];
        how.units[k] = litryn_form_unit(t->p->source, t->revision, was[k], list);
    }
    TRY(litryn_form_settle_box(&how, window));
    for (size_t k = 0; k < 4; ++k)
    {
        TRY(add_lengths(t, window[k], negated(start[k]), &window[k]));
    }
    for (size_t k = 0; k < 3; ++k)
    {
        const bool stands = litryn_publish_lengths_equal(q->placed[k], frame->placed[k]);
        const litryn_quantity_length corner = k == 2 ? zero : stands ? window[k] : asked[k];
        TRY(add_lengths(t, q->placed[k], negated(corner), &place[k]));
        if (stands)
        {
            continue;
        }
        litryn_quantity_length had;
        TRY(add_lengths(t, frame->placed[k], negated(k == 2 ? zero : frame->window[k]), &had));
        const unsigned unit =
            litryn_form_unit(t->p->source, t->revision, image->origins[k], image->whole);
        TRY(litryn_form_settle(t->given, unit, &had, k == 2, &place[k]));
    }
    return LITRYN_OK;
}

/* The group of a crop or fit: `group`, edited in place, or else a new group wrapping image node
 * `leaf`. Its box is window[2..3]; its x and y move by window[0..1] (a new group's are those).
 * `clip`, when given, is written; `fit` is written with `align` (NULL: the default, centre), or
 * with NULL both are removed. */
static litryn_result tree_image_group(tree_stage *t, size_t group,
                                      const litryn_quantity_length window[4], const char *clip,
                                      const char *fit, const char *align, size_t leaf)
{
    char text[4][128];
    const litryn_authored_origin none = {0};
    const litryn_authored_origin list = t->nodes[group == SIZE_MAX ? leaf : group].whole;
    for (size_t i = 0; group == SIZE_MAX && i < 4; ++i)
    {
        TRY(tree_spell_length(t, window[i], none, list, text[i], sizeof(text[i])));
    }
    if (group == SIZE_MAX)
    {
        char options[800];
        int n = snprintf(options, sizeof(options),
                         t->compact ? "x:%s,y:%s,width:%s,height:%s"
                                    : "x: %s, y: %s, width: %s, "
                                      "height: %s",
                         text[0], text[1], text[2], text[3]);
        static const char *const names[3] = {"fit", "content-align", "clip"};
        const char *values[3] = {fit, fit ? align : NULL, clip};
        for (size_t i = 0; i < 3 && n >= 0 && (size_t)n < sizeof(options); ++i)
        {
            if (values[i])
            {
                n += snprintf(options + n, sizeof(options) - (size_t)n,
                              t->compact ? ",%s:%s" : ", %s: %s", names[i], values[i]);
            }
        }
        if (n < 0 || (size_t)n >= sizeof(options))
        {
            return LITRYN_ERROR_LIMIT;
        }
        return tree_wrap_node(t, leaf, options);
    }
    const litryn_publishing_node *node = t->nodes + group;
    const litryn_publishing_effect *e = litryn_publish_effect_of(t->p, node);
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    const char *names[8];
    litryn_authored_origin bindings[8];
    const char *values[8];
    size_t count = 0;
    char moved[2][128];
    for (size_t axis = 0; axis < 2; ++axis)
    {
        /* A coordinate the window keeps stays exactly as written, shared value and all. */
        if (!window[axis].absolute.numerator)
        {
            continue;
        }
        litryn_quantity_length sum;
        TRY(add_lengths(t, e->has_translate ? e->translate[axis] : zero, window[axis], &sum));
        names[count] = axis ? "y" : "x";
        bindings[count] = axis ? e->y_binding : e->x_binding;
        TRY(tree_spell_length(t, sum, bindings[count], list, moved[axis], sizeof(moved[axis])));
        values[count++] = moved[axis];
    }
    for (size_t axis = 0; axis < 2; ++axis)
    {
        if (!e->has_box || !litryn_publish_lengths_equal(e->box[axis], window[axis + 2]))
        {
            names[count] = axis ? "height" : "width";
            bindings[count] = axis ? e->height_binding : e->width_binding;
            TRY(tree_spell_length(t, window[axis + 2], bindings[count], list, text[axis + 2],
                                  sizeof(text[axis + 2])));
            values[count++] = text[axis + 2];
        }
    }
    names[count] = "fit";
    bindings[count] = e->fit_binding;
    values[count++] = fit;
    names[count] = "content-align";
    bindings[count] = e->content_align_binding;
    values[count++] = fit ? align : NULL;
    if (clip && !e->clip_bounds)
    {
        names[count] = "clip";
        bindings[count] = e->clip_binding;
        values[count++] = clip;
    }
    return tree_group_fields(t, node, names, bindings, values, count);
}

/* Fit once: the fit of the image's group, a proportional one, written as the image's own x, y and
 * width in the group's coordinates; the group keeps its box and clip and loses its fit. */
static litryn_result tree_image_fit_once(tree_stage *t, const litryn_publishing_tree_request *q)
{
    size_t row;
    litryn_publishing_image_frame frame;
    TRY(tree_image(t, q, &row, &frame));
    const litryn_publishing_effect *e =
        frame.parent == SIZE_MAX ? NULL : litryn_publish_effect_of(t->p, &t->nodes[frame.parent]);
    if (!e || (e->fit != LITRYN_PUBLISHING_FIT_CONTAIN && e->fit != LITRYN_PUBLISHING_FIT_COVER))
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_NO_FIT);
    }
    const litryn_publishing_image *image = (const litryn_publishing_image *)t->p->images.data + row;
    litryn_quantity_length place[2];
    litryn_quantity_length size[2];
    TRY(litryn_publishing_image_size(
        image, (const litryn_publishing_resource *)t->p->resources.data + image->resource, size));
    litryn_quantity_length width;
    for (size_t axis = 0; axis < 2; ++axis)
    {
        const litryn_quantity scale = {.kind = LITRYN_QUANTITY_SCALAR,
                                       .as.scalar = e->fit_scale[axis]};
        litryn_quantity start;
        litryn_quantity extent;
        if (litryn_publish_exact_step(as_length(image->lengths[axis]), scale,
                                      LITRYN_AUTHORED_OPERATOR_MULTIPLY, &start) != LITRYN_OK ||
            litryn_publish_exact_step(start, as_length(e->fit_offset[axis]),
                                      LITRYN_AUTHORED_OPERATOR_ADD, &start) != LITRYN_OK ||
            litryn_publish_exact_step(as_length(size[axis]), scale,
                                      LITRYN_AUTHORED_OPERATOR_MULTIPLY, &extent) != LITRYN_OK)
        {
            return tree_refuse(t, LITRYN_PUBLISHING_TREE_GEOMETRY);
        }
        place[axis] = start.as.length;
        if (!axis)
        {
            width = extent.as.length;
        }
    }
    TRY(tree_image_place(t, image, place, &width));
    const litryn_authored_origin gone[2] = {e->fit_binding, e->content_align_binding};
    return tree_remove_bindings(t, gone, 2);
}

/* Crop: the window is the group's box with clip: bounds, and the image sits in it at `placed`,
 * both in crop space. The group is the image's own when it may be edited in place, its x and y
 * moving with the window's corner; otherwise a new group wraps the image. Neither keeps a fit. */
static litryn_result tree_image_crop(tree_stage *t, const litryn_publishing_tree_request *q)
{
    size_t row;
    litryn_publishing_image_frame frame;
    TRY(tree_image(t, q, &row, &frame));
    const litryn_quantity_length window[4] = {q->dx, q->dy, q->width, q->height};
    for (size_t i = 0; i < 4; ++i)
    {
        if (!tree_length_valid(window[i]) || (i < 3 && !tree_length_valid(q->placed[i])) ||
            (i >= 2 && (window[i].absolute.negative || !window[i].absolute.numerator)))
        {
            return tree_refuse(t, LITRYN_PUBLISHING_TREE_GEOMETRY);
        }
    }
    const litryn_publishing_image *image = (const litryn_publishing_image *)t->p->images.data + row;
    /* A stretch has no proportional placement to keep: one length would undo it. */
    if (frame.group != SIZE_MAX && litryn_publish_effect_of(t->p, &t->nodes[frame.group])->fit ==
                                       LITRYN_PUBLISHING_FIT_STRETCH)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_NO_FIT);
    }
    /* A fitted group above would fit the new window and placement again with the rest, so what
     * the crop shows could not be kept (as reparenting into one refuses). */
    const size_t inside = frame.group != SIZE_MAX ? frame.group : image->node;
    for (size_t up = t->nodes[inside].parent; up != SIZE_MAX; up = t->nodes[up].parent)
    {
        if (litryn_publish_effect_of(t->p, &t->nodes[up])->fit != LITRYN_PUBLISHING_FIT_NONE)
        {
            return tree_refuse(t, LITRYN_PUBLISHING_TREE_COORDINATES);
        }
    }
    litryn_quantity_length settled[4];
    litryn_quantity_length place[3]; /* The image relative to the window's corner, and its width. */
    TRY(tree_settle_crop(t, image, &frame, q, settled, place));
    TRY(tree_image_place(t, image, place, &place[2]));
    return tree_image_group(t, frame.group, settled, "bounds", NULL, NULL, image->node);
}

/* FIT: the fit and content-align of the image's group, or neither. A group with no box takes the
 * image's rectangle as its box, x and y moving to its corner and the image to 0, 0, so nothing
 * moves; where the group may not be edited so, a new group wraps the image. */
static litryn_result tree_image_fit(tree_stage *t, const litryn_publishing_tree_request *q)
{
    size_t row;
    litryn_publishing_image_frame frame;
    TRY(tree_image(t, q, &row, &frame));
    const litryn_publishing_node *parent =
        frame.parent == SIZE_MAX ? NULL : t->nodes + frame.parent;
    if (q->clear)
    {
        if (!parent)
        {
            return LITRYN_OK; /* Nothing fits it. */
        }
        const litryn_authored_origin gone[2] = {
            litryn_publish_effect_of(t->p, parent)->fit_binding,
            litryn_publish_effect_of(t->p, parent)->content_align_binding};
        return tree_remove_bindings(t, gone, 2);
    }
    if ((strcmp(q->name, "contain") && strcmp(q->name, "cover") && strcmp(q->name, "stretch")) ||
        q->content_align > 8)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_GEOMETRY);
    }
    const char *align = q->content_align == 4 ? NULL : litryn_publish_place_word(q->content_align);
    if (parent && litryn_publish_effect_of(t->p, parent)->has_box)
    {
        /* Only what differs: an equal fit is no edit. */
        const litryn_publishing_effect *e = litryn_publish_effect_of(t->p, parent);
        const litryn_publishing_image_fit wanted =
            !strcmp(q->name, "contain") ? LITRYN_PUBLISHING_FIT_CONTAIN
            : !strcmp(q->name, "cover") ? LITRYN_PUBLISHING_FIT_COVER
                                        : LITRYN_PUBLISHING_FIT_STRETCH;
        const unsigned held = e->fit == LITRYN_PUBLISHING_FIT_NONE ? 4u : e->content_align;
        const char *names[2];
        litryn_authored_origin bindings[2];
        const char *values[2];
        size_t count = 0;
        if (e->fit != wanted)
        {
            names[count] = "fit";
            bindings[count] = e->fit_binding;
            values[count++] = q->name;
        }
        if (held != q->content_align)
        {
            names[count] = "content-align";
            bindings[count] = e->content_align_binding;
            values[count++] = align;
        }
        return tree_group_fields(t, parent, names, bindings, values, count);
    }
    const litryn_publishing_image *image = (const litryn_publishing_image *)t->p->images.data + row;
    const litryn_quantity_length origin[2] = {{.absolute = {0, 1, false}, .em = {0, 1, false}},
                                              {.absolute = {0, 1, false}, .em = {0, 1, false}}};
    TRY(tree_image_place(t, image, origin, NULL));
    return tree_image_group(t, frame.group, frame.placed, NULL, q->name, align, image->node);
}

/* Exact decimal of a grid-multiple Q31.32 coordinate, in inches. */
static litryn_result grid_decimal(int64_t value, char *out, size_t size)
{
    const uint64_t magnitude = value < 0 ? UINT64_C(0) - (uint64_t)value : (uint64_t)value;
    const uint64_t whole = magnitude >> 32;
    uint64_t rest = magnitude & 0xffffffffu;
    size_t used = 0;
    int n = snprintf(out, size, "%s%llu", value < 0 ? "-" : "", (unsigned long long)whole);
    if (n < 0 || (size_t)n >= size)
    {
        return LITRYN_ERROR_LIMIT;
    }
    used = (size_t)n;
    if (rest && used + 1 < size)
    {
        out[used++] = '.';
    }
    /* A power of two below 2^32 terminates within 32 decimal digits. */
    while (rest)
    {
        if (used + 3 >= size)
        {
            return LITRYN_ERROR_LIMIT;
        }
        rest *= 10;
        out[used++] = (char)('0' + (rest >> 32));
        rest &= 0xffffffffu;
    }
    n = snprintf(out + used, size - used, "in");
    return n < 0 || (size_t)n >= size - used ? LITRYN_ERROR_LIMIT : LITRYN_OK;
}

/* Convert to path: a declared boolean outline's derived rings become its `\\let` value as a
 * `\\path` of straight segments, its operands gone. It is the deliberate way to edit a result:
 * nothing else inverts one. An empty result has no path to write. */
static litryn_result tree_materialize(tree_stage *t, const litryn_publishing_tree_request *q)
{
    const litryn_publishing *p = t->p;
    const size_t at = litryn_publish_shape_named(p, q->ids[0]);
    if (at == SIZE_MAX)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_UNKNOWN);
    }
    const litryn_publishing_shape *shape = (const litryn_publishing_shape *)p->shapes.data + at;
    const size_t value = find(&p->values, shape->id);
    if (shape->imported)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_DERIVED); /* A library's: edit the library. */
    }
    if (shape->kind != LITRYN_PUBLISHING_SHAPE_COMBINE || value == SIZE_MAX)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_NOT_SHARED);
    }
    if (!shape->segment_count)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_GEOMETRY);
    }
    const litryn_authored_origin spelled =
        ((const litryn_publishing_value *)p->values.data)[value].spelled;
    TRY(tree_no_comment(t, spelled));
    const litryn_path_segment *rings =
        (const litryn_path_segment *)p->path_segments.data + shape->segments;
    litryn_vector text;
    TRY(litryn_vector_init(&text, t->bytes.allocator, 1, 1));
    litryn_result r = litryn_vector_append(&text, "\\path{", 6);
    for (size_t i = 0; r == LITRYN_OK && i < shape->segment_count; ++i)
    {
        char x[64];
        char y[64];
        char piece[160];
        const char *gap = i && !q->compact ? " " : "";
        int m;
        if (rings[i].verb == LITRYN_PATH_CLOSE)
        {
            m = snprintf(piece, sizeof(piece), "%s\\close", gap);
        }
        else
        {
            r = grid_decimal(rings[i].x[0], x, sizeof(x));
            r = r == LITRYN_OK ? grid_decimal(rings[i].y[0], y, sizeof(y)) : r;
            m = snprintf(piece, sizeof(piece),
                         q->compact ? "%s\\%s(x:%s,y:%s)" : "%s\\%s(x: %s, y: %s)", gap,
                         rings[i].verb == LITRYN_PATH_MOVE ? "move" : "to", x, y);
        }
        if (r == LITRYN_OK)
        {
            r = m < 0 || (size_t)m >= sizeof(piece) ? LITRYN_ERROR_LIMIT
                                                    : litryn_vector_append(&text, piece, (size_t)m);
        }
    }
    r = r == LITRYN_OK ? litryn_vector_append(&text, "}", 1) : r;
    if (r == LITRYN_OK)
    {
        r = tree_edit(t, spelled.start, spelled.length, text.data, text.length);
    }
    litryn_vector_destroy(&text);
    return r;
}

/* Remove the selected subtrees. A frame's predecessor outside the selection links on to the
 * next surviving frame of the thread, atomically, and story text stays in its story. */
static litryn_result tree_delete_marked(tree_stage *t, const litryn_publishing_tree_request *q,
                                        const size_t *selected, bool *removed_node);
static litryn_result tree_delete_threads(tree_stage *t, const bool *removed_node);

/* One flag per tree node, sized to this tree (DEVELOPMENT "No artificial limits"). */
static litryn_result tree_delete(tree_stage *t, const litryn_publishing_tree_request *q,
                                 const size_t *selected)
{
    const size_t count = t->p->nodes.length;
    if (!count)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_EMPTY);
    }
    bool *removed_node = NULL;
    TRY(litryn_allocate(t->allocator, count, 1, (void **)&removed_node));
    memset(removed_node, 0, count);
    const litryn_result r = tree_delete_marked(t, q, selected, removed_node);
    litryn_deallocate(t->allocator, removed_node, count, 1);
    return r;
}

static litryn_result tree_delete_marked(tree_stage *t, const litryn_publishing_tree_request *q,
                                        const size_t *selected, bool *removed_node)
{
    litryn_authored_origin gone;
    for (size_t s = 0; s < q->count; ++s)
    {
        for (size_t at = selected[s]; at < t->nodes[selected[s]].end; ++at)
        {
            removed_node[at] = true;
        }
    }
    /* A fitted group that would keep nothing to fit has no scale: it refuses. */
    for (size_t g = 0; g < t->p->nodes.length; ++g)
    {
        if (removed_node[g] ||
            litryn_publish_effect_of(t->p, &t->nodes[g])->fit == LITRYN_PUBLISHING_FIT_NONE)
        {
            continue;
        }
        bool kept = false;
        for (size_t at = g + 1; !kept && at < t->nodes[g].end; ++at)
        {
            kept = !removed_node[at] && t->nodes[at].kind != LITRYN_PUBLISHING_NODE_GROUP;
        }
        if (!kept)
        {
            return tree_refuse(t, LITRYN_PUBLISHING_TREE_EFFECT);
        }
    }
    TRY(tree_delete_threads(t, removed_node));
    TRY(tree_delete_ties(t, removed_node));
    for (size_t s = 0; s < q->count; ++s)
    {
        TRY(litryn_publish_removal(t->p->source, t->revision, t->nodes[selected[s]].declaration,
                                   &gone));
        TRY(tree_edit(t, gone.start, gone.length, NULL, 0));
    }
    return LITRYN_OK;
}

/* A story naming a removed frame keeps the rest of its `through:` list, in order, in whichever
 * file of a book declares it: another file's list joins the book transaction. */
static litryn_result tree_delete_threads(tree_stage *t, const bool *removed_node)
{
    const litryn_publishing_frame *frames = t->p->frames.data;
    const litryn_publishing_story *stories = t->p->stories.data;
    for (size_t i = 0; i < t->p->single_story_count; ++i)
    {
        bool touched = false;
        for (size_t at = stories[i].first_frame; at < t->p->source_frame_count;
             at = frames[at].own_next)
        {
            touched |= frames[at].node != SIZE_MAX && removed_node[frames[at].node];
        }
        if (!touched || !stories[i].through.length)
        {
            continue;
        }
        litryn_u64 revision = 0;
        const litryn_source *file = tree_file(t, stories[i].whole.source_entry, &revision);
        if (!file || stories[i].through.source_entry != stories[i].whole.source_entry)
        {
            return tree_refuse(t, LITRYN_PUBLISHING_TREE_INCLUDED);
        }
        const bool spaced = litryn_publish_list_spaced(file, revision, &stories[i]);
        char list[4096];
        size_t used = 0;
        size_t kept = 0;
        list[used++] = '[';
        for (size_t at = stories[i].first_frame; at < t->p->source_frame_count;
             at = frames[at].own_next)
        {
            if (frames[at].node != SIZE_MAX && removed_node[frames[at].node])
            {
                continue;
            }
            const int n = snprintf(list + used, sizeof(list) - used, "%s%s",
                                   used <= 1 ? ""
                                   : spaced  ? ", "
                                             : ",",
                                   frames[at].own_id);
            if (n < 0 || (size_t)n >= sizeof(list) - used - 1)
            {
                return LITRYN_ERROR_LIMIT;
            }
            used += (size_t)n;
            ++kept;
        }
        list[used++] = ']';
        /* One frame left stands alone, as the editor writes every one-item list (LANGUAGE
         * "Values"); none left is `[]`. */
        if (kept == 1)
        {
            memmove(list, list + 1, used - 2);
            used -= 2;
        }
        TRY(tree_no_comment(t, stories[i].through));
        TRY(tree_edit_origin(t, stories[i].through, list, used));
    }
    return LITRYN_OK;
}

/* The mask tool (LANGUAGE §10): a group takes `mask:`; a leaf its group's when that group holds
 * it alone, else a new group wrapping it. Clear removes the mask from the group so found. */
static litryn_result tree_mask(tree_stage *t, const litryn_publishing_tree_request *q)
{
    size_t at;
    TRY(q->count == 1 ? tree_node_named(t, q->ids[0], &at)
                      : tree_refuse(t, LITRYN_PUBLISHING_TREE_EMPTY));
    const litryn_publishing_node *node = t->nodes + at;
    litryn_publishing_tree_request set = *q;
    set.action = LITRYN_PUBLISHING_TREE_SET;
    set.field = LITRYN_PUBLISHING_TREE_FIELD_MASK;
    if (node->kind == LITRYN_PUBLISHING_NODE_GROUP)
    {
        return tree_set(t, at, &set);
    }
    const bool leaf = node->kind == LITRYN_PUBLISHING_NODE_FRAME ||
                      node->kind == LITRYN_PUBLISHING_NODE_TEXT ||
                      node->kind == LITRYN_PUBLISHING_NODE_IMAGE ||
                      node->kind == LITRYN_PUBLISHING_NODE_GRAPHIC ||
                      node->kind == LITRYN_PUBLISHING_NODE_INSTANCE;
    if (!leaf)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_NOT_GROUP);
    }
    const size_t parent = node->parent;
    const bool alone = only_group_child(t, at);
    if (q->clear)
    {
        return alone && litryn_publish_effect_of(t->p, &t->nodes[parent])->mask_binding.length
                   ? tree_set(t, parent, &set)
                   : tree_refuse(t, LITRYN_PUBLISHING_TREE_NOT_GROUP);
    }
    if (alone)
    {
        return tree_set(t, parent, &set);
    }
    const size_t art = litryn_publish_artwork_named(t->p, q->name);
    if (art == SIZE_MAX)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_UNKNOWN);
    }
    if (t->owners[node->owner].kind == LITRYN_PUBLISHING_OWNER_ARTWORK &&
        (art == node->owner || litryn_publish_artwork_reaches(t->p, art, node->owner, 0)))
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_CYCLE);
    }
    /* `layer:` belongs on a page's top-level child: written on this leaf, a group around it would
     * nest it. */
    if (parent == SIZE_MAX && node->layer != LITRYN_PUBLISHING_LAYER_DEFAULT)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_LAYERED);
    }
    litryn_spelling options;
    litryn_spelling_init(&options, t->bytes.allocator);
    litryn_result r = litryn_spelling_add(&options, "mask: ");
    r = r == LITRYN_OK ? litryn_spelling_add(&options, q->name) : r;
    r = r == LITRYN_OK ? tree_wrap_node(t, at, options.bytes) : r;
    litryn_spelling_destroy(&options);
    return r;
}

/* Whether node row `k` of an owner's range is its own content: not a decoration (its owner's
 * `decorations:` entry) nor a spread's children over its page. */
static bool copy_content(const tree_stage *t, size_t k)
{
    if (t->nodes[k].kind != LITRYN_PUBLISHING_NODE_INSTANCE)
    {
        return true;
    }
    const litryn_publishing_placement *row =
        (const litryn_publishing_placement *)t->p->placements.data + t->nodes[k].object;
    return row->use && !row->spread && litryn_authored_handle_is_valid(row->call);
}

static size_t copy_layer(const tree_stage *t, size_t k)
{
    return t->nodes[k].layer == LITRYN_PUBLISHING_LAYER_DEFAULT ? t->p->default_layer
                                                                : t->nodes[k].layer;
}

/* Whether an artwork's `bytes` call a declared command: a Lua command may read what only repeated
 * text has (`doc.page_number()`), which a page's own text may not, and nothing here can tell. A
 * built-in, an artwork, a value or an outline is safe. */
static bool copy_calls_command(const tree_stage *t, const char *bytes, size_t length)
{
    for (size_t i = 0; i + 1 < length; ++i)
    {
        if (bytes[i] != '\\' || !((bytes[i + 1] >= 'a' && bytes[i + 1] <= 'z') ||
                                  (bytes[i + 1] >= 'A' && bytes[i + 1] <= 'Z')))
        {
            i += bytes[i] == '\\'; /* An escape, `\\{`, is one character. */
            continue;
        }
        size_t n = 0;
        for (size_t k = i + 1; k < length; ++k)
        {
            const char b = bytes[k];
            if (!((b >= 'a' && b <= 'z') || (b >= 'A' && b <= 'Z') || (b >= '0' && b <= '9') ||
                  b == '_' || b == '-'))
            {
                break;
            }
            ++n;
        }
        while (n && bytes[i + n] == '-')
        {
            --n;
        }
        /* The name whole, however long; without memory to read it, a call not known safe. */
        litryn_spelling name;
        litryn_spelling_init(&name, t->bytes.allocator);
        const bool unknown = litryn_spelling_append(&name, bytes + i + 1, n) != LITRYN_OK ||
                             (!built_in_command(name.bytes) &&
                              litryn_publish_artwork_named(t->p, name.bytes) == SIZE_MAX &&
                              find(&t->p->values, name.bytes) == SIZE_MAX &&
                              litryn_publish_outline_value(t->p, name.bytes) == SIZE_MAX);
        litryn_spelling_destroy(&name);
        if (unknown)
        {
            return true;
        }
        i += n;
    }
    return false;
}

/* Whether `bytes` call `\\body`, which only an artwork's own text may. */
static bool copy_calls_body(const char *bytes, size_t length)
{
    static const char name[] = "\\body";
    const size_t n = sizeof(name) - 1;
    for (size_t i = 0; i + n <= length; ++i)
    {
        if (!memcmp(bytes + i, name, n))
        {
            const char next = i + n < length ? bytes[i + n] : 0;
            if (!((next >= 'a' && next <= 'z') || (next >= 'A' && next <= 'Z') ||
                  (next >= '0' && next <= '9') || next == '_' || next == '-'))
            {
                return true;
            }
        }
    }
    return false;
}

/* The source page's top-level content (`from`'s range) copied into the designed page `to`. A
 * child of layer L goes before `to`'s first own top-level content of a later layer (`front`:
 * of layer L or later, where a decoration painted), or else last in its body, so the page's
 * children keep the declared layer order. Frames shown by a story join the end of its route. */
static litryn_result copy_children(tree_stage *t, copy_names *c, size_t from, size_t to, bool front)
{
    const litryn_publishing *p = t->p;
    const litryn_publishing_owner *source = t->owners + from;
    const litryn_publishing_owner *target = t->owners + to;
    const litryn_publishing_frame *frames = p->frames.data;
    const char *eol = litryn_form_line_ending(p->source, p->revision);
    /* Names first, so each record spells them all. */
    for (size_t k = source->first; k < source->end; ++k)
    {
        const litryn_publishing_node *node = t->nodes + k;
        if (node->parent == SIZE_MAX && !copy_content(t, k))
        {
            continue;
        }
        if (node->id[0] && !node->id_origin.length)
        {
            return tree_refuse(t, LITRYN_PUBLISHING_TREE_NOT_COPYABLE);
        }
        if (node->id[0])
        {
            TRY(copy_name(t, c, k));
        }
    }
    /* The end of the target's body takes every child no sibling precedes, as one record. */
    char *indent = NULL;
    size_t width = 0;
    bool blank = false;
    TRY(litryn_form_indent(p->source, p->revision, t->bytes.allocator,
                           target->body.length > 2 ? target->body.start + target->body.length - 1
                                                   : target->declaration.start,
                           &indent, &width, &blank));
    /* A child's indentation: the body's and two spaces, or two spaces alone. */
    const char *const child = blank ? indent : indent + width;
    const litryn_quantity_length still[2] = {{.absolute = {0, 1, false}, .em = {0, 1, false}},
                                             {.absolute = {0, 1, false}, .em = {0, 1, false}}};
    litryn_vector last;
    litryn_vector_init(&last, t->bytes.allocator, 1, 1);
    litryn_result r = LITRYN_OK;
    for (size_t k = source->first; r == LITRYN_OK && k < source->end; k = t->nodes[k].end)
    {
        if (!copy_content(t, k))
        {
            continue;
        }
        for (size_t f = k; f < t->nodes[k].end; ++f)
        {
            const litryn_publishing_node *node = t->nodes + f;
            if (node->kind != LITRYN_PUBLISHING_NODE_FRAME ||
                node->object >= p->source_frame_count || !frames[node->object].listed.length)
            {
                continue;
            }
            /* A story's frame: its copy continues the story, after the route's last frame. */
            const litryn_publishing_story *story =
                (const litryn_publishing_story *)p->stories.data + frames[node->object].story;
            unsigned char closing = 0;
            /* A frame named alone gains brackets around it and its copy. */
            const bool bare =
                !litryn_publish_list_bracketed(p->source, t->revision, story->through);
            r = story->through.length > 1 || (bare && story->through.length)
                    ? litryn_source_copy(p->source, t->revision,
                                         story->through.start + story->through.length - 1, 1,
                                         &closing)
                    : tree_refuse(t, LITRYN_PUBLISHING_TREE_NOT_COPYABLE);
            /* An artwork's own story stays with the artwork. */
            if (r == LITRYN_OK &&
                ((!bare && closing != ']') || source->kind != LITRYN_PUBLISHING_OWNER_PAGE))
            {
                r = tree_refuse(t, LITRYN_PUBLISHING_TREE_NOT_COPYABLE);
            }
            if (r == LITRYN_OK && bare)
            {
                r = tree_edit(t, story->through.start, 0, "[", 1);
            }
            litryn_spelling joined;
            litryn_spelling_init(&joined, t->bytes.allocator);
            const char *named = c->names[f - c->first];
            r = r == LITRYN_OK
                    ? litryn_spelling_add(
                          &joined,
                          litryn_publish_list_spaced(p->source, t->revision, story) ? ", " : ",")
                    : r;
            r = r == LITRYN_OK ? litryn_spelling_add(&joined, named ? named : "") : r;
            r = r == LITRYN_OK && bare ? litryn_spelling_add(&joined, "]") : r;
            if (r == LITRYN_OK)
            {
                r = tree_edit(t, story->through.start + story->through.length - (bare ? 0 : 1), 0,
                              joined.bytes, joined.length);
            }
            litryn_spelling_destroy(&joined);
        }
        char *record = NULL;
        size_t length = 0;
        size_t capacity = 0;
        r = r == LITRYN_OK ? tree_moved_bytes(t, k, still, c, &record, &length, &capacity) : r;
        if (r == LITRYN_OK &&
            (copy_calls_body(record, length) || (source->kind == LITRYN_PUBLISHING_OWNER_ARTWORK &&
                                                 copy_calls_command(t, record, length))))
        {
            r = tree_refuse(t, LITRYN_PUBLISHING_TREE_NOT_COPYABLE);
        }
        size_t before = SIZE_MAX;
        const size_t layer = copy_layer(t, k);
        for (size_t s = target->first; r == LITRYN_OK && s < target->end; s = t->nodes[s].end)
        {
            if (copy_content(t, s) && p->document_layers.length &&
                (front ? copy_layer(t, s) >= layer : copy_layer(t, s) > layer))
            {
                before = s;
                break;
            }
            if (copy_content(t, s) && !p->document_layers.length && front)
            {
                before = s;
                break;
            }
        }
        if (r == LITRYN_OK && before != SIZE_MAX)
        {
            /* Before that sibling, as a move places a node there. */
            const litryn_authored_origin place = t->nodes[before].declaration;
            char *at_indent = NULL;
            size_t at_width = 0;
            bool at_blank = false;
            r = litryn_form_indent(p->source, p->revision, t->bytes.allocator, place.start,
                                   &at_indent, &at_width, &at_blank);
            litryn_vector placed;
            litryn_vector_init(&placed, t->bytes.allocator, 1, 1);
            r = r == LITRYN_OK ? litryn_form_put(&placed, record, length) : r;
            r = r == LITRYN_OK
                    ? litryn_form_put(&placed, at_blank ? eol : " ", at_blank ? strlen(eol) : 1)
                    : r;
            r = r == LITRYN_OK && at_blank ? litryn_form_put(&placed, at_indent, at_width) : r;
            r = r == LITRYN_OK ? tree_edit(t, place.start, 0, placed.data, placed.length) : r;
            litryn_vector_destroy(&placed);
            litryn_form_indent_release(t->bytes.allocator, at_indent, at_width);
        }
        else if (r == LITRYN_OK)
        {
            if (last.length)
            {
                r = litryn_vector_append(&last, eol, strlen(eol));
                r = r == LITRYN_OK ? litryn_vector_append(&last, child, strlen(child)) : r;
            }
            r = r == LITRYN_OK ? litryn_vector_append(&last, record, length) : r;
        }
        if (record)
        {
            litryn_deallocate(t->bytes.allocator, record, capacity, 1);
        }
    }
    if (r == LITRYN_OK && last.length)
    {
        litryn_vector placed;
        litryn_vector_init(&placed, t->bytes.allocator, 1, 1);
        size_t start = 0;
        r = litryn_form_body_insertion(p->source, p->revision, p->allocator, target->declaration,
                                       target->body, last.data, last.length, false, &placed,
                                       &start);
        r = r == LITRYN_OK ? tree_edit(t, start, 0, placed.data, placed.length) : r;
        litryn_vector_destroy(&placed);
    }
    litryn_vector_destroy(&last);
    litryn_form_indent_release(t->bytes.allocator, indent, width);
    return r;
}

/* A designed page by id (`@pageN` without one): its row and tree owner. A generated or blank
 * page has no source to copy into. */
static litryn_result copy_page(tree_stage *t, const char *id, size_t *row, size_t *owner)
{
    *row = litryn_publish_page_index(t->p, id);
    if (*row == SIZE_MAX)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_UNKNOWN);
    }
    const litryn_publishing_page *page = litryn_publishing_page_definition_at(t->p, *row);
    if (page->sequence != SIZE_MAX || page->opening == LITRYN_PUBLISHING_PAGE_BLANK ||
        t->owners[page->owner].kind != LITRYN_PUBLISHING_OWNER_PAGE)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_DERIVED);
    }
    *owner = page->owner;
    return LITRYN_OK;
}

/* One end of a line as it is to be: tied to an object, by its tree row, or at a place. */
typedef struct wanted_end
{
    size_t object; /* SIZE_MAX for a place. */
    unsigned char point;
    const char *name; /* What the line calls the object. */
    int64_t place[2];
} wanted_end;

/* The object `spelled` names as a line's option does, `check` or `check.left`, its key a node's
 * (`#4.left`) where it has no name, standing in the tree of `owner` and not round `line`. */
static litryn_result wanted_object(tree_stage *t, const char *spelled, size_t owner, size_t line,
                                   wanted_end *out)
{
    const char *const dot = strrchr(spelled, '.');
    const unsigned place = dot ? litryn_publish_place_named(dot + 1) : 9;
    litryn_spelling key;
    litryn_spelling_init(&key, t->bytes.allocator);
    litryn_result r = litryn_spelling_append(
        &key, spelled, dot && place < 9 ? (size_t)(dot - spelled) : strlen(spelled));
    r = r == LITRYN_OK ? tree_node_named(t, key.bytes, &out->object) : r;
    litryn_spelling_destroy(&key);
    TRY(r);
    out->point = place < 9 ? (unsigned char)(place + 1) : 0;
    const litryn_publishing_node *n = t->nodes + out->object;
    const litryn_publishing_graphic *drawn =
        n->kind == LITRYN_PUBLISHING_NODE_GRAPHIC
            ? (const litryn_publishing_graphic *)t->p->graphics.data + n->object
            : NULL;
    if (n->owner != owner)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_CROSS_OWNER);
    }
    if (line != SIZE_MAX && line >= out->object && line < n->end)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_CYCLE);
    }
    return n->generated || !n->declaration.length ? tree_refuse(t, LITRYN_PUBLISHING_TREE_DERIVED)
           : drawn && drawn->kind == LITRYN_PUBLISHING_LINE
               ? tree_refuse(t, LITRYN_PUBLISHING_TREE_NOT_SHARED)
               : LITRYN_OK;
}

/* What a line calls its object: the object's own name, or one written on it now, its command's with
 * a number. */
static litryn_result wanted_name(tree_stage *t, copy_names *names, wanted_end *end)
{
    const litryn_publishing_node *n = t->nodes + end->object;
    const size_t row = end->object - names->first;
    end->name = n->id[0] ? n->id : names->names[row];
    if (end->name)
    {
        return LITRYN_OK;
    }
    const litryn_publishing_placement *placed =
        n->kind == LITRYN_PUBLISHING_NODE_INSTANCE
            ? (const litryn_publishing_placement *)t->p->placements.data + n->object
            : NULL;
    const litryn_publishing_graphic *drawn =
        n->kind == LITRYN_PUBLISHING_NODE_GRAPHIC
            ? (const litryn_publishing_graphic *)t->p->graphics.data + n->object
            : NULL;
    if ((placed && !placed->use) || n->declaration.source_entry)
    {
        return tree_refuse(t, placed && !placed->use ? LITRYN_PUBLISHING_TREE_DERIVED
                                                     : LITRYN_PUBLISHING_TREE_INCLUDED);
    }
    const char *const base = placed                                                ? "use"
                             : n->kind == LITRYN_PUBLISHING_NODE_FRAME             ? "frame"
                             : n->kind == LITRYN_PUBLISHING_NODE_IMAGE             ? "image"
                             : n->kind == LITRYN_PUBLISHING_NODE_GROUP             ? "group"
                             : drawn && drawn->kind == LITRYN_PUBLISHING_RECTANGLE ? "rectangle"
                             : drawn && drawn->kind == LITRYN_PUBLISHING_ELLIPSE   ? "ellipse"
                                                                                   : "shape";
    TRY(numbered_name(t, names, end->object, base, 1));
    end->name = names->names[row];
    /* A picture's first argument is its file, and a use's its artwork. */
    const bool option = placed || n->kind == LITRYN_PUBLISHING_NODE_IMAGE;
    const litryn_option_change id = {
        .name = "id", .spelling = (const unsigned char *)end->name, .length = strlen(end->name)};
    return line_options(t, placed ? placed->call : n->call, option ? NULL : end->name, &id,
                        option ? 1 : 0);
}

/* The nearest group round both objects, or SIZE_MAX: a line between them is written in it, and
 * goes where it goes. */
static size_t group_round(const tree_stage *t, size_t a, size_t b)
{
    size_t group = t->nodes[a].parent;
    while (group != SIZE_MAX && (b <= group || b >= t->nodes[group].end))
    {
        group = t->nodes[group].parent;
    }
    return group;
}

/* `options` of a new line, and the line written last in `group`, or on page `page` where that is
 * SIZE_MAX. */
static litryn_result line_drawn(tree_stage *t, size_t group, size_t page,
                                const litryn_option_change *options, size_t count)
{
    litryn_spelling line;
    litryn_vector placed;
    size_t start = 0;
    TRY(litryn_vector_init(&placed, t->bytes.allocator, 1, 1));
    litryn_spelling_init(&line, t->bytes.allocator);
    litryn_result r = litryn_spelling_add(&line, "\\line(");
    for (size_t k = 0; r == LITRYN_OK && k < count; ++k)
    {
        const char *const pieces[] = {k ? litryn_form_comma(t->compact) : "", options[k].name,
                                      litryn_form_colon(t->compact)};
        for (size_t i = 0; r == LITRYN_OK && i < 3; ++i)
        {
            r = litryn_spelling_add(&line, pieces[i]);
        }
        r = r == LITRYN_OK ? litryn_spelling_append(&line, (const char *)options[k].spelling,
                                                    options[k].length)
                           : r;
    }
    r = r == LITRYN_OK ? litryn_spelling_add(&line, ")") : r;
    r = r != LITRYN_OK ? r
        : group == SIZE_MAX
            ? litryn_publish_object_insertion(t->p, page, line.bytes, line.length, &placed, &start)
            : litryn_form_body_insertion(t->p->source, t->p->revision, t->p->allocator,
                                         t->nodes[group].declaration, t->nodes[group].body,
                                         line.bytes, line.length, false, &placed, &start);
    r = r == LITRYN_OK ? tree_edit(t, start, 0, placed.data, placed.length) : r;
    litryn_spelling_destroy(&line);
    litryn_vector_destroy(&placed);
    return r;
}

/* The line `line`, or a new one (SIZE_MAX), goes between `end`, those `given` changed. */
static litryn_result tie_written(tree_stage *t, const litryn_publishing_tree_request *q,
                                 size_t line, size_t page, size_t space,
                                 const litryn_publishing_line_ends *as, const wanted_end end[2])
{
    static const char *const point[2] = {"from", "to"};
    const litryn_quantity_length none[2] = {{.absolute = {0, 1, false}, .em = {0, 1, false}},
                                            {.absolute = {0, 1, false}, .em = {0, 1, false}}};
    const bool made = line == SIZE_MAX;
    const litryn_authored_origin list = made ? (litryn_authored_origin){0} : t->nodes[line].whole;
    char at[2][128];
    char to[2][128];
    litryn_spelling text[2];
    litryn_option_change changes[3];
    size_t count = 0;
    int64_t run[2] = {end[1].place[0] - end[0].place[0], end[1].place[1] - end[0].place[1]};
    if (end[1].object == SIZE_MAX && end[0].object != SIZE_MAX)
    {
        litryn_publishing_line_ends tied = *as;
        tied.end[0].point = end[0].point;
        const litryn_result r =
            litryn_publish_line_run(t->p, end[0].object, &tied, space, end[1].place, run);
        TRY(r == LITRYN_ERROR_LIMIT ? tree_refuse(t, LITRYN_PUBLISHING_TREE_GEOMETRY) : r);
    }
    if (end[0].object == end[1].object ? end[0].object != SIZE_MAX : false)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_GEOMETRY);
    }
    if (end[1].object == SIZE_MAX && !run[0] && !run[1])
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_GEOMETRY);
    }
    TRY(line_places(t, made, list, end[0].place, none, at));
    TRY(line_places(t, made, list, run, none, to));
    litryn_spelling_init(&text[0], t->bytes.allocator);
    litryn_spelling_init(&text[1], t->bytes.allocator);
    litryn_result r = LITRYN_OK;
    for (unsigned k = 0; r == LITRYN_OK && k < 2; ++k)
    {
        const bool tied = end[k].object != SIZE_MAX;
        const bool given = made || ((q->specified >> k) & 1u) ||
                           (k && !tied); /* A place the line goes to counts from its start. */
        const bool record = k && !tied;
        const char *const pieces[] = {
            tied     ? end[k].name
            : record ? "(x"
                     : "",
            tied     ? (end[k].point ? "." : "")
            : record ? litryn_form_colon(t->compact)
                     : "",
            tied     ? (end[k].point ? litryn_publish_place_word(end[k].point - 1u) : "")
            : record ? to[0]
                     : "",
            record ? litryn_form_comma(t->compact) : "",
            record ? "y" : "",
            record ? litryn_form_colon(t->compact) : "",
            record ? to[1] : "",
            record ? ")" : ""};
        for (size_t i = 0; r == LITRYN_OK && i < sizeof(pieces) / sizeof(*pieces); ++i)
        {
            r = litryn_spelling_add(&text[k], pieces[i]);
        }
        for (size_t axis = 0; r == LITRYN_OK && given && !k && !tied && axis < 2; ++axis)
        {
            changes[count++] = (litryn_option_change){.name = axis ? "y" : "x",
                                                      .spelling = (const unsigned char *)at[axis],
                                                      .length = strlen(at[axis])};
        }
        if (r == LITRYN_OK && given && (k || tied))
        {
            changes[count++] =
                (litryn_option_change){.name = point[k],
                                       .spelling = (const unsigned char *)text[k].bytes,
                                       .length = text[k].length};
        }
    }
    r = r != LITRYN_OK ? r
        : made         ? line_drawn(t, space, page, changes, count)
                       : line_options(t, t->nodes[line].call, NULL, changes, count);
    litryn_spelling_destroy(&text[0]);
    litryn_spelling_destroy(&text[1]);
    return r;
}

/* LITRYN_PUBLISHING_TREE_TIE. */
static litryn_result tree_tie(tree_stage *t, const litryn_publishing_tree_request *q)
{
    const char *const asked[2] = {q->name, q->before};
    const litryn_quantity_length *const places[2][2] = {{&q->dx, &q->dy}, {&q->width, &q->height}};
    litryn_publishing_line_ends as = {.end = {{.object = ""}, {.object = ""}}};
    wanted_end end[2] = {{.object = SIZE_MAX}, {.object = SIZE_MAX}};
    size_t line = SIZE_MAX;
    size_t page = SIZE_MAX;
    size_t owner = SIZE_MAX;
    if (q->count > 1 || q->specified > 3 || (!q->count && q->specified != 3))
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_EMPTY);
    }
    if (!q->count)
    {
        TRY(copy_page(t, q->target, &page, &owner));
    }
    else
    {
        TRY(tree_node_named(t, q->ids[0], &line));
        const litryn_publishing_node *n = t->nodes + line;
        const litryn_publishing_graphic *g =
            n->kind == LITRYN_PUBLISHING_NODE_GRAPHIC
                ? (const litryn_publishing_graphic *)t->p->graphics.data + n->object
                : NULL;
        if (!g || g->kind != LITRYN_PUBLISHING_LINE)
        {
            return tree_refuse(t, LITRYN_PUBLISHING_TREE_NOT_SHARED);
        }
        if (n->generated || !n->declaration.length || n->declaration.source_entry)
        {
            return tree_refuse(t, n->declaration.source_entry ? LITRYN_PUBLISHING_TREE_INCLUDED
                                                              : LITRYN_PUBLISHING_TREE_DERIVED);
        }
        owner = n->owner;
        as =
            g->ends ? ((const litryn_publishing_line_ends *)t->p->line_ends.data)[g->ends - 1] : as;
        for (size_t axis = 0; axis < 2; ++axis)
        {
            int64_t run = 0;
            TRY(litryn_publish_signed_units(g->lengths[axis], &end[0].place[axis]));
            TRY(litryn_publish_signed_units(g->lengths[2 + axis], &run));
            end[1].place[axis] = end[0].place[axis] + run;
        }
        litryn_vector ties;
        litryn_result r = tree_ties(t, &ties);
        const line_tie *tie = ties.data;
        for (size_t i = 0; r == LITRYN_OK && i < ties.length; ++i)
        {
            if (tie[i].line == line)
            {
                wanted_end *const own = &end[tie[i].end];
                own->object = tie[i].object;
                own->point = as.end[tie[i].end].point;
                own->name = as.end[tie[i].end].object;
            }
        }
        litryn_vector_destroy(&ties);
        TRY(r);
    }
    for (unsigned k = 0; k < 2; ++k)
    {
        if (!((q->specified >> k) & 1u))
        {
            continue;
        }
        end[k] = (wanted_end){.object = SIZE_MAX};
        for (size_t axis = 0; !asked[k][0] && axis < 2; ++axis)
        {
            TRY(tree_length_valid(*places[k][axis])
                    ? LITRYN_OK
                    : tree_refuse(t, LITRYN_PUBLISHING_TREE_GEOMETRY));
            TRY(litryn_publish_signed_units(*places[k][axis], &end[k].place[axis]));
        }
        TRY(asked[k][0] ? wanted_object(t, asked[k], owner, line, &end[k]) : LITRYN_OK);
    }
    const bool both = end[0].object != SIZE_MAX && end[1].object != SIZE_MAX;
    const size_t space = line != SIZE_MAX ? t->nodes[line].parent
                         : both           ? group_round(t, end[0].object, end[1].object)
                                          : SIZE_MAX;
    copy_names names;
    TRY(copy_names_init(t, &names, owner));
    litryn_result r = LITRYN_OK;
    for (unsigned k = 0; r == LITRYN_OK && k < 2; ++k)
    {
        r = end[k].object != SIZE_MAX && !end[k].name ? wanted_name(t, &names, &end[k]) : LITRYN_OK;
    }
    r = r == LITRYN_OK ? tie_written(t, q, line, page, space, &as, end) : r;
    copy_names_destroy(t, &names);
    return r;
}

/* LITRYN_PUBLISHING_TREE_PAGE_DELETE: designed page `target`'s whole declaration, with every
 * node it holds; a frame on it leaves its story's `through:` list (tree_delete_threads). One of
 * a spread's only two pages is refused: the spread would hold one. */
static litryn_result tree_page_delete(tree_stage *t, const litryn_publishing_tree_request *q)
{
    size_t row;
    size_t owner;
    TRY(copy_page(t, q->target, &row, &owner));
    const litryn_publishing_page *pages = t->p->pages.data;
    const litryn_publishing_page *selected = litryn_publishing_page_definition_at(t->p, row);
    const litryn_authored_origin whole = selected->declaration;
    if (!whole.length)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_DERIVED);
    }
    if (selected->in_spread)
    {
        /* The spread's call holds the page: count the designed pages it holds. */
        size_t held = 0;
        for (size_t i = 0; i < t->p->pages.length && !held; ++i)
        {
            const litryn_authored_origin spread = pages[i].spread;
            if (!spread.length || spread.source_entry != whole.source_entry ||
                whole.start < spread.start || whole.start - spread.start > spread.length)
            {
                continue;
            }
            for (size_t k = 0; k < t->p->pages.length; ++k)
            {
                const litryn_authored_origin other = pages[k].declaration;
                held += pages[k].sequence == SIZE_MAX && other.length &&
                        other.source_entry == spread.source_entry && other.start >= spread.start &&
                        other.start - spread.start < spread.length;
            }
        }
        if (held < 3)
        {
            return tree_refuse(t, LITRYN_PUBLISHING_TREE_SPREAD);
        }
    }
    const litryn_publishing_owner *o = t->owners + owner;
    const size_t count = t->p->nodes.length;
    bool *removed_node = NULL;
    if (count)
    {
        TRY(litryn_allocate(t->allocator, count, 1, (void **)&removed_node));
        memset(removed_node, 0, count);
        for (size_t at = o->first; at < o->end && at < count; ++at)
        {
            removed_node[at] = true;
        }
    }
    if (removed_node)
    {
        const litryn_result threads = tree_delete_threads(t, removed_node);
        litryn_deallocate(t->allocator, removed_node, count, 1);
        TRY(threads);
    }
    litryn_authored_origin gone;
    TRY(litryn_publish_removal(t->p->source, t->revision, whole, &gone));
    litryn_result r = LITRYN_OK;
    /* A page standing between blank lines takes one of them, so what stood before and after it
     * (two root declarations, two paragraphs of a paginate's text) stays one blank line apart. */
    const size_t end = gone.start + gone.length;
    char around[3] = {0};
    if (gone.start && end <= litryn_source_length(t->p->source) &&
        litryn_source_length(t->p->source) - end >= 2)
    {
        r = litryn_source_copy(t->p->source, t->revision, gone.start - 1, 1, around);
        r = r == LITRYN_OK ? litryn_source_copy(t->p->source, t->revision, end, 2, around + 1) : r;
        if (r == LITRYN_OK && !memcmp(around, "\n\n\n", 3))
        {
            --gone.start;
            ++gone.length;
        }
    }
    return r == LITRYN_OK ? tree_edit(t, gone.start, gone.length, NULL, 0) : r;
}

/* What a page paints besides its content (LANGUAGE §7): its decorations, header and footer. */
enum
{
    PAGE_PAINT_OPTIONS = 3
};

static const litryn_authored_origin *page_paint(const litryn_publishing_page *page, size_t option)
{
    return option ? &page->margin_text_origins[option - 1] : &page->decorations_origin;
}

typedef struct page_paint_value
{
    const char *text; /* NULL leaves the option as it is. */
    size_t length;
} page_paint_value;

/* Page `row`'s own `decorations:`, `header:` and `footer:` become `values`: one written is
 * replaced, and the others are added last in its argument list (after its name for a page written
 * without options). */
static litryn_result set_page_paint(tree_stage *t, size_t row,
                                    const page_paint_value values[PAGE_PAINT_OPTIONS])
{
    static const char *const names[PAGE_PAINT_OPTIONS] = {"decorations: ", "header: ", "footer: "};
    const litryn_publishing_page *page = litryn_publishing_page_definition_at(t->p, row);
    size_t room = 32;
    bool adds = false;
    for (size_t k = 0; k < PAGE_PAINT_OPTIONS; ++k)
    {
        const litryn_authored_origin value = *page_paint(page, k);
        if (values[k].text && value.length)
        {
            TRY(tree_no_comment(t, value));
            TRY(tree_edit(t, value.start, value.length, values[k].text, values[k].length));
        }
        else if (values[k].text)
        {
            adds = true;
            room += values[k].length + 32;
        }
    }
    if (!adds)
    {
        return LITRYN_OK;
    }
    const litryn_authored_origin whole = page->own_origin;
    char *inserted = NULL;
    TRY(litryn_allocate(t->bytes.allocator, room, 1, (void **)&inserted));
    size_t used = 0;
    size_t at = whole.start;
    litryn_result r = LITRYN_OK;
    const char *before = "(";
    if (whole.length)
    {
        at = whole.start + whole.length - 1;
        unsigned char last = 0;
        for (size_t k = at; r == LITRYN_OK && k > whole.start + 1; --k)
        {
            r = litryn_source_copy(t->p->source, t->revision, k - 1, 1, &last);
            if (last != ' ' && last != '\t' && last != '\n' && last != '\r')
            {
                break;
            }
        }
        before = last == ',' || last == '(' || last == 0 ? "" : ", ";
    }
    for (size_t k = 0; r == LITRYN_OK && k < PAGE_PAINT_OPTIONS; ++k)
    {
        if (!values[k].text || page_paint(page, k)->length)
        {
            continue;
        }
        r = litryn_publish_text_add(inserted, room, &used, before);
        r = r == LITRYN_OK ? litryn_publish_text_add(inserted, room, &used, names[k]) : r;
        if (r == LITRYN_OK)
        {
            memcpy(inserted + used, values[k].text, values[k].length);
            used += values[k].length;
            before = ", ";
        }
    }
    r = r == LITRYN_OK && !whole.length ? litryn_publish_text_add(inserted, room, &used, ")") : r;
    r = r == LITRYN_OK ? tree_edit(t, at, 0, inserted, used) : r;
    litryn_deallocate(t->bytes.allocator, inserted, room, 1);
    return r;
}

/* A master page applied: ids[0]'s content copied into `target`, after what it holds in each
 * layer; ids[0]'s own `decorations:`, `header:` and `footer:` become the target's (LANGUAGE §4,
 * the GUI's). */
static litryn_result tree_page_copy(tree_stage *t, const litryn_publishing_tree_request *q)
{
    if (q->count != 1)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_EMPTY);
    }
    size_t from_row;
    size_t from;
    size_t to_row;
    size_t to;
    TRY(copy_page(t, q->ids[0], &from_row, &from));
    TRY(copy_page(t, q->target, &to_row, &to));
    if (from == to)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_DUPLICATE);
    }
    copy_names c;
    TRY(copy_names_init(t, &c, from));
    litryn_result r = copy_children(t, &c, from, to, false);
    copy_names_destroy(t, &c);
    if (r != LITRYN_OK)
    {
        return r;
    }
    const litryn_publishing_page *page = litryn_publishing_page_definition_at(t->p, from_row);
    size_t length = 0;
    for (size_t k = 0; k < PAGE_PAINT_OPTIONS; ++k)
    {
        length += page_paint(page, k)->length;
    }
    if (!length)
    {
        return LITRYN_OK;
    }
    char *text = NULL;
    TRY(litryn_allocate(t->bytes.allocator, length, 1, (void **)&text));
    page_paint_value values[PAGE_PAINT_OPTIONS] = {{0}};
    size_t used = 0;
    for (size_t k = 0; r == LITRYN_OK && k < PAGE_PAINT_OPTIONS; ++k)
    {
        const litryn_authored_origin value = *page_paint(page, k);
        if (value.length)
        {
            r = litryn_source_copy(t->p->source, t->revision, value.start, value.length,
                                   text + used);
            values[k] = (page_paint_value){.text = text + used, .length = value.length};
            used += value.length;
        }
    }
    r = r == LITRYN_OK ? set_page_paint(t, to_row, values) : r;
    litryn_deallocate(t->bytes.allocator, text, length, 1);
    return r;
}

/* Detach a decoration copy (LANGUAGE §7): artwork `name`, the target page's last decoration,
 * becomes the page's own content where it painted, before the page's own content of each layer,
 * and the page's list keeps the others as written. */
static litryn_result tree_detach(tree_stage *t, const litryn_publishing_tree_request *q)
{
    const litryn_publishing *p = t->p;
    size_t row;
    size_t owner;
    TRY(q->count ? tree_refuse(t, LITRYN_PUBLISHING_TREE_EMPTY) : LITRYN_OK);
    TRY(copy_page(t, q->target, &row, &owner));
    const litryn_publishing_placement *placements = p->placements.data;
    size_t at = SIZE_MAX;
    size_t last = SIZE_MAX;
    size_t length = 2; /* The remaining list's brackets and separators. */
    for (size_t k = t->owners[owner].first; k < t->owners[owner].end; k = t->nodes[k].end)
    {
        const litryn_publishing_node *node = t->nodes + k;
        if (node->kind != LITRYN_PUBLISHING_NODE_INSTANCE || placements[node->object].use ||
            node->margin_text)
        {
            continue;
        }
        /* A record by page paints by side and opener: only Source can say which copy. */
        if (node->on != LITRYN_PUBLISHING_PAGES_ALL)
        {
            return tree_refuse(t, LITRYN_PUBLISHING_TREE_NOT_COPYABLE);
        }
        if (!strcmp(placements[node->object].artwork_id, q->name))
        {
            at = k;
        }
        last = k;
        length += node->whole.length + 2;
    }
    if (at == SIZE_MAX)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_UNKNOWN);
    }
    if (at != last)
    {
        return tree_refuse(t, LITRYN_PUBLISHING_TREE_DECORATION_ORDER);
    }
    /* Inputs and a body are the use's, which a copy cannot carry. */
    const size_t art = litryn_publish_artwork_named(p, q->name);
    bool inputs = litryn_authored_handle_is_valid(placements[t->nodes[at].object].call);
    const litryn_publishing_input *rows = p->inputs.data;
    for (size_t i = 0; i < p->inputs.length; ++i)
    {
        inputs = inputs || rows[i].owner == art;
    }
    if (art == SIZE_MAX || inputs)
    {
        return tree_refuse(t, art == SIZE_MAX ? LITRYN_PUBLISHING_TREE_UNKNOWN
                                              : LITRYN_PUBLISHING_TREE_NOT_COPYABLE);
    }
    copy_names c;
    TRY(copy_names_init(t, &c, art));
    litryn_result r = copy_children(t, &c, art, owner, true);
    copy_names_destroy(t, &c);
    char *list = NULL;
    r = r == LITRYN_OK ? litryn_allocate(t->bytes.allocator, length, 1, (void **)&list) : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    size_t used = 0;
    size_t kept = 0;
    list[used++] = '[';
    for (size_t k = t->owners[owner].first; r == LITRYN_OK && k < at; k = t->nodes[k].end)
    {
        const litryn_publishing_node *node = t->nodes + k;
        if (node->kind != LITRYN_PUBLISHING_NODE_INSTANCE || placements[node->object].use ||
            node->margin_text)
        {
            continue;
        }
        if (used > 1)
        {
            list[used++] = ',';
            list[used++] = ' ';
        }
        r = litryn_source_copy(p->source, t->revision, node->whole.start, node->whole.length,
                               list + used);
        used += node->whole.length;
        ++kept;
    }
    list[used++] = ']';
    litryn_publish_decorations_spelled(list, &used, kept);
    const page_paint_value values[PAGE_PAINT_OPTIONS] = {{.text = list, .length = used}};
    r = r == LITRYN_OK ? set_page_paint(t, row, values) : r;
    litryn_deallocate(t->bytes.allocator, list, length, 1);
    return r;
}

/* Whether the graph holds another file of a book (LANGUAGE §7): a node, owner, story or page
 * declared there. */
static bool tree_book(const litryn_publishing *p)
{
    bool other = false;
    for (size_t i = 0; !other && i < p->nodes.length; ++i)
    {
        other = ((const litryn_publishing_node *)p->nodes.data)[i].whole.source_entry != 0;
    }
    for (size_t i = 0; !other && i < p->owners.length; ++i)
    {
        other = ((const litryn_publishing_owner *)p->owners.data)[i].whole.source_entry != 0;
    }
    for (size_t i = 0; !other && i < p->stories.length; ++i)
    {
        other = ((const litryn_publishing_story *)p->stories.data)[i].text.source_entry != 0;
    }
    for (size_t i = 0; !other && i < p->pages.length; ++i)
    {
        other = ((const litryn_publishing_page *)p->pages.data)[i].declaration.source_entry != 0;
    }
    return other;
}

/* Whether a node's edits stay in the session's own file: it, its owner, every group around it
 * and every node inside it are declared there. */
static bool tree_own(const tree_stage *t, size_t at)
{
    const litryn_publishing_node *n = t->nodes + at;
    if (n->owner < t->p->owners.length &&
        (t->owners[n->owner].whole.source_entry || t->owners[n->owner].declaration.source_entry))
    {
        return false;
    }
    for (size_t i = at; i < n->end && i < t->p->nodes.length; ++i)
    {
        if (t->nodes[i].whole.source_entry || t->nodes[i].declaration.source_entry)
        {
            return false;
        }
    }
    for (size_t up = n->parent; up < t->p->nodes.length; up = t->nodes[up].parent)
    {
        if (t->nodes[up].whole.source_entry || t->nodes[up].declaration.source_entry)
        {
            return false;
        }
    }
    return true;
}

/* Whether an owner (a page or artwork) and every node in it are declared in the session's own
 * file, or only its own content where a master page reads and writes nothing else (a decoration
 * there may be another file's, `\document`'s); for one whose content is `copied`, every story
 * its frames continue lists them there too (a copy is listed after the route's last frame). */
static bool tree_owner_own(const tree_stage *t, size_t owner, bool copied, bool content)
{
    const litryn_publishing_owner *o = t->owners + owner;
    if (o->whole.source_entry || o->declaration.source_entry)
    {
        return false;
    }
    for (size_t i = o->first; i < o->end && i < t->p->nodes.length; ++i)
    {
        size_t top = i;
        while (content && t->nodes[top].parent < t->p->nodes.length)
        {
            top = t->nodes[top].parent;
        }
        if (content && !copy_content(t, top))
        {
            continue;
        }
        if (t->nodes[i].whole.source_entry || t->nodes[i].declaration.source_entry)
        {
            return false;
        }
    }
    const litryn_publishing_frame *frames = t->p->frames.data;
    const litryn_publishing_story *stories = t->p->stories.data;
    for (size_t f = 0; copied && f < t->p->source_frame_count; ++f)
    {
        if (frames[f].node >= o->first && frames[f].node < o->end &&
            frames[f].story < t->p->stories.length &&
            (stories[frames[f].story].through.source_entry || frames[f].listed.source_entry))
        {
            return false;
        }
    }
    return true;
}

/* Whether a designed page by id is the session's own with what it holds (tree_owner_own). */
static bool tree_page_own(const tree_stage *t, const char *id, bool copied, bool content)
{
    const size_t row = litryn_publish_page_index(t->p, id);
    if (row == SIZE_MAX)
    {
        return true; /* Unknown: the action's own refusal. */
    }
    const litryn_publishing_page *page = litryn_publishing_page_definition_at(t->p, row);
    return !litryn_publishing_page_origin(page, t->p->sequences.data).source_entry &&
           !page->declaration.source_entry && !page->decorations_origin.source_entry &&
           !page->margin_text_origins[0].source_entry &&
           !page->margin_text_origins[1].source_entry &&
           (page->owner >= t->p->owners.length || tree_owner_own(t, page->owner, copied, content));
}

/* A tree action in a book (LANGUAGE §7) edits the session's own file's records. Each node an
 * action names (its ids, a move's target and place) is the session's own with its owner, every
 * group around it and every node inside it, so moving, grouping, ungrouping, translating,
 * deleting, painting order, copying a shape, the composition fields, the mask tool and the image
 * tools write within those declarations; an outline materialized is the session's own `\let`; a
 * master page applied reads and writes two of the session's own pages, and a decoration detached
 * copies the session's own artwork onto its own page. A deletion or a rename changes the
 * session's own declarations, and their references in any file follow them in one book
 * transaction (`tree_edit_origin`): a deleted frame's entry leaves its story's `through:` list
 * in whichever file declares it (tree_delete_marked); a renamed frame's `through:` entries, an
 * outline's uses and clips, an artwork's uses, decorations and masks take the new name. A name
 * the graph does not know is left to the action's own refusal. */
static litryn_result tree_book_guard(tree_stage *t, const litryn_publishing_tree_request *q)
{
    const litryn_publishing *p = t->p;
    switch (q->action)
    {
        case LITRYN_PUBLISHING_TREE_MOVE:
        case LITRYN_PUBLISHING_TREE_GROUP:
        case LITRYN_PUBLISHING_TREE_UNGROUP:
        case LITRYN_PUBLISHING_TREE_TRANSLATE:
        case LITRYN_PUBLISHING_TREE_DELETE:
        case LITRYN_PUBLISHING_TREE_FRONT:
        case LITRYN_PUBLISHING_TREE_BACK:
        case LITRYN_PUBLISHING_TREE_RENAME:
        case LITRYN_PUBLISHING_TREE_COPY:
        case LITRYN_PUBLISHING_TREE_TRANSFORM:
        case LITRYN_PUBLISHING_TREE_SET:
        case LITRYN_PUBLISHING_TREE_MASK:
        case LITRYN_PUBLISHING_TREE_IMAGE_FIT_ONCE:
        case LITRYN_PUBLISHING_TREE_IMAGE_CROP:
        case LITRYN_PUBLISHING_TREE_IMAGE_FIT:
            break;
        case LITRYN_PUBLISHING_TREE_MATERIALIZE:
        {
            const size_t shape = q->count ? litryn_publish_shape_named(p, q->ids[0]) : SIZE_MAX;
            const size_t value =
                shape == SIZE_MAX
                    ? SIZE_MAX
                    : find(&p->values, ((const litryn_publishing_shape *)p->shapes.data)[shape].id);
            return value != SIZE_MAX && ((const litryn_publishing_value *)p->values.data)[value]
                                            .spelled.source_entry
                       ? tree_refuse(t, LITRYN_PUBLISHING_TREE_INCLUDED)
                       : LITRYN_OK;
        }
        case LITRYN_PUBLISHING_TREE_PAGE_DELETE:
            return tree_page_own(t, q->target, false, false)
                       ? LITRYN_OK
                       : tree_refuse(t, LITRYN_PUBLISHING_TREE_INCLUDED);
        case LITRYN_PUBLISHING_TREE_PAGE_COPY:
            return (q->count && !tree_page_own(t, q->ids[0], true, true)) ||
                           !tree_page_own(t, q->target, false, true)
                       ? tree_refuse(t, LITRYN_PUBLISHING_TREE_INCLUDED)
                       : LITRYN_OK;
        case LITRYN_PUBLISHING_TREE_DETACH:
        {
            const size_t art = litryn_publish_artwork_named(p, q->name);
            return !tree_page_own(t, q->target, false, false) ||
                           (art != SIZE_MAX && !tree_owner_own(t, art, true, false))
                       ? tree_refuse(t, LITRYN_PUBLISHING_TREE_INCLUDED)
                       : LITRYN_OK;
        }
        default:
            return tree_refuse(t, LITRYN_PUBLISHING_TREE_INCLUDED);
    }
    const litryn_publishing_placement *placements = p->placements.data;
    for (size_t i = 0; i < q->count + 2; ++i)
    {
        const char *id = i < q->count ? q->ids[i] : i == q->count ? q->target : q->before;
        const size_t at = id[0] ? litryn_publish_node_named(t->p, id) : SIZE_MAX;
        if (at == SIZE_MAX)
        {
            continue;
        }
        /* A decoration's wrap is written in its owner's `decorations:` entry. */
        if (!tree_own(t, at) || (t->nodes[at].kind == LITRYN_PUBLISHING_NODE_INSTANCE &&
                                 t->nodes[at].object < p->placements.length &&
                                 (placements[t->nodes[at].object].artwork_origin.source_entry ||
                                  placements[t->nodes[at].object].options.source_entry)))
        {
            return tree_refuse(t, LITRYN_PUBLISHING_TREE_INCLUDED);
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_publishing_tree_action(litryn_allocator allocator, const litryn_publishing *p,
                                            const litryn_source *source, litryn_source_id id,
                                            litryn_u64 revision,
                                            const litryn_publishing_tree_request *asked,
                                            litryn_publishing_arrange_plan *out,
                                            litryn_publishing_tree_refusal *refusal)
{
    if (!litryn_allocator_is_valid(allocator) || !asked || !out || !refusal ||
        (asked->count && !asked->ids) || asked->given >= LITRYN_FORM_GIVEN_COUNT ||
        (asked->given != LITRYN_FORM_EXACT && asked->action != LITRYN_PUBLISHING_TREE_TRANSLATE &&
         asked->action != LITRYN_PUBLISHING_TREE_COPY &&
         asked->action != LITRYN_PUBLISHING_TREE_TIE &&
         asked->action != LITRYN_PUBLISHING_TREE_IMAGE_CROP))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Its names as read below: NULL is empty. */
    litryn_publishing_tree_request named = *asked;
    named.target = named.target ? named.target : "";
    named.before = named.before ? named.before : "";
    named.name = named.name ? named.name : "";
    const litryn_publishing_tree_request *request = &named;
    *refusal = LITRYN_PUBLISHING_TREE_ACCEPTED;
    if (!litryn_publish_mutation_source(p, source, id, revision))
    {
        *refusal = LITRYN_PUBLISHING_TREE_STALE;
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < request->count; ++i)
    {
        if (!request->ids[i])
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    tree_stage t = {.p = p,
                    .allocator = allocator,
                    .revision = revision,
                    .refusal = refusal,
                    .nodes = p->nodes.data,
                    .owners = p->owners.data,
                    .compact = request->compact,
                    .given = request->given,
                    .files = request->files,
                    .file_count = request->files ? request->file_count : 0};
    litryn_result r = litryn_vector_init(&t.edits, allocator, sizeof(litryn_source_edit),
                                         _Alignof(litryn_source_edit));
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&t.bytes, allocator, 1, 1);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&t.file_edits, allocator, sizeof(litryn_source_edit),
                               _Alignof(litryn_source_edit));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&t.file_entries, allocator, sizeof(litryn_u32),
                               _Alignof(litryn_u32));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&t.mentions, allocator, sizeof(litryn_semantic_mention),
                               _Alignof(litryn_semantic_mention));
    }
    r = r == LITRYN_OK ? tree_mentions(&t, request, source, id) : r;
    if (r == LITRYN_OK)
    {
        /* A rename writes one name per reference, in any file of a book, however long. */
        const size_t name = 64 + strlen(request->name);
        const size_t references = p->shapes.length + p->graphics.length + p->placements.length +
                                  p->frames.length + 2 * p->line_ends.length + t.mentions.length;
        const size_t fixed = litryn_source_length(source);
        r = name > SIZE_MAX / 2 || references > SIZE_MAX / 2 / name ||
                    p->nodes.length > SIZE_MAX / 1024 ||
                    p->path_segments.length > SIZE_MAX / 1024 ||
                    p->line_ends.length > SIZE_MAX / 4096 || fixed > SIZE_MAX / 8
                ? LITRYN_ERROR_OVERFLOW
                : LITRYN_OK;
        t.reserved = r == LITRYN_OK
                         ? fixed + (p->nodes.length + 2) * 256 + p->path_segments.length * 128 +
                               references * name + p->line_ends.length * 1024
                         : 0;
        r = r == LITRYN_OK ? litryn_vector_reserve(&t.bytes, t.reserved) : r;
    }
    size_t *selected = NULL;
    const size_t selected_bytes = request->count * sizeof(size_t);
    if (r == LITRYN_OK && request->count > SIZE_MAX / sizeof(size_t))
    {
        r = LITRYN_ERROR_OVERFLOW;
    }
    if (r == LITRYN_OK && request->count)
    {
        r = litryn_allocate(allocator, selected_bytes, _Alignof(size_t), (void **)&selected);
    }
    if (r == LITRYN_OK && tree_book(p))
    {
        r = tree_book_guard(&t, request);
    }
    if (r == LITRYN_OK)
    {
        switch (request->action)
        {
            case LITRYN_PUBLISHING_TREE_TRANSFORM:
            case LITRYN_PUBLISHING_TREE_SET:
            {
                size_t at =
                    request->count == 1 ? litryn_publish_node_named(p, request->ids[0]) : SIZE_MAX;
                /* A decoration is no declaration of its own, but its wrap is its entry's. */
                if (request->action == LITRYN_PUBLISHING_TREE_SET && at != SIZE_MAX &&
                    t.nodes[at].kind == LITRYN_PUBLISHING_NODE_INSTANCE &&
                    !((const litryn_publishing_placement *)p->placements.data)[t.nodes[at].object]
                         .use &&
                    wrap_field(request->field))
                {
                    r = tree_wrap(&t, t.nodes + at, request);
                    break;
                }
                r = request->count == 1 ? tree_node_named(&t, request->ids[0], &at)
                                        : tree_refuse(&t, LITRYN_PUBLISHING_TREE_EMPTY);
                r = r == LITRYN_OK ? tree_set(&t, at, request) : r;
                break;
            }
            case LITRYN_PUBLISHING_TREE_MATERIALIZE:
                r = request->count == 1 ? tree_materialize(&t, request)
                                        : tree_refuse(&t, LITRYN_PUBLISHING_TREE_EMPTY);
                break;
            case LITRYN_PUBLISHING_TREE_COPY:
                r = tree_copy(&t, request);
                break;
            case LITRYN_PUBLISHING_TREE_TIE:
                r = tree_tie(&t, request);
                break;
            case LITRYN_PUBLISHING_TREE_MOVE:
            case LITRYN_PUBLISHING_TREE_UNGROUP:
            case LITRYN_PUBLISHING_TREE_RENAME:
            case LITRYN_PUBLISHING_TREE_FRONT:
            case LITRYN_PUBLISHING_TREE_BACK:
            {
                size_t at = 0;
                if (request->action == LITRYN_PUBLISHING_TREE_RENAME && request->count == 1 &&
                    litryn_publish_node_named(p, request->ids[0]) == SIZE_MAX)
                {
                    r = tree_rename_declared(&t, request->ids[0], request->name);
                    break;
                }
                r = request->count == 1 ? tree_node_named(&t, request->ids[0], &at)
                                        : tree_refuse(&t, LITRYN_PUBLISHING_TREE_EMPTY);
                if (r != LITRYN_OK)
                {
                    break;
                }
                if (request->action == LITRYN_PUBLISHING_TREE_MOVE)
                {
                    r = tree_move(&t, at, request->target, request->before);
                }
                else if (request->action == LITRYN_PUBLISHING_TREE_UNGROUP)
                {
                    r = tree_ungroup(&t, at);
                }
                else if (request->action == LITRYN_PUBLISHING_TREE_RENAME)
                {
                    r = tree_rename(&t, at, request->name);
                }
                else
                {
                    /* Sibling scope: the parent stays the parent. */
                    const litryn_publishing_node *node = t.nodes + at;
                    const size_t first =
                        node->parent == SIZE_MAX ? t.owners[node->owner].first : node->parent + 1;
                    char before[32] = {0};
                    char parent[32] = {0};
                    if (node->parent != SIZE_MAX)
                    {
                        snprintf(parent, sizeof(parent), "#%zu", node->parent);
                    }
                    if (request->action == LITRYN_PUBLISHING_TREE_BACK && first != at)
                    {
                        snprintf(before, sizeof(before), "#%zu", first);
                    }
                    if (request->action != LITRYN_PUBLISHING_TREE_BACK || first != at)
                    {
                        r = tree_move(&t, at, parent, before);
                    }
                }
                break;
            }
            case LITRYN_PUBLISHING_TREE_GROUP:
                r = tree_group_action(&t, request);
                break;
            case LITRYN_PUBLISHING_TREE_MASK:
                r = tree_mask(&t, request);
                break;
            case LITRYN_PUBLISHING_TREE_PAGE_COPY:
                r = tree_page_copy(&t, request);
                break;
            case LITRYN_PUBLISHING_TREE_DETACH:
                r = tree_detach(&t, request);
                break;
            case LITRYN_PUBLISHING_TREE_IMAGE_FIT_ONCE:
                r = tree_image_fit_once(&t, request);
                break;
            case LITRYN_PUBLISHING_TREE_IMAGE_CROP:
                r = tree_image_crop(&t, request);
                break;
            case LITRYN_PUBLISHING_TREE_IMAGE_FIT:
                r = tree_image_fit(&t, request);
                break;
            case LITRYN_PUBLISHING_TREE_TRANSLATE:
                r = tree_selection(&t, request, selected);
                if (r == LITRYN_OK)
                {
                    r = tree_translate(&t, request, selected);
                }
                break;
            case LITRYN_PUBLISHING_TREE_DELETE:
                r = tree_selection(&t, request, selected);
                if (r == LITRYN_OK)
                {
                    r = tree_delete(&t, request, selected);
                }
                break;
            case LITRYN_PUBLISHING_TREE_PAGE_DELETE:
                r = tree_page_delete(&t, request);
                break;
            default:
                r = LITRYN_ERROR_INVALID_ARGUMENT;
                break;
        }
    }
    if (selected)
    {
        litryn_deallocate(allocator, selected, selected_bytes, _Alignof(size_t));
    }
    if (r == LITRYN_OK)
    {
        r = tree_finish(&t, out);
    }
    litryn_vector_destroy(&t.mentions);
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&t.edits);
        litryn_vector_destroy(&t.bytes);
        litryn_vector_destroy(&t.file_edits);
        litryn_vector_destroy(&t.file_entries);
    }
    return r;
}

bool litryn_publishing_paragraph_default(litryn_publishing_paragraph_field field,
                                         unsigned heading_level, litryn_quantity_length *out)
{
    /* In inches: 6pt is 1/12, 12pt 1/6; leading in the paragraph's own em. */
    litryn_quantity_length length = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    if (field == LITRYN_PUBLISHING_LEADING)
    {
        length.em = (litryn_quantity_rational){6, 5, false};
    }
    else if (field == LITRYN_PUBLISHING_SPACE_AFTER)
    {
        length.absolute = (litryn_quantity_rational){1, 12, false};
    }
    else if (field == LITRYN_PUBLISHING_SPACE_BEFORE && heading_level)
    {
        length.absolute = (litryn_quantity_rational){1, 6, false};
    }
    else if (field != LITRYN_PUBLISHING_SPACE_BEFORE)
    {
        return false;
    }
    *out = length;
    return true;
}
