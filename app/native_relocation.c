#include "native_edit_sources.h"
#include "native_presentation.h"

/* Whether a cell goes on with the paragraph of the line before its own, which a soft wrap ends. */
static bool goes_on(const litryn_native_edit_cell *c)
{
    return c->kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER && !c->paragraph_start;
}

/* An edit's caret at a soft wrap (EDITING "Keyboard navigation"), where the stop after the space
 * or the tab hanging at a line's end and the next line's first stop are one place (another text
 * may start that line): `upstream` takes the line's end, else the next line's start, where typing
 * appears. So does a deletion's (`deleted`) at any other soft wrap, as where a word is hyphenated.
 * Any other stop stays. */
static litryn_result soft_wrap_stop(const litryn_native_edit *v, bool upstream, bool deleted,
                                    size_t *stop)
{
    litryn_native_edit_view geometry;
    litryn_native_edit_cell first;
    litryn_result s = litryn_native_edit_get(v, &geometry);
    const size_t own = *stop / 2;
    s = s == LITRYN_OK ? litryn_native_edit_read_cell(v, own, &first) : s;
    bool hangs = false;
    if (s == LITRYN_OK && deleted && *stop % 2)
    {
        s = litryn_native_edit_hanging(v, own, &hangs);
        upstream = upstream && hangs;
    }
    if (s != LITRYN_OK || (upstream && (!own || !goes_on(&first))))
    {
        return s;
    }
    const size_t space = upstream ? own - 1 : own;
    s = litryn_native_edit_hanging(v, space, &hangs);
    if (s != LITRYN_OK || (!hangs && (upstream || !deleted)) || (!upstream && *stop % 2 == 0))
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
        if (!litryn_native_edit_has_stop(&next, next.rtl) || !goes_on(&next) ||
            next.line == first.line)
        {
            return LITRYN_OK;
        }
        other = 2 * cell + (next.rtl ? 1 : 0);
    }
    litryn_native_edit_stop from;
    litryn_native_edit_stop to;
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
                               const litryn_native_stop_search *search, size_t at, size_t limit,
                               size_t *stop, size_t *rank)
{
    litryn_native_edit_view geometry;
    litryn_result s = litryn_native_edit_get(p->interaction.geometry, &geometry);
    *rank = 0;
    litryn_native_stop_cursor cursor = litryn_native_stops_in(search, at, limit);
    size_t i;
    litryn_native_edit_source source;
    while (litryn_native_stop_next(&cursor, &s, &i, &source))
    {
        litryn_native_edit_cell cell;
        s = litryn_native_edit_read(cells, i / 2, &cell);
        if (s != LITRYN_OK || source.position == at || source.position == limit ||
            cell.suppressed || !litryn_native_edit_has_stop(&cell, i % 2 != 0))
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

/* What writes an object alone on its line has the `indent` before it in: from the place `at` past
 * that the first stop, *stop, is behind the object, and the one before the object is the caret's.
 */
static litryn_result object_start(const litryn_native_presentation *p,
                                  litryn_native_edit_reader *cells, size_t at, size_t indent,
                                  size_t *stop)
{
    if (!*stop || !indent)
    {
        return LITRYN_OK;
    }
    const size_t object = (*stop - 1) / 2; /* *stop is its last, or the first of the next cell. */
    litryn_native_edit_cell cell;
    litryn_native_edit_source edges[2] = {{0}, {0}};
    litryn_native_edit_source_reader reader = {.capture = &p->interaction};
    litryn_result s = litryn_native_edit_read(cells, object, &cell);
    if (s != LITRYN_OK || cell.suppressed || !litryn_native_edit_has_stop(&cell, false))
    {
        return s;
    }
    for (size_t i = 0; s == LITRYN_OK && i < 2; ++i)
    {
        s = litryn_native_edit_source_read(&reader, 2 * object + i, &edges[i]);
    }
    if (s == LITRYN_OK && edges[0].position < at && at - edges[0].position <= indent &&
        at < edges[1].position && edges[1].position != SIZE_MAX)
    {
        *stop = 2 * object;
    }
    return s;
}

/* The same behind such an object: its `ending`, which takes in the line's end, stands between the
 * place `at` right behind it and the stop there, *stop where `found`. */
static litryn_result object_end(const litryn_native_presentation *p,
                                litryn_native_edit_reader *cells,
                                const litryn_native_stop_search *search, size_t at, size_t ending,
                                size_t *stop, bool *found)
{
    litryn_native_edit_view geometry;
    litryn_result s = litryn_native_edit_get(p->interaction.geometry, &geometry);
    litryn_native_edit_source_reader reader = {.capture = &p->interaction};
    litryn_native_stop_cursor cursor = litryn_native_stops_in(search, at + ending, at + ending);
    size_t i;
    litryn_native_edit_source source;
    *found = false;
    while (!*found && litryn_native_stop_next(&cursor, &s, &i, &source))
    {
        litryn_native_edit_cell cell;
        litryn_native_edit_source before = {0};
        litryn_native_edit_stop taken;
        s = litryn_native_edit_read(cells, i / 2, &cell);
        if (s != LITRYN_OK || !(i % 2) || cell.suppressed ||
            !litryn_native_edit_has_stop(&cell, true))
        {
            continue;
        }
        s = litryn_native_edit_source_read(&reader, i - 1, &before);
        if (s == LITRYN_OK && before.position < at &&
            litryn_native_edit_stop_get(p->interaction.geometry, geometry.identity, i, &taken) ==
                LITRYN_OK)
        {
            *found = true;
            *stop = i;
        }
    }
    return s;
}

/* The last stop inside restored text [from, to), where its end has none (`\nobreak{*}`, whose
 * braces have no stop, or `\blankline`, whose empty paragraph's is at its start): the
 * greatest unsuppressed source position, *place, AFTER_PREVIOUS over BEFORE_NEXT. `found` is false
 * when there is none. */
static litryn_result last_stop(const litryn_native_presentation *p,
                               litryn_native_edit_reader *cells,
                               const litryn_native_stop_search *search, size_t from, size_t to,
                               size_t *stop, size_t *place, bool *found)
{
    litryn_native_edit_view geometry;
    litryn_result s = litryn_native_edit_get(p->interaction.geometry, &geometry);
    size_t best = 0;
    bool best_after = false;
    *found = false;
    litryn_native_stop_cursor cursor = litryn_native_stops_in(search, from, to);
    size_t i;
    litryn_native_edit_source source;
    while (litryn_native_stop_next(&cursor, &s, &i, &source))
    {
        litryn_native_edit_cell cell;
        s = litryn_native_edit_read(cells, i / 2, &cell);
        if (s != LITRYN_OK || source.position == to || cell.suppressed ||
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
            *place = best = source.position;
            best_after = after;
            *stop = i;
        }
    }
    return s;
}

/* The stop beside the source position `at`, in a source of `length` bytes, for the caret of a
 * deletion that leaves none there: the last before it, or, where its paragraph's text `follows` or
 * a space shows between the two and no text ends there, the first after it. *rank follows every one
 * next_stop gives, the nearest the lowest, or is 0 when there is none. */
static litryn_result stop_beside(const litryn_native_presentation *p,
                                 litryn_native_edit_reader *cells,
                                 const litryn_native_stop_search *search, size_t at, size_t length,
                                 bool follows, size_t *stop, size_t *rank)
{
    litryn_native_edit_view geometry;
    litryn_native_edit_stop beside[2];
    size_t stops[2] = {0, 0};
    size_t distance[2] = {0, 0};
    bool found[2] = {false, false};
    *rank = 0;
    litryn_result s = litryn_native_edit_get(p->interaction.geometry, &geometry);
    for (int after = 0; s == LITRYN_OK && after < 2; ++after)
    {
        const size_t most = after ? length - at : at;
        /* Most stand near it: the reach grows where none does. */
        for (size_t reach = 0; s == LITRYN_OK && !found[after] && reach < most;)
        {
            const size_t further = reach ? 2 * reach : 256;
            reach = further < most ? further : most;
            size_t place = 0;
            if (!after)
            {
                s = last_stop(p, cells, search, at - reach, at, &stops[0], &place, &found[0]);
                distance[0] = at - place;
                continue;
            }
            s = next_stop(p, cells, search, at, at + reach + 1, &stops[1], &place);
            found[1] = s == LITRYN_OK && place;
            distance[1] = place / 2;
        }
        if (s == LITRYN_OK && found[after])
        {
            s = litryn_native_edit_stop_get(p->interaction.geometry, geometry.identity,
                                            stops[after], &beside[after]);
        }
    }
    bool ends = false;
    size_t edge;
    litryn_native_edit_source source;
    litryn_native_stop_cursor cursor = litryn_native_stops_in(search, at, at);
    while (s == LITRYN_OK && litryn_native_stop_next(&cursor, &s, &edge, &source))
    {
        ends = ends || edge % 2 != 0;
    }
    const int side =
        found[1] && (!found[0] || follows || (!ends && beside[0].logical != beside[1].logical));
    if (s == LITRYN_OK && found[side])
    {
        *stop = stops[side];
        *rank = SIZE_MAX / 2 + distance[side];
    }
    return s;
}

static litryn_result relocate(const litryn_native_presentation *p,
                              const litryn_authored_edit_post_selection *post, bool initial_marker,
                              const litryn_native_stop_search *search,
                              litryn_native_html_parts *out)
{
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
    parts.relocation_rank = parts.relocation_place = 0;
    parts.relocation_initial = false;
    parts.relocation_reveal = false;
    const bool restored = post && post->kind == LITRYN_AUTHORED_EDIT_POST_RESTORED;
    if (post && post->source_id.value == view.identity.source_id.value &&
        post->revision == view.identity.revision && post->start <= view.identity.source_length &&
        post->length <= view.identity.source_length - post->start &&
        post->space_before <= post->start &&
        post->space_after <= view.identity.source_length - post->start - post->length &&
        p->interaction.geometry)
    {
        size_t matches[2] = {0, 0};
        size_t stops[2] = {0, 0};
        size_t alternates[2] = {0, 0};
        size_t alternate[2] = {0, 0};
        size_t positions[2] = {post->start, post->start + post->length};
        litryn_authored_edit_affinity affinities[2] = {post->start_affinity, post->end_affinity};
        const size_t sides = post->length && !restored ? 2u : 1u;
        const litryn_authored_edit_post_kind kinds[2] = {post->kind, post->end_kind};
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
                s = last_stop(p, &cells, search, post->start, end, &stops[0],
                              &parts.relocation_place, &found);
                matches[0] = s == LITRYN_OK && found;
                continue;
            }
            /* The exact source affinity first. A position whose stop of that affinity
             * is absent (a typed space now hangs at a soft line end, so its stop is
             * suppressed) relocates to the one unsuppressed stop at the same source
             * position; two or more remain ambiguous and relocate nothing. */
            for (size_t side = 0; side < sides; ++side)
            {
                for (int pass = 0; pass < 2 && !matches[side]; ++pass)
                {
                    litryn_native_stop_cursor cursor =
                        litryn_native_stops_in(search, positions[side], positions[side]);
                    size_t i;
                    litryn_native_edit_source source;
                    while (litryn_native_stop_next(&cursor, &s, &i, &source))
                    {
                        litryn_native_edit_cell cell;
                        s = litryn_native_edit_read(&cells, i / 2, &cell);
                        if (s != LITRYN_OK)
                        {
                            break;
                        }
                        present = present || side == 0;
                        /* An emptied story's caret line is a blank cell reached as a gap. */
                        const bool empty_story =
                            litryn_forward_target_at(&p->edits, NULL, cell.target).kind ==
                            LITRYN_FORWARD_TARGET_EMPTY_STORY;
                        /* Undo's and Redo's place, which may stand anywhere, takes no side without
                         * a stop (an inline formula's inside). */
                        if (((restored || post->selected) &&
                             !litryn_native_edit_has_stop(&cell, i % 2 != 0)) ||
                            (kinds[side] == LITRYN_AUTHORED_EDIT_POST_BLANKLINE) !=
                                (!empty_story && cell.kind == LITRYN_NATIVE_EDIT_BLANK_PARAGRAPH) ||
                            /* A caret left in a body by its last text's deletion is that body's. */
                            ((kinds[side] == LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START) !=
                                 (empty_story || cell.kind == LITRYN_NATIVE_EDIT_VACANT_GAP) &&
                             !(empty_story && post->kind == LITRYN_AUTHORED_EDIT_POST_TEXT &&
                               !post->length)) ||
                            cell.suppressed)
                        {
                            continue;
                        }
                        if ((source.affinity == affinities[side]) != !pass)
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
                s = last_stop(p, &cells, search, post->command_start,
                              post->start - post->space_before, &stops[0], &parts.relocation_place,
                              &found);
                matches[0] = s == LITRYN_OK && found;
                /* Before or after every distance below. */
                parts.relocation_rank = turn ? SIZE_MAX - 2 : tries;
                continue;
            }
            size_t nearest = 0;
            s = next_stop(p, &cells, search, end + post->space_after, post->command_end, &stops[0],
                          &nearest);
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
            s = next_stop(p, &cells, search, positions[0], SIZE_MAX, &stops[0],
                          &parts.relocation_rank);
            matches[0] = s == LITRYN_OK && parts.relocation_rank;
            s = matches[0] ? object_start(p, &cells, positions[0], post->indent, &stops[0]) : s;
        }
        if (s == LITRYN_OK && post->kind == LITRYN_AUTHORED_EDIT_POST_TEXT && sides == 1 &&
            post->start_affinity == LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS && !matches[0] &&
            !present && post->ending)
        {
            bool found = false;
            s = object_end(p, &cells, search, positions[0], post->ending, &stops[0], &found);
            matches[0] = s == LITRYN_OK && found;
        }
        /* A deletion that leaves none there (a format emptied but for a comment, a command's text
         * in a line that goes on round it), or only ones that take no caret (the text's end behind
         * a soft hyphen, which shows nothing), keeps the caret at the text beside it. */
        const bool in_line = post->kind == LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START;
        if (s == LITRYN_OK && (post->kind == LITRYN_AUTHORED_EDIT_POST_TEXT || in_line) &&
            sides == 1 && post->beside && !matches[0])
        {
            s = stop_beside(p, &cells, search, positions[0], view.identity.source_length,
                            in_line && affinities[0] == LITRYN_AUTHORED_EDIT_BEFORE_NEXT, &stops[0],
                            &parts.relocation_rank);
            matches[0] = s == LITRYN_OK && parts.relocation_rank;
        }
        if (s == LITRYN_OK && (post->kind == LITRYN_AUTHORED_EDIT_POST_TEXT || restored) &&
            sides == 1 && matches[0] == 1)
        {
            s = soft_wrap_stop(p->interaction.geometry, post->upstream, post->beside, &stops[0]);
        }
        parts.relocated = s == LITRYN_OK && matches[0] == 1 && (sides == 1 || matches[1] == 1);
        parts.relocation_reveal = restored || post->selected;
        if (parts.relocated)
        {
            if (sides == 2 && post->backward)
            {
                const size_t first_stop = stops[0];
                stops[0] = stops[1];
                stops[1] = first_stop;
            }
            parts.relocation_stop = stops[0];
            litryn_native_edit_cell first = {0};
            s = litryn_native_edit_read(&cells, stops[0] / 2, &first);
            parts.relocation_target = first.target;
            parts.relocated_range = sides == 2;
            parts.relocation_focus = stops[sides - 1];
            size_t visits;
            /* Fresh source endpoints must still form one admitted native range. A story whose
             * index a publication released is checked there, on the same cells, by its caller. */
            parts.relocated =
                s == LITRYN_OK &&
                (litryn_native_edit_queries_released(p->interaction.geometry) ||
                 litryn_native_edit_range_stands(p->interaction.geometry, geometry.identity,
                                                 parts.relocation_stop, parts.relocation_focus,
                                                 &visits) == LITRYN_OK);
        }
    }
    /* An application may select its one real root/story marker on New or
     * empty-body recovery. No synthetic line or source edit is created.
     * Generic/forward targets do not qualify. */
    if (s == LITRYN_OK && (!post || !post->source_id.value) && initial_marker &&
        litryn_forward_target_count(&p->edits) == 1 && p->interaction.geometry)
    {
        const litryn_forward_target only_target = litryn_forward_target_at(&p->edits, NULL, 0);
        const litryn_forward_target *target = &only_target;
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
                parts.relocation_initial = true;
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

static litryn_result locate(const litryn_native_presentation *p,
                            const litryn_authored_edit_post_selection *post, bool initial_marker,
                            const litryn_native_stop_search *search, litryn_native_html_parts *out)
{
    litryn_result s = relocate(p, post, initial_marker, search, out);
    if (s != LITRYN_OK || out->relocated || !post || !post->selected)
    {
        return s;
    }
    /* No stop at the place beside the step: the restored text's caret, after every story's. */
    litryn_authored_edit_post_selection text = *post;
    text.kind = LITRYN_AUTHORED_EDIT_POST_RESTORED;
    text.start = post->restored_start;
    text.length = post->restored_length;
    text.start_affinity = text.end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
    text.selected = text.backward = text.upstream = false;
    s = relocate(p, &text, initial_marker, search, out);
    if (s == LITRYN_OK && out->relocated)
    {
        ++out->relocation_rank;
    }
    return s;
}

litryn_result litryn_native_presentation_relocation(const litryn_native_presentation *p,
                                                    const litryn_authored_edit_post_selection *post,
                                                    bool initial_marker, bool verify,
                                                    litryn_stage_work *work,
                                                    litryn_native_html_parts *out)
{
    if (!p || !p->frame || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_native_stop_search search = {.capture = &p->interaction, .work = work};
    litryn_native_html_parts parts = *out;
    litryn_result s = locate(p, post, initial_marker, &search, &parts);
    if (s == LITRYN_OK && verify && post && post->source_id.value)
    {
        const litryn_native_stop_search all = {.capture = &p->interaction, .full = true};
        litryn_native_html_parts walked = *out;
        s = locate(p, post, initial_marker, &all, &walked);
        if (s == LITRYN_OK && (walked.relocated != parts.relocated ||
                               walked.relocated_range != parts.relocated_range ||
                               walked.relocation_focus != parts.relocation_focus ||
                               walked.relocation_target != parts.relocation_target ||
                               walked.relocation_stop != parts.relocation_stop ||
                               walked.relocation_rank != parts.relocation_rank ||
                               walked.relocation_place != parts.relocation_place ||
                               walked.relocation_initial != parts.relocation_initial ||
                               walked.relocation_reveal != parts.relocation_reveal))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (s == LITRYN_OK)
    {
        *out = parts;
    }
    return s;
}
