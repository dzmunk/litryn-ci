/* Frames, wraps and paths: wrap around objects and outlines, frame shapes and text on a path. */
#include "test_editor_session.h"

/* A frame holding its own text needs no id (LANGUAGE §5): it is typed into like any story, and
 * after another such frame is written before it, each still takes its own text. */
static bool unnamed_frame_typing(void)
{
#define PAGE_OPEN "\\page(p,width:3in,height:3in){\n"
#define SECOND "  \\frame(x:0in,y:1.5in,width:2in,height:1in){T%swo}\n"
#define FIRST "  \\frame(x:0in,y:0in,width:2in,height:1in){O%sne}\n"
    static const char source[] = PAGE_OPEN "  \\frame(x:0in,y:0in,width:2in,height:1in){One}\n}\n";
    static const char before[] = "  \\frame(x:0in,y:1.5in,width:2in,height:1in){Two}\n";
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1936, &policy,
                                                  source, sizeof(source) - 1, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    CHECK(type_at(session, 1, 0, "X", 1));
    CHECK(bytes_are(session, PAGE_OPEN "  \\frame(x:0in,y:0in,width:2in,height:1in){OXne}\n}\n"));
    const size_t at = sizeof(PAGE_OPEN) - 1;
    const litryn_editor_source_change change = {at, at, before, sizeof(before) - 1};
    litryn_editor_command edit = {.sequence = 2,
                                  .revision = litryn_editor_session_state(session).revision,
                                  .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                  .changes = &change,
                                  .count = 1};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &edit, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    /* Whichever story's stops come first, each frame's text takes exactly the letter typed in it.
     */
    CHECK(type_at(session, 1, 0, "Y", 3));
    CHECK(type_at(session, 1, 1, "Z", 4));
    char expected[2][512];
    snprintf(expected[0], sizeof(expected[0]), PAGE_OPEN SECOND FIRST "}\n", "Y", "ZX");
    snprintf(expected[1], sizeof(expected[1]), PAGE_OPEN SECOND FIRST "}\n", "Z", "YX");
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
    const bool one = length == strlen(expected[0]) && !memcmp(bytes, expected[0], length);
    const bool other = length == strlen(expected[1]) && !memcmp(bytes, expected[1], length);
    if (!one && !other)
    {
        fprintf(stderr, "typed into: %.*s\n", (int)length, (const char *)bytes);
    }
    CHECK(one || other);
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
#undef PAGE_OPEN
#undef SECOND
#undef FIRST
    puts("PASS a frame holding its own text without an id is typed into as its own story");
    return true;
}

/* A letter typed into a header or into a frame's text and taken back before either was published
 * leaves the bytes as they were and may leave other nodes: what the next publications say of that
 * text, its problems too, is what a new session says. */
static bool typed_and_taken_back(bool verify)
{
    static const struct
    {
        const char *source, *before;
    } rows[] = {
        {"\\document(header:{\\ref(nowhere)})\n"
         "\\paginate(s,width:4in,height:4in,margin:1in){Behind.}\n",
         "header:{"},
        {"\\page(p,width:4in,height:4in){\n"
         "\\frame(f,x:0in,y:0in,width:3in,height:1in){\\ref(nowhere)}\n"
         "\\frame(g,x:0in,y:2in,width:3in,height:1in){Behind.}}\n",
         "height:1in){"},
        {"\\page(p,width:4in,height:4in){\n"
         "\\frame(f,x:0in,y:0in,width:3in,height:1in){\\image(\"a.png\",height:9pt)}\n"
         "\\frame(g,x:0in,y:2in,width:3in,height:1in){Behind.}}\n",
         "height:1in){"},
    };

    const litryn_live_native_policy own = session_native;
    session_keeps(); /* An edit is composed from what the last publication kept. */
    session_native.verify_pages = verify;
    for (size_t k = 0; k < sizeof(rows) / sizeof(rows[0]); ++k)
    {
        test_allocator_state memory = {0};
        const litryn_live_policy policy = session_policy();
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1937, &policy,
                                                      rows[k].source, strlen(rows[k].source), NULL,
                                                      0, NULL, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        const size_t at = (size_t)(strstr(rows[k].source, rows[k].before) - rows[k].source) +
                          strlen(rows[k].before);
        for (size_t taken = 0; taken < 2; ++taken)
        {
            const litryn_editor_source_change change = {at, at + taken, "x", 1 - taken};
            const litryn_editor_command c = {.sequence = 1 + taken,
                                             .revision =
                                                 litryn_editor_session_state(session).revision,
                                             .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                             .changes = &change,
                                             .count = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
        }
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        CHECK(bytes_are(session, rows[k].source) && equals_cold(session, &report));
        CHECK(replace_in(session, "Behind", "Below", 3, &report));
        CHECK(equals_cold(session, &report));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    session_native = own;
    return true;
}

/* One action on the page's tree, or an Undo without one: committed, and composed equal to cold. */
static bool tree_command(litryn_editor_session *session, litryn_publishing_tree_request *action,
                         size_t sequence, litryn_live_report *report)
{
    litryn_editor_command c = {.sequence = sequence,
                               .revision = litryn_editor_session_state(session).revision,
                               .kind = action ? LITRYN_EDITOR_PAGE_TREE : LITRYN_EDITOR_UNDO,
                               .tree = action};
    litryn_editor_receipt receipt;
    const litryn_result done = litryn_editor_session_execute(session, &c, &receipt);
    if (done != LITRYN_OK || receipt.status != LITRYN_OK || !receipt.update.committed)
    {
        fprintf(stderr, "%s on %s: %d, status %d, refusal %d\n",
                action && action->name ? action->name : "", action ? *action->ids : "Undo",
                (int)done, (int)receipt.status, (int)receipt.tree_refusal);
        return false;
    }
    CHECK(litryn_editor_session_prepare(session, report) == LITRYN_OK &&
          report->status == LITRYN_OK && report->phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, report));
    return true;
}

/* One field of page-tree node `key` as its options spell it, set as Properties sets it: one Undo
 * step. */
static bool field_command(litryn_editor_session *session, const char *key,
                          litryn_publishing_tree_field field, const char *value, size_t sequence,
                          litryn_live_report *report)
{
    litryn_publishing_tree_request set = {.action = LITRYN_PUBLISHING_TREE_SET,
                                          .ids = &key,
                                          .count = 1,
                                          .field = field,
                                          .name = value};
    return tree_command(session, &set, sequence, report);
}

/* Automatic size from Properties: a size the text gives is written by no option, one it no longer
 * gives as it stands, in whole steps of the frame's unit that hold the text, and the edge the frame
 * doesn't grow from stays. */
static bool automatic_sizes(void)
{
    static const char source[] =
        "\\page(p,width:200mm,height:200mm){\n  \\frame(a,x:20mm,y:30mm,width:60mm,height:40mm)"
        "{A short text.}\n}\n";

    static const struct
    {
        litryn_publishing_tree_field field;
        const char *value, *written;
    } steps[] = {
        {LITRYN_PUBLISHING_TREE_FIELD_AUTO_SIZE, "height", "a,x:20mm,y:30mm,width:60mm)"},
        {LITRYN_PUBLISHING_TREE_FIELD_GROW, "up", "a,x:20mm,y:35mm,width:60mm,grow:up)"},
        {LITRYN_PUBLISHING_TREE_FIELD_AUTO_SIZE, "both", "a,x:20mm,y:35mm,grow:up)"},
        {LITRYN_PUBLISHING_TREE_FIELD_AUTO_SIZE, "width", "a,x:20mm,y:30mm,height:5.5mm)"},
        {LITRYN_PUBLISHING_TREE_FIELD_AUTO_SIZE, "none",
         "a,x:20mm,y:30mm,width:21mm,height:5.5mm)"},
        {LITRYN_PUBLISHING_TREE_FIELD_AUTO_SIZE, "both", "a,x:20mm,y:30mm)"},
    };

    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1996, &policy,
                                                  source, strlen(source), NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    bool same = true;
    for (size_t k = 0; k < sizeof(steps) / sizeof(*steps); ++k)
    {
        CHECK(field_command(session, "a", steps[k].field, steps[k].value, k + 1, &report));
        size_t length = 0;
        const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
        if (!strstr(bytes, steps[k].written))
        {
            fprintf(stderr, "automatic size, step %zu: %s\n", k, bytes);
            same = false;
        }
    }
    CHECK(same);
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    puts("PASS automatic sizes: taken from the text, written again as they stand, grown upwards");
    return true;
}

/* A line between two objects from the page's tools: its ends tied, its way and its label set, its
 * box moved under it, each one Undo step back to the source it was made from. */
static bool lines_between_objects(void)
{
    static const char source[] = "\\page(p,width:200mm,height:200mm){\n"
                                 "  \\rectangle(a,x:20mm,y:20mm,width:30mm,height:10mm)\n"
                                 "  \\rectangle(b,x:80mm,y:60mm,width:30mm,height:10mm)\n"
                                 "  \\line(x:10mm,y:100mm,to:(x:20mm,y:0mm))\n}\n";

    static const struct
    {
        litryn_publishing_tree_field field;
        const char *value, *written;
    } steps[] = {
        {LITRYN_PUBLISHING_TREE_FIELD_ROUTE, "elbow", "\\line(from:a.right,to:b,route:elbow)\n"},
        {LITRYN_PUBLISHING_TREE_FIELD_TURN_AT, "8mm",
         "\\line(from:a.right,to:b,route:elbow,turn-at:8mm)\n"},
        {LITRYN_PUBLISHING_TREE_FIELD_LABEL, "label",
         "\\line(from:a.right,to:b,route:elbow,turn-at:8mm){}\n"},
        {LITRYN_PUBLISHING_TREE_FIELD_LABEL_AT, "20%",
         "\\line(from:a.right,to:b,route:elbow,turn-at:8mm,label-at:20%){}\n"},
    };

    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1997, &policy,
                                                  source, strlen(source), NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    const char *line = "#2";
    litryn_publishing_tree_request tie = {.action = LITRYN_PUBLISHING_TREE_TIE,
                                          .ids = &line,
                                          .count = 1,
                                          .specified = 3,
                                          .name = "a.right",
                                          .before = "b"};
    size_t sequence = 0;
    CHECK(tree_command(session, &tie, ++sequence, &report));
    size_t length = 0;
    CHECK(strstr((const char *)litryn_editor_session_bytes(session, &length),
                 "\\line(from:a.right,to:b)\n"));
    for (size_t k = 0; k < sizeof(steps) / sizeof(*steps); ++k)
    {
        CHECK(field_command(session, line, steps[k].field, steps[k].value, ++sequence, &report));
        const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
        if (!strstr(bytes, steps[k].written))
        {
            fprintf(stderr, "a tied line, step %zu: %.*s\n", k, (int)length, bytes);
            return false;
        }
    }
    const char *box = "a";
    litryn_publishing_tree_request moved = {.action = LITRYN_PUBLISHING_TREE_TRANSLATE,
                                            .ids = &box,
                                            .count = 1,
                                            .dx = {.absolute = {1, 1, false}, .em = {0, 1, false}},
                                            .dy = {.absolute = {0, 1, false}, .em = {0, 1, false}}};
    CHECK(tree_command(session, &moved, ++sequence, &report));
    for (size_t k = 0; k < sizeof(steps) / sizeof(*steps) + 2; ++k)
    {
        CHECK(tree_command(session, NULL, ++sequence, &report));
    }
    const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
    CHECK(length == strlen(source) && !memcmp(bytes, source, length));
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    puts("PASS lines between objects: tied, turned, labelled and followed, each one step back");
    return true;
}

#define WRAP LITRYN_PUBLISHING_TREE_FIELD_WRAP
#define WRAP_GAP LITRYN_PUBLISHING_TREE_FIELD_WRAP_GAP
#define WRAP_SIDE LITRYN_PUBLISHING_TREE_FIELD_WRAP_SIDE

/* Text wrap (LANGUAGE §5): a rectangle on a page wraps the story in the frame beside it. Its
 * wrap and gap set from the shape inspector, paragraph breaks typed before the text moving lines
 * across the wrap's top and bottom, the shape moved and its wrap changed in Source, `wrap-ignore`
 * toggled on the frame, its side set to both from the inspector with breaks moving lines across
 * its rows, and the wrap removed: each equal to a cold compile and to the complete search, as a
 * session's default and with the worker's reuse verified. */
static bool text_wrap_follows_edits(void)
{
    static const char source[] =
        "\\style(b,leading:15pt)\n"
        "\\page(p,width:4in,height:4in){\n"
        "\\frame(a,x:0.5in,y:0.5in,width:3in,height:3in)\n"
        "\\rectangle(x:2in,y:1in,width:1.5in,height:0.8in,fill:(r:200,g:180,b:150))\n}\n"
        "\\story(s,through:[a]){One two three four five six seven eight nine ten eleven twelve "
        "thirteen fourteen fifteen sixteen seventeen eighteen nineteen twenty.\n\nAnother "
        "paragraph of words to fill the lines beside the shape and below it, so that the text "
        "returns to the frame's full measure after the wrap.}\n";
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
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1985, &policy,
                                                      source, sizeof(source) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        CHECK(equals_cold(session, &report));
        /* From the shape inspector: a wrap around its box, then a gap. */
        CHECK(field_command(session, "#1", WRAP, "bounds", 1, &report));
        CHECK(field_command(session, "#1", WRAP_GAP, "6pt", 2, &report));
        size_t length = 0;
        const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(strstr(bytes, "b:150),wrap:bounds,wrap-gap:6pt)"));
        CHECK(equals_reference(session, &report));
        for (size_t k = 0; k < 4; ++k)
        {
            litryn_live_edit_target caret;
            CHECK(caret_at(session, 0, &caret));
            litryn_editor_command c = {.sequence = 3 + k,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                       .target = caret,
                                       .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        }
        for (size_t k = 0; k < 4; ++k)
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
        /* Moved and resized in Source; its wrap changed; the frame opting out and back. */
        CHECK(table_source_edit(session, "x:2in,y:1in", "x:0.5in,y:1.5in", 20, &report));
        CHECK(table_source_edit(session, "width:1.5in,height:0.8in", "width:1in,height:1.2in", 21,
                                &report));
        CHECK(field_command(session, "#1", WRAP, "jump", 22, &report));
        CHECK(table_source_edit(session, "\\frame(a,", "\\frame(a,wrap-ignore:true,", 23, &report));
        CHECK(table_source_edit(session, "wrap-ignore:true,", "", 24, &report));
        CHECK(field_command(session, "#1", WRAP, "bounds", 25, &report));
        CHECK(equals_reference(session, &report));
        /* Moved inside the column: its side set to its larger one from the inspector and back to
         * both, the default, then paragraph breaks moving lines across the rows on both its sides
         * and undone. */
        CHECK(table_source_edit(session, "x:0.5in,y:1.5in", "x:1.6in,y:1.5in", 30, &report));
        CHECK(field_command(session, "#1", WRAP_SIDE, "largest", 31, &report));
        bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(strstr(bytes, "wrap:bounds,wrap-gap:6pt,wrap-side:largest"));
        CHECK(equals_reference(session, &report));
        CHECK(field_command(session, "#1", WRAP_SIDE, "both", 32, &report));
        bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(!strstr(bytes, "wrap-side"));
        CHECK(equals_reference(session, &report));
        if (!mode) /* The worker's queries are elsewhere. */
        {
            /* The caret beside it: a point in the left stretch at 2in down, the story's last row;
             * Right along its line into the right stretch, past the shape's right edge at the
             * same top; Up from the left stretch to the row above, near its x, not the stretch
             * beside it or the one before it in reading order; Down from either stretch of the
             * last row nowhere; a point in the right stretch hits its line. */
            litryn_live_snapshot snap;
            litryn_native_edit_view geometry;
            CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
                  litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
            const litryn_i64 one = INT64_C(1) << 32;
            litryn_native_edit_hit left, h;
            /* The story's Text: the target that answers there. */
            size_t text = 0;
            for (; text < 8; ++text)
            {
                if (litryn_native_edit_frame_point(snap.interaction, geometry.identity, text,
                                                   SIZE_MAX, 0, one * 3 / 4, 2 * one,
                                                   &left) == LITRYN_OK &&
                    left.outcome == LITRYN_NATIVE_EDIT_CARET)
                {
                    break;
                }
            }
            CHECK(text < 8 && left.stop.x < one * 3 / 2);
            litryn_native_edit_stop at = left.stop;
            for (size_t steps = 0; at.line == left.stop.line && steps < 200; ++steps)
            {
                CHECK(litryn_native_edit_move(snap.interaction, geometry.identity, at.id,
                                              LITRYN_NATIVE_EDIT_RIGHT, 0, &h) == LITRYN_OK &&
                      h.outcome == LITRYN_NATIVE_EDIT_CARET);
                at = h.stop;
            }
            CHECK(at.line == left.stop.line + 1 && at.top == left.stop.top && at.x > one * 13 / 5);
            CHECK(litryn_native_edit_move(snap.interaction, geometry.identity, left.stop.id,
                                          LITRYN_NATIVE_EDIT_UP, left.stop.x, &h) == LITRYN_OK &&
                  h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.bottom <= left.stop.top &&
                  h.stop.x < one * 3 / 2);
            CHECK(litryn_native_edit_move(snap.interaction, geometry.identity, left.stop.id,
                                          LITRYN_NATIVE_EDIT_DOWN, left.stop.x, &h) == LITRYN_OK &&
                  h.outcome == LITRYN_NATIVE_EDIT_NONE);
            CHECK(litryn_native_edit_move(snap.interaction, geometry.identity, at.id,
                                          LITRYN_NATIVE_EDIT_DOWN, at.x, &h) == LITRYN_OK &&
                  h.outcome == LITRYN_NATIVE_EDIT_NONE);
            CHECK(litryn_native_edit_frame_point(
                      snap.interaction, geometry.identity, text, SIZE_MAX, 0, at.x + one / 16,
                      at.top + (at.bottom - at.top) / 2, &h) == LITRYN_OK &&
                  h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.line == at.line);
        }
        for (size_t k = 0; k < 3; ++k)
        {
            litryn_live_edit_target caret;
            CHECK(caret_at(session, 0, &caret));
            litryn_editor_command c = {.sequence = 33 + k,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                       .target = caret,
                                       .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        }
        CHECK(equals_reference(session, &report));
        for (size_t k = 0; k < 3; ++k)
        {
            litryn_editor_command undo = {.sequence = 36 + k,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_UNDO};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        }
        CHECK(table_source_edit(session, "x:1.6in,y:1.5in", "x:1.4in,y:1.5in", 39, &report));
        CHECK(table_source_edit(session, "x:1.4in,y:1.5in", "x:0.5in,y:1.5in", 40, &report));
        /* Removed with its gap. */
        CHECK(field_command(session, "#1", WRAP, "none", 41, &report));
        bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(!strstr(bytes, "wrap:") && !strstr(bytes, "wrap-gap") &&
              strstr(bytes, "\\rectangle(x:0.5in,y:1.5in,"));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS text wrap follows the shape and the text, equal to cold and to the complete "
         "search");
    return true;
}

/* A rectangle in a moved group and a line wrap the story; the
 * rectangle's wrap set from the shape inspector, the group moved and turned in Source, the line's
 * wrap given a gap, the group given a clip that is then narrowed and moved off the rectangle, and
 * the clipped rectangle's gap set from the inspector; the group's own wrap, gap and side from its
 * inspector; a use of an artwork placed, wrapped from its inspector, moved and resized by its
 * input: each equal to cold, with and without the worker's reuse verified, and to the complete
 * search. */
static bool nested_wrap_follows_edits(void)
{
    static const char source[] =
        "\\style(b,leading:15pt)\n"
        "\\page(p,width:4in,height:4in){\n"
        "\\frame(a,x:0.5in,y:0.5in,width:3in,height:3in)\n"
        "\\group(x:0.5in,y:0.25in){\\rectangle(x:1.5in,y:0.75in,width:1.5in,height:0.8in,"
        "fill:(r:200,g:180,b:150))}\n"
        "\\line(x:0.5in,y:2.5in,to:(x:1in,y:0.4in),wrap:bounds)\n}\n"
        "\\story(s,through:[a]){One two three four five six seven eight nine ten eleven twelve "
        "thirteen fourteen fifteen sixteen seventeen eighteen nineteen twenty.\n\nAnother "
        "paragraph of words to fill the lines beside the shapes and below them, so that the text "
        "returns to the frame's full measure after each wrap.}\n";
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
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1986, &policy,
                                                      source, sizeof(source) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        /* The group's rectangle is node #2 (the group #1). */
        CHECK(field_command(session, "#2", WRAP, "bounds", 1, &report));
        size_t length = 0;
        const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(strstr(bytes, "b:150),wrap:bounds)}"));
        CHECK(equals_reference(session, &report));
        CHECK(table_source_edit(session, "\\group(x:0.5in,y:0.25in)",
                                "\\group(x:0.25in,y:0.75in,rotation:10deg)", 2, &report));
        CHECK(table_source_edit(session, "to:(x:1in,y:0.4in),wrap:bounds",
                                "to:(x:1in,y:0.4in),wrap:bounds,wrap-gap:6pt", 3, &report));
        CHECK(equals_reference(session, &report));
        /* The group clips (LANGUAGE §12): the rectangle wraps what shows of it, its box within
         * the clip's; the clip narrowed, then the rectangle's gap set from the inspector under it,
         * and a clip hiding it all. */
        CHECK(table_source_edit(session, "\\group(x:0.25in,y:0.75in,rotation:10deg)",
                                "\\group(x:0.25in,y:0.75in,rotation:10deg,clip:\\rectangle(x:1.5in,"
                                "y:0.75in,width:1in,height:0.8in))",
                                4, &report));
        CHECK(table_source_edit(session, "width:1in,height:0.8in))", "width:0.6in,height:0.8in))",
                                5, &report));
        CHECK(field_command(session, "#2", WRAP_GAP, "9pt", 6, &report));
        bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(strstr(bytes, "wrap-gap:9pt"));
        CHECK(equals_reference(session, &report));
        CHECK(table_source_edit(session, "clip:\\rectangle(x:1.5in,", "clip:\\rectangle(x:3.5in,",
                                7, &report));
        CHECK(equals_reference(session, &report));

        /* The group's own wrap from its inspector: around what it shows (nothing, its clip
         * moved off), then its clip removed in Source so it shows its rectangle, its gap and side
         * set, the group moved, the wrap jumped, and removed with its gap and side. */
        static const struct
        {
            litryn_publishing_tree_field field;
            const char *value, *written;
        } steps[] = {
            {WRAP, "bounds", "wrap:bounds"},
            {WRAP_GAP, "9pt", "wrap-gap:9pt"},
            {WRAP_SIDE, "right", "wrap-side:right"},
            {WRAP, "jump", "wrap:jump"},
            {WRAP, "none", NULL},
        };

        size_t sequence = 8;
        for (size_t k = 0; k < sizeof(steps) / sizeof(steps[0]); ++k)
        {
            if (k == 1)
            {
                CHECK(table_source_edit(session,
                                        ",clip:\\rectangle(x:3.5in,y:0.75in,width:0.6in,"
                                        "height:0.8in)",
                                        "", sequence++, &report));
            }
            if (k == 3)
            {
                CHECK(table_source_edit(session, "x:0.25in,y:0.75in,rotation:10deg",
                                        "x:0.5in,y:1in,rotation:10deg", sequence++, &report));
            }
            CHECK(
                field_command(session, "#1", steps[k].field, steps[k].value, sequence++, &report));
            bytes = (const char *)litryn_editor_session_bytes(session, &length);
            /* In the group's own options, before its body. */
            const char *options = strstr(bytes, "\\group(");
            const char *body = options ? strstr(options, "){") : NULL;
            CHECK(body);
            char own[256] = {0};
            memcpy(own, options, (size_t)(body - options) < 255 ? (size_t)(body - options) : 255);
            CHECK(steps[k].written ? strstr(own, steps[k].written) != NULL : !strstr(own, "wrap"));
            /* No side stands beside a jump, which keeps every line off. */
            CHECK(k != 3 || !strstr(own, "wrap-side"));
            if (k == 2 || k == 4)
            {
                CHECK(equals_reference(session, &report));
            }
        }
        /* A use of an artwork: placed in Source, its wrap set from its inspector, moved and
         * given another width by its input in Source, its wrap removed. */
        CHECK(table_source_edit(session, "\\story(s,",
                                "\\artwork(tag,inputs:(w:0.5in)){\\rectangle(x:0in,y:0in,"
                                "width:w,height:0.6in)}\n\\story(s,",
                                sequence++, &report));
        CHECK(table_source_edit(session, "wrap:bounds,wrap-gap:6pt)\n}",
                                "wrap:bounds,wrap-gap:6pt)\n\\tag(x:1.5in,y:2.2in)\n}", sequence++,
                                &report));
        for (size_t k = 0; k < 2; ++k)
        {
            CHECK(field_command(session, "#4", WRAP, k ? "none" : "bounds", sequence++, &report));
            bytes = (const char *)litryn_editor_session_bytes(session, &length);
            CHECK(!k == !!strstr(bytes, "\\tag(x:1.5in,y:2.2in,wrap:bounds)"));
            if (!k)
            {
                CHECK(equals_reference(session, &report));
                CHECK(table_source_edit(session, "\\tag(x:1.5in,y:2.2in,wrap:bounds)",
                                        "\\tag(x:1.25in,y:2.2in,w:1in,wrap:bounds)", sequence++,
                                        &report));
                CHECK(equals_reference(session, &report));
            }
        }
        /* A drawn outline: declared and drawn in Source, then wrapped around its bounds. */
        CHECK(table_source_edit(session, "\\artwork(tag,",
                                "\\let(lens:\\ellipse(width:0.8in,height:0.5in))\n\\artwork(tag,",
                                sequence++, &report));
        CHECK(table_source_edit(session, "w:1in)\n}", "w:1in)\n\\lens(x:2in,y:2.6in)\n}",
                                sequence++, &report));
        CHECK(field_command(session, "#5", WRAP, "bounds", sequence++, &report));
        bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(strstr(bytes, "\\lens(x:2in,y:2.6in,wrap:bounds)"));
        CHECK(equals_reference(session, &report));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS wraps from a group's rectangle and a line follow their edits, equal to cold and to "
         "the complete search");
    return true;
}

/* The first decoration of the session's current revision as `#N`: a decoration has no id. */
static bool decoration_node(litryn_editor_session *s, char key[KEY])
{
    litryn_publishing_report graph = {0};
    litryn_publishing_view view;
    CHECK(litryn_editor_session_publishing(s, litryn_editor_session_state(s).revision, &graph) ==
              LITRYN_OK &&
          graph.result && litryn_publishing_get(graph.result, &view) == LITRYN_OK);
    memset(key, 0, KEY);
    for (size_t i = 0; i < view.node_count && !key[0]; ++i)
    {
        if (view.nodes[i].kind == LITRYN_PUBLISHING_NODE_INSTANCE &&
            view.nodes[i].object < view.placement_count &&
            !view.placements[view.nodes[i].object].use)
        {
            snprintf(key, KEY, "#%zu", i);
        }
    }
    litryn_publishing_report_destroy(&graph);
    return key[0] != 0;
}

/* Wraps inside artworks and on decorations (LANGUAGE §12 "Wrap"): a paginate decorated on
 * its later pages by a bar, its wrap set from Layers (the name becoming a call), given a gap and a
 * side, text typed and paragraphs broken on its first page moving lines onto its generated pages,
 * the wrap removed; an artwork's own rectangle wrapping where a use places it, the use moved, the
 * rectangle's wrap jumped, a nested use's; each equal to cold with and without the worker's reuse
 * verified, and to the complete search. */
static bool artwork_wraps_follow_edits(void)
{
#define AW_PARAGRAPH \
    "The harbour is sheltered by two breakwaters, and between their heads the fairway is buoyed " \
    "on both sides, red cans to port and green cones to starboard going in."
    static const char source[] =
        "\\style(b,leading:15pt)\n"
        "\\artwork(bar){\\rectangle(x:2.6in,y:1.2in,width:1in,height:0.8in,fill:(r:200,g:180,"
        "b:150))}\n"
        "\\artwork(tag){\\rectangle(x:0in,y:0in,width:1in,height:0.5in,fill:(r:200,g:180,b:150),"
        "wrap:bounds)}\n"
        "\\paginate(t,width:4in,height:3in,margin:0.5in,decorations:(first:[],rest:[bar]))"
        "{" AW_PARAGRAPH "\n\n" AW_PARAGRAPH "\n\n" AW_PARAGRAPH "\n\n" AW_PARAGRAPH
        "\n\n" AW_PARAGRAPH "}\n"
        "\\page(p,width:4in,height:3in){\n\\frame(a,x:0.5in,y:0.5in,width:3in,height:2in)\n"
        "\\tag(x:2in,y:1in)\n}\n"
        "\\story(s,through:[a]){" AW_PARAGRAPH "\n\n" AW_PARAGRAPH "}\n";
#undef AW_PARAGRAPH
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
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1987, &policy,
                                                      source, sizeof(source) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        CHECK(equals_reference(session, &report));
        char key[KEY];
        CHECK(decoration_node(session, key));
        size_t sequence = 1;
        size_t length = 0;
        CHECK(field_command(session, key, WRAP, "bounds", sequence++, &report));
        const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(strstr(bytes, "rest:[\\bar(wrap: bounds)]"));
        CHECK(equals_reference(session, &report));
        CHECK(decoration_node(session, key));
        CHECK(field_command(session, key, WRAP_GAP, "9pt", sequence++, &report));
        CHECK(decoration_node(session, key));
        CHECK(field_command(session, key, WRAP_SIDE, "right", sequence++, &report));
        bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(strstr(bytes, "\\bar(") && strstr(bytes, "wrap-gap: 9pt") &&
              strstr(bytes, "wrap-side: right"));
        CHECK(equals_reference(session, &report));
        /* Words and a paragraph break on the first page move lines across the decorated ones. */
        CHECK(table_source_edit(session, "){The harbour is sheltered",
                                "){The old harbour is sheltered", sequence++, &report));
        CHECK(table_source_edit(session, "going in.\n\nThe harbour",
                                "going in.\n\nIn.\n\nThe harbour", sequence++, &report));
        CHECK(equals_reference(session, &report));
        CHECK(decoration_node(session, key));
        CHECK(field_command(session, key, WRAP, "none", sequence++, &report));
        bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(!strstr(bytes, "\\bar(wrap") && !strstr(bytes, "wrap-gap: 9pt"));
        /* The artwork's own rectangle wraps the story where its use places it: the use moved, the
         * rectangle's wrap jumped, then a nested use of it in another artwork. */
        CHECK(table_source_edit(session, "\\tag(x:2in,y:1in)", "\\tag(x:1.8in,y:1.3in)", sequence++,
                                &report));
        CHECK(equals_reference(session, &report));
        /* Down by a whole inch, on the same side of the text: its places differ only above the
         * fraction of their layout units. */
        CHECK(table_source_edit(session, "\\tag(x:1.8in,y:1.3in)", "\\tag(x:1.8in,y:0.6in)",
                                sequence++, &report));
        CHECK(table_source_edit(session, "\\tag(x:1.8in,y:0.6in)", "\\tag(x:1.8in,y:1.6in)",
                                sequence++, &report));
        CHECK(table_source_edit(session, "\\tag(x:1.8in,y:1.6in)", "\\tag(x:1.8in,y:1.3in)",
                                sequence++, &report));
        CHECK(table_source_edit(session, "b:150),wrap:bounds)}", "b:150),wrap:jump)}", sequence++,
                                &report));
        CHECK(equals_reference(session, &report));
        CHECK(table_source_edit(session, "\\paginate(t,",
                                "\\artwork(sign){\\tag(x:0in,y:0in,wrap:bounds,wrap-gap:4pt)}\n"
                                "\\paginate(t,",
                                sequence++, &report));
        CHECK(table_source_edit(session, "\\tag(x:1.8in,y:1.3in)", "\\sign(x:1.8in,y:1.3in)",
                                sequence++, &report));
        CHECK(equals_reference(session, &report));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS wraps inside artworks and on decorations follow their edits, equal to cold and to "
         "the complete search");
    return true;
}

/* A frame's shape from the frame inspector (box option 12): `rectangle`, `ellipse` or a declared
 * outline's name, one Undo step, equal to cold and to the complete search. */
static bool shape_command(litryn_editor_session *session, const char *frame, const char *value,
                          size_t sequence, litryn_live_report *report)
{
    litryn_editor_command c = {.sequence = sequence,
                               .revision = litryn_editor_session_state(session).revision,
                               .kind = LITRYN_EDITOR_BOX_EDIT,
                               .furniture_field = 12,
                               .text = value,
                               .length = strlen(value)};
    c.style = frame;
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    CHECK(litryn_editor_session_prepare(session, report) == LITRYN_OK &&
          report->status == LITRYN_OK && report->phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, report));
    return true;
}

/* Shaped frames (LANGUAGE §5): a story threaded from a rectangle into
 * an ellipse, the second frame's shape set from the inspector to an ellipse, a declared outline and
 * back, typing and paragraph breaks moving text across its narrow top, the frame moved in Source,
 * each equal to cold with and without the worker's reuse verified, and to the complete search. */
static bool shaped_frames_follow_edits(void)
{
#define SF_PARAGRAPH \
    "The harbour is sheltered by two breakwaters, and between their heads the fairway is buoyed " \
    "on both sides, red cans to port and green cones to starboard going in."
    static const char source[] =
        "\\style(b,leading:15pt)\n"
        "\\let(lens: \\path{\\to(x: 3in, y: 0in) \\to(x: 2.5in, y: 2.5in, via: (x: 3.5in, y: 1in)) "
        "\\to(x: 0.5in, y: 2.5in) \\close})\n"
        "\\page(p1,width:4in,height:4in){\n\\frame(a,x:0.5in,y:0.5in,width:3in,height:1in)\n}\n"
        "\\page(p2,width:4in,height:4in){\n\\frame(b,x:0.5in,y:0.5in,width:3in,height:3in)\n}\n"
        "\\story(s,through:[a,b]){" SF_PARAGRAPH "\n\n" SF_PARAGRAPH "\n\n" SF_PARAGRAPH
        "\n\n" SF_PARAGRAPH "}\n";
#undef SF_PARAGRAPH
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
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1987, &policy,
                                                      source, sizeof(source) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        size_t sequence = 1;
        CHECK(shape_command(session, "b", "ellipse", sequence++, &report));
        size_t length = 0;
        const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(strstr(bytes, "\\frame(b,x:0.5in,y:0.5in,shape:\\ellipse(width:3in,height:3in))"));
        CHECK(equals_reference(session, &report));
        /* Words and paragraph breaks at the start push the text into the ellipse's narrow top. */
        for (size_t k = 0; k < 3; ++k)
        {
            CHECK(type_at(session, 0, 0, "Inside the quay ", sequence++));
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            litryn_live_edit_target caret;
            CHECK(caret_at(session, 0, &caret));
            litryn_editor_command c = {.sequence = sequence++,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                       .target = caret,
                                       .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        }
        CHECK(equals_reference(session, &report));
        for (size_t k = 0; k < 6; ++k)
        {
            litryn_editor_command undo = {.sequence = sequence++,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_UNDO};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        }
        /* Moved on its page, its outline the declared lens, and back to a rectangle. */
        CHECK(table_source_edit(session, "\\frame(b,x:0.5in,y:0.5in", "\\frame(b,x:0.25in,y:0.75in",
                                sequence++, &report));
        CHECK(shape_command(session, "b", "lens", sequence++, &report));
        bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(strstr(bytes, "\\frame(b,x:0.25in,y:0.75in,shape:lens)"));
        CHECK(equals_reference(session, &report));
        CHECK(shape_command(session, "b", "rectangle", sequence++, &report));
        bytes = (const char *)litryn_editor_session_bytes(session, &length);
        /* The lens's bounds reach its curve's extreme, 169/48in (3.52083in), not its control point
         * at 4.25in: no decimal of any unit, so rounded up to a thousandth of its call's inch. */
        CHECK(session_holds(session, "\\frame(b,x:0.25in,y:0.75in,width:3.521in,height:2.5in)"));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS shaped frames: the inspector's shape, typing into an ellipse's narrow top and the "
         "frame moved, equal to cold and the complete search");
    return true;
}

/* A heading at the top of a column beside an outline, then in an ellipse the inspector makes of its
 * frame: letters and a paragraph break typed there, each equal to cold with and without the
 * worker's reuse verified, and to the complete search. */
static bool shaped_column_tops_follow_edits(void)
{
    static const char source[] =
        "\\style(for:\\heading,leading:36pt)\n"
        "\\page(p,width:4in,height:4in){\n"
        "\\frame(a,x:0.5in,y:0.5in,width:3in,height:3in){\\heading{The quay}\n\nThe harbour is "
        "sheltered by two breakwaters, and between their heads the fairway is buoyed on both "
        "sides, "
        "red cans to port and green cones to starboard going in.}\n"
        "\\ellipse(x:1.5in,y:2.5in,width:1in,height:1in,fill:black,wrap:outline)\n}\n";
    for (int mode = 0; mode < 2; ++mode)
    {
        litryn_live_native_policy worker = worker_policy(true);
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        if (mode)
        {
            policy.native = &worker;
        }
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1988, &policy,
                                                      source, sizeof(source) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        size_t sequence = 1;
        for (size_t shape = 0; shape < 2; ++shape)
        {
            CHECK(!shape || shape_command(session, "a", "ellipse", sequence++, &report));
            CHECK(type_at(session, 0, 0, "On ", sequence++));
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            litryn_live_edit_target caret;
            CHECK(caret_at(session, 0, &caret));
            litryn_editor_command c = {.sequence = sequence++,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                       .target = caret,
                                       .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            CHECK(equals_reference(session, &report));
        }
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS column tops: a heading at the top of a column beside an outline and of an ellipse, "
         "typed into and broken, equal to cold and the complete search");
    return true;
}

/* A frame's text placement from the inspector (box option 30): one edit of the frame. */
static bool frame_text_command(litryn_editor_session *session, const char *frame, unsigned field,
                               const char *value, size_t sequence, litryn_live_report *report)
{
    litryn_editor_command c = {.sequence = sequence,
                               .revision = litryn_editor_session_state(session).revision,
                               .kind = LITRYN_EDITOR_BOX_EDIT,
                               .furniture_field = 30 + field,
                               .text = value,
                               .length = strlen(value)};
    c.style = frame;
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    CHECK(litryn_editor_session_prepare(session, report) == LITRYN_OK &&
          report->status == LITRYN_OK && report->phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, report));
    return true;
}

/* A frame's vertical-align: a story threaded from one frame
 * into a second of two columns, the second's vertical-align set from the inspector to bottom,
 * center and justify and back to top, one Undo step each, with typing and paragraph breaks moving
 * text into it and out of it between; each equal to cold with and without the worker's reuse
 * verified, and to the complete search. */
static bool frame_alignment_follows_edits(void)
{
#define FA_PARAGRAPH \
    "The harbour is sheltered by two breakwaters, and between their heads the fairway is buoyed " \
    "on both sides, red cans to port and green cones to starboard going in."
    static const char source[] =
        "\\style(b,leading:15pt)\n"
        "\\page(p1,width:4in,height:4in){\n\\frame(a,x:0.5in,y:0.5in,width:3in,height:1in)\n}\n"
        "\\page(p2,width:4in,height:4in){\n\\frame(b,x:0.5in,y:0.5in,width:3in,height:3in,"
        "columns:2,gutter:0.2in)\n}\n"
        "\\story(s,through:[a,b]){" FA_PARAGRAPH "\n\n" FA_PARAGRAPH "\n\n" FA_PARAGRAPH "}\n";
#undef FA_PARAGRAPH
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
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1995, &policy,
                                                      source, sizeof(source) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        size_t sequence = 1;
        static const char *const aligns[] = {"bottom", "center", "justify"};
        size_t length = 0;
        const char *bytes;
        for (size_t a = 0; a < 3; ++a)
        {
            CHECK(frame_text_command(session, "b", 0, aligns[a], sequence++, &report));
            bytes = (const char *)litryn_editor_session_bytes(session, &length);
            char written[64];
            /* After the frame's id, as the inspector's other options are. */
            snprintf(written, sizeof(written), "\\frame(b,vertical-align:%s,x:0.5in", aligns[a]);
            CHECK(strstr(bytes, written));
            CHECK(equals_reference(session, &report));
            /* Words and a paragraph break at the start push text into the aligned frame. */
            CHECK(type_at(session, 0, 0, "Inside the quay ", sequence++));
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            litryn_live_edit_target caret;
            CHECK(caret_at(session, 0, &caret));
            litryn_editor_command c = {.sequence = sequence++,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                       .target = caret,
                                       .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            CHECK(equals_reference(session, &report));
        }
        /* Top, the default, removes the option. */
        CHECK(frame_text_command(session, "b", 0, "top", sequence++, &report));
        bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(!strstr(bytes, "vertical-align") && strstr(bytes, "\\frame(b,x:0.5in,y:0.5in,"));
        /* Undo: justify again, in one step, then the typing before it. */
        litryn_editor_command undo = {.sequence = sequence++,
                                      .revision = litryn_editor_session_state(session).revision,
                                      .kind = LITRYN_EDITOR_UNDO};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(strstr(bytes, "\\frame(b,vertical-align:justify,x:0.5in"));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS frame vertical-align: set from the inspector to bottom, center, justify and top, "
         "typing into the aligned frame, one Undo step, equal to cold and the complete search");
    return true;
}

/* The problems (3165) at the first frame's `vertical-align:center` and the second's `justify`, in
 * a session whose frame k stands alone on page k: those `left_out` names, a bit a frame, and no
 * other, each marked by its frame's box, and both pages as with `top` written there. */
static bool alignments_left_out(litryn_editor_session *session, const litryn_live_report *report,
                                const litryn_live_policy *policy, unsigned left_out)
{
    static const char *const written[2] = {"vertical-align:center", "vertical-align:justify"};
    const size_t option = strlen("vertical-align:");
    const litryn_i64 half = INT64_C(1) << 31;
    size_t length = 0;
    const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
    char topped[2048];
    size_t n = 0;
    size_t from = 0;
    size_t told = 0;
    litryn_editor_problem listed[4];
    const size_t problems = litryn_editor_session_problems_from(session, 0, listed, 4);
    for (size_t k = 0; k < 2; ++k)
    {
        const char *at = strstr(bytes, written[k]);
        CHECK(at && length < sizeof(topped));
        const size_t value = (size_t)(at - bytes) + option;
        const size_t end = value + strlen(written[k]) - option;
        if (left_out >> k & 1u)
        {
            const litryn_editor_problem *p = &listed[told++];
            const bool here = told <= problems && p->code == 3165 && p->from == value &&
                              p->to == end && p->marked && p->page == k && p->frame == k &&
                              p->box[0] == half && p->box[1] == half && p->box[2] == 7 * half &&
                              p->box[3] == (k ? 7 : 3) * half;
            if (!here)
            {
                fprintf(stderr, "frame %zu's alignment at %zu: %zu problems", k, value, problems);
                for (size_t i = 0; i < problems; ++i)
                {
                    fprintf(stderr, "; %zu at %zu..%zu, page %zu frame %zu", listed[i].code,
                            listed[i].from, listed[i].to, listed[i].page, listed[i].frame);
                }
                fprintf(stderr, "\n");
            }
            CHECK(here);
            memcpy(topped + n, bytes + from, value - from);
            n += value - from;
            memcpy(topped + n, "top", 3);
            n += 3;
            from = end;
        }
    }
    CHECK(told == problems);
    memcpy(topped + n, bytes + from, length - from);
    n += length - from;
    litryn_editor_session *plain;
    CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 1994, policy, topped,
                                                  n, NULL, 0, NULL, &plain) == LITRYN_OK);
    litryn_live_report r;
    CHECK(litryn_editor_session_prepare(plain, &r) == LITRYN_OK && r.phase == LITRYN_LIVE_READY &&
          !litryn_editor_session_problems_from(plain, 0, listed, 4));
    for (size_t page = 0; page < 2; ++page)
    {
        litryn_vector shown[2] = {0};
        CHECK(litryn_editor_session_proof(session, report->revision, report->publication, false,
                                          page, 1 << 24, true, &shown[0]) == LITRYN_OK &&
              litryn_editor_session_proof(plain, r.revision, r.publication, false, page, 1 << 24,
                                          true, &shown[1]) == LITRYN_OK);
        CHECK(shown[0].length == shown[1].length &&
              !memcmp(shown[0].data, shown[1].data, shown[0].length));
        litryn_vector_destroy(&shown[0]);
        litryn_vector_destroy(&shown[1]);
    }
    litryn_editor_session_destroy(plain);
    return true;
}

/* A frame whose lines `vertical-align` cannot move keeps them at the top, the problem at the
 * option, and the rest of the document is set: a story threaded through a centered frame and a
 * justified one, a wrap reaching the first, an object at its column's top, a table and a line on
 * the baseline grid in turn in the second, words typed before them, the first ignoring the wrap,
 * and all of it undone; each equal to cold, with and without the worker's reuse verified, and to
 * the complete search. */
static bool frame_alignment_left_out(void)
{
#define FA_OBJECT \
    "\\group(anchor:top,width:1in,height:0.3in){\\rectangle(x:0in,y:0in,width:1in,height:0.3in," \
    "fill:black)}\n\n"
    static const char source[] =
        "\\document(baseline-grid:12pt)\n"
        "\\page(p1,width:4in,height:4in){\n\\frame(a,x:0.5in,y:0.5in,width:3in,height:1in,"
        "inset:0in,vertical-align:center)\n\\rectangle(x:2.2in,y:1in,width:1in,height:0.6in,fill:"
        "black)\n}\n"
        "\\page(p2,width:4in,height:4in){\n\\frame(b,x:0.5in,y:0.5in,width:3in,height:3in,"
        "inset:0in,vertical-align:justify)\n}\n"
        "\\story(s,through:[a,b]){The harbour is sheltered by two breakwaters, and between their "
        "heads the fairway is buoyed on both sides, red cans to port and green cones to starboard "
        "going in.\n\nThe quay is dry at low water.\n\nThe end.}\n";

    static const struct
    {
        const char *from, *to; /* NULL: words typed at the text's start. */
        unsigned left_out;
    } steps[] = {{"fill:black)", "fill:black,wrap:bounds)", 1},
                 {NULL, "Inside the quay ", 1},
                 {"The end.", FA_OBJECT "The end.", 3},
                 {NULL, "Going out ", 3},
                 {"\\frame(a,", "\\frame(a,wrap-ignore:true,", 2},
                 {FA_OBJECT "The end.", "\\table{\\row{A | B}}", 2},
                 {"\\table{\\row{A | B}}", "\\block(baseline-grid-align:true){The end.}", 2},
                 {"\\block(baseline-grid-align:true){The end.}", "The end.", 0}};

#undef FA_OBJECT

    enum
    {
        STEPS = sizeof(steps) / sizeof(*steps)
    };

    litryn_live_native_policy worker = worker_policy(true);
    for (int mode = 0; mode < 2; ++mode)
    {
        test_allocator_state memory = {0};
        const litryn_live_policy plain = session_policy();
        litryn_live_policy policy = plain;
        policy.editable = true;
        if (mode)
        {
            policy.native = &worker;
        }
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1993, &policy,
                                                      source, sizeof(source) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY &&
              alignments_left_out(session, &report, &plain, 0));
        size_t sequence = 1;
        for (size_t k = 0; k < STEPS; ++k)
        {
            if (steps[k].from)
            {
                CHECK(table_source_edit(session, steps[k].from, steps[k].to, sequence++, &report));
            }
            else
            {
                CHECK(type_at(session, 0, 0, steps[k].to, sequence++));
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            }
            CHECK(equals_reference(session, &report) &&
                  alignments_left_out(session, &report, &plain, steps[k].left_out));
        }
        for (size_t k = STEPS; k-- > 0;)
        {
            CHECK(undo_step(session, sequence++, false, &report) &&
                  alignments_left_out(session, &report, &plain, k ? steps[k - 1].left_out : 0));
        }
        CHECK(bytes_are(session, source));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS a frame's vertical-align beside a wrap, with an object at a column's top or a line "
         "on the baseline grid and, justified, with a table is left out, its lines at the top, and "
         "is back once they are gone, equal to cold and the complete search");
    return true;
}

/* Auto-size (`grow`): typing and paragraph breaks into a
 * frame that grows down and into a story's last frame that grows up, beside a paginate, and a
 * paragraph break removed with Undo; each equal to cold with and without the worker's reuse
 * verified, and to the complete search. A keystroke that keeps every frame's height composes
 * once at the last sizing's counts and heights. */
static bool grown_frame_follows_edits(void)
{
#define GF_PARAGRAPH \
    "The harbour is sheltered by two breakwaters, and between their heads the fairway is buoyed."
    static const char paginated[] =
        "\\style(b,leading:15pt)\n"
        "\\paginate(t,width:4in,height:3in,margin:0.5in){Before the tide tables.}\n"
        "\\page(p,width:4in,height:6in){\n\\frame(a,x:0.5in,y:0.5in,width:3in,inset:0.1in)"
        "{" GF_PARAGRAPH "}\n\\frame(b,x:0.5in,y:2in,width:3in,height:0.5in)\n"
        "\\frame(c,x:0.5in,y:5.5in,width:3in,grow:up)\n}\n"
        "\\story(s,through:[b,c]){" GF_PARAGRAPH "\n\n" GF_PARAGRAPH "}\n";
#undef GF_PARAGRAPH
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    /* With no paginate, the heights alone are sized and tried. */
    const char *source = strchr(strchr(paginated, '\n') + 1, '\n') + 1;
    char alone[sizeof(paginated)];
    snprintf(alone, sizeof(alone), "\\style(b,leading:15pt)\n%s", source);
    for (int mode = 0; mode < 4; ++mode)
    {
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        if (mode & 1)
        {
            policy.native = &worker;
        }
        source = mode < 2 ? paginated : alone;
        const size_t first = mode < 2; /* The paginate's text is the first story with a caret. */
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1996, &policy,
                                                      source, strlen(source), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        CHECK(equals_reference(session, &report));
        size_t sequence = 1;
        /* The stories with a caret: the paginate's text, then a's and s. Words at the start of
         * a's and of s, then a paragraph break in each, grow both frames. Each story's text
         * counts its own positions: the nth stop at one is the nth story's. */
        for (size_t story = first; story < first + 2; ++story)
        {
            CHECK(type_at(session, 0, story, "Inside the quay, beside the lifeboat house, ",
                          sequence++));
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            /* A letter more on the same line keeps each frame's height: the last sizing holds. */
            CHECK(type_at(session, 0, story, "A", sequence++));
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            /* The worker tried the last sizing's counts and heights, and they held. */
            CHECK(!(mode & 1) || report.flow_speculation == 1u); /* exact */
            litryn_live_edit_target caret;
            CHECK(caret_nth(session, 17, story, &caret));
            litryn_editor_command c = {.sequence = sequence++,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                       .target = caret,
                                       .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        }
        CHECK(equals_reference(session, &report));
        size_t length = 0;
        const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
        /* The space after the break starts the next paragraph, as written. */
        CHECK(strstr(bytes, "inset:0.1in){AInside the quay,\n\n beside") &&
              strstr(bytes, "through:[b,c]){AInside the quay,\n\n beside"));
        /* Undo the last paragraph break: c shrinks back by a line. */
        litryn_editor_command undo = {.sequence = sequence++,
                                      .revision = litryn_editor_session_state(session).revision,
                                      .kind = LITRYN_EDITOR_UNDO};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        CHECK(equals_reference(session, &report));
        /* The text a frame holds made longer from Source grows it too. */
        CHECK(table_source_edit(session, "){AInside the quay", "){Far inside the quay", sequence++,
                                &report));
        CHECK(equals_cold(session, &report));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts(
        "PASS grown frames: typing and paragraph breaks grow a frame down and a story's last frame "
        "up beside a paginate, one Undo step and a Source edit, equal to cold and the complete "
        "search");
    return true;
}

/* Copies in the page tree (LANGUAGE §4, §7, §10): a decoration detached, a master page applied
 * into a page with a story's frame, and the mask tool on a shape then taken off, each one Undo
 * step and equal to cold with and without the worker's reuse verified, then all undone back to
 * the opening bytes. */
static bool page_copies_follow_edits(void)
{
    static const char source[] =
        "\\style(b,leading:15pt)\n"
        "\\artwork(band){\n  \\rectangle(x:0in,y:0in,width:4in,height:0.3in,fill:(r:200,g:220,"
        "b:240))\n  \\frame(folio,x:0.5in,y:5.5in,width:2in,height:0.3in){Page \\page-number}\n}\n"
        "\\page(m,width:4in,height:6in,decorations:[band]){\n"
        "  \\rectangle(x:0.5in,y:0.5in,width:1in,height:1in,fill:(r:10,g:20,b:30))\n"
        "  \\frame(a,x:0.5in,y:2in,width:3in,height:1in)\n}\n"
        "\\page(q,width:4in,height:6in)\n"
        "\\story(s,through:[a]){The harbour is sheltered by two breakwaters, and between their "
        "heads the fairway is buoyed. The harbour is sheltered by two breakwaters, and between "
        "their heads the fairway is buoyed. The harbour is sheltered by two breakwaters.}\n";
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
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        size_t sequence = 1;
        const char *subject = "m";
        litryn_publishing_tree_request requests[4] = {
            {.action = LITRYN_PUBLISHING_TREE_DETACH, .target = "m", .name = "band"},
            {.action = LITRYN_PUBLISHING_TREE_PAGE_COPY,
             .ids = &subject,
             .count = 1,
             .target = "q"},
            {.action = LITRYN_PUBLISHING_TREE_MASK, .ids = &subject, .count = 1},
            {.action = LITRYN_PUBLISHING_TREE_MASK, .ids = &subject, .count = 1, .clear = true}};
        static const char *const written[] = {"\\page(m,width:4in,height:6in,decorations:none){\n  "
                                              "\\rectangle(x:0in,y:0in,width:4in,",
                                              "through:[a,a-2]", "\\group(mask: band){", NULL};
        for (size_t k = 0; k < 4; ++k)
        {
            if (k == 2)
            {
                /* The shape the copy put first on q: node 6, after band's two and m's four. */
                subject = "#6";
                requests[k].name = "band";
            }
            litryn_editor_command tree = {.sequence = sequence++,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_PAGE_TREE,
                                          .tree = &requests[k]};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &tree, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            size_t length = 0;
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            if (written[k] && !strstr(bytes, written[k]))
            {
                fprintf(stderr, "after %zu: %s\n", k, bytes);
            }
            CHECK(written[k] ? strstr(bytes, written[k]) != NULL : !strstr(bytes, "mask"));
        }
        CHECK(equals_reference(session, &report));
        for (size_t k = 0; k < 4; ++k)
        {
            litryn_editor_command undo = {.sequence = sequence++,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_UNDO};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        }
        size_t length = 0;
        const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(length == sizeof(source) - 1 && !memcmp(bytes, source, length));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS page copies: a decoration detached, a master page applied and a mask on and off, "
         "one Undo step each, equal to cold with and without reuse verified");
    return true;
}

/* A frame's first-baseline: a story threaded from one frame
 * into a second of two columns on the baseline grid's page, the second's first-baseline set from
 * the inspector to cap-height, x-height, 18pt and leading and back to ascent, one Undo step each,
 * with typing and paragraph breaks moving lines to its columns' tops between; each equal to cold
 * with and without the worker's reuse verified, and to the complete search. */
static bool first_baseline_follows_edits(void)
{
#define FB_PARAGRAPH \
    "The harbour is sheltered by two breakwaters, and between their heads the fairway is buoyed " \
    "on both sides, red cans to port and green cones to starboard going in."
    static const char source[] =
        "\\style(b,leading:15pt)\n"
        "\\page(p1,width:4in,height:4in){\n\\frame(a,x:0.5in,y:0.5in,width:3in,height:1in)\n}\n"
        "\\page(p2,width:4in,height:4in){\n\\frame(b,x:0.5in,y:0.5in,width:3in,height:1.2in,"
        "columns:2,gutter:0.2in)\n}\n"
        "\\story(s,through:[a,b]){" FB_PARAGRAPH "\n\n" FB_PARAGRAPH "\n\n" FB_PARAGRAPH "}\n";
#undef FB_PARAGRAPH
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
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1996, &policy,
                                                      source, sizeof(source) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        size_t sequence = 1;
        static const char *const values[] = {"cap-height", "x-height", "18", "leading"};
        static const char *const written[] = {"cap-height", "x-height", "18pt", "leading"};
        size_t length = 0;
        const char *bytes;
        for (size_t v = 0; v < 4; ++v)
        {
            CHECK(frame_text_command(session, "b", 1, values[v], sequence++, &report));
            bytes = (const char *)litryn_editor_session_bytes(session, &length);
            char spelled[64];
            snprintf(spelled, sizeof(spelled), "\\frame(b,first-baseline:%s,x:0.5in", written[v]);
            CHECK(strstr(bytes, spelled));
            CHECK(equals_reference(session, &report));
            CHECK(type_at(session, 0, 0, "Inside the quay ", sequence++));
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            litryn_live_edit_target caret;
            CHECK(caret_at(session, 0, &caret));
            litryn_editor_command c = {.sequence = sequence++,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                       .target = caret,
                                       .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            CHECK(equals_reference(session, &report));
        }
        /* Ascent, the default, removes the option; Undo writes leading again in one step. */
        CHECK(frame_text_command(session, "b", 1, "ascent", sequence++, &report));
        bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(!strstr(bytes, "first-baseline"));
        litryn_editor_command undo = {.sequence = sequence++,
                                      .revision = litryn_editor_session_state(session).revision,
                                      .kind = LITRYN_EDITOR_UNDO};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(strstr(bytes, "\\frame(b,first-baseline:leading,x:0.5in"));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS frame first-baseline: set from the inspector to cap-height, x-height, 18pt, leading "
         "and ascent, typing into the frame's column tops, one Undo step, equal to cold and the "
         "complete search");
    return true;
}

/* A shaped frame in groups: turned and, inside that, scaled, a page
 * rectangle's wrap crossing it; its Shape set to an ellipse from the inspector, typing and
 * paragraph breaks moving text into its narrow top, the turn changed in Source and the frame
 * moved in its group, back to a rectangle: each equal to cold with and without the worker's reuse
 * verified, and to the complete search. */
static bool shaped_frame_in_group_edits(void)
{
#define SG_PARAGRAPH \
    "The harbour is sheltered by two breakwaters, and between their heads the fairway is buoyed " \
    "on both sides, red cans to port and green cones to starboard going in."
    static const char source[] =
        "\\style(b,leading:15pt)\n"
        "\\page(p1,width:4in,height:4in){\n\\frame(a,x:0.5in,y:0.5in,width:3in,height:1in)\n}\n"
        "\\page(p2,width:5in,height:5in){\n\\group(x:0.75in,y:0.25in,rotation:20deg){"
        "\\group(scale:90%){\\frame(b,x:0.5in,y:0.5in,width:3in,height:3in)}}\n"
        "\\rectangle(x:2.5in,y:1.75in,width:1.25in,height:1in,fill:black,wrap:bounds)\n}\n"
        "\\story(s,through:[a,b]){" SG_PARAGRAPH "\n\n" SG_PARAGRAPH "\n\n" SG_PARAGRAPH
        "\n\n" SG_PARAGRAPH "}\n";
#undef SG_PARAGRAPH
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
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1992, &policy,
                                                      source, sizeof(source) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        size_t sequence = 1;
        CHECK(shape_command(session, "b", "ellipse", sequence++, &report));
        size_t length = 0;
        const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(strstr(bytes, "\\frame(b,x:0.5in,y:0.5in,shape:\\ellipse(width:3in,height:3in))"));
        CHECK(equals_reference(session, &report));
        for (size_t k = 0; k < 2; ++k)
        {
            CHECK(type_at(session, 0, 0, "Inside the quay ", sequence++));
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            litryn_live_edit_target caret;
            CHECK(caret_at(session, 0, &caret));
            litryn_editor_command c = {.sequence = sequence++,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                       .target = caret,
                                       .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        }
        CHECK(equals_reference(session, &report));
        CHECK(table_source_edit(session, "rotation:20deg", "rotation:-35deg", sequence++, &report));
        CHECK(table_source_edit(session, "\\frame(b,x:0.5in,y:0.5in", "\\frame(b,x:0.25in,y:0.75in",
                                sequence++, &report));
        CHECK(equals_reference(session, &report));
        CHECK(shape_command(session, "b", "rectangle", sequence++, &report));
        bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(strstr(bytes, "\\frame(b,x:0.25in,y:0.75in,width:3in,height:3in)"));
        CHECK(equals_reference(session, &report));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS a shaped frame in a turned and scaled group beside a page's wrap: the inspector's "
         "shape, typing into its narrow top, the turn and the frame moved, equal to cold and the "
         "complete search");
    return true;
}

/* Shaped and path frames in artworks: an artwork's ellipse frame used twice and its
 * frame along an arc used once, each instance laid out in its artwork's coordinates; the
 * artwork's text, a use's place, its outline's size and the path's effect edited in Source, each
 * equal to cold with and without the worker's reuse verified, and to the complete search. */
static bool artwork_outline_frames_follow_edits(void)
{
    static const char source[] =
        "\\style(b,leading:15pt)\n"
        "\\artwork(seal){\\frame(t,x:0.25in,y:0.25in,shape:\\ellipse(width:2.5in,height:2in),"
        "stroke:black){Round the harbour the tide comes in and goes out again, and the boats lie "
        "over on the mud until it returns to lift them.}}\n"
        "\\artwork(sign){\\frame(t,x:0.25in,y:0.25in,along:\\ellipse(width:3in,height:2in),"
        "path-effect:skew){Round the harbour the tide comes in}}\n"
        "\\page(p,width:7in,height:7in){\n\\seal(x:0in,y:0in)\n\\seal(x:3.5in,y:0.5in)\n"
        "\\sign(x:0.5in,y:4in)\n\\frame(c,x:4in,y:4in,width:2.5in,height:2in){Beside them.}\n}\n";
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
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1993, &policy,
                                                      source, sizeof(source) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(equals_cold(session, &report) && equals_reference(session, &report));
        {
            litryn_live_snapshot snap;
            litryn_native_edit_view geometry;
            CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
                  litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
            /* An artwork's text repeats in each use and is edited in its artwork's source, as a
             * rectangular artwork frame's is: only the page frame's twelve clusters take carets. */
            CHECK(geometry.count == 12 && !geometry.bent && geometry.targets == 1);
        }
        size_t sequence = 1;
        CHECK(table_source_edit(session, "the tide comes in and goes",
                                "the tide comes in over the bar and goes", sequence++, &report));
        CHECK(table_source_edit(session, "\\seal(x:3.5in,y:0.5in)", "\\seal(x:3.25in,y:1in)",
                                sequence++, &report));
        CHECK(table_source_edit(session, "ellipse(width:2.5in,height:2in)",
                                "ellipse(width:2in,height:2.5in)", sequence++, &report));
        CHECK(table_source_edit(session, "path-effect:skew", "path-effect:gravity", sequence++,
                                &report));
        CHECK(equals_reference(session, &report));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS shaped and path frames in artworks: each use's instance in its artwork's "
         "coordinates, its text, a use moved, its outline and its effect edited, equal to cold and "
         "the complete search");
    return true;
}

/* Outline wraps: an ellipse with `wrap: outline` beside a threaded
 * story's first frame and a turned group's rectangle with one too; typing and paragraph breaks
 * move lines past them, the ellipse moved and its side changed in Source, its Wrap set to its
 * bounds from the inspector and back with Undo: each equal to cold with and without the worker's
 * reuse verified, and to the complete search. */
static bool outline_wraps_follow_edits(void)
{
#define OW_PARAGRAPH \
    "The harbour is sheltered by two breakwaters, and between their heads the fairway is buoyed " \
    "on both sides, red cans to port and green cones to starboard going in."
    static const char source[] =
        "\\style(b,leading:15pt)\n"
        "\\page(p1,width:5in,height:5in){\n\\frame(a,x:0.5in,y:0.5in,width:4in,height:4in)\n"
        "\\ellipse(x:2in,y:1in,width:2.5in,height:1.75in,fill:black,wrap:outline,"
        "wrap-gap:2mm)\n"
        "\\group(rotation:15deg){\\rectangle(x:0.5in,y:3.25in,width:1.25in,height:0.5in,"
        "fill:black)}\n}\n"
        "\\page(p2,width:5in,height:5in){\n\\frame(b,x:0.5in,y:0.5in,width:4in,height:4in)\n}\n"
        "\\story(s,through:[a,b]){" OW_PARAGRAPH "\n\n" OW_PARAGRAPH "\n\n" OW_PARAGRAPH
        "\n\n" OW_PARAGRAPH "}\n";
#undef OW_PARAGRAPH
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
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1994, &policy,
                                                      source, sizeof(source) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(equals_cold(session, &report) && equals_reference(session, &report));
        size_t sequence = 1;
        CHECK(table_source_edit(session, "\\group(rotation:15deg){",
                                "\\group(rotation:15deg,wrap:outline){", sequence++, &report));
        for (size_t k = 0; k < 2; ++k)
        {
            CHECK(type_at(session, 0, 0, "Inside the quay ", sequence++));
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            litryn_live_edit_target caret;
            CHECK(caret_at(session, 0, &caret));
            litryn_editor_command c = {.sequence = sequence++,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                       .target = caret,
                                       .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        }
        CHECK(equals_reference(session, &report));
        CHECK(table_source_edit(session, "\\ellipse(x:2in,y:1in", "\\ellipse(x:1.25in,y:1.5in",
                                sequence++, &report));
        CHECK(table_source_edit(session, "wrap-gap:2mm)", "wrap-gap:2mm,wrap-side:both)",
                                sequence++, &report));
        CHECK(equals_reference(session, &report));
        CHECK(table_source_edit(session, "wrap:outline,wrap-gap", "wrap:bounds,wrap-gap",
                                sequence++, &report));
        CHECK(table_source_edit(session, "wrap:bounds,wrap-gap", "wrap:outline,wrap-gap",
                                sequence++, &report));
        CHECK(equals_reference(session, &report));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS outline wraps: an ellipse's and a turned group's outlines beside typing and "
         "paragraph breaks, the ellipse moved, its side and its kind changed, equal to cold and "
         "the complete search");
    return true;
}

/* Text on a path: a story threaded from a rectangle through a frame
 * set along a declared arc from the inspector into a rectangle after it; typing and paragraph
 * breaks move text across the path's one line, its side set and cleared from the inspector, the
 * frame moved in Source and set back to a rectangle, each equal to cold with and without the
 * worker's reuse verified, and to the complete search. */
static bool path_text_follows_edits(void)
{
#define PT_PARAGRAPH \
    "The harbour is sheltered by two breakwaters, and between their heads the fairway is buoyed " \
    "on both sides."
    static const char source[] =
        "\\style(b,leading:15pt)\n"
        "\\let(arc: \\path{\\move(x: 0in, y: 1in) \\to(x: 3in, y: 1in, via: (x: 1.5in, y: 0in))})\n"
        "\\page(p1,width:4in,height:4in){\n\\frame(a,x:0.5in,y:0.5in,width:3in,height:0.5in)\n"
        "\\frame(b,x:0.5in,y:1.5in,width:3in,height:1in,inset:0.05in,gutter:3mm,corner:2mm)\n"
        "\\frame(c,x:0.5in,y:3in,width:3in,height:0.8in)\n}\n"
        "\\story(s,through:[a,b,c]){" PT_PARAGRAPH "\n\n" PT_PARAGRAPH "}\n";
#undef PT_PARAGRAPH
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
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1987, &policy,
                                                      source, sizeof(source) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        size_t sequence = 1;
        CHECK(shape_command(session, "b", "along:arc", sequence++, &report));
        size_t length = 0;
        const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(strstr(bytes, "\\frame(b,x:0.5in,y:1.5in,along:arc)"));
        CHECK(equals_reference(session, &report));
        for (size_t k = 0; k < 3; ++k)
        {
            CHECK(type_at(session, 0, 0, "Along the quay ", sequence++));
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            litryn_live_edit_target caret;
            CHECK(caret_at(session, 0, &caret));
            litryn_editor_command c = {.sequence = sequence++,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                       .target = caret,
                                       .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        }
        CHECK(equals_reference(session, &report));
        /* Its side from the inspector: bottom written, then top removing it. */
        for (int side = 0; side < 2; ++side)
        {
            litryn_editor_command c = {.sequence = sequence++,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_BOX_EDIT,
                                       .furniture_field = 13,
                                       .text = side ? "top" : "bottom",
                                       .length = side ? 3 : 6};
            c.style = "b";
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            bytes = (const char *)litryn_editor_session_bytes(session, &length);
            CHECK((strstr(bytes, "along:arc,path-side:bottom)") == NULL) == (side == 1));
        }
        /* Its alignment and effect from the inspector: written, replaced where written, and the
         * default removing it, each one step; equal to cold with the worker's reuse. */
        static const char *const aligns[] = {"center", "ascender", "descender", "baseline", "skew",
                                             "ribbon", "stair",    "gravity",   "rainbow"};
        for (size_t a = 0; a < 9; ++a)
        {
            litryn_editor_command c = {.sequence = sequence++,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_BOX_EDIT,
                                       .furniture_field = a < 4 ? 14 : 15,
                                       .text = aligns[a],
                                       .length = strlen(aligns[a])};
            c.style = "b";
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            bytes = (const char *)litryn_editor_session_bytes(session, &length);
            char written[64];
            snprintf(written, sizeof(written), "along:arc,path-%s:%s)", a < 4 ? "align" : "effect",
                     aligns[a]);
            CHECK(a != 3 && a != 8 ? strstr(bytes, written) != NULL
                                   : strstr(bytes, "path-") == NULL && strstr(bytes, "along:arc)"));
            if (a == 7)
            {
                CHECK(equals_reference(session, &report));
            }
        }
        CHECK(equals_reference(session, &report));
        for (size_t k = 0; k < 17; ++k)
        {
            litryn_editor_command undo = {.sequence = sequence++,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_UNDO};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        }
        /* Leaving its path with options written: Shape Rectangle writes its box and removes
         * them all in one step, one Undo restoring them. */
        static const char *const written[3] = {"bottom", "center", "skew"};
        for (unsigned k = 0; k < 3; ++k)
        {
            litryn_editor_command c = {.sequence = sequence++,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_BOX_EDIT,
                                       .furniture_field = 13 + k,
                                       .text = written[k],
                                       .length = strlen(written[k])};
            c.style = "b";
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
        }
        bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(strstr(bytes, "along:arc,path-side:bottom,path-align:center,path-effect:skew)"));
        static char optioned[4096];
        CHECK(length < sizeof(optioned));
        memcpy(optioned, bytes, length);
        const size_t optioned_length = length;
        CHECK(shape_command(session, "b", "rectangle", sequence++, &report));
        bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(session_holds(session, "\\frame(b,x:0.5in,y:1.5in,width:3in,height:1in)") &&
              !strstr(bytes, "path-"));
        {
            litryn_editor_command undo = {.sequence = sequence++,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_UNDO};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            bytes = (const char *)litryn_editor_session_bytes(session, &length);
            CHECK(length == optioned_length && !memcmp(bytes, optioned, length));
        }
        for (size_t k = 0; k < 3; ++k)
        {
            litryn_editor_command undo = {.sequence = sequence++,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_UNDO};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
        }
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        /* Moved on its page, and back to a rectangle of its path's bounds. */
        CHECK(table_source_edit(session, "\\frame(b,x:0.5in,y:1.5in", "\\frame(b,x:0.25in,y:1.75in",
                                sequence++, &report));
        CHECK(equals_reference(session, &report));
        CHECK(shape_command(session, "b", "rectangle", sequence++, &report));
        bytes = (const char *)litryn_editor_session_bytes(session, &length);
        /* Its bounds reach the curve's apex, its `via` point, not the control point beyond it. */
        CHECK(session_holds(session, "\\frame(b,x:0.25in,y:1.75in,width:3in,height:1in)"));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS text on a path: set along a path, its side, alignment and effect from the "
         "inspector, typing moving text across its one line, left for a rectangle with its path "
         "options in one step, the frame moved, equal to cold and the complete search");
    return true;
}

/* Every bent stop of the current capture: its caret ends its unturned ends through its bend;
 * with `points`, a point a quarter in from a cell's left at its middle, where the cell has area
 * (its axes not parallel), lands on its line for most cells (where turned cells overlap it may be
 * ambiguous; gravity on an arc whose bounds' centre is its apex turns its cells across each other
 * there); `sheared` asks that some cell's block axis is not its inline axis's rotation. */
static bool bent_carets(litryn_editor_session *session, bool sheared, bool points)
{
    litryn_live_snapshot snap;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction);
    litryn_native_edit_view geometry;
    CHECK(litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK && geometry.bent > 8);
    size_t checked = 0, hits = 0, tried = 0, skewed = 0;
    for (size_t i = 0; i < geometry.count * 2; ++i)
    {
        litryn_native_edit_cell cell;
        CHECK(litryn_native_edit_read_cell(snap.interaction, i / 2, &cell) == LITRYN_OK);
        litryn_native_edit_stop stop;
        if (!cell.bent || cell.suppressed ||
            litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) != LITRYN_OK)
        {
            continue;
        }
        litryn_native_edit_bend bend;
        litryn_i64 ends[4];
        int64_t top[2], bottom[2];
        CHECK(litryn_native_edit_bend_get(snap.interaction, i / 2, &bend) == LITRYN_OK &&
              litryn_native_edit_stop_ends(snap.interaction, geometry.identity, i, ends) ==
                  LITRYN_OK &&
              litryn_turn_point(bend.axes, bend.place, bend.anchor, stop.x, stop.top, top) ==
                  LITRYN_OK &&
              litryn_turn_point(bend.axes, bend.place, bend.anchor, stop.x, stop.bottom, bottom) ==
                  LITRYN_OK);
        CHECK(ends[0] == top[0] && ends[1] == top[1] && ends[2] == bottom[0] &&
              ends[3] == bottom[1]);
        ++checked;
        skewed += bend.axes[2] != -bend.axes[1] || bend.axes[3] != bend.axes[0];
        const double area = (double)bend.axes[0] * (double)bend.axes[3] -
                            (double)bend.axes[1] * (double)bend.axes[2];
        if (!points || i % 2 || area < 0.1 * 18446744073709551616.0 || cell.right - cell.left < 64)
        {
            continue;
        }
        int64_t inside[2];
        CHECK(litryn_turn_point(bend.axes, bend.place, bend.anchor,
                                cell.left + (cell.right - cell.left) / 4,
                                (cell.top + cell.bottom) / 2, inside) == LITRYN_OK);
        litryn_native_edit_hit hit;
        CHECK(litryn_native_edit_frame_point(snap.interaction, geometry.identity, cell.target,
                                             SIZE_MAX, cell.page, inside[0], inside[1],
                                             &hit) == LITRYN_OK);
        /* Where turned cells overlap (gravity near a path's end), the point may be ambiguous. */
        hits += hit.outcome == LITRYN_NATIVE_EDIT_CARET && hit.stop.line == cell.line;
        ++tried;
    }
    CHECK(checked > 16 && (!points || (hits > 4 && 2 * hits > tried)) && (skewed > 0) == sheared);
    return true;
}

/* The nth stop of the current capture standing on a turned (bent) cell, its ends and its bend. */
static bool bent_stop(litryn_editor_session *session, size_t nth, litryn_live_edit_target *out,
                      litryn_native_edit_stop *stop, litryn_native_edit_bend *bend)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
    for (size_t i = 0; i < geometry.count * 2; ++i)
    {
        litryn_native_edit_cell cell;
        CHECK(litryn_native_edit_read_cell(snap.interaction, i / 2, &cell) == LITRYN_OK);
        if (!cell.bent || cell.suppressed ||
            litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, stop) !=
                LITRYN_OK ||
            nth--)
        {
            continue;
        }
        CHECK(litryn_native_edit_bend_get(snap.interaction, i / 2, bend) == LITRYN_OK);
        *out = (litryn_live_edit_target){.epoch = snap.epoch,
                                         .generation = snap.generation,
                                         .revision = snap.revision,
                                         .attempt = snap.attempt,
                                         .publication = snap.publication,
                                         .evaluation = geometry.identity.evaluation,
                                         .resources = geometry.identity.resources,
                                         .target = stop->target,
                                         .anchor = i,
                                         .focus = i};
        return true;
    }
    CHECK(false);
    return false;
}

/* Every turned stop's ends in the session equal a cold session's on the same bytes: no bend is
 * kept from an earlier layout. */
static bool bends_equal_cold(litryn_editor_session *session)
{
    size_t length = 0;
    const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    litryn_editor_session *cold = NULL;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1989, &policy,
                                                  bytes, length, NULL, 0, NULL,
                                                  &cold) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(cold, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    litryn_live_snapshot a, b;
    litryn_native_edit_view va, vb;
    CHECK(litryn_editor_session_snapshot(session, &a) == LITRYN_OK && a.interaction &&
          litryn_native_edit_get(a.interaction, &va) == LITRYN_OK);
    CHECK(litryn_editor_session_snapshot(cold, &b) == LITRYN_OK && b.interaction &&
          litryn_native_edit_get(b.interaction, &vb) == LITRYN_OK);
    CHECK(va.count == vb.count && va.bent == vb.bent && va.bent);
    for (size_t i = 0; i < va.count; ++i)
    {
        litryn_native_edit_cell x, y;
        CHECK(litryn_native_edit_read_cell(a.interaction, i, &x) == LITRYN_OK &&
              litryn_native_edit_read_cell(b.interaction, i, &y) == LITRYN_OK && x.bent == y.bent);
        if (!x.bent)
        {
            continue;
        }
        litryn_native_edit_bend p, q;
        litryn_i64 e[4], f[4];
        CHECK(litryn_native_edit_bend_get(a.interaction, i, &p) == LITRYN_OK &&
              litryn_native_edit_bend_get(b.interaction, i, &q) == LITRYN_OK &&
              !memcmp(&p, &q, sizeof(p)));
        CHECK(litryn_native_edit_stop_ends(a.interaction, va.identity, 2 * i, e) == LITRYN_OK &&
              litryn_native_edit_stop_ends(b.interaction, vb.identity, 2 * i, f) == LITRYN_OK &&
              !memcmp(e, f, sizeof(e)));
    }
    litryn_editor_session_destroy(cold);
    CHECK(!memory.live_count);
    return true;
}

/* One visual edit at a target (a range when anchor and focus differ), committed and composed,
 * equal to cold, its turned stops too. */
static bool path_edit(litryn_editor_session *session, litryn_live_edit_target target,
                      litryn_live_edit_action action, const char *text, size_t sequence)
{
    litryn_editor_command c = {.sequence = sequence,
                               .revision = litryn_editor_session_state(session).revision,
                               .kind = LITRYN_EDITOR_VISUAL_EDIT,
                               .target = target,
                               .action = action,
                               .text = text,
                               .length = text ? strlen(text) : 0};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY &&
          equals_cold(session, &report) && bends_equal_cold(session));
    return true;
}

/* A caret on a path: the stops of a line along an arc stand at their
 * glyphs' edges turned with them (the caret's ends its unturned ends through its cell's bend, at
 * right angles to its turn and as long as its line is deep); a point on a turned glyph finds a
 * caret on that line, Right and Left move along the path and Up and Down leave it for the lines
 * before and after; the side flipped and back, and typing, Backspace, Delete and a selection's
 * deletion at stops on the path, each commit and equal cold, every turned stop where a cold layout
 * puts it, with and without the worker's reuse verified. */
static bool path_text_caret(void)
{
#define PC_PARAGRAPH \
    "The harbour is sheltered by two breakwaters, and between their heads the fairway is buoyed " \
    "on both sides."
    static const char source[] =
        "\\style(b,leading:15pt)\n"
        "\\let(arc: \\path{\\move(x: 0in, y: 1in) \\to(x: 3in, y: 1in, via: (x: 1.5in, y: 0in))})\n"
        "\\page(p1,width:4in,height:4in){\n\\frame(a,x:0.5in,y:0.5in,width:3in,height:0.5in)\n"
        "\\frame(b,x:0.5in,y:1.5in,along: arc)\n"
        "\\frame(c,x:0.5in,y:3in,width:3in,height:0.8in)\n}\n"
        "\\story(s,through:[a,b,c]){" PC_PARAGRAPH "\n\n" PC_PARAGRAPH "}\n";
#undef PC_PARAGRAPH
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
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1988, &policy,
                                                      source, sizeof(source) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY &&
              equals_cold(session, &report));
        litryn_live_snapshot snap;
        CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction);
        litryn_native_edit_view geometry;
        CHECK(litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK &&
              geometry.bent > 8);
        /* Each bent stop's ends: its unturned ends through its bend, square to its turn. */
        size_t checked = 0;
        for (size_t i = 0; i < geometry.count * 2; ++i)
        {
            litryn_native_edit_cell cell;
            CHECK(litryn_native_edit_read_cell(snap.interaction, i / 2, &cell) == LITRYN_OK);
            litryn_native_edit_stop stop;
            if (!cell.bent || cell.suppressed ||
                litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) !=
                    LITRYN_OK)
            {
                continue;
            }
            litryn_native_edit_bend bend;
            litryn_i64 ends[4];
            int64_t top[2], bottom[2];
            CHECK(litryn_native_edit_bend_get(snap.interaction, i / 2, &bend) == LITRYN_OK &&
                  litryn_native_edit_stop_ends(snap.interaction, geometry.identity, i, ends) ==
                      LITRYN_OK &&
                  litryn_turn_point(bend.axes, bend.place, bend.anchor, stop.x, stop.top, top) ==
                      LITRYN_OK &&
                  litryn_turn_point(bend.axes, bend.place, bend.anchor, stop.x, stop.bottom,
                                    bottom) == LITRYN_OK);
            CHECK(ends[0] == top[0] && ends[1] == top[1] && ends[2] == bottom[0] &&
                  ends[3] == bottom[1]);
            const double tx = (double)bend.axes[0] / 4294967296.0,
                         ty = (double)bend.axes[1] / 4294967296.0;
            const double dx = (double)(ends[2] - ends[0]), dy = (double)(ends[3] - ends[1]);
            const double depth = (double)(stop.bottom - stop.top);
            CHECK(fabs(tx * dx + ty * dy) < 1e-6 * depth &&
                  fabs(sqrt(dx * dx + dy * dy) - depth) < 4.0 && bend.axes[2] == -bend.axes[1] &&
                  bend.axes[3] == bend.axes[0]);
            ++checked;
        }
        CHECK(checked > 16);
        if (!mode)
        {
            /* A point at a turned cell's centre lands on its line, and Right moves to the next
             * stop along the path. */
            litryn_live_edit_target at;
            litryn_native_edit_stop stop;
            litryn_native_edit_bend bend;
            CHECK(bent_stop(session, 6, &at, &stop, &bend));
            litryn_native_edit_cell cell;
            CHECK(litryn_native_edit_read_cell(snap.interaction, stop.id / 2, &cell) == LITRYN_OK);
            int64_t centre[2];
            CHECK(litryn_turn_point(bend.axes, bend.place, bend.anchor,
                                    cell.left + (cell.right - cell.left) / 4,
                                    (cell.top + cell.bottom) / 2, centre) == LITRYN_OK);
            litryn_native_edit_hit hit;
            CHECK(litryn_native_edit_frame_point(snap.interaction, geometry.identity, cell.target,
                                                 SIZE_MAX, cell.page, centre[0], centre[1],
                                                 &hit) == LITRYN_OK &&
                  hit.outcome == LITRYN_NATIVE_EDIT_CARET && hit.stop.line == cell.line &&
                  hit.stop.logical == cell.start);
            CHECK(litryn_native_edit_move(snap.interaction, geometry.identity, stop.id,
                                          LITRYN_NATIVE_EDIT_RIGHT, stop.x, &hit) == LITRYN_OK &&
                  hit.outcome == LITRYN_NATIVE_EDIT_CARET && hit.stop.line == cell.line &&
                  hit.stop.x > stop.x);
            CHECK(litryn_native_edit_move(snap.interaction, geometry.identity, stop.id,
                                          LITRYN_NATIVE_EDIT_LEFT, stop.x, &hit) == LITRYN_OK &&
                  hit.outcome == LITRYN_NATIVE_EDIT_CARET && hit.stop.line == cell.line &&
                  hit.stop.x < stop.x);
            /* Up and Down leave the path's one line for the lines before and after it. */
            CHECK(litryn_native_edit_move(snap.interaction, geometry.identity, stop.id,
                                          LITRYN_NATIVE_EDIT_UP, stop.x, &hit) == LITRYN_OK &&
                  hit.outcome == LITRYN_NATIVE_EDIT_CARET && hit.stop.line < cell.line);
            CHECK(litryn_native_edit_move(snap.interaction, geometry.identity, stop.id,
                                          LITRYN_NATIVE_EDIT_DOWN, stop.x, &hit) == LITRYN_OK &&
                  hit.outcome == LITRYN_NATIVE_EDIT_CARET && hit.stop.line > cell.line);
            /* Home and End: the path's one line's first and last positions, every stop on it
             * between them, each again where it is. */
            litryn_native_edit_hit home, end;
            CHECK(litryn_native_edit_line_edge(snap.interaction, geometry.identity, stop.id, false,
                                               &home) == LITRYN_OK &&
                  home.outcome == LITRYN_NATIVE_EDIT_CARET && home.stop.line == cell.line &&
                  !home.stop.after && home.stop.logical < stop.logical);
            CHECK(litryn_native_edit_line_edge(snap.interaction, geometry.identity, stop.id, true,
                                               &end) == LITRYN_OK &&
                  end.outcome == LITRYN_NATIVE_EDIT_CARET && end.stop.line == cell.line &&
                  end.stop.after && end.stop.logical > stop.logical);
            for (size_t i = 0; i < geometry.count * 2; ++i)
            {
                litryn_native_edit_stop s;
                if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &s) ==
                        LITRYN_OK &&
                    s.target == cell.target && s.line == cell.line)
                {
                    CHECK(s.logical >= home.stop.logical && s.logical <= end.stop.logical);
                }
            }
            CHECK(litryn_native_edit_line_edge(snap.interaction, geometry.identity, end.stop.id,
                                               true, &hit) == LITRYN_OK &&
                  hit.stop.id == end.stop.id);
            CHECK(litryn_native_edit_line_edge(snap.interaction, geometry.identity, home.stop.id,
                                               false, &hit) == LITRYN_OK &&
                  hit.stop.id == home.stop.id);
        }
        /* Its side flipped from the inspector, its alignment set to the ascender line and back, and
         * each effect: every turned stop stands where a cold layout puts it, and under skew and
         * gravity its caret ends are its unturned ends through its bend, a point inside a cell of
         * some area landing on its line. */
        static const char *const flips[9] = {"bottom", "top",   "ascender", "baseline", "skew",
                                             "ribbon", "stair", "gravity",  "rainbow"};
        for (int side = 0; side < 9; ++side)
        {
            litryn_editor_command c = {.sequence = 900 + (size_t)side,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_BOX_EDIT,
                                       .furniture_field = side < 2   ? 13
                                                          : side < 4 ? 14
                                                                     : 15,
                                       .text = flips[side],
                                       .length = strlen(flips[side])};
            c.style = "b";
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report) &&
                  bends_equal_cold(session));
            if (side >= 4 && side < 8)
            {
                /* Point queries are the session's where the worker does not answer them. */
                CHECK(bent_carets(session, side < 6, side < 7 && !mode));
            }
        }
        CHECK(bytes_are(session, source));
        size_t sequence = 1000;
        litryn_live_edit_target at;
        litryn_native_edit_stop stop;
        litryn_native_edit_bend bend;
        CHECK(bent_stop(session, 4, &at, &stop, &bend));
        CHECK(path_edit(session, at, LITRYN_LIVE_EDIT_REPLACE_RANGE, "Quay ", sequence++));
        /* Backspace and Delete as the editor sends them: the stop beside the caret by native
         * adjacency, and the text between replaced by nothing. */
        for (int forward = 0; forward < 2; ++forward)
        {
            CHECK(bent_stop(session, 10, &at, &stop, &bend));
            CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK);
            CHECK(litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
            litryn_native_edit_hit beside;
            CHECK(litryn_native_edit_adjacent(snap.interaction, geometry.identity, stop.id,
                                              forward != 0, &beside) == LITRYN_OK &&
                  beside.outcome == LITRYN_NATIVE_EDIT_CARET && beside.stop.line == stop.line);
            if (forward)
            {
                at.focus = beside.stop.id;
            }
            else
            {
                at.anchor = beside.stop.id;
            }
            CHECK(path_edit(session, at, LITRYN_LIVE_EDIT_REPLACE_RANGE, "", sequence++));
        }
        /* A selection along the path, deleted by typing over it. */
        litryn_live_edit_target to;
        CHECK(bent_stop(session, 2, &at, &stop, &bend) &&
              bent_stop(session, 14, &to, &stop, &bend));
        at.focus = to.focus;
        CHECK(path_edit(session, at, LITRYN_LIVE_EDIT_REPLACE_RANGE, "", sequence++));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_reference(session, &report));
        for (size_t k = 0; k < 4; ++k)
        {
            litryn_editor_command undo = {.sequence = sequence++,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_UNDO};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        }
        CHECK(bytes_are(session, source) && bends_equal_cold(session));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS a caret on a path: stops turned with their glyphs, a point, Left and Right along it "
         "and Up and Down off it, its side flipped, typing, Backspace, Delete and a selection "
         "deleted there, equal to cold, turned stops too");
    return true;
}

/* Text on a path in a turned group: its line is laid out in its
 * frame's coordinates, so its cells and bends are those of the same frame on the page, and the
 * group's transform is the frame's matrix; its caret ends go through its bends and a point inside
 * a cell finds it; Path effect from the inspector and typing on it commit equal to cold, with and
 * without the worker's reuse verified, every bend as a cold session's. */
static bool path_text_in_group_edits(void)
{
#define PG_STORY \
    "\\story(s,through:[b,c]){The harbour is sheltered by two breakwaters, and between their " \
    "heads the fairway is buoyed on both sides.}\n"
#define PG_ARC \
    "\\let(arc: \\path{\\move(x: 0in, y: 1in) \\to(x: 3in, y: 1in, via: (x: 1.5in, y: 0in))})\n"
    static const char source[] =
        PG_ARC "\\page(p1,width:5in,height:5in){\n\\group(x:0.25in,y:0.5in,rotation:20deg){"
               "\\frame(b,x:0.5in,y:0.5in,along: arc)}\n"
               "\\frame(c,x:0.5in,y:3in,width:3in,height:1.5in)\n}\n" PG_STORY;
    static const char plain[] =
        PG_ARC "\\page(p1,width:5in,height:5in){\n"
               "\\frame(b,x:0.5in,y:0.5in,along: arc)\n"
               "\\frame(c,x:0.5in,y:3in,width:3in,height:1.5in)\n}\n" PG_STORY;
#undef PG_ARC
#undef PG_STORY
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    /* The same frame on the page: its bends. */
    litryn_native_edit_bend expected[64];
    size_t expected_count = 0;
    {
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1990, &policy,
                                                      plain, sizeof(plain) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        litryn_live_snapshot snap;
        litryn_native_edit_view geometry;
        CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
              litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
        for (size_t i = 0; i < geometry.count && expected_count < 64; ++i)
        {
            litryn_native_edit_cell cell;
            CHECK(litryn_native_edit_read_cell(snap.interaction, i, &cell) == LITRYN_OK);
            if (cell.bent)
            {
                CHECK(litryn_native_edit_bend_get(snap.interaction, i,
                                                  &expected[expected_count++]) == LITRYN_OK);
            }
        }
        CHECK(expected_count > 8);
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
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
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1991, &policy,
                                                      source, sizeof(source) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY &&
              equals_cold(session, &report) && bends_equal_cold(session));
        {
            litryn_live_snapshot snap;
            litryn_native_edit_view geometry;
            CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
                  litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
            size_t bent = 0;
            for (size_t i = 0; i < geometry.count; ++i)
            {
                litryn_native_edit_cell cell;
                litryn_native_edit_bend bend;
                CHECK(litryn_native_edit_read_cell(snap.interaction, i, &cell) == LITRYN_OK);
                if (!cell.bent)
                {
                    continue;
                }
                CHECK(bent < expected_count &&
                      litryn_native_edit_bend_get(snap.interaction, i, &bend) == LITRYN_OK &&
                      !memcmp(&bend, &expected[bent], sizeof(bend)));
                ++bent;
            }
            CHECK(bent == expected_count);
        }
        CHECK(bent_carets(session, false, !mode));
        litryn_editor_command c = {.sequence = 2,
                                   .revision = litryn_editor_session_state(session).revision,
                                   .kind = LITRYN_EDITOR_BOX_EDIT,
                                   .furniture_field = 15,
                                   .text = "skew",
                                   .length = 4};
        c.style = "b";
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report) &&
              bends_equal_cold(session));
        size_t length = 0;
        CHECK(strstr((const char *)litryn_editor_session_bytes(session, &length),
                     "along: arc,path-effect: skew)"));
        CHECK(bent_carets(session, true, !mode));
        litryn_live_edit_target at;
        litryn_native_edit_stop stop;
        litryn_native_edit_bend bend;
        CHECK(bent_stop(session, 4, &at, &stop, &bend));
        CHECK(path_edit(session, at, LITRYN_LIVE_EDIT_REPLACE_RANGE, "Quay ", 3));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_reference(session, &report));
        for (size_t k = 0; k < 2; ++k)
        {
            litryn_editor_command undo = {.sequence = 4 + k,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_UNDO};
            CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        }
        CHECK(bytes_are(session, source));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS text on a path in a group: its bends the same frame's on the page, caret ends and "
         "points through them, Path effect and typing equal to cold");
    return true;
}

/* A wrap on a later page of a threaded story: the paragraphs ahead of it are searched with
 * their window's states merged and those that may meet it in full; typing and paragraph breaks on
 * the first page move text across the wrap, the shape moves on its page and its wrap changes, each
 * equal to cold, with and without the worker's reuse verified, and to the complete search. The
 * same with footnotes: marks on the first pages and beside the wrap, moved across the page
 * break and the wrap by the same edits, their windows opened beside the notes. */
static bool text_wrap_windows_follow_edits(void)
{
#define WW_PARAGRAPH \
    "The harbour is sheltered by two breakwaters, and between their heads the fairway is buoyed " \
    "on both sides, red cans to port and green cones to starboard going in."
#define WW_NOTED \
    "The harbour is sheltered by two breakwaters\\footnote{The north one runs out from the " \
    "lighthouse.}, and between their heads the fairway is buoyed on both sides, red cans to port " \
    "and green cones to starboard going in."
#define WW_PAGE(n) \
    "\\page(p" #n ",width:3in,height:3in){\n\\frame(f" #n ",x:0.25in,y:0.25in,width:2.5in," \
    "height:2.5in)"
#define WW_PAGES(wrap) \
    "\\style(b,leading:15pt)\n" WW_PAGE(1) "}\n" WW_PAGE( \
        2) "\n\\rectangle(x:1.5in,y:1in,width:1.2in," \
           "height:0.8in,fill:(r:200,g:180,b:150)," \
           "wrap:" wrap ")\n}\n" WW_PAGE(3) "}\n"
    static const char *const sources[] = {
        WW_PAGES("bounds") "\\story(s,through:[f1,f2,f3]){" WW_PARAGRAPH "\n\n" WW_PARAGRAPH
                           "\n\n" WW_PARAGRAPH "\n\n" WW_PARAGRAPH "\n\n" WW_PARAGRAPH
                           "\n\n" WW_PARAGRAPH "\n\n" WW_PARAGRAPH "}\n",
        WW_PAGES("bounds") "\\story(s,through:[f1,f2,f3]){" WW_PARAGRAPH "\n\n" WW_NOTED
                           "\n\n" WW_PARAGRAPH "\n\n" WW_NOTED "\n\n" WW_PARAGRAPH "\n\n" WW_NOTED
                           "}\n",
        WW_PAGES("bounds") "\\story(s,through:[f1,f2,f3]){" WW_NOTED "\n\n" WW_PARAGRAPH
                           "\n\n" WW_PARAGRAPH "\n\n" WW_NOTED "\n\n" WW_PARAGRAPH "\n\n" WW_NOTED
                           "}\n"};
#undef WW_PAGES
#undef WW_PAGE
#undef WW_PARAGRAPH
#undef WW_NOTED
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    for (size_t run = 0; run < 2 * (sizeof(sources) / sizeof(sources[0])); ++run)
    {
        const bool mode = run % 2 != 0;
        const char *const source = sources[run / 2];
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        if (mode)
        {
            policy.native = &worker;
        }
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1986, &policy,
                                                      source, strlen(source), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        CHECK(equals_cold(session, &report));
        CHECK(equals_reference(session, &report));
        size_t sequence = 1;
        /* Words and paragraph breaks at the story's start push every later line down. */
        static const char *const typed[] = {"Inside ", "the quay ", "and the slipway "};
        for (size_t k = 0; k < 3; ++k)
        {
            CHECK(type_at(session, 0, 0, typed[k], sequence++));
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            litryn_live_edit_target caret;
            CHECK(caret_at(session, 0, &caret));
            litryn_editor_command c = {.sequence = sequence++,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                       .target = caret,
                                       .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        }
        CHECK(equals_reference(session, &report));
        for (size_t k = 0; k < 6; ++k)
        {
            litryn_editor_command undo = {.sequence = sequence++,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_UNDO};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        }
        CHECK(bytes_are(session, source));
        /* The shape moved up its page and down again, then jumped over. */
        CHECK(table_source_edit(session, "x:1.5in,y:1in", "x:1.5in,y:0.3in", sequence++, &report));
        CHECK(equals_reference(session, &report));
        /* Beside footnotes not as low: there it would reach into their area (3159). */
        const char *const low = run < 2 ? "x:0.25in,y:1.9in" : "x:0.25in,y:1.2in";
        CHECK(table_source_edit(session, "x:1.5in,y:0.3in", low, sequence++, &report));
        CHECK(table_source_edit(session, "wrap:bounds", "wrap:jump", sequence++, &report));
        CHECK(equals_reference(session, &report));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS a wrap on a later page: the paragraphs ahead of it merge their window, beside "
         "footnotes too, edits across it equal cold and the complete search");
    return true;
}

/* An object at its column's top beside a wrap: it moves only the lines written before it,
 * none of which the wrap lower in the column meets; words typed at the story's start move them
 * and the object's anchor line on, each equal to cold with and without the worker's reuse
 * verified and to the complete search; the anchor set to bottom would move the lines beside the
 * wrap up (3160), which stands in: the text is set as if no wrap reached it, equal to cold, the
 * problem listed at the object, until Undo. */
static bool edge_objects_beside_wrap(void)
{
#define EW_PARAGRAPH \
    "The harbour is sheltered by two breakwaters, and between their heads the fairway is buoyed " \
    "on both sides, red cans to port and green cones to starboard going in."
    static const char source[] =
        "\\style(b,leading:15pt)\n\\artwork(tag){\\rectangle(x:0in,y:0in,width:1in,height:0.5in,"
        "fill:(r:90,g:120,b:200))}\n\\page(p1,width:4in,height:4in){\n\\frame(f1,x:0.25in,"
        "y:0.25in,width:3.5in,height:3.5in)\n\\rectangle(x:2.2in,y:2.6in,width:1.5in,height:0.6in,"
        "fill:(r:200,g:180,b:150),wrap:bounds)\n}\n\\page(p2,width:4in,height:4in){\n"
        "\\frame(f2,x:0.25in,y:0.25in,width:3.5in,height:3.5in)\n}\n\\story(s,through:[f1,f2])"
        "{" EW_PARAGRAPH "\n\n\\group(anchor:top,width:1in,height:0.5in){\\tag}\n\n" EW_PARAGRAPH
        "\n\n" EW_PARAGRAPH "\n\n" EW_PARAGRAPH "}\n";
#undef EW_PARAGRAPH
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
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1987, &policy,
                                                      source, sizeof(source) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report) &&
              equals_reference(session, &report));
        size_t sequence = 1;
        static const char *const typed[] = {"Inside ", "the quay ", "and the slipway "};
        for (size_t k = 0; k < 3; ++k)
        {
            CHECK(type_at(session, 0, 0, typed[k], sequence++));
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        }
        CHECK(equals_reference(session, &report));
        for (size_t k = 0; k < 3; ++k)
        {
            litryn_editor_command undo = {.sequence = sequence++,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_UNDO};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        }
        CHECK(bytes_are(session, source));
        /* At the bottom the lines written after it, beside the wrap, would move up: the text is
         * set as if no wrap reached it, the problem at the object. */
        size_t length = 0;
        const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
        const char *found = strstr(bytes, "anchor:top");
        CHECK(found);
        const size_t at = (size_t)(found - bytes);
        const litryn_editor_source_change change = {at, at + 10, "anchor:bottom", 13};
        litryn_editor_command edit = {.sequence = sequence++,
                                      .revision = litryn_editor_session_state(session).revision,
                                      .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                      .changes = &change,
                                      .count = 1};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &edit, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        litryn_editor_problem listed[8];
        const size_t count = litryn_editor_session_problems_from(session, 0, listed, 8);
        bool stood = false;
        for (size_t i = 0; i < count; ++i)
        {
            stood |= listed[i].code == 3160 && listed[i].from <= at - 7 && at < listed[i].to;
        }
        CHECK(stood);
        litryn_editor_command undo = {.sequence = sequence++,
                                      .revision = litryn_editor_session_state(session).revision,
                                      .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        CHECK(bytes_are(session, source));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts(
        "PASS an object at its column's top beside a wrap: typing moves it and the lines it moves, "
        "equal to cold and the complete search; at the bottom, beside the wrap, set as if no "
        "wrap reached it");
    return true;
}

/* Strikes, underlines and overlines on text bent onto a path (LANGUAGE §5): typing in a struck
 * word, a line added, its dashes and paint changed, the path's effect and side changed, the path
 * itself moved and a link added, a second page's ruled line on an ellipse beside them, each proof
 * byte-identical to a cold open of the same bytes, with plans and pages reused and verified and
 * without reuse, and each edit changing it. */
static bool path_rules_editing(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
        "\\document(style:basic)\n"
        "\\let(dusk:\\linear-gradient([(r:255,g:150,b:60),(r:150,g:70,b:230)]))\n"
        "\\story(s,through:[f,g]){Round the \\strike{basin} and \\format(underline:(paint:dusk)){"
        "along the quay}\n\n\\underline{Kept} on the \\strike{second} page}\n"
        "\\page(p,width:5in,height:4in){\n"
        "\\frame(f,x:0.5in,y:0.5in,along:\\path{\\move(x:0in,y:2in) "
        "\\to(x:4in,y:2in,via:(x:2in,y:0in))})}\n"
        "\\page(q,width:5in,height:4in){\n"
        "\\frame(g,x:0.5in,y:0.5in,along:\\ellipse(width:3in,height:2in))}\n";
    static const char *const edits[][2] = {
        {"\\strike{basin}", "\\strike{wide basin}"},
        {"Round the", "\\format(overline:(dash:[2pt,1pt])){Round} the"},
        {"dash:[2pt,1pt]", "dash:[3pt,1pt],paint:dusk"},
        {"via:(x:2in,y:0in))})", "via:(x:2in,y:0in))},path-effect:skew)"},
        {"path-effect:skew", "path-effect:gravity,path-side:bottom"},
        {"via:(x:2in,y:0in)", "via:(x:2in,y:0.5in)"},
        {"\\strike{wide basin}", "\\link(\"https://example.org\"){\\strike{wide basin}}"}};
    const litryn_live_native_policy saved = session_native;
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        session_native = saved;
        session_native.reuse_plans = reuse;
        session_native.verify_pages = reuse;
        litryn_live_policy policy = session_policy();
        litryn_editor_session *s = NULL;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 2246 + reuse,
                                                      &policy, source, sizeof(source) - 1, NULL, 0,
                                                      NULL, &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        litryn_vector proofs[8] = {0};
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, false, &proofs[0]) == LITRYN_OK);
        for (size_t k = 0; k < 7; ++k)
        {
            CHECK(table_source_edit(s, edits[k][0], edits[k][1], k + 1, &report));
            CHECK(pdf_equals_cold(s, &report, &policy) && equals_cold(s, &report));
            CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true,
                                              SIZE_MAX, 64 * 1024 * 1024, false,
                                              &proofs[k + 1]) == LITRYN_OK);
            CHECK(proofs[k].length != proofs[k + 1].length ||
                  memcmp(proofs[k].data, proofs[k + 1].data, proofs[k + 1].length));
        }
        for (size_t i = 0; i < 8; ++i)
        {
            litryn_vector_destroy(&proofs[i]);
        }
        litryn_editor_session_destroy(s);
    }
    session_native = saved;
    return true;
}

/* Paragraph boxes on text bent onto a path (LANGUAGE §5, §6): typing in a boxed word, the box's
 * fill made a gradient, its stroke given a top edge alone, its corner and box-width changed, the
 * path's effect and side changed, the path moved and the thread's second frame given the box's end,
 * each proof byte-identical to a cold open of the same bytes, with plans and pages reused and
 * verified and without reuse, and each edit changing it. */
static bool path_boxes_editing(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
        "\\document(style:basic)\n"
        "\\let(dusk:\\linear-gradient([(r:255,g:150,b:60),(r:150,g:70,b:230)]))\n"
        "\\style(boxed,fill:(r:220,g:220,b:200),stroke:(paint:(r:0,g:0,b:120),width:1pt),"
        "inset:3pt)\n"
        "\\story(s,through:[f,g]){\\block(boxed){Round the basin and on}\n\n"
        "Second page text}\n"
        "\\page(p,width:5in,height:4in){\n"
        "\\frame(f,x:0.5in,y:0.5in,along:\\path{\\move(x:0in,y:2in) "
        "\\to(x:4in,y:2in,via:(x:2in,y:0in))})}\n"
        "\\page(q,width:5in,height:4in){\n"
        "\\frame(g,x:0.5in,y:0.5in,along:\\ellipse(width:3in,height:2in))}\n";
    static const char *const edits[][2] = {
        {"Round the basin", "Round the wide basin"},
        {"fill:(r:220,g:220,b:200)", "fill:dusk"},
        {"stroke:(paint:(r:0,g:0,b:120),width:1pt)", "stroke:(top:(paint:dusk,width:2pt))"},
        {"inset:3pt)", "inset:3pt,corner:4pt,box-width:text)"},
        {"via:(x:2in,y:0in))})", "via:(x:2in,y:0in))},path-effect:skew,path-side:bottom)"},
        {"via:(x:2in,y:0in)", "via:(x:2in,y:0.5in)"},
        {"and on}\n\nSecond page text}", "and on\n\nSecond page text}}"}};
    const litryn_live_native_policy saved = session_native;
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        session_native = saved;
        session_native.reuse_plans = reuse;
        session_native.verify_pages = reuse;
        litryn_live_policy policy = session_policy();
        litryn_editor_session *s = NULL;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 2248 + reuse,
                                                      &policy, source, sizeof(source) - 1, NULL, 0,
                                                      NULL, &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        litryn_vector proofs[8] = {0};
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, false, &proofs[0]) == LITRYN_OK);
        for (size_t k = 0; k < 7; ++k)
        {
            CHECK(table_source_edit(s, edits[k][0], edits[k][1], k + 1, &report));
            CHECK(pdf_equals_cold(s, &report, &policy) && equals_cold(s, &report));
            CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true,
                                              SIZE_MAX, 64 * 1024 * 1024, false,
                                              &proofs[k + 1]) == LITRYN_OK);
            CHECK(proofs[k].length != proofs[k + 1].length ||
                  memcmp(proofs[k].data, proofs[k + 1].data, proofs[k + 1].length));
        }
        for (size_t i = 0; i < 8; ++i)
        {
            litryn_vector_destroy(&proofs[i]);
        }
        litryn_editor_session_destroy(s);
    }
    session_native = saved;
    return true;
}

/* Outline wraps across a frame's columns: an ellipse's in the first of two columns and a
 * triangle's across the gutter, so each column reads its own outlines and none another's (the
 * first column's rings once made the second read them as its shape); typing, paragraph breaks,
 * the ellipse moved and set to its bounds, each undone with Undo, equal to cold under the session's
 * policy and the editor worker's, and to the complete search. */
static bool outline_wraps_across_columns(void)
{
#define OC_PARAGRAPH \
    "The pilots board outside the breakwater heads in all but the worst weather, the launch " \
    "waiting in the lee of the north head until the ship has slowed to take it alongside."
    static const char source[] =
        "\\style(b,leading:15pt)\n"
        "\\page(p1,width:6in,height:5in){\n"
        "\\frame(a,x:0.5in,y:0.5in,width:5in,height:4in,columns:2,gutter:0.25in)\n"
        "\\ellipse(x:0.5in,y:1in,width:1.25in,height:1.5in,fill:black,wrap:outline,"
        "wrap-gap:2mm)\n"
        "\\path(x:3in,y:2.75in,fill:black,wrap:outline,wrap-gap:1mm){\\to(x:0.5in,y:1in)\n"
        "\\to(x:-0.5in,y:1in) \\close}\n"
        "\\line(x:0.5in,y:4.4in,to:(x:1in,y:0in),stroke:black)\n}\n"
        "\\story(s,through:[a]){" OC_PARAGRAPH "\n\n" OC_PARAGRAPH "\n\n" OC_PARAGRAPH
        "\n\n" OC_PARAGRAPH "\n\n" OC_PARAGRAPH "\n\n" OC_PARAGRAPH "}\n";
#undef OC_PARAGRAPH
    for (int mode = 0; mode < 3; ++mode)
    {
        litryn_live_native_policy worker = worker_policy(mode == 1);
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        if (mode)
        {
            policy.native = &worker;
        }
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1996, &policy,
                                                      source, sizeof(source) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(equals_cold(session, &report) && equals_reference(session, &report));
        size_t sequence = 1;
        CHECK(type_at(session, 0, 0, "Inside the quay ", sequence++));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        litryn_live_edit_target caret;
        CHECK(caret_at(session, 0, &caret));
        litryn_editor_command c = {.sequence = sequence++,
                                   .revision = litryn_editor_session_state(session).revision,
                                   .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                   .target = caret,
                                   .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        CHECK(equals_reference(session, &report));
        CHECK(undo_step(session, sequence++, false, &report));
        CHECK(undo_step(session, sequence++, false, &report));
        CHECK(table_source_edit(session, "\\ellipse(x:0.5in,y:1in", "\\ellipse(x:1in,y:1.5in",
                                sequence++, &report));
        CHECK(equals_reference(session, &report));
        CHECK(undo_step(session, sequence++, false, &report));
        CHECK(table_source_edit(session, "fill:black,wrap:outline,wrap-gap:2mm",
                                "fill:black,wrap:bounds,wrap-gap:2mm", sequence++, &report));
        CHECK(undo_step(session, sequence++, false, &report));
        CHECK(undo_step(session, sequence++, true, &report));
        CHECK(undo_step(session, sequence++, false, &report));
        /* From the shape inspector: Around its box, then Around its outline again, one edit
         * each. */
        CHECK(field_command(session, "#1", WRAP, "bounds", sequence++, &report));
        size_t at = 0;
        CHECK(strstr((const char *)litryn_editor_session_bytes(session, &at),
                     "fill:black,wrap:bounds,wrap-gap:2mm"));
        CHECK(field_command(session, "#1", WRAP, "outline", sequence++, &report));

        /* The line has no outline to follow, and no wrap whose side or gap could be set; a frame
         * wraps nothing. */
        static const struct
        {
            const char *id;
            litryn_publishing_tree_field field;
            const char *value;
            unsigned problem;
        } refused[] = {{"#3", WRAP, "outline", 3158},
                       {"#3", WRAP_SIDE, "left", 3119},
                       {"#3", WRAP_GAP, "3mm", 3119},
                       {"#0", WRAP, "bounds", 0}};

        for (size_t k = 0; k < sizeof(refused) / sizeof(*refused); ++k)
        {
            litryn_publishing_tree_request set = {.action = LITRYN_PUBLISHING_TREE_SET,
                                                  .ids = &refused[k].id,
                                                  .count = 1,
                                                  .field = refused[k].field,
                                                  .name = refused[k].value};
            c = (litryn_editor_command){.sequence = sequence++,
                                        .revision = litryn_editor_session_state(session).revision,
                                        .kind = LITRYN_EDITOR_PAGE_TREE,
                                        .tree = &set};
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status != LITRYN_OK && !receipt.update.committed);
            CHECK(receipt.refusal_problem == refused[k].problem &&
                  (receipt.tree_refusal == LITRYN_PUBLISHING_TREE_NOT_SHARED) ==
                      !refused[k].problem);
        }
        size_t length = 0;
        const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
        CHECK(length == sizeof(source) - 1 && !memcmp(bytes, source, length));
        CHECK(equals_reference(session, &report));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS outline wraps across columns: an ellipse's in the first column and a triangle's "
         "across the gutter, each column its own, through typing, moves, kind changes and Undo, "
         "equal to cold under the session's and the worker's policies and the complete search");
    return true;
}

/* Facts of the session's current publication against a cold session of the same bytes holding
 * one supplied file of `length` bytes; `same` false expects them to differ. */
static bool cold_with_file(litryn_editor_session *s, const litryn_live_report *warm_report,
                           const char *path, const litryn_vector *file, bool same)
{
    size_t length = 0;
    const unsigned char *source = litryn_editor_session_bytes(s, &length);
    litryn_live_policy policy = session_policy();
    litryn_editor_session *cold = NULL;
    litryn_live_report report;
    CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 7, &policy,
                                                  (const char *)source, length, NULL, 0, NULL,
                                                  &cold) == LITRYN_OK);
    CHECK(litryn_editor_session_library_supply(cold, path, file->data, file->length) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(cold, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    litryn_vector warm = {0}, expected = {0};
    CHECK(litryn_editor_session_facts(s, warm_report->revision, warm_report->publication,
                                      16 * 1024 * 1024, &warm) == LITRYN_OK);
    CHECK(litryn_editor_session_facts(cold, report.revision, report.publication, 16 * 1024 * 1024,
                                      &expected) == LITRYN_OK);
    const bool equal =
        warm.length == expected.length && !memcmp(warm.data, expected.data, expected.length);
    litryn_vector_destroy(&warm);
    litryn_vector_destroy(&expected);
    litryn_editor_session_destroy(cold);
    CHECK(equal == same);
    return true;
}

/* An image's outline wrap (LANGUAGE §5) follows its file's alpha, traced when the session
 * decoded the file: a 7 by 5 RGBA picture whose first row and column are clear, then other bytes
 * of the same size under the path (a grey picture whose first column alone is clear), so only
 * the outline changes, then the first again, and the picture moved, each equal to a cold session
 * of the same bytes and file, as a session's default and with the worker's plan, section and
 * page reuse, verified; the two outlines' lines differ, and differ from its bounds'. */
static bool image_outline_wraps_follow_files(void)
{
#if LITRYN_NATIVE_RASTER
    static const char source[] =
        "\\style(b,font-family:\"Tinos\",font-size:10pt,leading:13pt)\n\\document(style:b)\n"
        "\\page(p,width:5in,height:6in){\n  \\frame(f,x:0.5in,y:0.5in,width:4in,height:5in)\n"
        "  \\image(\"pic.png\",x:1.5in,y:1in,width:1.5in,wrap:outline,wrap-side:both)\n}\n"
        "\\story(s,through:[f]){The harbour is sheltered by two breakwaters, the north one "
        "running out from the lighthouse and the south one from the old customs house. Between "
        "their heads the fairway is buoyed on both sides, red cans to port and green cones to "
        "starboard going in, and the pilots keep to it on every tide. Inside, the water is deep "
        "along the quay and shoals towards the slipway, where the fishing boats are drawn up at "
        "night.}\n";
    litryn_vector first, other;
    CHECK(read_fixture(LITRYN_TEST_ROOT "/tests/png/rgba8.png", &first));
    CHECK(read_fixture(LITRYN_TEST_ROOT "/tests/png/grey-alpha8.png", &other));
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    for (int mode = 0; mode < 2; ++mode)
    {
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        if (mode)
        {
            policy.native = &worker;
        }
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 1999, &policy,
                                                      source, sizeof(source) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        CHECK(litryn_editor_session_library_supply(session, "pic.png", first.data, first.length) ==
              LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        CHECK(cold_with_file(session, &report, "pic.png", &first, true));
        CHECK(picture_source_edit(session, "wrap:outline", "wrap:bounds", 2, &report));
        litryn_vector bounds = {0};
        CHECK(litryn_editor_session_facts(session, report.revision, report.publication,
                                          16 * 1024 * 1024, &bounds) == LITRYN_OK);
        CHECK(picture_source_edit(session, "wrap:bounds", "wrap:outline", 3, &report));
        litryn_vector outline = {0};
        CHECK(litryn_editor_session_facts(session, report.revision, report.publication,
                                          16 * 1024 * 1024, &outline) == LITRYN_OK);
        CHECK(bounds.length != outline.length || memcmp(bounds.data, outline.data, outline.length));
        litryn_vector_destroy(&bounds);
        litryn_vector_destroy(&outline);
        CHECK(cold_with_file(session, &report, "pic.png", &first, true));
        CHECK(picture_source_edit(session, "x:1.5in,y:1in", "x:1in,y:1.25in", 4, &report));
        CHECK(cold_with_file(session, &report, "pic.png", &first, true));
        /* Other bytes of the same size under the path: their own outline, then the first's. */
        CHECK(litryn_editor_session_library_supply(session, "pic.png", other.data, other.length) ==
              LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        CHECK(cold_with_file(session, &report, "pic.png", &other, true));
        CHECK(cold_with_file(session, &report, "pic.png", &first, false));
        CHECK(litryn_editor_session_library_supply(session, "pic.png", first.data, first.length) ==
              LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        CHECK(cold_with_file(session, &report, "pic.png", &first, true));
        litryn_editor_session_destroy(session);
    }
    litryn_vector_destroy(&first);
    litryn_vector_destroy(&other);
    puts("PASS an image's outline wrap follows its file's alpha, other bytes of its size under its "
         "path and its moves, equal to cold, and differs from its bounds");
#endif
    return true;
}

/* The wrap journey's edits (tests/editor_wrap_browser.mjs) on the Text wrap example, its
 * photograph a rectangle of the same box and its star an ellipse: the office's Wrap, gap (redone)
 * and move, the post's side, the photograph's crop and the breakwater's outline set to its bounds,
 * each undone with Undo, equal to cold after every step under the session's policy and the editor
 * worker's, the last to the complete search. The session's run counts its allocations past the test
 * allocator's own table. */
static bool text_wrap_example_journey(void)
{
    FILE *file = fopen(LITRYN_TEST_ROOT "/examples/text-wrap.litryn", "rb");
    CHECK(file);
    static char example[65536], source[65536];
    const size_t length = fread(example, 1, sizeof(example) - 1, file);
    CHECK(!ferror(file) && length < sizeof(example) - 1);
    fclose(file);
    example[length] = 0;
    const char *image = strstr(example, "\\image(");
    const char *end = image ? strstr(image, "d3111\")") : NULL;
    CHECK(end);
    /* The beacon's star, a file too, an ellipse of its box wrapping its outline. */
    const char *star = strstr(end, "\\image(\"resources/star.png\"");
    const char *star_end = star ? strstr(star, "wrap-gap: 1.5mm)") : NULL;
    CHECK(star_end);
    snprintf(source, sizeof(source), "%.*s%s%.*s%s%s", (int)(image - example), example,
             "\\rectangle(x: -30mm, y: -8mm, width: 62mm, height: 40mm, wrap: bounds, "
             "wrap-gap: 2mm)",
             (int)(star - end - 7), end + 7,
             "\\ellipse(x: 56mm, y: 34mm, width: 36mm, height: 36mm, wrap: outline, "
             "wrap-gap: 1.5mm)",
             star_end + strlen("wrap-gap: 1.5mm)"));
    /* Each a source edit, the next its Undo; the gap's Undo is redone and undone again. */
    static const char *const edits[][2] = {
        {"height: 30mm, fill: sand, wrap: bounds,", "height: 30mm, fill: sand, wrap: jump,"},
        {"sand, wrap: bounds,\n             wrap-gap: 3mm)",
         "sand, wrap: bounds,\n             wrap-gap: 12pt)"},
        {"\\rectangle(x: 60mm, y: 40mm", "\\rectangle(x: 4in, y: 40mm"},
        {"wrap: bounds,\n           wrap-gap: 1.5mm)",
         "wrap: bounds, wrap-side: largest, wrap-gap: 1.5mm)"},
        {"\\group(x: 98mm, y: 80mm, width: 32mm,", "\\group(x: 104.35mm, y: 80mm, width: 25.65mm,"},
        {"y: 103mm, fill: weed, wrap: outline,", "y: 103mm, fill: weed, wrap: bounds,"},
    };
    for (int mode = 0; mode < 2; ++mode)
    {
        litryn_live_native_policy worker = worker_policy(false);
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        if (mode)
        {
            policy.native = &worker;
        }
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1997, &policy,
                                                      source, strlen(source), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(equals_cold(session, &report));
        size_t sequence = 1;
        for (size_t i = 0; i < sizeof(edits) / sizeof(edits[0]); ++i)
        {
            size_t n = 0;
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &n);
            const char *found = strstr(bytes, edits[i][0]);
            CHECK(found && !strstr(found + 1, edits[i][0]));
            CHECK(table_source_edit(session, edits[i][0], edits[i][1], sequence++, &report));
            CHECK(undo_step(session, sequence++, false, &report));
            if (i == 1)
            {
                CHECK(undo_step(session, sequence++, true, &report));
                CHECK(undo_step(session, sequence++, false, &report));
            }
        }
        size_t n = 0;
        const unsigned char *bytes = litryn_editor_session_bytes(session, &n);
        CHECK(n == strlen(source) && !memcmp(bytes, source, n));
        CHECK(equals_reference(session, &report));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    puts("PASS the wrap journey's edits on the Text wrap example, each undone, equal to cold under "
         "the session's and the worker's policies and the complete search");
    return true;
}

static bool session_cases(case_selection *selection)
{
    bool passed = true;
    SESSION_CASE(typed_and_taken_back(false));
    SESSION_CASE(typed_and_taken_back(true));
    SESSION_CASE(text_wrap_follows_edits());
    SESSION_CASE(nested_wrap_follows_edits());
    SESSION_CASE(artwork_wraps_follow_edits());
    SESSION_CASE(text_wrap_windows_follow_edits());
    SESSION_CASE(outline_wraps_follow_edits());
    SESSION_CASE(outline_wraps_across_columns());
    SESSION_CASE(image_outline_wraps_follow_files());
    SESSION_CASE(edge_objects_beside_wrap());
    SESSION_CASE(text_wrap_example_journey());
    SESSION_CASE(shaped_frames_follow_edits());
    SESSION_CASE(shaped_column_tops_follow_edits());
    SESSION_CASE(frame_alignment_follows_edits());
    SESSION_CASE(frame_alignment_left_out());
    SESSION_CASE(grown_frame_follows_edits());
    SESSION_CASE(automatic_sizes());
    SESSION_CASE(lines_between_objects());
    SESSION_CASE(page_copies_follow_edits());
    SESSION_CASE(first_baseline_follows_edits());
    SESSION_CASE(path_text_follows_edits());
    SESSION_CASE(path_text_caret());
    SESSION_CASE(path_text_in_group_edits());
    SESSION_CASE(shaped_frame_in_group_edits());
    SESSION_CASE(artwork_outline_frames_follow_edits());
    return passed;
}

/* The publication session's cases (ctest's litryn.publication_session.<subject>.K), in order:
 * editing composed with the native publication stack, each against a cold open. */
static bool publication_cases(case_selection *selection)
{
    bool passed = true;
    SESSION_CASE(unnamed_frame_typing());
    SESSION_CASE(path_rules_editing());
    SESSION_CASE(path_boxes_editing());
    return passed;
}

#undef SESSION_CASE

int main(int argc, char **argv)
{
    test_allocator_state fonts = {0};
    if (!session_fonts(&fonts))
        return 1;
    if (argc == 2 && !strcmp(argv[1], "--wrap"))
    {
        /* Text wrap alone, as the full run also runs it. */
        return text_wrap_follows_edits() && nested_wrap_follows_edits() &&
                       artwork_wraps_follow_edits() && text_wrap_windows_follow_edits() &&
                       outline_wraps_follow_edits() && outline_wraps_across_columns() &&
                       image_outline_wraps_follow_files() && edge_objects_beside_wrap() &&
                       text_wrap_example_journey()
                   ? 0
                   : 1;
    }
    if (argc == 2 && !strcmp(argv[1], "--path"))
    {
        /* Text on a path alone, as the full run also runs it. */
        return path_text_follows_edits() && path_text_caret() && path_text_in_group_edits() &&
                       shaped_frame_in_group_edits() && artwork_outline_frames_follow_edits() &&
                       path_rules_editing() && path_boxes_editing()
                   ? 0
                   : 1;
    }
    return run_case_lists(argc, argv, session_cases, publication_cases, &fonts);
}
