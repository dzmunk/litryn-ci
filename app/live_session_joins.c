#include "edit_general.h"
#include "live_session_internal.h"
#include "source_edits.h"

/* What a join of two paragraphs by a key takes of the white space between them. */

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

/* Widens a join's reach on each side to the outermost line ending of the blank bytes there: an
 * object's edge stop stands inside the blank line beside it, and the join takes all of it. Spaces
 * and tabs at either text's edge stay (EDITING "Joins"). */
static litryn_result ends_reach(const litryn_live_session *s, size_t *start, size_t *end)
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

bool litryn_live_space_between(const litryn_general_seam *seam)
{
    return seam->from < seam->keep && seam->keep < seam->kept && seam->kept < seam->to;
}

/* The reach of a join over the white space round [*from, *to), up to the texts either side: all of
 * it but the space that stays there, *seam, by Delete where `forward`. *joins, whether the two are
 * two paragraphs; else both ends stay as they are. */
static litryn_result join_reach(const litryn_live_session *s, bool forward, size_t *from,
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

/* `at` moved over the blanks beside it, forward or back; in literal text they are its own. */
static litryn_result past_blanks(const litryn_live_session *s, bool forward, size_t *at)
{
    bool literal;
    litryn_result r = litryn_general_edit_in_literal(s->allocator, s->source, s->state.revision,
                                                     s->syntax, *at, *at, &literal);
    for (bool blank = !literal; r == LITRYN_OK && blank && (forward || *at);)
    {
        const size_t from = forward ? *at : *at - 1;
        blank = from < s->state.source_length;
        r = blank ? litryn_live_blank_source(s, from, from + 1, &blank) : r;
        *at = !blank ? *at : forward ? *at + 1 : *at - 1;
    }
    return r;
}

litryn_result litryn_live_join(const litryn_live_session *s, bool forward,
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
        r = join_reach(s, forward, &gap[0], &gap[1], seam, alone);
        *alone = *alone && (!own || seam->noted || seam->keep < seam->kept);
        *from = *alone ? gap[0] : *from;
        *to = *alone ? gap[1] : *to;
    }
    if (r == LITRYN_OK && !*alone)
    {
        r = ends_reach(s, from, to);
        r = r == LITRYN_OK ? past_blanks(s, true, to) : r;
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

void litryn_live_shown_between(native_selection *range, bool backward)
{
    const litryn_forward_targets *const targets = &range->owner->edits;
    const size_t own = litryn_live_selection_paragraph(range, range->target);
    litryn_forward_cursor hint = {0};
    size_t beside = range->target;
    litryn_forward_target text;
    do
    {
        if (own == SIZE_MAX ||
            (backward ? !beside : beside + 1 >= litryn_forward_target_count(targets)))
        {
            return;
        }
        beside = backward ? beside - 1 : beside + 1;
        text = litryn_forward_target_at(targets, &hint, beside);
    } while (
        (text.kind != LITRYN_FORWARD_TARGET_TEXT && text.kind != LITRYN_FORWARD_TARGET_OBJECT) ||
        litryn_live_selection_paragraph(range, beside) == own);
    const size_t edge = text.logical_start + (backward ? text.logical_length : 0);
    if (backward ? edge <= range->logical : edge >= range->logical)
    {
        *(backward ? &range->first_target : &range->last_target) = beside;
        range->logical_length = backward ? range->logical - edge : edge - range->logical;
        range->logical = backward ? edge : range->logical;
    }
}
