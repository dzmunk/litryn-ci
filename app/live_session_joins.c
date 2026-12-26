#include "edit_general.h"
#include "live_session_internal.h"
#include "source_edits.h"

/* What a key at a text's edge reaches: the stop, the object or the paragraph beside it, and the
 * white space a join of two paragraphs takes. */

bool litryn_live_previous_stop(litryn_live_session *s, litryn_live_edit_target *id,
                               native_selection *selection)
{
    litryn_live_stops stops;
    litryn_native_edit_stop previous;
    bool found = false;
    if (litryn_live_stops_at(s, *id, &stops) != LITRYN_OK ||
        litryn_live_stop_beside(&stops, &stops.caret, -1, &previous, &found) != LITRYN_OK || !found)
    {
        return false;
    }
    id->target = previous.target;
    id->anchor = id->focus = previous.id;
    return litryn_live_selection_get(s, *id, selection) == LITRYN_OK;
}

litryn_result litryn_live_ends_reach(litryn_live_session *s, size_t *start, size_t *end)
{
    const size_t length = litryn_source_length(s->source);
    unsigned char b = 0;
    for (int side = 0; side < 2; ++side)
    {
        const bool forward = side == 1;
        for (size_t at = forward ? *end : *start; forward ? at < length : at > 0;)
        {
            const litryn_result r =
                litryn_source_copy(s->source, s->state.revision, forward ? at : at - 1, 1, &b);
            if (r != LITRYN_OK)
            {
                return r;
            }
            if (b != ' ' && b != '\t' && b != '\n' && b != '\r')
            {
                break;
            }
            at = forward ? at + 1 : at - 1;
            if (b == '\n' || b == '\r')
            {
                *(forward ? end : start) = at;
            }
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_live_joined_texts(litryn_live_session *s, const native_selection *proved,
                                       bool backward, size_t *from, size_t *to, bool *found)
{
    *found = false;
    *from = *to = proved->source.start;
    const litryn_forward_targets *targets = &proved->owner->edits;
    size_t hint = 0;
    const size_t authority = litryn_forward_target_at(targets, &hint, proved->target).authority;
    size_t beside = proved->target;
    litryn_forward_target next;
    /* Past texts showing nothing (the line ending between two blocks). */
    do
    {
        if (backward ? !beside : beside + 1 >= litryn_forward_target_count(targets))
        {
            return LITRYN_OK;
        }
        beside = backward ? beside - 1 : beside + 1;
        next = litryn_forward_target_at(targets, &hint, beside);
    } while (next.kind == LITRYN_FORWARD_TARGET_TEXT && !next.logical_length &&
             next.authority == authority);
    litryn_authored_origin text;
    const bool object = next.kind == LITRYN_FORWARD_TARGET_OBJECT;
    if (next.authority != authority || (next.kind != LITRYN_FORWARD_TARGET_TEXT && !object) ||
        litryn_edit_node_whole(document_authored(s), next.owner, &text) != LITRYN_OK ||
        text.source_entry)
    {
        return LITRYN_OK;
    }
    /* A text may end with an object of its line, or begin with one. */
    bool in_text = !object;
    const litryn_result r = object ? litryn_general_edit_in_text(s->source, s->state.revision,
                                                                 s->syntax, text.start, &in_text)
                                   : LITRYN_OK;
    if (r != LITRYN_OK || !in_text)
    {
        return r;
    }
    *from = backward ? text.start + text.length : *from;
    *to = backward ? *to : text.start;
    *found = *from <= *to; /* A marker's neighbour in the targets' order may stand past it. */
    return LITRYN_OK;
}

bool litryn_live_space_between(const litryn_general_seam *seam)
{
    return seam->from < seam->keep && seam->keep < seam->kept && seam->kept < seam->to;
}

litryn_result litryn_live_join_reach(const litryn_live_session *s, bool forward, size_t *from,
                                     size_t *to, litryn_general_seam *seam, bool *joins)
{
    bool same = true;
    litryn_result r = litryn_general_edit_seam(s->source, s->state.revision, s->syntax, *from, *to,
                                               forward, seam);
    r = r == LITRYN_OK ? litryn_general_edit_same_paragraph(s->source, s->state.revision, s->syntax,
                                                            seam->from, seam->to, &same)
                       : r;
    *joins = !same;
    if (r == LITRYN_OK && !same)
    {
        const bool first = seam->keep == seam->from && !seam->noted;
        *from = first ? seam->kept : seam->from;
        *to = first || seam->noted || seam->kept < seam->to ? seam->to : seam->keep;
    }
    return r;
}

/* `at` moved over the blanks beside it, forward or back. */
static litryn_result past_blanks(const litryn_live_session *s, bool forward, size_t *at)
{
    litryn_result r = LITRYN_OK;
    for (bool blank = true; r == LITRYN_OK && blank && (forward || *at);)
    {
        const size_t from = forward ? *at : *at - 1;
        blank = from < s->state.source_length;
        r = blank ? litryn_live_blank_source(s, from, from + 1, &blank) : r;
        *at = !blank ? *at : forward ? *at + 1 : *at - 1;
    }
    return r;
}

litryn_result litryn_live_join_beside_free(const litryn_live_session *s, bool forward,
                                           const litryn_vector *free, size_t *from, size_t *to,
                                           litryn_general_seam *seam, bool *alone)
{
    const litryn_authored_origin *const object = free->data;
    size_t gap[2] = {*from, *to};
    size_t breaks = 0;
    bool own = false; /* Whether an object after the break has its line to itself. */
    size_t at = *from;
    size_t last = *to;
    litryn_result r = past_blanks(s, false, &at);
    r = r == LITRYN_OK ? past_blanks(s, true, &last) : r;
    for (size_t i = 0; r == LITRYN_OK && i <= free->length; ++i)
    {
        const size_t end = i < free->length ? object[i].start : last;
        bool same = true;
        r = litryn_general_edit_same_paragraph(s->source, s->state.revision, s->syntax, at, end,
                                               &same);
        gap[0] = same ? gap[0] : at;
        gap[1] = same ? gap[1] : end;
        breaks += !same;
        litryn_general_seam beside = {.noted = true};
        r = r == LITRYN_OK && same && breaks
                ? litryn_general_edit_seam(s->source, s->state.revision, s->syntax, at, end,
                                           forward, &beside)
                : r;
        unsigned char x = ' ';
        for (own = own && same;
             r == LITRYN_OK && !beside.noted && !own && at < end && (x == ' ' || x == '\t'); ++at)
        {
            r = litryn_source_copy(s->source, s->state.revision, at, 1, &x);
            own = x == '\n' || x == '\r';
        }
        at = i < free->length ? object[i].start + object[i].length : at;
        r = r == LITRYN_OK && i < free->length ? past_blanks(s, false, &at) : r;
    }
    *alone = false;
    if (r == LITRYN_OK && breaks == 1)
    {
        r = litryn_live_join_reach(s, forward, &gap[0], &gap[1], seam, alone);
        *alone = *alone && (!own || seam->noted || seam->keep < seam->kept);
        *from = *alone ? gap[0] : *from;
        *to = *alone ? gap[1] : *to;
    }
    return r;
}

void litryn_live_seam_caret(const litryn_general_seam *seam, const litryn_vector *edits,
                            litryn_authored_edit_post_selection *post)
{
    if (!litryn_live_space_between(seam) && (seam->keep < seam->kept || seam->caret != seam->from ||
                                             seam->affinity != LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS))
    {
        post->start = litryn_edits_place(edits->data, edits->length, seam->caret);
        post->start_affinity = post->end_affinity = seam->affinity;
    }
}

litryn_result litryn_live_adjacent_target(litryn_live_session *s, litryn_live_edit_target id,
                                          bool forward, litryn_live_edit_target *out,
                                          native_selection *ranged, bool *found, bool *joins,
                                          litryn_general_seam *seam)
{
    *found = false;
    *joins = false;
    *seam = (litryn_general_seam){0};
    litryn_live_stops stops;
    litryn_result r = litryn_live_stops_at(s, id, &stops);
    if (r != LITRYN_OK)
    {
        return r;
    }
    const int side = forward ? 1 : -1;
    litryn_native_edit_stop floor = stops.caret;
    litryn_native_edit_stop here = floor;
    /* Stops at the caret's own position (an object's edge beside it) span no bytes: past them. */
    for (int tries = 0; r == LITRYN_OK && tries < 4; ++tries)
    {
        litryn_native_edit_stop chosen;
        bool stands = false;
        r = litryn_live_stop_beside(&stops, &floor, side, &chosen, &stands);
        if (r != LITRYN_OK || !stands)
        {
            return r;
        }
        *out = id;
        out->anchor = here.id;
        out->target = here.target;
        out->focus = chosen.id;
        r = litryn_live_selection_get(s, *out, ranged);
        if (r == LITRYN_OK && ranged->source.length)
        {
            /* The far side of another paragraph's first (last) cluster, whose near side the
             * caret's own stop stands for: the key joins the two paragraphs, not that cluster. */
            *found = true;
            if (chosen.target != here.target && chosen.after == forward)
            {
                const size_t start = ranged->source.start;
                const size_t end = start + ranged->source.length;
                r = litryn_general_edit_same_paragraph(s->source, s->state.revision, s->syntax,
                                                       forward ? start : end, forward ? end : start,
                                                       found);
            }
            else if (chosen.target != here.target)
            {
                /* An object's edge stop may stand inside the blank line beside it. */
                size_t start = ranged->source.start;
                size_t end = start + ranged->source.length;
                r = litryn_live_join_reach(s, forward, &start, &end, seam, joins);
                *joins = r == LITRYN_OK && *joins &&
                         (seam->noted || seam->keep < seam->kept || start != ranged->source.start ||
                          end - start != ranged->source.length);
                ranged->source.start = start;
                ranged->source.length = end - start;
            }
            return r;
        }
        /* A stop at the caret's own place (the end of the text before an object) stands for the
         * caret from there on; one no range reaches from the caret: the next. */
        here = r == LITRYN_OK && chosen.target != here.target ? chosen : here;
        r = r == LITRYN_ERROR_INVALID_ARGUMENT ? LITRYN_OK : r;
        floor = chosen;
    }
    return r;
}
