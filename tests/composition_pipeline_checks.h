#ifndef LITRYN_COMPOSITION_PIPELINE_CHECKS_H
#define LITRYN_COMPOSITION_PIPELINE_CHECKS_H
#include "composition_policy.h"
#include "forward_rows.h"
#include "item_moves.h"
#include "test_inspection_read.h"
#include "test_native_highlight.h"
#include "text_decorations.h"
#ifdef LITRYN_TEXT_OPTIMIZER
#include "paragraph_optimizer.h"
#include "paragraph_records.h"
#include "test_plan_source.h"

static bool frame_reuse_paint(const litryn_text_layout_request *input,
                              const litryn_text_display *expected)
{
    test_allocator_state memory = {0};
    const litryn_allocator allocator = test_allocator_make(&memory);
    litryn_text_layout_request q = *input;
    litryn_paragraph_reuse *reuse;
    CHECK(litryn_paragraph_reuse_create(allocator, &reuse) == LITRYN_OK);
    q.reuse = reuse;
    litryn_vector expected_svg;
    litryn_text_svg_work work;
    CHECK(litryn_text_svg_fragment_observe(allocator, expected, svg_limits(), &expected_svg, &work,
                                           NULL, NULL) == LITRYN_OK);
    for (unsigned warm = 0; warm < 2; ++warm)
    {
        litryn_text_layout_report r;
        CHECK(litryn_text_layout(allocator, &q, &r) == LITRYN_OK && r.display);
        CHECK(r.reuse_hits == warm && r.reuse_misses == !warm);
        if (warm)
            CHECK(!r.optimizer_edges);
        litryn_text_display_view view;
        CHECK(litryn_text_display_get(r.display, &view) == LITRYN_OK);
        litryn_vector svg;
        CHECK(litryn_text_svg_fragment_observe(allocator, r.display, svg_limits(), &svg, &work,
                                               NULL, NULL) == LITRYN_OK &&
              svg_metadata(&svg, &view) && svg.length == expected_svg.length &&
              !memcmp(svg.data, expected_svg.data, svg.length));
        litryn_vector_destroy(&svg);
        litryn_text_display_destroy(r.display);
    }
    litryn_vector_destroy(&expected_svg);
    litryn_paragraph_reuse_destroy(reuse);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

/* Whether two captures of one text have the same targets, groups and mappings' targets. */
static bool same_targets(const litryn_forward_targets *x, const litryn_forward_targets *y)
{
    const size_t count = litryn_forward_target_count(x);
    bool same = count == litryn_forward_target_count(y) && x->mapping_count == y->mapping_count &&
                litryn_forward_group_count(x) == litryn_forward_group_count(y);
    litryn_forward_cursor at[2] = {{0}, {0}};
    for (size_t i = 0; same && i < count; ++i)
    {
        const litryn_forward_target a = litryn_forward_target_at(x, &at[0], i);
        const litryn_forward_target b = litryn_forward_target_at(y, &at[1], i);
        same =
            a.authority == b.authority && a.logical_start == b.logical_start &&
            a.logical_length == b.logical_length &&
            litryn_authored_handle_equal(a.owner, b.owner) && a.kind == b.kind &&
            a.paragraph == b.paragraph && a.gap_position == b.gap_position &&
            a.marker_origin.source_entry == b.marker_origin.source_entry &&
            a.marker_origin.start == b.marker_origin.start &&
            a.marker_origin.length == b.marker_origin.length &&
            a.marker_origin.role == b.marker_origin.role &&
            a.marker_origin.occurrence == b.marker_origin.occurrence &&
            litryn_authored_handle_equal(a.scope, b.scope) && a.scoped == b.scoped &&
            a.forwarded == b.forwarded && a.noted == b.noted &&
            litryn_forward_target_group(x, &at[0], i) == litryn_forward_target_group(y, &at[1], i);
    }
    for (size_t i = 0; same && i < x->mapping_count; ++i)
    {
        same = litryn_forward_mapping_target(x, &at[0], i) ==
               litryn_forward_mapping_target(y, &at[1], i);
    }
    return same;
}

/* Backdating keeps an old row only if all its addresses, authority and grouping stand.
 * Positions in a second file stay in that file when the main text moves. */
static bool targets_at_another_place(void)
{
    const litryn_allocator a = litryn_allocator_system();
    const litryn_text_chunk chunk = {.mapping_count = 1};
    const litryn_text_entry entry = {.advance.source = 40};
    const litryn_text_cursor at = {
        .at = {.chunk = &chunk, .logical = 10, .base.source = 300}, .run = &entry, .end = 1};
    const litryn_forward_target targets[] = {{.owner = {2},
                                              .logical_start = 10,
                                              .kind = LITRYN_FORWARD_TARGET_EMPTY_STORY,
                                              .marker_origin.start = 308,
                                              .gap_position = 312},
                                             {.owner = {3},
                                              .logical_start = 12,
                                              .kind = LITRYN_FORWARD_TARGET_BLANKLINE,
                                              .marker_origin = {.source_entry = 1, .start = 18},
                                              .gap_position = SIZE_MAX},
                                             {.owner = {4},
                                              .authority = 7,
                                              .logical_start = 13,
                                              .kind = LITRYN_FORWARD_TARGET_GAP,
                                              .gap_position = 320,
                                              .forwarded = true}};
    const litryn_u32 map = 1;
    const litryn_forward_row *row = NULL;
    CHECK(litryn_forward_row_make(a, &at, 5, false, targets, 3, &map, &row) == LITRYN_OK);
    CHECK(row->next == 40 && row->targets[0].logical_start == 0 &&
          row->targets[0].marker_origin.start == 8 && row->targets[0].gap_position == 12 &&
          row->targets[1].logical_start == 2 && row->targets[1].marker_origin.start == 18 &&
          row->targets[1].gap_position == SIZE_MAX && row->targets[2].authority == 2 &&
          row->targets[2].logical_start == 3 && !row->targets[2].marker_origin.start &&
          row->targets[2].gap_position == 20 &&
          row->held ==
              (LITRYN_FORWARD_ROW_OF_TEXT | LITRYN_FORWARD_ROW_OF_INPUT | LITRYN_FORWARD_ROW_GAPS));
    const litryn_driver_stage stage = litryn_forward_row_stage(a, a, 1, true).stage;
    const litryn_driver_chunk kept = {.record = row};
    for (unsigned i = 0; i < 9; ++i)
    {
        litryn_forward_target changed[] = {row->targets[0], row->targets[1], row->targets[2]};
        litryn_u32 mapping = map;
        litryn_forward_row next = *row;
        next.targets = changed;
        next.mappings = &mapping;
        switch (i)
        {
            case 0:
                break;
            case 1:
                ++changed[0].marker_origin.start;
                break;
            case 2:
                ++changed[0].gap_position;
                break;
            case 3:
                ++changed[1].scope.index;
                break;
            case 4:
                changed[1].noted = true;
                break;
            case 5:
                mapping = LITRYN_FORWARD_ROW_NONE;
                break;
            case 6:
                next.in_note = true;
                break;
            case 7:
                ++changed[2].gap_position;
                break;
            case 8:
                ++next.next;
                break;
        }
        const litryn_driver_chunk made = {.record = &next};
        bool equal = i != 0;
        CHECK(stage.equal(stage.user, &made, &kept, &equal) == LITRYN_OK && equal == (i == 0));
    }
    litryn_forward_row_drop(row);
    /* The chunk closing a scope can follow the last paragraph of a note
     * or ordinary text. No target there takes its neighbour's note. */
    CHECK(litryn_forward_row_make(a, &at, 0, true, NULL, 0, NULL, &row) == LITRYN_OK);
    CHECK(!row->in_note && !row->mapping_count);
    litryn_forward_row_drop(row);
    CHECK(litryn_forward_row_make(a, &at, 0, true, targets, 2, &map, &row) == LITRYN_OK);
    CHECK(row->in_note);
    litryn_forward_row_drop(row);
    return true;
}

/* A capture takes the rows of the chunks its view took from the last one's, asking nothing of the
 * source, and none where nothing says that they last; with verify each is made again, and one that
 * differs refuses. */
static bool story_rows_taken(void)
{
    const litryn_allocator system = litryn_allocator_system();
    fixture f;
    CHECK(create(&f,
                 "\\story(s,through:[]){First paragraph of the story.\n"
                 "\n"
                 "\\blankline\n"
                 "\n"
                 "gamma \\emph{beta}\n\n"
                 "gamma \\strong{ }\\emph{beta}\n\n"
                 "gamma\\emph{ beta}\n\n"
                 "Third, longer than the first\\footnote{A note of its own.}.}",
                 1));
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(system, f.source, source_id, f.authored, NULL, NULL,
                                            &graph) == LITRYN_OK &&
          graph.result);
    litryn_document_request dq = document_request(&f);
    dq.document.publishing = graph.result;
    dq.document.story = 0;
    litryn_document_report document;
    CHECK(litryn_document_evaluate(system, &dq, &document) == LITRYN_OK && document.result);
    litryn_evaluated_report semantic;
    CHECK(
        litryn_document_preview(system, document.result, NULL, 919,
                                (litryn_evaluated_limits){4000000, 200000, 2000000, 1000, 64000000},
                                &semantic) == LITRYN_OK &&
        semantic.view);
    litryn_evaluated_snapshot view;
    CHECK(litryn_evaluated_get(semantic.view, &view) == LITRYN_OK);
    const litryn_forward_limits limits = {10000, 200000, 2000000, 64000000, 100000, 1000000, 10000};
    CHECK(targets_at_another_place());
    test_allocator_state store = {0};
    const litryn_allocator records = test_allocator_make(&store);
    litryn_visual_admission admission = {.kind = LITRYN_VISUAL_ADMIT_STORY,
                                         .publishing = graph.result,
                                         .story = 0,
                                         .records = records};
    litryn_forward_targets first;
    CHECK(litryn_visual_targets_create(system, semantic.view, f.source, f.syntax, f.authored,
                                       limits, admission, &first) == LITRYN_OK);
    const size_t rows = view.records.chunk_count;
    CHECK(litryn_forward_target_count(&first) >= 4 && first.blank_targets == 1 &&
          first.notes == 1 && !first.taken && first.work.made == rows);
    /* The same space at a wrap, given by one mapping and by two. The first mapping and
     * everything before it match. The unmatched source matters in either direction. */
    const litryn_text_paragraph one_space = litryn_text_paragraph_get(&view.records, 2);
    const litryn_text_paragraph two_spaces = litryn_text_paragraph_get(&view.records, 3);
    const litryn_text_paragraph end = litryn_text_paragraph_get(&view.records, 4);
    const size_t gap = sizeof("gamma ") - 1;
    CHECK(one_space.logical_length == sizeof("gamma beta") - 1 &&
          two_spaces.logical_length == one_space.logical_length &&
          end.logical_length == one_space.logical_length);
    for (unsigned direction = 0; direction < 2; ++direction)
    {
        const size_t a = direction ? one_space.logical_start : two_spaces.logical_start;
        const size_t b = direction ? two_spaces.logical_start : one_space.logical_start;
        litryn_item_walk current = {.view = &view, .targets = &first, .last = SIZE_MAX};
        litryn_item_walk previous = current;
        litryn_text_move move = {0};
        CHECK(litryn_items_moved(&current, a, gap - 1, &previous, b, &move));
        CHECK(!litryn_items_moved(&current, a, gap, &previous, b, &move));
        /* The same word, ending a target on only one side. */
        const size_t x = direction ? one_space.logical_start : end.logical_start;
        const size_t y = direction ? end.logical_start : one_space.logical_start;
        move = (litryn_text_move){0};
        CHECK(!litryn_items_moved(&current, x, gap - 1, &previous, y, &move));
    }
    /* The view again, nothing of it made anew. */
    const litryn_evaluated_taken all = {0};
    const litryn_visual_local local = {.previous = &first, .view = &view, .taken = &all};
    admission.local = &local;
    litryn_forward_targets second;
    CHECK(litryn_visual_targets_create(system, semantic.view, f.source, f.syntax, f.authored,
                                       limits, admission, &second) == LITRYN_OK);
    CHECK(second.taken == rows && !second.work.made && !second.planner_records && !second.visits &&
          same_targets(&second, &first));
    litryn_forward_targets_destroy(&second);
    /* One chunk of it made anew: that one's row, which says what the last one's did. */
    const size_t made = 1;
    const litryn_evaluated_taken one = {.made = &made, .made_count = 1};
    litryn_visual_local edited = local;
    edited.taken = &one;
    admission.local = &edited;
    CHECK(litryn_visual_targets_create(system, semantic.view, f.source, f.syntax, f.authored,
                                       limits, admission, &second) == LITRYN_OK);
    CHECK(second.taken == rows - 1 && !second.work.made && second.work.compared &&
          second.planner_records && same_targets(&second, &first));
    litryn_forward_targets_destroy(&second);
    admission.verify = true;
    CHECK(litryn_visual_targets_create(system, semantic.view, f.source, f.syntax, f.authored,
                                       limits, admission, &second) == LITRYN_OK);
    CHECK(second.taken == rows - 1 && second.planner_records && same_targets(&second, &first));
    litryn_forward_targets_destroy(&second);
    /* Made with another allocator, the rows may not last. */
    test_allocator_state memory = {0};
    admission.verify = false;
    admission.records = test_allocator_make(&memory);
    CHECK(litryn_visual_targets_create(system, semantic.view, f.source, f.syntax, f.authored,
                                       limits, admission, &second) == LITRYN_OK);
    CHECK(!second.taken && second.work.made == rows && same_targets(&second, &first));
    litryn_forward_targets_destroy(&second);
    CHECK(!memory.live_count && !memory.metadata_error);
    admission.records = records;
    /* A different capture can report the same paragraph count. It cannot
     * vouch for which of this text's rows were taken. */
    litryn_document_report another;
    CHECK(litryn_document_evaluate(system, &dq, &another) == LITRYN_OK && another.result);
    litryn_evaluated_report other;
    CHECK(
        litryn_document_preview(system, another.result, NULL, 920,
                                (litryn_evaluated_limits){4000000, 200000, 2000000, 1000, 64000000},
                                &other) == LITRYN_OK &&
        other.view);
    litryn_evaluated_snapshot v;
    CHECK(litryn_evaluated_get(other.view, &v) == LITRYN_OK && v.records.chunks != first.text &&
          v.records.chunk_count == rows);
    const litryn_visual_local misplaced = {.previous = &first, .view = &v, .taken = &all};
    admission.local = &misplaced;
    CHECK(litryn_visual_targets_create(system, semantic.view, f.source, f.syntax, f.authored,
                                       limits, admission, &second) == LITRYN_OK);
    CHECK(!second.taken && second.work.made == rows && same_targets(&second, &first));
    litryn_forward_targets_destroy(&second);
    litryn_evaluated_destroy(other.view);
    litryn_document_destroy(another.result);
    litryn_document_report_release(&another);
    /* A capture of forwarded inputs alone has no authority for the text's own words. */
    admission.local = &local;
    const litryn_visual_admission only = {
        .kind = LITRYN_VISUAL_ADMIT_FORWARDED, .local = &local, .records = records};
    CHECK(litryn_visual_targets_create(system, semantic.view, f.source, f.syntax, f.authored,
                                       limits, only, &second) == LITRYN_OK);
    CHECK(!second.taken && second.work.made == rows && !litryn_forward_target_count(&second));
    litryn_forward_targets_destroy(&second);
    /* The text's own words given by another kind of authority. */
    first.own.kind = LITRYN_VISUAL_MARGIN_TEXT;
    CHECK(litryn_visual_targets_create(system, semantic.view, f.source, f.syntax, f.authored,
                                       limits, admission, &second) == LITRYN_OK);
    CHECK(!second.taken && second.work.made == rows);
    litryn_forward_targets_destroy(&second);
    first.own.kind = LITRYN_VISUAL_DIRECT_STORY;
    /* A row that is not what its chunk gives. */
    litryn_driver_place at = {0};
    CHECK(litryn_driver_place_at(first.rows.sequence, &at, 0));
    const litryn_forward_row *const row = at.record;
    CHECK(row->target_count);
    ++((litryn_forward_target *)(uintptr_t)row->targets)->logical_length;
    CHECK(litryn_visual_targets_create(system, semantic.view, f.source, f.syntax, f.authored,
                                       limits, admission, &second) == LITRYN_OK);
    litryn_forward_targets_destroy(&second);
    admission.verify = true;
    CHECK(litryn_visual_targets_create(system, semantic.view, f.source, f.syntax, f.authored,
                                       limits, admission,
                                       &second) == LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_forward_targets_destroy(&first);
    CHECK(!store.live_count && !store.metadata_error);
    litryn_evaluated_destroy(semantic.view);
    litryn_document_destroy(document.result);
    litryn_document_report_release(&document);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    printf("PASS a text's rows of targets taken, verified\n");
    return true;
}

/* Each Text of a paragraph is sought beside the last one's: what a capture asks of the source for
 * one is the same however many the paragraph holds. */
static bool texts_sought_beside_the_last(void)
{
    static const char opener[] = "\\story(s,through:[]){";
    static const char words[] = "plain \\emph{word} ";
    const litryn_allocator system = litryn_allocator_system();
    size_t asked[2];
    for (size_t size = 0; size < 2; ++size)
    {
        const size_t count = size ? 1024 : 64;
        char *source = malloc(sizeof(opener) + count * (sizeof(words) - 1) + 1);
        CHECK(source);
        char *end = source + (sizeof(opener) - 1);
        memcpy(source, opener, sizeof(opener) - 1);
        for (size_t i = 0; i < count; ++i, end += sizeof(words) - 1)
        {
            memcpy(end, words, sizeof(words) - 1);
        }
        memcpy(end, "}", 2);
        fixture f;
        CHECK(create(&f, source, 1));
        free(source);
        litryn_publishing_report graph;
        CHECK(litryn_publishing_build_libraries(system, f.source, source_id, f.authored, NULL, NULL,
                                                &graph) == LITRYN_OK &&
              graph.result);
        litryn_document_request dq = document_request(&f);
        dq.document.publishing = graph.result;
        dq.document.story = 0;
        litryn_document_report document;
        CHECK(litryn_document_evaluate(system, &dq, &document) == LITRYN_OK && document.result);
        litryn_evaluated_report semantic;
        CHECK(litryn_document_preview(
                  system, document.result, NULL, 919,
                  (litryn_evaluated_limits){4000000, 200000, 2000000, 1000, 64000000},
                  &semantic) == LITRYN_OK &&
              semantic.view);
        const litryn_visual_admission admission = {
            .kind = LITRYN_VISUAL_ADMIT_STORY, .publishing = graph.result, .records = system};
        litryn_forward_targets targets;
        CHECK(litryn_visual_targets_create(
                  system, semantic.view, f.source, f.syntax, f.authored,
                  (litryn_forward_limits){10000, 200000, 2000000, 64000000, 100000, 1000000, 10000},
                  admission, &targets) == LITRYN_OK);
        CHECK(litryn_forward_target_count(&targets) >= 2 * count);
        asked[size] = targets.visits;
        litryn_forward_targets_destroy(&targets);
        litryn_evaluated_destroy(semantic.view);
        litryn_document_destroy(document.result);
        litryn_document_report_release(&document);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    printf("records asked for 128 and 2,048 Texts of a paragraph: %zu and %zu\n", asked[0],
           asked[1]);
    CHECK(asked[1] <= 16 * asked[0]);
    puts("PASS a Text is sought beside the last one, however many its paragraph holds");
    return true;
}

/* An input with nothing in it that is shown between other words has its target among the others of
 * the paragraph, in reading order: one for each "LR" of the text, whose place in the source is
 * between the next "{}" of the document, whose one note is its last, as a note's words are. */
static bool gaps_among_targets(void)
{
    static const char text[] =
        "\\command(pair, takes: inline){ return doc.content({doc.text('L'), doc.forward(body), "
        "doc.text('R')}) }\n"
        "\\command(kept, takes: inline){ return doc.forward(body) }\n"
        "\\command(bold, takes: inline){ return doc.strong{body=doc.forward(body)} }\n"
        "\\story(s,through:[]){Plain words.\n\n"
        "\\pair{} begins, and \\pair{} is within.\n\n"
        "A line with none, \\kept{and} one shown as it is.\n\n"
        "\\pair{\\pair{}} and \\bold{\\pair{}\\pair{}}.\n\n"
        "\\list{\\item{\\pair{}}\\item{Words}\\item{\\pair{}}}\n\n"
        "\\blankline\n\n"
        "Ends \\pair{}\\footnote{In a note \\pair{}.}}";
    const litryn_allocator system = litryn_allocator_system();
    fixture f;
    CHECK(create(&f, text, 1));
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(system, f.source, source_id, f.authored, NULL, NULL,
                                            &graph) == LITRYN_OK &&
          graph.result);
    litryn_document_request dq = document_request(&f);
    dq.document.publishing = graph.result;
    dq.document.story = 0;
    litryn_document_report document;
    CHECK(litryn_document_evaluate(system, &dq, &document) == LITRYN_OK && document.result);
    litryn_evaluated_report semantic;
    CHECK(
        litryn_document_preview(system, document.result, NULL, 919,
                                (litryn_evaluated_limits){4000000, 200000, 2000000, 1000, 64000000},
                                &semantic) == LITRYN_OK &&
        semantic.view);
    litryn_evaluated_snapshot view;
    CHECK(litryn_evaluated_get(semantic.view, &view) == LITRYN_OK);
    const litryn_forward_limits limits = {10000, 200000, 2000000, 64000000, 100000, 1000000, 10000};
    litryn_visual_admission admission = {
        .kind = LITRYN_VISUAL_ADMIT_STORY, .publishing = graph.result, .records = system};
    litryn_forward_targets first;
    CHECK(litryn_visual_targets_create(system, semantic.view, f.source, f.syntax, f.authored,
                                       limits, admission, &first) == LITRYN_OK);
    char shown[1024];
    CHECK(view.text_length < sizeof(shown));
    litryn_text_cursor read = {0};
    for (size_t i = 0; i < view.records.chunk_count; ++i)
    {
        const litryn_text_place *const at = litryn_text_place_at(&read, view.records.chunks, i);
        memcpy(shown + at->logical, at->chunk->bytes, at->chunk->byte_count);
    }
    size_t gaps = 0;
    size_t place = 0;
    size_t written = (size_t)(strstr(text, "Plain") - text);
    size_t end = 0;
    for (size_t i = 0; i < litryn_forward_target_count(&first); ++i)
    {
        const litryn_forward_target x = litryn_forward_target_at(&first, NULL, i);
        CHECK(x.logical_start >= end);
        end = x.logical_start + x.logical_length;
        if (x.kind != LITRYN_FORWARD_TARGET_GAP)
        {
            continue;
        }
        while (memcmp(shown + place, "LR", 2) != 0)
        {
            CHECK(++place + 2 <= view.text_length);
        }
        ++place;
        const char *const next = strstr(text + written, "{}");
        CHECK(next);
        written = (size_t)(next - text) + 1;
        CHECK(x.logical_start == place && !x.logical_length && x.forwarded && !x.noted &&
              x.gap_position == written && x.paragraph < view.records.paragraph_count);
        const litryn_text_sequence *const chunks = view.records.chunks;
        const size_t from = litryn_text_place_of_paragraph(&read, chunks, x.paragraph)->index;
        const size_t past = litryn_text_place_of_paragraph(&read, chunks, x.paragraph + 1)->index;
        litryn_forward_cursor held = {0};
        (void)litryn_forward_target_at(&first, &held, i);
        CHECK(held.row >= from && held.row < past);
        const litryn_text_paragraph p = litryn_text_paragraph_get(&view.records, x.paragraph);
        CHECK(x.logical_start > p.logical_start &&
              x.logical_start < p.logical_start + p.logical_length);
        ++gaps;
    }
    CHECK(gaps == 9 && !strstr(text + written, "{}") && first.inputs == view.forward_count);
    /* The rows of all chunks but one taken; that one's is what it was. */
    for (size_t made = 0; made < view.records.chunk_count; ++made)
    {
        const litryn_evaluated_taken taken = {.made = &made, .made_count = 1};
        const litryn_visual_local local = {
            .previous = &first, .view = &view, .taken = &taken, .remade = NULL};
        admission.local = &local;
        for (unsigned verify = 0; verify < 2; ++verify)
        {
            admission.verify = verify != 0;
            litryn_forward_targets second;
            CHECK(litryn_visual_targets_create(system, semantic.view, f.source, f.syntax,
                                               f.authored, limits, admission,
                                               &second) == LITRYN_OK);
            CHECK(second.taken == view.records.chunk_count - 1 && same_targets(&second, &first));
            litryn_forward_targets_destroy(&second);
        }
    }
    litryn_forward_targets_destroy(&first);
    litryn_evaluated_destroy(semantic.view);
    litryn_document_destroy(document.result);
    litryn_document_report_release(&document);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    puts("PASS gaps stand among the targets of their paragraph");
    return true;
}

/* Each title reference gives one object, even across spaces. In a
 * collected note, the input of an inner call keeps its own group. An
 * input containing a note gives its mark, but the collected body has
 * a group of its own. */
static bool fields_and_inputs(void)
{
    const litryn_allocator system = litryn_allocator_system();
    fixture f;
    CHECK(create(&f,
                 "\\command(term, takes: inline){ return doc.strong{body=doc.forward(body)} }\n"
                 "\\story(s,through:[]){\\heading(h){Title with spaces}\n\n"
                 "See \\ref(h,show:title)\\ref(h,show:title).\n\n"
                 "A\\footnote{Before \\term{inner} after.}.\n\n"
                 "B \\term{outer\\footnote{In forwarded text.}}.}",
                 1));
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(system, f.source, source_id, f.authored, NULL, NULL,
                                            &graph) == LITRYN_OK &&
          graph.result);
    litryn_document_request dq = document_request(&f);
    dq.document.publishing = graph.result;
    dq.document.story = 0;
    litryn_document_report document;
    CHECK(litryn_document_evaluate(system, &dq, &document) == LITRYN_OK && document.result);
    litryn_evaluated_report semantic;
    CHECK(
        litryn_document_preview(system, document.result, NULL, 919,
                                (litryn_evaluated_limits){4000000, 200000, 2000000, 1000, 64000000},
                                &semantic) == LITRYN_OK &&
        semantic.view);

    const litryn_forward_limits limits = {10000, 200000, 2000000, 64000000, 100000, 1000000, 10000};

    test_allocator_state store = {0};
    const litryn_allocator records = test_allocator_make(&store);
    litryn_visual_admission admission = {.kind = LITRYN_VISUAL_ADMIT_STORY,
                                         .publishing = graph.result,
                                         .story = 0,
                                         .records = records};
    litryn_forward_targets first;
    CHECK(litryn_visual_targets_create(system, semantic.view, f.source, f.syntax, f.authored,
                                       limits, admission, &first) == LITRYN_OK);

    size_t fields = 0, input = 0, mark = 0, body = 0;
    litryn_authored_handle field = litryn_authored_handle_null();
    for (size_t i = 0; i < litryn_forward_target_count(&first); ++i)
    {
        const litryn_forward_target x = litryn_forward_target_at(&first, NULL, i);
        const size_t note = litryn_forward_target_note(&first, i);
        const size_t group = litryn_forward_target_group(&first, NULL, i);
        if (x.kind == LITRYN_FORWARD_TARGET_OBJECT &&
            x.logical_length == sizeof("Title with spaces") - 1)
        {
            CHECK(!litryn_authored_handle_equal(field, x.owner));
            field = x.owner;
            ++fields;
        }
        if (x.forwarded && note)
        {
            CHECK(note == 1 && !x.noted && group == x.authority);
            ++input;
        }
        if (x.forwarded && x.kind == LITRYN_FORWARD_TARGET_OBJECT)
        {
            CHECK(!note && !x.noted && group == x.authority);
            ++mark;
        }
        if (note == 2)
        {
            CHECK(!x.forwarded && x.noted &&
                  group == litryn_forward_authority_count(&first) - 1 + note);
            ++body;
        }
    }
    CHECK(fields == 2 && input && mark && body);
    litryn_forward_targets_destroy(&first);
    CHECK(!store.live_count && !store.metadata_error);
    litryn_evaluated_destroy(semantic.view);
    litryn_document_destroy(document.result);
    litryn_document_report_release(&document);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    puts("PASS fields keep their owners and notes group forwarded words");
    return true;
}

/* A footnote with the endnotes set among its words: those before them, theirs and those after are
 * each in a group of their own, whether the footnote's paragraph is realized in one part or, with
 * many marks, in several. */
static bool notes_in_a_note(size_t marks)
{
    const litryn_allocator system = litryn_allocator_system();
    static char text[1 << 14];
    size_t length = (size_t)snprintf(
        text, sizeof(text), "\\story(s,through:[]){A\\endnote{Collected.} and\\footnote{Its");
    for (size_t i = 0; i < marks; ++i)
    {
        length +=
            (size_t)snprintf(text + length, sizeof(text) - length, " \\strong{m%zu} w%zu", i, i);
        CHECK(length < sizeof(text));
    }
    length += (size_t)snprintf(text + length, sizeof(text) - length,
                               "\n\n\\endnotes\n\nafter them.} on.}");
    CHECK(length < sizeof(text));
    fixture f;
    CHECK(create(&f, text, 1));
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(system, f.source, source_id, f.authored, NULL, NULL,
                                            &graph) == LITRYN_OK &&
          graph.result);
    litryn_document_request dq = document_request(&f);
    dq.document.publishing = graph.result;
    dq.document.story = 0;
    litryn_document_report document;
    CHECK(litryn_document_evaluate(system, &dq, &document) == LITRYN_OK && document.result);
    litryn_evaluated_report semantic;
    CHECK(
        litryn_document_preview(system, document.result, NULL, 919,
                                (litryn_evaluated_limits){4000000, 200000, 2000000, 1000, 64000000},
                                &semantic) == LITRYN_OK &&
        semantic.view);
    const litryn_forward_limits limits = {10000, 200000, 2000000, 64000000, 100000, 1000000, 10000};
    const litryn_visual_admission admission = {
        .kind = LITRYN_VISUAL_ADMIT_STORY, .publishing = graph.result, .story = 0};
    litryn_forward_targets targets;
    CHECK(litryn_visual_targets_create(system, semantic.view, f.source, f.syntax, f.authored,
                                       limits, admission, &targets) == LITRYN_OK);
    size_t in_order = 1; /* The text's own words, and each note's after. */
    size_t last = 0;
    for (size_t i = 0; i < litryn_forward_target_count(&targets); ++i)
    {
        const size_t note = litryn_forward_target_note(&targets, i);
        CHECK(note == last || note == last + 1);
        in_order += note != last;
        last = note;
    }
    CHECK(in_order == 4 &&
          litryn_forward_group_count(&targets) == litryn_forward_authority_count(&targets) + 3);
    litryn_forward_targets_destroy(&targets);
    litryn_evaluated_destroy(semantic.view);
    litryn_document_destroy(document.result);
    litryn_document_report_release(&document);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    puts("PASS a note's words are parted by those of another set among them");
    return true;
}

/* Real selected-story semantics, checked body association and source planning.
 * This does not manufacture a native caret or claim a browser publishing route. */
static bool story_source_authority(fixture *f, const litryn_publishing *graph,
                                   const litryn_document_result *document, size_t story)
{
    const litryn_allocator system = litryn_allocator_system();
    litryn_evaluated_report semantic;
    CHECK(
        litryn_document_preview(system, document, NULL, 919,
                                (litryn_evaluated_limits){4000000, 200000, 2000000, 1000, 64000000},
                                &semantic) == LITRYN_OK &&
        semantic.view);
    litryn_evaluated_snapshot view;
    CHECK(litryn_evaluated_get(semantic.view, &view) == LITRYN_OK);
    const litryn_forward_limits limits = {10000, 200000, 2000000, 64000000, 100000, 1000000, 10000};
    litryn_visual_admission admission = {
        .kind = LITRYN_VISUAL_ADMIT_STORY, .publishing = graph, .story = story};
    test_allocator_state memory = {0};
    litryn_forward_targets targets;
    CHECK(litryn_visual_targets_create(test_allocator_make(&memory), semantic.view, f->source,
                                       f->syntax, f->authored, limits, admission,
                                       &targets) == LITRYN_OK);
    CHECK(litryn_forward_target_count(&targets) &&
          litryn_authored_handle_equal(targets.story_content, view.story_content));
    const size_t attempts = memory.attempts;
    const size_t retained = memory.live_count;
    litryn_forward_targets marker;
    memset(&marker, 0x5a, sizeof(marker));
    for (size_t fail = 1; fail <= attempts; ++fail)
    {
        memory.fail_on_attempt = memory.attempts + fail;
        litryn_forward_targets result = marker;
        CHECK(litryn_visual_targets_create(test_allocator_make(&memory), semantic.view, f->source,
                                           f->syntax, f->authored, limits, admission,
                                           &result) == LITRYN_ERROR_OUT_OF_MEMORY &&
              !memcmp(&result, &marker, sizeof(result)) && memory.live_count == retained &&
              !memory.metadata_error);
    }
    memory.fail_on_attempt = 0;
    {
        litryn_visual_admission bad = admission;
        bad.story = story ? 0 : 1;
        litryn_forward_targets result = marker;
        const size_t before = memory.attempts;
        CHECK(litryn_visual_targets_create(test_allocator_make(&memory), semantic.view, f->source,
                                           f->syntax, f->authored, limits, bad,
                                           &result) == LITRYN_ERROR_REVISION_MISMATCH &&
              !memcmp(&result, &marker, sizeof(result)) && memory.attempts == before);
    }
    size_t generated = 0;
    litryn_evaluated_mapping_cursor mapped = {0};
    for (size_t i = 0; i < view.mapping_count; ++i)
        if (litryn_evaluated_mapping_at(&view, &mapped, i).placed.component != SIZE_MAX &&
            litryn_evaluated_mapping_at(&view, &mapped, i).placed.forward == SIZE_MAX)
        {
            CHECK(litryn_forward_mapping_target(&targets, NULL, i) == SIZE_MAX);
            ++generated;
        }
    CHECK(generated && view.forward_count == 1);
    litryn_authored_result *other;
    CHECK(litryn_authored_lower_full(system, f->source, f->syntax, source_id, &other) == LITRYN_OK);
    litryn_publishing_report other_graph;
    CHECK(litryn_publishing_build_libraries(system, f->source, source_id, other, NULL, NULL,
                                            &other_graph) == LITRYN_OK &&
          other_graph.result);
    litryn_publishing_view other_model;
    CHECK(litryn_publishing_get(other_graph.result, &other_model) == LITRYN_OK &&
          litryn_authored_handle_equal(other_model.stories[story].body, view.story_content));
    litryn_forward_targets refused = marker;
    litryn_visual_admission other_admission = admission;
    other_admission.publishing = other_graph.result;
    CHECK(litryn_visual_targets_create(system, semantic.view, f->source, f->syntax, other, limits,
                                       other_admission,
                                       &refused) == LITRYN_ERROR_REVISION_MISMATCH &&
          !memcmp(&refused, &marker, sizeof(refused)));
    size_t forwards = 0;
    for (size_t i = 0; i < litryn_forward_authority_count(&targets); ++i)
    {
        litryn_authored_handle scope;
        CHECK(litryn_visual_authority_content(&targets, &view, f->authored, i, &scope) ==
              LITRYN_OK);
        CHECK(litryn_visual_authority_content(&targets, &view, other, i, &scope) ==
              LITRYN_ERROR_REVISION_MISMATCH);
        forwards += litryn_forward_authority_at(&targets, i).kind == LITRYN_VISUAL_FORWARD_INPUT;
    }
    CHECK(forwards == 1);
    litryn_publishing_report_destroy(&other_graph);
    litryn_authored_result_destroy(other);
    const litryn_forward_target first_target = litryn_forward_target_at(&targets, NULL, 0);
    const litryn_forward_target *target = &first_target;
    CHECK(target->kind == LITRYN_FORWARD_TARGET_TEXT);
    CHECK(litryn_forward_authority_at(&targets, target->authority).kind ==
          LITRYN_VISUAL_DIRECT_STORY);
    litryn_authored_origin origin;
    CHECK(litryn_edit_node_whole(f->authored, target->owner, &origin) == LITRYN_OK);
    litryn_authored_handle body;
    CHECK(litryn_visual_authority_content(&targets, &view, f->authored, target->authority, &body) ==
              LITRYN_OK &&
          litryn_authored_handle_equal(body, view.story_content));
    litryn_evaluated_snapshot obsolete = view;
    ++obsolete.identity.publication;
    CHECK(litryn_visual_authority_content(&targets, &obsolete, f->authored, target->authority,
                                          &body) == LITRYN_ERROR_REVISION_MISMATCH);
    char before[4096], after[4096];
    const size_t length = litryn_source_length(f->source);
    CHECK(length + 1 < sizeof(before) &&
          litryn_source_copy(f->source, litryn_source_revision(f->source), 0, length, before) ==
              LITRYN_OK);
    litryn_source *same_bytes;
    CHECK(litryn_source_create(system, before, length, &same_bytes) == LITRYN_OK);
    CHECK(litryn_publishing_build_libraries(system, same_bytes, source_id, f->authored, NULL, NULL,
                                            &other_graph) == LITRYN_OK &&
          other_graph.result);
    other_admission.publishing = other_graph.result;
    CHECK(litryn_visual_targets_create(system, semantic.view, same_bytes, f->syntax, f->authored,
                                       limits, other_admission,
                                       &refused) == LITRYN_ERROR_REVISION_MISMATCH &&
          !memcmp(&refused, &marker, sizeof(refused)));
    litryn_publishing_report_destroy(&other_graph);
    litryn_general_edit *plan = NULL;
    const litryn_u64 revision = litryn_source_revision(f->source);
    CHECK(litryn_general_edit_plan(system, f->source, revision, f->syntax, origin.start,
                                   origin.start, "X", 1, LITRYN_GENERAL_EDIT_REPLACE, NULL,
                                   LITRYN_AUTHORED_EDIT_LINE_LF, &plan) == LITRYN_OK &&
          plan);
    const litryn_source_edit *batch = NULL;
    size_t written = 0;
    CHECK(litryn_general_edit_batch(plan, same_bytes, &batch, &written) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          !batch && !written);
    CHECK(litryn_general_edit_batch(plan, f->source, &batch, &written) == LITRYN_OK &&
          written == 1 && batch->start == origin.start && !batch->delete_length &&
          batch->insert_length == 1 && *(const char *)batch->insert == 'X');
    CHECK(litryn_forward_typed_edits(&targets, semantic.view, same_bytes, f->syntax, f->authored, 0,
                                     limits, batch, written) == LITRYN_ERROR_REVISION_MISMATCH);
    litryn_source_destroy(same_bytes);
    CHECK(litryn_forward_typed_edits(&targets, semantic.view, f->source, f->syntax, f->authored,
                                     SIZE_MAX, limits, batch,
                                     written) == LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_forward_limits bounded = limits;
    bounded.planner_records = 0;
    CHECK(litryn_forward_typed_edits(&targets, semantic.view, f->source, f->syntax, f->authored, 0,
                                     bounded, batch, written) == LITRYN_ERROR_LIMIT);
    /* Even an edit replacing a byte by itself must be in this supplied text.
     * Ordering and the whole deleted range matter too. */
    const litryn_source_edit invalid[][2] = {
        {{0, 1, before, 1}, *batch},
        {*batch, {length - 1, 1, before + length - 1, 1}},
        {*batch, *batch},
        {{origin.start, 2, "", 0}, {origin.start + 1, 0, "x", 1}},
        {{origin.start, 0, NULL, 1}, {origin.start + 1, 0, "x", 1}},
        {{origin.start + 1, 0, "x", 1}, *batch},
        {{origin.start, 0, "a", 1}, {origin.start + 1, length - origin.start - 1, "", 0}}};
    for (size_t row = 0; row < sizeof(invalid) / sizeof(*invalid); ++row)
    {
        CHECK(litryn_forward_typed_edits(&targets, semantic.view, f->source, f->syntax, f->authored,
                                         0, limits, invalid[row],
                                         2) == LITRYN_ERROR_INVALID_ARGUMENT);
    }
    CHECK(litryn_forward_typed_edits(&targets, semantic.view, f->source, f->syntax, f->authored, 0,
                                     limits, batch, SIZE_MAX) == LITRYN_ERROR_OVERFLOW);
    CHECK(litryn_forward_typed_edits(&targets, semantic.view, f->source, f->syntax, f->authored, 0,
                                     limits, batch, written) == LITRYN_OK);
    bool changed = false;
    CHECK(test_plan_apply(plan, f->source, &changed) == LITRYN_OK && changed &&
          litryn_source_length(f->source) == length + 1 &&
          litryn_source_copy(f->source, litryn_source_revision(f->source), 0, length + 1, after) ==
              LITRYN_OK);
    CHECK(!memcmp(before, after, origin.start) && after[origin.start] == 'X' &&
          !memcmp(before + origin.start, after + origin.start + 1, length - origin.start));
    CHECK(litryn_forward_typed_edits(&targets, semantic.view, f->source, f->syntax, f->authored, 0,
                                     limits, batch, written) == LITRYN_ERROR_REVISION_MISMATCH);
    CHECK(litryn_general_edit_batch(plan, f->source, &batch, &written) ==
              LITRYN_ERROR_REVISION_MISMATCH &&
          written == 1 && batch);
    litryn_general_edit_destroy(plan);
    litryn_forward_targets_destroy(&targets);
    litryn_evaluated_destroy(semantic.view);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

/* Takes display, capturing the real native column geometry and selected-source
 * owners before disposing of their original association. No browser geometry. */
static bool story_frame_inspection(fixture *f, const litryn_publishing *graph,
                                   const litryn_document_result *document,
                                   litryn_text_display *display, size_t story, bool editable)
{
    test_allocator_state memory = {0};
    const litryn_allocator a = test_allocator_make(&memory);
    litryn_text_display_view paint;
    CHECK(litryn_text_display_get(display, &paint) == LITRYN_OK && paint.framed);
    litryn_evaluated_report semantic;
    CHECK(
        litryn_document_preview(a, document, NULL, paint.publication,
                                (litryn_evaluated_limits){4000000, 200000, 2000000, 1000, 64000000},
                                &semantic) == LITRYN_OK &&
        semantic.view);
    litryn_render_frame *frame;
    CHECK(litryn_render_frame_create(
              a, display, semantic.view,
              litryn_content_realization_items(litryn_document_realization(document)), true,
              &frame) == LITRYN_OK);
    litryn_forward_targets targets;
    CHECK(litryn_visual_targets_create(
              a, semantic.view, f->source, f->syntax, f->authored,
              (litryn_forward_limits){10000, 200000, 2000000, 64000000, 100000, 1000000, 10000},
              (litryn_visual_admission){
                  .kind = LITRYN_VISUAL_ADMIT_STORY, .publishing = graph, .story = story},
              &targets) == LITRYN_OK);
    litryn_native_gaps gaps;
    CHECK(litryn_native_gaps_of(frame, &targets, &gaps) == LITRYN_OK);
    const litryn_inspection_limits il = {2000000, 96000000, 2000000, 1000, 200000, false, false, 0};
    const litryn_native_edit_limits el = {10000, 400000, 200000, 64000000, 2000000, 64000000,
                                          10000, 10000,  10000,  false,    false};
    litryn_native_inspection *inspection;
    CHECK(frame_inspection(a, (litryn_record_store){0}, frame, &targets, &gaps, NULL, il,
                           &inspection) == LITRYN_OK);
    litryn_native_edit_capture capture;
    CHECK(litryn_native_edit_capture_create(a, (litryn_record_store){0}, frame, inspection,
                                            &targets, &gaps, f->authored, NULL, el,
                                            &capture) == LITRYN_OK);
    litryn_native_edit_view edit;
    CHECK(litryn_native_edit_get(capture.geometry, &edit) == LITRYN_OK);
    CHECK(edit.framed && (editable ? edit.count > 0 : edit.count == 0) &&
          edit.lines == paint.line_count && edit.pages == paint.page_count);
    /* Every page taken from this very capture: the records are those built above, and a failure at
     * any allocation leaves nothing behind. */
    const litryn_text_move still = {.known = (1u << LITRYN_MOVES) - 1u};
    const litryn_page_run whole = {.end = paint.page_count, .flow = {still, still}};
    litryn_page_moves moves = {.pages = paint.page_count};
    CHECK(litryn_vector_init(&moves.runs, a, sizeof(whole), _Alignof(litryn_page_run)) ==
              LITRYN_OK &&
          litryn_vector_append(&moves.runs, &whole, 1) == LITRYN_OK);
    const litryn_inspection_reuse reuse = {.display = display,
                                           .previous_display = display,
                                           .moves = &moves,
                                           .inspection = inspection,
                                           .interaction = &capture};
    /* Nothing is taken without the records allocator, which outlives both captures. */
    const litryn_record_store store = {a, NULL};
    {
        litryn_native_inspection *none = NULL;
        litryn_native_edit_capture no_edit = {0};
        CHECK(frame_inspection(a, (litryn_record_store){0}, frame, &targets, &gaps, &reuse, il,
                               &none) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(litryn_native_edit_capture_create(a, (litryn_record_store){0}, frame, inspection,
                                                &targets, &gaps, f->authored, &reuse, el,
                                                &no_edit) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(!none && !no_edit.geometry);
    }
    /* With it a matched page's chunks are referenced. */
    for (size_t fail = 1;; ++fail)
    {
        test_allocator_state copies = {.fail_on_attempt = fail};
        const litryn_allocator c = test_allocator_make(&copies);
        litryn_native_inspection *again = NULL;
        litryn_native_edit_capture again_edit = {0};
        litryn_result r = frame_inspection(c, store, frame, &targets, &gaps, &reuse, il, &again);
        if (r == LITRYN_OK)
        {
            r = litryn_native_edit_capture_create(c, store, frame, again, &targets, &gaps,
                                                  f->authored, &reuse, el, &again_edit);
        }
        if (r == LITRYN_OK)
        {
            litryn_inspection_view x, y;
            litryn_inspection_work w;
            litryn_native_edit_view e;
            CHECK(litryn_native_inspection_get(inspection, &x, &w) == LITRYN_OK &&
                  litryn_native_inspection_get(again, &y, &w) == LITRYN_OK &&
                  litryn_native_edit_get(again_edit.geometry, &e) == LITRYN_OK &&
                  x.region_count == y.region_count && x.contributor_count == y.contributor_count &&
                  e.count == edit.count && again_edit.stop_count == capture.stop_count);
            /* Even with movement and hit testing, a held page needs no second copy
             * of its cells. */
            CHECK(!again_edit.made_cells);
            CHECK(x.segment_count == y.segment_count);
            for (size_t k = 0; k < y.segment_count; ++k)
            {
                litryn_inspection_segment gx, gy;
                CHECK(litryn_native_inspection_segment(inspection, k, &gx) == LITRYN_OK &&
                      litryn_native_inspection_segment(again, k, &gy) == LITRYN_OK &&
                      gx.chunk == gy.chunk);
            }
            CHECK(e.segment_count > 0);
            for (size_t k = 0; k < e.segment_count; ++k)
            {
                litryn_native_edit_segment ex, ey;
                CHECK(litryn_native_edit_segment_get(capture.geometry, k, &ex) == LITRYN_OK &&
                      litryn_native_edit_segment_get(again_edit.geometry, k, &ey) == LITRYN_OK &&
                      ex.chunk == ey.chunk && ex.first == ey.first && ex.chunk->stops &&
                      ex.source == ey.source);
            }
            for (size_t i = 0; i < x.region_count; ++i)
            {
                const litryn_inspection_region xr = test_region(inspection, i);
                const litryn_inspection_region yr = test_region(again, i);
                CHECK(xr.page == yr.page && xr.line == yr.line && xr.cluster == yr.cluster &&
                      xr.left == yr.left && xr.right == yr.right &&
                      xr.edit_target == yr.edit_target &&
                      xr.first_contributor == yr.first_contributor);
            }
            for (size_t i = 0; i < e.count; ++i)
            {
                CHECK(test_cell(again_edit.geometry, i).target ==
                          test_cell(capture.geometry, i).target &&
                      test_cell(again_edit.geometry, i).line ==
                          test_cell(capture.geometry, i).line &&
                      test_cell(again_edit.geometry, i).cluster ==
                          test_cell(capture.geometry, i).cluster &&
                      test_cell(again_edit.geometry, i).start ==
                          test_cell(capture.geometry, i).start &&
                      test_cell(again_edit.geometry, i).logical_before_word ==
                          test_cell(capture.geometry, i).logical_before_word &&
                      test_cell(again_edit.geometry, i).logical_after_word ==
                          test_cell(capture.geometry, i).logical_after_word);
            }
            CHECK(capture.stop_count == again_edit.stop_count &&
                  test_sources_equal(&capture, &again_edit, capture.stop_count));
        }
        litryn_native_edit_capture_destroy(&again_edit);
        litryn_native_inspection_destroy(again);
        CHECK(!copies.live_count && !copies.metadata_error);
        if (r == LITRYN_OK)
        {
            break;
        }
        CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY && fail < 10000);
    }
    litryn_page_moves_destroy(&moves);
    size_t current_stops = 0;
    for (size_t i = 0; i < edit.count; ++i)
    {
        const litryn_native_edit_cell cell = test_cell(capture.geometry, i);
        size_t box_page = cell.page;
        litryn_line_box box = {0};
        CHECK(litryn_native_edit_line_box(capture.geometry, cell.line, &box_page, &box) ==
              LITRYN_OK);
        CHECK(box_page == cell.page &&
              litryn_line_box_equal(box, litryn_text_display_line_box(&paint, cell.line)));
        CHECK(cell.top >= box.top && cell.bottom <= box.bottom);
        if (cell.suppressed)
            continue;
        litryn_native_edit_stop stop;
        CHECK(litryn_native_edit_stop_get(capture.geometry, edit.identity, 2 * i, &stop) ==
                  LITRYN_OK &&
              stop.logical >= cell.start && stop.logical <= cell.start + cell.length);
        CHECK(test_stop_source(&capture, 2 * i).position <= litryn_source_length(f->source));
        ++current_stops;
    }
    CHECK(editable ? current_stops > 0 : current_stops == 0);
    if (story == 0)
    {
        char original[4096] = {0};
        CHECK(litryn_source_length(f->source) < sizeof(original) &&
              litryn_source_copy(f->source, litryn_source_revision(f->source), 0,
                                 litryn_source_length(f->source), original) == LITRYN_OK);
        const char *body = strstr(original, "\\story(s,through:[first,last]){A\\newline()B");
        CHECK(body && current_stops == 2);
        const size_t start = (size_t)(body - original) + strlen("\\story(s,through:[first,last]){");
        for (size_t i = 0; i < edit.count; ++i)
        {
            const litryn_native_edit_cell cell = test_cell(capture.geometry, i);
            if (cell.suppressed)
                continue;
            CHECK(cell.start == 0 || cell.start == 2);
            const size_t expected = start + (cell.start == 0 ? 0u : 11u);
            CHECK(test_stop_source(&capture, 2 * i).position == expected &&
                  test_stop_source(&capture, 2 * i + 1).position == expected + 1);
        }
    }
    size_t range_anchor = SIZE_MAX, range_focus = SIZE_MAX;
    if (story == 0)
    {
        for (size_t i = 0; i < edit.count; ++i)
        {
            if (!test_cell(capture.geometry, i).suppressed &&
                test_cell(capture.geometry, i).start == 0)
                range_anchor = 2 * i;
            if (!test_cell(capture.geometry, i).suppressed &&
                test_cell(capture.geometry, i).start == 2)
                range_focus = 2 * i + 1;
        }
        CHECK(range_anchor != SIZE_MAX && range_focus != SIZE_MAX);
    }
    litryn_vector packet;
    CHECK(litryn_native_inspection_encode(a, inspection, capture.geometry, 16000000, &packet) ==
          LITRYN_OK);
    litryn_native_inspection *detached;
    litryn_native_edit *reader;
    CHECK(litryn_native_inspection_decode(a, packet.data, packet.length, 16000000, il, &detached,
                                          &reader) == LITRYN_OK);
    if (story == 0)
    {
        size_t bridge = SIZE_MAX;
        for (size_t i = 0; i < edit.count; ++i)
            if (test_cell(capture.geometry, i).kind == LITRYN_NATIVE_EDIT_SOURCE_BREAK)
            {
                CHECK(bridge == SIZE_MAX && test_cell(capture.geometry, i).start == 1 &&
                      test_cell(capture.geometry, i).length == 1);
                bridge = i;
            }
        CHECK(bridge != SIZE_MAX);
        const litryn_native_edit *owners[] = {capture.geometry, reader};
        for (size_t owner = 0; owner < 2; ++owner)
        {
            for (unsigned reverse = 0; reverse < 2; ++reverse)
            {
                const size_t selected[2] = {range_anchor / 2, range_focus / 2};
                CHECK(test_highlight_is(owners[owner], edit.identity,
                                        reverse ? range_focus : range_anchor,
                                        reverse ? range_anchor : range_focus, selected, 2));
            }
            for (size_t edge = 0; edge < 2; ++edge)
            {
                litryn_native_edit_stop stop = {.id = SIZE_MAX};
                CHECK(litryn_native_edit_stop_get(owners[owner], edit.identity, 2 * bridge + edge,
                                                  &stop) == LITRYN_ERROR_INVALID_ARGUMENT &&
                      stop.id == SIZE_MAX);
            }
        }
        /* Independent byte positions for the real producer's nonpaint record.
         * Corruptions retain both output owners and all allocations. */
        litryn_inspection_view native;
        litryn_inspection_work work;
        CHECK(litryn_native_inspection_get(inspection, &native, &work) == LITRYN_OK);
        const size_t offset = 136 + native.pages * 64 + native.lines * 56 +
                              native.region_count * 104 + native.contributor_count * 8 +
                              bridge * 96;
        unsigned char *wire = packet.data;
        CHECK(wire[3] == 18 && wire[offset + 80] == 14);
        for (size_t j = 0; j < 8; ++j)
            CHECK(wire[offset + 24 + j] == 255);
        const size_t changed[] = {0, 8, 16, 24, 32, 40, 48, 56, 64, 72, 80, 88};
        const size_t live = memory.live_count;
        litryn_native_inspection *no_edit = detached;
        CHECK(litryn_native_inspection_decode(a, wire, packet.length, 16000000, il, &no_edit,
                                              NULL) == LITRYN_ERROR_INVALID_ARGUMENT &&
              no_edit == detached);
        /* Following-cell adjacency alone must not admit overlap with A. */
        wire[offset + 32] = 0;
        wire[offset + 40] = 2;
        litryn_native_inspection *overlap = detached;
        litryn_native_edit *overlap_reader = reader;
        CHECK(litryn_native_inspection_decode(a, wire, packet.length, 16000000, il, &overlap,
                                              &overlap_reader) == LITRYN_ERROR_INVALID_ARGUMENT &&
              overlap == detached && overlap_reader == reader && memory.live_count == live);
        wire[offset + 32] = wire[offset + 40] = 1;
        for (size_t j = 0; j <= sizeof(changed) / sizeof(*changed); ++j)
        {
            const size_t at = j ? offset + changed[j - 1] : 3;
            const unsigned char saved = wire[at];
            wire[at] ^= j && changed[j - 1] == 80 ? 2u : 1u;
            litryn_native_inspection *iv = detached;
            litryn_native_edit *ev = reader;
            const litryn_result rejected =
                litryn_native_inspection_decode(a, wire, packet.length, 16000000, il, &iv, &ev);
            /* UINT64_MAX-1 is a narrowing LIMIT on wasm32 before the
             * constructor can reject its non-sentinel cluster identity. */
            const litryn_result expected =
                j && changed[j - 1] == 24 && sizeof(size_t) < sizeof(litryn_u64)
                    ? LITRYN_ERROR_LIMIT
                    : LITRYN_ERROR_INVALID_ARGUMENT;
            if (rejected != expected)
                fprintf(stderr, "source break corruption offset=%zu result=%d size_t=%zu\n",
                        j ? changed[j - 1] : SIZE_MAX, (int)rejected, sizeof(size_t));
            CHECK(rejected == expected && iv == detached && ev == reader &&
                  memory.live_count == live);
            wire[at] = saved;
        }
    }
    for (size_t i = 0; i < edit.count; ++i)
    {
        litryn_native_edit_stop native = {0}, imported = {0};
        CHECK(litryn_native_edit_stop_get(capture.geometry, edit.identity, 2 * i, &native) ==
              litryn_native_edit_stop_get(reader, edit.identity, 2 * i, &imported));
        CHECK(native.logical == imported.logical && native.line == imported.line &&
              native.page == imported.page && native.x == imported.x &&
              native.top == imported.top && native.bottom == imported.bottom &&
              native.target == imported.target);
    }
    /* Capture staging and its private source stop mapping fail atomically. */
    const size_t start = memory.attempts;
    litryn_native_edit_capture temporary;
    CHECK(litryn_native_edit_capture_create(a, (litryn_record_store){0}, frame, inspection,
                                            &targets, &gaps, f->authored, NULL, el,
                                            &temporary) == LITRYN_OK);
    const size_t attempts = memory.attempts - start;
    litryn_native_edit_capture_destroy(&temporary);
    const size_t live = memory.live_count;
    for (size_t fail = 1; fail <= attempts; ++fail)
    {
        memory.fail_on_attempt = memory.attempts + fail;
        temporary = capture;
        CHECK(litryn_native_edit_capture_create(a, (litryn_record_store){0}, frame, inspection,
                                                &targets, &gaps, f->authored, NULL, el,
                                                &temporary) == LITRYN_ERROR_OUT_OF_MEMORY &&
              temporary.geometry == capture.geometry &&
              temporary.stop_count == capture.stop_count && memory.live_count == live);
    }
    memory.fail_on_attempt = 0;
    litryn_native_edit_destroy(reader);
    litryn_native_inspection_destroy(detached);
    litryn_vector_destroy(&packet);
    litryn_native_edit_capture_destroy(&capture);
    litryn_native_inspection_destroy(inspection);
    litryn_forward_targets_destroy(&targets);
    litryn_render_frame_destroy(frame);
    CHECK(!memory.live_count && !memory.metadata_error);
    printf("PASS selected story %zu: %zu current native stops; %zu capture allocation refusals\n",
           story, current_stops, attempts);
    return true;
}

#ifdef LITRYN_TEST_EDITOR
static bool presentation_contains(const litryn_vector *bytes, const char *literal)
{
    const size_t length = strlen(literal);
    for (size_t i = 0; i <= bytes->length && length <= bytes->length - i; ++i)
        if (!memcmp((const char *)bytes->data + i, literal, length))
            return true;
    return false;
}

static bool story_presentation(const fixture *f, const litryn_publishing *graph,
                               const litryn_document_result *document, litryn_font_opentype *fonts,
                               size_t story, bool editable)
{
    test_allocator_state memory = {0};
    const litryn_allocator allocator = test_allocator_make(&memory);
    litryn_live_native_policy policy = {.fonts = fonts,
                                        .hyphenation = TEST_HYPHENATION,
                                        .publishing = graph,
                                        .story = story,
                                        .direct_story = true,
                                        .update_sections = true};
    const litryn_evaluated_limits limits = {4000000, 200000, 2000000, 1000, 64000000};
    litryn_native_presentation result = {0}, control = {0};
    litryn_native_report report;
    CHECK(story_present(allocator, document, f->source, f->syntax, f->authored, 71, &policy, limits,
                        16000000, NULL, &result, &report) == LITRYN_OK);
    CHECK(report.phase == LITRYN_NATIVE_READY && report.packet_bytes > 136 &&
          report.svg_bytes > 0 && report.layout.optimized && !report.layout.line_oriented &&
          report.layout.overset == (story == 0 || story == 2));
    CHECK(presentation_contains(&result.html, "\"selected\":true") &&
          presentation_contains(&result.html, story == 1   ? "\"id\":\"77686f6c652d74657874\""
                                              : story == 2 ? "\"id\":\"72656164696e67\""
                                              : story == 3 ? "\"id\":\"626c616e6b2d74657874\""
                                                           : "\"id\":\"73\"") &&
          presentation_contains(&result.html, (story == 1 || story == 3) ? "\"overset\":false"
                                                                         : "\"overset\":true") &&
          presentation_contains(&result.html, "Selected story —"));
    CHECK(presentation_contains(&result.html, "\"targets\":0,") == !editable);
    litryn_text_display_view paint;
    /* The second story stands on the second page alone, the fourth on the first. */
    const bool one = story == 1 || story == 3;
    CHECK(litryn_text_display_get(litryn_render_frame_display(result.frame), &paint) == LITRYN_OK &&
          paint.framed && paint.page_count == (one ? 1u : 2u) &&
          paint.line_count == (one ? 1u : 2u));
    if (story == 1)
    {
        litryn_text_stand stand;
        CHECK(litryn_text_stand_make(litryn_allocator_system(), graph, story, &stand) == LITRYN_OK);
        const size_t page = litryn_native_line_page(&paint, &stand, 0);
        litryn_text_stand_destroy(litryn_allocator_system(), &stand);
        CHECK(page == 1 && litryn_text_display_line_page(&paint, 0) == 0 &&
              litryn_text_display_line_placed(&paint, 0)->block_start ==
                  3 * LITRYN_LAYOUT_ONE_INCH);
    }
    else if (story == 3)
    {
        CHECK(litryn_text_display_line_page(&paint, 0) == 0 &&
              presentation_contains(&result.html, "\"relocation\":[0,0]"));
    }
    else
    {
        CHECK(litryn_text_display_source_line(&paint, 0) == 1 &&
              litryn_text_display_source_line(&paint, 1) == 0 &&
              litryn_text_display_line_page(&paint, 0) == 0 &&
              litryn_text_display_line_page(&paint, 1) == 1);
    }
    litryn_native_edit_view edit;
    CHECK(litryn_native_edit_get(result.interaction.geometry, &edit) == LITRYN_OK && edit.framed &&
          (editable ? edit.count > 0 : edit.count == 0));
    size_t usable = 0;
    for (size_t i = 0; i < edit.count; ++i)
    {
        if (test_cell(result.interaction.geometry, i).suppressed)
        {
            continue;
        }
        litryn_native_edit_stop stop;
        CHECK(litryn_native_edit_stop_get(result.interaction.geometry, edit.identity, 2 * i,
                                          &stop) == LITRYN_OK);
        CHECK(stop.line < paint.line_count &&
              stop.page == litryn_text_display_line_page(&paint, stop.line) &&
              test_stop_source(&result.interaction, 2 * i).position <=
                  litryn_source_length(f->source));
        ++usable;
    }
    CHECK(editable ? usable > 0 : usable == 0);
    CHECK(result.source->length == litryn_source_length(f->source));
    char source_bytes[4096];
    CHECK(result.source->length < sizeof(source_bytes) &&
          litryn_source_copy(f->source, litryn_source_revision(f->source), 0, result.source->length,
                             source_bytes) == LITRYN_OK &&
          !memcmp(result.source->bytes, source_bytes, result.source->length));
    /* Uniform host fallbacks cannot change this source-declared geometry or its
     * envelope, even for an overset story. Same publication for literal equality. */
    policy.measure = 77 * LITRYN_LAYOUT_ONE_INCH;
    policy.page_extent = 88 * LITRYN_LAYOUT_ONE_INCH;
    CHECK(story_present(allocator, document, f->source, f->syntax, f->authored, 71, &policy, limits,
                        16000000, NULL, &control, &report) == LITRYN_OK &&
          control.html.length == result.html.length &&
          !memcmp(control.html.data, result.html.data, result.html.length));
    litryn_native_presentation_destroy(&control);
    for (unsigned bad = 0; bad < 3; ++bad)
    {
        litryn_live_native_policy wrong = policy;
        if (bad == 0)
        {
            wrong.publishing = NULL;
        }
        else if (bad == 1)
        {
            wrong.story = story ? 0 : 1;
        }
        else
        {
            wrong.publishing = NULL;
            wrong.story = 0;
            wrong.direct_story = false;
        }
        control = result;
        const size_t before = memory.attempts;
        CHECK(story_present(allocator, document, f->source, f->syntax, f->authored, 71, &wrong,
                            limits, 16000000, NULL, &control, &report) ==
              (bad == 1 ? LITRYN_ERROR_REVISION_MISMATCH : LITRYN_ERROR_INVALID_ARGUMENT));
        CHECK(control.frame == result.frame && control.html.data == result.html.data &&
              memory.attempts == before);
    }
    control = (litryn_native_presentation){0};
    policy.direct_story = false;
    CHECK(story_present(allocator, document, f->source, NULL, NULL, 71, &policy, limits, 16000000,
                        NULL, &control, &report) == LITRYN_OK &&
          !control.interaction.geometry && !litryn_forward_target_count(&control.edits));
    litryn_native_presentation_destroy(&control);
    policy.direct_story = true;
    if (story == 1)
    {
        const size_t before = memory.attempts;
        CHECK(story_present(allocator, document, f->source, f->syntax, f->authored, 72, &policy,
                            limits, 16000000, NULL, &control, &report) == LITRYN_OK);
        const size_t sites = memory.attempts - before;
        litryn_native_presentation_destroy(&control);
        const size_t live = memory.live_count;
        for (size_t i = 1; i <= sites; ++i)
        {
            memory.fail_on_attempt = memory.attempts + i;
            control = result;
            CHECK(story_present(allocator, document, f->source, f->syntax, f->authored, 72, &policy,
                                limits, 16000000, NULL, &control, &report) != LITRYN_OK &&
                  control.frame == result.frame && control.inspection == result.inspection &&
                  control.interaction.geometry == result.interaction.geometry &&
                  control.source == result.source && control.html.data == result.html.data &&
                  memory.live_count == live && !memory.metadata_error);
            memory.fail_on_attempt = 0;
        }
        printf("selected story presentation: %zu allocation refusals preserve published owner\n",
               sites);
    }
    litryn_native_presentation_destroy(&result);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}
#endif

/* A paragraph box's insets in framed layout (LANGUAGE §6): the left and right ones narrow the
 * paragraph's measure, so its lines break again, and the left one moves them, in either direction;
 * the top and bottom ones are spacing before and after it. Plans are keyed by both insets apart:
 * equal insets reuse, a changed inset (even a swap that keeps their sum) composes afresh, and what
 * reuse kept equals a layout with no store. */
static bool frame_box_insets(void)
{
    const char *source =
        "\\style(basic, font-family:\"Tinos\",font-size:12pt, align:start)\n"
        "\\document(style: basic)\n"
        "\\page(p,width:6in,height:9in,bleed:0in){\n"
        "  \\frame(f,x:1in,y:1in,width:3in,height:7in,inset:0in,gutter:0in,columns:1)\n"
        "}\n"
        "\\story(s,through:[f]){Alpha words before the boxed paragraph, enough of them to wrap.\n"
        "\n"
        "The boxed paragraph holds enough words to wrap over several lines in this column.\n"
        "\n"
        "Omega words after it.}\n";
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, &graph) == LITRYN_OK &&
          graph.result);
    litryn_document_request dq = document_request(&f);
    dq.document.publishing = graph.result;
    litryn_document_report document;
    CHECK(litryn_document_evaluate(litryn_allocator_system(), &dq, &document) == LITRYN_OK &&
          document.result);
    litryn_composition_spec policy;
    CHECK(litryn_document_composition(document.result, &policy) == LITRYN_OK && policy.optimized);
    test_allocator_state fonts_memory = {0};
    test_allocator_state memory = {0};
    litryn_font_opentype *fonts;
    CHECK(open_fonts(&fonts_memory, &fonts, 0));
    litryn_typesetting_harfbuzz_context hb = {.allocator = test_allocator_make(&memory)};
    litryn_text_layout_request q = layout_input(
        litryn_content_realization_items(litryn_document_realization(document.result)), fonts, &hb);
    const litryn_layout_unit inch = LITRYN_LAYOUT_ONE_INCH;
    const litryn_layout_unit point = inch / 72; /* Exact: 2^32 is a multiple of 8, not 9. */
    litryn_paragraph_inputs rows[3] = {0};
    litryn_text_layout_frames frames = {
        .publishing = graph.result, .paragraph_inputs = rows, .input_count = 3};
    q.frames = &frames;
    q.composition = &policy;
    q.page_extent = 0;
    litryn_text_layout_report plain;
    CHECK(litryn_text_layout(test_allocator_make(&memory), &q, &plain) == LITRYN_OK &&
          plain.display);
    litryn_text_display_view pv;
    CHECK(litryn_text_display_get(plain.display, &pv) == LITRYN_OK && pv.framed);
    /* Half an inch left, a quarter right, six points above and below the middle paragraph. */
    rows[1].insets[0] = inch / 2;
    rows[1].insets[1] = inch / 4;
    rows[1].indent = inch / 2 + inch / 4;
    rows[1].spacing = (litryn_paragraph_block_space){6 * point, 6 * point};
    frames.inputs_has = LITRYN_PARAGRAPH_HAS_INDENTS | LITRYN_PARAGRAPH_HAS_INSETS;
    litryn_text_layout_report boxed;
    CHECK(litryn_text_layout(test_allocator_make(&memory), &q, &boxed) == LITRYN_OK &&
          boxed.display);
    litryn_text_display_view bv;
    CHECK(litryn_text_display_get(boxed.display, &bv) == LITRYN_OK);
    size_t plain_lines[3] = {0}, boxed_lines[3] = {0};
    litryn_layout_unit plain_first[3] = {0}, boxed_first[3] = {0}, boxed_last_end[3] = {0};
    for (size_t i = 0; i < pv.line_count; ++i)
    {
        const litryn_glyph_geometry_line l = litryn_text_display_line_at(&pv, i);
        CHECK(l.paragraph < 3 && l.inline_origin == inch);
        if (!plain_lines[l.paragraph]++)
            plain_first[l.paragraph] = l.block_start;
    }
    for (size_t i = 0; i < bv.line_count; ++i)
    {
        const litryn_glyph_geometry_line l = litryn_text_display_line_at(&bv, i);
        CHECK(l.paragraph < 3);
        /* The boxed paragraph's lines start half an inch in and end within its narrowed measure;
         * the others keep the column. */
        CHECK(l.inline_origin == (l.paragraph == 1 ? inch + inch / 2 : inch));
        CHECK(l.paragraph != 1 || l.logical_inline_advance <= 3 * inch - rows[1].indent);
        if (!boxed_lines[l.paragraph]++)
            boxed_first[l.paragraph] = l.block_start;
        boxed_last_end[l.paragraph] = l.block_end;
    }
    /* Narrower, it takes more lines; the first paragraph is untouched; it starts six points
     * lower than the plain layout's and the next paragraph six points after its last line. */
    CHECK(boxed_lines[0] == plain_lines[0] && boxed_lines[1] > plain_lines[1] &&
          boxed_lines[2] == plain_lines[2]);
    CHECK(boxed_first[0] == plain_first[0] && boxed_first[1] == plain_first[1] + 6 * point &&
          boxed_first[2] == boxed_last_end[1] + 6 * point);
    /* Right to left, or any direction: only the left inset moves lines (the same total measure,
     * swapped, moves them a quarter inch instead). */
    rows[1].insets[0] = inch / 4;
    rows[1].insets[1] = inch / 2;
    litryn_text_layout_report swapped;
    CHECK(litryn_text_layout(test_allocator_make(&memory), &q, &swapped) == LITRYN_OK &&
          swapped.display);
    litryn_text_display_view sv;
    CHECK(litryn_text_display_get(swapped.display, &sv) == LITRYN_OK &&
          sv.line_count == bv.line_count);
    for (size_t i = 0; i < sv.line_count; ++i)
        CHECK(litryn_text_display_line_placed(&sv, i)->inline_origin ==
                  (litryn_text_display_line_paragraph(&sv, i) == 1 ? inch + inch / 4 : inch) &&
              litryn_text_display_line_placed(&sv, i)->block_start ==
                  litryn_text_display_line_placed(&bv, i)->block_start);
    /* Plan reuse: what a store keeps equals a cold layout; equal insets hit, a changed or swapped
     * inset misses only its paragraph. */
    litryn_paragraph_reuse *reuse;
    CHECK(litryn_paragraph_reuse_create(test_allocator_make(&memory), &reuse) == LITRYN_OK);
    litryn_text_layout_request kept = q;
    kept.reuse = reuse;
    litryn_text_layout_report r;
    CHECK(litryn_text_layout(test_allocator_make(&memory), &kept, &r) == LITRYN_OK && r.display &&
          r.reuse_misses == 3 && !r.reuse_hits);
    litryn_text_display_destroy(r.display);
    rows[1].insets[0] = inch / 2;
    rows[1].insets[1] = inch / 4; /* Swapped back: the middle paragraph's key changes. */
    CHECK(litryn_text_layout(test_allocator_make(&memory), &kept, &r) == LITRYN_OK && r.display &&
          r.reuse_hits == 2 && r.reuse_misses == 1);
    litryn_vector warm_svg, cold_svg;
    litryn_text_svg_work work;
    CHECK(litryn_text_svg_fragment_observe(test_allocator_make(&memory), r.display, svg_limits(),
                                           &warm_svg, &work, NULL, NULL) == LITRYN_OK &&
          litryn_text_svg_fragment_observe(test_allocator_make(&memory), boxed.display,
                                           svg_limits(), &cold_svg, &work, NULL,
                                           NULL) == LITRYN_OK);
    CHECK(warm_svg.length == cold_svg.length &&
          !memcmp(warm_svg.data, cold_svg.data, cold_svg.length));
    litryn_vector_destroy(&warm_svg);
    litryn_vector_destroy(&cold_svg);
    litryn_text_display_destroy(r.display);
    /* The top inset alone (spacing) changes the next paragraphs' place, never a plan. */
    rows[1].spacing.before = 9 * point;
    CHECK(litryn_text_layout(test_allocator_make(&memory), &kept, &r) == LITRYN_OK && r.display);
    litryn_text_display_view rv;
    CHECK(litryn_text_display_get(r.display, &rv) == LITRYN_OK);
    for (size_t i = 0; i < rv.line_count; ++i)
        CHECK(litryn_text_display_line_placed(&rv, i)->block_start ==
              litryn_text_display_line_placed(&bv, i)->block_start +
                  (litryn_text_display_line_paragraph(&rv, i) ? 3 * point : 0));
    litryn_text_display_destroy(r.display);
    litryn_paragraph_reuse_destroy(reuse);
    /* Insets need indents to hold them. */
    frames.inputs_has &= ~(unsigned)LITRYN_PARAGRAPH_HAS_INDENTS;
    litryn_text_layout_report marker = {.placed_lines = 937};
    CHECK(litryn_text_layout(test_allocator_make(&memory), &q, &marker) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          !marker.display && marker.placed_lines == 937);
    litryn_text_display_destroy(swapped.display);
    litryn_text_display_destroy(boxed.display);
    litryn_text_display_destroy(plain.display);
    litryn_font_opentype_destroy(fonts);
    litryn_document_destroy(document.result);
    litryn_document_report_release(&document);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    CHECK(!memory.live_count && !memory.metadata_error);
    puts("PASS box insets narrow and move a paragraph, space it, and key its plan");
    return true;
}

/* Lays out `body` (three paragraphs) justified in a 3in column with these per-paragraph indents
 * (end ones included) and first and end indents: each line's origin and advance, its paragraph and
 * its place in it. `reuse`, when given, is the store a second layout runs with; the line count and
 * its hits and misses come back. */
typedef struct indent_line
{
    size_t paragraph, ordinal;
    litryn_layout_unit origin, advance, block_start;
} indent_line;

static bool indent_layout(const char *body, const litryn_layout_unit indents[3],
                          const litryn_layout_unit lines[6], litryn_layout_unit after,
                          litryn_paragraph_reuse *reuse, indent_line *out, size_t *count,
                          size_t *hits, size_t *misses)
{
    char source[4096];
    const int n =
        snprintf(source, sizeof(source),
                 "\\style(basic, font-family:\"Tinos\",font-size:12pt, align:justify,"
                 "word-spacing:(min:75%%,max:150%%))\n"
                 "\\document(style: basic)\n"
                 "\\page(p,width:6in,height:9in,bleed:0in){\n"
                 "  \\frame(f,x:1in,y:1in,width:3in,height:7in,inset:0in,gutter:0in,columns:1)\n"
                 "}\n"
                 "\\story(s,through:[f]){%s}\n",
                 body);
    CHECK(n > 0 && (size_t)n < sizeof(source));
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, &graph) == LITRYN_OK &&
          graph.result);
    litryn_document_request dq = document_request(&f);
    dq.document.publishing = graph.result;
    litryn_document_report document;
    CHECK(litryn_document_evaluate(litryn_allocator_system(), &dq, &document) == LITRYN_OK &&
          document.result);
    litryn_composition_spec policy;
    CHECK(litryn_document_composition(document.result, &policy) == LITRYN_OK);
    test_allocator_state fonts_memory = {0};
    test_allocator_state memory = {0};
    litryn_font_opentype *fonts;
    CHECK(open_fonts(&fonts_memory, &fonts, 0));
    litryn_typesetting_harfbuzz_context hb = {.allocator = test_allocator_make(&memory)};
    litryn_text_layout_request q = layout_input(
        litryn_content_realization_items(litryn_document_realization(document.result)), fonts, &hb);
    litryn_paragraph_inputs rows[3] = {{.spacing = {0, after}}};
    for (size_t i = 0; i < 3; ++i)
    {
        rows[i].indent = indents[i];
        rows[i].line_indents[0] = lines ? lines[2 * i] : 0;
        rows[i].line_indents[1] = lines ? lines[2 * i + 1] : 0;
    }
    litryn_text_layout_frames frames = {.publishing = graph.result,
                                        .paragraph_inputs = rows,
                                        .input_count = 3,
                                        .inputs_has =
                                            LITRYN_PARAGRAPH_HAS_INDENTS |
                                            (lines ? LITRYN_PARAGRAPH_HAS_LINE_INDENTS : 0u)};
    q.frames = &frames;
    q.composition = &policy;
    q.page_extent = 0;
    q.reuse = reuse;
    /* The indexed fold must equal the flat one. A stale nonzero summary
     * is detected before any optimized result can be adopted. */
    litryn_text_itemization_view paragraphs;
    CHECK(litryn_text_itemization_get(q.items, &paragraphs) == LITRYN_OK &&
          paragraphs.paragraph_count == frames.input_count);
    for (size_t i = 0; i < paragraphs.paragraph_count; ++i)
    {
        frames.features |= litryn_text_layout_features(litryn_text_paragraph_of(&paragraphs, i));
    }
    litryn_text_layout_report report;
    CHECK(frames.features != 0);
    q.verify_reuse = true;
    frames.features ^= UINT32_C(0x80000000);
    CHECK(litryn_text_layout(test_allocator_make(&memory), &q, &report) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    frames.features ^= UINT32_C(0x80000000);
    q.verify_reuse = reuse != NULL;
    CHECK(litryn_text_layout(test_allocator_make(&memory), &q, &report) == LITRYN_OK &&
          report.display && report.phase == LITRYN_TEXT_LAYOUT_READY);
    litryn_text_display_view view;
    CHECK(litryn_text_display_get(report.display, &view) == LITRYN_OK && view.line_count <= 64);
    size_t last = SIZE_MAX, ordinal = 0;
    for (size_t i = 0; i < view.line_count; ++i)
    {
        const litryn_glyph_geometry_line l = litryn_text_display_line_at(&view, i);
        ordinal = l.paragraph == last ? ordinal + 1 : 0;
        last = l.paragraph;
        out[i] = (indent_line){l.paragraph, ordinal, l.inline_origin, l.logical_inline_advance,
                               l.block_start};
    }
    *count = view.line_count;
    *hits = report.reuse_hits;
    *misses = report.reuse_misses;
    if (!reuse)
    {
        /* The complete traversal folds the paragraphs itself. */
        frames.features = 0;
        q.reference_search = true;
        litryn_text_layout_report reference;
        CHECK(litryn_text_layout(test_allocator_make(&memory), &q, &reference) == LITRYN_OK &&
              reference.display);
        litryn_vector a, z;
        litryn_text_svg_work work;
        CHECK(litryn_text_svg_fragment_observe(test_allocator_make(&memory), report.display,
                                               svg_limits(), &a, &work, NULL, NULL) == LITRYN_OK &&
              litryn_text_svg_fragment_observe(test_allocator_make(&memory), reference.display,
                                               svg_limits(), &z, &work, NULL, NULL) == LITRYN_OK);
        CHECK(a.length == z.length && !memcmp(a.data, z.data, a.length));
        litryn_vector_destroy(&a);
        litryn_vector_destroy(&z);
        litryn_text_display_destroy(reference.display);
    }
    litryn_text_display_destroy(report.display);
    litryn_document_destroy(document.result);
    litryn_document_report_release(&document);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    litryn_font_opentype_destroy(fonts);
    CHECK(!memory.live_count && !memory.metadata_error && !fonts_memory.live_count &&
          !fonts_memory.metadata_error);
    return true;
}

/* First and end indents (LANGUAGE §4): a paragraph's first line is narrowed by its first
 * indent and, left to right, starts that much further in, a negative one hanging it back toward
 * the start edge; an end indent narrows every line at the end edge, which right to left is the
 * left one, so there it moves the lines. Justified lines fill exactly what is left. Plans key the
 * indents, and a moved paragraph keeps its plan. */
static bool frame_line_indents(void)
{
    const litryn_layout_unit inch = LITRYN_LAYOUT_ONE_INCH;
    static const char words[] =
        "The tide comes in across the flats twice a day, filling the channels first and then the "
        "low ground between them, until only the ridges of shingle stand above the water.";
    char body[2048];
    snprintf(body, sizeof(body), "%s\n\n%s\n\n%s", words, words, words);
    /* Paragraph 0 indents its first line a quarter inch; paragraph 1 starts half an inch in,
     * ends a quarter inch early and hangs its first line back to the start edge; 2 is plain. */
    const litryn_layout_unit indents[3] = {0, inch / 2 + inch / 4, 0};
    litryn_layout_unit lines[6] = {inch / 4, 0, -inch / 2, inch / 4, 0, 0};
    static indent_line set[64], again[64];
    size_t count, hits, misses;
    CHECK(indent_layout(body, indents, lines, 0, NULL, set, &count, &hits, &misses));
    size_t seen[3] = {0}, filled = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const indent_line *l = &set[i];
        CHECK(l->paragraph < 3);
        ++seen[l->paragraph];
        const bool first = !l->ordinal;
        const bool last = i + 1 == count || set[i + 1].paragraph != l->paragraph;
        const litryn_layout_unit start = l->paragraph == 0   ? (first ? inch / 4 : 0)
                                         : l->paragraph == 1 ? (first ? 0 : inch / 2)
                                                             : 0;
        const litryn_layout_unit measure =
            3 * inch - indents[l->paragraph] - (first ? lines[2 * l->paragraph] : 0);
        if (l->origin != inch + start || l->advance > measure)
            fprintf(stderr,
                    "indent line %zu (paragraph %zu, %zu): origin %lld advance %lld of %lld\n", i,
                    l->paragraph, l->ordinal, (long long)(l->origin - inch), (long long)l->advance,
                    (long long)measure);
        CHECK(l->origin == inch + start && l->advance <= measure);
        filled += !last && l->advance == measure;
    }
    /* Justified lines fill what the indents leave (within the word-spacing range). */
    CHECK(seen[0] >= 3 && seen[1] > seen[0] && seen[2] >= 3 && filled * 2 > count);
    /* Reuse: a store's second layout takes every plan and equals the cold one; space after the
     * first paragraph (its key holds it) moves the others, which keep theirs; a changed first
     * indent misses only its paragraph. */
    test_allocator_state memory = {0};
    litryn_paragraph_reuse *reuse;
    CHECK(litryn_paragraph_reuse_create(test_allocator_make(&memory), &reuse) == LITRYN_OK);
    size_t n;
    CHECK(indent_layout(body, indents, lines, 0, reuse, again, &n, &hits, &misses) && !hits);
    CHECK(indent_layout(body, indents, lines, 0, reuse, again, &n, &hits, &misses) && hits == 3 &&
          !misses && n == count && !memcmp(again, set, n * sizeof(*set)));
    CHECK(indent_layout(body, indents, lines, inch / 8, reuse, again, &n, &hits, &misses) &&
          hits == 2 && misses == 1 && n == count);
    for (size_t i = 0; i < n; ++i)
        CHECK(again[i].origin == set[i].origin && again[i].advance == set[i].advance &&
              again[i].block_start == set[i].block_start + (again[i].paragraph ? inch / 8 : 0));
    lines[0] = inch / 2;
    CHECK(indent_layout(body, indents, lines, 0, reuse, again, &n, &hits, &misses) && hits == 2 &&
          misses == 1 && again[0].origin == inch + inch / 2);
    lines[0] = inch / 4;
    litryn_paragraph_reuse_destroy(reuse);
    CHECK(!memory.live_count && !memory.metadata_error);

    /* Right to left (Hebrew): the start edge is the right one. Every line ends at the start
     * indent's half inch, the first a further quarter inch before it; the end indent keeps every
     * line a quarter inch from the left, where a filled one starts. */
    static const char hebrew[] =
        "\xd7\x94\xd7\x92\xd7\x90\xd7\x95\xd7\x94 \xd7\x91\xd7\x90\xd7\x94 \xd7\xa4\xd7\xa2\xd7\x9e"
        "\xd7\x99\xd7\x99\xd7\x9d \xd7\x91\xd7\x99\xd7\x95\xd7\x9d \xd7\x95\xd7\x9e\xd7\x9e\xd7\x9c"
        "\xd7\x90\xd7\xaa \xd7\x90\xd7\xaa \xd7\x94\xd7\xaa\xd7\xa2\xd7\x9c\xd7\x95\xd7\xaa "
        "\xd7\x94"
        "\xd7\xa8\xd7\x90\xd7\xa9\xd7\x95\xd7\xa0\xd7\x95\xd7\xaa \xd7\x95\xd7\x90\xd7\x97\xd7\xa8 "
        "\xd7\x9b\xd7\x9a \xd7\x90\xd7\xaa \xd7\x94\xd7\xa9\xd7\x98\xd7\x97 "
        "\xd7\x94\xd7\xa0\xd7\x9e"
        "\xd7\x95\xd7\x9a \xd7\xa9\xd7\x91\xd7\x99\xd7\xa0\xd7\x99\xd7\x94\xd7\x9d";
    snprintf(body, sizeof(body), "%s %s %s\n\n%s %s\n\n%s", hebrew, hebrew, hebrew, hebrew, hebrew,
             hebrew);
    const litryn_layout_unit rtl[3] = {inch / 2 + inch / 4, inch / 4, 0};
    const litryn_layout_unit rtl_lines[6] = {inch / 4, inch / 4, 0, inch / 4, 0, 0};
    CHECK(indent_layout(body, rtl, rtl_lines, 0, NULL, set, &count, &hits, &misses));
    CHECK(count >= 4 && set[1].paragraph == 0);
    size_t rtl_filled = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const indent_line *l = &set[i];
        const bool first = !l->ordinal;
        const bool last = i + 1 == count || set[i + 1].paragraph != l->paragraph;
        const litryn_layout_unit end = rtl_lines[2 * l->paragraph + 1];
        const litryn_layout_unit start = rtl[l->paragraph] - end;
        const litryn_layout_unit reach =
            inch + 3 * inch - start - (first ? rtl_lines[2 * l->paragraph] : 0);
        if (l->origin + l->advance != reach || l->origin < inch + end)
            fprintf(stderr, "rtl indent line %zu (paragraph %zu, %zu): origin %lld advance %lld\n",
                    i, l->paragraph, l->ordinal, (long long)(l->origin - inch),
                    (long long)l->advance);
        CHECK(l->origin + l->advance == reach && l->origin >= inch + end);
        rtl_filled += !last && l->origin == inch + end;
    }
    CHECK(rtl_filled);
    puts("PASS first and end indents: the first line narrowed and moved, a hanging first line, "
         "end indents at the end edge, right to left mirrored; plans keyed and position-free");
    return true;
}

/* `body` under the style `settings` in a frame `width` wide: the text output offers to copy, with
 * each line's end marked by a newline, and the number of lines. */
static bool frame_lines(const char *settings, const char *width, const char *body, char *text,
                        size_t capacity, size_t *lines)
{
    char source[1024];
    const int n =
        snprintf(source, sizeof(source),
                 "\\style(basic, font-family:\"Tinos\",font-size:12pt, align:start)\n"
                 "\\document(style: basic)\n"
                 "\\style(probe, %s)\n"
                 "\\page(p,width:6in,height:4in,bleed:0in){\n"
                 "  \\frame(f,x:1in,y:1in,width:%s,height:2in,inset:0in,gutter:0in,columns:1)\n"
                 "}\n"
                 "\\story(s,through:[f]){\\block(probe){%s}}\n",
                 settings, width, body);
    CHECK(n > 0 && (size_t)n < sizeof(source));
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, &graph) == LITRYN_OK &&
          graph.result && graph.outcome == LITRYN_PUBLISHING_READY);
    litryn_document_request dq = document_request(&f);
    dq.document.publishing = graph.result;
    litryn_document_report document;
    CHECK(litryn_document_evaluate(litryn_allocator_system(), &dq, &document) == LITRYN_OK &&
          document.result);
    litryn_composition_spec policy;
    CHECK(litryn_document_composition(document.result, &policy) == LITRYN_OK);
    test_allocator_state fonts_memory = {0};
    test_allocator_state memory = {0};
    litryn_font_opentype *fonts;
    CHECK(open_fonts(&fonts_memory, &fonts, 0));
    litryn_typesetting_harfbuzz_context hb = {.allocator = test_allocator_make(&memory)};
    litryn_text_layout_request q = layout_input(
        litryn_content_realization_items(litryn_document_realization(document.result)), fonts, &hb);
    litryn_text_layout_frames frames = {.publishing = graph.result};
    q.frames = &frames;
    q.composition = &policy;
    q.page_extent = 0;
    litryn_text_layout_report report;
    CHECK(litryn_text_layout(test_allocator_make(&memory), &q, &report) == LITRYN_OK &&
          report.display && report.phase == LITRYN_TEXT_LAYOUT_READY);
    litryn_text_display_view view;
    CHECK(litryn_text_display_get(report.display, &view) == LITRYN_OK);
    size_t at = 0;
    size_t line = SIZE_MAX;
    for (size_t i = 0; i < view.cluster_count; ++i)
    {
        const litryn_text_display_cluster c = litryn_text_display_cluster_at(&view, i);
        if (line != SIZE_MAX && c.geometry.line != line)
        {
            CHECK(at < capacity);
            text[at++] = '\n';
        }
        line = c.geometry.line;
        CHECK(c.text_length < capacity - at);
        size_t held = 0;
        const unsigned char *bytes = litryn_text_display_text(&view, c.text_start, &held);
        CHECK(held >= c.text_length);
        memcpy(text + at, bytes, c.text_length);
        at += c.text_length;
    }
    CHECK(at < capacity);
    text[at] = '\0';
    *lines = view.line_count;
    litryn_text_display_destroy(report.display);
    litryn_document_destroy(document.result);
    litryn_document_report_release(&document);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    litryn_font_opentype_destroy(fonts);
    CHECK(!memory.live_count && !memory.metadata_error && !fonts_memory.live_count &&
          !fonts_memory.metadata_error);
    return true;
}

/* One story set along a path frame's path through the whole pipeline: its display's draws (and
 * their styles' turns) and clusters, read whole. */
typedef struct path_set
{
    size_t glyphs;
    double x[96], y[96], tx[96], ty[96], middle[96]; /* Inches; a glyph's cluster's middle. */
    double cx[96], cy[96]; /* Its style's block axis (litryn_glyph_turn). */
    size_t lines;
    bool along;
    /* Its first glyph's face's ascender and descender at 12pt, inches, from the face's own
     * metrics (litryn_font_opentype_face_metrics) in binary64. */
    double ascender, descender;
} path_set;

static bool path_layout(const char *along, const char *options, const char *body, path_set *out)
{
    char source[1024];
    const int n = snprintf(
        source, sizeof(source),
        "\\style(basic, font-family:\"Tinos\",font-size:12pt, align:start, hyphenate:false)\n"
        "\\document(style: basic)\n"
        "\\page(p,width:6in,height:4in,bleed:0in){\n"
        "  \\frame(f,x:1in,y:1in,along:%s%s)\n"
        "}\n"
        "\\story(s,through:[f]){%s}\n",
        along, options, body);
    CHECK(n > 0 && (size_t)n < sizeof(source));
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, &graph) == LITRYN_OK &&
          graph.result && graph.outcome == LITRYN_PUBLISHING_READY);
    litryn_document_request dq = document_request(&f);
    dq.document.publishing = graph.result;
    litryn_document_report document;
    CHECK(litryn_document_evaluate(litryn_allocator_system(), &dq, &document) == LITRYN_OK &&
          document.result);
    litryn_composition_spec policy;
    CHECK(litryn_document_composition(document.result, &policy) == LITRYN_OK);
    test_allocator_state fonts_memory = {0};
    test_allocator_state memory = {0};
    litryn_font_opentype *fonts;
    CHECK(open_fonts(&fonts_memory, &fonts, 0));
    litryn_typesetting_harfbuzz_context hb = {.allocator = test_allocator_make(&memory)};
    litryn_text_layout_request q = layout_input(
        litryn_content_realization_items(litryn_document_realization(document.result)), fonts, &hb);
    litryn_text_layout_frames frames = {.publishing = graph.result};
    q.frames = &frames;
    q.composition = &policy;
    q.page_extent = 0;
    litryn_text_layout_report report;
    CHECK(litryn_text_layout(test_allocator_make(&memory), &q, &report) == LITRYN_OK &&
          report.display && report.phase == LITRYN_TEXT_LAYOUT_READY);
    litryn_text_display_view view;
    CHECK(litryn_text_display_get(report.display, &view) == LITRYN_OK && view.draw_count <= 96);
    *out = (path_set){.glyphs = view.draw_count, .lines = view.line_count};
    for (size_t i = 0; i < view.line_count; ++i)
    {
        out->along |= litryn_text_display_line_placed(&view, i)->turned;
    }
    for (size_t i = 0; i < view.draw_count; ++i)
    {
        const litryn_text_draw d = litryn_text_display_draw_at(&view, i);
        const litryn_text_draw_style st = litryn_text_display_style_at(&view, d.style);
        const litryn_text_display_cluster c =
            litryn_text_display_cluster_at(&view, d.geometry.cluster);
        const litryn_layout_unit middle =
            c.geometry.inline_start + (c.geometry.inline_end - c.geometry.inline_start) / 2;
        out->x[i] = (double)d.geometry.inline_origin / 4294967296.0;
        out->y[i] = (double)d.geometry.block_origin / 4294967296.0;
        out->tx[i] = (double)st.axes[0] / 4294967296.0;
        out->ty[i] = (double)st.axes[1] / 4294967296.0;
        out->cx[i] = (double)st.axes[2] / 4294967296.0;
        out->cy[i] = (double)st.axes[3] / 4294967296.0;
        out->middle[i] = (double)middle / 4294967296.0 - 1.0; /* From the frame's left, 1in. */
    }
    if (view.draw_count)
    {
        litryn_typesetting_face_metrics m;
        CHECK(litryn_font_opentype_face_metrics(
                  fonts, litryn_text_display_draw_at(&view, 0).geometry.face, &m) == LITRYN_OK &&
              m.units_per_em);
        out->ascender = (double)m.ascent * 12.0 / 72.0 / m.units_per_em;
        out->descender = (double)m.descent * 12.0 / 72.0 / m.units_per_em;
    }
    litryn_text_display_destroy(report.display);
    litryn_document_destroy(document.result);
    litryn_document_report_release(&document);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    litryn_font_opentype_destroy(fonts);
    CHECK(!memory.live_count && !memory.metadata_error && !fonts_memory.live_count &&
          !fonts_memory.metadata_error);
    return true;
}

/* A place `at` inches along the polyline `points` (x, y pairs from the frame's origin, 1in, 1in),
 * walked here in binary64 with its own lengths: the oracle of text on a path. */
static void walk_path(const double *points, size_t count, double at, double place[2],
                      double turn[2])
{
    double start = 0;
    for (size_t k = 0; k + 1 < count; ++k)
    {
        const double dx = points[2 * k + 2] - points[2 * k],
                     dy = points[2 * k + 3] - points[2 * k + 1];
        const double length = sqrt(dx * dx + dy * dy);
        if (at < start + length || k + 2 == count)
        {
            place[0] = 1.0 + points[2 * k] + dx * (at - start) / length;
            place[1] = 1.0 + points[2 * k + 1] + dy * (at - start) / length;
            turn[0] = dx / length;
            turn[1] = dy / length;
            return;
        }
        start += length;
    }
}

/* The ellipse \ellipse(width: 3in, height: 2in) draws from its frame's origin (1in, 1in): from its
 * right end, downward first (y down), walked here densely in binary64 along its true curve, the
 * oracle of a closed, curved path (the path itself is four cubics flattened to chords). */
static void walk_ellipse(double at, double place[2], double turn[2])
{
    const double pi = 3.14159265358979323846;
    double t = 0, travelled = 0, x = 1.0 + 3.0, y = 1.0 + 1.0;
    for (int k = 1; k <= 200000; ++k)
    {
        const double u = 2 * pi * k / 200000;
        const double nx = 1.0 + 1.5 + 1.5 * cos(u), ny = 1.0 + 1.0 + 1.0 * sin(u);
        const double step = sqrt((nx - x) * (nx - x) + (ny - y) * (ny - y));
        if (travelled + step >= at)
        {
            const double f = (at - travelled) / step;
            place[0] = x + (nx - x) * f;
            place[1] = y + (ny - y) * f;
            turn[0] = (nx - x) / step;
            turn[1] = (ny - y) / step;
            return;
        }
        travelled += step;
        x = nx;
        y = ny;
        t = u;
    }
    (void)t;
    place[0] = x;
    place[1] = y;
    turn[0] = 0;
    turn[1] = 1;
}

/* Each glyph of `bent` where the walk puts it: its offset from its cluster's middle and the
 * baseline in `straight` (a line along a straight path of the same reach from (1in, 1in)), turned
 * to the walk's direction at the middle's distance (from `start`, or back from `end`). */
static bool path_glyphs_walked(const path_set *straight, const path_set *bent, double start,
                               double end, bool bottom, void (*walk)(double, double[2], double[2]),
                               double tolerance, double turn_tolerance, const char *name)
{
    CHECK(bent->glyphs == straight->glyphs);
    for (size_t i = 0; i < bent->glyphs; ++i)
    {
        const double u = straight->x[i] - 1.0 - straight->middle[i], v = straight->y[i] - 1.0;
        double place[2], turn[2];
        walk(bottom ? end - straight->middle[i] : start + straight->middle[i], place, turn);
        if (bottom)
        {
            turn[0] = -turn[0];
            turn[1] = -turn[1];
        }
        const double x = place[0] + turn[0] * u - turn[1] * v;
        const double y = place[1] + turn[1] * u + turn[0] * v;
        if (fabs(bent->x[i] - x) > tolerance || fabs(bent->y[i] - y) > tolerance ||
            fabs(bent->tx[i] - turn[0]) > turn_tolerance ||
            fabs(bent->ty[i] - turn[1]) > turn_tolerance)
        {
            fprintf(stderr,
                    "%s glyph %zu: (%.9f, %.9f) turned (%.9f, %.9f), oracle (%.9f, %.9f) "
                    "turned (%.9f, %.9f)\n",
                    name, i, bent->x[i], bent->y[i], bent->tx[i], bent->ty[i], x, y, turn[0],
                    turn[1]);
            return false;
        }
    }
    return true;
}

static const double zigzag_points[] = {0, 0, 1.5, 0.5, 3, 0, 4, 0.75};

static void walk_zigzag(double at, double place[2], double turn[2])
{
    walk_path(zigzag_points, 4, at, place, turn);
}

/* Text on a path: every glyph of a line set along a zigzag stands where
 * an independent walk of the path in binary64 puts it, from the same line set along a straight
 * path of the same reach: its cluster's middle at that distance along the path, its offset from
 * there turned to the chord, read forwards (path-side: top) and backwards (bottom); a second
 * paragraph is not set on the path, which holds one line. */
static bool path_text_places(void)
{
    static const char body[] = "Along the quay the boats lie";
    static const double zig[] = {0, 0, 1.5, 0.5, 3, 0, 4, 0.75};
    path_set straight, bent;
    CHECK(path_layout("\\path{\\move(x:0in,y:0in) \\to(x:5in,y:0in)}", ",path-end:3.5in", body,
                      &straight));
    CHECK(straight.along && straight.lines == 1 && straight.glyphs > 10);
    for (int side = 0; side < 2; ++side)
    {
        CHECK(path_layout("\\path{\\move(x:0in,y:0in) \\to(x:1.5in,y:0.5in) \\to(x:3in,y:0in) "
                          "\\to(x:4in,y:0.75in)}",
                          side ? ",path-start:0.2in,path-end:3.7in,path-side:bottom"
                               : ",path-end:3.5in",
                          body, &bent));
        CHECK(bent.glyphs == straight.glyphs && bent.lines == 1);
        for (size_t i = 0; i < bent.glyphs; ++i)
        {
            /* The straight line's glyph offsets from its cluster's middle and its baseline, 1in. */
            const double u = straight.x[i] - 1.0 - straight.middle[i], v = straight.y[i] - 1.0;
            const double at = side ? 3.7 - straight.middle[i] : straight.middle[i];
            double place[2], turn[2];
            walk_path(zig, 4, at, place, turn);
            if (side)
            {
                turn[0] = -turn[0];
                turn[1] = -turn[1];
            }
            const double x = place[0] + turn[0] * u - turn[1] * v;
            const double y = place[1] + turn[1] * u + turn[0] * v;
            if (fabs(bent.x[i] - x) > 1e-6 || fabs(bent.y[i] - y) > 1e-6 ||
                fabs(bent.tx[i] - turn[0]) > 1e-6 || fabs(bent.ty[i] - turn[1]) > 1e-6)
            {
                fprintf(stderr,
                        "path glyph %zu side %d: (%.9f, %.9f) turned (%.9f, %.9f), "
                        "oracle (%.9f, %.9f) turned (%.9f, %.9f)\n",
                        i, side, bent.x[i], bent.y[i], bent.tx[i], bent.ty[i], x, y, turn[0],
                        turn[1]);
                return false;
            }
        }
    }
    /* Curved and closed: along an ellipse, against its true curve walked densely (the chords
     * within 1/4096in of four cubics near it), forwards and backwards; a glyph turns to its chord,
     * within half a chord's turn of the curve's tangent (about 0.02 radian here). */
    CHECK(path_layout("\\ellipse(width:3in,height:2in)", ",path-end:3.5in", body, &bent));
    CHECK(path_glyphs_walked(&straight, &bent, 0, 3.5, false, walk_ellipse, 4e-3, 3e-2, "ellipse"));
    CHECK(path_layout("\\ellipse(width:3in,height:2in)",
                      ",path-start:1in,path-end:4.5in,path-side:bottom", body, &bent));
    CHECK(path_glyphs_walked(&straight, &bent, 1, 4.5, true, walk_ellipse, 4e-3, 3e-2,
                             "ellipse backwards"));
    /* Past its reach: a word longer than the reach runs on along the path past path-end, and,
     * read backwards from a reach at the path's start, before the path's start along its first
     * chord followed back. */
    static const char overfull[] = "Overflowingharbourwalls";
    path_set short_line;
    CHECK(path_layout("\\path{\\move(x:0in,y:0in) \\to(x:5in,y:0in)}", ",path-end:0.6in", overfull,
                      &short_line));
    CHECK(short_line.glyphs > 10 && short_line.middle[short_line.glyphs - 1] > 1.0);
    CHECK(path_layout("\\path{\\move(x:0in,y:0in) \\to(x:1.5in,y:0.5in) \\to(x:3in,y:0in) "
                      "\\to(x:4in,y:0.75in)}",
                      ",path-start:1.2in,path-end:1.8in", overfull, &bent));
    CHECK(path_glyphs_walked(&short_line, &bent, 1.2, 1.8, false, walk_zigzag, 1e-6, 1e-6,
                             "past path-end"));
    CHECK(path_layout("\\path{\\move(x:0in,y:0in) \\to(x:1.5in,y:0.5in) \\to(x:3in,y:0in) "
                      "\\to(x:4in,y:0.75in)}",
                      ",path-end:0.6in,path-side:bottom", overfull, &bent));
    CHECK(path_glyphs_walked(&short_line, &bent, 0, 0.6, true, walk_zigzag, 1e-6, 1e-6,
                             "before the start"));
    /* A second paragraph has no second line on the path: one frame holds one line. */
    CHECK(path_layout("\\path{\\move(x:0in,y:0in) \\to(x:5in,y:0in)}", ",path-end:3.5in",
                      "Along the quay\n\nthe boats lie", &bent));
    CHECK(bent.lines == 1);
    puts("PASS text on a path: every glyph where an independent walk of the path puts it, along a "
         "zigzag and a closed ellipse, read forwards and backwards, past its reach and before its "
         "start");
    return true;
}

/* path-align: the line standing on the path is the baseline, the
 * ascender line (the face's ascender at size above it: the text hangs from the path), the
 * descender line (the text stands on it) or midway, so every glyph stands where the walk puts it
 * from its offset to that line, along a zigzag read forwards and backwards. */
static bool path_text_aligns(void)
{
    static const char body[] = "Along the quay the boats lie";
    static const char *const aligns[] = {"baseline", "center", "ascender", "descender"};
    static const char zigzag[] = "\\path{\\move(x:0in,y:0in) \\to(x:1.5in,y:0.5in) "
                                 "\\to(x:3in,y:0in) \\to(x:4in,y:0.75in)}";
    path_set straight, bent;
    CHECK(path_layout("\\path{\\move(x:0in,y:0in) \\to(x:5in,y:0in)}", ",path-end:3.5in", body,
                      &straight));
    CHECK(straight.ascender > 0.1 && straight.descender > 0.02);
    for (size_t a = 0; a < 4; ++a)
    {
        /* How far below the path the baseline stands. */
        const double below = a == 0   ? 0
                             : a == 2 ? straight.ascender
                             : a == 3 ? -straight.descender
                                      : (straight.ascender - straight.descender) / 2;
        for (int side = 0; side < 2; ++side)
        {
            char options[128];
            CHECK(snprintf(options, sizeof(options), "%s,path-align:%s",
                           side ? ",path-start:0.2in,path-end:3.7in,path-side:bottom"
                                : ",path-end:3.5in",
                           aligns[a]) > 0);
            CHECK(path_layout(zigzag, options, body, &bent));
            CHECK(bent.glyphs == straight.glyphs && bent.lines == 1);
            for (size_t i = 0; i < bent.glyphs; ++i)
            {
                const double u = straight.x[i] - 1.0 - straight.middle[i],
                             v = straight.y[i] - 1.0 + below;
                double place[2], turn[2];
                walk_zigzag(side ? 3.7 - straight.middle[i] : straight.middle[i], place, turn);
                if (side)
                {
                    turn[0] = -turn[0];
                    turn[1] = -turn[1];
                }
                const double x = place[0] + turn[0] * u - turn[1] * v;
                const double y = place[1] + turn[1] * u + turn[0] * v;
                if (fabs(bent.x[i] - x) > 1e-6 || fabs(bent.y[i] - y) > 1e-6)
                {
                    fprintf(stderr,
                            "path-align %s side %d glyph %zu: (%.9f, %.9f), oracle (%.9f, %.9f)\n",
                            aligns[a], side, i, bent.x[i], bent.y[i], x, y);
                    return false;
                }
            }
        }
    }
    puts("PASS path-align: the baseline, ascender line, descender line or midway stands on the "
         "path, every glyph where the walk puts it, forwards and backwards");
    return true;
}

static const double steep_points[] = {0, 0, 0.5, 1.5, 0.5, 4.0};

static void walk_steep(double at, double place[2], double turn[2])
{
    walk_path(steep_points, 3, at, place, turn);
}

/* path-effect: each cluster's axes from the definition in binary64, t
 * the walk's direction (reversed backwards), n = (-ty, tx), s the sign of tx: skew (t, (0, s)),
 * ribbon ((s, 0), n), stair upright, gravity its block axis g the unit vector from its place to
 * the centre of the path's bounds, negated where g . n < 0, its inline axis (gy, -gx); every glyph
 * at its place plus its offsets from the cluster's middle and baseline through those axes. */
static bool path_effect_walked(const path_set *straight, const path_set *bent, double start,
                               double end, bool bottom, void (*walk)(double, double[2], double[2]),
                               unsigned effect, const double centre[2], const char *name)
{
    CHECK(bent->glyphs == straight->glyphs && bent->lines == 1);
    for (size_t i = 0; i < bent->glyphs; ++i)
    {
        const double u = straight->x[i] - 1.0 - straight->middle[i], v = straight->y[i] - 1.0;
        double place[2], t[2];
        walk(bottom ? end - straight->middle[i] : start + straight->middle[i], place, t);
        if (bottom)
        {
            t[0] = -t[0];
            t[1] = -t[1];
        }
        const double n[2] = {-t[1], t[0]}, s = t[0] < 0 ? -1 : 1;
        double a[2] = {t[0], t[1]}, b[2] = {n[0], n[1]};
        if (effect == 1)
        {
            b[0] = 0;
            b[1] = s;
        }
        else if (effect == 2)
        {
            a[0] = s;
            a[1] = 0;
        }
        else if (effect == 3)
        {
            a[0] = b[1] = 1;
            a[1] = b[0] = 0;
        }
        else if (effect == 4)
        {
            const double dx = centre[0] - place[0], dy = centre[1] - place[1];
            const double r = sqrt(dx * dx + dy * dy), sign = dx * n[0] + dy * n[1] < 0 ? -1 : 1;
            b[0] = sign * dx / r;
            b[1] = sign * dy / r;
            a[0] = b[1];
            a[1] = -b[0];
        }
        const double x = place[0] + a[0] * u + b[0] * v, y = place[1] + a[1] * u + b[1] * v;
        if (fabs(bent->x[i] - x) > 1e-6 || fabs(bent->y[i] - y) > 1e-6 ||
            fabs(bent->tx[i] - a[0]) > 1e-6 || fabs(bent->ty[i] - a[1]) > 1e-6 ||
            fabs(bent->cx[i] - b[0]) > 1e-6 || fabs(bent->cy[i] - b[1]) > 1e-6)
        {
            fprintf(stderr,
                    "%s glyph %zu: (%.9f, %.9f) axes (%.9f, %.9f, %.9f, %.9f), oracle (%.9f, "
                    "%.9f) axes (%.9f, %.9f, %.9f, %.9f)\n",
                    name, i, bent->x[i], bent->y[i], bent->tx[i], bent->ty[i], bent->cx[i],
                    bent->cy[i], x, y, a[0], a[1], b[0], b[1]);
            return false;
        }
    }
    return true;
}

/* The four effects besides rainbow along a zigzag, forwards and backwards, and along a path that
 * runs straight down (where skew and ribbon flatten a glyph to a line), each against
 * path_effect_walked's binary64 axes. */
static bool path_text_effects(void)
{
    static const char body[] = "Along the quay the boats lie";
    static const char *const effects[] = {"rainbow", "skew", "ribbon", "stair", "gravity"};
    static const char zigzag[] = "\\path{\\move(x:0in,y:0in) \\to(x:1.5in,y:0.5in) "
                                 "\\to(x:3in,y:0in) \\to(x:4in,y:0.75in)}";
    static const char steep[] =
        "\\path{\\move(x:0in,y:0in) \\to(x:0.5in,y:1.5in) \\to(x:0.5in,y:4in)}";
    /* The centres of their bounds, from the frame's origin (1in, 1in). */
    static const double zigzag_centre[2] = {1.0 + 2.0, 1.0 + 0.375},
                        steep_centre[2] = {1.0 + 0.25, 1.0 + 2.0};
    path_set straight, bent;
    CHECK(path_layout("\\path{\\move(x:0in,y:0in) \\to(x:5in,y:0in)}", ",path-end:3.4in", body,
                      &straight));
    for (unsigned e = 0; e < 5; ++e)
    {
        for (int side = 0; side < 2; ++side)
        {
            char options[160], name[64];
            CHECK(snprintf(options, sizeof(options), "%s,path-effect:%s",
                           side ? ",path-start:0.3in,path-end:3.7in,path-side:bottom"
                                : ",path-end:3.4in",
                           effects[e]) > 0);
            snprintf(name, sizeof(name), "%s along a zigzag, side %d", effects[e], side);
            CHECK(path_layout(zigzag, options, body, &bent));
            CHECK(path_effect_walked(&straight, &bent, side ? 0.3 : 0, side ? 3.7 : 3.4, side,
                                     walk_zigzag, e, zigzag_centre, name));
            snprintf(name, sizeof(name), "%s down a steep path, side %d", effects[e], side);
            CHECK(path_layout(steep, options, body, &bent));
            CHECK(path_effect_walked(&straight, &bent, side ? 0.3 : 0, side ? 3.7 : 3.4, side,
                                     walk_steep, e, steep_centre, name));
        }
    }
    puts("PASS path-effect: skew, ribbon, stair and gravity stand every glyph in the axes their "
         "definitions give, forwards and backwards, along a zigzag and straight down");
    return true;
}

/* An authored soft hyphen (U+00AD, written `\\-` in text) is a break whether or not the paragraph
 * hyphenates; taken, it shows as U+2010 at the line's end, and untaken it shows nothing. A word
 * holding one breaks only there. */
static bool soft_hyphens_break_words(void)
{
    char text[512];
    size_t lines;
    /* "incomprehensibilities" does not fit after "Long words:" on a 1.6in line; it breaks at its
     * soft hyphen. */
    for (int hyphenate = 0; hyphenate < 2; ++hyphenate)
    {
        CHECK(frame_lines(hyphenate ? "hyphenate: true" : "hyphenate: false", "1.6in",
                          "Long words: incompre\xc2\xadhensibilities", text, sizeof(text), &lines));
        CHECK(lines == 2 && !strcmp(text, "Long words: incompre\xe2\x80\x90\nhensibilities"));
    }
    /* With room, the soft hyphen stays on its line and shows nothing. */
    CHECK(frame_lines("hyphenate: false", "4in", "Long words: incompre\xc2\xadhensibilities", text,
                      sizeof(text), &lines));
    CHECK(lines == 1 && !strcmp(text, "Long words: incompre\xc2\xadhensibilities"));
    /* Hyphenation alone breaks the word where its patterns allow; with a soft hyphen early in
     * the word, only there. */
    CHECK(frame_lines("hyphenate: true", "1.6in", "Long words: incomprehensibilities", text,
                      sizeof(text), &lines));
    CHECK(lines == 2 && strstr(text, "\xe2\x80\x90\n") && strncmp(text, "Long words: in\xe2", 15));
    CHECK(frame_lines("hyphenate: true", "1.6in",
                      "Long words: in\xc2\xad"
                      "comprehensibilities",
                      text, sizeof(text), &lines));
    CHECK(lines == 2 && !strcmp(text, "Long words: in\xe2\x80\x90\ncomprehensibilities"));
    puts("PASS soft hyphens: a break with hyphenation on or off, U+2010 when taken, nothing "
         "when not; a word holding one breaks only there");
    return true;
}

/* One line of `body` in a 4in frame under `stops`: each draw's inline origin and advance,
 * relative to the line's content start, and its glyph. */
static bool tab_glyphs(const char *stops, const char *body, litryn_layout_unit *origin,
                       litryn_layout_unit *advance, litryn_u32 *glyph, size_t capacity,
                       size_t *count)
{
    char source[1024];
    const int n =
        snprintf(source, sizeof(source),
                 "\\style(basic, font-family:\"Tinos\",font-size:12pt, align:start)\n"
                 "\\document(style: basic)\n"
                 "\\style(tabs, %s)\n"
                 "\\page(p,width:6in,height:4in,bleed:0in){\n"
                 "  \\frame(f,x:1in,y:1in,width:4in,height:2in,inset:0in,gutter:0in,columns:1)\n"
                 "}\n"
                 "\\story(s,through:[f]){\\block(tabs){%s}}\n",
                 stops, body);
    CHECK(n > 0 && (size_t)n < sizeof(source));
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, &graph) == LITRYN_OK &&
          graph.result && graph.outcome == LITRYN_PUBLISHING_READY);
    litryn_document_request dq = document_request(&f);
    dq.document.publishing = graph.result;
    litryn_document_report document;
    CHECK(litryn_document_evaluate(litryn_allocator_system(), &dq, &document) == LITRYN_OK &&
          document.result);
    litryn_composition_spec policy;
    CHECK(litryn_document_composition(document.result, &policy) == LITRYN_OK);
    test_allocator_state fonts_memory = {0};
    test_allocator_state memory = {0};
    litryn_font_opentype *fonts;
    CHECK(open_fonts(&fonts_memory, &fonts, 0));
    litryn_typesetting_harfbuzz_context hb = {.allocator = test_allocator_make(&memory)};
    litryn_text_layout_request q = layout_input(
        litryn_content_realization_items(litryn_document_realization(document.result)), fonts, &hb);
    litryn_text_layout_frames frames = {.publishing = graph.result};
    q.frames = &frames;
    q.composition = &policy;
    q.page_extent = 0;
    litryn_text_layout_report report;
    CHECK(litryn_text_layout(test_allocator_make(&memory), &q, &report) == LITRYN_OK &&
          report.display && report.phase == LITRYN_TEXT_LAYOUT_READY && report.placed_lines == 1);
    litryn_text_display_view view;
    CHECK(litryn_text_display_get(report.display, &view) == LITRYN_OK && view.line_count == 1 &&
          view.draw_count <= capacity);
    const litryn_layout_unit start = litryn_text_display_line_placed(&view, 0)->inline_origin;
    for (size_t i = 0; i < view.draw_count; ++i)
    {
        const litryn_text_draw d = litryn_text_display_draw_at(&view, i);
        origin[i] = d.geometry.inline_origin - start;
        advance[i] = d.geometry.inline_advance;
        glyph[i] = d.geometry.glyph;
    }
    *count = view.draw_count;
    litryn_text_display_destroy(report.display);
    litryn_document_destroy(document.result);
    litryn_document_report_release(&document);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    litryn_font_opentype_destroy(fonts);
    CHECK(!memory.live_count && !memory.metadata_error && !fonts_memory.live_count &&
          !fonts_memory.metadata_error);
    return true;
}

static bool tab_draws(const char *stops, const char *body, litryn_layout_unit *origin,
                      litryn_layout_unit *advance, size_t capacity, size_t *count)
{
    litryn_u32 glyph[256];
    CHECK(capacity <= 256);
    return tab_glyphs(stops, body, origin, advance, glyph, capacity, count);
}

/* Tabs (LANGUAGE §4): the text after a tab starts at the next stop, measured from the line's
 * content start: the explicit `tab-stops` first, then every `tab-size`; at an end stop it ends
 * there, at a centre stop it is centred on it, and `at: end` is the line's end. Spaces beside a
 * tab merge into it. Each distance is this test's own arithmetic over the stops written. */
static bool tab_stops_place_text(void)
{
    const litryn_layout_unit inch = LITRYN_LAYOUT_ONE_INCH;
    litryn_layout_unit at[32], width[32];
    size_t n = 0;
    /* A, tab, B, tab, C, tab, D: the spaces around the second tab merged into it. */
    CHECK(tab_draws("tab-stops: [1in, 2in], tab-size: 0.5in", "A\\tab B \\tab C\\tab D", at, width,
                    32, &n));
    CHECK(n == 7 && at[0] == 0 && at[2] == inch && at[4] == 2 * inch &&
          at[6] == 2 * inch + inch / 2);
    /* N a m e, tab, 1 2, tab, m i d, tab, 3 . 5 0. */
    CHECK(tab_draws("tab-stops: [(at: 2in, align: end), (at: 3in, align: center), "
                    "(at: end, align: end)]",
                    "Name\\tab 12\\tab mid\\tab 3.50", at, width, 32, &n));
    CHECK(n == 16);
    CHECK(at[6] + width[6] == 2 * inch);                         /* "12" ends at 2in. */
    CHECK(at[8] + (at[10] + width[10] - at[8]) / 2 == 3 * inch); /* "mid" centred on 3in. */
    CHECK(at[15] + width[15] == 4 * inch);                       /* "3.50" ends at the end. */
    /* A decimal stop: the full stop at 2in; with none, the number ends there. */
    CHECK(tab_draws("tab-stops: [(at: 2in, align: decimal)]", "A\\tab 12.50", at, width, 32, &n));
    CHECK(n == 7 && at[4] == 2 * inch); /* A, tab, 1 2 . 5 0. */
    CHECK(tab_draws("tab-stops: [(at: 2in, align: decimal)]", "A\\tab 125", at, width, 32, &n));
    CHECK(n == 5 && at[4] + width[4] == 2 * inch);
    /* Any number of stops: thirteen, a quarter inch apart, each letter at its own. */
    CHECK(tab_draws("tab-stops: [0.25in, 0.5in, 0.75in, 1in, 1.25in, 1.5in, 1.75in, 2in, 2.25in, "
                    "2.5in, 2.75in, 3in, 3.25in]",
                    "A\\tab B\\tab C\\tab D\\tab E\\tab F\\tab G\\tab H\\tab I\\tab J\\tab K\\tab "
                    "L\\tab M\\tab N",
                    at, width, 32, &n));
    CHECK(n == 27);
    for (size_t k = 0; k < 14; ++k)
    {
        CHECK(at[2 * k] == (litryn_layout_unit)k * inch / 4);
    }
    /* A tab inside \\verbatim is a tab: B at the default stop, where \\tab puts it in text of
     * code's size. */
    CHECK(tab_draws("tab-stops: [], font-size: 0.85em", "A\\tab B", at, width, 32, &n));
    CHECK(n == 3 && at[2] > 0);
    const litryn_layout_unit stop = at[2];
    CHECK(tab_draws("tab-stops: []", "\\verbatim{A\tB}", at, width, 32, &n));
    CHECK(n == 3 && at[2] == stop);
    puts("PASS tabs: text at each stop, ending at end stops, centred on centre stops, on its "
         "decimal point at decimal stops, any number of stops; verbatim tabs");
    return true;
}

/* Whether one of the n draws shows glyph g with its left edge at `left` (or, when `right`, its
 * right edge there). */
static bool draw_edge(const litryn_layout_unit *at, const litryn_layout_unit *width,
                      const litryn_u32 *glyph, size_t n, litryn_u32 g, litryn_layout_unit edge,
                      bool right)
{
    for (size_t i = 0; i < n; ++i)
    {
        if (glyph[i] == g && (right ? at[i] + width[i] : at[i]) == edge)
        {
            return true;
        }
    }
    return false;
}

/* Tabs in a right-to-left paragraph (LANGUAGE §4, §6): stops are measured from the line's
 * start edge, its right one, so each stop's text starts there and runs leftward, `at: end` is the
 * left edge, a decimal stop's full stop has its edge facing the tab at the stop whichever way the
 * number itself runs, and a leader's grid counts from the right. In a left-to-right paragraph, a
 * right-to-left number's full stop stands the same way. Every line here is filled by an end stop,
 * so its content start is the frame's left edge; each place is this test's own arithmetic. */
static bool tab_stops_mirror_right_to_left(void)
{
    const litryn_layout_unit inch = LITRYN_LAYOUT_ONE_INCH;
    litryn_layout_unit at[256], width[256];
    litryn_u32 glyph[256];
    size_t n = 0;
    /* The glyphs of A, B, the full stop and 2, and the full stop's width. */
    CHECK(tab_glyphs("tab-stops: []", "AB.2", at, width, glyph, 256, &n));
    CHECK(n == 4);
    const litryn_u32 a = glyph[0], b = glyph[1], dot = glyph[2], two = glyph[3];
    const litryn_layout_unit dot_width = width[2];
    /* A at the right edge, B ending at the stop 1in from it, 12 starting at the left edge. */
    CHECK(tab_glyphs("direction: rtl, tab-stops: [1in, (at: end, align: end)]", "A\\tab B\\tab 12",
                     at, width, glyph, 256, &n));
    CHECK(n == 6 && draw_edge(at, width, glyph, n, a, 4 * inch, true) &&
          draw_edge(at, width, glyph, n, b, 3 * inch, true));
    for (size_t i = 0; i < n; ++i)
    {
        CHECK(at[i] >= 0 && at[i] + width[i] <= 4 * inch);
    }
    CHECK(draw_edge(at, width, glyph, n, glyph[0] == two ? glyph[1] : glyph[0], 0, false));
    /* `left` and `right` put that side of the text at the stop in either direction. */
    for (unsigned k = 0; k < 4; ++k)
    {
        const bool rtl = k >= 2, right = k & 1u;
        char stops[96];
        snprintf(stops, sizeof(stops), "%stab-stops: [(at: 2in, align: %s), (at: end, align: end)]",
                 rtl ? "direction: rtl, " : "", right ? "right" : "left");
        CHECK(tab_glyphs(stops, "A\\tab B\\tab 12", at, width, glyph, 256, &n));
        CHECK(n == 6 && draw_edge(at, width, glyph, n, b, 2 * inch, right));
    }
    /* A decimal stop 2in from the right: 12.5 runs left to right, so its full stop's right edge,
     * the one facing the tab, stands there (two digits on one side, one on the other, so the
     * sides differ); 12.50 in a left-to-right paragraph has its left. */
    CHECK(tab_glyphs("direction: rtl, tab-stops: [(at: 2in, align: decimal), (at: end, "
                     "align: end)]",
                     "A\\tab 12.5\\tab B", at, width, glyph, 256, &n));
    CHECK(draw_edge(at, width, glyph, n, dot, 2 * inch, true) &&
          draw_edge(at, width, glyph, n, b, 0, false));
    CHECK(tab_glyphs("tab-stops: [(at: 2in, align: decimal)]", "A\\tab 12.50", at, width, glyph,
                     256, &n));
    CHECK(draw_edge(at, width, glyph, n, dot, 2 * inch, false));
    /* Hebrew in a left-to-right paragraph runs right to left: its full stop's left edge, facing
     * the tab, at the stop, the letters logically before it to its right. */
    CHECK(tab_glyphs("tab-stops: [(at: 2in, align: decimal)]", "A\\tab \xd7\x90\xd7\x91.\xd7\x92",
                     at, width, glyph, 256, &n));
    CHECK(draw_edge(at, width, glyph, n, dot, 2 * inch, false));

    /* Several runs after a decimal tab, each measured on the page: Hebrew text with its full
     * stop in a right-to-left paragraph (its letters before it on the tab's side); a number
     * after Hebrew in a left-to-right paragraph (the Hebrew group shows the number first, so
     * only 12 stands before the full stop); Hebrew whose full stop a later number follows (that
     * number on the tab's side); Hebrew then a number in a right-to-left paragraph (the Hebrew
     * and the 5 on the tab's side). */
    static const struct
    {
        const char *stops, *body;
        bool right;
    } decimals[] = {
        {"direction: rtl, tab-stops: [(at: 2in, align: decimal), (at: end, align: end)]",
         "\xd7\x90\\tab \xd7\x90\xd7\x91.\xd7\x92\xd7\x93\xd7\x94\\tab B", true},
        {"tab-stops: [(at: 2in, align: decimal)]", "A\\tab \xd7\x90\xd7\x91 12.5", false},
        {"tab-stops: [(at: 2in, align: decimal)]", "A\\tab \xd7\x90\xd7\x91. 12", false},
        {"direction: rtl, tab-stops: [(at: 2in, align: decimal), (at: end, align: end)]",
         "\xd7\x90\\tab \xd7\x90\xd7\x91 12.5\\tab B", true},
    };

    for (size_t i = 0; i < sizeof(decimals) / sizeof(*decimals); ++i)
    {
        CHECK(tab_glyphs(decimals[i].stops, decimals[i].body, at, width, glyph, 256, &n));
        CHECK(draw_edge(at, width, glyph, n, dot, 2 * inch, decimals[i].right));
    }
    /* With letter spacing, the full stop's box, its glyph and its own spacing (logically after
     * it), has its edge facing the tab at the stop: in a right-to-left paragraph, 12.2's spacing
     * after the full stop lies on its right, so the 2 after it starts at the stop; for Hebrew in
     * a left-to-right one, the spacing lies on the full stop's left, so the gimel before it (the
     * line's last letter, which takes none) ends at the stop. */
    CHECK(tab_glyphs("direction: rtl, tracking: 0.05em, tab-stops: [(at: 2in, align: decimal), "
                     "(at: end, align: end)]",
                     "A\\tab 12.2\\tab B", at, width, glyph, 256, &n));
    CHECK(draw_edge(at, width, glyph, n, two, 2 * inch, false) &&
          !draw_edge(at, width, glyph, n, dot, 2 * inch, true));
    CHECK(tab_glyphs("tab-stops: []", "\xd7\x92", at, width, glyph, 256, &n));
    CHECK(n == 1);
    const litryn_u32 gimel = glyph[0];
    CHECK(tab_glyphs("tracking: 0.05em, tab-stops: [(at: 2in, align: decimal)]",
                     "A\\tab \xd7\x90\xd7\x91.\xd7\x92", at, width, glyph, 256, &n));
    CHECK(draw_edge(at, width, glyph, n, gimel, 2 * inch, true) &&
          !draw_edge(at, width, glyph, n, dot, 2 * inch, false));

    /* The line search measures a decimal stop's text as the composed line places it: Hebrew
     * whose eight letters before its full stop stand after it on the page, so the line reaches
     * past the stop by those letters, and a number in a right-to-left paragraph whose seven
     * digits before its full stop stand beyond it. Each fits a wide frame on one line and breaks
     * in one too narrow for the placed line, though wide enough for the logical measure, with
     * the paragraph composer and the line-by-line one (the index's tabbed widths). */
    static const struct
    {
        const char *settings, *body;
    } fits[] = {
        {"tab-stops: [(at: 2in, align: decimal)]",
         "A\\tab \xd7\x90\xd7\x91\xd7\x92\xd7\x93\xd7\x94\xd7\x95\xd7\x96\xd7\x97."
         "\xd7\x98 xxxx yy"},
        {"direction: rtl, tab-stops: [(at: 2in, align: decimal)]",
         "\xd7\x90\\tab 1234567.8 \xd7\x90\xd7\x91 \xd7\x92\xd7\x93"},
        {"composer: line, tab-stops: [(at: 2in, align: decimal)]",
         "A\\tab \xd7\x90\xd7\x91\xd7\x92\xd7\x93\xd7\x94\xd7\x95\xd7\x96\xd7\x97."
         "\xd7\x98 xxxx yy"},
        {"composer: line, direction: rtl, tab-stops: [(at: 2in, align: decimal)]",
         "\xd7\x90\\tab 1234567.8 \xd7\x90\xd7\x91 \xd7\x92\xd7\x93"},
    };

    for (size_t i = 0; i < sizeof(fits) / sizeof(*fits); ++i)
    {
        char shown[256];
        size_t lines = 0;
        CHECK(frame_lines(fits[i].settings, "3.5in", fits[i].body, shown, sizeof(shown), &lines));
        CHECK(lines == 1);
        CHECK(frame_lines(fits[i].settings, "2.9in", fits[i].body, shown, sizeof(shown), &lines));
        CHECK(lines == 2);
    }
    /* A left-to-right paragraph of Hebrew: the tab between Hebrew letters stands at the
     * paragraph's level, so its stop is 1in from the left, the Hebrew after it starting there
     * (its logically last letter, dalet, leftmost), and its leader's grid counts from the left. */
    CHECK(tab_glyphs("tab-stops: []", "\xd7\x93", at, width, glyph, 256, &n));
    CHECK(n == 1);
    const litryn_u32 dalet = glyph[0];
    CHECK(tab_glyphs("direction: ltr, tab-stops: [(at: 1in, leader: \".\")]",
                     "\xd7\x90\xd7\x91\\tab \xd7\x92\xd7\x93", at, width, glyph, 256, &n));
    CHECK(draw_edge(at, width, glyph, n, dalet, inch, false));
    size_t grid = 0;
    for (size_t i = 0; i < n; ++i)
    {
        if (glyph[i] == dot)
        {
            CHECK(at[i] % dot_width == 0 && at[i] + dot_width <= inch);
            ++grid;
        }
    }
    CHECK(grid > 3);
    /* A full-stop leader between A at the right and B at the left: every dot on the grid of its
     * width counted from the right edge. */
    CHECK(tab_glyphs("direction: rtl, tab-stops: [(at: end, align: end, leader: \".\")]",
                     "A\\tab B", at, width, glyph, 256, &n));
    size_t dots = 0;
    for (size_t i = 0; i < n; ++i)
    {
        if (glyph[i] == dot)
        {
            CHECK((4 * inch - at[i]) % dot_width == 0);
            ++dots;
        }
    }
    CHECK(dots > 10 && draw_edge(at, width, glyph, n, b, 0, false));
    puts("PASS tabs in a right-to-left paragraph: stops from the right edge, at: end the left, a "
         "decimal stop's full stop facing the tab either way, leaders on a grid from the right");
    return true;
}

/* Leaders (LANGUAGE §4): the gap a tab opens before a stop with a leader holds as many whole
 * repetitions of the leader, in the tab's own font and size, as fit on a grid of the leader's
 * width counted from the line's content start; the rest of the gap stays empty, and nothing else
 * on the line moves. The leader's glyphs and widths are read from the same text set as ordinary
 * text; the counts are this test's own arithmetic. */
static bool tab_leaders_fill_gaps(void)
{
    const litryn_layout_unit inch = LITRYN_LAYOUT_ONE_INCH;
    litryn_layout_unit at[256], width[256];
    litryn_u32 glyph[256];
    size_t n = 0;
    /* A full stop, a space and a letter as text: the dot's and the space's glyphs, the dot's
     * width and a dot and a space's together. */
    CHECK(tab_glyphs("tab-stops: []", ". x", at, width, glyph, 256, &n));
    CHECK(n == 3 && at[0] == 0 && width[0] > 0 && width[1] > 0);
    const litryn_u32 dot = glyph[0], blank = glyph[1];
    const litryn_layout_unit w = width[0], pair = width[0] + width[1];
    /* Without a leader: A, the tab, B at 3in. */
    CHECK(tab_glyphs("tab-stops: [3in]", "A\\tab B", at, width, glyph, 256, &n));
    CHECK(n == 3 && at[2] == 3 * inch);
    const litryn_layout_unit tab = at[1], gap = width[1];
    const litryn_u32 b = glyph[2];
    /* With one: the same tab and B, and a dot at every multiple of its width from the first at
     * or after the tab to the last whose dot ends by 3in, each advancing nothing. */
    CHECK(
        tab_glyphs("tab-stops: [(at: 3in, leader: \".\")]", "A\\tab B", at, width, glyph, 256, &n));
    litryn_layout_unit first = (tab + w - 1) / w;
    size_t count = (size_t)((tab + gap) / w - first);
    CHECK(count > 10 && n == 3 + count && at[1] == tab && width[1] == gap &&
          at[n - 1] == 3 * inch && glyph[n - 1] == b);
    for (size_t k = 0; k < count; ++k)
    {
        CHECK(glyph[2 + k] == dot && width[2 + k] == 0 &&
              at[2 + k] == (first + (litryn_layout_unit)k) * w);
    }
    /* A leader of two glyphs before an end stop: each repetition a dot and a space wide, on that
     * grid, the space a dot's width after its dot; the price still ends at the line's end. */
    CHECK(tab_glyphs("tab-stops: [(at: end, align: end, leader: \". \")]", "A\\tab B", at, width,
                     glyph, 256, &n));
    first = (at[1] + pair - 1) / pair;
    count = (size_t)((at[1] + width[1]) / pair - first);
    CHECK(count > 10 && n == 3 + 2 * count && at[n - 1] + width[n - 1] == 4 * inch &&
          glyph[n - 1] == b);
    for (size_t k = 0; k < count; ++k)
    {
        CHECK(glyph[2 + 2 * k] == dot && glyph[3 + 2 * k] == blank &&
              at[2 + 2 * k] == (first + (litryn_layout_unit)k) * pair &&
              at[3 + 2 * k] == at[2 + 2 * k] + w);
    }
    /* A wider start moves no dot off the grid: leaders on successive lines line up. */
    CHECK(tab_glyphs("tab-stops: [(at: 3in, leader: \".\")]", "Wider text\\tab B", at, width, glyph,
                     256, &n));
    size_t k = 0;
    while (k < n && glyph[k] != dot)
    {
        ++k;
    }
    CHECK(k + 2 < n && at[k] % w == 0 && at[k] >= at[k - 1] && at[n - 1] == 3 * inch);
    /* None where no whole repetition fits: eight dots are wider than the line up to 0.3in. */
    CHECK(8 * w > 3 * inch / 10);
    CHECK(tab_glyphs("tab-stops: [(at: 0.3in, leader: \"........\")]", "A\\tab B", at, width, glyph,
                     256, &n));
    CHECK(n == 3 && glyph[2] == b);
    /* A leader of any length: twelve dots a repetition, each repetition on a grid of its width. */
    CHECK(tab_glyphs("tab-stops: [(at: 3in, leader: \"............\")]", "A\\tab B", at, width,
                     glyph, 256, &n));
    CHECK(n > 3 + 24 && (n - 3) % 12 == 0 && at[n - 1] == 3 * inch && glyph[n - 1] == b);
    const litryn_layout_unit repetition = at[14] - at[2];
    CHECK(repetition > 11 * w && at[2] % repetition == 0);
    for (k = 2; k + 1 < n; ++k)
    {
        CHECK(glyph[k] == dot && width[k] == 0);
        CHECK((k - 2) % 12 != 0 ||
              at[k] == at[2] + (litryn_layout_unit)((k - 2) / 12) * repetition);
    }
    /* None for a tab ending its line, nor at a stop without a leader before one with it. */
    CHECK(tab_glyphs("tab-stops: [(at: 3in, leader: \".\")]", "A\\tab", at, width, glyph, 256, &n));
    for (k = 0; k < n; ++k)
    {
        CHECK(glyph[k] != dot);
    }
    CHECK(tab_glyphs("tab-stops: [1in, (at: 3in, leader: \".\")]", "A\\tab B", at, width, glyph,
                     256, &n));
    CHECK(n == 3 && at[2] == inch);
    puts("PASS tab leaders of any length: whole repetitions in the tab's font on a grid from the "
         "line's start, "
         "none where none fits, at a line's end or at a stop without one");
    return true;
}

/* Drop caps (LANGUAGE §4): what a frame 4in wide at x 1in sets of `body` under the styles
 * `styles` (`probe` for the paragraphs that test), its lines and draws, copied. */
typedef struct cap_line
{
    size_t paragraph;
    litryn_layout_unit origin, advance, block_start, baseline, block_end;
} cap_line;

typedef struct cap_draw
{
    litryn_layout_unit x, y, advance;
    litryn_u32 color;
    litryn_quantity_length size;
    size_t line;
} cap_draw;

typedef struct cap_set
{
    cap_line lines[32];
    cap_draw draws[512];
    size_t line_count, draw_count;
    litryn_typesetting_face_metrics regular, bold;
    /* A refusal by shaping, where it stands. */
    litryn_typesetting_outcome refused;
    size_t refused_start, refused_length;
} cap_set;

/* The optimizer's complete traversal, the reference oracle, for the next cap_layout. */
static bool cap_reference;

/* With `metrics` false, the layout has no face metrics: caps take 0.7 em and the strut alone. */
static bool cap_layout_with(const char *styles, const char *frame, const char *body, bool metrics,
                            cap_set *out)
{
    char source[4096];
    const int n =
        snprintf(source, sizeof(source),
                 /* The drop cap geometry below was measured with spaces from 75% to 150%. */
                 "\\style(basic, font-family:\"Tinos\",font-size:12pt,align:justify,"
                 "word-spacing:(min:75%%,max:150%%))\n"
                 "\\document(style: basic)\n"
                 "%s\n"
                 "\\page(p,width:6in,height:6in,bleed:0in){\n"
                 "  \\frame(f,x:1in,y:1in,width:4in,%s,inset:0in,gutter:0in)\n"
                 "}\n"
                 "\\story(s,through:[f]){%s}\n",
                 styles, frame, body);
    CHECK(n > 0 && (size_t)n < sizeof(source));
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, &graph) == LITRYN_OK &&
          graph.result && graph.outcome == LITRYN_PUBLISHING_READY);
    litryn_document_request dq = document_request(&f);
    dq.document.publishing = graph.result;
    litryn_document_report document;
    CHECK(litryn_document_evaluate(litryn_allocator_system(), &dq, &document) == LITRYN_OK &&
          document.result);
    litryn_composition_spec policy;
    CHECK(litryn_document_composition(document.result, &policy) == LITRYN_OK);
    test_allocator_state fonts_memory = {0};
    test_allocator_state memory = {0};
    litryn_font_opentype *fonts;
    CHECK(open_fonts(&fonts_memory, &fonts, 0));
    CHECK(litryn_font_opentype_face_metrics(fonts, (litryn_typesetting_face){1}, &out->regular) ==
              LITRYN_OK &&
          litryn_font_opentype_face_metrics(fonts, (litryn_typesetting_face){2}, &out->bold) ==
              LITRYN_OK);
    litryn_typesetting_harfbuzz_context hb = {.allocator = test_allocator_make(&memory)};
    litryn_text_layout_request q = layout_input(
        litryn_content_realization_items(litryn_document_realization(document.result)), fonts, &hb);
    q.face_metrics = metrics ? litryn_font_opentype_face_metrics : NULL;
    q.face_metrics_user = fonts;
    litryn_text_layout_frames frames = {.publishing = graph.result};
    q.frames = &frames;
    q.composition = &policy;
    q.page_extent = 0;
    q.reference_search = cap_reference;
    litryn_text_layout_report report;
    CHECK(litryn_text_layout(test_allocator_make(&memory), &q, &report) == LITRYN_OK);
    out->refused = report.shaping.outcome;
    out->refused_start = report.shaping.logical_start;
    out->refused_length = report.shaping.logical_length;
    if (out->refused != LITRYN_TYPESETTING_SHAPED)
    {
        CHECK(!report.display);
        litryn_document_destroy(document.result);
        litryn_document_report_release(&document);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
        litryn_font_opentype_destroy(fonts);
        CHECK(!memory.live_count && !memory.metadata_error && !fonts_memory.live_count);
        return true;
    }
    CHECK(report.display && report.phase == LITRYN_TEXT_LAYOUT_READY);
    litryn_text_display_view view;
    CHECK(litryn_text_display_get(report.display, &view) == LITRYN_OK && view.line_count <= 32 &&
          view.draw_count <= 512);
    for (size_t i = 0; i < view.line_count; ++i)
    {
        const litryn_glyph_geometry_line l = litryn_text_display_line_at(&view, i);
        out->lines[i] = (cap_line){l.paragraph,   l.inline_origin, l.logical_inline_advance,
                                   l.block_start, l.baseline,      l.block_end};
    }
    for (size_t i = 0; i < view.draw_count; ++i)
    {
        const litryn_text_draw d = litryn_text_display_draw_at(&view, i);
        const litryn_text_draw_style s = litryn_text_display_style_at(&view, d.style);
        out->draws[i] = (cap_draw){d.geometry.inline_origin,
                                   d.geometry.block_origin,
                                   d.geometry.inline_advance,
                                   s.color,
                                   s.size,
                                   d.geometry.line};
    }
    out->line_count = view.line_count;
    out->draw_count = view.draw_count;
    /* Plan reuse keys a cap: a store's second layout takes its plans (its keys are exact, no
     * stray word; a paragraph a keep moves misses once, at the place it leaves) and equals the
     * cold one, record for record. */
    litryn_paragraph_reuse *reuse;
    CHECK(litryn_paragraph_reuse_create(test_allocator_make(&memory), &reuse) == LITRYN_OK);
    litryn_text_layout_request kept = q;
    kept.reuse = reuse;
    kept.verify_reuse = true;
    for (int pass = 0; pass < 2; ++pass)
    {
        litryn_text_layout_report warm;
        CHECK(litryn_text_layout(test_allocator_make(&memory), &kept, &warm) == LITRYN_OK &&
              warm.display && (pass ? warm.reuse_hits > warm.reuse_misses : !warm.reuse_hits));
        litryn_vector warm_svg, cold_svg;
        litryn_text_svg_work work;
        CHECK(litryn_text_svg_fragment_observe(test_allocator_make(&memory), warm.display,
                                               svg_limits(), &warm_svg, &work, NULL,
                                               NULL) == LITRYN_OK &&
              litryn_text_svg_fragment_observe(test_allocator_make(&memory), report.display,
                                               svg_limits(), &cold_svg, &work, NULL,
                                               NULL) == LITRYN_OK);
        CHECK(warm_svg.length == cold_svg.length &&
              !memcmp(warm_svg.data, cold_svg.data, cold_svg.length));
        litryn_vector_destroy(&warm_svg);
        litryn_vector_destroy(&cold_svg);
        litryn_text_display_destroy(warm.display);
    }
    litryn_paragraph_reuse_destroy(reuse);
    litryn_text_display_destroy(report.display);
    litryn_document_destroy(document.result);
    litryn_document_report_release(&document);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    litryn_font_opentype_destroy(fonts);
    CHECK(!memory.live_count && !memory.metadata_error && !fonts_memory.live_count &&
          !fonts_memory.metadata_error);
    return true;
}

static bool cap_layout(const char *styles, const char *frame, const char *body, cap_set *out)
{
    return cap_layout_with(styles, frame, body, true, out) &&
           out->refused == LITRYN_TYPESETTING_SHAPED;
}

/* An exact length of `n` / `d` inches times `design` / `units`. */
static litryn_quantity cap_length(litryn_u64 n, litryn_u64 d, litryn_u64 design, litryn_u64 units)
{
    litryn_quantity_outcome outcome;
    litryn_quantity ratio, out;
    const litryn_quantity length = {.kind = LITRYN_QUANTITY_LENGTH,
                                    .as.length = {{n, d, false}, {0, 1, false}}};
    if (litryn_quantity_scalar(design, units, false, &outcome, &ratio) != LITRYN_OK ||
        litryn_quantity_binary(length, ratio, LITRYN_AUTHORED_OPERATOR_MULTIPLY, &outcome, &out) !=
            LITRYN_OK)
    {
        return (litryn_quantity){0};
    }
    return out;
}

static litryn_quantity cap_op(litryn_quantity a, litryn_quantity b, litryn_authored_operator op)
{
    litryn_quantity_outcome outcome;
    litryn_quantity out = {0};
    (void)litryn_quantity_binary(a, b, op, &outcome, &out);
    return out;
}

/* Drop caps (LANGUAGE §4): the cap's letters stand at the paragraph's start edge, their cap
 * height running from the text's cap height on the first line to the Nth line's baseline, set on
 * that baseline; the paragraph's lines 2 to N start after the cap and are narrowed by its width,
 * line 1 holding it; no line grows; a shorter paragraph still takes N lines; the cap's lines never
 * split; with a style the letters take its face and colour. Sizes and places are this test's own
 * arithmetic over the faces' OS/2 metrics and the strut (9pt above, 3pt below). */
/* Inline objects (LANGUAGE §5): a sized \\group in a paragraph's text is one box in its line,
 * exactly its width, never stretched, tracked or expanded; its bottom stands on the baseline and
 * its line grows to hold it, a short one changing nothing; at a line's start it stands at the start
 * edge, at its end it keeps its width. Each layout equals the optimizer's complete traversal and
 * its warm plan reuse (cap_layout_with), record for record. */
static bool inline_objects_set_lines(void)
{
    const litryn_layout_unit inch = LITRYN_LAYOUT_ONE_INCH;
    static cap_set set, plain, reference;
    static const char art[] = "\\artwork(sq){\\rectangle(x:0in,y:0in,width:0.5in,height:1in)}\n"
                              "\\style(tr, tracking: 0.05em)";
#define IN_OBJECT(height) "\\group(width:0.5in,height:" height "){\\sq}"
    /* Text alone: the strut's line. */
    CHECK(cap_layout(art, "height:4in,columns:1", "A B", &plain));
    const cap_line *p = plain.lines;
    /* Taller than the text: its line's top is its top, the text's depth below as before. */
    CHECK(cap_layout(art, "height:4in,columns:1", "A " IN_OBJECT("1in") " B", &set));
    const cap_line *l = set.lines;
    CHECK(set.line_count == 1 && set.draw_count == 5);
    CHECK(set.draws[0].x == inch && set.draws[2].advance == inch / 2 &&
          set.draws[3].x == set.draws[2].x + inch / 2);
    CHECK(l[0].baseline - l[0].block_start == inch &&
          l[0].block_end - l[0].baseline == p[0].block_end - p[0].baseline);
    /* Shorter: its line is the text's. */
    CHECK(cap_layout(art, "height:4in,columns:1", "A " IN_OBJECT("2pt") " B", &set));
    l = set.lines;
    CHECK(set.draws[2].advance == inch / 2 &&
          l[0].block_end - l[0].block_start == p[0].block_end - p[0].block_start);
    /* At the line's start: at the start edge; at its end (a hard break after it): in its width. */
    CHECK(cap_layout(art, "height:4in,columns:1", IN_OBJECT("0.2in") " B", &set));
    CHECK(set.draws[0].x == inch && set.draws[0].advance == inch / 2 &&
          set.draws[1].x == inch + inch / 2);
    CHECK(cap_layout(art, "height:4in,columns:1", "A " IN_OBJECT("0.2in") "\\newline B", &set));
    l = set.lines;
    CHECK(set.line_count == 2 && set.draws[2].advance == inch / 2 &&
          l[0].advance == set.draws[2].x + inch / 2 - inch);
    /* No space beside it: lines still break before and after it (UAX #14, U+FFFC). */
    {
        char run[256];
        snprintf(run, sizeof(run), "%.50s" IN_OBJECT("0.2in") "%.50s",
                 "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
                 "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb");
        CHECK(cap_layout(art, "height:4in,columns:1", run, &set));
        CHECK(set.line_count == 3 && set.draw_count == 101 && set.draws[50].line == 1 &&
              set.draws[50].x == inch && set.draws[50].advance == inch / 2 &&
              set.draws[51].line == 2);
    }
    /* Tracked text: the object takes no letter spacing after it, the text beside it does. */
    CHECK(cap_layout(art, "height:4in,columns:1", "\\block(tr){AB" IN_OBJECT("0.2in") "CD}", &set));
    CHECK(set.draws[2].advance == inch / 2 && set.draws[3].x == set.draws[2].x + inch / 2 &&
          set.draws[1].x > set.draws[0].x + set.draws[0].advance);
    /* With glyph scaling and letter spacing ranges and a desired letter spacing, as with none:
     * the object exactly its width, the text after it at its end, equal to the complete
     * traversal. */
    {
        char ranged[512];
        snprintf(ranged, sizeof(ranged),
                 "\\block(ranges){Once the mist lifts %s off the water the river shows its whole "
                 "length from the weir to the sea wall.}",
                 IN_OBJECT("0.3in"));
        static const char styles[] =
            "\\artwork(sq){\\rectangle(x:0in,y:0in,width:0.5in,height:1in)}\n"
            "\\style(ranges, glyph-scaling: (min: 98%, max: 102%), letter-spacing: (min: -1%, "
            "desired: 1%, max: 3%))";
        CHECK(cap_layout(styles, "height:4in,columns:1", ranged, &set));
        cap_reference = true;
        const bool same = cap_layout(styles, "height:4in,columns:1", ranged, &reference);
        cap_reference = false;
        CHECK(same && set.draw_count == reference.draw_count);
        size_t found = 0;
        for (size_t i = 0; i < set.draw_count; ++i)
        {
            CHECK(set.draws[i].x == reference.draws[i].x &&
                  set.draws[i].advance == reference.draws[i].advance);
            if (set.draws[i].advance == inch / 2 && i + 1 < set.draw_count)
            {
                ++found;
                CHECK(set.draws[i + 1].line != set.draws[i].line ||
                      set.draws[i + 1].x == set.draws[i].x + inch / 2);
            }
        }
        CHECK(found == 1);
    }
    /* Justified lines: the objects in them exactly their width with the text after them at
     * their end, the lines within the measure; equal to the complete traversal. */
    static const char words[] = "Once the mist lifts " IN_OBJECT(
        "0.3in") " off the water the river shows its whole length "
                 "from the weir " IN_OBJECT(
                     "1in") " to the sea wall, the reed beds on the near bank and the "
                            "willows " IN_OBJECT("2pt") " over the ford, and far off the grey line "
                                                        "of the estuary where "
                                                        "the tide is turning again.";
    CHECK(cap_layout(art, "height:4in,columns:1", words, &set));
    cap_reference = true;
    const bool referenced = cap_layout(art, "height:4in,columns:1", words, &reference);
    cap_reference = false;
    CHECK(referenced && set.line_count >= 3 && set.line_count == reference.line_count &&
          set.draw_count == reference.draw_count);
    for (size_t i = 0; i < set.line_count; ++i)
    {
        const cap_line *a = &set.lines[i], *b = &reference.lines[i];
        CHECK(a->paragraph == b->paragraph && a->origin == b->origin && a->advance == b->advance &&
              a->block_start == b->block_start && a->baseline == b->baseline &&
              a->block_end == b->block_end);
    }
    for (size_t i = 0; i < set.draw_count; ++i)
    {
        const cap_draw *a = &set.draws[i], *b = &reference.draws[i];
        CHECK(a->x == b->x && a->y == b->y && a->advance == b->advance && a->line == b->line);
    }
    size_t objects = 0;
    for (size_t i = 0; i + 1 < set.draw_count; ++i)
    {
        if (set.draws[i].advance != inch / 2)
        {
            continue;
        }
        ++objects;
        const size_t line = set.draws[i].line;
        CHECK(set.draws[i + 1].line != line || set.draws[i + 1].x == set.draws[i].x + inch / 2);
        CHECK(set.lines[line].baseline - set.lines[line].block_start >=
              p[0].baseline - p[0].block_start);
    }
    CHECK(objects == 3);
    /* Justified within the measure: a line fills it unless its spaces at their widest cannot. */
    size_t full = 0;
    for (size_t i = 0; i < set.line_count; ++i)
    {
        CHECK(set.lines[i].advance <= 4 * inch);
        full += set.lines[i].advance == 4 * inch;
    }
    CHECK(full >= 1);
#undef IN_OBJECT
    puts(
        "PASS inline objects: a box of its width on the baseline, its line grown to hold it, never "
        "stretched or tracked; at a line's start and end; equal to the complete traversal and warm "
        "reuse");
    return true;
}

static bool drop_caps_set_lines(void)
{
    const litryn_layout_unit inch = LITRYN_LAYOUT_ONE_INCH;
    static cap_set set;
    static const char words[] =
        "Once the mist lifts off the water the river shows its whole length from the weir to "
        "the sea wall, the reed beds on the near bank and the willows over the ford, and far off "
        "the grey line of the estuary where the tide is turning again.";
    char body[1024];
    snprintf(body, sizeof(body), "\\block(probe){%s}", words);
    CHECK(cap_layout("\\style(probe, drop-cap: 3)", "height:4in,columns:1", body, &set));
    CHECK(set.line_count >= 5 && set.draws[0].line == 0 && set.draws[1].line == 0);
    const cap_line *l = set.lines;
    const cap_draw *cap = &set.draws[0];
    const litryn_layout_unit w = cap->advance; /* The cap's advance. */
    /* Lines are all as high as a line of the text: the cap grows none. */
    const litryn_layout_unit pitch = l[1].baseline - l[0].baseline;
    for (size_t i = 1; i < set.line_count; ++i)
    {
        CHECK(l[i].baseline - l[i - 1].baseline == pitch &&
              l[i].block_end - l[i].block_start == l[0].block_end - l[0].block_start);
    }
    /* The cap at the start edge on line 3's baseline; lines 2 and 3 start after it and, justified,
     * fill the measure less its width; line 1 holds it and fills the whole. */
    CHECK(cap->x == inch && cap->y == l[2].baseline && w > inch / 4 && set.draws[1].x == inch + w);
    CHECK(l[0].origin == inch && l[1].origin == inch + w && l[2].origin == inch + w &&
          l[3].origin == inch);
    CHECK(l[0].advance == 4 * inch && l[1].advance == 4 * inch - w &&
          l[2].advance == 4 * inch - w && l[3].advance <= 4 * inch);
    /* Its size: (12pt x cap / em + 2 pitches) / (cap / em), the pitch the text's ascent and the
     * strut's 3pt below (as layout units, 2^32 / 24 rounded down), exactly. */
    const litryn_typesetting_face_metrics *r = &set.regular;
    CHECK(r->cap_height > 0 && 12 * r->ascent > 9 * (int64_t)r->units_per_em &&
          12 * r->descent < 3 * (int64_t)r->units_per_em);
    const litryn_quantity below = {
        .kind = LITRYN_QUANTITY_LENGTH,
        .as.length = {{(litryn_u64)(inch / 24) / 2, (litryn_u64)inch / 2, false}, {0, 1, false}}};
    const litryn_quantity line = cap_op(cap_length(1, 6, (litryn_u64)r->ascent, r->units_per_em),
                                        below, LITRYN_AUTHORED_OPERATOR_ADD);
    litryn_quantity two, ratio;
    litryn_quantity_outcome outcome;
    CHECK(litryn_quantity_scalar(2, 1, false, &outcome, &two) == LITRYN_OK &&
          litryn_quantity_scalar((litryn_u64)r->cap_height, r->units_per_em, false, &outcome,
                                 &ratio) == LITRYN_OK);
    const litryn_quantity reach =
        cap_op(cap_length(1, 6, (litryn_u64)r->cap_height, r->units_per_em),
               cap_op(line, two, LITRYN_AUTHORED_OPERATOR_MULTIPLY), LITRYN_AUTHORED_OPERATOR_ADD);
    const litryn_quantity size = cap_op(reach, ratio, LITRYN_AUTHORED_OPERATOR_DIVIDE);
    bool equal = false;
    CHECK(size.kind == LITRYN_QUANTITY_LENGTH &&
          litryn_quantity_equal(
              size, (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = cap->size},
              &equal) == LITRYN_OK &&
          equal);
    /* The pitch the cap drops by is that line's height, as line geometry rounds it. */
    litryn_layout_unit text, ascent;
    CHECK(litryn_layout_from_length((litryn_quantity_length){{1, 6, false}, {0, 1, false}},
                                    &text) == LITRYN_OK &&
          litryn_layout_scale_design(r->ascent, text, r->units_per_em, &ascent) == LITRYN_OK &&
          pitch == ascent + inch / 24);

    /* Protruded, lines 2 and 3 stand beside the cap and hang nothing toward it: each starts at
     * its edge, where line 4's opening T hangs into the margin; as in the complete traversal. */
    snprintf(body, sizeof(body), "\\block(probe){%s}",
             "Tall Trees Tower With Yews; Tall Willows Turn Toward Valleys Where Two Tired "
             "Travellers Wait Through Wet Years. Tall Trees Tower With Yews; Tall Willows Turn "
             "Toward Valleys Where Two Tired Travellers Wait Through Wet Years.");
    static cap_set reference;
    for (int traversal = 0; traversal < 2; ++traversal)
    {
        cap_reference = traversal;
        const bool laid = cap_layout("\\style(probe, drop-cap: 3, protrusion: true)",
                                     "height:4in,columns:1", body, traversal ? &reference : &set);
        cap_reference = false;
        CHECK(laid);
    }
    CHECK(set.line_count >= 5 && reference.draw_count == set.draw_count);
    litryn_layout_unit starts[4] = {INT64_MAX, INT64_MAX, INT64_MAX, INT64_MAX};
    for (size_t i = 1; i < set.draw_count; ++i)
    {
        const cap_draw *d = &set.draws[i];
        CHECK(d->x == reference.draws[i].x && d->y == reference.draws[i].y);
        if (d->line < 4 && d->x < starts[d->line])
        {
            starts[d->line] = d->x;
        }
    }
    CHECK(starts[1] == inch + set.draws[0].advance && starts[2] == starts[1] && starts[3] < inch);

    /* Four letters in a style's bold and colour, two lines deep: each its own draw, line 1's text
     * after the last, line 2 after them all; the cap's size from the bold face's cap height. */
    snprintf(body, sizeof(body), "\\block(probe){%s}", words);
    CHECK(cap_layout("\\style(capital, font-weight: 700, color: (r: 150, g: 40, b: 30))\n"
                     "\\style(probe, drop-cap: 2, drop-cap-letters: 4, drop-cap-style: capital)",
                     "height:4in,columns:1", body, &set));
    l = set.lines;
    CHECK(set.draws[4].line == 0 && set.draws[0].x == inch && l[1].origin == set.draws[4].x &&
          l[2].origin == inch);
    for (size_t i = 0; i < 4; ++i)
    {
        CHECK(set.draws[i].y == l[1].baseline &&
              set.draws[i].color == (LITRYN_TYPOGRAPHY_COLOR_SET | 0x96281eu) &&
              set.draws[4].color != set.draws[i].color &&
              (!i || set.draws[i].x > set.draws[i - 1].x));
    }

    /* Centred, the cap stays at the start edge; its lines centre in what it leaves. */
    snprintf(body, sizeof(body), "\\block(probe){%s}", words);
    CHECK(cap_layout("\\style(probe, drop-cap: 2, align: center)", "height:4in,columns:1", body,
                     &set));
    l = set.lines;
    const litryn_layout_unit centred = set.draws[0].advance;
    CHECK(set.draws[0].x == inch && l[0].origin > inch &&
          l[1].origin == inch + centred + (4 * inch - centred - l[1].advance) / 2);

    /* A paragraph shorter than its cap takes the cap's lines: the next starts three lines down. */
    CHECK(cap_layout("\\style(probe, drop-cap: 3)\n\\style(plain, align: start)",
                     "height:4in,columns:1",
                     "\\block(probe){A short one.}\n\\block(plain){After it.}", &set));
    CHECK(set.line_count == 2 && set.lines[1].paragraph == 1 &&
          set.lines[1].block_start == set.lines[0].block_start + 3 * pitch &&
          set.draws[0].y == set.lines[0].baseline + 2 * pitch);

    /* Its lines never split: two lines' room left in the first column, a three-line cap starts
     * the second. */
    snprintf(body, sizeof(body), "\\block(plain){One. Two.}\n\\block(probe){%s}", words);
    CHECK(cap_layout("\\style(probe, drop-cap: 3)\n\\style(plain, align: start)",
                     "height:0.64in,columns:2", body, &set));
    l = set.lines;
    CHECK(l[0].paragraph == 0 && l[1].paragraph == 1 && l[1].block_start == l[0].block_start &&
          l[1].origin > 2 * inch);
    /* With room for three, it starts in the first. */
    CHECK(cap_layout("\\style(probe, drop-cap: 2)\n\\style(plain, align: start)",
                     "height:0.64in,columns:2", body, &set));
    l = set.lines;
    CHECK(l[1].paragraph == 1 && l[1].block_start == l[0].block_end && l[1].origin == inch);
    /* Without face metrics, a cap height is 0.7 em and a line the strut's 1/6in: the cap is
     * (12pt x 0.7 + 2 x 1/6in) / 0.7 and drops two struts. */
    snprintf(body, sizeof(body), "\\block(probe){%s}", words);
    CHECK(
        cap_layout_with("\\style(probe, drop-cap: 3)", "height:4in,columns:1", body, false, &set) &&
        set.refused == LITRYN_TYPESETTING_SHAPED);
    const litryn_layout_unit strut = inch / 8 + inch / 24; /* 2 x 357913941, odd. */
    const litryn_quantity struts = {
        .kind = LITRYN_QUANTITY_LENGTH,
        .as.length = {{(litryn_u64)strut / 2, (litryn_u64)inch / 2, false}, {0, 1, false}}};
    litryn_quantity seven;
    CHECK(litryn_quantity_scalar(7, 10, false, &outcome, &seven) == LITRYN_OK);
    const litryn_quantity fallback = cap_op(
        cap_op(cap_length(1, 6, 7, 10), cap_op(struts, two, LITRYN_AUTHORED_OPERATOR_MULTIPLY),
               LITRYN_AUTHORED_OPERATOR_ADD),
        seven, LITRYN_AUTHORED_OPERATOR_DIVIDE);
    CHECK(fallback.kind == LITRYN_QUANTITY_LENGTH &&
          litryn_quantity_equal(
              fallback,
              (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = set.draws[0].size},
              &equal) == LITRYN_OK &&
          equal && set.draws[0].y == set.lines[0].baseline + 2 * strut);
    /* Right to left (LANGUAGE §4, §6): the cap at the start edge, now the right one, its end
     * at the frame's right; lines 2 and 3 end its width short of it and, justified, fill the
     * measure less its width from the left edge; line 1 holds it (its other glyphs left of it)
     * and fills the whole; line 4 is back at the edge. Hebrew, a cap of one letter. */
    static const char hebrew[] =
        "\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d \xd7\xa2\xd7\x9c \xd7\x94\xd7\xa0\xd7\x94\xd7\xa8 "
        "\xd7\x94\xd7\x92\xd7\x93\xd7\x95\xd7\x9c \xd7\x95\xd7\x94\xd7\xa9\xd7\xa7\xd7\x98 "
        "\xd7\x91\xd7\x91\xd7\x95\xd7\xa7\xd7\xa8 \xd7\x94\xd7\x9e\xd7\x95\xd7\xa7\xd7\x93\xd7\x9d "
        "\xd7\x9b\xd7\xa9\xd7\x94\xd7\xa2\xd7\xa8\xd7\xa4\xd7\x9c \xd7\xa2\xd7\x95\xd7\x9c\xd7\x94 "
        "\xd7\x9e\xd7\x9f \xd7\x94\xd7\x9e\xd7\x99\xd7\x9d "
        "\xd7\x95\xd7\x94\xd7\xa0\xd7\x94\xd7\xa8 "
        "\xd7\x9e\xd7\xa8\xd7\x90\xd7\x94 \xd7\x90\xd7\xaa \xd7\x9b\xd7\x9c "
        "\xd7\x90\xd7\xa8\xd7\x9b"
        "\xd7\x95 \xd7\x9e\xd7\x9f \xd7\x94\xd7\xa1\xd7\x9b\xd7\xa8 \xd7\xa2\xd7\x93 "
        "\xd7\x97\xd7\x95"
        "\xd7\x9e\xd7\xaa \xd7\x94\xd7\x99\xd7\x9d \xd7\x94\xd7\xa7\xd7\xa0\xd7\x99\xd7\x9d "
        "\xd7\xa2"
        "\xd7\x9c \xd7\x94\xd7\x92\xd7\x93\xd7\x94 "
        "\xd7\x94\xd7\xa7\xd7\xa8\xd7\x95\xd7\x91\xd7\x94 "
        "\xd7\x95\xd7\x94\xd7\xa2\xd7\xa8\xd7\x91\xd7\x95\xd7\xaa \xd7\x9e\xd7\xa2\xd7\x9c "
        "\xd7\x94\xd7\x9e\xd7\xa2\xd7\x91\xd7\xa8 \xd7\x95\xd7\x94\xd7\xa8\xd7\x97\xd7\x95\xd7\xa7 "
        "\xd7\x94\xd7\xa7\xd7\x95 \xd7\x94\xd7\x90\xd7\xa4\xd7\x95\xd7\xa8 \xd7\xa9\xd7\x9c "
        "\xd7\x94\xd7\xa9\xd7\xa4\xd7\x9a \xd7\xa9\xd7\x91\xd7\x95 \xd7\x94\xd7\x92\xd7\x90\xd7\x95"
        "\xd7\xaa \xd7\xa9\xd7\x91 \xd7\xa9\xd7\x95\xd7\x91 \xd7\x91\xd7\xa2\xd7\xa8\xd7\x91.";
    static char rtl_body[2048];
    /* The cap: line 1's one draw on another line's baseline. */
    const cap_draw *rtl_cap = NULL;
#define FIND_RTL_CAP() \
    do \
    { \
        rtl_cap = NULL; \
        for (size_t i = 0; i < set.draw_count; ++i) \
        { \
            if (set.draws[i].line == 0 && set.draws[i].y != set.lines[0].baseline) \
            { \
                CHECK(!rtl_cap); \
                rtl_cap = &set.draws[i]; \
            } \
        } \
        CHECK(rtl_cap); \
    } while (0)
    static const char *const rtl_styles[] = {
        "\\style(probe, direction: rtl, drop-cap: 3)",
        "\\style(probe, direction: rtl, drop-cap: 3, protrusion: true)",
    };
    for (size_t k = 0; k < 2; ++k)
    {
        snprintf(rtl_body, sizeof(rtl_body), "\\block(probe){%s %s}", hebrew, hebrew);
        CHECK(cap_layout(rtl_styles[k], "height:4in,columns:1", rtl_body, &set));
        CHECK(set.line_count >= 5);
        l = set.lines;
        FIND_RTL_CAP();
        const litryn_layout_unit wr = rtl_cap->advance;
        CHECK(rtl_cap->y == l[2].baseline && wr > inch / 4 && rtl_cap->x + wr == 5 * inch);
        CHECK(l[0].advance == 4 * inch && l[1].advance == 4 * inch - wr &&
              l[2].advance == 4 * inch - wr && l[3].advance == 4 * inch);
        if (!k)
        {
            CHECK(l[0].origin == inch && l[1].origin == inch && l[2].origin == inch &&
                  l[3].origin == inch);
        }
        for (size_t i = 0; i < set.draw_count; ++i)
        {
            const cap_draw *d = &set.draws[i];
            CHECK(d == rtl_cap || d->line > 2 || d->x + d->advance <= 5 * inch - wr);
        }
        /* Equal to the complete traversal, on the text once (which that search's allowance
         * holds). */
        snprintf(rtl_body, sizeof(rtl_body), "\\block(probe){%s}", hebrew);
        CHECK(cap_layout(rtl_styles[k], "height:4in,columns:1", rtl_body, &set));
        static cap_set rtl_reference;
        cap_reference = true;
        const bool same =
            cap_layout(rtl_styles[k], "height:4in,columns:1", rtl_body, &rtl_reference);
        cap_reference = false;
        CHECK(same && rtl_reference.draw_count == set.draw_count);
        for (size_t i = 0; i < set.draw_count; ++i)
        {
            CHECK(set.draws[i].x == rtl_reference.draws[i].x &&
                  set.draws[i].y == rtl_reference.draws[i].y &&
                  set.draws[i].advance == rtl_reference.draws[i].advance);
        }
    }
    /* With optical fitting, a quotation mark opening the cap hangs nowhere: its line ends at the
     * right edge. (The fitting's mirrored rule, a cap at a right-to-left line's right end taking
     * no allowance, is not shown reached: only Latin and Common clusters hang, and a cap at a
     * right-to-left level takes its letters' script, Hebrew here.) */
    snprintf(rtl_body, sizeof(rtl_body), "\\block(probe){\"!!! %s}", hebrew);
    CHECK(cap_layout("\\style(probe, direction: rtl, drop-cap: 2, protrusion: true)",
                     "height:4in,columns:1", rtl_body, &set));
    l = set.lines;
    CHECK(l[0].origin + l[0].advance == 5 * inch);
    /* Centred: the cap stays at the right edge; its lines centre in what it leaves. */
    snprintf(body, sizeof(body), "\\block(probe){%s}", hebrew);
    CHECK(cap_layout("\\style(probe, direction: rtl, drop-cap: 2, align: center)",
                     "height:4in,columns:1", body, &set));
    l = set.lines;
    FIND_RTL_CAP();
    CHECK(rtl_cap->y == l[1].baseline && rtl_cap->x + rtl_cap->advance == 5 * inch &&
          l[1].origin == inch + (4 * inch - rtl_cap->advance - l[1].advance) / 2);
    /* Started from its text (no `direction`), a Hebrew paragraph's cap stands there too. */
    CHECK(cap_layout("\\style(probe, drop-cap: 2, align: start)", "height:4in,columns:1", body,
                     &set));
    l = set.lines;
    FIND_RTL_CAP();
    CHECK(rtl_cap->x + rtl_cap->advance == 5 * inch &&
          l[1].origin + l[1].advance == 5 * inch - rtl_cap->advance &&
          l[2].origin + l[2].advance == 5 * inch);
    /* A cap against its paragraph's direction stands at its paragraph's start edge as any other,
     * the rest of its word after it in the line: Latin opening a right-to-left paragraph at the
     * right, Hebrew (alef, two bytes) a left-to-right one at the left. */
    for (unsigned ltr = 0; ltr < 2; ++ltr)
    {
        CHECK(cap_layout(ltr ? "\\style(probe, direction: ltr, drop-cap: 2, align: start)"
                             : "\\style(probe, direction: rtl, drop-cap: 2, align: start)",
                         "height:4in,columns:1",
                         ltr ? "\\block(probe){\xd7\x90\xd7\x91 \xd7\x92\\newline()\xd7\x93"
                               "\\newline()\xd7\x94}"
                             : "\\block(probe){Ab \xd7\x92\\newline()\xd7\x93\\newline()\xd7\x94}",
                         &set));
        l = set.lines;
        FIND_RTL_CAP();
        CHECK(set.line_count == 3 && rtl_cap->y == l[1].baseline);
        const litryn_layout_unit wide = rtl_cap->advance;
        CHECK(rtl_cap->x == (ltr ? inch : 5 * inch - wide));
        for (size_t i = 0; i < set.draw_count; ++i)
        {
            const cap_draw *d = &set.draws[i];
            CHECK(d == rtl_cap || d->line > 1 ||
                  (ltr ? d->x >= inch + wide : d->x + d->advance <= 5 * inch - wide));
        }
        CHECK(ltr ? l[1].origin == inch + wide && l[2].origin == inch
                  : l[1].origin + l[1].advance == 5 * inch - wide &&
                        l[2].origin + l[2].advance == 5 * inch);
    }
#undef FIND_RTL_CAP
    puts("PASS drop caps: size from the faces' cap heights and the line pitch (0.7 em and the "
         "strut without metrics), on line N's baseline at the start edge, lines 2 to N after it, "
         "narrowed and hanging nothing toward it, short paragraphs take N lines, cap lines never "
         "split, styled letters, "
         "right to left at the right edge, a cap against its paragraph's direction refused");
    return true;
}

typedef struct styled_line
{
    size_t paragraph, logical_start, logical_length;
    litryn_layout_unit origin, advance, block_start, block_end;
    unsigned flags; /* line_usage's: 8 overfull. */
} styled_line;

typedef struct styled_draw
{
    size_t line;
    litryn_typesetting_face face;
    litryn_u32 color;
    litryn_quantity_length size;
} styled_draw;

typedef struct styled_set
{
    styled_line lines[48];
    styled_draw draws[1024];
    size_t line_count, draw_count;
    litryn_typesetting_outcome refused;
    size_t refused_start, refused_length;
    size_t reuse_hits, probes;
} styled_set;

/* A frame layout of `body` under `styles`, cold, then twice through one plan store with verify,
 * each equal to cold to the SVG byte (litryn_paragraph_flow.first_line_ends keyed exactly). */
static bool styled_layout(const char *styles, const char *frames, const char *through,
                          const char *body, styled_set *out)
{
    char source[4096];
    const int n = snprintf(source, sizeof(source),
                           "\\style(basic, font-family:\"Tinos\",font-size:12pt, align:justify,"
                           "word-spacing:(min:75%%,max:150%%))\n"
                           "\\document(style: basic)\n"
                           "%s\n"
                           "\\page(p,width:8in,height:8in,bleed:0in){\n%s\n}\n"
                           "\\story(s,through:[%s]){%s}\n",
                           styles, frames, through, body);
    CHECK(n > 0 && (size_t)n < sizeof(source));
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, &graph) == LITRYN_OK &&
          graph.result && graph.outcome == LITRYN_PUBLISHING_READY);
    litryn_document_request dq = document_request(&f);
    dq.document.publishing = graph.result;
    litryn_document_report document;
    CHECK(litryn_document_evaluate(litryn_allocator_system(), &dq, &document) == LITRYN_OK &&
          document.result);
    litryn_composition_spec policy;
    CHECK(litryn_document_composition(document.result, &policy) == LITRYN_OK);
    test_allocator_state fonts_memory = {0};
    test_allocator_state memory = {0};
    litryn_font_opentype *fonts;
    CHECK(open_fonts(&fonts_memory, &fonts, 0));
    litryn_typesetting_harfbuzz_context hb = {.allocator = test_allocator_make(&memory)};
    litryn_text_layout_request q = layout_input(
        litryn_content_realization_items(litryn_document_realization(document.result)), fonts, &hb);
    q.face_metrics = litryn_font_opentype_face_metrics;
    q.face_metrics_user = fonts;
    litryn_paragraph_inputs rows[16] = {0};
    litryn_text_layout_frames frame_input = {.publishing = graph.result};
    /* Each paragraph's composer is the product's per-paragraph choice (native_presentation): a
     * style naming the line composer sets every paragraph's. */
    if (strstr(styles, "composer: line"))
    {
        litryn_text_itemization_view iv;
        CHECK(litryn_text_itemization_get(q.items, &iv) == LITRYN_OK && iv.paragraph_count <= 16);
        for (size_t i = 0; i < iv.paragraph_count; ++i)
            rows[i].line_oriented = true;
        frame_input.paragraph_inputs = rows;
        frame_input.input_count = iv.paragraph_count;
        frame_input.inputs_has = LITRYN_PARAGRAPH_HAS_COMPOSERS;
    }
    q.frames = &frame_input;
    q.composition = &policy;
    q.page_extent = 0;
    litryn_text_layout_report report;
    CHECK(litryn_text_layout(test_allocator_make(&memory), &q, &report) == LITRYN_OK);
    *out = (styled_set){.probes = report.first_line_probes,
                        .refused = report.shaping.outcome,
                        .refused_start = report.shaping.logical_start,
                        .refused_length = report.shaping.logical_length};
    if (out->refused == LITRYN_TYPESETTING_SHAPED)
    {
        if (!report.display)
            fprintf(stderr, "styled layout phase %d at %zu+%zu item %zu composition %d\n",
                    (int)report.phase, report.logical_start, report.logical_length,
                    report.unsupported_item, (int)report.composition.outcome);
        CHECK(report.display && report.phase == LITRYN_TEXT_LAYOUT_READY);
        litryn_text_display_view view;
        CHECK(litryn_text_display_get(report.display, &view) == LITRYN_OK &&
              view.line_count <= 48 && view.draw_count <= 1024);
        for (size_t i = 0; i < view.line_count; ++i)
        {
            const litryn_glyph_geometry_line l = litryn_text_display_line_at(&view, i);
            out->lines[i] =
                (styled_line){l.paragraph,
                              l.logical_start,
                              l.logical_length,
                              l.inline_origin,
                              l.logical_inline_advance,
                              l.block_start,
                              l.block_end,
                              i < report.line_usage_count ? report.line_usage[i].flags : 0};
        }
        for (size_t i = 0; i < view.draw_count; ++i)
        {
            const litryn_text_draw d = litryn_text_display_draw_at(&view, i);
            const litryn_text_draw_style s = litryn_text_display_style_at(&view, d.style);
            out->draws[i] = (styled_draw){d.geometry.line, d.geometry.face, s.color, s.size};
        }
        out->line_count = view.line_count;
        out->draw_count = view.draw_count;
        litryn_paragraph_reuse *reuse;
        CHECK(litryn_paragraph_reuse_create(test_allocator_make(&memory), &reuse) == LITRYN_OK);
        litryn_text_layout_request kept = q;
        kept.reuse = reuse;
        kept.verify_reuse = true;
        for (int pass = 0; pass < 2; ++pass)
        {
            litryn_text_layout_report warm;
            const litryn_result warmed =
                litryn_text_layout(test_allocator_make(&memory), &kept, &warm);
            if (warmed != LITRYN_OK || !warm.display)
                fprintf(stderr, "warm pass %d: status %d phase %d shaping %d for %s\n", pass,
                        (int)warmed, (int)warm.phase, (int)warm.shaping.outcome, body);
            CHECK(warmed == LITRYN_OK && warm.display);
            /* The store's second layout chooses no break again: each paragraph keeps its own. */
            CHECK(pass ? !warm.first_line_probes && warm.reuse_hits
                       : warm.first_line_probes == report.first_line_probes);
            out->reuse_hits = warm.reuse_hits;
            litryn_vector warm_svg, cold_svg;
            litryn_text_svg_work work;
            CHECK(litryn_text_svg_fragment_observe(test_allocator_make(&memory), warm.display,
                                                   svg_limits(), &warm_svg, &work, NULL,
                                                   NULL) == LITRYN_OK &&
                  litryn_text_svg_fragment_observe(test_allocator_make(&memory), report.display,
                                                   svg_limits(), &cold_svg, &work, NULL,
                                                   NULL) == LITRYN_OK);
            CHECK(warm_svg.length == cold_svg.length &&
                  !memcmp(warm_svg.data, cold_svg.data, cold_svg.length));
            litryn_vector_destroy(&warm_svg);
            litryn_vector_destroy(&cold_svg);
            litryn_text_display_destroy(warm.display);
        }
        litryn_paragraph_reuse_destroy(reuse);
        litryn_text_display_destroy(report.display);
    }
    else
    {
        CHECK(!report.display);
    }
    litryn_document_destroy(document.result);
    litryn_document_report_release(&document);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    litryn_font_opentype_destroy(fonts);
    CHECK(!memory.live_count && !memory.metadata_error && !fonts_memory.live_count &&
          !fonts_memory.metadata_error);
    return true;
}

#define STYLED_RED (LITRYN_TYPOGRAPHY_COLOR_SET | 0x96281eu)

/* Whether every draw of line `line` is styled red (or none is), and how many there are. */
static size_t styled_draws(const styled_set *s, size_t line, bool red, litryn_u32 face)
{
    size_t count = 0;
    for (size_t i = 0; i < s->draw_count; ++i)
    {
        if (s->draws[i].line != line)
            continue;
        if ((s->draws[i].color == STYLED_RED) != red || (face && s->draws[i].face.value != face))
            return SIZE_MAX;
        ++count;
    }
    return count;
}

/* Lines stretched past their range (LANGUAGE §6, PARAGRAPH_OPTIMIZATION "Saturated lines"): once
 * badness saturated at 10000 alone, a paragraph whose every layout left a line underfull took the
 * earliest break among equals ("The hyphenated style" alone above a full last line in Source Serif
 * 4; here, text 1's short second-last line, under either composer). Over frame widths in
 * sixteenths of an inch, so each word in turn stands where a line could end, justified under either
 * composer, hyphenated or not: no justified line before the last is left short by more than the
 * last line's first word and a space, with a word to spare after it there (moving it up would fill
 * the shorter line, and the last line is free), read from the composed widths, not the scorer.
 * Every layout equals cold through a plan store, its SVG byte for byte (styled_layout); ragged
 * alignments are ragged_lines_fill's. */
static bool saturated_lines_fill(void)
{
    static const char *const texts[] = {
        "The hyphenated style hyphenates: its first line, in small capitals, ends inside a word.",
        "A b c d extraordinarily comprehensive, unaccountably e f g h considerations."};
    static const char *const styles[] = {
        "\\style(p, align: justify)", "\\style(p, align: justify, composer: line)",
        "\\style(p, align: justify, hyphenate: true, language: \"en-us\")",
        "\\style(p, align: justify, composer: line, hyphenate: true, language: \"en-us\")"};
    static styled_set set, word;
    const litryn_layout_unit space = LITRYN_LAYOUT_ONE_INCH / 24; /* Tinos 12pt: 3pt. */
    size_t checked = 0, short_lines = 0;
    for (size_t t = 0; t < sizeof(texts) / sizeof(*texts); ++t)
        for (size_t k = 0; k < sizeof(styles) / sizeof(*styles); ++k)
            for (unsigned sixteenths = 24; sixteenths <= 72; ++sixteenths)
            {
                char frame[160], body[512];
                snprintf(frame, sizeof(frame),
                         "\\frame(f,x:1in,y:1in,width:%u.%04uin,height:5in,inset:0in,gutter:0in)",
                         sixteenths / 16, sixteenths % 16 * 625);
                snprintf(body, sizeof(body), "\\block(p){%s}", texts[t]);
                CHECK(styled_layout(styles[k], frame, "f", body, &set) &&
                      set.refused == LITRYN_TYPESETTING_SHAPED);
                const litryn_layout_unit measure =
                    (litryn_layout_unit)sixteenths * LITRYN_LAYOUT_ONE_INCH / 16;
                if (set.line_count < 2)
                    continue;
                ++checked;
                const styled_line *before = &set.lines[set.line_count - 2];
                const styled_line *last = &set.lines[set.line_count - 1];
                const char *text = texts[t];
                const size_t at = last->logical_start;
                if (!at || text[at - 1] != ' ' || before->advance >= measure)
                    continue;
                ++short_lines;
                size_t end = at;
                while (text[end] && text[end] != ' ')
                    ++end;
                if (!text[end])
                    continue; /* The last line's only word. */
                char alone[128];
                snprintf(alone, sizeof(alone), "\\block(p){%.*s}", (int)(end - at), text + at);
                CHECK(styled_layout("\\style(p, align: start)",
                                    "\\frame(f,x:1in,y:1in,width:6in,height:5in,inset:0in,"
                                    "gutter:0in)",
                                    "f", alone, &word) &&
                      word.line_count == 1);
                if (measure - before->advance >= word.lines[0].advance + space)
                {
                    fprintf(stderr,
                            "text %zu style %zu width %u/16in: a line %lld short of %lld beside "
                            "\"%.*s\" (%lld)\n",
                            t, k, sixteenths, (long long)before->advance, (long long)measure,
                            (int)(end - at), text + at, (long long)word.lines[0].advance);
                    CHECK(false);
                }
            }
    CHECK(checked && short_lines);
    printf("PASS saturated lines: %zu justified layouts, %zu with a short line before the last, "
           "none it could fill\n",
           checked, short_lines);
    return true;
}

/* Lines stretched past saturation spread a shortfall (PARAGRAPH_OPTIMIZATION "Integer scoring"):
 * badness rises steeply from 10000 with the demand beyond saturation, so a justified paragraph no
 * layout sets within its tolerance never leaves a line before its last holding one word or
 * fragment in less than half its measure. Over measures of 19/32in (15mm) to 1.5in in 32nds, 8pt
 * Tinos, hyphenated, with and without glyph scaling (the paragraph composer; the line composer
 * chooses each line alone). With the saturated band 10000 to 10999 this failed: "under-" alone
 * at 19/32in, as "wa-" alone in a note's 33mm lanes. Every layout equals cold through a plan
 * store. */
static bool saturated_lines_spread(void)
{
    static const char text[] =
        "The wheel is undershot: the water strikes its lowest blades. On open days the sluice "
        "follows the tide: Spring tide: the pond full, four hours of grinding. Neap tide: half "
        "full, one hour. Flood: the gates shut. Ebb: the sluice open and the wheel turning.";
    static const char *const styles[] = {
        "\\style(p, align: justify, font-size: 8pt, hyphenate: true, language: \"en-us\")",
        "\\style(p, align: justify, font-size: 8pt, hyphenate: true, language: \"en-us\", "
        "glyph-scaling: (min: 98%, max: 102%))"};
    static styled_set set;
    size_t checked = 0, single = 0;
    for (size_t k = 0; k < sizeof(styles) / sizeof(*styles); ++k)
        for (unsigned thirtyseconds = 19; thirtyseconds <= 48; ++thirtyseconds)
        {
            char frame[160], body[512];
            snprintf(frame, sizeof(frame),
                     "\\frame(f,x:1in,y:1in,width:%u.%05uin,height:6in,inset:0in,gutter:0in)",
                     thirtyseconds / 32, thirtyseconds % 32 * 3125);
            snprintf(body, sizeof(body), "\\block(p){%s}", text);
            CHECK(styled_layout(styles[k], frame, "f", body, &set) &&
                  set.refused == LITRYN_TYPESETTING_SHAPED && set.line_count > 1);
            const litryn_layout_unit measure =
                (litryn_layout_unit)thirtyseconds * LITRYN_LAYOUT_ONE_INCH / 32;
            for (size_t i = 0; i + 1 < set.line_count; ++i)
            {
                const styled_line *l = &set.lines[i];
                size_t end = l->logical_start + l->logical_length;
                while (end > l->logical_start && text[end - 1] == ' ')
                    --end;
                bool spaced = false;
                for (size_t at = l->logical_start; at < end; ++at)
                    spaced |= text[at] == ' ';
                ++checked;
                if (spaced)
                    continue;
                ++single;
                if (2 * l->advance < measure)
                {
                    fprintf(stderr, "style %zu width %u/32in: line %zu \"%.*s\" stands alone\n", k,
                            thirtyseconds, i, (int)(end - l->logical_start),
                            text + l->logical_start);
                    CHECK(false);
                }
            }
        }
    CHECK(checked);
    printf("PASS saturated lines spread: %zu lines before the last, %zu of one word, none short\n",
           checked, single);
    return true;
}

/* A ragged line's demerits from its composed width, in floating point apart from the scorer's
 * fixed point: (line penalty 10 + 100 (shortfall/measure)^3)^2, the last line 100. */
/* A layout's cost from its composed widths: (10 + b)^2 a line, and the default automatic hyphen
 * penalty 5 squared at each line ending inside a word of `text`. */
static double ragged_cost(const styled_set *set, litryn_layout_unit measure, const char *text)
{
    /* A hyphen costs 5 squared, a hyphen after a hyphenated line four times that and a
     * hyphenated second-last line twice it (TEXT_COMPOSITION "Scoring"). */
    double cost = 0;
    bool hyphenated = false;
    for (size_t i = 0; i < set->line_count; ++i)
    {
        const double shortfall = (double)(measure - set->lines[i].advance) / (double)measure;
        const double bad =
            i + 1 < set->line_count && shortfall > 0 ? 100 * shortfall * shortfall * shortfall : 0;
        cost += (10 + bad) * (10 + bad);
        cost += hyphenated && i + 1 == set->line_count ? 50 : 0;
        const size_t next = i + 1 < set->line_count ? set->lines[i + 1].logical_start : 0;
        const bool hyphen = next && text[next - 1] != ' ';
        cost += hyphen ? 25 + (hyphenated ? 100 : 0) : 0;
        hyphenated = hyphen;
    }
    return cost;
}

/* Ragged lines are filled (LANGUAGE §6, PARAGRAPH_OPTIMIZATION "Ragged lines"): over frame
 * widths in sixteenths of an inch, at start, end and center alignment, hyphenated or not, and at
 * start in a right-to-left paragraph, read from the composed widths, not the scorer:
 * - the line composer leaves no line before the last ending at a space short by more than the
 *   next line's first word and a space (it would fit there);
 * - the paragraph composer's layout costs no more than the line composer's, each costed from its
 *   composed widths (ragged_cost), wherever neither holds an overfull line: so where it leaves
 *   such a line, that is the recorded reason, a fuller line there costing a worse rag later.
 * The exemptions are counted. Every layout equals cold through a plan store (styled_layout). */
static bool ragged_lines_fill(void)
{
    static const char *const texts[] = {
        "The hyphenated style hyphenates: its first line, in small capitals, ends inside a word.",
        "A b c d extraordinarily comprehensive, unaccountably e f g h considerations.",
        ("Ragged text fills each line with the words that fit, and leaves a line short only where "
         "a fuller one would make a worse rag below it.")};
    static const char *const styles[] = {
        "\\style(p, align: start)", "\\style(p, align: end)", "\\style(p, align: center)",
        "\\style(p, align: start, hyphenate: true, language: \"en-us\")",
        "\\style(p, align: start, direction: rtl)"};
    static styled_set paragraph, line, word;
    const litryn_layout_unit space = LITRYN_LAYOUT_ONE_INCH / 24; /* Tinos 12pt: 3pt. */
    size_t layouts = 0, short_lines = 0, exempt = 0, compared = 0;
    for (size_t t = 0; t < sizeof(texts) / sizeof(*texts); ++t)
        for (size_t k = 0; k < sizeof(styles) / sizeof(*styles); ++k)
            for (unsigned sixteenths = 24; sixteenths <= 72; ++sixteenths)
            {
                char frame[160], body[512], local[192];
                snprintf(frame, sizeof(frame),
                         "\\frame(f,x:1in,y:1in,width:%u.%04uin,height:5in,inset:0in,gutter:0in)",
                         sixteenths / 16, sixteenths % 16 * 625);
                snprintf(body, sizeof(body), "\\block(p){%s}", texts[t]);
                snprintf(local, sizeof(local), "%.*s, composer: line)",
                         (int)(strlen(styles[k]) - 1), styles[k]);
                CHECK(styled_layout(styles[k], frame, "f", body, &paragraph) &&
                      paragraph.refused == LITRYN_TYPESETTING_SHAPED &&
                      styled_layout(local, frame, "f", body, &line) &&
                      line.refused == LITRYN_TYPESETTING_SHAPED);
                layouts += 2;
                const litryn_layout_unit measure =
                    (litryn_layout_unit)sixteenths * LITRYN_LAYOUT_ONE_INCH / 16;
                const char *text = texts[t];
                /* The line composer's layout is one the paragraph composer could take: with no
                 * overfull line in either, it costs no more. */
                bool overfull = false;
                for (size_t i = 0; i < paragraph.line_count; ++i)
                    overfull |= paragraph.lines[i].advance > measure;
                for (size_t i = 0; i < line.line_count; ++i)
                    overfull |= line.lines[i].advance > measure;
                /* Nor where the line composer leaves a line short by more than the rag zone (a
                 * quarter of the measure), which the paragraph composer's first tolerance pass
                 * refuses ("Tolerance passes"). */
                for (size_t i = 0; i + 1 < line.line_count; ++i)
                    overfull |= measure - line.lines[i].advance > measure / 4;
                if (!overfull && ragged_cost(&paragraph, measure, text) >
                                     ragged_cost(&line, measure, text) + 1e-6)
                {
                    fprintf(stderr, "text %zu style %zu width %u/16in: rag %.6f, filled %.6f\n", t,
                            k, sixteenths, ragged_cost(&paragraph, measure, text),
                            ragged_cost(&line, measure, text));
                    CHECK(false);
                }
                compared += !overfull;
                for (int composer = 0; composer < 2; ++composer)
                {
                    const styled_set *set = composer ? &line : &paragraph;
                    for (size_t i = 0; i + 1 < set->line_count; ++i)
                    {
                        const size_t at = set->lines[i + 1].logical_start;
                        if (!at || text[at - 1] != ' ' || set->lines[i].advance >= measure)
                            continue;
                        size_t end = at;
                        while (text[end] && text[end] != ' ')
                            ++end;
                        char alone[160];
                        snprintf(alone, sizeof(alone), "\\block(p){%.*s}", (int)(end - at),
                                 text + at);
                        CHECK(styled_layout("\\style(p, align: start)",
                                            "\\frame(f,x:1in,y:1in,width:6in,height:5in,inset:0in,"
                                            "gutter:0in)",
                                            "f", alone, &word) &&
                              word.line_count == 1);
                        if (measure - set->lines[i].advance < word.lines[0].advance + space)
                            continue;
                        ++short_lines;
                        const double kept = ragged_cost(&paragraph, measure, text);
                        const double filled = ragged_cost(&line, measure, text);
                        if (composer || kept > filled + 1e-6)
                        {
                            fprintf(stderr,
                                    "text %zu style %zu composer %d width %u/16in: line %zu %lld "
                                    "short of %lld beside \"%.*s\" (%lld); cost %.6f, filled "
                                    "%.6f\n",
                                    t, k, composer, sixteenths, i, (long long)set->lines[i].advance,
                                    (long long)measure, (int)(end - at), text + at,
                                    (long long)word.lines[0].advance, kept, filled);
                            CHECK(false);
                        }
                        ++exempt;
                    }
                }
            }
    CHECK(layouts && compared);
    printf("PASS ragged lines: %zu layouts, the paragraph composer's rag no worse than the line "
           "composer's in %zu pairs; %zu lines short where the next word fits, each the paragraph "
           "composer's, its rag no worse than the filled one (%zu exempt)\n",
           layouts, compared, short_lines, exempt);
    return true;
}

/* A soft hyphen's shown hyphen (LANGUAGE §6) takes the face of the text before it, the word's
 * left part, wherever the U+00AD stands: after a bold left part outside its \\strong, bold; after a
 * plain one before a \\strong right part, plain. Written `\\-` or as U+00AD alike. */
static bool soft_hyphen_faces(void)
{
    static const char *const bodies[] = {"\\strong{Long words: incompre}\\-hensibilities",
                                         "\\strong{Long words: incompre}\xc2\xad"
                                         "hensibilities",
                                         "Long words: incompre\\-\\strong{hensibilities}",
                                         "Long words: incompre\xc2\xad\\strong{"
                                         "hensibilities}"};
    static styled_set set;
    for (size_t i = 0; i < sizeof(bodies) / sizeof(*bodies); ++i)
    {
        const bool left_bold = i < 2;
        /* A width whose first line ends at the soft hyphen: "Long words: incompre" is 20 bytes,
         * the soft hyphen 2 more. */
        bool found = false;
        for (unsigned tenths = 16; tenths <= 20 && !found; ++tenths)
        {
            char frame[128];
            snprintf(frame, sizeof(frame),
                     "\\frame(f,x:1in,y:1in,width:%u.%uin,height:5in,inset:0in,gutter:0in)",
                     tenths / 10, tenths % 10);
            CHECK(styled_layout("\\style(unused, color: (r: 0, g: 0, b: 0))", frame, "f", bodies[i],
                                &set) &&
                  set.refused == LITRYN_TYPESETTING_SHAPED);
            if (set.line_count != 2 || set.lines[1].logical_start != 22)
                continue;
            found = true;
            if (styled_draws(&set, 0, false, left_bold ? 2 : 1) == SIZE_MAX ||
                styled_draws(&set, 1, false, left_bold ? 1 : 2) == SIZE_MAX)
            {
                for (size_t d = 0; d < set.draw_count; ++d)
                    fprintf(stderr, "soft hyphen body %zu draw %zu line %zu face %u\n", i, d,
                            set.draws[d].line, (unsigned)set.draws[d].face.value);
                CHECK(false);
            }
        }
        CHECK(found);
    }
    /* After a script or raised text, bold too, the hyphen keeps its own style: plain, at the
     * text's size, on the line's baseline. */
    static const char *const kept[] = {
        "Long words: \\strong{incompre^{ss}}\\-hensibilities",
        "Long words: \\strong{incompre_{ss}}\\-hensibilities",
        "Long words: \\format(baseline-shift: 3pt, font-weight: 700){incompress}\\-hensibilities"};
    for (size_t i = 0; i < sizeof(kept) / sizeof(*kept); ++i)
    {
        bool found = false;
        for (unsigned tenths = 16; tenths <= 22 && !found; ++tenths)
        {
            char frame[128];
            snprintf(frame, sizeof(frame),
                     "\\frame(f,x:1in,y:1in,width:%u.%uin,height:5in,inset:0in,gutter:0in)",
                     tenths / 10, tenths % 10);
            CHECK(styled_layout("\\style(unused, color: (r: 0, g: 0, b: 0))", frame, "f", kept[i],
                                &set) &&
                  set.refused == LITRYN_TYPESETTING_SHAPED);
            /* "Long words: incompress" is 22 bytes, the soft hyphen 2 more. */
            if (set.line_count != 2 || set.lines[1].logical_start != 24)
                continue;
            found = true;
            size_t hyphen = SIZE_MAX, after = SIZE_MAX;
            for (size_t d = 0; d < set.draw_count; ++d)
            {
                hyphen = set.draws[d].line == 0 ? d : hyphen;
                after = set.draws[d].line == 1 && after == SIZE_MAX ? d : after;
            }
            CHECK(hyphen != SIZE_MAX && after != SIZE_MAX);
            const styled_draw *h = &set.draws[hyphen], *a = &set.draws[after];
            if (h->face.value != 1 || h->size.absolute.numerator != a->size.absolute.numerator ||
                h->size.absolute.denominator != a->size.absolute.denominator ||
                h->size.em.numerator != a->size.em.numerator)
            {
                fprintf(stderr, "soft hyphen kept body %zu: face %u size %llu/%llu\n", i,
                        (unsigned)h->face.value, (unsigned long long)h->size.absolute.numerator,
                        (unsigned long long)h->size.absolute.denominator);
                CHECK(false);
            }
        }
        CHECK(found);
    }
    puts("PASS soft hyphens: the shown hyphen in the face of the word's left part, its own after "
         "a script or raised text");
    return true;
}

/* The one of `count` spans, each beginning with its first byte and its length, over byte `at`. */
static const void *span_holding(const void *spans, size_t count, size_t width, size_t at)
{
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_text_span bytes = litryn_text_span_at(spans, width, i);
        if (at >= bytes.logical_start && at - bytes.logical_start < bytes.logical_length)
        {
            return (const unsigned char *)spans + i * width;
        }
    }
    return NULL;
}

/* Whether each byte of the text from `from` up to `to` has in `x` what its own context draws it in
 * if it is of `paragraph`, and else nothing. */
static bool bytes_drawn_in(const litryn_text_itemization_view *items, size_t paragraph, size_t from,
                           size_t to, const litryn_run_spans *x)
{
    static const litryn_u32 kinds[LITRYN_RUN_DECORATIONS] = {
        LITRYN_TYPOGRAPHY_STRIKE, LITRYN_TYPOGRAPHY_UNDERLINE, LITRYN_TYPOGRAPHY_OVERLINE};
    litryn_text_cursor at = {0};
    for (size_t i = 0; i < items->mapping_count; ++i)
    {
        const litryn_text_mapping m = litryn_text_mapping_at(items, &at, i);
        const litryn_typography_values *v = litryn_text_context_at(items, m.context)->values;
        const litryn_typography_line *own[LITRYN_RUN_DECORATIONS] = {&v->strike, &v->underline,
                                                                     &v->overline};
        for (size_t b = m.logical_start; b < m.logical_start + m.logical_length; ++b)
        {
            if (b < from || b >= to)
            {
                continue;
            }
            const bool here = litryn_text_paragraph_holding(items, b, false) == paragraph;
            const litryn_text_display_color *color =
                span_holding(x->colors, x->color_count, sizeof(*color), b);
            CHECK((color ? color->color : 0) == (here ? v->color : 0));
            const litryn_text_display_line *stroke =
                span_holding(x->strokes, x->stroke_count, sizeof(*stroke), b);
            CHECK(!stroke == !(here && v->stroked) &&
                  (!stroke || stroke->color == v->text_stroke.color));
            for (size_t k = 0; k < LITRYN_RUN_DECORATIONS; ++k)
            {
                const litryn_run_decoration *d = &x->decorations[k];
                const bool drawn = here && (v->decoration & kinds[k]);
                const litryn_text_display_line *line =
                    span_holding(d->lines, d->line_count, sizeof(*line), b);
                CHECK(!span_holding(d->spans, d->count, sizeof(*d->spans), b) == !drawn);
                CHECK(!line == !(drawn && own[k]->color) &&
                      (!line || line->color == own[k]->color));
            }
        }
    }
    return true;
}

/* The bytes of paragraph `i`. */
static litryn_text_span bytes_of(const litryn_text_itemization_view *items, size_t i)
{
    litryn_text_cursor at = {0};
    const litryn_text_paragraph p = litryn_text_paragraph_at(items, &at, i);
    return (litryn_text_span){p.logical_start, p.logical_length};
}

/* The first paragraph of a text, one long enough for many chunks, asked for a line of it at a time:
 * one alone reads the chunks round it, and all of them one after another each chunk once. */
static bool lines_drawn_in(const litryn_text_itemization_view *items, litryn_text_decorations *d)
{
    enum
    {
        LINE = 40
    };

    const litryn_text_span all = bytes_of(items, 0);
    static const size_t places[] = {5, 2, 9, 0};
    litryn_run_spans x;
    CHECK(!all.logical_start && items->chunk_count > 12);
    for (size_t i = 0; i < sizeof(places) / sizeof(*places); ++i)
    {
        const size_t made = d->work.made;
        const size_t at = all.logical_length / 10 * places[i];
        CHECK(litryn_text_decorations_spans(d, 0, at, at + LINE, &x) == LITRYN_OK);
        CHECK(d->work.made > made && d->work.made - made <= 3);
        CHECK(bytes_drawn_in(items, 0, at, at + LINE, &x));
    }
    const size_t made = d->work.made;
    for (size_t at = 0; at < all.logical_length; at += LINE)
    {
        const size_t left = all.logical_length - at;
        const size_t end = at + (left < LINE ? left : LINE);
        CHECK(litryn_text_decorations_spans(d, 0, at, end, &x) == LITRYN_OK);
        CHECK(bytes_drawn_in(items, 0, at, end, &x));
    }
    CHECK(d->work.made - made < items->chunk_count);
    CHECK(litryn_text_decorations_spans(d, 0, all.logical_length - 1, all.logical_length + 1, &x) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    return true;
}

/* What lines are drawn in (src/text_decorations.h) is read for one paragraph as its lines ask,
 * whichever was asked for before, and once however often they do: each byte has its own context's
 * colour, lines and stroke, and a span goes on as long as they are the same. Of a long one no more
 * is read than the lines that ask stand in. */
static bool paragraphs_drawn_in(void)
{
#define PAGINATE "\\style(basic, font-family: \"Tinos\")\n\\document(style: basic)\n\\paginate(a){"
    static const char text[] = PAGINATE
        "plain \\color(red){red \\color(blue){blue \\strike{struck}} red} plain\n\n"
        "nothing is drawn here\n\n"
        "\\underline{under \\format(overline: true, strike: red){all three} under}\n\n"
        "\\format(text-stroke: red){stroked \\format(text-stroke: none){not} \\strike{stroked}}\n\n"
        "\\color(red){one}\\color(red){, going on}}\n";

    /* Spans of colour and stroke, and pieces and written lines of each kind, by paragraph. */
    static const struct
    {
        size_t colors, strokes, pieces[LITRYN_RUN_DECORATIONS], lines[LITRYN_RUN_DECORATIONS];
    } expected[] = {{3, 0, {1, 0, 0}, {0, 0, 0}},
                    {0, 0, {0, 0, 0}, {0, 0, 0}},
                    {0, 0, {1, 1, 1}, {1, 0, 0}},
                    {0, 2, {1, 0, 0}, {0, 0, 0}},
                    {1, 0, {0, 0, 0}, {0, 0, 0}}};

    static const size_t order[] = {4, 0, 3, 1, 2};
    test_allocator_state fonts_memory = {0};
    test_allocator_state memory = {0};
    litryn_font_opentype *fonts;
    CHECK(open_fonts(&fonts_memory, &fonts, 0));
    litryn_typesetting_harfbuzz_context hb = {.allocator = test_allocator_make(&memory)};
    static char words[1 << 14];
    size_t length = (size_t)snprintf(words, sizeof(words), "%s", PAGINATE);
    for (size_t i = 0; i < 200; ++i)
    {
        length += (size_t)snprintf(words + length, sizeof(words) - length,
                                   "\\color(red){red} \\underline{under} and plain, ");
    }
    snprintf(words + length, sizeof(words) - length, "to its end.}\n");
    const char *const bodies[] = {text, PAGINATE "nothing is drawn\n\nin all of this}\n", words};
    for (size_t kind = 0; kind < sizeof(bodies) / sizeof(*bodies); ++kind)
    {
        const char *body = bodies[kind];
        const bool plain = kind == 1;
        fixture f;
        CHECK(create(&f, body, 0));
        litryn_publishing_report graph;
        litryn_document_report document;
        CHECK(text_document(&f, body, &graph, &document));
        const litryn_text_layout_request q = layout_input(
            litryn_content_realization_items(litryn_document_realization(document.result)), fonts,
            &hb);
        litryn_text_itemization_view items;
        CHECK(litryn_text_itemization_get(q.items, &items) == LITRYN_OK);
        const litryn_typesetting_request sq = {.itemization = q.items,
                                               .resolve_font = q.resolve_font,
                                               .font_user = q.font_user,
                                               .shape = q.shape,
                                               .shape_user = q.shape_user};
        litryn_typesetting_report shaped;
        CHECK(litryn_typesetting_shape(test_allocator_make(&memory), &sq, &shaped) == LITRYN_OK &&
              shaped.outcome == LITRYN_TYPESETTING_SHAPED);
        litryn_text_decorations d;
        CHECK(litryn_text_decorations_init(&d, test_allocator_make(&memory), &items,
                                           shaped.result) == LITRYN_OK);
        CHECK(!litryn_text_decorations_reader(&d) == plain);
        CHECK(body != words || lines_drawn_in(&items, &d));
        for (size_t i = 0; body == text && i < 2 * sizeof(order) / sizeof(*order); ++i)
        {
            const size_t paragraph = order[i / 2];
            const litryn_text_span own = bytes_of(&items, paragraph);
            const size_t end = own.logical_start + own.logical_length;
            litryn_run_spans x;
            CHECK(litryn_text_decorations_spans(&d, paragraph, own.logical_start, end, &x) ==
                  LITRYN_OK);
            CHECK(d.work.made == i / 2 + 1 && x.color_count == expected[paragraph].colors &&
                  x.stroke_count == expected[paragraph].strokes);
            for (size_t k = 0; k < LITRYN_RUN_DECORATIONS; ++k)
            {
                CHECK(x.decorations[k].count == expected[paragraph].pieces[k] &&
                      x.decorations[k].line_count == expected[paragraph].lines[k]);
            }
            CHECK(bytes_drawn_in(&items, paragraph, 0, SIZE_MAX, &x));
        }
        litryn_run_spans none;
        CHECK(litryn_text_decorations_spans(&d, items.chunk_count, 0, 1, &none) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
        litryn_text_decorations_destroy(&d);
        litryn_typesetting_destroy(shaped.result);
        litryn_document_destroy(document.result);
        litryn_document_report_release(&document);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    litryn_font_opentype_destroy(fonts);
    CHECK(!memory.live_count && !memory.metadata_error && !fonts_memory.live_count);
#undef PAGINATE
    puts("PASS lines drawn in: colours, lines and strokes read for one paragraph as it is asked "
         "for, of a long one where its lines stand, each byte its own context's");
    return true;
}

/* First-line styles (LANGUAGE §4): the paragraph's first line, as composition breaks it, takes
 * the named style's text properties, and only it: every draw of line 1 in the style's colour and
 * bold face, none of line 2's; the first line fits its measure and, set larger, is taller. Wider
 * frames never end it earlier. Inline formatting inside it keeps its own (an \emph word is bold
 * italic, an em size takes the first line's); automatic hyphenation ends it only where the style
 * keeps the face (a colour does, a weight does not), an authored \- either way, its hyphen styled
 * and the word's rest not; with a drop cap the cap takes its own style
 * and the rest of line 1 the first line's; right to left works the same; a \newline ends it.
 * A list's item takes its list's first-line style, its marker not. Ragged, over widths finer than a
 * word, for a style wider and one narrower than the text and one with negative tracking over
 * kerning pairs, line 1 ending at the next break seen is always wider than the widths that ended
 * it earlier: the last word end that fits. In frames of unequal widths it is chosen at the
 * narrowest. Every layout through a plan store equals cold, and its
 * second layout probes nothing (styled_layout). */
static bool first_line_styles(void)
{
    static const char words[] =
        "Once the mist lifts off the water the river shows its whole length from the weir to "
        "the sea wall, the reed beds on the near bank and the willows over the ford, and far off "
        "the grey line of the estuary where the tide is turning again.";
    const char *lead = "\\style(lead, font-weight: 700, font-size: 14pt, "
                       "color: (r: 150, g: 40, b: 30))\n"
                       "\\style(opening, first-line-style: lead)";
    static styled_set set;
    char body[2048], frame[256];
    size_t previous_end = 0;
    for (unsigned eighths = 16; eighths <= 40; ++eighths)
    {
        snprintf(frame, sizeof(frame),
                 "\\frame(f,x:1in,y:1in,width:%u.%03uin,height:5in,inset:0in,gutter:0in)",
                 eighths / 8, eighths % 8 * 125);
        snprintf(body, sizeof(body), "\\block(opening){%s}\nAfter it.", words);
        CHECK(styled_layout(lead, frame, "f", body, &set) &&
              set.refused == LITRYN_TYPESETTING_SHAPED && set.line_count >= 3);
        const styled_line *l = set.lines;
        /* Line 1 bold and red, line 2 neither; nothing overfull; line 1 taller. */
        const size_t first = styled_draws(&set, 0, true, 2);
        CHECK(first != SIZE_MAX && first > 0 && styled_draws(&set, 1, false, 1) != SIZE_MAX);
        CHECK(!(l[0].flags & 8u) &&
              l[0].advance <= (litryn_layout_unit)eighths * LITRYN_LAYOUT_ONE_INCH / 8);
        CHECK(l[0].block_end - l[0].block_start > l[1].block_end - l[1].block_start);
        CHECK(l[1].logical_start >= previous_end);
        previous_end = l[1].logical_start;
    }
    /* An \emph word on the first line is bold italic (face 4); after it, plain italic (3). */
    snprintf(body, sizeof(body),
             "\\block(opening){Once the \\emph{mist} lifts off the water the river shows its "
             "whole length from the weir to the sea wall, and the \\emph{reeds} bend.}");
    CHECK(styled_layout(lead, "\\frame(f,x:1in,y:1in,width:4in,height:5in,inset:0in,gutter:0in)",
                        "f", body, &set) &&
          set.refused == LITRYN_TYPESETTING_SHAPED);
    bool bold_italic = false, italic = false;
    for (size_t i = 0; i < set.draw_count; ++i)
    {
        bold_italic |= set.draws[i].line == 0 && set.draws[i].face.value == 4;
        italic |= set.draws[i].line > 0 && set.draws[i].face.value == 3;
    }
    CHECK(bold_italic && italic && styled_draws(&set, 0, true, 0) != SIZE_MAX);
    /* Hyphenated automatically, a bold line 1 still ends at a word's end (the prose policy
     * hyphenates within one face, and the word's rest takes the text's); a red or a larger one, in
     * the text's face, may end inside a word; at an authored \\- it ends in a hyphen, which takes
     * the style while the word's rest, on line 2, does not. */
    for (unsigned authored = 0; authored < 4; ++authored)
    {
        /* 2: a red first line, 3: a larger one, each in the text's face. */
        const bool kept = authored >= 2, red = authored != 3;
        const char *words_in = authored == 1
                                   ? "Extra\\-ordinarily compre\\-hensive environ\\-mental "
                                     "considerations notwith\\-standing, responsi\\-bilities"
                                   : "Extraordinarily comprehensive environmental "
                                     "considerations notwithstanding, responsibilities";
        /* The logical text: each \\- is one soft hyphen, two bytes. */
        char logical[256];
        size_t n = 0;
        for (const char *p = words_in; *p; ++p)
        {
            if (p[0] == '\\' && p[1] == '-')
            {
                logical[n++] = (char)0xc2;
                logical[n++] = (char)0xad;
                ++p;
            }
            else
                logical[n++] = *p;
        }
        logical[n] = 0;
        snprintf(body, sizeof(body), "\\block(opening){%s}", words_in);
        size_t inside = 0;
        for (unsigned sixteenths = 24; sixteenths <= 40; ++sixteenths)
        {
            snprintf(frame, sizeof(frame),
                     "\\frame(f,x:1in,y:1in,width:%u.%04uin,height:5in,inset:0in,gutter:0in)",
                     sixteenths / 16, sixteenths % 16 * 625);
            CHECK(styled_layout(
                      !red   ? "\\style(lead, font-size: 14pt)\n"
                               "\\style(opening, first-line-style: lead, hyphenate: true, "
                               "language: \"en-us\")"
                      : kept ? "\\style(lead, color: (r: 150, g: 40, b: 30))\n"
                               "\\style(opening, first-line-style: lead, hyphenate: true, "
                               "language: \"en-us\")"
                             : "\\style(lead, font-weight: 700, color: (r: 150, g: 40, b: 30))\n"
                               "\\style(opening, first-line-style: lead, hyphenate: true, "
                               "language: \"en-us\")",
                      frame, "f", body, &set) &&
                  set.refused == LITRYN_TYPESETTING_SHAPED && set.line_count >= 2);
            CHECK(styled_draws(&set, 0, red, kept ? 1 : 2) != SIZE_MAX &&
                  styled_draws(&set, 1, false, 1) != SIZE_MAX && !(set.lines[0].flags & 8u));
            const size_t next = set.lines[1].logical_start;
            CHECK(next > 0 && next < n);
            inside += logical[next - 1] != ' ';
        }
        CHECK(authored ? inside > 0 : inside == 0);
    }
    /* A drop cap takes its own style; the rest of the first line the first line's. */
    snprintf(body, sizeof(body), "\\block(opening){%s}", words);
    CHECK(styled_layout("\\style(lead, color: (r: 150, g: 40, b: 30))\n"
                        "\\style(capital, color: (r: 0, g: 0, b: 200))\n"
                        "\\style(opening, drop-cap: 2, drop-cap-style: capital, "
                        "first-line-style: lead)",
                        "\\frame(f,x:1in,y:1in,width:4in,height:5in,inset:0in,gutter:0in)", "f",
                        body, &set) &&
          set.refused == LITRYN_TYPESETTING_SHAPED);
    CHECK(set.draws[0].line == 0 && set.draws[0].color == (LITRYN_TYPOGRAPHY_COLOR_SET | 0xc8u) &&
          set.draws[1].color == STYLED_RED && styled_draws(&set, 1, false, 0) != SIZE_MAX);
    /* Right to left: the first line's Hebrew words take the style. */
    snprintf(body, sizeof(body), "\\block(opening){");
    for (int i = 0; i < 30; ++i)
        strcat(body, "\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d \xd7\xa2\xd7\x95\xd7\x9c\xd7\x9d ");
    strcat(body, "}");
    CHECK(styled_layout(lead, "\\frame(f,x:1in,y:1in,width:3in,height:5in,inset:0in,gutter:0in)",
                        "f", body, &set) &&
          set.refused == LITRYN_TYPESETTING_SHAPED && set.line_count >= 3);
    CHECK(styled_draws(&set, 0, true, 0) != SIZE_MAX &&
          styled_draws(&set, 1, false, 0) != SIZE_MAX);
    /* A first line ending at a \newline styles the text before it alone. */
    CHECK(styled_layout(lead, "\\frame(f,x:1in,y:1in,width:4in,height:5in,inset:0in,gutter:0in)",
                        "f",
                        "\\block(opening){Short opening\\newline()then the rest of a paragraph "
                        "long enough to run past the measure of the frame and onto more lines.}",
                        &set) &&
          set.refused == LITRYN_TYPESETTING_SHAPED);
    if (set.probes != 1)
        fprintf(stderr, "newline first line: %zu probes, line 2 at %zu\n", set.probes,
                set.lines[1].logical_start);
    CHECK(set.probes == 1);
    CHECK(set.lines[1].logical_start > 13 && set.lines[1].logical_start <= 16 &&
          styled_draws(&set, 0, true, 2) != SIZE_MAX && styled_draws(&set, 0, true, 2) > 0 &&
          styled_draws(&set, 1, false, 1) != SIZE_MAX);
    /* Inside the first line an em size resolves against the first line's 14pt: 7pt. */
    CHECK(styled_layout("\\style(lead, italic: true, font-size: 14pt, "
                        "color: (r: 150, g: 40, b: 30))\n"
                        "\\style(opening, first-line-style: lead)",
                        "\\frame(f,x:1in,y:1in,width:4in,height:5in,inset:0in,gutter:0in)", "f",
                        "\\block(opening){One two \\format(font-size: 0.5em){three} four "
                        "five six seven eight nine ten eleven twelve thirteen fourteen.}",
                        &set) &&
          set.refused == LITRYN_TYPESETTING_SHAPED);
    bool half = false;
    for (size_t i = 0; i < set.draw_count && set.draws[i].line == 0; ++i)
    {
        half |=
            !set.draws[i].size.em.numerator && set.draws[i].face.value == 3 &&
            set.draws[i].size.absolute.numerator * 72 == 7 * set.draws[i].size.absolute.denominator;
    }
    CHECK(half);
    /* Ragged, over widths finer than any word: line 1 ends at the last word end that fits. For
     * successive breaks b and c seen, line 1 ending at c is wider than every width that ended
     * it at b. A style wider than the text, one narrower, and one with negative tracking over
     * kerning pairs on both sides of each break. */
    static const char kerned[] =
        "To AV, Wa. Yo T. VA AWAY Tavern LAVA Yvonne Watt Toyota Avery Wyatt Vale Tower "
        "Yaw AT Vow";

    static const struct
    {
        const char *style, *text;
    } sweeps[] = {{"font-weight: 700, font-size: 14pt", words},
                  {"font-size: 9pt", words},
                  {"tracking: -0.08em, font-size: 13pt", kerned}};

    static litryn_layout_unit widths[65], advances[65];
    static size_t breaks_at[65];
    for (size_t w = 0; w < sizeof(sweeps) / sizeof(*sweeps); ++w)
    {
        char styles[256];
        snprintf(styles, sizeof(styles),
                 "\\style(lead, %s)\n\\style(opening, first-line-style: lead, align: start)",
                 sweeps[w].style);
        snprintf(body, sizeof(body), "\\block(opening){%s}", sweeps[w].text);
        for (unsigned k = 0; k < 65; ++k)
        {
            snprintf(frame, sizeof(frame),
                     "\\frame(f,x:1in,y:1in,width:%u.%06uin,height:5in,inset:0in,gutter:0in)",
                     2 + k / 64, k % 64 * 15625);
            CHECK(styled_layout(styles, frame, "f", body, &set) &&
                  set.refused == LITRYN_TYPESETTING_SHAPED && set.line_count >= 2);
            widths[k] =
                2 * LITRYN_LAYOUT_ONE_INCH + (litryn_layout_unit)k * LITRYN_LAYOUT_ONE_INCH / 64;
            advances[k] = set.lines[0].advance;
            breaks_at[k] = set.lines[1].logical_start;
            CHECK(advances[k] <= widths[k] && (!k || breaks_at[k] >= breaks_at[k - 1]));
        }
        size_t distinct = 0;
        for (unsigned k = 0; k < 65; ++k)
        {
            size_t next = 0;
            while (next < 65 && breaks_at[next] <= breaks_at[k])
                ++next;
            if (next < 65)
                CHECK(advances[next] > widths[k]);
            distinct += !k || breaks_at[k] != breaks_at[k - 1];
        }
        CHECK(distinct >= 3);
    }
    /* A list's item takes its list's first-line style; its marker keeps its own. */
    CHECK(styled_layout("\\style(lead, font-weight: 700, font-size: 14pt, "
                        "color: (r: 150, g: 40, b: 30))\n"
                        "\\style(for: \\list, first-line-style: lead)",
                        "\\frame(f,x:1in,y:1in,width:4in,height:5in,inset:0in,gutter:0in)", "f",
                        "\\list{\\item{Once the mist lifts off the water the river shows its "
                        "whole length from the weir to the sea wall and the reed beds.}}",
                        &set) &&
          set.refused == LITRYN_TYPESETTING_SHAPED);
    size_t marker_plain = 0, item_red = 0, item_line = SIZE_MAX;
    for (size_t i = 0; i < set.line_count; ++i)
        if (set.lines[i].paragraph == 1 && item_line == SIZE_MAX)
            item_line = i;
    for (size_t i = 0; i < set.draw_count; ++i)
    {
        const size_t paragraph = set.lines[set.draws[i].line].paragraph;
        marker_plain += paragraph == 0 && set.draws[i].color != STYLED_RED;
        item_red += set.draws[i].line == item_line && set.draws[i].color == STYLED_RED;
    }
    if (!(marker_plain && item_red && item_line != SIZE_MAX &&
          styled_draws(&set, item_line, true, 2) != SIZE_MAX))
        for (size_t i = 0; i < set.line_count; ++i)
            fprintf(stderr, "list line %zu paragraph %zu start %zu\n", i, set.lines[i].paragraph,
                    set.lines[i].logical_start);
    CHECK(marker_plain && item_red && item_line != SIZE_MAX &&
          styled_draws(&set, item_line, true, 2) != SIZE_MAX);
    /* Frames of unequal widths: the first line is chosen at the narrowest, so that it fits
     * wherever it lands; here it stands in the wider. */
    snprintf(body, sizeof(body), "Before.\n\n\\block(opening){%s}", words);
    CHECK(styled_layout("\\style(lead, font-weight: 700, color: (r: 150, g: 40, b: 30))\n"
                        "\\style(opening, first-line-style: lead, align: start)",
                        "\\frame(f,x:1in,y:1in,width:4in,height:0.5in,inset:0in,gutter:0in)\n"
                        "\\frame(g,x:1in,y:3in,width:3in,height:4in,inset:0in,gutter:0in)",
                        "f, g", body, &set) &&
          set.refused == LITRYN_TYPESETTING_SHAPED && set.line_count >= 3);
    CHECK(set.lines[1].paragraph == 1 && styled_draws(&set, 1, true, 2) != SIZE_MAX &&
          set.lines[1].advance <= 3 * LITRYN_LAYOUT_ONE_INCH &&
          styled_draws(&set, 2, false, 1) != SIZE_MAX);
    puts("PASS first-line styles: line 1 alone styled as broken, fitting, never earlier in wider "
         "frames, inline formatting kept, a hyphen at an authored break styled, an "
         "automatic one only in the text's face, a drop cap, right to left, a \\newline, em sizes, "
         "a list item and not its "
         "marker; ragged, the last fitting word end over 65 widths for a wider, a "
         "narrower and "
         "a negatively tracked kerned style; unequal frames at the narrowest; reuse equal to cold, "
         "no "
         "probe kept");
    return true;
}

static bool frame_composition_pipeline(void)
{
    const char *source =
        "\\style(basic, font-family:\"Tinos\",font-size:12pt, align:justify)\n"
        "\\document(style: basic)\n"
        "\\page(p1,width:6in,height:8in,bleed:0in){\n"
        "  \\frame(last,x:2in,y:2in,width:3in,height:1in/4,inset:0in,gutter:0in,columns:1)\n"
        "  \\frame(rlast,x:2in,y:5in,width:1in,height:1in/4,inset:0in,gutter:0in,columns:1)\n"
        "  \\frame(blank,x:1in,y:6in,width:2in,height:1in,inset:0in,gutter:0in,columns:1)\n"
        "}\n"
        "\\page(p2,width:7in,height:9in,bleed:0in){\n"
        "  \\frame(first,x:1in,y:1in,width:2in,height:1in/4,inset:0in,gutter:0in,columns:1)\n"
        "  \\frame(whole,x:1in,y:3in,width:3in,height:2in,inset:0in,gutter:0in,columns:1)\n"
        "  \\frame(rfirst,x:1in,y:5in,width:1in,height:1in/4,inset:0in,gutter:0in,columns:1)\n"
        "}\n"
        "\\story(s,through:[first,last]){A\\newline()B\\newline()\\letter\\newline()D\\newline()"
        "E}\n"
        "\\story(whole-text,through:[whole]){\\block(composer:line){\\strong{Whole} "
        "\\emph{story.} \\letter \\echo{forwarded}}}\n"
        "\\story(reading,through:[rfirst,rlast]){One two three four five six seven eight nine "
        "ten.}\n"
        "\\story(blank-text,through:[blank]){\\blankline()}\n"
        "\n"
        "\n"
        "\n"
        "\n"
        "\n"
        "\n"
        "\\command(letter){ return doc.text('C') }\n"
        "\\command(echo, takes: inline){ return doc.forward(body) }\n";
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, &graph) == LITRYN_OK &&
          graph.result);
    litryn_document_request dq = document_request(&f);
    dq.document.publishing = graph.result;
    litryn_document_report document;
    CHECK(litryn_document_evaluate(litryn_allocator_system(), &dq, &document) == LITRYN_OK &&
          document.result);
    litryn_composition_spec policy;
    CHECK(litryn_document_composition(document.result, &policy) == LITRYN_OK && policy.optimized);
    test_allocator_state fonts_memory = {0};
    test_allocator_state memory = {0};
    litryn_font_opentype *fonts;
    CHECK(open_fonts(&fonts_memory, &fonts, 0));
    litryn_typesetting_harfbuzz_context hb = {.allocator = test_allocator_make(&memory)};
    litryn_text_layout_request q = layout_input(
        litryn_content_realization_items(litryn_document_realization(document.result)), fonts, &hb);
    /* The story's one paragraph's inputs, which frames.inputs_has states it has. */
    litryn_paragraph_inputs row = {0};
    litryn_text_layout_frames frames = {
        .publishing = graph.result, .paragraph_inputs = &row, .input_count = 1};
    q.frames = &frames;
    q.composition = &policy;
    q.page_extent = 0;
    litryn_text_layout_report report;
    const litryn_result status = litryn_text_layout(test_allocator_make(&memory), &q, &report);
    if (status != LITRYN_OK)
        fprintf(stderr, "frame composition status=%u\n", status);
    CHECK(status == LITRYN_OK && report.display && report.phase == LITRYN_TEXT_LAYOUT_READY &&
          report.optimized && !report.line_oriented && report.overset && report.placed_lines == 2);
    litryn_text_display_view view;
    CHECK(litryn_text_display_get(report.display, &view) == LITRYN_OK && view.framed &&
          view.overset && view.page_count == 2 && view.line_count == 2 && view.draw_count == 2 &&
          litryn_text_display_source_line(&view, 0) == 1 &&
          litryn_text_display_source_line(&view, 1) == 0);
    CHECK(litryn_text_display_line_composition_line(&view, 0) == 1 &&
          litryn_text_display_line_page(&view, 0) == 0 &&
          litryn_text_display_line_placed(&view, 0)->inline_origin == 2 * LITRYN_LAYOUT_ONE_INCH &&
          litryn_text_display_line_placed(&view, 0)->block_start == 2 * LITRYN_LAYOUT_ONE_INCH &&
          litryn_text_display_line_composition_line(&view, 1) == 0 &&
          litryn_text_display_line_page(&view, 1) == 1 &&
          litryn_text_display_line_placed(&view, 1)->inline_origin == LITRYN_LAYOUT_ONE_INCH &&
          litryn_text_display_line_placed(&view, 1)->block_start == LITRYN_LAYOUT_ONE_INCH);
    CHECK(report.line_usage[0].body == 3 * LITRYN_LAYOUT_ONE_INCH &&
          report.line_usage[1].body == 2 * LITRYN_LAYOUT_ONE_INCH &&
          view.page_boxes[0].paper_height == 8 * LITRYN_LAYOUT_ONE_INCH &&
          view.page_boxes[1].paper_height == 9 * LITRYN_LAYOUT_ONE_INCH);
    /* The same owned native display drives the existing independent SVG tuple oracle. */
    litryn_vector svg;
    litryn_text_svg_work work;
    CHECK(litryn_text_svg_fragment_observe(litryn_allocator_system(), report.display, svg_limits(),
                                           &svg, &work, NULL, NULL) == LITRYN_OK &&
          work.glyphs == 2 && svg_metadata(&svg, &view));
    litryn_vector_destroy(&svg);
    CHECK(frame_reuse_paint(&q, report.display));
    for (unsigned char transition = 1; transition <= 3; ++transition)
    {
        row.break_before = transition;
        frames.inputs_has |= LITRYN_PARAGRAPH_HAS_BREAKS;
        litryn_text_layout_report moved;
        /* A break the position already satisfies does nothing (LANGUAGE §7): at the start of
         * the thread, the first frame begins its frame and page, so the layout is the unbroken
         * one. The optimizer's transitions move from a region that begins neither. */
        CHECK(litryn_text_layout(test_allocator_make(&memory), &q, &moved) == LITRYN_OK &&
              moved.display && moved.overset && moved.placed_lines == 2);
        litryn_text_display_view mv;
        CHECK(litryn_text_display_get(moved.display, &mv) == LITRYN_OK && mv.line_count == 2 &&
              litryn_text_display_line_page(&mv, 0) == 0 &&
              litryn_text_display_line_composition_line(&mv, 0) == 1 &&
              litryn_text_display_line_placed(&mv, 0)->block_start == 2 * LITRYN_LAYOUT_ONE_INCH &&
              litryn_text_display_line_page(&mv, 1) == 1 &&
              litryn_text_display_line_composition_line(&mv, 1) == 0 &&
              litryn_text_display_line_placed(&mv, 1)->block_start == LITRYN_LAYOUT_ONE_INCH);
        CHECK(frame_reuse_paint(&q, moved.display));
        if (transition == 3)
        {
            const size_t allocation_start = memory.attempts;
            litryn_text_layout_report repeated;
            CHECK(litryn_text_layout(test_allocator_make(&memory), &q, &repeated) == LITRYN_OK &&
                  repeated.display);
            const size_t allocations = memory.attempts - allocation_start;
            litryn_text_display_destroy(repeated.display);
            const size_t live_owners = memory.live_count;
            for (size_t fail = 1; fail <= allocations; ++fail)
            {
                memory.fail_on_attempt = memory.attempts + fail;
                litryn_text_layout_report marker = {.display = moved.display, .placed_lines = 937};
                CHECK(litryn_text_layout(test_allocator_make(&memory), &q, &marker) ==
                          LITRYN_ERROR_OUT_OF_MEMORY &&
                      marker.display == moved.display && marker.placed_lines == 937 &&
                      memory.live_count == live_owners && !memory.metadata_error);
            }
            memory.fail_on_attempt = 0;
            printf("frame transitions: %zu allocation failures preserve published owner\n",
                   allocations);
        }
        litryn_text_display_destroy(moved.display);
    }
    row.break_before = 0;
    frames.inputs_has &= ~(unsigned)LITRYN_PARAGRAPH_HAS_BREAKS;
    /* Each frame fits one actual native line. Two-line split minima ask more than a frame holds,
     * so they stand aside (LANGUAGE §6): each frame takes its line and the rest is overset, under
     * either composer, never moved off the frames. */
    row.keep = (litryn_paragraph_keep){.minimum_before = 2, .minimum_after = 2};
    frames.inputs_has |= LITRYN_PARAGRAPH_HAS_KEEPS;
    for (unsigned mode = 0; mode < 2; ++mode)
    {
        const bool single = mode != 0;
        row.line_oriented = single;
        frames.inputs_has |= LITRYN_PARAGRAPH_HAS_COMPOSERS;
        litryn_text_layout_report kept;
        CHECK(litryn_text_layout(test_allocator_make(&memory), &q, &kept) == LITRYN_OK &&
              kept.display && kept.overset && kept.placed_lines == 2 && kept.selected_lines == 5);
        litryn_text_display_view kv;
        CHECK(litryn_text_display_get(kept.display, &kv) == LITRYN_OK && kv.framed && kv.overset &&
              kv.line_count == 2 && kv.page_count == 2 &&
              litryn_text_display_line_page(&kv, 0) == 0 &&
              litryn_text_display_line_page(&kv, 1) == 1);
        litryn_text_display_destroy(kept.display);
    }
    row.line_oriented = false;
    frames.inputs_has &= ~(unsigned)LITRYN_PARAGRAPH_HAS_COMPOSERS;
    const size_t before = memory.attempts;
    litryn_text_layout_report second;
    CHECK(litryn_text_layout(test_allocator_make(&memory), &q, &second) == LITRYN_OK &&
          second.display);
    const size_t attempts = memory.attempts - before;
    litryn_text_display_destroy(second.display);
    const size_t live = memory.live_count;
    for (size_t i = 1; i <= attempts; ++i)
    {
        memory.fail_on_attempt = memory.attempts + i;
        litryn_text_layout_report marker = {.display = report.display, .placed_lines = 937};
        CHECK(litryn_text_layout(test_allocator_make(&memory), &q, &marker) ==
                  LITRYN_ERROR_OUT_OF_MEMORY &&
              marker.display == report.display && marker.placed_lines == 937 &&
              memory.live_count == live && !memory.metadata_error);
    }
    memory.fail_on_attempt = 0;
    for (unsigned invalid = 0; invalid < 4; ++invalid)
    {
        if (invalid == 0)
            row.keep.minimum_before = 9;
        if (invalid == 1)
            row.keep.minimum_after = 9;
        if (invalid == 2)
            frames.input_count = 2;
        if (invalid == 3)
            frames.paragraph_inputs = NULL;
        litryn_text_layout_report marker = {.display = report.display, .placed_lines = 937};
        CHECK(litryn_text_layout(test_allocator_make(&memory), &q, &marker) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              marker.display == report.display && marker.placed_lines == 937 &&
              memory.live_count == live && !memory.metadata_error);
        row.keep = (litryn_paragraph_keep){.minimum_before = 2, .minimum_after = 2};
        frames.paragraph_inputs = &row;
        frames.input_count = 1;
    }
    row.keep = (litryn_paragraph_keep){0};
    frames.inputs_has &= ~(unsigned)LITRYN_PARAGRAPH_HAS_KEEPS;
    policy.optimized = false;
    CHECK(litryn_text_layout(test_allocator_make(&memory), &q, &second) == LITRYN_OK &&
          !second.display && second.unavailable_policy &&
          second.phase == LITRYN_TEXT_LAYOUT_POLICY);
    policy.optimized = true;
    q.page_extent = LITRYN_LAYOUT_ONE_INCH;
    CHECK(litryn_text_layout(test_allocator_make(&memory), &q, &second) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    q.page_extent = 0;
    q.limits.pages = 1;
    CHECK(litryn_text_layout(test_allocator_make(&memory), &q, &second) == LITRYN_ERROR_LIMIT);
    q.limits.pages = 10000;
    row.spacing = (litryn_paragraph_block_space){.before = -1};
    CHECK(litryn_text_layout(test_allocator_make(&memory), &q, &second) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    row.spacing = (litryn_paragraph_block_space){0};
    row.line_oriented = true;
    frames.inputs_has |= LITRYN_PARAGRAPH_HAS_COMPOSERS;
    CHECK(litryn_text_layout(test_allocator_make(&memory), &q, &second) == LITRYN_OK &&
          second.display && second.selected_lines == report.selected_lines);
    CHECK(frame_reuse_paint(&q, second.display));
    litryn_text_display_destroy(second.display);
    for (unsigned invalid = 0; invalid < 3; ++invalid)
    {
        frames.paragraph_inputs = invalid == 0 ? NULL : &row;
        frames.input_count = invalid == 1 ? 0 : 2;
        litryn_text_layout_report marker = {.placed_lines = 937};
        CHECK(litryn_text_layout(test_allocator_make(&memory), &q, &marker) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              marker.placed_lines == 937);
    }
    frames.paragraph_inputs = &row;
    frames.input_count = 1;
    row.line_oriented = false;
    frames.inputs_has &= ~(unsigned)LITRYN_PARAGRAPH_HAS_COMPOSERS;
    CHECK(memory.live_count == live && !memory.metadata_error);
    /* A complete selected story, with mixed native formatting and generated Content,
     * remains fully paintable; its declared before-space is dropped at its frame's top except
     * after an explicit page break, and a kept part stays (LANGUAGE §7). */
    dq.document.story = 1;
    litryn_document_report complete;
    CHECK(litryn_document_evaluate(litryn_allocator_system(), &dq, &complete) == LITRYN_OK &&
          complete.result);
    const char *expected[] = {"Whole story. C forwarded"};
    CHECK(document_text(complete.result, expected, 1));
    frames.story = 1;
    row.spacing.before = LITRYN_LAYOUT_ONE_INCH / 8;
    row.spacing.after = LITRYN_LAYOUT_ONE_INCH / 8;
    q.items = litryn_content_realization_items(litryn_document_realization(complete.result));
    /* Its \\block's composer:line is its paragraphs'; the story's own default is the document's. */
    CHECK(litryn_text_layout(test_allocator_make(&memory), &q, &second) == LITRYN_OK &&
          second.display && !second.overset && second.placed_lines == 1);
    litryn_text_display_view whole;
    CHECK(litryn_text_display_get(second.display, &whole) == LITRYN_OK && whole.framed &&
          !whole.overset && whole.page_boxes[0].blank && whole.line_count == 1 &&
          litryn_text_display_line_page(&whole, 0) == 1 &&
          litryn_text_display_line_placed(&whole, 0)->block_start == 3 * LITRYN_LAYOUT_ONE_INCH);
    {
        const unsigned char page_break = 3;
        const litryn_layout_unit kept = LITRYN_LAYOUT_ONE_INCH / 16;
        for (unsigned variant = 0; variant < 2; ++variant)
        {
            row.break_before = variant ? 0 : page_break;
            row.kept_before = variant ? kept : 0;
            frames.inputs_has =
                variant ? LITRYN_PARAGRAPH_HAS_KEPT_BEFORE : LITRYN_PARAGRAPH_HAS_BREAKS;
            litryn_text_layout_report spaced;
            litryn_text_display_view at;
            CHECK(litryn_text_layout(test_allocator_make(&memory), &q, &spaced) == LITRYN_OK &&
                  spaced.display && litryn_text_display_get(spaced.display, &at) == LITRYN_OK &&
                  at.line_count == 1 &&
                  litryn_text_display_line_placed(&at, 0)->block_start ==
                      3 * LITRYN_LAYOUT_ONE_INCH + (variant ? kept : row.spacing.before));
            litryn_text_display_destroy(spaced.display);
        }
        row.break_before = 0;
        row.kept_before = 0;
        frames.inputs_has = 0;
    }
    {
        /* A paragraph's inputs are checked where its record is made: a break past a right page, a
         * kept before-space below zero or past its before-space, and a table's space below zero
         * are refused; the same table with no space is set. */
        const unsigned char far_break = 6;
        const litryn_layout_unit below = -1, past = row.spacing.before + 1;
        const unsigned char cell = LITRYN_FLOW_CELL_OPENS | LITRYN_FLOW_CELL_TOP |
                                   LITRYN_FLOW_CELL_CLOSES | LITRYN_FLOW_ROW_OPENS |
                                   LITRYN_FLOW_ROW_CLOSES | LITRYN_FLOW_TABLE_OPENS |
                                   LITRYN_FLOW_TABLE_CLOSES;
        const litryn_layout_unit height = 0, edges[2] = {0, LITRYN_LAYOUT_ONE_INCH};
        const litryn_layout_unit spaces[2][2] = {{-1, 0}, {0, 0}};
        const litryn_paragraph_keep table_keep = {0}; /* A table's paragraphs have keeps. */
        for (unsigned bad = 0; bad < 5; ++bad)
        {
            row.break_before = bad == 0 ? far_break : 0;
            row.kept_before = bad == 1 ? below : bad == 2 ? past : 0;
            row.cell = bad >= 3 ? cell : 0;
            row.row_height = bad >= 3 ? height : 0;
            row.cell_edges[0] = bad >= 3 ? edges[0] : 0;
            row.cell_edges[1] = bad >= 3 ? edges[1] : 0;
            row.table_spaces[0] = bad >= 3 ? spaces[bad - 3][0] : 0;
            row.table_spaces[1] = bad >= 3 ? spaces[bad - 3][1] : 0;
            row.keep = bad >= 3 ? table_keep : (litryn_paragraph_keep){0};
            frames.inputs_has = bad == 0  ? LITRYN_PARAGRAPH_HAS_BREAKS
                                : bad < 3 ? LITRYN_PARAGRAPH_HAS_KEPT_BEFORE
                                          : LITRYN_PARAGRAPH_HAS_CELLS |
                                                LITRYN_PARAGRAPH_HAS_TABLE_SPACES |
                                                LITRYN_PARAGRAPH_HAS_KEEPS;
            litryn_text_layout_report marker = {.placed_lines = 937};
            const litryn_result made =
                litryn_text_layout(test_allocator_make(&memory), &q, &marker);
            if (bad < 4)
            {
                CHECK(made == LITRYN_ERROR_INVALID_ARGUMENT && marker.placed_lines == 937);
            }
            else
            {
                CHECK(made == LITRYN_OK && marker.display);
                litryn_text_display_destroy(marker.display);
            }
        }
        row = (litryn_paragraph_inputs){.spacing = row.spacing};
        frames.inputs_has = 0;
    }
    bool bold = false;
    bool italic = false;
    for (size_t i = 0; i < whole.draw_count; ++i)
    {
        bold |= litryn_text_display_draw_at(&whole, i).geometry.face.value == 2;
        italic |= litryn_text_display_draw_at(&whole, i).geometry.face.value == 3;
    }
    CHECK(bold && italic && frame_reuse_paint(&q, second.display));
    CHECK(litryn_text_svg_fragment_observe(litryn_allocator_system(), second.display, svg_limits(),
                                           &svg, &work, NULL, NULL) == LITRYN_OK &&
          svg_metadata(&svg, &whole));
    litryn_vector_destroy(&svg);
    CHECK(story_frame_inspection(&f, graph.result, complete.result, second.display, 1, true));
    /* Reconstruct the overset/threaded story for real inspection; retain the
     * original display for its independent lower-owner lifetime assertion. */
    q.items = litryn_content_realization_items(litryn_document_realization(document.result));
    frames.story = 0;
    row.spacing = (litryn_paragraph_block_space){0};
    litryn_text_layout_report threaded;
    CHECK(litryn_text_layout(test_allocator_make(&memory), &q, &threaded) == LITRYN_OK &&
          threaded.display);
    /* Source-bound hard-break Text has real endpoints on both placed lines;
     * generated and overset output still cannot invent source authority. */
    CHECK(story_frame_inspection(&f, graph.result, document.result, threaded.display, 0, true));
    dq.document.story = 2;
    litryn_document_report reading;
    CHECK(litryn_document_evaluate(litryn_allocator_system(), &dq, &reading) == LITRYN_OK &&
          reading.result);
    q.items = litryn_content_realization_items(litryn_document_realization(reading.result));
    frames.story = 2;
    CHECK(litryn_text_layout(test_allocator_make(&memory), &q, &threaded) == LITRYN_OK &&
          threaded.display && threaded.placed_lines == 2 && threaded.overset);
    CHECK(story_frame_inspection(&f, graph.result, reading.result, threaded.display, 2, true));
    policy.justify = false;
    litryn_composition_settle(&policy);
    for (unsigned composer = 0; composer < 2; ++composer)
    {
        const bool line = composer != 0;
        row.line_oriented = line;
        frames.inputs_has |= LITRYN_PARAGRAPH_HAS_COMPOSERS;
        CHECK(litryn_text_layout(test_allocator_make(&memory), &q, &threaded) == LITRYN_OK &&
              threaded.display && threaded.optimized && !threaded.justified &&
              !threaded.adjusted_spaces && threaded.overset && threaded.placed_lines == 2);
        CHECK(frame_reuse_paint(&q, threaded.display));
        CHECK(story_frame_inspection(&f, graph.result, reading.result, threaded.display, 2, true));
    }
    row.line_oriented = false;
    frames.inputs_has &= ~(unsigned)LITRYN_PARAGRAPH_HAS_COMPOSERS;
    policy.justify = true;
    litryn_composition_settle(&policy);

#ifdef LITRYN_TEST_EDITOR
    CHECK(story_presentation(&f, graph.result, document.result, fonts, 0, true));
    CHECK(story_presentation(&f, graph.result, complete.result, fonts, 1, true));
    CHECK(story_presentation(&f, graph.result, reading.result, fonts, 2, true));
    litryn_document_report blank;
    dq.document.story = 3;
    CHECK(litryn_document_evaluate(litryn_allocator_system(), &dq, &blank) == LITRYN_OK &&
          blank.result);
    CHECK(story_presentation(&f, graph.result, blank.result, fonts, 3, true));
    litryn_document_destroy(blank.result);
    litryn_document_report_release(&blank);
    {
        /* A frame's own text is a story of its own, `@` and the frame's id, edited in place. */
        fixture own;
        CHECK(create(&own,
                     "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
                     "\\document(style:basic)\n"
                     "\\page(p,width:6in,height:8in){\n"
                     "  \\frame(note,x:1in,y:1in,width:3in,height:1in){Own \\emph{words}.}\n"
                     "}\n",
                     0));
        litryn_publishing_report own_graph;
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), own.source, source_id,
                                                own.authored, NULL, NULL,
                                                &own_graph) == LITRYN_OK &&
              own_graph.result);
        litryn_publishing_view v;
        CHECK(litryn_publishing_get(own_graph.result, &v) == LITRYN_OK);
        CHECK(v.story_count == 1 && !strcmp(v.stories[0].id, "@note") && v.stories[0].own &&
              v.frame_count == 1 && litryn_publishing_frame_at(v.order, 0).definition->story == 0);
        litryn_document_request own_request = document_request(&own);
        own_request.document.publishing = own_graph.result;
        litryn_document_report own_document;
        CHECK(litryn_document_evaluate(litryn_allocator_system(), &own_request, &own_document) ==
                  LITRYN_OK &&
              own_document.result);
        test_allocator_state own_memory = {0};
        litryn_live_native_policy own_policy = {.fonts = fonts,
                                                .hyphenation = TEST_HYPHENATION,
                                                .publishing = own_graph.result,
                                                .direct_story = true,
                                                .update_sections = true};
        const litryn_evaluated_limits own_limits = {4000000, 200000, 2000000, 1000, 64000000};
        litryn_native_presentation shown = {0};
        litryn_native_report own_report;
        CHECK(story_present(test_allocator_make(&own_memory), own_document.result, own.source,
                            own.syntax, own.authored, 71, &own_policy, own_limits, 16000000, NULL,
                            &shown, &own_report) == LITRYN_OK &&
              own_report.phase == LITRYN_NATIVE_READY && !own_report.layout.overset &&
              presentation_contains(&shown.html, "\"id\":\"406e6f7465\""));
        /* Every caret stop lands in the frame's own braces. */
        char own_bytes[512];
        const size_t own_length = litryn_source_length(own.source);
        CHECK(own_length < sizeof(own_bytes) &&
              litryn_source_copy(own.source, litryn_source_revision(own.source), 0, own_length,
                                 own_bytes) == LITRYN_OK);
        own_bytes[own_length] = 0;
        const size_t open = (size_t)(strstr(own_bytes, "){Own") - own_bytes) + 2;
        const size_t close = (size_t)(strstr(own_bytes, ".}") - own_bytes) + 1;
        litryn_native_edit_view own_edit;
        CHECK(litryn_native_edit_get(shown.interaction.geometry, &own_edit) == LITRYN_OK &&
              own_edit.framed && own_edit.count > 0);
        size_t own_stops = 0;
        for (size_t i = 0; i < own_edit.count; ++i)
        {
            if (test_cell(shown.interaction.geometry, i).suppressed)
                continue;
            const size_t at = test_stop_source(&shown.interaction, 2 * i).position;
            CHECK(at >= open && at <= close);
            ++own_stops;
        }
        CHECK(own_stops > 0);
        litryn_native_presentation_destroy(&shown);
        CHECK(!own_memory.live_count);
        litryn_document_destroy(own_document.result);
        litryn_document_report_release(&own_document);
        litryn_publishing_report_destroy(&own_graph);
        destroy(&own);
    }
#endif
    litryn_document_destroy(reading.result);
    litryn_document_report_release(&reading);
    CHECK(story_source_authority(&f, graph.result, complete.result, 1));
    CHECK(story_rows_taken());
    CHECK(texts_sought_beside_the_last());
    CHECK(gaps_among_targets());
    CHECK(fields_and_inputs());
    CHECK(notes_in_a_note(4) && notes_in_a_note(200));
    litryn_document_destroy(complete.result);
    litryn_document_report_release(&complete);
    litryn_document_destroy(document.result);
    litryn_document_report_release(&document);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    litryn_font_opentype_destroy(fonts);
    CHECK(litryn_text_display_get(report.display, &view) == LITRYN_OK && view.overset &&
          litryn_text_display_line_placed(&view, 0)->block_start == 2 * LITRYN_LAYOUT_ONE_INCH);
    litryn_text_display_destroy(report.display);
    CHECK(!memory.live_count && !memory.metadata_error && !fonts_memory.live_count &&
          !fonts_memory.metadata_error);
    printf("frame composition: real Lua/font/story to exact page paint, overset, %zu allocation "
           "failures\n",
           attempts);
    return true;
}

static litryn_result no_candidates(void *u, const litryn_hyphenation_provider_request *q,
                                   litryn_hyphenation_emit_fn emit, void *sink, bool *available)
{
    (void)u;
    (void)q;
    (void)emit;
    (void)sink;
    *available = false;
    return LITRYN_OK;
}

#endif

static bool composition_pipeline(void)
{
    const char *text =
        "\\style(basic, font-family:\"Tinos\",font-size:12pt,"
        "align:justify,hyphenate:false)\n\\document(style: basic)\n\n"
        "Typography begins with words and spaces. A paragraph can choose its lines together "
        "so that a short word on one line leaves more room for the next sentence. "
        "The native engine measures every glyph from the supplied font.";
    fixture f;
    CHECK(create(&f, text, 0));
    litryn_document_report document;
    CHECK(document_success(&f, &document));
    litryn_composition_spec policy;
    CHECK(litryn_document_composition(document.result, &policy) == LITRYN_OK && policy.optimized);
    test_allocator_state fa = {0};
    test_allocator_state a = {0};
    litryn_font_opentype *fonts = NULL;
    CHECK(open_fonts(&fa, &fonts, 0));
    litryn_typesetting_harfbuzz_context hb = {.allocator = test_allocator_make(&a)};
    litryn_text_layout_request q = layout_input(
        litryn_content_realization_items(litryn_document_realization(document.result)), fonts, &hb);
    q.composition = &policy;
    q.measure = LITRYN_LAYOUT_ONE_INCH * 5 / 2;
    litryn_text_layout_report actual = {0};
    const litryn_result status = litryn_text_layout(test_allocator_make(&a), &q, &actual);
    if (status != LITRYN_OK)
        fprintf(stderr, "composition pipeline status %d\n", status);
    CHECK(status == LITRYN_OK);
#ifdef LITRYN_TEXT_OPTIMIZER
    CHECK(actual.display && actual.optimized && actual.adjusted_spaces && actual.optimizer_states &&
          actual.optimizer_certified);
    const size_t allocations = a.attempts;
    const size_t retained = a.live_count;
    litryn_text_display_view display;
    CHECK(litryn_text_display_get(actual.display, &display) == LITRYN_OK);
    /* Independent exact search, with the same pinned inputs and versioned policy.
     * Compare selected boundaries and the final service's exact advances, not paint. */
    litryn_typesetting_report shape;
    const litryn_typesetting_request sq = {.itemization = q.items,
                                           .direction = LITRYN_TYPESETTING_AUTO,
                                           .resolve_font = q.resolve_font,
                                           .font_user = q.font_user,
                                           .shape = q.shape,
                                           .shape_user = q.shape_user};
    CHECK(litryn_typesetting_shape(litryn_allocator_system(), &sq, &shape) == LITRYN_OK &&
          shape.result);
    litryn_typesetting_view shaped;
    litryn_hyphenation_report hyphens;
    CHECK(test_fill_breaks(&shape, &shaped));
    CHECK(test_fill_hyphens(
        &(litryn_hyphenation_request){.shaped = &shape, .provider = no_candidates}, &hyphens,
        &shaped));
    const litryn_paragraph_optimizer_request oq = {.typesetting = shape.result,
                                                   .max_inline_advance = q.measure,
                                                   .resolve_font = q.resolve_font,
                                                   .font_user = q.font_user,
                                                   .shape = q.shape,
                                                   .shape_user = q.shape_user,
                                                   .spacing_policy = litryn_prose_spacing,
                                                   .spacing_user = &policy,
                                                   .scoring = {.line_penalty = 10}};
    litryn_paragraph_optimizer_report reference;
    CHECK(litryn_paragraph_optimizer_build(litryn_allocator_system(), &oq, &reference) ==
              LITRYN_OK &&
          reference.result);
    litryn_paragraph_optimizer_view ov;
    litryn_line_compose_view cv;
    litryn_justification_view jv;
    CHECK(litryn_paragraph_optimizer_get(reference.result, &ov) == LITRYN_OK);
    CHECK(litryn_line_compose_get(ov.composition, &cv) == LITRYN_OK);
    CHECK(litryn_justification_get(ov.justification, &jv) == LITRYN_OK);
    CHECK(display.line_count == cv.line_count && display.cluster_count == cv.cluster_count);
    for (size_t i = 0; i < display.line_count; ++i)
    {
        CHECK(litryn_text_display_cluster_at(&display,
                                             litryn_text_display_line_at(&display, i).first_cluster)
                  .logical_start == litryn_line_compose_line_at(&cv, i).logical_start);
        CHECK(litryn_text_display_line_placed(&display, i)->logical_inline_advance ==
              jv.lines[i].final_advance);
        CHECK(litryn_text_display_line_placed(&display, i)->cluster_count ==
              litryn_line_compose_line_at(&cv, i).visual_cluster_count);
    }
    policy.optimized = false;
    litryn_text_layout_report greedy;
    CHECK(litryn_text_layout(test_allocator_make(&a), &q, &greedy) == LITRYN_OK && greedy.display &&
          !greedy.optimized);
    litryn_text_display_view gv;
    CHECK(litryn_text_display_get(greedy.display, &gv) == LITRYN_OK);
    bool changed = gv.line_count != display.line_count;
    for (size_t i = 0; i < gv.line_count && i < display.line_count; ++i)
    {
        changed |= litryn_text_display_line_placed(&gv, i)->cluster_count !=
                   litryn_text_display_line_placed(&display, i)->cluster_count;
    }
    CHECK(changed);
    litryn_text_display_destroy(greedy.display);
    policy.optimized = true;
    litryn_paragraph_optimizer_destroy(reference.result);
    litryn_typesetting_destroy(shape.result);
    CHECK(a.live_count == retained);
    for (size_t i = 1; i <= allocations; ++i)
    {
        a.fail_on_attempt = a.attempts + i;
        litryn_text_layout_report marker = {.display = actual.display, .selected_lines = 937};
        CHECK(litryn_text_layout(test_allocator_make(&a), &q, &marker) ==
              LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(marker.display == actual.display && marker.selected_lines == 937 &&
              a.live_count == retained && !a.metadata_error);
        a.fail_on_attempt = 0;
    }
    printf("composition pipeline: %zu lines, %zu adjusted spaces, %zu states, %zu certified/%zu "
           "exact edges, %zu allocation failures\n",
           actual.selected_lines, actual.adjusted_spaces, actual.optimizer_states,
           actual.optimizer_certified, actual.optimizer_exact, allocations);
    litryn_text_display_destroy(actual.display);
#else
    CHECK(!actual.display && actual.unavailable_policy &&
          actual.phase == LITRYN_TEXT_LAYOUT_POLICY);
#endif
    litryn_font_opentype_destroy(fonts);
    litryn_document_destroy(document.result);
    litryn_document_report_release(&document);
    destroy(&f);
    CHECK(!a.live_count && !a.metadata_error && !fa.live_count && !fa.metadata_error);
    return true;
}
#ifdef LITRYN_TEXT_LIANG
#include "hyphenation_packs.h"
#ifdef LITRYN_TEST_EDITOR
#include "story_fixture.h"

static bool composition_publication(void)
{
    /* A 1in measure on 2.5in by 6in paper, with half-inch vertical margins. */
    char source[512];
    CHECK(story_source(source, sizeof(source),
                       "\\style(basic, font-family:\"Tinos\",font-size:12pt,"
                       "language:\"en-us\", "
                       "align:justify,hyphenate:true,"
                       "glyph-scaling:(min:99%,max:101%),letter-spacing:(min:-0.4%,max:0.8%),"
                       "protrusion:true)\n\\document(style: basic)"
                       "\n\nSome hyphenation\n\n“Hello.”",
                       "width:2.5in,height:6in,margin:(top:0.5in,right:0.75in,"
                       "bottom:0.5in,left:0.75in)"));
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report graph;
    litryn_document_report document;
    CHECK(story_document(&f, 0, &graph, &document));
    test_allocator_state a = {0};
    test_allocator_state fonts_allocator = {0};
    litryn_font_opentype *fonts;
    CHECK(open_fonts(&fonts_allocator, &fonts, 0));
    const litryn_live_native_policy policy = story_policy(fonts, graph.result, 0);
    const litryn_evaluated_limits limits = {4000000, 200000, 2000000, 1000, 64000000};
    litryn_native_presentation prior = {0};
    litryn_native_report report;
    CHECK(story_present(test_allocator_make(&a), document.result, f.source, f.syntax, f.authored, 1,
                        &policy, limits, 16000000, NULL, &prior, &report) == LITRYN_OK);
    CHECK(report.phase == LITRYN_NATIVE_READY && report.layout.selected_lines == 3 &&
          report.layout.automatic_breaks == 1 && report.layout.expanded_fragments == 1 &&
          report.layout.tracked_pairs == 8 && report.layout.optical_edges == 2 &&
          report.layout.overfull_lines == 0);
    const size_t sites = a.attempts;
    const size_t live = a.live_count;
    for (size_t i = 1; i <= sites; ++i)
    {
        a.fail_on_attempt = a.attempts + i;
        litryn_native_presentation marker = prior;
        const litryn_result result =
            story_present(test_allocator_make(&a), document.result, f.source, f.syntax, f.authored,
                          2, &policy, limits, 16000000, NULL, &marker, &report);
        CHECK(result != LITRYN_OK && marker.frame == prior.frame &&
              marker.inspection == prior.inspection &&
              marker.interaction.geometry == prior.interaction.geometry &&
              marker.source == prior.source && marker.html.data == prior.html.data &&
              a.live_count == live && !a.metadata_error);
        a.fail_on_attempt = 0;
    }
    litryn_document_destroy(document.result);
    litryn_document_report_release(&document);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    litryn_font_opentype_destroy(fonts);
    litryn_native_edit_view edit;
    CHECK(litryn_native_edit_get(prior.interaction.geometry, &edit) == LITRYN_OK &&
          edit.count > 16);
    CHECK(prior.source->length == strlen(source) &&
          !memcmp(prior.source->bytes, source, strlen(source)));
    litryn_native_presentation_destroy(&prior);
    CHECK(!a.live_count && !fonts_allocator.live_count && !a.metadata_error &&
          !fonts_allocator.metadata_error);
    printf("composition publication: all six active, 3 lines, 1 automatic mark, 1 expansion "
           "fragment (one group, \"Some hy-\"), "
           "8 tracking pairs, 1 aligned optical edge, no overfull lines; %zu allocation failures\n",
           sites);
    return true;
}
#endif

static bool hyphenation_reference(const litryn_text_layout_request *q,
                                  const litryn_composition_spec *policy,
                                  const litryn_text_display_view *display)
{
    const litryn_allocator allocator = litryn_allocator_system();
    litryn_typesetting_report shape;
    const litryn_typesetting_request sq = {.itemization = q->items,
                                           .direction = LITRYN_TYPESETTING_AUTO,
                                           .resolve_font = q->resolve_font,
                                           .font_user = q->font_user,
                                           .shape = q->shape,
                                           .shape_user = q->shape_user};
    CHECK(litryn_typesetting_shape(allocator, &sq, &shape) == LITRYN_OK && shape.result);
    litryn_typesetting_view shaped;
    CHECK(test_fill_breaks(&shape, &shaped));
    litryn_hyphenation_liang_context liang = {.allocator = allocator,
                                              .registry = test_hyphenation()};
    litryn_hyphenation_report hyphens;
    CHECK(test_fill_hyphens(
        &(litryn_hyphenation_request){.shaped = &shape,
                                      .provider = litryn_hyphenation_liang_provide,
                                      .provider_user = &liang},
        &hyphens, &shaped));
    litryn_prose_margins margins = {.spec = policy};
    const litryn_paragraph_optimizer_request request = {
        .typesetting = shape.result,
        .max_inline_advance = q->measure,
        .resolve_font = q->resolve_font,
        .font_user = q->font_user,
        .shape = q->shape,
        .shape_user = q->shape_user,
        .discretionary_policy = litryn_prose_hyphen,
        .spacing_policy = litryn_prose_spacing,
        .spacing_user = (void *)policy,
        .fitting = policy->protrusion ? litryn_prose_fitting : NULL,
        .fitting_user = &margins,
        .scoring = {.line_penalty = 10}};
    const litryn_paragraph_interactive_options options = {
        .spacing_intrinsic = litryn_prose_spacing_intrinsic,
        .spacing_intrinsic_user = (void *)policy,
        .discretionary_intrinsic = litryn_prose_hyphen_intrinsic,
        .fitting_intrinsic = policy->protrusion ? litryn_prose_fitting_intrinsic : NULL,
        .fitting_intrinsic_user = &margins};
    litryn_paragraph_optimizer_report exact;
    litryn_paragraph_optimizer_report fast;
    CHECK(litryn_paragraph_optimizer_build(allocator, &request, &exact) == LITRYN_OK &&
          exact.result);
    CHECK(litryn_paragraph_optimizer_build_interactive(allocator, &request, &options, &fast) ==
              LITRYN_OK &&
          fast.result);
    litryn_paragraph_optimizer_view ev;
    litryn_paragraph_optimizer_view fv;
    litryn_justification_view ej;
    litryn_justification_view fj;
    CHECK(litryn_paragraph_optimizer_get(exact.result, &ev) == LITRYN_OK);
    CHECK(litryn_paragraph_optimizer_get(fast.result, &fv) == LITRYN_OK);
    CHECK(litryn_justification_get(ev.justification, &ej) == LITRYN_OK);
    CHECK(litryn_justification_get(fv.justification, &fj) == LITRYN_OK);
    CHECK(ev.line_count == 2 && fv.line_count == 2 && display->line_count == 2);
    CHECK(litryn_paragraph_optimizer_paragraph_at(ev.result, 0).automatic_hyphens == 1 &&
          litryn_paragraph_optimizer_paragraph_at(fv.result, 0).automatic_hyphens == 1);
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(litryn_paragraph_optimizer_line_at(ev.result, i).selected.consumed_boundary ==
                  litryn_paragraph_optimizer_line_at(fv.result, i).selected.consumed_boundary &&
              litryn_paragraph_optimizer_line_at(ev.result, i).line_demerits ==
                  litryn_paragraph_optimizer_line_at(fv.result, i).line_demerits &&
              litryn_paragraph_optimizer_line_at(ev.result, i).cumulative_demerits ==
                  litryn_paragraph_optimizer_line_at(fv.result, i).cumulative_demerits &&
              litryn_paragraph_optimizer_line_at(ev.result, i).badness ==
                  litryn_paragraph_optimizer_line_at(fv.result, i).badness &&
              litryn_paragraph_optimizer_line_at(ev.result, i).fitness ==
                  litryn_paragraph_optimizer_line_at(fv.result, i).fitness &&
              litryn_paragraph_optimizer_line_at(ev.result, i).residual ==
                  litryn_paragraph_optimizer_line_at(fv.result, i).residual &&
              litryn_paragraph_optimizer_line_at(ev.result, i).cumulative_overflow ==
                  litryn_paragraph_optimizer_line_at(fv.result, i).cumulative_overflow &&
              litryn_paragraph_optimizer_line_at(ev.result, i).fitting_target ==
                  litryn_paragraph_optimizer_line_at(fv.result, i).fitting_target &&
              litryn_paragraph_optimizer_line_at(ev.result, i).optical_right ==
                  litryn_paragraph_optimizer_line_at(fv.result, i).optical_right);
        CHECK(ej.lines[i].final_advance == fj.lines[i].final_advance &&
              ej.lines[i].final_advance ==
                  litryn_text_display_line_placed(display, i)->logical_inline_advance);
    }
    litryn_paragraph_optimizer_destroy(fast.result);
    litryn_paragraph_optimizer_destroy(exact.result);
    litryn_typesetting_destroy(shape.result);
    return true;
}

static bool hyphenation_pipeline(void)
{
    const char *text = "\\style(basic, "
                       "font-family:\"Tinos\",font-size:12pt,language:\"en-us\","
                       "align:justify,hyphenate:"
                       "true)\n\\document(style: basic)"
                       "\n\n"
                       "Some hyphenation";
    fixture f;
    CHECK(create(&f, text, 0));
    litryn_document_report document;
    CHECK(document_success(&f, &document));
    litryn_composition_spec policy;
    CHECK(litryn_document_composition(document.result, &policy) == LITRYN_OK);
    test_allocator_state fa = {0};
    test_allocator_state a = {0};
    litryn_font_opentype *fonts = NULL;
    CHECK(open_fonts(&fa, &fonts, 0));
    litryn_typesetting_harfbuzz_context hb = {.allocator = test_allocator_make(&a)};
    litryn_text_layout_request q = layout_input(
        litryn_content_realization_items(litryn_document_realization(document.result)), fonts, &hb);
    q.composition = &policy;
    q.measure = LITRYN_LAYOUT_ONE_INCH * 70 / 72;
    litryn_text_layout_report actual = {0};
    CHECK(litryn_text_layout(test_allocator_make(&a), &q, &actual) == LITRYN_OK && actual.display);
    CHECK(actual.automatic_candidates == 2 && actual.automatic_breaks == 1 &&
          actual.selected_lines == 2);
    litryn_text_display_view display;
    CHECK(litryn_text_display_get(actual.display, &display) == LITRYN_OK);
    size_t marks = 0;
    size_t selected_boundary = SIZE_MAX;
    for (size_t i = 0; i < display.mapping_count; ++i)
    {
        const litryn_line_compose_mapping m = litryn_text_display_mapping(&display, i);
        if (m.origin == LITRYN_LINE_DISCRETIONARY_INSERTION)
        {
            CHECK(!m.logical_length && m.display_length == 3 &&
                  litryn_text_display_text_is(&display, m.display_start,
                                              (const unsigned char *)"\xe2\x80\x90", 3));
            selected_boundary = m.logical_start;
            ++marks;
        }
        else
            CHECK(m.origin == LITRYN_LINE_DISCRETIONARY_ORIGINAL);
    }
    /* Independently audited pack boundary: hyphen|ation is byte 6 in the
     * word after "Some ". The selected boundary itself comes from native layout. */
    CHECK(marks == 1 && selected_boundary == 11);
    const size_t allocations = a.attempts;
    const size_t retained = a.live_count;
    for (size_t i = 1; i <= allocations; ++i)
    {
        a.fail_on_attempt = a.attempts + i;
        litryn_text_layout_report marker = {.display = actual.display, .automatic_breaks = 937};
        CHECK(litryn_text_layout(test_allocator_make(&a), &q, &marker) ==
              LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(marker.display == actual.display && marker.automatic_breaks == 937 &&
              a.live_count == retained);
        a.fail_on_attempt = 0;
    }
    CHECK(hyphenation_reference(&q, &policy, &display));
    policy.protrusion = true;
    litryn_text_layout_report fit_first;
    CHECK(litryn_text_layout(test_allocator_make(&a), &q, &fit_first) == LITRYN_OK &&
          fit_first.display);
    litryn_text_display_view fit_display;
    CHECK(litryn_text_display_get(fit_first.display, &fit_display) == LITRYN_OK);
    /* The hyphen added at the break protrudes by half its advance (TEXT_COMPOSITION "Optical
     * margin alignment"). */
    CHECK(fit_first.automatic_breaks == 1 && fit_first.optical_edges == 1 &&
          fit_first.search_details[3] > 0);
    CHECK(hyphenation_reference(&q, &policy, &fit_display));
    litryn_text_display_destroy(fit_first.display);
    policy.protrusion = false;
    q.measure = LITRYN_LAYOUT_ONE_INCH * 2;
    litryn_text_layout_report wide;
    CHECK(litryn_text_layout(test_allocator_make(&a), &q, &wide) == LITRYN_OK && wide.display &&
          !wide.automatic_breaks);
    litryn_text_display_destroy(wide.display);
    litryn_text_display_destroy(actual.display);
#ifdef LITRYN_TEST_EDITOR
    /* The same text, with direct authority through a story of the same 70pt measure. */
    char story_text[1024];
    CHECK(story_source(story_text, sizeof(story_text), text, STORY_FLOW_BODY("70pt", "2in")));
    fixture owned;
    CHECK(create(&owned, story_text, 0));
    litryn_publishing_report graph;
    litryn_document_report story_result;
    CHECK(story_document(&owned, 0, &graph, &story_result));
    litryn_native_presentation frame = {0};
    litryn_native_report report;
    const litryn_evaluated_limits limits = {4000000, 200000, 2000000, 1000, 64000000};
    const litryn_live_native_policy native = story_policy(fonts, graph.result, 0);
    CHECK(story_present(test_allocator_make(&a), story_result.result, owned.source, owned.syntax,
                        owned.authored, 1, &native, limits, 16000000, NULL, &frame,
                        &report) == LITRYN_OK &&
          frame.frame);
    litryn_native_edit_view edit;
    CHECK(litryn_native_edit_get(frame.interaction.geometry, &edit) == LITRYN_OK &&
          edit.count == 16);
    size_t before = SIZE_MAX;
    size_t after = SIZE_MAX;
    for (size_t i = 0; i < edit.count * 2; ++i)
    {
        litryn_native_edit_stop stop;
        CHECK(litryn_native_edit_stop_get(frame.interaction.geometry, edit.identity, i, &stop) ==
              LITRYN_OK);
        if (stop.logical == selected_boundary)
        {
            if (stop.after)
                before = i;
            else
                after = i;
        }
    }
    CHECK(before != SIZE_MAX && after != SIZE_MAX &&
          test_cell(frame.interaction.geometry, before / 2).line !=
              test_cell(frame.interaction.geometry, after / 2).line);
    litryn_native_edit_hit begin;
    litryn_native_edit_hit end;
    CHECK(litryn_native_edit_word_move(frame.interaction.geometry, edit.identity, before,
                                       LITRYN_NATIVE_EDIT_WORD_BACKWARD, &begin) == LITRYN_OK &&
          begin.outcome == LITRYN_NATIVE_EDIT_CARET);
    CHECK(litryn_native_edit_word_move(frame.interaction.geometry, edit.identity, after,
                                       LITRYN_NATIVE_EDIT_WORD_FORWARD, &end) == LITRYN_OK &&
          end.outcome == LITRYN_NATIVE_EDIT_CARET);
    CHECK(begin.stop.logical == 5 && end.stop.logical == 16);
    size_t selected[16];
    size_t count = 0;
    for (size_t i = 0; i < edit.count; ++i)
    {
        const litryn_native_edit_cell cell = test_cell(frame.interaction.geometry, i);
        if (cell.start >= 5 && cell.start < 16)
        {
            selected[count++] = i;
        }
    }
    CHECK(count == 11 && test_highlight_is(frame.interaction.geometry, edit.identity, begin.stop.id,
                                           end.stop.id, selected, count));
    CHECK(test_stop_source(&frame.interaction, before).position ==
              test_stop_source(&frame.interaction, after).position &&
          test_stop_source(&frame.interaction, before).affinity !=
              test_stop_source(&frame.interaction, after).affinity);
    CHECK(frame.source->length == strlen(story_text) &&
          !memcmp(frame.source->bytes, story_text, strlen(story_text)));
    litryn_native_presentation_destroy(&frame);
    litryn_document_destroy(story_result.result);
    litryn_document_report_release(&story_result);
    litryn_publishing_report_destroy(&graph);
    destroy(&owned);
#endif
    printf("automatic hyphenation: 2 audited candidates, selected hyphen|ation, 1 display-only "
           "mark, two wrap affinities, 11 original word cells, %zu allocation failures\n",
           allocations);
    litryn_font_opentype_destroy(fonts);
    litryn_document_destroy(document.result);
    litryn_document_report_release(&document);
    destroy(&f);
    CHECK(!a.live_count && !a.metadata_error && !fa.live_count && !fa.metadata_error);
    return true;
}
#endif

#ifdef LITRYN_TEXT_OPTIMIZER
typedef enum fitting_probe_mode
{
    FITTING_DECLINE,
    FITTING_MIXED,
    FITTING_ERROR,
    FITTING_CERTIFY,
    FITTING_LIE
} fitting_probe_mode;

typedef struct fitting_probe
{
    const litryn_composition_spec *policy;
    fitting_probe_mode mode;
    size_t calls;
} fitting_probe;

static litryn_result probe_fitting(void *user, const litryn_fitting_intrinsic_request *q,
                                   litryn_fitting_intrinsic_certificate *out)
{
    fitting_probe *probe = user;
    ++probe->calls;
    if (probe->mode == FITTING_ERROR)
        return LITRYN_ERROR_LIMIT;
    if (probe->mode == FITTING_DECLINE || (probe->mode == FITTING_MIXED && probe->calls % 2))
    {
        *out = (litryn_fitting_intrinsic_certificate){0};
        return LITRYN_OK;
    }
    litryn_prose_margins margins = {.spec = probe->policy};
    litryn_result status = litryn_prose_fitting_intrinsic(&margins, q, out);
    if (probe->mode == FITTING_LIE && status == LITRYN_OK && out->certified)
        ++out->allowance.left;
    return status;
}

/* Real-font counterexample to replacing reconstructed LEFT metrics with original
 * metrics, even though the changed final space will be suppressed. After a `bold` word the first
 * space begins its run, and its patch serves every line that starts before the run. */
static bool reconstruction_space_metrics(bool bold)
{
    char source[512];
    const int written = snprintf(
        source, sizeof(source),
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,language:\"en-us\")\n\\document(style:"
        "basic)\n\n"
        "Typography begins with words and %s A paragraph can choose its lines together "
        "so that a short word on one line leaves more room for the next sentence. "
        "The native engine measures every glyph from the supplied font.",
        bold ? "\\strong{spaces.}" : "spaces.");
    CHECK(written > 0 && (size_t)written < sizeof(source));
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_document_report document;
    CHECK(document_success(&f, &document));
    test_allocator_state fa = {0};
    test_allocator_state a = {0};
    litryn_font_opentype *fonts = NULL;
    CHECK(open_fonts(&fa, &fonts, 0));
    litryn_typesetting_harfbuzz_context hb = {.allocator = test_allocator_make(&a)};
    litryn_text_layout_request q = layout_input(
        litryn_content_realization_items(litryn_document_realization(document.result)), fonts, &hb);
    litryn_typesetting_report shape;
    const litryn_typesetting_request sq = {.itemization = q.items,
                                           .direction = LITRYN_TYPESETTING_AUTO,
                                           .resolve_font = q.resolve_font,
                                           .font_user = q.font_user,
                                           .shape = q.shape,
                                           .shape_user = q.shape_user};
    CHECK(litryn_typesetting_shape(test_allocator_make(&a), &sq, &shape) == LITRYN_OK &&
          shape.result);
    litryn_typesetting_view original;
    CHECK(test_fill_breaks(&shape, &original));
    const size_t boundaries[] = {41, 156};
    const int original_advances[] = {399, 475};
    for (size_t i = 0; i < 2; ++i)
    {
        size_t ci = 0;
        while (ci < original.cluster_count &&
               litryn_typesetting_cluster_at(&original, ci).logical_start < boundaries[i] - 1)
            ++ci;
        CHECK(ci < original.cluster_count &&
              litryn_typesetting_cluster_at(&original, ci).logical_start == boundaries[i] - 1 &&
              litryn_typesetting_cluster_at(&original, ci).logical_length == 1 &&
              litryn_typesetting_cluster_at(&original, ci).glyph_count == 1);
        const int before = litryn_typesetting_glyph_at(
                               &original, litryn_typesetting_cluster_at(&original, ci).first_glyph)
                               .x_advance;
        CHECK(before == original_advances[i]);
        litryn_line_reconstruct_request rq = {
            .typesetting = shape.result,
            .handoff = {.typesetting = shape.result,
                        .outcome = LITRYN_LINEFLOW_RESHAPE_REQUIRED,
                        .reason = LITRYN_LINEFLOW_UNSAFE_SHAPING,
                        .paragraph = 0,
                        .line_start = 0,
                        .boundary = boundaries[i]},
            .has_left_splice_floor = true,
            .left_splice_floor = 0,
            .resolve_font = q.resolve_font,
            .font_user = q.font_user,
            .shape = q.shape,
            .shape_user = q.shape_user};
        litryn_line_reconstruct_report rr;
        CHECK(litryn_line_reconstruct_build(test_allocator_make(&a), &rq, &rr) == LITRYN_OK &&
              rr.result);
        litryn_line_reconstruct_view view;
        CHECK(litryn_line_reconstruct_get(rr.result, &view) == LITRYN_OK);
        const litryn_line_reconstruct_patch *left = &view.patches[0];
        /* Tinos kerns by pair positioning alone, so the boundary before the space is safe to
         * concatenate (typesetting_harfbuzz.c pair_kerning): the space alone is reshaped. */
        CHECK(left->logical_start == boundaries[i] - 1 && left->logical_length == 1 &&
              left->cluster_count == 1);
        CHECK((litryn_typesetting_run_at(&original, left->original_run).logical_start ==
               left->logical_start) == (bold && i == 0));
        const litryn_typesetting_cluster *space = &view.clusters[left->first_cluster];
        CHECK(space->logical_start == boundaries[i] - 1 && space->glyph_count == 1);
        CHECK(view.glyphs[space->first_glyph].x_advance == 512);
        printf("reconstructed trailing space at %zu: original=%d reconstructed=512; original "
               "metric certificate is insufficient\n",
               boundaries[i] - 1, before);
        const size_t starts[] = {0, 8, 14};
        for (size_t k = 0; k < 3; ++k)
        {
            litryn_line_reconstruct_request actual = rq;
            actual.handoff.line_start = starts[k];
            actual.left_splice_floor = starts[k];
            bool eligible = false;
            CHECK(litryn_line_reconstruct_can_reuse(rr.result, &actual, &eligible) == LITRYN_OK &&
                  eligible);
            litryn_line_reconstruct_report replay;
            CHECK(litryn_line_reconstruct_build(test_allocator_make(&a), &actual, &replay) ==
                      LITRYN_OK &&
                  replay.result);
            litryn_line_reconstruct_view rv;
            CHECK(litryn_line_reconstruct_get(replay.result, &rv) == LITRYN_OK);
            CHECK(rv.patch_count == 2 && rv.glyph_count == view.glyph_count &&
                  rv.cluster_count == view.cluster_count);
            for (size_t side = 0; side < 2; ++side)
            {
                CHECK(rv.patches[side].logical_start == view.patches[side].logical_start &&
                      rv.patches[side].logical_length == view.patches[side].logical_length &&
                      rv.patches[side].natural_advance == view.patches[side].natural_advance);
            }
            for (size_t g = 0; g < rv.glyph_count; ++g)
            {
                CHECK(rv.glyphs[g].glyph == view.glyphs[g].glyph &&
                      rv.glyphs[g].x_advance == view.glyphs[g].x_advance &&
                      rv.glyphs[g].y_advance == view.glyphs[g].y_advance &&
                      rv.glyphs[g].x_offset == view.glyphs[g].x_offset &&
                      rv.glyphs[g].y_offset == view.glyphs[g].y_offset &&
                      rv.glyphs[g].flags == view.glyphs[g].flags);
            }
            litryn_line_reconstruct_destroy(replay.result);
            actual.left_splice_floor = left->logical_start;
            CHECK(litryn_line_reconstruct_can_reuse(rr.result, &actual, &eligible) == LITRYN_OK &&
                  !eligible);
            actual.left_splice_floor = boundaries[i];
            CHECK(litryn_line_reconstruct_can_reuse(rr.result, &actual, &eligible) == LITRYN_OK &&
                  !eligible);
        }
        litryn_line_reconstruct_destroy(rr.result);
    }
    litryn_typesetting_destroy(shape.result);
    litryn_font_opentype_destroy(fonts);
    litryn_document_destroy(document.result);
    litryn_document_report_release(&document);
    destroy(&f);
    CHECK(!a.live_count && !fa.live_count && !a.metadata_error && !fa.metadata_error);
    return true;
}

static bool profiles_pipeline(bool automatic)
{
    const char *source =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n\\document(style:basic)\n\n"
        "“Typography begins with words and spaces. A paragraph can choose its lines together "
        "so that a short word on one line leaves more room for the next sentence. "
        "The native engine measures every glyph from the supplied font.”";
    fixture f;
    const char *auto_source =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,language:\"en-us\")\n\\document(style:"
        "basic)\n\n"
        "“Typography begins with words and spaces. A paragraph can choose its lines together "
        "so that a short word on one line leaves more room for the next sentence. "
        "The native engine measures every glyph from the supplied font.”";
    CHECK(create(&f, automatic ? auto_source : source, 0));
    litryn_document_report document;
    CHECK(document_success(&f, &document));
    test_allocator_state fa = {0};
    test_allocator_state a = {0};
    litryn_font_opentype *fonts = NULL;
    CHECK(open_fonts(&fa, &fonts, 0));
    litryn_typesetting_harfbuzz_context hb = {.allocator = test_allocator_make(&a)};
    litryn_text_layout_request q = layout_input(
        litryn_content_realization_items(litryn_document_realization(document.result)), fonts, &hb);
    q.measure = LITRYN_LAYOUT_ONE_INCH * 5 / 2;
    litryn_composition_spec policy = litryn_composition_defaults();
    policy.present = policy.justify = policy.optimized = true;
    litryn_composition_settle(&policy);
    policy.hyphenation = automatic;
    q.composition = &policy;
    litryn_typesetting_report shape;
    const litryn_typesetting_request sq = {.itemization = q.items,
                                           .direction = LITRYN_TYPESETTING_AUTO,
                                           .resolve_font = q.resolve_font,
                                           .font_user = q.font_user,
                                           .shape = q.shape,
                                           .shape_user = q.shape_user};
    CHECK(litryn_typesetting_shape(test_allocator_make(&a), &sq, &shape) == LITRYN_OK &&
          shape.result);
    /* Letter spacing's basis, as text layout builds it: each shaped face's own space. */
    litryn_typesetting_view shaped;
    CHECK(litryn_typesetting_get(shape.result, &shaped) == LITRYN_OK && shaped.run_count);
    litryn_typesetting_face_metrics face;
    CHECK(litryn_font_opentype_face_metrics(
              fonts, litryn_typesetting_run_at(&shaped, 0).record->face, &face) == LITRYN_OK &&
          face.space_advance == 512 && face.units_per_em == 2048);
    for (size_t i = 0; i < shaped.run_count; ++i)
        CHECK(litryn_typesetting_run_at(&shaped, i).record->face.value ==
              litryn_typesetting_run_at(&shaped, 0).record->face.value);
    const litryn_prose_face_space spaces[] = {{litryn_typesetting_run_at(&shaped, 0).record->face,
                                               face.units_per_em, face.space_advance}};
    litryn_prose_letter_spacing letters = {&policy, spaces, 1};
    CHECK(test_fill_breaks(&shape, &shaped));
    litryn_hyphenation_liang_context liang = {.allocator = test_allocator_make(&a),
                                              .registry = test_hyphenation()};
    litryn_hyphenation_report hyphens;
    CHECK(test_fill_hyphens(
        &(litryn_hyphenation_request){.shaped = &shape,
                                      .provider = automatic ? litryn_hyphenation_liang_provide
                                                            : no_candidates,
                                      .provider_user = &liang},
        &hyphens, &shaped));
    /* Masks 21 to 35 repeat the justified masks 1 to 15 under `full-justify`: the last line is
     * justified too, and the index's facts of it (optical justification, glyph scaling and letter
     * spacing) equal the exact composition's. */
    for (unsigned profile = 1; profile <= 35; ++profile)
    {
        if (profile > 16 && profile < 20)
            continue;
        const bool last = profile > 20;
        const unsigned mask = last ? profile - 20 : profile;
        policy.justify = mask < 16;
        policy.placement =
            last ? LITRYN_COMPOSITION_PLACE_JUSTIFIED : LITRYN_COMPOSITION_PLACE_START;
        litryn_composition_settle(&policy);
        /* Glyph scaling 99% to 101%; letter spacing -0.4% to 0.8% of Tinos's quarter-em space,
         * exactly 0.001em and 0.002em. */
        policy.glyph_scaling[LITRYN_RANGE_MAX] = (mask & 1) ? 1010000 : 1000000;
        policy.glyph_scaling[LITRYN_RANGE_MIN] = (mask & 1) ? 990000 : 1000000;
        policy.letter_spacing[LITRYN_RANGE_MAX] = (litryn_i16)((mask & 2) ? 80 : 0);
        policy.letter_spacing[LITRYN_RANGE_MIN] = (litryn_i16)((mask & 2) ? -40 : 0);
        policy.protrusion = (mask & 4) != 0;
        const bool scales = litryn_composition_scales_glyphs(&policy);
        const bool spaces_letters = litryn_composition_spaces_letters(&policy);
        litryn_prose_margins margins = {.spec = &policy};
        const litryn_paragraph_optimizer_request request = {
            .typesetting = shape.result,
            .max_inline_advance = q.measure,
            .resolve_font = q.resolve_font,
            .font_user = q.font_user,
            .shape = q.shape,
            .shape_user = q.shape_user,
            .discretionary_policy = automatic ? litryn_prose_hyphen : NULL,
            .start_aligned = !policy.justify,
            .justify_last = last,
            .spacing_policy = policy.justify ? litryn_prose_spacing : NULL,
            .spacing_user = &policy,
            .expansion_policy = scales ? litryn_prose_expansion : NULL,
            .expansion_user = &policy,
            .tracking_policy = spaces_letters ? litryn_prose_tracking : NULL,
            .tracking_user = &letters,
            .fitting = policy.protrusion ? litryn_prose_fitting : NULL,
            .fitting_user = &margins,
            /* The document policy's scoring, as text_layout.c reads it. */
            .scoring = {.line_penalty = policy.scoring[0],
                        .authored_discretionary_penalty = policy.scoring[1],
                        .automatic_hyphenation_penalty = policy.scoring[1],
                        .double_discretionary_demerits =
                            4 * (litryn_u64)policy.scoring[1] * policy.scoring[1],
                        .final_discretionary_demerits =
                            2 * (litryn_u64)policy.scoring[1] * policy.scoring[1]}};
        const litryn_paragraph_interactive_options options = {
            .discretionary_intrinsic = automatic ? litryn_prose_hyphen_intrinsic : NULL,
            .spacing_intrinsic = policy.justify ? litryn_prose_spacing_intrinsic : NULL,
            .spacing_intrinsic_user = &policy,
            .reconstructed_spacing_intrinsic =
                policy.justify ? litryn_prose_spacing_intrinsic : NULL,
            .reconstructed_spacing_intrinsic_user = &policy,
            .fitting_intrinsic = policy.protrusion ? litryn_prose_fitting_intrinsic : NULL,
            .fitting_intrinsic_user = &margins,
            .expansion_intrinsic = scales ? litryn_prose_expansion_intrinsic : NULL,
            .expansion_intrinsic_user = &policy,
            .tracking_intrinsic = spaces_letters ? litryn_prose_tracking_intrinsic : NULL,
            .tracking_intrinsic_user = &letters};
        litryn_paragraph_optimizer_report exact;
        litryn_paragraph_optimizer_report fast;
        CHECK(litryn_paragraph_optimizer_build(test_allocator_make(&a), &request, &exact) ==
                  LITRYN_OK &&
              exact.result);
        CHECK(litryn_paragraph_optimizer_build_interactive(test_allocator_make(&a), &request,
                                                           &options, &fast) == LITRYN_OK &&
              fast.result);
        litryn_paragraph_optimizer_view ev;
        litryn_paragraph_optimizer_view fv;
        CHECK(litryn_paragraph_optimizer_get(exact.result, &ev) == LITRYN_OK);
        CHECK(litryn_paragraph_optimizer_get(fast.result, &fv) == LITRYN_OK);
        CHECK(ev.line_count == fv.line_count);
        litryn_justification_view ej;
        litryn_justification_view fj;
        CHECK(litryn_justification_get(ev.justification, &ej) == LITRYN_OK);
        CHECK(litryn_justification_get(fv.justification, &fj) == LITRYN_OK);
        litryn_line_compose_view composition;
        CHECK(litryn_line_compose_get(ev.composition, &composition) == LITRYN_OK);
        litryn_text_layout_report actual;
        CHECK(litryn_text_layout(test_allocator_make(&a), &q, &actual) == LITRYN_OK &&
              actual.display);
        litryn_text_display_view display;
        CHECK(litryn_text_display_get(actual.display, &display) == LITRYN_OK);
        CHECK(display.line_count == ev.line_count);
        CHECK(automatic || (actual.expanded_fragments != 0) == scales);
        CHECK(automatic || !spaces_letters || actual.tracked_pairs > 0);
        CHECK(!policy.protrusion || actual.optical_edges > 0);
        if (policy.protrusion)
            CHECK(actual.optimizer_certified > 0 && fast.interactive.fitting_certified > 0 &&
                  fast.work.materialized_edges < exact.work.materialized_edges);
        litryn_font_expansion_view ex = {0};
        litryn_tracking_view tr = {0};
        if (ev.expansion)
            CHECK(litryn_font_expansion_get(ev.expansion, &ex) == LITRYN_OK);
        if (ev.tracking)
            CHECK(litryn_tracking_get(ev.tracking, &tr) == LITRYN_OK);
        litryn_tracking_reader tracked = {.view = &tr};
        for (size_t i = 0; i < ev.line_count; ++i)
        {
            const litryn_paragraph_optimizer_line x =
                litryn_paragraph_optimizer_line_at(ev.result, i);
            const litryn_paragraph_optimizer_line y =
                litryn_paragraph_optimizer_line_at(fv.result, i);
            CHECK(x.overflow == y.overflow && x.final_advance == y.final_advance &&
                  x.selected.consumed_boundary == y.selected.consumed_boundary &&
                  x.line_demerits == y.line_demerits &&
                  x.cumulative_demerits == y.cumulative_demerits && x.fitness == y.fitness &&
                  x.badness == y.badness && x.residual == y.residual &&
                  x.fitting_target == y.fitting_target && x.optical_left == y.optical_left &&
                  x.optical_right == y.optical_right && x.optical_justify == y.optical_justify);
            CHECK(ej.lines[i].final_advance == fj.lines[i].final_advance);
            CHECK(!last || ej.lines[i].justified);
            if (!policy.justify)
                CHECK(!ej.lines[i].justified && !x.residual && !ej.lines[i].applied_adjustment &&
                      !x.optical_justify && x.final_advance == x.effective_natural_advance);
            const litryn_layout_unit final =
                tr.expansion ? litryn_tracking_line_at(&tracked, i).final_advance
                : ex.lines   ? ex.lines[i].final_advance
                             : ej.lines[i].final_advance;
            CHECK(litryn_text_display_line_placed(&display, i)->logical_inline_advance == final);
            CHECK(litryn_text_display_line_placed(&display, i)->inline_origin == -x.optical_left);
            CHECK(litryn_text_display_line_placed(&display, i)->optical_inline_advance ==
                  final - x.optical_left - x.optical_right);
            CHECK(x.fitting_target ==
                  q.measure + x.optical_left + (x.optical_justify ? x.optical_right : 0));
            CHECK(litryn_line_compose_line_at(&composition, i).max_inline_advance == q.measure);
        }
        printf("profiles mask=%u%s: %zu lines, %zu expansions, %zu pairs, %zu optical edges; "
               "%zu exact / %zu interactive materializations, %zu fitting certificates; "
               "exact/interactive/replay agree\n",
               mask, last ? " full-justify" : "", actual.selected_lines, actual.expanded_fragments,
               actual.tracked_pairs, actual.optical_edges, exact.work.materialized_edges,
               fast.work.materialized_edges, fast.interactive.fitting_certified);
        if (automatic)
            printf("prefix identity: %zu reuses, %zu visits, %zu patch space visits\n",
                   fast.interactive.prefix_identity_reuses, fast.interactive.prefix_identity_visits,
                   fast.interactive.patch_space_visits);
        if (!automatic && mask == 12)
        {
            /* A certified allowance is checked against ordinary fitting during verification.
             * The honest certificate must reproduce the exact lines in both modes. */
            static const struct
            {
                fitting_probe_mode mode;
                bool verify;
                litryn_result expected;
            } cases[] = {{FITTING_DECLINE, false, LITRYN_OK},
                         {FITTING_MIXED, false, LITRYN_OK},
                         {FITTING_ERROR, false, LITRYN_ERROR_LIMIT},
                         {FITTING_CERTIFY, false, LITRYN_OK},
                         {FITTING_CERTIFY, true, LITRYN_OK},
                         {FITTING_LIE, true, LITRYN_ERROR_INVALID_ARGUMENT}};

            const size_t live = a.live_count;
            for (size_t t = 0; t < sizeof(cases) / sizeof(*cases); ++t)
            {
                fitting_probe probe = {.policy = &policy, .mode = cases[t].mode};
                litryn_paragraph_optimizer_request checked = request;
                checked.reuse_verify = cases[t].verify;
                litryn_paragraph_interactive_options altered = options;
                altered.fitting_intrinsic = probe_fitting;
                altered.fitting_intrinsic_user = &probe;
                litryn_paragraph_optimizer_report result = {.result = exact.result};
                const litryn_result status = litryn_paragraph_optimizer_build_interactive(
                    test_allocator_make(&a), &checked, &altered, &result);
                CHECK(probe.calls > 0 && status == cases[t].expected);
                if (status == LITRYN_OK)
                {
                    CHECK(result.result);
                    litryn_paragraph_optimizer_view view;
                    CHECK(litryn_paragraph_optimizer_get(result.result, &view) == LITRYN_OK);
                    CHECK(view.line_count == ev.line_count);
                    CHECK(probe.mode == FITTING_CERTIFY ? result.interactive.fitting_certified
                                                        : result.interactive.fitting_fallbacks);
                    for (size_t i = 0; i < view.line_count; ++i)
                        CHECK(litryn_paragraph_optimizer_line_at(view.result, i)
                                      .selected.consumed_boundary ==
                                  litryn_paragraph_optimizer_line_at(ev.result, i)
                                      .selected.consumed_boundary &&
                              litryn_paragraph_optimizer_line_at(view.result, i)
                                      .cumulative_overflow ==
                                  litryn_paragraph_optimizer_line_at(ev.result, i)
                                      .cumulative_overflow &&
                              litryn_paragraph_optimizer_line_at(view.result, i)
                                      .cumulative_demerits ==
                                  litryn_paragraph_optimizer_line_at(ev.result, i)
                                      .cumulative_demerits &&
                              litryn_paragraph_optimizer_line_at(view.result, i).fitting_target ==
                                  litryn_paragraph_optimizer_line_at(ev.result, i).fitting_target);
                    litryn_paragraph_optimizer_destroy(result.result);
                }
                else
                {
                    CHECK(result.result == exact.result);
                }
                CHECK(a.live_count == live && !a.metadata_error);
            }
        }
        litryn_text_display_destroy(actual.display);
        litryn_paragraph_optimizer_destroy(fast.result);
        litryn_paragraph_optimizer_destroy(exact.result);
    }
    /* The ranges do nothing in a paragraph that is not justified: the widest ranges compose
     * exactly as none, with no scaled fragment and no spaced pair. */
    {
        litryn_composition_spec ragged = litryn_composition_defaults();
        ragged.present = ragged.optimized = true;
        ragged.hyphenation = automatic;
        ragged.placement = LITRYN_COMPOSITION_PLACE_CENTER;
        litryn_text_layout_request rq = q;
        rq.composition = &ragged;
        litryn_text_layout_report plain;
        CHECK(litryn_text_layout(test_allocator_make(&a), &rq, &plain) == LITRYN_OK &&
              plain.display);
        ragged.word_spacing[LITRYN_RANGE_MAX] = 200;
        ragged.word_spacing[LITRYN_RANGE_MIN] = 50;
        ragged.glyph_scaling[LITRYN_RANGE_MAX] = 1020000;
        ragged.glyph_scaling[LITRYN_RANGE_MIN] = 980000;
        ragged.letter_spacing[LITRYN_RANGE_MAX] = 500;
        ragged.letter_spacing[LITRYN_RANGE_MIN] = -500;
        litryn_text_layout_report ranged;
        CHECK(litryn_text_layout(test_allocator_make(&a), &rq, &ranged) == LITRYN_OK &&
              ranged.display);
        CHECK(!ranged.expanded_fragments && !ranged.tracked_pairs && !ranged.adjusted_spaces);
        litryn_text_svg_work work;
        litryn_vector x = {0};
        litryn_vector y = {0};
        CHECK(litryn_text_svg_fragment_observe(test_allocator_make(&a), plain.display, svg_limits(),
                                               &x, &work, NULL, NULL) == LITRYN_OK &&
              litryn_text_svg_fragment_observe(test_allocator_make(&a), ranged.display,
                                               svg_limits(), &y, &work, NULL, NULL) == LITRYN_OK);
        CHECK(x.length == y.length && !memcmp(x.data, y.data, x.length));
        litryn_vector_destroy(&x);
        litryn_vector_destroy(&y);
        litryn_text_display_destroy(plain.display);
        litryn_text_display_destroy(ranged.display);
    }
    policy.justify = policy.protrusion = true;
    litryn_composition_settle(&policy);
    policy.glyph_scaling[LITRYN_RANGE_MAX] = 1010000;
    policy.glyph_scaling[LITRYN_RANGE_MIN] = 990000;
    policy.letter_spacing[LITRYN_RANGE_MAX] = 80;
    policy.letter_spacing[LITRYN_RANGE_MIN] = -40;
    policy.optimized = false;
    policy.hyphenation = false;
    policy.word_spacing[LITRYN_RANGE_MAX] = 100;
    policy.word_spacing[LITRYN_RANGE_MIN] = 100;
    const size_t before_allocations = a.attempts;
    litryn_text_layout_report retained;
    CHECK(litryn_text_layout(test_allocator_make(&a), &q, &retained) == LITRYN_OK &&
          retained.display);
    const size_t sites = a.attempts - before_allocations;
    const size_t live = a.live_count;
    CHECK(retained.expanded_fragments && retained.tracked_pairs && retained.optical_edges);
    for (size_t i = 1; i <= sites; ++i)
    {
        a.fail_on_attempt = a.attempts + i;
        litryn_text_layout_report unchanged = {.display = retained.display, .optical_edges = 937};
        CHECK(litryn_text_layout(test_allocator_make(&a), &q, &unchanged) ==
              LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(unchanged.display == retained.display && unchanged.optical_edges == 937 &&
              a.live_count == live);
        a.fail_on_attempt = 0;
    }
    printf("active greedy profiles: %zu allocation failures preserve output and ownership\n",
           sites);
    litryn_text_display_destroy(retained.display);
    litryn_typesetting_destroy(shape.result);
    litryn_font_opentype_destroy(fonts);
    litryn_document_destroy(document.result);
    litryn_document_report_release(&document);
    destroy(&f);
    CHECK(!a.live_count && !a.metadata_error && !fa.live_count && !fa.metadata_error);
    return true;
}
#endif
#endif
