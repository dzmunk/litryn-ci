#include "native_layout_inputs.h"
#include "native_timing.h"
#ifdef LITRYN_TEXT_OPTIMIZER
#include "paragraph_optimizer.h"
#endif
#include "authored_reuse.h"
#include "authored_value.h"
#include "evaluated_html.h"
#include "font_outline.h"
#include "native_inspection_packet.h"
#include "native_page_targets.h"
#include "native_policy.h"
#include "native_presentation.h"
#include "native_semantics.h"
#include "optical_kerning.h"
#include "page_geometry.h"
#include "text_svg.h"
#include "typesetting_harfbuzz.h"
#include <stddef.h>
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
        /* No artificial ceiling (DEVELOPMENT "No artificial limits"): a document's pages, lines,
         * clusters, glyphs, mappings and bytes are bounded by the memory they take, which refuses
         * cleanly when an allocation really fails. The counts are still debited and reported. */
        .display = {SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX},
        .outlines = {SIZE_MAX, SIZE_MAX, SIZE_MAX, INT64_MAX},
        /* Counts, storage and construction work have no fixed allowance either; a depth, and the
         * visits and candidates of one query, stay as bounds on a single operation's work. */
        .targets = {SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX},
        .inspection = {SIZE_MAX, SIZE_MAX, 8000000, 1000, SIZE_MAX, false, false, 0},
        .edit = {SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, 8000000, SIZE_MAX, SIZE_MAX, SIZE_MAX,
                 SIZE_MAX, false, false}};
}

void litryn_publication_queries_limit(litryn_publication_queries queries,
                                      litryn_inspection_limits *inspection,
                                      litryn_native_edit_limits *edit)
{
    const bool here = queries == LITRYN_PUBLICATION_QUERIES_HERE;
    inspection->without_hits |= !here;
    edit->without_movement |= !here;
    edit->without_points |= !here;
}

/* A vector of `count` zeros. */
static litryn_result zeros(litryn_vector *v, size_t count)
{
    TRY(litryn_vector_reserve_exact(v, count));
    if (count)
    {
        memset(v->data, 0, count * v->element_size);
    }
    v->length = count;
    return LITRYN_OK;
}

/* A paragraph not read yet, in the runs of collect_boxes. */
#define RUN_UNREAD SIZE_MAX

/* The runs of paragraphs [first, end), which begin and end where no box runs on, into `runs`, and
 * a copy of each box they draw, equal boxes once. */
static litryn_result read_boxes(litryn_native_presentation *p,
                                const litryn_text_itemization_view *items, size_t first, size_t end,
                                size_t *runs)
{
    size_t open = 0;
    for (size_t i = first; i < end; ++i)
    {
        runs[i] = 0;
        const litryn_paragraph_box *box = litryn_input_paragraph_box(items, i);
        if (!box || litryn_text_paragraph_of(items, i)->list_marker)
        {
            continue; /* A marker takes its item's run, below. */
        }
        litryn_layout_unit sides[4] = {0};
        bool opens = false, closes = false;
        TRY(litryn_input_paragraph_box_sides(items, i, sides, &opens, &closes));
        if (opens || !open)
        {
            litryn_paragraph_box held = *box;
            TRY(litryn_paragraph_box_translate(&held, &p->stops,
                                               litryn_typography_stop_lists(items->typography)));
            const litryn_paragraph_box *copies = p->boxes.data;
            size_t copy = 0;
            while (copy < p->boxes.length && !litryn_paragraph_box_equal(&copies[copy], &held))
            {
                ++copy;
            }
            if (copy == p->boxes.length)
            {
                TRY(litryn_vector_append(&p->boxes, &held, 1));
            }
            litryn_native_box_run run = {
                .box = copy, .first = SIZE_MAX, .text_left = INT64_MAX, .text_right = INT64_MIN};
            /* In a table's cell, the cell's content edges stand for its column's. */
            table_place here = {0};
            TRY(litryn_input_table_place_of(items, i, &p->table_spans, &here));
            if (here.table)
            {
                run.cell_left = here.left + here.inset[3];
                run.cell_right = here.right - here.inset[1];
            }
            TRY(litryn_vector_append(&p->box_runs, &run, 1));
            open = p->box_runs.length;
        }
        runs[i] = open;
        open = closes ? 0 : open;
    }
    for (size_t i = end; i-- > first;)
    {
        /* A marker belongs to the run of the item it hangs in. */
        if (litryn_text_paragraph_of(items, i)->list_marker && i + 1 < items->paragraph_count &&
            runs[i + 1] != RUN_UNREAD)
        {
            runs[i] = runs[i + 1];
        }
    }
    return LITRYN_OK;
}

/* Each line's run on the pages whose lines are placed, and where each run's lines stand. */
static litryn_result place_boxes(litryn_native_presentation *p,
                                 const litryn_text_itemization_view *items,
                                 const litryn_text_display_view *display, const size_t *runs)
{
    size_t *line_runs = p->line_runs.data;
    bool *line_apart = p->line_apart.data;
    /* A footnote area (LANGUAGE §8) is a box of its own: the rule over its notes stands at
     * the top of each area, a carried note's too, once however many runs its notes were read
     * in. */
    size_t area_run = 0;
    size_t area_of = 0;
    litryn_line_box area = {0};
    for (size_t l = litryn_text_display_next_held(display, 0, display->line_count);
         l < display->line_count;
         l = litryn_text_display_next_held(display, l + 1, display->line_count))
    {
        const litryn_glyph_geometry_line line = litryn_text_display_line_at(display, l);
        size_t run = line.paragraph < items->paragraph_count ? runs[line.paragraph] : 0;
        run = run == RUN_UNREAD ? 0 : run;
        if (run && display->framed && litryn_input_footnote_body(items, line.paragraph))
        {
            const litryn_line_box column = litryn_text_display_line_column(display, l);
            litryn_native_box_run copy = ((const litryn_native_box_run *)p->box_runs.data)[run - 1];
            if (!area_run || area_of != copy.box || column.page != area.page ||
                column.frame != area.frame || column.left != area.left || column.top != area.top)
            {
                copy.first = SIZE_MAX;
                copy.text_left = INT64_MAX;
                copy.text_right = INT64_MIN;
                TRY(litryn_vector_append(&p->box_runs, &copy, 1));
                area_run = p->box_runs.length;
                area_of = copy.box;
                area = column;
            }
            run = area_run;
        }
        line_runs[l] = run;
        line_apart[l] = line.paragraph < items->paragraph_count && !run &&
                        litryn_input_apart(items, line.paragraph);
        if (!run || !display->framed)
        {
            continue;
        }
        litryn_native_box_run *r = &((litryn_native_box_run *)p->box_runs.data)[run - 1];
        if (r->first == SIZE_MAX)
        {
            r->first = r->last = line.input_line;
        }
        r->first = line.input_line < r->first ? line.input_line : r->first;
        r->last = line.input_line > r->last ? line.input_line : r->last;
        if (line.cluster_count)
        {
            /* Where layout placed it: a nudged line's box moved with it, its column did not. */
            const litryn_layout_unit column_left = litryn_text_display_line_column(display, l).left;
            const litryn_layout_unit left = line.inline_origin - line.nudge[0] - column_left;
            const litryn_layout_unit right = left + line.logical_inline_advance;
            r->text_left = left < r->text_left ? left : r->text_left;
            r->text_right = right > r->text_right ? right : r->text_right;
        }
    }
    return LITRYN_OK;
}

/* The runs of paragraphs sharing a box as layout placed them (litryn_input_paragraph_box_sides
 * decides where one opens and closes), each line's run, and a copy of each box they draw, equal
 * boxes once: of the paragraphs with a line on a page whose lines are placed, each with the whole
 * of its box (litryn_input_together), whose lines are placed too where the page is exact. */
static litryn_result collect_boxes(litryn_allocator a, litryn_native_presentation *p,
                                   const litryn_document_result *document)
{
    litryn_text_itemization_view items;
    litryn_text_display_view display;
    TRY(litryn_text_itemization_get(
        litryn_content_realization_items(litryn_document_realization(document)), &items));

    TRY(litryn_text_display_get(litryn_render_frame_display(p->frame), &display));
    bool any =
        p->inputs && (litryn_driver_sequence_flags(p->inputs->rows.sequence) & (1u << INPUT_BOXES));
    for (size_t i = 0; !p->inputs && i < items.paragraph_count && !any; ++i)
    {
        any = litryn_input_paragraph_box(&items, i) != NULL;
    }
    if (!any)
    {
        return LITRYN_OK;
    }
    TRY(litryn_vector_init(&p->boxes, a, sizeof(litryn_paragraph_box),
                           _Alignof(litryn_paragraph_box)));
    TRY(litryn_stop_table_init(&p->stops, a));
    TRY(litryn_vector_init(&p->box_runs, a, sizeof(litryn_native_box_run),
                           _Alignof(litryn_native_box_run)));
    TRY(litryn_vector_init(&p->line_runs, a, sizeof(size_t), _Alignof(size_t)));
    TRY(litryn_vector_init(&p->line_apart, a, sizeof(bool), _Alignof(bool)));
    TRY(zeros(&p->line_runs, display.line_count));
    TRY(zeros(&p->line_apart, display.line_count));
    size_t *runs = NULL; /* Per input paragraph: one more than its run, or zero. */
    TRY(litryn_allocate(a, items.paragraph_count * sizeof(size_t), _Alignof(size_t),
                        (void **)&runs));
    for (size_t i = 0; i < items.paragraph_count; ++i)
    {
        runs[i] = RUN_UNREAD;
    }
    /* In composition order, which is the paragraphs'. */
    litryn_result s = LITRYN_OK;
    for (size_t k = 0; s == LITRYN_OK && k < display.placed_count; ++k)
    {
        const litryn_glyph_placed_range *r =
            &display.placed[display.placed_order ? display.placed_order[k] : k];
        if (!litryn_text_display_page_held(&display, r->page))
        {
            continue;
        }
        size_t first = litryn_text_display_page_paragraph(&display, r->page, r->line);
        size_t end =
            litryn_text_display_page_paragraph(&display, r->page, r->line + r->count - 1) + 1;
        end = end < items.paragraph_count ? end : items.paragraph_count;
        if (first >= end)
        {
            continue;
        }
        s = litryn_input_together(&items, p->inputs, &first, &end);
        while (first < end && runs[first] != RUN_UNREAD)
        {
            ++first; /* Read with the range before it. */
        }
        s = s == LITRYN_OK ? read_boxes(p, &items, first, end, runs) : s;
    }
    s = s == LITRYN_OK ? place_boxes(p, &items, &display, runs) : s;
    litryn_deallocate(a, runs, items.paragraph_count * sizeof(size_t), _Alignof(size_t));
    return s;
}

void litryn_native_presentation_destroy(litryn_native_presentation *p)
{
    if (!p)
    {
        return;
    }
    litryn_native_edit_capture_destroy(&p->interaction);
    litryn_vector_destroy(&p->target_changes);
    litryn_snapshot_written_drop(p->previous_write);
    litryn_snapshot_written_drop(p->written);
    litryn_native_inspection_destroy(p->inspection);
    litryn_forward_targets_destroy(&p->edits);
    litryn_text_layout_continuation_destroy(p->continuation);
    litryn_render_frame_destroy(p->frame);
    litryn_source_text_drop(p->source);
    litryn_vector_destroy(&p->html);
    litryn_vector_destroy(&p->stand_ins);
    litryn_vector_destroy(&p->figures);
    litryn_vector_destroy(&p->objects);
    litryn_text_layout_reasons_drop(p->placed_composed);
    litryn_vector_destroy(&p->links);
    litryn_vector_destroy(&p->formulas);
    litryn_vector_destroy(&p->spans);
    litryn_held_text_destroy(&p->names);
    litryn_vector_destroy(&p->placed);
    litryn_vector_destroy(&p->placed_items);
    litryn_vector_destroy(&p->semantic_bytes);
    litryn_vector_destroy(&p->tags);
    litryn_vector_destroy(&p->paragraph_tags);
    litryn_vector_destroy(&p->semantic_notes);
    litryn_driver_sequence_drop(p->semantic_chunks);
    litryn_vector_destroy(&p->boxes);
    litryn_stop_table_destroy(&p->stops);
    litryn_vector_destroy(&p->box_runs);
    litryn_vector_destroy(&p->line_runs);
    litryn_vector_destroy(&p->line_apart);
    litryn_driver_sequence_drop(p->table_rows.sequence);
    litryn_vector_destroy(&p->table_sites);
    litryn_vector_destroy(&p->table_parts);
    litryn_vector_destroy(&p->table_repeats);
    litryn_vector_destroy(&p->table_bands);
    litryn_vector_destroy(&p->table_spans);
    litryn_layout_inputs_drop(p->inputs);
    *p = (litryn_native_presentation){0};
}

/* Whether x's page p is one it holds records for: every page with no display (a whole capture). */
static bool held_page(const litryn_text_display_view *d, size_t p)
{
    return !d || litryn_text_display_page_exact(d, p);
}

/* Whether two inspections hold equal regions and contributors on the pages x's display `d` makes
 * exact (NULL: every page, and as many of each), x holding none on another page: regions run in
 * page order, so y's on those pages, in order, are x's. */
static bool captures_equal(const litryn_native_inspection *x, const litryn_native_inspection *y,
                           const litryn_text_display_view *d)
{
    litryn_inspection_view a;
    litryn_inspection_view b;
    litryn_inspection_work w;
    if (litryn_native_inspection_get(x, &a, &w) != LITRYN_OK ||
        litryn_native_inspection_get(y, &b, &w) != LITRYN_OK ||
        a.component_count != b.component_count || a.pages != b.pages || a.lines > b.lines ||
        a.clusters > b.clusters || a.edit_target_count != b.edit_target_count ||
        (!d && (a.lines != b.lines || a.clusters != b.clusters)) ||
        a.region_count > b.region_count || a.contributor_count > b.contributor_count ||
        (!d && (a.region_count != b.region_count || a.contributor_count != b.contributor_count)))
    {
        return false;
    }
    /* Each side read through its own segments: a shared chunk is compared like any other. */
    size_t i = 0;
    for (size_t k = 0; k < b.region_count; ++k)
    {
        litryn_inspection_region rx;
        litryn_inspection_region qx;
        if (litryn_native_inspection_region(y, k, &qx) != LITRYN_OK)
        {
            return false;
        }
        if (!held_page(d, qx.page))
        {
            continue;
        }
        if (i == a.region_count || litryn_native_inspection_region(x, i++, &rx) != LITRYN_OK)
        {
            return false;
        }
        const litryn_inspection_region *r = &rx;
        const litryn_inspection_region *q = &qx;
        if (r->left != q->left || r->top != q->top || r->right != q->right ||
            r->bottom != q->bottom || r->page != q->page || r->line != q->line ||
            r->cluster != q->cluster || r->contributor_count != q->contributor_count ||
            r->kind != q->kind || r->ordinary != q->ordinary ||
            r->layout_generated != q->layout_generated || r->direct_source != q->direct_source ||
            r->stands_in != q->stands_in || r->edit_state != q->edit_state ||
            r->edit_target != q->edit_target ||
            (!d && r->first_contributor != q->first_contributor))
        {
            return false;
        }
        for (size_t c = 0; c < r->contributor_count; ++c)
        {
            size_t cx;
            size_t cy;
            if (litryn_native_inspection_contributor(x, r->first_contributor + c, &cx) !=
                    LITRYN_OK ||
                litryn_native_inspection_contributor(y, q->first_contributor + c, &cy) !=
                    LITRYN_OK ||
                cx != cy)
            {
                return false;
            }
        }
    }
    return i == a.region_count;
}

typedef struct native_clock
{
    litryn_u64 previous;
    size_t slot;
    litryn_u64 *times;
} native_clock;

static void clock_stage(native_clock *timer, size_t slot)
{
    const litryn_u64 now = litryn_native_cpu_now();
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

/* Presentation p's inspection, with the bounds of the outlines it reads (*bounds) and, where it is
 * edited, its gaps. What `reuse` (optional) tells of the last one it takes from there. *visits
 * counts the records read and *built the lines whose regions it built: none where nobody asks for
 * them. */
static litryn_result inspect(litryn_allocator a, litryn_record_store records,
                             const litryn_native_presentation *p, bool asked,
                             litryn_native_gaps *gaps, const litryn_native_capture_limits *limits,
                             const litryn_inspection_reuse *reuse, litryn_native_inspection **out,
                             litryn_font_outline_work *bounds, size_t *visits, size_t *built)
{
    const litryn_text_display *display = litryn_render_frame_display(p->frame);
    litryn_vector lines = {0};
    litryn_vector outlines = {0};
    size_t captured = 0;
    *visits = 0;
    *built = 0;
    if (!asked)
    {
        return litryn_inspection_capture_bands(a, records, p->frame, NULL, NULL, NULL, NULL, NULL,
                                               NULL, limits->inspection, out, visits);
    }
    TRY(litryn_inspection_lines_built(a, display, reuse, &lines, visits));
    litryn_result s =
        litryn_font_outline_bounds(a, display, &lines, limits->outlines, &outlines, bounds);
    if (s == LITRYN_OK)
    {
        s = litryn_inspection_capture_bands(a, records, p->frame, &lines, &outlines,
                                            gaps ? &p->edits : NULL, gaps, reuse, &p->table_bands,
                                            limits->inspection, out, &captured);
    }
    *visits += captured;
    *built = lines.length;
    litryn_vector_destroy(&outlines);
    litryn_vector_destroy(&lines);
    return s;
}

/* A quarter-turned table cell (`rotation`, LANGUAGE §8) whose lines do not fit across it once
 * turned is refused at its text (problem 3155; text layout refuses a list in any turned cell). A
 * link's rectangle (pdf_fragment.turn), a strike's or a line's box (litryn_text_rule.axes) and an
 * inline picture (litryn_native_figure.axes) turn with its text. A turned cell holds no
 * paragraph box (typography refuses one) or maths at all. */
static litryn_result turned_fit(const litryn_document_result *document,
                                const litryn_vector *measures, litryn_text_layout_report *layout)
{
    litryn_text_itemization_view items;
    TRY(litryn_text_itemization_get(
        litryn_content_realization_items(litryn_document_realization(document)), &items));
    size_t at = SIZE_MAX;
    /* A quarter-turned cell's lines, from its first line's top to its last line's end, lie across
     * its cell once turned: they fit between its content's edges. */
    litryn_text_display_view shown;
    TRY(litryn_text_display_get(layout->display, &shown));
    for (size_t p = 0; p < shown.page_count; ++p)
    {
        if (!litryn_text_display_page_held(&shown, p))
        {
            return LITRYN_OK; /* Only text with nothing turned leaves a page's lines unplaced. */
        }
    }
    for (size_t l = 0; l < shown.line_count && at == SIZE_MAX;)
    {
        const size_t paragraph = litryn_text_display_line_paragraph(&shown, l);
        table_place here = {0};
        if (paragraph < items.paragraph_count)
        {
            TRY(litryn_input_table_place_of(&items, paragraph, measures, &here));
        }
        if (!here.cell || !(here.cell->turn & 1u))
        {
            ++l;
            continue;
        }
        const litryn_layout_unit top = litryn_text_display_line_placed(&shown, l)->block_start;
        litryn_layout_unit bottom = litryn_text_display_line_placed(&shown, l)->block_end;
        size_t next = l + 1;
        for (; next < shown.line_count &&
               litryn_text_display_line_paragraph(&shown, next) < items.paragraph_count;
             ++next)
        {
            table_place there;
            TRY(litryn_input_table_place_of(
                &items, litryn_text_display_line_paragraph(&shown, next), measures, &there));
            if (!litryn_input_same_cell(&here, &there))
            {
                break;
            }
            bottom = litryn_text_display_line_placed(&shown, next)->block_end > bottom
                         ? litryn_text_display_line_placed(&shown, next)->block_end
                         : bottom;
        }
        const litryn_layout_unit across = here.right - here.inset[1] - here.left - here.inset[3];
        if (bottom - top > across)
        {
            at = litryn_text_paragraph_get(&items, paragraph).logical_start;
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

/* Where the construct is written that made occurrence `i` of the text or holds it. */
static bool made_at(const litryn_evaluated_snapshot *view, size_t i, litryn_authored_origin *out)
{
    litryn_text_cursor at = {0};
    litryn_authored_handle maker = litryn_authored_handle_null();
    while (!litryn_authored_handle_is_valid(maker) && i < view->occurrence_count)
    {
        const litryn_content_occurrence_node o =
            litryn_content_occurrence_node_at(view->records.chunks, &at, i);
        maker = o.authored;
        i = o.parent;
    }
    return view->story_authored && litryn_authored_handle_is_valid(maker) &&
           litryn_authored_result_origin(view->story_authored, maker, 0, out) == LITRYN_OK &&
           out->length;
}

/* Where of mapping `m` logical bytes [start, end) are written: the call whose component made it,
 * those bytes' own, or the construct that generates them (a page number, a contents entry); false
 * where none is. */
static bool written_in(const litryn_evaluated_snapshot *view, const litryn_evaluated_mapping *m,
                       size_t start, size_t end, litryn_authored_origin *out)
{
    const litryn_text_mapping *text = &m->source;
    if (m->placed.component != SIZE_MAX)
    {
        *out = litryn_evaluated_component_origin(view, m->placed.component);
        return true;
    }
    if (!text->origin.length)
    {
        return made_at(view, text->owner.occurrence, out);
    }
    *out = text->origin;
    if (out->length == text->logical_length)
    {
        const size_t past = text->logical_start + text->logical_length;
        start = start > text->logical_start ? start : text->logical_start;
        out->start += start - text->logical_start;
        out->length = (end < past ? end : past) - start;
    }
    return true;
}

/* The same of the text at logical offset `start`, its word's own bytes. */
static bool written_at(const litryn_evaluated_snapshot *view, size_t start,
                       litryn_authored_origin *out)
{
    litryn_text_cursor text = {0};
    litryn_evaluated_mapping_cursor at = {0};
    const size_t i = litryn_layout_mapping_holding(&view->records, &text, start);
    if (i == view->mapping_count)
    {
        return false;
    }
    const litryn_evaluated_mapping m = litryn_evaluated_mapping_at(view, &at, i);
    const litryn_text_mapping word =
        litryn_text_mapping_word(&view->records, &text, m.source, start);
    return written_in(view, &m, word.logical_start, word.logical_start + word.logical_length, out);
}

/* Where paragraph `i` is written: its text, else the marker of its empty line or its object, else
 * what holds it. */
static bool paragraph_at(const litryn_evaluated_snapshot *view,
                         const litryn_text_itemization_view *placed, size_t i,
                         litryn_authored_origin *out)
{
    const litryn_text_paragraph p = litryn_text_paragraph_get(placed, i);
    if (p.logical_length && written_at(view, p.logical_start, out))
    {
        return true;
    }
    *out = p.marker_origin;
    return out->length ||
           (view->story_authored && litryn_authored_handle_is_valid(p.owner) &&
            litryn_authored_result_origin(view->story_authored, p.owner, 0, out) == LITRYN_OK &&
            out->length);
}

/* Marks a problem with `box` in the frame, and on its page, that line box `on` is of. */
static void mark_in(litryn_publishing_problem *problem, litryn_line_box on, const litryn_i64 box[4])
{
    problem->marked = true;
    problem->mark_owner = SIZE_MAX;
    problem->mark_page = on.page;
    problem->mark_frame = on.frame;
    memcpy(problem->mark, box, sizeof(problem->mark));
}

/* Where the page marks logical bytes [start, end) of paragraph `paragraph`: at their characters on
 * the line holding the first, that whole line on a pending page, which holds no character's place
 * until it is exact. Unmarked where the line is set in no frame. */
static void text_mark(const litryn_text_display_view *d, size_t paragraph, size_t start, size_t end,
                      litryn_publishing_problem *problem)
{
    /* The paragraph's lines are placed (litryn_input_places_of). */
    const size_t l = d->framed ? litryn_native_logical_line(d, paragraph, start) : SIZE_MAX;
    if (l >= d->line_count)
    {
        return;
    }
    const litryn_glyph_geometry_line line = litryn_text_display_line_at(d, l);
    const litryn_line_box on = litryn_text_display_line_box(d, l);
    litryn_i64 box[4] = {on.right, line.block_start, on.left, line.block_end};
    if (litryn_text_display_line_exact(d, l))
    {
        for (size_t k = line.first_cluster; k < line.first_cluster + line.cluster_count; ++k)
        {
            const litryn_text_display_cluster c = litryn_text_display_cluster_at(d, k);
            const litryn_layout_unit from = c.geometry.inline_start;
            const litryn_layout_unit to = c.geometry.inline_end;
            const bool in = c.logical_start < end && c.logical_start + c.logical_length > start;
            box[0] = in && (from < to ? from : to) < box[0] ? (from < to ? from : to) : box[0];
            box[2] = in && (from < to ? to : from) > box[2] ? (from < to ? to : from) : box[2];
        }
    }
    if (box[0] > box[2])
    {
        box[0] = on.left;
        box[2] = on.right;
    }
    mark_in(problem, on, box);
}

/* Where the page marks text set without what it could not take, at paragraph `told` less one, or
 * for zero at the one starting at logical `start` (LANGUAGE "Problems and their stand-ins"): the
 * box of that paragraph's lines in the frame its first line is set in, on that frame's page.
 * Unmarked when no line of it is set in a frame. */
static void stand_in_mark(const litryn_text_display_view *d, size_t start, size_t told,
                          litryn_publishing_problem *problem)
{
    size_t first = SIZE_MAX;
    const size_t lines = d->framed ? d->line_count : 0;
    /* The paragraphs it may start in are placed (litryn_input_places_of). */
    for (size_t l = litryn_text_display_next_held(d, 0, lines); l < lines && first == SIZE_MAX;
         l = litryn_text_display_next_held(d, l + 1, lines))
    {
        first = (told ? litryn_text_display_line_paragraph(d, l) == told - 1
                      : litryn_text_display_line_logical_start(d, l) == start)
                    ? l
                    : SIZE_MAX;
    }
    if (first == SIZE_MAX)
    {
        return;
    }
    const litryn_line_box at = litryn_text_display_line_box(d, first);
    litryn_i64 box[4] = {at.left, at.top, at.right, at.bottom};
    const litryn_glyph_geometry_page on = litryn_text_display_page_at(d, at.page);
    for (size_t l = on.first_line; l < on.first_line + on.line_count; ++l)
    {
        const litryn_line_box b = litryn_text_display_line_box(d, l);
        if (litryn_text_display_line_paragraph(d, l) !=
                litryn_text_display_line_paragraph(d, first) ||
            b.frame != at.frame || b.page != at.page)
        {
            continue;
        }
        box[0] = b.left < box[0] ? b.left : box[0];
        box[1] = b.top < box[1] ? b.top : box[1];
        box[2] = b.right > box[2] ? b.right : box[2];
        box[3] = b.bottom > box[3] ? b.bottom : box[3];
    }
    mark_in(problem, at, box);
}

/* The object at a column's edge whose paragraph starts at logical `start`, or with `any` the first
 * such object: its paragraph holds no text, its construct its origin. */
static bool edge_object_at(const litryn_text_itemization_view *placed, size_t start, bool any,
                           litryn_authored_origin *out)
{
    litryn_text_cursor at = {0};
    for (size_t i = litryn_text_sequence_find_paragraph(placed->chunks, 0, LITRYN_TEXT_PART_OBJECT);
         i != SIZE_MAX;
         i = litryn_text_sequence_find_paragraph(placed->chunks, i + 1, LITRYN_TEXT_PART_OBJECT))
    {
        const litryn_text_paragraph p = litryn_text_paragraph_at(placed, &at, i);
        if (p.record->edge && p.marker_origin.length && (any || p.logical_start == start))
        {
            *out = p.marker_origin;
            return true;
        }
    }
    return false;
}

/* A frame whose `vertical-align` is left out: the problem at that value, marked by the box of the
 * frame's columns. */
static litryn_result unaligned_at(const litryn_publishing *publishing, size_t frame,
                                  litryn_publishing_problem *problem)
{
    litryn_publishing_view graph;
    TRY(litryn_publishing_get(publishing, &graph));
    const litryn_publishing_frame *f = litryn_publishing_frame_at(graph.order, frame).definition;
    litryn_publishing_column_box first;
    litryn_publishing_column_box last;
    TRY(litryn_publishing_column_materialize(publishing, frame, 0, &first));
    TRY(litryn_publishing_column_materialize(publishing, frame, f->columns - 1, &last));
    problem->origin = f->align_value;
    problem->marked = true;
    problem->mark_owner = SIZE_MAX;
    problem->mark_page = first.page;
    problem->mark_frame = frame;
    problem->mark[0] = first.left < last.left ? first.left : last.left;
    problem->mark[1] = first.top;
    problem->mark[2] = first.right > last.right ? first.right : last.right;
    problem->mark[3] = first.bottom;
    return LITRYN_OK;
}

/* The table the paragraph starting at logical `start` stands in, or NULL. */
static const litryn_table *table_at(const litryn_text_itemization_view *placed, size_t start)
{
    litryn_text_cursor at = {0};
    size_t i = litryn_text_cursor_seek_byte(&at, placed->chunks, start, true)->paragraph;
    while (i < placed->paragraph_count &&
           litryn_text_paragraph_at(placed, &at, i).logical_start < start)
    {
        ++i;
    }
    return i < placed->paragraph_count ? litryn_input_table(placed, i) : NULL;
}

/* Text set in a font it does not ask for (3421), into p->stand_ins: characters no font holds, each
 * stretch of them that is written together or that one call made, which the page marks at their
 * boxes (litryn_inspection_region.stands_in); of what is told once, the first stretch, marked
 * where it is set. What stands for bytes that are no text is told as those (malformed_problems). */
static litryn_result other_font(const litryn_evaluated_snapshot *view,
                                const litryn_text_itemization_view *placed,
                                const litryn_text_display_view *shown,
                                const litryn_text_layout_stand_in *at, litryn_text_cursor *text,
                                litryn_evaluated_mapping_cursor *next,
                                litryn_native_presentation *p)
{
    const size_t start = at->logical_start;
    const size_t end = start + at->logical_length;
    size_t told = 0;
    size_t written = SIZE_MAX; /* The last told, where it is the document's own words. */
    for (size_t i = litryn_layout_mapping_holding(&view->records, text, start);
         i < view->mapping_count && (!at->once || !told); ++i)
    {
        const litryn_evaluated_mapping m = litryn_evaluated_mapping_at(view, next, i);
        litryn_publishing_problem problem = {.outcome = LITRYN_PUBLISHING_UNSUPPORTED,
                                             .hint = LITRYN_PUBLISHING_HINT_MISSING_FONT,
                                             .once = at->once};
        if (m.source.logical_start >= end)
        {
            break;
        }
        if (m.source.role == LITRYN_TEXT_ITEM_MALFORMED || !m.source.logical_length ||
            !written_in(view, &m, start, end, &problem.origin))
        {
            continue;
        }
        litryn_authored_origin *last =
            written < p->stand_ins.length
                ? &((litryn_publishing_problem *)p->stand_ins.data)[written].origin
                : NULL;
        const bool words = m.placed.component == SIZE_MAX;
        if (words && last && last->source_entry == problem.origin.source_entry &&
            last->start + last->length == problem.origin.start)
        {
            last->length += problem.origin.length;
            continue;
        }
        written = words ? p->stand_ins.length : SIZE_MAX;
        if (at->once)
        {
            text_mark(shown, litryn_text_paragraph_holding(placed, start, false), start, end,
                      &problem);
        }
        ++told;
        TRY(litryn_vector_append(&p->stand_ins, &problem, 1));
    }
    return LITRYN_OK;
}

/* Each paragraph text layout set without lanes or a span it could not take, and each text set
 * without the wraps it could not be set beside, as the problem it is, where its text is written and
 * marked where it is set (LANGUAGE "Problems and their stand-ins"), into p->stand_ins: lines moved
 * into a wrap at the object at a column's edge that moves them, a frame's lines not moved at its
 * `vertical-align`, and text in a font it does not ask for as other_font tells it. */
static litryn_result stand_in_problems(litryn_allocator a, const litryn_publishing *publishing,
                                       const litryn_evaluated_snapshot *view,
                                       const litryn_text_itemization_view *placed,
                                       const litryn_text_display *display,
                                       const litryn_vector *found, litryn_native_presentation *p)
{
    litryn_text_display_view shown;
    TRY(litryn_text_display_get(display, &shown));
    litryn_result s = litryn_vector_init(&p->stand_ins, a, sizeof(litryn_publishing_problem),
                                         _Alignof(litryn_publishing_problem));
    const litryn_text_layout_stand_in *stood = found->data;
    const litryn_table *table = NULL;
    /* Where the last text in another font is written: they go in the order of the text. */
    litryn_text_cursor text = {0};
    litryn_evaluated_mapping_cursor next = {0};
    for (size_t i = 0; s == LITRYN_OK && i < found->length; ++i)
    {
        if (stood[i].logical_length)
        {
            s = other_font(view, placed, &shown, &stood[i], &text, &next, p);
            continue;
        }
        static const litryn_publishing_hint hints[] = {
            [LITRYN_TEXT_LAYOUT_REFUSAL_SPLIT_COLUMNS] = LITRYN_PUBLISHING_HINT_SPLIT_COLUMNS,
            [LITRYN_TEXT_LAYOUT_REFUSAL_SPLIT_PARAGRAPH] = LITRYN_PUBLISHING_HINT_SPLIT_PARAGRAPH,
            [LITRYN_TEXT_LAYOUT_REFUSAL_SPAN_COLUMNS] = LITRYN_PUBLISHING_HINT_SPAN_COLUMNS,
            [LITRYN_TEXT_LAYOUT_REFUSAL_SPAN_PARAGRAPH] = LITRYN_PUBLISHING_HINT_SPAN_PARAGRAPH,
            [LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_FLOW] = LITRYN_PUBLISHING_HINT_WRAP_FLOW,
            [LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_LIST] = LITRYN_PUBLISHING_HINT_WRAP_LIST,
            [LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_CAP] = LITRYN_PUBLISHING_HINT_WRAP_CAP,
            [LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_FIRST_LINE] = LITRYN_PUBLISHING_HINT_WRAP_FIRST_LINE,
            [LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_BALANCE] = LITRYN_PUBLISHING_HINT_WRAP_BALANCE,
            [LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_NOTES] = LITRYN_PUBLISHING_HINT_WRAP_NOTES,
            [LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_ANCHOR] = LITRYN_PUBLISHING_HINT_WRAP_ANCHOR,
            [LITRYN_TEXT_LAYOUT_REFUSAL_ANCHOR_FLOW] = LITRYN_PUBLISHING_HINT_ANCHOR_FLOW,
            [LITRYN_TEXT_LAYOUT_REFUSAL_FOOTNOTE_FLOW] = LITRYN_PUBLISHING_HINT_FOOTNOTE_FLOW,
            [LITRYN_TEXT_LAYOUT_REFUSAL_FOOTNOTE_TABLE] = LITRYN_PUBLISHING_HINT_FOOTNOTE_TABLE,
            [LITRYN_TEXT_LAYOUT_REFUSAL_CELL_TURN] = LITRYN_PUBLISHING_HINT_CELL_TURN,
            [LITRYN_TEXT_LAYOUT_REFUSAL_TABLE_ROWS] = LITRYN_PUBLISHING_HINT_TABLE_ROWS,
            [LITRYN_TEXT_LAYOUT_REFUSAL_TABLE_HEADER] = LITRYN_PUBLISHING_HINT_TABLE_ROWS,
            [LITRYN_TEXT_LAYOUT_REFUSAL_FRAME_ALIGN] = LITRYN_PUBLISHING_HINT_FRAME_ALIGN,
            [LITRYN_TEXT_LAYOUT_REFUSAL_COLUMN_ROOM] = LITRYN_PUBLISHING_HINT_COLUMN_ROOM,
            [LITRYN_TEXT_LAYOUT_REFUSAL_SCRIPT_SIZE] = LITRYN_PUBLISHING_HINT_SCRIPT_SIZE};
        litryn_publishing_problem problem = {.outcome = LITRYN_PUBLISHING_UNSUPPORTED};
        if ((size_t)stood[i].refusal >= sizeof(hints) / sizeof(*hints) || !hints[stood[i].refusal])
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        problem.hint = hints[stood[i].refusal];
        if (problem.hint == LITRYN_PUBLISHING_HINT_TABLE_ROWS)
        {
            /* Told once a table, at its first row without them that has room alone. */
            const size_t start = stood[i].logical_start;
            const litryn_table *const last = table;
            const litryn_table *const in = table_at(placed, start);
            size_t j = i + 1;
            while (j < found->length && stood[j].logical_start == start &&
                   stood[j].refusal != LITRYN_TEXT_LAYOUT_REFUSAL_COLUMN_ROOM)
            {
                ++j;
            }
            if (in == last || (j < found->length && stood[j].logical_start == start))
            {
                continue;
            }
            table = in;
        }
        if (stood[i].refusal == LITRYN_TEXT_LAYOUT_REFUSAL_FRAME_ALIGN)
        {
            s = unaligned_at(publishing, stood[i].frame, &problem);
            s = s == LITRYN_OK && problem.origin.length
                    ? litryn_vector_append(&p->stand_ins, &problem, 1)
                    : s;
        }
        else if (stood[i].paragraph
                     ? paragraph_at(view, placed, stood[i].paragraph - 1, &problem.origin)
                     : ((stood[i].refusal == LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_ANCHOR ||
                         stood[i].refusal == LITRYN_TEXT_LAYOUT_REFUSAL_ANCHOR_FLOW) &&
                        edge_object_at(placed, stood[i].logical_start, false, &problem.origin)) ||
                           written_at(view, stood[i].logical_start, &problem.origin))
        {
            stand_in_mark(&shown, stood[i].logical_start, stood[i].paragraph, &problem);
            s = litryn_vector_append(&p->stand_ins, &problem, 1);
        }
    }
    return s;
}

/* Each run that is no text, standing as one U+FFFD (LANGUAGE "Problems and their stand-ins",
 * 3380), as the problem it is, into p->stand_ins: at the run's bytes, or where the text holding it
 * was made. The page marks it at its cells (litryn_inspection_region.stands_in). */
static litryn_result malformed_problems(const litryn_evaluated_snapshot *view,
                                        litryn_native_presentation *p)
{
    litryn_evaluated_no_text runs = {.view = view};
    litryn_text_mapping m;
    for (size_t i = 0; litryn_evaluated_no_text_next(&runs, &m, &i);)
    {
        const litryn_publishing_problem problem = {.outcome = LITRYN_PUBLISHING_UNSUPPORTED,
                                                   .hint = LITRYN_PUBLISHING_HINT_MALFORMED_TEXT,
                                                   .origin = litryn_evaluated_written(view, i)};
        TRY(litryn_vector_append(&p->stand_ins, &problem, 1));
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
                            bool serialize);

/* The whole story a stopped capture is checked against, with its report. Both are large, so the
 * check holds them on the heap (docs/VALIDATION.md "Stack"). */
typedef struct
{
    litryn_native_presentation shown;
    litryn_native_report report;
} whole_story;

/* The independent check of a capture that stops (PUBLISHING "Pending pages"): a capture left
 * pending past its exact pages holds the same display records, inspection regions and editing cells
 * on every exact page as the same story captured whole and cold, from no last capture or plan
 * store. */
static litryn_result prefix_check(litryn_allocator a, const litryn_document_result *document,
                                  const litryn_source *source, const litryn_syntax_tree *syntax,
                                  const litryn_authored_result *authored, litryn_u64 publication,
                                  const litryn_live_native_policy *policy,
                                  litryn_evaluated_limits projection,
                                  const litryn_native_presentation *p)
{
    litryn_text_display_view shown;
    TRY(litryn_text_display_get(litryn_render_frame_display(p->frame), &shown));
    if (shown.exact_pages == shown.page_count && !shown.pending)
    {
        return LITRYN_OK;
    }
    litryn_live_native_policy cold = *policy;
    cold.exact_pages = 0;
    cold.exact_given = false;
    cold.exact_pending = NULL;
    cold.previous = NULL;
    cold.reuse = NULL;
    cold.verify_pages = false;
    cold.records_allocator = (litryn_allocator){0};
    cold.capture_limits = NULL;
    cold.serialization = NULL;
    cold.work = NULL;
    cold.ids = NULL;
    cold.placed = NULL;
    cold.placed_user = NULL;
    void *held = NULL;
    TRY(litryn_allocate(a, sizeof(whole_story), _Alignof(whole_story), &held));
    whole_story *story = held;
    memset(story, 0, sizeof(*story));
    litryn_result s = create(a, document, source, syntax, authored, publication, &cold, projection,
                             0, NULL, &story->shown, &story->report, false);
    const litryn_native_presentation *part = p;
    const litryn_native_presentation *whole = &story->shown;
    litryn_text_display_view x;
    litryn_text_display_view y;
    if (s == LITRYN_OK)
    {
        s = whole->frame ? litryn_text_display_get(litryn_render_frame_display(part->frame), &x)
                         : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (s == LITRYN_OK)
    {
        s = litryn_text_display_get(litryn_render_frame_display(whole->frame), &y);
    }
    bool equal = s == LITRYN_OK && x.page_count == y.page_count && x.line_count == y.line_count &&
                 y.exact_pages == y.page_count;
    if (s == LITRYN_OK && equal)
    {
        s = litryn_text_display_prefix_equal(a, litryn_render_frame_display(part->frame),
                                             litryn_render_frame_display(whole->frame), &equal);
    }
    if (s == LITRYN_OK && equal && (part->inspection || whole->inspection))
    {
        equal = part->inspection && whole->inspection &&
                captures_equal(part->inspection, whole->inspection, &x);
    }
    if (s == LITRYN_OK && equal && (part->interaction.geometry || whole->interaction.geometry))
    {
        equal = part->interaction.geometry && whole->interaction.geometry &&
                litryn_native_edit_captures_equal(&part->interaction, &whole->interaction, &x);
    }
    litryn_native_presentation_destroy(&story->shown);
    litryn_deallocate(a, held, sizeof(whole_story), _Alignof(whole_story));
    return s == LITRYN_OK && !equal ? LITRYN_ERROR_INVALID_ARGUMENT : s;
}

static litryn_edit_range input_change(const void *ranges, size_t i)
{
    return ((const litryn_edit_range *)ranges)[i];
}

/* Whether two runs of `count` stand-ins are the same, field by field: a stand-in's padding is
 * never written, so its bytes may differ where every field is equal. */
static bool same_stand_ins(const litryn_text_layout_stand_in *a,
                           const litryn_text_layout_stand_in *z, size_t count)
{
    for (size_t i = 0; i < count; ++i)
    {
        if (a[i].refusal != z[i].refusal || a[i].logical_start != z[i].logical_start ||
            a[i].frame != z[i].frame || a[i].paragraph != z[i].paragraph ||
            a[i].logical_length != z[i].logical_length || a[i].once != z[i].once)
        {
            return false;
        }
    }
    return true;
}

/* Whether two lists of lengths, such as those a table's rows are wide, are the same. */
static bool same_units(const litryn_vector *x, const litryn_vector *y)
{
    return x->length == y->length &&
           (!x->length || !memcmp(x->data, y->data, x->length * sizeof(litryn_layout_unit)));
}

/* Whether two lists of the objects that stand apart are the same, field by field too. */
static bool same_objects(const litryn_vector *x, const litryn_vector *y)
{
    const litryn_text_layout_object *a = x->data;
    const litryn_text_layout_object *z = y->data;
    bool same = x->length == y->length;
    for (size_t i = 0; same && i < x->length; ++i)
    {
        same = a[i].paragraph == z[i].paragraph && a[i].at == z[i].at && a[i].line == z[i].line &&
               a[i].page == z[i].page && a[i].frame == z[i].frame && a[i].column == z[i].column &&
               !memcmp(a[i].box, z[i].box, sizeof(a[i].box)) && a[i].left_out == z[i].left_out &&
               a[i].fixed == z[i].fixed && a[i].pile == z[i].pile && a[i].reach == z[i].reach &&
               a[i].group == z[i].group && a[i].floor == z[i].floor &&
               litryn_publishing_wrap_same(&a[i].wrap, &z[i].wrap);
    }
    return same;
}

/* Whether a story holds the caret's line alone: with no text in it, nothing is lost that no frame
 * holds. */
static bool unwritten(const litryn_document_result *document)
{
    litryn_text_itemization_view text;
    return litryn_text_itemization_get(
               litryn_content_realization_items(litryn_document_realization(document)), &text) ==
               LITRYN_OK &&
           text.paragraph_count == 1 && litryn_text_paragraph_of(&text, 0)->transient;
}

/* What the policy is told of where the lines stand (litryn_live_native_policy.placed). */
typedef struct placed_lines
{
    const litryn_live_native_policy *policy;
    layout_inputs *inputs;
} placed_lines;

static litryn_result lines_placed(void *user, const litryn_text_layout_report *layout,
                                  const litryn_text_layout_placed *at, bool *go_on)
{
    const placed_lines *to = user;
    return to->policy->placed(to->policy->placed_user, layout, at, to->inputs, go_on);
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
    litryn_publication_queries_limit(policy->queries, &limits.inspection, &limits.edit);
    /* What nobody asks of its queries nobody edits. */
    const bool asked = policy->queries != LITRYN_PUBLICATION_QUERIES_NONE;
    const bool edited = asked && syntax && authored;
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
    const litryn_publishing_story_view story =
        litryn_publishing_story_at(policy->publishing, policy->story);
    /* Every publication story has its own story identity and story authority. */
    if (!!policy->publishing != (scope.story_id[0] != 0) || !policy->publishing != !policy->stand ||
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
            strcmp(story.id, scope.story_id))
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
    native_clock timer = {litryn_native_cpu_now(), 0, report->cpu_us};
    litryn_u64 optimizer_cpu[5] = {0};
    native_clock optimizer_timer = {litryn_native_cpu_now(), 4, optimizer_cpu};
    litryn_native_presentation p = {0};
    litryn_evaluated_report semantics = {0};
    /* Its layout report (about 5 KB) is held on the heap: this frame stays within its budget
     * (docs/VALIDATION.md "Stack"). */
    void *layout_held = NULL;
    const litryn_result layout_made = litryn_allocate(
        a, sizeof(litryn_text_layout_report), _Alignof(litryn_text_layout_report), &layout_held);
    if (layout_made != LITRYN_OK)
    {
        if (profile)
        {
            profile->result = layout_made;
        }
        return layout_made;
    }
    litryn_text_layout_report *layout = layout_held;
    *layout = (litryn_text_layout_report){0};
    litryn_stage_work stages = {0}; /* This capture's own stages' work, beside its layout's. */
    litryn_vector packet = {0};
    litryn_vector packet_ends = {0};
    size_t packet_length = 0;
    litryn_vector svg = {0};
    litryn_vector remade = {0}; /* The paragraphs whose layout inputs were made again. */
    litryn_paragraph_reasons *frame_placements = NULL;
    litryn_vector edit_runs = {0}; /* litryn_evaluated_paragraph_runs. */
    litryn_vector stood = {0};     /* litryn_text_layout_stand_in: paragraphs set without lanes. */
    /* The story's last capture, stopped or whole: every stage reads it. Its evaluated story is
     * complete even when some pages are pending. */
    const litryn_native_presentation *recent = policy->previous;
    const litryn_native_presentation *tables = NULL;
    const litryn_evaluated_view *last_view =
        recent && recent->frame && !policy->paragraph_edits_full
            ? litryn_render_frame_semantics(recent->frame)
            : NULL;
    litryn_result s =
        litryn_document_preview(a, document, last_view, publication, projection, &semantics);
    if (s == LITRYN_OK && !semantics.view)
    {
        s = LITRYN_ERROR_LIMIT;
    }
    /* Under verify, a view taken but for the chunks made again is also made in full and compared.
     */
    if (s == LITRYN_OK && semantics.taken && policy->verify_pages)
    {
        litryn_evaluated_report full = {0};
        s = litryn_document_preview(a, document, NULL, publication, projection, &full);
        if (s == LITRYN_OK && (!full.view || !litryn_evaluated_equal(semantics.view, full.view)))
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_evaluated_destroy(full.view);
    }
    report->projection = semantics.work;
    const litryn_stage_count realized =
        litryn_content_realization_work(litryn_document_realization(document));
    litryn_stage_count_add(&stages.stage[LITRYN_STAGE_REALIZATION], &realized);
    litryn_stage_count_add(&stages.stage[LITRYN_STAGE_VIEW], &semantics.stage);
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
    /* The paragraphs the view made again of the last capture's, when it took the rest and the
     * realization was driven from it: every byte changed stands in the story's text
     * (litryn_document_driven_from), so the story's settings are the last ones. */
    litryn_evaluated_taken view_kept = {0};
    bool ranged = false;
    const bool inherited = s == LITRYN_OK && last_view &&
                           litryn_evaluated_taken_from(semantics.view, last_view, &view_kept);
    const bool driven = inherited && litryn_document_driven_from(document, last_view);
    if (driven)
    {
        s = litryn_vector_init(&edit_runs, a, sizeof(litryn_evaluated_run),
                               _Alignof(litryn_evaluated_run));
        s = s == LITRYN_OK
                ? litryn_evaluated_chunk_runs(&view_kept,
                                              litryn_text_sequence_count(view_kept.now) - 1,
                                              &edit_runs, &ranged)
                : s;
        s = s == LITRYN_OK && ranged ? litryn_evaluated_paragraph_runs(&view_kept, &edit_runs) : s;
    }
    const litryn_evaluated_run *runs = edit_runs.data;
    const size_t run_count = ranged ? edit_runs.length : 0;
    litryn_composition_spec composition = {0};
    if (s == LITRYN_OK)
    {
        s = litryn_document_composition(document, &composition);
    }
    litryn_edit_source text_source = {0};
    /* The graph as this text sees it: its own pages alone, for all that composes and shows it. */
    litryn_publishing *text_graph = NULL;
    if (s == LITRYN_OK && policy->publishing)
    {
        s = litryn_publishing_text_view(a, policy->publishing, policy->story, policy->stand,
                                        &text_graph);
    }
    litryn_text_layout_frames frames = {.publishing = text_graph};
    litryn_layout_unit measure = policy->measure;
    litryn_layout_unit page_extent = policy->page_extent;
    if (s == LITRYN_OK && policy->publishing)
    {
        const litryn_publishing_paragraph *paragraph = &story.definition->paragraph;
        litryn_layout_unit lengths[LITRYN_PUBLISHING_PARAGRAPH_LENGTHS] = {0};
        for (size_t i = 0; s == LITRYN_OK && i < LITRYN_PUBLISHING_PARAGRAPH_LENGTHS; ++i)
        {
            /* The graph has validated exact nonnegative absolute values. Zero
             * spacing is valid; the positive-size converter deliberately refuses it. */
            if ((paragraph->specified & (1u << i)) && paragraph->lengths[i].absolute.numerator &&
                !paragraph->lengths[i].em.numerator)
            {
                s = litryn_layout_from_length(paragraph->lengths[i], &lengths[i]);
            }
        }
        /* The virtual measure an unplaced story composes against, for its diagnostics:
         * the first page's body, or the language's flow body with no page at all. */
        if (s == LITRYN_OK && !litryn_native_default_body(&measure, &page_extent))
        {
            s = LITRYN_ERROR_LIMIT;
        }
        if (s == LITRYN_OK && model.page_count)
        {
            litryn_page_box paper;
            s = litryn_publishing_page_materialize(
                litryn_publishing_page_definition_at(model.order, 0), &paper);
            if (s == LITRYN_OK)
            {
                measure = paper.body_right - paper.body_left;
                page_extent = paper.body_bottom - paper.body_top;
            }
        }
        const litryn_text_itemization *items =
            litryn_content_realization_items(litryn_document_realization(document));
        litryn_text_itemization_view iv;
        s = s == LITRYN_OK ? litryn_text_itemization_get(items, &iv) : s;
        litryn_layout_unit body_floor = 0;
        s = s == LITRYN_OK ? litryn_input_body_floor(&iv, paragraph, &body_floor) : s;
        /* Tables, split paragraphs and spans read the same thread geometry.
         * An unplaced story uses its virtual measure. */
        const litryn_publishing_thread_columns *thread = story.columns;
        if (s == LITRYN_OK)
        {
            s = thread->status;
        }
        const litryn_layout_unit table_measure = thread->regions ? thread->narrowest : measure;
        p.table_measure = table_measure;
        p.table_unequal = thread->unequal;
        const size_t columns = thread->minimum;
        /* [0] and [1] the narrowest column, [n] n columns side by side, the last all of them. */
        const size_t spans = columns != SIZE_MAX && columns >= 2 ? columns + 1 : 1;
        if (s == LITRYN_OK && !p.table_spans.element_size)
        {
            s = litryn_vector_init(&p.table_spans, a, sizeof(litryn_layout_unit),
                                   _Alignof(litryn_layout_unit));
        }
        p.table_spans.length = 0;
        s = s == LITRYN_OK ? litryn_vector_reserve(&p.table_spans, spans) : s;
        for (size_t n = 0; s == LITRYN_OK && n < spans; ++n)
        {
            litryn_layout_unit spanned = table_measure;
            if (n >= 2)
            {
                s = litryn_text_layout_span_measure(text_graph, 0, n, false, &spanned);
            }
            s = s == LITRYN_OK ? litryn_vector_append(&p.table_spans, &spanned, 1) : s;
        }
        const inputs_context context = {.iv = &iv,
                                        .items = items,
                                        .paragraph = paragraph,
                                        .lengths = lengths,
                                        .notes_space = story.definition->notes.space,
                                        .body_floor = body_floor,
                                        .table_unequal = p.table_unequal,
                                        .table_spans = &p.table_spans,
                                        .composition = &composition,
                                        .view = &view,
                                        .report = report};
        /* The last capture's, with the paragraphs the view made again (ranged): the story's
         * settings are the last ones, and its columns too where they measure what they did. */
        size_t grown = recent && recent->inputs ? recent->inputs->count : 0; /* Modular. */
        bool fits = run_count &&
                    runs[run_count - 1].first + runs[run_count - 1].count <= iv.paragraph_count;
        for (size_t r = 0; r < run_count; ++r)
        {
            grown += runs[r].count - runs[r].was_count;
        }
        tables =
            recent && policy->records_allocator.allocate && recent->inputs &&
                    litryn_allocator_same(recent->inputs->records, policy->records_allocator) &&
                    recent->inputs->story == policy->story &&
                    recent->table_unequal == p.table_unequal &&
                    same_units(&recent->table_spans, &p.table_spans)
                ? recent
                : NULL;
        const layout_inputs *was =
            ranged && tables && fits && grown == iv.paragraph_count ? tables->inputs : NULL;
        if (s == LITRYN_OK)
        {
            s = litryn_allocate(a, sizeof(layout_inputs), _Alignof(layout_inputs),
                                (void **)&p.inputs);
            if (s == LITRYN_OK)
            {
                *p.inputs = (layout_inputs){
                    .allocator = a,
                    .story = policy->story,
                    .count = iv.paragraph_count,
                    .records = policy->records_allocator.allocate ? policy->records_allocator : a};
            }
        }
        s = s == LITRYN_OK ? litryn_record_id_take(policy->ids, &p.inputs->stamp) : s;
        s = s == LITRYN_OK ? litryn_vector_init(&remade, a, sizeof(litryn_edit_range),
                                                _Alignof(litryn_edit_range))
                           : s;
        if (s == LITRYN_OK)
        {
            s = litryn_layout_inputs_collect(&context, was, runs, run_count, policy->verify_pages,
                                             policy->ids, p.inputs, &remade,
                                             &stages.stage[LITRYN_STAGE_LAYOUT_INPUTS]);
        }
        const layout_inputs *in = p.inputs;
        const litryn_u64 flags = in ? litryn_driver_sequence_flags(in->rows.sequence) : 0;
        /* Each paragraph set without a span it could not take, at its text. */
        if (s == LITRYN_OK)
        {
            s = litryn_vector_init(&stood, a, sizeof(litryn_text_layout_stand_in),
                                   _Alignof(litryn_text_layout_stand_in));
        }
        for (size_t i = 0; s == LITRYN_OK && i < in->count; ++i)
        {
            i = litryn_driver_sequence_find_flagged(in->rows.sequence, i, 1u << INPUT_STOOD);
            if (i < in->count)
            {
                const litryn_text_layout_stand_in found = {
                    .refusal = LITRYN_TEXT_LAYOUT_REFUSAL_SPAN_PARAGRAPH,
                    .logical_start = litryn_text_paragraph_get(&iv, i).logical_start};
                s = litryn_vector_append(&stood, &found, 1);
            }
        }
        if (s == LITRYN_OK)
        {
            /* The columns layout reads: each only where a paragraph has it, insets and line
             * indents only with indents, a table's only with its cells. */
            const bool cells = (flags & (1u << INPUT_TABLE_START)) != 0;
            const bool indents = (flags & (1u << INPUT_INDENTS)) != 0;
            frames.input_at = litryn_layout_inputs_at;
            frames.input_user = p.inputs;
            frames.input_count = in->count;
            frames.inputs_has =
                LITRYN_PARAGRAPH_HAS_COMPOSERS | LITRYN_PARAGRAPH_HAS_BREAKS |
                ((flags & (1u << INPUT_SIDES)) ? LITRYN_PARAGRAPH_HAS_SIDES : 0u) |
                (indents ? LITRYN_PARAGRAPH_HAS_INDENTS : 0u) |
                (indents && (flags & (1u << INPUT_INSETS)) ? LITRYN_PARAGRAPH_HAS_INSETS : 0u) |
                (indents && (flags & (1u << INPUT_LINES)) ? LITRYN_PARAGRAPH_HAS_LINE_INDENTS
                                                          : 0u) |
                ((flags & (1u << INPUT_KEPT)) ? LITRYN_PARAGRAPH_HAS_KEPT_BEFORE : 0u) |
                ((flags & (1u << INPUT_SPANS)) ? LITRYN_PARAGRAPH_HAS_SPANS : 0u) |
                ((flags & (1u << INPUT_GRID)) ? LITRYN_PARAGRAPH_HAS_GRID : 0u) |
                ((flags & (1u << INPUT_LANES)) ? LITRYN_PARAGRAPH_HAS_SPLITS : 0u) |
                (cells ? LITRYN_PARAGRAPH_HAS_CELLS | LITRYN_PARAGRAPH_HAS_TABLE_SPACES : 0u) |
                (cells && (flags & (1u << INPUT_ROLES)) ? LITRYN_PARAGRAPH_HAS_ROW_ROLES : 0u) |
                (cells && (flags & (1u << INPUT_ROW_SPANS)) ? LITRYN_PARAGRAPH_HAS_ROW_SPANS : 0u) |
                (cells && (flags & (1u << INPUT_TURNS)) ? LITRYN_PARAGRAPH_HAS_TURNED_CELL : 0u) |
                ((flags & (1u << INPUT_NUDGES)) ? LITRYN_PARAGRAPH_HAS_NUDGES : 0u) |
                ((flags & (1u << INPUT_ANCHORS)) ? LITRYN_PARAGRAPH_HAS_ANCHORS : 0u) |
                ((flags & (1u << INPUT_FLOORS)) ? LITRYN_PARAGRAPH_HAS_FIRST_FLOORS : 0u) |
                ((flags & (1u << INPUT_KEEPS)) ? LITRYN_PARAGRAPH_HAS_KEEPS : 0u);
            frames.features = (litryn_u32)(flags >> 32);
            /* The paragraphs whose layout inputs were made again, among them those the view made
             * again. Each taken range copies its paragraph and supplier records from
             * this very capture (assemble or take_to). A resumed realization
             * relocates context numbers and keeps their values. Its byte and
             * item bases move together up to the next range made again. */
            text_source.stamp = in->stamp;
            if (was && view.paragraph_count == iv.paragraph_count)
            {
                text_source.from = was->stamp;
                text_source.ranges = remade.data;
                text_source.count = remade.length;
                text_source.change = input_change;
                text_source.records = &view_kept;
                text_source.previous = litryn_evaluated_previous_paragraph;
            }
        }
        /* A paginate starts on a new page (LANGUAGE §7), like an explicit page break. */
        frames.opens_page = story.definition->paginated;
    }

    /* `kerning: optical`'s glyph profiles, read once each for every shaping of this layout, and
     * HarfBuzz's buffers and each font's kerning facts, made once for it. */
    litryn_optical_cache optical;
    litryn_optical_cache_init(&optical, a);
    litryn_typesetting_harfbuzz_cache *shaping = NULL; /* This layout's, without the policy's. */
    if (s == LITRYN_OK && !policy->shaping)
    {
        s = litryn_typesetting_harfbuzz_cache_create(a, &shaping);
    }
    litryn_typesetting_harfbuzz_context hb = {
        .allocator = a, .optical = &optical, .cache = policy->shaping ? policy->shaping : shaping};
    if (s == LITRYN_OK)
    {
        report->phase = LITRYN_NATIVE_LAYOUT;
        litryn_text_layout_request request = {
            .text = text_source,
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
            .face_margins = litryn_font_opentype_face_margins,
            .face_margins_user = policy->fonts,
            .script_glyphs = litryn_font_opentype_script_glyphs,
            .script_glyphs_user = policy->fonts,
            .math_face = litryn_font_opentype_math_face,
            .math_face_user = policy->fonts,
            .math_family = LITRYN_MATH_RELEASE_FAMILY,
            .math_family_length = sizeof(LITRYN_MATH_RELEASE_FAMILY) - 1,
            .strut = policy->publishing ? litryn_input_declared_strut : litryn_native_strut,
            .strut_user = policy->publishing ? p.inputs : NULL,
            .spacing = policy->publishing ? NULL : litryn_native_spacing,
            .spacing_user =
                (void *)litryn_content_realization_items(litryn_document_realization(document)),
            .resources = litryn_font_opentype_resources(policy->fonts),
            .publication = publication,
            .resource_namespace =
                litryn_font_resources_namespace(litryn_font_opentype_resources(policy->fonts)),
            .page = policy->page,
            .composition = composition.present ? &composition : NULL,
            .protrusion_tables = litryn_document_protrusion_tables(document),
            .hyphenate_exceptions = policy->publishing ? model.hyphenate_exceptions : NULL,
            .hyphenate_exceptions_length =
                policy->publishing ? model.hyphenate_exceptions_length : 0,
            .hyphenation = policy->hyphenation,
            .observe_phase = layout_stage,
            .observe_user = &timer,
            .placed = policy->publishing && policy->placed ? lines_placed : NULL,
            .placed_user = &(placed_lines){policy, p.inputs},
            .measure = measure,
            .page_extent = policy->publishing ? 0 : policy->page_extent,
            .frames = policy->publishing ? &frames : NULL,
            .previous = policy->previous && policy->previous->frame
                            ? litryn_render_frame_display(policy->previous->frame)
                            : NULL,
            .records = policy->records_allocator,
            .source_records = policy->source_records,
            .ids = policy->ids,
            .placements = policy->publishing ? &frame_placements : NULL,
            .limits = limits.display};
#ifdef LITRYN_TEXT_OPTIMIZER
        request.reference_search = policy->reference_search;
        request.verify_reuse = policy->verify_pages;
#endif
        request.exact_pages = serialize ? 0 : policy->exact_pages;
        request.exact_given = policy->exact_given && !serialize;
        request.exact_pending = policy->exact_pending;
        request.exact_from = policy->exact_from;
        request.exact_prefix = policy->exact_prefix;
        request.asked_from = policy->asked_from;
        request.asked_end = policy->asked_end;
        request.shared = policy->shared;
        request.shared_count = policy->shared_count;
        request.exact_sources = policy->exact_sources;
        request.exact_source_count = policy->exact_source_count;
        request.sources_shared = policy->sources_shared;
        /* What layout stands in follows what this presentation stood in for tables' cells. */
        if (s == LITRYN_OK && !stood.element_size)
        {
            s = litryn_vector_init(&stood, a, sizeof(litryn_text_layout_stand_in),
                                   _Alignof(litryn_text_layout_stand_in));
        }
        const size_t presented = stood.length;
        request.stand_ins = &stood;
        if (s == LITRYN_OK && policy->publishing)
        {
            s = litryn_vector_init(&p.objects, a, sizeof(litryn_text_layout_object),
                                   _Alignof(litryn_text_layout_object));
            request.objects = &p.objects;
        }
        litryn_text_itemization_view stood_in;
        s = s == LITRYN_OK ? litryn_text_itemization_get(request.items, &stood_in) : s;
        litryn_text_near stood_near = {0};
        stood_in.near = &stood_near;
        input_places places = {0};
        s = s == LITRYN_OK ? litryn_input_places_init(&places, a, &stood_in, p.inputs, &stood,
                                                      model.text_uses != 0)
                           : s;
        request.places = litryn_input_places_of(&places);
        /* A capture asked to stop keeps its layout's continuation; one of the same inputs past
         * the stop takes it, laying nothing out again (PUBLISHING "Pending pages"). */
        request.keep_continuation = policy->keep_continuation && request.exact_pages != 0;
        request.moved = policy->moved;
        if (s == LITRYN_OK && policy->continuation &&
            litryn_text_layout_continuable(policy->continuation, &request))
        {
            s = litryn_text_layout_continue(a, policy->continuation, &request, layout);
            if (s == LITRYN_OK && p.inputs && layout->continued_inputs)
            {
                p.inputs->stamp = layout->continued_inputs;
            }
            report->layout_continued = s == LITRYN_OK;
            p.layout_continued = s == LITRYN_OK;
        }
        else
        {
            s = s == LITRYN_OK ? litryn_text_layout(a, &request, layout) : s;
            /* Held by the presentation, destroyed with it. */
            p.continuation = layout->continuation;
            layout->continuation = NULL;
        }
        if (s == LITRYN_OK && layout->placement_stopped)
        {
            /* Nothing more is wanted of it: no refusal of its own, and no capture. */
            report->layout = *layout;
            report->layout.overset = layout->overset && !unwritten(document);
            s = LITRYN_ERROR_LIMIT;
        }
        /* The independent check behind pages taken from the last display: the same story
         * composed cold, with no previous display and no plan store, gives an equal display. */
        if (s == LITRYN_OK && layout->display && policy->verify_pages &&
            (layout->matched_pages || layout->matched_lines || layout->copied_paragraphs))
        {
            litryn_text_layout_request cold = request;
            /* Cold reads every outline again (no profile cache). */
            litryn_typesetting_harfbuzz_context cold_hb = {.allocator = a};
            cold.shape_user = &cold_hb;
            cold.previous = NULL;
            cold.reuse = NULL;
            cold.keep_continuation = false;
            cold.ids = NULL;
            cold.records = (litryn_allocator){0};
            /* Stopped where the warm one stopped: past the stop it took pages from the last
             * display, which the cold one has none of. */
            litryn_text_display_view warm;
            s = litryn_text_display_get(layout->display, &warm);
            cold.exact_given = s == LITRYN_OK && litryn_text_display_stopped(&warm);
            cold.exact_pages = cold.exact_given ? warm.exact_pages : 0;
            cold.exact_pending = cold.exact_given ? warm.pending : NULL;
            cold.observe_phase = NULL;
            cold.placements = NULL;
            /* And sets the same paragraphs without lanes or a span. */
            litryn_vector cold_stood = {0};
            s = s == LITRYN_OK
                    ? litryn_vector_init(&cold_stood, a, sizeof(litryn_text_layout_stand_in),
                                         _Alignof(litryn_text_layout_stand_in))
                    : s;
            cold.stand_ins = &cold_stood;
            litryn_vector cold_objects = {0};
            if (s == LITRYN_OK && request.objects)
            {
                s = litryn_vector_init(&cold_objects, a, sizeof(litryn_text_layout_object),
                                       _Alignof(litryn_text_layout_object));
                cold.objects = &cold_objects;
            }
            input_places cold_places = {0};
            s = s == LITRYN_OK ? litryn_input_places_init(&cold_places, a, &stood_in, p.inputs,
                                                          &cold_stood, model.text_uses != 0)
                               : s;
            cold.places = litryn_input_places_of(&cold_places);
            void *fresh_held = NULL; /* Its report is held as the warm one's is. */
            s = s == LITRYN_OK ? litryn_allocate(a, sizeof(litryn_text_layout_report),
                                                 _Alignof(litryn_text_layout_report), &fresh_held)
                               : s;
            litryn_text_layout_report *fresh = fresh_held;
            if (s == LITRYN_OK)
            {
                *fresh = (litryn_text_layout_report){0};
                s = litryn_text_layout(a, &cold, fresh);
            }
            bool equal = false;
            if (s == LITRYN_OK)
            {
                s = fresh->display
                        ? litryn_text_display_equal(layout->display, fresh->display, &equal)
                        : LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const size_t laid = stood.length - presented;
            equal =
                equal && cold_stood.length == laid &&
                same_stand_ins(cold_stood.data,
                               (const litryn_text_layout_stand_in *)stood.data + presented, laid) &&
                same_objects(&cold_objects, &p.objects);
            litryn_vector_destroy(&cold_stood);
            litryn_vector_destroy(&cold_objects);
            litryn_input_places_destroy(&cold_places);
            if (fresh)
            {
                litryn_text_display_destroy(fresh->display);
                litryn_deallocate(a, fresh_held, sizeof(litryn_text_layout_report),
                                  _Alignof(litryn_text_layout_report));
            }
            if (s == LITRYN_OK && !equal)
            {
                s = LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        litryn_input_places_destroy(&places);
        if (s == LITRYN_OK && layout->display && authored && p.inputs &&
            (litryn_driver_sequence_flags(p.inputs->rows.sequence) & (1u << INPUT_TURNS)))
        {
            s = turned_fit(document, &p.table_spans, layout);
        }
        if (s == LITRYN_OK && layout->display)
        {
            litryn_text_itemization_view placed;
            s = litryn_text_itemization_get(
                litryn_content_realization_items(litryn_document_realization(document)), &placed);
            s = s == LITRYN_OK ? stand_in_problems(a, frames.publishing, &view, &placed,
                                                   layout->display, &stood, &p)
                               : s;
            s = s == LITRYN_OK ? malformed_problems(&view, &p) : s;
        }
        report->layout = *layout;
        report->layout.display = NULL;
        if (s == LITRYN_OK && !layout->display)
        {
            size_t start = layout->phase == LITRYN_TEXT_LAYOUT_SHAPE ? layout->shaping.logical_start
                                                                     : layout->logical_start;
            if (layout->refusal == LITRYN_TEXT_LAYOUT_REFUSAL_ANCHOR_FLOW ||
                layout->refusal == LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_ANCHOR)
            {
                /* At the object at a column's edge: its paragraph holds no text, its construct its
                 * origin; moving lines beside a wrap, the object at that paragraph. */
                litryn_text_itemization_view placed;
                s = litryn_text_itemization_get(
                    litryn_content_realization_items(litryn_document_realization(document)),
                    &placed);
                if (s == LITRYN_OK && !report->has_origin)
                {
                    report->has_origin = edge_object_at(
                        &placed, start, layout->refusal == LITRYN_TEXT_LAYOUT_REFUSAL_ANCHOR_FLOW,
                        &report->origin);
                }
            }
            if ((layout->refusal == LITRYN_TEXT_LAYOUT_REFUSAL_FRAME_BASELINE ||
                 layout->refusal == LITRYN_TEXT_LAYOUT_REFUSAL_FRAME_GROW) &&
                frames.publishing)
            {
                /* At the frame's own first-baseline or grow, else the frame. */
                litryn_publishing_view graph;
                s = litryn_publishing_get(frames.publishing, &graph);
                const litryn_authored_origin at =
                    s != LITRYN_OK || layout->refused_frame >= graph.frame_count
                        ? (litryn_authored_origin){0}
                    : layout->refusal == LITRYN_TEXT_LAYOUT_REFUSAL_FRAME_BASELINE
                        ? litryn_publishing_frame_at(graph.order, layout->refused_frame)
                              .definition->baseline_value
                    : litryn_publishing_frame_at(graph.order, layout->refused_frame)
                            .definition->grow_binding.length
                        ? litryn_publishing_frame_at(graph.order, layout->refused_frame)
                              .definition->grow_binding
                        : litryn_publishing_frame_origin(
                              litryn_publishing_frame_at(graph.order, layout->refused_frame)
                                  .definition,
                              graph.sequences);
                if (at.length)
                {
                    report->origin = at;
                    report->has_origin = true;
                }
            }
            if (!report->has_origin)
            {
                report->has_origin = written_at(&view, start, &report->origin);
            }
            static const litryn_publishing_hint hints[] = {
                [LITRYN_TEXT_LAYOUT_REFUSAL_NONE] = LITRYN_PUBLISHING_HINT_NONE,
                [LITRYN_TEXT_LAYOUT_REFUSAL_SPLIT_COLUMNS] = LITRYN_PUBLISHING_HINT_SPLIT_COLUMNS,
                [LITRYN_TEXT_LAYOUT_REFUSAL_SPLIT_PARAGRAPH] =
                    LITRYN_PUBLISHING_HINT_SPLIT_PARAGRAPH,
                [LITRYN_TEXT_LAYOUT_REFUSAL_SPAN_COLUMNS] = LITRYN_PUBLISHING_HINT_SPAN_COLUMNS,
                [LITRYN_TEXT_LAYOUT_REFUSAL_SPAN_PARAGRAPH] = LITRYN_PUBLISHING_HINT_SPAN_PARAGRAPH,
                [LITRYN_TEXT_LAYOUT_REFUSAL_FOOTNOTE_FLOW] = LITRYN_PUBLISHING_HINT_FOOTNOTE_FLOW,
                [LITRYN_TEXT_LAYOUT_REFUSAL_FOOTNOTE_TABLE] = LITRYN_PUBLISHING_HINT_FOOTNOTE_TABLE,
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
                [LITRYN_TEXT_LAYOUT_REFUSAL_FRAME_BASELINE] = LITRYN_PUBLISHING_HINT_FRAME_BASELINE,
                [LITRYN_TEXT_LAYOUT_REFUSAL_FRAME_GROW] = LITRYN_PUBLISHING_HINT_FRAME_GROW,
                [LITRYN_TEXT_LAYOUT_REFUSAL_SCRIPT_SIZE] = LITRYN_PUBLISHING_HINT_SCRIPT_SIZE};
            report->hint = (size_t)layout->refusal < sizeof(hints) / sizeof(*hints)
                               ? hints[layout->refusal]
                               : LITRYN_PUBLISHING_HINT_NONE;
            /* Maths with no face to set it in, or notation its face cannot set (3153). */
            if (layout->phase == LITRYN_TEXT_LAYOUT_SHAPE &&
                (layout->shaping.outcome == LITRYN_TYPESETTING_MATH_UNAVAILABLE ||
                 layout->shaping.outcome == LITRYN_TYPESETTING_MATH_REFUSED))
            {
                report->hint = LITRYN_PUBLISHING_HINT_MATH_FACE;
            }
            /* A part of it that cannot break is too large to place (3203). */
            if (layout->phase == LITRYN_TEXT_LAYOUT_SHAPE &&
                layout->shaping.outcome == LITRYN_TYPESETTING_MATH_EXTENT)
            {
                report->hint = LITRYN_PUBLISHING_HINT_MATH_EXTENT;
            }
            /* Its `math-font` names no declared face, or one with no MATH table (3154). */
            if (layout->phase == LITRYN_TEXT_LAYOUT_SHAPE &&
                layout->shaping.outcome == LITRYN_TYPESETTING_MATH_FONT)
            {
                report->hint = LITRYN_PUBLISHING_HINT_MATH_FONT;
            }
            /* A script in a script too deep to be sized exactly (3201). */
            if (layout->phase == LITRYN_TEXT_LAYOUT_SHAPE &&
                layout->shaping.outcome == LITRYN_TYPESETTING_SCRIPT_SIZE)
            {
                report->hint = LITRYN_PUBLISHING_HINT_SCRIPT_SIZE;
            }
            s = LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (s == LITRYN_OK && syntax && authored && policy->publishing && last_view)
    {
        p.paragraph_edit =
            !inherited   ? LITRYN_PARAGRAPH_EDIT_REBUILT
            : !ranged    ? LITRYN_PARAGRAPH_EDIT_UNMAPPED
            : !run_count ? LITRYN_PARAGRAPH_EDIT_UNCHANGED
            : !litryn_content_realization_reads_kept(litryn_document_realization(document))
                ? LITRYN_PARAGRAPH_EDIT_READS
                : LITRYN_PARAGRAPH_EDIT_TAKEN;
    }
    p.taken |= litryn_document_driven(document) ? 1u << LITRYN_PARAGRAPH_STAGE_REALIZATION : 0u;
    p.taken |= semantics.taken ? 1u << LITRYN_PARAGRAPH_STAGE_VIEW : 0u;
    /* Report changes in placement. Reuse depends on the individual
     * page's placement and item ranges, never this classification. */
    if (s == LITRYN_OK && layout->display && p.paragraph_edit == LITRYN_PARAGRAPH_EDIT_TAKEN)
    {
        litryn_text_display_view prior_display;
        litryn_text_display_view laid;
        s = litryn_text_display_get(layout->display, &laid);
        if (s == LITRYN_OK)
        {
            s = litryn_text_display_get(litryn_render_frame_display(recent->frame), &prior_display);
        }
        if (s == LITRYN_OK)
        {
            p.taken |= laid.taken_pages ? 1u << LITRYN_PARAGRAPH_STAGE_DISPLAY : 0u;
            if (prior_display.line_count != laid.line_count || laid.lines_moved)
            {
                p.paragraph_edit = LITRYN_PARAGRAPH_EDIT_LINES;
            }
            else if (prior_display.page_count != laid.page_count)
            {
                p.paragraph_edit = LITRYN_PARAGRAPH_EDIT_PLACEMENT;
            }
        }
    }
    if (s == LITRYN_OK)
    {
        s = litryn_render_frame_create(
            a, layout->display, semantics.view,
            litryn_content_realization_items(litryn_document_realization(document)),
            policy->verify_pages, &p.frame);
    }
    if (p.frame)
    {
        layout->display = NULL;
        semantics.view = NULL;
        s = s == LITRYN_OK ? litryn_native_collect_figures(a, &p, document, text_graph) : s;
        s = s == LITRYN_OK ? collect_boxes(a, &p, document) : s;
        /* The semantic lists, made from the last capture's where they can be. */
        bool listed = false;
        s = s == LITRYN_OK
                ? litryn_native_semantics_collect(a, &p, document, source, authored, policy, recent,
                                                  &listed, &stages.stage[LITRYN_STAGE_SEMANTICS])
                : s;
        p.taken |= listed ? 1u << LITRYN_PARAGRAPH_STAGE_SEMANTICS : 0u;
        if (s == LITRYN_OK && p.semantic_chunks && policy->verify_pages)
        {
            /* The independent checks: the lists made from nothing equal the ones taken, chunk for
             * chunk, and the chunks' relative records, read whole, equal the lists read whole
             * unsealed. Each holds its presentation on the heap, outside this frame's budget
             * (VALIDATION "Stack"). */
            void *held = NULL;
            s = litryn_allocate(a, sizeof(litryn_native_presentation),
                                _Alignof(litryn_native_presentation), &held);
            litryn_native_presentation *cold = held;
            for (unsigned pass = listed ? 0 : 1; s == LITRYN_OK && pass < 2; ++pass)
            {
                /* Its figures are read, never made: the boxes its tags take. */
                *cold = (litryn_native_presentation){.frame = p.frame, .figures = p.figures};
                litryn_held_text_init(&cold->names, a);
                litryn_native_semantic_lists made = {0};
                litryn_native_semantic_lists flat = {0};
                if (!pass)
                {
                    bool whole = false;
                    s = litryn_native_semantics_collect(a, cold, document, source, authored, policy,
                                                        NULL, &whole, &(litryn_stage_count){0});
                    s = s == LITRYN_OK && !litryn_native_semantics_equal(&p, cold)
                            ? LITRYN_ERROR_INVALID_ARGUMENT
                            : s;
                }
                else
                {
                    s = litryn_native_semantics_flat(a, cold, document, source, authored, policy,
                                                     &flat);
                    s = s == LITRYN_OK ? litryn_native_semantics_lists(a, &p, &made) : s;
                    s = s == LITRYN_OK && !litryn_native_semantic_lists_equal(&made, &flat)
                            ? LITRYN_ERROR_INVALID_ARGUMENT
                            : s;
                    litryn_native_semantic_lists_destroy(&made);
                    litryn_native_semantic_lists_destroy(&flat);
                }
#define DROP(name) litryn_vector_destroy(&cold->name)
                LITRYN_NATIVE_SEMANTIC_VECTORS(DROP);
                DROP(tags);
                DROP(semantic_notes);
#undef DROP
                litryn_driver_sequence_drop(cold->semantic_chunks);
                litryn_held_text_destroy(&cold->names);
            }
            if (held)
            {
                litryn_deallocate(a, held, sizeof(litryn_native_presentation),
                                  _Alignof(litryn_native_presentation));
            }
        }
        /* Explained from the layout's own records (litryn_native_placements_get). */
        p.placed_composed = frame_placements;
        frame_placements = NULL;
    }
    p.layout = *layout;
    p.layout.overset = layout->overset && !(policy->publishing && unwritten(document));
    p.fonts = policy->fonts;
    if (s == LITRYN_OK)
    {
        clock_stage(&timer, 7);
        report->phase = LITRYN_NATIVE_OUTLINES;
    }
    if (s == LITRYN_OK)
    {
        clock_stage(&timer, 8);
        report->phase = LITRYN_NATIVE_INSPECTION;
    }
    if (s == LITRYN_OK)
    {
        if (edited)
        {
            /* A book's text (LANGUAGE §7) is edited here only in a story of this session's own
             * file (entry 0); another file's is shown, and edited in that file's session. */
            const bool book = litryn_authored_result_source_count(authored) > 1 &&
                              (!policy->publishing || !policy->direct_story ||
                               story.definition->whole.source_entry != 0);
            /* A target can follow only a chunk the evaluated view took. */
            litryn_evaluated_snapshot was_view;
            litryn_visual_local taken = {0};
            const bool taking = inherited && recent->edits.view == last_view &&
                                litryn_evaluated_get(last_view, &was_view) == LITRYN_OK;
            if (taking)
            {
                taken = (litryn_visual_local){.previous = &recent->edits,
                                              .view = &was_view,
                                              .taken = &view_kept,
                                              .remade = recent->written ? &p.target_changes : NULL};
            }
            /* Repeated text is read-only, but for the header or footer a page shows written at
             * its option (EDITING "Headers and footers on the page"). */
            const bool repeated =
                story.copy.text && !litryn_publishing_margin_text_written(&model, policy->story);
            const bool own = !book && !repeated && policy->direct_story;
            s = litryn_visual_targets_create(
                a, litryn_render_frame_semantics(p.frame), source, syntax, authored, limits.targets,
                (litryn_visual_admission){.kind = book || repeated ? LITRYN_VISUAL_ADMIT_READ_ONLY
                                                  : policy->direct_story
                                                      ? LITRYN_VISUAL_ADMIT_STORY
                                                      : LITRYN_VISUAL_ADMIT_FORWARDED,
                                          .publishing = own ? policy->publishing : NULL,
                                          .story = own ? policy->story : 0,
                                          .local = taking ? &taken : NULL,
                                          .records = policy->records_allocator,
                                          .verify = policy->verify_pages},
                &p.edits);
            p.taken |= s == LITRYN_OK && p.edits.taken ? 1u << LITRYN_PARAGRAPH_STAGE_TARGETS : 0u;
            litryn_stage_count_add(&stages.stage[LITRYN_STAGE_TARGETS], &p.edits.work);
        }
    }
    litryn_native_gaps gaps = {0};
    if (s == LITRYN_OK && edited)
    {
        s = litryn_native_gaps_of(p.frame, &p.edits, &gaps);
    }
    /* What shows what the last presentation did, moved, takes its regions and cells from there
     * (PUBLISHING "Proportionate updates"). */
    litryn_page_moves moves = {0};
    litryn_inspection_reuse reuse = {0};
    size_t copied_regions = 0;
    const bool compare = s == LITRYN_OK && edited && recent && recent->frame &&
                         policy->records_allocator.allocate && recent->inspection &&
                         recent->interaction.geometry &&
                         recent->edits.view == litryn_render_frame_semantics(recent->frame);
    litryn_page_comparison comparison = {0};
    if (compare)
    {
        comparison = (litryn_page_comparison){
            .now = {p.frame, &p.edits, &p.table_bands},
            .last = {recent->frame, &recent->edits, &recent->table_bands},
            .taken = inherited && recent->edits.view == last_view ? &view_kept : NULL};
        s = litryn_page_moves_begin(a, &comparison, &moves);
    }
    if (s == LITRYN_OK && p.frame)
    {
        s = litryn_native_collect_tables(a, &p, document, &stood, policy, tables, comparison.taken,
                                         &moves, &stages.stage[LITRYN_STAGE_TABLES]);
    }
    if (s == LITRYN_OK && compare)
    {
        s = litryn_page_moves_finish(&comparison, &moves);
        reuse = (litryn_inspection_reuse){.display = litryn_render_frame_display(p.frame),
                                          .previous_display =
                                              litryn_render_frame_display(recent->frame),
                                          .moves = &moves,
                                          .inspection = recent->inspection,
                                          .interaction = &recent->interaction,
                                          .copied_regions = &copied_regions};
        p.moved_pages = moves.pages;
        p.moved_lines = moves.proved;
        p.taken |= comparison.taken && moves.pages ? 1u << LITRYN_PARAGRAPH_STAGE_PAGES : 0u;
        litryn_stage_count_add(&stages.stage[LITRYN_STAGE_PAGE_MOVES], &moves.work);
    }
    const litryn_inspection_reuse *taken = moves.pages || moves.proved ? &reuse : NULL;
    const litryn_record_store records = {policy->records_allocator, policy->ids};
    size_t built_lines = 0;
    if (s == LITRYN_OK)
    {
        s = inspect(a, records, &p, asked, edited ? &gaps : NULL, &limits, taken, &p.inspection,
                    &p.bounds, &report->inspection_capture_visits, &built_lines);
        report->bounds = p.bounds;
    }
    if (s == LITRYN_OK && edited)
    {
        s = litryn_native_edit_capture_create(a, records, p.frame, p.inspection, &p.edits, &gaps,
                                              authored, taken, limits.edit, &p.interaction);
    }
    litryn_page_moves_destroy(&moves);
    /* The independent check: the same capture from nothing gives equal regions and cells. */
    if (s == LITRYN_OK && taken && policy->verify_pages)
    {
        litryn_native_inspection *cold = NULL;
        litryn_native_edit_capture cold_edit = {0};
        litryn_font_outline_work bounds = {0};
        size_t visits = 0;
        size_t lines = 0;
        s = inspect(a, (litryn_record_store){0}, &p, true, &gaps, &limits, NULL, &cold, &bounds,
                    &visits, &lines);
        if (s == LITRYN_OK)
        {
            s = litryn_native_edit_capture_create(a, (litryn_record_store){0}, p.frame, cold,
                                                  &p.edits, &gaps, authored, NULL, limits.edit,
                                                  &cold_edit);
        }
        if (s == LITRYN_OK &&
            !(captures_equal(p.inspection, cold, NULL) &&
              litryn_native_edit_captures_equal(&p.interaction, &cold_edit, NULL)))
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_native_edit_capture_destroy(&cold_edit);
        litryn_native_inspection_destroy(cold);
    }
    /* The inspection's work: each line whose regions it built, each region copied from a previous
     * capture, each visit it made and each page entry its and its editing index's line box lookups
     * read past. */
    if (s == LITRYN_OK && policy->work)
    {
        litryn_stage_count *c = &stages.stage[LITRYN_STAGE_INSPECTION];
        c->made += built_lines;
        c->copied += copied_regions;
        c->walked += report->inspection_capture_visits;
        stages.reserved_cells = p.interaction.reserved_cells;
        stages.break_clusters = p.interaction.break_clusters;
        stages.edge_visits = p.interaction.edge_visits;
        litryn_inspection_view made;
        litryn_inspection_work made_work;
        if (p.inspection &&
            litryn_native_inspection_get(p.inspection, &made, &made_work) == LITRYN_OK)
        {
            c->walked += made.box_walks;
        }
        litryn_native_edit_view index;
        if (p.interaction.geometry &&
            litryn_native_edit_get(p.interaction.geometry, &index) == LITRYN_OK)
        {
            c->walked += index.box_walks;
            stages.checked_cells = index.checked_cells + p.interaction.read_cells;
        }
    }
    p.records = policy->records_allocator.allocate ? policy->records_allocator : a;
    const bool share = s == LITRYN_OK && recent && policy->records_allocator.allocate &&
                       litryn_allocator_same(p.records, recent->records);
    /* A write is usable only with the capture's changes from that same presentation. */
    if (s == LITRYN_OK && share && recent->written && p.target_changes.element_size)
    {
        litryn_snapshot_written_hold(recent->written);
        p.previous_write = recent->written;
    }
    if (s == LITRYN_OK)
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
            const litryn_source_text *text = NULL;
            s = litryn_source_text_of(source, view.identity.revision, &text);
            p.source = s == LITRYN_OK ? litryn_source_text_hold(text) : NULL;
        }
        if (profile && (profile->entered & 1u))
        {
            litryn_serialization_end(profile, 0);
        }
        if (s == LITRYN_OK)
        {
            litryn_serialization_begin(profile, 1);
            s = litryn_native_inspection_segments(a, p.inspection, p.interaction.geometry, SIZE_MAX,
                                                  &packet, &packet_ends);
            packet_length = packet.length;
            litryn_serialization_end(profile, 1);
        }
        litryn_text_svg_work work;
        if (s == LITRYN_OK)
        {
            litryn_serialization_begin(profile, 2);
            litryn_text_svg_limits unbounded = litryn_text_svg_unlimited();
            unbounded.glyph_runs = policy->glyph_runs;
            s = litryn_text_svg_fragment_observe(a, litryn_render_frame_display(p.frame), unbounded,
                                                 &svg, &work, profile ? svg_stage : NULL, profile);
            litryn_serialization_svg(profile, 4);
            litryn_serialization_end(profile, 2);
        }
        litryn_text_display_view shown = {0};
        if (s == LITRYN_OK)
        {
            s = litryn_text_display_get(litryn_render_frame_display(p.frame), &shown);
        }
        if (s == LITRYN_OK)
        {
            litryn_serialization_begin(profile, 3);
            litryn_native_html_parts parts = {.pages = shown.page_count,
                                              .svg = svg.data,
                                              .svg_length = svg.length,
                                              .sections = policy->update_sections,
                                              .packet = packet.data,
                                              .packet_length = packet_length,
                                              .packet_ends = packet_ends.data,
                                              .packet_end_count = packet_ends.length,
                                              .resource_namespace = litryn_font_resources_namespace(
                                                  litryn_font_opentype_resources(policy->fonts))};
            parts.publication_work[0] = packet_length;
            parts.publication_work[1] = packet_length;
            parts.plan_reuse[0] = layout->reuse_hits;
            for (size_t k = 0; k < 4; ++k)
            {
                parts.optimizer_cpu[k] = optimizer_cpu[k];
            }
            parts.plan_reuse[1] = layout->reuse_misses;
            parts.plan_reuse[2] = layout->reuse_key_bytes;
            parts.plan_reuse[3] = layout->reuse_compare_bytes;
            parts.plan_reuse[4] = layout->reuse_probes;
            parts.plan_reuse[5] = layout->reuse_restacked;
            parts.shape_reuse[0] = layout->shaping.work.paragraphs;
            parts.shape_reuse[1] = layout->shaping.work.signed_paragraphs;
            s = authored ? litryn_evaluated_setup(NULL, authored, &parts.setup) : LITRYN_OK;
            s = s == LITRYN_OK
                    ? litryn_native_presentation_relocation(&p, post, policy->direct_story,
                                                            policy->verify_pages, policy->work,
                                                            &parts)
                    : s;
            litryn_serialization_end(profile, 3);
            if (s == LITRYN_OK)
            {
                litryn_serialization_begin(profile, 4);
                const litryn_native_html_story text = {
                    .id = scope.story_id,
                    .view = litryn_render_frame_semantics(p.frame),
                    .edits = syntax ? &p.edits : NULL,
                    .overset = policy->publishing && layout->overset};
                s = litryn_evaluated_native_html(a, &text, p.source->bytes, p.source->length,
                                                 &parts, cap, &p.html);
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
    litryn_vector_destroy(&remade);
    litryn_text_layout_reasons_drop(frame_placements);
    litryn_vector_destroy(&edit_runs);
    litryn_vector_destroy(&stood);
    litryn_evaluated_destroy(semantics.view);
    litryn_text_display_destroy(layout->display);
    if (policy->work)
    {
        litryn_stage_work_add(policy->work, &layout->work);
        litryn_stage_work_add(policy->work, &stages);
    }
    litryn_deallocate(a, layout_held, sizeof(litryn_text_layout_report),
                      _Alignof(litryn_text_layout_report));
    litryn_publishing_destroy(text_graph);
    litryn_optical_cache_destroy(&optical);
    litryn_typesetting_harfbuzz_cache_destroy(shaping);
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
    if (!serialize && policy->verify_pages && p.frame && !p.stop_refused)
    {
        s = prefix_check(a, document, source, syntax, authored, publication, policy, projection,
                         &p);
        if (s != LITRYN_OK)
        {
            litryn_native_presentation_destroy(&p);
            return s;
        }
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
    litryn_result r = create(a, document, source, syntax, authored, publication, policy, projection,
                             0, NULL, out, report, false);
    if (r == LITRYN_OK && out->stop_refused)
    {
        const litryn_native_stop_refusal cause = out->stop_refused;
        litryn_native_presentation_destroy(out);
        *out = (litryn_native_presentation){0};
        litryn_live_native_policy whole = *policy;
        whole.exact_pages = 0;
        whole.exact_given = false;
        whole.exact_pending = NULL;
        r = create(a, document, source, syntax, authored, publication, &whole, projection, 0, NULL,
                   out, report, false);
        report->stops_refused[cause] += r == LITRYN_OK;
    }
    return r;
}
