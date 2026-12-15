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
#include "optical_kerning.h"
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
        /* No artificial ceiling (DEVELOPMENT "No artificial limits"): a document's pages, lines,
         * clusters, glyphs, mappings and bytes are bounded by the memory they take, which refuses
         * cleanly when an allocation really fails. The counts are still debited and reported. */
        .display = {SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX},
        .outlines = {SIZE_MAX, SIZE_MAX, SIZE_MAX, INT64_MAX},
        /* Counts, storage and construction work have no fixed allowance either; a depth, and the
         * visits and candidates of one query, stay as bounds on a single operation's work. */
        .targets = {SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX},
        .gaps = {SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX},
        .inspection = {SIZE_MAX, SIZE_MAX, 1000, 8000000, 1000, SIZE_MAX, false, false, 0},
        .edit = {SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, 8000000, SIZE_MAX, SIZE_MAX, SIZE_MAX,
                 SIZE_MAX, SIZE_MAX, false, false}};
}

/* An edit's caret at a soft wrap (EDITING "Keyboard navigation"), where the stop after the space
 * hanging at a line's end and the next line's first stop are one place (another text may start
 * that line): `upstream` takes the line's end, else the next line's start, where typing appears.
 * Any other stop stays. */
static litryn_result soft_wrap_stop(const litryn_native_edit *v, bool upstream, size_t *stop)
{
    litryn_native_edit_view geometry;
    litryn_result s = litryn_native_edit_get(v, &geometry);
    const size_t own = *stop / 2;
    if (s != LITRYN_OK || (upstream && !own))
    {
        return s;
    }
    const size_t space = upstream ? own - 1 : own;
    bool hangs;
    s = litryn_native_edit_hanging(v, space, &hangs);
    if (s != LITRYN_OK || !hangs || (!upstream && *stop % 2 == 0))
    {
        return s;
    }
    size_t other = 2 * space + 1;
    if (!upstream)
    {
        litryn_native_edit_cell next = {.suppressed = true};
        size_t cell = space;
        while (next.suppressed)
        {
            if (++cell == geometry.count)
            {
                return LITRYN_OK;
            }
            s = litryn_native_edit_read_cell(v, cell, &next);
            if (s != LITRYN_OK)
            {
                return s;
            }
        }
        if (!litryn_native_edit_has_stop(&next, next.rtl))
        {
            return LITRYN_OK;
        }
        other = 2 * cell + (next.rtl ? 1 : 0);
    }
    litryn_native_edit_stop from, to;
    s = litryn_native_edit_stop_get(v, geometry.identity, *stop, &from);
    if (s == LITRYN_OK)
    {
        s = litryn_native_edit_stop_get(v, geometry.identity, other, &to);
    }
    if (s == LITRYN_OK && from.logical == to.logical)
    {
        *stop = other;
    }
    return s;
}

/* The first stop after source position `at` and before `limit`, for a caret before text that starts
 * inside a scope's header, which has no stop (EDITING "Enter"): of the unsuppressed stops there,
 * the nearest, BEFORE_NEXT over AFTER_PREVIOUS. `rank` is 1 + that order's key (2 per byte of
 * distance), comparable across stories, or 0 when there is none. */
static litryn_result next_stop(const litryn_native_presentation *p,
                               litryn_native_edit_reader *cells,
                               litryn_native_edit_source_reader *sources, size_t at, size_t limit,
                               size_t *stop, size_t *rank)
{
    litryn_native_edit_view geometry;
    litryn_result s = litryn_native_edit_get(p->interaction.geometry, &geometry);
    *rank = 0;
    for (size_t i = 0; s == LITRYN_OK && i < p->interaction.stop_count; ++i)
    {
        litryn_native_edit_cell cell;
        litryn_native_edit_source source;
        s = litryn_native_edit_read(cells, i / 2, &cell);
        if (s == LITRYN_OK)
        {
            s = litryn_native_edit_source_read(sources, i, &source);
        }
        if (s != LITRYN_OK || source.position == SIZE_MAX || source.position <= at ||
            source.position >= limit || cell.suppressed ||
            !litryn_native_edit_has_stop(&cell, i % 2 != 0))
        {
            continue;
        }
        const size_t distance = source.position - at;
        if (distance > (SIZE_MAX - 2) / 2)
        {
            continue;
        }
        const size_t key =
            1 + 2 * distance + (source.affinity != LITRYN_AUTHORED_EDIT_BEFORE_NEXT ? 1u : 0u);
        litryn_native_edit_stop found;
        if ((!*rank || key < *rank) &&
            litryn_native_edit_stop_get(p->interaction.geometry, geometry.identity, i, &found) ==
                LITRYN_OK)
        {
            *rank = key;
            *stop = i;
        }
    }
    return s;
}

/* The last stop inside restored text [from, to), where its end has none (`\nobreak{*}`, whose
 * braces have no stop, or `\blankline`, whose empty paragraph's is at its start): the
 * greatest unsuppressed source position, AFTER_PREVIOUS over BEFORE_NEXT. `found` is false when
 * there is none. */
static litryn_result last_stop(const litryn_native_presentation *p,
                               litryn_native_edit_reader *cells,
                               litryn_native_edit_source_reader *sources, size_t from, size_t to,
                               size_t *stop, bool *found)
{
    litryn_native_edit_view geometry;
    litryn_result s = litryn_native_edit_get(p->interaction.geometry, &geometry);
    size_t best = 0;
    bool best_after = false;
    *found = false;
    for (size_t i = 0; s == LITRYN_OK && i < p->interaction.stop_count; ++i)
    {
        litryn_native_edit_cell cell;
        litryn_native_edit_source source;
        s = litryn_native_edit_read(cells, i / 2, &cell);
        if (s == LITRYN_OK)
        {
            s = litryn_native_edit_source_read(sources, i, &source);
        }
        if (s != LITRYN_OK || source.position == SIZE_MAX || source.position < from ||
            source.position >= to || cell.suppressed ||
            !litryn_native_edit_has_stop(&cell, i % 2 != 0))
        {
            continue;
        }
        const bool after = source.affinity == LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
        litryn_native_edit_stop taken;
        if ((!*found || source.position > best ||
             (source.position == best && after && !best_after)) &&
            litryn_native_edit_stop_get(p->interaction.geometry, geometry.identity, i, &taken) ==
                LITRYN_OK)
        {
            *found = true;
            best = source.position;
            best_after = after;
            *stop = i;
        }
    }
    return s;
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
    parts.relocation_rank = 0;
    parts.relocation_reveal = false;
    const bool restored = post && post->kind == LITRYN_AUTHORED_EDIT_POST_RESTORED;
    if (post && post->source_id.value == view.identity.source_id.value &&
        post->revision == view.identity.revision && post->start <= view.identity.source_length &&
        post->length <= view.identity.source_length - post->start &&
        post->space_before <= post->start &&
        post->space_after <= view.identity.source_length - post->start - post->length &&
        (post->kind == LITRYN_AUTHORED_EDIT_POST_TEXT || restored ||
         (!post->length && (post->kind == LITRYN_AUTHORED_EDIT_POST_BLANKLINE ||
                            post->kind == LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START))) &&
        p->interaction.geometry)
    {
        litryn_native_edit_source_reader sources = {.capture = &p->interaction};
        size_t matches[2] = {0, 0};
        size_t stops[2] = {0, 0};
        size_t alternates[2] = {0, 0};
        size_t alternate[2] = {0, 0};
        size_t positions[2] = {post->start, post->start + post->length};
        litryn_authored_edit_affinity affinities[2] = {post->start_affinity, post->end_affinity};
        const size_t sides = post->length && !restored ? 2u : 1u;
        /* A restored caret (EDITING "Undo and Redo") stands at the restored text's end; else
         * past the whitespace after it, before the next paragraph's text; else at the last stop
         * inside it (`\nobreak{*}`, whose closing brace has none); else before the whitespace
         * before it, after the last paragraph's text; else at the first text of a command starting
         * after it (`\strong{…}`), whose header has none; else at the last text of one ending
         * before it (a list's last `\item{…}`), past whose brace there is none. Each ranks after
         * those before it. */
        const size_t end = post->start + post->length;
        const size_t inside = 2;
        const size_t places[4] = {end, end + post->space_after, 0,
                                  post->start - post->space_before};
        const litryn_authored_edit_affinity sought[4] = {
            LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
            LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS};
        const size_t tries = restored ? 4u : 1u;
        litryn_native_edit_view geometry;
        s = litryn_native_edit_get(p->interaction.geometry, &geometry);
        litryn_native_edit_reader cells = {.index = p->interaction.geometry};
        bool present = false; /* Some stop, of either side, stands at the caret's position. */
        for (size_t place = 0; s == LITRYN_OK && place < tries && matches[0] != 1; ++place)
        {
            if (restored)
            {
                positions[0] = places[place];
                affinities[0] = sought[place];
                matches[0] = alternates[0] = 0;
                parts.relocation_rank = place;
            }
            if (restored && place == inside)
            {
                bool found = false;
                s = last_stop(p, &cells, &sources, post->start, end, &stops[0], &found);
                matches[0] = s == LITRYN_OK && found;
                continue;
            }
            /* The exact source affinity first. A position whose stop of that affinity
             * is absent (a typed space now hangs at a soft line end, so its stop is
             * suppressed) relocates to the one unsuppressed stop at the same source
             * position; two or more remain ambiguous and relocate nothing. */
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
                    present = present || source.position == positions[0];
                    /* An emptied story's caret line is a blank cell reached as a gap. */
                    const bool empty_story =
                        source.position != SIZE_MAX &&
                        ((const litryn_forward_target *)p->edits.targets.data)[cell.target].kind ==
                            LITRYN_FORWARD_TARGET_EMPTY_STORY;
                    /* A restored caret, which may stand anywhere, takes no side without a stop
                     * (an inline formula's inside). */
                    if (source.position == SIZE_MAX ||
                        (restored && !litryn_native_edit_has_stop(&cell, i % 2 != 0)) ||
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
                            (source.affinity == affinities[side]) != !pass ||
                            (pass && matches[side]))
                        {
                            continue;
                        }
                        litryn_native_edit_stop stop;
                        s = litryn_native_edit_stop_get(p->interaction.geometry, geometry.identity,
                                                        i, &stop);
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
        }
        /* The command touching the restored place holds where the edit was made. */
        const bool ending = !post->space_before && post->space_after;
        for (size_t turn = 0; s == LITRYN_OK && restored && matches[0] != 1 && turn < 2; ++turn)
        {
            if (ending == !turn)
            {
                bool found = false;
                s = last_stop(p, &cells, &sources, post->command_start,
                              post->start - post->space_before, &stops[0], &found);
                matches[0] = s == LITRYN_OK && found;
                /* Before or after every distance below. */
                parts.relocation_rank = turn ? SIZE_MAX - 1 : tries;
                continue;
            }
            size_t nearest = 0;
            s = next_stop(p, &cells, &sources, end + post->space_after, post->command_end,
                          &stops[0], &nearest);
            matches[0] = s == LITRYN_OK && nearest;
            parts.relocation_rank = tries + nearest;
        }
        /* A caret before the next text with no stop at its place at all, where Enter's new
         * paragraph starts with a scope (`\strong{`, `\nobreak{ }`) whose header has none, takes
         * the first stop after it: that paragraph's first displayed text. A place whose stops are
         * suppressed or ambiguous keeps relocating nothing. */
        if (s == LITRYN_OK && post->kind == LITRYN_AUTHORED_EDIT_POST_TEXT && sides == 1 &&
            post->start_affinity == LITRYN_AUTHORED_EDIT_BEFORE_NEXT && !matches[0] && !present)
        {
            s = next_stop(p, &cells, &sources, positions[0], SIZE_MAX, &stops[0],
                          &parts.relocation_rank);
            matches[0] = s == LITRYN_OK && parts.relocation_rank;
        }
        if (s == LITRYN_OK && (post->kind == LITRYN_AUTHORED_EDIT_POST_TEXT || restored) &&
            sides == 1 && matches[0] == 1)
        {
            s = soft_wrap_stop(p->interaction.geometry, post->upstream, &stops[0]);
        }
        parts.relocated = s == LITRYN_OK && matches[0] == 1 && (sides == 1 || matches[1] == 1);
        parts.relocation_reveal = restored;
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

/* An edit this capture takes as one paragraph's (PUBLISHING "The paragraph-local edit"):
 * the proof's two parts, and what the stages after layout take from the story's last capture by
 * it. Every record past the paragraph is the last capture's moved by one difference per kind. */
typedef struct paragraph_edit
{
    litryn_paragraph_edit_outcome outcome;
    /* Asked whatever the story holds: one plain paragraph's records alone changed, `paragraph`
     * (outcome stays CONTENT in a story that is not plain). */
    bool ask_alone, alone;
    /* Its input paragraphs: [paragraph, paragraph + was_count) of the last capture became
     * [paragraph, paragraph + count) of this one; every later one moved by the difference. */
    size_t paragraph, count, was_count;
    size_t first_line, line_count; /* Its display lines, the same in both. */
    litryn_i64 source, logical;    /* New less old, for every position past it. */
    /* Per chunk of the new view (paragraph_count + 1): the last view's chunk writing the same
     * bytes, which is its own index before the paragraphs and moved by their difference after
     * them, SIZE_MAX for theirs. */
    size_t *chunks;
    size_t chunk_count;
} paragraph_edit;

/* Paragraph i's placement: its composition's inputs and floor, and the first authored bytes it
 * holds. */
static litryn_native_placement placement_of(const litryn_text_itemization_view *items, size_t i,
                                            const litryn_vector *composed,
                                            const litryn_vector *keeps, const litryn_vector *breaks)
{
    litryn_native_placement placement = {
        .composed = ((const litryn_text_layout_placement *)composed->data)[i],
        .keep = ((const litryn_publishing_flow_keep *)keeps->data)[i],
        .transition = ((const unsigned char *)breaks->data)[i],
        .generated = true};
    const litryn_text_paragraph *q = &items->paragraphs[i];
    if (q->kind == LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY && q->marker_origin.length)
    {
        placement.generated = false;
        placement.source = q->marker_origin.start;
        placement.length = q->marker_origin.length;
    }
    size_t mapping_at = i; /* Paragraph i's records are chunk i's. */
    for (size_t m = 0; placement.generated && m < q->mapping_count; ++m)
    {
        const litryn_text_mapping mapping =
            litryn_text_mapping_at(items, &mapping_at, q->first_mapping + m);
        if (mapping.origin.length)
        {
            placement.generated = false;
            placement.source = mapping.origin.start;
            placement.length = mapping.origin.length;
        }
    }
    for (size_t m = 0; !placement.generated && m < q->mapping_count; ++m)
    {
        const litryn_text_mapping mapping =
            litryn_text_mapping_at(items, &mapping_at, q->first_mapping + m);
        if (mapping.origin.length &&
            mapping.origin.start + mapping.origin.length > placement.source + placement.length)
        {
            placement.length = mapping.origin.start + mapping.origin.length - placement.source;
        }
    }
    return placement;
}

/* With a paragraph-local edit (paragraph_edit), every other paragraph's authored bytes are the
 * last capture's, moved past the range by the edit's source difference: only the range's own are
 * read. */
static litryn_result collect_placements(litryn_allocator a, litryn_native_presentation *p,
                                        const litryn_vector *composed, const litryn_vector *keeps,
                                        const litryn_vector *breaks,
                                        const litryn_document_result *document,
                                        const litryn_native_presentation *was,
                                        const paragraph_edit *edit)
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
    TRY_PLACEMENT(litryn_vector_reserve_exact(&p->placements, composed->length));
    const bool local = was && edit->count &&
                       was->placements.length + edit->count == composed->length + edit->was_count;
    const litryn_native_placement *last = local ? was->placements.data : NULL;
    for (size_t i = 0; i < composed->length; ++i)
    {
        litryn_native_placement placement;
        const bool after = i >= edit->paragraph + edit->count;
        if (local && (i < edit->paragraph || after))
        {
            placement = last[after ? i - edit->count + edit->was_count : i];
            placement.composed = ((const litryn_text_layout_placement *)composed->data)[i];
            placement.keep = ((const litryn_publishing_flow_keep *)keeps->data)[i];
            placement.transition = ((const unsigned char *)breaks->data)[i];
            if (after && !placement.generated)
            {
                placement.source = (size_t)((litryn_i64)placement.source + edit->source);
            }
        }
        else
        {
            placement = placement_of(&items, i, composed, keeps, breaks);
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

/* The box row of input paragraph i (LANGUAGE §6): its own, or for a list's marker its item's,
 * in whose run it hangs; zero for none. */
/* The context of the story's text as a whole, the document's style and the story's text style
 * over the defaults: the outermost below the root around its first paragraph, else the root. */
static const litryn_typography_context *body_context(const litryn_text_itemization_view *iv)
{
    size_t at = iv->paragraph_count ? iv->paragraphs[0].context : 0;
    const litryn_typography_context *context = litryn_typography_context_at(iv->typography, at);
    while (context && at && context->parent && context->parent < at)
    {
        at = context->parent;
        context = litryn_typography_context_at(iv->typography, at);
    }
    return context;
}

/* A paragraph length as layout units (LANGUAGE §6): an em part resolves against the font size
 * of the paragraph's own context (relative values inherit as written), the magnitude only; zero
 * is zero. SIZE_MAX: the body text's (body_context). */
static litryn_result paragraph_length(const litryn_text_itemization_view *iv, size_t paragraph,
                                      litryn_quantity_length q, litryn_layout_unit *out)
{
    q.absolute.negative = q.em.negative = false;
    if (q.em.numerator)
    {
        const litryn_typography_context *context =
            paragraph < iv->paragraph_count
                ? litryn_typography_context_at(iv->typography, iv->paragraphs[paragraph].context)
                : body_context(iv);
        if (!context)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_quantity_outcome outcome = LITRYN_QUANTITY_CONTEXT_REQUIRED;
        litryn_quantity_length resolved = {0};
        const litryn_result s =
            litryn_quantity_resolve_em(q, context->values->font_size, &outcome, &resolved);
        if (s != LITRYN_OK || outcome != LITRYN_QUANTITY_EVALUATED)
        {
            return s != LITRYN_OK ? s : LITRYN_ERROR_LIMIT;
        }
        q = resolved;
    }
    *out = 0;
    return q.absolute.numerator ? litryn_layout_from_length(q, out) : LITRYN_OK;
}

/* `leading`'s default (LANGUAGE §6): 1.2em of the paragraph's own font size, as layout and the
 * editor's presets read it (litryn_publishing_paragraph_default). */
static litryn_quantity_length default_leading(void)
{
    litryn_quantity_length leading = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    (void)litryn_publishing_paragraph_default(LITRYN_PUBLISHING_LEADING, 0, &leading);
    return leading;
}

/* A line's strut for a leading: ten thirteenths of it above the baseline, the rest below. */
static litryn_result leading_strut(litryn_layout_unit leading, litryn_line_geometry_strut *out)
{
    if (leading <= 0)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(litryn_layout_scale_ratio(leading, 10, 13, &out->above_baseline));
    out->below_baseline = leading - out->above_baseline;
    return LITRYN_OK;
}

/* An object at its column's top or bottom, or a margin note, and its caption stand apart from a
 * paragraph box around where they are written: the box holds the text that stays in it. */
static bool apart(const litryn_text_itemization_view *iv, size_t i)
{
    return iv->paragraphs[i].edge != LITRYN_TEXT_EDGE_NONE;
}

static litryn_typography_table_place context_table(const litryn_text_itemization_view *iv, size_t i)
{
    return litryn_typography_context_table(
        iv->typography, i < iv->paragraph_count ? litryn_typography_context_at(
                                                      iv->typography, iv->paragraphs[i].context)
                                                : NULL);
}

/* The \\title or \\author scope paragraph `i` stands in, NULL for none: its paragraph scope. */
static const litryn_typography_context *title_scope(const litryn_text_itemization_view *iv,
                                                    size_t i)
{
    const litryn_typography_context *c =
        i < iv->paragraph_count
            ? litryn_typography_context_at(iv->typography, iv->paragraphs[i].context)
            : NULL;
    c = c && c->paragraph_scope ? litryn_typography_context_at(iv->typography, c->paragraph_scope)
                                : NULL;
    return c && (c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_TITLE ||
                 c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_AUTHOR)
               ? c
               : NULL;
}

static size_t box_row(const litryn_text_itemization_view *iv, size_t i)
{
    if (i < iv->paragraph_count && apart(iv, i))
    {
        return 0;
    }
    while (i < iv->paragraph_count && (iv->paragraphs[i].list_marker || apart(iv, i)) &&
           i + 1 < iv->paragraph_count)
    {
        ++i; /* Markers in a run (an item opening with a list) share the line after them. */
    }
    return i < iv->paragraph_count && !apart(iv, i) ? iv->paragraphs[i].paragraph_defaults->box : 0;
}

/* Input paragraph i's paragraph box, or NULL. */
static const litryn_paragraph_box *paragraph_box(const litryn_text_itemization_view *iv, size_t i)
{
    return litryn_typography_box_at(iv->typography, box_row(iv, i));
}

/* Whether paragraphs i and j share one box: both have one, it is the same box, and both stand in
 * one table cell or in none (a box in a cell stands in that cell alone). */
static bool same_box(const litryn_text_itemization_view *iv, size_t i, size_t j)
{
    const litryn_paragraph_box *x = paragraph_box(iv, i), *y = paragraph_box(iv, j);
    const litryn_typography_table_place a = context_table(iv, i), b = context_table(iv, j);
    return x && y && a.row == b.row && a.ordinal == b.ordinal &&
           (box_row(iv, i) == box_row(iv, j) || litryn_paragraph_box_equal(x, y));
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
    while (before > 0 && (iv->paragraphs[before - 1].list_marker || apart(iv, before - 1)))
    {
        --before;
    }
    while (after < iv->paragraph_count && (iv->paragraphs[after].list_marker || apart(iv, after)))
    {
        ++after;
    }
    *opens = !before || !same_box(iv, before - 1, i);
    *closes = after == iv->paragraph_count || !same_box(iv, i, after);
    return LITRYN_OK;
}

/* Tables (LANGUAGE §8). A table's columns resolve against the measure of its story's columns:
 * its width (that measure, `width`, or a share of the measure), then each column a length, a
 * percentage of the table's width (rounded once) or `fr` parts of what the others leave. The `fr`
 * columns take that rest exactly: each one's edge is the rest scaled by the parts up to it,
 * rounded once, so they sum to it. Without an `fr` column the table is as wide as its columns.
 * The measure is what the table's start and end indents leave (LANGUAGE §6 step 4); `left`
 * places it there by its `align`, from the column's left; `fits` false: wider than that. A grid
 * holds what its columns' edges are read from (table_edge): its written widths (NULL: each column
 * `1fr`), the table's width, the `fr` columns' rest, their parts' common denominator and their
 * parts, and every edge where they are held (`edges`, table_edges). Nothing is held a column
 * unless the table writes its widths. */
typedef struct table_grid
{
    const litryn_table *table;
    const litryn_table_width *widths;
    const litryn_layout_unit *edges;
    litryn_layout_unit width, rest, left;
    litryn_u64 lcm, parts;
    bool fits;
} table_grid;

/* A written column's own width when it is not an `fr` column: a length, or a share of the
 * table's. */
static litryn_result fixed_width(const table_grid *g, const litryn_table_width *w,
                                 litryn_layout_unit *out)
{
    return w->kind == 0
               ? litryn_layout_from_length(w->length, out)
               : litryn_layout_scale_ratio(g->width, w->share.numerator, w->share.denominator, out);
}

/* Edges 1 to `to` of written widths, from the table's left, each into edges[k] (NULL: none) and
 * the last into *out: the fixed columns before it summed and the `fr` columns' parts before it
 * scaled into the rest. */
static litryn_result walk_edges(const table_grid *g, unsigned to, litryn_layout_unit *edges,
                                litryn_layout_unit *out)
{
    litryn_layout_unit fixed = 0;
    litryn_u64 reached = 0;
    *out = 0;
    for (unsigned k = 0; k < to; ++k)
    {
        const litryn_table_width *w = &g->widths[k];
        if (w->kind == 2)
        {
            reached += w->share.numerator * (g->lcm / w->share.denominator);
        }
        else
        {
            litryn_layout_unit column;
            TRY(fixed_width(g, w, &column));
            if (column > INT64_MAX - fixed)
            {
                return LITRYN_ERROR_LIMIT;
            }
            fixed += column;
        }
        litryn_layout_unit fr = 0;
        if (reached)
        {
            TRY(litryn_layout_scale_ratio(g->rest, reached, g->parts, &fr));
        }
        if (fr > INT64_MAX - fixed)
        {
            return LITRYN_ERROR_LIMIT;
        }
        *out = fixed + fr;
        if (edges)
        {
            edges[k + 1] = *out;
        }
    }
    return LITRYN_OK;
}

/* Edge k of a grid's columns, from the table's left: 0 the first column's left, `columns` the
 * last column's right. Columns each `1fr` share the rest evenly, each edge rounded once. */
static litryn_result table_edge(const table_grid *g, unsigned k, litryn_layout_unit *out)
{
    if (g->edges)
    {
        *out = g->edges[k];
        return LITRYN_OK;
    }
    if (!g->widths)
    {
        *out = 0;
        return k ? litryn_layout_scale_ratio(g->rest, k, g->parts, out) : LITRYN_OK;
    }
    return walk_edges(g, k, NULL, out);
}

/* Every edge of a grid's written widths, `columns` + 1 of them, held in `edges` for its reads. */
static litryn_result table_edges(table_grid *g, litryn_layout_unit *edges)
{
    litryn_layout_unit last;
    edges[0] = 0;
    TRY(walk_edges(g, g->table->columns, edges, &last));
    g->edges = edges;
    return LITRYN_OK;
}

static litryn_result table_columns(const litryn_typography_result *typography,
                                   const litryn_table *t, litryn_layout_unit available,
                                   table_grid *g)
{
    *g =
        (table_grid){.table = t, .widths = litryn_typography_table_widths(typography, t), .lcm = 1};
    litryn_layout_unit indent[2] = {0, 0};
    for (size_t k = 0; k < 2; ++k)
    {
        if (t->indent[k].absolute.numerator)
        {
            TRY(litryn_layout_from_length(t->indent[k], &indent[k]));
        }
    }
    if (indent[0] < 0 || indent[1] < 0 || indent[0] > INT64_MAX - indent[1])
    {
        return LITRYN_ERROR_LIMIT;
    }
    const litryn_layout_unit measure =
        indent[0] + indent[1] < available ? available - indent[0] - indent[1] : 0;
    g->width = measure;
    if (t->width_kind == 1)
    {
        TRY(litryn_layout_from_length(t->width, &g->width));
    }
    else if (t->width_kind == 2)
    {
        TRY(litryn_layout_scale_ratio(measure, t->width_share.numerator, t->width_share.denominator,
                                      &g->width));
    }
    litryn_layout_unit used = 0;
    bool fr = !g->widths && t->columns;
    for (unsigned k = 0; g->widths && k < t->columns; ++k)
    {
        const litryn_table_width *w = &g->widths[k];
        if (w->kind == 2)
        {
            fr = true;
            litryn_u64 a = g->lcm, b = w->share.denominator;
            while (b)
            {
                const litryn_u64 r = a % b;
                a = b;
                b = r;
            }
            if (g->lcm / a > UINT32_MAX / w->share.denominator)
            {
                return LITRYN_ERROR_LIMIT;
            }
            g->lcm = g->lcm / a * w->share.denominator;
            continue;
        }
        litryn_layout_unit column;
        TRY(fixed_width(g, w, &column));
        if (column > INT64_MAX - used)
        {
            return LITRYN_ERROR_LIMIT;
        }
        used += column;
    }
    g->rest = fr && g->width > used ? g->width - used : 0;
    g->parts = g->widths ? 0 : t->columns;
    for (unsigned k = 0; g->widths && k < t->columns; ++k)
    {
        const litryn_table_width *w = &g->widths[k];
        if (w->kind == 2)
        {
            const litryn_u64 n = w->share.numerator * (g->lcm / w->share.denominator);
            if (w->share.numerator > UINT32_MAX || n > UINT64_MAX - g->parts)
            {
                return LITRYN_ERROR_LIMIT;
            }
            g->parts += n;
        }
    }
    /* The `fr` columns take the rest exactly. */
    if (fr && used > INT64_MAX - g->rest)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const litryn_layout_unit total = used + g->rest;
    g->fits = total <= measure;
    g->left = indent[0] + (!g->fits        ? 0
                           : t->align == 1 ? (measure - total) / 2
                           : t->align == 2 ? measure - total
                                           : 0);
    return LITRYN_OK;
}

/* One paragraph's place in a table, or none (table NULL): its table, row and cell, its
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

/* Paragraph i's place in a table; all zero past the paragraphs. */
/* What a table or object spanning `span` columns resolves against (table_spans): the narrowest
 * column without a span, the span's own measure, or every column's past them. */
static litryn_layout_unit span_measure(const litryn_vector *spans, unsigned span)
{
    if (!spans->length)
    {
        return 0; /* No column measured: the story stands in no frame. */
    }
    const litryn_layout_unit *measure = spans->data;
    const size_t all = spans->length - 1;
    return span < all ? measure[span] : measure[all];
}

static litryn_result table_place_of(const litryn_text_itemization_view *iv, size_t i,
                                    const litryn_vector *measures, table_place *out)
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
    /* Its written cell, or the record its row's bare cells share (litryn_table_part.bare). */
    const litryn_table_part *cell =
        litryn_typography_table_part_at(iv->typography, place.cell ? place.cell : row->bare);
    /* Its columns' measure: the narrowest column's, or its span's. */
    const litryn_layout_unit measure = span_measure(measures, t->span);
    table_grid grid;
    TRY(table_columns(iv->typography, t, measure, &grid));
    const litryn_table_cell *own = &litryn_typography_row_cells(iv->typography, row)[place.ordinal];
    if (own->span > t->columns - own->column || own->column > t->columns)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_layout_unit start, end;
    TRY(table_edge(&grid, own->column, &start));
    TRY(table_edge(&grid, own->column + own->span, &end));
    *out = (table_place){.table = t,
                         .row = row,
                         .cell = cell,
                         .table_index = row->table,
                         .row_part = place.row,
                         .ordinal = place.ordinal,
                         .left = grid.left + start,
                         .right = grid.left + end,
                         .align = cell ? cell->vertical_align : 0,
                         .measure = measure,
                         .fits = grid.fits};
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

/* The quarter turns of the table cell paragraph i is in (`rotation`, LANGUAGE §8), or zero. */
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

/* Whether a box draws a fill, or a line at its top (edge 0) or bottom (2). */
static bool box_draws(const litryn_paragraph_box *box, unsigned edge)
{
    return (box->paint.paints & LITRYN_PUBLISHING_FILLED) ||
           (box->edged ? (box->edges.written & (1u << edge)) && box->edges.edge[edge].line.painted
                       : (box->paint.paints & LITRYN_PUBLISHING_STROKED) != 0);
}

/* Whether a table draws a line or a fill at its top (edge 0) or bottom (2): its own box, its first
 * or last row's, or a cell's there. `at` is its first or last paragraph. */
static bool table_draws(const litryn_text_itemization_view *iv, const litryn_table *t, size_t at,
                        unsigned edge)
{
    const litryn_typography_result *r = iv->typography;
    const unsigned end = edge ? t->rows - 1 : 0;
    const litryn_table_part *row = litryn_typography_table_part_at(r, t->first_row + end + 1);
    const litryn_table_part *bare = row ? litryn_typography_table_part_at(r, row->bare) : NULL;
    if (!row || box_draws(&t->box, edge) || box_draws(&row->box, edge) ||
        (bare && box_draws(&bare->box, edge)) ||
        (t->alternating && !row->header && !row->footer && (end - t->header_rows) % 2 == 1 &&
         box_draws(&t->alternate, edge)))
    {
        return row != NULL;
    }
    /* Its written cells, one of an earlier row where it spans down to the last. */
    const size_t table = context_table(iv, at).table;
    for (size_t i = at; i < iv->paragraph_count; i = edge ? i - 1 : i + 1)
    {
        const litryn_typography_table_place place = context_table(iv, i);
        const litryn_table_part *cell = litryn_typography_table_part_at(r, place.cell);
        const litryn_table_part *own = litryn_typography_table_part_at(r, place.row);
        if (place.table != table || !own || (!edge && own != row))
        {
            break;
        }
        const unsigned down = cell && cell->row_span > 1 ? cell->row_span - 1 : 0;
        if (cell && (!edge || own->ordinal + down >= end) && box_draws(&cell->box, edge))
        {
            return true;
        }
    }
    return false;
}

/* The space above the table paragraph i opens and below the one it closes (LANGUAGE "Built-in
 * looks"): text beside an edge that draws stands 6pt off it, or the space after a paragraph there
 * where that is more; its caption there keeps its own. `above` is the space what came before left,
 * negative with nothing before it. */
static litryn_result table_spaces(const litryn_text_itemization_view *iv, size_t i, size_t table,
                                  unsigned char cell, litryn_layout_unit above,
                                  litryn_layout_unit out[2])
{
    const litryn_table *t = litryn_typography_table_at(iv->typography, table);
    litryn_layout_unit least, own = 0;
    TRY(litryn_layout_from_length(
        (litryn_quantity_length){.absolute = {1, 12, false}, .em = {0, 1, false}}, &least));
    if (t->space_after.absolute.numerator)
    {
        TRY(litryn_layout_from_length(t->space_after, &own));
    }
    if ((cell & LITRYN_PUBLISHING_TABLE_OPENS) && above >= 0 && above < least &&
        !(i && caption_table(iv, i - 1) == table + 1) && table_draws(iv, t, i, 0))
    {
        out[0] = least - above;
    }
    if ((cell & LITRYN_PUBLISHING_TABLE_CLOSES) && caption_table(iv, i + 1) != table + 1 &&
        table_draws(iv, t, i, 2))
    {
        out[1] = own > least ? own : least;
    }
    return LITRYN_OK;
}

/* A margin note's place (LANGUAGE §5): beside its anchor line, the first line of the paragraph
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

/* `in_line`: a note written in a line of text (litryn_text_object.margin), whose anchor line is
 * the line holding it; `outside` its side. One that does not fit is marked in *unfit, its box
 * where it would stand, within its paper (LANGUAGE "Problems and their stand-ins"). */
static litryn_result margin_place(const litryn_publishing *publishing,
                                  const litryn_text_display_view *display, size_t line,
                                  bool in_line, bool outside, litryn_vector *lowest,
                                  litryn_native_figure *figure, bool *fits,
                                  litryn_publishing_problem *unfit)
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
    for (size_t j = 0; !in_line && j < display->line_count; ++j)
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
        const litryn_i64 box[4] = {x < 0                   ? 0
                                   : x > paper.paper_width ? paper.paper_width
                                                           : x,
                                   top,
                                   x + width > paper.paper_width ? paper.paper_width
                                   : x + width < 0               ? 0
                                                                 : x + width,
                                   top + height > paper.paper_height ? paper.paper_height
                                                                     : top + height};
        unfit->marked = true;
        unfit->mark_owner = SIZE_MAX;
        unfit->mark_page = display->line_boxes ? display->line_boxes[line].page : f->page;
        unfit->mark_frame = frame;
        memcpy(unfit->mark, box, sizeof(box));
        return LITRYN_OK;
    }
    reaches[at].bottom = top + height;
    figure->margin = true;
    figure->margin_x = x;
    figure->margin_y = top;
    *fits = true;
    return LITRYN_OK;
}

/* A free object's place (`anchor: free`, LANGUAGE §5): its box's top left at the left edge of the
 * column its anchor line stands in and at that line's top, paper-local, taking no room; its
 * nudge moves it from there. Its anchor line is a margin note's (margin_place): the line holding
 * it when written in a line of text (`in_line`), else the first line of the paragraph after it on
 * its page, else its own line. The column is its frame's that holds the line's start, not a
 * wrap's stretch, so a wrap moving the line's text leaves it where it stands. */
static litryn_result free_place(const litryn_publishing *publishing,
                                const litryn_text_display_view *display, size_t line, bool in_line,
                                litryn_native_figure *figure)
{
    litryn_publishing_view model;
    TRY(litryn_publishing_get(publishing, &model));
    if (!display->line_frames || !display->line_boxes ||
        display->line_frames[line] >= model.frame_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t paragraph = display->lines[line].paragraph;
    size_t anchor = line;
    for (size_t j = 0; !in_line && j < display->line_count; ++j)
    {
        if (display->lines[j].paragraph == paragraph + 1 &&
            (anchor == line ||
             display->lines[j].logical_start < display->lines[anchor].logical_start))
        {
            anchor = j;
        }
    }
    if (display->line_frames[anchor] >= model.frame_count ||
        model.frames[display->line_frames[anchor]].page !=
            model.frames[display->line_frames[line]].page)
    {
        anchor = line;
    }
    const size_t frame = display->line_frames[anchor];
    const litryn_publishing_frame *f = &model.frames[frame];
    const litryn_line_box *box = &display->line_boxes[anchor];
    litryn_layout_unit left = box->left;
    for (size_t k = 0; k < f->columns; ++k)
    {
        litryn_publishing_column_box column;
        TRY(litryn_publishing_column_materialize(publishing, frame, k, &column));
        if (column.left <= box->left && box->left < column.right)
        {
            left = column.left;
            break;
        }
    }
    figure->margin = figure->free = true;
    figure->margin_x = left;
    figure->margin_y = display->lines[anchor].block_start;
    return LITRYN_OK;
}

/* Where objects with a wrap at a column's top and foot reach so far (stand_place): per column,
 * the bottom of those at its top and the top of those at its foot, each with its gap. */
typedef struct column_reach
{
    size_t page, frame;
    litryn_layout_unit left, top, top_reach, bottom_reach;
} column_reach;

/* A wrap's gap edge `edge` (0 top, 2 bottom) in layout units: zero unwritten. */
static litryn_result wrap_gap_edge(const litryn_publishing_wrap *wrap, size_t edge,
                                   litryn_layout_unit *out)
{
    *out = 0;
    return ((wrap->gap.set >> edge) & 1u) && wrap->gap.v[edge].absolute.numerator
               ? litryn_layout_from_length(wrap->gap.v[edge], out)
               : LITRYN_OK;
}

/* Whether a line's box `line` stands in column `column`: on its page, in its frame and within it
 * across (a line beside a wrap is set in a stretch of its column). */
static bool in_column(const litryn_line_box *line, const litryn_line_box *column)
{
    return line->page == column->page && line->frame == column->frame &&
           line->left >= column->left && line->right <= column->right;
}

/* An object on lines of its own with a wrap (LANGUAGE "Text wrap"), which takes no room in its
 * text: its line shares its anchor line's place, as a margin note's does; its box's top left,
 * paper-local. Across, at its column's start, centre or end by its `align`. Down, `above`: its top
 * gap below where the text before it ends in its column (the last line before it there that is
 * no marker or object of no room), else its top gap below its column's top; `top`: at its
 * column's top, below the objects with a wrap there before it (each its bottom gap apart);
 * `bottom`: at its column's foot, above those there before it. Neither reads its anchor line's
 * place, which its own wrap may move. */
static litryn_result stand_place(const litryn_text_display_view *display,
                                 const litryn_text_itemization_view *items, size_t line,
                                 const litryn_text_paragraph *q, litryn_vector *reaches,
                                 litryn_native_figure *figure)
{
    if (!display->line_boxes || !display->line_frames)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_line_box column = display->line_boxes[line];
    litryn_layout_unit width = 0, height = 0, above = 0, below = 0;
    TRY(litryn_layout_from_length(q->object_width, &width));
    TRY(litryn_layout_from_length(q->object_height, &height));
    TRY(wrap_gap_edge(&q->object_wrap, 0, &above));
    TRY(wrap_gap_edge(&q->object_wrap, 2, &below));
    const unsigned align = q->object_place & 3u;
    litryn_layout_unit x = column.left;
    if (align && width < column.right - column.left)
    {
        x += align == 1 ? (column.right - column.left - width) / 2
                        : column.right - column.left - width;
    }
    litryn_layout_unit y = column.top + above;
    if (q->object_place & (LITRYN_TEXT_OBJECT_TOP | LITRYN_TEXT_OBJECT_BOTTOM))
    {
        column_reach *r = reaches->data;
        size_t at = 0;
        while (at < reaches->length && (r[at].page != column.page || r[at].frame != column.frame ||
                                        r[at].left != column.left || r[at].top != column.top))
        {
            ++at;
        }
        if (at == reaches->length)
        {
            const column_reach fresh = {.page = column.page,
                                        .frame = column.frame,
                                        .left = column.left,
                                        .top = column.top,
                                        .top_reach = column.top,
                                        .bottom_reach = column.bottom};
            TRY(litryn_vector_append(reaches, &fresh, 1));
            r = reaches->data;
        }
        if (q->object_place & LITRYN_TEXT_OBJECT_TOP)
        {
            y = r[at].top_reach;
            r[at].top_reach = y + height + below;
        }
        else
        {
            y = r[at].bottom_reach - height;
            r[at].bottom_reach = y - above;
        }
    }
    else
    {
        for (size_t k = line; k-- > 0;)
        {
            if (!in_column(&display->line_boxes[k], &column))
            {
                break;
            }
            const size_t before = display->lines[k].paragraph;
            const litryn_text_paragraph *b =
                before < items->paragraph_count ? &items->paragraphs[before] : NULL;
            if (b && !b->list_marker && !litryn_text_edge_beside(b->edge) &&
                !(b->object && b->object_wrap.kind != LITRYN_PUBLISHING_WRAP_NONE))
            {
                y = display->lines[k].block_end + above;
                break;
            }
        }
    }
    figure->stands = true;
    figure->stand_x = x;
    figure->stand_y = y;
    return LITRYN_OK;
}

/* An object's `x` and `y` nudge in layout units, of either sign: its magnitude rounded as any
 * length's is, so a nudge and its opposite are exact opposites. */
static litryn_result figure_nudge(const litryn_quantity_length nudge[2], litryn_layout_unit out[2])
{
    for (size_t k = 0; k < 2; ++k)
    {
        litryn_quantity_length magnitude = nudge[k];
        magnitude.absolute.negative = false;
        out[k] = 0;
        if (magnitude.absolute.numerator)
        {
            TRY(litryn_layout_from_length(magnitude, &out[k]));
            out[k] = nudge[k].absolute.negative ? -out[k] : out[k];
        }
    }
    return LITRYN_OK;
}

static litryn_result collect_figures(litryn_allocator a, litryn_native_presentation *p,
                                     const litryn_document_result *document,
                                     const litryn_publishing *publishing)
{
    litryn_text_itemization_view items;
    litryn_text_display_view display;
    litryn_held_text_init(&p->names, a);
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
    litryn_vector margins = {0}, columns = {0};
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&margins, a, sizeof(margin_reach), _Alignof(margin_reach));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&columns, a, sizeof(column_reach), _Alignof(column_reach));
    }
    if (s == LITRYN_OK && !p->stand_ins.element_size)
    {
        s = litryn_vector_init(&p->stand_ins, a, sizeof(litryn_publishing_problem),
                               _Alignof(litryn_publishing_problem));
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
                .sized = q->object_sized,
                .fit = q->object_fit,
                .align = q->object_align,
                .clip = q->object_clip,
                .anchored = (q->object_place & LITRYN_TEXT_OBJECT_ANCHORED) != 0};
            memcpy(figure.digest, q->object_digest, sizeof(figure.digest));
            s = litryn_held_text_copy(&p->names, q->object_resource, &figure.resource);
            s = s == LITRYN_OK && q->object_nudged ? figure_nudge(q->object_nudge, figure.nudge)
                                                   : s;
            figure.wrap = q->object_wrap;
            if (s == LITRYN_OK && q->object_wrap.kind != LITRYN_PUBLISHING_WRAP_NONE &&
                !litryn_text_edge_beside(q->edge))
            {
                if (paragraph + 1 < items.paragraph_count)
                {
                    s = stand_place(&display, &items, i, q, &columns, &figure);
                }
                else
                {
                    /* Written last in its text, with no line after it to hang on, it takes its
                     * own line and stands in it, as with no wrap, its wrap moving no text: listed
                     * (LANGUAGE "Problems and their stand-ins"). */
                    const litryn_publishing_problem last = {
                        .outcome = LITRYN_PUBLISHING_UNSUPPORTED,
                        .hint = LITRYN_PUBLISHING_HINT_WRAP_LAST,
                        .origin = q->marker_origin};
                    figure.wrap = (litryn_publishing_wrap){0};
                    s = litryn_vector_append(&p->stand_ins, &last, 1);
                }
            }
            if (s == LITRYN_OK && q->edge == LITRYN_TEXT_EDGE_FREE)
            {
                /* A free object stands at its anchor line, written last in its text at its own
                 * line, wherever that is on its page. */
                s = free_place(publishing, &display, i, false, &figure);
            }
            if (s == LITRYN_OK &&
                (q->edge == LITRYN_TEXT_EDGE_OUTSIDE || q->edge == LITRYN_TEXT_EDGE_INSIDE))
            {
                bool fits = false;
                litryn_publishing_problem unfit = {.outcome = LITRYN_PUBLISHING_UNSUPPORTED,
                                                   .hint = LITRYN_PUBLISHING_HINT_MARGIN_NOTE,
                                                   .origin = q->marker_origin};
                s = margin_place(publishing, &display, i, false,
                                 q->edge == LITRYN_TEXT_EDGE_OUTSIDE, &margins, &figure, &fits,
                                 &unfit);
                /* One that would leave its page or its margin is left out, marked where it would
                 * stand; one written last in its text, with no anchor line, stands beside its own
                 * line, listed (LANGUAGE "Problems and their stand-ins"). */
                if (s == LITRYN_OK && (!fits || paragraph + 1 == items.paragraph_count))
                {
                    s = litryn_vector_append(&p->stand_ins, &unfit, 1);
                }
                if (!fits)
                {
                    continue;
                }
            }
            s = s == LITRYN_OK ? litryn_vector_append(&p->figures, &figure, 1) : s;
        }
        /* Its inline objects (LANGUAGE §5): each where its one cluster stands, on an exact page
         * (a pending page is not painted). */
        const litryn_glyph_geometry_line *line = &display.lines[i];
        for (size_t at = litryn_text_object_from(&items, line->logical_start);
             s == LITRYN_OK && i < display.exact_lines && at < items.object_count &&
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
                 * box holds its height above the baseline; a margin note's cell is empty. */
                litryn_layout_unit width = 0, height = 0;
                s = litryn_layout_from_length(o->width, &width);
                if (s == LITRYN_OK)
                {
                    s = litryn_layout_from_length(o->height, &height);
                }
                if (s == LITRYN_OK && !o->margin &&
                    (c.geometry.inline_end - c.geometry.inline_start != width ||
                     line->baseline - line->block_start < height))
                {
                    s = LITRYN_ERROR_INVALID_ARGUMENT;
                }
                if (s == LITRYN_OK && o->margin && c.geometry.inline_end != c.geometry.inline_start)
                {
                    s = LITRYN_ERROR_INVALID_ARGUMENT;
                }
                if (s != LITRYN_OK)
                {
                    break;
                }
                if (o->margin)
                {
                    /* A margin note in its line (LANGUAGE §5): beside that line, in its page's
                     * margin, as one on lines of its own is beside the line after it. */
                    litryn_native_figure figure = {.line = i,
                                                   .width = o->width,
                                                   .height = o->height,
                                                   .artwork = o->artwork,
                                                   .sized = o->sized,
                                                   .fit = o->fit,
                                                   .align = o->align,
                                                   .clip = o->clip,
                                                   .anchored = true,
                                                   .in_text = true,
                                                   .logical = o->logical_start,
                                                   .wrap = o->wrap};
                    memcpy(figure.digest, o->digest, sizeof(figure.digest));
                    s = litryn_held_text_copy(&p->names, o->resource, &figure.resource);
                    s = s == LITRYN_OK && o->nudged ? figure_nudge(o->nudge, figure.nudge) : s;
                    bool fits = o->margin == LITRYN_TEXT_EDGE_FREE;
                    litryn_publishing_problem unfit = {.outcome = LITRYN_PUBLISHING_UNSUPPORTED,
                                                       .hint = LITRYN_PUBLISHING_HINT_MARGIN_NOTE,
                                                       .origin = o->margin_origin};
                    if (s == LITRYN_OK && fits)
                    {
                        /* A free object in its line: at that line's column's left edge and top. */
                        s = free_place(publishing, &display, i, true, &figure);
                    }
                    else if (s == LITRYN_OK)
                    {
                        s = margin_place(publishing, &display, i, true,
                                         o->margin == LITRYN_TEXT_EDGE_OUTSIDE, &margins, &figure,
                                         &fits, &unfit);
                    }
                    /* Left out, marked where it would stand (above). */
                    if (s == LITRYN_OK && !fits)
                    {
                        s = litryn_vector_append(&p->stand_ins, &unfit, 1);
                    }
                    else
                    {
                        s = s == LITRYN_OK ? litryn_vector_append(&p->figures, &figure, 1) : s;
                    }
                    break;
                }
                litryn_native_figure figure = {.line = i,
                                               .width = o->width,
                                               .height = o->height,
                                               .artwork = o->artwork,
                                               .sized = o->sized,
                                               .fit = o->fit,
                                               .align = o->align,
                                               .clip = o->clip,
                                               .anchored = true,
                                               .in_line = true,
                                               .inline_start = c.geometry.inline_start,
                                               .in_text = true,
                                               .logical = o->logical_start};
                memcpy(figure.digest, o->digest, sizeof(figure.digest));
                s = litryn_held_text_copy(&p->names, o->resource, &figure.resource);
                s = s == LITRYN_OK && o->nudged ? figure_nudge(o->nudge, figure.nudge) : s;
                if (s != LITRYN_OK)
                {
                    break;
                }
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
    litryn_vector_destroy(&columns);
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
    TRY(litryn_stop_table_init(&p->stops, a));
    TRY(litryn_vector_init(&p->box_runs, a, sizeof(litryn_native_box_run),
                           _Alignof(litryn_native_box_run)));
    TRY(litryn_vector_init(&p->line_runs, a, sizeof(size_t), _Alignof(size_t)));
    TRY(litryn_vector_init(&p->line_apart, a, sizeof(bool), _Alignof(bool)));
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
            litryn_paragraph_box held = *box;
            s = litryn_paragraph_box_translate(&held, &p->stops,
                                               litryn_typography_stop_lists(items.typography));
            const litryn_paragraph_box *copies = p->boxes.data;
            size_t copy = 0;
            while (copy < p->boxes.length && !litryn_paragraph_box_equal(&copies[copy], &held))
            {
                ++copy;
            }
            if (s == LITRYN_OK && copy == p->boxes.length)
            {
                s = litryn_vector_append(&p->boxes, &held, 1);
            }
            litryn_native_box_run run = {
                .box = copy, .first = SIZE_MAX, .text_left = INT64_MAX, .text_right = INT64_MIN};
            /* In a table's cell, the cell's content edges stand for its column's. */
            table_place here = {0};
            s = s == LITRYN_OK ? table_place_of(&items, i, &p->table_spans, &here) : s;
            if (s == LITRYN_OK && here.table)
            {
                run.cell_left = here.left + here.inset[3];
                run.cell_right = here.right - here.inset[1];
            }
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
    /* A footnote area (LANGUAGE §8) is a box of its own: the rule over its notes stands at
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
        const bool held_apart =
            line->paragraph < items.paragraph_count && !run && apart(&items, line->paragraph);
        s = s == LITRYN_OK ? litryn_vector_append(&p->line_apart, &held_apart, 1) : s;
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
            /* Where layout placed it: a nudged line's box moved with it, its column did not. */
            const litryn_layout_unit column_left =
                display.line_columns ? display.line_columns[l].left
                                     : display.line_boxes[l].left - line->nudge[0];
            const litryn_layout_unit left = line->inline_origin - line->nudge[0] - column_left;
            const litryn_layout_unit right = left + line->logical_inline_advance;
            r->text_left = left < r->text_left ? left : r->text_left;
            r->text_right = right > r->text_right ? right : r->text_right;
        }
    }
    litryn_deallocate(a, runs, items.paragraph_count * sizeof(size_t), _Alignof(size_t));
    return s;
}

/* Append one table part's paint: `box`, masked to its fill (paint 1), its stroke (2) or both. */
static litryn_result table_part(litryn_native_presentation *p, const litryn_stop_table *from,
                                size_t line, const litryn_paragraph_box *box, unsigned paint,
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
    TRY(litryn_paragraph_box_translate(&copy, &p->stops, from));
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

/* A rule's part (table_part's stroke), its gradient spanning `whole`, the table's box (LANGUAGE
 * §5: a gradient spans its object's bounding box, and a rule's object is its table). */
static litryn_result table_rule_part(litryn_native_presentation *p, const litryn_stop_table *from,
                                     size_t line, const litryn_paragraph_box *rule,
                                     const litryn_layout_unit rect[4],
                                     const litryn_layout_unit whole[4])
{
    const size_t before = p->table_paints.length;
    TRY(table_part(p, from, line, rule, 2, rect));
    if (p->table_paints.length > before)
    {
        litryn_native_table_paint *last =
            (litryn_native_table_paint *)p->table_paints.data + before;
        memcpy(last->span, whole, sizeof(last->span));
    }
    return LITRYN_OK;
}

/* A rule (LANGUAGE §8, `row-rule`, `column-rule`) as one edge of a box: 1 right, 2 bottom. */
static litryn_paragraph_box table_rule_box(const litryn_paragraph_box *base,
                                           const litryn_publishing_stroke_edge *rule, unsigned edge)
{
    litryn_paragraph_box box = *base;
    box.paint.paints = LITRYN_PUBLISHING_STROKED;
    box.parts.corner.corner = (litryn_publishing_corner){0};
    box.edged = true;
    box.edges = (litryn_publishing_stroke_edges){.written = (unsigned char)(1u << edge)};
    box.edges.edge[edge] = *rule;
    return box;
}

/* One placed row of a table (LANGUAGE §8): its paragraphs [first, end), and its top and bottom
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
/* Where layout placed display line `line`, a nudge it stands moved by taken back
 * (litryn_glyph_geometry_line.nudge): a table is measured from its lines' places, so a nudged
 * caption in a cell moves no row, and a table's own nudge moves its paint once (paint_table). */
static litryn_layout_unit placed_top(const litryn_text_display_view *d, size_t line)
{
    return d->lines[line].block_start - d->lines[line].nudge[1];
}

static litryn_layout_unit placed_bottom(const litryn_text_display_view *d, size_t line)
{
    return d->lines[line].block_end - d->lines[line].nudge[1];
}

/* Where layout placed the lowest of display lines [first, last]: a split paragraph's longest
 * lane's last line, not its last line (LANGUAGE "Where blocks stand"). */
static litryn_layout_unit placed_lowest(const litryn_text_display_view *d, size_t first,
                                        size_t last)
{
    litryn_layout_unit lowest = placed_bottom(d, last);
    for (size_t line = first; line < last; ++line)
    {
        const litryn_layout_unit bottom = placed_bottom(d, line);
        lowest = bottom > lowest ? bottom : lowest;
    }
    return lowest;
}

static litryn_line_box placed_box(const litryn_text_display_view *d, size_t line)
{
    litryn_line_box box = d->line_boxes[line];
    box.left -= d->lines[line].nudge[0];
    box.right -= d->lines[line].nudge[0];
    box.top -= d->lines[line].nudge[1];
    box.bottom -= d->lines[line].nudge[1];
    return box;
}

/* A cell's content beyond its lines' extent, above and below: its insets, and a paragraph box's
 * where a run of its paragraphs opens the cell or closes it (LANGUAGE "Where blocks stand"). */
static litryn_result cell_reach(const litryn_text_itemization_view *iv, const table_place *cell,
                                size_t first, size_t last, litryn_layout_unit reach[2])
{
    litryn_layout_unit sides[4] = {0};
    bool opens = false, closes = false;
    reach[0] = cell->inset[0];
    reach[1] = cell->inset[2];
    TRY(paragraph_box_sides(iv, first, sides, &opens, &closes));
    reach[0] += opens ? sides[0] : 0;
    memset(sides, 0, sizeof(sides));
    TRY(paragraph_box_sides(iv, last, sides, &opens, &closes));
    reach[1] += closes ? sides[2] : 0;
    return LITRYN_OK;
}

static litryn_result measure_row(const litryn_text_itemization_view *iv,
                                 const litryn_text_display_view *d, size_t first, size_t end,
                                 const size_t (*lines)[2], const litryn_vector *measure,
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
        litryn_layout_unit reach[2];
        TRY(cell_reach(iv, &cell, at, last, reach));
        const litryn_layout_unit cell_top = placed_top(d, lines[at][0]) - reach[0];
        /* A quarter-turned cell's lines lie across it: it stands its measure (the length its lines
         * turn in, on each of them) and its insets deep. */
        const litryn_layout_unit cell_height =
            cell.cell && (cell.cell->turn & 1u)
                ? d->lines[lines[at][0]].turn_measure + cell.inset[0] + cell.inset[2]
                : placed_lowest(d, lines[last][0], lines[last][1]) + reach[1] - cell_top;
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
 * stroke and corners close where it breaks; a row rule stands between its rows. `edges` holds its
 * columns' edges where it writes its widths (NULL: none written), `written` a row's cells'
 * records while it is painted. */
static litryn_result paint_table(litryn_native_presentation *p,
                                 const litryn_text_itemization_view *iv,
                                 const litryn_text_display_view *d, const placed_row *rows,
                                 size_t count, size_t anchor, litryn_layout_unit *edges,
                                 litryn_vector *written)
{
    const litryn_stop_table *from = litryn_typography_stop_lists(iv->typography);
    const litryn_line_box column = placed_box(d, anchor);
    /* Resolved as layout resolved it: against the thread's narrowest column, or its span's, from
     * this column's left. */
    const litryn_vector *measure = &p->table_spans;
    table_place place;
    TRY(table_place_of(iv, rows[0].first, measure, &place));
    const litryn_table *t = place.table;
    table_grid grid;
    TRY(table_columns(iv->typography, t, place.measure, &grid));
    if (grid.widths)
    {
        TRY(table_edges(&grid, edges));
    }
    const litryn_layout_unit left = grid.left;
    litryn_layout_unit right;
    TRY(table_edge(&grid, t->columns, &right));
    /* Its `x` nudge (LANGUAGE §5); `rows` already stand moved by its `y` (collect_table). */
    litryn_layout_unit nudge[2] = {0, 0};
    if (t->nudged)
    {
        TRY(figure_nudge(t->nudge, nudge));
    }
    const litryn_layout_unit x0 = column.left + left + nudge[0], x1 = x0 + right;
    const litryn_layout_unit whole[4] = {x0, rows[0].top, x1, rows[count - 1].bottom};
    TRY(table_part(p, from, anchor, &t->box, 1, whole));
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
                /* Every other body row's alternate fill, under its own (LANGUAGE §8),
                 * counted in the table from its first body row, so across breaks. */
                if (t->alternating && !row->header && !row->footer &&
                    (row->ordinal - t->header_rows) % 2 == 1)
                {
                    TRY(table_part(p, from, anchor, &t->alternate, 1, band));
                }
                TRY(table_part(p, from, anchor, &row->box, 1, band));
                continue;
            }
            /* Its cells' records, from the row's paragraphs: a written cell's own, a bare cell's
             * its row's shared one, an empty bare cell's too. */
            const litryn_table_part *bare =
                litryn_typography_table_part_at(iv->typography, row->bare);
            litryn_vector_clear(written);
            for (unsigned k = 0; k < row->cells; ++k)
            {
                TRY(litryn_vector_append(written, &bare, 1));
            }
            const litryn_table_part **own = written->data;
            for (size_t i = rows[r].first; i < rows[r].end; ++i)
            {
                table_place cell;
                TRY(table_place_of(iv, i, measure, &cell));
                if (cell.cell && cell.ordinal < row->cells)
                {
                    own[cell.ordinal] = cell.cell;
                }
            }
            /* Its cells' boxes: fills, then the inner rules and strokes. A cell spanning rows
             * stands down to its last row's foot. */
            const litryn_table_cell *cells = litryn_typography_row_cells(iv->typography, row);
            for (unsigned k = 0; k < row->cells; ++k)
            {
                const unsigned start = cells[k].column, end = start + cells[k].span;
                const size_t down = own[k] && own[k]->row_span > 1 ? r + own[k]->row_span - 1 : r;
                litryn_layout_unit left_edge, right_edge;
                TRY(table_edge(&grid, start, &left_edge));
                TRY(table_edge(&grid, end, &right_edge));
                const litryn_layout_unit rect[4] = {x0 + left_edge, rows[r].top, x0 + right_edge,
                                                    rows[down < count ? down : count - 1].bottom};
                if (pass == 2 && t->column_rule && end < t->columns)
                {
                    const litryn_paragraph_box rule = table_rule_box(&t->box, &t->rules[1], 1);
                    TRY(table_rule_part(p, from, anchor, &rule, rect, whole));
                }
                if (own[k])
                {
                    TRY(table_part(p, from, anchor, &own[k]->box, pass, rect));
                }
            }
            if (pass == 2 && t->row_rule && r + 1 < count)
            {
                /* Between this row and the next, but across a cell spanning both. */
                table_place below;
                TRY(table_place_of(iv, rows[r + 1].first, measure, &below));
                const litryn_paragraph_box rule = table_rule_box(&t->box, &t->rules[0], 2);
                /* Each run of columns the next row's own cells stand in, side by side. */
                const litryn_table_cell *next =
                    litryn_typography_row_cells(iv->typography, below.row);
                for (unsigned k = 0; k < below.row->cells;)
                {
                    const unsigned c = next[k].column;
                    unsigned e = c + next[k++].span;
                    while (k < below.row->cells && next[k].column == e)
                    {
                        e += next[k++].span;
                    }
                    litryn_layout_unit from_edge, to_edge;
                    TRY(table_edge(&grid, c, &from_edge));
                    TRY(table_edge(&grid, e, &to_edge));
                    const litryn_layout_unit run[4] = {x0 + from_edge, rows[r].top, x0 + to_edge,
                                                       rows[r].bottom};
                    TRY(table_rule_part(p, from, anchor, &rule, run, whole));
                }
            }
        }
    }
    for (size_t r = 0; r < count; ++r)
    {
        TRY(table_place_of(iv, rows[r].first, measure, &place));
        const litryn_layout_unit band[4] = {x0, rows[r].top, x1, rows[r].bottom};
        TRY(table_part(p, from, anchor, &place.row->box, 2, band));
    }
    return table_part(p, from, anchor, &t->box, 2, whole);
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

/* One table, paragraphs [first, end), as layout placed it (LANGUAGE §8): its placed rows, a
 * part for each column they stand in (rows break apart only between rows), each part's paint
 * anchored at its first line, with its header and footer rows repeated where layout repeated
 * them (not `once`: layout set them once, where written). Rows past an overset one are not
 * painted. */
static litryn_result collect_table(litryn_allocator a, litryn_native_presentation *p,
                                   const litryn_text_itemization_view *iv,
                                   const litryn_text_display_view *d, size_t first, size_t end,
                                   const size_t (*lines)[2], bool once)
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
        s = table_place_of(iv, i, &p->table_spans, &here);
        size_t row_end = i;
        while (s == LITRYN_OK && row_end < end)
        {
            s = table_place_of(iv, row_end, &p->table_spans, &next);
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
        s = measure_row(iv, d, i, row_end, lines, &p->table_spans, &row);
        if (s == LITRYN_OK)
        {
            rows[count++] = row;
        }
        i = row_end;
    }
    /* Rows of one part stand each where the one before ends; a row a cell spans down to ends no
     * higher than that cell (LANGUAGE §8). At most a cell a column spans rows at once. */
    litryn_vector spanning = {0}; /* span_down, `spans` of them standing */
    size_t spans = 0;
    s = s == LITRYN_OK ? litryn_vector_init(&spanning, a, sizeof(span_down), _Alignof(span_down))
                       : s;
    for (size_t r = 0; s == LITRYN_OK && r < count; ++r)
    {
        if (r && one_column(placed_box(d, lines[rows[r].first][0]),
                            placed_box(d, lines[rows[r - 1].first][0])))
        {
            const litryn_layout_unit height = rows[r].bottom - rows[r].top;
            rows[r].top = rows[r - 1].bottom;
            rows[r].bottom = rows[r].top + height;
        }
        span_down *down = spanning.data;
        for (size_t k = 0; k < spans;)
        {
            if (down[k].last != r)
            {
                ++k;
                continue;
            }
            const litryn_layout_unit bottom = down[k].top + down[k].height;
            rows[r].bottom = bottom > rows[r].bottom ? bottom : rows[r].bottom;
            down[k] = down[--spans];
        }
        for (size_t i = rows[r].first; s == LITRYN_OK && i < rows[r].end;)
        {
            table_place cell, next;
            s = table_place_of(iv, i, &p->table_spans, &cell);
            size_t last = i;
            while (s == LITRYN_OK && last + 1 < rows[r].end)
            {
                s = table_place_of(iv, last + 1, &p->table_spans, &next);
                if (s != LITRYN_OK || !same_cell(&cell, &next))
                {
                    break;
                }
                ++last;
            }
            litryn_layout_unit reach[2] = {0, 0};
            s = s == LITRYN_OK ? cell_reach(iv, &cell, i, last, reach) : s;
            if (s == LITRYN_OK && cell.cell && cell.cell->row_span > 1)
            {
                /* A quarter-turned cell is its measure and its insets deep (measure_row). */
                const span_down held = {
                    .last = r + cell.cell->row_span - 1,
                    .top = rows[r].top,
                    .height =
                        cell.cell->turn & 1u
                            ? d->lines[lines[i][0]].turn_measure + cell.inset[0] + cell.inset[2]
                            : placed_lowest(d, lines[last][0], lines[last][1]) + reach[1] -
                                  (placed_top(d, lines[i][0]) - reach[0])};
                if (spans < spanning.length)
                {
                    ((span_down *)spanning.data)[spans] = held;
                }
                else
                {
                    s = litryn_vector_append(&spanning, &held, 1);
                }
                spans += s == LITRYN_OK;
            }
            i = last + 1;
        }
    }
    /* Its header rows, placed at its start, and its footer rows, when placed, at its end. */
    size_t heads = 0, feet = 0;
    while (!once && heads < count && rows[heads].header)
    {
        ++heads;
    }
    while (!once && feet < count - heads && rows[count - 1 - feet].footer)
    {
        ++feet;
    }
    const placed_row *head = rows, *foot = rows + count - feet;
    const litryn_layout_unit header = heads ? head[heads - 1].bottom - head[0].top : 0;
    /* Its `y` nudge (LANGUAGE §5): its rows are painted, and their repeated lines read, that
     * far below where they are measured (its lines' places); its `x` is paint_table's. */
    litryn_layout_unit nudge[2] = {0, 0};
    /* Its columns' edges where it writes its widths, one a column; a row's cells' records. */
    litryn_layout_unit *edges = NULL;
    size_t columns = 0;
    litryn_vector written = {0};
    s = s == LITRYN_OK ? litryn_vector_init(&written, a, sizeof(const litryn_table_part *),
                                            _Alignof(const litryn_table_part *))
                       : s;
    if (s == LITRYN_OK && count)
    {
        table_place place;
        s = table_place_of(iv, rows[0].first, &p->table_spans, &place);
        s = s == LITRYN_OK && place.table->nudged ? figure_nudge(place.table->nudge, nudge) : s;
        columns = s == LITRYN_OK && place.table->widths_written ? place.table->columns : 0;
        s = s == LITRYN_OK && columns
                ? (columns < SIZE_MAX / sizeof(*edges) ? LITRYN_OK : LITRYN_ERROR_LIMIT)
                : s;
        s = s == LITRYN_OK && columns
                ? litryn_allocate(a, (columns + 1) * sizeof(*edges), _Alignof(litryn_layout_unit),
                                  (void **)&edges)
                : s;
    }
    /* Each part's rows as painted: the header rows repeated above it and the footer rows below. */
    const size_t most = count + heads + feet;
    placed_row *painted = NULL;
    if (s == LITRYN_OK && count)
    {
        s = litryn_allocate(a, most * sizeof(*painted), _Alignof(placed_row), (void **)&painted);
    }
    for (size_t r = 0; s == LITRYN_OK && r < count;)
    {
        const litryn_line_box column = placed_box(d, lines[rows[r].first][0]);
        size_t e = r + 1;
        while (e < count && one_column(placed_box(d, lines[rows[e].first][0]), column))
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
            const litryn_line_box at = placed_box(d, lines[from[0].first][0]);
            /* The band they stand in, read-only for a point there. */
            const litryn_inspection_band band = {
                .line = side ? last : anchor,
                .top = (side ? rows[e - 1].bottom : rows[r].top - header) + nudge[1],
                .bottom = (side ? rows[e - 1].bottom + from[rows_count - 1].bottom - from[0].top
                                : rows[r].top) +
                          nudge[1]};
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
        for (size_t k = 0; k < n; ++k)
        {
            painted[k].top += nudge[1];
            painted[k].bottom += nudge[1];
        }
        const size_t from = p->table_paints.length;
        s = s == LITRYN_OK ? paint_table(p, iv, d, painted, n, anchor, edges, &written) : s;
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
    if (edges)
    {
        litryn_deallocate(a, edges, (columns + 1) * sizeof(*edges), _Alignof(litryn_layout_unit));
    }
    litryn_vector_destroy(&written);
    litryn_vector_destroy(&spanning);
    litryn_deallocate(a, rows, capacity * sizeof(*rows), _Alignof(placed_row));
    return s;
}

/* Every table of the story as layout placed it (LANGUAGE §8): its parts' paint, and for each
 * part's first placed line, one more than its first record. A table layout `stood` in for its
 * repeated rows (TABLE_ROWS) repeats none. */
/* A table's rows repeated on a pending page (PUBLISHING "Pending pages") are not painted: only an
 * exact page's are kept. One of those repeating a line past the stop would read what the stop
 * left out: the capture refuses to stop, and is made again whole. */
static litryn_result exact_repeats(litryn_native_presentation *p)
{
    litryn_text_display_view d;
    TRY(litryn_text_display_get(litryn_render_frame_display(p->frame), &d));
    litryn_native_table_repeat *r = p->table_repeats.data;
    size_t kept = 0;
    for (size_t k = 0; d.exact_lines < d.line_count && k < p->table_repeats.length; ++k)
    {
        if (r[k].anchor < d.exact_lines)
        {
            if (r[k].line >= d.exact_lines)
            {
                p->stop_refused = LITRYN_NATIVE_STOP_REPEATED_ROWS;
                return LITRYN_OK;
            }
            r[kept++] = r[k];
        }
    }
    p->table_repeats.length = d.exact_lines < d.line_count ? kept : p->table_repeats.length;
    return LITRYN_OK;
}

static litryn_result collect_tables(litryn_allocator a, litryn_native_presentation *p,
                                    const litryn_document_result *document,
                                    const litryn_vector *stood)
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
        TRY(litryn_stop_table_init(&p->stops, a));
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
        s = table_place_of(&items, i, &p->table_spans, &here);
        if (s != LITRYN_OK || !here.table)
        {
            ++i;
            continue;
        }
        size_t end = i + 1;
        while (s == LITRYN_OK && end < items.paragraph_count)
        {
            table_place next;
            s = table_place_of(&items, end, &p->table_spans, &next);
            if (s != LITRYN_OK || !same_table(&here, &next))
            {
                break;
            }
            ++end;
        }
        bool once = false;
        for (size_t k = 0; stood && k < stood->length; ++k)
        {
            const litryn_text_layout_stand_in *in =
                (const litryn_text_layout_stand_in *)stood->data + k;
            once |= in->refusal == LITRYN_TEXT_LAYOUT_REFUSAL_TABLE_ROWS &&
                    in->logical_start == items.paragraphs[i].logical_start;
        }
        if (s == LITRYN_OK)
        {
            s = collect_table(a, p, &items, &display, i, end, (const size_t (*)[2])lines, once);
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

/* An object in its line's alternative text, appended to `bytes`: its own `alt:` when it is a
 * group, an image or an artwork's use, its picture's in a margin figure, a visual Lua made's;
 * nothing when it has none. Its mapping's context is its own. */
static litryn_result in_text_alt(const litryn_source *source, litryn_source_id id,
                                 const litryn_authored_result *authored,
                                 const litryn_typography_result *typography, size_t context,
                                 litryn_vector *bytes)
{
    const litryn_typography_context *c = litryn_typography_context_at(typography, context);
    if (!c)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_OBJECT ||
        c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_FIGURE)
    {
        return c->semantic_text_length
                   ? litryn_vector_append(bytes, litryn_typography_semantic_text(typography, c),
                                          c->semantic_text_length)
                   : LITRYN_OK;
    }
    if (c->identity.domain != LITRYN_FLOW_AUTHORED || !litryn_authored_handle_is_valid(c->owner))
    {
        return LITRYN_OK;
    }
    /* Its context is its own construct: a group, an image or an artwork's use holds its `alt:`,
     * a figure in a margin its picture. */
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(authored, c->owner, &info));
    if (info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        return LITRYN_OK;
    }
    litryn_authored_construct_info construct;
    TRY(litryn_authored_result_construct(authored, c->owner, &construct));
    litryn_authored_handle visual = c->owner;
    if (construct.core_form == LITRYN_AUTHORED_CORE_FIGURE)
    {
        TRY(litryn_semantic_figure_visual(authored, c->owner, &visual));
    }
    litryn_authored_handle alt = litryn_authored_handle_null();
    if (litryn_authored_handle_is_valid(visual))
    {
        TRY(litryn_semantic_option_value(source, id, authored, visual, "alt", &alt));
    }
    if (!litryn_authored_handle_is_valid(alt))
    {
        return LITRYN_OK;
    }
    const size_t at = bytes->length;
    size_t read = 0;
    bool valid = false;
    TRY(litryn_authored_decode_string(source, id, authored, alt, NULL, bytes, &read, &valid));
    bytes->length = valid ? bytes->length : at;
    return LITRYN_OK;
}

/* A generated footnote's key in a story path and its Note, never a context's index (one of those
 * names the Note of a generated element otherwise), from its context's `note`; SIZE_MAX for an
 * authored one's. */
static size_t note_key(const litryn_typography_context *c)
{
    return c->note ? SIZE_MAX - 1 - c->note : SIZE_MAX;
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
            /* A footnote's paragraphs read in its Note (LANGUAGE §7: tags from structure); a
             * generated one's by its mark's key, as its mark's Note was made (note_key). */
            const bool made = c->identity.domain != LITRYN_FLOW_AUTHORED;
            out->nodes[out->depth] = made ? litryn_authored_handle_null() : c->owner;
            out->generated[out->depth] = !made ? SIZE_MAX : c->note ? note_key(c) : context;
            out->items[out->depth] = out->quotes[out->depth] = false;
            out->contexts[out->depth] = context;
            out->roles[out->depth++] = LITRYN_TEXT_SVG_ROLE_NOTE;
        }
        out->caption |= c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_CAPTION;
        if (c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_FIGURE ||
            c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_OBJECT)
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
    /* A table's levels (LANGUAGE §8) stand inside the levels around the table and around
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
         table_level(3, row ? row->first_cell + place.ordinal : 0)},
    };

    for (size_t k = 0; k < levels; ++k)
    {
        out->nodes[at + k] = litryn_authored_handle_null();
        out->generated[at + k] = inserted[k].identity;
        out->items[at + k] = out->quotes[at + k] = false;
        out->contexts[at + k] = paragraph;
        out->roles[at + k] = inserted[k].role;
        out->row_spans[at + k] = k == 3 && cell ? cell->row_span : 0;
        out->column_spans[at + k] =
            k == 3 ? litryn_typography_row_cells(typography, row)[place.ordinal].span : 0;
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

/* A heading's plain text, its bookmark's title (LANGUAGE §7; §12 "Scripts in prose": bookmarks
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
    TRY(litryn_typography_get_text(typography, context->values->language, &text));
    const size_t size = context->values->language.length;
    if (*length == size && size &&
        !memcmp((const unsigned char *)p->semantic_bytes.data + *offset, text, size))
    {
        return LITRYN_OK;
    }
    *offset = p->semantic_bytes.length;
    *length = size;
    return litryn_vector_append(&p->semantic_bytes, text, size);
}

/* The id a placed heading, figure or table carries, its index entry's or, generated, its
 * typography context's, as where references to it go: its first line, held once in `p`'s names. */
static litryn_result add_label(litryn_native_presentation *p,
                               const litryn_typography_result *typography,
                               const litryn_semantic_entry *entry, size_t generated, size_t line)
{
    const char *named = entry ? entry->label : "";
    size_t length = strlen(named);
    if (!entry && generated != SIZE_MAX)
    {
        litryn_typography_context made;
        TRY(litryn_typography_get_context(typography, generated, &made));
        named = litryn_typography_semantic_label(typography, &made, &length);
    }
    if (!length)
    {
        return LITRYN_OK;
    }
    const litryn_native_label *seen = p->labels.data;
    for (size_t i = 0; i < p->labels.length; ++i)
    {
        if (strlen(seen[i].label) == length && !memcmp(seen[i].label, named, length))
        {
            return LITRYN_OK;
        }
    }
    litryn_native_label label = {.line = line};
    TRY(litryn_held_text_hold(&p->names, named, length, &label.label));
    return litryn_vector_append(&p->labels, &label, 1);
}

/* A figure's label written in a margin note in its line (LANGUAGE §5): set on the line holding
 * its object, which reads its page, as a figure on lines of its own is on its first line. */
static litryn_result margin_labels(litryn_native_presentation *p,
                                   const litryn_text_itemization_view *items,
                                   const litryn_text_display_view *display,
                                   const litryn_authored_result *authored,
                                   const litryn_semantic_index *index)
{
    for (size_t k = 0; index && k < display->line_count; ++k)
    {
        const size_t line = display->source_lines ? display->source_lines[k] : k;
        const litryn_glyph_geometry_line *l = &display->lines[line];
        if (l->paragraph >= items->paragraph_count)
        {
            continue;
        }
        const size_t end = l->logical_start + l->logical_length;
        for (size_t o = litryn_text_object_from(items, l->logical_start);
             o < items->object_count && items->objects[o].logical_start < end; ++o)
        {
            if (!items->objects[o].margin)
            {
                continue;
            }
            const litryn_text_paragraph *q = &items->paragraphs[l->paragraph];
            size_t mapping_at = l->paragraph;
            for (size_t j = q->first_mapping; j < q->first_mapping + q->mapping_count; ++j)
            {
                const litryn_text_mapping m = litryn_text_mapping_at(items, &mapping_at, j);
                if (m.logical_start != items->objects[o].logical_start || !m.logical_length)
                {
                    continue;
                }
                litryn_authored_handle owner;
                size_t generated;
                TRY(enclosing(items->typography, authored, m.context, LITRYN_AUTHORED_CORE_FIGURE,
                              LITRYN_AUTHORED_CORE_FIGURE, LITRYN_TYPOGRAPHY_SEMANTIC_FIGURE,
                              LITRYN_TYPOGRAPHY_SEMANTIC_FIGURE, &owner, &generated));
                const litryn_semantic_entry *entry = litryn_authored_handle_is_valid(owner)
                                                         ? litryn_semantic_find_node(index, owner)
                                                         : NULL;
                TRY(add_label(p, items->typography, entry, generated, line));
                break;
            }
        }
    }
    return LITRYN_OK;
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

/* What collect_semantics made through an input paragraph: its lists' lengths after it, the
 * language it left read, and its own tag (SIZE_MAX none). `open` when it leaves structure open
 * for the next; `carried` when it reads or sets what a later paragraph reads: a figure, a caption,
 * an object, a note or a note's mark. Words only, so marks compare whole. */
typedef struct semantic_mark
{
    size_t tags, links, spans, formulas, bytes;
    size_t language, language_length;
    size_t tag;
    size_t open, carried;
} semantic_mark;

/* A semantic byte offset of the last capture's past an edited range as this capture writes it:
 * the range's bytes [from, to) became [from, to + grown); past them each moved; before them each
 * is the same. In the range only the language its last paragraph left is read past it, which is
 * `language` now. A run of no bytes past the range is where they were written then. */
static bool semantic_offset(size_t *offset, size_t length, const semantic_mark *before,
                            const semantic_mark *was_end, size_t grown, size_t language)
{
    if (*offset >= was_end->bytes)
    {
        *offset += grown; /* Modular: exact either way. */
        return true;
    }
    if (*offset < before->bytes || !length)
    {
        return true;
    }
    if (*offset == was_end->language && length == was_end->language_length)
    {
        *offset = language;
        return true;
    }
    return false;
}

/* A tag of the last capture's as this capture numbers it (semantic_offset): past the range moved,
 * before it the same, none in it. */
static bool semantic_tag(size_t *tag, const semantic_mark *before, const semantic_mark *was_end,
                         size_t grown)
{
    if (*tag == SIZE_MAX || *tag < before->tags)
    {
        return true;
    }
    if (*tag < was_end->tags)
    {
        return false;
    }
    *tag += grown;
    return true;
}

/* A tag taken from the last capture: what collect_semantics makes its tags with, the boxes set
 * once every list is made. */
static void semantic_unboxed(litryn_native_tag *t)
{
    t->boxed = false;
    t->line = 0;
    memset(t->box, 0, sizeof(t->box));
}

/* A paragraph-local edit's semantic lists before its range (collect_semantics): the last
 * capture's through the paragraph before it, when that leaves nothing open and no paragraph of
 * the range then carried anything, so the range is made again from nothing open. `taken` false,
 * with nothing taken, when the last capture cannot give them. */
static litryn_result semantics_before(litryn_native_presentation *p,
                                      const litryn_native_presentation *was,
                                      const paragraph_edit *edit, size_t paragraphs, bool *taken)
{
    *taken = false;
    const semantic_mark *marks = was->semantic_marks.data;
    const size_t P = edit->paragraph, M = edit->was_count, N = edit->count;
    const size_t old = was->semantic_marks.length;
    if (!M || !N || P > old || M > old - P || old - M != paragraphs - N ||
        (P && marks[P - 1].open) || marks[P + M - 1].open)
    {
        return LITRYN_OK;
    }
    for (size_t k = P; k < P + M; ++k)
    {
        if (marks[k].carried)
        {
            return LITRYN_OK;
        }
    }
    const semantic_mark none = {0};
    const semantic_mark *before = P ? &marks[P - 1] : &none;
    TRY(litryn_vector_append(&p->tags, was->tags.data, before->tags));
    litryn_native_tag *tags = p->tags.data;
    for (size_t k = 0; k < before->tags; ++k)
    {
        semantic_unboxed(&tags[k]);
    }
    TRY(litryn_vector_append(&p->links, was->links.data, before->links));
    litryn_native_link *links = p->links.data;
    for (size_t k = 0; k < before->links; ++k)
    {
        TRY(litryn_held_text_hold(&p->names, links[k].label, strlen(links[k].label),
                                  &links[k].label));
    }
    TRY(litryn_vector_append(&p->spans, was->spans.data, before->spans));
    TRY(litryn_vector_append(&p->formulas, was->formulas.data, before->formulas));
    TRY(litryn_vector_append(&p->semantic_bytes, was->semantic_bytes.data, before->bytes));
    TRY(litryn_vector_append(&p->semantic_marks, marks, P));
    if (P)
    {
        p->language = was->language; /* Else read again at the first paragraph. */
        p->language_length = was->language_length;
    }
    *taken = true;
    return LITRYN_OK;
}

/* The rest of a paragraph-local edit's semantic lists once its range is made again: the last
 * capture's past the range, each tag, byte offset and logical position moved by the range's
 * growth, when the range now carries nothing, leaves nothing open and reads past itself only the
 * language it read before, and no link or span joins across either end of it. `taken` false
 * when not. */
static litryn_result semantics_after(litryn_native_presentation *p,
                                     const litryn_native_presentation *was,
                                     const paragraph_edit *edit,
                                     const litryn_text_itemization_view *items, size_t language,
                                     size_t language_length, bool *taken)
{
    *taken = false;
    const semantic_mark *marks = was->semantic_marks.data;
    const semantic_mark *made = p->semantic_marks.data;
    const size_t P = edit->paragraph, M = edit->was_count, N = edit->count;
    for (size_t k = P; k < P + N; ++k)
    {
        if (made[k].carried)
        {
            return LITRYN_OK;
        }
    }
    const semantic_mark none = {0};
    const semantic_mark *before = P ? &marks[P - 1] : &none;
    const semantic_mark *was_end = &marks[P + M - 1];
    const unsigned char *was_bytes = was->semantic_bytes.data;
    const unsigned char *bytes = p->semantic_bytes.data;
    if (made[P + N - 1].open || language_length != was_end->language_length ||
        (language_length &&
         memcmp(bytes + language, was_bytes + was_end->language, language_length)) ||
        (!was_end->bytes && p->semantic_bytes.length))
    {
        return LITRYN_OK;
    }
    const size_t logical = (size_t)edit->logical; /* Modular: exact either way. */
    const size_t grown_tags = p->tags.length - was_end->tags;
    const size_t grown_bytes = p->semantic_bytes.length - was_end->bytes;
    if (P + N < items->paragraph_count)
    {
        /* No link or span of the range reaches the next paragraph, then or now. */
        const size_t start = items->paragraphs[P + N].logical_start;
        const size_t was_start = start - logical;
        const litryn_native_link *links = p->links.data;
        const litryn_native_link *was_links = was->links.data;
        const litryn_native_span *spans = p->spans.data;
        const litryn_native_span *was_spans = was->spans.data;
        if ((p->links.length &&
             links[p->links.length - 1].logical_start + links[p->links.length - 1].logical_length >=
                 start) ||
            (was_end->links && was_links[was_end->links - 1].logical_start +
                                       was_links[was_end->links - 1].logical_length >=
                                   was_start) ||
            (p->spans.length &&
             spans[p->spans.length - 1].logical_start + spans[p->spans.length - 1].logical_length >=
                 start) ||
            (was_end->spans && was_spans[was_end->spans - 1].logical_start +
                                       was_spans[was_end->spans - 1].logical_length >=
                                   was_start))
        {
            return LITRYN_OK;
        }
    }
    const size_t first_tag = p->tags.length;
    const size_t first_link = p->links.length;
    const size_t first_span = p->spans.length;
    const size_t first_formula = p->formulas.length;
    TRY(litryn_vector_append(&p->tags, (const litryn_native_tag *)was->tags.data + was_end->tags,
                             was->tags.length - was_end->tags));
    litryn_native_tag *tags = p->tags.data;
    for (size_t k = first_tag; k < p->tags.length; ++k)
    {
        litryn_native_tag *t = &tags[k];
        semantic_unboxed(t);
        if (!semantic_tag(&t->parent, before, was_end, grown_tags) ||
            !semantic_offset(&t->alt, t->alt_length, before, was_end, grown_bytes, language) ||
            !semantic_offset(&t->language, t->language_length, before, was_end, grown_bytes,
                             language) ||
            !semantic_offset(&t->title, t->title_length, before, was_end, grown_bytes, language))
        {
            return LITRYN_OK;
        }
    }
    TRY(litryn_vector_append(&p->links,
                             (const litryn_native_link *)was->links.data + was_end->links,
                             was->links.length - was_end->links));
    litryn_native_link *links = p->links.data;
    for (size_t k = first_link; k < p->links.length; ++k)
    {
        litryn_native_link *l = &links[k];
        l->logical_start += logical;
        if (!semantic_tag(&l->tag, before, was_end, grown_tags) ||
            (l->tag != SIZE_MAX && l->tag < first_tag) ||
            !semantic_offset(&l->uri, l->uri_length, before, was_end, grown_bytes, language))
        {
            return LITRYN_OK;
        }
        TRY(litryn_held_text_hold(&p->names, l->label, strlen(l->label), &l->label));
        if (l->tag != SIZE_MAX)
        {
            tags[l->tag].key += logical; /* A link's key is where it starts. */
        }
    }
    TRY(litryn_vector_append(&p->spans,
                             (const litryn_native_span *)was->spans.data + was_end->spans,
                             was->spans.length - was_end->spans));
    litryn_native_span *spans = p->spans.data;
    for (size_t k = first_span; k < p->spans.length; ++k)
    {
        litryn_native_span *r = &spans[k];
        r->logical_start += logical;
        if (!semantic_tag(&r->tag, before, was_end, grown_tags) || r->tag == SIZE_MAX ||
            r->tag < first_tag)
        {
            return LITRYN_OK;
        }
        /* A Span's or an object's Figure's key is where it starts; a mark's Lbl has none, its
         * Note the mark's start. */
        size_t keyed = r->tag;
        if (tags[keyed].role == LITRYN_TEXT_SVG_ROLE_LBL)
        {
            keyed = tags[keyed].parent;
            if (keyed == SIZE_MAX || keyed < first_tag ||
                tags[keyed].role != LITRYN_TEXT_SVG_ROLE_NOTE)
            {
                return LITRYN_OK;
            }
        }
        tags[keyed].key += logical;
    }
    TRY(litryn_vector_append(&p->formulas,
                             (const litryn_native_formula *)was->formulas.data + was_end->formulas,
                             was->formulas.length - was_end->formulas));
    litryn_native_formula *formulas = p->formulas.data;
    for (size_t k = first_formula; k < p->formulas.length; ++k)
    {
        litryn_native_formula *f = &formulas[k];
        f->logical_start += logical;
        if (!semantic_tag(&f->tag, before, was_end, grown_tags) || f->tag == SIZE_MAX ||
            f->tag < first_tag ||
            !semantic_offset(&f->text, f->text_length, before, was_end, grown_bytes, language))
        {
            return LITRYN_OK;
        }
        tags[f->tag].key += logical;
    }
    TRY(litryn_vector_append(&p->semantic_bytes, was_bytes + was_end->bytes,
                             was->semantic_bytes.length - was_end->bytes));
    const size_t first_mark = p->semantic_marks.length;
    TRY(litryn_vector_append(&p->semantic_marks, marks + P + M,
                             was->semantic_marks.length - (P + M)));
    semantic_mark *after = p->semantic_marks.data;
    for (size_t k = first_mark; k < p->semantic_marks.length; ++k)
    {
        semantic_mark *m = &after[k];
        m->tags += grown_tags;
        m->links += p->links.length - was->links.length;
        m->spans += p->spans.length - was->spans.length;
        m->formulas += p->formulas.length - was->formulas.length;
        m->bytes += grown_bytes;
        if (!semantic_tag(&m->tag, before, was_end, grown_tags) ||
            !semantic_offset(&m->language, m->language_length, before, was_end, grown_bytes,
                             language))
        {
            return LITRYN_OK;
        }
    }
    *taken = true;
    return LITRYN_OK;
}

/* What the story's text is and where it goes when followed. Plain data out of the authored tree,
 * resolved here because only this operation has it; the PDF is written long after, from these
 * records. Structure comes from the constructs the text really sits in, never from paint. With a
 * paragraph-local edit (`edit`, and `was` its last capture), the lists past and before its range
 * are the last ones moved where they prove the same (semantics_before), else made whole. */
static litryn_result
collect_semantics(litryn_allocator a, litryn_native_presentation *p,
                  const litryn_document_result *document, const litryn_source *source,
                  const litryn_authored_result *authored, const litryn_live_native_policy *policy,
                  const paragraph_edit *edit, const litryn_native_presentation *was, bool *moved)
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
    TRY(litryn_vector_init(&p->semantic_marks, a, sizeof(semantic_mark), _Alignof(semantic_mark)));
    if (moved)
    {
        *moved = false;
    }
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
    litryn_result s = LITRYN_OK;
    bool splicing = edit && was;
walk:
    p->language = p->language_length = 0;
    size_t next_note = 0; /* The first note whose body is not yet read. */
    size_t from = 0, to = items.paragraph_count;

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
    if (splicing)
    {
        STEP(semantics_before(p, was, edit, items.paragraph_count, &splicing));
        if (splicing)
        {
            from = edit->paragraph;
            to = from + edit->count;
            if (from)
            {
                const semantic_mark *before =
                    (const semantic_mark *)p->semantic_marks.data + from - 1;
                language = before->language;
                language_length = before->language_length;
            }
        }
    }
    STEP(litryn_vector_reserve(&p->semantic_marks, items.paragraph_count));
    for (size_t i = from; i < to; ++i)
    {
        const litryn_text_paragraph *q = &items.paragraphs[i];
        bool carried = false;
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
        /* An authored figure is its node; a generated one (doc.figure) its context. */
        const bool figured =
            litryn_authored_handle_is_valid(path.figure) || path.generated_figure != SIZE_MAX;
        const bool same_figure = figured && litryn_authored_handle_equal(figure, path.figure) &&
                                 generated_figure == path.generated_figure;
        const bool caption_first = text && path.caption && !q->object && figured && !same_figure;
        carried = figured || path.caption || q->object;
        for (size_t k = 0; k < path.depth; ++k)
        {
            carried |= path.roles[k] == LITRYN_TEXT_SVG_ROLE_NOTE;
        }
        if ((q->object && !(same_figure && figure_by_caption)) || caption_first)
        {
            /* A figure whose alternative text is written as empty is decoration, as in HTML. Its
             * picture, the \\image or \\group in its body, holds it. */
            const litryn_authored_handle owner = q->object ? q->owner : path.figure;
            litryn_authored_handle alt = litryn_authored_handle_null();
            /* An object anchored in text with no \\figure (LANGUAGE §5) is its own picture:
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
                /* A visual Lua set in text is its own picture, as one written there is. */
                anchored = made.semantic == LITRYN_TYPOGRAPHY_SEMANTIC_OBJECT;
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
            /* The text after a block inside its paragraph (LANGUAGE §12). */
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
            const char *label = "";
            litryn_authored_handle url = litryn_authored_handle_null();
            const size_t uri = p->semantic_bytes.length;
            if (held_generated != SIZE_MAX)
            {
                litryn_typography_context made;
                STEP(litryn_typography_get_context(items.typography, held_generated, &made));
                size_t length = 0;
                const char *named =
                    litryn_typography_semantic_label(items.typography, &made, &length);
                STEP(litryn_held_text_hold(&p->names, named, length, &label));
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
                STEP(litryn_semantic_target_label(source, model.source_id, authored, held,
                                                  &p->names, &label));
                /* A target written as a string is the address. */
                STEP(litryn_semantic_option_value(source, model.source_id, authored, held, "target",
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
            link.label = label;
            STEP(litryn_vector_append(&p->links, &link, 1));
        }
        /* Within its text (LANGUAGE §7: tags from structure, in reading order): a footnote's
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
            /* An object in its line with alternative text (LANGUAGE §5) is a Figure read where
             * it stands, its picture and its U+FFFC its marked content; with none, or an empty
             * one, it is its paragraph's content. */
            const litryn_text_object *in_text = litryn_text_object_at(&items, m.logical_start);
            if (in_text && !in_text->math)
            {
                const size_t alt_start = p->semantic_bytes.length;
                STEP(in_text_alt(source, model.source_id, authored, items.typography, m.context,
                                 &p->semantic_bytes));
                const size_t alt_length = p->semantic_bytes.length - alt_start;
                if (alt_length)
                {
                    size_t picture_tag = SIZE_MAX;
                    STEP(add_tag(p, LITRYN_TEXT_SVG_ROLE_FIGURE, 0, parent, &picture_tag));
                    litryn_native_tag *added = (litryn_native_tag *)p->tags.data + picture_tag;
                    added->key = m.logical_start;
                    added->alt = alt_start;
                    added->alt_length = alt_length;
                    added->has_alt = true;
                    const litryn_native_span picture = {picture_tag, m.logical_start,
                                                        litryn_text_object_length(in_text)};
                    STEP(litryn_vector_append(&p->spans, &picture, 1));
                    continue;
                }
            }
            litryn_native_tag *tags = p->tags.data;
            if (c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE_MARK)
            {
                carried = true;
                const note_place *placed =
                    notes.length ? (const note_place *)notes.data + notes.length - 1 : NULL;
                if (placed && after && last->tag == placed->label &&
                    litryn_authored_handle_equal(placed->owner, c->owner) &&
                    placed->generated == note_key(c))
                {
                    last->logical_length += m.logical_length; /* One mark of several runs. */
                    continue;
                }
                note_place note = {c->owner, note_key(c), SIZE_MAX, SIZE_MAX};
                STEP(add_tag(p, LITRYN_TEXT_SVG_ROLE_NOTE, 0, parent, &note.tag));
                ((litryn_native_tag *)p->tags.data)[note.tag].key = m.logical_start;
                STEP(add_tag(p, LITRYN_TEXT_SVG_ROLE_LBL, 0, note.tag, &note.label));
                STEP(litryn_vector_append(&notes, &note, 1));
                const litryn_native_span mark = {note.label, m.logical_start, m.logical_length};
                STEP(litryn_vector_append(&p->spans, &mark, 1));
                continue;
            }
            const char *own = NULL;
            STEP(litryn_typography_get_text(items.typography, c->values->language, &own));
            const size_t own_length = c->values->language.length;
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
        /* Maths (LANGUAGE §12): each object a Formula among its paragraph's text, inside the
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
        const semantic_mark mark = {.tags = p->tags.length,
                                    .links = p->links.length,
                                    .spans = p->spans.length,
                                    .formulas = p->formulas.length,
                                    .bytes = p->semantic_bytes.length,
                                    .language = language,
                                    .language_length = language_length,
                                    .tag = tag,
                                    .open = depth != 0,
                                    .carried = carried};
        STEP(litryn_vector_append(&p->semantic_marks, &mark, 1));
    }
#undef CONTAINER
    if (splicing)
    {
        STEP(semantics_after(p, was, edit, &items, language, language_length, &splicing));
        if (!splicing)
        {
            /* Made whole instead. */
            p->tags.length = p->links.length = p->spans.length = p->formulas.length = 0;
            p->semantic_bytes.length = p->semantic_marks.length = notes.length = 0;
            goto walk;
        }
    }
    if (moved)
    {
        *moved = splicing;
    }
    const semantic_mark *marks = p->semantic_marks.data;
    STEP(litryn_vector_reserve(&p->line_tags, display.line_count));
    for (size_t l = 0; l < display.line_count; ++l)
    {
        const size_t paragraph = display.lines[l].paragraph;
        if (paragraph >= p->semantic_marks.length)
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
            goto done;
        }
        STEP(litryn_vector_append(&p->line_tags, &marks[paragraph].tag, 1));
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
    /* One with a wrap, of no extent, where its box stands (stand_place). */
    for (size_t f = 0; f < p->figures.length; ++f)
    {
        const litryn_native_figure *object = (const litryn_native_figure *)p->figures.data + f;
        if (!object->stands || object->line >= p->line_tags.length)
        {
            continue;
        }
        const size_t tag = ((const size_t *)p->line_tags.data)[object->line];
        if (tag == SIZE_MAX)
        {
            continue;
        }
        litryn_layout_unit width = 0, height = 0;
        STEP(litryn_layout_from_length(object->width, &width));
        STEP(litryn_layout_from_length(object->height, &height));
        litryn_native_tag *t = (litryn_native_tag *)p->tags.data + tag;
        t->box[0] = object->stand_x + object->nudge[0];
        t->box[1] = object->stand_y + object->nudge[1];
        t->box[2] = t->box[0] + width;
        t->box[3] = t->box[1] + height;
    }
    /* An object in its line's Figure: its picture's box, where it paints (collect_figures), in its
     * line's coordinates; turned in a turned cell, it has none. */
    const litryn_native_figure *placed_figures = p->figures.data;
    for (size_t f = 0; f < p->figures.length; ++f)
    {
        const litryn_native_figure *object = &placed_figures[f];
        const bool turned =
            object->axes[0] || object->axes[1] || object->axes[2] || object->axes[3];
        if (!object->in_text || turned)
        {
            continue;
        }
        const litryn_native_span *runs = p->spans.data;
        size_t tag = SIZE_MAX;
        for (size_t k = 0; k < p->spans.length && tag == SIZE_MAX; ++k)
        {
            tag = runs[k].logical_start == object->logical &&
                          ((const litryn_native_tag *)p->tags.data)[runs[k].tag].role ==
                              LITRYN_TEXT_SVG_ROLE_FIGURE
                      ? runs[k].tag
                      : SIZE_MAX;
        }
        if (tag == SIZE_MAX || object->line >= display.line_count)
        {
            continue;
        }
        litryn_layout_unit width = 0, height = 0;
        STEP(litryn_layout_from_length(object->width, &width));
        STEP(litryn_layout_from_length(object->height, &height));
        const litryn_glyph_geometry_line *l = &display.lines[object->line];
        const litryn_layout_unit left =
            (object->margin ? object->margin_x : object->inline_start) + object->nudge[0];
        const litryn_layout_unit top =
            (object->margin ? object->margin_y : l->baseline - height) + object->nudge[1];
        litryn_native_tag *t = (litryn_native_tag *)p->tags.data + tag;
        t->boxed = true;
        t->line = object->line;
        t->box[0] = left;
        t->box[1] = top;
        t->box[2] = left + width;
        t->box[3] = top + height;
    }
#undef STEP
done:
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
        /* Its heading or figure, and its list item or note: each numbered element a reference
         * can name (LANGUAGE §8 "Numbered elements"). */
        for (unsigned pass = 0; pass < 2; ++pass)
        {
            litryn_authored_handle owner;
            size_t generated;
            TRY(enclosing(items.typography, authored, q->context,
                          pass ? LITRYN_AUTHORED_CORE_ITEM : LITRYN_AUTHORED_CORE_HEADING,
                          pass ? LITRYN_AUTHORED_CORE_NOTE : LITRYN_AUTHORED_CORE_FIGURE,
                          LITRYN_TYPOGRAPHY_SEMANTIC_HEADING, LITRYN_TYPOGRAPHY_SEMANTIC_FIGURE,
                          &owner, &generated));
            const litryn_semantic_entry *entry = litryn_authored_handle_is_valid(owner) && index
                                                     ? litryn_semantic_find_node(index, owner)
                                                     : NULL;
            TRY(add_label(p, items.typography, entry, generated, line));
        }
    }
    TRY(margin_labels(p, &items, &display, authored, index));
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
    litryn_section_unit **units = p->chunk_units.data;
    for (size_t i = 0; i < p->chunk_units.length; ++i)
    {
        litryn_section_unit_drop(units[i]);
    }
    litryn_vector_destroy(&p->chunk_units);
    units = p->context_units.data;
    for (size_t i = 0; i < p->context_units.length; ++i)
    {
        litryn_section_unit_drop(units[i]);
    }
    litryn_vector_destroy(&p->context_units);
    litryn_vector_destroy(&p->context_firsts);
    litryn_native_inspection_destroy(p->inspection);
    litryn_forward_targets_destroy(&p->edits);
    litryn_visual_answers_destroy(&p->answers);
    litryn_text_layout_continuation_destroy(p->continuation);
    litryn_render_frame_destroy(p->frame);
    litryn_vector_destroy(&p->source);
    litryn_vector_destroy(&p->html);
    litryn_vector_destroy(&p->stand_ins);
    litryn_vector_destroy(&p->figures);
    litryn_vector_destroy(&p->placements);
    litryn_vector_destroy(&p->links);
    litryn_vector_destroy(&p->formulas);
    litryn_vector_destroy(&p->spans);
    litryn_vector_destroy(&p->labels);
    litryn_held_text_destroy(&p->names);
    litryn_vector_destroy(&p->headings);
    litryn_vector_destroy(&p->placed_tables);
    litryn_vector_destroy(&p->placed_figures);
    litryn_vector_destroy(&p->semantic_bytes);
    litryn_vector_destroy(&p->tags);
    litryn_vector_destroy(&p->line_tags);
    litryn_vector_destroy(&p->semantic_marks);
    litryn_vector_destroy(&p->boxes);
    litryn_stop_table_destroy(&p->stops);
    litryn_vector_destroy(&p->box_runs);
    litryn_vector_destroy(&p->line_runs);
    litryn_vector_destroy(&p->line_apart);
    litryn_vector_destroy(&p->table_paints);
    litryn_vector_destroy(&p->table_repeats);
    litryn_vector_destroy(&p->table_bands);
    litryn_vector_destroy(&p->table_spans);
    litryn_vector_destroy(&p->line_tables);
    *p = (litryn_native_presentation){0};
}

/* Whether two inspections hold equal regions and contributors on their pages before `pages`
 * (SIZE_MAX: on every page), x holding none on a later page: regions run in page order, so those
 * are each one's first ones. */
static bool captures_equal(const litryn_native_inspection *x, const litryn_native_inspection *y,
                           size_t pages)
{
    litryn_inspection_view a;
    litryn_inspection_view b;
    litryn_inspection_work w;
    if (litryn_native_inspection_get(x, &a, &w) != LITRYN_OK ||
        litryn_native_inspection_get(y, &b, &w) != LITRYN_OK ||
        a.component_count != b.component_count || a.pages != b.pages || a.lines > b.lines ||
        a.clusters > b.clusters || a.edit_target_count != b.edit_target_count ||
        (pages == SIZE_MAX && (a.lines != b.lines || a.clusters != b.clusters)) ||
        a.region_count > b.region_count || a.contributor_count > b.contributor_count ||
        (pages == SIZE_MAX &&
         (a.region_count != b.region_count || a.contributor_count != b.contributor_count)))
    {
        return false;
    }
    /* Each side read through its own segments: a shared chunk is compared like any other. */
    for (size_t i = 0; i < b.region_count; ++i)
    {
        litryn_inspection_region rx;
        litryn_inspection_region qx;
        if (litryn_native_inspection_region(y, i, &qx) != LITRYN_OK)
        {
            return false;
        }
        if (i == a.region_count)
        {
            if (qx.page < pages)
            {
                return false;
            }
            break;
        }
        if (litryn_native_inspection_region(x, i, &rx) != LITRYN_OK)
        {
            return false;
        }
        const litryn_inspection_region *r = &rx;
        const litryn_inspection_region *q = &qx;
        if (r->page >= pages || r->left != q->left || r->top != q->top || r->right != q->right ||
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

/* Whether two edit captures hold equal cells and stop sources on their pages before `pages`
 * (SIZE_MAX: on every page), x holding none on a later page: cells run in page order. */
static bool edits_equal(const litryn_native_edit_capture *x, const litryn_native_edit_capture *y,
                        size_t pages)
{
    litryn_native_edit_view a;
    litryn_native_edit_view b;
    if (litryn_native_edit_get(x->geometry, &a) != LITRYN_OK ||
        litryn_native_edit_get(y->geometry, &b) != LITRYN_OK || a.count > b.count ||
        (pages == SIZE_MAX && a.count != b.count) || x->stop_count != 2 * a.count ||
        y->stop_count != 2 * b.count)
    {
        return false;
    }
    /* Each side read through its own segments: a shared chunk is compared like any other. */
    litryn_native_edit_reader xr = {.index = x->geometry};
    litryn_native_edit_reader yr = {.index = y->geometry};
    for (size_t i = 0; i < b.count; ++i)
    {
        litryn_native_edit_cell cx;
        litryn_native_edit_cell cy;
        if (litryn_native_edit_read(&yr, i, &cy) != LITRYN_OK)
        {
            return false;
        }
        if (i == a.count)
        {
            if (cy.page < pages)
            {
                return false;
            }
            break;
        }
        if (litryn_native_edit_read(&xr, i, &cx) != LITRYN_OK)
        {
            return false;
        }
        const litryn_native_edit_cell *c = &cx;
        const litryn_native_edit_cell *d = &cy;
        if (c->page >= pages || c->target != d->target || c->page != d->page ||
            c->line != d->line || c->cluster != d->cluster || c->start != d->start ||
            c->length != d->length || c->left != d->left || c->top != d->top ||
            c->right != d->right || c->bottom != d->bottom || c->rtl != d->rtl ||
            c->suppressed != d->suppressed || c->kind != d->kind ||
            c->singleton_right != d->singleton_right || c->continued != d->continued ||
            c->opening != d->opening || c->joined_before != d->joined_before ||
            c->joined_after != d->joined_after || c->navigation_group != d->navigation_group ||
            c->logical_before_word != d->logical_before_word ||
            c->logical_after_word != d->logical_after_word || c->units != d->units)
        {
            return false;
        }
    }
    return litryn_native_edit_sources_equal(x, y, x->stop_count);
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

/* A line on a page holding a repeated table row's band (LANGUAGE §8), in this display or the
 * last, is captured afresh, as its page is: a band follows rows elsewhere, which no moved line's
 * records show, so a moved line's regions would keep a band it lost or lack one it gained. */
static litryn_result unband_moves(litryn_allocator a, const litryn_text_display_view *shown,
                                  const litryn_text_display *previous, const litryn_vector *now,
                                  const litryn_vector *before, litryn_vector *moves)
{
    litryn_text_display_view last;
    TRY(litryn_text_display_get(previous, &last));
    const size_t pages = shown->page_count + last.page_count;
    bool *banded = NULL;
    TRY(litryn_allocate(a, pages ? pages : 1, _Alignof(bool), (void **)&banded));
    memset(banded, 0, pages ? pages : 1);
    litryn_result s = LITRYN_OK;
    const litryn_inspection_band *bands = now->data;
    for (size_t k = 0; s == LITRYN_OK && k < now->length; ++k)
    {
        s = bands[k].line < shown->line_count &&
                    shown->lines[bands[k].line].page < shown->page_count
                ? LITRYN_OK
                : LITRYN_ERROR_INVALID_ARGUMENT;
        if (s == LITRYN_OK)
        {
            banded[shown->lines[bands[k].line].page] = true;
        }
    }
    bands = before->data;
    for (size_t k = 0; s == LITRYN_OK && k < before->length; ++k)
    {
        s = bands[k].line < last.line_count && last.lines[bands[k].line].page < last.page_count
                ? LITRYN_OK
                : LITRYN_ERROR_INVALID_ARGUMENT;
        if (s == LITRYN_OK)
        {
            banded[shown->page_count + last.lines[bands[k].line].page] = true;
        }
    }
    litryn_line_move *m = moves->data;
    for (size_t i = 0; s == LITRYN_OK && i < moves->length && i < shown->line_count; ++i)
    {
        if (m[i].from == SIZE_MAX)
        {
            continue;
        }
        if (m[i].from >= last.line_count || shown->lines[i].page >= shown->page_count ||
            last.lines[m[i].from].page >= last.page_count)
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        if (banded[shown->lines[i].page] || banded[shown->page_count + last.lines[m[i].from].page])
        {
            m[i].from = SIZE_MAX;
        }
    }
    litryn_deallocate(a, banded, pages ? pages : 1, _Alignof(bool));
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

/* The story's semantic lists but its tags, as collect_semantics makes them. */
#define SEMANTIC_VECTORS(X) \
    X(links); \
    X(formulas); \
    X(spans); \
    X(labels); \
    X(headings); \
    X(placed_tables); \
    X(placed_figures); \
    X(semantic_bytes); \
    X(line_tags); \
    X(semantic_marks)

/* A paragraph-local edit's semantic lists: the last capture's, which no record of a plain
 * paragraph in a plain story changes (paragraph_edit): its tag is its context's, its lines' tags
 * its lines', and nothing names a logical position. */
static litryn_result semantics_taken(litryn_allocator a, litryn_native_presentation *p,
                                     const litryn_native_presentation *was)
{
#define TAKE(name) \
    TRY(litryn_vector_init(&p->name, a, was->name.element_size, was->name.alignment)); \
    TRY(litryn_vector_append(&p->name, was->name.data, was->name.length))
    SEMANTIC_VECTORS(TAKE);
    TAKE(tags);
#undef TAKE
    /* Labels held here, as made. */
    litryn_native_link *links = p->links.data;
    for (size_t k = 0; k < p->links.length; ++k)
    {
        TRY(litryn_held_text_hold(&p->names, links[k].label, strlen(links[k].label),
                                  &links[k].label));
    }
    litryn_native_label *labels = p->labels.data;
    for (size_t k = 0; k < p->labels.length; ++k)
    {
        TRY(litryn_held_text_hold(&p->names, labels[k].label, strlen(labels[k].label),
                                  &labels[k].label));
    }
    p->language = was->language;
    p->language_length = was->language_length;
    return LITRYN_OK;
}

static bool semantics_equal(const litryn_native_presentation *x,
                            const litryn_native_presentation *y)
{
#define SAME(name) \
    do \
    { \
        if (x->name.length != y->name.length || \
            (x->name.length && \
             memcmp(x->name.data, y->name.data, x->name.length * x->name.element_size))) \
        { \
            return false; \
        } \
    } while (0)
    /* Links, labels and formulas field by field: labels are each presentation's own, and a
     * formula's padding is never written alike. */
#define SAME_EXCEPT(name) \
    do \
    { \
        if (&x->name != &x->links && &x->name != &x->labels && &x->name != &x->formulas) \
        { \
            SAME(name); \
        } \
        else if (x->name.length != y->name.length) \
        { \
            return false; \
        } \
    } while (0)
    SEMANTIC_VECTORS(SAME_EXCEPT);
#undef SAME_EXCEPT
#undef SAME
    const litryn_native_link *lx = x->links.data, *ly = y->links.data;
    for (size_t i = 0; i < x->links.length; ++i)
    {
        if (lx[i].tag != ly[i].tag || lx[i].logical_start != ly[i].logical_start ||
            lx[i].logical_length != ly[i].logical_length || lx[i].uri != ly[i].uri ||
            lx[i].uri_length != ly[i].uri_length || strcmp(lx[i].label, ly[i].label))
        {
            return false;
        }
    }
    const litryn_native_label *bx = x->labels.data, *by = y->labels.data;
    for (size_t i = 0; i < x->labels.length; ++i)
    {
        if (bx[i].line != by[i].line || strcmp(bx[i].label, by[i].label))
        {
            return false;
        }
    }
    const litryn_native_formula *fx = x->formulas.data, *fy = y->formulas.data;
    for (size_t i = 0; i < x->formulas.length; ++i)
    {
        if (fx[i].tag != fy[i].tag || fx[i].logical_start != fy[i].logical_start ||
            fx[i].logical_length != fy[i].logical_length || fx[i].text != fy[i].text ||
            fx[i].text_length != fy[i].text_length || fx[i].display != fy[i].display)
        {
            return false;
        }
    }
    if (x->tags.length != y->tags.length)
    {
        return false;
    }
    /* Tags field by field: their padding is never written alike. */
    const litryn_native_tag *a = x->tags.data;
    const litryn_native_tag *b = y->tags.data;
    for (size_t i = 0; i < x->tags.length; ++i)
    {
        if (a[i].role != b[i].role || a[i].level != b[i].level || a[i].parent != b[i].parent ||
            a[i].key != b[i].key || a[i].alt != b[i].alt || a[i].alt_length != b[i].alt_length ||
            a[i].has_alt != b[i].has_alt || a[i].language != b[i].language ||
            a[i].language_length != b[i].language_length || a[i].boxed != b[i].boxed ||
            a[i].line != b[i].line || memcmp(a[i].box, b[i].box, sizeof(a[i].box)) ||
            a[i].row_span != b[i].row_span || a[i].column_span != b[i].column_span ||
            a[i].continues != b[i].continues || a[i].title != b[i].title ||
            a[i].title_length != b[i].title_length)
        {
            return false;
        }
    }
    return x->language == y->language && x->language_length == y->language_length;
}

/* Whether a paragraph's text is its own Text's alone, with nothing another paragraph or page reads
 * or that reads them: no generated text, marker, object, maths, tab, hard break or fixed space. */
static bool plain_paragraph(const litryn_evaluated_snapshot *v, size_t paragraph)
{
    const litryn_text_paragraph *q = &v->paragraphs[paragraph];
    if (q->kind != LITRYN_TEXT_PARAGRAPH_TEXT || q->list_marker || q->object || q->continues ||
        q->transient || q->heading_level || q->edge || q->marker_origin.length || !q->item_count)
    {
        return false;
    }
    size_t at = 0;
    for (size_t i = 0; i < q->item_count; ++i)
    {
        const litryn_text_item item = litryn_evaluated_item_at(v, &at, q->first_item + i);
        if (item.kind != LITRYN_TEXT_ITEM_TEXT && item.kind != LITRYN_TEXT_ITEM_ORDINARY_SPACE &&
            item.kind != LITRYN_TEXT_ITEM_SUPPRESSED_ORDINARY)
        {
            return false;
        }
    }
    at = 0;
    for (size_t i = 0; i < q->mapping_count; ++i)
    {
        const litryn_text_mapping m =
            litryn_text_mapping_at(&v->records, &at, q->first_mapping + i);
        /* Its own Text's, or exterior trivia a paragraph end suppresses: real source. */
        const bool own =
            m.owner.domain == LITRYN_FLOW_AUTHORED && litryn_authored_handle_is_valid(m.text);
        const bool trivia = m.owner.domain == LITRYN_FLOW_SOURCE_TRIVIA &&
                            m.role == LITRYN_TEXT_ITEM_SUPPRESSED_ORDINARY;
        if ((!own && !trivia) || m.generated_length || m.origin.source_entry)
        {
            return false;
        }
    }
    return true;
}

/* Whether an empty paragraph's marker (a `\blankline`'s bytes, which no chunk maps) moved by
 * `source` from the last paragraph `x` to `y`: in this file by it, in an included one not at
 * all. */
static bool marker_moved(const litryn_text_paragraph *x, const litryn_text_paragraph *y,
                         litryn_i64 source)
{
    const litryn_authored_origin a = x->marker_origin;
    const litryn_authored_origin b = y->marker_origin;
    return a.length == b.length && a.source_entry == b.source_entry &&
           (!a.length || (litryn_i64)(b.start - a.start) == (a.source_entry ? 0 : source));
}

/* Whether a story's last capture holds nothing whose records name logical positions or that one
 * paragraph's text could change elsewhere: links, maths, spans, notes, labels, headings, figures,
 * tables and paragraph boxes. */
static bool plain_story(const litryn_native_presentation *was)
{
    return !was->links.length && !was->formulas.length && !was->spans.length &&
           !was->labels.length && !was->headings.length && !was->placed_tables.length &&
           !was->placed_figures.length && !was->figures.length && !was->boxes.length &&
           !was->table_paints.length && !was->table_repeats.length;
}

/* The proof's first part, from the evaluated views alone: every paragraph's records the last ones
 * moved but those of one range of plain paragraphs, which replaced a range of plain paragraphs,
 * in a plain story whose contexts and occurrences outside the range are the last ones moved. */
static litryn_result edit_records(litryn_allocator a, const litryn_native_presentation *was,
                                  const litryn_evaluated_view *now, bool verify,
                                  paragraph_edit *edit)
{
    const litryn_evaluated_view *last = litryn_render_frame_semantics(was->frame);
    litryn_evaluated_snapshot x;
    litryn_evaluated_snapshot y;
    TRY(litryn_evaluated_get(last, &x));
    TRY(litryn_evaluated_get(now, &y));
    if (!y.paragraph_count || !x.paragraph_count ||
        x.records.chunk_count != x.paragraph_count + 1 ||
        y.records.chunk_count != y.paragraph_count + 1)
    {
        edit->outcome = LITRYN_PARAGRAPH_EDIT_PARAGRAPHS;
        return LITRYN_OK;
    }
    const bool plain = plain_story(was);
    if (!plain && !edit->ask_alone)
    {
        edit->outcome = LITRYN_PARAGRAPH_EDIT_CONTENT;
        return LITRYN_OK;
    }
    const size_t count = y.paragraph_count + 1;
    TRY(litryn_allocate(a, count * sizeof(size_t), _Alignof(size_t), (void **)&edit->chunks));
    edit->chunk_count = count;
    size_t p = 0;
    size_t m = 1;
    size_t n = 1;
    if (x.paragraph_count == y.paragraph_count)
    {
        bool contexts = false;
        TRY(litryn_snapshot_contexts_match(last, now, &contexts));
        if (!contexts)
        {
            edit->outcome = LITRYN_PARAGRAPH_EDIT_CONTEXTS;
            return LITRYN_OK;
        }
        size_t changed = 0;
        TRY(litryn_snapshot_chunks_in_place(last, now, edit->chunks, count, verify, &changed));
        while (p < count && edit->chunks[p] != SIZE_MAX)
        {
            ++p;
        }
        if (changed != 1)
        {
            p = count;
        }
    }
    else
    {
        TRY(litryn_snapshot_chunks_range(last, now, edit->chunks, count, verify, &p, &m, &n));
    }
    if (p >= y.paragraph_count || !m || !n || p + m > x.paragraph_count ||
        p + n > y.paragraph_count)
    {
        edit->outcome = LITRYN_PARAGRAPH_EDIT_RECORDS;
        return LITRYN_OK;
    }
    for (size_t i = 0; i < m; ++i)
    {
        if (!plain_paragraph(&x, p + i))
        {
            edit->outcome = LITRYN_PARAGRAPH_EDIT_CONTENT;
            return LITRYN_OK;
        }
    }
    for (size_t i = 0; i < n; ++i)
    {
        if (!plain_paragraph(&y, p + i))
        {
            edit->outcome = LITRYN_PARAGRAPH_EDIT_CONTENT;
            return LITRYN_OK;
        }
    }
    if (m == 1 && n == 1)
    {
        if (x.paragraphs[p].context != y.paragraphs[p].context)
        {
            edit->outcome = LITRYN_PARAGRAPH_EDIT_CONTENT;
            return LITRYN_OK;
        }
    }
    else
    {
        bool same = false;
        TRY(litryn_snapshot_range_match(last, now, p, m, n, &same));
        if (!same)
        {
            edit->outcome = LITRYN_PARAGRAPH_EDIT_CONTEXTS;
            return LITRYN_OK;
        }
    }
    /* Every later chunk moved by the paragraphs' own differences: in their logical length, items
     * and mappings, and in their source, which the next chunk's base states; and in the
     * occurrences and contexts they hold, which the bases state too. */
    const litryn_text_chunk_place *xc = x.records.chunks;
    const litryn_text_chunk_place *yc = y.records.chunks;
    edit->paragraph = p;
    edit->count = n;
    edit->was_count = m;
    edit->logical = (litryn_i64)(yc[p + n].logical - xc[p + m].logical);
    /* The source moved by what the first later record stating one moved by: a chunk's base, or
     * an empty paragraph's marker, which no chunk maps. With none, nothing later names source. */
    edit->source = 0;
    for (size_t i = p + n; i < count; ++i)
    {
        const size_t j = i - n + m;
        if (x.bases[j].source != UINT64_MAX)
        {
            edit->source = (litryn_i64)(y.bases[i].source - x.bases[j].source);
            break;
        }
        const litryn_authored_origin marker =
            j < x.paragraph_count ? x.paragraphs[j].marker_origin : (litryn_authored_origin){0};
        if (marker.length && !marker.source_entry && i < y.paragraph_count)
        {
            edit->source = (litryn_i64)(y.paragraphs[i].marker_origin.start - marker.start);
            break;
        }
    }
    const size_t items = yc[p + n].item - xc[p + m].item;
    const size_t mappings = yc[p + n].mapping - xc[p + m].mapping;
    const size_t occurrences = y.occurrence_count - x.occurrence_count;
    const size_t contexts = y.context_count - x.context_count;
    for (size_t i = 0; i < count; ++i)
    {
        if (i >= p && i < p + n)
        {
            continue;
        }
        const bool after = i >= p + n;
        const size_t j = after ? i - n + m : i;
        const litryn_i64 logical = after ? edit->logical : 0;
        const litryn_i64 source = after ? edit->source : 0;
        if (edit->chunks[i] != j || (litryn_i64)(yc[i].logical - xc[j].logical) != logical ||
            yc[i].item - xc[j].item != (after ? items : 0) ||
            yc[i].mapping - xc[j].mapping != (after ? mappings : 0) ||
            (x.bases[j].source == UINT64_MAX) != (y.bases[i].source == UINT64_MAX) ||
            (x.bases[j].source != UINT64_MAX &&
             (litryn_i64)(y.bases[i].source - x.bases[j].source) != source) ||
            (i < y.paragraph_count &&
             (j >= x.paragraph_count ||
              !marker_moved(&x.paragraphs[j], &y.paragraphs[i], source))) ||
            (m != n &&
             ((x.bases[j].occurrence == SIZE_MAX) != (y.bases[i].occurrence == SIZE_MAX) ||
              (x.bases[j].context == SIZE_MAX) != (y.bases[i].context == SIZE_MAX) ||
              (x.bases[j].occurrence != SIZE_MAX &&
               y.bases[i].occurrence - x.bases[j].occurrence != (after ? occurrences : 0)) ||
              (x.bases[j].context != SIZE_MAX &&
               y.bases[i].context - x.bases[j].context != (after ? contexts : 0)))))
        {
            edit->outcome = LITRYN_PARAGRAPH_EDIT_RECORDS;
            return LITRYN_OK;
        }
    }
    edit->alone = m == 1 && n == 1;
    edit->outcome = plain ? LITRYN_PARAGRAPH_EDIT_TAKEN : LITRYN_PARAGRAPH_EDIT_CONTENT;
    return LITRYN_OK;
}

/* Whether a target of a story's last capture stands on a line of paragraph `p`. */
static litryn_result labelled(const litryn_native_presentation *was, size_t p, bool *found)
{
    *found = false;
    litryn_text_display_view display;
    TRY(litryn_text_display_get(litryn_render_frame_display(was->frame), &display));
    const litryn_native_label *labels = was->labels.data;
    for (size_t i = 0; i < was->labels.length && !*found; ++i)
    {
        *found =
            labels[i].line >= display.line_count || display.lines[labels[i].line].paragraph == p;
    }
    return LITRYN_OK;
}

/* Whether display line `l`'s paragraph is in the edit's range: of the new paragraphs, or of the
 * last ones. */
static bool in_range(const paragraph_edit *edit, size_t paragraph, bool was)
{
    return paragraph >= edit->paragraph &&
           paragraph - edit->paragraph < (was ? edit->was_count : edit->count);
}

/* The proof's second part, once the paragraphs are laid out: as many lines as before, each with
 * the same page, frame and extents, every other line where it stood (its paragraph's index moved
 * past the range), and every page holding none of them taken from the last display. Placement is
 * a function of those alone. */
static litryn_result edit_lines(const litryn_native_presentation *was,
                                const litryn_text_display *display, paragraph_edit *edit)
{
    litryn_text_display_view x;
    litryn_text_display_view y;
    TRY(litryn_text_display_get(litryn_render_frame_display(was->frame), &x));
    TRY(litryn_text_display_get(display, &y));
    /* Only the range's records changed: a different line count is its lines'. */
    edit->outcome = LITRYN_PARAGRAPH_EDIT_LINES;
    if (x.line_count != y.line_count)
    {
        return LITRYN_OK;
    }
    edit->outcome = LITRYN_PARAGRAPH_EDIT_PLACEMENT;
    if (x.page_count != y.page_count || !y.matches || !y.line_frames != !x.line_frames ||
        !y.line_boxes != !x.line_boxes || !y.line_columns != !x.line_columns ||
        !y.source_lines != !x.source_lines ||
        (y.source_lines &&
         memcmp(y.source_lines, x.source_lines, y.line_count * sizeof(*y.source_lines))))
    {
        return LITRYN_OK;
    }
    size_t first = 0;
    while (first < y.line_count && !in_range(edit, y.lines[first].paragraph, false))
    {
        ++first;
    }
    size_t end = first;
    while (end < y.line_count && in_range(edit, y.lines[end].paragraph, false))
    {
        ++end;
    }
    size_t count = 0; /* Its lines in paint order, which must be consecutive. */
    for (size_t l = end; l < y.line_count; ++l)
    {
        count += in_range(edit, y.lines[l].paragraph, false);
    }
    if (first == end || count)
    {
        return LITRYN_OK;
    }
    edit->outcome = LITRYN_PARAGRAPH_EDIT_LINES;
    for (size_t l = first; l < end; ++l)
    {
        const litryn_glyph_geometry_line *n = &y.lines[l];
        const litryn_glyph_geometry_line *o = &x.lines[l];
        if (!in_range(edit, o->paragraph, true) || n->page != o->page ||
            n->block_start != o->block_start || n->baseline != o->baseline ||
            n->block_end != o->block_end || n->inline_origin != o->inline_origin || n->turned ||
            n->nudge[0] || n->nudge[1] || o->turned ||
            (y.line_frames && y.line_frames[l] != x.line_frames[l]) ||
            (y.line_boxes && memcmp(&y.line_boxes[l], &x.line_boxes[l], sizeof(*y.line_boxes))) ||
            (y.line_columns &&
             memcmp(&y.line_columns[l], &x.line_columns[l], sizeof(*y.line_columns))))
        {
            return LITRYN_OK;
        }
    }
    if ((first && in_range(edit, x.lines[first - 1].paragraph, true)) ||
        (end < x.line_count && in_range(edit, x.lines[end].paragraph, true)))
    {
        return LITRYN_OK;
    }
    edit->outcome = LITRYN_PARAGRAPH_EDIT_PLACEMENT;
    const size_t first_page = y.lines[first].page;
    const size_t last_page = y.lines[end - 1].page;
    for (size_t i = 0; i < y.page_count; ++i)
    {
        if ((i < first_page || i > last_page) && y.matches[i] != i)
        {
            return LITRYN_OK;
        }
    }
    /* Every other line on its pages built as taking a last line would build it, or on a page
     * taken whole at its index (the range's bytes changed and its lines did not), with the
     * signature and place of the last line at its index: the records that line had. */
    if (!y.line_signature_ends || !x.line_signature_ends)
    {
        return LITRYN_OK;
    }
    const size_t growth = edit->count - edit->was_count; /* Modular: exact either way. */
    for (size_t l = y.pages[first_page].first_line;
         l < y.pages[last_page].first_line + y.pages[last_page].line_count; ++l)
    {
        if (l >= first && l < end)
        {
            continue;
        }
        const litryn_glyph_geometry_line *n = &y.lines[l];
        const litryn_glyph_geometry_line *o = &x.lines[l];
        const size_t ys = l ? y.line_signature_ends[l - 1] : 0;
        const size_t xs = l ? x.line_signature_ends[l - 1] : 0;
        const size_t length = y.line_signature_ends[l] - ys;
        const bool built = y.line_matches && y.line_matches[l] != SIZE_MAX;
        const size_t paragraph = o->paragraph >= edit->paragraph + edit->was_count
                                     ? o->paragraph + growth
                                     : o->paragraph;
        if ((!built && y.matches[n->page] != n->page) || n->page != o->page ||
            n->paragraph != paragraph || n->block_start != o->block_start ||
            n->baseline != o->baseline || n->block_end != o->block_end ||
            n->inline_origin != o->inline_origin || n->turned || !length ||
            x.line_signature_ends[l] - xs != length ||
            memcmp(y.line_signatures + ys, x.line_signatures + xs, length))
        {
            return LITRYN_OK;
        }
    }
    edit->first_line = first;
    edit->line_count = end - first;
    edit->outcome = LITRYN_PARAGRAPH_EDIT_TAKEN;
    return LITRYN_OK;
}

/* Where the text at logical offset `start` is written: the call whose component made it, else its
 * own bytes; false where neither is. */
static bool written_at(const litryn_evaluated_snapshot *view, size_t start,
                       litryn_authored_origin *out)
{
    size_t at = 0;
    for (size_t i = 0; i < view->mapping_count; ++i)
    {
        const litryn_evaluated_mapping m = litryn_evaluated_mapping_at(view, &at, i);
        if (start < m.source.logical_start ||
            start - m.source.logical_start >= m.source.logical_length)
        {
            continue;
        }
        if (m.component != SIZE_MAX)
        {
            *out = view->calls[view->components[m.component].call].whole;
            return true;
        }
        if (m.source.origin.length)
        {
            *out = m.source.origin;
            return true;
        }
    }
    return false;
}

/* Where the page marks text set without what it could not take, at the paragraph starting at
 * logical `start` (LANGUAGE "Problems and their stand-ins"): the box of that paragraph's lines in
 * the frame its first line is set in, on that frame's page. Unmarked when no line of it is set in
 * a frame. */
static void stand_in_mark(const litryn_text_display_view *d, size_t start,
                          litryn_publishing_problem *problem)
{
    size_t first = SIZE_MAX;
    for (size_t l = 0; d->framed && l < d->line_count && first == SIZE_MAX; ++l)
    {
        first = d->lines[l].logical_start == start ? l : SIZE_MAX;
    }
    if (first == SIZE_MAX)
    {
        return;
    }
    const litryn_line_box at = d->line_boxes[first];
    litryn_i64 box[4] = {at.left, at.top, at.right, at.bottom};
    for (size_t l = 0; l < d->line_count; ++l)
    {
        const litryn_line_box b = d->line_boxes[l];
        if (d->lines[l].paragraph != d->lines[first].paragraph || b.frame != at.frame ||
            b.page != at.page)
        {
            continue;
        }
        box[0] = b.left < box[0] ? b.left : box[0];
        box[1] = b.top < box[1] ? b.top : box[1];
        box[2] = b.right > box[2] ? b.right : box[2];
        box[3] = b.bottom > box[3] ? b.bottom : box[3];
    }
    problem->marked = true;
    problem->mark_owner = SIZE_MAX;
    problem->mark_page = at.page;
    problem->mark_frame = at.frame;
    memcpy(problem->mark, box, sizeof(box));
}

/* The object at a column's edge whose paragraph starts at logical `start`, or with `any` the first
 * such object: its paragraph holds no text, its construct its origin. */
static bool edge_object_at(const litryn_text_itemization_view *placed, size_t start, bool any,
                           litryn_authored_origin *out)
{
    for (size_t i = 0; i < placed->paragraph_count; ++i)
    {
        if (placed->paragraphs[i].object && placed->paragraphs[i].edge &&
            placed->paragraphs[i].marker_origin.length &&
            (any || placed->paragraphs[i].logical_start == start))
        {
            *out = placed->paragraphs[i].marker_origin;
            return true;
        }
    }
    return false;
}

/* Each paragraph text layout set without lanes or a span it could not take, and each text set
 * without the wraps it could not be set beside, as the problem it is, where its text is written and
 * marked where it is set (LANGUAGE "Problems and their stand-ins"), into p->stand_ins: lines moved
 * into a wrap at the object at a column's edge that moves them. */
static litryn_result stand_in_problems(litryn_allocator a, const litryn_evaluated_snapshot *view,
                                       const litryn_text_itemization_view *placed,
                                       const litryn_text_display *display,
                                       const litryn_vector *found, litryn_native_presentation *p)
{
    litryn_text_display_view shown;
    TRY(litryn_text_display_get(display, &shown));
    litryn_result s = litryn_vector_init(&p->stand_ins, a, sizeof(litryn_publishing_problem),
                                         _Alignof(litryn_publishing_problem));
    const litryn_text_layout_stand_in *stood = found->data;
    for (size_t i = 0; s == LITRYN_OK && i < found->length; ++i)
    {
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
            [LITRYN_TEXT_LAYOUT_REFUSAL_SCRIPT_SIZE] = LITRYN_PUBLISHING_HINT_SCRIPT_SIZE};
        litryn_publishing_problem problem = {.outcome = LITRYN_PUBLISHING_UNSUPPORTED};
        if ((size_t)stood[i].refusal >= sizeof(hints) / sizeof(*hints) || !hints[stood[i].refusal])
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        problem.hint = hints[stood[i].refusal];
        if ((stood[i].refusal == LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_ANCHOR &&
             edge_object_at(placed, stood[i].logical_start, false, &problem.origin)) ||
            (stood[i].refusal == LITRYN_TEXT_LAYOUT_REFUSAL_ANCHOR_FLOW &&
             edge_object_at(placed, stood[i].logical_start, false, &problem.origin)) ||
            written_at(view, stood[i].logical_start, &problem.origin))
        {
            stand_in_mark(&shown, stood[i].logical_start, &problem);
            s = litryn_vector_append(&p->stand_ins, &problem, 1);
        }
    }
    return s;
}

/* Each run of authored bytes no UTF-8 holds, standing as one U+FFFD (LANGUAGE "Problems and their
 * stand-ins", 3380), as the problem it is, at the run's bytes, into p->stand_ins: marked where its
 * U+FFFD is set, unmarked where it is set in no frame. Only paragraphs holding one are read. */
static litryn_result malformed_problems(const litryn_text_itemization_view *placed,
                                        const litryn_text_display *display,
                                        litryn_native_presentation *p)
{
    litryn_text_display_view shown;
    TRY(litryn_text_display_get(display, &shown));
    size_t chunk = 0;
    for (size_t q = 0; q < placed->paragraph_count; ++q)
    {
        const litryn_text_paragraph *paragraph = &placed->paragraphs[q];
        for (size_t i = paragraph->first_mapping;
             paragraph->malformed && i < paragraph->first_mapping + paragraph->mapping_count; ++i)
        {
            const litryn_text_mapping m = litryn_text_mapping_at(placed, &chunk, i);
            if (m.role != LITRYN_TEXT_ITEM_MALFORMED)
            {
                continue;
            }
            litryn_publishing_problem problem = {.outcome = LITRYN_PUBLISHING_UNSUPPORTED,
                                                 .hint = LITRYN_PUBLISHING_HINT_MALFORMED_TEXT,
                                                 .origin = m.origin};
            for (size_t l = 0; shown.framed && l < shown.line_count && !problem.marked; ++l)
            {
                const litryn_glyph_geometry_line *line = &shown.lines[l];
                if (m.logical_start < line->logical_start ||
                    m.logical_start - line->logical_start >= line->logical_length)
                {
                    continue;
                }
                for (size_t k = line->first_cluster;
                     k < line->first_cluster + line->cluster_count && !problem.marked; ++k)
                {
                    const litryn_text_display_cluster c = litryn_text_display_cluster_at(&shown, k);
                    if (m.logical_start < c.logical_start ||
                        m.logical_start - c.logical_start >= c.logical_length)
                    {
                        continue;
                    }
                    const litryn_glyph_geometry_cluster *g = &c.geometry;
                    const litryn_i64 box[4] = {
                        g->inline_start < g->inline_end ? g->inline_start : g->inline_end,
                        line->block_start,
                        g->inline_start < g->inline_end ? g->inline_end : g->inline_start,
                        line->block_end};
                    problem.marked = true;
                    problem.mark_owner = SIZE_MAX;
                    problem.mark_page = shown.line_boxes[l].page;
                    problem.mark_frame = shown.line_boxes[l].frame;
                    memcpy(problem.mark, box, sizeof(box));
                }
            }
            TRY(litryn_vector_append(&p->stand_ins, &problem, 1));
        }
    }
    return LITRYN_OK;
}

/* A paginate's text that fits at the top of no column, however many pages are added (LANGUAGE §7),
 * left out from its paragraph starting at logical `start` (LANGUAGE "Problems and their
 * stand-ins"): the problem at that paragraph, or at the object at a column's edge it is, which goes
 * with its anchor line; marked from its last placed line's top to that column's end. Sizing gives
 * the paginate the pages its placed text uses, so its text is overset only so. */
static litryn_result unplaced_problem(const litryn_evaluated_snapshot *view,
                                      const litryn_text_itemization_view *placed,
                                      const litryn_text_display *display, size_t start,
                                      litryn_native_presentation *p)
{
    litryn_text_display_view shown;
    TRY(litryn_text_display_get(display, &shown));
    litryn_publishing_problem problem = {.outcome = LITRYN_PUBLISHING_UNSUPPORTED,
                                         .hint = LITRYN_PUBLISHING_HINT_UNPLACED};
    if (!edge_object_at(placed, start, false, &problem.origin) &&
        !written_at(view, start, &problem.origin))
    {
        return LITRYN_OK;
    }
    if (shown.framed && shown.line_count)
    {
        const size_t last = shown.line_count - 1;
        const litryn_line_box column = shown.line_boxes[last];
        const litryn_layout_unit top = shown.lines[last].block_start;
        const litryn_i64 box[4] = {column.left, top < column.bottom ? top : column.top,
                                   column.right, column.bottom};
        problem.marked = true;
        problem.mark_owner = SIZE_MAX;
        problem.mark_page = column.page;
        problem.mark_frame = column.frame;
        memcpy(problem.mark, box, sizeof(box));
    }
    return litryn_vector_append(&p->stand_ins, &problem, 1);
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
 * pending past its exact pages holds the same display records, page semantics, inspection regions
 * and editing cells on every exact page as the same story captured whole and cold, from no last
 * capture or plan store. */
static litryn_result prefix_check(litryn_allocator a, const litryn_document_result *document,
                                  const litryn_source *source, const litryn_syntax_tree *syntax,
                                  const litryn_authored_result *authored, litryn_u64 publication,
                                  const litryn_live_native_policy *policy,
                                  litryn_evaluated_limits projection,
                                  const litryn_native_presentation *p)
{
    litryn_text_display_view shown;
    TRY(litryn_text_display_get(litryn_render_frame_display(p->frame), &shown));
    if (shown.exact_pages == shown.page_count)
    {
        return LITRYN_OK;
    }
    litryn_live_native_policy cold = *policy;
    cold.exact_pages = 0;
    cold.previous = NULL;
    cold.reuse = NULL;
    cold.verify_pages = false;
    cold.records_allocator = (litryn_allocator){0};
    cold.capture_limits = NULL;
    cold.serialization = NULL;
    cold.hold_lines = false;
    cold.on_layout = NULL;
    cold.on_layout_user = NULL;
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
                 y.exact_pages == y.page_count &&
                 part->page_semantics.ends.length == x.page_count &&
                 whole->page_semantics.ends.length == y.page_count;
    if (s == LITRYN_OK && equal)
    {
        s = litryn_text_display_prefix_equal(a, litryn_render_frame_display(part->frame),
                                             litryn_render_frame_display(whole->frame), &equal);
    }
    for (size_t i = 0; s == LITRYN_OK && equal && i < x.exact_pages; ++i)
    {
        equal = litryn_page_semantics_equal(&part->page_semantics, i, &whole->page_semantics, i);
    }
    if (s == LITRYN_OK && equal && (part->inspection || whole->inspection))
    {
        equal = part->inspection && whole->inspection &&
                captures_equal(part->inspection, whole->inspection, x.exact_pages);
    }
    if (s == LITRYN_OK && equal && (part->interaction.geometry || whole->interaction.geometry))
    {
        equal = part->interaction.geometry && whole->interaction.geometry &&
                edits_equal(&part->interaction, &whole->interaction, x.exact_pages);
    }
    litryn_native_presentation_destroy(&story->shown);
    litryn_deallocate(a, held, sizeof(whole_story), _Alignof(whole_story));
    return s == LITRYN_OK && !equal ? LITRYN_ERROR_INVALID_ARGUMENT : s;
}

/* A paragraph's break moved to another (its anchored object's or list marker's) takes whether it
 * opens a `first` page along, where that is kept. */
static void move_first(litryn_vector *firsts, size_t from, size_t to)
{
    if (from < firsts->length && to < firsts->length)
    {
        bool *first = firsts->data;
        first[to] = first[from];
        first[from] = false;
    }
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
    litryn_vector bounds = {0}, bound_lines = {0}; /* Only the outlines the capture reads. */
    litryn_vector packet = {0};
    litryn_vector packet_ends = {0};
    size_t packet_length = 0;
    litryn_vector svg = {0};
    litryn_vector frame_spacing = {0};
    litryn_vector frame_struts = {0};
    litryn_vector frame_composers = {0};
    litryn_vector frame_breaks = {0};
    /* Per paragraph, for on_layout only: whether a page its break opens is a `first` page. */
    litryn_vector frame_firsts = {0};
    litryn_vector frame_floors = {0}; /* Per paragraph: its first floor (first_floors). */
    bool has_floors = false;
    litryn_vector frame_keeps = {0};
    litryn_vector frame_placements = {0};
    litryn_vector stood = {0}; /* litryn_text_layout_stand_in: paragraphs set without lanes. */
    bool has_keeps = false;
    litryn_vector frame_indents = {0};
    litryn_vector frame_hanging = {0};
    litryn_vector frame_insets = {0}; /* Two per paragraph: its box's left and right insets. */
    litryn_vector frame_kept = {0};   /* Per paragraph: the box's top inset a region's top keeps. */
    /* Per paragraph: its first line's indent (signed) and its end indent (LANGUAGE §4). */
    litryn_vector frame_lines = {0};
    litryn_vector frame_lanes = {0};      /* Per paragraph: its lanes (`split`), zero for none. */
    litryn_vector frame_gutters = {0};    /* Per paragraph: its lanes' gutter, resolved. */
    litryn_vector frame_cells = {0};      /* Per paragraph: its place in a table (LANGUAGE §8). */
    litryn_vector frame_rows = {0};       /* Per paragraph: a row's least height, on its last. */
    litryn_vector frame_spaces = {0};     /* Per paragraph: space above and below its table. */
    litryn_vector frame_roles = {0};      /* Per paragraph: its row's part of its table. */
    litryn_vector frame_row_spans = {0};  /* Per paragraph: the rows its cell spans, 0: one. */
    litryn_vector frame_turns = {0};      /* Per paragraph: its cell's quarter turns. */
    litryn_vector frame_cell_edges = {0}; /* Per paragraph: its cell's content edges, two. */
    litryn_vector frame_anchors = {0};    /* Per paragraph: its column edge (LITRYN_TEXT_EDGE_*). */
    litryn_vector frame_nudges = {0};     /* Per paragraph: a captioned figure's nudge, two. */
    litryn_vector frame_spans = {0};      /* Per paragraph: the columns it spans (`span`). */
    litryn_vector frame_grid = {0};       /* Per paragraph: on the baseline grid. */
    bool has_indents = false, has_insets = false, has_kept = false, has_lines = false,
         has_lanes = false, has_cells = false, has_spans = false, has_grid = false,
         has_roles = false, has_row_spans = false, has_anchors = false, has_turns = false,
         has_nudges = false;
    litryn_line_geometry_strut story_strut = {0}, body_strut = {0};
    bool has_story_strut = false;
    /* The story's last view, which a realization that took the last one's is taken from. */
    const litryn_evaluated_view *last_view =
        policy->previous && policy->previous->frame && !policy->paragraph_edits_full
            ? litryn_render_frame_semantics(policy->previous->frame)
            : NULL;
    litryn_result s =
        litryn_document_preview(a, document, last_view, publication, projection, &semantics);
    if (s == LITRYN_OK && !semantics.view)
    {
        s = LITRYN_ERROR_LIMIT;
    }
    /* Under verify, a view taken but for the edited paragraph is also made in full and compared. */
    if (s == LITRYN_OK && semantics.spliced && policy->verify_pages)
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
    /* The paragraph-local fast path's first part: what the evaluated views alone prove. */
    paragraph_edit edit = {.ask_alone = policy->hold_lines};
    if (s == LITRYN_OK && capture && syntax && authored && policy->publishing && policy->previous &&
        policy->previous->frame && !policy->paragraph_edits_full)
    {
        s = edit_records(a, policy->previous, semantics.view, policy->verify_pages, &edit);
    }
    if (s == LITRYN_OK && policy->hold_lines)
    {
        bool target = false;
        s = edit.alone ? labelled(policy->previous, edit.paragraph, &target) : LITRYN_OK;
        if (s == LITRYN_OK && (!edit.alone || target))
        {
            layout->placement_stopped = true;
            report->layout = *layout;
            s = LITRYN_ERROR_LIMIT;
        }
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
            if ((paragraph->specified & (1u << i)) && paragraph->lengths[i].absolute.numerator &&
                !paragraph->lengths[i].em.numerator)
            {
                s = litryn_layout_from_length(paragraph->lengths[i], &lengths[i]);
            }
        }
        /* A relative leading resolves below, against the root's font size. */
        if (s == LITRYN_OK && (paragraph->specified & (1u << LITRYN_PUBLISHING_LEADING)) &&
            !paragraph->lengths[LITRYN_PUBLISHING_LEADING].em.numerator)
        {
            s = leading_strut(lengths[LITRYN_PUBLISHING_LEADING], &story_strut);
            has_story_strut = s == LITRYN_OK;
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
        if (s == LITRYN_OK && (paragraph->specified & (1u << LITRYN_PUBLISHING_LEADING)) &&
            paragraph->lengths[LITRYN_PUBLISHING_LEADING].em.numerator)
        {
            /* The story's relative leading (LANGUAGE §6), of the document's font size. */
            litryn_layout_unit leading = 0;
            s = paragraph_length(&iv, SIZE_MAX, paragraph->lengths[LITRYN_PUBLISHING_LEADING],
                                 &leading);
            s = s == LITRYN_OK ? leading_strut(leading, &story_strut) : s;
            has_story_strut = s == LITRYN_OK;
        }
        /* The body text's strut (LANGUAGE "Frame alignment"): the story's leading, else the
         * default, 1.2em of the document's font size. */
        body_strut = story_strut;
        if (s == LITRYN_OK && !has_story_strut)
        {
            litryn_layout_unit leading = 0;
            s = paragraph_length(&iv, SIZE_MAX, default_leading(), &leading);
            s = s == LITRYN_OK ? leading_strut(leading, &body_strut) : s;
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
        if (s == LITRYN_OK && policy->on_layout)
        {
            s = litryn_vector_init(&frame_firsts, a, sizeof(bool), _Alignof(bool));
        }
        if (s == LITRYN_OK && policy->on_layout)
        {
            s = litryn_vector_reserve(&frame_firsts, iv.paragraph_count);
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_init(&frame_floors, a, sizeof(litryn_layout_unit),
                                   _Alignof(litryn_layout_unit));
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_reserve(&frame_floors, iv.paragraph_count);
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
            s = litryn_vector_init(&frame_lanes, a, sizeof(unsigned), _Alignof(unsigned));
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_init(&frame_spans, a, sizeof(unsigned), _Alignof(unsigned));
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_init(&stood, a, sizeof(litryn_text_layout_stand_in),
                                   _Alignof(litryn_text_layout_stand_in));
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
            s = litryn_vector_init(&frame_spaces, a, sizeof(litryn_layout_unit),
                                   _Alignof(litryn_layout_unit));
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_init(&frame_roles, a, 1, 1);
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_init(&frame_row_spans, a, sizeof(unsigned), _Alignof(unsigned));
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
        if (s == LITRYN_OK)
        {
            s = litryn_vector_init(&frame_nudges, a, sizeof(litryn_layout_unit),
                                   _Alignof(litryn_layout_unit));
        }
        /* A table's columns resolve against its thread's narrowest column (LANGUAGE §8), as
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
        /* A spanning table's measure, as text layout makes a span's (`span`, LANGUAGE §4): of
         * as many columns as every frame of the thread has, at most. */
        size_t columns = SIZE_MAX;
        for (size_t frame = model.stories[policy->story].first_frame;
             frame != SIZE_MAX && frame < model.frame_count; frame = model.frames[frame].next)
        {
            columns = model.frames[frame].columns < columns ? model.frames[frame].columns : columns;
        }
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
                s = litryn_text_layout_span_measure(policy->publishing, policy->story, n, false,
                                                    &spanned);
            }
            s = s == LITRYN_OK ? litryn_vector_append(&p.table_spans, &spanned, 1) : s;
        }
        litryn_layout_unit above = -1; /* The space what came before left (table_spaces). */
        for (size_t i = 0; s == LITRYN_OK && i < iv.paragraph_count; ++i)
        {
            /* This built-in spacing policy depends only on resolved paragraph
             * identity/style, never on a provisional line count or geometry. */
            const litryn_block_layout_spacing_request q = {.input_paragraph = i};
            litryn_block_layout_spacing spacing;
            s = litryn_native_spacing((void *)items, &q, &spacing);
            /* The story's space before and after, an em of each paragraph's own font size. */
            for (size_t field = LITRYN_PUBLISHING_SPACE_BEFORE;
                 s == LITRYN_OK && field <= LITRYN_PUBLISHING_SPACE_AFTER; ++field)
            {
                litryn_layout_unit *into =
                    field == LITRYN_PUBLISHING_SPACE_BEFORE ? &spacing.before : &spacing.after;
                if (!(paragraph->specified & (1u << field)))
                {
                    continue;
                }
                *into = lengths[field];
                if (paragraph->lengths[field].em.numerator)
                {
                    s = paragraph_length(&iv, i, paragraph->lengths[field], into);
                }
            }
            const litryn_publishing_paragraph *local = iv.paragraphs[i].paragraph_defaults;
            litryn_layout_unit local_lengths[LITRYN_PUBLISHING_PARAGRAPH_LENGTHS] = {0};
            for (size_t field = 0; s == LITRYN_OK && field < LITRYN_PUBLISHING_PARAGRAPH_LENGTHS;
                 ++field)
            {
                if (local->specified & (1u << field))
                {
                    s = paragraph_length(&iv, i, local->lengths[field], &local_lengths[field]);
                }
            }
            litryn_line_geometry_strut strut = story_strut;
            if (s == LITRYN_OK && !has_story_strut)
            {
                /* The default leading, 1.2em of the paragraph's own font size (LANGUAGE §6). */
                litryn_layout_unit leading = 0;
                s = paragraph_length(&iv, i, default_leading(), &leading);
                s = s == LITRYN_OK ? leading_strut(leading, &strut) : s;
            }
            /* A marker shares its item's first line, and so its strut: the item's leading. The
             * markers of an item opening with a list (LANGUAGE §12) all share the line after
             * them, the innermost item's first. */
            size_t line_of = i + 1;
            while (iv.paragraphs[i].list_marker && line_of + 1 < iv.paragraph_count &&
                   iv.paragraphs[line_of].list_marker)
            {
                ++line_of;
            }
            const size_t leads_at = iv.paragraphs[i].list_marker && line_of < iv.paragraph_count &&
                                            (iv.paragraphs[line_of].paragraph_defaults->specified &
                                             (1u << LITRYN_PUBLISHING_LEADING))
                                        ? line_of
                                        : i;
            const litryn_publishing_paragraph *leads = iv.paragraphs[leads_at].paragraph_defaults;
            if (s == LITRYN_OK && (leads->specified & (1u << LITRYN_PUBLISHING_LEADING)))
            {
                litryn_layout_unit leading = local_lengths[LITRYN_PUBLISHING_LEADING];
                if (leads_at != i)
                {
                    s = paragraph_length(&iv, line_of, leads->lengths[LITRYN_PUBLISHING_LEADING],
                                         &leading);
                }
                s = s == LITRYN_OK ? leading_strut(leading, &strut) : s;
            }
            if (s == LITRYN_OK && footnote_body(&iv, i))
            {
                /* A note's space before is the space above its footnote area, its text owner's
                 * `footnote-space:` (LANGUAGE "Notes"). */
                s = paragraph_length(&iv, i, model.stories[policy->story].notes.space,
                                     &spacing.before);
            }
            else if (local->specified & (1u << LITRYN_PUBLISHING_SPACE_BEFORE))
            {
                spacing.before = local_lengths[LITRYN_PUBLISHING_SPACE_BEFORE];
            }
            if (local->specified & (1u << LITRYN_PUBLISHING_SPACE_AFTER))
            {
                spacing.after = local_lengths[LITRYN_PUBLISHING_SPACE_AFTER];
            }
            /* The last paragraph of a title block, its title's and authors', has 24pt after it
             * where its look gives its space after (LANGUAGE "Built-in looks"). */
            const litryn_typography_context *titled = title_scope(&iv, i);
            if (s == LITRYN_OK && titled && titled->title_after && !title_scope(&iv, i + 1))
            {
                s = paragraph_length(
                    &iv, i,
                    (litryn_quantity_length){.absolute = {1, 3, false}, .em = {0, 1, false}},
                    &spacing.after);
            }
            /* The text after a block inside its paragraph goes on from it (LANGUAGE §12): no
             * space before, and no first indent below. */
            const bool continues = iv.paragraphs[i].continues;
            if (continues)
            {
                spacing.before = 0;
            }
            litryn_layout_unit indent = 0;
            if (s == LITRYN_OK && (local->specified & (1u << LITRYN_PUBLISHING_START_INDENT)))
            {
                s = paragraph_length(&iv, i, local->start_indent, &indent);
            }
            litryn_layout_unit hanging = 0;
            if (s == LITRYN_OK && iv.paragraphs[i].list_marker)
            {
                /* The marker ends its item's `marker-gap:` (LANGUAGE §6), else 0.5em, an em of
                 * the item's font size, before the item's indent. A marker before
                 * another, of an item opening with a list (LANGUAGE §12), or before a table's
                 * cell, of an item opening with a table, hangs at its own item's indent, which
                 * its context holds: the next paragraph is the inner item's marker, of no indent,
                 * or a cell's, whose table the item's indent places. */
                litryn_layout_unit gap = 0;
                const litryn_publishing_paragraph *next =
                    i + 1 < iv.paragraph_count ? iv.paragraphs[i + 1].paragraph_defaults : NULL;
                /* Its item's paragraph, whose font size an em of its indent takes. */
                size_t item = i + 1;
                if (next && (iv.paragraphs[i + 1].list_marker || context_table(&iv, i + 1).row))
                {
                    const litryn_typography_context *own =
                        litryn_typography_context_at(iv.typography, iv.paragraphs[i].context);
                    next = own && own->list_item ? own->paragraph_defaults : NULL;
                    item = i;
                }
                if (!next ||
                    (!next->start_indent.absolute.numerator && !next->start_indent.em.numerator))
                {
                    s = LITRYN_ERROR_INVALID_ARGUMENT;
                }
                if (s == LITRYN_OK)
                {
                    const litryn_quantity_length half = {.absolute = {0, 1, false},
                                                         .em = {1, 2, false}};
                    s = paragraph_length(&iv, item,
                                         (next->specified & (1u << LITRYN_PUBLISHING_MARKER_GAP))
                                             ? next->marker_gap
                                             : half,
                                         &gap);
                }
                if (s == LITRYN_OK)
                {
                    s = paragraph_length(&iv, item, next->start_indent, &hanging);
                }
                hanging = hanging > gap ? hanging - gap : 1;
                spacing = (litryn_block_layout_spacing){0};
            }
            /* A margin note (`outside`, `inside`, LANGUAGE §5) or a free object (`free`) is placed
             * as a marker is: its line, of no extent, shares the next line's place, its anchor's,
             * and it paints in the page margin beside it or at its column's left edge
             * (collect_figures). Text after it is its anchor line: one written last in its text
             * has none. */
            const bool margin = litryn_text_edge_beside(iv.paragraphs[i].edge);
            /* An object on lines of its own with a wrap (LANGUAGE "Text wrap") takes no room in
             * its text: its line is placed as a margin note's, sharing its anchor line's place,
             * and its box stands where the text before it ends, or at its column's top or
             * bottom, the text going around it (collect_figures). */
            const bool unroomed = iv.paragraphs[i].object && !margin &&
                                  iv.paragraphs[i].object_wrap.kind != LITRYN_PUBLISHING_WRAP_NONE;
            if (s == LITRYN_OK && (margin || unroomed))
            {
                /* In the margin, no indent of a list or block around it reaches it. Written last
                 * in its text, with no line after it to hang on, it takes its own line there, a
                 * problem (collect_figures). */
                indent = 0;
                hanging = i + 1 < iv.paragraph_count ? 1 : 0;
                spacing = (litryn_block_layout_spacing){0};
            }
            /* Its first and end indents (LANGUAGE §4), which a marker never takes: the end one
             * narrows every line, the first one only its first line of text, and not a drop cap's
             * nor a block object's. */
            litryn_layout_unit first = 0, end = 0;
            if (s == LITRYN_OK && !hanging && !iv.paragraphs[i].object && !continues &&
                (local->specified & (1u << LITRYN_PUBLISHING_FIRST_INDENT)) &&
                !((local->specified & (1u << LITRYN_PUBLISHING_DROP_CAP)) && local->drop_cap))
            {
                /* Its parts take one sign (the reader refuses mixed ones). */
                const litryn_quantity_length f = local->first_indent;
                s = paragraph_length(&iv, i, f, &first);
                first =
                    (f.absolute.numerator ? f.absolute.negative : f.em.negative) ? -first : first;
                /* The first paragraph of a text, or one directly after a heading or an element
                 * whose `indent-after` is false, takes no positive first indent its scope
                 * inherits; a hang stays (LANGUAGE §4). */
                first = iv.paragraphs[i].unindented && first > 0 ? 0 : first;
            }
            if (s == LITRYN_OK && !hanging &&
                (local->specified & (1u << LITRYN_PUBLISHING_END_INDENT)))
            {
                s = paragraph_length(&iv, i, local->end_indent, &end);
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
            /* Its paragraph box (LANGUAGE §6): the left and right insets narrow its measure,
             * the left one moving its lines; the top inset opens a run of paragraphs sharing
             * the box and the bottom one closes it, after and before their own spacing. */
            litryn_layout_unit sides[4] = {0};
            bool opens = false, closes = false;
            if (s == LITRYN_OK)
            {
                s = paragraph_box_sides(&iv, i, sides, &opens, &closes);
            }
            /* A table's cell (LANGUAGE §8): narrowed and moved to its cell by the box's left and
             * right insets, its cell's top inset space inside its first paragraph (a marker's
             * item's) and its bottom inset after its last, where the paragraph's own spacing
             * stops. Its row and cell open and close where its neighbours leave them. */
            table_place here = {0};
            unsigned char cell = 0;
            litryn_layout_unit row_height = 0;
            if (s == LITRYN_OK)
            {
                s = table_place_of(&iv, i, &p.table_spans, &here);
            }
            /* An anchored object's `align` in its column (LANGUAGE §5): the left inset moves
             * its line, and so its paint, within the narrowest column's measure. */
            const unsigned place = iv.paragraphs[i].object_place & 3u;
            if (s == LITRYN_OK && iv.paragraphs[i].object && place)
            {
                litryn_layout_unit width = 0;
                s = litryn_layout_from_length(iv.paragraphs[i].object_width, &width);
                /* Within the columns it spans (LANGUAGE §5), as a spanning table's measure. */
                const unsigned spanned =
                    local->specified & (1u << LITRYN_PUBLISHING_SPAN) ? local->span : 0;
                const litryn_layout_unit column = span_measure(&p.table_spans, spanned);
                if (s == LITRYN_OK && width < column)
                {
                    sides[3] += place == 1 ? (column - width) / 2 : column - width;
                }
            }
            /* A table's paragraphs span as it does (LANGUAGE §8): a cell's own other span stands
             * in set without it, at its text (problem 3086). */
            const unsigned own_span =
                local->specified & (1u << LITRYN_PUBLISHING_SPAN) ? local->span : 0;
            if (s == LITRYN_OK && here.table && own_span && own_span != here.table->span)
            {
                const litryn_text_layout_stand_in found = {
                    LITRYN_TEXT_LAYOUT_REFUSAL_SPAN_PARAGRAPH, iv.paragraphs[i].logical_start};
                s = litryn_vector_append(&stood, &found, 1);
            }
            /* A turned cell (`rotation`, LANGUAGE §8): text layout learns a quarter turn's
             * measure from its text. */
            const unsigned char turn = here.table && here.cell ? here.cell->turn : 0;
            if (s == LITRYN_OK && here.table && (table_unequal || !here.fits))
            {
                /* Not set: a table wider than its column, or in a thread of unequal ones; refused
                 * at the cell's text, or at the call that made a generated table (doc.table,
                 * LANGUAGE §9). */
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
                s = i ? table_place_of(&iv, i - 1, &p.table_spans, &before) : LITRYN_OK;
                s = s == LITRYN_OK ? table_place_of(&iv, i + 1, &p.table_spans, &after) : s;
                size_t prior = i;
                while (prior > 0 && iv.paragraphs[prior - 1].list_marker)
                {
                    --prior;
                }
                s = s == LITRYN_OK && prior
                        ? table_place_of(&iv, prior - 1, &p.table_spans, &spaced)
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
                const bool cell_opens = !same_cell(&spaced, &here);
                const bool cell_closes = (cell & LITRYN_PUBLISHING_CELL_CLOSES) != 0;
                spacing.before = cell_opens && !iv.paragraphs[i].list_marker ? 0 : spacing.before;
                spacing.after = cell_closes ? 0 : spacing.after;
                /* A paragraph box in the cell (LANGUAGE "Where blocks stand") stands inside the
                 * cell's insets: its own insets add to them where its run opens and closes. */
                sides[0] = (cell_opens ? here.inset[0] : 0) + (opens ? sides[0] : 0);
                sides[2] = (cell_closes ? here.inset[2] : 0) + (closes ? sides[2] : 0);
                /* An upright cell's lanes (LANGUAGE "Where blocks stand") stand in its content
                 * (its edges, below): its insets narrow and move the lanes, not each lane. */
                const bool laned =
                    !turn && (local->specified & (1u << LITRYN_PUBLISHING_SPLIT)) && local->split;
                sides[3] += laned ? 0 : here.left + here.inset[3];
                sides[1] += laned ? 0 : here.measure - here.right + here.inset[1];
                opens = cell_opens || opens;
                closes = cell_closes || closes;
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
            /* Header and footer rows repeat after every break (LANGUAGE §8). */
            const unsigned char role = !here.table        ? LITRYN_PUBLISHING_ROW_BODY
                                       : here.row->header ? LITRYN_PUBLISHING_ROW_HEADER
                                       : here.row->footer ? LITRYN_PUBLISHING_ROW_FOOTER
                                                          : LITRYN_PUBLISHING_ROW_BODY;
            has_roles |= role != LITRYN_PUBLISHING_ROW_BODY;
            if (s == LITRYN_OK)
            {
                s = litryn_vector_append(&frame_roles, &role, 1);
            }
            /* A cell spanning rows (LANGUAGE §8): its rows, its own first. */
            const unsigned row_span =
                here.table && here.cell && here.cell->row_span > 1 ? here.cell->row_span : 0;
            has_row_spans |= row_span != 0;
            if (s == LITRYN_OK)
            {
                s = litryn_vector_append(&frame_row_spans, &row_span, 1);
            }
            /* A cell's content's edges from the column's left, inside its insets: a turned cell's
             * (`rotation`, LANGUAGE §8), which glyph geometry turns its lines in, and an upright
             * one's lanes' area. */
            const litryn_layout_unit edges[2] = {here.table ? here.left + here.inset[3] : 0,
                                                 here.table ? here.right - here.inset[1] : 0};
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
             * drops the space-before (LANGUAGE §7). */
            const litryn_layout_unit kept = opens && !hanging ? sides[0] : 0;
            if (s == LITRYN_OK && kept)
            {
                s = spacing.before > INT64_MAX - kept ? LITRYN_ERROR_LIMIT : LITRYN_OK;
                spacing.before += s == LITRYN_OK ? kept : 0;
            }
            has_kept |= kept != 0;
            /* An object at its column's top or bottom (LANGUAGE §5), with its caption, takes no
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
            /* A captioned figure's caption moves with its picture by the figure's `x` and `y`
             * (LANGUAGE §5): its lines stand that far from where the flow sets them, as the
             * picture's paint does (collect_figures); its object's line keeps its place. */
            litryn_layout_unit nudge[2] = {0, 0};
            if (s == LITRYN_OK && !iv.paragraphs[i].object && iv.paragraphs[i].object_nudged)
            {
                s = figure_nudge(iv.paragraphs[i].object_nudge, nudge);
            }
            /* A table's cells and caption move with its rules and fills (paint_table). */
            const litryn_typography_table_place in_table = context_table(&iv, i);
            const litryn_table *nudged_table =
                in_table.table ? litryn_typography_table_at(iv.typography, in_table.table - 1)
                               : NULL;
            if (s == LITRYN_OK && nudged_table && nudged_table->nudged)
            {
                litryn_layout_unit more[2];
                s = figure_nudge(nudged_table->nudge, more);
                for (size_t k = 0; s == LITRYN_OK && k < 2; ++k)
                {
                    s = (more[k] > 0 && nudge[k] > INT64_MAX - more[k]) ||
                                (more[k] < 0 && nudge[k] < INT64_MIN - more[k])
                            ? LITRYN_ERROR_LIMIT
                            : LITRYN_OK;
                    nudge[k] += s == LITRYN_OK ? more[k] : 0;
                }
            }
            has_nudges |= nudge[0] || nudge[1];
            if (s == LITRYN_OK)
            {
                s = litryn_vector_append(&frame_nudges, nudge, 2);
            }
            /* Its lanes (LANGUAGE §4), their gutter 1 em of its own font size unless written,
             * an em of it resolved the same way. */
            unsigned lanes = 0;
            litryn_layout_unit gutter = 0;
            if (s == LITRYN_OK && (local->specified & (1u << LITRYN_PUBLISHING_SPLIT)))
            {
                lanes = local->split;
                const litryn_typography_context *context =
                    litryn_typography_context_at(iv.typography, iv.paragraphs[i].context);
                const litryn_quantity_length em = {.absolute = {0, 1, false}, .em = {1, 1, false}};
                litryn_quantity_outcome outcome = LITRYN_QUANTITY_CONTEXT_REQUIRED;
                litryn_quantity_length resolved = {0};
                s = context ? litryn_quantity_resolve_em(
                                  local->specified & (1u << LITRYN_PUBLISHING_SPLIT_GUTTER)
                                      ? local->split_gutter
                                      : em,
                                  context->values->font_size, &outcome, &resolved)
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
            /* The columns it spans (LANGUAGE §4), all of them as LITRYN_PUBLISHING_SPAN_ALL. A
             * table's paragraphs span as the table does (§8), and so does its caption when the
             * table spans. */
            const size_t caption_of = here.table ? 0 : caption_table(&iv, i);
            const litryn_table *spanning =
                here.table   ? here.table
                : caption_of ? litryn_typography_table_at(iv.typography, caption_of - 1)
                             : NULL;
            const unsigned span =
                here.table || (spanning && spanning->span) ? spanning->span : own_span;
            has_spans |= span != 0;
            if (s == LITRYN_OK)
            {
                s = litryn_vector_append(&frame_spans, &span, 1);
            }
            /* On the document's baseline grid (LANGUAGE §4). */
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
            if (s == LITRYN_OK)
            {
                litryn_layout_unit spaces[2] = {0, 0};
                if (here.table)
                {
                    s = table_spaces(&iv, i, here.table_index, cell, above, spaces);
                }
                /* What the next paragraph stands below: not a marker, nor an object its text goes
                 * around. */
                if (here.table)
                {
                    above = spaces[1];
                }
                else if (!hanging && !margin && !unroomed && !iv.paragraphs[i].edge)
                {
                    above = spacing.after;
                }
                s = s == LITRYN_OK ? litryn_vector_append(&frame_spaces, spaces, 2) : s;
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
            /* A margin note's line keeps its text's strut: its box paints in the margin; so does
             * an object's with a wrap, which takes no room. */
            if (s == LITRYN_OK && iv.paragraphs[i].object && !margin && !unroomed)
            {
                litryn_layout_unit height = 0;
                s = litryn_layout_from_length(iv.paragraphs[i].object_height, &height);
                strut = (litryn_line_geometry_strut){height, 0};
            }
            /* At a column's top its line stands by the body text's leading above the baseline,
             * or its content's ascent where that is more, never lower than by its own height
             * (LANGUAGE "Frame alignment"); an object's, a note's or a table's by its own height.
             * Without a paragraph whose own leading reaches higher, every line stands by its own
             * height alike. */
            const litryn_layout_unit floor =
                iv.paragraphs[i].object || here.table || footnote_body(&iv, i)
                    ? -1
                    : body_strut.above_baseline;
            has_floors |= floor >= 0 && floor < strut.above_baseline;
            if (s == LITRYN_OK)
            {
                s = litryn_vector_append(&frame_floors, &floor, 1);
            }
            /* A generated marker is one short line placed against its item. */
            /* Its composer (LANGUAGE §6): its own composition's, else the story's; a ragged
             * paragraph balancing its lines weighs them all at once, by the paragraph's. */
            const litryn_composition_spec *own = &iv.paragraphs[i].paragraph_composition;
            const litryn_composition_spec *chosen = own->present ? own : &composition;
            const litryn_publishing_paragraph *defaults = iv.paragraphs[i].paragraph_defaults;
            const bool balanced = defaults &&
                                  (defaults->specified & (1u << LITRYN_PUBLISHING_BALANCE_LINES)) &&
                                  defaults->balance_lines && !(chosen->present && chosen->justify);
            const bool composer = hanging || (!balanced && chosen->present &&
                                              chosen->composer == LITRYN_COMPOSER_LINE);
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
            if (s == LITRYN_OK && policy->on_layout)
            {
                /* `first` is where a `break-before` starts a page, not a `\\break` alone
                 * (LANGUAGE §7). */
                const bool opens_first = !iv.paragraphs[i].written_break;
                s = litryn_vector_append(&frame_firsts, &opens_first, 1);
            }
            if (s == LITRYN_OK)
            {
                /* Orphans and widows are 2 unless written (LANGUAGE §6); 0 turns them off. */
                const unsigned orphans = (1u << LITRYN_PUBLISHING_ORPHANS),
                               widows = (1u << LITRYN_PUBLISHING_WIDOWS);
                const litryn_publishing_flow_keep keep = {
                    .minimum_before =
                        (unsigned char)(local->specified & orphans       ? local->orphans
                                        : paragraph->specified & orphans ? paragraph->orphans
                                                                         : 2u),
                    .minimum_after =
                        (unsigned char)(local->specified & widows       ? local->widows
                                        : paragraph->specified & widows ? paragraph->widows
                                                                        : 2u),
                    .with_next = local->specified & (1u << LITRYN_PUBLISHING_KEEP_WITH_NEXT)
                                     ? local->keep_with_next
                                     : paragraph->keep_with_next,
                    .together = local->specified & (1u << LITRYN_PUBLISHING_KEEP_TOGETHER)
                                    ? local->keep_together
                                    : paragraph->keep_together};
                litryn_publishing_flow_keep kept_keep = keep;
                /* A table's row keeps together, and breaks from the next row (LANGUAGE §8)
                 * but where a header row precedes it, a footer row follows or a cell spans into
                 * the next: its header rows keep with its first body row, its last body row with
                 * its footer rows, so every part holds a body row, and the rows a cell spans keep
                 * together. Its caption keeps with the row beside it. */
                const size_t captioned = caption_table(&iv, i);
                if (here.table || captioned)
                {
                    table_place next = {0};
                    s = table_place_of(&iv, i + 1, &p.table_spans, &next);
                    /* Its own count where it keeps anyway, at least a line. */
                    const unsigned held = keep.with_next ? keep.with_next : 1;
                    kept_keep.with_next =
                        here.table ? (!(cell & LITRYN_PUBLISHING_ROW_CLOSES) ? 1
                                      : (cell & LITRYN_PUBLISHING_TABLE_CLOSES)
                                          ? (caption_table(&iv, i + 1) == here.table_index + 1
                                                 ? held
                                                 : keep.with_next)
                                      : here.row->header ||
                                              (next.row && (next.row->footer || next.row->covered))
                                          ? 1
                                          : 0)
                        : next.table && next.table_index + 1 == captioned ? held
                                                                          : keep.with_next;
                }
                /* A hanging list marker has no extent and shares its item's first line, so a
                 * chain kept into it (a heading's keep with next) goes on to the item: else the
                 * optimizer holds the chain where the marker fits, at a column's very end, and
                 * the marker then stands on its item's line in the next. */
                if (iv.paragraphs[i].list_marker && !kept_keep.with_next)
                {
                    kept_keep.with_next = 1;
                }
                /* An object at its column's top or bottom stands in the column of the line it is
                 * written before, its anchor (LANGUAGE §5): it keeps with that line, and its
                 * caption keeps whole. */
                if (iv.paragraphs[i].edge)
                {
                    kept_keep.with_next = kept_keep.with_next ? kept_keep.with_next : 1;
                    if (!iv.paragraphs[i].object)
                    {
                        kept_keep.minimum_before = kept_keep.minimum_after = 8;
                    }
                }
                has_keeps |= kept_keep.minimum_before > 1 || kept_keep.minimum_after > 1 ||
                             kept_keep.with_next || kept_keep.together || here.table;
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
        frames.table_spaces = has_cells ? frame_spaces.data : NULL;
        frames.row_roles = has_cells && has_roles ? frame_roles.data : NULL;
        frames.row_spans = has_cells && has_row_spans ? frame_row_spans.data : NULL;
        frames.cell_turns = has_cells && has_turns ? frame_turns.data : NULL;
        frames.cell_edges = has_cells ? frame_cell_edges.data : NULL;
        if (has_nudges && frame_nudges.length == 2 * iv.paragraph_count)
        {
            frames.nudges = frame_nudges.data;
            frames.nudge_count = iv.paragraph_count;
        }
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
                        move_first(&frame_firsts, past, i);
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
             * does (LANGUAGE §7). */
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
                    move_first(&frame_firsts, i, i - 1);
                }
            }
        }
        if (has_keeps && s == LITRYN_OK && frame_keeps.length == frame_breaks.length &&
            frame_keeps.length == iv.paragraph_count)
        {
            /* A break ends a keep with next (LANGUAGE §7): the paragraph it starts opens its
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
                    keeps[i].with_next = 0;
                }
            }
        }
        /* A paginate starts on a new page (LANGUAGE §7), like an explicit page break. */
        frames.opens_page = model.stories[policy->story].paginated;
        frames.line_oriented = frame_composers.data;
        frames.composer_count = frame_composers.length;
        frames.break_before = frame_breaks.data;
        frames.break_count = frame_breaks.length;
        frames.first_floors =
            has_floors && frame_floors.length == iv.paragraph_count ? frame_floors.data : NULL;
        if (has_keeps)
        {
            frames.keeps = frame_keeps.data;
            frames.keep_count = frame_keeps.length;
        }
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
            .protrusion_tables = litryn_document_protrusion_tables(document),
            .hyphenate_exceptions = policy->publishing ? model.hyphenate_exceptions : NULL,
            .hyphenate_exceptions_length =
                policy->publishing ? model.hyphenate_exceptions_length : 0,
            .hyphenation = policy->hyphenation,
            .observe_phase = layout_stage,
            .observe_user = &timer,
            .placed = policy->publishing ? policy->placed : NULL,
            .placed_user = policy->placed_user,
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
        request.reference_search = policy->reference_search;
        request.verify_reuse = policy->verify_pages;
        /* The proof's first part holds every other paragraph's records the last capture's. */
        request.local_edit = edit.outcome == LITRYN_PARAGRAPH_EDIT_TAKEN;
        request.local_paragraph = edit.paragraph;
        request.local_count = edit.count;
        request.local_was = edit.was_count;
        request.hold = policy->hold_lines;
        request.hold_paragraph = edit.paragraph;
        request.hold_measure = policy->hold_measure;
#endif
        request.exact_pages = serialize ? 0 : policy->exact_pages;
        request.exact_sources = policy->exact_sources;
        request.exact_source_count = policy->exact_source_count;
        request.sources_read_later = policy->sources_read_later;
        request.painted_pages = policy->painted_pages;
        /* What layout stands in follows what this presentation stood in for tables' cells. */
        if (s == LITRYN_OK && !stood.element_size)
        {
            s = litryn_vector_init(&stood, a, sizeof(litryn_text_layout_stand_in),
                                   _Alignof(litryn_text_layout_stand_in));
        }
        const size_t presented = stood.length;
        request.stand_ins = &stood;
        /* A capture asked to stop keeps its layout's continuation; one of the same inputs past
         * the stop takes it, laying nothing out again (PUBLISHING "Pending pages"). */
        request.keep_continuation = policy->keep_continuation && request.exact_pages != 0;
        if (s == LITRYN_OK && policy->continuation &&
            litryn_text_layout_continuable(policy->continuation, &request))
        {
            s = litryn_text_layout_continue(a, policy->continuation, &request, layout);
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
            cold.local_edit = false;
            cold.hold = false;
            cold.records = (litryn_allocator){0};
            /* Stopped where the warm one stopped: past the stop it took pages from the last
             * display, which the cold one has none of. */
            litryn_text_display_view warm;
            s = litryn_text_display_get(layout->display, &warm);
            cold.exact_pages = warm.exact_pages < warm.page_count ? warm.exact_pages : 0;
            cold.observe_phase = NULL;
            cold.placements = NULL;
            /* And sets the same paragraphs without lanes or a span. */
            litryn_vector cold_stood = {0};
            s = s == LITRYN_OK
                    ? litryn_vector_init(&cold_stood, a, sizeof(litryn_text_layout_stand_in),
                                         _Alignof(litryn_text_layout_stand_in))
                    : s;
            cold.stand_ins = &cold_stood;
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
            equal = equal && cold_stood.length == laid &&
                    (!laid || !memcmp(cold_stood.data,
                                      (const litryn_text_layout_stand_in *)stood.data + presented,
                                      laid * sizeof(litryn_text_layout_stand_in)));
            litryn_vector_destroy(&cold_stood);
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
        if (s == LITRYN_OK && layout->display && authored && has_turns)
        {
            s = turned_fit(document, &p.table_spans, layout);
        }
        if (s == LITRYN_OK && layout->display)
        {
            litryn_text_itemization_view placed;
            s = litryn_text_itemization_get(
                litryn_content_realization_items(litryn_document_realization(document)), &placed);
            s = s == LITRYN_OK ? stand_in_problems(a, &view, &placed, layout->display, &stood, &p)
                               : s;
            s = s == LITRYN_OK ? malformed_problems(&placed, layout->display, &p) : s;
            if (s == LITRYN_OK && layout->overset_start != SIZE_MAX && policy->publishing &&
                model.stories[policy->story].paginated)
            {
                s = unplaced_problem(&view, &placed, layout->display, layout->overset_start, &p);
            }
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
            if ((layout->refusal == LITRYN_TEXT_LAYOUT_REFUSAL_FRAME_ALIGN ||
                 layout->refusal == LITRYN_TEXT_LAYOUT_REFUSAL_FRAME_BASELINE ||
                 layout->refusal == LITRYN_TEXT_LAYOUT_REFUSAL_FRAME_GROW) &&
                frames.publishing)
            {
                /* At the frame's own vertical-align, first-baseline or grow, else the frame. */
                litryn_publishing_view graph;
                s = litryn_publishing_get(frames.publishing, &graph);
                const litryn_authored_origin at =
                    s != LITRYN_OK || layout->refused_frame >= graph.frame_count
                        ? (litryn_authored_origin){0}
                    : layout->refusal == LITRYN_TEXT_LAYOUT_REFUSAL_FRAME_ALIGN
                        ? graph.frames[layout->refused_frame].align_value
                    : layout->refusal == LITRYN_TEXT_LAYOUT_REFUSAL_FRAME_BASELINE
                        ? graph.frames[layout->refused_frame].baseline_value
                    : graph.frames[layout->refused_frame].grow_binding.length
                        ? graph.frames[layout->refused_frame].grow_binding
                        : graph.frames[layout->refused_frame].whole;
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
            size_t at = 0;
            static const litryn_publishing_hint hints[] = {
                [LITRYN_TEXT_LAYOUT_REFUSAL_NONE] = LITRYN_PUBLISHING_HINT_NONE,
                [LITRYN_TEXT_LAYOUT_REFUSAL_SPLIT_COLUMNS] = LITRYN_PUBLISHING_HINT_SPLIT_COLUMNS,
                [LITRYN_TEXT_LAYOUT_REFUSAL_SPLIT_PARAGRAPH] =
                    LITRYN_PUBLISHING_HINT_SPLIT_PARAGRAPH,
                [LITRYN_TEXT_LAYOUT_REFUSAL_SPAN_COLUMNS] = LITRYN_PUBLISHING_HINT_SPAN_COLUMNS,
                [LITRYN_TEXT_LAYOUT_REFUSAL_SPAN_PARAGRAPH] = LITRYN_PUBLISHING_HINT_SPAN_PARAGRAPH,
                [LITRYN_TEXT_LAYOUT_REFUSAL_TABLE_ROWS] = LITRYN_PUBLISHING_HINT_TABLE_ROWS,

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
                [LITRYN_TEXT_LAYOUT_REFUSAL_FRAME_ALIGN] = LITRYN_PUBLISHING_HINT_FRAME_ALIGN,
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
            /* Text needing a family or face the document does not have (3421). */
            if (layout->phase == LITRYN_TEXT_LAYOUT_SHAPE &&
                layout->shaping.outcome == LITRYN_TYPESETTING_FONT_UNAVAILABLE)
            {
                report->hint = LITRYN_PUBLISHING_HINT_MISSING_FONT;
            }
            /* A script in a script too deep to be sized exactly (3201). */
            if (layout->phase == LITRYN_TEXT_LAYOUT_SHAPE &&
                layout->shaping.outcome == LITRYN_TYPESETTING_SCRIPT_SIZE)
            {
                report->hint = LITRYN_PUBLISHING_HINT_SCRIPT_SIZE;
            }
            /* A title's maths set again in generated text (a contents entry, a running head) is
             * refused at the construct that generates it. */
            at = 0;
            for (size_t i = 0; i < view.mapping_count && !report->has_origin &&
                               (report->hint == LITRYN_PUBLISHING_HINT_MATH_FACE ||
                                report->hint == LITRYN_PUBLISHING_HINT_MATH_EXTENT ||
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
    if (s == LITRYN_OK && policy->on_layout && layout->display)
    {
        s = frame_firsts.length == frame_breaks.length
                ? policy->on_layout(policy->on_layout_user, layout->display, frame_breaks.data,
                                    frame_firsts.data, frame_breaks.length)
                : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Proved by records alone: only the range's records changed, every later one moved. The
     * editing targets are logical and read nothing laid out, so they follow this proof. */
    const bool records_local = s == LITRYN_OK && edit.outcome == LITRYN_PARAGRAPH_EDIT_TAKEN;
    /* Its second part, once the paragraph is laid out. */
    if (s == LITRYN_OK && edit.outcome == LITRYN_PARAGRAPH_EDIT_TAKEN && layout->display)
    {
        s = edit_lines(policy->previous, layout->display, &edit);
    }
    const bool local = s == LITRYN_OK && edit.outcome == LITRYN_PARAGRAPH_EDIT_TAKEN;
    p.paragraph_edit = edit.outcome;
    p.taken |= litryn_document_spliced(document) ? 1u << LITRYN_PARAGRAPH_STAGE_REALIZATION : 0u;
    p.taken |= semantics.spliced ? 1u << LITRYN_PARAGRAPH_STAGE_VIEW : 0u;
    litryn_text_display_view laid;
    if (local && litryn_text_display_get(layout->display, &laid) == LITRYN_OK && laid.taken_pages)
    {
        p.taken |= 1u << LITRYN_PARAGRAPH_STAGE_DISPLAY;
    }
    if (s == LITRYN_OK && capture && litryn_text_display_get(layout->display, &laid) == LITRYN_OK &&
        laid.unpainted)
    {
        ++report->stops_refused[LITRYN_NATIVE_STOP_UNPAINTED];
    }
    if (s == LITRYN_OK && capture)
    {
        s = litryn_render_frame_create(
            a, layout->display, semantics.view,
            litryn_content_realization_items(litryn_document_realization(document)), &p.frame);
    }
    if (p.frame)
    {
        layout->display = NULL;
        semantics.view = NULL;
        s = s == LITRYN_OK ? collect_figures(a, &p, document, policy->publishing) : s;
        s = s == LITRYN_OK ? collect_boxes(a, &p, document) : s;
        s = s == LITRYN_OK ? collect_tables(a, &p, document, &stood) : s;
        s = s == LITRYN_OK ? exact_repeats(&p) : s;
        if (local && edit.count == edit.was_count)
        {
            s = s == LITRYN_OK ? semantics_taken(a, &p, policy->previous) : s;
            p.taken |= s == LITRYN_OK ? 1u << LITRYN_PARAGRAPH_STAGE_SEMANTICS : 0u;
        }
        else
        {
            /* The records' proof (records_local) moves the rest of the story's lists. */
            bool moved = false;
            s = s == LITRYN_OK
                    ? collect_semantics(a, &p, document, source, authored, policy,
                                        records_local ? &edit : NULL, policy->previous, &moved)
                    : s;
            p.taken |= moved ? 1u << LITRYN_PARAGRAPH_STAGE_SEMANTICS : 0u;
        }
        if (s == LITRYN_OK && records_local && policy->verify_pages)
        {
            /* The independent check: the lists made from nothing equal the ones taken. It holds
             * its presentation on the heap, outside this frame's budget (VALIDATION "Stack"). */
            void *held = NULL;
            s = litryn_allocate(a, sizeof(litryn_native_presentation),
                                _Alignof(litryn_native_presentation), &held);
            if (s == LITRYN_OK)
            {
                litryn_native_presentation *cold = held;
                *cold = (litryn_native_presentation){.frame = p.frame};
                litryn_held_text_init(&cold->names, a);
                s = collect_semantics(a, cold, document, source, authored, policy, NULL, NULL,
                                      NULL);
                if (s == LITRYN_OK && !semantics_equal(&p, cold))
                {
                    s = LITRYN_ERROR_INVALID_ARGUMENT;
                }
#define DROP(name) litryn_vector_destroy(&cold->name)
                SEMANTIC_VECTORS(DROP);
                DROP(tags);
#undef DROP
                litryn_held_text_destroy(&cold->names);
                litryn_deallocate(a, held, sizeof(litryn_native_presentation),
                                  _Alignof(litryn_native_presentation));
            }
        }
        s = s == LITRYN_OK
                ? collect_placements(a, &p, &frame_placements, &frame_keeps, &frame_breaks,
                                     document, records_local ? policy->previous : NULL, &edit)
                : s;
        if (s == LITRYN_OK && records_local && policy->verify_pages)
        {
            void *held = NULL;
            s = litryn_allocate(a, sizeof(litryn_native_presentation),
                                _Alignof(litryn_native_presentation), &held);
            litryn_native_presentation *cold = held;
            if (s == LITRYN_OK)
            {
                *cold = (litryn_native_presentation){0};
                s = collect_placements(a, cold, &frame_placements, &frame_keeps, &frame_breaks,
                                       document, NULL, &edit);
            }
            const litryn_native_placement *x = p.placements.data;
            const litryn_native_placement *y = cold ? cold->placements.data : NULL;
            for (size_t i = 0; s == LITRYN_OK && i < p.placements.length; ++i)
            {
                if (p.placements.length != cold->placements.length ||
                    x[i].generated != y[i].generated || x[i].source != y[i].source ||
                    x[i].length != y[i].length || x[i].transition != y[i].transition)
                {
                    s = LITRYN_ERROR_INVALID_ARGUMENT;
                }
            }
            if (cold)
            {
                litryn_vector_destroy(&cold->placements);
                litryn_deallocate(a, held, sizeof(litryn_native_presentation),
                                  _Alignof(litryn_native_presentation));
            }
        }
    }
    p.layout = *layout;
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
            /* A book's text (LANGUAGE §7) is edited here only in a story of this session's own
             * file (entry 0); another file's is shown, and edited in that file's session. */
            const bool book = litryn_authored_result_source_count(authored) > 1 &&
                              (!policy->publishing || !policy->direct_story ||
                               model.stories[policy->story].whole.source_entry != 0);
            /* With the proof, the story's last targets for every other paragraph. */
            const litryn_native_presentation *was = policy->previous;
            litryn_evaluated_snapshot was_view;
            litryn_visual_local moved = {0};
            const bool taking = records_local && was->frame &&
                                was->edits.view == litryn_render_frame_semantics(was->frame) &&
                                litryn_evaluated_get(litryn_render_frame_semantics(was->frame),
                                                     &was_view) == LITRYN_OK;
            if (taking)
            {
                moved = (litryn_visual_local){.previous = &was->edits,
                                              .view = &was_view,
                                              .paragraph = edit.paragraph,
                                              .count = edit.count,
                                              .was_count = edit.was_count,
                                              .logical = edit.logical};
            }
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
                    .verify_answers = policy->verify_pages,
                    .local = taking ? &moved : NULL},
                &p.edits);
            p.taken |= s == LITRYN_OK && p.edits.taken ? 1u << LITRYN_PARAGRAPH_STAGE_TARGETS : 0u;
        }
    }
    litryn_native_gap_placements gaps = {0};
    if (s == LITRYN_OK && capture && syntax && authored)
    {
        s = litryn_native_gap_create(a, p.frame, &p.edits, limits.gaps, &gaps);
    }
    /* Lines the display moved from the last display, each proved to read that line's items
     * moved, pass their semantic pieces, regions and cells on (PUBLISHING "Proportionate
     * updates"). */
    litryn_vector moves = {0}; /* litryn_line_move per line, while capturing. */
    if (s == LITRYN_OK && capture && syntax && authored && policy->previous &&
        policy->previous->frame && policy->previous->inspection &&
        policy->previous->interaction.geometry && policy->previous->page_semantics.ends.length &&
        policy->previous->edits.view == litryn_render_frame_semantics(policy->previous->frame))
    {
        litryn_text_display_view shown;
        s = litryn_text_display_get(litryn_render_frame_display(p.frame), &shown);
        if (s == LITRYN_OK && shown.line_matches)
        {
            s = litryn_line_moves_create(a, p.frame, &p.edits, &gaps, policy->previous->frame,
                                         &policy->previous->edits, &moves);
        }
    }
    /* A page whose display records were taken from the story's last display and whose semantic
     * signature equals that page's takes its regions and cells from there too. */
    if (s == LITRYN_OK && capture && syntax && authored)
    {
        /* Pages the display matched to the story's last capture copy their items part from
         * there when their items are that page's moved (verify signs and compares them). */
        const litryn_native_presentation *last = policy->previous;
        litryn_page_semantics_previous previous = {0};
        litryn_page_semantics_local moved = {0};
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
                                                        .moves = moves.data,
                                                        .move_count = moves.length,
                                                        .verify = policy->verify_pages};
            /* The proof: every page but the edited paragraphs' is the last one moved, its
             * targets and components the same ones, past them moved by their growth. */
            litryn_evaluated_snapshot now_view;
            if (local &&
                litryn_evaluated_get(litryn_render_frame_semantics(p.frame), &now_view) ==
                    LITRYN_OK &&
                (edit.count != edit.was_count ||
                 p.edits.targets.length == last->edits.targets.length) &&
                now_view.component_count == was_view.component_count &&
                edit.paragraph + edit.count < now_view.records.chunk_count)
            {
                const litryn_text_chunk_place *chunks = now_view.records.chunks;
                const size_t end = edit.paragraph + edit.count;
                moved = (litryn_page_semantics_local){
                    .paragraph = edit.paragraph,
                    .count = edit.count,
                    .first_item = chunks[edit.paragraph].item,
                    .item_count = chunks[end].item - chunks[edit.paragraph].item,
                    .source = (size_t)edit.source,
                    .targets = p.edits.targets.length - last->edits.targets.length};
                previous.local = &moved;
            }
        }
        s = litryn_page_semantics_create(a, p.frame, &p.edits, &gaps, authored,
                                         previous.semantics ? &previous : NULL, &p.page_semantics);
        p.taken |=
            s == LITRYN_OK && p.page_semantics.taken ? 1u << LITRYN_PARAGRAPH_STAGE_PAGES : 0u;
    }
    size_t *same_pages = NULL;
    size_t page_count = 0;
    litryn_inspection_reuse reuse = {0};
    unsigned char *passed = NULL; /* Per moved line: litryn_inspection_reuse.passed. */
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
            /* A page holding a repeated table row's band (LANGUAGE §8) is captured afresh:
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
        if (s == LITRYN_OK && moves.length && (p.table_bands.length || was->table_bands.length))
        {
            s = unband_moves(a, &shown, litryn_render_frame_display(was->frame), &p.table_bands,
                             &was->table_bands, &moves);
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
        /* Nor for a moved line whose regions pass on from the last capture. */
        bool *passing = NULL;
        size_t lines = 0;
        if (s == LITRYN_OK && reuse.lines)
        {
            litryn_text_display_view shown;
            s = litryn_text_display_get(litryn_render_frame_display(p.frame), &shown);
            lines = s == LITRYN_OK ? shown.line_count : 0;
            s = s == LITRYN_OK && lines
                    ? litryn_allocate(a, lines * sizeof(bool), _Alignof(bool), (void **)&passing)
                    : s;
            s = s == LITRYN_OK && passing ? litryn_inspection_passing_lines(&reuse, passing, lines)
                                          : s;
        }
        if (s == LITRYN_OK)
        {
            s = litryn_font_outline_bounds_pages(a, litryn_render_frame_display(p.frame), skip,
                                                 passing, limits.outlines, &bounds, &bound_lines,
                                                 &p.bounds);
        }
        litryn_deallocate(a, passing, lines * sizeof(bool), _Alignof(bool));
        litryn_deallocate(a, skip, skip ? page_count * sizeof(bool) : 0, _Alignof(bool));
    }
    report->bounds = p.bounds;
    if (s == LITRYN_OK && capture)
    {
        s = litryn_inspection_capture_bands(
            a, policy->records_allocator, p.frame, bounds.data, bounds.length, &bound_lines,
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
                a, (litryn_allocator){0}, p.frame, every.data, every.length, NULL, &p.edits, &gaps,
                NULL, p.table_bands.data, p.table_bands.length, limits.inspection, &cold, NULL);
        }
        litryn_vector_destroy(&every);
        if (s == LITRYN_OK)
        {
            s = litryn_native_edit_capture_create(a, (litryn_allocator){0}, p.frame, cold, &p.edits,
                                                  &gaps, authored, NULL, limits.edit, &cold_edit);
        }
        if (s == LITRYN_OK && !(captures_equal(p.inspection, cold, SIZE_MAX) &&
                                edits_equal(&p.interaction, &cold_edit, SIZE_MAX)))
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
    if (s == LITRYN_OK && capture && !p.chunk_units.element_size)
    {
        /* Units outlive this presentation in the next one that keeps them: made where the
         * display's shared records are, else in its own allocator and never shared. */
        p.records = policy->records_allocator.allocate ? policy->records_allocator : a;
        s = litryn_vector_init(&p.chunk_units, a, sizeof(litryn_section_unit *),
                               _Alignof(litryn_section_unit *));
        if (s == LITRYN_OK)
        {
            s = litryn_vector_init(&p.context_units, a, sizeof(litryn_section_unit *),
                                   _Alignof(litryn_section_unit *));
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_init(&p.context_firsts, a, sizeof(size_t), _Alignof(size_t));
        }
    }
    if (s == LITRYN_OK && capture && was && was->frame && was->chunk_units.length)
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
        /* Shared only through the records allocator, which outlives both presentations. */
        if (s == LITRYN_OK && was->chunk_units.length == last.paragraph_count + 1 &&
            policy->records_allocator.allocate && p.records.allocate == was->records.allocate &&
            p.records.user == was->records.user)
        {
            s = litryn_allocate(a, count * sizeof(size_t), _Alignof(size_t), (void **)&match);
            if (s == LITRYN_OK && local && edit.chunk_count == count)
            {
                /* The proof compared each chunk with the one at its index. */
                memcpy(match, edit.chunks, count * sizeof(size_t));
            }
            else if (s == LITRYN_OK)
            {
                s = litryn_snapshot_chunks_match(litryn_render_frame_semantics(was->frame),
                                                 litryn_render_frame_semantics(p.frame), match,
                                                 count, policy->verify_pages);
            }
            if (s == LITRYN_OK)
            {
                s = litryn_vector_reserve_exact(&p.chunk_units, count);
            }
            /* An equal chunk's unit is taken by reference, unread. */
            litryn_section_unit *const *old = was->chunk_units.data;
            litryn_section_unit **equal = p.chunk_units.data;
            for (size_t i = 0; s == LITRYN_OK && i < count; ++i)
            {
                litryn_section_unit *u = match[i] != SIZE_MAX ? old[match[i]] : NULL;
                if (u)
                {
                    litryn_section_unit_hold(u);
                }
                equal[i] = u;
            }
            if (s == LITRYN_OK)
            {
                p.chunk_units.length = count;
            }
        }
        litryn_deallocate(a, match, count * sizeof(size_t), _Alignof(size_t));
    }
    /* Context units that write what one of the last presentation's did keep its unit. */
    if (s == LITRYN_OK && capture && was && was->frame && was->context_units.length &&
        was->context_units.length == was->context_firsts.length &&
        policy->records_allocator.allocate && p.records.allocate == was->records.allocate &&
        p.records.user == was->records.user)
    {
        s = litryn_snapshot_context_firsts(litryn_render_frame_semantics(p.frame),
                                           &p.context_firsts);
        const size_t count = p.context_firsts.length;
        size_t *match = NULL;
        if (s == LITRYN_OK && count)
        {
            s = litryn_allocate(a, count * sizeof(size_t), _Alignof(size_t), (void **)&match);
        }
        if (s == LITRYN_OK)
        {
            s = litryn_snapshot_context_units_match(
                litryn_render_frame_semantics(was->frame), was->context_firsts.data,
                was->context_firsts.length, litryn_render_frame_semantics(p.frame),
                p.context_firsts.data, count, match);
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_reserve_exact(&p.context_units, count);
        }
        litryn_section_unit *const *old = was->context_units.data;
        litryn_section_unit **equal = p.context_units.data;
        for (size_t i = 0; s == LITRYN_OK && i < count; ++i)
        {
            litryn_section_unit *u = match[i] != SIZE_MAX ? old[match[i]] : NULL;
            if (u)
            {
                litryn_section_unit_hold(u);
            }
            equal[i] = u;
        }
        if (s == LITRYN_OK)
        {
            p.context_units.length = count;
        }
        else
        {
            p.context_firsts.length = 0;
        }
        if (match)
        {
            litryn_deallocate(a, match, count * sizeof(size_t), _Alignof(size_t));
        }
    }
    report->gap_visits = gaps.visits;
    litryn_native_gap_destroy(&gaps);
    litryn_vector_destroy(&bounds);
    litryn_vector_destroy(&bound_lines);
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
                                                  NULL, SIZE_MAX, &packet, &packet_ends);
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
                                         policy->glyph_runs, NULL, 0, false, 0, NULL, 0, false,
                                         false},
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
            litryn_native_html_parts parts = {
                .pages = shown.page_count,
                .edits = syntax ? &p.edits : NULL,
                .story_id = policy->publishing ? scope.story_id : NULL,
                .overset = policy->publishing && layout->overset,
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
    litryn_vector_destroy(&frame_firsts);
    litryn_vector_destroy(&frame_floors);
    litryn_vector_destroy(&frame_keeps);
    litryn_vector_destroy(&frame_placements);
    litryn_vector_destroy(&stood);
    litryn_vector_destroy(&frame_indents);
    litryn_vector_destroy(&frame_insets);
    litryn_vector_destroy(&frame_cells);
    litryn_vector_destroy(&frame_rows);
    litryn_vector_destroy(&frame_spaces);
    litryn_vector_destroy(&frame_roles);
    litryn_vector_destroy(&frame_row_spans);
    litryn_vector_destroy(&frame_turns);
    litryn_vector_destroy(&frame_cell_edges);
    litryn_vector_destroy(&frame_anchors);
    litryn_vector_destroy(&frame_nudges);
    litryn_vector_destroy(&frame_kept);
    litryn_vector_destroy(&frame_lines);
    litryn_vector_destroy(&frame_lanes);
    litryn_vector_destroy(&frame_spans);
    litryn_vector_destroy(&frame_grid);
    litryn_vector_destroy(&frame_gutters);
    litryn_vector_destroy(&frame_hanging);
    litryn_deallocate(a, edit.chunks, edit.chunk_count * sizeof(size_t), _Alignof(size_t));
    litryn_evaluated_destroy(semantics.view);
    litryn_text_display_destroy(layout->display);
    litryn_deallocate(a, layout_held, sizeof(litryn_text_layout_report),
                      _Alignof(litryn_text_layout_report));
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
    if (!serialize && capture && policy->verify_pages && p.frame && !p.stop_refused)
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
        r = create(a, document, source, syntax, authored, publication, &whole, projection, 0, NULL,
                   out, report, false);
        report->stops_refused[cause] += r == LITRYN_OK;
    }
    return r;
}
