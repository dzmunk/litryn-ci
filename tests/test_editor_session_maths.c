/* Maths in text: broken and justified maths, its face, maths beside wraps and its box search. */
#include "test_editor_session.h"
#include "test_native_highlight.h"

/* A broken formula's cells in an interaction, the session's own index or the one the preview
 * imports (LANGUAGE "Maths"): its own cell, and a continuation on each earlier line it stands on
 * with its logical range; its start stop is the left edge of the continuation on the line it starts
 * on (opening), its end stop its own cell's right, and it has no other: its own cell is one-sided
 * (continued), never a stop at the start of the line it ends on. A point on any piece's left or
 * right eighth, its own cell's too, lands at the formula's start or end, at those stops; the range
 * from its start to its end returns its own cell and every continuation. *continued counts the
 * continuations. */
static bool continuations_answer(const litryn_native_edit *v, size_t start, size_t length,
                                 size_t *continued)
{
    litryn_native_edit_view geometry;
    CHECK(litryn_native_edit_get(v, &geometry) == LITRYN_OK);
    size_t own = SIZE_MAX, opening = SIZE_MAX, count = 0;
    litryn_native_edit_cell mine = {0}, first = {0};
    for (size_t i = 0; i < geometry.count; ++i)
    {
        litryn_native_edit_cell cell;
        CHECK(litryn_native_edit_read_cell(v, i, &cell) == LITRYN_OK);
        if (cell.start == start && cell.length == length && !cell.continuation)
        {
            CHECK(own == SIZE_MAX);
            own = i;
            mine = cell;
        }
        if (cell.start == start && cell.length == length && cell.continuation && cell.opening)
        {
            CHECK(opening == SIZE_MAX);
            opening = i;
            first = cell;
        }
    }
    CHECK(own != SIZE_MAX && opening != SIZE_MAX && mine.continued && !mine.opening);
    litryn_native_edit_stop stop;
    CHECK(litryn_native_edit_stop_get(v, geometry.identity, 2 * own, &stop) != LITRYN_OK);
    CHECK(litryn_native_edit_stop_get(v, geometry.identity, 2 * own + 1, &stop) == LITRYN_OK &&
          stop.logical == start + length && stop.after && stop.line == mine.line &&
          stop.x == mine.right);
    CHECK(litryn_native_edit_stop_get(v, geometry.identity, 2 * opening, &stop) == LITRYN_OK &&
          stop.logical == start && !stop.after && stop.line == first.line &&
          stop.page == first.page && stop.x == first.left);
    for (size_t i = 0; i < geometry.count; ++i)
    {
        litryn_native_edit_cell cell;
        litryn_native_edit_stop none;
        CHECK(litryn_native_edit_read_cell(v, i, &cell) == LITRYN_OK);
        if (!cell.continuation && i != own)
        {
            continue;
        }
        if (cell.continuation)
        {
            CHECK(cell.start == start && cell.length == length && cell.line < mine.line &&
                  !cell.continued && cell.line >= first.line &&
                  (i == opening ||
                   litryn_native_edit_stop_get(v, geometry.identity, 2 * i, &none) != LITRYN_OK) &&
                  litryn_native_edit_stop_get(v, geometry.identity, 2 * i + 1, &none) != LITRYN_OK);
            ++count;
        }
        for (unsigned side = 0; side < 2; ++side)
        {
            litryn_native_edit_hit hit;
            const litryn_i64 x = side ? cell.right - (cell.right - cell.left) / 8
                                      : cell.left + (cell.right - cell.left) / 8;
            CHECK(litryn_native_edit_frame_point(v, geometry.identity, cell.target, SIZE_MAX,
                                                 cell.page, x, (cell.top + cell.bottom) / 2,
                                                 &hit) == LITRYN_OK &&
                  hit.outcome == LITRYN_NATIVE_EDIT_CARET &&
                  hit.stop.id == (side ? 2 * own + 1 : 2 * opening) &&
                  hit.stop.logical == (side ? start + length : start));
        }
    }
    size_t ids[16], n = 0;
    for (size_t i = 0; i < geometry.count; ++i)
    {
        litryn_native_edit_cell cell;
        CHECK(litryn_native_edit_read_cell(v, i, &cell) == LITRYN_OK);
        if (i == own || (cell.continuation && cell.start == start))
        {
            CHECK(n < 16);
            ids[n++] = i;
        }
    }
    CHECK(n == 1 + count &&
          test_highlight_is(v, geometry.identity, 2 * opening, 2 * own + 1, ids, n));
    /* Backspace from its end reaches its start, Delete from its start its end. */
    litryn_native_edit_hit hit;
    CHECK(litryn_native_edit_adjacent(v, geometry.identity, 2 * own + 1, false, &hit) ==
              LITRYN_OK &&
          hit.outcome == LITRYN_NATIVE_EDIT_CARET && hit.stop.id == 2 * opening);
    CHECK(litryn_native_edit_adjacent(v, geometry.identity, 2 * opening, true, &hit) == LITRYN_OK &&
          hit.outcome == LITRYN_NATIVE_EDIT_CARET && hit.stop.id == 2 * own + 1);
    *continued = count;
    return true;
}

/* An inline object (LANGUAGE §5) is one cell of its line: its stops are its construct's two
 * ends. Backspace after it, Delete before it, a collapsed Backspace or Delete from the neighbouring
 * text and a selection holding it each remove its whole command in one Undo step (with one of the
 * spaces around it, so no two collapse), equal to a cold compile; typing at its stops goes into
 * the text beside it; text elsewhere in its paragraph is deleted as before; an object alone in its
 * paragraph leaves `\blankline`; random edits commit equal to cold with their braces
 * kept, or refuse unchanged. */
/* Inline maths broken across lines (math_parse.h) is one object for editing: no caret stop
 * inside it; Backspace after it and Delete before it, from its own stops and from the text's
 * beside it, remove its whole `\( … \)` (one-line maths that could break too); arrows and Up/Down
 * step over it; typing at its end goes beside it, and Source edits that add or remove its breaks
 * recompose as a cold compile and the complete search do, with plans reused and without. */
static bool broken_maths_editing(void)
{
#define BM_HEAD "\\paginate(s,width:3in,height:3in,margin:0.25in){"
#define BM_MATHS "\\(a^2 + 2ab + b^2 = (a + b)^2 = c^2 + d^2 + e^2 + f^2 + g^2 + h^2\\)"
    static const char source[] = BM_HEAD "Lead " BM_MATHS " tail.}\n";

    /* "Lead " 0-4; the maths's ten breaks (the + inside its parentheses too: they are no group)
     * make 21 U+FFFC, 5-67; " tail." from 68. */
    enum
    {
        MATHS_START = 5,
        MATHS_END = 5 + 3 * 21
    };

    litryn_vector stix;
    CHECK(read_fixture(LITRYN_TEST_ROOT "/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf",
                       &stix));
    const litryn_live_native_policy saved = session_native;
    session_native.math_font = (litryn_font_resource){.bytes = stix.data, .length = stix.length};
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        test_allocator_state memory = {0};
        litryn_live_native_policy native = session_native;
        native.reuse_plans = reuse != 0;
        litryn_live_policy policy = session_policy();
        policy.native = &native;
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1993 + reuse,
                                                      &policy, source, sizeof(source) - 1, NULL, 0,
                                                      NULL, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report) &&
              equals_reference(session, &report));
        /* Its stops are its two ends, on whatever lines they stand. */
        {
            litryn_live_snapshot snap;
            litryn_native_edit_view geometry;
            CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
                  litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
            size_t start_line = SIZE_MAX, end_line = SIZE_MAX, inside = 0;
            for (size_t i = 0; i < geometry.count * 2; ++i)
            {
                litryn_native_edit_stop stop;
                if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) !=
                    LITRYN_OK)
                {
                    continue;
                }
                inside += stop.logical > MATHS_START && stop.logical < MATHS_END;
                start_line =
                    stop.logical == MATHS_START && start_line == SIZE_MAX ? stop.line : start_line;
                end_line = stop.logical == MATHS_END ? stop.line : end_line;
            }
            CHECK(!inside && start_line != SIZE_MAX && end_line != SIZE_MAX &&
                  end_line > start_line);
            /* Its pieces on each earlier line are one continuation cell standing for it, its own
             * cell on the line where it ends; points and a range answer on them as on that cell,
             * here and as the preview imports it. */
            size_t continued = 0, lines_seen = 0;
            for (size_t i = 0; i < geometry.count; ++i)
            {
                litryn_native_edit_cell cell;
                CHECK(litryn_native_edit_read_cell(snap.interaction, i, &cell) == LITRYN_OK);
                if (cell.start == MATHS_START && cell.length == MATHS_END - MATHS_START)
                {
                    CHECK(cell.continuation ? cell.line >= start_line && cell.line < end_line
                                            : cell.line == end_line);
                    if (cell.continuation)
                    {
                        lines_seen |= (size_t)1 << (cell.line - start_line);
                        ++continued;
                    }
                }
            }
            CHECK(continued == end_line - start_line && lines_seen == ((size_t)1 << continued) - 1);
            size_t answered = 0;
            CHECK(continuations_answer(snap.interaction, MATHS_START, MATHS_END - MATHS_START,
                                       &answered) &&
                  answered == continued);
            /* As the preview imports it: its one cell matches its cluster's region, the segment
             * of the line it ends on. */
            test_allocator_state packed = {0};
            const litryn_allocator a = test_allocator_make(&packed);
            const litryn_inspection_limits limits = {200000, 32000000, 1000,  1000000, 1000,
                                                     10000,  false,    false, 0};
            litryn_vector packet = {0};
            litryn_native_inspection *decoded = NULL;
            litryn_native_edit *decoded_edit = NULL;
            CHECK(litryn_native_inspection_encode(a, snap.inspection, snap.interaction, 16000000,
                                                  &packet) == LITRYN_OK);
            CHECK(litryn_native_inspection_decode(a, packet.data, packet.length, 16000000, limits,
                                                  &decoded, &decoded_edit) == LITRYN_OK);
            size_t imported = 0;
            CHECK(continuations_answer(decoded_edit, MATHS_START, MATHS_END - MATHS_START,
                                       &imported) &&
                  imported == continued);
            litryn_native_edit_destroy(decoded_edit);
            litryn_native_inspection_destroy(decoded);
            litryn_vector_destroy(&packet);
            CHECK(!packed.live_count);
        }
        size_t sequence = 1;
        CHECK(delete_adjacent(session, MATHS_END, true, false, MATHS_START, false, sequence++));
        /* A key takes the formula alone: both spaces beside it stay. */
        CHECK(bytes_are(session, BM_HEAD "Lead \\space()tail.}\n"));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        {
            litryn_editor_command undo = {.sequence = sequence++,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_UNDO};
            litryn_editor_receipt done;
            CHECK(litryn_editor_session_execute(session, &undo, &done) == LITRYN_OK &&
                  done.status == LITRYN_OK);
            CHECK(bytes_are(session, source));
        }
        /* Delete before it and Backspace after it, from its own stops and from the text's beside
         * it (collapsed, as the page sends a key whose neighbour is another target's), each
         * removing it whole in one Undo step. */
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        for (int k = 0; k < 3; ++k)
        {
            bool committed = false;
            if (k == 0)
            {
                CHECK(delete_adjacent(session, MATHS_START, false, true, MATHS_END, true,
                                      sequence++));
            }
            else
            {
                const bool forward = k == 1;
                CHECK(caret_delete(session, forward ? MATHS_START : MATHS_END, forward, 0, forward,
                                   sequence++, &committed));
                if (!committed)
                    fprintf(stderr, "PROBE collapsed %s refused\n",
                            forward ? "Delete" : "Backspace");
                CHECK(committed);
            }
            CHECK(bytes_are(session, BM_HEAD "Lead \\space()tail.}\n"));
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            litryn_editor_command undo = {.sequence = sequence++,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_UNDO};
            litryn_editor_receipt done;
            CHECK(litryn_editor_session_execute(session, &undo, &done) == LITRYN_OK &&
                  done.status == LITRYN_OK);
            CHECK(bytes_are(session, source));
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
        }
        /* Arrows and Up/Down across it: Right from the text's end before it reaches its end in
         * one step and Left from its end its start; every move from every stop lands outside it;
         * Up from the line it ends on reaches the line it starts on and Down the reverse. Its start
         * stop stands where it starts, on the line it starts on (its own cell is one-sided), so
         * Left from its end lands there, and a further Left goes on into the text before it. */
        {
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
            litryn_live_snapshot snap;
            litryn_native_edit_view geometry;
            CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
                  litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
            size_t lead_end = SIZE_MAX, maths_end = SIZE_MAX, start_line = 0, end_line = 0;
            for (size_t i = 0; i < geometry.count * 2; ++i)
            {
                litryn_native_edit_stop stop;
                if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) !=
                    LITRYN_OK)
                {
                    continue;
                }
                if (stop.logical == MATHS_START && stop.after)
                {
                    lead_end = i;
                    start_line = stop.line;
                }
                if (stop.logical == MATHS_END && stop.after)
                {
                    maths_end = i;
                    end_line = stop.line;
                }
                for (unsigned d = 0; d < 4; ++d)
                {
                    litryn_native_edit_hit hit;
                    CHECK(litryn_native_edit_move(snap.interaction, geometry.identity, i,
                                                  (litryn_native_edit_direction)d, stop.x,
                                                  &hit) == LITRYN_OK);
                    CHECK(hit.outcome != LITRYN_NATIVE_EDIT_CARET ||
                          !(hit.stop.logical > MATHS_START && hit.stop.logical < MATHS_END));
                    if (hit.outcome == LITRYN_NATIVE_EDIT_CARET && d >= 2)
                    {
                        CHECK(hit.stop.line != stop.line);
                    }
                }
            }
            CHECK(lead_end != SIZE_MAX && maths_end != SIZE_MAX && end_line > start_line);
            litryn_native_edit_hit hit;
            CHECK(litryn_native_edit_move(snap.interaction, geometry.identity, lead_end,
                                          LITRYN_NATIVE_EDIT_RIGHT, 0, &hit) == LITRYN_OK &&
                  hit.outcome == LITRYN_NATIVE_EDIT_CARET && hit.stop.logical == MATHS_END);
            CHECK(litryn_native_edit_move(snap.interaction, geometry.identity, maths_end,
                                          LITRYN_NATIVE_EDIT_LEFT, 0, &hit) == LITRYN_OK &&
                  hit.outcome == LITRYN_NATIVE_EDIT_CARET && hit.stop.logical == MATHS_START &&
                  !hit.stop.after && hit.stop.line == start_line);
            CHECK(litryn_native_edit_move(snap.interaction, geometry.identity, hit.stop.id,
                                          LITRYN_NATIVE_EDIT_LEFT, 0, &hit) == LITRYN_OK &&
                  hit.outcome == LITRYN_NATIVE_EDIT_CARET && hit.stop.logical == MATHS_START - 1);
            litryn_native_edit_stop at_end;
            CHECK(litryn_native_edit_stop_get(snap.interaction, geometry.identity, maths_end,
                                              &at_end) == LITRYN_OK);
            CHECK(litryn_native_edit_move(snap.interaction, geometry.identity, maths_end,
                                          LITRYN_NATIVE_EDIT_UP, at_end.x, &hit) == LITRYN_OK &&
                  hit.outcome == LITRYN_NATIVE_EDIT_CARET && hit.stop.line == start_line);
            CHECK(litryn_native_edit_move(snap.interaction, geometry.identity, lead_end,
                                          LITRYN_NATIVE_EDIT_DOWN, 0, &hit) == LITRYN_OK &&
                  hit.outcome == LITRYN_NATIVE_EDIT_CARET && hit.stop.line == end_line);
        }
        /* Typing at its start stop, on the line it starts on, writes before it. */
        CHECK(type_at(session, MATHS_START, 0, "Z", sequence++));
        CHECK(bytes_are(session, BM_HEAD "Lead Z" BM_MATHS " tail.}\n"));
        {
            litryn_editor_command undo = {.sequence = sequence++,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_UNDO};
            litryn_editor_receipt done;
            CHECK(litryn_editor_session_execute(session, &undo, &done) == LITRYN_OK &&
                  done.status == LITRYN_OK && bytes_are(session, source));
        }
        CHECK(type_at(session, MATHS_END, 0, "Y", sequence++));
        CHECK(bytes_are(session, BM_HEAD "Lead " BM_MATHS "Y tail.}\n"));

        /* Source edits taking breaks away and adding them, one rewriting it as one piece. */
        static const struct
        {
            const char *from, *to;
        } edits[] = {{" + h^2", ""},
                     {"f^2", "f^2 = z - w"},
                     {"\\(a^2", "\\(\\sum_i a_i^2"},
                     {"= (a + b)^2", "\\le {(a + b)^2}"},
                     {"b^2 \\le", "b^2 = c \\le"}};

        for (size_t i = 0; i < sizeof(edits) / sizeof(edits[0]); ++i)
        {
            size_t length = 0;
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            const char *found = strstr(bytes, edits[i].from);
            CHECK(found);
            const size_t at = (size_t)(found - bytes);
            const litryn_editor_source_change change = {at, at + strlen(edits[i].from), edits[i].to,
                                                        strlen(edits[i].to)};
            litryn_editor_command edit = {.sequence = sequence++,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                          .changes = &change,
                                          .count = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &edit, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report) &&
                  equals_reference(session, &report));
        }
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    /* As the editor's worker runs (sections and glyph runs, publication reuse verified, queries
     * left to the preview): its pages assemble from their sections with the continuations, the
     * preview's import answers on them, and edits adding and removing breaks equal cold. */
    {
        test_allocator_state memory = {0};
        litryn_live_native_policy native = session_native;
        native.reuse_plans = native.update_sections = native.glyph_runs = true;
        native.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
        native.retention_allocator = litryn_allocator_system();
        native.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
        litryn_live_policy policy = session_policy();
        policy.native = &native;
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1995, &policy,
                                                      source, sizeof(source) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        static const char *const changes[][2] = {{"", ""}, {" + h^2", ""}, {"f^2", "f^2 = z - w"}};
        for (size_t i = 0; i < sizeof(changes) / sizeof(changes[0]); ++i)
        {
            if (i)
            {
                size_t length = 0;
                const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
                const char *found = strstr(bytes, changes[i][0]);
                CHECK(found);
                const size_t at = (size_t)(found - bytes);
                const litryn_editor_source_change change = {at, at + strlen(changes[i][0]),
                                                            changes[i][1], strlen(changes[i][1])};
                litryn_editor_command edit = {.sequence = i,
                                              .revision =
                                                  litryn_editor_session_state(session).revision,
                                              .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                              .changes = &change,
                                              .count = 1};
                litryn_editor_receipt receipt;
                CHECK(litryn_editor_session_execute(session, &edit, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK);
            }
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            litryn_live_snapshot snap;
            CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction);
            test_allocator_state packed = {0};
            const litryn_allocator a = test_allocator_make(&packed);
            const litryn_inspection_limits limits = {200000, 32000000, 1000,  1000000, 1000,
                                                     10000,  false,    false, 0};
            litryn_vector packet = {0};
            litryn_native_inspection *decoded = NULL;
            litryn_native_edit *decoded_edit = NULL;
            CHECK(litryn_native_inspection_encode(a, snap.inspection, snap.interaction, 16000000,
                                                  &packet) == LITRYN_OK);
            CHECK(litryn_native_inspection_decode(a, packet.data, packet.length, 16000000, limits,
                                                  &decoded, &decoded_edit) == LITRYN_OK);
            /* The maths from "Lead " on, its length its pieces' U+FFFC. */
            litryn_native_edit_view view;
            litryn_native_edit_cell cell = {0};
            CHECK(litryn_native_edit_get(decoded_edit, &view) == LITRYN_OK);
            for (size_t k = 0; k < view.count && !cell.continuation; ++k)
            {
                CHECK(litryn_native_edit_read_cell(decoded_edit, k, &cell) == LITRYN_OK);
            }
            size_t continued = 0;
            CHECK(cell.continuation && cell.start == MATHS_START &&
                  continuations_answer(decoded_edit, cell.start, cell.length, &continued) &&
                  continued >= 1);
            litryn_native_edit_destroy(decoded_edit);
            litryn_native_inspection_destroy(decoded);
            litryn_vector_destroy(&packet);
            CHECK(!packed.live_count);
        }
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    /* Maths that could break but stands on one line is the one object it always was: its stops
     * at its two ends on one line, its start where the text before it ends, Backspace after it
     * removing it whole. "Lead " 0-4, \(a + b = c\) two breaks, five U+FFFC 5-19. */
    {
        static const char one_line[] = BM_HEAD "Lead \\(a + b = c\\) tail.}\n";
        test_allocator_state memory = {0};
        litryn_live_native_policy native = session_native;
        native.reuse_plans = true;
        litryn_live_policy policy = session_policy();
        policy.native = &native;
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1995, &policy,
                                                      one_line, sizeof(one_line) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        litryn_live_snapshot snap;
        litryn_native_edit_view geometry;
        CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
              litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
        size_t inside = 0, lines = 0;
        litryn_i64 before_x = -1, start_x = -2;
        for (size_t i = 0; i < geometry.count * 2; ++i)
        {
            litryn_native_edit_stop stop;
            if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) !=
                LITRYN_OK)
            {
                continue;
            }
            inside += stop.logical > 5 && stop.logical < 20;
            lines |= (size_t)1 << (stop.line & 7);
            if (stop.logical == 5)
            {
                *(stop.after ? &before_x : &start_x) = stop.x;
            }
        }
        CHECK(!inside && lines == 1 && before_x == start_x);
        /* Backspace after it, Delete before it from its own start and from the text's end beside
         * it, each removing it whole. */
        for (size_t k = 0; k < 3; ++k)
        {
            bool committed = true;
            if (k == 0)
                CHECK(delete_adjacent(session, 20, true, false, 5, false, 10 + 2 * k));
            else if (k == 1)
                CHECK(delete_adjacent(session, 5, false, true, 20, true, 10 + 2 * k));
            else
                CHECK(caret_delete(session, 5, true, 0, true, 10 + 2 * k, &committed));
            CHECK(committed && bytes_are(session, BM_HEAD "Lead \\space()tail.}\n"));
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            litryn_editor_command undo = {.sequence = 11 + 2 * k,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_UNDO};
            litryn_editor_receipt done;
            CHECK(litryn_editor_session_execute(session, &undo, &done) == LITRYN_OK &&
                  done.status == LITRYN_OK && bytes_are(session, one_line));
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
        }
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    /* On a path, its one cell is turned: the preview's import still takes it. */
    {
        static const char path[] =
            "\\page(p,width:4in,height:3in){\\frame(f,x:0.5in,y:0.5in,"
            "along:\\ellipse(width:3in,height:1.5in)){On \\(a + b = c\\) here}}\n";
        test_allocator_state memory = {0};
        litryn_live_native_policy native = session_native;
        litryn_live_policy policy = session_policy();
        policy.native = &native;
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1996, &policy,
                                                      path, sizeof(path) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        litryn_live_snapshot snap;
        CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction);
        test_allocator_state packed = {0};
        const litryn_allocator a = test_allocator_make(&packed);
        const litryn_inspection_limits limits = {200000, 32000000, 1000,  1000000, 1000,
                                                 10000,  false,    false, 0};
        litryn_vector packet = {0};
        litryn_native_inspection *decoded = NULL;
        litryn_native_edit *decoded_edit = NULL;
        CHECK(litryn_native_inspection_encode(a, snap.inspection, snap.interaction, 16000000,
                                              &packet) == LITRYN_OK);
        CHECK(litryn_native_inspection_decode(a, packet.data, packet.length, 16000000, limits,
                                              &decoded, &decoded_edit) == LITRYN_OK);
        litryn_native_edit_destroy(decoded_edit);
        litryn_native_inspection_destroy(decoded);
        litryn_vector_destroy(&packet);
        CHECK(!packed.live_count);
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    session_native = saved;
    litryn_vector_destroy(&stix);
#undef BM_HEAD
#undef BM_MATHS
    puts("PASS inline maths broken across lines: one object for editing, Backspace after it and "
         "Delete before it remove it whole, arrows and Up/Down step over it, Source edits adding "
         "and removing its breaks equal cold and the complete search");
    return true;
}

/* Inline maths broken beside a text wrap, from one column into the next and from one page into
 * the next (across the two stretches of a row a shape splits, the search exhausts its allowance:
 * STATUS): under both composers, justified and not, plain and as the editor's worker runs, it
 * composes as a cold compose and the complete search do, before and after Source edits removing a
 * term and words and moving the frame; its pieces on each earlier line are a continuation cell
 * standing for it, which the preview's import takes, and points and a range answer on them. */
static bool maths_beside_wraps_and_columns(void)
{
#define WM_MATHS "\\(a^2 + 2ab + b^2 = (a + b)^2 = c^2 + d^2 + e^2 + f^2 + g^2 + h^2 + k^2 + m^2\\)"
    static const char *const layouts[] = {
        /* Beside a shape on its right, two lines high (a taller one exhausts the search's
         * materialization allowance, as does a shape the text runs on both sides of). */
        "\\page(p,width:4in,height:4in){\n\\frame(a,x:0.5in,y:0.5in,width:3in,height:3in)\n"
        "\\rectangle(wrap: bounds, wrap-gap: 6pt, x:2.2in,y:0.6in,width:1.2in,height:0.3in)\n}\n",
        /* Two columns, the first only a few lines high. */
        "\\page(p,width:4in,height:4in){\n"
        "\\frame(a,x:0.5in,y:0.5in,width:3in,height:0.7in,columns:2,gutter:0.2in)\n}\n",
        /* From a frame one line high into the next page's. */
        "\\page(p,width:4in,height:4in){\n\\frame(a,x:0.5in,y:0.5in,width:3in,height:0.35in)\n}\n"
        "\\page(q,width:4in,height:4in){\n\\frame(b,x:0.5in,y:0.5in,width:3in,height:3in)\n}\n"};
    litryn_vector stix;
    CHECK(read_fixture(LITRYN_TEST_ROOT "/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf",
                       &stix));
    const litryn_live_native_policy saved = session_native;
    session_native.math_font = (litryn_font_resource){.bytes = stix.data, .length = stix.length};
    size_t across_pages = 0;
    for (size_t run = 0; run < 3 * 4; ++run)
    {
        const size_t layout = run / 4;
        const bool justify = (run & 1u) != 0, line = (run & 2u) != 0,
                   reuse = ((run ^ (run >> 1)) & 1u) != 0;
        char source[2048];
        snprintf(source, sizeof(source),
                 "\\style(b, align: %s, composer: %s)\n\\document(style: b)\n%s"
                 "\\story(s,through:[%s]){Lead words " WM_MATHS
                 " and the words after it, which run on for a while.}\n",
                 justify ? "justify" : "start", line ? "line" : "paragraph", layouts[layout],
                 layout == 2 ? "a,b" : "a");
        test_allocator_state memory = {0};
        litryn_live_native_policy native = session_native;
        native.reuse_plans = reuse;
        if (reuse)
        {
            /* As the editor's worker runs, queries left to the preview's import below. */
            native.update_sections = native.glyph_runs = true;
            native.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
            native.retention_allocator = litryn_allocator_system();
            native.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
        }
        litryn_live_policy policy = session_policy();
        policy.native = &native;
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2193 + run,
                                                      &policy, source, strlen(source), NULL, 0,
                                                      NULL, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK);
        if (report.phase != LITRYN_LIVE_READY || !equals_cold(session, &report) ||
            !equals_reference(session, &report))
        {
            fprintf(stderr, "maths beside wraps: layout %zu run %zu phase %d status %d\n", layout,
                    run, (int)report.phase, (int)report.status);
            return false;
        }
        {
            /* "Lead words " 0-10: the maths from 11, broken, so a continuation stands for it. */
            litryn_live_snapshot snap;
            litryn_native_edit_view geometry;
            CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
                  litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
            litryn_native_edit_cell own = {0}, part = {0};
            size_t owns = 0, parts = 0;
            for (size_t i = 0; i < geometry.count; ++i)
            {
                litryn_native_edit_cell cell;
                CHECK(litryn_native_edit_read_cell(snap.interaction, i, &cell) == LITRYN_OK);
                if (cell.start != 11 || cell.length < 6)
                {
                    continue;
                }
                if (cell.continuation)
                {
                    part = parts++ ? part : cell;
                }
                else
                {
                    own = cell;
                    ++owns;
                }
            }
            CHECK(owns == 1 && parts >= 1 && part.line < own.line);
            if (layout == 1)
            {
                CHECK(part.right <= own.left); /* It starts in the first column. */
            }
            /* It starts on the first page, unless the line composer sets all of it on the next. */
            across_pages += layout == 2 && part.page < own.page;
            size_t answered = 0;
            CHECK(native.queries == LITRYN_PUBLICATION_QUERIES_ELSEWHERE ||
                  (continuations_answer(snap.interaction, own.start, own.length, &answered) &&
                   answered == parts));
            test_allocator_state packed = {0};
            const litryn_allocator a = test_allocator_make(&packed);
            const litryn_inspection_limits limits = {200000, 32000000, 1000,  1000000, 1000,
                                                     10000,  false,    false, 0};
            litryn_vector packet = {0};
            litryn_native_inspection *decoded = NULL;
            litryn_native_edit *decoded_edit = NULL;
            CHECK(litryn_native_inspection_encode(a, snap.inspection, snap.interaction, 16000000,
                                                  &packet) == LITRYN_OK);
            CHECK(litryn_native_inspection_decode(a, packet.data, packet.length, 16000000, limits,
                                                  &decoded, &decoded_edit) == LITRYN_OK);
            CHECK(continuations_answer(decoded_edit, own.start, own.length, &answered) &&
                  answered == parts);
            litryn_native_edit_destroy(decoded_edit);
            litryn_native_inspection_destroy(decoded);
            litryn_vector_destroy(&packet);
            CHECK(!packed.live_count);
        }

        static const struct
        {
            const char *from, *to;
        } edits[] = {{"+ k^2 + m^2", "+ k^2"},
                     {"Lead words", "Lead"},
                     {"x:0.5in,y:0.5in", "x:0.6in,y:0.5in"}};

        size_t sequence = 1;
        for (size_t i = 0; i < sizeof(edits) / sizeof(edits[0]); ++i)
        {
            size_t length = 0;
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            const char *found = strstr(bytes, edits[i].from);
            CHECK(found);
            const size_t at = (size_t)(found - bytes);
            const litryn_editor_source_change change = {at, at + strlen(edits[i].from), edits[i].to,
                                                        strlen(edits[i].to)};
            litryn_editor_command edit = {.sequence = sequence++,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                          .changes = &change,
                                          .count = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &edit, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK);
            if (report.phase != LITRYN_LIVE_READY || !equals_cold(session, &report) ||
                !equals_reference(session, &report))
            {
                fprintf(stderr, "maths beside wraps: layout %zu run %zu edit %zu phase %d\n",
                        layout, run, i, (int)report.phase);
                return false;
            }
        }
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    CHECK(across_pages >= 2);
    session_native = saved;
    litryn_vector_destroy(&stix);
#undef WM_MATHS
    puts("PASS inline maths broken beside a wrap and into the next column and page: equal to cold "
         "and the complete search, its first pieces one continuation");
    return true;
}

/* The maths face given on first use (litryn_live_native_policy.load_math_font): a host fetching
 * it only then. */
typedef struct maths_face_host
{
    litryn_live_native_policy *native;
    const litryn_vector *face;
    size_t calls;
    bool gives;
} maths_face_host;

static void give_maths_face(void *user)
{
    maths_face_host *const host = user;
    ++host->calls;
    if (host->gives)
    {
        host->native->math_font =
            (litryn_font_resource){.bytes = host->face->data, .length = host->face->length};
    }
}

/* The session asks for the maths face only for a document holding maths, then composes as a cold
 * compile does with the face; a host that cannot give it leaves the document's maths refused
 * where it stands, and it is asked again by the next document that needs it. */
static bool maths_face_on_first_use(void)
{
    static const char plain[] =
        "\\paginate(s,width:3in,height:3in,margin:0.25in){Lead, no maths.}\n";
    static const char maths[] =
        "\\paginate(s,width:3in,height:3in,margin:0.25in){Lead \\(a^2 + b^2 = c^2\\) tail.}\n";
    litryn_vector stix;
    CHECK(read_fixture(LITRYN_TEST_ROOT "/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf",
                       &stix));
    for (unsigned gives = 0; gives < 2; ++gives)
    {
        litryn_live_native_policy native = session_native;
        native.math_font = (litryn_font_resource){0};
        maths_face_host host = {.native = &native, .face = &stix, .gives = gives != 0};
        native.load_math_font = give_maths_face;
        native.load_math_font_user = &host;
        const char *const sources[] = {plain, maths, maths};
        const size_t lengths[] = {sizeof(plain) - 1, sizeof(maths) - 1, sizeof(maths) - 1};
        for (size_t k = 0; k < 3; ++k)
        {
            const size_t before = host.calls;
            test_allocator_state memory = {0};
            litryn_live_policy policy = session_policy();
            policy.native = &native;
            policy.editable = true;
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2101 + k,
                                                          &policy, sources[k], lengths[k], NULL, 0,
                                                          NULL, &session) == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK);
            CHECK(k == 0 ? host.calls == 0 : gives ? host.calls == 1 : host.calls > before);
            if (gives && k)
            {
                /* The cold compile is given the face from the start. */
                const litryn_live_native_policy saved = session_native;
                session_native.math_font =
                    (litryn_font_resource){.bytes = stix.data, .length = stix.length};
                const bool same = equals_cold(session, &report);
                session_native = saved;
                CHECK(native.math_font.length == stix.length);
                CHECK(report.phase == LITRYN_LIVE_READY && same);
            }
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count);
        }
    }
    litryn_vector_destroy(&stix);
    puts("PASS the maths face given on first use: asked for only by a document holding maths, "
         "composed as a cold compile with it, and asked again while a host cannot give it");
    return true;
}

/* A broken formula's start stop stands where it starts (LANGUAGE "Maths"): the left edge of its
 * piece on the line it starts on, its own cell on the line it ends on one-sided. Opening a
 * paragraph, where no text's stop shares its start, and over three lines and more, with plans
 * reused and not: its stops, points and range answer so (continuations_answer); Left from its end
 * reaches its start on the line it starts on and Right from before it its end, whatever lines lie
 * between, and Left from the text after it its start; Home on the line it starts on reaches its
 * start; typing at its start writes before it and Delete there removes it whole, each equal to
 * cold; as the editor's worker runs too, its queries answered by the preview's import. */
static bool broken_maths_start_stop(void)
{
#define SS_HEAD "\\paginate(s,width:2.5in,height:4in,margin:0.25in){"
#define SS_TERMS \
    "a_{1} + a_{2} + a_{3} + a_{4} + a_{5} + a_{6} + a_{7} + a_{8} + a_{9} + a_{10} + a_{11} + " \
    "a_{12} + a_{13} + a_{14} + a_{15} + a_{16} = s"
    static const char *const sources[] = {SS_HEAD "\\(" SS_TERMS "\\) tail.}\n",
                                          SS_HEAD "Lead \\(" SS_TERMS "\\) tail.}\n"};
    static const size_t starts[] = {0, 5};
    litryn_vector stix;
    CHECK(read_fixture(LITRYN_TEST_ROOT "/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf",
                       &stix));
    const litryn_live_native_policy saved = session_native;
    session_native.math_font = (litryn_font_resource){.bytes = stix.data, .length = stix.length};
    for (unsigned run = 0; run < 6; ++run)
    {
        const char *source = sources[run / 3];
        const size_t start = starts[run / 3];
        test_allocator_state memory = {0};
        litryn_live_native_policy native = session_native;
        native.reuse_plans = run % 3 != 0;
        if (run % 3 == 2)
        {
            /* As the editor's worker runs, its queries answered by the preview's import. */
            native.update_sections = native.glyph_runs = true;
            native.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
            native.retention_allocator = litryn_allocator_system();
            native.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
        }
        litryn_live_policy policy = session_policy();
        policy.native = &native;
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2293 + run,
                                                      &policy, source, strlen(source), NULL, 0,
                                                      NULL, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report) &&
              equals_reference(session, &report));
        size_t sequence = 1;
        {
            litryn_live_snapshot snap;
            CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction);
            test_allocator_state packed = {0};
            const litryn_allocator a = test_allocator_make(&packed);
            const litryn_inspection_limits limits = {200000, 32000000, 1000,  1000000, 1000,
                                                     10000,  false,    false, 0};
            litryn_vector packet = {0};
            litryn_native_inspection *decoded = NULL;
            litryn_native_edit *decoded_edit = NULL;
            if (native.queries == LITRYN_PUBLICATION_QUERIES_ELSEWHERE)
            {
                CHECK(litryn_native_inspection_encode(a, snap.inspection, snap.interaction,
                                                      16000000, &packet) == LITRYN_OK);
                CHECK(litryn_native_inspection_decode(a, packet.data, packet.length, 16000000,
                                                      limits, &decoded,
                                                      &decoded_edit) == LITRYN_OK);
            }
            const litryn_native_edit *v = decoded_edit ? decoded_edit : snap.interaction;
            litryn_native_edit_view geometry;
            CHECK(litryn_native_edit_get(v, &geometry) == LITRYN_OK);
            size_t own = SIZE_MAX, opening = SIZE_MAX, lead_end = SIZE_MAX, tail = SIZE_MAX;
            litryn_native_edit_cell mine = {0}, first = {0};
            for (size_t i = 0; i < geometry.count; ++i)
            {
                litryn_native_edit_cell cell;
                CHECK(litryn_native_edit_read_cell(v, i, &cell) == LITRYN_OK);
                if (cell.start == start && cell.length > 3 && !cell.continuation)
                {
                    own = i;
                    mine = cell;
                }
                if (cell.start == start && cell.length > 3 && cell.opening)
                {
                    opening = i;
                    first = cell;
                }
                if (start && cell.start + cell.length == start && !cell.continuation &&
                    cell.length == 1)
                {
                    lead_end = 2 * i + 1;
                }
            }
            CHECK(own != SIZE_MAX && opening != SIZE_MAX && mine.line >= first.line + 2 &&
                  (!start || lead_end != SIZE_MAX));
            const size_t end = start + mine.length;
            for (size_t i = 0; i < geometry.count; ++i)
            {
                litryn_native_edit_cell cell;
                CHECK(litryn_native_edit_read_cell(v, i, &cell) == LITRYN_OK);
                tail = cell.start == end && cell.length == 1 ? 2 * i : tail;
            }
            CHECK(tail != SIZE_MAX);
            size_t continued = 0;
            CHECK(continuations_answer(v, start, mine.length, &continued) &&
                  continued == mine.line - first.line);
            litryn_native_edit_hit hit;
            CHECK(litryn_native_edit_move(v, geometry.identity, 2 * own + 1,
                                          LITRYN_NATIVE_EDIT_LEFT, 0, &hit) == LITRYN_OK &&
                  hit.outcome == LITRYN_NATIVE_EDIT_CARET && hit.stop.id == 2 * opening);
            CHECK(litryn_native_edit_move(v, geometry.identity, 2 * opening,
                                          LITRYN_NATIVE_EDIT_RIGHT, 0, &hit) == LITRYN_OK &&
                  hit.outcome == LITRYN_NATIVE_EDIT_CARET && hit.stop.logical == end);
            /* From the text after it, past its end to its start, lines up. */
            CHECK(litryn_native_edit_move(v, geometry.identity, tail, LITRYN_NATIVE_EDIT_LEFT, 0,
                                          &hit) == LITRYN_OK &&
                  hit.outcome == LITRYN_NATIVE_EDIT_CARET && hit.stop.logical == start &&
                  hit.stop.line == first.line);
            if (lead_end != SIZE_MAX)
            {
                CHECK(litryn_native_edit_move(v, geometry.identity, lead_end,
                                              LITRYN_NATIVE_EDIT_RIGHT, 0, &hit) == LITRYN_OK &&
                      hit.outcome == LITRYN_NATIVE_EDIT_CARET && hit.stop.logical == end);
            }
            CHECK(litryn_native_edit_line_edge(v, geometry.identity,
                                               lead_end != SIZE_MAX ? lead_end : 2 * opening, false,
                                               &hit) == LITRYN_OK &&
                  hit.outcome == LITRYN_NATIVE_EDIT_CARET && hit.stop.logical == 0 &&
                  hit.stop.line == first.line);
            /* Home on the line it ends on: no stop stands at that line's start, so its end. */
            CHECK(litryn_native_edit_line_edge(v, geometry.identity, tail, false, &hit) ==
                      LITRYN_OK &&
                  hit.outcome == LITRYN_NATIVE_EDIT_CARET && hit.stop.logical == end &&
                  hit.stop.line == mine.line);
            litryn_native_edit_destroy(decoded_edit);
            litryn_native_inspection_destroy(decoded);
            litryn_vector_destroy(&packet);
            CHECK(!packed.live_count);
        }
        CHECK(type_at(session, start, 0, "Z", sequence++));
        {
            char expected[512];
            snprintf(expected, sizeof(expected), "%s", source);
            char *at = strstr(expected, "\\(");
            memmove(at + 1, at, strlen(at) + 1);
            *at = 'Z';
            CHECK(bytes_are(session, expected));
        }
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        {
            litryn_editor_command undo = {.sequence = sequence++,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_UNDO};
            litryn_editor_receipt done;
            CHECK(litryn_editor_session_execute(session, &undo, &done) == LITRYN_OK &&
                  done.status == LITRYN_OK && bytes_are(session, source));
        }
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        /* Undo leaves the caret where the typing began, before the formula (EDITING "Undo and
         * Redo"): no side of the formula's inside is a stop it could take. */
        {
            litryn_live_edit_target left;
            litryn_live_snapshot snap;
            litryn_native_edit_view view;
            litryn_native_edit_stop stop;
            CHECK(relocated_caret(session, &left) &&
                  litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
                  litryn_native_edit_get(snap.interaction, &view) == LITRYN_OK &&
                  litryn_native_edit_stop_get(snap.interaction, view.identity, left.anchor,
                                              &stop) == LITRYN_OK &&
                  stop.logical == start);
        }
        bool committed = false;
        CHECK(caret_delete(session, start, false, 0, true, sequence++, &committed) && committed);
        /* The spaces beside it stay, as with Backspace after it. */
        CHECK(bytes_are(session,
                        start ? SS_HEAD "Lead \\space()tail.}\n" : SS_HEAD "\\space()tail.}\n"));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    session_native = saved;
    litryn_vector_destroy(&stix);
#undef SS_HEAD
#undef SS_TERMS
    puts("PASS a broken formula's start stop stands where it starts: opening a paragraph and over "
         "three lines, Left from its end, Right from before it, Home, typing and Delete at its "
         "start, equal to cold");
    return true;
}

/* Inline maths' medium and thick spaces stretch and shrink in a justified line as TeX's do
 * (LANGUAGE "Maths"): under both composers, with plans reused and without, the session equals a
 * cold compose and the complete search, before and after Source edits that change the maths, its
 * spaces, the words before it, the measure and the alignment, and typing beside it. */
static bool justified_maths_editing(void)
{
#define JM_MATHS "\\((a + b + c + d + e)^2 = a^2 + b^2 + c^2 + d^2 + e^2 + 2ab + 2ac + 2ad\\)"
    litryn_vector stix;
    CHECK(read_fixture(LITRYN_TEST_ROOT "/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf",
                       &stix));
    const litryn_live_native_policy saved = session_native;
    session_native.math_font = (litryn_font_resource){.bytes = stix.data, .length = stix.length};
    static const char *const composers[] = {"paragraph", "line"};
    for (unsigned run = 0; run < 6; ++run)
    {
        char source[1024];
        snprintf(source, sizeof(source),
                 "\\style(body, align: justify, composer: %s)\n\\document(style: body)\n"
                 "\\paginate(s,width:3in,height:4in,margin:0.25in){The expansion is " JM_MATHS
                 " and so on, with \\(x \\le y\\) and \\(y \\; z\\) beside it.}\n",
                 composers[run < 4 ? run / 2 : run - 4]);
        test_allocator_state memory = {0};
        litryn_live_native_policy native = session_native;
        native.reuse_plans = run >= 4 || (run & 1u) != 0;
        if (run >= 4)
        {
            /* As the editor's worker runs: sections, glyph runs and publication reuse verified. */
            native.update_sections = native.glyph_runs = true;
            native.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
            native.retention_allocator = litryn_allocator_system();
            native.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
        }
        litryn_live_policy policy = session_policy();
        policy.native = &native;
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2093 + run,
                                                      &policy, source, strlen(source), NULL, 0,
                                                      NULL, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report) &&
              equals_reference(session, &report));
        size_t sequence = 1;
        CHECK(type_at(session, 4, 0, "whole ", sequence++));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report) &&
              equals_reference(session, &report));

        static const struct
        {
            const char *from, *to;
        } edits[] = {{"+ 2ad", "+ 2ad + 2ae + 2bc"},
                     {"e^2 +", "e^2 \\; +"},
                     {"(a + b + c + d + e)^2 =", "{(a + b + c + d + e)^2} ="},
                     {"width:3in", "width:2.5in"},
                     {"align: justify", "align: start"},
                     {"align: start", "align: justify"},
                     {"The whole expansion is ", ""}};

        for (size_t i = 0; i < sizeof(edits) / sizeof(edits[0]); ++i)
        {
            size_t length = 0;
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            const char *found = strstr(bytes, edits[i].from);
            CHECK(found);
            const size_t at = (size_t)(found - bytes);
            const litryn_editor_source_change change = {at, at + strlen(edits[i].from), edits[i].to,
                                                        strlen(edits[i].to)};
            litryn_editor_command edit = {.sequence = sequence++,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                          .changes = &change,
                                          .count = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &edit, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report) &&
                  equals_reference(session, &report));
        }
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    session_native = saved;
    litryn_vector_destroy(&stix);
#undef JM_MATHS
    puts("PASS justified inline maths stretches and shrinks its spaces: both composers, edits "
         "equal cold and the complete search");
    return true;
}

/* A paragraph holding an inline object, maths and a tab is searched again from before an edit and
 * meets its last search after it, as one of text alone (PARAGRAPH_OPTIMIZATION "Resumed search"):
 * typing after them, before them and in a word between them, and changing the object's width (its
 * artwork's, outside the paragraph), the maths and the tab's stops, compose as a cold session does,
 * with the kept search verified (`verify`: every state equal to a search from the paragraph's
 * start); unverified, typing at the paragraph's end and start scores under 60% of the edges the
 * opening's search scored. The two take about the same time: as two cases, shards take one each. */
static bool boxes_resume_search(bool verify)
{
    static const char *const words[] = {"harbour",        "nets",  "at",    "quiet",
                                        "responsibility", "gulls", "a",     "of",
                                        "interpretation", "boats", "early", "light"};
    char source[4096];
    size_t n =
        (size_t)snprintf(source, sizeof(source), "%s",
                         "\\style(b, align: justify, tab-stops: [1in])\n\\document(style: b)\n"
                         "\\artwork(mark){\\rectangle(x:0in,y:0in,width:0.25in,height:0.25in)}\n"
                         "\\paginate(s,width:4in,height:11in,margin:0.5in){");
    for (size_t i = 0; i < 260; ++i)
    {
        const char *box = i == 60    ? " \\mark()"
                          : i == 120 ? " \\(a^2 + b^2 = c^2\\)"
                          : i == 180 ? "\\tab()"
                                     : "";
        n += (size_t)snprintf(source + n, sizeof(source) - n, "%s%s%s", i ? " " : "",
                              words[(i * 7 + i / 3) % 12], box);
    }
    n += (size_t)snprintf(source + n, sizeof(source) - n, "%s", ".}\n");
    CHECK(n < sizeof(source));
    litryn_vector stix;
    CHECK(read_fixture(LITRYN_TEST_ROOT "/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf",
                       &stix));
    const litryn_live_native_policy saved = session_native;
    session_native.math_font = (litryn_font_resource){.bytes = stix.data, .length = stix.length};
    session_native.reuse_plans = true;

    /* Each edit: at the first occurrence of its anchor (after a leading brace) it removes `remove`
     * bytes and writes `text`. */
    static const struct
    {
        const char *anchor;
        size_t remove;
        const char *text;
    } edits[] = {{".}", 0, "x"},
                 {".}", 0, "y"},
                 {"{harbour", 1, "x"},
                 {"\\(a^2", 0, "lit "},
                 {"0.25in,height:0.25in)}", 6, "0.4in"},
                 {"c^2\\)", 1, "3"},
                 {"1in]", 1, "2"}};

    size_t edges[sizeof(edits) / sizeof(*edits) + 1] = {0};
    session_native.verify_pages = verify;
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2170 + verify,
                                                  &policy, source, n, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK &&
          equals_cold(session, &report));
    edges[0] = report.optimizer_edges;
    for (size_t e = 0; e < sizeof(edits) / sizeof(*edits); ++e)
    {
        size_t length = 0;
        const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
        const char *found = strstr(bytes, edits[e].anchor);
        CHECK(found);
        const size_t at = (size_t)(found - bytes) + (edits[e].anchor[0] == '{');
        const litryn_editor_source_change change = {at, at + edits[e].remove, edits[e].text,
                                                    strlen(edits[e].text)};
        litryn_editor_command c = {.sequence = e + 1,
                                   .revision = litryn_editor_session_state(session).revision,
                                   .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                   .changes = &change,
                                   .count = 1};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK &&
              equals_cold(session, &report));
        edges[e + 1] = report.optimizer_edges;
    }
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count && !memory.metadata_error);
    session_native = saved;
    litryn_vector_destroy(&stix);
    if (verify)
    {
        puts("PASS a paragraph with an inline object, maths and a tab resumes its search after "
             "edits, every kept state verified, equal to cold");
        return true;
    }
    /* Typing at the end and at the start resumes: checkpoints stand every 16 lines unless a
     * frontier would cost more than 1,024 bytes a line, and this paragraph's does not, so a letter
     * at its end searches its last lines again. A word before the maths and the tab resumes the
     * window search each failing tolerance pass ends in, its attempt with retirement searching to
     * the tab's line again. */
    CHECK(5 * edges[2] < 3 * edges[0] && 5 * edges[3] < 3 * edges[0] && edges[4] < edges[0]);
    printf("PASS a paragraph with an inline object, maths and a tab resumes its search after "
           "edits, equal to cold: %zu, %zu and %zu edges of %zu\n",
           edges[2], edges[3], edges[4], edges[0]);
    return true;
}

/* Inline maths (LANGUAGE §12) in a session: the release's maths face joins the document's
 * faces, the maths is one object on the page whose stops are its construct's ends, deleting it
 * from beside it removes the whole `\( … \)`, text beside it edits as text, and Source edits
 * inside it recompose as a cold compile does, with plans reused and without. */
static bool maths_editing(void)
{
#define MA_HEAD "\\paginate(s,width:3in,height:3in,margin:0.25in){"
#define MA_MATHS "\\(\\frac{a}{b^2}\\)"
    static const char source[] = MA_HEAD "Lead " MA_MATHS " tail.}\n";
    litryn_vector stix;
    CHECK(read_fixture(LITRYN_TEST_ROOT "/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf",
                       &stix));
    const litryn_live_native_policy saved = session_native;
    session_native.math_font = (litryn_font_resource){.bytes = stix.data, .length = stix.length};
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        test_allocator_state memory = {0};
        litryn_live_native_policy native = session_native;
        native.reuse_plans = reuse != 0;
        litryn_live_policy policy = session_policy();
        policy.native = &native;
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1991 + reuse,
                                                      &policy, source, sizeof(source) - 1, NULL, 0,
                                                      NULL, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        size_t sequence = 1;
#define MA_SETTLED(expected) \
    do \
    { \
        CHECK(bytes_are(session, expected)); \
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK); \
        CHECK(report.phase == LITRYN_LIVE_READY); \
        CHECK(equals_cold(session, &report)); \
    } while (0)
#define MA_UNDO() \
    do \
    { \
        litryn_editor_command undo = {.sequence = sequence++, \
                                      .revision = litryn_editor_session_state(session).revision, \
                                      .kind = LITRYN_EDITOR_UNDO}; \
        litryn_editor_receipt done; \
        CHECK(litryn_editor_session_execute(session, &undo, &done) == LITRYN_OK && \
              done.status == LITRYN_OK); \
        MA_SETTLED(source); \
    } while (0)
        /* "Lead " 0-4, the maths 5-7 (one U+FFFC), " tail." 8-13. A key takes it alone, a deleted
         * selection of it one of the spaces beside it too. */
        bool committed = false;
        CHECK(delete_adjacent(session, 8, true, false, 5, false, sequence++));
        MA_SETTLED(MA_HEAD "Lead \\space()tail.}\n");
        MA_UNDO();
        CHECK(range_edit(session, 5, false, 8, true, "", false, sequence++, &committed) &&
              committed);
        MA_SETTLED(MA_HEAD "Lead tail.}\n");
        MA_UNDO();
        CHECK(type_at(session, 8, 0, "Y", sequence++));
        MA_SETTLED(MA_HEAD "Lead " MA_MATHS "Y tail.}\n");
        MA_UNDO();
        CHECK(range_edit(session, 9, false, 11, false, "", false, sequence++, &committed) &&
              committed);
        MA_SETTLED(MA_HEAD "Lead " MA_MATHS " il.}\n");
        MA_UNDO();
        /* Typing over a selection holding it replaces it with the rest (EDITING "The general
         * edit"). */
        CHECK(range_edit(session, 2, false, 10, false, "Z", false, sequence++, &committed) &&
              committed);
        MA_SETTLED(MA_HEAD "LeZail.}\n");
        MA_UNDO();
        /* A composition change over its paragraph: the maths is an atom of its flow (as Enter
         * reads it), the paragraph's scope written round all of it, equal to cold. */
        {
            litryn_live_edit_target a, b;
            CHECK(stop_target(session, 0, false, &a) && stop_target(session, 4, true, &b));
            a.focus = b.anchor;
            const litryn_editor_command c = {.sequence = sequence++,
                                             .revision =
                                                 litryn_editor_session_state(session).revision,
                                             .kind = LITRYN_EDITOR_PARAGRAPH_COMPOSITION,
                                             .target = a,
                                             .format_visual = true,
                                             .composition_field = LITRYN_COMPOSITION_HYPHENATION,
                                             .composition_amount = 0};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            size_t length = 0;
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            CHECK(strstr(bytes, "hyphenate: false){Lead " MA_MATHS " tail.}"));
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            MA_UNDO();
        }

        /* Source edits inside the notation: a taller fraction, a radical, a sum. */
        static const struct
        {
            const char *from, *to;
        } edits[] = {{"b^2", "b^{2^n}"},
                     {"\\frac{a}", "\\sqrt{\\frac{a}{c}} + \\frac{a}"},
                     {"\\(", "\\(\\sum_{i=1}^n x_i = "}};

        for (size_t i = 0; i < sizeof(edits) / sizeof(edits[0]); ++i)
        {
            size_t length = 0;
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            const char *found = strstr(bytes, edits[i].from);
            CHECK(found);
            const size_t at = (size_t)(found - bytes);
            const litryn_editor_source_change change = {at, at + strlen(edits[i].from), edits[i].to,
                                                        strlen(edits[i].to)};
            litryn_editor_command edit = {.sequence = sequence++,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                          .changes = &change,
                                          .count = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &edit, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        }

        /* `math-font` (LANGUAGE §6): a style naming the release's face, equal to cold; Tinos,
         * with no MATH table, a problem at the maths (3154); back again, equal to cold. */
        static const struct
        {
            const char *from, *to;
            bool refused;
        } faces[] = {{"\\paginate",
                      "\\style(m,math-font:\"STIX Two Math\")\n\\document(style:m)\n\\paginate",
                      false},
                     {"\"STIX Two Math\"", "\"Tinos\"", true},
                     {"\"Tinos\"", "\"STIX Two Math\"", false}};

        for (size_t i = 0; i < sizeof(faces) / sizeof(faces[0]); ++i)
        {
            size_t length = 0;
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            const char *found = strstr(bytes, faces[i].from);
            CHECK(found);
            const size_t at = (size_t)(found - bytes);
            const litryn_editor_source_change change = {at, at + strlen(faces[i].from), faces[i].to,
                                                        strlen(faces[i].to)};
            litryn_editor_command edit = {.sequence = sequence++,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                          .changes = &change,
                                          .count = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &edit, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK);
            if (!faces[i].refused)
            {
                CHECK(report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
                continue;
            }
            bytes = (const char *)litryn_editor_session_bytes(session, &length);
            const size_t maths = (size_t)(strstr(bytes, "\\(") - bytes);
            litryn_editor_problem problems[8];
            const size_t n = litryn_editor_session_problems_from(session, &report, 0, problems, 8);
            bool located = false;
            for (size_t k = 0; k < n; ++k)
            {
                located |= problems[k].code == 3154 && problems[k].from == maths;
            }
            CHECK(located);
        }
        /* An unknown name inside the maths is a problem at its bytes (3150). */
        {
            size_t length = 0;
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            const size_t at = (size_t)(strstr(bytes, "\\sum") - bytes);
            const litryn_editor_source_change change = {at, at + 4, "\\summ", 5};
            litryn_editor_command edit = {.sequence = sequence++,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                          .changes = &change,
                                          .count = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &edit, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK);
            litryn_editor_problem problems[8];
            const size_t n = litryn_editor_session_problems_from(session, &report, 0, problems, 8);
            bool located = false;
            for (size_t k = 0; k < n; ++k)
            {
                located |=
                    problems[k].code == 3150 && problems[k].from == at && problems[k].to == at + 5;
            }
            CHECK(located);
        }
#undef MA_UNDO
#undef MA_SETTLED
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }

    /* Inline maths in a footnote, a table cell, a heading listed by contents and read by a title
     * reference, and a caption; equations in a footnote, a list item and a quote: Source edits
     * inside each notation and beside it, with plans kept and without, each equal to a cold
     * compile. */
    typedef struct
    {
        const char *from, *to;
    } site_edit;

    static const char sites[] = MA_HEAD "Lead\\footnote{Note \\(\\frac{a}{b}\\) end.} text.\n\n"
                                        "\\table{\\row{Cell | \\(x^2\\) here}}\n\nAfter.}\n";
    static const site_edit site_edits[] = {
        {"{b}", "{b^2}"}, {"x^2", "\\sqrt{x^2 + 1}"}, {") here", ") there"}, {") end", ") ends"}};
    static const char titles[] =
        "\\document(decorations: (rest: [head]))\n"
        "\\artwork(head){\\frame(h, x: 0.5in, y: 0.05in, width: 2in, height: 0.2in)"
        "{\\ref(\\heading(level: 1), show: title)}}\n" MA_HEAD
        "\\contents(depth: 1)\n\n\\heading(h, level: 1){On \\(\\pi r^2\\) discs}\n\n"
        "See \\ref(h, show: title).\n\n\\table{\\row{a}\\caption{Of \\(x_i\\)}}}\n";
    static const site_edit title_edits[] = {
        {"r^2", "r^3"}, {") discs", ") rings"}, {"x_i", "y_{ij}"}, {"On ", "Of "}};
    static const char blocks[] =
        MA_HEAD "Lead\\footnote{Note \\equation{a = b} end.} text.\n\n"
                "\\list{\\item{One \\equation(e, numbering: arabic){c = d} two}}\n\n"
                "\\quote{Q \\equation{e^2} after \\ref(e).}}\n";
    static const site_edit block_edits[] = {{"a = b", "a = \\frac{1}{b}"},
                                            {"c = d", "c = d^2"},
                                            {" two", " three"},
                                            {"e^2", "e^3"},
                                            {" end", " ends"}};

    static const struct
    {
        const char *source;
        const site_edit *edits;
        size_t count;
    } documents[] = {{sites, site_edits, sizeof(site_edits) / sizeof(site_edits[0])},
                     {titles, title_edits, sizeof(title_edits) / sizeof(title_edits[0])},
                     {blocks, block_edits, sizeof(block_edits) / sizeof(block_edits[0])}};

    for (unsigned run = 0; run < 2 * sizeof(documents) / sizeof(documents[0]); ++run)
    {
        const unsigned reuse = run % 2;
        const char *text = documents[run / 2].source;
        test_allocator_state memory = {0};
        litryn_live_native_policy native = session_native;
        native.reuse_plans = reuse != 0;
        litryn_live_policy policy = session_policy();
        policy.native = &native;
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1997 + run,
                                                      &policy, text, strlen(text), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        if (text == titles)
        {
            /* The contents entry "On U+FFFC discs" (bytes 0 to 11) is generated: no caret stop
             * at its maths or anywhere in it, so no page edit reaches source at its offsets. */
            litryn_live_snapshot snap;
            litryn_native_edit_view geometry;
            CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
                  litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
            size_t stops = 0;
            for (size_t i = 0; i < geometry.count * 2; ++i)
            {
                litryn_native_edit_stop stop;
                if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) ==
                    LITRYN_OK)
                {
                    ++stops;
                    CHECK(stop.logical >= 12);
                }
            }
            CHECK(stops);
            /* The outline reads the heading's title as its TeX, no mark byte. */
            litryn_vector json = {0};
            CHECK(litryn_editor_session_outline(session,
                                                litryn_editor_session_state(session).revision,
                                                1048576, &json) == LITRYN_OK);
            CHECK(litryn_vector_append(&json, "", 1) == LITRYN_OK);
            CHECK(strstr(json.data, "\"title\":\"On \\\\pi r^2 discs\"") &&
                  !strstr(json.data, "\\u0001") && !strstr(json.data, "\\u0002"));
            litryn_vector_destroy(&json);
        }
        size_t sequence = 1;
        for (size_t i = 0; i < documents[run / 2].count; ++i)
        {
            const site_edit *e = &documents[run / 2].edits[i];
            size_t length = 0;
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            const char *found = strstr(bytes, e->from);
            CHECK(found);
            const size_t at = (size_t)(found - bytes);
            const litryn_editor_source_change change = {at, at + strlen(e->from), e->to,
                                                        strlen(e->to)};
            litryn_editor_command edit = {.sequence = sequence++,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                          .changes = &change,
                                          .count = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &edit, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        }
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    /* An \\equation: numbered, aligned lines; Source edits inside it and typing after it. */
    {
        static const char equation[] =
            MA_HEAD "Before \\(x\\)\n\\equation(e, numbering: arabic){a &= b \\\\ c &= d}\n"
                    "after \\ref(e).}\n";
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1995, &policy,
                                                      equation, sizeof(equation) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));

        static const struct
        {
            const char *from, *to;
        } edits[] = {{"a &= b", "a &= \\frac{b}{2}"},
                     {"c &= d", "c &= d \\\\ e &= f"},
                     {"numbering: arabic", "numbering: roman"},
                     {"after", "and after"}};

        for (size_t i = 0; i < sizeof(edits) / sizeof(edits[0]); ++i)
        {
            size_t length = 0;
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            const char *found = strstr(bytes, edits[i].from);
            CHECK(found);
            const size_t at = (size_t)(found - bytes);
            const litryn_editor_source_change change = {at, at + strlen(edits[i].from), edits[i].to,
                                                        strlen(edits[i].to)};
            litryn_editor_command edit = {.sequence = 1 + i,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                          .changes = &change,
                                          .count = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &edit, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        }
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    /* Page edits beside inline maths in a paragraph that holds an \\equation too, and a document
     * whose only maths is empty, as Insert inline maths writes it. */
    {
        static const char mixed[] = MA_HEAD "Lead \\(x\\) more\n\\equation{a}\ntail.}\n";
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1996, &policy,
                                                      mixed, sizeof(mixed) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        /* "Lead " 0-4, the maths 5-7, " more" 8-12. */
        CHECK(delete_adjacent(session, 8, true, false, 5, false, 1));
        CHECK(bytes_are(session, MA_HEAD "Lead \\space()more\n\\equation{a}\ntail.}\n"));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1997, &policy,
                                                      mixed, sizeof(mixed) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        CHECK(type_at(session, 8, 0, "y", 1));
        CHECK(bytes_are(session, MA_HEAD "Lead \\(x\\)y more\n\\equation{a}\ntail.}\n"));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
        static const char empty[] = MA_HEAD "Lead \\(\\) tail.}\n";
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1998, &policy,
                                                      empty, sizeof(empty) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    /* A title reference whose title holds maths, in an editable paragraph: deleting across it on
     * the page does what it does to the same reference with a plain title, and typing in the
     * heading beside its maths lands in the heading's text; each equal to cold. Display bytes:
     * the contents entry, the heading, then "See " and the generated title before ".". */
    for (unsigned plain = 0; plain < 2; ++plain)
    {
        static const char *const heading[] = {"On \\(\\pi r^2\\) discs", "On pi discs"};
        char text[512];
        snprintf(text, sizeof(text),
                 MA_HEAD
                 "\\contents(depth: 1, page-numbers: false)\n\n\\heading(h, level: 1){%s}\n\n"
                 "See \\ref(h, show: title).}\n",
                 heading[plain]);
        const size_t title = plain ? 11 : 12; /* "On pi discs", "On U+FFFC discs". */
        test_allocator_state memory = {0};
        litryn_live_native_policy native = session_native;
        litryn_live_policy policy = session_policy();
        policy.native = &native;
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2010 + plain,
                                                      &policy, text, strlen(text), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        bool committed = false;
        const size_t see = 2 * title + 4;
        CHECK(range_edit(session, see, true, see + title, false, "", false, 1, &committed));
        size_t length = 0;
        const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
        static bool plain_committed;
        if (plain)
        {
            CHECK(committed == plain_committed);
        }
        plain_committed = committed;
        if (committed)
        {
            CHECK(!strstr(bytes, "\\ref(h") && strstr(bytes, "See.}"));
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            litryn_editor_command undo = {.sequence = 2,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_UNDO};
            litryn_editor_receipt done;
            CHECK(litryn_editor_session_execute(session, &undo, &done) == LITRYN_OK &&
                  done.status == LITRYN_OK);
            CHECK(bytes_are(session, text));
        }
        if (!plain)
        {
            /* After the heading's maths, before " discs". */
            CHECK(type_at(session, title + 6, 0, "Y", 3));
            CHECK(strstr((const char *)litryn_editor_session_bytes(session, &length),
                         "{On \\(\\pi r^2\\)Y discs}"));
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        }
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    session_native = saved;
    litryn_vector_destroy(&stix);
    return true;
#undef MA_MATHS
#undef MA_HEAD
}

/* Inline objects beside a wrap (LANGUAGE §5, §12): maths that breaks across lines and groups
 * taller than the text, in a story going around a shape, placed through the search's index (their
 * lines' widths the objects' advances, their heights the objects' boxes). Words typed before
 * them moving their lines across the shape, undone; the shape's side set to both; a group
 * grown; the maths lengthened; the story composed line by line, then justified: each equal to a
 * cold compile and, at each step's end, to the complete search, as a session's default and with
 * the worker's reuse verified. */
static bool objects_beside_wrap_follow_edits(void)
{
    static const char source[] =
        "\\style(b,leading:15pt)\n"
        "\\artwork(sq){\\rectangle(x:0in,y:0in,width:4mm,height:9mm)}\n"
        "\\page(p,width:4in,height:4in){\n"
        "\\frame(a,x:0.5in,y:0.5in,width:3in,height:3in)\n"
        "\\rectangle(x:1.6in,y:1in,width:0.8in,height:1in,fill:(r:200,g:180,b:150),wrap:bounds)\n}"
        "\n"
        "\\story(s,through:[a]){Squaring a sum gives \\((a + b + c)^2 = a^2 + b^2 + c^2 + 2ab + "
        "2ac + 2bc\\) by the rule, and a beacon \\group(width:4mm,height:9mm,alt:\"b\"){\\sq} "
        "stands taller than its line beside the shape.\n\nAnother paragraph \\(x_{i}^2 + y_{i}^2 "
        "= r^2\\) of words with a can \\group(width:3mm,height:3mm,alt:\"c\"){\\sq} to fill the "
        "lines beside the shape and below it.}\n";
    litryn_vector stix;
    CHECK(read_fixture(LITRYN_TEST_ROOT "/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf",
                       &stix));
    const litryn_live_native_policy saved = session_native;
    session_native.math_font = (litryn_font_resource){.bytes = stix.data, .length = stix.length};
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    for (int mode = 0; mode < 2; ++mode)
    {
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        if (mode)
        {
            policy.native = &worker;
        }
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1997, &policy,
                                                      source, sizeof(source) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report) &&
              equals_reference(session, &report));
        for (size_t k = 0; k < 3; ++k)
        {
            CHECK(type_at(session, 0, 0, "Words typed before it ", 3 + k));
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        }
        CHECK(equals_reference(session, &report));
        for (size_t k = 0; k < 3; ++k)
        {
            litryn_editor_command undo = {.sequence = 10 + k,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_UNDO};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        }
        CHECK(
            table_source_edit(session, "wrap:bounds)", "wrap:bounds,wrap-side:both)", 20, &report));
        CHECK(equals_reference(session, &report));
        CHECK(table_source_edit(session, "width:4mm,height:9mm,alt", "width:6mm,height:14mm,alt",
                                21, &report));
        CHECK(table_source_edit(session, "2ac + 2bc\\)", "2ac + 2bc + d^2 + e^2 + f^2\\)", 22,
                                &report));
        CHECK(equals_reference(session, &report));
        CHECK(table_source_edit(session, "leading:15pt)", "leading:15pt,composer:line)", 23,
                                &report));
        CHECK(equals_reference(session, &report));
        CHECK(table_source_edit(session, "composer:line)", "composer:line,align:justify)", 24,
                                &report));
        CHECK(equals_reference(session, &report));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    session_native = saved;
    litryn_vector_destroy(&stix);
    puts("PASS inline maths and groups beside a wrap follow edits, its sides, their sizes and the "
         "line composer, equal to cold and to the complete search");
    return true;
}

static bool session_cases(case_selection *selection)
{
    bool passed = true;
    SESSION_CASE(broken_maths_editing());
    SESSION_CASE(broken_maths_start_stop());
    SESSION_CASE(maths_face_on_first_use());
    SESSION_CASE(justified_maths_editing());
    SESSION_CASE(boxes_resume_search(false));
    SESSION_CASE(boxes_resume_search(true));
    SESSION_CASE(maths_beside_wraps_and_columns());
    SESSION_CASE(objects_beside_wrap_follow_edits());
    SESSION_CASE(maths_editing());
    return passed;
}

#undef SESSION_CASE

int main(int argc, char **argv)
{
    test_allocator_state fonts = {0};
    if (!session_fonts(&fonts))
        return 1;
    if (argc == 2 && !strcmp(argv[1], "--maths"))
    {
        return maths_editing() && broken_maths_editing() && broken_maths_start_stop() &&
                       maths_face_on_first_use() && justified_maths_editing() &&
                       boxes_resume_search(false) && boxes_resume_search(true) &&
                       maths_beside_wraps_and_columns() && objects_beside_wrap_follow_edits()
                   ? 0
                   : 1;
    }
    return run_case_lists(argc, argv, session_cases, NULL, &fonts);
}
