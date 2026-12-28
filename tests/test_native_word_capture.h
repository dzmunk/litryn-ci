#ifndef LITRYN_TEST_NATIVE_WORD_CAPTURE_H
#define LITRYN_TEST_NATIVE_WORD_CAPTURE_H
#include "forward_rows.h"
#include "test_inspection_read.h"
#include "test_native_highlight.h"
#include "text_bytes.h"
#include "unicode_word.h"
#include <inttypes.h>

/* Independent fixture vocabulary: ASCII spaces and LF separate words. Comma and bang
 * are individual tokens. All other scalars in these fixtures (Hebrew and a
 * decomposed accent included) belong to a word. This is deliberately not the
 * production Unicode classifier. Full UAX conformance has its own corpus. */
static unsigned capture_word_edge(const unsigned char *text, size_t length, size_t at)
{
    unsigned edge = 0;
    for (size_t i = 0; i < length;)
    {
        if (text[i] == ' ' || text[i] == '\n')
        {
            ++i;
            continue;
        }
        size_t first = i++;
        if (text[first] != ',' && text[first] != '!')
            while (i < length && text[i] != ' ' && text[i] != '\n' && text[i] != ',' &&
                   text[i] != '!')
                ++i;
        if (at == first)
            edge |= LITRYN_NATIVE_WORD_START;
        if (at == i)
            edge |= LITRYN_NATIVE_WORD_END;
    }
    return edge;
}

/* Scan actual accessible cluster edges; never read the retained word index or
 * its annotations to choose the expected destination. */
static litryn_native_edit_hit capture_word_expected(const litryn_native_edit *index, size_t count,
                                                    const litryn_evaluated_snapshot *s,
                                                    const litryn_forward_targets *targets,
                                                    litryn_native_edit_stop from, bool forward)
{
    litryn_native_edit_hit answer = {0};
    const litryn_forward_target held = litryn_forward_target_at(targets, NULL, from.target);
    const litryn_forward_target *t = &held;
    if (t->kind != LITRYN_FORWARD_TARGET_TEXT)
        return answer;
    size_t best = forward ? SIZE_MAX : 0;
    bool preferred = false;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_native_edit_cell cell = test_cell(index, i);
        const litryn_native_edit_cell *c = &cell;
        if (c->target != from.target || c->suppressed || c->kind != LITRYN_NATIVE_EDIT_TEXT_CLUSTER)
            continue;
        for (unsigned end = 0; end < 2; ++end)
        {
            size_t logical = c->start + (end ? c->length : 0);
            unsigned flags = capture_word_edge(text_at(&s->records, t->logical_start),
                                               t->logical_length, logical - t->logical_start);
            if (!(flags & (forward ? LITRYN_NATIVE_WORD_END : LITRYN_NATIVE_WORD_START)) ||
                (forward ? logical <= from.logical : logical >= from.logical))
                continue;
            bool better = answer.outcome == LITRYN_NATIVE_EDIT_NONE ||
                          (forward ? logical < best : logical > best);
            if (!better && logical != best)
                continue;
            bool exact = (end != 0) == forward;
            bool right = (end != 0) != c->rtl;
            litryn_native_edit_stop candidate = {c->target,
                                                 c->page,
                                                 c->line,
                                                 c->cluster,
                                                 logical,
                                                 2 * i + right,
                                                 right ? c->right : c->left,
                                                 c->top,
                                                 c->bottom,
                                                 end != 0};
            if (better || (exact && !preferred))
            {
                answer.outcome = LITRYN_NATIVE_EDIT_CARET;
                answer.stop = candidate;
                best = logical;
                preferred = exact;
            }
            else if ((!preferred || exact) &&
                     (candidate.page != answer.stop.page || candidate.line != answer.stop.line ||
                      candidate.x != answer.stop.x || candidate.after != answer.stop.after))
                answer.outcome = LITRYN_NATIVE_EDIT_AMBIGUOUS;
        }
    }
    return answer;
}

/* Where the move goes with no word edge left in the stop's own text, from the text's paragraphs
 * and bytes alone: the logical offset of the next word's edge in the paragraph's other texts, else
 * of the paragraph's edge, else of the place beyond it (`*beyond`): the next one's start, or the
 * start of the last word before. Objects, empty lines and another group's text are not modelled:
 * false. */
static bool capture_word_beyond(const litryn_native_edit *index, size_t count,
                                const litryn_evaluated_snapshot *s,
                                const litryn_forward_targets *targets, litryn_native_edit_stop from,
                                bool forward, size_t *logical, bool *beyond)
{
    const litryn_native_edit_cell own = test_cell(index, from.id / 2);
    *beyond = false;
    size_t p = 0;
    while (p < s->paragraph_count &&
           (own.start < litryn_text_paragraph_get(&s->records, p).logical_start ||
            own.start - litryn_text_paragraph_get(&s->records, p).logical_start >=
                litryn_text_paragraph_get(&s->records, p).logical_length))
        ++p;
    for (size_t at = from.logical; p < s->paragraph_count; at = SIZE_MAX)
    {
        const size_t start = litryn_text_paragraph_get(&s->records, p).logical_start;
        const size_t end = start + litryn_text_paragraph_get(&s->records, p).logical_length;
        size_t best = SIZE_MAX, edge = SIZE_MAX;
        if (!litryn_text_paragraph_get(&s->records, p).logical_length)
            return false;
        for (size_t i = 0; i < count; ++i)
        {
            const litryn_native_edit_cell c = test_cell(index, i);
            if (c.start < start || c.start >= end)
                continue;
            if (c.navigation_group != own.navigation_group)
                return false;
            const litryn_forward_target held = litryn_forward_target_at(targets, NULL, c.target);
            const litryn_forward_target *t = &held;
            if (t->kind != LITRYN_FORWARD_TARGET_TEXT || c.kind != LITRYN_NATIVE_EDIT_TEXT_CLUSTER)
                return false;
            if (c.suppressed || c.length == 0)
                continue;
            const size_t place = c.start + (forward ? c.length : 0);
            if (edge == SIZE_MAX || (forward ? place > edge : place < edge))
                edge = place;
            if ((at == SIZE_MAX || (forward ? place > at : place < at)) &&
                (capture_word_edge(text_at(&s->records, t->logical_start), t->logical_length,
                                   place - t->logical_start) &
                 (forward ? LITRYN_NATIVE_WORD_END : LITRYN_NATIVE_WORD_START)) &&
                (best == SIZE_MAX || (forward ? place < best : place > best)))
                best = place;
        }
        if (edge == SIZE_MAX)
            return false;
        if (*beyond && forward)
        {
            *logical = start;
            return true;
        }
        if (best != SIZE_MAX || at == SIZE_MAX || at != edge)
        {
            *logical = best != SIZE_MAX ? best : edge;
            return true;
        }
        if (forward ? p + 1 == s->paragraph_count : p == 0)
            return false;
        *beyond = true;
        p = forward ? p + 1 : p - 1;
    }
    return false;
}

/* The word a text cell's double click selects, by the fixture vocabulary: from the last cell edge
 * of its target at or before its start holding a word edge (or the target's first text) to the
 * first at or after its end. Checks the native answer's logical ends; a sentence or paragraph
 * answer brackets the cell. */
static bool capture_unit_checks(const litryn_native_edit *index, size_t count,
                                const litryn_evaluated_snapshot *s,
                                const litryn_forward_targets *targets,
                                litryn_inspection_identity id, size_t cell)
{
    const litryn_native_edit_cell own = test_cell(index, cell);
    if (own.suppressed || own.continuation || own.kind != LITRYN_NATIVE_EDIT_TEXT_CLUSTER)
        return true;
    const litryn_forward_target held = litryn_forward_target_at(targets, NULL, own.target);
    const litryn_forward_target *t = &held;
    size_t low = SIZE_MAX;
    size_t high = 0;
    size_t start = 0;
    size_t end = SIZE_MAX;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_native_edit_cell c = test_cell(index, i);
        if (c.target != own.target || c.suppressed || c.continuation ||
            c.kind != LITRYN_NATIVE_EDIT_TEXT_CLUSTER)
            continue;
        low = c.start < low ? c.start : low;
        high = c.start + c.length > high ? c.start + c.length : high;
        for (unsigned e = 0; e < 2; ++e)
        {
            const size_t at = c.start + (e ? c.length : 0);
            if (!capture_word_edge(text_at(&s->records, t->logical_start), t->logical_length,
                                   at - t->logical_start))
                continue;
            if (at <= own.start && at > start)
                start = at;
            if (at >= own.start + own.length && at < end)
                end = at;
        }
    }
    start = start < low ? low : start;
    end = end > high ? high : end;
    litryn_native_edit_hit a;
    litryn_native_edit_hit b;
    const size_t stop = 2 * cell + (litryn_native_edit_has_stop(&own, false) ? 0 : 1);
    if (!litryn_native_edit_has_stop(&own, stop % 2 != 0))
        return true;
    CHECK(litryn_native_edit_unit_range(index, id, stop, LITRYN_NATIVE_EDIT_UNIT_WORD, &a, &b) ==
          LITRYN_OK);
    if (a.outcome != LITRYN_NATIVE_EDIT_CARET)
    {
        fprintf(stderr, "word unit of cell %zu (%zu+%u): none\n", cell, own.start, own.length);
        return false;
    }
    CHECK(b.outcome == LITRYN_NATIVE_EDIT_CARET && a.stop.logical == start &&
          b.stop.logical == end);
    /* Its paragraph's text cells, and that text's sentence boundaries (the classifier has its
     * own conformance corpus): a sentence runs from the last cell start at or before the cell's
     * on a boundary (or the paragraph's first) to the first cell end at or after its end on one
     * (or the paragraph's last). */
    litryn_text_paragraph g_at = {0};
    for (size_t i = 0; i < s->paragraph_count; ++i)
    {
        const litryn_text_paragraph p = litryn_text_paragraph_get(&s->records, i);
        if (p.logical_start <= own.start &&
            own.start + own.length <= p.logical_start + p.logical_length)
            g_at = p;
    }
    const litryn_text_paragraph *g = &g_at;
    CHECK(g->record);
    static unsigned char edges[4097];
    if (g->logical_length >= sizeof(edges))
        return true;
    memset(edges, 0, g->logical_length + 1);
    litryn_unicode_word_work work;
    if (litryn_unicode_sentence_classify(text_at(&s->records, g->logical_start), g->logical_length,
                                         edges, sizeof(edges), SIZE_MAX, SIZE_MAX,
                                         &work) != LITRYN_OK)
        return true;
    low = SIZE_MAX;
    high = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_native_edit_cell c = test_cell(index, i);
        if (c.suppressed || c.continuation || c.kind != LITRYN_NATIVE_EDIT_TEXT_CLUSTER ||
            c.start < g->logical_start || c.start + c.length > g->logical_start + g->logical_length)
            continue;
        low = c.start < low ? c.start : low;
        high = c.start + c.length > high ? c.start + c.length : high;
    }
    start = low;
    end = high;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_native_edit_cell c = test_cell(index, i);
        if (c.suppressed || c.continuation || c.kind != LITRYN_NATIVE_EDIT_TEXT_CLUSTER ||
            c.start < g->logical_start || c.start + c.length > g->logical_start + g->logical_length)
            continue;
        if (c.start <= own.start && c.start > start && !c.joined_before &&
            (edges[c.start - g->logical_start] & LITRYN_SENTENCE_BOUNDARY))
            start = c.start;
        /* LF occupies a suppressed bridge before the next line.
         * A boundary after it ends here, at the preceding visible cell. */
        const size_t after = c.start + c.length - g->logical_start;
        const size_t boundary =
            after < g->logical_length && text_at(&s->records, g->logical_start)[after] == '\n'
                ? after + 1
                : after;
        if (c.start + c.length >= own.start + own.length && c.start + c.length < end &&
            !c.joined_after && (edges[boundary] & LITRYN_SENTENCE_BOUNDARY))
            end = c.start + c.length;
    }
    CHECK(litryn_native_edit_unit_range(index, id, stop, LITRYN_NATIVE_EDIT_UNIT_SENTENCE, &a,
                                        &b) == LITRYN_OK);
    CHECK(a.outcome == LITRYN_NATIVE_EDIT_CARET && b.outcome == LITRYN_NATIVE_EDIT_CARET &&
          a.stop.logical == start && b.stop.logical == end);
    CHECK(litryn_native_edit_unit_range(index, id, stop, LITRYN_NATIVE_EDIT_UNIT_PARAGRAPH, &a,
                                        &b) == LITRYN_OK);
    CHECK(a.outcome == LITRYN_NATIVE_EDIT_CARET && b.outcome == LITRYN_NATIVE_EDIT_CARET &&
          a.stop.logical == low && b.stop.logical == high);
    /* Ctrl+Up from inside its paragraph is the paragraph's start; Ctrl+Down the next one's. */
    CHECK(litryn_native_edit_paragraph_step(index, id, stop, false, &a) == LITRYN_OK);
    CHECK(a.outcome != LITRYN_NATIVE_EDIT_CARET || a.stop.logical <= low ||
          (a.stop.logical == low));
    if (own.start != low)
        CHECK(a.outcome == LITRYN_NATIVE_EDIT_CARET && a.stop.logical == low);
    CHECK(litryn_native_edit_paragraph_step(index, id, stop, true, &b) == LITRYN_OK);
    CHECK(b.outcome != LITRYN_NATIVE_EDIT_CARET || b.stop.logical >= high);
    return true;
}

static const litryn_native_edit_limits capture_word_limits = {
    10000, 400000, 200000, 64000000, 2000000, 64000000, 10000, 10000, 10000, false, false};

static bool capture_word_retry(const litryn_native_presentation *frame, const fixture *f)
{
    test_allocator_state memory = {0};
    litryn_native_edit_capture baseline = {0};
    CHECK(litryn_native_edit_capture_create(test_allocator_make(&memory), (litryn_record_store){0},
                                            frame->frame, frame->inspection, &frame->edits, NULL,
                                            f->authored, NULL, capture_word_limits,
                                            &baseline) == LITRYN_OK);
    size_t sites = memory.attempts;
    size_t live = memory.live_count;
    for (size_t fail = 1; fail <= sites; ++fail)
    {
        memory.fail_on_attempt = memory.attempts + fail;
        litryn_native_edit_capture candidate = baseline;
        CHECK(litryn_native_edit_capture_create(
                  test_allocator_make(&memory), (litryn_record_store){0}, frame->frame,
                  frame->inspection, &frame->edits, NULL, f->authored, NULL, capture_word_limits,
                  &candidate) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(!memcmp(&candidate, &baseline, sizeof(candidate)) && memory.live_count == live);
        memory.fail_on_attempt = 0;
        CHECK(litryn_native_edit_capture_create(
                  test_allocator_make(&memory), (litryn_record_store){0}, frame->frame,
                  frame->inspection, &frame->edits, NULL, f->authored, NULL, capture_word_limits,
                  &candidate) == LITRYN_OK);
        CHECK(candidate.word_bytes == baseline.word_bytes && candidate.visits == baseline.visits);
        litryn_native_edit_capture_destroy(&candidate);
        CHECK(memory.live_count == live && !memory.metadata_error);
    }
    /* Admission includes temporary capture overlap and conservative Unicode
     * reservation, not merely retained query storage or actual visited work. */
    size_t thresholds[2];
    for (unsigned axis = 0; axis < 2; ++axis)
    {
        size_t lo = 1;
        size_t hi =
            axis ? capture_word_limits.construction_visits : capture_word_limits.storage_bytes;
        while (lo < hi)
        {
            size_t mid = lo + (hi - lo) / 2;
            litryn_native_edit_limits limits = capture_word_limits;
            if (axis)
                limits.construction_visits = mid;
            else
                limits.storage_bytes = mid;
            litryn_native_edit_capture candidate = baseline;
            litryn_result result = litryn_native_edit_capture_create(
                test_allocator_make(&memory), (litryn_record_store){0}, frame->frame,
                frame->inspection, &frame->edits, NULL, f->authored, NULL, limits, &candidate);
            CHECK(result == LITRYN_OK || result == LITRYN_ERROR_LIMIT);
            if (result == LITRYN_OK)
            {
                litryn_native_edit_capture_destroy(&candidate);
                hi = mid;
            }
            else
            {
                CHECK(!memcmp(&candidate, &baseline, sizeof(candidate)));
                lo = mid + 1;
            }
            CHECK(memory.live_count == live);
        }
        thresholds[axis] = lo;
        for (unsigned delta = 0; delta < 3; ++delta)
        {
            litryn_native_edit_limits limits = capture_word_limits;
            if (axis)
                limits.construction_visits = lo - 1 + delta;
            else
                limits.storage_bytes = lo - 1 + delta;
            litryn_native_edit_capture candidate = baseline;
            litryn_result result = litryn_native_edit_capture_create(
                test_allocator_make(&memory), (litryn_record_store){0}, frame->frame,
                frame->inspection, &frame->edits, NULL, f->authored, NULL, limits, &candidate);
            CHECK(result == (delta ? LITRYN_OK : LITRYN_ERROR_LIMIT));
            if (delta)
                litryn_native_edit_capture_destroy(&candidate);
            else
                CHECK(!memcmp(&candidate, &baseline, sizeof(candidate)));
            CHECK(memory.live_count == live);
        }
    }
    /* A damaged extent loses only its own word edges. Ordinary stops and other
     * targets' edges stand. These private copies never go to a source planner. */
    const size_t targets = litryn_forward_target_count(&frame->edits);
    if (targets)
    {
        litryn_native_edit_view original;
        CHECK(litryn_native_edit_get(baseline.geometry, &original) == LITRYN_OK);
        /* Damage just the first target where its row holds it. */
        litryn_driver_place at = {0};
        CHECK(
            litryn_driver_place_of(frame->edits.rows.sequence, &at, LITRYN_FORWARD_ROW_TARGETS, 0));
        const litryn_forward_row *const row = at.record;
        litryn_forward_target *const target = (litryn_forward_target *)(uintptr_t)row->targets;
        const litryn_forward_target sound = *target;
        for (unsigned mode = 0; mode < 3; ++mode)
        {
            if (mode == 0)
            {
                target->logical_length = 0;
            }
            else if (mode == 1)
            {
                ++target->logical_length; /* incomplete coverage */
            }
            else
            {
                target->logical_start = SIZE_MAX; /* invalid bounded interval */
            }
            litryn_native_edit_capture candidate = {0};
            CHECK(litryn_native_edit_capture_create(
                      test_allocator_make(&memory), (litryn_record_store){0}, frame->frame,
                      frame->inspection, &frame->edits, NULL, f->authored, NULL,
                      capture_word_limits, &candidate) == LITRYN_OK);
            *target = sound;
            litryn_native_edit_view edited;
            CHECK(litryn_native_edit_get(candidate.geometry, &edited) == LITRYN_OK &&
                  edited.count == original.count);
            bool other = false;
            for (size_t i = 0; i < original.count; ++i)
            {
                const litryn_native_edit_cell was = test_cell(baseline.geometry, i);
                const litryn_native_edit_cell now = test_cell(candidate.geometry, i);
                CHECK(now.target == was.target);
                if (!now.target)
                {
                    CHECK(!now.logical_before_word && !now.logical_after_word);
                }
                else
                {
                    CHECK(now.logical_before_word == was.logical_before_word &&
                          now.logical_after_word == was.logical_after_word);
                    other |= now.logical_before_word || now.logical_after_word;
                }
            }
            CHECK(targets == 1 ? !litryn_native_edit_word_records(candidate.geometry) : other);
            CHECK(candidate.stop_count == baseline.stop_count &&
                  test_sources_equal(&candidate, &baseline, candidate.stop_count));
            litryn_native_edit_capture_destroy(&candidate);
            CHECK(memory.live_count == live);
        }
    }
    printf("word capture allocation failure/retry sites=%zu (includes all three temporary "
           "allocations); "
           "storage admission=%zu construction admission=%zu actual visits=%zu\n",
           sites, thresholds[0], thresholds[1], baseline.visits);
    litryn_native_edit_capture_destroy(&baseline);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

/* Without inspection records the suppressed clusters and paragraph
 * carets remain, but no accessible word stops. */
static bool capture_without_records(const litryn_native_presentation *frame, const fixture *f)
{
    test_allocator_state memory = {0};
    litryn_inspection_view d;
    litryn_inspection_work work;
    CHECK(litryn_native_inspection_get(frame->inspection, &d, &work) == LITRYN_OK);
    const litryn_inspection_descriptors none = test_descriptors_without_records(&d);
    litryn_native_inspection *empty = NULL;
    CHECK(
        litryn_native_inspection_create(test_allocator_make(&memory), &none,
                                        (litryn_inspection_limits){2000000, 96000000, 1000, 2000000,
                                                                   1000, 200000, false, false, 0},
                                        &empty) == LITRYN_OK);
    litryn_native_edit_capture capture = {0};
    CHECK(litryn_native_edit_capture_create(test_allocator_make(&memory), (litryn_record_store){0},
                                            frame->frame, empty, &frame->edits, NULL, f->authored,
                                            NULL, capture_word_limits, &capture) == LITRYN_OK);
    litryn_native_edit_view cells, original;
    CHECK(litryn_native_edit_get(frame->interaction.geometry, &original) == LITRYN_OK &&
          litryn_forward_target_count(&frame->edits));
    CHECK(litryn_native_edit_get(capture.geometry, &cells) == LITRYN_OK &&
          !litryn_native_edit_word_records(capture.geometry));
    size_t expected = 0;
    for (size_t i = 0; i < original.count; ++i)
    {
        const litryn_native_edit_cell was = test_cell(frame->interaction.geometry, i);
        /* A line-feed bridge belongs to the following accessible cell.
         * Without its inspection region, neither one is captured. */
        if ((was.suppressed && was.kind != LITRYN_NATIVE_EDIT_SOURCE_BREAK) ||
            was.kind == LITRYN_NATIVE_EDIT_BLANK_PARAGRAPH)
        {
            CHECK(expected < cells.count);
            const litryn_native_edit_cell now = test_cell(capture.geometry, expected++);
            CHECK(now.kind == was.kind && now.suppressed == was.suppressed &&
                  now.target == was.target && now.start == was.start && !now.logical_before_word &&
                  !now.logical_after_word);
        }
    }
    CHECK(cells.count == expected && (expected || (!capture.word_bytes && !capture.word_visits)));
    litryn_native_edit_capture_destroy(&capture);
    litryn_native_inspection_destroy(empty);
    CHECK(!memory.live_count && !memory.metadata_error);
    printf("word capture without inspection records cells=%zu; no accessible word stops\n",
           expected);
    return true;
}

/* Native answer transport for detached paper-local range/movement parity, with the highlight of
 * one range in sixteen. Expected physical ordering/range membership remains covered by independent
 * descriptor oracles; this compares identical real-frame queries in two modules. */
static bool page_query_answers(const litryn_native_edit *owner,
                               const litryn_native_inspection *inspection, const char *path)
{
    char filename[2048];
    int n = snprintf(filename, sizeof(filename), "%s.geometry", path);
    CHECK(n > 0 && (size_t)n < sizeof(filename));
    FILE *file = fopen(filename, "w");
    CHECK(file);
    litryn_native_edit_view d;
    CHECK(litryn_native_edit_get(owner, &d) == LITRYN_OK && d.count <= 128);
    for (size_t i = 0; i < d.count; ++i)
    {
        const litryn_native_edit_cell c = test_cell(owner, i);
        const litryn_page_box *p = &d.page_boxes[c.page];
        const litryn_i64 xs[] = {0,
                                 p->body_left / 2,
                                 c.left,
                                 c.left + (c.right - c.left) / 2,
                                 c.right,
                                 p->body_right + (p->paper_width - p->body_right) / 2,
                                 p->paper_width};
        litryn_i64 y = c.top + (c.bottom - c.top) / 2;
        for (size_t j = 0; j < sizeof(xs) / sizeof(*xs); ++j)
        {
            size_t scratch[256];
            size_t components[256];
            litryn_inspection_hit hit;
            CHECK(litryn_native_inspection_hit(inspection, d.identity, c.page, xs[j], y,
                                               (litryn_inspection_scratch){scratch, 256},
                                               components, 256, &hit) == LITRYN_OK);
            litryn_native_edit_hit caret = {0};
            if (hit.edit_state == LITRYN_INSPECTION_EDIT_TARGET)
            {
                CHECK(litryn_native_edit_frame_point(owner, d.identity, hit.edit_target, SIZE_MAX,
                                                     c.page, xs[j], y, &caret) == LITRYN_OK);
            }
            if (j < 2 || j > 4)
            {
                CHECK(caret.outcome == LITRYN_NATIVE_EDIT_NONE);
            }
            CHECK(fprintf(file, "P %zu %" PRId64 " %" PRId64 " %u %zu %zu\n", (size_t)c.page, xs[j],
                          y, (unsigned)caret.outcome, caret.stop.id,
                          hit.visits + caret.visits) > 0);
        }
    }
    for (size_t a = 0; a < 2 * d.count; ++a)
    {
        litryn_native_edit_stop stop;
        if (litryn_native_edit_stop_get(owner, d.identity, a, &stop) != LITRYN_OK)
        {
            continue;
        }
        for (unsigned direction = 0; direction < 4; ++direction)
        {
            litryn_native_edit_hit hit;
            CHECK(litryn_native_edit_move(owner, d.identity, a,
                                          (litryn_native_edit_direction)direction, stop.x,
                                          &hit) == LITRYN_OK);
            CHECK(fprintf(file, "M %zu %u %" PRId64 " %u %zu %zu\n", a, direction, stop.x,
                          (unsigned)hit.outcome, hit.stop.id, hit.visits) > 0);
        }
        for (size_t b = 0; b < 2 * d.count; ++b)
        {
            size_t work = 0;
            const litryn_result status =
                litryn_native_edit_range_stands(owner, d.identity, a, b, &work);
            CHECK(fprintf(file, "R %zu %zu %u %zu", a, b, (unsigned)status, work) > 0);
            CHECK(status != LITRYN_OK || (a + b) % 16 ||
                  test_highlight_write(file, owner, d.identity, a, b));
            CHECK(fputc('\n', file) != EOF);
        }
    }
    CHECK(fclose(file) == 0);
    return true;
}

/* Only the second line of a two-line target is taken. Its leading
 * line-feed bridge lies before the edges of its first word. Reading
 * the first line alone can never recover those missing edges. */
static bool partial_word_line(litryn_allocator a, const litryn_native_presentation *frame,
                              const fixture *f, litryn_inspection_reuse reuse, litryn_line_move *m)
{
    CHECK(litryn_forward_target_count(&frame->edits) == 1);
    litryn_driver_place at = {0};
    CHECK(litryn_driver_place_of(frame->edits.rows.sequence, &at, LITRYN_FORWARD_ROW_TARGETS, 0));
    const litryn_forward_row *const row = at.record;
    litryn_forward_target *const target = (litryn_forward_target *)(uintptr_t)row->targets;
    const litryn_forward_target sound = *target;
    litryn_native_edit_capture captures[3] = {0};
    for (size_t k = 0; k < 3; ++k)
    {
        if (!k)
        {
            CHECK(target->logical_length > 1);
            --target->logical_length; /* Its last mapping now exceeds the extent. */
        }
        if (k == 1)
            reuse.interaction = &captures[0];
        if (k == 2)
        {
            reuse.interaction = &frame->interaction;
            ++m->move.by[LITRYN_MOVE_GROUP];
        }
        litryn_native_edit_capture *const got = captures + k;
        CHECK(litryn_native_edit_capture_create(a, (litryn_record_store){a, NULL}, frame->frame,
                                                frame->inspection, &frame->edits, NULL, f->authored,
                                                &reuse, capture_word_limits, got) == LITRYN_OK);
        *target = sound;
        CHECK(got->lines_passed == 1 && got->read_cells &&
              got->stop_count == frame->interaction.stop_count &&
              test_sources_equal(got, &frame->interaction, got->stop_count));
        bool before = false;
        for (size_t i = 0; i < got->stop_count / 2; ++i)
        {
            const litryn_native_edit_cell was = test_cell(frame->interaction.geometry, i);
            const litryn_native_edit_cell now = test_cell(got->geometry, i);
            before |= was.line == 1 && (was.logical_before_word || was.logical_after_word);
            CHECK(now.navigation_group == was.navigation_group);
            CHECK(now.logical_before_word ==
                      (k ? was.logical_before_word : LITRYN_NATIVE_WORD_NONE) &&
                  now.logical_after_word == (k ? was.logical_after_word : LITRYN_NATIVE_WORD_NONE));
        }
        CHECK(before);
    }
    for (size_t i = 3; i > 0; --i)
        litryn_native_edit_capture_destroy(captures + i - 1);
    return true;
}

/* A line shown by a forwarded input needs both the component number of its
 * regions and the target number of its stops. Prove each requirement on
 * the first line of this capture. */
static bool moved_line_numbers(litryn_allocator a, const litryn_native_presentation *frame,
                               const fixture *f, const litryn_text_display_view *paint)
{
    const litryn_text_display *display = litryn_render_frame_display(frame->frame);
    const litryn_glyph_geometry_page page = litryn_text_display_page_at(paint, 0);
    CHECK(page.line_count && !page.first_line);
    const litryn_page_run unknown = {.end = 1};
    CHECK(!litryn_page_run_move(&unknown, paint, 0, 0));
    litryn_page_moves moves = {0};
    CHECK(litryn_vector_init(&moves.alone, a, sizeof(litryn_lone_page),
                             _Alignof(litryn_lone_page)) == LITRYN_OK &&
          litryn_vector_init(&moves.lines, a, sizeof(litryn_line_move),
                             _Alignof(litryn_line_move)) == LITRYN_OK);
    for (size_t p = 0; p < paint->exact_pages; ++p)
    {
        const litryn_glyph_geometry_page on = litryn_text_display_page_at(paint, p);
        if (!on.line_count)
            continue;
        const litryn_lone_page from = {.page = p, .at = on.first_line};
        CHECK(moves.lines.length == on.first_line &&
              litryn_vector_append(&moves.alone, &from, 1) == LITRYN_OK);
        for (size_t i = 0; i < on.line_count; ++i)
        {
            const litryn_line_move m = {.from = moves.lines.length ? SIZE_MAX : 0,
                                        .segment = SIZE_MAX};
            CHECK(litryn_vector_append(&moves.lines, &m, 1) == LITRYN_OK);
        }
    }
    CHECK(moves.lines.length == paint->exact_lines);
    const litryn_inspection_reuse reuse = {.display = display,
                                           .previous_display = display,
                                           .moves = &moves,
                                           .inspection = frame->inspection,
                                           .interaction = &frame->interaction};
    const unsigned both = (1u << LITRYN_MOVES) - 1u;
    const unsigned known[] = {both, both ^ (1u << LITRYN_MOVE_TARGET),
                              both ^ (1u << LITRYN_MOVE_COMPONENT)};
    litryn_line_move *m = moves.lines.data;
    for (size_t i = 0; i < sizeof(known) / sizeof(*known); ++i)
    {
        m->move.known = known[i];
        m->segment = SIZE_MAX;
        litryn_vector built;
        size_t visits = 0;
        CHECK(litryn_inspection_lines_built(a, display, &reuse, &built, &visits) == LITRYN_OK &&
              (m->segment != SIZE_MAX) == (i == 0) &&
              built.length + (i == 0) == paint->exact_lines);
        litryn_vector_destroy(&built);
        litryn_native_edit_capture capture = {0};
        CHECK(litryn_native_edit_capture_create(
                  a, (litryn_record_store){a, NULL}, frame->frame, frame->inspection, &frame->edits,
                  NULL, f->authored, &reuse, capture_word_limits, &capture) == LITRYN_OK);
        CHECK(capture.lines_passed == (i != 1) &&
              capture.stop_count == frame->interaction.stop_count &&
              test_sources_equal(&capture, &frame->interaction, capture.stop_count));
        litryn_native_edit_capture_destroy(&capture);
    }
    if (paint->exact_lines > 1 && litryn_forward_target_count(&frame->edits) == 1)
    {
        m[0].from = SIZE_MAX;
        m[1].from = 1;
        m[1].move.known = both;
        CHECK(partial_word_line(a, frame, f, reuse, m + 1));
    }
    litryn_page_moves_destroy(&moves);
    return true;
}

/* Paper of `width` by `height` inches; the body is inset 0.25in on the right and
 * `left`/`top` quarter inches from the origin, with `bottom` quarters below it. */
static litryn_page_box word_page(litryn_i64 width, litryn_i64 height, litryn_i64 left,
                                 litryn_i64 top)
{
    const litryn_i64 quarter = LITRYN_LAYOUT_ONE_INCH / 4;
    return (litryn_page_box){.paper_width = width * LITRYN_LAYOUT_ONE_INCH,
                             .paper_height = height * LITRYN_LAYOUT_ONE_INCH,
                             .body_left = left * quarter,
                             .body_top = top * quarter,
                             .body_right = width * LITRYN_LAYOUT_ONE_INCH - quarter,
                             .body_bottom = height * LITRYN_LAYOUT_ONE_INCH - 3 * quarter,
                             .source_page = true};
}

static bool capture_word_frame_page(const char *body, const char *expression, size_t copies,
                                    size_t tails, unsigned font, bool sweep,
                                    const char *packet_path, const char *answers_path,
                                    const litryn_page_box *page)
{
    test_allocator_state fm = {0};
    test_allocator_state memory = {0};
    litryn_font_opentype *fonts = NULL;
    CHECK(open_fonts(&fm, &fonts, font));
    litryn_vector source;
    CHECK(litryn_vector_init(&source, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    char setup[1024];
    int n = snprintf(setup, sizeof(setup),
                     "\\style(basic,font-family:\"Tinos\")\n\\document(style:basic)\n"
                     "\\command(x, takes: blocks){ return %s }\n",
                     expression);
    CHECK(n > 0 && (size_t)n < sizeof(setup));
    CHECK(litryn_vector_append(&source, setup, (size_t)n) == LITRYN_OK);
    for (size_t i = 0; i < copies; ++i)
    {
        CHECK(litryn_vector_append(&source, "\n\\x{", 4) == LITRYN_OK);
        CHECK(litryn_vector_append(&source, body, strlen(body)) == LITRYN_OK);
        CHECK(litryn_vector_append(&source, "}\n", 2) == LITRYN_OK);
    }
    for (size_t i = 0; i < tails; ++i)
        CHECK(litryn_vector_append(&source, "\n\nUnrelated", 11) == LITRYN_OK);
    CHECK(litryn_vector_append(&source, "", 1) == LITRYN_OK);
    fixture f;
    CHECK(create(&f, source.data, 0));
    litryn_document_report document;
    CHECK(document_success(&f, &document));
    const litryn_live_native_policy policy = {.fonts = fonts,
                                              .hyphenation = TEST_HYPHENATION,
                                              .measure = LITRYN_LAYOUT_ONE_INCH,
                                              .page_extent = LITRYN_LAYOUT_ONE_INCH / 3,
                                              .page = page};
    const litryn_evaluated_limits limits = {4000000, 200000, 2000000, 10000, 64000000};
    litryn_native_presentation frame = {0};
    litryn_native_presentation readonly = {0};
    litryn_native_report report;
    CHECK(litryn_native_presentation_create(test_allocator_make(&memory), document.result, f.source,
                                            f.syntax, f.authored, 1, &policy, limits, 16000000,
                                            NULL, &frame, &report) == LITRYN_OK);
    CHECK(litryn_native_presentation_create(test_allocator_make(&memory), document.result, f.source,
                                            NULL, NULL, 1, &policy, limits, 16000000, NULL,
                                            &readonly, &report) == LITRYN_OK);
    litryn_text_display_view paint;
    litryn_text_display_view plain;
    litryn_evaluated_snapshot sem;
    litryn_native_edit_view d;
    CHECK(litryn_text_display_get(litryn_render_frame_display(frame.frame), &paint) == LITRYN_OK);
    CHECK(litryn_text_display_get(litryn_render_frame_display(readonly.frame), &plain) ==
          LITRYN_OK);
    CHECK(litryn_evaluated_get(litryn_render_frame_semantics(frame.frame), &sem) == LITRYN_OK);
    CHECK(litryn_native_edit_get(frame.interaction.geometry, &d) == LITRYN_OK);
    CHECK(paint.page_count == plain.page_count && paint.line_count == plain.line_count &&
          paint.cluster_count == plain.cluster_count && paint.draw_count == plain.draw_count);
    for (size_t i = 0; i < paint.draw_count; ++i)
        CHECK(litryn_text_display_draw_at(&paint, i).geometry.glyph ==
                  litryn_text_display_draw_at(&plain, i).geometry.glyph &&
              litryn_text_display_draw_at(&paint, i).geometry.inline_origin ==
                  litryn_text_display_draw_at(&plain, i).geometry.inline_origin &&
              litryn_text_display_draw_at(&paint, i).geometry.block_origin ==
                  litryn_text_display_draw_at(&plain, i).geometry.block_origin);
    for (size_t i = 0; i < paint.line_count; ++i)
        CHECK(litryn_text_display_line_placed(&paint, i)->baseline ==
                  litryn_text_display_line_placed(&plain, i)->baseline &&
              litryn_text_display_line_placed(&paint, i)->block_start ==
                  litryn_text_display_line_placed(&plain, i)->block_start &&
              litryn_text_display_line_placed(&paint, i)->block_end ==
                  litryn_text_display_line_placed(&plain, i)->block_end);
    FILE *answers = answers_path ? fopen(answers_path, "w") : NULL;
    CHECK(!answers_path || answers);
    size_t queries = 0;
    size_t crossed = 0; /* Moves past the stop's own text, checked by capture_word_beyond. */
    size_t max_visits = 0;
    size_t rtl = 0;
    size_t suppressed = 0;
    size_t attempts = memory.attempts;
    for (size_t i = 0; i < d.count; ++i)
    {
        const litryn_native_edit_cell c = test_cell(frame.interaction.geometry, i);
        const litryn_forward_target held = litryn_forward_target_at(&frame.edits, NULL, c.target);
        const litryn_forward_target *t = &held;
        rtl += c.rtl;
        suppressed += c.suppressed;
        if (d.count <= 128 || i == 0 || i == d.count / 2 || i == d.count - 1)
            CHECK(capture_unit_checks(frame.interaction.geometry, d.count, &sem, &frame.edits,
                                      d.identity, i));
        for (unsigned edge = 0; edge < 2; ++edge)
        {
            unsigned expected = 0;
            if (!c.suppressed && c.kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER)
                expected =
                    capture_word_edge(text_at(&sem.records, t->logical_start), t->logical_length,
                                      c.start + (edge ? c.length : 0) - t->logical_start);
            CHECK((unsigned)(edge ? c.logical_after_word : c.logical_before_word) == expected);
            litryn_native_edit_stop from;
            if (litryn_native_edit_stop_get(frame.interaction.geometry, d.identity, 2 * i + edge,
                                            &from) != LITRYN_OK)
                continue;
            /* All annotations are checked; sample queries in large frames so
             * the deliberately linear independent oracle stays inexpensive. */
            if (!answers && d.count > 128 && i != 0 && i != d.count / 2 && i != d.count - 1)
                continue;
            for (unsigned direction = 0; direction < 2; ++direction)
            {
                litryn_native_edit_hit expected_hit = capture_word_expected(
                    frame.interaction.geometry, d.count, &sem, &frame.edits, from, direction != 0);
                litryn_native_edit_hit hit;
                CHECK(litryn_native_edit_word_move(frame.interaction.geometry, d.identity, from.id,
                                                   (litryn_native_edit_word_direction)direction,
                                                   &hit) == LITRYN_OK);
                size_t logical;
                bool beyond;
                if (expected_hit.outcome == LITRYN_NATIVE_EDIT_NONE)
                {
                    if (capture_word_beyond(frame.interaction.geometry, d.count, &sem, &frame.edits,
                                            from, direction != 0, &logical, &beyond))
                    {
                        CHECK(hit.outcome == LITRYN_NATIVE_EDIT_CARET &&
                              hit.stop.logical == logical &&
                              (!beyond || hit.stop.target != from.target));
                        ++crossed;
                    }
                }
                else
                    CHECK(hit.outcome == expected_hit.outcome);
                if (hit.outcome == LITRYN_NATIVE_EDIT_CARET &&
                    expected_hit.outcome == LITRYN_NATIVE_EDIT_CARET)
                {
                    CHECK(hit.stop.logical == expected_hit.stop.logical &&
                          hit.stop.target == expected_hit.stop.target &&
                          hit.stop.page == expected_hit.stop.page &&
                          hit.stop.line == expected_hit.stop.line &&
                          hit.stop.x == expected_hit.stop.x &&
                          hit.stop.after == expected_hit.stop.after);
                    size_t visits;
                    CHECK(litryn_native_edit_range_stands(frame.interaction.geometry, d.identity,
                                                          from.id, hit.stop.id,
                                                          &visits) == LITRYN_OK);
                }
                if (hit.visits > max_visits)
                    max_visits = hit.visits;
                ++queries;
                if (answers)
                    CHECK(fprintf(answers, "%zu %u %u %zu %zu %zu %zu %" PRId64 " %zu %u %zu\n",
                                  from.id, direction, (unsigned)hit.outcome, hit.stop.id,
                                  hit.stop.target, hit.stop.page, hit.stop.line, hit.stop.x,
                                  hit.stop.logical, (unsigned)hit.stop.after, hit.visits) > 0);
            }
        }
    }
    CHECK(memory.attempts == attempts);
    CHECK(frame.interaction.word_visits <=
          100 * (frame.interaction.word_bytes + d.targets + 1) + 4 * d.count + sem.mapping_count);
    if (answers)
    {
        CHECK(fclose(answers) == 0);
    }
    if (page && answers_path)
    {
        CHECK(page_query_answers(frame.interaction.geometry, frame.inspection, answers_path));
    }
    if (packet_path)
    {
        litryn_vector packet;
        CHECK(litryn_native_inspection_encode(test_allocator_make(&memory), frame.inspection,
                                              frame.interaction.geometry, 16777216,
                                              &packet) == LITRYN_OK);
        FILE *file = fopen(packet_path, "wb");
        CHECK(file && fwrite(packet.data, 1, packet.length, file) == packet.length &&
              fclose(file) == 0);
        litryn_vector_destroy(&packet);
    }
    if (sweep && !page)
        CHECK(moved_line_numbers(test_allocator_make(&memory), &frame, &f, &paint));
    if (sweep)
        CHECK(capture_word_retry(&frame, &f));
    if (sweep || (suppressed && d.targets == 1))
        CHECK(capture_without_records(&frame, &f));
    size_t target_bytes = 0;
    for (size_t i = 0; i < litryn_forward_target_count(&frame.edits); ++i)
    {
        const litryn_forward_target held = litryn_forward_target_at(&frame.edits, NULL, i);
        const litryn_forward_target *t = &held;
        if (t->kind == LITRYN_FORWARD_TARGET_TEXT)
            target_bytes += t->logical_length;
    }
    printf("word real capture copies=%zu tails=%zu targets=%zu target_bytes=%zu byte_visits=%zu "
           "mappings=%zu cells=%zu "
           "rtl=%zu suppressed=%zu "
           "lines=%zu pages=%zu word_visits=%zu capture_visits=%zu retained=%zu word_index=%zu "
           "queries=%zu past_text=%zu max_query=%zu query_allocations=0\n",
           copies, tails, d.targets, target_bytes, frame.interaction.word_bytes, sem.mapping_count,
           d.count, rtl, suppressed, paint.line_count, paint.page_count,
           frame.interaction.word_visits, frame.interaction.visits, frame.interaction.storage_bytes,
           litryn_native_edit_word_storage(frame.interaction.geometry), queries, crossed,
           max_visits);
    litryn_native_presentation_destroy(&readonly);
    litryn_native_presentation_destroy(&frame);
    litryn_document_destroy(document.result);
    destroy(&f);
    litryn_vector_destroy(&source);
    litryn_font_opentype_destroy(fonts);
    CHECK(!memory.live_count && !memory.metadata_error && !fm.live_count && !fm.metadata_error);
    return true;
}

static bool capture_word_frame(const char *body, const char *expression, size_t copies,
                               size_t tails, unsigned font, bool sweep, const char *packet_path,
                               const char *answers_path)
{
    return capture_word_frame_page(body, expression, copies, tails, font, sweep, packet_path,
                                   answers_path, NULL);
}

static bool capture_word_frames(void)
{
    const litryn_page_box box = word_page(3, 2, 3, 2);
    const litryn_page_box *page = &box;
    const size_t page_targets[] = {1, 32, 512};
    for (size_t i = 0; i < 3; ++i)
    {
        const size_t n = page_targets[i];
        CHECK(capture_word_frame_page("alpha beta", "doc.forward(body)", n, 0, 0, false, NULL, NULL,
                                      page));
    }
    CHECK(capture_word_frame_page("", "doc.content({doc.text('prefix'),doc.forward(body)})", 1, 0,
                                  0, false, NULL, NULL, page));
    CHECK(capture_word_frame_page("alpha beta", "doc.forward(body)", 1, 1000, 0, false, NULL, NULL,
                                  page));

    CHECK(capture_word_frame("alpha beta", "doc.forward(body)", 1, 0, 0, true, NULL, NULL));
    CHECK(capture_word_frame("alpha\u2028beta", "doc.forward(body)", 1, 0, 0, true, NULL, NULL));
    CHECK(capture_word_frame("alpha", "doc.forward(body)", 2, 0, 0, true, NULL, NULL));
    /* Sentences and paragraphs: three blocks of sentences (the fixture's words end at a bang),
     * then paragraphs of others. */
    CHECK(capture_word_frame("One two! Three, four! Five six", "doc.forward(body)", 3, 2, 0, false,
                             NULL, NULL));
    const char *bodies[] = {"",
                            " ",
                            "alpha, beta!",
                            "fi é",
                            "אבג דהו",
                            "alpha אבג beta",
                            "alpha  \\strong{ } beta",
                            "alpha\n\n\\blankline()\n\nbeta",
                            "\\blankline()",
                            "alpha beta\n\nאבג דהו\n\nbeta, \\strong{alpha}\n\nalpha!"};
    for (size_t i = 0; i < sizeof(bodies) / sizeof(*bodies); ++i)
        CHECK(capture_word_frame(bodies[i], "doc.forward(body)", 1, 0, i == 3 ? 1u : 0u, false,
                                 NULL, NULL));
    CHECK(capture_word_frame("alpha", "doc.content({doc.text('x'),doc.forward(body)})", 1, 0, 0,
                             false, NULL, NULL));
    CHECK(capture_word_frame("i", "doc.content({doc.text('f'),doc.forward(body)})", 1, 0, 1, false,
                             NULL, NULL));
    CHECK(capture_word_frame("", "doc.content({doc.text('prefix'),doc.forward(body)})", 1, 0, 0,
                             false, NULL, NULL));
    CHECK(capture_word_frame("alpha", "doc.content({doc.forward(body),doc.forward(body)})", 1, 0, 0,
                             false, NULL, NULL));
    CHECK(capture_word_frame("alpha", "body", 1, 0, 0, false, NULL, NULL));
    for (size_t n = 1; n <= 512; n *= 8)
        CHECK(capture_word_frame("alpha beta", "doc.forward(body)", n, 0, 0, false, NULL, NULL));
    /* Hold authority-root count fixed while growing text/cells/word candidates.
     * Paragraphs of at most 64 words stay inside the bounded paragraph search. */
    char long_body[8192];
    for (size_t n = 1; n <= 1024; n *= 32)
    {
        size_t at = 0;
        for (size_t i = 0; i < n; ++i)
        {
            const char *word = !i ? "alpha" : i % 64 ? " alpha" : "\n\nalpha";
            memcpy(long_body + at, word, strlen(word));
            at += strlen(word);
        }
        long_body[at] = '\0';
        CHECK(capture_word_frame(long_body, "doc.forward(body)", 1, 0, 0, false, NULL, NULL));
    }
    for (size_t n = 100; n <= 1000; n *= 10)
        CHECK(capture_word_frame("alpha beta", "doc.forward(body)", 1, n, 0, false, NULL, NULL));
    return true;
}
#endif
