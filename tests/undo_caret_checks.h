#ifndef LITRYN_UNDO_CARET_CHECKS_H
#define LITRYN_UNDO_CARET_CHECKS_H
/* Paragraph session checks for caret and page restoration through history. */

/* The stop the publication relocates to, its pages those of the same bytes laid out cold. */
static bool stop_and_page(litryn_editor_session *session, size_t *stop)
{
    litryn_live_report report;
    CHECK(relocated_stop(session, stop));
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
    return true;
}

/* `c` executed, undone and redone, and undone again: the stops of the publications after the edit
 * (`stops[0]`), its Undo and its Redo. `c` itself refused does nothing (`*done` false). */
static bool edit_and_undo(litryn_editor_session *session, size_t *sequence, litryn_editor_command c,
                          const char *source, bool *done, size_t stops[3])
{
    c.sequence = (*sequence)++;
    c.revision = litryn_editor_session_state(session).revision;
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
    *done = receipt.status == LITRYN_OK && receipt.update.committed;
    if (!*done)
    {
        return true;
    }
    CHECK(relocated_stop(session, &stops[0]));
    CHECK(undo_once(session, sequence) && bytes_are(session, source));
    CHECK(stop_and_page(session, &stops[1]));
    const litryn_editor_command redo = {.sequence = (*sequence)++,
                                        .revision = litryn_editor_session_state(session).revision,
                                        .kind = LITRYN_EDITOR_REDO};
    CHECK(litryn_editor_session_execute(session, &redo, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    CHECK(stop_and_page(session, &stops[2]));
    CHECK(undo_once(session, sequence) && bytes_are(session, source));
    size_t again;
    CHECK(stop_and_page(session, &again) && again == stops[1]);
    return true;
}

/* Undo of Enter, typing, a deletion and a paste at every place of these texts returns the caret
 * to that place, and Redo to where the edit left it (EDITING "Undo and Redo"): also before a text's
 * first `\strong{...}`, `\heading{...}` or `\list{...}`, whose header has no stop. Undo of a
 * setting, though text follows it, moves no caret. The pages after each are the cold ones. */
static bool undo_caret_cases(case_selection *selection)
{
#define HEAD \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n\\document(style: basic)\n" \
    "\\paginate(t,width:3in,height:4in,margin:0.5in){"
    static const char *const sources[] = {
        HEAD "\\strong{S}teps here.\n\nLast words.}\n",
        HEAD "\n  \\emph{Steps} go.\n\n\\strong{\\emph{Both} of}\n\nEnd\n}\n",
        HEAD "\\heading{Title}\n\nText.\n\n\\heading{\\emph{N}ext}\n\nMore.}\n",
        HEAD "\\list{\\item{One}\n\\item{\\strong{T}wo}}\n\nAfter.}\n",
        HEAD "\\block(align:end){\\strike{Ab} c}\n\n\\link(\"https://a.b\"){Go} on.}\n",
        HEAD "\\underline{Ab} c\n\n^{1}st \\color(red){D}e.}\n",
        HEAD "\\table{\\row{\\strong{a} | b}\n\\row{\\cell{\\emph{c}} | d}}\n\nEnd.}\n",
        HEAD "\\strong{A}\\footnote{\\emph{N}ote.} b.\n\nEnd.}\n",
        HEAD "Lead \\(a + b\\) tail.\n\n\\(x\\) ends "
             "\\(y\\)}\n",
        HEAD "A\\tab b\\newline c \\nobreak{d}\\space(em)e.\n\n\\blankline\n\nEnd.}\n",
        /* Behind a soft hyphen that ends its paragraph no caret stands. */
        HEAD "Ab\\-c\n\nEnd.}\n",
        /* An object at each edge: a \block's, an item's, a cell's, a note's, the text's. */
        HEAD
        "\\block(align:end){\\(a\\) Go \\(b\\)}\n\nMid.\n\n\\block(align:end){In.}\n\n\\(c\\)}\n",
        HEAD "\\list{\\item{\\(a\\) one \\(b\\)}\n\\item{\\(c\\)}}\n\nEnd\\footnote{\\(d\\) n "
             "\\(e\\)} \\(f\\)\n\n}\n",
        HEAD "\\table{\\row{\\(a\\) | b \\(c\\)}\n\\row{\\(d\\) e | f}}\n\n\\quote{\\(g\\)}}\n",
    };
#undef HEAD
    litryn_vector stix = {0};
    const litryn_live_native_policy saved = session_native;
    size_t all_wrong = 0;
    for (size_t row = 0; row < sizeof(sources) / sizeof(*sources); ++row)
    {
        /* Each text owns its session and complete edit history. Count
         * every text in the same partition as the other session cases. */
        char label[64];
        const int length = snprintf(label, sizeof(label), "undo_leaves_a_caret(%zu)", row);
        CHECK(length > 0 && (size_t)length < sizeof(label));
        if (!case_runs(selection, label))
        {
            continue;
        }
        const clock_t started = clock();
        if (!stix.data)
        {
            CHECK(read_fixture(LITRYN_TEST_ROOT
                               "/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf",
                               &stix));
            session_native.math_font =
                (litryn_font_resource){.bytes = stix.data, .length = stix.length};
        }
        case_line = (int)row;
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2244, &policy,
                                                      sources[row], strlen(sources[row]), NULL, 0,
                                                      NULL, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        static const char *const names[] = {"Enter", "typing", "Backspace", "Delete", "paste"};

        enum
        {
            EDITS = sizeof(names) / sizeof(*names)
        };

        size_t sequence = 1, undone[EDITS] = {0}, refused = 0, wrong = 0;
        bool more = true;
        for (size_t i = 0; more; ++i)
        {
            for (size_t kind = 0; more && kind < EDITS; ++kind)
            {
                litryn_live_snapshot snap;
                litryn_native_edit_view g;
                litryn_native_edit_stop from, to = {0};
                CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
                      litryn_native_edit_get(snap.interaction, &g) == LITRYN_OK);
                more = i < 2 * g.count;
                if (!more || litryn_native_edit_stop_get(snap.interaction, g.identity, i, &from) !=
                                 LITRYN_OK)
                {
                    break;
                }
                static const char *const text[EDITS] = {NULL, "x", NULL, NULL, "one two"};
                static const litryn_live_edit_action actions[EDITS] = {
                    LITRYN_LIVE_EDIT_PARAGRAPH_BREAK, LITRYN_LIVE_EDIT_REPLACE_RANGE,
                    LITRYN_LIVE_EDIT_DELETE_BACKWARD, LITRYN_LIVE_EDIT_DELETE_FORWARD,
                    LITRYN_LIVE_EDIT_REPLACE_RANGE};
                size_t focus = i;
                if (kind == 2 || kind == 3)
                {
                    litryn_native_edit_hit next;
                    CHECK(litryn_native_edit_adjacent(snap.interaction, g.identity, i, kind == 3,
                                                      &next) == LITRYN_OK);
                    focus = next.outcome == LITRYN_NATIVE_EDIT_CARET ? next.stop.id : i;
                }
                const litryn_editor_command c = {.kind = LITRYN_EDITOR_VISUAL_EDIT,
                                                 .target = {.epoch = snap.epoch,
                                                            .generation = snap.generation,
                                                            .revision = snap.revision,
                                                            .attempt = snap.attempt,
                                                            .publication = snap.publication,
                                                            .evaluation = g.identity.evaluation,
                                                            .resources = g.identity.resources,
                                                            .target = from.target,
                                                            .anchor = i,
                                                            .focus = focus},
                                                 .action = actions[kind],
                                                 .text = text[kind],
                                                 .length = text[kind] ? strlen(text[kind]) : 0};
                bool done;
                size_t stops[3];
                CHECK(edit_and_undo(session, &sequence, c, sources[row], &done, stops));
                undone[kind] += done;
                refused += !done;
                if (!done)
                {
                    continue;
                }
                CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
                      litryn_native_edit_get(snap.interaction, &g) == LITRYN_OK);
                if (stops[1] != SIZE_MAX)
                {
                    CHECK(litryn_native_edit_stop_get(snap.interaction, g.identity, stops[1],
                                                      &to) == LITRYN_OK);
                }
                /* An edit that left no caret has none for Redo to return to. */
                if (stops[1] != i || (stops[0] != SIZE_MAX && stops[2] != stops[0]))
                {
                    ++wrong;
                    fprintf(stderr,
                            "  text %zu, %s at %zu (%zu:%zu.%d line %zu): Undo %zu (%zu:%zu.%d "
                            "line %zu), edited %zu, Redo %zu\n",
                            row, names[kind], i, from.target, from.logical, from.after, from.line,
                            stops[1], to.target, to.logical, to.after, to.line, stops[0], stops[2]);
                }
            }
        }
        printf("undo, text %zu: Enter %zu, typing %zu, Backspace %zu, Delete %zu, paste %zu; "
               "%zu refused, %zu elsewhere\n",
               row, undone[0], undone[1], undone[2], undone[3], undone[4], refused, wrong);
        all_wrong += wrong;
        CHECK(undone[0] && undone[1] && undone[2] && undone[3] && undone[4]);
        /* Settings before text: the basic style's size and the page's margin. */
        static const char *const settings[] = {"12pt", "0.5in"};
        for (size_t i = 0; i < 2; ++i)
        {
            const size_t at = (size_t)(strstr(sources[row], settings[i]) - sources[row]);
            const litryn_editor_source_change change = {at, at + strlen(settings[i]), "1in", 3};
            const litryn_editor_command c = {
                .kind = LITRYN_EDITOR_SOURCE_EDIT, .changes = &change, .count = 1};
            bool done;
            size_t stops[3];
            CHECK(edit_and_undo(session, &sequence, c, sources[row], &done, stops));
            CHECK(done && stops[1] == SIZE_MAX);
        }
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
        printf("case %s %s %.1fs\n", label, wrong ? "FAILED" : "passed",
               (double)(clock() - started) / CLOCKS_PER_SEC);
    }
    if (!stix.data)
    {
        return true;
    }
    session_native = saved;
    litryn_vector_destroy(&stix);
    CHECK(!all_wrong);
    puts("PASS Undo of Enter, typing, a deletion and a paste returns the caret to its place from "
         "every place, Redo to where the edit left it, and Undo of a setting moves none, the pages "
         "after each equal to cold");
    return true;
}

#endif
