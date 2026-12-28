/* A paragraph's first and last stops as the format planner finds them, against a reading of every
 * stop of its story (test_live_lookups.c). */
#include "../app/live_session_format.c"
#include "test.h"
#include "test_live_lookups.h"

/* What the stops of one paragraph give: of all of them and of its Texts', the first and last. */
typedef struct read_ends
{
    size_t stop[2], target[2], logical[2], position[2];
    size_t text[2], text_position[2];
} read_ends;

/* Reads every stop of the story into its paragraph's ends. */
static bool ends_read(const native_selection *story, read_ends *ends)
{
    const litryn_native_edit_capture *const capture = &story->owner->interaction;
    const litryn_forward_targets *const targets = &story->owner->edits;
    litryn_native_edit_view view;
    CHECK(litryn_native_edit_get(capture->geometry, &view) == LITRYN_OK);
    litryn_native_edit_source_reader sources = {.capture = capture};
    for (size_t i = 0; i < capture->stop_count; ++i)
    {
        litryn_native_edit_cell cell;
        CHECK(litryn_native_edit_read_cell(capture->geometry, i / 2, &cell) == LITRYN_OK);
        if (!litryn_native_edit_has_stop(&cell, i % 2 != 0) ||
            cell.target >= litryn_forward_target_count(targets))
        {
            continue;
        }
        const size_t paragraph = litryn_live_selection_paragraph(story, cell.target);
        if (paragraph >= story->view.paragraph_count)
        {
            continue;
        }
        litryn_native_edit_stop stop;
        litryn_native_edit_source source;
        CHECK(litryn_native_edit_stop_get(capture->geometry, view.identity, i, &stop) ==
                  LITRYN_OK &&
              litryn_native_edit_source_read(&sources, i, &source) == LITRYN_OK);
        read_ends *const e = &ends[paragraph];
        const bool text =
            litryn_forward_target_at(targets, NULL, cell.target).kind == LITRYN_FORWARD_TARGET_TEXT;
        for (size_t side = 0; side < 2; ++side)
        {
            const bool past = side ? stop.logical > e->logical[1] : stop.logical < e->logical[0];
            const bool beyond =
                side ? source.position > e->position[1] : source.position < e->position[0];
            if (e->stop[side] == SIZE_MAX || past || (stop.logical == e->logical[side] && beyond))
            {
                e->stop[side] = i;
                e->target[side] = cell.target;
                e->logical[side] = stop.logical;
                e->position[side] = source.position;
            }
            if (text &&
                (e->text[side] == SIZE_MAX || (side ? source.position > e->text_position[1]
                                                    : source.position < e->text_position[0])))
            {
                e->text[side] = cell.target;
                e->text_position[side] = source.position;
            }
        }
    }
    return true;
}

/* Whether text no stop stands at begins the paragraph, or with `after` ends it: what a command
 * wrote. The label the paragraph's own scope generates at its start is no such text. */
static bool written(const native_selection *story, size_t index, const read_ends *e, bool after)
{
    const litryn_text_paragraph p = litryn_text_paragraph_get(&story->view.records, index);
    const size_t scope = litryn_evaluated_scope(&story->view, p.context);
    litryn_text_cursor cursor = {0};
    for (size_t j = p.first_mapping; j < p.first_mapping + p.mapping_count; ++j)
    {
        const litryn_text_mapping m = litryn_text_mapping_at(&story->view.records, &cursor, j);
        const bool beyond =
            e->stop[0] == SIZE_MAX || (after ? m.logical_start + m.logical_length > e->logical[1]
                                             : m.logical_start < e->logical[0]);
        if (m.logical_length && beyond && (after || !scope || m.context != scope))
        {
            return true;
        }
    }
    return false;
}

/* Whether the ends of a paragraph with no such text prove it, as `paragraph_selection` says of
 * them. */
static bool proves(const native_selection *story, size_t index, const read_ends *e)
{
    const litryn_text_paragraph p = litryn_text_paragraph_get(&story->view.records, index);
    return e->stop[0] != SIZE_MAX && e->position[1] > e->position[0] &&
           e->logical[1] == p.logical_start + p.logical_length &&
           p.context < story->view.context_count;
}

/* Where the paragraph's text ends: at its last stop, or, where that is the one after an object on a
 * line of its own, past the line's ending, before the blanks there. */
static bool text_ends(const litryn_live_session *s, const read_ends *e, size_t *out)
{
    *out = e->position[1];
    unsigned char byte = ' ';
    while (e->target[1] != e->text[1] && *out > e->position[0])
    {
        CHECK(litryn_source_copy(s->source, s->state.revision, *out - 1, 1, &byte) == LITRYN_OK);
        if (byte != ' ' && byte != '\t' && byte != '\r' && byte != '\n')
        {
            break;
        }
        --*out;
    }
    return true;
}

bool test_paragraph_ends_agree(litryn_live_session *s, const litryn_native_presentation *owner,
                               size_t *asked)
{
    native_selection story;
    CHECK(litryn_live_story_selection(s, owner, &story) == LITRYN_OK);
    const size_t count = story.view.paragraph_count;
    const litryn_allocator allocator = litryn_allocator_system();
    const size_t size = (count + 1) * sizeof(read_ends);
    read_ends *ends = NULL;
    CHECK(litryn_allocate(allocator, size, _Alignof(read_ends), (void **)&ends) == LITRYN_OK);
    memset(ends, 0xff, size);
    bool agree = ends_read(&story, ends);
    for (size_t i = 0; agree && i < count; ++i)
    {
        const read_ends *const e = &ends[i];
        native_selection proof = story;
        const litryn_result r = paragraph_selection(s, &proof, i);
        const bool texts = e->text[0] != SIZE_MAX && e->text_position[1] > e->text_position[0];
        CHECK(r == LITRYN_OK || r == LITRYN_ERROR_INVALID_ARGUMENT);
        /* A paragraph a command's text begins or ends starts or ends with that command's call. */
        const bool made[2] = {written(&story, i, e, false), written(&story, i, e, true)};
        agree = made[0] || made[1] || proves(&story, i, e) == (r == LITRYN_OK);
        if (agree && r == LITRYN_OK && e->stop[0] == SIZE_MAX)
        {
            agree = proof.paragraph_start < proof.paragraph_end && !proof.source.length;
        }
        else if (agree && r == LITRYN_OK)
        {
            size_t end;
            CHECK(text_ends(s, e, &end));
            agree = made[0] ? proof.paragraph_start < e->position[0]
                            : proof.paragraph_start == e->position[0];
            agree = agree && (made[1] ? proof.paragraph_end > end : proof.paragraph_end == end);
            agree =
                agree &&
                (!texts || (proof.first_target == e->text[0] && proof.last_target == e->text[1] &&
                            proof.source.start == e->text_position[0] &&
                            proof.source.start + proof.source.length == e->text_position[1]));
        }
        if (!agree)
        {
            fprintf(stderr, "paragraph %zu: %zu to %zu found (%d), %zu to %zu read\n", i,
                    proof.paragraph_start, proof.paragraph_end, (int)r, e->position[0],
                    e->position[1]);
        }
        *asked += r == LITRYN_OK;
    }
    litryn_deallocate(allocator, ends, size, _Alignof(read_ends));
    return agree;
}
