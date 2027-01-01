/* The paragraphs a selection reaches as Properties, the toolbars and the menus show them: the
 * composition they are set in and what gives it, and what is written round them: their scopes, a
 * list, a caption, an element that takes a number, and a link round the words. */
#include "edit_general.h"
#include "live_session_internal.h"
#include "live_session_text_formats.h"
#include <string.h>

/* What a selection takes ------------------------------------------------------------------- */

bool litryn_live_paragraph_noted(const litryn_evaluated_snapshot *view, litryn_text_cursor *placed,
                                 litryn_typography_cursor *contexts, size_t paragraph)
{
    const size_t at = litryn_text_paragraph_at(&view->records, placed, paragraph).context;
    return litryn_typography_note_round(view->contexts, contexts, at, false) !=
           LITRYN_TYPOGRAPHY_NONE;
}

size_t litryn_live_paragraphs_taken_next(litryn_live_paragraphs_taken *t, size_t paragraph)
{
    do
    {
        ++paragraph;
    } while (!t->notes && paragraph <= t->last &&
             litryn_live_paragraph_noted(t->view, &t->placed, &t->contexts, paragraph));
    return paragraph;
}

litryn_result litryn_live_paragraphs_taken_get(const native_selection *proof,
                                               litryn_live_paragraphs_taken *out)
{
    const litryn_evaluated_snapshot *const view = &proof->view;
    const size_t ends[2] = {litryn_live_selection_paragraph(proof, proof->first_target),
                            litryn_live_selection_paragraph(proof, proof->last_target)};
    const bool back = ends[1] < ends[0]; /* The ends are in the source's order. */
    *out = (litryn_live_paragraphs_taken){.view = view, .first = ends[back], .last = ends[!back]};
    if (out->last >= view->paragraph_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* The last of several is one only where text of its own is selected, not just what a command
     * writes before it, a heading's number say. */
    const size_t start = litryn_text_paragraph_get(&view->records, out->last).logical_start;
    const size_t until = proof->logical + proof->logical_length;
    size_t text[2];
    if (out->last > out->first &&
        (until <= start || !litryn_live_targets_within(&proof->owner->edits, start, until, text)))
    {
        --out->last;
    }
    out->notes = litryn_live_paragraph_noted(view, &out->placed, &out->contexts, out->first);
    while (!out->notes &&
           litryn_live_paragraph_noted(view, &out->placed, &out->contexts, out->last))
    {
        --out->last;
    }
    return LITRYN_OK;
}

/* Whether paragraph `index` stands within the context `scope`. */
static bool stands_within(const litryn_evaluated_snapshot *view, size_t index, size_t scope)
{
    size_t at = litryn_text_paragraph_get(&view->records, index).context;
    /* Each context's parent stands nearer the root; the root is its own parent. */
    for (size_t steps = 0; at != scope && at < view->context_count && steps < view->context_count;
         ++steps)
    {
        const size_t parent =
            litryn_typography_parent(view->contexts, litryn_evaluated_context(view, at), at);
        if (parent == at)
        {
            return false;
        }
        at = parent;
    }
    return at == scope;
}

/* Whether the line of equation `p` goes on behind its maths, to its number. */
static bool shows_number(const litryn_evaluated_snapshot *view, const litryn_text_paragraph *p)
{
    litryn_text_cursor chunk = {0};
    bool maths = false;
    bool behind = false;
    for (size_t i = p->first_mapping; i < p->first_mapping + p->mapping_count; ++i)
    {
        const litryn_text_mapping m = litryn_text_mapping_at(&view->records, &chunk, i);
        const bool object = m.role == LITRYN_TEXT_ITEM_OBJECT;
        behind |= maths && !object && m.logical_length;
        maths |= object;
    }
    return behind;
}

litryn_result litryn_live_placed_get(const litryn_live_session *s, const native_selection *proof,
                                     const litryn_live_paragraphs_taken *taken, size_t paragraph,
                                     litryn_live_placed *out)
{
    const litryn_evaluated_snapshot *const view = &proof->view;
    const litryn_text_paragraph p = litryn_text_paragraph_get(&view->records, paragraph);
    const unsigned apart = LITRYN_TYPOGRAPHY_OBJECT_ANCHORED;
    *out = (litryn_live_placed){.call = litryn_authored_handle_null(), .last = paragraph};
    if (p.record->object && (p.record->object_place & apart) &&
        !(p.record->object_place & LITRYN_TYPOGRAPHY_OBJECT_BESIDE))
    {
        out->call = p.owner;
    }
    size_t at = p.context;
    for (size_t steps = 0; at < view->context_count && steps < view->context_count; ++steps)
    {
        const litryn_typography_context *const c = litryn_evaluated_context(view, at);
        litryn_authored_construct_info construct = {0};
        const bool written = c->identity.domain == LITRYN_FLOW_AUTHORED &&
                             litryn_authored_handle_is_valid(c->owner) &&
                             litryn_authored_result_construct(document_authored(s), c->owner,
                                                              &construct) == LITRYN_OK;
        const litryn_authored_core_form core = construct.core_form;
        const bool table = written && core == LITRYN_AUTHORED_CORE_TABLE;
        const bool figure = written && core == LITRYN_AUTHORED_CORE_FIGURE;
        if (table || figure || (written && core == LITRYN_AUTHORED_CORE_EQUATION))
        {
            size_t last = paragraph;
            while (last <= taken->last && last + 1 < view->paragraph_count &&
                   stands_within(view, last + 1, at))
            {
                ++last;
            }
            bool whole =
                last <= taken->last && (!paragraph || !stands_within(view, paragraph - 1, at));
            if (whole && table && taken->first == paragraph && taken->last == last)
            {
                /* Nothing beside it: the table, where all of its text is selected, and not the
                 * text of its one cell. */
                const litryn_text_paragraph end = litryn_text_paragraph_get(&view->records, last);
                whole = last > paragraph && proof->logical <= p.logical_start &&
                        proof->logical + proof->logical_length >=
                            end.logical_start + end.logical_length;
            }
            /* A figure's picture is the figure, its caption selected with it or not. */
            if (whole || (figure && p.record->object && !(p.record->object_place & apart)))
            {
                *out =
                    (litryn_live_placed){.call = c->owner,
                                         .last = whole ? last : paragraph,
                                         .numbered = !table && !figure && shows_number(view, &p)};
            }
        }
        const size_t parent = litryn_typography_parent(view->contexts, c, at);
        if (parent == at)
        {
            break;
        }
        at = parent;
    }
    /* Its own options are this source's to write where its call is written in it. */
    litryn_authored_origin origin = {0};
    const bool held =
        litryn_authored_handle_is_valid(out->call) &&
        litryn_edit_node_whole(document_authored(s), out->call, &origin) == LITRYN_OK &&
        !origin.source_entry;
    *out = held ? *out
                : (litryn_live_placed){.call = litryn_authored_handle_null(), .last = paragraph};
    return LITRYN_OK;
}

unsigned litryn_live_cell_turn(const litryn_evaluated_snapshot *view,
                               litryn_typography_cursor *contexts, size_t paragraph)
{
    const litryn_typography_table_place at = litryn_typography_table_of(
        view->contexts, contexts, litryn_text_paragraph_get(&view->records, paragraph).context);
    return at.cell ? at.cell->turn : 0;
}

/* The composition paragraphs are set in ------------------------------------------------------ */

/* Compare the closed semantic values, never padding or borrowed identities. */
static unsigned composition_difference(const litryn_composition_spec *a,
                                       const litryn_composition_spec *b)
{
    unsigned different = 0;
#define DIFFERENT(field, member) \
    do \
    { \
        if (a->member != b->member) \
            different |= 1u << (field); \
    } while (0)
    DIFFERENT(LITRYN_COMPOSITION_ALIGNMENT, justify);
    DIFFERENT(LITRYN_COMPOSITION_ALIGNMENT, placement);
    DIFFERENT(LITRYN_COMPOSITION_HYPHENATION, hyphenation);
    for (size_t i = 0; i < 3; ++i)
    {
        DIFFERENT(LITRYN_COMPOSITION_WORD_SPACING_MIN + i, word_spacing[i]);
        DIFFERENT(LITRYN_COMPOSITION_GLYPH_SCALING_MIN + i, glyph_scaling[i]);
        DIFFERENT(LITRYN_COMPOSITION_LETTER_SPACING_MIN + i, letter_spacing[i]);
    }
    DIFFERENT(LITRYN_COMPOSITION_PROTRUSION, protrusion);
    DIFFERENT(LITRYN_COMPOSITION_DIRECTION, direction);
    DIFFERENT(LITRYN_COMPOSITION_COMPOSER, composer);
    DIFFERENT(LITRYN_COMPOSITION_PROTRUSION_AMOUNTS, protrusion_amounts);
    for (size_t i = 0; i < sizeof(a->scoring) / sizeof(*a->scoring); ++i)
    {
        DIFFERENT(LITRYN_COMPOSITION_LINE_PENALTY + i, scoring[i]);
    }
#undef DIFFERENT
    return different;
}

/* A generated paragraph (doc.block) or a text owner's implicit scope has no options call.
 * Typography has already applied the scope to its enclosing composition and style. */
static const litryn_composition_spec *implicit_scope(const litryn_typography_context *c, size_t at,
                                                     litryn_authored_handle body)
{
    if (!at || !c || !c->paragraph_composition.present)
    {
        return NULL;
    }
    const bool own = c->identity.domain == LITRYN_FLOW_AUTHORED &&
                     litryn_authored_handle_is_valid(body) &&
                     litryn_authored_handle_equal(c->owner, body);
    return c->identity.domain == LITRYN_FLOW_GENERATED || own ? &c->paragraph_composition : NULL;
}

/* The scope enclosing the scope `at`: its parent's, zero for none. */
static size_t scope_round(const litryn_evaluated_snapshot *v, size_t at)
{
    return litryn_evaluated_scope(
        v, litryn_typography_parent(v->contexts, litryn_evaluated_context(v, at), at));
}

/* The paragraph scopes enclosing `context`'s own, the outermost first (LANGUAGE §6 step 4),
 * each its style and own options as typography read them; *out is allocated when *count is
 * nonzero. An implicit scope supplies its resolved composition in place of own options. */
static litryn_result enclosing_layers(litryn_allocator a, const litryn_evaluated_snapshot *v,
                                      size_t context, litryn_authored_handle body,
                                      litryn_composition_layer **out, size_t *count)
{
    *out = NULL;
    *count = 0;
    const size_t own = litryn_evaluated_scope(v, context);
    size_t n = 0;
    for (size_t at = own; at && at < v->context_count;)
    {
        const size_t next = scope_round(v, at);
        if (next >= at)
        {
            if (next)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            break;
        }
        n += next != 0;
        at = next;
    }
    if (!n)
    {
        return LITRYN_OK;
    }
    litryn_composition_layer *layers = NULL;
    if (n > SIZE_MAX / sizeof(*layers))
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_result r = litryn_allocate(a, n * sizeof(*layers), _Alignof(litryn_composition_layer),
                                      (void **)&layers);
    if (r != LITRYN_OK)
    {
        return r;
    }
    size_t i = n;
    for (size_t at = own; i; at = scope_round(v, at))
    {
        if (at == own)
        {
            continue;
        }
        const litryn_typography_context *c = litryn_evaluated_context(v, at);
        const litryn_composition_spec *implicit = implicit_scope(c, at, body);
        layers[--i] = (litryn_composition_layer){
            .placed = c->table_kind == 1,
            .style = c->paragraph_style[0] ? c->paragraph_style : NULL,
            .local = implicit ? litryn_authored_handle_null() : c->local_composition,
            .implicit = implicit};
    }
    *out = layers;
    *count = n;
    return LITRYN_OK;
}

static litryn_result paragraph_settings(litryn_live_session *s, litryn_live_edit_target id,
                                        litryn_live_composition_state *out,
                                        litryn_live_paragraph_chain *chain)
{
    if (!out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    native_selection proof;
    litryn_result r = litryn_live_selection_get(s, id, &proof);
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_live_paragraphs_taken taken;
    litryn_publishing_report graph = {0};
    r = litryn_live_paragraphs_taken_get(&proof, &taken);
    r = r == LITRYN_OK ? litryn_live_publishing(s, &graph) : r;
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = graph.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(graph.result, &view)
                                                     : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* The selection proved an occurrence. Each copy of a repeated text has the same body,
     * but its layers are those of the occurrence on the selected page. */
    const size_t story = proof.story;
    litryn_authored_handle body = litryn_authored_handle_null();
    if (r == LITRYN_OK)
    {
        const litryn_publishing_story *const definition =
            litryn_publishing_story_at(graph.result, story).definition;
        if (!definition ||
            !litryn_authored_handle_equal(definition->body, proof.view.story_content))
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        else if (definition->look)
        {
            body = definition->body;
        }
    }
    litryn_live_composition_state state = {0};
    /* A paragraph's settings are its context's: each distinct context resolves once, under its
     * own per-declaration budget, so any selection costs its contexts, not its paragraphs
     * (DEVELOPMENT "No artificial limits"). */
    bool *seen = NULL;
    if (r == LITRYN_OK && proof.view.context_count)
    {
        r = litryn_allocate(s->allocator, proof.view.context_count, 1, (void **)&seen);
        if (r == LITRYN_OK)
        {
            memset(seen, 0, proof.view.context_count);
        }
    }
    for (size_t i = taken.first; r == LITRYN_OK && i <= taken.last;
         i = litryn_live_paragraphs_taken_next(&taken, i))
    {
        const litryn_text_paragraph paragraph = litryn_text_paragraph_get(&proof.view.records, i);
        const size_t context = paragraph.context;
        ++state.paragraphs;
        if (context >= proof.view.context_count)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        /* Itemization resolves a text owner's built-in alignment per paragraph. Even
         * paragraphs sharing a context can differ where only one contains a tab. */
        const litryn_composition_spec *shown = &paragraph.record->paragraph_composition;
        if (seen[context])
        {
            if (litryn_authored_handle_is_valid(body) && shown->present &&
                state.resolution.spec.placement != shown->placement)
            {
                state.mixed |= 1u << LITRYN_COMPOSITION_ALIGNMENT;
            }
            continue;
        }
        seen[context] = true;
        const litryn_typography_context *c = litryn_evaluated_context(&proof.view, context);
        const size_t scope = litryn_typography_scope(proof.view.contexts, c, context);
        const litryn_typography_context *scoped = litryn_evaluated_context(&proof.view, scope);
        litryn_flow_budget budget = {.max_visits = 100000, .max_bytes = 1000000};
        litryn_composition_resolution resolved;
        litryn_composition_layer *layers = NULL;
        size_t layer_count = 0;
        r = enclosing_layers(s->allocator, &proof.view, context, body, &layers, &layer_count);
        const litryn_composition_spec *implicit = implicit_scope(scoped, scope, body);
        const char *own_style = scope && c->paragraph_style[0] ? c->paragraph_style : NULL;
        const litryn_authored_handle own_local =
            scope && !implicit ? c->local_composition : litryn_authored_handle_null();
        if (r == LITRYN_OK)
        {
            r = chain && i == taken.first
                    ? litryn_composition_resolve_chain(
                          s->allocator, s->source, proof.owner->edits.identity.source_id,
                          document_authored(s), &budget, graph.result, story, layers, layer_count,
                          own_style, own_local, implicit, &resolved, &chain->chain)
                    : litryn_composition_resolve_enclosed(
                          s->allocator, s->source, proof.owner->edits.identity.source_id,
                          document_authored(s), &budget, graph.result, story, layers, layer_count,
                          own_style, own_local, implicit, &resolved);
        }
        if (layers)
        {
            litryn_deallocate(s->allocator, layers, layer_count * sizeof(*layers),
                              _Alignof(litryn_composition_layer));
        }
        if (r != LITRYN_OK)
        {
            break;
        }
        if (resolved.spec.placement == LITRYN_COMPOSITION_PLACE_PARTS)
        {
            resolved.spec.placement = shown->placement;
        }
        if (chain && i == taken.first)
        {
            chain->resolution = resolved;
            chain->story = story;
            chain->heading_level = paragraph.record->heading_level;
            if (scope)
            {
                chain->named = c->paragraph_style;
            }
        }
        size_t style = 0;
        for (size_t j = 0; scope && j < view.style_count; ++j)
        {
            if (!strcmp(c->paragraph_style, view.styles[j].id))
            {
                style = j + 1;
            }
        }
        if (i == taken.first)
        {
            state.resolution = resolved;
            state.style = style;
        }
        else
        {
            state.mixed |= composition_difference(&state.resolution.spec, &resolved.spec);
            state.style_mixed |= state.style != style;
            for (size_t field = 0; field < LITRYN_COMPOSITION_FIELD_COUNT; ++field)
            {
                if (state.resolution.scopes[field] != resolved.scopes[field] ||
                    !litryn_authored_handle_equal(state.resolution.values[field],
                                                  resolved.values[field]))
                {
                    state.scope_mixed |= 1u << field;
                }
            }
        }
    }
    if (seen)
    {
        litryn_deallocate(s->allocator, seen, proof.view.context_count, 1);
    }
    litryn_publishing_report_destroy(&graph);
    if (r == LITRYN_OK)
    {
        *out = state;
    }
    return r;
}

litryn_result litryn_live_paragraph_settings(litryn_live_session *s, litryn_live_edit_target id,
                                             litryn_live_composition_state *out)
{
    return paragraph_settings(s, id, out, NULL);
}

litryn_result litryn_live_paragraph_suppliers(litryn_live_session *s, litryn_live_edit_target id,
                                              litryn_live_paragraph_chain *out)
{
    litryn_live_composition_state ignored;
    if (!out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_live_paragraph_chain){.named = ""};
    return paragraph_settings(s, id, &ignored, out);
}

/* The scope `*scope` as written: a bare cell's paragraph, which `for: \\cell` styles make a
 * scope of its own (LANGUAGE §8), stands in its row's. */
litryn_result litryn_live_written_scope(litryn_live_session *s,
                                        const litryn_evaluated_snapshot *view, size_t *scope)
{
    if (!*scope || *scope >= view->context_count)
    {
        return LITRYN_OK;
    }
    const litryn_typography_context *c = litryn_evaluated_context(view, *scope);
    if (c->identity.domain != LITRYN_FLOW_AUTHORED || !litryn_authored_handle_is_valid(c->owner))
    {
        return LITRYN_OK;
    }
    litryn_authored_node_info node;
    const litryn_result r = litryn_authored_result_node(document_authored(s), c->owner, &node);
    const size_t parent = litryn_typography_parent(view->contexts, c, *scope);
    if (r == LITRYN_OK && node.kind == LITRYN_AUTHORED_PARAGRAPH && parent < view->context_count)
    {
        *scope = litryn_evaluated_scope(view, parent);
    }
    return r;
}

/* Whether context `at` stands in `scope`, or is it. */
static bool stands_in(const litryn_typography_store *store, litryn_typography_cursor *contexts,
                      size_t at, size_t scope)
{
    const litryn_typography_context *c = litryn_typography_context_in(store, contexts, at);
    while (c && at && at != scope)
    {
        at = litryn_typography_parent(store, c, at);
        c = litryn_typography_context_in(store, contexts, at);
    }
    return at == scope;
}

/* Whether a paragraph other than `index` stands in `scope`, or with `cell` in its table cell. */
static bool paragraph_beside(const litryn_evaluated_snapshot *view, size_t index, size_t scope,
                             bool cell)
{
    const litryn_typography_store *const store = view->contexts;
    litryn_typography_cursor contexts = {0};
    litryn_text_cursor placed = {0};
    const size_t own = litryn_text_paragraph_at(&view->records, &placed, index).context;
    const litryn_typography_context *c = litryn_typography_context_in(store, &contexts, own);
    const unsigned ordinal = c ? c->table_ordinal : 0;
    const size_t note = litryn_typography_note_round(store, &contexts, own, true);
    for (int side = -1; side <= 1; side += 2)
    {
        /* What stands in a scope stands together, the text of its footnotes among it. */
        bool aside = true;
        for (size_t i = index + (size_t)side; aside && i < view->paragraph_count; i += (size_t)side)
        {
            const litryn_text_paragraph p = litryn_text_paragraph_at(&view->records, &placed, i);
            const size_t in = litryn_typography_note_round(store, &contexts, p.context, true);
            aside = p.record->list_marker || (in != note && note == LITRYN_TYPOGRAPHY_NONE);
            c = litryn_typography_context_in(store, &contexts, p.context);
            if (!aside && in == note && (!cell || (c && c->table_ordinal == ordinal)) &&
                stands_in(store, &contexts, p.context, scope))
            {
                return true;
            }
        }
    }
    return false;
}

litryn_result litryn_live_scope_shared(const litryn_live_session *s, litryn_source_id id,
                                       const litryn_evaluated_snapshot *view, size_t index,
                                       size_t scope, bool cell, bool *out)
{
    *out = paragraph_beside(view, index, scope, cell);
    const litryn_typography_context *const c = litryn_evaluated_context(view, scope);
    if (*out || cell || !c)
    {
        return LITRYN_OK;
    }
    litryn_authored_node_info owner;
    litryn_result r = litryn_authored_result_node(document_authored(s), c->owner, &owner);
    if (r != LITRYN_OK || owner.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        *out = true;
        return r;
    }
    size_t whole[2];
    size_t body[2] = {0};
    bool own = false, single = true;
    r = litryn_live_call_extent(s, id, c->owner, whole, body, &own);
    r = r == LITRYN_OK && own
            ? litryn_general_edit_single(s->source, s->state.revision, s->syntax, body[0], &single)
            : r;
    *out = !single;
    return r;
}

litryn_result litryn_live_paragraph_scopes(litryn_live_session *s, litryn_live_edit_target id,
                                           litryn_source_id *source, litryn_vector *out,
                                           size_t *indents)
{
    if (!source || !out || !indents)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *indents = 0;
    native_selection proof;
    litryn_result r = litryn_live_selection_get(s, id, &proof);
    if (r != LITRYN_OK)
    {
        return r;
    }
    *source = proof.owner->edits.identity.source_id;
    litryn_live_paragraphs_taken taken;
    r = litryn_live_paragraphs_taken_get(&proof, &taken);
    if (r != LITRYN_OK || taken.first != taken.last)
    {
        return r;
    }
    const size_t index = taken.first;
    const size_t count = proof.view.context_count;
    const size_t context = litryn_text_paragraph_get(&proof.view.records, index).context;
    if (context >= count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_live_own_scope own;
    r = litryn_live_own_scope_get(s, &proof, index, &own);
    /* Whether the scopes from here out give the paragraph its indents: what stands in an item or a
     * quote with others has its own, none, in it. */
    bool given = true;
    /* Each scope's parent's scope encloses it, nearer the root (enclosing_layers). */
    size_t next = 0;
    for (size_t at = litryn_evaluated_scope(&proof.view, context); r == LITRYN_OK && at; at = next)
    {
        const litryn_typography_context *c = litryn_evaluated_context(&proof.view, at);
        next = c && litryn_typography_parent(proof.view.contexts, c, at) < count
                   ? scope_round(&proof.view, at)
                   : SIZE_MAX;
        if (next && next >= at)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const bool first = at == own.scope;
        given = given && (!c->list_item || (first && own.own));
        const bool here = given;
        given = given && c->indents_taken;
        if (c->identity.domain != LITRYN_FLOW_AUTHORED ||
            !litryn_authored_handle_is_valid(c->owner))
        {
            continue; /* A scope a script made. */
        }
        litryn_authored_node_info node;
        r = litryn_authored_result_node(document_authored(s), c->owner, &node);
        if (r == LITRYN_OK && node.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            continue; /* A bare cell's paragraph, its row's `for: \\cell` styles' scope. */
        }
        litryn_authored_construct_info construct;
        if (r == LITRYN_OK)
        {
            r = litryn_authored_result_construct(document_authored(s), c->owner, &construct);
        }
        if (r != LITRYN_OK)
        {
            return r;
        }
        litryn_live_paragraph_scope scope = {
            .call = c->owner,
            .style = c->paragraph_style,
            /* A bare cell's own is the \\cell a change writes round it, in its row's scope. */
            .own = first && own.own && construct.core_form != LITRYN_AUTHORED_CORE_ROW,
            .cell = construct.core_form == LITRYN_AUTHORED_CORE_CELL,
            .after = (unsigned char)(!litryn_publishing_indent_next_element(construct.core_form) ? 0
                                     : c->unindent_next ? 2
                                                        : 1)};
        r = litryn_vector_append(out, &scope, 1);
        *indents = here ? out->length : *indents;
    }
    *indents += given ? 1 : 0;
    return r;
}

/* Whether all of `words` stands in the text of `call`, its Content, as this source has it. */
static litryn_result text_holds(const litryn_authored_result *authored, litryn_authored_handle call,
                                const litryn_authored_edit_selection *words, bool *holds)
{
    *holds = false;
    litryn_authored_node_info info;
    litryn_result r = litryn_authored_result_node(authored, call, &info);
    for (size_t i = 0; r == LITRYN_OK && i < info.entry_count; ++i)
    {
        litryn_authored_entry entry;
        litryn_authored_origin whole = {0};
        r = litryn_authored_result_entry(authored, call, i, &entry);
        if (r == LITRYN_OK && entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
        {
            r = litryn_edit_node_whole(authored, entry.target, &whole);
        }
        *holds = *holds || (whole.length && !whole.source_entry && whole.start < words->start &&
                            words->start - whole.start + words->length < whole.length);
    }
    return r;
}

/* The nearest command round context `at` whose core form `wanted` admits and, given `words`, in
 * whose text they stand; `out` as it was for none. */
static litryn_result command_round(const litryn_live_session *s,
                                   const litryn_evaluated_snapshot *view, size_t at,
                                   bool (*wanted)(litryn_authored_core_form),
                                   const litryn_authored_edit_selection *words,
                                   litryn_authored_handle *out)
{
    const litryn_authored_result *const authored = document_authored(s);
    /* Each context's parent stands nearer the root; the root is its own parent. */
    for (size_t steps = 0; at < view->context_count && steps < view->context_count; ++steps)
    {
        const litryn_typography_context *const c = litryn_evaluated_context(view, at);
        litryn_authored_construct_info construct;
        /* A context a story, a frame or a page owns is no command's. */
        if (c->identity.domain == LITRYN_FLOW_AUTHORED &&
            litryn_authored_handle_is_valid(c->owner) &&
            litryn_authored_result_construct(authored, c->owner, &construct) == LITRYN_OK &&
            wanted(construct.core_form))
        {
            bool holds = !words;
            const litryn_result r =
                words ? text_holds(authored, c->owner, words, &holds) : LITRYN_OK;
            if (r != LITRYN_OK || holds)
            {
                *out = c->owner;
                return r;
            }
        }
        const size_t parent = litryn_typography_parent(view->contexts, c, at);
        if (parent == at)
        {
            break;
        }
        at = parent;
    }
    return LITRYN_OK;
}

/* The nearest command round the one paragraph `id` selects whose core form `wanted` admits. */
static litryn_result paragraph_owner(litryn_live_session *s, litryn_live_edit_target id,
                                     bool (*wanted)(litryn_authored_core_form),
                                     litryn_source_id *source, litryn_authored_handle *owner)
{
    if (!source || !owner)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *owner = litryn_authored_handle_null();
    native_selection proof;
    litryn_result r = litryn_live_selection_get(s, id, &proof);
    if (r != LITRYN_OK)
    {
        return r;
    }
    *source = proof.owner->edits.identity.source_id;
    litryn_live_paragraphs_taken taken;
    r = litryn_live_paragraphs_taken_get(&proof, &taken);
    if (r != LITRYN_OK || taken.first != taken.last)
    {
        return r == LITRYN_ERROR_INVALID_ARGUMENT ? LITRYN_OK : r;
    }
    return command_round(s, &proof.view,
                         litryn_text_paragraph_get(&proof.view.records, taken.first).context,
                         wanted, NULL, owner);
}

static bool core_list(litryn_authored_core_form form)
{
    return form == LITRYN_AUTHORED_CORE_LIST;
}

/* The numbered kinds (LANGUAGE §8) besides lists and pages. */
static bool core_counted(litryn_authored_core_form form)
{
    return form == LITRYN_AUTHORED_CORE_HEADING || form == LITRYN_AUTHORED_CORE_FIGURE ||
           form == LITRYN_AUTHORED_CORE_TABLE || litryn_authored_core_note(form) ||
           form == LITRYN_AUTHORED_CORE_EQUATION;
}

/* The innermost list or numbered element whose body holds both places of `ends`. */
static litryn_result element_holding(const litryn_live_session *s, const size_t ends[2],
                                     litryn_authored_handle *out)
{
    const litryn_authored_result *const authored = document_authored(s);
    litryn_authored_handle root;
    litryn_vector held[2] = {{0}, {0}};
    const size_t count = ends[0] == ends[1] ? 1u : 2u;
    litryn_result r = litryn_authored_result_root_content(authored, &root);
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        r = litryn_vector_init(&held[i], s->allocator, sizeof(litryn_authored_held_body),
                               _Alignof(litryn_authored_held_body));
        r = r == LITRYN_OK ? litryn_authored_held_bodies(authored, root, ends[i], &held[i]) : r;
    }
    const litryn_authored_held_body *const a = held[0].data;
    const litryn_authored_held_body *const b = held[count - 1].data;
    for (size_t i = 0; r == LITRYN_OK && i < held[0].length && i < held[count - 1].length &&
                       litryn_authored_handle_equal(a[i].body, b[i].body);
         ++i)
    {
        litryn_authored_construct_info info;
        r = litryn_authored_result_construct(authored, a[i].call, &info);
        if (r == LITRYN_OK && (core_list(info.core_form) || core_counted(info.core_form)))
        {
            *out = a[i].call;
        }
    }
    litryn_vector_destroy(&held[0]);
    litryn_vector_destroy(&held[1]);
    return r;
}

litryn_result litryn_live_element_round(litryn_live_session *s,
                                        litryn_live_format_selection selected,
                                        litryn_source_id *source,
                                        litryn_authored_edit_selection *at,
                                        litryn_authored_handle *element)
{
    if (!s || !source || !at || !element)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *element = litryn_authored_handle_null();
    *at = selected.source;
    s->refusal = LITRYN_LIVE_EDIT_REFUSAL_NONE;
    litryn_result r = association(s, selected.target.epoch, selected.target.revision);
    if (r == LITRYN_OK && selected.visual)
    {
        native_selection proof;
        r = litryn_live_text_ready(s, selected);
        r = r == LITRYN_OK ? litryn_live_selection_get(s, selected.target, &proof) : r;
        *at = r == LITRYN_OK ? proof.source : *at;
    }
    r = r == LITRYN_OK && !selected.visual ? litryn_live_frontend_prepare(s) : r;
    size_t ends[] = {at->start, at->start + at->length};
    if (r == LITRYN_OK && !selected.visual && !at->length)
    {
        /* A caret on its header stands where its body begins. */
        const size_t body = litryn_authored_header_body(s->syntax, at->start);
        ends[0] = ends[1] = body == SIZE_MAX ? at->start : body;
    }
    litryn_authored_source_entry entry = {0};
    r = r == LITRYN_OK ? litryn_authored_result_source(document_authored(s), 0, &entry) : r;
    r = r == LITRYN_OK ? element_holding(s, ends, element) : r;
    *source = entry.id;
    if (r == LITRYN_OK && !litryn_authored_handle_is_valid(*element))
    {
        s->refusal = LITRYN_LIVE_EDIT_REFUSAL_ELEMENT_NONE;
        s->refusal_start = at->start;
        s->refusal_length = at->length;
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return r;
}

litryn_result litryn_live_paragraph_list(litryn_live_session *s, litryn_live_edit_target id,
                                         litryn_source_id *source, litryn_authored_handle *list)
{
    return paragraph_owner(s, id, core_list, source, list);
}

litryn_result litryn_live_paragraph_counted(litryn_live_session *s, litryn_live_edit_target id,
                                            litryn_source_id *source,
                                            litryn_authored_handle *counted)
{
    return paragraph_owner(s, id, core_counted, source, counted);
}

static bool core_caption(litryn_authored_core_form form)
{
    return form == LITRYN_AUTHORED_CORE_CAPTION;
}

litryn_result litryn_live_paragraph_caption(litryn_live_session *s, litryn_live_edit_target id,
                                            litryn_source_id *source,
                                            litryn_authored_handle *caption)
{
    return paragraph_owner(s, id, core_caption, source, caption);
}

static bool core_link(litryn_authored_core_form form)
{
    return form == LITRYN_AUTHORED_CORE_LINK;
}

litryn_result litryn_live_text_link(litryn_live_session *s, litryn_live_edit_target id,
                                    litryn_source_id *source, litryn_authored_handle *link)
{
    if (!source || !link)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *link = litryn_authored_handle_null();
    native_selection proof;
    size_t at = 0;
    litryn_result r = litryn_live_selection_get(s, id, &proof);
    if (r != LITRYN_OK)
    {
        return r;
    }
    *source = proof.owner->edits.identity.source_id;
    /* The words by their own first and last letters: the selection's end beside a command may
     * stand on the other side of its brace. */
    litryn_authored_edit_selection words = proof.source;
    litryn_text_mapping ends[2];
    bool written = proof.logical_length != 0;
    for (unsigned i = 0; written && i < 2; ++i)
    {
        litryn_live_text_walk walk = litryn_live_text_walk_start(
            &proof.view, proof.logical, proof.logical + proof.logical_length, i != 0);
        written = litryn_live_text_walk_next(&walk, &ends[i]);
    }
    if (written)
    {
        at = ends[0].context;
        const size_t from[2] = {ends[0].origin.start, ends[1].origin.start};
        const size_t to[2] = {from[0] + ends[0].origin.length, from[1] + ends[1].origin.length};
        words.start = from[from[1] < from[0]];
        words.length = to[to[0] < to[1]] - words.start;
    }
    else
    {
        r = litryn_live_caret_context(&proof, &at);
    }
    return r == LITRYN_OK ? command_round(s, &proof.view, at, core_link, &words, link) : r;
}
