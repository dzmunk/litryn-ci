#include "native_timing.h"
#ifdef LITRYN_TEXT_OPTIMIZER
#include "paragraph_optimizer.h"
#endif
#include "authored_reuse.h"
#include "authored_value.h"
#include "evaluated_html.h"
#include "font_outline.h"
#include "native_inspection_packet.h"
#include "native_policy.h"
#include "native_presentation.h"
#include "page_geometry.h"
#include "text_svg.h"
#include "typesetting_harfbuzz.h"
#include <string.h>

#define TRY(x) \
    do \
    { \
        litryn_result try_status_ = (x); \
        if (try_status_ != LITRYN_OK) \
            return try_status_; \
    } while (0)

litryn_native_capture_limits litryn_native_capture_default_limits(void)
{
    return (litryn_native_capture_limits){
        /* No artificial ceiling (ROADMAP D11): a document's pages, lines, clusters, glyphs,
         * mappings and bytes are bounded by the memory they take, which refuses cleanly when an
         * allocation really fails. The counts are still debited and reported. */
        .display = {SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX},
        .outlines = {SIZE_MAX, SIZE_MAX, SIZE_MAX, INT64_MAX},
        /* Counts, storage and construction work have no fixed allowance either; a depth, and the
         * visits and candidates of one query, stay as bounds on a single operation's work. */
        .targets = {SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX},
        .gaps = {SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX},
        .inspection = {SIZE_MAX, SIZE_MAX, 1000, 8000000, 1000, SIZE_MAX, false, false},
        .edit = {SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, 8000000, SIZE_MAX, SIZE_MAX, SIZE_MAX,
                 SIZE_MAX, SIZE_MAX, false, false}};
}

litryn_result litryn_native_presentation_relocation(const litryn_native_presentation *p,
                                                    const litryn_authored_edit_post_selection *post,
                                                    bool initial_marker,
                                                    litryn_native_html_parts *out)
{
    if (!p || !p->frame || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_evaluated_snapshot view;
    litryn_result s = litryn_evaluated_get(litryn_render_frame_semantics(p->frame), &view);
    if (s != LITRYN_OK)
    {
        return s;
    }
    litryn_native_html_parts parts = *out;
    parts.relocated = false;
    parts.relocated_range = false;
    parts.relocation_stop = parts.relocation_focus = parts.relocation_target = 0;
    if (post && post->source_id.value == view.identity.source_id.value &&
        post->revision == view.identity.revision && post->start <= view.identity.source_length &&
        post->length <= view.identity.source_length - post->start &&
        (post->kind == LITRYN_AUTHORED_EDIT_POST_TEXT ||
         (!post->length && (post->kind == LITRYN_AUTHORED_EDIT_POST_BLANKLINE ||
                            post->kind == LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START))) &&
        p->interaction.geometry)
    {
        litryn_native_edit_source_reader sources = {.capture = &p->interaction};
        size_t matches[2] = {0, 0};
        size_t stops[2] = {0, 0};
        size_t alternates[2] = {0, 0};
        size_t alternate[2] = {0, 0};
        const size_t positions[2] = {post->start, post->start + post->length};
        const litryn_authored_edit_affinity affinities[2] = {post->start_affinity,
                                                             post->end_affinity};
        const size_t sides = post->length ? 2u : 1u;
        litryn_native_edit_view geometry;
        s = litryn_native_edit_get(p->interaction.geometry, &geometry);
        /* The exact source affinity first. A position whose stop of that affinity
         * is absent (a typed space now hangs at a soft line end, so its stop is
         * suppressed) relocates to the one unsuppressed stop at the same source
         * position; two or more remain ambiguous and relocate nothing. */
        litryn_native_edit_reader cells = {.index = p->interaction.geometry};
        for (int pass = 0; pass < 2; ++pass)
        {
            for (size_t i = 0; s == LITRYN_OK && i < p->interaction.stop_count; ++i)
            {
                litryn_native_edit_cell cell;
                litryn_native_edit_source source;
                s = litryn_native_edit_read(&cells, i / 2, &cell);
                if (s == LITRYN_OK)
                {
                    s = litryn_native_edit_source_read(&sources, i, &source);
                }
                if (s != LITRYN_OK)
                {
                    break;
                }
                /* An emptied story's caret line is a blank cell reached as a gap. */
                const bool empty_story =
                    source.position != SIZE_MAX &&
                    ((const litryn_forward_target *)p->edits.targets.data)[cell.target].kind ==
                        LITRYN_FORWARD_TARGET_EMPTY_STORY;
                if (source.position == SIZE_MAX ||
                    (post->kind == LITRYN_AUTHORED_EDIT_POST_BLANKLINE) !=
                        (!empty_story && cell.kind == LITRYN_NATIVE_EDIT_BLANK_PARAGRAPH) ||
                    (post->kind == LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START) !=
                        (empty_story || cell.kind == LITRYN_NATIVE_EDIT_VACANT_GAP) ||
                    cell.suppressed)
                {
                    continue;
                }
                for (size_t side = 0; side < sides; ++side)
                {
                    /* Pass 1 considers only sides with no exact-affinity stop. */
                    if (source.position != positions[side] ||
                        (source.affinity == affinities[side]) != !pass || (pass && matches[side]))
                    {
                        continue;
                    }
                    litryn_native_edit_stop stop;
                    s = litryn_native_edit_stop_get(p->interaction.geometry, geometry.identity, i,
                                                    &stop);
                    if (s == LITRYN_OK)
                    {
                        ++(pass ? alternates : matches)[side];
                        (pass ? alternate : stops)[side] = i;
                    }
                }
            }
        }
        for (size_t side = 0; side < sides; ++side)
        {
            if (!matches[side] && alternates[side] == 1)
            {
                matches[side] = 1;
                stops[side] = alternate[side];
            }
        }
        parts.relocated = s == LITRYN_OK && matches[0] == 1 && (sides == 1 || matches[1] == 1);
        if (parts.relocated)
        {
            parts.relocation_stop = stops[0];
            litryn_native_edit_cell first = {0};
            s = litryn_native_edit_read(&cells, stops[0] / 2, &first);
            parts.relocation_target = first.target;
            parts.relocated_range = sides == 2;
            parts.relocation_focus = stops[sides - 1];
            size_t count;
            size_t visits;
            /* Fresh source endpoints must still form one admitted native range. A story whose
             * index a publication released is checked there, on the same cells, by its caller. */
            parts.relocated =
                s == LITRYN_OK &&
                (litryn_native_edit_queries_released(p->interaction.geometry) ||
                 litryn_native_edit_range(p->interaction.geometry, geometry.identity,
                                          parts.relocation_stop, parts.relocation_focus,
                                          (litryn_inspection_scratch){0}, NULL, 0, &count,
                                          &visits) == LITRYN_OK);
        }
    }
    /* An application may select its one real root/story marker on New or
     * empty-body recovery. No synthetic line or source edit is created.
     * Generic/forward targets do not qualify. */
    if (s == LITRYN_OK && (!post || !post->source_id.value) && initial_marker &&
        p->edits.targets.length == 1 && p->interaction.geometry)
    {
        const litryn_forward_target *target = p->edits.targets.data;
        const litryn_visual_authority *authorities = p->edits.authorities.data;
        litryn_native_edit_view geometry;
        s = litryn_native_edit_get(p->interaction.geometry, &geometry);
        if (s == LITRYN_OK &&
            (target->kind == LITRYN_FORWARD_TARGET_BLANKLINE ||
             target->kind == LITRYN_FORWARD_TARGET_EMPTY_STORY) &&
            target->authority < p->edits.authorities.length &&
            authorities[target->authority].kind == LITRYN_VISUAL_DIRECT_STORY &&
            geometry.count == 1)
        {
            litryn_native_edit_cell only;
            s = litryn_native_edit_read_cell(p->interaction.geometry, 0, &only);
            if (s != LITRYN_OK || only.kind != LITRYN_NATIVE_EDIT_BLANK_PARAGRAPH)
            {
                return s;
            }
            litryn_native_edit_stop stop;
            s = litryn_native_edit_stop_get(p->interaction.geometry, geometry.identity, 0, &stop);
            if (s == LITRYN_OK)
            {
                parts.relocated = true;
                parts.relocation_stop = 0;
                parts.relocation_target = stop.target;
            }
        }
    }

    if (s == LITRYN_OK)
    {
        *out = parts;
    }
    return s;
}

/* Join what the composer recorded with its own inputs and the paragraph's first
 * authored bytes. Copied facts only; they grant no edit authority. */
#define TRY_PLACEMENT(expr) \
    do \
    { \
        const litryn_result status_ = (expr); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

static litryn_result collect_placements(litryn_allocator a, litryn_native_presentation *p,
                                        const litryn_vector *composed, const litryn_vector *keeps,
                                        const litryn_vector *breaks,
                                        const litryn_document_result *document)
{
    litryn_text_itemization_view items;
    TRY_PLACEMENT(litryn_text_itemization_get(
        litryn_content_realization_items(litryn_document_realization(document)), &items));
    TRY_PLACEMENT(litryn_vector_init(&p->placements, a, sizeof(litryn_native_placement),
                                     _Alignof(litryn_native_placement)));
    if (!composed->length || composed->length != keeps->length ||
        composed->length != breaks->length)
    {
        return LITRYN_OK;
    }
    TRY_PLACEMENT(litryn_vector_reserve(&p->placements, composed->length));
    for (size_t i = 0; i < composed->length; ++i)
    {
        litryn_native_placement placement = {
            .composed = ((const litryn_text_layout_placement *)composed->data)[i],
            .keep = ((const litryn_publishing_flow_keep *)keeps->data)[i],
            .transition = ((const unsigned char *)breaks->data)[i],
            .generated = true};
        const litryn_text_paragraph *q = &items.paragraphs[i];
        if (q->kind == LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY && q->marker_origin.length)
        {
            placement.generated = false;
            placement.source = q->marker_origin.start;
            placement.length = q->marker_origin.length;
        }
        size_t mapping_at = i; /* Paragraph i's records are chunk i's. */
        for (size_t m = 0; placement.generated && m < q->mapping_count; ++m)
        {
            const litryn_text_mapping mapping_value =
                litryn_text_mapping_at(&items, &mapping_at, q->first_mapping + m);
            const litryn_text_mapping *mapping = &mapping_value;
            if (mapping->origin.length)
            {
                placement.generated = false;
                placement.source = mapping->origin.start;
                placement.length = mapping->origin.length;
            }
        }
        for (size_t m = 0; !placement.generated && m < q->mapping_count; ++m)
        {
            const litryn_text_mapping mapping_value =
                litryn_text_mapping_at(&items, &mapping_at, q->first_mapping + m);
            const litryn_text_mapping *mapping = &mapping_value;
            if (mapping->origin.length && mapping->origin.start + mapping->origin.length >
                                              placement.source + placement.length)
            {
                placement.length =
                    mapping->origin.start + mapping->origin.length - placement.source;
            }
        }
        TRY_PLACEMENT(litryn_vector_append(&p->placements, &placement, 1));
    }
    /* A list item's break, which its marker took to stand with it, is the item's to explain. */
    litryn_native_placement *placed = p->placements.data;
    for (size_t i = 0; i < p->placements.length; ++i)
    {
        size_t item = i;
        while (item < items.paragraph_count && items.paragraphs[item].list_marker)
        {
            ++item;
        }
        if (item != i && item < p->placements.length && placed[i].transition &&
            !placed[item].transition)
        {
            placed[item].transition = placed[i].transition;
            placed[i].transition = 0;
        }
    }
    return LITRYN_OK;
}

/* The box row of input paragraph i (LANGUAGE_12 §6): its own, or for a list's marker its item's,
 * in whose run it hangs; zero for none. */
static size_t box_row(const litryn_text_itemization_view *iv, size_t i)
{
    while (i < iv->paragraph_count && iv->paragraphs[i].list_marker && i + 1 < iv->paragraph_count)
    {
        ++i; /* Markers in a run (an item opening with a list) share the line after them. */
    }
    return i < iv->paragraph_count ? iv->paragraphs[i].paragraph_defaults.box : 0;
}

/* Input paragraph i's paragraph box, or NULL. */
static const litryn_paragraph_box *paragraph_box(const litryn_text_itemization_view *iv, size_t i)
{
    return litryn_typography_box_at(iv->typography, box_row(iv, i));
}

/* Whether paragraphs i and j share one box: both have one, and it is the same box. */
static bool same_box(const litryn_text_itemization_view *iv, size_t i, size_t j)
{
    const litryn_paragraph_box *x = paragraph_box(iv, i), *y = paragraph_box(iv, j);
    return x && y && (box_row(iv, i) == box_row(iv, j) || litryn_paragraph_box_equal(x, y));
}

/* Paragraph i's box insets materialized, top, right, bottom, left (zeros without a box), and
 * whether it opens or closes a run of paragraphs sharing it. A list's marker stands in its item's
 * run and opens or closes none: the paragraphs around it do. */
static litryn_result paragraph_box_sides(const litryn_text_itemization_view *iv, size_t i,
                                         litryn_layout_unit sides[4], bool *opens, bool *closes)
{
    const litryn_paragraph_box *box = paragraph_box(iv, i);
    *opens = *closes = false;
    if (!box)
    {
        return LITRYN_OK;
    }
    for (size_t k = 0; k < 4; ++k)
    {
        if (box->inset[k].absolute.numerator)
        {
            TRY(litryn_layout_from_length(box->inset[k], &sides[k]));
        }
    }
    if (iv->paragraphs[i].list_marker)
    {
        return LITRYN_OK;
    }
    size_t before = i, after = i + 1;
    while (before > 0 && iv->paragraphs[before - 1].list_marker)
    {
        --before;
    }
    while (after < iv->paragraph_count && iv->paragraphs[after].list_marker)
    {
        ++after;
    }
    *opens = !before || !same_box(iv, before - 1, i);
    *closes = after == iv->paragraph_count || !same_box(iv, i, after);
    return LITRYN_OK;
}

/* Tables (LANGUAGE_12 §8). A table's columns resolve against the measure of its story's columns:
 * its width (that measure, `width`, or a share of the measure), then each column a length, a
 * percentage of the table's width (rounded once) or `fr` parts of what the others leave. The `fr`
 * columns take that rest exactly: each one's edge is the rest scaled by the parts up to it,
 * rounded once, so they sum to it. Without an `fr` column the table is as wide as its columns.
 * `left` places it in the measure by its `align`. False in *fits: wider than the measure. */
static litryn_result table_columns(const litryn_table *t, litryn_layout_unit measure,
                                   litryn_layout_unit edges[LITRYN_TABLE_COLUMNS + 1],
                                   litryn_layout_unit *left, bool *fits)
{
    litryn_layout_unit width = measure;
    if (t->width_kind == 1)
    {
        TRY(litryn_layout_from_length(t->width, &width));
    }
    else if (t->width_kind == 2)
    {
        TRY(litryn_layout_scale_ratio(measure, t->width_share.numerator, t->width_share.denominator,
                                      &width));
    }
    litryn_layout_unit fixed[LITRYN_TABLE_COLUMNS] = {0};
    litryn_layout_unit used = 0;
    litryn_u64 lcm = 1;
    bool fr = false;
    for (unsigned k = 0; k < t->columns; ++k)
    {
        const litryn_table_width *w = &t->column_widths[k];
        if (w->kind == 2)
        {
            fr = true;
            litryn_u64 a = lcm, b = w->share.denominator;
            while (b)
            {
                const litryn_u64 r = a % b;
                a = b;
                b = r;
            }
            if (lcm / a > UINT32_MAX / w->share.denominator)
            {
                return LITRYN_ERROR_LIMIT;
            }
            lcm = lcm / a * w->share.denominator;
            continue;
        }
        if (w->kind == 0)
        {
            TRY(litryn_layout_from_length(w->length, &fixed[k]));
        }
        else
        {
            TRY(litryn_layout_scale_ratio(width, w->share.numerator, w->share.denominator,
                                          &fixed[k]));
        }
        if (fixed[k] > INT64_MAX - used)
        {
            return LITRYN_ERROR_LIMIT;
        }
        used += fixed[k];
    }
    const litryn_layout_unit rest = fr && width > used ? width - used : 0;
    litryn_u64 parts = 0;
    for (unsigned k = 0; k < t->columns; ++k)
    {
        const litryn_table_width *w = &t->column_widths[k];
        if (w->kind == 2)
        {
            const litryn_u64 n = w->share.numerator * (lcm / w->share.denominator);
            if (w->share.numerator > UINT32_MAX || n > UINT64_MAX - parts)
            {
                return LITRYN_ERROR_LIMIT;
            }
            parts += n;
        }
    }
    litryn_u64 reached = 0;
    litryn_layout_unit fr_edge = 0;
    edges[0] = 0;
    for (unsigned k = 0; k < t->columns; ++k)
    {
        const litryn_table_width *w = &t->column_widths[k];
        litryn_layout_unit column = fixed[k];
        if (w->kind == 2)
        {
            reached += w->share.numerator * (lcm / w->share.denominator);
            litryn_layout_unit edge;
            TRY(litryn_layout_scale_ratio(rest, reached, parts, &edge));
            column = edge - fr_edge;
            fr_edge = edge;
        }
        if (column > INT64_MAX - edges[k])
        {
            return LITRYN_ERROR_LIMIT;
        }
        edges[k + 1] = edges[k] + column;
    }
    const litryn_layout_unit total = edges[t->columns];
    *fits = total <= measure;
    *left = !*fits          ? 0
            : t->align == 1 ? (measure - total) / 2
            : t->align == 2 ? measure - total
                            : 0;
    return LITRYN_OK;
}

/* One paragraph's place in a table, or none (table NULL): its table, row and written cell, its
 * cell's edges from the column's left, its insets (top, right, bottom, left) and alignment. */
typedef struct table_place
{
    const litryn_table *table;
    const litryn_table_part *row, *cell;
    size_t table_index, row_part, ordinal;
    litryn_layout_unit left, right, inset[4], measure;
    unsigned char align;
    bool fits;
} table_place;

/* The column a row's cell `ordinal` starts at: its cells stand, in order, in the columns no cell of
 * an earlier row spans into (litryn_table_part.covered). */
static unsigned cell_column(const litryn_table_part *row, unsigned ordinal)
{
    unsigned column = 0;
    for (unsigned k = 0; k <= ordinal && k < row->cells; ++k)
    {
        while (column < LITRYN_TABLE_COLUMNS && (row->covered >> column & 1u))
        {
            ++column;
        }
        column += k < ordinal ? row->spans[k] : 0;
    }
    return column;
}

/* Paragraph i's place in a table; all zero past the paragraphs. */
static litryn_typography_table_place context_table(const litryn_text_itemization_view *iv, size_t i)
{
    return litryn_typography_context_table(
        iv->typography, i < iv->paragraph_count ? litryn_typography_context_at(
                                                      iv->typography, iv->paragraphs[i].context)
                                                : NULL);
}

static litryn_result table_place_of(const litryn_text_itemization_view *iv, size_t i,
                                    const litryn_layout_unit *measures, table_place *out)
{
    *out = (table_place){0};
    const litryn_typography_table_place place = context_table(iv, i);
    if (!place.row)
    {
        return LITRYN_OK;
    }
    const litryn_table_part *row = litryn_typography_table_part_at(iv->typography, place.row);
    const litryn_table *t = row ? litryn_typography_table_at(iv->typography, row->table) : NULL;
    if (!t || place.ordinal >= row->cells)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_table_part *cell =
        place.cell ? litryn_typography_table_part_at(iv->typography, place.cell) : NULL;
    /* Its columns' measure: the narrowest column's, or its span's. */
    const litryn_layout_unit measure = !t->span       ? measures[0]
                                       : t->span > 16 ? measures[17]
                                                      : measures[t->span];
    litryn_layout_unit edges[LITRYN_TABLE_COLUMNS + 1];
    litryn_layout_unit left = 0;
    bool fits = false;
    TRY(table_columns(t, measure, edges, &left, &fits));
    const unsigned start = cell_column(row, place.ordinal);
    const unsigned end = start + row->spans[place.ordinal];
    if (end > t->columns)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (table_place){.table = t,
                         .row = row,
                         .cell = cell,
                         .table_index = row->table,
                         .row_part = place.row,
                         .ordinal = place.ordinal,
                         .left = left + edges[start],
                         .right = left + edges[end],
                         .align = cell ? cell->vertical_align : 0,
                         .measure = measure,
                         .fits = fits};
    const litryn_quantity_length *inset = cell && cell->inset ? cell->box.inset : t->cell_inset;
    for (size_t k = 0; k < 4; ++k)
    {
        if (inset[k].absolute.numerator)
        {
            TRY(litryn_layout_from_length(inset[k], &out->inset[k]));
        }
    }
    return LITRYN_OK;
}

/* The quarter turns of the table cell paragraph i is in (`rotation`, LANGUAGE_12 §8), or zero. */
static unsigned char cell_turn(const litryn_text_itemization_view *iv, size_t i)
{
    const litryn_typography_table_place place = context_table(iv, i);
    const litryn_table_part *cell =
        place.row && place.cell ? litryn_typography_table_part_at(iv->typography, place.cell)
                                : NULL;
    return cell ? cell->turn : 0;
}

/* Whether paragraphs i and j are in one cell (one row of one table and one ordinal), one row, or
 * one table. */
static bool same_cell(const table_place *a, const table_place *b)
{
    return a->table && b->table && a->row_part == b->row_part && a->ordinal == b->ordinal;
}

static bool same_row(const table_place *a, const table_place *b)
{
    return a->table && b->table && a->row_part == b->row_part;
}

static bool same_table(const table_place *a, const table_place *b)
{
    return a->table && b->table && a->table_index == b->table_index;
}

/* The table whose caption paragraph i is, plus one, or zero. */
static size_t caption_table(const litryn_text_itemization_view *iv, size_t i)
{
    const litryn_typography_table_place place = context_table(iv, i);
    return place.row ? 0 : place.table;
}

/* A margin note's place (LANGUAGE_12 §5): beside its anchor line, the first line of the paragraph
 * written after it (its own line, of no extent, when that is elsewhere), in the margin of its page
 * away from the binding (`outside`) or towards it (`inside`); without a binding, outside is the
 * right margin and inside the left. It stands one gutter (its frame's, else 4mm) from its frame's
 * columns, its top at the anchor line's, below the notes before it in that margin on that page and
 * one gutter apart from them, within the page across and above the page's bottom margin. *fits
 * false when it does not. `lowest` holds, per page and side, the bottom reached so far. */
typedef struct margin_reach
{
    size_t page;
    bool right;
    litryn_layout_unit bottom;
} margin_reach;

static litryn_result margin_place(const litryn_publishing *publishing,
                                  const litryn_text_itemization_view *items,
                                  const litryn_text_display_view *display, size_t line,
                                  litryn_vector *lowest, litryn_native_figure *figure, bool *fits)
{
    *fits = false;
    litryn_publishing_view model;
    TRY(litryn_publishing_get(publishing, &model));
    if (!display->line_frames || display->line_frames[line] >= model.frame_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t frame = display->line_frames[line];
    const litryn_publishing_frame *f = &model.frames[frame];
    if (f->page >= model.page_count || !f->columns)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t paragraph = display->lines[line].paragraph;
    /* Its anchor line: the next paragraph's first line, on its page. */
    litryn_layout_unit top = display->lines[line].block_start;
    size_t anchor = SIZE_MAX;
    for (size_t j = 0; j < display->line_count; ++j)
    {
        if (display->lines[j].paragraph == paragraph + 1 &&
            (anchor == SIZE_MAX ||
             display->lines[j].logical_start < display->lines[anchor].logical_start))
        {
            anchor = j;
        }
    }
    if (anchor != SIZE_MAX && display->line_frames[anchor] < model.frame_count &&
        model.frames[display->line_frames[anchor]].page == f->page)
    {
        top = display->lines[anchor].block_start;
    }
    litryn_publishing_column_box first, last;
    TRY(litryn_publishing_column_materialize(publishing, frame, 0, &first));
    TRY(litryn_publishing_column_materialize(publishing, frame, f->columns - 1, &last));
    litryn_page_box paper;
    TRY(litryn_publishing_page_materialize(&model.pages[f->page], &paper));
    litryn_layout_unit gutter = 0, width = 0, height = 0;
    const litryn_quantity_length four_mm = {.absolute = {20, 127, false}, .em = {0, 1, false}};
    TRY(litryn_layout_from_length(f->lengths[LITRYN_PUBLISHING_GUTTER].absolute.numerator
                                      ? f->lengths[LITRYN_PUBLISHING_GUTTER]
                                      : four_mm,
                                  &gutter));
    TRY(litryn_layout_from_length(figure->width, &width));
    TRY(litryn_layout_from_length(figure->height, &height));
    const unsigned char side = model.pages[f->page].side;
    const bool outside = items->paragraphs[paragraph].edge == LITRYN_TEXT_EDGE_OUTSIDE;
    const bool right = side == LITRYN_PUBLISHING_SIDE_LEFT ? !outside : outside;
    const litryn_layout_unit x = right ? last.right + gutter : first.left - gutter - width;
    margin_reach *reaches = lowest->data;
    size_t at = 0;
    while (at < lowest->length && (reaches[at].page != f->page || reaches[at].right != right))
    {
        ++at;
    }
    if (at == lowest->length)
    {
        const margin_reach none = {.page = f->page, .right = right, .bottom = INT64_MIN};
        TRY(litryn_vector_append(lowest, &none, 1));
        reaches = lowest->data;
    }
    if (reaches[at].bottom != INT64_MIN && top < reaches[at].bottom + gutter)
    {
        top = reaches[at].bottom + gutter; /* Below the note before it there. */
    }
    if (x < 0 || x > paper.paper_width - width || top > paper.body_bottom - height)
    {
        return LITRYN_OK;
    }
    reaches[at].bottom = top + height;
    figure->margin = true;
    figure->margin_x = x;
    figure->margin_y = top;
    *fits = true;
    return LITRYN_OK;
}

static litryn_result collect_figures(litryn_allocator a, litryn_native_presentation *p,
                                     const litryn_document_result *document,
                                     const litryn_publishing *publishing,
                                     litryn_native_report *report)
{
    litryn_text_itemization_view items;
    litryn_text_display_view display;
    litryn_result s = litryn_text_itemization_get(
        litryn_content_realization_items(litryn_document_realization(document)), &items);
    if (s == LITRYN_OK)
    {
        s = litryn_text_display_get(litryn_render_frame_display(p->frame), &display);
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&p->figures, a, sizeof(litryn_native_figure),
                               _Alignof(litryn_native_figure));
    }
    litryn_vector margins = {0};
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&margins, a, sizeof(margin_reach), _Alignof(margin_reach));
    }
    for (size_t i = 0; s == LITRYN_OK && i < display.line_count; ++i)
    {
        const size_t paragraph = display.lines[i].paragraph;
        if (paragraph >= items.paragraph_count)
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        const litryn_text_paragraph *q = &items.paragraphs[paragraph];
        if (q->object)
        {
            litryn_native_figure figure = {
                .line = i,
                .width = q->object_width,
                .height = q->object_height,
                .artwork = q->object_artwork,
                .fit = q->object_fit,
                .align = q->object_align,
                .clip = q->object_clip,
                .anchored = (q->object_place & LITRYN_TEXT_OBJECT_ANCHORED) != 0};
            memcpy(figure.resource, q->object_resource, sizeof(figure.resource));
            if (q->edge == LITRYN_TEXT_EDGE_OUTSIDE || q->edge == LITRYN_TEXT_EDGE_INSIDE)
            {
                bool fits = false;
                s = margin_place(publishing, &items, &display, i, &margins, &figure, &fits);
                if (s == LITRYN_OK && !fits)
                {
                    /* Refused at the note: it would leave its page or its margin. */
                    report->hint = LITRYN_PUBLISHING_HINT_MARGIN_NOTE;
                    report->origin = q->marker_origin;
                    report->has_origin = q->marker_origin.length != 0;
                    s = LITRYN_ERROR_INVALID_ARGUMENT;
                }
            }
            s = s == LITRYN_OK ? litryn_vector_append(&p->figures, &figure, 1) : s;
        }
        /* Its inline objects (LANGUAGE_12 §5): each where its one cluster stands. */
        const litryn_glyph_geometry_line *line = &display.lines[i];
        for (size_t at = litryn_text_object_from(&items, line->logical_start);
             s == LITRYN_OK && at < items.object_count &&
             items.objects[at].logical_start < line->logical_start + line->logical_length;
             ++at)
        {
            const litryn_text_object *o = &items.objects[at];
            if (o->math)
            {
                continue; /* Maths paints as its glyphs and rules, never as a figure. */
            }
            for (size_t k = line->first_cluster; k < line->first_cluster + line->cluster_count; ++k)
            {
                const litryn_text_display_cluster c = litryn_text_display_cluster_at(&display, k);
                if (c.logical_start != o->logical_start)
                {
                    continue;
                }
                /* Checked apart from composition: its cell is exactly its width and its line's
                 * box holds its height above the baseline. */
                litryn_layout_unit width = 0, height = 0;
                s = litryn_layout_from_length(o->width, &width);
                if (s == LITRYN_OK)
                {
                    s = litryn_layout_from_length(o->height, &height);
                }
                if (s == LITRYN_OK && (c.geometry.inline_end - c.geometry.inline_start != width ||
                                       line->baseline - line->block_start < height))
                {
                    s = LITRYN_ERROR_INVALID_ARGUMENT;
                }
                if (s != LITRYN_OK)
                {
                    break;
                }
                litryn_native_figure figure = {.line = i,
                                               .width = o->width,
                                               .height = o->height,
                                               .artwork = o->artwork,
                                               .fit = o->fit,
                                               .align = o->align,
                                               .clip = o->clip,
                                               .anchored = true,
                                               .in_line = true,
                                               .inline_start = c.geometry.inline_start};
                memcpy(figure.resource, o->resource, sizeof(figure.resource));
                if (line->turned && cell_turn(&items, paragraph))
                {
                    /* In a turned cell it turns with its text: its line turns as one rigid block,
                     * so its cluster's glyph's turn maps its box too. */
                    if (!c.geometry.glyph_count)
                    {
                        s = LITRYN_ERROR_INVALID_ARGUMENT;
                        break;
                    }
                    const litryn_text_draw d =
                        litryn_text_display_draw_at(&display, c.geometry.first_glyph);
                    const litryn_text_draw_style st =
                        litryn_text_display_style_at(&display, d.style);
                    memcpy(figure.axes, st.axes, sizeof(figure.axes));
                    memcpy(figure.place, st.place, sizeof(figure.place));
                    memcpy(figure.anchor, st.anchor, sizeof(figure.anchor));
                }
                s = litryn_vector_append(&p->figures, &figure, 1);
                break;
            }
        }
    }
    litryn_vector_destroy(&margins);
    return s;
}

/* The runs of paragraphs sharing a box as layout placed them (paragraph_box_sides decides where
 * one opens and closes), each line's run, and a copy of each box they draw, equal boxes once. */
/* Whether a paragraph is a footnote's body: a \\footnote's context holds it. */
static bool footnote_body(const litryn_text_itemization_view *items, size_t paragraph)
{
    for (size_t at = items->paragraphs[paragraph].context; at != LITRYN_TYPOGRAPHY_NONE;)
    {
        const litryn_typography_context *c = litryn_typography_context_at(items->typography, at);
        if (!c || (c->parent != LITRYN_TYPOGRAPHY_NONE && c->parent >= at))
        {
            return false;
        }
        if (c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE)
        {
            return true;
        }
        at = c->parent;
    }
    return false;
}

static litryn_result collect_boxes(litryn_allocator a, litryn_native_presentation *p,
                                   const litryn_document_result *document)
{
    litryn_text_itemization_view items;
    litryn_text_display_view display;
    TRY(litryn_text_itemization_get(
        litryn_content_realization_items(litryn_document_realization(document)), &items));
    TRY(litryn_text_display_get(litryn_render_frame_display(p->frame), &display));
    bool any = false;
    for (size_t i = 0; i < items.paragraph_count && !any; ++i)
    {
        any = paragraph_box(&items, i) != NULL;
    }
    if (!any)
    {
        return LITRYN_OK;
    }
    TRY(litryn_vector_init(&p->boxes, a, sizeof(litryn_paragraph_box),
                           _Alignof(litryn_paragraph_box)));
    TRY(litryn_vector_init(&p->box_runs, a, sizeof(litryn_native_box_run),
                           _Alignof(litryn_native_box_run)));
    TRY(litryn_vector_init(&p->line_runs, a, sizeof(size_t), _Alignof(size_t)));
    size_t *runs = NULL; /* Per input paragraph: one more than its run, or zero. */
    TRY(litryn_allocate(a, items.paragraph_count * sizeof(size_t), _Alignof(size_t),
                        (void **)&runs));
    litryn_result s = LITRYN_OK;
    size_t open = 0;
    for (size_t i = 0; s == LITRYN_OK && i < items.paragraph_count; ++i)
    {
        runs[i] = 0;
        const litryn_paragraph_box *box = paragraph_box(&items, i);
        if (!box || items.paragraphs[i].list_marker)
        {
            continue; /* A marker takes its item's run, below. */
        }
        litryn_layout_unit sides[4] = {0};
        bool opens = false, closes = false;
        s = paragraph_box_sides(&items, i, sides, &opens, &closes);
        if (s == LITRYN_OK && (opens || !open))
        {
            const litryn_paragraph_box *copies = p->boxes.data;
            size_t copy = 0;
            while (copy < p->boxes.length && !litryn_paragraph_box_equal(&copies[copy], box))
            {
                ++copy;
            }
            if (copy == p->boxes.length)
            {
                s = litryn_vector_append(&p->boxes, box, 1);
            }
            const litryn_native_box_run run = {
                .box = copy, .first = SIZE_MAX, .text_left = INT64_MAX, .text_right = INT64_MIN};
            s = s == LITRYN_OK ? litryn_vector_append(&p->box_runs, &run, 1) : s;
            open = p->box_runs.length;
        }
        runs[i] = open;
        open = closes ? 0 : open;
    }
    for (size_t i = items.paragraph_count; i-- > 0;)
    {
        /* A marker belongs to the run of the item it hangs in. */
        if (items.paragraphs[i].list_marker && i + 1 < items.paragraph_count)
        {
            runs[i] = runs[i + 1];
        }
    }
    /* A footnote area (LANGUAGE_12 §8) is a box of its own: the rule over its notes stands at
     * the top of each area, a carried note's too. */
    size_t area_run = 0, area_of = 0;
    litryn_line_box area = {0};
    for (size_t l = 0; s == LITRYN_OK && l < display.line_count; ++l)
    {
        const litryn_glyph_geometry_line *line = &display.lines[l];
        size_t run = line->paragraph < items.paragraph_count ? runs[line->paragraph] : 0;
        if (run && display.line_boxes && footnote_body(&items, line->paragraph))
        {
            const litryn_line_box column =
                display.line_columns ? display.line_columns[l] : display.line_boxes[l];
            if (!area_run || area_of != run || column.page != area.page ||
                column.frame != area.frame || column.left != area.left || column.top != area.top)
            {
                litryn_native_box_run copy =
                    ((const litryn_native_box_run *)p->box_runs.data)[run - 1];
                copy.first = SIZE_MAX;
                copy.text_left = INT64_MAX;
                copy.text_right = INT64_MIN;
                s = litryn_vector_append(&p->box_runs, &copy, 1);
                area_run = p->box_runs.length;
                area_of = run;
                area = column;
            }
            run = area_run;
        }
        s = s == LITRYN_OK ? litryn_vector_append(&p->line_runs, &run, 1) : s;
        if (s != LITRYN_OK || !run || !display.line_boxes)
        {
            continue;
        }
        litryn_native_box_run *r = &((litryn_native_box_run *)p->box_runs.data)[run - 1];
        if (r->first == SIZE_MAX)
        {
            r->first = r->last = line->input_line;
        }
        r->first = line->input_line < r->first ? line->input_line : r->first;
        r->last = line->input_line > r->last ? line->input_line : r->last;
        if (line->cluster_count)
        {
            const litryn_line_box *columns =
                display.line_columns ? display.line_columns : display.line_boxes;
            const litryn_layout_unit left = line->inline_origin - columns[l].left;
            const litryn_layout_unit right = left + line->logical_inline_advance;
            r->text_left = left < r->text_left ? left : r->text_left;
            r->text_right = right > r->text_right ? right : r->text_right;
        }
    }
    litryn_deallocate(a, runs, items.paragraph_count * sizeof(size_t), _Alignof(size_t));
    return s;
}

/* Append one table part's paint: `box`, masked to its fill (paint 1), its stroke (2) or both. */
static litryn_result table_part(litryn_native_presentation *p, size_t line,
                                const litryn_paragraph_box *box, unsigned paint,
                                const litryn_layout_unit rect[4])
{
    litryn_paragraph_box copy = *box;
    copy.paint.paints &= (unsigned char)((paint & 1 ? LITRYN_PUBLISHING_FILLED : 0u) |
                                         (paint & 2 ? LITRYN_PUBLISHING_STROKED : 0u));
    if (!(paint & 2))
    {
        copy.edged = false;
        copy.edges = (litryn_publishing_stroke_edges){0};
    }
    if (!copy.paint.paints || rect[0] >= rect[2] || rect[1] >= rect[3])
    {
        return LITRYN_OK;
    }
    const litryn_paragraph_box *copies = p->boxes.data;
    size_t at = 0;
    while (at < p->boxes.length && !litryn_paragraph_box_equal(&copies[at], &copy))
    {
        ++at;
    }
    if (at == p->boxes.length)
    {
        TRY(litryn_vector_append(&p->boxes, &copy, 1));
    }
    const litryn_native_table_paint record = {
        .line = line, .box = at, .rect = {rect[0], rect[1], rect[2], rect[3]}};
    return litryn_vector_append(&p->table_paints, &record, 1);
}

/* A rule (LANGUAGE_12 §8, `row-rule`, `column-rule`) as one edge of a box: 1 right, 2 bottom. */
static litryn_paragraph_box table_rule_box(const litryn_paragraph_box *base,
                                           const litryn_publishing_stroke_edge *rule, unsigned edge)
{
    litryn_paragraph_box box = *base;
    box.paint.paints = LITRYN_PUBLISHING_STROKED;
    box.paint.corner = (litryn_publishing_corner){0};
    box.edged = true;
    box.edges = (litryn_publishing_stroke_edges){.written = (unsigned char)(1u << edge)};
    box.edges.edge[edge] = *rule;
    return box;
}

/* One placed row of a table (LANGUAGE_12 §8): its paragraphs [first, end), and its top and bottom
 * as layout placed it. */
typedef struct placed_row
{
    size_t first, end;
    litryn_layout_unit top, bottom;
    bool header, footer;
} placed_row;

/* The row whose first paragraph is `first`, of paragraphs before `end`, as layout placed it: a
 * cell starts its inset above its first line and ends its inset below its last; the row is its
 * tallest cell or its least height, cells spanning rows apart; its first cell that spans no rows,
 * aligned to the center or bottom, sat that much lower. A cell spanning rows down to it may make
 * it deeper (collect_table). `lines` holds each paragraph's first and last display line. */
static litryn_result measure_row(const litryn_text_itemization_view *iv,
                                 const litryn_text_display_view *d, size_t first, size_t end,
                                 const size_t (*lines)[2], const litryn_layout_unit *measure,
                                 placed_row *out)
{
    table_place place;
    TRY(table_place_of(iv, first, measure, &place));
    const size_t row_part = place.row_part;
    litryn_layout_unit least = 0;
    if (place.row->min_height.absolute.numerator)
    {
        TRY(litryn_layout_from_length(place.row->min_height, &least));
    }
    litryn_layout_unit tallest = 0, first_height = 0;
    unsigned char first_align = 0;
    litryn_layout_unit first_top = 0;
    bool measured = false;
    size_t at = first;
    while (at < end)
    {
        table_place cell;
        TRY(table_place_of(iv, at, measure, &cell));
        if (cell.row_part != row_part)
        {
            break;
        }
        size_t last = at;
        while (last + 1 < end)
        {
            table_place next;
            TRY(table_place_of(iv, last + 1, measure, &next));
            if (!same_cell(&cell, &next))
            {
                break;
            }
            ++last;
        }
        const litryn_layout_unit cell_top = d->lines[lines[at][0]].block_start - cell.inset[0];
        /* A quarter-turned cell's lines lie across it: it stands its measure (the length its lines
         * turn in, on each of them) and its insets deep. */
        const litryn_layout_unit cell_height =
            cell.cell && (cell.cell->turn & 1u)
                ? d->lines[lines[at][0]].turn_measure + cell.inset[0] + cell.inset[2]
                : d->lines[lines[last][1]].block_end + cell.inset[2] - cell_top;
        /* A cell spanning rows stands down to its last row's foot: not this row's measure. */
        if (!(cell.cell && cell.cell->row_span > 1))
        {
            if (!measured)
            {
                first_top = cell_top;
                first_height = cell_height;
                first_align = cell.align;
                measured = true;
            }
            tallest = cell_height > tallest ? cell_height : tallest;
        }
        at = last + 1;
    }
    const litryn_layout_unit height = least > tallest ? least : tallest;
    const litryn_layout_unit room = height - first_height;
    const litryn_layout_unit top = first_top - (first_align == 2   ? room
                                                : first_align == 1 ? room / 2
                                                                   : 0);
    *out = (placed_row){.first = first,
                        .end = at,
                        .top = top,
                        .bottom = top + height,
                        .header = place.row->header,
                        .footer = place.row->footer};
    return LITRYN_OK;
}

/* One part of a table as layout placed it, rows [rows, + count) all in the column of display line
 * `anchor`, its first, header and footer rows repeated there included: its parts in paint order,
 * the table's fill, rows' fills (each over its alternate fill), cells' fills, the inner rules,
 * cells', rows' and the table's strokes. Each part is drawn as a whole table: its fill, outer
 * stroke and corners close where it breaks; a row rule stands between its rows. */
static litryn_result paint_table(litryn_native_presentation *p,
                                 const litryn_text_itemization_view *iv,
                                 const litryn_text_display_view *d, const placed_row *rows,
                                 size_t count, size_t anchor)
{
    const litryn_line_box column = d->line_boxes[anchor];
    /* Resolved as layout resolved it: against the thread's narrowest column, or its span's, from
     * this column's left. */
    const litryn_layout_unit *measure = p->table_spans;
    table_place place;
    TRY(table_place_of(iv, rows[0].first, measure, &place));
    const litryn_table *t = place.table;
    litryn_layout_unit edges[LITRYN_TABLE_COLUMNS + 1], left = 0;
    bool fits = false;
    TRY(table_columns(t, place.measure, edges, &left, &fits));
    const litryn_layout_unit x0 = column.left + left, x1 = x0 + edges[t->columns];
    const litryn_layout_unit whole[4] = {x0, rows[0].top, x1, rows[count - 1].bottom};
    TRY(table_part(p, anchor, &t->box, 1, whole));
    /* The rows' fills, then the cells' (so a cell spanning rows covers them), then the rules and
     * strokes. */
    for (unsigned pass = 0; pass < 3; ++pass)
    {
        for (size_t r = 0; r < count; ++r)
        {
            TRY(table_place_of(iv, rows[r].first, measure, &place));
            const litryn_table_part *row = place.row;
            const litryn_layout_unit band[4] = {x0, rows[r].top, x1, rows[r].bottom};
            if (pass == 0)
            {
                /* Every other body row's alternate fill, under its own (LANGUAGE_12 §8),
                 * counted in the table from its first body row, so across breaks. */
                if (t->alternating && !row->header && !row->footer &&
                    (row->ordinal - t->header_rows) % 2 == 1)
                {
                    TRY(table_part(p, anchor, &t->alternate, 1, band));
                }
                TRY(table_part(p, anchor, &row->box, 1, band));
                continue;
            }
            /* Its written cells, from the row's paragraphs. */
            const litryn_table_part *written[LITRYN_TABLE_COLUMNS] = {0};
            for (size_t i = rows[r].first; i < rows[r].end; ++i)
            {
                table_place cell;
                TRY(table_place_of(iv, i, measure, &cell));
                if (cell.cell && cell.ordinal < LITRYN_TABLE_COLUMNS)
                {
                    written[cell.ordinal] = cell.cell;
                }
            }
            /* Its cells, the written ones' boxes: fills, then the inner rules and strokes. A cell
             * spanning rows stands down to its last row's foot. */
            for (unsigned k = 0; k < row->cells; ++k)
            {
                const unsigned start = cell_column(row, k), end = start + row->spans[k];
                const size_t down =
                    written[k] && written[k]->row_span > 1 ? r + written[k]->row_span - 1 : r;
                const litryn_layout_unit rect[4] = {x0 + edges[start], rows[r].top, x0 + edges[end],
                                                    rows[down < count ? down : count - 1].bottom};
                if (pass == 2 && t->column_rule && end < t->columns)
                {
                    const litryn_paragraph_box rule = table_rule_box(&t->box, &t->rules[1], 1);
                    TRY(table_part(p, anchor, &rule, 2, rect));
                }
                if (written[k])
                {
                    TRY(table_part(p, anchor, &written[k]->box, pass, rect));
                }
            }
            if (pass == 2 && t->row_rule && r + 1 < count)
            {
                /* Between this row and the next, but across a cell spanning both. */
                table_place below;
                TRY(table_place_of(iv, rows[r + 1].first, measure, &below));
                const litryn_paragraph_box rule = table_rule_box(&t->box, &t->rules[0], 2);
                for (unsigned c = 0; c < t->columns;)
                {
                    unsigned e = c;
                    while (e < t->columns && !(below.row->covered >> e & 1u))
                    {
                        ++e;
                    }
                    if (e > c)
                    {
                        const litryn_layout_unit run[4] = {x0 + edges[c], rows[r].top,
                                                           x0 + edges[e], rows[r].bottom};
                        TRY(table_part(p, anchor, &rule, 2, run));
                    }
                    c = e + 1;
                }
            }
        }
    }
    for (size_t r = 0; r < count; ++r)
    {
        TRY(table_place_of(iv, rows[r].first, measure, &place));
        const litryn_layout_unit band[4] = {x0, rows[r].top, x1, rows[r].bottom};
        TRY(table_part(p, anchor, &place.row->box, 2, band));
    }
    return table_part(p, anchor, &t->box, 2, whole);
}

/* A cell spanning rows as layout placed it: the last row it spans, its top (its first row's) and
 * its depth. */
typedef struct span_down
{
    size_t last;
    litryn_layout_unit top, height;
} span_down;

/* Whether two display lines stand in one column: its box, page and frame. */
static bool one_column(litryn_line_box a, litryn_line_box b)
{
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom &&
           a.page == b.page && a.frame == b.frame;
}

/* One table, paragraphs [first, end), as layout placed it (LANGUAGE_12 §8): its placed rows, a
 * part for each column they stand in (rows break apart only between rows), each part's paint
 * anchored at its first line. Rows past an overset one are not painted. */
static litryn_result collect_table(litryn_allocator a, litryn_native_presentation *p,
                                   const litryn_text_itemization_view *iv,
                                   const litryn_text_display_view *d, size_t first, size_t end,
                                   const size_t (*lines)[2])
{
    const size_t capacity = end - first;
    placed_row *rows = NULL;
    TRY(litryn_allocate(a, capacity * sizeof(*rows), _Alignof(placed_row), (void **)&rows));
    size_t count = 0;
    litryn_result s = LITRYN_OK;
    for (size_t i = first; s == LITRYN_OK && i < end;)
    {
        placed_row row;
        bool placed = true;
        table_place here, next;
        s = table_place_of(iv, i, p->table_spans, &here);
        size_t row_end = i;
        while (s == LITRYN_OK && row_end < end)
        {
            s = table_place_of(iv, row_end, p->table_spans, &next);
            if (s != LITRYN_OK || !same_row(&here, &next))
            {
                break;
            }
            placed &= lines[row_end][0] != SIZE_MAX;
            ++row_end;
        }
        if (s != LITRYN_OK || !placed)
        {
            break;
        }
        s = measure_row(iv, d, i, row_end, lines, p->table_spans, &row);
        if (s == LITRYN_OK)
        {
            rows[count++] = row;
        }
        i = row_end;
    }
    /* Rows of one part stand each where the one before ends; a row a cell spans down to ends no
     * higher than that cell (LANGUAGE_12 §8). At most a cell a column spans rows at once. */
    span_down spanning[LITRYN_TABLE_COLUMNS];
    size_t spans = 0;
    for (size_t r = 0; s == LITRYN_OK && r < count; ++r)
    {
        if (r && one_column(d->line_boxes[lines[rows[r].first][0]],
                            d->line_boxes[lines[rows[r - 1].first][0]]))
        {
            const litryn_layout_unit height = rows[r].bottom - rows[r].top;
            rows[r].top = rows[r - 1].bottom;
            rows[r].bottom = rows[r].top + height;
        }
        for (size_t k = 0; k < spans;)
        {
            if (spanning[k].last != r)
            {
                ++k;
                continue;
            }
            const litryn_layout_unit bottom = spanning[k].top + spanning[k].height;
            rows[r].bottom = bottom > rows[r].bottom ? bottom : rows[r].bottom;
            spanning[k] = spanning[--spans];
        }
        for (size_t i = rows[r].first; s == LITRYN_OK && i < rows[r].end;)
        {
            table_place cell, next;
            s = table_place_of(iv, i, p->table_spans, &cell);
            size_t last = i;
            while (s == LITRYN_OK && last + 1 < rows[r].end)
            {
                s = table_place_of(iv, last + 1, p->table_spans, &next);
                if (s != LITRYN_OK || !same_cell(&cell, &next))
                {
                    break;
                }
                ++last;
            }
            if (s == LITRYN_OK && cell.cell && cell.cell->row_span > 1 &&
                spans < LITRYN_TABLE_COLUMNS)
            {
                /* A quarter-turned cell is its measure and its insets deep (measure_row). */
                spanning[spans++] = (span_down){
                    .last = r + cell.cell->row_span - 1,
                    .top = rows[r].top,
                    .height =
                        cell.cell->turn & 1u
                            ? d->lines[lines[i][0]].turn_measure + cell.inset[0] + cell.inset[2]
                            : d->lines[lines[last][1]].block_end + cell.inset[2] -
                                  (d->lines[lines[i][0]].block_start - cell.inset[0])};
            }
            i = last + 1;
        }
    }
    /* Its header rows, placed at its start, and its footer rows, when placed, at its end. */
    size_t heads = 0, feet = 0;
    while (heads < count && rows[heads].header)
    {
        ++heads;
    }
    while (feet < count - heads && rows[count - 1 - feet].footer)
    {
        ++feet;
    }
    const placed_row *head = rows, *foot = rows + count - feet;
    const litryn_layout_unit header = heads ? head[heads - 1].bottom - head[0].top : 0;
    /* Each part's rows as painted: the header rows repeated above it and the footer rows below. */
    const size_t most = count + heads + feet;
    placed_row *painted = NULL;
    if (s == LITRYN_OK && count)
    {
        s = litryn_allocate(a, most * sizeof(*painted), _Alignof(placed_row), (void **)&painted);
    }
    for (size_t r = 0; s == LITRYN_OK && r < count;)
    {
        const litryn_line_box column = d->line_boxes[lines[rows[r].first][0]];
        size_t e = r + 1;
        while (e < count && one_column(d->line_boxes[lines[rows[e].first][0]], column))
        {
            ++e;
        }
        const size_t anchor = lines[rows[r].first][0];
        const size_t last = lines[rows[e - 1].end - 1][1];
        size_t n = 0;
        /* A part after a break: the header rows stand at its top, the room layout left. */
        const bool headed = r && heads && rows[r].top - header >= column.top;
        const bool footed = e < count && feet && rows[count - 1].footer && e <= count - feet;
        for (size_t k = 0; headed && k < heads; ++k)
        {
            const litryn_layout_unit shift = rows[r].top - header - head[0].top;
            painted[n] = head[k];
            painted[n].top += shift;
            painted[n++].bottom += shift;
        }
        for (size_t k = r; k < e; ++k)
        {
            painted[n++] = rows[k];
        }
        for (size_t k = 0; footed && k < feet; ++k)
        {
            const litryn_layout_unit shift = rows[e - 1].bottom - foot[0].top;
            painted[n] = foot[k];
            painted[n].top += shift;
            painted[n++].bottom += shift;
        }
        /* Their lines painted again there, moved as their rows are. */
        for (size_t side = 0; side < 2 && s == LITRYN_OK; ++side)
        {
            const placed_row *from = side ? foot : head;
            const size_t rows_count = side ? feet : heads;
            if (!(side ? footed : headed) || !rows_count)
            {
                continue;
            }
            const litryn_line_box at = d->line_boxes[lines[from[0].first][0]];
            /* The band they stand in, read-only for a point there. */
            const litryn_inspection_band band = {
                .line = side ? last : anchor,
                .top = side ? rows[e - 1].bottom : rows[r].top - header,
                .bottom = side ? rows[e - 1].bottom + from[rows_count - 1].bottom - from[0].top
                               : rows[r].top};
            s = litryn_vector_append(&p->table_bands, &band, 1);
            const litryn_native_table_repeat base = {.anchor = side ? last : anchor,
                                                     .page = column.page,
                                                     .inline_offset = column.left - at.left,
                                                     .block_offset =
                                                         side ? rows[e - 1].bottom - from[0].top
                                                              : rows[r].top - header - from[0].top,
                                                     .after = side != 0};
            for (size_t i = from[0].first; s == LITRYN_OK && i < from[rows_count - 1].end; ++i)
            {
                for (size_t l = lines[i][0]; s == LITRYN_OK && l <= lines[i][1]; ++l)
                {
                    litryn_native_table_repeat repeat = base;
                    repeat.line = l;
                    s = litryn_vector_append(&p->table_repeats, &repeat, 1);
                }
            }
        }
        const size_t from = p->table_paints.length;
        s = s == LITRYN_OK ? paint_table(p, iv, d, painted, n, anchor) : s;
        if (s == LITRYN_OK && p->table_paints.length > from)
        {
            ((size_t *)p->line_tables.data)[anchor] = from + 1;
        }
        r = e;
    }
    if (painted)
    {
        litryn_deallocate(a, painted, most * sizeof(*painted), _Alignof(placed_row));
    }
    litryn_deallocate(a, rows, capacity * sizeof(*rows), _Alignof(placed_row));
    return s;
}

/* Every table of the story as layout placed it (LANGUAGE_12 §8): its parts' paint, and for each
 * part's first placed line, one more than its first record. */
static litryn_result collect_tables(litryn_allocator a, litryn_native_presentation *p,
                                    const litryn_document_result *document)
{
    litryn_text_itemization_view items;
    litryn_text_display_view display;
    TRY(litryn_text_itemization_get(
        litryn_content_realization_items(litryn_document_realization(document)), &items));
    TRY(litryn_text_display_get(litryn_render_frame_display(p->frame), &display));
    if (!items.typography || !litryn_typography_table_at(items.typography, 0) ||
        !display.line_boxes)
    {
        return LITRYN_OK;
    }
    TRY(litryn_vector_init(&p->table_paints, a, sizeof(litryn_native_table_paint),
                           _Alignof(litryn_native_table_paint)));
    TRY(litryn_vector_init(&p->table_repeats, a, sizeof(litryn_native_table_repeat),
                           _Alignof(litryn_native_table_repeat)));
    TRY(litryn_vector_init(&p->table_bands, a, sizeof(litryn_inspection_band),
                           _Alignof(litryn_inspection_band)));
    TRY(litryn_vector_init(&p->line_tables, a, sizeof(size_t), _Alignof(size_t)));
    if (!p->boxes.element_size)
    {
        TRY(litryn_vector_init(&p->boxes, a, sizeof(litryn_paragraph_box),
                               _Alignof(litryn_paragraph_box)));
    }
    const size_t zero = 0;
    for (size_t l = 0; l < display.line_count; ++l)
    {
        TRY(litryn_vector_append(&p->line_tables, &zero, 1));
    }
    /* Each paragraph's first and last display line; SIZE_MAX when it has none. */
    size_t (*lines)[2] = NULL;
    TRY(litryn_allocate(a, items.paragraph_count * sizeof(*lines), _Alignof(size_t),
                        (void **)&lines));
    for (size_t i = 0; i < items.paragraph_count; ++i)
    {
        lines[i][0] = lines[i][1] = SIZE_MAX;
    }
    for (size_t l = 0; l < display.line_count; ++l)
    {
        const size_t paragraph = display.lines[l].paragraph;
        if (paragraph < items.paragraph_count)
        {
            lines[paragraph][0] = lines[paragraph][0] == SIZE_MAX ? l : lines[paragraph][0];
            lines[paragraph][1] = l;
        }
    }
    litryn_result s = LITRYN_OK;
    for (size_t i = 0; s == LITRYN_OK && i < items.paragraph_count;)
    {
        table_place here;
        s = table_place_of(&items, i, p->table_spans, &here);
        if (s != LITRYN_OK || !here.table)
        {
            ++i;
            continue;
        }
        size_t end = i + 1;
        while (s == LITRYN_OK && end < items.paragraph_count)
        {
            table_place next;
            s = table_place_of(&items, end, p->table_spans, &next);
            if (s != LITRYN_OK || !same_table(&here, &next))
            {
                break;
            }
            ++end;
        }
        if (s == LITRYN_OK)
        {
            s = collect_table(a, p, &items, &display, i, end, (const size_t (*)[2])lines);
        }
        i = end;
    }
    litryn_deallocate(a, lines, items.paragraph_count * sizeof(*lines), _Alignof(size_t));
    return s;
}

/* The nearest enclosing construct of one of the two forms, authored or generated: its handle, or
 * its context when a call built it. Contexts are the tree realization made, so this reads what the
 * text really sits in, including text a \\ref generated. */
static litryn_result enclosing(const litryn_typography_result *typography,
                               const litryn_authored_result *authored, size_t context,
                               litryn_authored_core_form first, litryn_authored_core_form second,
                               litryn_typography_semantic generated_first,
                               litryn_typography_semantic generated_second,
                               litryn_authored_handle *out, size_t *out_generated)
{
    *out = litryn_authored_handle_null();
    *out_generated = SIZE_MAX;
    while (context != LITRYN_TYPOGRAPHY_NONE)
    {
        const litryn_typography_context *c = litryn_typography_context_at(typography, context);
        if (!c)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (c->semantic == generated_first || c->semantic == generated_second)
        {
            *out_generated = context;
            return LITRYN_OK;
        }
        if (c->identity.domain == LITRYN_FLOW_AUTHORED && litryn_authored_handle_is_valid(c->owner))
        {
            litryn_authored_node_info info;
            TRY(litryn_authored_result_node(authored, c->owner, &info));
            if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
            {
                litryn_authored_construct_info construct;
                TRY(litryn_authored_result_construct(authored, c->owner, &construct));
                if (construct.core_form == first || construct.core_form == second)
                {
                    *out = c->owner;
                    return LITRYN_OK;
                }
            }
        }
        context = c->parent;
    }
    return LITRYN_OK;
}

/* The list and item constructs a paragraph sits in, outermost first, and its figure and caption. */
#define STORY_PATH (2 * LITRYN_SEMANTIC_MAX_LIST_DEPTH + 14)

typedef struct story_path
{
    /* Lists and items, the \\quote blocks around them and the table a paragraph is in (its table,
     * section, row and cell), outermost first. */
    litryn_authored_handle nodes[STORY_PATH];
    /* Its context, when built by a call; a table level's identity (table_level). */
    size_t generated[STORY_PATH];
    bool items[STORY_PATH];
    bool quotes[STORY_PATH];
    size_t contexts[STORY_PATH];     /* Each level's own context, while the path is built. */
    unsigned char roles[STORY_PATH]; /* A table level's litryn_text_svg_role, else zero. */
    unsigned row_spans[STORY_PATH];  /* A cell's rows and columns spanned. */
    unsigned column_spans[STORY_PATH];
    size_t depth;
    litryn_authored_handle figure;
    size_t generated_figure;
    bool caption;
} story_path;

/* A table level's identity in a path, apart from every context index: its kind (0 table, 1 its
 * header, body or footer rows, 2 a row, 3 a cell) and what names it in the typography result. */
static size_t table_level(unsigned kind, size_t id)
{
    return SIZE_MAX / 2 + id * 4 + kind;
}

static litryn_result path_levels(const litryn_typography_result *typography,
                                 const litryn_authored_result *authored, size_t context,
                                 story_path *out)
{
    *out = (story_path){.figure = litryn_authored_handle_null(), .generated_figure = SIZE_MAX};
    const size_t capacity = sizeof(out->nodes) / sizeof(out->nodes[0]) - 4;
    const size_t paragraph = context;
    while (context != LITRYN_TYPOGRAPHY_NONE)
    {
        const litryn_typography_context *c = litryn_typography_context_at(typography, context);
        if (!c)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if ((c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_LIST ||
             c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_ITEM) &&
            out->depth < capacity)
        {
            out->nodes[out->depth] = litryn_authored_handle_null();
            out->generated[out->depth] = context;
            out->quotes[out->depth] = false;
            out->contexts[out->depth] = context;
            out->items[out->depth++] = c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_ITEM;
        }
        if (c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_QUOTE && out->depth < capacity)
        {
            const bool made = c->identity.domain != LITRYN_FLOW_AUTHORED;
            out->nodes[out->depth] = made ? litryn_authored_handle_null() : c->owner;
            out->generated[out->depth] = made ? context : SIZE_MAX;
            out->items[out->depth] = false;
            out->contexts[out->depth] = context;
            out->quotes[out->depth++] = true;
        }
        if (c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE && out->depth < capacity)
        {
            /* A footnote's paragraphs read in its Note (LANGUAGE_12 §7: tags from structure). */
            const bool made = c->identity.domain != LITRYN_FLOW_AUTHORED;
            out->nodes[out->depth] = made ? litryn_authored_handle_null() : c->owner;
            out->generated[out->depth] = made ? context : SIZE_MAX;
            out->items[out->depth] = out->quotes[out->depth] = false;
            out->contexts[out->depth] = context;
            out->roles[out->depth++] = LITRYN_TEXT_SVG_ROLE_NOTE;
        }
        out->caption |= c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_CAPTION;
        if (c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_FIGURE)
        {
            out->generated_figure = context;
        }
        if (c->identity.domain == LITRYN_FLOW_AUTHORED && litryn_authored_handle_is_valid(c->owner))
        {
            litryn_authored_node_info info;
            TRY(litryn_authored_result_node(authored, c->owner, &info));
            if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
            {
                litryn_authored_construct_info construct;
                TRY(litryn_authored_result_construct(authored, c->owner, &construct));
                const litryn_authored_core_form form = construct.core_form;
                if ((form == LITRYN_AUTHORED_CORE_LIST || form == LITRYN_AUTHORED_CORE_ITEM) &&
                    out->depth < capacity)
                {
                    out->nodes[out->depth] = c->owner;
                    out->generated[out->depth] = SIZE_MAX;
                    out->quotes[out->depth] = false;
                    out->contexts[out->depth] = context;
                    out->items[out->depth++] = form == LITRYN_AUTHORED_CORE_ITEM;
                }
                out->caption |= form == LITRYN_AUTHORED_CORE_CAPTION;
                if (form == LITRYN_AUTHORED_CORE_FIGURE)
                {
                    out->figure = c->owner;
                }
            }
        }
        context = c->parent;
    }
    for (size_t i = 0; i < out->depth / 2; ++i)
    {
        const litryn_authored_handle node = out->nodes[i];
        const bool item = out->items[i];
        const bool quote = out->quotes[i];
        const size_t generated = out->generated[i];
        out->nodes[i] = out->nodes[out->depth - 1 - i];
        out->items[i] = out->items[out->depth - 1 - i];
        out->quotes[i] = out->quotes[out->depth - 1 - i];
        out->quotes[out->depth - 1 - i] = quote;
        out->generated[i] = out->generated[out->depth - 1 - i];
        out->generated[out->depth - 1 - i] = generated;
        out->nodes[out->depth - 1 - i] = node;
        out->items[out->depth - 1 - i] = item;
        const size_t own = out->contexts[i];
        out->contexts[i] = out->contexts[out->depth - 1 - i];
        out->contexts[out->depth - 1 - i] = own;
        const unsigned char role = out->roles[i];
        out->roles[i] = out->roles[out->depth - 1 - i];
        out->roles[out->depth - 1 - i] = role;
    }
    /* A table's levels (LANGUAGE_12 §8) stand inside the levels around the table and around
     * those inside its cell: the table, then for a cell's paragraph its header, body or footer
     * rows, its row and its cell, a cell taking its spans; a caption's only the table. */
    const litryn_typography_table_place place = litryn_typography_context_table(
        typography, litryn_typography_context_at(typography, paragraph));
    if (!place.table)
    {
        return LITRYN_OK;
    }
    const litryn_table *table = litryn_typography_table_at(typography, place.table - 1);
    const litryn_table_part *row =
        place.row ? litryn_typography_table_part_at(typography, place.row) : NULL;
    const litryn_table_part *cell =
        place.cell ? litryn_typography_table_part_at(typography, place.cell) : NULL;
    if (!table || (place.row && (!row || place.ordinal >= row->cells)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t at = 0;
    while (at < out->depth &&
           !litryn_typography_context_table(
                typography, litryn_typography_context_at(typography, out->contexts[at]))
                .table)
    {
        ++at;
    }
    const size_t levels = place.row ? 4 : 1;
    for (size_t k = out->depth; k-- > at;)
    {
        out->nodes[k + levels] = out->nodes[k];
        out->generated[k + levels] = out->generated[k];
        out->items[k + levels] = out->items[k];
        out->quotes[k + levels] = out->quotes[k];
        out->contexts[k + levels] = out->contexts[k];
        out->roles[k + levels] = out->roles[k];
    }
    const unsigned section = row && row->header ? 0 : row && row->footer ? 2 : 1;

    const struct
    {
        unsigned char role;
        size_t identity;
    } inserted[4] = {
        {LITRYN_TEXT_SVG_ROLE_TABLE, table_level(0, place.table)},
        {(unsigned char)(LITRYN_TEXT_SVG_ROLE_THEAD + section),
         table_level(1, place.table * 3 + section)},
        {LITRYN_TEXT_SVG_ROLE_TR, table_level(2, place.row)},
        {(unsigned char)(row && row->header ? LITRYN_TEXT_SVG_ROLE_TH : LITRYN_TEXT_SVG_ROLE_TD),
         table_level(3, place.row * LITRYN_TABLE_COLUMNS + place.ordinal)},
    };

    for (size_t k = 0; k < levels; ++k)
    {
        out->nodes[at + k] = litryn_authored_handle_null();
        out->generated[at + k] = inserted[k].identity;
        out->items[at + k] = out->quotes[at + k] = false;
        out->contexts[at + k] = paragraph;
        out->roles[at + k] = inserted[k].role;
        out->row_spans[at + k] = k == 3 && cell ? cell->row_span : 0;
        out->column_spans[at + k] = k == 3 ? row->spans[place.ordinal] : 0;
    }
    out->depth += levels;
    return LITRYN_OK;
}

/* The levels a paragraph reads in. A footnote's paragraphs read in its Note, wherever the note was
 * written: the lists, quotes, table and figure around its \\footnote are its mark's paragraph's. */
static litryn_result paragraph_path(const litryn_typography_result *typography,
                                    const litryn_authored_result *authored, size_t context,
                                    story_path *out)
{
    TRY(path_levels(typography, authored, context, out));
    size_t note = SIZE_MAX;
    for (size_t k = 0; k < out->depth; ++k)
    {
        note = out->roles[k] == LITRYN_TEXT_SVG_ROLE_NOTE ? k : note;
    }
    if (note == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    for (size_t k = note; k < out->depth; ++k)
    {
        out->nodes[k - note] = out->nodes[k];
        out->generated[k - note] = out->generated[k];
        out->items[k - note] = out->items[k];
        out->quotes[k - note] = out->quotes[k];
        out->contexts[k - note] = out->contexts[k];
        out->roles[k - note] = out->roles[k];
        out->row_spans[k - note] = out->row_spans[k];
        out->column_spans[k - note] = out->column_spans[k];
    }
    out->depth -= note;
    out->figure = litryn_authored_handle_null();
    out->generated_figure = SIZE_MAX;
    out->caption = false;
    return LITRYN_OK;
}

static litryn_result add_tag(litryn_native_presentation *p, litryn_text_svg_role role,
                             unsigned level, size_t parent, size_t *out)
{
    const litryn_native_tag tag = {
        .role = (unsigned char)role, .level = (unsigned char)level, .parent = parent};
    *out = p->tags.length;
    return litryn_vector_append(&p->tags, &tag, 1);
}

/* A heading's plain text, its bookmark's title (LANGUAGE_12 §7; §12 "Scripts in prose": bookmarks
 * read the plain characters), appended to semantic_bytes: its paragraph's logical text, its number
 * too, with each maths object as the TeX it is written in, any other object and a note's mark left
 * out, soft hyphens and invisible joiners dropped, and each run of white space one space, trimmed.
 */
static litryn_result heading_title(litryn_native_presentation *p,
                                   const litryn_text_itemization_view *items,
                                   const litryn_authored_result *authored, size_t paragraph,
                                   size_t *offset, size_t *length)
{
    const litryn_text_paragraph *q = &items->paragraphs[paragraph];
    *offset = p->semantic_bytes.length;
    bool space = true; /* White space before any text is dropped. */
    size_t mapping_at = paragraph;
    for (size_t j = q->first_mapping; j < q->first_mapping + q->mapping_count; ++j)
    {
        const litryn_text_mapping m = litryn_text_mapping_at(items, &mapping_at, j);
        litryn_authored_handle note;
        size_t note_generated;
        TRY(enclosing(items->typography, authored, m.context, LITRYN_AUTHORED_CORE_NOTE,
                      LITRYN_AUTHORED_CORE_NOTE, LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE_MARK,
                      LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE_MARK, &note, &note_generated));
        if (!m.logical_length || litryn_authored_handle_is_valid(note) ||
            note_generated != SIZE_MAX || m.logical_start + m.logical_length > items->utf8_length)
        {
            continue;
        }
        const size_t end = m.logical_start + m.logical_length;
        size_t o = litryn_text_object_from(items, m.logical_start);
        for (size_t at = m.logical_start; at < end;)
        {
            if (o < items->object_count && items->objects[o].logical_start == at)
            {
                const litryn_text_object *object = &items->objects[o++];
                if (object->math && object->math_length)
                {
                    TRY(litryn_vector_append(&p->semantic_bytes,
                                             items->math_bytes + object->math_start,
                                             object->math_length));
                    space = false;
                }
                at += litryn_text_object_length(object);
                continue;
            }
            const unsigned char *b = items->utf8 + at;
            const size_t left = end - at;
            static const char *const invisible[] = {"\xc2\xad", "\xe2\x80\x8b", "\xe2\x81\xa0",
                                                    "\xef\xbb\xbf"};
            size_t skip = 0;
            for (size_t k = 0; k < sizeof(invisible) / sizeof(invisible[0]) && !skip; ++k)
            {
                const size_t n = strlen(invisible[k]);
                skip = left >= n && !memcmp(b, invisible[k], n) ? n : 0;
            }
            const bool separator =
                left >= 3 && b[0] == 0xe2 && b[1] == 0x80 && (b[2] == 0xa8 || b[2] == 0xa9);
            if (skip)
            {
                at += skip;
            }
            else if (*b <= 0x20 || *b == 0x7f || separator)
            {
                if (!space)
                {
                    TRY(litryn_vector_append(&p->semantic_bytes, " ", 1));
                }
                space = true;
                at += separator ? 3 : 1;
            }
            else
            {
                TRY(litryn_vector_append(&p->semantic_bytes, b, 1));
                space = false;
                ++at;
            }
        }
    }
    *length = p->semantic_bytes.length - *offset;
    if (*length && space)
    {
        --*length; /* The space after its last word. */
        --p->semantic_bytes.length;
    }
    return LITRYN_OK;
}

/* The language a context resolved, kept once per run of equal values. */
static litryn_result keep_language(litryn_native_presentation *p,
                                   const litryn_typography_result *typography,
                                   const litryn_typography_context *context, size_t *offset,
                                   size_t *length)
{
    const char *text = NULL;
    TRY(litryn_typography_get_text(typography, context->values.language, &text));
    const size_t size = context->values.language.length;
    if (*length == size && size &&
        !memcmp((const unsigned char *)p->semantic_bytes.data + *offset, text, size))
    {
        return LITRYN_OK;
    }
    *offset = p->semantic_bytes.length;
    *length = size;
    return litryn_vector_append(&p->semantic_bytes, text, size);
}

/* Each heading of the story, or each table (`tables`), and its first placed line
 * (litryn_native_heading), for running heads and contents page numbers: found by the construct
 * the paragraph sits in, as labels are, and named by its rank among the story's entries of the
 * index its text read. A table's first line is its caption's when written above its rows. */
/* Each heading's, table's or figure's (`form`) first placed line. */
static litryn_result placed_entries(litryn_vector *out, litryn_authored_core_form form,
                                    const litryn_text_itemization_view *items,
                                    const litryn_text_display_view *display,
                                    const litryn_authored_result *authored,
                                    const litryn_live_native_policy *policy)
{
    const bool tables = form != LITRYN_AUTHORED_CORE_HEADING;
    const litryn_typography_semantic made_by =
        form == LITRYN_AUTHORED_CORE_TABLE    ? LITRYN_TYPOGRAPHY_SEMANTIC_TABLE
        : form == LITRYN_AUTHORED_CORE_FIGURE ? LITRYN_TYPOGRAPHY_SEMANTIC_FIGURE
                                              : LITRYN_TYPOGRAPHY_SEMANTIC_HEADING;
    const litryn_semantic_index *index =
        policy->semantics ? policy->semantics : litryn_publishing_semantics(policy->publishing);
    const litryn_semantic_entry *entries = index ? index->entries.data : NULL;
    size_t first = 0;
    while (index && first < index->entries.length && entries[first].story != policy->story)
    {
        ++first;
    }
    litryn_authored_handle previous = litryn_authored_handle_null();
    size_t previous_generated = SIZE_MAX;
    for (size_t i = 0; index && i < items->paragraph_count; ++i)
    {
        const litryn_text_paragraph *q = &items->paragraphs[i];
        if (q->kind != LITRYN_TEXT_PARAGRAPH_TEXT || (!tables && !q->heading_level))
        {
            continue;
        }
        litryn_authored_handle owner;
        size_t generated;
        TRY(enclosing(items->typography, authored, q->context, form, form, made_by, made_by, &owner,
                      &generated));
        const bool authored_owner = litryn_authored_handle_is_valid(owner);
        if (!authored_owner && generated == SIZE_MAX)
        {
            continue; /* No heading's, or table's, paragraph. */
        }
        if ((authored_owner && litryn_authored_handle_equal(owner, previous)) ||
            (generated != SIZE_MAX && generated == previous_generated))
        {
            continue; /* The same heading's, or table's, next paragraph. */
        }
        previous = owner;
        previous_generated = generated;
        const litryn_semantic_entry *entry = NULL;
        if (authored_owner)
        {
            entry = litryn_semantic_find_node(index, owner);
        }
        else if (generated != SIZE_MAX)
        {
            litryn_typography_context made;
            TRY(litryn_typography_get_context(items->typography, generated, &made));
            entry = litryn_semantic_find_generated(index, policy->story, made.identity.occurrence);
        }
        if (!entry || entry->story != policy->story || (size_t)(entry - entries) < first)
        {
            continue;
        }
        const litryn_native_heading heading = {.rank = (size_t)(entry - entries) - first,
                                               .line = i};
        TRY(litryn_vector_append(out, &heading, 1));
    }
    /* Each one's paragraph (held in line) becomes its first placed line, in source order. */
    litryn_native_heading *headings = out->data;
    size_t h = 0;
    for (size_t k = 0; k < display->line_count && h < out->length; ++k)
    {
        const size_t line = display->source_lines ? display->source_lines[k] : k;
        const size_t paragraph = display->lines[line].paragraph;
        while (h < out->length && headings[h].line < paragraph)
        {
            headings[h++].line = SIZE_MAX; /* Not placed: overset. */
        }
        if (h < out->length && headings[h].line == paragraph)
        {
            headings[h++].line = line;
        }
    }
    for (; h < out->length; ++h)
    {
        headings[h].line = SIZE_MAX;
    }
    return LITRYN_OK;
}

/* A footnote's Note, made where its mark is read (collect_semantics). */
typedef struct note_place
{
    litryn_authored_handle owner;
    size_t generated;
    size_t tag, label;
} note_place;

/* What the story's text is and where it goes when followed. Plain data out of the authored tree,
 * resolved here because only this operation has it; the PDF is written long after, from these
 * records. Structure comes from the constructs the text really sits in, never from paint. */
static litryn_result collect_semantics(litryn_allocator a, litryn_native_presentation *p,
                                       const litryn_document_result *document,
                                       const litryn_source *source,
                                       const litryn_authored_result *authored,
                                       const litryn_live_native_policy *policy)
{
    TRY(litryn_vector_init(&p->links, a, sizeof(litryn_native_link), _Alignof(litryn_native_link)));
    TRY(litryn_vector_init(&p->formulas, a, sizeof(litryn_native_formula),
                           _Alignof(litryn_native_formula)));
    TRY(litryn_vector_init(&p->spans, a, sizeof(litryn_native_span), _Alignof(litryn_native_span)));
    TRY(litryn_vector_init(&p->labels, a, sizeof(litryn_native_label),
                           _Alignof(litryn_native_label)));
    TRY(litryn_vector_init(&p->headings, a, sizeof(litryn_native_heading),
                           _Alignof(litryn_native_heading)));
    TRY(litryn_vector_init(&p->placed_tables, a, sizeof(litryn_native_heading),
                           _Alignof(litryn_native_heading)));
    TRY(litryn_vector_init(&p->placed_figures, a, sizeof(litryn_native_heading),
                           _Alignof(litryn_native_heading)));
    TRY(litryn_vector_init(&p->semantic_bytes, a, 1, 1));
    TRY(litryn_vector_init(&p->tags, a, sizeof(litryn_native_tag), _Alignof(litryn_native_tag)));
    TRY(litryn_vector_init(&p->line_tags, a, sizeof(size_t), _Alignof(size_t)));
    litryn_text_itemization_view items;
    litryn_text_display_view display;
    TRY(litryn_text_itemization_get(
        litryn_content_realization_items(litryn_document_realization(document)), &items));
    TRY(litryn_text_display_get(litryn_render_frame_display(p->frame), &display));
    if (!display.framed || !policy->publishing || !items.typography || !authored || !source)
    {
        return LITRYN_OK; /* Only a publication's story is ever written to a PDF. */
    }
    const litryn_semantic_index *index = litryn_publishing_semantics(policy->publishing);
    litryn_publishing_view model;
    TRY(litryn_publishing_get(policy->publishing, &model));
    /* Each footnote's Note, made at its mark, for its paragraphs to read in. */
    litryn_vector notes;
    TRY(litryn_vector_init(&notes, a, sizeof(note_place), _Alignof(note_place)));
    size_t next_note = 0; /* The first note whose body is not yet read. */
    litryn_vector paragraph_tags;
    TRY(litryn_vector_init(&paragraph_tags, a, sizeof(size_t), _Alignof(size_t)));
    litryn_result s = litryn_vector_reserve(&paragraph_tags, items.paragraph_count);

    struct
    {
        size_t generated;
        size_t tag;
        size_t body;
        litryn_authored_handle node;
        bool item, note;
    } open[sizeof(((story_path *)0)->nodes) / sizeof(((story_path *)0)->nodes[0])];

    size_t depth = 0;
    litryn_authored_handle figure = litryn_authored_handle_null();
    size_t generated_figure = SIZE_MAX;
    size_t held_generated = SIZE_MAX;
    size_t figure_tag = SIZE_MAX;
    bool figure_by_caption = false;
    size_t language = 0;
    size_t language_length = 0;
    litryn_authored_handle held = litryn_authored_handle_null();
    size_t held_context = LITRYN_TYPOGRAPHY_NONE;
#define STEP(x) \
    do \
    { \
        s = (x); \
        if (s != LITRYN_OK) \
            goto done; \
    } while (0)
    if (s != LITRYN_OK)
    {
        goto done;
    }
    for (size_t i = 0; i < items.paragraph_count; ++i)
    {
        const litryn_text_paragraph *q = &items.paragraphs[i];
        const litryn_typography_context *context =
            litryn_typography_context_at(items.typography, q->context);
        if (!context)
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
            goto done;
        }
        story_path path;
        STEP(paragraph_path(items.typography, authored, q->context, &path));
        if (!i)
        {
            /* The story's language: its outermost context below the baseline. */
            litryn_typography_context top = *context;
            while (top.parent != LITRYN_TYPOGRAPHY_NONE)
            {
                litryn_typography_context up;
                STEP(litryn_typography_get_context(items.typography, top.parent, &up));
                if (up.parent == LITRYN_TYPOGRAPHY_NONE)
                {
                    break;
                }
                top = up;
            }
            STEP(keep_language(p, items.typography, &top, &p->language, &p->language_length));
        }
        size_t common = 0;
        while (common < depth && common < path.depth &&
               litryn_authored_handle_equal(open[common].node, path.nodes[common]) &&
               open[common].generated == path.generated[common])
        {
            ++common;
        }
        depth = common;
        /* Where a block at this depth goes: the innermost item's body, opened at first use. */
#define CONTAINER(out) \
    do \
    { \
        (out) = SIZE_MAX; \
        if (depth) \
        { \
            if (open[depth - 1].item && open[depth - 1].body == SIZE_MAX) \
            { \
                STEP(add_tag(p, LITRYN_TEXT_SVG_ROLE_LBODY, 0, open[depth - 1].tag, \
                             &open[depth - 1].body)); \
            } \
            (out) = open[depth - 1].item ? open[depth - 1].body : open[depth - 1].tag; \
        } \
    } while (0)
        for (size_t k = common; k < path.depth; ++k)
        {
            if (path.roles[k] == LITRYN_TEXT_SVG_ROLE_NOTE)
            {
                size_t note = SIZE_MAX;
                const note_place *made = notes.data;
                /* Bodies come in their marks' order: the next one first, else any. */
                if (next_note < notes.length &&
                    litryn_authored_handle_equal(made[next_note].owner, path.nodes[k]) &&
                    made[next_note].generated == path.generated[k])
                {
                    note = made[next_note++].tag;
                }
                for (size_t n = notes.length; n-- > 0 && note == SIZE_MAX;)
                {
                    if (litryn_authored_handle_equal(made[n].owner, path.nodes[k]) &&
                        made[n].generated == path.generated[k])
                    {
                        note = made[n].tag;
                        next_note = n + 1 > next_note ? n + 1 : next_note;
                    }
                }
                if (note == SIZE_MAX)
                {
                    size_t parent = SIZE_MAX; /* No mark read: the note reads where it is set. */
                    CONTAINER(parent);
                    STEP(add_tag(p, LITRYN_TEXT_SVG_ROLE_NOTE, 0, parent, &note));
                }
                open[depth].node = path.nodes[k];
                open[depth].generated = path.generated[k];
                open[depth].tag = note;
                open[depth].body = SIZE_MAX;
                open[depth].item = false;
                open[depth++].note = true;
                continue;
            }
            size_t parent = SIZE_MAX;
            const bool table_part = path.roles[k] && path.roles[k] != LITRYN_TEXT_SVG_ROLE_TABLE;
            if (path.items[k] || table_part)
            {
                parent = depth ? open[depth - 1].tag : SIZE_MAX;
            }
            else
            {
                CONTAINER(parent);
            }
            size_t tag = SIZE_MAX;
            STEP(add_tag(p,
                         path.roles[k]    ? (litryn_text_svg_role)path.roles[k]
                         : path.items[k]  ? LITRYN_TEXT_SVG_ROLE_LI
                         : path.quotes[k] ? LITRYN_TEXT_SVG_ROLE_BLOCKQUOTE
                                          : LITRYN_TEXT_SVG_ROLE_L,
                         0, parent, &tag));
            litryn_native_tag *opened = (litryn_native_tag *)p->tags.data + tag;
            opened->row_span = path.row_spans[k];
            opened->column_span = path.column_spans[k];
            open[depth].node = path.nodes[k];
            open[depth].generated = path.generated[k];
            open[depth].tag = tag;
            open[depth].body = SIZE_MAX;
            open[depth].note = false;
            open[depth++].item = path.items[k];
        }
        size_t tag = SIZE_MAX;
        const bool text = q->kind == LITRYN_TEXT_PARAGRAPH_TEXT;
        /* A figure's tag opens at its first paragraph: its picture, or its caption when that is
         * written first, and the picture then shares it. */
        const bool same_figure = litryn_authored_handle_is_valid(path.figure) &&
                                 litryn_authored_handle_equal(figure, path.figure) &&
                                 generated_figure == path.generated_figure;
        const bool caption_first = text && path.caption && !q->object &&
                                   litryn_authored_handle_is_valid(path.figure) && !same_figure;
        if ((q->object && !(same_figure && figure_by_caption)) || caption_first)
        {
            /* A figure whose alternative text is written as empty is decoration, as in HTML. Its
             * picture, the \\image or \\group in its body, holds it. */
            const litryn_authored_handle owner = q->object ? q->owner : path.figure;
            litryn_authored_handle alt = litryn_authored_handle_null();
            /* An object anchored in text with no \\figure (LANGUAGE_12 §5) is its own picture:
             * a Figure when its alternative text says what it shows, else decoration. */
            bool anchored = false;
            if (litryn_authored_handle_is_valid(owner))
            {
                litryn_authored_handle visual = litryn_authored_handle_null();
                litryn_authored_node_info owner_node;
                STEP(litryn_authored_result_node(authored, owner, &owner_node));
                if (owner_node.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
                {
                    litryn_authored_construct_info construct;
                    STEP(litryn_authored_result_construct(authored, owner, &construct));
                    anchored = construct.core_form == LITRYN_AUTHORED_CORE_ANCHORED;
                }
                if (anchored)
                {
                    visual = owner;
                }
                else
                {
                    STEP(litryn_semantic_figure_visual(authored, owner, &visual));
                }
                if (litryn_authored_handle_is_valid(visual))
                {
                    STEP(litryn_semantic_option_value(source, model.source_id, authored, visual,
                                                      "alt", &alt));
                }
            }
            const size_t alt_start = p->semantic_bytes.length;
            bool has_alt = false;
            bool alt_stated = litryn_authored_handle_is_valid(alt);
            if (alt_stated)
            {
                size_t read = 0;
                STEP(litryn_authored_decode_string(source, model.source_id, authored, alt, NULL,
                                                   &p->semantic_bytes, &read, &has_alt));
            }
            else if (path.generated_figure != SIZE_MAX)
            {
                litryn_typography_context made;
                STEP(litryn_typography_get_context(items.typography, path.generated_figure, &made));
                alt_stated = made.semantic_has_text;
                has_alt = made.semantic_has_text;
                if (made.semantic_text_length)
                {
                    STEP(litryn_vector_append(
                        &p->semantic_bytes,
                        litryn_typography_semantic_text(items.typography, &made),
                        made.semantic_text_length));
                }
            }
            const size_t alt_length = has_alt ? p->semantic_bytes.length - alt_start : 0;
            figure_tag = SIZE_MAX;
            figure = path.figure;
            generated_figure = path.generated_figure;
            figure_by_caption = caption_first;
            if ((!alt_stated && !anchored) || alt_length)
            {
                size_t parent = SIZE_MAX;
                CONTAINER(parent);
                size_t made = SIZE_MAX;
                STEP(add_tag(p, LITRYN_TEXT_SVG_ROLE_FIGURE, 0, parent, &made));
                litryn_native_tag *added = (litryn_native_tag *)p->tags.data + made;
                added->alt = alt_start;
                added->alt_length = alt_length;
                added->has_alt = alt_length != 0;
                /* Its picture reads after a caption written first, else before its caption
                 * (litryn_text_svg_tag.key). */
                added->key = caption_first ? 1 : 0;
                figure_tag = made;
            }
        }
        if (q->object)
        {
            tag = figure_tag;
        }
        else if (text && q->list_marker && depth && open[depth - 1].note)
        {
            /* A footnote's number where it is set repeats its mark, which is its Note's Lbl. */
        }
        else if (text && q->list_marker && depth)
        {
            STEP(add_tag(p, LITRYN_TEXT_SVG_ROLE_LBL, 0, open[depth - 1].tag, &tag));
        }
        else if (text && path.caption)
        {
            size_t parent = SIZE_MAX;
            const bool in_figure = figure_tag != SIZE_MAX &&
                                   litryn_authored_handle_equal(figure, path.figure) &&
                                   generated_figure == path.generated_figure;
            if (in_figure)
            {
                parent = figure_tag;
            }
            else
            {
                CONTAINER(parent);
            }
            STEP(add_tag(p, LITRYN_TEXT_SVG_ROLE_CAPTION, 0, parent, &tag));
            if (in_figure)
            {
                /* Read where it is written: before its figure's picture or after it. */
                ((litryn_native_tag *)p->tags.data)[tag].key = figure_by_caption ? 0 : SIZE_MAX / 2;
            }
        }
        else if (text)
        {
            size_t parent = SIZE_MAX;
            CONTAINER(parent);
            STEP(add_tag(p,
                         q->heading_level ? LITRYN_TEXT_SVG_ROLE_H
                         : context->literal == LITRYN_TYPOGRAPHY_LITERAL_LISTING
                             ? LITRYN_TEXT_SVG_ROLE_CODE
                             : LITRYN_TEXT_SVG_ROLE_P,
                         q->heading_level, parent, &tag));
            /* The text after a block inside its paragraph (LANGUAGE_12 §12). */
            ((litryn_native_tag *)p->tags.data)[tag].continues = q->continues && q->continues_lead;
            if (q->heading_level && !q->continues)
            {
                size_t title = 0;
                size_t title_length = 0;
                STEP(heading_title(p, &items, authored, i, &title, &title_length));
                ((litryn_native_tag *)p->tags.data)[tag].title = title;
                ((litryn_native_tag *)p->tags.data)[tag].title_length = title_length;
            }
        }
        if (tag != SIZE_MAX)
        {
            STEP(keep_language(p, items.typography, context, &language, &language_length));
            litryn_native_tag *added = (litryn_native_tag *)p->tags.data + tag;
            added->language = language;
            added->language_length = language_length;
        }
        STEP(litryn_vector_append(&paragraph_tags, &tag, 1));
        size_t mapping_at = i; /* Paragraph i's records are chunk i's. */
        for (size_t j = q->first_mapping; j < q->first_mapping + q->mapping_count; ++j)
        {
            const litryn_text_mapping m_value = litryn_text_mapping_at(&items, &mapping_at, j);
            const litryn_text_mapping *m = &m_value;
            if (!m->logical_length)
            {
                continue;
            }
            if (m->context != held_context)
            {
                STEP(enclosing(items.typography, authored, m->context, LITRYN_AUTHORED_CORE_LINK,
                               LITRYN_AUTHORED_CORE_REF, LITRYN_TYPOGRAPHY_SEMANTIC_LINK,
                               LITRYN_TYPOGRAPHY_SEMANTIC_LINK, &held, &held_generated));
                held_context = m->context;
            }
            if (!litryn_authored_handle_is_valid(held) && held_generated == SIZE_MAX)
            {
                continue;
            }
            litryn_native_link *last =
                p->links.length ? (litryn_native_link *)p->links.data + p->links.length - 1 : NULL;
            char label[LITRYN_SEMANTIC_LABEL_BYTES] = {0};
            litryn_authored_handle url = litryn_authored_handle_null();
            const size_t uri = p->semantic_bytes.length;
            if (held_generated != SIZE_MAX)
            {
                litryn_typography_context made;
                STEP(litryn_typography_get_context(items.typography, held_generated, &made));
                memcpy(label, made.semantic_label, sizeof(label));
                if (!label[0] && made.semantic_text_length)
                {
                    STEP(litryn_vector_append(
                        &p->semantic_bytes,
                        litryn_typography_semantic_text(items.typography, &made),
                        made.semantic_text_length));
                }
            }
            else
            {
                STEP(litryn_semantic_target_label(source, model.source_id, authored, held, label));
                /* A target written as a string is the address. */
                STEP(litryn_semantic_option_value(source, model.source_id, authored, held, "to",
                                                  &url));
            }
            if (!label[0] && litryn_authored_handle_is_valid(url))
            {
                litryn_authored_node_info target;
                STEP(litryn_authored_result_node(authored, url, &target));
                if (target.kind != LITRYN_AUTHORED_STRING_LITERAL)
                {
                    p->semantic_bytes.length = uri;
                    continue; /* A running head's heading kind: it leads nowhere. */
                }
                bool valid = false;
                size_t read = 0;
                STEP(litryn_authored_decode_string(source, model.source_id, authored, url, NULL,
                                                   &p->semantic_bytes, &read, &valid));
                if (!valid)
                {
                    p->semantic_bytes.length = uri;
                    continue;
                }
            }
            const size_t uri_length = p->semantic_bytes.length - uri;
            /* The same target directly after is the same link, across styled runs and spaces. */
            const bool same =
                last && last->logical_start + last->logical_length == m->logical_start &&
                !strcmp(last->label, label) && last->uri_length == uri_length &&
                (!uri_length ||
                 !memcmp((const unsigned char *)p->semantic_bytes.data + last->uri,
                         (const unsigned char *)p->semantic_bytes.data + uri, uri_length));
            if (same)
            {
                last->logical_length += m->logical_length;
                p->semantic_bytes.length = uri;
                continue;
            }
            size_t link_tag = SIZE_MAX;
            if (tag != SIZE_MAX)
            {
                STEP(add_tag(p, LITRYN_TEXT_SVG_ROLE_LINK, 0, tag, &link_tag));
                ((litryn_native_tag *)p->tags.data)[link_tag].key = m->logical_start;
            }
            litryn_native_link link = {.tag = link_tag,
                                       .logical_start = m->logical_start,
                                       .logical_length = m->logical_length,
                                       .uri = uri,
                                       .uri_length = uri_length};
            memcpy(link.label, label, sizeof(label));
            STEP(litryn_vector_append(&p->links, &link, 1));
        }
        /* Within its text (LANGUAGE_12 §7: tags from structure, in reading order): a footnote's
         * mark is its Note's Lbl, the Note read there with its paragraphs, and a run in another
         * language than its paragraph's is a Span with its /Lang, each inside the link it is
         * written in. */
        mapping_at = i;
        for (size_t j = q->first_mapping;
             tag != SIZE_MAX && j < q->first_mapping + q->mapping_count; ++j)
        {
            const litryn_text_mapping m = litryn_text_mapping_at(&items, &mapping_at, j);
            const litryn_typography_context *c =
                litryn_typography_context_at(items.typography, m.context);
            if (!c)
            {
                s = LITRYN_ERROR_INVALID_ARGUMENT;
                goto done;
            }
            if (!m.logical_length)
            {
                continue;
            }
            size_t parent = tag;
            const litryn_native_link *made = p->links.data;
            for (size_t k = p->links.length; k-- > 0 && made[k].logical_start >= q->logical_start;)
            {
                if (made[k].tag != SIZE_MAX && made[k].logical_start <= m.logical_start &&
                    m.logical_start < made[k].logical_start + made[k].logical_length)
                {
                    parent = made[k].tag;
                    break;
                }
            }
            litryn_native_span *last =
                p->spans.length ? (litryn_native_span *)p->spans.data + p->spans.length - 1 : NULL;
            const bool after =
                last && last->logical_start + last->logical_length == m.logical_start;
            litryn_native_tag *tags = p->tags.data;
            if (c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE_MARK)
            {
                const note_place *placed =
                    notes.length ? (const note_place *)notes.data + notes.length - 1 : NULL;
                if (placed && after && last->tag == placed->label &&
                    litryn_authored_handle_equal(placed->owner, c->owner))
                {
                    last->logical_length += m.logical_length; /* One mark of several runs. */
                    continue;
                }
                note_place note = {c->owner, SIZE_MAX, SIZE_MAX, SIZE_MAX};
                STEP(add_tag(p, LITRYN_TEXT_SVG_ROLE_NOTE, 0, parent, &note.tag));
                ((litryn_native_tag *)p->tags.data)[note.tag].key = m.logical_start;
                STEP(add_tag(p, LITRYN_TEXT_SVG_ROLE_LBL, 0, note.tag, &note.label));
                STEP(litryn_vector_append(&notes, &note, 1));
                const litryn_native_span mark = {note.label, m.logical_start, m.logical_length};
                STEP(litryn_vector_append(&p->spans, &mark, 1));
                continue;
            }
            const char *own = NULL;
            STEP(litryn_typography_get_text(items.typography, c->values.language, &own));
            const size_t own_length = c->values.language.length;
            const unsigned char *bytes = p->semantic_bytes.data;
            if (!own_length ||
                (own_length == language_length && !memcmp(bytes + language, own, own_length)))
            {
                continue;
            }
            if (after && tags[last->tag].role == LITRYN_TEXT_SVG_ROLE_SPAN &&
                tags[last->tag].parent == parent && tags[last->tag].language_length == own_length &&
                !memcmp(bytes + tags[last->tag].language, own, own_length))
            {
                last->logical_length += m.logical_length;
                continue;
            }
            size_t span = SIZE_MAX;
            STEP(add_tag(p, LITRYN_TEXT_SVG_ROLE_SPAN, 0, parent, &span));
            const size_t at = p->semantic_bytes.length;
            STEP(litryn_vector_append(&p->semantic_bytes, own, own_length));
            litryn_native_tag *added = (litryn_native_tag *)p->tags.data + span;
            added->key = m.logical_start;
            added->language = at;
            added->language_length = own_length;
            const litryn_native_span run = {span, m.logical_start, m.logical_length};
            STEP(litryn_vector_append(&p->spans, &run, 1));
        }
        /* Maths (LANGUAGE_12 §12): each object a Formula among its paragraph's text, inside the
         * link it is written in, its TeX source its alternative text and what it reads as. */
        for (size_t o = litryn_text_object_from(&items, q->logical_start);
             tag != SIZE_MAX && o < items.object_count &&
             items.objects[o].logical_start < q->logical_start + q->logical_length;
             ++o)
        {
            const litryn_text_object *object = &items.objects[o];
            if (!object->math)
            {
                continue;
            }
            size_t parent = tag;
            const litryn_native_link *made = p->links.data;
            for (size_t k = p->links.length; k-- > 0 && made[k].logical_start >= q->logical_start;)
            {
                if (made[k].tag != SIZE_MAX && made[k].logical_start <= object->logical_start &&
                    object->logical_start < made[k].logical_start + made[k].logical_length)
                {
                    parent = made[k].tag;
                    break;
                }
            }
            /* A Span is inside its link: a formula in one reads inside it. */
            const litryn_native_span *runs = p->spans.data;
            for (size_t k = p->spans.length; k-- > 0 && runs[k].logical_start >= q->logical_start;)
            {
                if (((const litryn_native_tag *)p->tags.data)[runs[k].tag].role ==
                        LITRYN_TEXT_SVG_ROLE_SPAN &&
                    runs[k].logical_start <= object->logical_start &&
                    object->logical_start < runs[k].logical_start + runs[k].logical_length)
                {
                    parent = runs[k].tag;
                    break;
                }
            }
            size_t formula_tag = SIZE_MAX;
            STEP(add_tag(p, LITRYN_TEXT_SVG_ROLE_FORMULA, 0, parent, &formula_tag));
            const size_t notation = p->semantic_bytes.length;
            if (object->math_length)
            {
                STEP(litryn_vector_append(&p->semantic_bytes, items.math_bytes + object->math_start,
                                          object->math_length));
            }
            litryn_native_tag *added = (litryn_native_tag *)p->tags.data + formula_tag;
            added->key = object->logical_start;
            added->alt = notation;
            added->alt_length = object->math_length;
            added->has_alt = true;
            const litryn_native_formula formula = {.tag = formula_tag,
                                                   .logical_start = object->logical_start,
                                                   .logical_length =
                                                       litryn_text_object_length(object),
                                                   .text = notation,
                                                   .text_length = object->math_length,
                                                   .display = object->display};
            STEP(litryn_vector_append(&p->formulas, &formula, 1));
        }
    }
#undef CONTAINER
    STEP(litryn_vector_reserve(&p->line_tags, display.line_count));
    for (size_t l = 0; l < display.line_count; ++l)
    {
        const size_t paragraph = display.lines[l].paragraph;
        if (paragraph >= paragraph_tags.length)
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
            goto done;
        }
        const size_t tag = ((const size_t *)paragraph_tags.data)[paragraph];
        STEP(litryn_vector_append(&p->line_tags, &tag, 1));
    }
    /* A figure's box: the line layout gave it, as wide as authored. */
    for (size_t k = 0; k < display.line_count; ++k)
    {
        const size_t line = display.source_lines ? display.source_lines[k] : k;
        const litryn_text_paragraph *q = &items.paragraphs[display.lines[line].paragraph];
        const size_t tag = ((const size_t *)p->line_tags.data)[line];
        if (!q->object || tag == SIZE_MAX || ((litryn_native_tag *)p->tags.data)[tag].boxed)
        {
            continue;
        }
        litryn_layout_unit width = 0;
        STEP(litryn_layout_from_length(q->object_width, &width));
        const litryn_glyph_geometry_line *l = &display.lines[line];
        litryn_native_tag *t = (litryn_native_tag *)p->tags.data + tag;
        t->boxed = true;
        t->line = line;
        t->box[0] = l->inline_origin;
        t->box[1] = l->block_start;
        t->box[2] = l->inline_origin + width;
        t->box[3] = l->block_end;
    }
#undef STEP
done:
    litryn_vector_destroy(&paragraph_tags);
    litryn_vector_destroy(&notes);
    TRY(s);
    /* Each label's first placed line, in the story's source order. */
    for (size_t k = 0; k < display.line_count; ++k)
    {
        const size_t line = display.source_lines ? display.source_lines[k] : k;
        const size_t paragraph = display.lines[line].paragraph;
        const size_t before = !k                     ? SIZE_MAX
                              : display.source_lines ? display.source_lines[k - 1]
                                                     : k - 1;
        if (paragraph >= items.paragraph_count ||
            (before != SIZE_MAX && display.lines[before].paragraph == paragraph))
        {
            continue;
        }
        const litryn_text_paragraph *q = &items.paragraphs[paragraph];
        litryn_authored_handle owner;
        size_t generated;
        TRY(enclosing(items.typography, authored, q->context, LITRYN_AUTHORED_CORE_HEADING,
                      LITRYN_AUTHORED_CORE_FIGURE, LITRYN_TYPOGRAPHY_SEMANTIC_HEADING,
                      LITRYN_TYPOGRAPHY_SEMANTIC_FIGURE, &owner, &generated));
        const litryn_semantic_entry *entry = litryn_authored_handle_is_valid(owner) && index
                                                 ? litryn_semantic_find_node(index, owner)
                                                 : NULL;
        char named[LITRYN_SEMANTIC_LABEL_BYTES] = {0};
        if (entry)
        {
            memcpy(named, entry->label, sizeof(named));
        }
        else if (generated != SIZE_MAX)
        {
            litryn_typography_context made;
            TRY(litryn_typography_get_context(items.typography, generated, &made));
            memcpy(named, made.semantic_label, sizeof(named));
        }
        if (!named[0])
        {
            continue;
        }
        bool known = false;
        const litryn_native_label *seen = p->labels.data;
        for (size_t i = 0; i < p->labels.length && !known; ++i)
        {
            known = !strcmp(seen[i].label, named);
        }
        if (!known)
        {
            litryn_native_label label = {.line = line};
            memcpy(label.label, named, sizeof(label.label));
            TRY(litryn_vector_append(&p->labels, &label, 1));
        }
    }
    TRY(placed_entries(&p->headings, LITRYN_AUTHORED_CORE_HEADING, &items, &display, authored,
                       policy));
    TRY(placed_entries(&p->placed_figures, LITRYN_AUTHORED_CORE_FIGURE, &items, &display, authored,
                       policy));
    return placed_entries(&p->placed_tables, LITRYN_AUTHORED_CORE_TABLE, &items, &display, authored,
                          policy);
}

/* A Text's locator in a result with locators (the session's reuse-backed one). */
static bool locate_text(const void *user, litryn_authored_handle text, const void **domain,
                        litryn_u64 *token)
{
    const litryn_authored_result *authored = user;
    litryn_authored_locator locator;
    if (!litryn_authored_result_has_locators(authored) ||
        litryn_authored_locator_from_handle(authored, text, &locator) != LITRYN_OK)
    {
        return false;
    }
    *domain = locator.domain;
    *token = locator.token;
    return true;
}

void litryn_native_presentation_destroy(litryn_native_presentation *p)
{
    if (!p)
    {
        return;
    }
    litryn_native_edit_capture_destroy(&p->interaction);
    litryn_page_semantics_destroy(&p->page_semantics);
    litryn_vector_destroy(&p->record_pages);
    litryn_vector_destroy(&p->record_lines);
    litryn_vector_destroy(&p->chunk_bytes);
    litryn_vector_destroy(&p->chunk_ends);
    litryn_vector_destroy(&p->chunk_known);
    litryn_native_inspection_destroy(p->inspection);
    litryn_forward_targets_destroy(&p->edits);
    litryn_visual_answers_destroy(&p->answers);
    litryn_render_frame_destroy(p->frame);
    litryn_vector_destroy(&p->source);
    litryn_vector_destroy(&p->html);
    litryn_vector_destroy(&p->figures);
    litryn_vector_destroy(&p->placements);
    litryn_vector_destroy(&p->links);
    litryn_vector_destroy(&p->formulas);
    litryn_vector_destroy(&p->spans);
    litryn_vector_destroy(&p->labels);
    litryn_vector_destroy(&p->headings);
    litryn_vector_destroy(&p->placed_tables);
    litryn_vector_destroy(&p->placed_figures);
    litryn_vector_destroy(&p->semantic_bytes);
    litryn_vector_destroy(&p->tags);
    litryn_vector_destroy(&p->line_tags);
    litryn_vector_destroy(&p->boxes);
    litryn_vector_destroy(&p->box_runs);
    litryn_vector_destroy(&p->line_runs);
    litryn_vector_destroy(&p->table_paints);
    litryn_vector_destroy(&p->table_repeats);
    litryn_vector_destroy(&p->table_bands);
    litryn_vector_destroy(&p->line_tables);
    *p = (litryn_native_presentation){0};
}

static bool captures_equal(const litryn_native_inspection *x, const litryn_native_inspection *y)
{
    litryn_inspection_view a;
    litryn_inspection_view b;
    litryn_inspection_work w;
    if (litryn_native_inspection_get(x, &a, &w) != LITRYN_OK ||
        litryn_native_inspection_get(y, &b, &w) != LITRYN_OK || a.region_count != b.region_count ||
        a.contributor_count != b.contributor_count || a.component_count != b.component_count ||
        a.pages != b.pages || a.lines != b.lines || a.clusters != b.clusters ||
        a.edit_target_count != b.edit_target_count)
    {
        return false;
    }
    /* Each side read through its own segments: a shared chunk is compared like any other. */
    for (size_t i = 0; i < a.region_count; ++i)
    {
        litryn_inspection_region rx;
        litryn_inspection_region qx;
        if (litryn_native_inspection_region(x, i, &rx) != LITRYN_OK ||
            litryn_native_inspection_region(y, i, &qx) != LITRYN_OK)
        {
            return false;
        }
        const litryn_inspection_region *r = &rx;
        const litryn_inspection_region *q = &qx;
        if (r->left != q->left || r->top != q->top || r->right != q->right ||
            r->bottom != q->bottom || r->page != q->page || r->line != q->line ||
            r->cluster != q->cluster || r->first_contributor != q->first_contributor ||
            r->contributor_count != q->contributor_count || r->kind != q->kind ||
            r->ordinary != q->ordinary || r->layout_generated != q->layout_generated ||
            r->direct_source != q->direct_source || r->edit_state != q->edit_state ||
            r->edit_target != q->edit_target)
        {
            return false;
        }
    }
    for (size_t i = 0; i < a.contributor_count; ++i)
    {
        size_t cx;
        size_t cy;
        if (litryn_native_inspection_contributor(x, i, &cx) != LITRYN_OK ||
            litryn_native_inspection_contributor(y, i, &cy) != LITRYN_OK || cx != cy)
        {
            return false;
        }
    }
    return true;
}

static bool edits_equal(const litryn_native_edit_capture *x, const litryn_native_edit_capture *y)
{
    litryn_native_edit_view a;
    litryn_native_edit_view b;
    if (litryn_native_edit_get(x->geometry, &a) != LITRYN_OK ||
        litryn_native_edit_get(y->geometry, &b) != LITRYN_OK || a.count != b.count ||
        !litryn_native_edit_sources_equal(x, y))
    {
        return false;
    }
    /* Each side read through its own segments: a shared chunk is compared like any other. */
    litryn_native_edit_reader xr = {.index = x->geometry};
    litryn_native_edit_reader yr = {.index = y->geometry};
    for (size_t i = 0; i < a.count; ++i)
    {
        litryn_native_edit_cell cx;
        litryn_native_edit_cell cy;
        if (litryn_native_edit_read(&xr, i, &cx) != LITRYN_OK ||
            litryn_native_edit_read(&yr, i, &cy) != LITRYN_OK)
        {
            return false;
        }
        const litryn_native_edit_cell *c = &cx;
        const litryn_native_edit_cell *d = &cy;
        if (c->target != d->target || c->page != d->page || c->line != d->line ||
            c->cluster != d->cluster || c->start != d->start || c->length != d->length ||
            c->left != d->left || c->top != d->top || c->right != d->right ||
            c->bottom != d->bottom || c->rtl != d->rtl || c->suppressed != d->suppressed ||
            c->kind != d->kind || c->singleton_right != d->singleton_right ||
            c->navigation_group != d->navigation_group ||
            c->logical_before_word != d->logical_before_word ||
            c->logical_after_word != d->logical_after_word)
        {
            return false;
        }
    }
    return true;
}

typedef struct native_clock
{
    clock_t previous;
    size_t slot;
    litryn_u64 *times;
} native_clock;

static void clock_stage(native_clock *timer, size_t slot)
{
    const clock_t now = clock();
    const litryn_u64 elapsed = litryn_native_cpu_elapsed(timer->previous, now);
    if (elapsed <= UINT64_MAX - timer->times[timer->slot])
    {
        timer->times[timer->slot] += elapsed;
    }
    timer->previous = now;
    timer->slot = slot;
}

static void layout_stage(void *user, litryn_text_layout_phase phase)
{
    native_clock *timer = user;
    size_t slot;
    switch (phase)
    {
        case LITRYN_TEXT_LAYOUT_SHAPE:
            slot = 1;
            break;
        case LITRYN_TEXT_LAYOUT_BREAK:
            slot = 2;
            break;
        case LITRYN_TEXT_LAYOUT_HYPHENATION:
            slot = 3;
            break;
        case LITRYN_TEXT_LAYOUT_COMPOSE:
            slot = 4;
            break;
        case LITRYN_TEXT_LAYOUT_GEOMETRY:
            slot = 5;
            break;
        case LITRYN_TEXT_LAYOUT_CAPTURE:
            slot = 6;
            break;
        default:
            return;
    }
    clock_stage(timer, slot);
}

static void svg_stage(void *user, unsigned stage)
{
    litryn_serialization_svg(user, stage);
}

static void optimizer_stage(void *user, unsigned stage, size_t paragraph)
{
    native_clock *timer = user;
    (void)paragraph;
    clock_stage(timer, stage < 4 ? stage : 4);
}

static litryn_result declared_strut(void *user, const litryn_line_geometry_strut_request *request,
                                    litryn_line_geometry_strut *out)
{
    const litryn_vector *struts = user;
    if (request->paragraph >= struts->length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = ((const litryn_line_geometry_strut *)struts->data)[request->paragraph];
    return LITRYN_OK;
}

/* Text on a path is plain (STATUS "Text on a path"): a link's rectangle and a paragraph box would
 * stand on its line unbent, so a story set on a path with either is refused at the first one, as
 * text layout refuses a strike there (problem 3122). */
static litryn_result path_plain(const litryn_document_result *document,
                                const litryn_authored_result *authored,
                                litryn_text_layout_report *layout)
{
    litryn_text_display_view shown;
    TRY(litryn_text_display_get(layout->display, &shown));
    litryn_text_itemization_view items;
    TRY(litryn_text_itemization_get(
        litryn_content_realization_items(litryn_document_realization(document)), &items));
    bool along = false;
    for (size_t i = 0; i < shown.line_count && !along; ++i)
    {
        /* A turned line on a path, not in a turned table cell (turned_fit). */
        along = shown.lines[i].turned && !cell_turn(&items, shown.lines[i].paragraph);
    }
    if (!along)
    {
        return LITRYN_OK;
    }
    size_t at = SIZE_MAX;
    for (size_t i = 0; i < items.paragraph_count && at == SIZE_MAX; ++i)
    {
        if (paragraph_box(&items, i))
        {
            at = items.paragraphs[i].logical_start;
            break;
        }
        const litryn_text_paragraph *q = &items.paragraphs[i];
        size_t mapping_at = i;
        size_t held_context = SIZE_MAX;
        litryn_authored_handle held = litryn_authored_handle_null();
        size_t held_generated = SIZE_MAX;
        for (size_t j = q->first_mapping; j < q->first_mapping + q->mapping_count; ++j)
        {
            const litryn_text_mapping m = litryn_text_mapping_at(&items, &mapping_at, j);
            if (!m.logical_length)
            {
                continue;
            }
            if (m.context != held_context)
            {
                TRY(enclosing(items.typography, authored, m.context, LITRYN_AUTHORED_CORE_LINK,
                              LITRYN_AUTHORED_CORE_REF, LITRYN_TYPOGRAPHY_SEMANTIC_LINK,
                              LITRYN_TYPOGRAPHY_SEMANTIC_LINK, &held, &held_generated));
                held_context = m.context;
            }
            if (litryn_authored_handle_is_valid(held) || held_generated != SIZE_MAX)
            {
                at = m.logical_start;
                break;
            }
        }
    }
    if (at != SIZE_MAX)
    {
        litryn_text_display_destroy(layout->display);
        layout->display = NULL;
        layout->refusal = LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_FLOW;
        layout->logical_start = at;
    }
    return LITRYN_OK;
}

/* A quarter-turned table cell (`rotation`, LANGUAGE_12 §8) whose lines do not fit across it once
 * turned is refused at its text (problem 3155; text layout refuses a list in any turned cell). A
 * link's rectangle (pdf_fragment.turn), a strike's or a line's box (litryn_text_rule.axes) and an
 * inline picture (litryn_native_figure.axes) turn with its text. A cell holds no paragraph box or
 * maths at all (T1). */
static litryn_result turned_fit(const litryn_document_result *document,
                                const litryn_layout_unit *measures,
                                litryn_text_layout_report *layout)
{
    litryn_text_itemization_view items;
    TRY(litryn_text_itemization_get(
        litryn_content_realization_items(litryn_document_realization(document)), &items));
    size_t at = SIZE_MAX;
    /* A quarter-turned cell's lines, from its first line's top to its last line's end, lie across
     * its cell once turned: they fit between its content's edges. */
    litryn_text_display_view shown;
    TRY(litryn_text_display_get(layout->display, &shown));
    for (size_t l = 0; l < shown.line_count && at == SIZE_MAX;)
    {
        const size_t paragraph = shown.lines[l].paragraph;
        table_place here = {0};
        if (paragraph < items.paragraph_count)
        {
            TRY(table_place_of(&items, paragraph, measures, &here));
        }
        if (!here.cell || !(here.cell->turn & 1u))
        {
            ++l;
            continue;
        }
        const litryn_layout_unit top = shown.lines[l].block_start;
        litryn_layout_unit bottom = shown.lines[l].block_end;
        size_t next = l + 1;
        for (; next < shown.line_count && shown.lines[next].paragraph < items.paragraph_count;
             ++next)
        {
            table_place there;
            TRY(table_place_of(&items, shown.lines[next].paragraph, measures, &there));
            if (!same_cell(&here, &there))
            {
                break;
            }
            bottom = shown.lines[next].block_end > bottom ? shown.lines[next].block_end : bottom;
        }
        const litryn_layout_unit across = here.right - here.inset[1] - here.left - here.inset[3];
        if (bottom - top > across)
        {
            at = items.paragraphs[paragraph].logical_start;
        }
        l = next;
    }
    if (at != SIZE_MAX)
    {
        litryn_text_display_destroy(layout->display);
        layout->display = NULL;
        layout->refusal = LITRYN_TEXT_LAYOUT_REFUSAL_CELL_TURN;
        layout->logical_start = at;
    }
    return LITRYN_OK;
}

static litryn_result create(litryn_allocator a, const litryn_document_result *document,
                            const litryn_source *source, const litryn_syntax_tree *syntax,
                            const litryn_authored_result *authored, litryn_u64 publication,
                            const litryn_live_native_policy *policy,
                            litryn_evaluated_limits projection, size_t cap,
                            const litryn_authored_edit_post_selection *post,
                            litryn_native_presentation *out, litryn_native_report *report,
                            bool serialize)
{
    if (!document || !source || !policy || !policy->fonts || !out || !report)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_native_capture_limits limits =
        policy->capture_limits ? *policy->capture_limits : litryn_native_capture_default_limits();
    if (policy->queries_elsewhere)
    {
        limits.edit.without_movement = true;
        limits.edit.without_points = true;
        limits.inspection.without_hits = true;
    }
    /* A sizing producer consumes only the layout report; it never captures paint,
     * outlines, inspection or edit authority for an output nobody reads. */
    const bool capture = !policy->layout_only;
    litryn_result association = litryn_document_validate_live_source(document, source);
    if (association != LITRYN_OK)
    {
        return association;
    }
    litryn_document_identity scope;
    association = litryn_document_get_identity(document, &scope);
    if (association != LITRYN_OK)
    {
        return association;
    }
    litryn_publishing_view model = {0};
    if (policy->publishing)
    {
        association = litryn_publishing_get(policy->publishing, &model);
        if (association != LITRYN_OK)
        {
            return association;
        }
    }
    /* Every publication story has its own story identity and story authority. */
    if (!!policy->publishing != (scope.story_id[0] != 0) ||
        (!policy->publishing && (policy->story || policy->direct_story)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (policy->publishing)
    {
        litryn_authored_handle body;
        association = litryn_publishing_bind(policy->publishing, source, scope.source_id,
                                             scope.story_authored, policy->story, &body);
        if (association != LITRYN_OK)
        {
            return association;
        }
        if (!litryn_authored_handle_equal(body, scope.story_content) ||
            strcmp(model.stories[policy->story].id, scope.story_id))
        {
            return LITRYN_ERROR_REVISION_MISMATCH;
        }
    }
    *report = (litryn_native_report){.phase = LITRYN_NATIVE_SEMANTICS};
    litryn_serialization_profile *profile = policy->serialization;
    if (profile)
    {
        clock_t (*read_clock)(void) = profile->read_clock;
        *profile = (litryn_serialization_profile){.read_clock = read_clock,
                                                  .invoked = true,
                                                  .publication = publication,
                                                  .sections = policy->update_sections};
    }
    native_clock timer = {clock(), 0, report->cpu_us};
    litryn_u64 optimizer_cpu[5] = {0};
    native_clock optimizer_timer = {clock(), 4, optimizer_cpu};
    litryn_native_presentation p = {0};
    litryn_evaluated_report semantics = {0};
    litryn_text_layout_report layout = {0};
    litryn_vector bounds = {0};
    litryn_vector packet = {0};
    litryn_vector packet_ends = {0};
    size_t packet_length = 0;
    litryn_vector svg = {0};
    litryn_vector frame_spacing = {0};
    litryn_vector frame_struts = {0};
    litryn_vector frame_composers = {0};
    litryn_vector frame_breaks = {0};
    litryn_vector frame_keeps = {0};
    litryn_vector frame_placements = {0};
    bool has_keeps = false;
    litryn_vector frame_indents = {0};
    litryn_vector frame_hanging = {0};
    litryn_vector frame_insets = {0}; /* Two per paragraph: its box's left and right insets. */
    litryn_vector frame_kept = {0};   /* Per paragraph: the box's top inset a region's top keeps. */
    /* Per paragraph: its first line's indent (signed) and its end indent (LANGUAGE_12 §4). */
    litryn_vector frame_lines = {0};
    litryn_vector frame_lanes = {0};     /* Per paragraph: its lanes (`split`), zero for none. */
    litryn_vector frame_gutters = {0};   /* Per paragraph: its lanes' gutter, resolved. */
    litryn_vector frame_cells = {0};     /* Per paragraph: its place in a table (LANGUAGE_12 §8). */
    litryn_vector frame_rows = {0};      /* Per paragraph: a row's least height, on its last. */
    litryn_vector frame_roles = {0};     /* Per paragraph: its row's part of its table. */
    litryn_vector frame_row_spans = {0}; /* Per paragraph: the rows its cell spans, 0: one. */
    litryn_vector frame_turns = {0};     /* Per paragraph: its cell's quarter turns. */
    litryn_vector frame_cell_edges = {0}; /* Per paragraph: its cell's content edges, two. */
    litryn_vector frame_anchors = {0};    /* Per paragraph: its column edge (LITRYN_TEXT_EDGE_*). */
    litryn_vector frame_spans = {0};      /* Per paragraph: the columns it spans (`span`). */
    litryn_vector frame_grid = {0};       /* Per paragraph: on the baseline grid. */
    bool has_indents = false, has_insets = false, has_kept = false, has_lines = false,
         has_lanes = false, has_cells = false, has_spans = false, has_grid = false,
         has_roles = false, has_row_spans = false, has_anchors = false, has_turns = false;
    litryn_line_geometry_strut story_strut = {0};
    bool has_story_strut = false;
    litryn_result s = litryn_document_preview(a, document, publication, projection, &semantics);
    if (s == LITRYN_OK && !semantics.view)
    {
        s = LITRYN_ERROR_LIMIT;
    }
    report->projection = semantics.work;
    litryn_evaluated_snapshot view = {0};
    if (s == LITRYN_OK)
    {
        s = litryn_evaluated_get(semantics.view, &view);
    }
    if (s == LITRYN_OK && (view.identity.revision != litryn_source_revision(source) ||
                           view.identity.source_length != litryn_source_length(source)))
    {
        s = LITRYN_ERROR_REVISION_MISMATCH;
    }
    litryn_composition_spec composition = {0};
    if (s == LITRYN_OK)
    {
        s = litryn_document_composition(document, &composition);
    }
    litryn_text_layout_frames frames = {.publishing = policy->publishing, .story = policy->story};
    litryn_layout_unit measure = policy->measure;
    litryn_layout_unit page_extent = policy->page_extent;
    if (s == LITRYN_OK && policy->publishing)
    {
        const litryn_publishing_paragraph *paragraph = &model.stories[policy->story].paragraph;
        litryn_layout_unit lengths[LITRYN_PUBLISHING_PARAGRAPH_LENGTHS] = {0};
        for (size_t i = 0; s == LITRYN_OK && i < LITRYN_PUBLISHING_PARAGRAPH_LENGTHS; ++i)
        {
            /* The graph has validated exact nonnegative absolute values. Zero
             * spacing is valid; the positive-size converter deliberately refuses it. */
            if ((paragraph->specified & (1u << i)) && paragraph->lengths[i].absolute.numerator)
            {
                s = litryn_layout_from_length(paragraph->lengths[i], &lengths[i]);
            }
        }
        if (s == LITRYN_OK && (paragraph->specified & (1u << LITRYN_PUBLISHING_LEADING)))
        {
            const litryn_layout_unit leading = lengths[LITRYN_PUBLISHING_LEADING];
            if (s == LITRYN_OK && leading <= 0)
            {
                s = LITRYN_ERROR_LIMIT;
            }
            if (s == LITRYN_OK)
            {
                s = litryn_layout_scale_ratio(leading, 10, 13, &story_strut.above_baseline);
                story_strut.below_baseline = leading - story_strut.above_baseline;
                has_story_strut = s == LITRYN_OK;
            }
        }
        /* The virtual measure an unplaced story composes against, for its diagnostics:
         * the first page's body, or the language's flow body with no page at all. */
        measure = (LITRYN_LAYOUT_ONE_INCH * 9) / 2;
        page_extent = (LITRYN_LAYOUT_ONE_INCH * 15) / 2;
        if (s == LITRYN_OK && model.page_count)
        {
            litryn_page_box paper;
            s = litryn_publishing_page_materialize(&model.pages[0], &paper);
            if (s == LITRYN_OK)
            {
                measure = paper.body_right - paper.body_left;
                page_extent = paper.body_bottom - paper.body_top;
            }
        }
        const litryn_text_itemization *items =
            litryn_content_realization_items(litryn_document_realization(document));
        litryn_text_itemization_view iv;
        if (s == LITRYN_OK)
        {
            s = litryn_text_itemization_get(items, &iv);
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_init(&frame_spacing, a, sizeof(litryn_block_layout_spacing),
                                   _Alignof(litryn_block_layout_spacing));
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_reserve(&frame_spacing, iv.paragraph_count);
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_init(&frame_struts, a, sizeof(litryn_line_geometry_strut),
                                   _Alignof(litryn_line_geometry_strut));
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_reserve(&frame_struts, iv.paragraph_count);
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_init(&frame_composers, a, sizeof(bool), _Alignof(bool));
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_reserve(&frame_composers, iv.paragraph_count);
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_init(&frame_breaks, a, sizeof(unsigned char),
                                   _Alignof(unsigned char));
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_reserve(&frame_breaks, iv.paragraph_count);
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_init(&frame_placements, a, sizeof(litryn_text_layout_placement),
                                   _Alignof(litryn_text_layout_placement));
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_init(&frame_keeps, a, sizeof(litryn_publishing_flow_keep),
                                   _Alignof(litryn_publishing_flow_keep));
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_reserve(&frame_keeps, iv.paragraph_count);
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_init(&frame_indents, a, sizeof(litryn_layout_unit),
                                   _Alignof(litryn_layout_unit));
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_init(&frame_hanging, a, sizeof(litryn_layout_unit),
                                   _Alignof(litryn_layout_unit));
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_init(&frame_insets, a, sizeof(litryn_layout_unit),
                                   _Alignof(litryn_layout_unit));
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_init(&frame_kept, a, sizeof(litryn_layout_unit),
                                   _Alignof(litryn_layout_unit));
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_init(&frame_lines, a, sizeof(litryn_layout_unit),
                                   _Alignof(litryn_layout_unit));
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_init(&frame_lanes, a, 1, 1);
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_init(&frame_spans, a, 1, 1);
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_init(&frame_grid, a, sizeof(bool), _Alignof(bool));
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_init(&frame_gutters, a, sizeof(litryn_layout_unit),
                                   _Alignof(litryn_layout_unit));
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_init(&frame_cells, a, 1, 1);
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_init(&frame_rows, a, sizeof(litryn_layout_unit),
                                   _Alignof(litryn_layout_unit));
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_init(&frame_roles, a, 1, 1);
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_init(&frame_row_spans, a, 1, 1);
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_init(&frame_turns, a, 1, 1);
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_init(&frame_cell_edges, a, sizeof(litryn_layout_unit),
                                   _Alignof(litryn_layout_unit));
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_init(&frame_anchors, a, 1, 1);
        }
        /* A table's columns resolve against its thread's narrowest column (LANGUAGE_12 §8), as
         * lanes and spans do, in a thread whose frames' columns are exactly as wide: columns of one
         * width may round a unit apart, and a unit wider column gives its cells' text the unit, as
         * a paragraph box's insets do. An unplaced story's is its virtual measure. */
        litryn_layout_unit table_measure = measure;
        bool table_unequal = false, table_first = true;
        litryn_quantity table_width = {0};
        for (size_t frame = model.stories[policy->story].first_frame;
             s == LITRYN_OK && frame != SIZE_MAX && frame < model.frame_count;
             frame = model.frames[frame].next)
        {
            litryn_quantity width;
            bool even = true;
            s = litryn_publishing_column_width(policy->publishing, frame, &width);
            if (s == LITRYN_OK && !table_first)
            {
                s = litryn_quantity_equal(table_width, width, &even);
            }
            table_unequal |= !even;
            table_width = table_first ? width : table_width;
            for (size_t k = 0; s == LITRYN_OK && k < model.frames[frame].columns; ++k)
            {
                litryn_publishing_column_box box;
                s = litryn_publishing_column_materialize(policy->publishing, frame, k, &box);
                const litryn_layout_unit column = box.right - box.left;
                table_measure = table_first || column < table_measure ? column : table_measure;
                table_first = false;
            }
        }
        p.table_measure = table_measure;
        /* A spanning table's measure, as text layout makes a span's (`span`, LANGUAGE_12 §4): of
         * as many columns as every frame of the thread has, at most. */
        size_t columns = SIZE_MAX;
        for (size_t frame = model.stories[policy->story].first_frame;
             frame != SIZE_MAX && frame < model.frame_count; frame = model.frames[frame].next)
        {
            columns = model.frames[frame].columns < columns ? model.frames[frame].columns : columns;
        }
        for (size_t n = 0; n < 18; ++n)
        {
            p.table_spans[n] = table_measure;
        }
        for (size_t n = 2; s == LITRYN_OK && columns != SIZE_MAX && columns >= 2 && n < 18; ++n)
        {
            s = litryn_text_layout_span_measure(policy->publishing, policy->story,
                                                n < 17 && n < columns ? n : columns, false,
                                                &p.table_spans[n]);
        }
        for (size_t i = 0; s == LITRYN_OK && i < iv.paragraph_count; ++i)
        {
            /* This built-in spacing policy depends only on resolved paragraph
             * identity/style, never on a provisional line count or geometry. */
            const litryn_block_layout_spacing_request q = {.input_paragraph = i};
            litryn_block_layout_spacing spacing;
            s = litryn_native_spacing((void *)items, &q, &spacing);
            if (s == LITRYN_OK && (paragraph->specified & (1u << LITRYN_PUBLISHING_SPACE_BEFORE)))
            {
                spacing.before = lengths[LITRYN_PUBLISHING_SPACE_BEFORE];
            }
            if (s == LITRYN_OK && (paragraph->specified & (1u << LITRYN_PUBLISHING_SPACE_AFTER)))
            {
                spacing.after = lengths[LITRYN_PUBLISHING_SPACE_AFTER];
            }
            const litryn_publishing_paragraph *local = &iv.paragraphs[i].paragraph_defaults;
            litryn_layout_unit local_lengths[LITRYN_PUBLISHING_PARAGRAPH_LENGTHS] = {0};
            for (size_t field = 0; s == LITRYN_OK && field < LITRYN_PUBLISHING_PARAGRAPH_LENGTHS;
                 ++field)
            {
                if ((local->specified & (1u << field)) && local->lengths[field].absolute.numerator)
                {
                    s = litryn_layout_from_length(local->lengths[field], &local_lengths[field]);
                }
            }
            litryn_line_geometry_strut strut = story_strut;
            if (s == LITRYN_OK && !has_story_strut)
            {
                s = litryn_native_strut(NULL, NULL, &strut);
            }
            /* A marker shares its item's first line, and so its strut: the item's leading. The
             * markers of an item opening with a list (LANGUAGE_12 §12) all share the line after
             * them, the innermost item's first. */
            size_t line_of = i + 1;
            while (iv.paragraphs[i].list_marker && line_of + 1 < iv.paragraph_count &&
                   iv.paragraphs[line_of].list_marker)
            {
                ++line_of;
            }
            const litryn_publishing_paragraph *leads =
                iv.paragraphs[i].list_marker && line_of < iv.paragraph_count &&
                        (iv.paragraphs[line_of].paragraph_defaults.specified &
                         (1u << LITRYN_PUBLISHING_LEADING))
                    ? &iv.paragraphs[line_of].paragraph_defaults
                    : local;
            if (s == LITRYN_OK && (leads->specified & (1u << LITRYN_PUBLISHING_LEADING)))
            {
                litryn_layout_unit leading = local_lengths[LITRYN_PUBLISHING_LEADING];
                if (leads != local)
                {
                    s = litryn_layout_from_length(leads->lengths[LITRYN_PUBLISHING_LEADING],
                                                  &leading);
                }
                s = s != LITRYN_OK ? s
                    : leading > 0
                        ? litryn_layout_scale_ratio(leading, 10, 13, &strut.above_baseline)
                        : LITRYN_ERROR_LIMIT;
                strut.below_baseline = leading - strut.above_baseline;
            }
            if (local->specified & (1u << LITRYN_PUBLISHING_SPACE_BEFORE))
            {
                spacing.before = local_lengths[LITRYN_PUBLISHING_SPACE_BEFORE];
            }
            if (local->specified & (1u << LITRYN_PUBLISHING_SPACE_AFTER))
            {
                spacing.after = local_lengths[LITRYN_PUBLISHING_SPACE_AFTER];
            }
            /* The text after a block inside its paragraph goes on from it (LANGUAGE_12 §12): no
             * space before, and no first indent below. */
            const bool continues = iv.paragraphs[i].continues;
            if (continues)
            {
                spacing.before = 0;
            }
            litryn_layout_unit indent = 0;
            if (s == LITRYN_OK && (local->specified & (1u << LITRYN_PUBLISHING_START_INDENT)) &&
                local->start_indent.absolute.numerator)
            {
                s = litryn_layout_from_length(local->start_indent, &indent);
            }
            litryn_layout_unit hanging = 0;
            if (s == LITRYN_OK && iv.paragraphs[i].list_marker)
            {
                /* The marker ends one exact 6pt gap before the item's indent. A marker before
                 * another, of an item opening with a list (LANGUAGE_12 §12), hangs at its own
                 * item's indent, which its context holds: the next paragraph is the inner
                 * item's marker, of no indent. */
                litryn_layout_unit gap = 0;
                const litryn_publishing_paragraph *next =
                    i + 1 < iv.paragraph_count ? &iv.paragraphs[i + 1].paragraph_defaults : NULL;
                if (next && iv.paragraphs[i + 1].list_marker)
                {
                    const litryn_typography_context *own =
                        litryn_typography_context_at(iv.typography, iv.paragraphs[i].context);
                    next = own && own->list_item ? &own->paragraph_defaults : NULL;
                }
                if (!next || !litryn_native_point_measure("6", &gap) ||
                    !next->start_indent.absolute.numerator)
                {
                    s = LITRYN_ERROR_INVALID_ARGUMENT;
                }
                if (s == LITRYN_OK && (next->specified & (1u << LITRYN_PUBLISHING_MARKER_GAP)))
                {
                    /* Its item's `marker-gap:` (LANGUAGE_12 §6) in place of the 6pt. */
                    s = litryn_layout_from_length(next->marker_gap, &gap);
                }
                if (s == LITRYN_OK)
                {
                    s = litryn_layout_from_length(next->start_indent, &hanging);
                }
                hanging = hanging > gap ? hanging - gap : 1;
                spacing = (litryn_block_layout_spacing){0};
            }
            /* A margin note (`outside`, `inside`, LANGUAGE_12 §5) is placed as a marker is: its
             * line, of no extent, shares the next line's place, its anchor's, and it paints in the
             * page margin beside it (collect_figures). Text after it is its anchor line: a note
             * written last in its text has none. */
            const bool margin = iv.paragraphs[i].edge == LITRYN_TEXT_EDGE_OUTSIDE ||
                                iv.paragraphs[i].edge == LITRYN_TEXT_EDGE_INSIDE;
            if (s == LITRYN_OK && margin)
            {
                hanging = 1;
                spacing = (litryn_block_layout_spacing){0};
                if (i + 1 == iv.paragraph_count)
                {
                    report->hint = LITRYN_PUBLISHING_HINT_MARGIN_NOTE;
                    report->origin = iv.paragraphs[i].marker_origin;
                    report->has_origin = report->origin.length != 0;
                    s = LITRYN_ERROR_INVALID_ARGUMENT;
                }
            }
            /* Its first and end indents (LANGUAGE_12 §4), which a marker never takes: the end one
             * narrows every line, the first one only its first line of text, and not a drop cap's
             * nor a block object's. */
            litryn_layout_unit first = 0, end = 0;
            if (s == LITRYN_OK && !hanging && !iv.paragraphs[i].object && !continues &&
                (local->specified & (1u << LITRYN_PUBLISHING_FIRST_INDENT)) &&
                local->first_indent.absolute.numerator &&
                !((local->specified & (1u << LITRYN_PUBLISHING_DROP_CAP)) && local->drop_cap))
            {
                litryn_quantity_length magnitude = local->first_indent;
                magnitude.absolute.negative = false;
                s = litryn_layout_from_length(magnitude, &first);
                first = local->first_indent.absolute.negative ? -first : first;
            }
            if (s == LITRYN_OK && !hanging &&
                (local->specified & (1u << LITRYN_PUBLISHING_END_INDENT)) &&
                local->end_indent.absolute.numerator)
            {
                s = litryn_layout_from_length(local->end_indent, &end);
            }
            if (s == LITRYN_OK && end)
            {
                s = indent > INT64_MAX - end ? LITRYN_ERROR_LIMIT : LITRYN_OK;
                indent += s == LITRYN_OK ? end : 0;
            }
            /* Typography refused a first indent reaching past the start edge; an end indent and
             * rounding never make it so. */
            if (s == LITRYN_OK && first < 0 && indent - end + first < 0)
            {
                s = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            has_lines |= first != 0 || end != 0;
            if (s == LITRYN_OK)
            {
                const litryn_layout_unit pair[2] = {first, end};
                s = litryn_vector_append(&frame_lines, pair, 2);
            }
            /* Its paragraph box (LANGUAGE_12 §6): the left and right insets narrow its measure,
             * the left one moving its lines; the top inset opens a run of paragraphs sharing
             * the box and the bottom one closes it, after and before their own spacing. */
            litryn_layout_unit sides[4] = {0};
            bool opens = false, closes = false;
            if (s == LITRYN_OK)
            {
                s = paragraph_box_sides(&iv, i, sides, &opens, &closes);
            }
            /* A table's cell (LANGUAGE_12 §8): narrowed and moved to its cell by the box's left and
             * right insets, its cell's top inset space inside its first paragraph (a marker's
             * item's) and its bottom inset after its last, where the paragraph's own spacing
             * stops. Its row and cell open and close where its neighbours leave them. */
            table_place here = {0};
            unsigned char cell = 0;
            litryn_layout_unit row_height = 0;
            if (s == LITRYN_OK)
            {
                s = table_place_of(&iv, i, p.table_spans, &here);
            }
            /* An anchored object's `align` in its column (LANGUAGE_12 §5): the left inset moves
             * its line, and so its paint, within the narrowest column's measure. */
            const unsigned place = iv.paragraphs[i].object_place & 3u;
            if (s == LITRYN_OK && iv.paragraphs[i].object && place)
            {
                litryn_layout_unit width = 0;
                s = litryn_layout_from_length(iv.paragraphs[i].object_width, &width);
                /* Within the columns it spans (LANGUAGE_12 §5), as a spanning table's measure. */
                const unsigned spanned =
                    local->specified & (1u << LITRYN_PUBLISHING_SPAN) ? local->span : 0;
                const litryn_layout_unit column =
                    p.table_spans[spanned == LITRYN_PUBLISHING_SPAN_ALL ? 17
                                  : spanned < 17                        ? spanned
                                                                        : 17];
                if (s == LITRYN_OK && width < column)
                {
                    sides[3] += place == 1 ? (column - width) / 2 : column - width;
                }
            }
            /* A table's paragraphs span as it does (LANGUAGE_12 §8): a cell's own other span is
             * refused at its text (problem 3086). */
            const unsigned char own_span =
                (unsigned char)(local->specified & (1u << LITRYN_PUBLISHING_SPAN) ? local->span
                                                                                  : 0);
            const bool span_differs = here.table && own_span && own_span != here.table->span;
            if (span_differs)
            {
                report->hint = LITRYN_PUBLISHING_HINT_SPAN_PARAGRAPH;
            }
            /* A turned cell (`rotation`, LANGUAGE_12 §8): text layout learns a quarter turn's
             * measure from its text. */
            const unsigned char turn = here.table && here.cell ? here.cell->turn : 0;
            if (s == LITRYN_OK && here.table && (table_unequal || !here.fits || span_differs))
            {
                /* Not set: a table wider than its column, or in a thread of unequal ones, or a
                 * cell spanning otherwise; refused at the cell's text, or at the call that made
                 * a generated table (doc.table, LANGUAGE_12 §9a). */
                const size_t start = iv.paragraphs[i].logical_start;
                size_t at = 0;
                for (size_t k = 0; k < view.mapping_count && !report->has_origin; ++k)
                {
                    const litryn_evaluated_mapping m = litryn_evaluated_mapping_at(&view, &at, k);
                    if (start < m.source.logical_start ||
                        start - m.source.logical_start >= m.source.logical_length)
                    {
                        continue;
                    }
                    if (m.component != SIZE_MAX)
                    {
                        report->origin = view.calls[view.components[m.component].call].whole;
                        report->has_origin = true;
                    }
                    else if (m.source.origin.length)
                    {
                        report->origin = m.source.origin;
                        report->has_origin = true;
                    }
                }
                s = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            if (s == LITRYN_OK && here.table)
            {
                table_place before = {0}, after = {0}, spaced = {0};
                s = i ? table_place_of(&iv, i - 1, p.table_spans, &before) : LITRYN_OK;
                s = s == LITRYN_OK ? table_place_of(&iv, i + 1, p.table_spans, &after) : s;
                size_t prior = i;
                while (prior > 0 && iv.paragraphs[prior - 1].list_marker)
                {
                    --prior;
                }
                s = s == LITRYN_OK && prior ? table_place_of(&iv, prior - 1, p.table_spans, &spaced)
                                            : s;
                cell =
                    (unsigned char)((same_cell(&before, &here) ? 0 : LITRYN_PUBLISHING_CELL_OPENS) |
                                    (same_row(&before, &here) ? 0 : LITRYN_PUBLISHING_ROW_OPENS) |
                                    (same_cell(&here, &after) ? 0 : LITRYN_PUBLISHING_CELL_CLOSES) |
                                    (same_row(&here, &after) ? 0 : LITRYN_PUBLISHING_ROW_CLOSES) |
                                    (same_table(&before, &here) ? 0
                                                                : LITRYN_PUBLISHING_TABLE_OPENS) |
                                    (same_table(&here, &after) ? 0
                                                               : LITRYN_PUBLISHING_TABLE_CLOSES) |
                                    (here.align + 1) << LITRYN_PUBLISHING_CELL_ALIGN_SHIFT);
                if (s == LITRYN_OK && (cell & LITRYN_PUBLISHING_ROW_CLOSES) &&
                    here.row->min_height.absolute.numerator)
                {
                    s = litryn_layout_from_length(here.row->min_height, &row_height);
                }
                opens = !same_cell(&spaced, &here);
                closes = (cell & LITRYN_PUBLISHING_CELL_CLOSES) != 0;
                spacing.before = opens && !iv.paragraphs[i].list_marker ? 0 : spacing.before;
                spacing.after = closes ? 0 : spacing.after;
                sides[0] = here.inset[0];
                sides[2] = here.inset[2];
                sides[3] = here.left + here.inset[3];
                sides[1] = here.measure - here.right + here.inset[1];
                has_cells = true;
            }
            if (s == LITRYN_OK)
            {
                s = litryn_vector_append(&frame_cells, &cell, 1);
            }
            if (s == LITRYN_OK)
            {
                s = litryn_vector_append(&frame_rows, &row_height, 1);
            }
            /* Header and footer rows repeat after every break (LANGUAGE_12 §8). */
            const unsigned char role = !here.table        ? LITRYN_PUBLISHING_ROW_BODY
                                       : here.row->header ? LITRYN_PUBLISHING_ROW_HEADER
                                       : here.row->footer ? LITRYN_PUBLISHING_ROW_FOOTER
                                                          : LITRYN_PUBLISHING_ROW_BODY;
            has_roles |= role != LITRYN_PUBLISHING_ROW_BODY;
            if (s == LITRYN_OK)
            {
                s = litryn_vector_append(&frame_roles, &role, 1);
            }
            /* A cell spanning rows (LANGUAGE_12 §8): its rows, its own first. */
            const unsigned char row_span =
                here.table && here.cell && here.cell->row_span > 1 ? here.cell->row_span : 0;
            has_row_spans |= row_span != 0;
            if (s == LITRYN_OK)
            {
                s = litryn_vector_append(&frame_row_spans, &row_span, 1);
            }
            /* A turned cell (`rotation`, LANGUAGE_12 §8): its turn and its content's edges from
             * the column's left, inside its insets, which glyph geometry turns its lines in. */
            const litryn_layout_unit edges[2] = {turn ? here.left + here.inset[3] : 0,
                                                 turn ? here.right - here.inset[1] : 0};
            has_turns |= turn != 0;
            if (s == LITRYN_OK)
            {
                s = litryn_vector_append(&frame_turns, &turn, 1);
            }
            if (s == LITRYN_OK)
            {
                s = litryn_vector_append(&frame_cell_edges, edges, 2);
            }
            /* A list's marker hangs at its item's indent, moved by the left inset alone: it
             * takes the whole column's measure, as every marker does. */
            has_insets |= sides[1] || sides[3];
            if (s == LITRYN_OK && (sides[1] || sides[3]) && !hanging)
            {
                s = indent > INT64_MAX - sides[1] - sides[3] ? LITRYN_ERROR_LIMIT : LITRYN_OK;
                indent += s == LITRYN_OK ? sides[1] + sides[3] : 0;
            }
            /* Space inside the box, not before it: a region's top keeps the top inset where it
             * drops the space-before (LANGUAGE_12 §7). */
            const litryn_layout_unit kept = opens && !hanging ? sides[0] : 0;
            if (s == LITRYN_OK && kept)
            {
                s = spacing.before > INT64_MAX - kept ? LITRYN_ERROR_LIMIT : LITRYN_OK;
                spacing.before += s == LITRYN_OK ? kept : 0;
            }
            has_kept |= kept != 0;
            /* An object at its column's top or bottom (LANGUAGE_12 §5), with its caption, takes no
             * space before it where it is written: its space-after stands between it and the
             * text. */
            /* A margin note is no block at a column's edge (above). */
            const unsigned char edge = margin ? 0 : iv.paragraphs[i].edge;
            if (edge && (!i || iv.paragraphs[i - 1].edge != edge))
            {
                spacing.before = kept;
            }
            has_anchors |= edge != 0;
            if (s == LITRYN_OK)
            {
                s = litryn_vector_append(&frame_anchors, &edge, 1);
            }
            /* Its lanes (LANGUAGE_12 §4), their gutter 1 em of its own font size unless written,
             * an em of it resolved the same way. */
            unsigned char lanes = 0;
            litryn_layout_unit gutter = 0;
            if (s == LITRYN_OK && (local->specified & (1u << LITRYN_PUBLISHING_SPLIT)))
            {
                lanes = (unsigned char)local->split;
                const litryn_typography_context *context =
                    litryn_typography_context_at(iv.typography, iv.paragraphs[i].context);
                const litryn_quantity_length em = {.absolute = {0, 1, false}, .em = {1, 1, false}};
                litryn_quantity_outcome outcome = LITRYN_QUANTITY_CONTEXT_REQUIRED;
                litryn_quantity_length resolved = {0};
                s = context ? litryn_quantity_resolve_em(
                                  local->specified & (1u << LITRYN_PUBLISHING_SPLIT_GUTTER)
                                      ? local->split_gutter
                                      : em,
                                  context->values.font_size, &outcome, &resolved)
                            : LITRYN_ERROR_INVALID_ARGUMENT;
                if (s == LITRYN_OK && outcome != LITRYN_QUANTITY_EVALUATED)
                {
                    s = LITRYN_ERROR_LIMIT;
                }
                if (s == LITRYN_OK && resolved.absolute.numerator)
                {
                    s = litryn_layout_from_length(resolved, &gutter);
                }
            }
            has_lanes |= lanes != 0;
            if (s == LITRYN_OK)
            {
                s = litryn_vector_append(&frame_lanes, &lanes, 1);
            }
            /* The columns it spans (LANGUAGE_12 §4), all of them as LITRYN_PUBLISHING_SPAN_ALL. A
             * table's paragraphs span as the table does (§8), and so does its caption when the
             * table spans. */
            const size_t caption_of = here.table ? 0 : caption_table(&iv, i);
            const litryn_table *spanning =
                here.table   ? here.table
                : caption_of ? litryn_typography_table_at(iv.typography, caption_of - 1)
                             : NULL;
            const unsigned char span =
                here.table || (spanning && spanning->span) ? spanning->span : own_span;
            has_spans |= span != 0;
            if (s == LITRYN_OK)
            {
                s = litryn_vector_append(&frame_spans, &span, 1);
            }
            /* On the document's baseline grid (LANGUAGE_12 §4). */
            const bool aligned =
                (local->specified & (1u << LITRYN_PUBLISHING_BASELINE_GRID_ALIGN)) &&
                local->baseline_grid_align;
            has_grid |= aligned;
            if (s == LITRYN_OK)
            {
                s = litryn_vector_append(&frame_grid, &aligned, 1);
            }
            if (s == LITRYN_OK)
            {
                s = litryn_vector_append(&frame_gutters, &gutter, 1);
            }
            if (s == LITRYN_OK)
            {
                s = litryn_vector_append(&frame_kept, &kept, 1);
            }
            if (s == LITRYN_OK && closes && !hanging)
            {
                s = spacing.after > INT64_MAX - sides[2] ? LITRYN_ERROR_LIMIT : LITRYN_OK;
                spacing.after += s == LITRYN_OK ? sides[2] : 0;
            }
            if (s == LITRYN_OK)
            {
                const litryn_layout_unit pair[2] = {sides[3], sides[1]};
                s = litryn_vector_append(&frame_insets, pair, 2);
            }
            has_indents |= indent != 0 || sides[1] || sides[3] || first != 0 || hanging != 0;
            /* A margin note's line keeps its text's strut: its box paints in the margin. */
            if (s == LITRYN_OK && iv.paragraphs[i].object && !margin)
            {
                litryn_layout_unit height = 0;
                s = litryn_layout_from_length(iv.paragraphs[i].object_height, &height);
                strut = (litryn_line_geometry_strut){height, 0};
            }
            /* A generated marker is one short line placed against its item. */
            const bool composer = hanging || (local->specified & (1u << LITRYN_PUBLISHING_COMPOSER)
                                                  ? local->line_oriented
                                                  : model.stories[policy->story].line_oriented);
            if (s == LITRYN_OK)
            {
                s = litryn_vector_append(&frame_indents, &indent, 1);
            }
            if (s == LITRYN_OK)
            {
                s = litryn_vector_append(&frame_hanging, &hanging, 1);
            }
            if (s == LITRYN_OK)
            {
                s = litryn_vector_append(&frame_spacing, &spacing, 1);
            }
            if (s == LITRYN_OK)
            {
                s = litryn_vector_append(&frame_struts, &strut, 1);
            }
            if (s == LITRYN_OK)
            {
                s = litryn_vector_append(&frame_composers, &composer, 1);
            }
            if (s == LITRYN_OK)
            {
                /* A table's paragraphs break nowhere of their own. */
                const unsigned char transition =
                    here.table
                        ? 0
                        : (unsigned char)(local->specified & (1u << LITRYN_PUBLISHING_BREAK_BEFORE)
                                              ? local->break_before
                                              : paragraph->break_before);
                s = litryn_vector_append(&frame_breaks, &transition, 1);
            }
            if (s == LITRYN_OK)
            {
                const litryn_publishing_flow_keep keep = {
                    .minimum_before =
                        (unsigned char)(local->specified & (1u << LITRYN_PUBLISHING_ORPHANS)
                                            ? local->orphans
                                            : paragraph->orphans),
                    .minimum_after =
                        (unsigned char)(local->specified & (1u << LITRYN_PUBLISHING_WIDOWS)
                                            ? local->widows
                                            : paragraph->widows),
                    .with_next = local->specified & (1u << LITRYN_PUBLISHING_KEEP_WITH_NEXT)
                                     ? local->keep_with_next
                                     : paragraph->keep_with_next};
                litryn_publishing_flow_keep kept_keep = keep;
                /* A table's row keeps together, and breaks from the next row (LANGUAGE_12 §8)
                 * but where a header row precedes it, a footer row follows or a cell spans into
                 * the next: its header rows keep with its first body row, its last body row with
                 * its footer rows, so every part holds a body row, and the rows a cell spans keep
                 * together. Its caption keeps with the row beside it. */
                const size_t captioned = caption_table(&iv, i);
                if (here.table || captioned)
                {
                    table_place next = {0};
                    s = table_place_of(&iv, i + 1, p.table_spans, &next);
                    kept_keep.with_next =
                        here.table
                            ? !(cell & LITRYN_PUBLISHING_ROW_CLOSES) ||
                                  ((cell & LITRYN_PUBLISHING_TABLE_CLOSES)
                                       ? caption_table(&iv, i + 1) == here.table_index + 1 ||
                                             keep.with_next
                                       : here.row->header ||
                                             (next.row && (next.row->footer || next.row->covered)))
                            : (next.table && next.table_index + 1 == captioned) || keep.with_next;
                }
                /* A hanging list marker has no extent and shares its item's first line, so a
                 * chain kept into it (a heading's keep with next) goes on to the item: else the
                 * optimizer holds the chain where the marker fits, at a column's very end, and
                 * the marker then stands on its item's line in the next. */
                if (iv.paragraphs[i].list_marker)
                {
                    kept_keep.with_next = true;
                }
                /* An object at its column's top or bottom stands in the column of the line it is
                 * written before, its anchor (LANGUAGE_12 §5): it keeps with that line, and its
                 * caption keeps whole. */
                if (iv.paragraphs[i].edge)
                {
                    kept_keep.with_next = true;
                    if (!iv.paragraphs[i].object)
                    {
                        kept_keep.minimum_before = kept_keep.minimum_after = 8;
                    }
                }
                has_keeps |= kept_keep.minimum_before > 1 || kept_keep.minimum_after > 1 ||
                             kept_keep.with_next || here.table;
                s = s == LITRYN_OK ? litryn_vector_append(&frame_keeps, &kept_keep, 1) : s;
            }
        }
        if (has_indents && s == LITRYN_OK)
        {
            frames.indents = frame_indents.data;
            frames.hanging_ends = frame_hanging.data;
            frames.indent_count = frame_indents.length;
            frames.insets = has_insets ? frame_insets.data : NULL;
            frames.line_indents = has_lines ? frame_lines.data : NULL;
        }
        frames.spacing = frame_spacing.data;
        frames.spacing_count = frame_spacing.length;
        frames.kept_before = has_kept ? frame_kept.data : NULL;
        if (has_spans)
        {
            frames.span_columns = frame_spans.data;
            frames.span_count = frame_spans.length;
        }
        if (has_grid)
        {
            frames.grid_align = frame_grid.data;
            frames.grid_count = frame_grid.length;
        }
        if (has_lanes)
        {
            frames.split_lanes = frame_lanes.data;
            frames.split_gutters = frame_gutters.data;
            frames.split_count = frame_lanes.length;
        }
        frames.cells = has_cells ? frame_cells.data : NULL;
        frames.row_heights = has_cells ? frame_rows.data : NULL;
        frames.row_roles = has_cells && has_roles ? frame_roles.data : NULL;
        frames.row_spans = has_cells && has_row_spans ? frame_row_spans.data : NULL;
        frames.cell_turns = has_cells && has_turns ? frame_turns.data : NULL;
        frames.cell_edges = has_cells && has_turns ? frame_cell_edges.data : NULL;
        if (has_anchors && s == LITRYN_OK && frame_breaks.length == frame_anchors.length)
        {
            /* A break before an object's anchor line is the object's: the two stand in one
             * column, so the object goes where the break takes its anchor. */
            const unsigned char *edges = frame_anchors.data;
            unsigned char *breaks = frame_breaks.data;
            for (size_t i = 0; i < frame_anchors.length; ++i)
            {
                if (edges[i] && (!i || edges[i - 1] != edges[i]))
                {
                    size_t past = i;
                    while (past < frame_anchors.length && edges[past] == edges[i])
                    {
                        ++past;
                    }
                    if (past < frame_anchors.length && breaks[past] && !breaks[i])
                    {
                        breaks[i] = breaks[past];
                        breaks[past] = 0;
                    }
                }
            }
            frames.anchors = frame_anchors.data;
            frames.anchor_count = frame_anchors.length;
        }
        if (s == LITRYN_OK && frame_breaks.length == iv.paragraph_count &&
            frame_kept.length == iv.paragraph_count && frame_spacing.length == iv.paragraph_count)
        {
            /* A break before a list item is its marker's, which shares the item's first line: the
             * two stand in one column, so the marker goes where the break takes its item (the
             * outer marker of nested ones first). After a page break (3 to 5, the plan's) the item
             * keeps its before-space at that top, as any paragraph after an explicit page break
             * does (LANGUAGE_12 §7). */
            unsigned char *breaks = frame_breaks.data;
            litryn_layout_unit *kept = frame_kept.data;
            const litryn_block_layout_spacing *spaces = frame_spacing.data;
            for (size_t i = frame_breaks.length; i-- > 1;)
            {
                if (iv.paragraphs[i - 1].list_marker && breaks[i] && !breaks[i - 1])
                {
                    if (breaks[i] >= 3 && spaces[i].before > kept[i])
                    {
                        kept[i] = spaces[i].before;
                        frames.kept_before = frame_kept.data;
                    }
                    breaks[i - 1] = breaks[i];
                    breaks[i] = 0;
                }
            }
        }
        if (has_keeps && s == LITRYN_OK && frame_keeps.length == frame_breaks.length &&
            frame_keeps.length == iv.paragraph_count)
        {
            /* A break ends a keep with next (LANGUAGE_12 §7): the paragraph it starts opens its
             * column, frame or page whatever stands before it, so the paragraph before keeps
             * nothing with it and stays where it ends (a heading before a chapter that starts a
             * page). A list marker and an object at its column's edge go where their line goes,
             * and have taken its break (above). */
            litryn_publishing_flow_keep *keeps = frame_keeps.data;
            const unsigned char *breaks = frame_breaks.data;
            for (size_t i = 0; i + 1 < frame_keeps.length; ++i)
            {
                if (breaks[i + 1] && !iv.paragraphs[i].list_marker && !iv.paragraphs[i].edge)
                {
                    keeps[i].with_next = false;
                }
            }
        }
        /* A paginate starts on a new page (LANGUAGE_12 §7), like an explicit page break. */
        frames.opens_page = model.stories[policy->story].paginated;
        frames.line_oriented = frame_composers.data;
        frames.composer_count = frame_composers.length;
        frames.break_before = frame_breaks.data;
        frames.break_count = frame_breaks.length;
        if (has_keeps)
        {
            frames.keeps = frame_keeps.data;
            frames.keep_count = frame_keeps.length;
        }
    }
    litryn_typesetting_harfbuzz_context hb = {a};
    if (s == LITRYN_OK)
    {
        report->phase = LITRYN_NATIVE_LAYOUT;
        litryn_text_layout_request request = {
            .reuse = policy->reuse,
            .observe_optimizer = policy->profile_optimizer ? optimizer_stage : NULL,
            .observe_optimizer_user = &optimizer_timer,
            .items = litryn_content_realization_items(litryn_document_realization(document)),
            .resolve_font = litryn_font_opentype_resolve,
            .font_user = policy->fonts,
            .shape = litryn_typesetting_harfbuzz_shape,
            .shape_user = &hb,
            .metrics = litryn_font_opentype_metrics,
            .metrics_user = policy->fonts,
            .face_metrics = litryn_font_opentype_face_metrics,
            .face_metrics_user = policy->fonts,
            .script_glyphs = litryn_font_opentype_script_glyphs,
            .script_glyphs_user = policy->fonts,
            .math_face = litryn_font_opentype_math_face,
            .math_face_user = policy->fonts,
            .math_family = LITRYN_MATH_RELEASE_FAMILY,
            .math_family_length = sizeof(LITRYN_MATH_RELEASE_FAMILY) - 1,
            .strut = policy->publishing ? declared_strut : litryn_native_strut,
            .strut_user = policy->publishing ? &frame_struts : NULL,
            .spacing = policy->publishing ? NULL : litryn_native_spacing,
            .spacing_user =
                (void *)litryn_content_realization_items(litryn_document_realization(document)),
            .resources = litryn_font_opentype_resources(policy->fonts),
            .publication = publication,
            .resource_namespace =
                litryn_font_resources_namespace(litryn_font_opentype_resources(policy->fonts)),
            .page = policy->page,
            .composition = composition.present ? &composition : NULL,
            .observe_phase = layout_stage,
            .observe_user = &timer,
            .measure = measure,
            .page_extent = policy->publishing ? 0 : policy->page_extent,
            .frames = policy->publishing ? &frames : NULL,
            .previous = policy->previous && policy->previous->frame
                            ? litryn_render_frame_display(policy->previous->frame)
                            : NULL,
            .records = policy->records_allocator,
            .placements =
                policy->publishing && frame_placements.element_size ? &frame_placements : NULL,
            .limits = limits.display};
#ifdef LITRYN_TEXT_OPTIMIZER
        litryn_paragraph_work_budget budget;
        litryn_text_layout_search_budget_init(&budget, litryn_source_length(source));
        request.search_budget = policy->search_budget ? policy->search_budget : &budget;
        request.reference_search = policy->reference_search;
        request.refuse_overset = policy->refuse_overset;
        request.verify_reuse = policy->verify_pages;
        const litryn_paragraph_work_budget initial = *request.search_budget;
#endif
        s = litryn_text_layout(a, &request, &layout);
#ifdef LITRYN_TEXT_OPTIMIZER
        for (size_t i = 0; i < LITRYN_PARAGRAPH_WORK_COUNT; ++i)
        {
            layout.search_used[i] = initial.remaining[i] - request.search_budget->remaining[i];
        }
        layout.search_exhausted = request.search_budget->exhausted == LITRYN_PARAGRAPH_WORK_COUNT
                                      ? 0
                                      : (unsigned)request.search_budget->exhausted + 1;
#endif
        /* The independent check behind pages taken from the last display: the same story
         * composed cold, with no previous display and no plan store, gives an equal display. */
        if (s == LITRYN_OK && layout.display && policy->verify_pages &&
            (layout.matched_pages || layout.matched_lines || layout.copied_paragraphs))
        {
            litryn_text_layout_request cold = request;
            cold.previous = NULL;
            cold.reuse = NULL;
            cold.records = (litryn_allocator){0};
            cold.observe_phase = NULL;
            cold.placements = NULL;
            litryn_text_layout_report fresh = {0};
#ifdef LITRYN_TEXT_OPTIMIZER
            litryn_paragraph_work_budget cold_budget;
            litryn_text_layout_search_budget_init(&cold_budget, litryn_source_length(source));
            cold.search_budget = &cold_budget;
#endif
            s = litryn_text_layout(a, &cold, &fresh);
            bool equal = false;
            if (s == LITRYN_OK)
            {
                s = fresh.display ? litryn_text_display_equal(layout.display, fresh.display, &equal)
                                  : LITRYN_ERROR_INVALID_ARGUMENT;
            }
            litryn_text_display_destroy(fresh.display);
            if (s == LITRYN_OK && !equal)
            {
                s = LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        if (s == LITRYN_OK && layout.display && authored)
        {
            s = path_plain(document, authored, &layout);
        }
        if (s == LITRYN_OK && layout.display && authored && has_turns)
        {
            s = turned_fit(document, p.table_spans, &layout);
        }
        report->layout = layout;
        report->layout.display = NULL;
        if (s == LITRYN_OK && !layout.display)
        {
            size_t start = layout.phase == LITRYN_TEXT_LAYOUT_SHAPE ? layout.shaping.logical_start
                                                                    : layout.logical_start;
            if (layout.refusal == LITRYN_TEXT_LAYOUT_REFUSAL_ANCHOR_FLOW ||
                layout.refusal == LITRYN_TEXT_LAYOUT_REFUSAL_UNPLACED ||
                layout.refusal == LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_ANCHOR)
            {
                /* At the object at a column's edge: its paragraph holds no text, its construct its
                 * origin; unplaced, the object before its anchor line, which goes with it; moving
                 * lines beside a wrap, the object at that paragraph. */
                litryn_text_itemization_view placed;
                s = litryn_text_itemization_get(
                    litryn_content_realization_items(litryn_document_realization(document)),
                    &placed);
                for (size_t i = 0;
                     s == LITRYN_OK && i < placed.paragraph_count && !report->has_origin; ++i)
                {
                    if (placed.paragraphs[i].object && placed.paragraphs[i].edge &&
                        placed.paragraphs[i].marker_origin.length &&
                        (layout.refusal == LITRYN_TEXT_LAYOUT_REFUSAL_ANCHOR_FLOW ||
                         placed.paragraphs[i].logical_start == start))
                    {
                        report->origin = placed.paragraphs[i].marker_origin;
                        report->has_origin = true;
                    }
                }
            }
            if ((layout.refusal == LITRYN_TEXT_LAYOUT_REFUSAL_FRAME_ALIGN ||
                 layout.refusal == LITRYN_TEXT_LAYOUT_REFUSAL_FRAME_BASELINE ||
                 layout.refusal == LITRYN_TEXT_LAYOUT_REFUSAL_FRAME_GROW) &&
                frames.publishing)
            {
                /* At the frame's own vertical-align, first-baseline or grow, else the frame
                 * (STATUS "Frame alignment and growth"). */
                litryn_publishing_view graph;
                s = litryn_publishing_get(frames.publishing, &graph);
                const litryn_authored_origin at =
                    s != LITRYN_OK || layout.refused_frame >= graph.frame_count
                        ? (litryn_authored_origin){0}
                    : layout.refusal == LITRYN_TEXT_LAYOUT_REFUSAL_FRAME_ALIGN
                        ? graph.frames[layout.refused_frame].align_value
                    : layout.refusal == LITRYN_TEXT_LAYOUT_REFUSAL_FRAME_BASELINE
                        ? graph.frames[layout.refused_frame].baseline_value
                    : graph.frames[layout.refused_frame].grow_binding.length
                        ? graph.frames[layout.refused_frame].grow_binding
                        : graph.frames[layout.refused_frame].whole;
                if (at.length)
                {
                    report->origin = at;
                    report->has_origin = true;
                }
            }
            size_t at = 0;
            for (size_t i = 0; i < view.mapping_count && !report->has_origin; ++i)
            {
                const litryn_evaluated_mapping mapping = litryn_evaluated_mapping_at(&view, &at, i);
                const litryn_evaluated_mapping *m = &mapping;
                if (start < m->source.logical_start ||
                    start - m->source.logical_start >= m->source.logical_length)
                {
                    continue;
                }
                if (m->component != SIZE_MAX)
                {
                    report->origin = view.calls[view.components[m->component].call].whole;
                    report->has_origin = true;
                }
                else if (m->source.origin.length)
                {
                    report->origin = m->source.origin;
                    report->has_origin = true;
                }
                if (report->has_origin)
                {
                    break;
                }
            }
            static const litryn_publishing_hint hints[] = {
                [LITRYN_TEXT_LAYOUT_REFUSAL_NONE] = LITRYN_PUBLISHING_HINT_NONE,
                [LITRYN_TEXT_LAYOUT_REFUSAL_SPLIT_COLUMNS] = LITRYN_PUBLISHING_HINT_SPLIT_COLUMNS,
                [LITRYN_TEXT_LAYOUT_REFUSAL_SPLIT_PARAGRAPH] =
                    LITRYN_PUBLISHING_HINT_SPLIT_PARAGRAPH,
                [LITRYN_TEXT_LAYOUT_REFUSAL_SPAN_COLUMNS] = LITRYN_PUBLISHING_HINT_SPAN_COLUMNS,
                [LITRYN_TEXT_LAYOUT_REFUSAL_SPAN_PARAGRAPH] = LITRYN_PUBLISHING_HINT_SPAN_PARAGRAPH,
                [LITRYN_TEXT_LAYOUT_REFUSAL_TABLE_ROWS] = LITRYN_PUBLISHING_HINT_TABLE_ROWS,

                [LITRYN_TEXT_LAYOUT_REFUSAL_FOOTNOTE_FLOW] = LITRYN_PUBLISHING_HINT_FOOTNOTE_FLOW,
                [LITRYN_TEXT_LAYOUT_REFUSAL_UNPLACED] = LITRYN_PUBLISHING_HINT_UNPLACED,
                [LITRYN_TEXT_LAYOUT_REFUSAL_ANCHOR_FLOW] = LITRYN_PUBLISHING_HINT_ANCHOR_FLOW,
                [LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_FLOW] = LITRYN_PUBLISHING_HINT_WRAP_FLOW,
                [LITRYN_TEXT_LAYOUT_REFUSAL_CELL_TURN] = LITRYN_PUBLISHING_HINT_CELL_TURN,
                [LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_NOTES] = LITRYN_PUBLISHING_HINT_WRAP_NOTES,
                [LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_ANCHOR] = LITRYN_PUBLISHING_HINT_WRAP_ANCHOR,
                [LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_LIST] = LITRYN_PUBLISHING_HINT_WRAP_LIST,
                [LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_CAP] = LITRYN_PUBLISHING_HINT_WRAP_CAP,
                [LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_FIRST_LINE] =
                    LITRYN_PUBLISHING_HINT_WRAP_FIRST_LINE,
                [LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_BALANCE] = LITRYN_PUBLISHING_HINT_WRAP_BALANCE,
                [LITRYN_TEXT_LAYOUT_REFUSAL_FRAME_ALIGN] = LITRYN_PUBLISHING_HINT_FRAME_ALIGN,
                [LITRYN_TEXT_LAYOUT_REFUSAL_FRAME_BASELINE] = LITRYN_PUBLISHING_HINT_FRAME_BASELINE,
                [LITRYN_TEXT_LAYOUT_REFUSAL_FRAME_GROW] = LITRYN_PUBLISHING_HINT_FRAME_GROW};
            report->hint = (size_t)layout.refusal < sizeof(hints) / sizeof(*hints)
                               ? hints[layout.refusal]
                               : LITRYN_PUBLISHING_HINT_NONE;
            /* Maths with no face to set it in, or notation its face cannot set (3153). */
            if (layout.phase == LITRYN_TEXT_LAYOUT_SHAPE &&
                (layout.shaping.outcome == LITRYN_TYPESETTING_MATH_UNAVAILABLE ||
                 layout.shaping.outcome == LITRYN_TYPESETTING_MATH_REFUSED))
            {
                report->hint = LITRYN_PUBLISHING_HINT_MATH_FACE;
            }
            /* Its `math-font` names no declared face, or one with no MATH table (3154). */
            if (layout.phase == LITRYN_TEXT_LAYOUT_SHAPE &&
                layout.shaping.outcome == LITRYN_TYPESETTING_MATH_FONT)
            {
                report->hint = LITRYN_PUBLISHING_HINT_MATH_FONT;
            }
            /* A title's maths set again in generated text (a contents entry, a running head) is
             * refused at the construct that generates it. */
            at = 0;
            for (size_t i = 0; i < view.mapping_count && !report->has_origin &&
                               (report->hint == LITRYN_PUBLISHING_HINT_MATH_FACE ||
                                report->hint == LITRYN_PUBLISHING_HINT_MATH_FONT);
                 ++i)
            {
                const litryn_text_mapping m = litryn_evaluated_mapping_at(&view, &at, i).source;
                if (start < m.logical_start || start - m.logical_start >= m.logical_length ||
                    m.owner.domain != LITRYN_FLOW_GENERATED ||
                    m.owner.occurrence >= view.occurrence_count)
                {
                    continue;
                }
                const litryn_content_occurrence *o = &view.occurrences[m.owner.occurrence].source;
                if (o->owner.domain == LITRYN_FLOW_AUTHORED && view.story_authored &&
                    litryn_authored_handle_is_valid(o->authored) &&
                    litryn_authored_result_origin(view.story_authored, o->authored, 0,
                                                  &report->origin) == LITRYN_OK)
                {
                    report->has_origin = true;
                }
                break;
            }
            s = LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    /* The display is read here, before a capture's frame takes it. */
    if (s == LITRYN_OK && policy->on_layout && layout.display)
    {
        s = policy->on_layout(policy->on_layout_user, layout.display, frame_breaks.data,
                              frame_breaks.length);
    }
    if (s == LITRYN_OK && capture)
    {
        s = litryn_render_frame_create(
            a, layout.display, semantics.view,
            litryn_content_realization_items(litryn_document_realization(document)), &p.frame);
    }
    if (p.frame)
    {
        layout.display = NULL;
        semantics.view = NULL;
        s = s == LITRYN_OK ? collect_figures(a, &p, document, policy->publishing, report) : s;
        s = s == LITRYN_OK ? collect_boxes(a, &p, document) : s;
        s = s == LITRYN_OK ? collect_tables(a, &p, document) : s;
        s = s == LITRYN_OK ? collect_semantics(a, &p, document, source, authored, policy) : s;
        s = s == LITRYN_OK ? collect_placements(a, &p, &frame_placements, &frame_keeps,
                                                &frame_breaks, document)
                           : s;
    }
    p.layout = layout;
    if (!capture)
    {
        p.layout.display = NULL; /* Still owned by layout; released below. */
    }
    if (s == LITRYN_OK && p.layout.overset && policy->publishing)
    {
        /* An empty story's caret line holds no text, so nothing it could lose is overset. */
        litryn_text_itemization_view placed;
        s = litryn_text_itemization_get(
            litryn_content_realization_items(litryn_document_realization(document)), &placed);
        if (s == LITRYN_OK && placed.paragraph_count == 1 && placed.paragraphs[0].transient)
        {
            p.layout.overset = 0;
        }
    }
    p.fonts = policy->fonts;
    if (s == LITRYN_OK && capture)
    {
        clock_stage(&timer, 7);
        report->phase = LITRYN_NATIVE_OUTLINES;
    }
    if (s == LITRYN_OK && capture)
    {
        clock_stage(&timer, 8);
        report->phase = LITRYN_NATIVE_INSPECTION;
    }
    if (s == LITRYN_OK && capture)
    {
        if (syntax && authored)
        {
            /* A book's text (LANGUAGE_12 §7) is edited here only in a story of this session's own
             * file (entry 0); another file's is shown, and edited in that file's session. */
            const bool book = litryn_authored_result_source_count(authored) > 1 &&
                              (!policy->publishing || !policy->direct_story ||
                               model.stories[policy->story].whole.source_entry != 0);
            s = litryn_visual_targets_create(
                a, litryn_render_frame_semantics(p.frame), source, syntax, authored, limits.targets,
                (litryn_visual_admission){
                    .kind = book || (policy->publishing && model.stories[policy->story].instance)
                                ? LITRYN_VISUAL_ADMIT_READ_ONLY
                            : policy->direct_story ? LITRYN_VISUAL_ADMIT_STORY
                                                   : LITRYN_VISUAL_ADMIT_FORWARDED,
                    .publishing =
                        !book && policy->direct_story && !model.stories[policy->story].instance
                            ? policy->publishing
                            : NULL,
                    .story = !book && policy->direct_story && !model.stories[policy->story].instance
                                 ? policy->story
                                 : 0,
                    .previous = policy->previous ? &policy->previous->answers : NULL,
                    .answers = &p.answers,
                    .lineage = policy->authored_lineage,
                    .locate = locate_text,
                    .locate_user = authored,
                    .verify_answers = policy->verify_pages},
                &p.edits);
        }
    }
    litryn_native_gap_placements gaps = {0};
    if (s == LITRYN_OK && capture && syntax && authored)
    {
        s = litryn_native_gap_create(a, p.frame, &p.edits, limits.gaps, &gaps);
    }
    /* A page whose display records were taken from the story's last display and whose semantic
     * signature equals that page's takes its regions and cells from there too. */
    if (s == LITRYN_OK && capture && syntax && authored)
    {
        /* Pages the display matched to the story's last capture copy their items part from
         * there when their items are that page's moved (verify signs and compares them). */
        const litryn_native_presentation *last = policy->previous;
        litryn_page_semantics_previous previous = {0};
        litryn_text_display_view matched;
        litryn_evaluated_snapshot was_view;
        if (last && last->frame && last->page_semantics.items.length &&
            litryn_text_display_get(litryn_render_frame_display(p.frame), &matched) == LITRYN_OK &&
            matched.matches &&
            litryn_evaluated_get(litryn_render_frame_semantics(last->frame), &was_view) ==
                LITRYN_OK &&
            last->edits.view == litryn_render_frame_semantics(last->frame))
        {
            previous = (litryn_page_semantics_previous){.semantics = &last->page_semantics,
                                                        .view = &was_view,
                                                        .targets = &last->edits,
                                                        .matches = matched.matches,
                                                        .match_count = matched.page_count,
                                                        .verify = policy->verify_pages};
        }
        s = litryn_page_semantics_create(a, p.frame, &p.edits, &gaps, authored,
                                         previous.semantics ? &previous : NULL, &p.page_semantics);
    }
    size_t *same_pages = NULL;
    size_t page_count = 0;
    litryn_inspection_reuse reuse = {0};
    unsigned char *passed = NULL; /* Per moved line: litryn_inspection_reuse.passed. */
    litryn_vector moves = {0};    /* litryn_line_move per line, while capturing. */
    const litryn_native_presentation *was = policy->previous;
    if (s == LITRYN_OK && capture && syntax && authored && was && was->frame && was->inspection &&
        was->interaction.geometry && was->page_semantics.ends.length)
    {
        litryn_text_display_view shown;
        s = litryn_text_display_get(litryn_render_frame_display(p.frame), &shown);
        size_t same = 0;
        if (s == LITRYN_OK && (shown.matches || shown.line_matches) && shown.page_count)
        {
            page_count = shown.page_count;
            s = litryn_allocate(a, page_count * sizeof(size_t), _Alignof(size_t),
                                (void **)&same_pages);
            for (size_t i = 0; s == LITRYN_OK && i < page_count; ++i)
            {
                same_pages[i] =
                    shown.matches && shown.matches[i] != SIZE_MAX &&
                            litryn_page_semantics_equal(&p.page_semantics, i, &was->page_semantics,
                                                        shown.matches[i])
                        ? shown.matches[i]
                        : SIZE_MAX;
                same += same_pages[i] != SIZE_MAX;
            }
            /* A page holding a repeated table row's band (LANGUAGE_12 §8) is captured afresh:
             * the band follows rows elsewhere, which its own records do not show. */
            const litryn_inspection_band *bands = p.table_bands.data;
            for (size_t k = 0; s == LITRYN_OK && k < p.table_bands.length; ++k)
            {
                const size_t page = shown.lines[bands[k].line].page;
                same -= page < page_count && same_pages[page] != SIZE_MAX;
                if (page < page_count)
                {
                    same_pages[page] = SIZE_MAX;
                }
            }
        }
        p.reused_records = s == LITRYN_OK ? same : 0;
        /* Lines the display moved from the last display, each proved to read that line's items
         * moved, pass their regions and cells on (LIVE_PUBLISHING, line records by reference). */
        if (s == LITRYN_OK && shown.line_matches &&
            was->edits.view == litryn_render_frame_semantics(was->frame))
        {
            s = litryn_line_moves_create(a, p.frame, &p.edits, &gaps, was->frame, &was->edits,
                                         &moves);
        }
        if (s == LITRYN_OK && moves.length)
        {
            s = litryn_allocate(a, moves.length, 1, (void **)&passed);
            if (s == LITRYN_OK)
            {
                memset(passed, 0, moves.length);
            }
        }
        if (s == LITRYN_OK && (same || moves.length))
        {
            reuse = (litryn_inspection_reuse){.pages = same_pages,
                                              .display = litryn_render_frame_display(p.frame),
                                              .previous_display =
                                                  litryn_render_frame_display(was->frame),
                                              .bases = p.page_semantics.bases.data,
                                              .previous_bases = was->page_semantics.bases.data,
                                              .inspection = was->inspection,
                                              .interaction = &was->interaction,
                                              .lines = moves.length ? moves.data : NULL,
                                              .passed = passed};
        }
    }
    /* Glyph outlines, but none for a page whose regions are taken from the last capture: that
     * capture reads no outline of it. They are timed with the inspection they serve. */
    if (s == LITRYN_OK && capture)
    {
        bool *skip = NULL;
        if (reuse.pages && page_count)
        {
            s = litryn_allocate(a, page_count * sizeof(bool), _Alignof(bool), (void **)&skip);
            for (size_t i = 0; s == LITRYN_OK && i < page_count; ++i)
            {
                skip[i] = same_pages[i] != SIZE_MAX;
            }
        }
        if (s == LITRYN_OK)
        {
            s = litryn_font_outline_bounds_pages(a, litryn_render_frame_display(p.frame), skip,
                                                 limits.outlines, &bounds, &p.bounds);
        }
        litryn_deallocate(a, skip, skip ? page_count * sizeof(bool) : 0, _Alignof(bool));
    }
    report->bounds = p.bounds;
    if (s == LITRYN_OK && capture)
    {
        s = litryn_inspection_capture_bands(
            a, policy->records_allocator, p.frame, bounds.data, bounds.length,
            syntax ? &p.edits : NULL, syntax ? &gaps : NULL, reuse.pages ? &reuse : NULL,
            p.table_bands.data, p.table_bands.length, limits.inspection, &p.inspection,
            &report->inspection_capture_visits);
    }
    if (s == LITRYN_OK && capture && syntax && authored)
    {
        s = litryn_native_edit_capture_create(
            a, policy->records_allocator, p.frame, p.inspection, &p.edits, &gaps, authored,
            reuse.pages ? &reuse : NULL, limits.edit, &p.interaction);
    }
    /* The independent check: the same capture from nothing gives equal regions and cells. */
    if (s == LITRYN_OK && reuse.pages && policy->verify_pages)
    {
        litryn_native_inspection *cold = NULL;
        litryn_native_edit_capture cold_edit = {0};
        litryn_vector every = {0};
        litryn_font_outline_work every_work = {0};
        s = litryn_font_outline_bounds(a, litryn_render_frame_display(p.frame), limits.outlines,
                                       &every, &every_work);
        if (s == LITRYN_OK)
        {
            s = litryn_inspection_capture_bands(
                a, (litryn_allocator){0}, p.frame, every.data, every.length, &p.edits, &gaps, NULL,
                p.table_bands.data, p.table_bands.length, limits.inspection, &cold, NULL);
        }
        litryn_vector_destroy(&every);
        if (s == LITRYN_OK)
        {
            s = litryn_native_edit_capture_create(a, (litryn_allocator){0}, p.frame, cold, &p.edits,
                                                  &gaps, authored, NULL, limits.edit, &cold_edit);
        }
        if (s == LITRYN_OK &&
            !(captures_equal(p.inspection, cold) && edits_equal(&p.interaction, &cold_edit)))
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_native_edit_capture_destroy(&cold_edit);
        litryn_native_inspection_destroy(cold);
    }
    size_t taken = 0;
    for (size_t i = 0; passed && i < moves.length; ++i)
    {
        taken += passed[i] == 3u;
    }
    /* Whatever this capture took, the publication its last display was captured for: the display's
     * line matches refer to that display. */
    if (s == LITRYN_OK && (p.reused_records || taken || reuse.display))
    {
        litryn_text_display_view last;
        s = litryn_text_display_get(litryn_render_frame_display(was->frame), &last);
        if (s == LITRYN_OK && p.reused_records)
        {
            s = litryn_vector_init(&p.record_pages, a, sizeof(size_t), _Alignof(size_t));
            if (s == LITRYN_OK)
            {
                s = litryn_vector_append(&p.record_pages, same_pages, page_count);
            }
        }
        if (s == LITRYN_OK && taken)
        {
            s = litryn_vector_init(&p.record_lines, a, sizeof(size_t), _Alignof(size_t));
            if (s == LITRYN_OK)
            {
                s = litryn_vector_reserve_exact(&p.record_lines, moves.length);
            }
            const litryn_line_move *m = moves.data;
            for (size_t i = 0; s == LITRYN_OK && i < moves.length; ++i)
            {
                const size_t from = passed[i] == 3u ? m[i].from : SIZE_MAX;
                s = litryn_vector_append(&p.record_lines, &from, 1);
            }
        }
        p.record_publication = last.publication;
    }
    if (passed)
    {
        litryn_deallocate(a, passed, moves.length, 1);
    }
    litryn_deallocate(a, same_pages, page_count * sizeof(size_t), _Alignof(size_t));
    litryn_vector_destroy(&moves);
    /* Snapshot chunks equal to the last presentation's keep its written bytes. The store exists
     * from capture on, so a publication can fill it in its own allocator. */
    if (s == LITRYN_OK && capture && !p.chunk_known.element_size)
    {
        s = litryn_vector_init(&p.chunk_bytes, a, 1, 1);
        if (s == LITRYN_OK)
        {
            s = litryn_vector_init(&p.chunk_ends, a, sizeof(size_t), _Alignof(size_t));
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_init(&p.chunk_known, a, sizeof(bool), _Alignof(bool));
        }
    }
    if (s == LITRYN_OK && capture && was && was->frame && was->chunk_known.length)
    {
        litryn_evaluated_snapshot now;
        litryn_evaluated_snapshot last;
        s = litryn_evaluated_get(litryn_render_frame_semantics(p.frame), &now);
        if (s == LITRYN_OK)
        {
            s = litryn_evaluated_get(litryn_render_frame_semantics(was->frame), &last);
        }
        const size_t count = now.paragraph_count + 1;
        size_t *match = NULL;
        if (s == LITRYN_OK && was->chunk_known.length == last.paragraph_count + 1 &&
            was->chunk_ends.length == was->chunk_known.length)
        {
            s = litryn_allocate(a, count * sizeof(size_t), _Alignof(size_t), (void **)&match);
            if (s == LITRYN_OK)
            {
                s = litryn_snapshot_chunks_match(litryn_render_frame_semantics(was->frame),
                                                 litryn_render_frame_semantics(p.frame), match,
                                                 count, policy->verify_pages);
            }
            const unsigned char *old_bytes = was->chunk_bytes.data;
            const size_t *old_ends = was->chunk_ends.data;
            const bool *old_known = was->chunk_known.data;
            for (size_t i = 0; s == LITRYN_OK && i < count; ++i)
            {
                const size_t j = match[i];
                const bool known = j != SIZE_MAX && old_known[j];
                if (known)
                {
                    const size_t from = j ? old_ends[j - 1] : 0;
                    s = litryn_vector_append(&p.chunk_bytes, old_bytes + from, old_ends[j] - from);
                }
                if (s == LITRYN_OK)
                {
                    s = litryn_vector_append(&p.chunk_ends, &p.chunk_bytes.length, 1);
                }
                if (s == LITRYN_OK)
                {
                    s = litryn_vector_append(&p.chunk_known, &known, 1);
                }
            }
        }
        litryn_deallocate(a, match, count * sizeof(size_t), _Alignof(size_t));
    }
    report->gap_visits = gaps.visits;
    litryn_native_gap_destroy(&gaps);
    litryn_vector_destroy(&bounds);
    if (s == LITRYN_OK && capture)
    {
        litryn_inspection_view descriptors;
        litryn_inspection_work work = {0};
        s = litryn_native_inspection_get(p.inspection, &descriptors, &work);
        report->inspection = work;
        if (s == LITRYN_OK)
        {
            report->regions = descriptors.region_count;
            if (work.storage_bytes > SIZE_MAX - p.interaction.storage_bytes)
            {
                s = LITRYN_ERROR_LIMIT;
            }
            else
            {
                report->query_bytes = work.storage_bytes + p.interaction.storage_bytes;
            }
        }
        clock_stage(&timer, 9);
        report->phase = LITRYN_NATIVE_SERIALIZATION;
    }
    if (serialize)
    {
        if (s == LITRYN_OK)
        {
            if (profile)
            {
                profile->revision = view.identity.revision;
                profile->source_id = view.identity.source_id.value;
                profile->source_bytes = view.identity.source_length;
            }
            litryn_serialization_begin(profile, 0);
            s = litryn_vector_init(&p.source, a, 1, 1);
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_reserve(&p.source, view.identity.source_length);
        }
        if (s == LITRYN_OK)
        {
            s = litryn_source_copy(source, view.identity.revision, 0, view.identity.source_length,
                                   p.source.data);
        }
        if (s == LITRYN_OK)
        {
            p.source.length = view.identity.source_length;
        }
        if (profile && (profile->entered & 1u))
        {
            litryn_serialization_end(profile, 0);
        }
        if (s == LITRYN_OK)
        {
            litryn_serialization_begin(profile, 1);
            s = litryn_native_inspection_segments(a, p.inspection, p.interaction.geometry, NULL,
                                                  NULL, 16000000, &packet, &packet_ends);
            packet_length = packet.length;
            litryn_serialization_end(profile, 1);
        }
        litryn_text_svg_work work;
        if (s == LITRYN_OK)
        {
            litryn_serialization_begin(profile, 2);
            s = litryn_text_svg_fragment_observe(
                a, litryn_render_frame_display(p.frame),
                (litryn_text_svg_limits){SIZE_MAX, LITRYN_TEXT_SVG_SEGMENTS_UNBOUNDED, SIZE_MAX,
                                         SIZE_MAX, SIZE_MAX, SIZE_MAX, INT64_MAX, 0,
                                         policy->glyph_runs, NULL, 0, false, 0, NULL, 0, NULL},
                &svg, &work, profile ? svg_stage : NULL, profile);
            litryn_serialization_svg(profile, 4);
            litryn_serialization_end(profile, 2);
        }
        if (s == LITRYN_OK)
        {
            litryn_serialization_begin(profile, 3);
            litryn_native_html_parts parts = {
                .edits = syntax ? &p.edits : NULL,
                .story_id = policy->publishing ? scope.story_id : NULL,
                .overset = policy->publishing && layout.overset,
                .svg = svg.data,
                .svg_length = svg.length,
                .sections = policy->update_sections,
                .packet = packet.data,
                .packet_length = packet_length,
                .packet_ends = packet_ends.data,
                .packet_end_count = packet_ends.length,
                /* Prose preserves the caller fallback. A selected story uses its
                 * first authored page body; actual variable geometry is in the
                 * native page/column tables, not these fallback scalars. */
                .measure = (litryn_u64)measure,
                .page_extent = (litryn_u64)page_extent,
                .resource_namespace =
                    litryn_font_resources_namespace(litryn_font_opentype_resources(policy->fonts))};
            parts.publication_work[0] = packet_length;
            parts.publication_work[1] = packet_length;
            parts.plan_reuse[0] = layout.reuse_hits;
            for (size_t k = 0; k < 4; ++k)
            {
                parts.optimizer_cpu[k] = optimizer_cpu[k];
            }
            parts.plan_reuse[1] = layout.reuse_misses;
            parts.plan_reuse[2] = layout.reuse_key_bytes;
            parts.plan_reuse[3] = layout.reuse_compare_bytes;
            parts.plan_reuse[4] = layout.reuse_probes;
            for (size_t k = 0; k < 4; ++k)
            {
                parts.plan_reuse[5 + k] = layout.reuse_admitted[k];
            }
            s = litryn_native_presentation_relocation(&p, post, policy->direct_story, &parts);
            litryn_serialization_end(profile, 3);
            if (s == LITRYN_OK)
            {
                litryn_serialization_begin(profile, 4);
                s = litryn_evaluated_native_html(a, litryn_render_frame_semantics(p.frame),
                                                 p.source.data, p.source.length, &parts, cap,
                                                 &p.html);
                litryn_serialization_end(profile, 4);
            }
        }
    }

    /* Earlier failures may never enter slot 9. Do not mislabel their unwind. */
    litryn_serialization_profile *cleanup_profile = timer.slot == 9 ? profile : NULL;
    litryn_serialization_begin(cleanup_profile, 5);
    report->packet_bytes = packet_length;
    report->svg_bytes = svg.length;
    litryn_vector_destroy(&packet);
    litryn_vector_destroy(&packet_ends);
    litryn_vector_destroy(&svg);
    litryn_vector_destroy(&frame_spacing);
    litryn_vector_destroy(&frame_struts);
    litryn_vector_destroy(&frame_composers);
    litryn_vector_destroy(&frame_breaks);
    litryn_vector_destroy(&frame_keeps);
    litryn_vector_destroy(&frame_placements);
    litryn_vector_destroy(&frame_indents);
    litryn_vector_destroy(&frame_insets);
    litryn_vector_destroy(&frame_cells);
    litryn_vector_destroy(&frame_rows);
    litryn_vector_destroy(&frame_roles);
    litryn_vector_destroy(&frame_row_spans);
    litryn_vector_destroy(&frame_turns);
    litryn_vector_destroy(&frame_cell_edges);
    litryn_vector_destroy(&frame_anchors);
    litryn_vector_destroy(&frame_kept);
    litryn_vector_destroy(&frame_lines);
    litryn_vector_destroy(&frame_lanes);
    litryn_vector_destroy(&frame_spans);
    litryn_vector_destroy(&frame_grid);
    litryn_vector_destroy(&frame_gutters);
    litryn_vector_destroy(&frame_hanging);
    litryn_evaluated_destroy(semantics.view);
    litryn_text_display_destroy(layout.display);
    litryn_serialization_end(cleanup_profile, 5);
    clock_stage(&timer, timer.slot);
    if (profile)
    {
        profile->result = s;
        profile->packet_bytes = report->packet_bytes;
        profile->svg_bytes = report->svg_bytes;
        profile->output_bytes = p.html.length;
    }
    if (s != LITRYN_OK)
    {
        litryn_native_presentation_destroy(&p);
        return s;
    }
    report->phase = LITRYN_NATIVE_READY;
    *out = p;
    return LITRYN_OK;
}

litryn_result litryn_native_presentation_create(
    litryn_allocator a, const litryn_document_result *document, const litryn_source *source,
    const litryn_syntax_tree *syntax, const litryn_authored_result *authored,
    litryn_u64 publication, const litryn_live_native_policy *policy,
    litryn_evaluated_limits projection, size_t cap, const litryn_authored_edit_post_selection *post,
    litryn_native_presentation *out, litryn_native_report *report)
{
    return create(a, document, source, syntax, authored, publication, policy, projection, cap, post,
                  out, report, true);
}

litryn_result
litryn_native_presentation_capture(litryn_allocator a, const litryn_document_result *document,
                                   const litryn_source *source, const litryn_syntax_tree *syntax,
                                   const litryn_authored_result *authored, litryn_u64 publication,
                                   const litryn_live_native_policy *policy,
                                   litryn_evaluated_limits projection,
                                   litryn_native_presentation *out, litryn_native_report *report)
{
    if (!policy || !policy->publishing || !policy->direct_story || policy->serialization ||
        !syntax || !authored)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return create(a, document, source, syntax, authored, publication, policy, projection, 0, NULL,
                  out, report, false);
}
