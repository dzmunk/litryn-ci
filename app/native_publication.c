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

static void story_result_release(litryn_story_result *);

void litryn_native_publication_destroy(litryn_native_publication *p)
{
    if (!p)
    {
        return;
    }
    litryn_native_scene_destroy(p->scene);
    litryn_document_semantics_release(p->semantics);
    publication_child *children = p->children.data;
    for (size_t i = 0; i < p->children.length; ++i)
    {
        litryn_native_presentation_destroy(&children[i].native);
        story_result_release(children[i].shared);
    }
    litryn_vector_destroy(&p->children);
    litryn_vector_destroy(&p->source);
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
    if (litryn_allocate(r->store->allocator, size, alignment, &memory) != LITRYN_OK)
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
        litryn_deallocate(r->store->allocator, memory, size, alignment);
        r->bytes -= size;
        if (r->charged)
        {
            r->charged->live -= size;
        }
    }
}

/* The change and view a story's evaluation may take its last one from: its retained result of
 * this lineage, evaluated at the change's `since` (litryn_document_change). */
void litryn_native_publication_take_change(litryn_document_request *request,
                                           const litryn_native_publication_request *q,
                                           const litryn_story_result *last)
{
    request->change = (litryn_document_change){0};
    request->last = NULL;
    const litryn_evaluated_view *view =
        last && last->native.frame ? litryn_render_frame_semantics(last->native.frame) : NULL;
    litryn_evaluated_snapshot v;
    if (last && q->change.stated && !q->paragraph_edits_full &&
        last->lineage == q->authored_lineage && view &&
        litryn_evaluated_get(view, &v) == LITRYN_OK && v.identity.revision == q->change.since)
    {
        request->change = q->change;
        request->last = view;
    }
}

static bool same_occurrence(const litryn_content_occurrence *x, const litryn_content_occurrence *y)
{
    return x->owner.domain == y->owner.domain && x->owner.occurrence == y->owner.occurrence &&
           x->owner.construction == y->owner.construction && x->parent == y->parent &&
           x->edge == y->edge && x->invocation == y->invocation && x->forward == y->forward &&
           x->call == y->call && x->has_reference == y->has_reference &&
           x->note_mark == y->note_mark && x->context == y->context &&
           litryn_authored_handle_equal(x->authored, y->authored);
}

/* A realization that took the last one's occurrences and contexts names the same ones a full
 * realization makes: each occurrence's node, place and context, and each context's place, owner
 * and paragraph style. */
static bool same_realized(const litryn_content_realization *x, const litryn_content_realization *y)
{
    const size_t count = litryn_content_realization_occurrence_count(x);
    if (count != litryn_content_realization_occurrence_count(y))
    {
        return false;
    }
    for (size_t i = 0; i < count; ++i)
    {
        litryn_content_occurrence a;
        litryn_content_occurrence b;
        if (litryn_content_realization_occurrence(x, i, &a) != LITRYN_OK ||
            litryn_content_realization_occurrence(y, i, &b) != LITRYN_OK ||
            !same_occurrence(&a, &b))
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
    size_t n = 0;
    size_t m = 0;
    const litryn_typography_context *c =
        litryn_typography_store_contexts(litryn_typography_store_of(u.typography), &n);
    const litryn_typography_context *d =
        litryn_typography_store_contexts(litryn_typography_store_of(v.typography), &m);
    const size_t boxes = litryn_typography_box_count(u.typography);
    if (n != m || boxes != litryn_typography_box_count(v.typography))
    {
        return false;
    }
    for (size_t i = 1; i <= boxes; ++i)
    {
        if (!litryn_paragraph_box_equal(litryn_typography_box_at(u.typography, i),
                                        litryn_typography_box_at(v.typography, i)))
        {
            return false;
        }
    }
    for (size_t i = 0; i < n; ++i)
    {
        if (c[i].semantic != d[i].semantic || c[i].parent != d[i].parent ||
            c[i].identity.domain != d[i].identity.domain ||
            c[i].identity.occurrence != d[i].identity.occurrence ||
            !litryn_authored_handle_equal(c[i].owner, d[i].owner) ||
            c[i].paragraph_scope != d[i].paragraph_scope ||
            strcmp(c[i].paragraph_style, d[i].paragraph_style) != 0)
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
    cold.change = (litryn_document_change){0};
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

static void story_result_release(litryn_story_result *r)
{
    if (!r || --r->references)
    {
        return;
    }
    r->charged = NULL;
    story_result_release(r->continued_from);
    litryn_native_presentation_destroy(&r->native);
    litryn_vector_destroy(&r->key);
    litryn_vector_destroy(&r->reads);
    litryn_vector_destroy(&r->fields);
    litryn_vector_destroy(&r->unknown);
    litryn_held_text_destroy(&r->page_names);
    litryn_text_chunk_set_destroy(r->chunks);
    litryn_deallocate(r->store->allocator, r->id, r->id_bytes, 1);
    litryn_deallocate(r->store->allocator, r, sizeof(*r), _Alignof(litryn_story_result));
}

/* The entry's continued result, out of it and its bytes no longer counted where they were counted
 * for it alone; the caller holds its reference. */
static litryn_story_result *continued_take(litryn_story_store *store, story_entry *e)
{
    litryn_story_result *c = e->continued;
    e->continued = NULL;
    store->retained_bytes -= e->continued_bytes;
    e->continued_bytes = 0;
    return c;
}

/* Ends r's layout continuation and its hold on the result its previous presentation is; `counted`:
 * r's bytes are in the store's retained bytes, which lose what it frees. */
static void continuation_end(litryn_story_store *store, litryn_story_result *r, bool counted)
{
    if (!r || !r->native.continuation)
    {
        return;
    }
    const size_t bytes = r->bytes;
    litryn_text_layout_continuation_destroy(r->native.continuation);
    r->native.continuation = NULL;
    store->retained_bytes -= counted ? bytes - r->bytes : 0;
    story_result_release(r->continued_from);
    r->continued_from = NULL;
}

/* A continued result's continuation ended and the reference to it released. */
static void continued_release(litryn_story_store *store, litryn_story_result *c, bool counted)
{
    continuation_end(store, c, counted);
    story_result_release(c);
}

static void continued_drop(litryn_story_store *store, story_entry *e)
{
    litryn_story_result *c = continued_take(store, e);
    continued_release(store, c, c == e->result);
}

static void store_drop(litryn_story_store *store, size_t at)
{
    story_entry *e = (story_entry *)store->entries.data + at;
    continued_drop(store, e);
    litryn_story_result *kept = e->result;
    e->result = NULL;
    if (kept)
    {
        store->retained_bytes -= kept->bytes;
        story_result_release(kept);
    }
}

static void store_clear(litryn_story_store *store)
{
    for (size_t i = 0; i < store->entries.length; ++i)
    {
        store_drop(store, i);
    }
    store->entries.length = 0;
}

/* A continuation the publication just ended neither made nor took is dropped, whether it ended
 * well or not: it serves only the captures that follow its own at its revision, past its stop. */
static void continuations_settle(litryn_story_store *store)
{
    story_entry *entries = store ? store->entries.data : NULL;
    for (size_t k = 0; store && k < store->entries.length; ++k)
    {
        if (!entries[k].held)
        {
            continued_drop(store, &entries[k]);
        }
        entries[k].held = false;
    }
}

/* What every story's last result was made from is no longer known: none is replayed whole. */
static void store_unkeyed(litryn_story_store *store)
{
    story_entry *entries = store->entries.data;
    for (size_t i = 0; i < store->entries.length; ++i)
    {
        if (entries[i].result)
        {
            entries[i].result->key.length = 0;
        }
        /* A continuation's flow reads the pages its graph had. */
        continued_drop(store, &entries[i]);
    }
}

static bool same_key(const litryn_vector *a, const litryn_vector *b)
{
    return a->length == b->length && (!a->length || !memcmp(a->data, b->data, a->length));
}

static litryn_result key_replace(litryn_vector *to, const litryn_vector *from)
{
    to->length = 0;
    TRY(litryn_vector_reserve(to, from->length));
    return from->length ? litryn_vector_append(to, from->data, from->length) : LITRYN_OK;
}

litryn_result litryn_story_store_create(litryn_allocator a, size_t retained_limit,
                                        litryn_story_store **out)
{
    if (!litryn_allocator_is_valid(a) || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_story_store *store = NULL;
    TRY(litryn_allocate(a, sizeof(*store), _Alignof(litryn_story_store), (void **)&store));
    memset(store, 0, sizeof(*store));
    store->allocator = a;
    store->limit = retained_limit;
    litryn_result r = litryn_vector_init(&store->shared, a, 1, 1);
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&store->pages, a, 1, 1);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&store->entries, a, sizeof(story_entry), _Alignof(story_entry));
    }
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&store->shared);
        litryn_vector_destroy(&store->pages);
        litryn_deallocate(a, store, sizeof(*store), _Alignof(litryn_story_store));
        return r;
    }
    *out = store;
    return LITRYN_OK;
}

void litryn_story_store_destroy(litryn_story_store *store)
{
    if (store)
    {
        const litryn_allocator a = store->allocator;
        store_clear(store);
        litryn_vector_destroy(&store->shared);
        litryn_vector_destroy(&store->pages);
        litryn_vector_destroy(&store->entries);
        litryn_deallocate(a, store, sizeof(*store), _Alignof(litryn_story_store));
    }
}

struct litryn_story_store_mark
{
    litryn_vector shared, pages, entries; /* entries hold a reference on each result. */
};

static void mark_entries_release(litryn_vector *entries)
{
    const story_entry *e = entries->data;
    for (size_t i = 0; i < entries->length; ++i)
    {
        story_result_release(e[i].result);
    }
    litryn_vector_destroy(entries);
}

litryn_result litryn_story_store_mark_create(litryn_story_store *store,
                                             litryn_story_store_mark **out)
{
    if (!store || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_allocator a = store->allocator;
    litryn_story_store_mark *m = NULL;
    TRY(litryn_allocate(a, sizeof(*m), _Alignof(litryn_story_store_mark), (void **)&m));
    memset(m, 0, sizeof(*m));
    litryn_result r = litryn_native_publication_vector_copy(&m->shared, &store->shared, a);
    if (r == LITRYN_OK)
    {
        r = litryn_native_publication_vector_copy(&m->pages, &store->pages, a);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&m->entries, a, sizeof(story_entry), _Alignof(story_entry));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_reserve_exact(&m->entries, store->entries.length);
    }
    const story_entry *e = store->entries.data;
    for (size_t i = 0; r == LITRYN_OK && i < store->entries.length; ++i)
    {
        if (e[i].result)
        {
            ++e[i].result->references;
            /* A continuation is not marked: the store put back has none. */
            story_entry copy = e[i];
            copy.continued = NULL;
            copy.continued_bytes = 0;
            copy.held = false;
            (void)litryn_vector_append(&m->entries, &copy, 1); /* Reserved. */
        }
    }
    if (r != LITRYN_OK)
    {
        mark_entries_release(&m->entries);
        litryn_vector_destroy(&m->shared);
        litryn_vector_destroy(&m->pages);
        litryn_deallocate(a, m, sizeof(*m), _Alignof(litryn_story_store_mark));
        return r;
    }
    *out = m;
    return LITRYN_OK;
}

litryn_result litryn_story_store_restore(litryn_story_store *store,
                                         const litryn_story_store_mark *m)
{
    if (!store || !m)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Room first, so that a failure leaves the store as it is. */
    TRY(litryn_vector_reserve(&store->shared, m->shared.length));
    TRY(litryn_vector_reserve(&store->pages, m->pages.length));
    TRY(litryn_vector_reserve(&store->entries, m->entries.length));
    store_clear(store);
    store->shared.length = store->pages.length = 0;
    (void)litryn_vector_append(&store->shared, m->shared.data, m->shared.length);
    (void)litryn_vector_append(&store->pages, m->pages.data, m->pages.length);
    const story_entry *e = m->entries.data;
    for (size_t i = 0; i < m->entries.length; ++i)
    {
        ++e[i].result->references;
        (void)litryn_vector_append(&store->entries, &e[i], 1);
    }
    /* Counted as they are now: a continuation ended since frees bytes its result was counted
     * with when marked. */
    store->retained_bytes = 0;
    for (size_t i = 0; i < m->entries.length; ++i)
    {
        store->retained_bytes += e[i].result->bytes;
    }
    return LITRYN_OK;
}

void litryn_story_store_mark_release(litryn_story_store *store, litryn_story_store_mark *m)
{
    if (store && m)
    {
        mark_entries_release(&m->entries);
        litryn_vector_destroy(&m->shared);
        litryn_vector_destroy(&m->pages);
        litryn_deallocate(store->allocator, m, sizeof(*m), _Alignof(litryn_story_store_mark));
    }
}

/* Where each `\\page-number` the story's own text read was set: its generated text's first
 * logical byte, found by its context's owner, the reading invocation, in a local display line. One
 * not set (overset) records no line, and its key is in no table. */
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
    now->record_publication = 0;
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
    now->record_publication = old.publication;
    return LITRYN_OK;
}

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
        size_t at = 0;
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
            const size_t start = litryn_text_display_line_logical_start(&display, line);
            if (logical >= start &&
                logical - start < litryn_text_display_line_placed(&display, line)->logical_length)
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

/* Lists a story's calls to no command and problems in the report, each once (a style's option
 * left out is met by each story its style reaches), their origins moved by `shift` and their names
 * held in `names`, which the story's result may not outlive. */
static litryn_result unknown_add(litryn_native_publication_report *report,
                                 const litryn_semantic_issue *issues, size_t count,
                                 litryn_i64 shift, litryn_held_text *names)
{
    const size_t room = sizeof(report->unknown) / sizeof(report->unknown[0]);
    for (size_t u = 0; u < count; ++u)
    {
        litryn_semantic_issue met = issues[u];
        met.origin.start = (size_t)((litryn_i64)met.origin.start + shift);
        bool listed = false;
        for (size_t k = 0; k < report->unknown_count && k < room; ++k)
        {
            listed |= report->unknown[k].kind == met.kind && report->unknown[k].code == met.code &&
                      report->unknown[k].origin.source_entry == met.origin.source_entry &&
                      report->unknown[k].origin.start == met.origin.start;
        }
        if (listed)
        {
            continue;
        }
        if (report->unknown_count < room)
        {
            TRY(litryn_held_text_copy(names, met.label, &met.label));
            report->unknown[report->unknown_count] = met;
        }
        ++report->unknown_count;
    }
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
    const litryn_semantic_entry *entries = index->entries.data;
    size_t first = 0;
    for (size_t e = 0; e < index->entries.length; ++e)
    {
        const litryn_semantic_entry *entry = &entries[e];
        if (!e || entries[e - 1].story != entry->story)
        {
            first = e; /* A story's entries are one stretch. */
        }
        const size_t story = entry->story;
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
            .entry = e, .page = graph->frames[litryn_text_display_line_frame(&display, line)].page};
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

static litryn_result produce(litryn_native_publication *p,
                             const litryn_native_publication_request *q,
                             const litryn_publishing_view *graph,
                             litryn_native_publication_report *report)
{
    TRY(litryn_vector_init(&p->children, p->allocator, sizeof(publication_child),
                           _Alignof(publication_child)));
    TRY(litryn_vector_init(&p->source, p->allocator, 1, 1));
    TRY(litryn_vector_reserve(&p->children, graph->story_count));
    TRY(litryn_vector_reserve(&p->source, q->document.source_length));
    TRY(litryn_source_copy(q->document.document.source, q->document.revision, 0,
                           q->document.source_length, p->source.data));
    p->source.length = q->document.source_length;
    p->request = *q;
    p->request.document.document.publishing = NULL;
    p->request.reuse = NULL; /* The caller's, read only while this produces. */
    p->request.reuse_count = 0;
    p->request.marks = NULL; /* The caller's, read only while this produces. */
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
    const litryn_native_presentation **owners = p->owners.data;
    bool *retained = p->retained.data;
    litryn_story_store *store = q->reference_search ? NULL : q->stories;
    if (store)
    {
        /* An input every story reads changed: nothing retained can be trusted. Pages or the
         * number of stories alone changed: no story is replayed whole, but each last result stays
         * the one its story's capture takes proven pages and lines from. */
        litryn_vector shared = {0};
        litryn_vector pages = {0};
        TRY(litryn_vector_init(&shared, p->allocator, 1, 1));
        litryn_result r = litryn_vector_init(&pages, p->allocator, 1, 1);
        if (r == LITRYN_OK)
        {
            r = litryn_native_publication_shared_key(q, graph, &shared);
        }
        if (r == LITRYN_OK)
        {
            r = litryn_native_publication_pages_key(graph, &pages);
        }
        if (r == LITRYN_OK && !same_key(&shared, &store->shared))
        {
            store_clear(store);
            r = key_replace(&store->shared, &shared);
        }
        if (r == LITRYN_OK && !same_key(&pages, &store->pages))
        {
            store_unkeyed(store);
            r = key_replace(&store->pages, &pages);
        }
        litryn_vector_destroy(&pages);
        litryn_vector_destroy(&shared);
        TRY(r);
    }
    TRY(litryn_vector_init(&p->placed, p->allocator, sizeof(litryn_semantic_placement),
                           _Alignof(litryn_semantic_placement)));
    for (size_t i = 0; i < graph->story_count; ++i)
    {
        if (i == graph->source_story_count)
        {
            /* Every text owner is composed: where their headings were set is known. */
            TRY(place_headings(p, q, graph, owners));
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
        const bool eligible = store != NULL;
        /* Repeated text has its record as its declaration, and reads its page number, which its
         * frame's page in the key states. */
        const size_t declared = graph->stories[i].instance ? graph->stories[i].whole.start
                                                           : graph->stories[i].declaration.start;
        litryn_vector key = {0};
        size_t entry = SIZE_MAX;
        size_t alternate = SIZE_MAX;
        if (eligible)
        {
            TRY(litryn_vector_init(&key, store->allocator, 1, 1));
            const litryn_result keyed = litryn_native_publication_story_key(
                q, graph, i, i >= graph->source_story_count ? &p->placements : NULL, &key);
            if (keyed != LITRYN_OK)
            {
                litryn_vector_destroy(&key);
                return keyed;
            }
            const story_entry *entries = store->entries.data;
            for (size_t k = 0; k < store->entries.length; ++k)
            {
                if (entries[k].result && !strcmp(entries[k].result->id, graph->stories[i].id))
                {
                    *(entries[k].assumed ? &alternate : &entry) = k;
                }
            }
        }
        if (entry != SIZE_MAX || alternate != SIZE_MAX)
        {
            litryn_story_result *kept = NULL;
            bool admitted = false;
            const size_t candidates[2] = {entry, alternate};
            for (size_t c = 0; c < 2 && !admitted; ++c)
            {
                if (candidates[c] == SIZE_MAX)
                {
                    continue;
                }
                kept = ((story_entry *)store->entries.data)[candidates[c]].result;
                if (kept->key.length == key.length &&
                    !memcmp(kept->key.data, key.data, key.length) &&
                    reads_hold(&p->pages, &kept->reads) && covers(kept, p->stop, q))
                {
                    const litryn_result replayed = story_retained(p, report, kept, &admitted);
                    if (replayed != LITRYN_OK)
                    {
                        litryn_vector_destroy(&key);
                        return replayed;
                    }
                }
            }
            if (admitted)
            {
                /* The same stop again keeps what its captures past it continue. */
                if (entry != SIZE_MAX)
                {
                    story_entry *e = (story_entry *)store->entries.data + entry;
                    e->held |= e->continued && same_key(&e->continued->key, &key);
                }
                litryn_vector_destroy(&key);
                report->document = kept->document;
                report->native = kept->report;
                /* Its counts stand for it; its time was spent in the publication that captured it.
                 */
                litryn_native_report replayed_report = kept->report;
                memset(replayed_report.cpu_us, 0, sizeof(replayed_report.cpu_us));
                report->native = replayed_report;
                TRY(report_add(&report->total, &replayed_report));
                publication_child owned = {.shared = kept,
                                           .current = &kept->native,
                                           .retained = true,
                                           .shift = (litryn_i64)declared - (litryn_i64)kept->start};
                ++kept->references;
                owned.declaration = graph->stories[i].declaration;
                owned.page = story_page(graph, i);
                litryn_result appended =
                    litryn_held_text_copy(&p->names, graph->stories[i].id, &owned.id);
                if (appended == LITRYN_OK)
                {
                    appended = reads_add(&p->page_reads, &kept->reads, owned.shift, &p->page_names);
                }
                if (appended == LITRYN_OK)
                {
                    appended = fields_add(&p->fields, &kept->fields, i, &p->page_names);
                }
                /* Its problems are listed as when it was captured, where its source now stands. */
                report->problems += kept->problems;
                if (appended == LITRYN_OK)
                {
                    appended = unknown_add(report, kept->unknown.data, kept->unknown.length,
                                           owned.shift, &p->names);
                }
                if (appended == LITRYN_OK)
                {
                    appended = litryn_vector_append(&p->children, &owned, 1);
                }
                if (appended != LITRYN_OK)
                {
                    story_result_release(kept);
                    return appended;
                }
                owners[i] = &kept->native;
                retained[i] = true;
                ++report->completed;
                ++report->stories_retained;
                continue;
            }
        }
        /* A stopped capture of the same inputs: this one, wanting more pages, continues its
         * layout (PUBLISHING "Pending pages"). */
        const litryn_story_result *continuing = NULL;
        if (entry != SIZE_MAX && q->pages != LITRYN_PUBLICATION_REUSE_OFF)
        {
            const litryn_story_result *c =
                ((const story_entry *)store->entries.data)[entry].continued;
            if (c && c->native.continuation && same_key(&c->key, &key) &&
                reads_hold(&p->pages, &c->reads))
            {
                continuing = c;
            }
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
        if (eligible && q->pages != LITRYN_PUBLICATION_REUSE_OFF)
        {
            const litryn_story_result *last =
                entry != SIZE_MAX ? ((const story_entry *)store->entries.data)[entry].result : NULL;
            request.text = (litryn_text_reuse){
                .previous = last && last->lineage == q->authored_lineage ? last->chunks : NULL,
                .locate = litryn_native_publication_locate_text,
                .locate_user = (void *)(uintptr_t)request.document.authored,
                .chunks = store->allocator};
            litryn_native_publication_take_change(&request, q, last);
        }
        else
        {
            /* A view may move to a later publication with its frame: never this one's own
             * counting allocator. */
            request.text.chunks = p->caller;
        }
        litryn_document_report document = {0};
        litryn_result r = litryn_document_evaluate(p->allocator, &request, &document);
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
        const size_t calls = r == LITRYN_OK ? litryn_document_call_count(document.result) : 0;
        if (r == LITRYN_OK)
        {
            r = document_debit(&report->document_remaining, &document, calls);
        }
        if (r == LITRYN_OK)
        {
            report->problems += litryn_document_problem_count(document.result);
            const size_t unknown = litryn_document_unknown_count(document.result);
            r = unknown_add(report, unknown ? litryn_document_unknown(document.result, 0) : NULL,
                            unknown, 0, &p->names);
        }
        if (r == LITRYN_OK)
        {
            r = reads_add(&p->page_reads, &p->story_reads, 0, &p->page_names);
        }
        /* Retain only what nothing outside its key can change: no extension ran for it. */
        litryn_story_result *made = NULL;
        /* Nor a needs-trust stand-in: trusted, the same key holds what its call makes. A
         * problem's stand-in is its bytes, and whether a call names a command is the declarations'
         * (the shared key's), so it is retained, and its paragraphs reused, as any text. */
        /* Nor one that read a declaration's option as not written: its key holds the text, not
         * that option. */
        if (r == LITRYN_OK && eligible && !calls &&
            litryn_document_stand_in_count(document.result) ==
                litryn_document_problem_count(document.result) &&
            !litryn_document_left_out(document.result))
        {
            r = litryn_allocate(store->allocator, sizeof(*made), _Alignof(litryn_story_result),
                                (void **)&made);
            if (r == LITRYN_OK)
            {
                memset(made, 0, sizeof(*made));
                made->store = store;
                made->references = 1;
                made->charged = p;
                made->key = key;
                key = (litryn_vector){0};
                made->start = declared;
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
            r = r == LITRYN_OK ? litryn_vector_init(&made->unknown, child_allocator,
                                                    sizeof(litryn_semantic_issue),
                                                    _Alignof(litryn_semantic_issue))
                               : r;
            made->problems = litryn_document_problem_count(document.result);
            for (size_t u = 0; r == LITRYN_OK && u < litryn_document_unknown_count(document.result);
                 ++u)
            {
                litryn_semantic_issue issue = *litryn_document_unknown(document.result, u);
                r = litryn_held_text_copy(&made->page_names, issue.label, &issue.label);
                r = r == LITRYN_OK ? litryn_vector_append(&made->unknown, &issue, 1) : r;
            }
        }
        /* The story's last result, still held by its entry until this capture replaces it, stopped
         * or whole: every stage reads that one capture (a pending page of it offers nothing). */
        const story_entry *was = entry != SIZE_MAX && q->pages != LITRYN_PUBLICATION_REUSE_OFF
                                     ? (const story_entry *)store->entries.data + entry
                                     : NULL;
        litryn_story_result *previous_result = was ? was->result : NULL;
        /* A continued layout reads the presentation its capture read. */
        previous_result = continuing ? continuing->continued_from : previous_result;
        const litryn_native_presentation *previous =
            previous_result ? &previous_result->native : NULL;
        litryn_native_presentation child = {0};
        const litryn_layout_unit held = i < q->hold_measure_count ? q->hold_measures[i] : 0;
        /* A field in a text's own words is keyed by its place there, which the edit may move. */
        if (r == LITRYN_OK && q->hold_measures &&
            (!held || !previous || previous_result->fields.length))
        {
            report->native.layout = (litryn_text_layout_report){.placement_stopped = true};
            r = LITRYN_ERROR_LIMIT;
        }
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
                .reuse = q->reuse ? q->reuse[i] : NULL,
                .capture_limits = &report->capture_remaining,
                .reference_search = q->reference_search,
                .work = q->work,
                .ids = q->ids,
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
        }
        if (r == LITRYN_OK && continuing && child.layout_continued)
        {
            r = continued_records(child_allocator, &continuing->native, &child);
        }
        capture_input input = {0};
        if (r == LITRYN_OK)
        {
            litryn_text_itemization_view items;
            r = litryn_text_itemization_get(
                litryn_content_realization_items(litryn_document_realization(document.result)),
                &items);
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
                    const litryn_vector story_fields = {.data =
                                                            (page_field *)p->fields.data + first,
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
        }
        if (r == LITRYN_OK)
        {
            report->native.edge_targets = child.interaction.edge_targets;
            r = capture_debit(&report->capture_remaining, &report->projection_remaining, &input,
                              &child, &report->native);
        }
        litryn_document_destroy(document.result);
        litryn_document_report_release(&document);
        litryn_vector_destroy(&key);
        if (r == LITRYN_OK)
        {
            r = report_add(&report->total, &report->native);
        }
        /* A story its sources stopped later raises the stop of every story after it. */
        litryn_text_display_view stopped;
        if (r == LITRYN_OK && p->stop && child.frame &&
            litryn_text_display_get(litryn_render_frame_display(child.frame), &stopped) ==
                LITRYN_OK &&
            stopped.sources_exact > p->stop)
        {
            p->stop = stopped.sources_exact;
        }
        if (r == LITRYN_OK)
        {
            publication_child owned = {.declaration = graph->stories[i].declaration,
                                       .page = story_page(graph, i)};
            r = litryn_held_text_copy(&p->names, graph->stories[i].id, &owned.id);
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
            litryn_native_presentation_destroy(&child);
            if (made)
            {
                made->native = (litryn_native_presentation){0};
                made->charged = p;
                story_result_release(made);
            }
            return r;
        }
        publication_child *last = (publication_child *)p->children.data + i;
        last->current = made ? &made->native : &last->native;
        owners[i] = last->current;
        if (made)
        {
            /* The charge stays on this publication's books; the bytes now outlive it. A result
             * that read page values the first pass assumed is kept beside the story's settled
             * one, as is one composed beside the first pass's wraps (none) while objects with a
             * wrap settle; a story that reads none of either needs no assumed result. */
            made->charged = NULL;
            const bool assumed = (!p->pages.placed && made->reads.length) || q->wraps_provisional;
            size_t slot = assumed ? alternate : entry;
            if (!made->reads.length && alternate != SIZE_MAX && !q->wraps_settling)
            {
                store_drop(store, alternate);
            }
            /* The continued result: kept while this one is stopped and continued it, replaced by
             * this one when its own capture keeps a continuation, else dropped. */
            story_entry *at = slot != SIZE_MAX ? (story_entry *)store->entries.data + slot : NULL;
            litryn_story_result *continued = at && !assumed ? continued_take(store, at) : NULL;
            const bool counted = continued && continued == at->result;
            const bool pending = !covers(made, 0, NULL);
            const bool replaced = !assumed && pending && made->native.continuation;
            if (replaced || !pending || !report->native.layout_continued)
            {
                continued_release(store, continued, counted);
                continued = NULL;
            }
            if (replaced)
            {
                continued = made;
                ++made->references;
            }
            continuation_end(store, replaced ? NULL : made, false);
            if (slot != SIZE_MAX)
            {
                store_drop(store, slot);
            }
            else
            {
                const story_entry *entries = store->entries.data;
                for (slot = 0; slot < store->entries.length && entries[slot].result; ++slot)
                {
                }
                /* A store that cannot grow only retains less. */
                const story_entry empty = {0};
                if (slot == store->entries.length &&
                    litryn_vector_append(&store->entries, &empty, 1) != LITRYN_OK)
                {
                    slot = SIZE_MAX;
                }
            }
            const size_t id_bytes = strlen(graph->stories[i].id) + 1;
            /* Kept beside the entry's results: the continued one when not this one, and the one
             * whose presentation its continuation reads when it is neither. */
            const litryn_story_result *from = continued ? continued->continued_from : NULL;
            const size_t apart = (continued && continued != made ? continued->bytes : 0) +
                                 (from && from != made && from != continued ? from->bytes : 0);
            if (slot != SIZE_MAX && apart <= store->limit - store->retained_bytes &&
                made->bytes <= store->limit - store->retained_bytes - apart &&
                (made->id ||
                 litryn_allocate(store->allocator, id_bytes, 1, (void **)&made->id) == LITRYN_OK))
            {
                if (!made->id_bytes)
                {
                    memcpy(made->id, graph->stories[i].id, id_bytes);
                    made->id_bytes = id_bytes;
                }
                ++made->references;
                story_entry *e = (story_entry *)store->entries.data + slot;
                e->result = made;
                e->assumed = assumed;
                store->retained_bytes += made->bytes;
                e->continued = continued;
                e->continued_bytes = continued ? apart : 0;
                e->held = continued != NULL;
                continued = NULL;
                store->retained_bytes += e->continued_bytes;
            }
            continued_release(store, continued, false);
        }
        ++report->completed;
        ++report->stories_captured;
    }
    /* Completed children do not make the aggregate publication ready. Resource,
     * geometry and inspection assembly failures belong to this scene stage. */
    report->native.phase = LITRYN_NATIVE_INSPECTION;
    /* An effect paint refuses (its pixels once text is set, content only paint sees) is located
     * at its option, as layout's refusals are. */
    litryn_native_scene_refusal refusal = {0};
    litryn_native_scene_effects effects = q->effects;
    effects.refusal = &refusal;
    effects.fonts = q->fonts;
    const litryn_result made = litryn_native_scene_create_retained(
        p->allocator, q->document.document.source, q->document.document.authored,
        q->document.document.publishing, q->publication, owners, retained, graph->story_count,
        q->resources, q->resource_count, q->scene, &effects, &p->scene);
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

    if (q->document.document.semantics)
    {
        litryn_native_scene_evaluated_issues(p->scene,
                                             q->document.document.semantics->issues.length);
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
            const size_t page = graph->frames[litryn_text_display_line_frame(&display, line)].page;
            if (page < graph->page_count)
            {
                /* A label set twice reads its first row (litryn_semantic_pages_order). */
                TRY(table_set(out, names, labels[k].label, graph->pages[page].label));
            }
        }
    }
    /* Every placed heading's, table's and figure's page, by its entry in the index its text read
     * (`#e<entry>`): what contents page numbers read. */
    const litryn_semantic_entry *entries = index ? index->entries.data : NULL;
    size_t cursor[3] = {0}; /* Where each kind's search of a story's placed ones goes on. */
    for (size_t e = 0, first = 0; entries && e < index->entries.length; ++e)
    {
        if (!e || entries[e - 1].story != entries[e].story)
        {
            first = e;
            cursor[0] = cursor[1] = cursor[2] = 0;
        }
        const size_t story = entries[e].story;
        const bool table = entries[e].kind == LITRYN_SEMANTIC_TABLE;
        const bool figure = entries[e].kind == LITRYN_SEMANTIC_FIGURE;
        if ((entries[e].kind != LITRYN_SEMANTIC_HEADING && !table && !figure) || story >= stories ||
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
        const size_t page = graph->frames[litryn_text_display_line_frame(&display, line)].page;
        if (page < graph->page_count)
        {
            char key[sizeof(LITRYN_SEMANTIC_PAGE_ENTRY) + 20];
            snprintf(key, sizeof(key), LITRYN_SEMANTIC_PAGE_ENTRY, e);
            TRY(table_set(out, names, key, graph->pages[page].label));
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
            page = graph->frames[row].page;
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
                page = graph->frames[litryn_text_display_line_frame(&display, 0)].page;
            }
        }
        if (page < graph->page_count)
        {
            TRY(table_set(out, names, id, graph->pages[page].label));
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
            graph->frames[litryn_text_display_line_frame(&display, fields[k].line)].page;
        if (page < graph->page_count)
        {
            TRY(table_set(out, names, fields[k].key, graph->pages[page].label));
        }
    }
    if (graph->page_count)
    {
        TRY(table_set(out, names, LITRYN_SEMANTIC_PAGE_COUNT,
                      graph->pages[graph->page_count - 1].label));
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
                                                      size_t story, litryn_paragraph_reuse *reuse)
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
            .exact_pages =
                shown.pending || shown.exact_pages < shown.page_count ? shown.exact_pages : 0,
            .exact_set = shown.pending != NULL,
            .exact_pending = shown.pending,
            .source_records = request.text.chunks,
            .direct_story = true,
            .reuse = reuse,
            .capture_limits = &q->capture,
            .work = q->work,
            .ids = q->ids};
        r = litryn_native_presentation_capture(
            p->allocator, document.result, request.document.source, q->syntax,
            request.document.authored, q->publication, &policy, q->projection, &child, &native);
    }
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
        !q->publication || !q->document.document.publishing ||
        (q->reuse == NULL) != (q->reuse_count == 0))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_view graph;
    TRY(litryn_publishing_get(q->document.document.publishing, &graph));
    if (q->reuse && q->reuse_count != graph.story_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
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
    continuations_settle(q->reference_search ? NULL : q->stories);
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
    *bytes = p->source.data;
    *length = p->source.length;
    return LITRYN_OK;
}
