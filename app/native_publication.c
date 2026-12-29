#include "native_publication.h"
#include "authored_reuse.h"
#include "composition_policy.h"
#include "native_page_targets.h"
#include "native_publication_internal.h"
#include "paragraph_optimizer.h"
#include "typesetting_digits.h"
#include "typesetting_harfbuzz.h"
#include <stdint.h>
#include <string.h>

/* A `\\page-number` in a text owner's own text (litryn_content_page_field): its key and the local
 * display line its value was set on, whose frame gives its page (LANGUAGE §12). */
typedef struct page_field
{
    size_t story, line;
    const char *key; /* Held in the page names of the publication or result holding it. */
} page_field;

static void *allocate(void *user, size_t size, size_t alignment)
{
    litryn_native_publication *p = user;
    if (size > p->cap - p->live)
    {
        p->limited = true;
        return NULL;
    }
    void *memory = NULL;
    if (litryn_allocate(p->caller, size, alignment, &memory) != LITRYN_OK)
    {
        return NULL;
    }
    p->live += size;
    if (p->live > p->peak)
    {
        p->peak = p->live;
    }
    return memory;
}

static void release(void *user, void *memory, size_t size, size_t alignment)
{
    litryn_native_publication *p = user;
    if (memory)
    {
        p->live -= size;
        litryn_deallocate(p->caller, memory, size, alignment);
    }
}

/* The presentation becomes the child's own, moved where it never moves again. */
static litryn_result child_own(litryn_native_publication *p, publication_child *c,
                               litryn_native_presentation *presentation)
{
    TRY(litryn_allocate(p->allocator, sizeof(*c->native), _Alignof(litryn_native_presentation),
                        (void **)&c->native));
    *c->native = *presentation;
    *presentation = (litryn_native_presentation){0};
    return LITRYN_OK;
}

static void child_own_destroy(litryn_native_publication *p, publication_child *c)
{
    if (c->native)
    {
        litryn_native_presentation_destroy(c->native);
        litryn_deallocate(p->allocator, c->native, sizeof(*c->native),
                          _Alignof(litryn_native_presentation));
        c->native = NULL;
    }
}

void litryn_native_publication_destroy(litryn_native_publication *p)
{
    if (!p)
    {
        return;
    }
    litryn_native_scene_destroy(p->scene);
    litryn_story_state_release(p->left);
    litryn_document_semantics_release(p->semantics);
    publication_child *children = p->children.data;
    for (size_t i = 0; i < p->children.length; ++i)
    {
        child_own_destroy(p, &children[i]);
        litryn_story_result_release(children[i].shared);
        litryn_text_layout_reuse_destroy(children[i].plans);
    }
    litryn_copies_release(p->copies);
    litryn_vector_destroy(&p->children);
    litryn_source_text_drop(p->source);
    litryn_native_publication_release_html(p);
    litryn_native_scene_text *texts = p->texts.data;
    for (size_t i = 0; i < p->texts.length; ++i)
    {
        litryn_text_stand_destroy(p->allocator, &texts[i].stand);
    }
    litryn_vector_destroy(&p->texts);
    litryn_vector_destroy(&p->page_table);
    litryn_vector_destroy(&p->page_reads);
    litryn_vector_destroy(&p->story_reads);
    litryn_held_text_destroy(&p->names);
    litryn_vector_destroy(&p->fields);
    litryn_held_text_destroy(&p->page_names);
    litryn_deallocate(p->caller, p, sizeof(*p), _Alignof(litryn_native_publication));
}

static litryn_result debit(size_t *remaining, size_t used)
{
    if (used > *remaining)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *remaining -= used;
    return LITRYN_OK;
}

/* What is left of one of the document's totals, which where nothing limits it is everything still
 * (litryn_document_totals_unlimited). */
static litryn_result total_debit(size_t *remaining, size_t used)
{
    return *remaining == SIZE_MAX ? LITRYN_OK : debit(remaining, used);
}

static litryn_result total_debit64(litryn_u64 *remaining, litryn_u64 used)
{
    if (used > *remaining)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *remaining -= *remaining == UINT64_MAX ? 0 : used;
    return LITRYN_OK;
}

static litryn_result flow_debit(litryn_content_realize_limits *l, const litryn_flow_budget *w)
{
    TRY(total_debit(&l->visits, w->visits));
    TRY(total_debit(&l->inspected_bytes, w->bytes));
    TRY(total_debit(&l->records, w->records));
    TRY(total_debit(&l->logical_bytes, w->logical));
    TRY(total_debit(&l->persistent_empty, w->persistent_empty));
    return LITRYN_OK;
}

static bool document_available(const litryn_document_limits *l)
{
    return l->calls && l->storage_bytes && l->payload_bytes && l->table_entries &&
           l->instructions && l->native_operations && l->binding_visits && l->binding_bytes &&
           l->graph_nodes && l->graph_edges && l->graph_bytes && l->flow.visits &&
           l->flow.inspected_bytes && l->flow.records && l->flow.logical_bytes &&
           l->flow.persistent_empty && l->flow.depth && l->flow.storage_bytes;
}

static bool document_limited(const litryn_document_report *r)
{
    if (r->outcome == LITRYN_DOCUMENT_LIMIT ||
        ((r->outcome == LITRYN_DOCUMENT_CONTEXT || r->outcome == LITRYN_DOCUMENT_REALIZATION) &&
         r->realization.outcome == LITRYN_CONTENT_REALIZE_LIMIT) ||
        (r->outcome == LITRYN_DOCUMENT_ASSEMBLY && r->assembly.outcome == LITRYN_ASSEMBLY_LIMIT))
    {
        return true;
    }
    if (r->outcome != LITRYN_DOCUMENT_SETUP)
    {
        return false;
    }
    switch (r->runtime.outcome)
    {
        case LITRYN_LUAJIT_PAYLOAD_LIMIT:
        case LITRYN_LUAJIT_VM_LIMIT:
        case LITRYN_LUAJIT_INSTRUCTION_LIMIT:
        case LITRYN_LUAJIT_RESULT_LIMIT:
        case LITRYN_LUAJIT_INPUT_LIMIT:
        case LITRYN_LUAJIT_NATIVE_LIMIT:
            return true;
        default:
            return r->runtime.invocation.outcome == LITRYN_LUAJIT_COMMAND_LIMIT;
    }
}

litryn_result litryn_native_document_refusal(const litryn_document_report *r)
{
    return r->outcome == LITRYN_DOCUMENT_EVALUATED ? LITRYN_OK
           : document_limited(r)                   ? LITRYN_ERROR_LIMIT
                                                   : LITRYN_ERROR_INVALID_ARGUMENT;
}

static litryn_result document_debit(litryn_document_limits *l, const litryn_document_report *r)
{
    const litryn_document_work *w = &r->work;
    TRY(total_debit(&l->calls, w->replays));
#define DEBIT(field) TRY(total_debit(&l->field, w->field))
    DEBIT(payload_bytes);
    DEBIT(table_entries);
    DEBIT(binding_visits);
    DEBIT(binding_bytes);
    DEBIT(graph_nodes);
    DEBIT(graph_edges);
    DEBIT(graph_bytes);
#undef DEBIT
    TRY(total_debit64(&l->instructions, w->instructions));
    TRY(total_debit64(&l->native_operations, w->native_operations));
    TRY(flow_debit(&l->flow, &w->context.flow));
    TRY(flow_debit(&l->flow, &w->assembly.flow));
    TRY(flow_debit(&l->flow, &w->realization.flow));
    return LITRYN_OK;
}

static bool capture_available(const litryn_native_capture_limits *l,
                              const litryn_evaluated_limits *p)
{
    return p->bytes && p->records && p->visits && p->depth && p->storage_bytes &&
           l->display.pages && l->display.lines && l->display.clusters && l->display.glyphs &&
           l->display.mappings && l->display.bytes && l->outlines.unique_glyphs &&
           l->outlines.segments && l->outlines.provider_work > 0 && l->targets.targets &&
           l->targets.mappings && l->targets.visits && l->targets.blank_targets &&
           l->targets.gap_targets && l->gaps.gaps && l->gaps.visits && l->inspection.records &&
           l->inspection.query_visits && l->edit.stops && l->edit.construction_visits &&
           l->edit.targets && l->edit.records && l->edit.blank_cells && l->edit.gap_cells &&
           l->edit.singleton_stops;
}

static size_t maximum(size_t a, size_t b)
{
    return a > b ? a : b;
}

static litryn_result capture_debit(litryn_native_capture_limits *l, litryn_evaluated_limits *q,
                                   const capture_input *input, const litryn_native_presentation *p,
                                   const litryn_native_report *r)
{
    litryn_text_display_view d;
    litryn_native_edit_view edit = {0}; /* None where nobody asks for it. */
    TRY(litryn_text_display_get(litryn_render_frame_display(p->frame), &d));
    TRY(p->interaction.geometry ? litryn_native_edit_get(p->interaction.geometry, &edit)
                                : LITRYN_OK);
    TRY(debit(&q->bytes, r->projection.bytes));
    TRY(debit(&q->records, r->projection.records));
    TRY(debit(&q->visits, r->projection.visits));
    /* Count admitted input even when it is overset and has no placed paint.
     * Common pages are one publication, not summed once per child. */
    TRY(debit(&l->display.lines, maximum(r->layout.selected_lines, input->paragraphs)));
    TRY(debit(&l->display.clusters, maximum(d.cluster_count, input->items)));
    TRY(debit(&l->display.glyphs, d.draw_count));
    TRY(debit(&l->display.mappings, maximum(d.mapping_count, input->mappings)));
    TRY(debit(&l->display.bytes, maximum(d.display_length, input->bytes)));
    TRY(debit(&l->outlines.unique_glyphs, r->bounds.calls));
    TRY(debit(&l->outlines.segments, r->bounds.segments));
    if (r->bounds.provider_work < 0 || r->bounds.provider_work > l->outlines.provider_work)
    {
        return LITRYN_ERROR_LIMIT;
    }
    l->outlines.provider_work -= r->bounds.provider_work;
    TRY(debit(&l->targets.targets, litryn_forward_target_count(&p->edits)));
    TRY(debit(&l->targets.mappings, p->edits.mapping_count));
    TRY(debit(&l->targets.visits, p->edits.visits));
    TRY(debit(&l->targets.gap_targets, p->edits.gaps.length));
    TRY(debit(&l->targets.blank_targets, p->edits.blank_targets));
    TRY(debit(&l->gaps.gaps, p->edits.gaps.length));
    TRY(debit(&l->gaps.visits, r->gap_visits));
    TRY(debit(&l->inspection.records, r->inspection.records));
    /* Capture visits are bounded within each capture by its own input-scaled budget; a query's
     * allowance is not a cumulative workload (DEVELOPMENT "No artificial limits"). */
    /* The index constructor's work is bounded by its record reservation; query
     * allowances and per-target planner ceilings are not cumulative workloads. */
    if (edit.count > SIZE_MAX / 2 || edit.lines > SIZE_MAX / 2)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(debit(&l->edit.targets, edit.targets));
    TRY(debit(&l->edit.records, maximum(edit.count, maximum(edit.pages, edit.lines * 2))));
    /* Counted as the index was built, not read again from every cell of every page. */
    TRY(debit(&l->edit.blank_cells, edit.blanks));
    TRY(debit(&l->edit.gap_cells, edit.gaps));
    if (edit.gaps > SIZE_MAX - edit.blanks)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(debit(&l->edit.singleton_stops, edit.blanks + edit.gaps));
    TRY(debit(&l->edit.stops, edit.count * 2));
    TRY(debit(&l->edit.construction_visits, p->interaction.visits));
    return LITRYN_OK;
}

static litryn_result add_size(size_t *total, size_t n)
{
    if (n > SIZE_MAX - *total)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *total += n;
    return LITRYN_OK;
}

static size_t saturating(size_t a, size_t b)
{
    return b > SIZE_MAX - a ? SIZE_MAX : a + b;
}

/* `work` gains the search counters of one composition's `layout`. */
void litryn_native_publication_search_work_take(litryn_native_search_work *work,
                                                const litryn_text_layout_report *layout)
{
    work->optimizer_states = saturating(work->optimizer_states, layout->optimizer_states);
    work->optimizer_edges = saturating(work->optimizer_edges, layout->optimizer_edges);
    work->optimizer_certified = saturating(work->optimizer_certified, layout->optimizer_certified);
    work->optimizer_exact = saturating(work->optimizer_exact, layout->optimizer_exact);
    for (size_t i = 0; i < 22; ++i)
    {
        work->search_details[i] = saturating(work->search_details[i], layout->search_details[i]);
    }
}

void litryn_native_search_work_add(litryn_text_layout_report *layout,
                                   const litryn_native_search_work *work)
{
    layout->optimizer_states = saturating(layout->optimizer_states, work->optimizer_states);
    layout->optimizer_edges = saturating(layout->optimizer_edges, work->optimizer_edges);
    layout->optimizer_certified =
        saturating(layout->optimizer_certified, work->optimizer_certified);
    layout->optimizer_exact = saturating(layout->optimizer_exact, work->optimizer_exact);
    for (size_t i = 0; i < 22; ++i)
    {
        layout->search_details[i] = saturating(layout->search_details[i], work->search_details[i]);
    }
}

static litryn_result report_add(litryn_native_report *total, const litryn_native_report *child)
{
    for (size_t i = 0; i < 10; ++i)
    {
        if (child->cpu_us[i] > UINT64_MAX - total->cpu_us[i])
        {
            return LITRYN_ERROR_LIMIT;
        }
        total->cpu_us[i] += child->cpu_us[i];
    }
    for (size_t i = 0; i < LITRYN_NATIVE_STOP_CAUSES; ++i)
    {
        TRY(add_size(&total->stops_refused[i], child->stops_refused[i]));
    }
    TRY(add_size(&total->bounds.calls, child->bounds.calls));
    TRY(add_size(&total->regions, child->regions));
    TRY(add_size(&total->edge_targets, child->edge_targets));
    TRY(add_size(&total->query_bytes, child->query_bytes));
    TRY(add_size(&total->projection.bytes, child->projection.bytes));
    TRY(add_size(&total->projection.records, child->projection.records));
    TRY(add_size(&total->projection.visits, child->projection.visits));
    litryn_text_layout_report *a = &total->layout;
    const litryn_text_layout_report *b = &child->layout;
#define ADD(field) TRY(add_size(&a->field, b->field))
    ADD(selected_lines);
    ADD(adjusted_spaces);
    ADD(provider_calls);
    ADD(total_shaper_calls);
    ADD(expanded_fragments);
    ADD(tracked_pairs);
    ADD(optical_edges);
    ADD(overfull_lines);
    ADD(automatic_candidates);
    ADD(automatic_breaks);
    ADD(unavailable_language_spans);
    ADD(unpatterned_runs);
    ADD(unloaded_runs);
    ADD(optimizer_states);
    ADD(optimizer_edges);
    ADD(optimizer_certified);
    ADD(optimizer_exact);
    ADD(shaping.work.shaper_calls);
    ADD(reuse_hits);
    ADD(reuse_misses);
    ADD(reuse_key_bytes);
    ADD(reuse_compare_bytes);
    ADD(reuse_probes);
    ADD(reuse_partner_hits);
    ADD(reuse_restacked);
    ADD(placed_lines);
#undef ADD
    for (size_t i = 0; i < 22; ++i)
    {
        TRY(add_size(&a->search_details[i], b->search_details[i]));
    }
    for (size_t i = 0;
         i < b->line_usage_count && a->line_usage_count < LITRYN_COMPOSITION_DIAGNOSTIC_LINES; ++i)
    {
        a->line_usage[a->line_usage_count++] = b->line_usage[i];
    }
    for (size_t i = 0; i < b->unpatterned_origin_count &&
                       a->unpatterned_origin_count < LITRYN_COMPOSITION_DIAGNOSTIC_LINES;
         ++i)
    {
        a->unpatterned_origins[a->unpatterned_origin_count++] = b->unpatterned_origins[i];
    }
    for (size_t i = 0; i < b->unloaded_origin_count &&
                       a->unloaded_origin_count < LITRYN_COMPOSITION_DIAGNOSTIC_LINES;
         ++i)
    {
        a->unloaded_origins[a->unloaded_origin_count++] = b->unloaded_origins[i];
    }
    TRY(add_size(&a->undivided_runs, b->undivided_runs));
    for (size_t i = 0; i < b->undivided_origin_count; ++i)
    {
        bool known = false;
        for (size_t k = 0; k < a->undivided_origin_count; ++k)
        {
            known = known || a->undivided_packs[k] == b->undivided_packs[i];
        }
        if (!known && a->undivided_origin_count < 4)
        {
            a->undivided_packs[a->undivided_origin_count] = b->undivided_packs[i];
            a->undivided_origins[a->undivided_origin_count++] = b->undivided_origins[i];
        }
    }
    TRY(add_size(&a->regional_runs, b->regional_runs));
    for (size_t i = 0; i < b->regional_origin_count &&
                       a->regional_origin_count < LITRYN_COMPOSITION_DIAGNOSTIC_LINES;
         ++i)
    {
        a->regional_origins[a->regional_origin_count++] = b->regional_origins[i];
    }
    if (!a->unsettled_alignment.length)
    {
        a->unsettled_alignment = b->unsettled_alignment;
    }
    TRY(add_size(&a->tolerance_paragraphs, b->tolerance_paragraphs));
    for (size_t i = 0; i < b->tolerance_line_count &&
                       a->tolerance_line_count < LITRYN_COMPOSITION_DIAGNOSTIC_LINES;
         ++i)
    {
        a->tolerance_lines[a->tolerance_line_count++] = b->tolerance_lines[i];
    }
    if (b->total_overflow > UINT64_MAX - a->total_overflow)
    {
        return LITRYN_ERROR_LIMIT;
    }
    a->total_overflow += b->total_overflow;
    a->optimized |= b->optimized;
    a->configured |= b->configured;
    a->justified |= b->justified;
    a->overset |= b->overset;
    a->phase = b->phase;
    total->phase = child->phase;
    return LITRYN_OK;
}

static void *story_allocate(void *user, size_t size, size_t alignment)
{
    litryn_story_result *r = user;
    litryn_native_publication *p = r->charged;
    if (p && size > p->cap - p->live)
    {
        p->limited = true;
        return NULL;
    }
    void *memory = NULL;
    if (litryn_allocate(r->allocator, size, alignment, &memory) != LITRYN_OK)
    {
        return NULL;
    }
    r->bytes += size;
    r->peak = r->bytes > r->peak ? r->bytes : r->peak;
    if (p)
    {
        p->live += size;
        p->peak = p->live > p->peak ? p->live : p->peak;
    }
    return memory;
}

static void story_release(void *user, void *memory, size_t size, size_t alignment)
{
    litryn_story_result *r = user;
    if (memory)
    {
        litryn_deallocate(r->allocator, memory, size, alignment);
        r->bytes -= size;
        if (r->charged)
        {
            r->charged->live -= size;
        }
    }
}

/* Whether everything a story's evaluation read outside its text, but the numbers and pages, is what
 * the same story's reads now: `was`, of which the result's text began `before` bytes in and is
 * `length` long, and `now`, with its text at `text`. */
static bool settings_same(const litryn_story_key *was, size_t before, size_t length,
                          const litryn_story_key *now, litryn_authored_origin text)
{
    if (was->settings != now->settings || before > was->length || length > was->length - before ||
        text.start < now->start || text.start - now->start != before ||
        text.length > now->length - before ||
        now->length - before - text.length != was->length - before - length)
    {
        return false;
    }
    const unsigned char *x = was->text->bytes + was->start;
    const unsigned char *y = now->text->bytes + now->start;
    return !memcmp(was->words.data, now->words.data, now->settings) && !memcmp(x, y, before) &&
           !memcmp(x + before + length, y + before + text.length,
                   now->length - before - text.length);
}

/* Whether the calls of the text's options that the edits left as they were have, or lack for a
 * limit met (litryn_story_key.limits), the values they did; `begun` is where the story began. */
static bool limits_same(const litryn_story_key *was, size_t begun, const litryn_story_key *now,
                        const litryn_edit_range *touched, size_t count)
{
    const litryn_story_range *x = was->limits.data;
    const litryn_story_range *y = now->limits.data;
    const litryn_edit_index edits = {.range = touched, .count = count};
    litryn_edit_walk walk = litryn_edit_walk_of(touched, count);
    size_t i = 0;
    size_t k = 0;
    for (;; ++i, ++k)
    {
        size_t at = SIZE_MAX;
        for (; i < was->limits.length; ++i)
        {
            at = begun + x[i].start;
            if (!litryn_edit_index_splits(&edits, litryn_edit_index_begun(&edits, at), at,
                                          x[i].length))
            {
                break;
            }
        }
        size_t then = SIZE_MAX;
        while (k < now->limits.length &&
               (then = litryn_edit_walk_from(&walk, begun + y[k].start)) == SIZE_MAX)
        {
            ++k; /* An edit wrote it. */
        }
        if (i == was->limits.length || k == now->limits.length)
        {
            return i == was->limits.length && k == now->limits.length;
        }
        if (at != then)
        {
            return false;
        }
    }
}

/* What changed is asked of the text's Content alone where the story's settings are what they were:
 * whatever else changed, elsewhere, is in the numbers and pages its chunks read by name. Where they
 * are not, as when an edit writes the first use of a value, it is asked of the whole document, and
 * stated when all of it lies in this text: then every setting the rest of the text reads stands.
 * None is stated for a text whose page has turned to the other side, which its alignment reads,
 * nor where a record gives a spot ink's name another fallback
 * (litryn_publishing_view.spots_disputed), now or when the last was made: which of them stands in
 * for a problem then, text the change does not name may decide; nor where other calls than then
 * are not run for a limit met before them, by the graph (limits_same) or by the evaluation
 * (LITRYN_STORY_READS_STOPPED). */
litryn_result litryn_native_publication_take_change(litryn_document_request *request,
                                                    const litryn_native_publication_request *q,
                                                    const litryn_publishing_view *graph,
                                                    size_t story, const litryn_story_key *key,
                                                    const litryn_story_last *from,
                                                    litryn_authored_changes *changes)
{
    request->change = (litryn_story_change){0};
    request->last = NULL;
    const litryn_story_result *last = from->result;
    const litryn_evaluated_view *view =
        last && last->native.frame ? litryn_render_frame_semantics(last->native.frame) : NULL;
    const litryn_authored_result *now = q->document.document.authored;
    const litryn_publishing_story_view located = litryn_publishing_story_at(graph->order, story);
    const litryn_authored_handle text = located.definition->body;
    if (!view || !last->authored || last->lineage != q->authored_lineage ||
        q->paragraph_edits_full || key->disputed || last->key.disputed || located.copy.text ||
        (last->key.reads & LITRYN_STORY_READS_STOPPED & ~from->settled) ||
        last->key.side != key->side || !litryn_authored_handle_is_valid(text))
    {
        return LITRYN_OK;
    }
    litryn_evaluated_snapshot v;
    litryn_content_realized was;
    litryn_authored_origin body;
    TRY(litryn_evaluated_get(view, &v));
    TRY(litryn_evaluated_realized(view, &was));
    TRY(litryn_content_text_extent(now, text, &body));
    if (!was.chunks || !litryn_authored_handle_equal(text, v.story_content) || body.source_entry)
    {
        return LITRYN_OK;
    }
    const size_t length = litryn_content_realized_length(&was);
    const unsigned settled = LITRYN_STORY_READS_NAMED | LITRYN_STORY_READS_FILES;
    const bool same = !(last->key.reads & settled & ~from->settled) &&
                      settings_same(&last->key, was.text_start - last->start, length, key, body);
    litryn_authored_handle then_in = text;
    litryn_authored_handle now_in = text;
    if (!same)
    {
        TRY(litryn_authored_result_root_content(last->authored, &then_in));
        TRY(litryn_authored_result_root_content(now, &now_in));
    }
    TRY(litryn_authored_reuse_changes(last->authored, then_in, now, now_in, text, changes));
    const litryn_edit_range *touched = changes->touched.data;
    const size_t count = changes->touched.length;
    if (!changes->stated ||
        (count &&
         (touched[0].start < was.text_start || touched[count - 1].end > was.text_start + length)) ||
        !limits_same(&last->key, last->start, key, touched, count))
    {
        return LITRYN_OK;
    }
    request->change =
        (litryn_story_change){.stated = true,
                              .numbered = q->document.document.semantic_last &&
                                          from->revision == q->document.document.semantic_revision,
                              .touched = touched,
                              .touched_count = count,
                              .styles = from->styles ? from->styles->data : NULL,
                              .style_count = from->styles ? from->styles->length : 0};
    request->last = view;
    return LITRYN_OK;
}

/* A realization that took the last one's occurrences and contexts names the same ones a full
 * realization makes: each occurrence's node, place and context, and each context's place, owner,
 * text values, paragraph style and paragraph record. Its chunks are the same too, where a walk may
 * go on from and what is handed on there with what each reads: the next edit finds what it would
 * after a full one. */
static bool same_realized(const litryn_content_realization *x, const litryn_content_realization *y)
{
    const size_t count = litryn_content_realization_occurrence_count(x);
    if (count != litryn_content_realization_occurrence_count(y) ||
        !litryn_driver_sequence_equal(litryn_content_realization_chunks(x),
                                      litryn_content_realization_chunks(y)))
    {
        return false;
    }
    litryn_content_cursor at = {0};
    litryn_content_cursor bt = {0};
    for (size_t i = 0; i < count; ++i)
    {
        litryn_content_occurrence a;
        litryn_content_occurrence b;
        if (litryn_content_realization_occurrence(x, &at, i, &a) != LITRYN_OK ||
            litryn_content_realization_occurrence(y, &bt, i, &b) != LITRYN_OK ||
            !litryn_content_occurrence_same(&a, &b))
        {
            return false;
        }
    }
    litryn_text_itemization_view u;
    litryn_text_itemization_view v;
    if (litryn_text_itemization_get(litryn_content_realization_items(x), &u) != LITRYN_OK ||
        litryn_text_itemization_get(litryn_content_realization_items(y), &v) != LITRYN_OK)
    {
        return false;
    }
    const size_t n = litryn_typography_context_count(u.typography);
    if (n != litryn_typography_context_count(v.typography))
    {
        return false;
    }
    for (size_t i = 0; i < n; ++i)
    {
        litryn_typography_context c;
        litryn_typography_context d;
        if (litryn_typography_get_context(u.typography, i, &c) != LITRYN_OK ||
            litryn_typography_get_context(v.typography, i, &d) != LITRYN_OK ||
            c.semantic != d.semantic || c.parent.held != d.parent.held ||
            c.identity.domain != d.identity.domain ||
            c.identity.occurrence.held != d.identity.occurrence.held ||
            !litryn_authored_handle_equal(c.owner, d.owner) ||
            c.paragraph_scope.held != d.paragraph_scope.held ||
            !litryn_typography_values_same(u.typography, c.values, v.typography, d.values) ||
            !litryn_typography_paragraph_same(u.typography, c.paragraph_defaults, v.typography,
                                              d.paragraph_defaults) ||
            strcmp(c.paragraph_style, d.paragraph_style) != 0)
        {
            return false;
        }
    }
    return true;
}

/* A story's evaluation report as the publication report's: its diagnostic held again with the
 * caller's allocator, which outlives the publication's own that held it. */
static litryn_result report_document(litryn_allocator caller, litryn_document_report *into,
                                     const litryn_document_report *from)
{
    litryn_document_report_release(into);
    *into = *from;
    into->result = NULL;
    into->diagnostic = NULL;
    into->runtime.diagnostic_length = 0;
    litryn_held_text_init(&into->text, caller);
    const char *held = "";
    const litryn_result r = from->runtime.diagnostic_length
                                ? litryn_held_text_hold(&into->text, from->diagnostic,
                                                        from->runtime.diagnostic_length, &held)
                                : LITRYN_OK;
    if (r == LITRYN_OK)
    {
        into->diagnostic = (const unsigned char *)held;
        into->runtime.diagnostic_length = from->runtime.diagnostic_length;
    }
    return r;
}

/* The oracle for kept paragraphs and a taken realization: the same story evaluated without them
 * itemizes alike, and without the last realization realizes alike. */
litryn_result litryn_native_publication_verify_kept(litryn_allocator a,
                                                    const litryn_document_request *request,
                                                    const litryn_document_report *document)
{
    const bool driven = litryn_document_driven(document->result);
    if (!request->text.previous && !driven)
    {
        return LITRYN_OK;
    }
    litryn_document_request cold = *request;
    cold.text.previous = NULL;
    cold.change = (litryn_story_change){0};
    cold.last = NULL;
    /* The same table, what it reads recorded apart: a driven realization records its chunks'
     * page reads as the full one does, in its order. */
    litryn_semantic_pages quiet = {0};
    const litryn_vector *recorded = cold.document.pages ? cold.document.pages->reads : NULL;
    litryn_vector reads;
    litryn_held_text names;
    litryn_held_text_init(&names, a);
    litryn_result r =
        litryn_vector_init(&reads, a, sizeof(litryn_semantic_page), _Alignof(litryn_semantic_page));
    if (cold.document.pages)
    {
        quiet = *cold.document.pages;
        quiet.reads = recorded ? &reads : NULL;
        quiet.names = recorded ? &names : NULL;
        cold.document.pages = &quiet;
    }
    litryn_document_report fresh = {0};
    r = r == LITRYN_OK ? litryn_document_evaluate(a, &cold, &fresh) : r;
    if (r == LITRYN_OK)
    {
        r = litryn_native_document_refusal(&fresh);
    }
    if (r == LITRYN_OK && recorded && driven)
    {
        const litryn_semantic_page *x = recorded->data;
        const litryn_semantic_page *y = reads.data;
        bool same = recorded->length == reads.length;
        for (size_t k = 0; same && k < reads.length; ++k)
        {
            same = !strcmp(x[k].label, y[k].label) && !strcmp(x[k].page, y[k].page) &&
                   x[k].origin.source_entry == y[k].origin.source_entry &&
                   x[k].origin.start == y[k].origin.start &&
                   x[k].origin.length == y[k].origin.length;
        }
        r = same ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_vector_destroy(&reads);
    litryn_held_text_destroy(&names);
    if (r == LITRYN_OK &&
        !litryn_text_itemization_equal(
            litryn_content_realization_items(litryn_document_realization(document->result)),
            litryn_content_realization_items(litryn_document_realization(fresh.result))))
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r == LITRYN_OK && driven &&
        !same_realized(litryn_document_realization(document->result),
                       litryn_document_realization(fresh.result)))
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_document_destroy(fresh.result);
    litryn_document_report_release(&fresh);
    return r;
}

/* A Text's locator token in the authored result the evaluation reads (litryn_text_locate_fn). */
bool litryn_native_publication_locate_text(void *user, litryn_authored_handle text,
                                           litryn_u64 *token)
{
    const litryn_authored_result *authored = user;
    litryn_authored_locator locator;
    if (!authored || !litryn_authored_result_has_locators(authored) ||
        litryn_authored_locator_from_handle(authored, text, &locator) != LITRYN_OK)
    {
        return false;
    }
    *token = locator.token;
    return true;
}

/* Where each page field of the story's own text was set: the display line holding its text's first
 * byte. One not set (overset) records no line, and its key is in no table. */
static litryn_result place_fields(const litryn_content_realization *text,
                                  const litryn_content_document_context *document,
                                  const litryn_native_presentation *child, litryn_held_text *names,
                                  litryn_vector *out)
{
    if (!child->frame)
    {
        return LITRYN_OK;
    }
    litryn_text_display_view display;
    TRY(litryn_text_display_get(litryn_render_frame_display(child->frame), &display));
    litryn_vector fields;
    TRY(litryn_vector_init(&fields, out->allocator, sizeof(litryn_content_page_field),
                           _Alignof(litryn_content_page_field)));
    litryn_result r = litryn_content_realization_page_fields(text, document, names, &fields);
    const litryn_content_page_field *field = fields.data;
    for (size_t k = 0; r == LITRYN_OK && k < fields.length; ++k)
    {
        const page_field set = {.story = document->story,
                                .line = litryn_native_logical_line(&display, field[k].paragraph,
                                                                   field[k].logical_start),
                                .key = field[k].key};
        r = set.line != SIZE_MAX ? litryn_vector_append(out, &set, 1) : LITRYN_OK;
    }
    litryn_vector_destroy(&fields);
    return r;
}

/* Append a kept story's page fields, as the story it now is, their keys held in `names`. */
static litryn_result fields_add(litryn_vector *all, const litryn_vector *fields, size_t story,
                                litryn_held_text *names)
{
    const size_t first = all->length;
    if (fields->length)
    {
        TRY(litryn_vector_append(all, fields->data, fields->length));
    }
    for (size_t k = first; k < all->length; ++k)
    {
        page_field *field = (page_field *)all->data + k;
        field->story = story;
        const litryn_result held = litryn_held_text_copy(names, field->key, &field->key);
        if (held != LITRYN_OK)
        {
            all->length = first;
            return held;
        }
    }
    return LITRYN_OK;
}

/* Whether each of a display's pages [from, end) that it has is exact. */
static bool exact_between(const litryn_text_display_view *v, size_t from, size_t end)
{
    for (size_t p = from; p < end && p < v->page_count; ++p)
    {
        if (!litryn_text_display_page_exact(v, p))
        {
            return false;
        }
    }
    return true;
}

/* Whether a text that read `reads` is asked for no page: each one it shows is assumed, and the next
 * composition sets it with those found (litryn_native_publication_request.pages_assumed). */
static bool set_again(const litryn_native_publication_request *q, const litryn_vector *reads)
{
    return q->pages_assumed && reads->length;
}

/* Whether a kept result has every page exact that a request wants of it (PUBLISHING "Pending
 * pages"), a text standing at `stand`: it is whole, or the request stops and its pages in the
 * window, before the prefix, asked for and shared are exact. With `q` NULL: whether it is whole. */
static bool covers(const litryn_story_result *kept, const litryn_text_stand *stand,
                   const litryn_native_publication_request *q)
{
    litryn_text_display_view v;
    if (!kept->native.frame ||
        litryn_text_display_get(litryn_render_frame_display(kept->native.frame), &v) != LITRYN_OK)
    {
        return false;
    }
    if (!litryn_text_display_stopped(&v))
    {
        return true;
    }
    bool exact = q && q->exact_pages &&
                 exact_between(&v, litryn_text_stand_before(stand, q->exact_from),
                               litryn_text_stand_before(stand, q->exact_pages)) &&
                 exact_between(&v, 0, litryn_text_stand_before(stand, q->exact_prefix)) &&
                 exact_between(&v, litryn_text_stand_before(stand, q->asked_from),
                               litryn_text_stand_before(stand, q->asked_end));
    const size_t *shared = exact ? q->shared->data : NULL;
    for (size_t i = 0; exact && i < q->shared->length; ++i)
    {
        const size_t own = litryn_text_stand_own(stand, shared[i]).own;
        exact = own >= v.page_count || litryn_text_display_page_exact(&v, own);
    }
    return exact;
}

/* The request's shared pages that a text at `stand` stands on, as the text numbers them. */
static litryn_result shared_own(litryn_allocator a, const litryn_native_publication_request *q,
                                const litryn_text_stand *stand, litryn_vector *own)
{
    TRY(litryn_vector_init(own, a, sizeof(size_t), _Alignof(size_t)));
    const size_t *shared = q->exact_pages ? q->shared->data : NULL;
    for (size_t i = 0; q->exact_pages && i < q->shared->length; ++i)
    {
        const size_t page = litryn_text_stand_own(stand, shared[i]).own;
        if (page != SIZE_MAX)
        {
            TRY(litryn_vector_append(own, &page, 1));
        }
    }
    return LITRYN_OK;
}

/* Adds the pages a text's exact sources need to those every text there is asked for. */
static litryn_result shared_add(litryn_vector *shared, const litryn_text_stand *stand,
                                const litryn_text_display_view *v)
{
    for (size_t p = 0; v->sourced && p < v->page_count; ++p)
    {
        const size_t page =
            v->sourced[p] ? litryn_text_stand_page(stand, (litryn_text_page){p}) : SIZE_MAX;
        bool held = page == SIZE_MAX;
        for (size_t i = 0; !held && i < shared->length; ++i)
        {
            held = ((const size_t *)shared->data)[i] == page;
        }
        if (!held)
        {
            TRY(litryn_vector_append(shared, &page, 1));
        }
    }
    return LITRYN_OK;
}

bool litryn_native_publication_reads_hold(const litryn_semantic_pages *table,
                                          const litryn_vector *reads)
{
    const litryn_semantic_page *read = reads->data;
    for (size_t k = 0; k < reads->length; ++k)
    {
        if (strcmp(litryn_semantic_page_of(table, read[k].label), read[k].page))
        {
            return false;
        }
    }
    return true;
}

/* How many problems a report has room to name. */
#define UNKNOWN_ROOM \
    (sizeof(((litryn_native_publication_report *)NULL)->unknown) / sizeof(litryn_semantic_issue))

/* Lists a call to no command or a problem in the report, once (a style's option left out is met by
 * each story its style reaches), its name held in `names`, which the story's result may not
 * outlive. */
static litryn_result unknown_add(litryn_native_publication_report *report,
                                 litryn_semantic_issue met, litryn_held_text *names)
{
    for (size_t k = 0; k < report->unknown_count && k < UNKNOWN_ROOM; ++k)
    {
        const litryn_semantic_issue *listed = &report->unknown[k];
        if (listed->kind == met.kind && listed->code == met.code &&
            listed->origin.source_entry == met.origin.source_entry &&
            listed->origin.start == met.origin.start)
        {
            return LITRYN_OK;
        }
    }
    if (report->unknown_count < UNKNOWN_ROOM)
    {
        TRY(litryn_held_text_copy(names, met.label, &met.label));
        report->unknown[report->unknown_count] = met;
    }
    ++report->unknown_count;
    return LITRYN_OK;
}

/* Adds what a story's text holds of problems and calls to no command to the report, `moved` since
 * it was evaluated. A `repeated` text meets its own again on each of its pages; those of any other
 * are its alone, so past the report's room they are counted without being read. */
static litryn_result problems_add(litryn_native_publication_report *report,
                                  const litryn_text_sequence *text, bool repeated,
                                  litryn_text_moved moved, litryn_held_text *names)
{
    report->problems += litryn_text_sequence_called(text, LITRYN_TEXT_PROBLEMS);
    const size_t count = litryn_text_sequence_called(text, LITRYN_TEXT_ISSUES);
    litryn_content_cursor at = {0};
    size_t i = 0;
    for (; i < count && (repeated || report->unknown_count < UNKNOWN_ROOM); ++i)
    {
        litryn_semantic_issue met = litryn_document_issue(text, &at, i);
        met.origin = litryn_text_origin_moved(met.origin, moved);
        TRY(unknown_add(report, met, names));
    }
    report->unknown_count += count - i;
    return LITRYN_OK;
}

/* Append a story's reads to `all`, its text `moved` since, their labels and page labels held in
 * `names`. */
static litryn_result reads_add(litryn_vector *all, const litryn_vector *reads,
                               litryn_text_moved moved, litryn_held_text *names)
{
    const size_t first = all->length;
    if (reads->length)
    {
        TRY(litryn_vector_append(all, reads->data, reads->length));
    }
    litryn_semantic_page *added = (litryn_semantic_page *)all->data + first;
    for (size_t k = 0; k < reads->length; ++k)
    {
        added[k].origin = litryn_text_origin_moved(added[k].origin, moved);
        litryn_result held = litryn_held_text_copy(names, added[k].label, &added[k].label);
        if (held == LITRYN_OK)
        {
            held = litryn_held_text_copy(names, added[k].page, &added[k].page);
        }
        if (held != LITRYN_OK)
        {
            all->length = first;
            return held;
        }
    }
    return LITRYN_OK;
}

/* Where each heading of the index the stories read was set: its text owner's presentation names
 * its rank among the story's entries and its first line, and the graph that line's page. In the
 * index's logical order; headings not read, not printed, not placed or with no text are absent. */
static litryn_result place_headings(const litryn_page_answers *answers, void *user,
                                    litryn_vector *out)
{
    const litryn_native_publication *p = user;
    const litryn_semantic_index *index = answers->index;
    const litryn_native_scene_text *texts = p->texts.data;
    size_t first = 0;
    size_t last = SIZE_MAX;
    litryn_semantic_cursor at = litryn_semantic_from(index, 0, 0);
    for (const litryn_semantic_entry *entry; (entry = litryn_semantic_next(&at)) != NULL;)
    {
        const size_t e = at.place;
        const size_t story = entry->story;
        first = story == last ? first : e; /* A story's entries are one stretch. */
        last = story;
        if (entry->kind != LITRYN_SEMANTIC_HEADING || !entry->reading || entry->non_printing ||
            !entry->title[0] || story >= answers->story_count || !texts[story].native ||
            !texts[story].native->frame)
        {
            continue;
        }
        const litryn_native_presentation *owner = texts[story].native;
        const litryn_native_heading *headings = owner->headings.data;
        size_t lo = 0;
        size_t hi = owner->headings.length;
        while (lo < hi)
        {
            const size_t mid = lo + (hi - lo) / 2;
            if (headings[mid].rank < e - first)
            {
                lo = mid + 1;
            }
            else
            {
                hi = mid;
            }
        }
        if (lo == owner->headings.length || headings[lo].rank != e - first ||
            headings[lo].line == SIZE_MAX)
        {
            continue;
        }
        litryn_text_display_view display;
        TRY(litryn_text_display_get(litryn_render_frame_display(owner->frame), &display));
        const size_t line = headings[lo].line;
        if (!display.framed || line >= display.line_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_page_heading placed = {
            .entry = e,
            .story = story,
            .page = litryn_native_line_page(&display, &texts[story].stand, line),
            .level = entry->level};
        if (placed.page >= answers->page_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(litryn_vector_append(out, &placed, 1));
    }
    return LITRYN_OK;
}

/* What the pages answer to the texts repeated on them, once every text owner is composed. */
static litryn_result answers_make(litryn_native_publication *p, const litryn_publishing *publishing,
                                  const litryn_semantic_index *evaluated, litryn_page_answers *out)
{
    return litryn_page_answers_init(out, p->allocator, publishing,
                                    evaluated ? evaluated : litryn_publishing_semantics(publishing),
                                    place_headings, p);
}

/* Replay a retained story's whole accounting, exactly as its capture debited, or decline it. */
static litryn_result story_retained(litryn_native_publication *p,
                                    litryn_native_publication_report *report,
                                    const litryn_story_result *r, bool *admitted)
{
    *admitted = false;
    if (r->peak > p->cap - p->live)
    {
        return LITRYN_OK;
    }
    /* Copies, since a refusal here must leave the running allowances as they were. */
    litryn_document_limits document = report->document_remaining;
    litryn_native_capture_limits capture = report->capture_remaining;
    litryn_evaluated_limits projection = report->projection_remaining;
    if (document_debit(&document, &r->document) != LITRYN_OK ||
        capture_debit(&capture, &projection, &r->input, &r->native, &r->report) != LITRYN_OK)
    {
        return LITRYN_OK;
    }
    report->document_remaining = document;
    report->capture_remaining = capture;
    report->projection_remaining = projection;
    p->live += r->bytes;
    p->peak = p->live > p->peak ? p->live : p->peak;
    *admitted = true;
    return LITRYN_OK;
}

/* One composition of every story (produce), as each story's turn reads it. */
typedef struct production
{
    litryn_native_publication *p;
    const litryn_native_publication_request *q;
    const litryn_publishing_view *graph;
    litryn_native_publication_report *report;
    litryn_story_store *store; /* NULL for none. */
    bool retains;              /* The store keeps results, not plans alone. */
    bool takes;                /* And a capture may take what its story's last one proves. */
    litryn_spelling *id;       /* Of the story whose turn it is. */
    /* What the pages answer the repeated texts, which come after every text owner; NULL until
     * then. */
    litryn_page_answers *answers;
    /* What a story may be taken whole from, in this order: what the composition sets out from, what
     * the same composition of this compile left at another stop, and what the compile's last one to
     * end left; each NULL where what every story reads is another. `same`: what only some read that
     * is as each was made with (litryn_story_state_same). */
    const litryn_story_state *whole[3];
    unsigned same[3];
    litryn_u64 copies; /* The number of its composition of copies (litryn_story_result.counted). */
    /* Of each exact source of a request that stops, where the last text written there begins
     * (size_t); SIZE_MAX for none. */
    const litryn_vector *begins;
} production;

static void whole_states(production *m)
{
    const litryn_story_store *store = m->store;
    const litryn_story_state *const states[3] = {store->basis, store->pending[store->label],
                                                 store->latest};
    for (size_t k = 0; k < 3; ++k)
    {
        m->whole[k] =
            litryn_story_state_same(states[k], m->p->left, &m->same[k]) ? states[k] : NULL;
    }
    m->whole[2] = m->whole[2] == m->whole[1] ? NULL : m->whole[2];
}

/* What the story's capture sets out from: its last result in what the composition does. */
static litryn_story_last story_last(const production *m, size_t i)
{
    const litryn_story_store *store = m->store;
    const litryn_story_entry *e =
        m->takes ? litryn_story_state_find(store->taken, m->id->bytes, i) : NULL;
    return e ? (litryn_story_last){e->result, store->taken->revision, store->settled,
                                   &store->restyled}
             : (litryn_story_last){0};
}

/* Whether the result was captured for this very publication, by an earlier composition of its
 * compile: it is current, and grants what a capture made here would. */
static bool captured_here(const litryn_story_result *r, const litryn_native_publication_request *q)
{
    litryn_evaluated_snapshot v;
    return r->native.frame &&
           litryn_evaluated_get(litryn_render_frame_semantics(r->native.frame), &v) == LITRYN_OK &&
           v.identity.publication == q->publication &&
           v.identity.revision == q->document.revision &&
           v.story_source == q->document.document.source &&
           v.story_authored == q->document.document.authored;
}

static litryn_authored_origin story_written(const litryn_publishing_view *graph, size_t story)
{
    return litryn_publishing_story_at(graph->order, story).definition->declaration;
}

/* Finds where the last text begins that each exact source of a request that stops stands in or, of
 * what was restored, follows (litryn_native_exact_source). */
static litryn_result begins_find(litryn_allocator a, const litryn_native_publication_request *q,
                                 const litryn_publishing_view *graph, litryn_vector *begins)
{
    TRY(litryn_vector_init(begins, a, sizeof(size_t), _Alignof(size_t)));
    for (size_t k = 0; q->exact_pages && k < q->exact_source_count; ++k)
    {
        const litryn_native_exact_source *x = &q->exact_sources[k];
        size_t last = SIZE_MAX;
        for (size_t i = 0; i < graph->single_story_count; ++i)
        {
            const litryn_authored_origin o = story_written(graph, i);
            if (!o.source_entry && o.start < x->at && o.start + o.length > x->from &&
                (last == SIZE_MAX || o.start > last))
            {
                last = o.start;
            }
        }
        TRY(litryn_vector_append(begins, &last, 1));
    }
    return LITRYN_OK;
}

/* The request's exact sources as text owner `story` finds them. Of the texts a source stands in, or
 * that are written before it in what was restored, the last to begin is the one it is written in,
 * as is a text that one stands in. */
static litryn_result sources_own(const production *m, size_t story, litryn_vector *own)
{
    const litryn_native_publication_request *q = m->q;
    TRY(litryn_vector_init(own, m->p->allocator, sizeof(litryn_text_exact_source),
                           _Alignof(litryn_text_exact_source)));
    const litryn_authored_origin written = story_written(m->graph, story);
    const size_t *begins = m->begins->data;
    for (size_t i = 0; i < m->begins->length; ++i)
    {
        const litryn_text_exact_source source = {.at = q->exact_sources[i].at,
                                                 .own = !written.source_entry &&
                                                        begins[i] >= written.start &&
                                                        begins[i] - written.start < written.length};
        TRY(litryn_vector_append(own, &source, 1));
    }
    return LITRYN_OK;
}

/* How far a text now `written` there stands from where it did as `result` was made of it. */
static litryn_text_moved result_moved(const litryn_story_result *result,
                                      litryn_authored_origin written)
{
    return (litryn_text_moved){.entry = written.source_entry,
                               .by = (litryn_i64)written.start - (litryn_i64)result->start};
}

/* Takes the story from a kept result where composing it here gives the same: every input it read is
 * as it was. `left` is what this composition leaves of it. */
static litryn_result story_take(const production *m, size_t i, const litryn_story_key *key,
                                litryn_story_entry *left, bool *taken)
{
    litryn_native_publication *p = m->p;
    litryn_native_publication_report *report = m->report;
    const char *id = m->id->bytes;
    const litryn_story_entry *from = NULL;
    litryn_story_result *kept = NULL;
    size_t state = 0;
    *taken = false;
    for (size_t k = 0; k < 3 && !*taken; ++k)
    {
        from = litryn_story_state_find(m->whole[k], id, i);
        kept = from ? from->result : NULL;
        if (!kept || !litryn_story_result_stands(kept, m->whole[k], p->left, m->same[k], key))
        {
            continue;
        }
        state = k;
        litryn_story_key_follow(&kept->key, key);
        if (litryn_native_publication_reads_hold(&p->pages, &kept->reads) &&
            (set_again(m->q, &kept->reads) || covers(kept, story_stand(p, i), m->q)))
        {
            TRY(story_retained(p, report, kept, taken));
        }
    }
    if (!*taken)
    {
        return LITRYN_OK;
    }
    /* The same stop again keeps what its captures past it continue. */
    litryn_story_result *continued = from->continued;
    if (continued &&
        litryn_story_result_stands(continued, m->whole[state], p->left, m->same[state], key))
    {
        litryn_story_key_follow(&continued->key, key);
    }
    else
    {
        continued = NULL;
    }
    litryn_story_state_keep(p->left, left, kept, continued);
    left->plans = litryn_text_layout_reuse_hold(from->plans);
    report->document = kept->document;
    /* Its counts stand for it; its time was spent in the composition that captured it. */
    report->native = kept->report;
    memset(report->native.cpu_us, 0, sizeof(report->native.cpu_us));
    const litryn_authored_origin written = story_written(m->graph, i);
    const litryn_text_moved moved = result_moved(kept, written);
    litryn_text_layout_report_move(&report->native.layout, moved);
    TRY(report_add(&report->total, &report->native));
    const bool here = captured_here(kept, m->q);
    publication_child owned = {.shared = kept,
                               .plans = here ? NULL : litryn_text_layout_reuse_hold(from->plans),
                               .current = &kept->native,
                               .retained = !here,
                               .first = i,
                               .declaration = written,
                               .written = i,
                               .moved = moved,
                               .page = SIZE_MAX};
    ++kept->references;
    litryn_result r = litryn_held_text_copy(&p->names, id, &owned.id);
    if (r == LITRYN_OK)
    {
        r = reads_add(&p->page_reads, &kept->reads, moved, &p->page_names);
    }
    if (r == LITRYN_OK)
    {
        r = fields_add(&p->fields, &kept->fields, i, &p->page_names);
    }
    /* Its problems are listed as when it was captured, where its source now stands. */
    litryn_evaluated_snapshot text;
    r = r == LITRYN_OK
            ? litryn_evaluated_get(litryn_render_frame_semantics(kept->native.frame), &text)
            : r;
    if (r == LITRYN_OK)
    {
        r = problems_add(report, text.records.chunks, false, moved, &p->names);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_append(&p->children, &owned, 1);
    }
    if (r != LITRYN_OK)
    {
        litryn_text_layout_reuse_destroy(owned.plans);
        litryn_story_result_release(kept);
        return r;
    }
    litryn_native_scene_text *shown = (litryn_native_scene_text *)p->texts.data + i;
    shown->native = &kept->native;
    shown->retained = owned.retained;
    ++report->completed;
    ++report->stories_retained;
    return LITRYN_OK;
}

/* The stopped capture of the same inputs whose layout the story's next one, wanting more pages,
 * goes on with (PUBLISHING "Pending pages"), or NULL. */
static litryn_story_result *story_continued(const production *m, size_t i,
                                            const litryn_story_key *key)
{
    for (size_t k = 3; k-- > 0;)
    {
        const litryn_story_entry *e = litryn_story_state_find(m->whole[k], m->id->bytes, i);
        litryn_story_result *c = e ? e->continued : NULL;
        if (c && c->native.continuation &&
            litryn_story_result_stands(c, m->whole[k], m->p->left, m->same[k], key) &&
            litryn_native_publication_reads_hold(&m->p->pages, &c->reads))
        {
            return c;
        }
    }
    return NULL;
}

/* Evaluates a text and counts what that took. The document is the caller's to destroy, on failure
 * too; `left_out`, how many options of declarations it read as not written, which no key tells. */
static litryn_result text_evaluate(const production *m, const litryn_document_request *request,
                                   bool repeated, litryn_document_report *document,
                                   size_t *left_out)
{
    litryn_native_publication *p = m->p;
    litryn_native_publication_report *report = m->report;
    TRY(litryn_document_evaluate(p->allocator, request, document));
    TRY(report_document(p->caller, &report->document, document));
    TRY(litryn_native_document_refusal(document));
    TRY(m->q->pages == LITRYN_PUBLICATION_REUSE_VERIFY
            ? litryn_native_publication_verify_kept(p->allocator, request, document)
            : LITRYN_OK);
    TRY(document_debit(&report->document_remaining, document));
    TRY(problems_add(report,
                     litryn_text_itemization_chunks(litryn_content_realization_items(
                         litryn_document_realization(document->result))),
                     repeated, (litryn_text_moved){0}, &p->names));
    *left_out = litryn_document_left_out(document->result);
    const size_t unknown = litryn_document_unknown_count(document->result);
    for (size_t u = unknown - *left_out; u < unknown; ++u)
    {
        TRY(unknown_add(report, litryn_document_unknown(document->result, u), &p->names));
    }
    return reads_add(&p->page_reads, &p->story_reads, (litryn_text_moved){0}, &p->page_names);
}

/* An empty result to capture a text into, made with `a`, what it holds charged to the
 * publication. */
static litryn_result result_make(const production *m, litryn_allocator a, size_t story,
                                 litryn_story_result **out)
{
    litryn_story_result *made = NULL;
    TRY(litryn_allocate(a, sizeof(*made), _Alignof(litryn_story_result), (void **)&made));
    memset(made, 0, sizeof(*made));
    made->allocator = a;
    made->references = 1;
    made->charged = m->p;
    made->start = story_written(m->graph, story).start;
    /* In bytes it outlives this publication by. */
    const litryn_allocator own = {made, story_allocate, story_release};
    litryn_held_text_init(&made->page_names, own);
    const litryn_result r = litryn_vector_init(&made->reads, own, sizeof(litryn_semantic_page),
                                               _Alignof(litryn_semantic_page));
    if (r != LITRYN_OK)
    {
        litryn_story_result_release(made);
        return r;
    }
    *out = made;
    return LITRYN_OK;
}

/* What the evaluated text read of the pages, and beside what its key says of its composition's
 * inputs. */
static litryn_result result_read(const production *m, const litryn_document_result *document,
                                 litryn_story_result *made)
{
    const litryn_content_realization *realized = litryn_document_realization(document);
    const litryn_driver_sequence *chunks = litryn_content_realization_chunks(realized);
    const litryn_text_sequence *text =
        litryn_text_itemization_chunks(litryn_content_realization_items(realized));
    made->key.reads |=
        !chunks || litryn_content_reads_every_style(chunks) ? LITRYN_STORY_READS_STYLES : 0;
    TRY(chunks ? litryn_content_styles_read(chunks, &made->key.styles) : LITRYN_OK);
    made->key.reads |= litryn_document_shows_calls(document)
                           ? LITRYN_STORY_READS_FILES | LITRYN_STORY_READS_INDEX
                           : 0;
    made->key.reads |=
        litryn_text_sequence_called(text, LITRYN_TEXT_CALLS) ? LITRYN_STORY_READS_STOPPED : 0;
    return reads_add(&made->reads, &m->p->story_reads, (litryn_text_moved){0}, &made->page_names);
}

/* Counts what a text's capture took, and what of it is kept in a result. */
static litryn_result text_account(const production *m, const litryn_document_result *document,
                                  const litryn_native_presentation *child, capture_input *input)
{
    litryn_native_publication_report *report = m->report;
    litryn_text_itemization_view items;
    TRY(litryn_text_itemization_get(
        litryn_content_realization_items(litryn_document_realization(document)), &items));
    *input = (capture_input){items.paragraph_count, items.item_count, items.mapping_count,
                             items.utf8_length};
    report->native.edge_targets = child->interaction.edge_targets;
    TRY(capture_debit(&report->capture_remaining, &report->projection_remaining, input, child,
                      &report->native));
    return report_add(&report->total, &report->native);
}

/* The capture is the result's: it holds no diagnostic, and none of the report's text, which the
 * report alone owns. The charge stays on this publication's books; the bytes now outlive it. */
static void result_keep(const production *m, litryn_story_result *made,
                        litryn_native_presentation *child, const capture_input *input)
{
    made->native = *child;
    *child = (litryn_native_presentation){0};
    made->document = m->report->document;
    made->document.text = (litryn_held_text){0};
    made->document.diagnostic = NULL;
    made->document.runtime.diagnostic_length = 0;
    made->report = m->report->native;
    made->input = *input;
    made->charged = NULL;
}

/* What the page fields of a text's own words show, kept with its result. */
static litryn_result fields_place(const production *m, const litryn_document_request *request,
                                  const litryn_document_result *document, size_t i,
                                  litryn_native_presentation *child, litryn_story_result *made)
{
    litryn_native_publication *p = m->p;
    const size_t first = p->fields.length;
    TRY(place_fields(litryn_document_realization(document), &request->document, child,
                     &p->page_names, &p->fields));
    if (p->fields.length == first)
    {
        return LITRYN_OK;
    }
    if (!made)
    {
        return LITRYN_OK;
    }
    const litryn_allocator own = {made, story_allocate, story_release};
    TRY(litryn_vector_init(&made->fields, own, sizeof(page_field), _Alignof(page_field)));
    const litryn_vector story_fields = {.data = (page_field *)p->fields.data + first,
                                        .length = p->fields.length - first};
    return fields_add(&made->fields, &story_fields, i, &made->page_names);
}

/* What the text's next evaluation of the same authored lineage may take from this one. */
static litryn_result chunks_keep(const production *m, const litryn_document_result *document,
                                 litryn_story_result *made)
{
    const litryn_authored_result *authored = m->q->document.document.authored;
    made->lineage = m->q->authored_lineage;
    made->chunks = litryn_text_itemization_chunks(
        litryn_content_realization_items(litryn_document_realization(document)));
    litryn_text_sequence_hold(made->chunks);
    return litryn_authored_result_has_locators(authored)
               ? litryn_authored_reuse_share(authored, &made->authored)
               : LITRYN_OK;
}

/* What a text's capture is asked for of its pages: what the request wants of those it stands on, in
 * its own numbers, and its `sources`; none, an empty window, where they all come after the stop or
 * the text is set again. */
static void pages_ask(const litryn_native_publication_request *q, const litryn_text_stand *stand,
                      const litryn_vector *shared, const litryn_vector *sources, bool again,
                      litryn_live_native_policy *policy)
{
    policy->exact_from = 1;
    policy->exact_pages = 1;
    if (again)
    {
        return;
    }
    const size_t stop = litryn_text_stand_before(stand, q->exact_pages);
    if (stop || !q->exact_pages)
    {
        policy->exact_from = litryn_text_stand_before(stand, q->exact_from);
        policy->exact_pages = stop;
    }
    policy->exact_prefix = litryn_text_stand_before(stand, q->exact_prefix);
    policy->asked_from = litryn_text_stand_before(stand, q->asked_from);
    policy->asked_end = litryn_text_stand_before(stand, q->asked_end);
    policy->shared = shared->data;
    policy->shared_count = shared->length;
    policy->exact_sources = sources->data;
    policy->exact_source_count = sources->length;
}

/* Evaluates the story and captures it, taking what still stands of its last result. `left` is what
 * this composition leaves of it (NULL without a store); the key is the result's from here on. */
static litryn_result story_make(const production *m, size_t i, litryn_story_key *key,
                                litryn_story_entry *left)
{
    litryn_native_publication *p = m->p;
    const litryn_native_publication_request *q = m->q;
    const litryn_publishing_view *graph = m->graph;
    litryn_native_publication_report *report = m->report;
    litryn_story_store *store = m->store;
    litryn_native_scene_text *text = (litryn_native_scene_text *)p->texts.data + i;
    const litryn_text_stand *stand = &text->stand;
    const char *id = m->id->bytes;
    litryn_story_result *continuing = m->takes ? story_continued(m, i, key) : NULL;
    /* The story's last result, stopped or whole: every stage reads that one capture (a pending page
     * of it offers nothing). A continued layout reads the presentation its capture read, and the
     * text is evaluated from that one too; where that is of another lineage, from the stopped
     * capture's own, which read what this one does. */
    const litryn_story_last last = continuing ? continuing->continued_from : story_last(m, i);
    const litryn_native_presentation *previous = last.result ? &last.result->native : NULL;
    litryn_story_last text_last = last;
    if (continuing && (!last.result || last.result->lineage != q->authored_lineage))
    {
        text_last = (litryn_story_last){.result = continuing, .settled = LITRYN_STORY_READS_ALL};
    }
    litryn_document_request request = q->document;
    request.document.story = i;
    p->story_reads.length = 0;
    litryn_semantic_pages story_pages = p->pages;
    story_pages.reads = &p->story_reads;
    story_pages.names = &p->page_names;
    request.document.pages = &story_pages;
    request.limits = report->document_remaining;
    /* Paragraphs are recorded for, and taken from, the story's last itemization of this
     * authored lineage; its chunks are the store's, which outlives both. */
    litryn_authored_changes changes;
    litryn_result r = litryn_authored_changes_init(&changes, p->allocator);
    if (m->takes)
    {
        request.text = (litryn_text_reuse){
            .previous = text_last.result && text_last.result->lineage == q->authored_lineage
                            ? text_last.result->chunks
                            : NULL,
            .locate = litryn_native_publication_locate_text,
            .locate_user = (void *)(uintptr_t)request.document.authored,
            .chunks = store->allocator};
        r = r == LITRYN_OK ? litryn_native_publication_take_change(&request, q, graph, i, key,
                                                                   &text_last, &changes)
                           : r;
    }
    else
    {
        /* A view may move to a later publication with its frame: never this one's own
         * counting allocator. */
        request.text.chunks = p->caller;
    }
    litryn_document_report document = {0};
    size_t left_out = 0;
    r = r == LITRYN_OK ? text_evaluate(m, &request, false, &document, &left_out) : r;
    litryn_authored_changes_destroy(&changes);
    /* Retain only what nothing its key names or says it read can change: it read no declaration's
     * option as not written, which no key tells. A stand-in is its bytes: whether a call names a
     * command is the declarations' (the shared key's). */
    litryn_story_result *made = NULL;
    if (r == LITRYN_OK && m->retains && !left_out)
    {
        r = result_make(m, store->allocator, i, &made);
        if (r == LITRYN_OK)
        {
            made->key = *key;
            *key = (litryn_story_key){0};
            r = result_read(m, document.result, made);
        }
    }
    const litryn_allocator child_allocator =
        made ? (litryn_allocator){made, story_allocate, story_release} : p->allocator;
    litryn_paragraph_reuse *plans = NULL;
    if (r == LITRYN_OK && store)
    {
        r = litryn_story_store_plans(store, id, i, q->fonts, &plans);
    }
    litryn_vector shared = {0};
    litryn_vector sources = {0};
    if (r == LITRYN_OK)
    {
        r = shared_own(p->allocator, q, stand, &shared);
    }
    if (r == LITRYN_OK)
    {
        r = sources_own(m, i, &sources);
    }
    litryn_native_presentation child = {0};
    if (r == LITRYN_OK)
    {
        flow_placed placed = {.graph = graph,
                              .story = i,
                              .document = document.result,
                              .authored = request.document.authored,
                              .after = q->anchors && q->anchor_count ? q->anchors : NULL,
                              .marks = q->marks,
                              .held = q->held};
        const bool again = set_again(q, &p->story_reads);
        litryn_live_native_policy policy = {
            .placed = q->held ? litryn_native_publication_flow_placed : NULL,
            .placed_user = &placed,
            .fonts = q->fonts,
            .shaping = q->shaping,
            .hyphenation = q->hyphenation,
            .publishing = request.document.publishing,
            .story = i,
            .stand = stand,
            .semantics = request.document.semantics,
            .direct_story = true,
            .reuse = plans,
            .capture_limits = &report->capture_remaining,
            .reference_search = q->reference_search,
            .work = q->work,
            .ids = q->ids,
            .previous = previous,
            .records_allocator = made ? store->allocator : p->allocator,
            /* Chunks belong to the store or the caller even when the story itself cannot
             * be retained. Only the whole control needs no index to find pending pages. */
            .source_records =
                store || again || q->exact_pages ? request.text.chunks : (litryn_allocator){0},
            .verify_pages = q->pages == LITRYN_PUBLICATION_REUSE_VERIFY,
            .sources_shared = graph->story_count > 1,
            .paragraph_edits_full = q->paragraph_edits_full,
            .continuation = continuing ? continuing->native.continuation : NULL,
            .moved = continuing ? result_moved(continuing, story_written(graph, i))
                                : (litryn_text_moved){0},
            .keep_continuation = made != NULL,
            .queries = q->scene.queries};
        pages_ask(q, stand, &shared, &sources, again, &policy);
        r = litryn_native_presentation_capture(
            child_allocator, document.result, request.document.source, q->syntax,
            request.document.authored, q->publication, &policy, report->projection_remaining,
            &child, &report->native);
        if (r == LITRYN_OK && left)
        {
            left->plans = litryn_text_layout_reuse_hold(plans);
        }
        const litryn_result lent = litryn_story_store_lend(store, id, i, plans);
        r = r == LITRYN_OK ? lent : r;
    }
    litryn_vector_destroy(&shared);
    litryn_vector_destroy(&sources);
    r = r == LITRYN_OK ? fields_place(m, &request, document.result, i, &child, made) : r;
    r = r == LITRYN_OK && made && request.text.locate ? chunks_keep(m, document.result, made) : r;
    capture_input input = {0};
    r = r == LITRYN_OK ? text_account(m, document.result, &child, &input) : r;
    litryn_document_destroy(document.result);
    litryn_document_report_release(&document);
    litryn_text_display_view captured;
    if (r == LITRYN_OK && q->exact_pages && child.frame &&
        litryn_text_display_get(litryn_render_frame_display(child.frame), &captured) == LITRYN_OK)
    {
        r = shared_add(q->shared, stand, &captured);
    }
    publication_child owned = {.shared = made,
                               .first = i,
                               .written = i,
                               .declaration = story_written(graph, i),
                               .page = SIZE_MAX};
    r = r == LITRYN_OK ? litryn_held_text_copy(&p->names, id, &owned.id) : r;
    r = r == LITRYN_OK && !made ? child_own(p, &owned, &child) : r;
    if (r == LITRYN_OK && made && child.continuation && last.styles)
    {
        r = litryn_vector_init(&made->continued_styles, store->allocator, sizeof(size_t),
                               _Alignof(size_t));
        r = r == LITRYN_OK ? litryn_vector_append(&made->continued_styles, last.styles->data,
                                                  last.styles->length)
                           : r;
    }
    owned.current = made ? &made->native : owned.native;
    r = r == LITRYN_OK ? litryn_vector_append(&p->children, &owned, 1) : r;
    if (r != LITRYN_OK)
    {
        /* Charged to its result, or to the publication. */
        litryn_native_presentation_destroy(&child);
        child_own_destroy(p, &owned);
        litryn_story_result_release(made);
        return r;
    }
    text->native = owned.current;
    if (made)
    {
        const bool stopped = child.continuation != NULL;
        result_keep(m, made, &child, &input);
        if (stopped && last.result)
        {
            made->continued_from = last;
            made->continued_from.styles = &made->continued_styles;
            ++last.result->references;
        }
        /* While it is stopped, the story's captures past its stop go on with the layout it kept, or
         * with the one it went on with itself. */
        litryn_story_result *continued = covers(made, stand, NULL)         ? NULL
                                         : made->native.continuation       ? made
                                         : report->native.layout_continued ? continuing
                                                                           : NULL;
        if (continued != made)
        {
            litryn_story_continuation_end(made);
        }
        litryn_story_state_keep(p->left, left, made, continued);
        if (!made->continuing)
        {
            litryn_story_continuation_end(made);
        }
    }
    ++report->completed;
    ++report->stories_captured;
    return LITRYN_OK;
}

/* Composes a copy for the page it stands on, whole: what it asks of the page is recorded, and it
 * reads the document's index only where one of its chunks reads what another edit can change by its
 * name, or it declares none (litryn_content_realization_chunks). */
static litryn_result copy_make(void *user, size_t i, litryn_story_result **out)
{
    const production *m = user;
    litryn_native_publication *p = m->p;
    const litryn_native_publication_request *q = m->q;
    litryn_native_publication_report *report = m->report;
    const litryn_allocator lasting = m->store ? m->store->allocator : p->caller;
    report->story = i;
    litryn_document_report_release(&report->document);
    report->document = (litryn_document_report){0};
    report->native = (litryn_native_report){0};
    if (!document_available(&report->document_remaining) ||
        !capture_available(&report->capture_remaining, &report->projection_remaining))
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_story_result *made = NULL;
    TRY(result_make(m, lasting, i, &made));
    const litryn_allocator own = {made, story_allocate, story_release};
    litryn_document_request request = q->document;
    request.document.story = i;
    p->story_reads.length = 0;
    litryn_semantic_pages pages = p->pages;
    pages.reads = &p->story_reads;
    pages.names = &p->page_names;
    request.document.pages = &pages;
    request.document.answers = m->answers;
    request.limits = report->document_remaining;
    request.text.chunks = lasting;
    litryn_document_report document = {0};
    size_t left_out = 0;
    litryn_result r = litryn_page_asked_init(&made->asked, own);
    m->answers->asked = &made->asked;
    r = r == LITRYN_OK
            ? litryn_vector_init(&made->key.styles, own, sizeof(size_t), _Alignof(size_t))
            : r;
    r = r == LITRYN_OK ? text_evaluate(m, &request, true, &document, &left_out) : r;
    m->answers->asked = NULL;
    if (r == LITRYN_OK)
    {
        const litryn_driver_sequence *chunks =
            litryn_content_realization_chunks(litryn_document_realization(document.result));
        made->key.reads =
            (left_out ? LITRYN_STORY_READS_UNTOLD : 0) |
            (!chunks || litryn_content_reads_index(chunks) ? LITRYN_STORY_READS_INDEX : 0);
        r = result_read(m, document.result, made);
    }
    litryn_native_presentation child = {0};
    if (r == LITRYN_OK)
    {
        const litryn_live_native_policy policy = {.fonts = q->fonts,
                                                  .shaping = q->shaping,
                                                  .hyphenation = q->hyphenation,
                                                  .publishing = request.document.publishing,
                                                  .story = i,
                                                  .stand = story_stand(p, i),
                                                  .semantics = request.document.semantics,
                                                  .direct_story = true,
                                                  .capture_limits = &report->capture_remaining,
                                                  .reference_search = q->reference_search,
                                                  .work = q->work,
                                                  .ids = q->ids,
                                                  .records_allocator = lasting,
                                                  .source_records = lasting,
                                                  .verify_pages =
                                                      q->pages == LITRYN_PUBLICATION_REUSE_VERIFY,
                                                  .sources_shared = m->graph->story_count > 1,
                                                  .paragraph_edits_full = q->paragraph_edits_full,
                                                  .queries = q->scene.queries};
        r = litryn_native_presentation_capture(
            own, document.result, request.document.source, q->syntax, request.document.authored,
            q->publication, &policy, report->projection_remaining, &child, &report->native);
    }
    capture_input input = {0};
    r = r == LITRYN_OK ? text_account(m, document.result, &child, &input) : r;
    litryn_document_destroy(document.result);
    litryn_document_report_release(&document);
    if (r != LITRYN_OK)
    {
        litryn_native_presentation_destroy(&child);
        litryn_story_result_release(made);
        return r;
    }
    result_keep(m, made, &child, &input);
    made->counted = m->copies;
    ++report->stories_captured;
    *out = made;
    return LITRYN_OK;
}

/* Lists what a kept result of a repeated text, `moved` since, read of the pages and holds of
 * problems, as its capture did. */
static litryn_result copy_tell(const production *m, litryn_story_result *result,
                               litryn_text_moved moved)
{
    litryn_native_publication *p = m->p;
    litryn_evaluated_snapshot text;
    TRY(litryn_evaluated_get(litryn_render_frame_semantics(result->native.frame), &text));
    result->counted = m->copies;
    TRY(reads_add(&p->page_reads, &result->reads, moved, &p->page_names));
    return problems_add(m->report, text.records.chunks, true, moved, &p->names);
}

/* Copy `i` shows `result`, NULL for none yet. What a kept result took is counted at the first copy
 * that shows it, as its capture counted it, but for the time, which was spent then. */
static litryn_result copy_show(const production *m, size_t i, litryn_story_result *result,
                               size_t *bytes)
{
    litryn_native_publication *p = m->p;
    litryn_native_publication_report *report = m->report;
    const litryn_publishing_story_view story = litryn_publishing_story_at(m->graph->order, i);
    const litryn_authored_origin written = story.definition->declaration;
    publication_child child = {
        .first = i, .declaration = written, .written = story.written, .page = story.copy.page};
    litryn_spelling_cut(m->id, 0);
    TRY(litryn_publishing_story_id(m->graph->order, i, m->id));
    TRY(litryn_held_text_copy(&p->names, m->id->bytes, &child.id));
    if (!result)
    {
        return litryn_vector_append(&p->children, &child, 1);
    }
    child.moved = result_moved(result, written);
    if (result->counted != m->copies)
    {
        bool admitted = false;
        TRY(story_retained(p, report, result, &admitted));
        litryn_native_report native = result->report;
        memset(native.cpu_us, 0, sizeof(native.cpu_us));
        litryn_text_layout_report_move(&native.layout, child.moved);
        TRY(admitted ? report_add(&report->total, &native) : LITRYN_ERROR_LIMIT);
        TRY(copy_tell(m, result, child.moved));
    }
    if (result->listed != m->copies)
    {
        result->listed = m->copies;
        result->first = i;
        *bytes += result->bytes;
    }
    child.current = &result->native;
    child.retained = !captured_here(result, m->q);
    child.first = result->first;
    litryn_native_scene_text *text = (litryn_native_scene_text *)p->texts.data + i;
    text->native = child.current;
    text->retained = child.retained;
    ++report->completed;
    report->stories_retained += child.retained;
    return litryn_vector_append(&p->children, &child, 1);
}

/* Gives every page its copies of the texts artworks repeat on it, once every text owner is
 * composed. */
static litryn_result copies_produce(production *m)
{
    litryn_native_publication *p = m->p;
    const litryn_publishing_view *graph = m->graph;
    litryn_story_store *store = m->store;
    litryn_u64 serials = 0;
    litryn_copies_request request = {.allocator = store ? store->allocator : p->caller,
                                     .scratch = p->allocator,
                                     .publication = m->q,
                                     .graph = graph,
                                     .texts = p->texts.data,
                                     .pages = &p->pages,
                                     .answers = m->answers,
                                     .now = p->left,
                                     .serials = store ? &store->serials : &serials,
                                     .make = copy_make,
                                     .user = m};
    for (size_t k = 0; m->retains && k < 3; ++k)
    {
        request.from[k] = m->whole[k] ? m->whole[k]->copies : NULL;
        request.left[k] = m->whole[k];
        request.same[k] = m->same[k];
    }
    m->copies = ++*request.serials;
    TRY(litryn_copies_compose(&request, &p->copies));
    litryn_copies_cursor at;
    TRY(litryn_copies_begin(p->copies, &at));
    size_t bytes = 0;
    for (size_t i = graph->single_story_count; i < graph->story_count; ++i)
    {
        litryn_story_result *result;
        TRY(litryn_copies_next(&at, &result) ? copy_show(m, i, result, &bytes)
                                             : LITRYN_ERROR_INVALID_ARGUMENT);
    }
    /* What a text reads of the pages and what is wrong with it is told by the first composed of it
     * where no page shows that one. */
    const litryn_repeated_text *texts = p->copies->texts.data;
    for (size_t k = 0; k < p->copies->texts.length; ++k)
    {
        litryn_story_result *first = texts[k].first;
        if (first && first->listed != m->copies)
        {
            TRY(first->counted != m->copies
                    ? copy_tell(m, first,
                                result_moved(first, graph->stories[texts[k].written].declaration))
                    : LITRYN_OK);
            bytes += first->bytes;
        }
    }
    if (m->retains)
    {
        litryn_story_state_keep_copies(p->left, p->copies, bytes);
    }
    return LITRYN_OK;
}

/* Where each of the graph's stories stands, none of them composed yet. */
static litryn_result texts_make(litryn_native_publication *p, const litryn_publishing *publishing,
                                size_t count)
{
    TRY(litryn_vector_init(&p->texts, p->allocator, sizeof(litryn_native_scene_text),
                           _Alignof(litryn_native_scene_text)));
    TRY(litryn_vector_reserve_exact(&p->texts, count));
    litryn_native_scene_text *texts = p->texts.data;
    for (size_t i = 0; i < count; ++i)
    {
        texts[i] = (litryn_native_scene_text){0};
        TRY(litryn_text_stand_make(p->allocator, publishing, i, &texts[i].stand));
        ++p->texts.length;
    }
    return LITRYN_OK;
}

/* Composes story `i`, or takes it from a kept result. */
static litryn_result story_produce(production *m, size_t i)
{
    litryn_native_publication *p = m->p;
    const litryn_native_publication_request *q = m->q;
    litryn_native_publication_report *report = m->report;
    report->story = i;
    litryn_document_report_release(&report->document);
    report->document = (litryn_document_report){0};
    report->native = (litryn_native_report){0};
    if (!document_available(&report->document_remaining) ||
        !capture_available(&report->capture_remaining, &report->projection_remaining))
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_spelling_cut(m->id, 0);
    TRY(litryn_publishing_story_id(q->document.document.publishing, i, m->id));
    litryn_story_key key = {0};
    litryn_story_entry *left = NULL;
    bool taken = false;
    litryn_result r = m->store ? litryn_story_state_add(p->left, m->id->bytes, &left) : LITRYN_OK;
    if (r == LITRYN_OK && m->retains)
    {
        r = litryn_native_publication_story_key(q, m->graph, i, story_stand(p, i),
                                                m->store->allocator, &key);
    }
    if (r == LITRYN_OK && m->retains)
    {
        r = story_take(m, i, &key, left, &taken);
    }
    if (r == LITRYN_OK && !taken)
    {
        r = story_make(m, i, &key, left);
    }
    litryn_story_key_destroy(&key);
    return r;
}

litryn_result litryn_native_label_digits(void *digits, const litryn_label_question *question)
{
    const litryn_native_digits *d = digits;
    litryn_typesetting_harfbuzz_context shaping = {.allocator = d->allocator, .cache = d->shaping};
    litryn_prose_face_reader faces = {litryn_font_opentype_face_margins, d->fonts};
    const litryn_typesetting_digits_request q = {.allocator = d->allocator,
                                                 .resolve_font = litryn_font_opentype_resolve,
                                                 .font_user = d->fonts,
                                                 .shape = litryn_typesetting_harfbuzz_shape,
                                                 .shape_user = &shaping,
                                                 .script_glyphs =
                                                     litryn_font_opentype_script_glyphs,
                                                 .script_glyphs_user = d->fonts,
                                                 .hang = litryn_prose_digits_hang,
                                                 .hang_user = &faces};
    return litryn_typesetting_digits_own(&q, question);
}

static litryn_result produce(litryn_native_publication *p,
                             const litryn_native_publication_request *q,
                             const litryn_publishing_view *graph,
                             litryn_native_publication_report *report)
{
    TRY(litryn_vector_init(&p->children, p->allocator, sizeof(publication_child),
                           _Alignof(publication_child)));
    TRY(litryn_vector_reserve(&p->children, graph->story_count));
    const litryn_source_text *text = NULL;
    TRY(litryn_source_text_of(q->document.document.source, q->document.revision, &text));
    if (text->length != q->document.source_length ||
        (q->pages == LITRYN_PUBLICATION_REUSE_VERIFY &&
         !litryn_source_text_is(q->document.document.source, text)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    p->source = litryn_source_text_hold(text);
    TRY(litryn_evaluated_setup(q->document.document.publishing, q->document.document.authored,
                               &p->setup));
    p->request = *q;
    p->request.document.document.publishing = NULL;
    /* The caller's, read only while this produces. */
    p->request.stories = NULL;
    p->request.marks = NULL;
    p->digits = (litryn_native_digits){p->allocator, q->fonts, q->shaping};
    p->request.document.document.digits_user =
        q->document.document.digits == litryn_native_label_digits
            ? &p->digits
            : q->document.document.digits_user;
    TRY(litryn_vector_init(&p->page_table, p->allocator, sizeof(litryn_semantic_page),
                           _Alignof(litryn_semantic_page)));
    TRY(litryn_vector_init(&p->page_reads, p->allocator, sizeof(litryn_semantic_page),
                           _Alignof(litryn_semantic_page)));
    TRY(litryn_vector_init(&p->story_reads, p->allocator, sizeof(litryn_semantic_page),
                           _Alignof(litryn_semantic_page)));
    TRY(litryn_vector_init(&p->fields, p->allocator, sizeof(page_field), _Alignof(page_field)));
    litryn_held_text_init(&p->page_names, p->allocator);
    {
        const litryn_semantic_pages *given = q->document.document.pages;
        if (given && given->count)
        {
            litryn_vector given_rows = {.data = (void *)(uintptr_t)given->items,
                                        .length = given->count};
            TRY(reads_add(&p->page_table, &given_rows, (litryn_text_moved){0}, &p->page_names));
        }
        /* Without a table every page reference reads the first pass's assumption. */
        p->pages = (litryn_semantic_pages){.items = p->page_table.data,
                                           .count = p->page_table.length,
                                           .placed = given && given->placed,
                                           .names = &p->page_names};
        p->request.document.document.pages = &p->pages;
    }
    TRY(texts_make(p, q->document.document.publishing, graph->story_count));
    litryn_story_store *store = q->reference_search ? NULL : q->stories;
    /* Where a total bounds the document's calls, each text is made again in order: one kept would
     * not say what it leaves to the calls of those after it. */
    const bool keeps = store && store->limit &&
                       (litryn_document_totals_unlimited(&q->document.limits) ||
                        !litryn_publishing_makes_text(q->document.document.publishing));
    litryn_spelling id;
    litryn_spelling_init(&id, p->allocator);
    production m = {.p = p,
                    .q = q,
                    .graph = graph,
                    .report = report,
                    .store = store,
                    .retains = keeps,
                    .takes = keeps && q->pages != LITRYN_PUBLICATION_REUSE_OFF,
                    .id = &id};
    if (store)
    {
        TRY(litryn_story_store_open(q, graph, &p->left)); /* The spelling holds nothing yet. */
        whole_states(&m);
    }
    litryn_vector begins = {0};
    litryn_result produced = begins_find(p->allocator, q, graph, &begins);
    m.begins = &begins;
    for (size_t i = 0; produced == LITRYN_OK && i < graph->single_story_count; ++i)
    {
        produced = story_produce(&m, i);
    }
    if (produced == LITRYN_OK && graph->copy_count)
    {
        litryn_page_answers answers;
        produced = answers_make(p, q->document.document.publishing, q->document.document.semantics,
                                &answers);
        m.answers = &answers;
        produced = produced == LITRYN_OK ? copies_produce(&m) : produced;
        litryn_page_answers_destroy(&answers);
    }
    litryn_vector_destroy(&begins);
    litryn_spelling_destroy(&id);
    TRY(produced);
    /* Completed children do not make the aggregate publication ready. Resource,
     * geometry and inspection assembly failures belong to this scene stage. */
    report->native.phase = LITRYN_NATIVE_INSPECTION;
    /* An effect paint refuses (its pixels once text is set, content only paint sees) is located
     * at its option, as layout's refusals are. */
    litryn_native_scene_refusal refusal = {0};
    litryn_native_scene_effects effects = q->effects;
    effects.refusal = &refusal;
    effects.fonts = q->fonts;
    const litryn_native_scene_text *texts = p->texts.data;
    const litryn_result made = litryn_native_scene_create(
        p->allocator, q->document.document.source, q->document.document.authored,
        q->document.document.publishing, q->publication, texts, graph->story_count, q->resources,
        q->resource_count, q->scene, &effects, &p->scene);
    if (made != LITRYN_OK && refusal.hint != LITRYN_PUBLISHING_HINT_NONE)
    {
        report->native.hint = refusal.hint;
        report->native.origin = refusal.origin;
        report->native.has_origin = refusal.origin.length != 0;
    }
    TRY(made);
    if (q->work)
    {
        litryn_native_scene_view scene;
        TRY(litryn_native_scene_get(p->scene, &scene));
        litryn_stage_count_add(&q->work->stage[LITRYN_STAGE_SCENE], &scene.counted);
        litryn_native_edit_view index = {0};
        TRY(scene.interaction ? litryn_native_edit_get(scene.interaction, &index) : LITRYN_OK);
        q->work->checked_cells = litryn_stage_sum(q->work->checked_cells, index.checked_cells);
    }
    /* The scene's index, built from every story's cells, answers queries from here on; a story
     * keeps only its descriptors, which stop lookups and the next scene read. */
    for (size_t i = 0; i < graph->story_count; ++i)
    {
        if (texts[i].native)
        {
            litryn_native_edit_release_queries(texts[i].native->interaction.geometry);
        }
    }

    /* A call to no command, one in error and an option left out are its texts' to tell: no index
     * lists them. */
    const litryn_semantic_index *meaning = q->document.document.semantics;
    meaning = meaning ? meaning : litryn_publishing_semantics(q->document.document.publishing);
    litryn_native_scene_problem(p->scene, litryn_semantic_issue_count(meaning) ||
                                              report->problems || report->unknown_count);
    if (store)
    {
        litryn_story_store_close(store, p->left);
        p->left = NULL;
    }
    return LITRYN_OK;
}

litryn_document_semantics *litryn_native_publication_semantics_shared(litryn_native_publication *p)
{
    return p ? p->semantics : NULL;
}

const litryn_semantic_index *litryn_native_publication_semantics(const litryn_native_publication *p)
{
    return p ? litryn_document_semantics_index(p->semantics) : NULL;
}

/* One table row: its key and its page label, each held whole in `names`. */
static litryn_result table_set(litryn_vector *out, litryn_held_text *names, const char *key,
                               const char *page)
{
    litryn_semantic_page set = {0};
    TRY(litryn_held_text_copy(names, key, &set.label));
    TRY(litryn_held_text_copy(names, page, &set.page));
    return litryn_vector_append(out, &set, 1);
}

void litryn_native_publication_text_places(const litryn_native_publication *p,
                                           const litryn_publishing_text_place **items,
                                           size_t *count)
{
    litryn_native_scene_text_places(p ? p->scene : NULL, items, count);
}

void litryn_native_publication_anchor_wraps(const litryn_native_publication *p,
                                            const litryn_publishing_anchor_wrap **items,
                                            size_t *count)
{
    litryn_native_scene_anchor_wraps(p ? p->scene : NULL, items, count);
}

bool litryn_native_publication_text_places_held(const litryn_native_publication *p,
                                                const litryn_publishing_view *graph)
{
    const litryn_publishing_text_place *items = NULL;
    size_t count = 0;
    litryn_native_publication_text_places(p, &items, &count);
    return count == graph->place_count &&
           litryn_publishing_text_places_equal(items, graph->places, count);
}

void litryn_native_publication_page_reads(const litryn_native_publication *p,
                                          const litryn_semantic_page **items, size_t *count)
{
    *items = p ? p->page_reads.data : NULL;
    *count = p ? p->page_reads.length : 0;
}

litryn_result litryn_native_publication_stand_ins(const litryn_native_publication *p,
                                                  litryn_vector *out)
{
    const publication_child *children = p ? p->children.data : NULL;
    for (size_t i = 0; p && i < p->children.length; ++i)
    {
        const litryn_vector *stood = children[i].current ? &children[i].current->stand_ins : NULL;
        const size_t first = out->length;
        if (stood && stood->length)
        {
            const litryn_result r = litryn_vector_append(out, stood->data, stood->length);
            if (r != LITRYN_OK)
            {
                return r;
            }
        }
        /* A retained story's, where its source has moved to; its marks, on the publication's
         * pages. */
        const litryn_text_stand *stand = story_stand(p, i);
        litryn_publishing_problem *added = (litryn_publishing_problem *)out->data + first;
        for (size_t k = 0; k < out->length - first; ++k)
        {
            added[k].origin = litryn_text_origin_moved(added[k].origin, children[i].moved);
            if (added[k].marked)
            {
                added[k].mark_page =
                    litryn_text_stand_page(stand, (litryn_text_page){added[k].mark_page});
                added[k].mark_frame =
                    litryn_text_stand_frame(stand, (litryn_text_frame){added[k].mark_frame});
            }
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_native_publication_written(const litryn_native_publication *p,
                                                litryn_vector *out)
{
    const publication_child *children = p ? p->children.data : NULL;
    for (size_t i = 0; p && i < p->children.length; ++i)
    {
        litryn_evaluated_snapshot text;
        if (!children[i].current)
        {
            continue; /* Not composed yet. */
        }
        TRY(litryn_evaluated_get(litryn_render_frame_semantics(children[i].current->frame), &text));
        const litryn_text_sequence *chunks = text.records.chunks;
        const size_t count = litryn_text_sequence_called(chunks, LITRYN_TEXT_PROBLEMS);
        litryn_content_cursor at = {0};
        for (size_t k = 0; k < count; ++k)
        {
            const size_t number = litryn_content_problem_at(chunks, &at, k);
            const litryn_authored_origin whole = litryn_text_origin_moved(
                litryn_content_call_at(chunks, &at, number).whole, children[i].moved);
            TRY(litryn_vector_append(out, &whole, 1));
        }
    }
    return LITRYN_OK;
}

/* The label of the page that a line of a text standing at `stand` is set on; NULL for none, as one
 * that is overset has none. */
static const char *line_label(const litryn_publishing_view *graph,
                              const litryn_text_display_view *display,
                              const litryn_text_stand *stand, size_t line)
{
    const size_t page = display->framed && line < display->line_count
                            ? litryn_native_line_page(display, stand, line)
                            : SIZE_MAX;
    return page < graph->page_count ? litryn_publishing_page_at(graph->order, page).label : NULL;
}

litryn_result litryn_native_publication_page_table(const litryn_native_publication *p,
                                                   const litryn_publishing *publishing,
                                                   const litryn_publishing_view *graph,
                                                   const litryn_semantic_index *index,
                                                   litryn_vector *out, litryn_held_text *names)
{
    if (!p || !graph || !out || !names)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    out->length = 0;
    const litryn_native_scene_text *texts = p->texts.data;
    const size_t stories =
        graph->single_story_count < p->texts.length ? graph->single_story_count : p->texts.length;
    for (size_t i = 0; i < stories; ++i)
    {
        const litryn_native_presentation *owner = texts[i].native;
        if (!owner || !owner->frame)
        {
            continue;
        }
        litryn_text_display_view display;
        TRY(litryn_text_display_get(litryn_render_frame_display(owner->frame), &display));
        const litryn_native_label *labels = owner->labels.data;
        for (size_t k = 0; k < owner->labels.length; ++k)
        {
            const char *page = line_label(graph, &display, &texts[i].stand, labels[k].line);
            if (page)
            {
                /* A label set twice reads its first row (litryn_semantic_pages_order). */
                TRY(table_set(out, names, labels[k].label, page));
            }
        }
    }
    /* Every placed heading's, table's and figure's page, by what names its entry in the index its
     * text read (litryn_semantic_page_entry): what contents page numbers read. */
    size_t cursor[3] = {0}; /* Where each kind's search of a story's placed ones goes on. */
    size_t first = 0;
    size_t last = SIZE_MAX;
    litryn_semantic_cursor entries = litryn_semantic_from(index, 0, 0);
    for (const litryn_semantic_entry *entry; (entry = litryn_semantic_next(&entries)) != NULL;)
    {
        const size_t e = entries.place;
        const size_t story = entry->story;
        if (story != last)
        {
            first = e;
            cursor[0] = cursor[1] = cursor[2] = 0;
        }
        last = story;
        const bool table = entry->kind == LITRYN_SEMANTIC_TABLE;
        const bool figure = entry->kind == LITRYN_SEMANTIC_FIGURE;
        if ((entry->kind != LITRYN_SEMANTIC_HEADING && !table && !figure) || story >= stories ||
            !texts[story].native || !texts[story].native->frame)
        {
            continue;
        }
        const litryn_native_presentation *owner = texts[story].native;
        const litryn_vector *placed = table    ? &owner->placed_tables
                                      : figure ? &owner->placed_figures
                                               : &owner->headings;
        const litryn_native_heading *headings = placed->data;
        /* Placed in their entries' order, each found where the last one's search stopped: one
         * pass over them for the story, from the start again only past the end. */
        size_t *from = &cursor[table ? 1 : figure ? 2 : 0];
        size_t at = placed->length;
        for (size_t n = 0; n < placed->length; ++n)
        {
            const size_t i = (*from + n) % placed->length;
            if (headings[i].rank == e - first)
            {
                at = i;
                break;
            }
        }
        if (at == placed->length || headings[at].line == SIZE_MAX)
        {
            continue;
        }
        *from = at + 1;
        litryn_text_display_view display;
        TRY(litryn_text_display_get(litryn_render_frame_display(owner->frame), &display));
        const char *page = line_label(graph, &display, &texts[story].stand, headings[at].line);
        if (page)
        {
            char key[LITRYN_SEMANTIC_PAGE_ENTRY_BYTES];
            litryn_semantic_page_entry(entry, key);
            TRY(table_set(out, names, key, page));
        }
    }
    /* Each page, frame, story and paginate a reference read (LANGUAGE §12): a page's own
     * label, a frame's page's, and the page of a story's first placed line. */
    const litryn_semantic_page *reads = p->page_reads.data;
    for (size_t k = 0; publishing && k < p->page_reads.length; ++k)
    {
        const char *id = reads[k].label;
        /* A field's key is set below; an id set above reads that row first. */
        const bool known = id[0] == '#' || id[0] == '@';
        size_t row = 0;
        const litryn_publishing_element kind =
            known ? LITRYN_PUBLISHING_ELEMENT_NONE
                  : litryn_publishing_element_find(publishing, id, &row);
        size_t page = SIZE_MAX;
        if (kind == LITRYN_PUBLISHING_ELEMENT_PAGE)
        {
            page = row;
        }
        else if (kind == LITRYN_PUBLISHING_ELEMENT_FRAME && row < graph->frame_count)
        {
            page = litryn_publishing_frame_at(graph->order, row).page;
        }
        else if (kind == LITRYN_PUBLISHING_ELEMENT_STORY && row < stories && texts[row].native &&
                 texts[row].native->frame)
        {
            litryn_text_display_view display;
            TRY(litryn_text_display_get(litryn_render_frame_display(texts[row].native->frame),
                                        &display));
            page = display.framed && display.line_count
                       ? litryn_native_line_page(&display, &texts[row].stand, 0)
                       : SIZE_MAX;
        }
        if (page < graph->page_count)
        {
            TRY(table_set(out, names, id, litryn_publishing_page_at(graph->order, page).label));
        }
    }
    /* Each page field's own page, and the last page's label. */
    const page_field *fields = p->fields.data;
    for (size_t k = 0; k < p->fields.length; ++k)
    {
        const litryn_native_scene_text *text =
            fields[k].story < p->texts.length ? &texts[fields[k].story] : NULL;
        if (!text || !text->native || !text->native->frame)
        {
            continue;
        }
        litryn_text_display_view display;
        TRY(litryn_text_display_get(litryn_render_frame_display(text->native->frame), &display));
        const char *page = line_label(graph, &display, &text->stand, fields[k].line);
        if (page)
        {
            TRY(table_set(out, names, fields[k].key, page));
        }
    }
    if (graph->page_count)
    {
        TRY(table_set(out, names, LITRYN_SEMANTIC_PAGE_COUNT,
                      litryn_publishing_page_at(graph->order, graph->page_count - 1).label));
    }
    /* By label, each once, its first row kept: every reader finds a row in logarithmic time. */
    size_t kept = 0;
    litryn_semantic_pages_order(out->data, out->length, &kept);
    out->length = kept;
    return LITRYN_OK;
}

bool litryn_native_publication_story_retained(const litryn_native_publication *p, size_t story)
{
    return p && story < p->children.length &&
           ((const publication_child *)p->children.data)[story].retained;
}

litryn_result litryn_native_publication_story_current(litryn_native_publication *p,
                                                      const litryn_publishing *publishing,
                                                      size_t story)
{
    if (!p || !publishing || story >= p->children.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    publication_child *c = (publication_child *)p->children.data + story;
    if (!c->retained)
    {
        return LITRYN_OK;
    }
    /* Recapture just what this story painted. The retained display can have more exact pages
     * than requested, or pending pages where a complete capture would add ink and edit stops.
     * Its frame is held through the scene's independent equality check below. */
    litryn_text_display_view shown;
    TRY(litryn_text_display_get(litryn_render_frame_display(c->current->frame), &shown));
    const litryn_native_publication_request *q = &p->request;
    litryn_document_request request = q->document;
    request.document.publishing = publishing;
    request.document.story = story;
    request.text.chunks = p->caller; /* As for each story's evaluation. */
    litryn_page_answers answers;
    litryn_result r = answers_make(p, publishing, request.document.semantics, &answers);
    request.document.answers = &answers;
    litryn_document_report document = {0};
    r = r == LITRYN_OK ? litryn_document_evaluate(p->allocator, &request, &document) : r;
    if (r == LITRYN_OK)
    {
        r = litryn_native_document_refusal(&document);
    }
    litryn_native_presentation child = {0};
    litryn_paragraph_reuse *plans = NULL;
    if (r == LITRYN_OK && c->plans)
    {
        /* Its lines are chosen: they are found among the plans they were made with. */
        r = litryn_text_layout_reuse_branch(c->plans, &plans);
    }
    if (r == LITRYN_OK)
    {
        litryn_native_report native = {0};
        const litryn_live_native_policy policy = {
            .fonts = q->fonts,
            .shaping = q->shaping,
            .hyphenation = q->hyphenation,
            .publishing = request.document.publishing,
            .story = story,
            .stand = story_stand(p, story),
            .semantics = request.document.semantics,
            .exact_pages = litryn_text_display_stopped(&shown) ? shown.exact_pages : 0,
            .exact_given = litryn_text_display_stopped(&shown),
            .exact_pending = shown.pending,
            .source_records = request.text.chunks,
            .direct_story = true,
            .reuse = plans,
            .capture_limits = &q->capture,
            .work = q->work,
            .ids = q->ids,
            .queries = q->scene.queries};
        r = litryn_native_presentation_capture(
            p->allocator, document.result, request.document.source, q->syntax,
            request.document.authored, q->publication, &policy, q->projection, &child, &native);
    }
    litryn_text_layout_reuse_destroy(plans);
    litryn_document_destroy(document.result);
    litryn_document_report_release(&document);
    litryn_page_answers_destroy(&answers);
    if (r == LITRYN_OK)
    {
        /* The scene proves this is the display it already painted, before it reads it. */
        r = child_own(p, c, &child);
        r = r == LITRYN_OK
                ? litryn_native_scene_replace_child(p->scene, request.document.source,
                                                    request.document.authored,
                                                    request.document.publishing, story, c->native)
                : r;
    }
    if (r != LITRYN_OK)
    {
        litryn_native_presentation_destroy(&child);
        child_own_destroy(p, c);
        return r == LITRYN_ERROR_OUT_OF_MEMORY && p->limited ? LITRYN_ERROR_LIMIT : r;
    }
    c->current = c->native;
    c->first = story;
    c->retained = false;
    c->moved = (litryn_text_moved){0};
    litryn_text_layout_reuse_destroy(c->plans);
    c->plans = NULL;
    return LITRYN_OK;
}

size_t litryn_native_publication_story_page(const litryn_native_publication *p, size_t story)
{
    return p && story < p->children.length
               ? ((const publication_child *)p->children.data)[story].page
               : SIZE_MAX;
}

bool litryn_native_publication_story_holds(const litryn_native_publication *p, size_t story,
                                           size_t position)
{
    if (!p || story >= p->children.length)
    {
        return false;
    }
    const publication_child *c = (const publication_child *)p->children.data + story;
    return c->declaration.source_entry == 0 && position >= c->declaration.start &&
           position - c->declaration.start <= c->declaration.length;
}

bool litryn_native_publication_awaits(const litryn_native_publication *p, size_t position)
{
    const publication_child *c = p ? p->children.data : NULL;
    for (size_t i = 0; p && i < p->children.length; ++i)
    {
        if (!c[i].current && litryn_native_publication_story_holds(p, i, position))
        {
            return true;
        }
    }
    return false;
}

bool litryn_native_publication_stories_alike(const litryn_native_publication *p, size_t a, size_t b)
{
    if (!p || a >= p->children.length || b >= p->children.length)
    {
        return false;
    }
    const publication_child *children = p->children.data;
    return children[a].written == children[b].written;
}

litryn_text_moved litryn_native_publication_story_moved(const litryn_native_publication *p,
                                                        size_t story)
{
    return p && story < p->children.length
               ? ((const publication_child *)p->children.data)[story].moved
               : (litryn_text_moved){0};
}

litryn_result litryn_native_publication_create(litryn_allocator a,
                                               const litryn_native_publication_request *q,
                                               litryn_native_publication **out,
                                               litryn_native_publication_report *report)
{
    if (!q || !out || !report || !litryn_allocator_is_valid(a) || !q->syntax || !q->fonts ||
        !q->publication || !q->document.document.publishing)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_view graph;
    TRY(litryn_publishing_get(q->document.document.publishing, &graph));
    *report = (litryn_native_publication_report){.document_remaining = q->document.limits,
                                                 .projection_remaining = q->projection,
                                                 .capture_remaining = q->capture};
    if (q->storage_bytes < sizeof(litryn_native_publication))
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_native_publication *p = NULL;
    TRY(litryn_allocate(a, sizeof(*p), _Alignof(litryn_native_publication), (void **)&p));
    *p = (litryn_native_publication){.caller = a,
                                     .allocator = {p, allocate, release},
                                     .live = sizeof(*p),
                                     .peak = sizeof(*p),
                                     .cap = q->storage_bytes,
                                     .semantics = litryn_document_semantics_retain(q->semantics)};
    litryn_held_text_init(&p->names, p->allocator);
    litryn_result r = produce(p, q, &graph, report);
    report->live_bytes = p->live;
    report->peak_bytes = p->peak;
    if (r != LITRYN_OK)
    {
        if (r == LITRYN_ERROR_OUT_OF_MEMORY && p->limited)
        {
            r = LITRYN_ERROR_LIMIT;
        }
        litryn_native_publication_destroy(p);
        return r;
    }
    *out = p;
    return LITRYN_OK;
}

const litryn_native_scene *litryn_native_publication_scene(const litryn_native_publication *p)
{
    return p ? p->scene : NULL;
}

litryn_result litryn_native_publication_source(const litryn_native_publication *p,
                                               const unsigned char **bytes, size_t *length)
{
    if (!p || !bytes || !length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *bytes = p->source->bytes;
    *length = p->source->length;
    return LITRYN_OK;
}
