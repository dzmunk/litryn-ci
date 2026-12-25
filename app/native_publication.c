#include "native_publication.h"
#include "authored_reuse.h"
#include "native_publication_internal.h"
#include "paragraph_optimizer.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* A `\\page-number` in a text owner's own text: its read's key and the local display line its
 * value was set on, whose frame gives its page (LANGUAGE §12). */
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
        litryn_native_presentation_destroy(&children[i].native);
        litryn_story_result_release(children[i].shared);
        litryn_text_layout_reuse_destroy(children[i].plans);
    }
    litryn_vector_destroy(&p->children);
    litryn_source_text_drop(p->source);
    litryn_vector_destroy(&p->html);
    litryn_native_publication_pieces_release(&p->pieces, &p->piece_units, &p->held);
    litryn_vector_destroy(&p->piece_layout);
    litryn_vector_destroy(&p->packet_units);
    litryn_native_publication_segments_release(&p->segments);
    litryn_vector_destroy(&p->owners);
    litryn_vector_destroy(&p->retained);
    litryn_vector_destroy(&p->placed);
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

static litryn_result debit64(litryn_u64 *remaining, litryn_u64 used)
{
    if (used > *remaining)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *remaining -= used;
    return LITRYN_OK;
}

static litryn_result flow_debit(litryn_content_realize_limits *l, const litryn_flow_budget *w)
{
    TRY(debit(&l->visits, w->visits));
    TRY(debit(&l->inspected_bytes, w->bytes));
    TRY(debit(&l->records, w->records));
    TRY(debit(&l->logical_bytes, w->logical));
    TRY(debit(&l->persistent_empty, w->persistent_empty));
    return LITRYN_OK;
}

static bool document_available(const litryn_document_limits *l)
{
    return l->calls && l->storage_bytes && l->payload_bytes && l->table_entries &&
           l->instructions && l->native_operations && l->registry_visits && l->registry_bytes &&
           l->binding_visits && l->binding_bytes && l->graph_nodes && l->graph_edges &&
           l->graph_bytes && l->flow.visits && l->flow.inspected_bytes && l->flow.records &&
           l->flow.logical_bytes && l->flow.persistent_empty && l->flow.depth &&
           l->flow.storage_bytes;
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
    if (r->outcome != LITRYN_DOCUMENT_SETUP && r->outcome != LITRYN_DOCUMENT_CALL)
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

static litryn_result document_debit(litryn_document_limits *l, const litryn_document_report *r,
                                    size_t calls)
{
    const litryn_document_work *w = &r->work;
    TRY(debit(&l->calls, calls));
#define DEBIT(field) TRY(debit(&l->field, w->field))
    DEBIT(payload_bytes);
    DEBIT(table_entries);
    DEBIT(registry_visits);
    DEBIT(registry_bytes);
    DEBIT(binding_visits);
    DEBIT(binding_bytes);
    DEBIT(graph_nodes);
    DEBIT(graph_edges);
    DEBIT(graph_bytes);
#undef DEBIT
    TRY(debit64(&l->instructions, w->instructions));
    TRY(debit64(&l->native_operations, w->native_operations));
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
    litryn_native_edit_view edit;
    TRY(litryn_text_display_get(litryn_render_frame_display(p->frame), &d));
    TRY(litryn_native_edit_get(p->interaction.geometry, &edit));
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
    TRY(debit(&l->targets.gap_targets, p->edits.gap_targets));
    TRY(debit(&l->targets.blank_targets, p->edits.blank_targets));
    TRY(debit(&l->gaps.gaps, p->edits.gap_targets));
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
    for (size_t i = 0; i < b->tolerance_origin_count &&
                       a->tolerance_origin_count < LITRYN_COMPOSITION_DIAGNOSTIC_LINES;
         ++i)
    {
        a->tolerance_origins[a->tolerance_origin_count++] = b->tolerance_origins[i];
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

/* What changed is asked of the text's Content alone where the story's settings are what they were:
 * whatever else changed, elsewhere, is in the numbers and pages its chunks read by name. Where they
 * are not, as when an edit writes the first use of a value, it is asked of the whole document, and
 * stated when all of it lies in this text: then every setting the rest of the text reads stands.
 * None is stated for a text whose page has turned to the other side, which its alignment reads,
 * nor where a record gives a spot ink's name another fallback
 * (litryn_publishing_view.spots_disputed), now or when the last was made: which of them stands in
 * for a problem then, text the change does not name may decide. */
litryn_result litryn_native_publication_take_change(
    litryn_document_request *request, const litryn_native_publication_request *q,
    const litryn_publishing_view *graph, size_t story, const litryn_story_key *key,
    const litryn_story_result *last, litryn_u64 revision, litryn_authored_changes *changes)
{
    request->change = (litryn_story_change){0};
    request->last = NULL;
    const litryn_evaluated_view *view =
        last && last->native.frame ? litryn_render_frame_semantics(last->native.frame) : NULL;
    const litryn_authored_result *now = q->document.document.authored;
    const litryn_authored_handle text = graph->stories[story].body;
    if (!view || !last->authored || last->lineage != q->authored_lineage ||
        q->paragraph_edits_full || key->disputed || last->key.disputed ||
        graph->stories[story].instance || last->key.side != key->side ||
        !litryn_authored_handle_is_valid(text))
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
    const bool same = settings_same(&last->key, was.text_start - last->start, length, key, body);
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
    if (!changes->stated || (count && (touched[0].start < was.text_start ||
                                       touched[count - 1].end > was.text_start + length)))
    {
        return LITRYN_OK;
    }
    request->change =
        (litryn_story_change){.stated = true,
                              .numbered = q->document.document.semantic_last &&
                                          revision == q->document.document.semantic_revision,
                              .touched = touched,
                              .touched_count = count};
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

/* The page a repeated text's story is set on; SIZE_MAX for a source story. */
static size_t story_page(const litryn_publishing_view *graph, size_t story)
{
    const size_t instance = graph->stories[story].instance;
    return instance && instance <= graph->instance_count ? graph->instances[instance - 1].page
                                                         : SIZE_MAX;
}

/* The records of a capture whose layout continued the stopped capture `was` (PUBLISHING "Pending
 * pages") are stated as that capture's: the pages and lines it made exact are this capture's own,
 * built from the same geometry on the same revision, so their regions, cells and draws are its
 * and its publication's units stand for them. Its own proofs, against the capture `was` read,
 * name no unit of that publication: none is stated where the displays differ in shape. */
static litryn_result continued_records(litryn_allocator a, const litryn_native_presentation *was,
                                       litryn_native_presentation *now)
{
    litryn_vector_destroy(&now->record_pages);
    litryn_vector_destroy(&now->record_lines);
    now->record_capture = 0;
    litryn_text_display_view old;
    litryn_text_display_view shown;
    if (!was->frame || !now->frame ||
        litryn_text_display_get(litryn_render_frame_display(was->frame), &old) != LITRYN_OK ||
        litryn_text_display_get(litryn_render_frame_display(now->frame), &shown) != LITRYN_OK ||
        old.page_count != shown.page_count || old.line_count != shown.line_count)
    {
        return LITRYN_OK;
    }
    litryn_vector pages = {0};
    litryn_vector lines = {0};
    litryn_result r = litryn_vector_init(&pages, a, sizeof(size_t), _Alignof(size_t));
    r = r == LITRYN_OK ? litryn_vector_init(&lines, a, sizeof(size_t), _Alignof(size_t)) : r;
    r = r == LITRYN_OK ? litryn_vector_reserve_exact(&pages, shown.page_count) : r;
    r = r == LITRYN_OK ? litryn_vector_reserve_exact(&lines, shown.line_count) : r;
    for (size_t i = 0; r == LITRYN_OK && i < shown.page_count; ++i)
    {
        const size_t from = litryn_text_display_page_exact(&old, i) ? i : SIZE_MAX;
        r = litryn_vector_append(&pages, &from, 1);
    }
    for (size_t l = 0; r == LITRYN_OK && l < shown.line_count; ++l)
    {
        const size_t from = litryn_text_display_line_exact(&old, l) ? l : SIZE_MAX;
        r = litryn_vector_append(&lines, &from, 1);
    }
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&pages);
        litryn_vector_destroy(&lines);
        return r;
    }
    now->record_pages = pages;
    now->record_lines = lines;
    now->record_capture = was->capture;
    return LITRYN_OK;
}

/* Where each `\page-number` the story's own text read was set: its generated text's first
 * logical byte, found by its context's owner, the reading invocation, in a local display line. One
 * not set (overset) records no line, and its key is in no table. */
static litryn_result place_fields(const litryn_vector *reads,
                                  const litryn_authored_result *authored,
                                  const litryn_text_itemization_view *items,
                                  const litryn_native_presentation *child, size_t story,
                                  litryn_vector *out)
{
    const litryn_semantic_page *read = reads->data;
    litryn_text_display_view display = {0};
    bool shown = false;
    for (size_t k = 0; k < reads->length; ++k)
    {
        if (read[k].label[0] != '@')
        {
            continue;
        }
        if (!shown)
        {
            if (!child->frame)
            {
                return LITRYN_OK;
            }
            TRY(litryn_text_display_get(litryn_render_frame_display(child->frame), &display));
            shown = true;
        }
        /* A generated field's key names its call's place and its ordinal there, `@n+k:story`;
         * its line is the one holding the context that call and ordinal mark. */
        const char *plus = strchr(read[k].label, '+');
        const char *colon = strchr(read[k].label, ':');
        const bool generated = plus && colon && plus < colon;
        size_t ordinal = 0;
        for (const char *d = plus; generated && ++d < colon;)
        {
            ordinal = ordinal * 10 + (size_t)(*d - '0');
        }
        size_t logical = SIZE_MAX;
        litryn_text_cursor at = {0};
        for (size_t m = 0; m < items->mapping_count && logical == SIZE_MAX; ++m)
        {
            const litryn_text_mapping mapping = litryn_text_mapping_at(items, &at, m);
            if (!mapping.generated_length)
            {
                continue;
            }
            /* Generated text has no source; its context's owner is the invocation. */
            litryn_typography_context context;
            litryn_authored_origin owner = {0};
            TRY(litryn_typography_get_context(items->typography, mapping.context, &context));
            if (generated)
            {
                if (context.field_call.length && context.field_ordinal == ordinal &&
                    context.field_call.start == read[k].origin.start &&
                    context.field_call.length == read[k].origin.length)
                {
                    logical = mapping.logical_start;
                }
                continue;
            }
            if (litryn_authored_handle_is_valid(context.owner) &&
                litryn_authored_result_origin(authored, context.owner, 0, &owner) == LITRYN_OK &&
                owner.start == read[k].origin.start && owner.length == read[k].origin.length)
            {
                logical = mapping.logical_start;
            }
        }
        for (size_t line = 0; logical != SIZE_MAX && line < display.line_count; ++line)
        {
            const litryn_glyph_geometry_line on = litryn_text_display_line_at(&display, line);
            if (logical >= on.logical_start && logical - on.logical_start < on.logical_length)
            {
                const page_field field = {.story = story, .line = line, .key = read[k].label};
                TRY(litryn_vector_append(out, &field, 1));
                break;
            }
        }
    }
    return LITRYN_OK;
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

/* Whether a kept result has every page exact that a request wants (PUBLISHING "Pending pages"):
 * it is whole, or a stopped request's window [from, exact_pages), pages [0, prefix) and, of a set,
 * the pages it asks for are exact in it. With exact_pages 0 (q may be NULL): whether it is
 * whole. */
static bool covers(const litryn_story_result *kept, size_t exact_pages,
                   const litryn_native_publication_request *q)
{
    litryn_text_display_view v;
    if (!kept->native.frame ||
        litryn_text_display_get(litryn_render_frame_display(kept->native.frame), &v) != LITRYN_OK)
    {
        return false;
    }
    if (v.exact_pages == v.page_count && !v.pending)
    {
        return true;
    }
    if (!exact_pages)
    {
        return false;
    }
    const size_t from = q->exact_set ? q->exact_from : 0;
    const size_t prefix = q->exact_set ? q->exact_prefix : 0;
    const size_t end = exact_pages < v.page_count ? exact_pages : v.page_count;
    for (size_t p = 0; p < end || p < prefix; ++p)
    {
        if ((p >= from || p < prefix) && p < v.page_count && !litryn_text_display_page_exact(&v, p))
        {
            return false;
        }
    }
    for (size_t p = q->asked_from; q->exact_set && p < q->asked_end && p < v.page_count; ++p)
    {
        if (!litryn_text_display_page_exact(&v, p))
        {
            return false;
        }
    }
    return true;
}

/* Whether every page value a kept story read is what the table now gives. */
static bool reads_hold(const litryn_semantic_pages *table, const litryn_vector *reads)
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

/* Adds what a story's text holds of problems and calls to no command to the report, their origins
 * moved by `shift`. A `repeated` text meets its own again on each of its pages; those of any other
 * are its alone, so past the report's room they are counted without being read. */
static litryn_result problems_add(litryn_native_publication_report *report,
                                  const litryn_text_sequence *text, bool repeated, litryn_i64 shift,
                                  litryn_held_text *names)
{
    report->problems += litryn_text_sequence_called(text, LITRYN_TEXT_PROBLEMS);
    const size_t count = litryn_text_sequence_called(text, LITRYN_TEXT_ISSUES);
    litryn_content_cursor at = {0};
    size_t i = 0;
    for (; i < count && (repeated || report->unknown_count < UNKNOWN_ROOM); ++i)
    {
        litryn_semantic_issue met = litryn_document_issue(text, &at, i);
        met.origin.start = (size_t)((litryn_i64)met.origin.start + shift);
        TRY(unknown_add(report, met, names));
    }
    report->unknown_count += count - i;
    return LITRYN_OK;
}

/* Append a story's reads to `all`, their origins moved to this revision and their labels and
 * page labels held in `names`. */
static litryn_result reads_add(litryn_vector *all, const litryn_vector *reads, litryn_i64 shift,
                               litryn_held_text *names)
{
    const size_t first = all->length;
    if (reads->length)
    {
        TRY(litryn_vector_append(all, reads->data, reads->length));
    }
    litryn_semantic_page *added = (litryn_semantic_page *)all->data + first;
    for (size_t k = 0; k < reads->length; ++k)
    {
        added[k].origin.start = (size_t)((litryn_i64)added[k].origin.start + shift);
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
static litryn_result place_headings(litryn_native_publication *p,
                                    const litryn_native_publication_request *q,
                                    const litryn_publishing_view *graph,
                                    const litryn_native_presentation *const *owners)
{
    p->placed.length = 0;
    p->placements = (litryn_semantic_placements){0};
    const litryn_semantic_index *index =
        q->document.document.semantics
            ? q->document.document.semantics
            : litryn_publishing_semantics(q->document.document.publishing);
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
            !entry->title[0] || story >= graph->source_story_count || !owners[story] ||
            !owners[story]->frame)
        {
            continue;
        }
        const litryn_native_heading *headings = owners[story]->headings.data;
        size_t lo = 0;
        size_t hi = owners[story]->headings.length;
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
        if (lo == owners[story]->headings.length || headings[lo].rank != e - first ||
            headings[lo].line == SIZE_MAX)
        {
            continue;
        }
        litryn_text_display_view display;
        TRY(litryn_text_display_get(litryn_render_frame_display(owners[story]->frame), &display));
        const size_t line = headings[lo].line;
        if (!display.framed || line >= display.line_count ||
            litryn_text_display_line_frame(&display, line) >= graph->frame_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_semantic_placement placed = {
            .entry = e,
            .page = litryn_publishing_frame_at(graph->order,
                                               litryn_text_display_line_frame(&display, line))
                        .page};
        TRY(litryn_vector_append(&p->placed, &placed, 1));
    }
    p->placements =
        (litryn_semantic_placements){.items = p->placed.data, .count = p->placed.length};
    return LITRYN_OK;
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
    if (document_debit(&document, &r->document, 0) != LITRYN_OK ||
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
    /* What a story may be taken whole from, in this order: what the composition sets out from, what
     * the same composition of this compile left at another stop, and what the compile's last one to
     * end left; each NULL where its stories read something else beside their keys. */
    const litryn_story_state *whole[3];
} production;

/* Whether the composition sets out from the publication its change is stated since. The first
 * pass's pages it may be given are that publication's (PUBLISHING "The first pass's pages"): only
 * against its results does a story's text show whether it moves them. */
static bool basis_stated(const production *m)
{
    const litryn_story_state *basis = m->store ? m->store->basis : NULL;
    return basis && m->q->change.stated && basis->revision == m->q->change.since;
}

static void whole_states(production *m)
{
    const litryn_story_store *store = m->store;
    const litryn_story_state *const states[3] = {store->basis, store->pending[store->label],
                                                 store->latest};
    for (size_t k = 0; k < 3; ++k)
    {
        const bool given = !m->q->hold_measures || (k ? k == 1 : basis_stated(m));
        m->whole[k] = given && litryn_story_state_same(states[k], m->p->left) ? states[k] : NULL;
    }
    m->whole[2] = m->whole[2] == m->whole[1] ? NULL : m->whole[2];
}

/* What the story's capture may take from, its last result in what the composition sets out from
 * among it; NULL for none. */
static const litryn_story_entry *story_last(const production *m, size_t i)
{
    return m->takes && m->store->trusted
               ? litryn_story_state_find(m->store->basis, m->graph->stories[i].id, i)
               : NULL;
}

/* Whether the result is `last`'s, what the last kept publication shows of the story, or was
 * captured from it: only then do that one's written units stand for its pages. Any is, where that
 * publication has none. */
static bool made_from(const litryn_story_result *r, const litryn_story_entry *last)
{
    const litryn_u64 shown = last && last->result ? last->result->native.capture : 0;
    return !shown || r->native.capture == shown || r->native.record_capture == shown;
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

/* Where a story's declaration begins: a repeated text has its record as its declaration, and reads
 * its page number, which its frame's page in the key states. */
static size_t story_start(const litryn_publishing_view *graph, size_t story)
{
    return graph->stories[story].instance ? graph->stories[story].whole.start
                                          : graph->stories[story].declaration.start;
}

/* Takes the story from a kept result where composing it here gives the same: every input it read is
 * as it was. `left` is what this composition leaves of it. */
static litryn_result story_take(const production *m, size_t i, const litryn_story_key *key,
                                litryn_story_entry *left, bool *taken)
{
    litryn_native_publication *p = m->p;
    litryn_native_publication_report *report = m->report;
    const char *id = m->graph->stories[i].id;
    const litryn_story_entry *last = story_last(m, i);
    const litryn_story_entry *from = NULL;
    litryn_story_result *kept = NULL;
    *taken = false;
    for (size_t k = 0; k < 3 && !*taken; ++k)
    {
        from = litryn_story_state_find(m->whole[k], id, i);
        kept = from ? from->result : NULL;
        if (!kept || (k && m->store->relates && !made_from(kept, last)) ||
            !litryn_story_key_equal(&kept->key, key))
        {
            continue;
        }
        litryn_story_key_follow(&kept->key, key);
        if (reads_hold(&p->pages, &kept->reads) && covers(kept, p->stop, m->q))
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
    if (continued && litryn_story_key_equal(&continued->key, key))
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
    TRY(report_add(&report->total, &report->native));
    const bool here = captured_here(kept, m->q);
    publication_child owned = {.shared = kept,
                               .plans = here ? NULL : litryn_text_layout_reuse_hold(from->plans),
                               .current = &kept->native,
                               .retained = !here,
                               .declaration = m->graph->stories[i].declaration,
                               .shift =
                                   (litryn_i64)story_start(m->graph, i) - (litryn_i64)kept->start,
                               .page = story_page(m->graph, i)};
    ++kept->references;
    litryn_result r = litryn_held_text_copy(&p->names, id, &owned.id);
    if (r == LITRYN_OK)
    {
        r = reads_add(&p->page_reads, &kept->reads, owned.shift, &p->page_names);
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
        r = problems_add(report, text.records.chunks, m->graph->stories[i].instance != 0,
                         owned.shift, &p->names);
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
    ((const litryn_native_presentation **)p->owners.data)[i] = &kept->native;
    ((bool *)p->retained.data)[i] = owned.retained;
    ++report->completed;
    ++report->stories_retained;
    return LITRYN_OK;
}

/* The stopped capture of the same inputs whose layout the story's next one, wanting more pages,
 * goes on with (PUBLISHING "Pending pages"), or NULL. */
static litryn_story_result *story_continued(const production *m, size_t i,
                                            const litryn_story_key *key,
                                            const litryn_story_entry *last)
{
    for (size_t k = 3; k-- > 0;)
    {
        const litryn_story_entry *e =
            litryn_story_state_find(m->whole[k], m->graph->stories[i].id, i);
        litryn_story_result *c = e ? e->continued : NULL;
        if (c && c->native.continuation && (!k || !m->store->relates || made_from(c, last)) &&
            litryn_story_key_equal(&c->key, key) && reads_hold(&m->p->pages, &c->reads))
        {
            return c;
        }
    }
    return NULL;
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
    const char *id = graph->stories[i].id;
    const litryn_story_entry *last = story_last(m, i);
    litryn_story_result *shown = last ? last->result : NULL;
    litryn_story_result *continuing = m->takes ? story_continued(m, i, key, last) : NULL;
    /* The story's last result, stopped or whole: every stage reads that one capture (a pending page
     * of it offers nothing). A continued layout reads the presentation its capture read. */
    litryn_story_result *previous_result = continuing ? continuing->continued_from : shown;
    const litryn_native_presentation *previous = previous_result ? &previous_result->native : NULL;
    const litryn_layout_unit held = i < q->hold_measure_count ? q->hold_measures[i] : 0;
    /* A field in a text's own words is keyed by its place there, which the edit may move. */
    if (q->hold_measures &&
        (!held || !previous || !basis_stated(m) || previous_result->fields.length))
    {
        report->native.layout = (litryn_text_layout_report){.placement_stopped = true};
        return LITRYN_ERROR_LIMIT;
    }
    litryn_document_request request = q->document;
    request.document.story = i;
    request.document.placements = i >= graph->source_story_count ? &p->placements : NULL;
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
            .previous = shown && shown->lineage == q->authored_lineage ? shown->chunks : NULL,
            .locate = litryn_native_publication_locate_text,
            .locate_user = (void *)(uintptr_t)request.document.authored,
            .chunks = store->allocator};
        r = r == LITRYN_OK
                ? litryn_native_publication_take_change(&request, q, graph, i, key, shown,
                                                        store->basis ? store->basis->revision : 0,
                                                        &changes)
                : r;
    }
    else
    {
        /* A view may move to a later publication with its frame: never this one's own
         * counting allocator. */
        request.text.chunks = p->caller;
    }
    litryn_document_report document = {0};
    r = r == LITRYN_OK ? litryn_document_evaluate(p->allocator, &request, &document) : r;
    if (r == LITRYN_OK)
    {
        r = report_document(p->caller, &report->document, &document);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_native_document_refusal(&document);
    }
    if (r == LITRYN_OK && q->pages == LITRYN_PUBLICATION_REUSE_VERIFY)
    {
        r = litryn_native_publication_verify_kept(p->allocator, &request, &document);
    }
    litryn_authored_changes_destroy(&changes);
    const size_t calls = r == LITRYN_OK ? litryn_document_call_count(document.result) : 0;
    if (r == LITRYN_OK)
    {
        r = document_debit(&report->document_remaining, &document, calls);
    }
    const size_t left_out = r == LITRYN_OK ? litryn_document_left_out(document.result) : 0;
    if (r == LITRYN_OK)
    {
        r = problems_add(report,
                         litryn_text_itemization_chunks(litryn_content_realization_items(
                             litryn_document_realization(document.result))),
                         graph->stories[i].instance != 0, 0, &p->names);
        const size_t unknown = litryn_document_unknown_count(document.result);
        for (size_t u = unknown - left_out; r == LITRYN_OK && u < unknown; ++u)
        {
            r = unknown_add(report, litryn_document_unknown(document.result, u), &p->names);
        }
    }
    if (r == LITRYN_OK)
    {
        r = reads_add(&p->page_reads, &p->story_reads, 0, &p->page_names);
    }
    /* Retain only what nothing outside its key can change: no extension ran for it, and it read no
     * declaration's option as not written, which its key does not tell. A stand-in is its bytes:
     * whether a call names a command is the declarations' (the shared key's), and whether that
     * command's Lua is trusted the story's settings'. */
    litryn_story_result *made = NULL;
    if (r == LITRYN_OK && m->retains && !calls && !left_out)
    {
        r = litryn_allocate(store->allocator, sizeof(*made), _Alignof(litryn_story_result),
                            (void **)&made);
        if (r == LITRYN_OK)
        {
            memset(made, 0, sizeof(*made));
            made->allocator = store->allocator;
            made->references = 1;
            made->charged = p;
            made->key = *key;
            *key = (litryn_story_key){0};
            made->start = story_start(graph, i);
        }
    }
    const litryn_allocator child_allocator =
        made ? (litryn_allocator){made, story_allocate, story_release} : p->allocator;
    if (r == LITRYN_OK && made)
    {
        /* Charged to the result like its capture, in bytes it outlives this publication by. */
        litryn_held_text_init(&made->page_names, child_allocator);
        r = litryn_vector_init(&made->reads, child_allocator, sizeof(litryn_semantic_page),
                               _Alignof(litryn_semantic_page));
        if (r == LITRYN_OK)
        {
            r = reads_add(&made->reads, &p->story_reads, 0, &made->page_names);
        }
    }
    litryn_paragraph_reuse *plans = NULL;
    if (r == LITRYN_OK && store)
    {
        r = litryn_story_store_plans(store, id, i, q->fonts, &plans);
    }
    litryn_native_presentation child = {0};
    if (r == LITRYN_OK)
    {
        anchoring anchors = {.graph = request.document.publishing,
                             .story = i,
                             .document = document.result,
                             .authored = request.document.authored,
                             .after = q->anchors && q->anchor_count ? q->anchors : NULL,
                             .marks = q->marks};
        counts_check counts = {graph, i};
        const litryn_live_native_policy policy = {
            .on_layout =
                anchors.after || anchors.marks ? litryn_native_publication_anchor_layout : NULL,
            .on_layout_user = &anchors,
            .placed = q->counts_exact ? litryn_native_publication_counts_held : NULL,
            .placed_user = &counts,
            .hold_lines = q->hold_measures != NULL,
            .hold_measure = held,
            .fonts = q->fonts,
            .shaping = q->shaping,
            .hyphenation = q->hyphenation,
            .publishing = request.document.publishing,
            .story = i,
            .semantics = request.document.semantics,
            .direct_story = true,
            .reuse = plans,
            .capture_limits = &report->capture_remaining,
            .reference_search = q->reference_search,
            .work = q->work,
            .ids = q->ids,
            .capture = store ? ++store->captures : 0,
            .previous = previous,
            .records_allocator = made ? store->allocator : p->allocator,
            /* Chunks belong to the store or the caller even when the story itself cannot
             * be retained. Only the whole control needs no index to find pending pages. */
            .source_records = store || p->stop ? request.text.chunks : (litryn_allocator){0},
            .authored_lineage = q->authored_lineage,
            .verify_pages = q->pages == LITRYN_PUBLICATION_REUSE_VERIFY,
            .exact_pages = p->stop,
            .exact_set = q->exact_set && graph->story_count == 1,
            .exact_from = q->exact_from,
            .exact_prefix = q->exact_prefix,
            .asked_from = q->asked_from,
            .asked_end = q->asked_end,
            .exact_sources = q->exact_sources,
            .exact_source_count = q->exact_source_count,
            .sources_read_later = i + 1 < graph->story_count,
            .paragraph_edits_full = q->paragraph_edits_full,
            .continuation = continuing ? continuing->native.continuation : NULL,
            .keep_continuation = made != NULL};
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
    if (r == LITRYN_OK && continuing && child.layout_continued && !captured_here(continuing, q))
    {
        /* The last result's, where it went on from the same stop: its units are the later ones. */
        r = continued_records(
            child_allocator,
            last && last->continued == continuing ? &shown->native : &continuing->native, &child);
    }
    capture_input input = {0};
    if (r == LITRYN_OK)
    {
        litryn_text_itemization_view items;
        r = litryn_text_itemization_get(
            litryn_content_realization_items(litryn_document_realization(document.result)), &items);
        input = (capture_input){items.paragraph_count, items.item_count, items.mapping_count,
                                items.utf8_length};
        if (r == LITRYN_OK)
        {
            const size_t first = p->fields.length;
            r = place_fields(&p->story_reads, q->document.document.authored, &items, &child, i,
                             &p->fields);
            if (r == LITRYN_OK && made && p->fields.length > first)
            {
                r = litryn_vector_init(&made->fields, child_allocator, sizeof(page_field),
                                       _Alignof(page_field));
                const litryn_vector story_fields = {.data = (page_field *)p->fields.data + first,
                                                    .length = p->fields.length - first};
                if (r == LITRYN_OK)
                {
                    r = fields_add(&made->fields, &story_fields, i, &made->page_names);
                }
            }
        }
    }
    if (r == LITRYN_OK && made && request.text.locate)
    {
        r = litryn_text_chunk_set_create(
            store->allocator,
            litryn_content_realization_items(litryn_document_realization(document.result)),
            &made->chunks);
        made->lineage = q->authored_lineage;
        const litryn_authored_result *authored = q->document.document.authored;
        if (r == LITRYN_OK && litryn_authored_result_has_locators(authored))
        {
            r = litryn_authored_reuse_share(authored, &made->authored);
        }
    }
    if (r == LITRYN_OK)
    {
        report->native.edge_targets = child.interaction.edge_targets;
        r = capture_debit(&report->capture_remaining, &report->projection_remaining, &input, &child,
                          &report->native);
    }
    litryn_document_destroy(document.result);
    litryn_document_report_release(&document);
    if (r == LITRYN_OK)
    {
        r = report_add(&report->total, &report->native);
    }
    /* A story its sources stopped later raises the stop of every story after it. */
    litryn_text_display_view stopped;
    if (r == LITRYN_OK && p->stop && child.frame &&
        litryn_text_display_get(litryn_render_frame_display(child.frame), &stopped) == LITRYN_OK &&
        stopped.sources_exact > p->stop)
    {
        p->stop = stopped.sources_exact;
    }
    if (r == LITRYN_OK)
    {
        publication_child owned = {.declaration = graph->stories[i].declaration,
                                   .page = story_page(graph, i)};
        r = litryn_held_text_copy(&p->names, id, &owned.id);
        if (r == LITRYN_OK && made)
        {
            made->native = child;
            if (child.continuation && previous_result)
            {
                made->continued_from = previous_result;
                ++previous_result->references;
            }
            /* A story kept evaluated whole: it holds no diagnostic, and none of the
             * report's text, which the report alone owns. */
            made->document = report->document;
            made->document.text = (litryn_held_text){0};
            made->document.diagnostic = NULL;
            made->document.runtime.diagnostic_length = 0;
            made->report = report->native;
            made->input = input;
            owned.shared = made;
        }
        else if (r == LITRYN_OK)
        {
            owned.native = child;
        }
        r = r == LITRYN_OK ? litryn_vector_append(&p->children, &owned, 1) : r;
    }
    if (r != LITRYN_OK)
    {
        if (made)
        {
            made->native = child;
            made->charged = p;
            litryn_story_result_release(made);
        }
        else
        {
            litryn_native_presentation_destroy(&child);
        }
        return r;
    }
    publication_child *kept = (publication_child *)p->children.data + i;
    kept->current = made ? &made->native : &kept->native;
    ((const litryn_native_presentation **)p->owners.data)[i] = kept->current;
    if (made)
    {
        /* The charge stays on this publication's books; the bytes now outlive it. */
        made->charged = NULL;
        /* While it is stopped, the story's captures past its stop go on with the layout it kept, or
         * with the one it went on with itself. */
        litryn_story_result *continued = covers(made, 0, NULL)             ? NULL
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
    p->request = *q;
    p->request.document.document.publishing = NULL;
    /* The caller's, read only while this produces. */
    p->request.stories = NULL;
    p->request.marks = NULL;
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
            TRY(reads_add(&p->page_table, &given_rows, 0, &p->page_names));
        }
        /* Without a table every page reference reads the first pass's assumption. */
        p->pages = (litryn_semantic_pages){.items = p->page_table.data,
                                           .count = p->page_table.length,
                                           .placed = given && given->placed,
                                           .names = &p->page_names};
        p->request.document.document.pages = &p->pages;
    }
    TRY(litryn_vector_init(&p->owners, p->allocator, sizeof(const litryn_native_presentation *),
                           _Alignof(const litryn_native_presentation *)));
    TRY(litryn_vector_init(&p->retained, p->allocator, sizeof(bool), _Alignof(bool)));
    TRY(litryn_vector_reserve_exact(&p->owners, graph->story_count));
    TRY(litryn_vector_reserve_exact(&p->retained, graph->story_count));
    p->owners.length = p->retained.length = graph->story_count;
    if (graph->story_count)
    {
        memset(p->owners.data, 0, graph->story_count * sizeof(const litryn_native_presentation *));
        memset(p->retained.data, 0, graph->story_count * sizeof(bool));
    }
    litryn_story_store *store = q->reference_search ? NULL : q->stories;
    production m = {.p = p,
                    .q = q,
                    .graph = graph,
                    .report = report,
                    .store = store,
                    .retains = store && store->limit,
                    .takes = store && store->limit && q->pages != LITRYN_PUBLICATION_REUSE_OFF};
    if (store)
    {
        TRY(litryn_story_store_open(q, graph, &p->left));
        whole_states(&m);
    }
    TRY(litryn_vector_init(&p->placed, p->allocator, sizeof(litryn_semantic_placement),
                           _Alignof(litryn_semantic_placement)));
    for (size_t i = 0; i < graph->story_count; ++i)
    {
        if (i == graph->source_story_count)
        {
            /* Every text owner is composed: where their headings were set is known. */
            TRY(place_headings(p, q, graph, p->owners.data));
            p->request.document.document.placements = &p->placements;
        }
        report->story = i;
        litryn_document_report_release(&report->document);
        report->document = (litryn_document_report){0};
        report->native = (litryn_native_report){0};
        if (!document_available(&report->document_remaining) ||
            !capture_available(&report->capture_remaining, &report->projection_remaining))
        {
            return LITRYN_ERROR_LIMIT;
        }
        litryn_story_key key = {0};
        litryn_story_entry *left = NULL;
        bool taken = false;
        litryn_result r =
            store ? litryn_story_state_add(p->left, graph->stories[i].id, &left) : LITRYN_OK;
        if (r == LITRYN_OK && m.retains)
        {
            r = litryn_native_publication_story_key(
                q, graph, i, i >= graph->source_story_count ? &p->placements : NULL,
                store->allocator, &key);
        }
        if (r == LITRYN_OK && m.retains)
        {
            r = story_take(&m, i, &key, left, &taken);
        }
        if (r == LITRYN_OK && !taken)
        {
            r = story_make(&m, i, &key, left);
        }
        litryn_story_key_destroy(&key);
        TRY(r);
    }
    /* Completed children do not make the aggregate publication ready. Resource,
     * geometry and inspection assembly failures belong to this scene stage. */
    report->native.phase = LITRYN_NATIVE_INSPECTION;
    /* An effect paint refuses (its pixels once text is set, content only paint sees) is located
     * at its option, as layout's refusals are. */
    const litryn_native_presentation *const *owners = p->owners.data;
    litryn_native_scene_refusal refusal = {0};
    litryn_native_scene_effects effects = q->effects;
    effects.refusal = &refusal;
    effects.fonts = q->fonts;
    const litryn_result made = litryn_native_scene_create_retained(
        p->allocator, q->document.document.source, q->document.document.authored,
        q->document.document.publishing, q->publication, owners, p->retained.data,
        graph->story_count, q->resources, q->resource_count, q->scene, &effects, &p->scene);
    if (made != LITRYN_OK && refusal.hint != LITRYN_PUBLISHING_HINT_NONE)
    {
        report->native.hint = refusal.hint;
        report->native.origin = refusal.origin;
        report->native.has_origin = refusal.origin.length != 0;
    }
    TRY(made);
    /* The scene's index, built from every story's cells, answers queries from here on; a story
     * keeps only its descriptors, which stop lookups and the next scene read. */
    for (size_t i = 0; i < graph->story_count && !litryn_native_scene_borrowed(p->scene); ++i)
    {
        if (owners[i])
        {
            litryn_native_edit_release_queries(owners[i]->interaction.geometry);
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

litryn_result litryn_native_publication_flow_measures(const litryn_native_publication *p,
                                                      size_t stories, litryn_vector *out)
{
    if (!p || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    out->length = 0;
    const publication_child *children = p->children.data;
    for (size_t i = 0; i < stories && i < p->children.length; ++i)
    {
        const litryn_layout_unit measure =
            children[i].shared ? children[i].shared->report.layout.flow_measure : 0;
        TRY(litryn_vector_append(out, &measure, 1));
    }
    return LITRYN_OK;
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
        /* A retained story's, where its source has moved to. */
        litryn_publishing_problem *added = (litryn_publishing_problem *)out->data + first;
        for (size_t k = 0; children[i].shift && k < out->length - first; ++k)
        {
            added[k].origin.start = (size_t)((litryn_i64)added[k].origin.start + children[i].shift);
        }
    }
    return LITRYN_OK;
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
    const publication_child *children = p->children.data;
    const size_t stories = graph->source_story_count < p->children.length
                               ? graph->source_story_count
                               : p->children.length;
    for (size_t i = 0; i < stories; ++i)
    {
        const litryn_native_presentation *owner = children[i].current;
        if (!owner || !owner->frame)
        {
            continue;
        }
        litryn_text_display_view display;
        TRY(litryn_text_display_get(litryn_render_frame_display(owner->frame), &display));
        const litryn_native_label *labels = owner->labels.data;
        for (size_t k = 0; k < owner->labels.length; ++k)
        {
            const size_t line = labels[k].line;
            if (!display.framed || line >= display.line_count ||
                litryn_text_display_line_frame(&display, line) >= graph->frame_count)
            {
                continue; /* Overset: set on no page. */
            }
            const size_t page = litryn_publishing_frame_at(
                                    graph->order, litryn_text_display_line_frame(&display, line))
                                    .page;
            if (page < graph->page_count)
            {
                /* A label set twice reads its first row (litryn_semantic_pages_order). */
                TRY(table_set(out, names, labels[k].label,
                              litryn_publishing_page_at(graph->order, page).label));
            }
        }
    }
    /* Every placed heading's, table's and figure's page, by its entry in the index its text read
     * (`#e<entry>`): what contents page numbers read. */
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
            !children[story].current || !children[story].current->frame)
        {
            continue;
        }
        const litryn_native_presentation *owner = children[story].current;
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
        const size_t line = headings[at].line;
        if (!display.framed || line >= display.line_count ||
            litryn_text_display_line_frame(&display, line) >= graph->frame_count)
        {
            continue;
        }
        const size_t page =
            litryn_publishing_frame_at(graph->order, litryn_text_display_line_frame(&display, line))
                .page;
        if (page < graph->page_count)
        {
            char key[sizeof(LITRYN_SEMANTIC_PAGE_ENTRY) + 20];
            snprintf(key, sizeof(key), LITRYN_SEMANTIC_PAGE_ENTRY, e);
            TRY(table_set(out, names, key, litryn_publishing_page_at(graph->order, page).label));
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
        else if (kind == LITRYN_PUBLISHING_ELEMENT_STORY && row < stories &&
                 children[row].current && children[row].current->frame)
        {
            litryn_text_display_view display;
            TRY(litryn_text_display_get(litryn_render_frame_display(children[row].current->frame),
                                        &display));
            if (display.framed && display.line_count &&
                litryn_text_display_line_frame(&display, 0) < graph->frame_count)
            {
                page = litryn_publishing_frame_at(graph->order,
                                                  litryn_text_display_line_frame(&display, 0))
                           .page;
            }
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
        const litryn_native_presentation *owner =
            fields[k].story < p->children.length ? children[fields[k].story].current : NULL;
        if (!owner || !owner->frame)
        {
            continue;
        }
        litryn_text_display_view display;
        TRY(litryn_text_display_get(litryn_render_frame_display(owner->frame), &display));
        if (!display.framed || fields[k].line >= display.line_count ||
            litryn_text_display_line_frame(&display, fields[k].line) >= graph->frame_count)
        {
            continue;
        }
        const size_t page =
            litryn_publishing_frame_at(graph->order,
                                       litryn_text_display_line_frame(&display, fields[k].line))
                .page;
        if (page < graph->page_count)
        {
            TRY(table_set(out, names, fields[k].key,
                          litryn_publishing_page_at(graph->order, page).label));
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
    litryn_document_report document = {0};
    litryn_result r = litryn_document_evaluate(p->allocator, &request, &document);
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
            .semantics = request.document.semantics,
            .exact_pages = litryn_text_display_stopped(&shown) ? shown.exact_pages : 0,
            .exact_given = litryn_text_display_stopped(&shown),
            .exact_pending = shown.pending,
            .source_records = request.text.chunks,
            .direct_story = true,
            .reuse = plans,
            .capture_limits = &q->capture,
            .work = q->work,
            .ids = q->ids};
        r = litryn_native_presentation_capture(
            p->allocator, document.result, request.document.source, q->syntax,
            request.document.authored, q->publication, &policy, q->projection, &child, &native);
    }
    litryn_text_layout_reuse_destroy(plans);
    litryn_document_destroy(document.result);
    litryn_document_report_release(&document);
    if (r == LITRYN_OK)
    {
        /* The scene proves this is the display it already painted, before it reads it. */
        c->native = child;
        child = (litryn_native_presentation){0};
        r = litryn_native_scene_replace_child(p->scene, request.document.source,
                                              request.document.authored,
                                              request.document.publishing, story, &c->native);
    }
    if (r != LITRYN_OK)
    {
        litryn_native_presentation_destroy(&child);
        litryn_native_presentation_destroy(&c->native);
        return r == LITRYN_ERROR_OUT_OF_MEMORY && p->limited ? LITRYN_ERROR_LIMIT : r;
    }
    c->current = &c->native;
    c->retained = false;
    c->shift = 0;
    litryn_text_layout_reuse_destroy(c->plans);
    c->plans = NULL;
    return LITRYN_OK;
}

const litryn_font_opentype *litryn_native_publication_fonts(const litryn_native_publication *p)
{
    return p ? p->request.fonts : NULL;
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

litryn_i64 litryn_native_publication_story_shift(const litryn_native_publication *p, size_t story)
{
    return p && story < p->children.length
               ? ((const publication_child *)p->children.data)[story].shift
               : 0;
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
    /* A publication of more stories than one holds no set: each stops past the prefix too, and
     * past the pages a request asks for, so an asked page is exact (with every page before it). */
    const bool several = q->exact_set && graph.story_count != 1 && q->exact_pages;
    size_t stop = several && q->exact_prefix > q->exact_pages ? q->exact_prefix : q->exact_pages;
    if (several && q->asked_from < q->asked_end && q->asked_end > stop)
    {
        stop = q->asked_end;
    }
    litryn_native_publication *p = NULL;
    TRY(litryn_allocate(a, sizeof(*p), _Alignof(litryn_native_publication), (void **)&p));
    *p = (litryn_native_publication){.caller = a,
                                     .allocator = {p, allocate, release},
                                     .lasting = q->stories && !q->reference_search
                                                    ? q->stories->allocator
                                                    : (litryn_allocator){0},
                                     .live = sizeof(*p),
                                     .peak = sizeof(*p),
                                     .cap = q->storage_bytes,
                                     .semantics = litryn_document_semantics_retain(q->semantics),
                                     .stop = stop};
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
