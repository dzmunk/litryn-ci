/* Paragraph composition: composers, hyphenation, keeps, first lines, indents, drop caps, fields. */
#include "protrusion_table.h"
#include "test_editor_session.h"
#include "test_native_highlight.h"

/* Hyphens typed in a text are written as typed. A `--` at a line's start that a space, a tab or
 * nothing comes to follow would open a comment (LANGUAGE "Comments and escapes"): it is written
 * `\\--`. */
static bool hyphen_typing(void)
{
    static const char source[] = "\\paginate(s){\nHello\n}\n";
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1936, &policy,
                                                  source, sizeof(source) - 1, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    CHECK(type_at(session, 0, 0, "-", 1));
    CHECK(bytes_are(session, "\\paginate(s){\n-Hello\n}\n"));
    CHECK(type_at(session, 1, 0, "-", 2));
    CHECK(bytes_are(session, "\\paginate(s){\n--Hello\n}\n"));
    CHECK(type_at(session, 6, 0, "-", 3));
    CHECK(type_at(session, 7, 0, "-", 4));
    CHECK(bytes_are(session, "\\paginate(s){\n--Hell--o\n}\n"));
    /* Enter before the pair amid a line brings it to a line's start, a space typed after it there
     * shields it. */
    {
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        litryn_live_edit_target caret;
        CHECK(caret_nth(session, 6, 0, &caret));
        litryn_editor_command c = {.sequence = 5,
                                   .revision = litryn_editor_session_state(session).revision,
                                   .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                   .target = caret,
                                   .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(bytes_are(session, "\\paginate(s){\n--Hell\n\n--o\n}\n"));
        CHECK(type_at(session, 8, 0, " ", 6));
        CHECK(bytes_are(session, "\\paginate(s){\n--Hell\n\n\\-- o\n}\n"));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        CHECK(equals_cold(session, &report));
    }
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    puts("PASS typed hyphens stay as typed; -- that would open a comment is written \\--");
    return true;
}

/* An empty story's caret line is not in source, so it has no Paragraph owner for operation
 * 33: applying a named paragraph style refuses, with exact bytes and no history step. */
static bool empty_story_paragraph_style(void)
{
    const char source[] =
        "\\style(accent,font-size:18pt)\n"
        "\\page(page,width:8in,height:10in,bleed:0in){\n"
        "  \\frame(f,x:1in,y:1in,width:3in,height:2in,inset:0in,gutter:0in,columns:1)\n"
        "}\n"
        "\\story(a,through:[f]){}\n";
    litryn_live_native_policy native = session_native;
    litryn_live_policy policy = session_policy();
    policy.native = &native;
    policy.editable = true;
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 1961, &policy, source,
                                                  strlen(source), NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK);
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    litryn_native_edit_stop stop;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK && geometry.framed &&
          litryn_native_edit_stop_get(snap.interaction, geometry.identity, 0, &stop) == LITRYN_OK);
    CHECK(snapshot_count(&snap, "\"relocationInitial\":true") == 1);
    const litryn_live_edit_target caret = {snap.epoch,
                                           snap.generation,
                                           snap.revision,
                                           snap.attempt,
                                           snap.publication,
                                           geometry.identity.evaluation,
                                           geometry.identity.resources,
                                           stop.target,
                                           0,
                                           0};
    litryn_editor_command command = {.sequence = 1,
                                     .revision = snap.revision,
                                     .kind = LITRYN_EDITOR_PARAGRAPH_STYLE,
                                     .format_visual = true,
                                     .style = "accent",
                                     .target = caret};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed &&
          litryn_editor_session_history(session).steps == 1);
    size_t length = 0;
    CHECK(strstr((const char *)litryn_editor_session_bytes(session, &length),
                 "\\story(a,through:[f]){\\block(accent){}}\n"));
    const litryn_editor_command undo = {.sequence = 2,
                                        .revision = litryn_editor_session_state(session).revision,
                                        .kind = LITRYN_EDITOR_UNDO};
    CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && bytes_are(session, source));
    puts("PASS a paragraph style given to an empty story's caret stands in a \\block there, one "
         "Undo");
    litryn_editor_session_destroy(session);
    return true;
}

/* An empty line's caret stands where native layout places the line, for every alignment; a click
 * anywhere on the line's box reaches it. Frame x 1in, width 3in. */
static bool empty_line_caret_alignment(void)
{
    static const struct
    {
        const char *name, *body;
        litryn_native_edit_cell_kind kind;
    } shapes[] = {
        {"empty story", "", LITRYN_NATIVE_EDIT_BLANK_PARAGRAPH},
        {"blank paragraph", "One.\n\n\\blankline()\n\nTwo.", LITRYN_NATIVE_EDIT_BLANK_PARAGRAPH},
        {"empty hard line", "One.\\newline()\\newline()Two.", LITRYN_NATIVE_EDIT_HARDLINE}};

    static const struct
    {
        const char *alignment;
        litryn_i64 inches_times_two; /* Expected caret x. */
    } placed[] = {{"start", 2}, {"center", 5}, {"end", 8}};

    for (size_t shape = 0; shape < sizeof(shapes) / sizeof(*shapes); ++shape)
    {
        for (size_t row = 0; row < sizeof(placed) / sizeof(*placed); ++row)
        {
            char source[512];
            const int length = snprintf(
                source, sizeof(source),
                "\\page(page,width:8in,height:10in,bleed:0in){\n"
                "  \\frame(f,x:1in,y:1in,width:3in,height:2in,inset:0in,gutter:0in,columns:1)\n"
                "}\n"
                "\\story(a,through:[f]){\\block(align:%s){%s}}\n",
                placed[row].alignment, shapes[shape].body);
            CHECK(length > 0 && (size_t)length < sizeof(source));
            litryn_live_native_policy native = session_native;
            litryn_live_policy policy = session_policy();
            policy.native = &native;
            policy.editable = true;
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 1962, &policy,
                                                          source, (size_t)length, NULL, 0, NULL,
                                                          &session) == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK);
            litryn_live_snapshot snap;
            litryn_native_edit_view geometry;
            CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
                  litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK &&
                  geometry.framed);
            size_t cell = SIZE_MAX;
            for (size_t i = 0; i < geometry.count && cell == SIZE_MAX; ++i)
            {
                cell = test_cell(snap.interaction, i).kind == shapes[shape].kind ? i : SIZE_MAX;
            }
            CHECK(cell != SIZE_MAX);
            const litryn_native_edit_cell c_value = test_cell(snap.interaction, cell);
            const litryn_native_edit_cell *c = &c_value;
            const litryn_i64 one = INT64_C(1) << 32;
            const litryn_i64 expected = placed[row].inches_times_two * (one / 2);
            litryn_native_edit_stop stop;
            CHECK(litryn_native_edit_stop_get(snap.interaction, geometry.identity, cell * 2,
                                              &stop) == LITRYN_OK);
            if (stop.x != expected)
            {
                fprintf(stderr, "%s, %s: caret x %f, expected %f\n", shapes[shape].name,
                        placed[row].alignment, (double)stop.x / (double)one,
                        (double)expected / (double)one);
                return false;
            }
            /* Left of the caret and at the box's right end, the line's one caret still answers. */
            const litryn_i64 middle = c->top + (c->bottom - c->top) / 2;
            const litryn_i64 points[] = {one + one / 8, 4 * one - one / 8};
            for (size_t p = 0; p < 2; ++p)
            {
                litryn_native_edit_hit hit;
                CHECK(litryn_native_edit_frame_point(snap.interaction, geometry.identity, c->target,
                                                     SIZE_MAX, c->page, points[p], middle,
                                                     &hit) == LITRYN_OK);
                CHECK(hit.outcome == LITRYN_NATIVE_EDIT_CARET && hit.stop.x == expected);
            }
            litryn_editor_session_destroy(session);
        }
    }
    printf("empty line caret: start, center and end at the native origin, whole line hit\n");
    return true;
}

/* The caret keys that go to a text's ends and from paragraph to paragraph (EDITOR_APP "Selection
 * by unit") stop in its empty paragraphs, and its end is the empty line a forced break leaves. */
static bool empty_paragraph_stops(void)
{
    static const struct
    {
        const char *body;
        /* The kinds of the paragraphs from the text's start to its end, and of that end. */
        const char *paragraphs, end;
    } rows[] = {{"One.\n\nTwo.", "tt", 't'},
                {"\\blankline()\n\nOne.\n\n\\blankline()", "btb", 'b'},
                {"One.\n\n\\blankline()\n\n\\blankline()\n\nTwo.", "tbbt", 't'},
                {"\\blankline()\n\n\\blankline()", "bb", 'b'},
                {"One.\n\n\\strong{Two.}\\newline()", "tt", 'l'},
                {"", "b", 'b'}};

    static const char kinds[] = {[LITRYN_NATIVE_EDIT_TEXT_CLUSTER] = 't',
                                 [LITRYN_NATIVE_EDIT_BLANK_PARAGRAPH] = 'b',
                                 [LITRYN_NATIVE_EDIT_HARDLINE] = 'l'};
    for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
    {
        char source[256];
        const int length =
            snprintf(source, sizeof(source), "\\paginate(t){\n%s\n}\n", rows[row].body);
        CHECK(length > 0 && (size_t)length < sizeof(source));
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        litryn_editor_session *session;
        litryn_live_report report;
        litryn_live_snapshot snap;
        litryn_native_edit_view edit;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 1963, &policy,
                                                      source, (size_t)length, NULL, 0, NULL,
                                                      &session) == LITRYN_OK &&
              litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK &&
              litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
              litryn_native_edit_get(snap.interaction, &edit) == LITRYN_OK);
        const litryn_native_edit *index = snap.interaction;
        litryn_native_edit_hit ends[2];
        for (size_t side = 0; side < 2; ++side)
        {
            /* The same from either end of the text as from its first place. */
            litryn_native_edit_hit again;
            CHECK(litryn_native_edit_text_edge(index, edit.identity, 0, side != 0, &ends[side]) ==
                      LITRYN_OK &&
                  ends[side].outcome == LITRYN_NATIVE_EDIT_CARET &&
                  litryn_native_edit_text_edge(index, edit.identity, ends[side].stop.id, side != 0,
                                               &again) == LITRYN_OK &&
                  again.stop.id == ends[side].stop.id);
        }
        const char *const paragraphs = rows[row].paragraphs;
        const size_t count = strlen(paragraphs);
        const char end = kinds[test_cell(index, ends[1].stop.id / 2).kind];
        /* Down from the start, from the last paragraph to the text's end, then up again from that
         * paragraph's start. */
        size_t at = ends[0].stop.id;
        bool same = end == rows[row].end;
        for (size_t i = 0; same && i < 2 * count; ++i)
        {
            const bool down = i < count;
            const size_t k = down ? i : 2 * count - 1 - i;
            same = kinds[test_cell(index, at / 2).kind] == paragraphs[k];
            litryn_native_edit_hit next;
            CHECK(litryn_native_edit_paragraph_step(index, edit.identity, at, down, &next) ==
                  LITRYN_OK);
            if (i + 1 == count)
            {
                same = same && next.stop.id == ends[1].stop.id;
                continue;
            }
            same = same && (next.outcome == LITRYN_NATIVE_EDIT_CARET) == (i + 1 < 2 * count);
            at = next.stop.id;
        }
        if (!same)
        {
            fprintf(stderr, "empty paragraph stops, row %zu: the end is '%c'\n", row, end);
            return false;
        }
        litryn_editor_session_destroy(session);
    }
    puts("PASS a text's ends and the steps from paragraph to paragraph stop in its empty ones");
    return true;
}

/* Hyphenation's word rules and exceptions (LANGUAGE §6) as edits: the Edit style writer sets
 * and resets each count and capitals, Source edits a document's exceptions (which change no
 * paragraph's text, so a kept shaping must not keep its old breaks); each layout, with and without
 * plan reuse and its verification, equals composing the same bytes cold. */
static bool hyphenation_editing(void)
{
#define HE_TEXT \
    "Typography begins with the rhythm of ordinary prose. The same words can form an uneven " \
    "edge or a carefully justified column, and Copenhagen editors remember Constantinople " \
    "fondly.}}\n"
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,align:justify,hyphenate:true)\n"
        "\\style(body)\n"
        "\\document(style: basic, hyphenate-exceptions: (en-us: [\"con-stan-ti-no-ple\"]))\n"
        "\\paginate(t,width:2.6in,height:6in,margin:0.5in){\\block(body){" HE_TEXT;
    const litryn_live_native_policy saved = session_native;
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        session_native = saved;
        session_native.reuse_plans = reuse;
        session_native.verify_pages = reuse;
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2271 + reuse,
                                                      &policy, source, sizeof(source) - 1, NULL, 0,
                                                      NULL, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        CHECK(equals_cold(session, &report));

        static const struct
        {
            litryn_publishing_paragraph_field field;
            unsigned choice;
            bool inherit, valid;
            const char *after;
            int points; /* A length's, for a zone; negative is refused. */
        } writes[] = {
            {LITRYN_PUBLISHING_HYPHENATE_MIN_WORD, 9, false, true,
             "\\style(body, hyphenate-min-word: 9)", 0},
            {LITRYN_PUBLISHING_HYPHENATE_MIN_AFTER, 5, false, true, "hyphenate-min-after: 5", 0},
            {LITRYN_PUBLISHING_HYPHENATE_CAPITALIZED, 0, false, true,
             "hyphenate-capitalized: false", 0},
            {LITRYN_PUBLISHING_HYPHENATE_MIN_BEFORE, 17, false, false, NULL, 0},
            {LITRYN_PUBLISHING_HYPHENATE_MIN_AFTER, 0, true, true,
             "\\style(body, hyphenate-capitalized: false, hyphenate-min-word: 9)", 0},
            /* A limit, any count, is written and removed; equal to cold whether or not it binds
             * here (the vocabulary test moves a page by it). */
            {LITRYN_PUBLISHING_HYPHENATE_LIMIT, 1, false, true, "hyphenate-limit: 1", 0},
            {LITRYN_PUBLISHING_HYPHENATE_LIMIT, 40, false, true, "hyphenate-limit: 40", 0},
            {LITRYN_PUBLISHING_HYPHENATE_LIMIT, 0, true, true,
             "\\style(body, hyphenate-capitalized: false, hyphenate-min-word: 9)", 0},
            /* A zone is a length, written and removed; negative is refused. */
            {LITRYN_PUBLISHING_HYPHENATE_ZONE, 0, false, true, "hyphenate-zone: 36pt", 36},
            {LITRYN_PUBLISHING_HYPHENATE_ZONE, 0, false, false, NULL, -6},
            {LITRYN_PUBLISHING_HYPHENATE_ZONE, 0, true, true,
             "\\style(body, hyphenate-capitalized: false, hyphenate-min-word: 9)", 0},
        };

        litryn_u64 sequence = 1;
        for (size_t i = 0; i < sizeof(writes) / sizeof(*writes); ++i)
        {
            litryn_editor_command c = {.kind = LITRYN_EDITOR_STYLE_PARAGRAPH,
                                       .sequence = sequence++,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .text = "body",
                                       .length = 4,
                                       .paragraph_field = writes[i].field,
                                       .paragraph_inherit = writes[i].inherit,
                                       .paragraph_choice = writes[i].choice,
                                       .paragraph_length = {{0, 1, false}, {0, 1, false}}};
            if (writes[i].points)
            {
                /* In inches, in lowest terms. */
                litryn_u64 numerator =
                    (litryn_u64)(writes[i].points < 0 ? -writes[i].points : writes[i].points);
                litryn_u64 denominator = 72, a = numerator, d = denominator;
                while (d)
                {
                    const litryn_u64 t = a % d;
                    a = d;
                    d = t;
                }
                c.paragraph_length.absolute = (litryn_quantity_rational){
                    numerator / a, denominator / a, writes[i].points < 0};
            }
            litryn_vector before = {0};
            CHECK(litryn_editor_session_proof(session, report.revision, report.publication, false,
                                              0, SIZE_MAX, false, &before) == LITRYN_OK);
            litryn_editor_receipt receipt;
            const litryn_result r = litryn_editor_session_execute(session, &c, &receipt);
            if (!writes[i].valid)
            {
                litryn_vector_destroy(&before);
            }
            if (!writes[i].valid)
            {
                CHECK(r != LITRYN_OK || receipt.status != LITRYN_OK || !receipt.update.committed);
                continue;
            }
            if (!(r == LITRYN_OK && receipt.status == LITRYN_OK && receipt.update.committed &&
                  session_holds(session, writes[i].after)))
            {
                size_t length = 0;
                const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
                fprintf(stderr, "hyphenation writer %zu (%d, %d): %.*s\n", i, (int)r,
                        (int)receipt.status, (int)length, (const char *)bytes);
                CHECK(false);
            }
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
            CHECK(equals_cold(session, &report));
            /* Nine letters to a word, five after a hyphen and capitals whole each move this
             * text's breaks (it hyphenates or-dinary and un-even, then care-fully and
             * Constantino-ple); with capitals whole the patterns' three letters after a hyphen
             * break it as five do (the vocabulary test moves both, and a limit and a zone). */
            litryn_vector after = {0};
            CHECK(litryn_editor_session_proof(session, report.revision, report.publication, false,
                                              0, SIZE_MAX, false, &after) == LITRYN_OK);
            const bool same =
                after.length == before.length && !memcmp(after.data, before.data, after.length);
            /* A zone of half an inch moves this text's breaks (so the reuse key's zone is
             * exercised); its removal moves them back. */
            if (writes[i].field == LITRYN_PUBLISHING_HYPHENATE_ZONE && same)
            {
                fprintf(stderr, "hyphenation writer %zu: zone page same\n", i);
                CHECK(false);
            }
            if (writes[i].field != LITRYN_PUBLISHING_HYPHENATE_LIMIT &&
                writes[i].field != LITRYN_PUBLISHING_HYPHENATE_ZONE && same == (i <= 2))
            {
                fprintf(stderr, "hyphenation writer %zu: page %s\n", i, same ? "same" : "moved");
                CHECK(false);
            }
            litryn_vector_destroy(&before);
            litryn_vector_destroy(&after);
        }

        /* The exceptions alone, in Source: a word added, one changed, then all removed. By then
         * the style keeps capitals whole and words under nine letters, so only "carefully" and
         * "Typography" can break: each edit below moves this text's breaks. */
        static const struct
        {
            const char *from, *to;
        } edits[] = {
            {"[\"con-stan-ti-no-ple\"]", "[\"con-stan-ti-no-ple\", \"carefully\"]"},
            {"\"carefully\"", "\"ca-reful-ly\""},
            {", hyphenate-exceptions: (en-us: [\"con-stan-ti-no-ple\", \"ca-reful-ly\"])", ""}};

        for (size_t i = 0; i < sizeof(edits) / sizeof(*edits); ++i)
        {
            litryn_vector before = {0};
            CHECK(litryn_editor_session_proof(session, report.revision, report.publication, false,
                                              0, SIZE_MAX, false, &before) == LITRYN_OK);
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
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
            CHECK(equals_cold(session, &report));
            litryn_vector after = {0};
            CHECK(litryn_editor_session_proof(session, report.revision, report.publication, false,
                                              0, SIZE_MAX, false, &after) == LITRYN_OK);
            if (after.length == before.length && !memcmp(after.data, before.data, after.length))
            {
                fprintf(stderr, "exceptions edit %zu moved no break\n", i);
                CHECK(false);
            }
            litryn_vector_destroy(&before);
            litryn_vector_destroy(&after);
        }
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    session_native = saved;
#undef HE_TEXT
    puts("PASS hyphenation word rules and exceptions, written and edited, equal a cold compile");
    return true;
}

/* Keeps (LANGUAGE §6) written by Edit style: `keep-with-next` between two line counts and
 * `keep-together` on and off, each step moving the page exactly when its keep binds, and each
 * layout, with and without plan reuse and its verification, equal to composing the same bytes
 * cold. A page holds four lines: "First.", "Kept." and two of the four-line paragraph after; no
 * orphans or widows asked, which would move those two on. */
static bool keeps_editing(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\")\n"
        "\\style(k)\n"
        "\\style(t)\n"
        "\\document(style: basic)\n"
        "\\paginate(m,width:2in,height:1.75in,margin:0.5in){"
        "\\block(composer:line,leading:12pt,font-size:10pt,orphans:0,widows:0){First.\n\n"
        "\\block(k){Kept.}\n\n"
        "\\block(t){The next paragraph runs over several lines of this narrow frame. It goes "
        "on.}}}\n";
    const litryn_live_native_policy saved = session_native;
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        session_native = saved;
        session_native.reuse_plans = reuse;
        session_native.verify_pages = reuse;
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2281 + reuse,
                                                      &policy, source, sizeof(source) - 1, NULL, 0,
                                                      NULL, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        CHECK(equals_cold(session, &report));

        static const struct
        {
            const char *style;
            litryn_publishing_paragraph_field field;
            unsigned choice;
            bool inherit, valid, moves;
            const char *after;
        } writes[] = {
            {"k", LITRYN_PUBLISHING_KEEP_WITH_NEXT, 1, false, true, false,
             "\\style(k, keep-with-next: 1)"},
            {"k", LITRYN_PUBLISHING_KEEP_WITH_NEXT, 2, false, true, true,
             "\\style(k, keep-with-next: 2)"},
            {"k", LITRYN_PUBLISHING_KEEP_WITH_NEXT, 1, false, true, true,
             "\\style(k, keep-with-next: 1)"},
            {"t", LITRYN_PUBLISHING_KEEP_TOGETHER, 1, false, true, true,
             "\\style(t, keep-together: true)"},
            {"t", LITRYN_PUBLISHING_KEEP_TOGETHER, 2, false, false, false, NULL},
            {"t", LITRYN_PUBLISHING_KEEP_TOGETHER, 0, true, true, true, "\\style(t)\n"},
        };

        litryn_u64 sequence = 1;
        for (size_t i = 0; i < sizeof(writes) / sizeof(*writes); ++i)
        {
            litryn_editor_command c = {.kind = LITRYN_EDITOR_STYLE_PARAGRAPH,
                                       .sequence = sequence++,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .text = writes[i].style,
                                       .length = 1,
                                       .paragraph_field = writes[i].field,
                                       .paragraph_inherit = writes[i].inherit,
                                       .paragraph_choice = writes[i].choice,
                                       .paragraph_length = {{0, 1, false}, {0, 1, false}}};
            litryn_vector before = {0};
            CHECK(litryn_editor_session_proof(session, report.revision, report.publication, false,
                                              0, SIZE_MAX, false, &before) == LITRYN_OK);
            litryn_editor_receipt receipt;
            const litryn_result r = litryn_editor_session_execute(session, &c, &receipt);
            if (!writes[i].valid)
            {
                litryn_vector_destroy(&before);
                CHECK(r != LITRYN_OK || receipt.status != LITRYN_OK || !receipt.update.committed);
                continue;
            }
            if (!(r == LITRYN_OK && receipt.status == LITRYN_OK && receipt.update.committed &&
                  session_holds(session, writes[i].after)))
            {
                size_t length = 0;
                const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
                fprintf(stderr, "keep writer %zu (%d, %d): %.*s\n", i, (int)r, (int)receipt.status,
                        (int)length, (const char *)bytes);
                CHECK(false);
            }
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
            CHECK(equals_cold(session, &report));
            litryn_vector after = {0};
            CHECK(litryn_editor_session_proof(session, report.revision, report.publication, false,
                                              0, SIZE_MAX, false, &after) == LITRYN_OK);
            const bool same =
                after.length == before.length && !memcmp(after.data, before.data, after.length);
            if (same == writes[i].moves)
            {
                fprintf(stderr, "keep writer %zu: page %s\n", i, same ? "same" : "moved");
                CHECK(false);
            }
            litryn_vector_destroy(&before);
            litryn_vector_destroy(&after);
        }
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    session_native = saved;
    puts("PASS keeps written: keep-with-next counts and keep-together equal a cold compile");
    return true;
}

/* A Source edit, and whether it moves anything on the pages. */
typedef struct page_edit
{
    const char *from, *to;
    bool moves;
} page_edit;

/* Every page as it is drawn, one after another. */
static bool drawn_pages(litryn_editor_session *session, const litryn_live_report *report,
                        litryn_vector *out)
{
    CHECK(litryn_vector_init(out, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    litryn_result r = LITRYN_OK;
    for (size_t page = 0; r == LITRYN_OK; ++page)
    {
        litryn_vector one = {0};
        r = litryn_editor_session_proof(session, report->revision, report->publication, false, page,
                                        SIZE_MAX, false, &one);
        CHECK(r != LITRYN_OK || litryn_vector_append(out, one.data, one.length) == LITRYN_OK);
        litryn_vector_destroy(&one);
    }
    /* Past the last. */
    CHECK(r == LITRYN_ERROR_INVALID_ARGUMENT && out->length);
    return true;
}

/* `source` edited in turn: every layout, with and without plan reuse and its verification, equals
 * composing the same bytes cold. */
static bool page_edits(const char *source, const page_edit *edits, size_t count)
{
    const litryn_live_native_policy saved = session_native;
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        session_native = saved;
        session_native.reuse_plans = reuse;
        session_native.verify_pages = reuse;
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2291 + reuse,
                                                      &policy, source, strlen(source), NULL, 0,
                                                      NULL, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        CHECK(equals_cold(session, &report));
        litryn_u64 sequence = 1;
        for (size_t i = 0; i < count; ++i)
        {
            litryn_vector before = {0};
            CHECK(drawn_pages(session, &report, &before));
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
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
            CHECK(equals_cold(session, &report));
            litryn_vector after = {0};
            CHECK(drawn_pages(session, &report, &after));
            const bool same =
                after.length == before.length && !memcmp(after.data, before.data, after.length);
            if (same == edits[i].moves)
            {
                fprintf(stderr, "edit to %s: pages %s\n", edits[i].to, same ? "same" : "moved");
                CHECK(false);
            }
            litryn_vector_destroy(&before);
            litryn_vector_destroy(&after);
        }
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    session_native = saved;
    return true;
}

/* Relative leading and indents (LANGUAGE §6) as Source edits: an absolute value to the em
 * that equals it paints the same pages, a different em moves them. */
static bool relative_lengths_editing(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:10pt,leading:14pt)\n"
        "\\style(h,font-size:20pt)\n"
        "\\document(style: basic)\n"
        "\\paginate(t,width:2.6in,height:6in,margin:0.5in){\\block(h){A heading over two "
        "lines}\n\n\\block(start-indent:20pt,first-indent:10pt){Typography begins with the "
        "rhythm of ordinary prose, and the same words can form an uneven edge.}}\n";
    static const page_edit edits[] = {
        {"leading:14pt", "leading:1.4em", true}, /* The heading now 28pt apart. */
        {"start-indent:20pt", "start-indent:2em", false},
        {"first-indent:10pt", "first-indent:1.5em", true},
        {"leading:1.4em", "leading:1.2em", true},
        {"start-indent:2em", "start-indent:20pt", false}};
    CHECK(page_edits(source, edits, sizeof(edits) / sizeof(*edits)));
    puts("PASS relative leading and indents edited in Source equal a cold compile");
    return true;
}

/* The indents an item's, a quote's and an endnote's are added to (LANGUAGE "Indents"), set, changed
 * and taken away in Source round text no edit touches: on the \\block they stand in, on the item a
 * list stands in, in the text's style and on the document. */
static bool added_indents_editing(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:10pt,leading:14pt)\n"
        "\\style(words,leading:14pt)\n"
        "\\document(style: basic)\n"
        "\\paginate(t,text-style:words,width:3in,height:6in,margin:0.5in){"
        "\\block(align:start){Words.\n\n"
        "\\list{\\item{One\\list{\\item{Two, in words that turn over to a line of their own}}}"
        "\\item{Three}}\n\n\\quote{Said in words that turn over to a line of their own.}}\n\n"
        "\\list{\\item{Four}}\n\nText\\endnote{A note.}\\footnote{Another.}\n\n\\endnotes}\n";
    static const page_edit edits[] = {
        {"align:start)", "align:start,start-indent:20pt)", true},
        {"start-indent:20pt", "start-indent:30pt,end-indent:10pt", true},
        {"start-indent:30pt", "start-indent:3em", false},
        {"\\item{One", "\\item(start-indent:10pt){One", true},
        {"words,leading:14pt)", "words,leading:14pt,start-indent:12pt)", true},
        {"start-indent:3em,end-indent:10pt", "start-indent:0pt", true},
        /* The text's style and the \\block set theirs over the document's. */
        {"style: basic)", "style: basic,start-indent:5pt)", false},
        {",start-indent:12pt)", ")", true},
        {",start-indent:0pt)", ")", true},
        {"style: basic,start-indent:5pt)", "style: basic)", true}};
    CHECK(page_edits(source, edits, sizeof(edits) / sizeof(*edits)));
    puts("PASS the indents a list, a quote and notes stand in, edited in Source, equal a cold "
         "compile");
    return true;
}

/* A leading in em is each line's largest text's (LANGUAGE §6): text typed in and beside a larger
 * word, a word made larger, smaller and as it was, in a paragraph, an item, one in it, a note, a
 * cell, on the baseline grid and beside a drop cap, a blank line's size, and a style's leading. */
static bool text_leading_editing(void)
{
#define WORDS \
    "words enough of them for a second line and a third one on a page as narrow as this is"
    static const char source[] =
        "\\document(baseline-grid: 14pt)\n"
        "\\style(roomy, leading: 20pt)\n"
        "\\paginate(t, width: 4in, height: 5.5in, margin: 0.5in){\n"
        "\\heading{Opening}\n\n"
        "Plain " WORDS ".\n\n"
        "\\format(font-size: 30pt){Big} begins this one, " WORDS ".\n\n"
        "The last of this one is the larger, " WORDS ", \\format(font-size: 24pt){Last}\n\n"
        "\\block(font-size: 20pt){\\blankline}\n\n"
        "Below a blank line.\n\n"
        "\\list{\n"
        "  \\item{\\format(font-size: 24pt){Item} " WORDS "\\footnote{A \\format(font-size: "
        "20pt){noted} thing, " WORDS ".}}\n"
        "  \\item{\\list{\\item{An \\format(font-size: 18pt){inner} one, " WORDS "}}}\n"
        "  \\item{The last item}\n"
        "}\n\n"
        "\\table{\\row{A \\format(font-size: 24pt){cell} | plain}\\row{One | two}}\n\n"
        "\\block(roomy){At a leading of its own \\format(font-size: 40pt){Tall}, " WORDS ".}\n\n"
        "\\block(baseline-grid-align: true){On the grid \\format(font-size: 24pt){Grid}, " WORDS
        ".}\n\n"
        "\\block(drop-cap: 2){\\format(font-size: 18pt){Water} and wind, " WORDS ".}\n\n"
        "Closing words.\n"
        "}\n";
#undef WORDS
    static const page_edit edits[] = {
        {"Plain words", "Plainer words", true},
        {"{Big}", "{Bigger}", true},
        {" begins this", " begins it, this", true},
        {"Plainer words", "Plainer \\format(font-size: 22pt){words}", true},
        {"(font-size: 22pt)", "(font-size: 9pt)", true},
        {"\\format(font-size: 9pt){words}", "words", true},
        {"(font-size: 30pt)", "(font-size: 12pt)", true},
        {"{Last}", "{Lasting}", true},
        {"(font-size: 20pt){\\blankline}", "(font-size: 28pt){\\blankline}", true},
        {"{Item}", "{Items}", true},
        {"{noted}", "{annotated}", true},
        {"{inner}", "{innermost}", true},
        {"{cell}", "{cells}", true},
        {"{Tall}", "{Taller}", true},
        {"leading: 20pt", "leading: 1.5em", true},
        {"(font-size: 40pt)", "(font-size: 14pt)", true},
        {"{Grid}", "{Gridded}", true},
        {"{Water}", "{Waters}", true},
        {"(font-size: 18pt){Waters}", "(font-size: 10pt){Waters}", true},
        {"Closing", "The closing", true},
        {"{Opening}", "{An \\format(font-size: 36pt){opening}}", true}};
    CHECK(page_edits(source, edits, sizeof(edits) / sizeof(*edits)));
    puts("PASS lines at their largest text's leading, edited in Source, equal a cold compile");
    return true;
}

/* Paragraphs of 400 words whose word spaces kern with the next letter (Tinos kerns " W", " T",
 * " Y" and " A"), over several pages: every break before such a word needs reshaping. Each composes
 * (a ragged one ran out of materializations when only documents holding a justified paragraph
 * prepared such breaks, since width retirement then restarted without retirement and evaluated
 * each from every earlier start): two texts, set start, centred and justified, with and without
 * hyphens, in 2.5in and 1.5in. Each layout, and Source edits typing a word, turning hyphenation
 * and the alignment, and narrowing the measure by half an inch, equals a cold compile (and the
 * complete search at the first and last), with or without plan reuse and its verification. */
static bool kerned_ragged_case(const char *sentence, const char *align, bool hyphenate,
                               const char *width, unsigned reuse)
{
    char head[160];
    const int written = snprintf(head, sizeof(head),
                                 "\\style(basic,align:%s,hyphenate:%s)\n\\document(style: basic)\n"
                                 "\\paginate(t,width:%s,height:3in,margin:0.75in){",
                                 align, hyphenate ? "true" : "false", width);
    CHECK(written > 0 && (size_t)written < sizeof(head));
    char source[8192];
    size_t length = (size_t)written;
    memcpy(source, head, length);
    const size_t words = 400;
    size_t count = 0;
    while (count < words)
    {
        for (const char *w = sentence; *w && count < words;)
        {
            const char *e = strchr(w, ' ');
            const size_t n = e ? (size_t)(e - w) : strlen(w);
            CHECK(length + n + 4 < sizeof(source));
            memcpy(source + length, w, n);
            length += n;
            source[length++] = ' ';
            ++count;
            w += n + (e != NULL);
        }
    }
    source[length - 1] = '}';
    source[length++] = '\n';

    const struct
    {
        const char *from, *to;
    } edits[] = {{" the ", " the Very "},
                 {hyphenate ? "hyphenate:true" : "hyphenate:false",
                  hyphenate ? "hyphenate:false" : "hyphenate:true"},
                 {strcmp(align, "justify") ? align : "justify",
                  strcmp(align, "justify") ? "justify" : "start"},
                 {width, strcmp(width, "4in") ? "2.5in" : "3.5in"}};

    session_native.reuse_plans = reuse;
    session_native.verify_pages = reuse;
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2311 + reuse,
                                                  &policy, source, length, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    CHECK(equals_cold(session, &report) && equals_reference(session, &report));
    litryn_u64 sequence = 1;
    for (size_t i = 0; i < sizeof(edits) / sizeof(*edits); ++i)
    {
        size_t now = 0;
        const char *bytes = (const char *)litryn_editor_session_bytes(session, &now);
        /* The first match past the header, so " the " is a word in the text. */
        const char *found = strstr(i ? bytes : bytes + written, edits[i].from);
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
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        /* The complete search once more after the last edit; the cold compile after each. */
        CHECK(equals_cold(session, &report) &&
              (i + 1 < sizeof(edits) / sizeof(*edits) || equals_reference(session, &report)));
    }
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    return true;
}

static bool kerned_ragged_editing(void)
{
    static const char *const sentences[] = {
        "Words run on to fill the page and the next.",
        "We saw Ava, Tom and Yves walk to Washington. Very few would argue. A quiet evening "
        "followed the day."};
    static const char *const aligns[] = {"start", "center", "justify"};
    static const char *const widths[] = {"4in", "3in"};
    const litryn_live_native_policy saved = session_native;
    /* Each variant once, plan reuse with its verification on in alternate ones, so both settings
     * meet every text, alignment, hyphenation and measure. */
    for (size_t t = 0; t < 2; ++t)
        for (size_t a = 0; a < 3; ++a)
            for (unsigned h = 0; h < 2; ++h)
                for (size_t w = 0; w < 2; ++w)
                {
                    session_native = saved;
                    CHECK(kerned_ragged_case(sentences[t], aligns[a], h, widths[w],
                                             (unsigned)((t + a + h + w) % 2)));
                }
    session_native = saved;
    puts("PASS kerned paragraphs of 400 words compose and edit equal to cold and the complete "
         "search");
    return true;
}

/* Composing the session's bytes cold selects the lines the warm publication selected; *time is
 * the processor time cold composition took, in clock ticks. */
static bool selects_cold(litryn_editor_session *warm, const litryn_live_report *warm_report,
                         double *time)
{
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(warm, &length);
    litryn_live_policy policy = session_policy();
    litryn_editor_session *cold = NULL;
    litryn_live_report report;
    CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 7, &policy,
                                                  (const char *)bytes, length, NULL, 0, NULL,
                                                  &cold) == LITRYN_OK);
    const clock_t began = clock();
    CHECK(litryn_editor_session_prepare(cold, &report) == LITRYN_OK);
    *time = (double)(clock() - began);
    const bool same = report.selected_lines == warm_report->selected_lines &&
                      report.adjusted_spaces == warm_report->adjusted_spaces &&
                      report.total_overflow == warm_report->total_overflow;
    litryn_editor_session_destroy(cold);
    CHECK(same);
    return true;
}

/* A 1000-word paragraph set start and hyphenated in a 4in frame, crossing after about 70 lines
 * into a 3in one beside it, after a short paragraph and eight ordinary ones. Typing in the short
 * paragraph reuses its plan (in a fifth of the time cold composition takes) and typing inside it
 * searches it again; each publication, with plan reuse on, selects the lines composing the same
 * bytes cold selects. */
static bool crossing_paragraph_editing(void)
{
    static const char *const words[] = {
        "harbour",        "lighthouse",      "breakwater",    "anchorage",
        "mooring",        "navigation",      "tarpaulin",     "unloading",
        "quayside",       "longshoreman",    "composition",   "typography",
        "justification",  "hyphenation",     "paragraph",     "measure",
        "mysterious",     "recommendation",  "extraordinary", "circumstances",
        "neighbourhood",  "responsibility",  "independently", "characteristically,",
        "uncomfortable;", "interpretation.", "administration"};
    static char source[16384];
    int n = snprintf(source, sizeof(source),
                     "\\style(body, font-size: 10pt, align: start, hyphenate: true)\n"
                     "\\document(style: body)\n"
                     "\\page(p, width: 9in, height: 171in){\n"
                     "\\frame(a, x: 0.5in, y: 0.5in, width: 4in, height: 20in)\n"
                     "\\frame(b, x: 5in, y: 0.5in, width: 3in, height: 156in)\n}\n"
                     "\\story(s, through: [a, b]){a short neighbour paragraph comes first.\n\n");
    CHECK(n > 0);
    size_t length = (size_t)n;
    /* Ordinary paragraphs before it. */
    for (size_t p = 0; p < 8; ++p)
    {
        n = snprintf(source + length, sizeof(source) - length, "%s\n\n",
                     "the boats come in at evening and the harbour lights are lit along the "
                     "quay while the tide turns and the gulls settle on the breakwater for the "
                     "night as the last of the light goes");
        CHECK(n > 0 && (size_t)n < sizeof(source) - length);
        length += (size_t)n;
    }
    unsigned long long seed = 7;
    for (size_t w = 0; w < 1000; ++w)
    {
        seed = (seed * 1103515245u + 12345u) % 2147483648u;
        n = snprintf(source + length, sizeof(source) - length, "%s%s", w ? " " : "",
                     words[seed % (sizeof(words) / sizeof(*words))]);
        CHECK(n > 0 && (size_t)n < sizeof(source) - length);
        length += (size_t)n;
    }
    CHECK(length + 3 < sizeof(source));
    memcpy(source + length, "}\n", 2);
    length += 2;

    const litryn_live_native_policy saved = session_native;
    session_native.reuse_plans = true;
    session_native.verify_pages = false; /* Its cold composition would take the time. */
    litryn_live_policy policy = session_policy();
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 2331, &policy, source,
                                                  length, NULL, 0, NULL, &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    double cold_time = 0;
    CHECK(selects_cold(session, &report, &cold_time));
    /* In the short paragraph; inside the long one; in the short one again. */
    static const char *const after[] = {"neighbour", " measure", "neighbour"};
    litryn_u64 sequence = 1;
    for (size_t i = 0; i < sizeof(after) / sizeof(*after); ++i)
    {
        size_t now = 0;
        const char *bytes = (const char *)litryn_editor_session_bytes(session, &now);
        const char *found = strstr(bytes + 200, after[i]);
        CHECK(found);
        const size_t at = (size_t)(found - bytes) + strlen(after[i]);
        const litryn_editor_source_change change = {at, at, "x", 1};
        litryn_editor_command edit = {.sequence = sequence++,
                                      .revision = litryn_editor_session_state(session).revision,
                                      .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                      .changes = &change,
                                      .count = 1};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &edit, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        const clock_t before_edit = clock();
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        const clock_t after_edit = clock();
        CHECK(selects_cold(session, &report, &cold_time));
        /* Beside it, the long paragraph's plan is reused: a fifth of the time cold takes. */
        CHECK(i == 1 || (double)(after_edit - before_edit) * 5 < cold_time);
    }
    litryn_editor_session_destroy(session);
    session_native = saved;
    puts("PASS a crossing paragraph edits around and inside equal to cold");
    return true;
}

/* One paragraph of a text made the first and only one of its kind, and what it was again: whatever
 * the others are not given stays out of their layout's keys, so each kept beside it is what a
 * session of the same bytes makes. */
static bool first_uses_editing(void)
{
    static const struct
    {
        const char *before, *after;
    } uses[] = {
        {"\\block(drop-cap:2){", "}"},
        {"\\block(first-line-style:opening){", "}"},
        {"\\block(first-indent:5mm){", "}"},
        {"\\block(start-indent:5mm){", "}"},
        {"\\block(end-indent:5mm){", "}"},
        {"\\block(inset:2mm){", "}"},
        {"\\block(split:2,split-gutter:2mm){", "}"},
        {"\\block(span:all){", "}"},
        {"\\block(baseline-grid-align:true){", "}"},
        {"\\block(keep-with-next:2){", "}"},
        {"\\block(break-before:column){", "}"},
        {"\\block(align:justify){", "}"},
        {"\\block(align:justify,word-spacing:(min:70%,desired:90%,max:140%)){", "}"},
        {"\\block(letter-spacing:(desired:3%)){", "}"},
        {"\\block(glyph-scaling:(min:97%,desired:100%,max:103%)){", "}"},
        {"\\block(hyphenate:false){", "}"},
        {"\\block(hyphenate-limit:1){", "}"},
        {"\\block(protrusion:true){", "}"},
        {"\\block(direction:rtl){", "}"},
        {"\\block(composer:line){", "}"},
        {"\\block(orphans:3){", "}"},
        {"\\block(leading:1.6em){", "}"},
        {"\\list{\\item{", "}}"},
        {"\\quote{", "}"},
        {"\\heading{", "}"},
        {"", "\\footnote{A note of its own.}"},
        {"\\table{\\row{", " | b}}"},
        {"\\table(header-rows:1){\\row{h | i}\n\\row{", " | b}}"},
        {"\\table{\\row{\\cell(rotation:180deg){", "} | b}}"},
        {"", "\n\n\\table{\\row{\\cell(rotation:90deg){Turned} | b}}"},
        {"", " \\rect(width:4mm,height:4mm,fill:black)"},
        {"", "\\rect(width:9mm,height:9mm,anchor:above,wrap:box)"},
    };

    static const char paragraph[] =
        "The third paragraph holds a handful of ordinary words, enough of them for several lines "
        "in either of the columns and for a hyphenation or two where a longer expression ends.";
    char source[8192];
    int at = snprintf(source, sizeof(source),
                      "\\style(basic,font-family:\"Tinos\",font-size:10pt,leading:13pt)\n"
                      "\\style(opening,font-weight:700)\n"
                      "\\document(style:basic,size:a6,margin:10mm,baseline-grid:13pt)\n"
                      "\\paginate(s,columns:2,gutter:5mm){");
    for (size_t k = 0; k < 14; ++k)
    {
        at +=
            snprintf(source + at, sizeof(source) - (size_t)at, "%s%s", k ? "\n\n" : "",
                     k == 2 ? paragraph
                            : "Another paragraph of the same text, set as every one beside it is, "
                              "so that whatever one of them becomes says nothing of it.");
    }
    at += snprintf(source + at, sizeof(source) - (size_t)at, "}\n");
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.native = &worker;
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2341, &policy,
                                                  source, (size_t)at, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    for (size_t k = 0; k < sizeof(uses) / sizeof(*uses); ++k)
    {
        char used[512];
        CHECK((size_t)snprintf(used, sizeof(used), "%s%s%s", uses[k].before, paragraph,
                               uses[k].after) < sizeof(used));
        if (!table_source_edit(session, paragraph, used, 2 * k + 1, &report) ||
            !table_source_edit(session, used, paragraph, 2 * k + 2, &report))
        {
            fprintf(stderr, "FAIL: the first %s%s\n", uses[k].before, uses[k].after);
            return false;
        }
    }
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    puts("PASS one paragraph made the first of its kind and plain again, each kind equal to cold");
    return true;
}

/* `center-justify`, `end-justify` and `full-justify` (LANGUAGE §6) as Source edits: a justified
 * paragraph's last line moves to the centre or the end and back, the justified lines unchanged, and
 * is justified with the paragraph's breaks searched again; each layout, with and without plan reuse
 * and its verification, equals composing the same bytes cold. */
static bool center_justify_editing(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,align:justify)\n"
        "\\document(style: basic)\n"
        "\\paginate(t,width:2.6in,height:6in,margin:0.5in){Typography begins with the rhythm "
        "of ordinary prose.\n\nThe same words can form an uneven edge or a justified column.}\n";
    const litryn_live_native_policy saved = session_native;
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        session_native = saved;
        session_native.reuse_plans = reuse;
        session_native.verify_pages = reuse;
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2281 + reuse,
                                                      &policy, source, sizeof(source) - 1, NULL, 0,
                                                      NULL, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        CHECK(equals_cold(session, &report));

        static const struct
        {
            const char *from, *to;
            bool moves;
        } edits[] = {{"align:justify", "align:center-justify", true},
                     {"align:center-justify", "align:justify", true},
                     {"align:justify", "align:full-justify", true},
                     {"align:full-justify", "align:justify", true},
                     {"align:justify", "align:end-justify", true},
                     {"align:end-justify", "align:center-justify", true},
                     {"align:center-justify", "align:justify", true}};

        for (size_t i = 0; i < sizeof(edits) / sizeof(*edits); ++i)
        {
            litryn_vector before = {0};
            CHECK(litryn_editor_session_proof(session, report.revision, report.publication, false,
                                              0, SIZE_MAX, false, &before) == LITRYN_OK);
            size_t length = 0;
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            const char *found = strstr(bytes, edits[i].from);
            CHECK(found);
            const size_t at = (size_t)(found - bytes);
            const litryn_editor_source_change change = {at, at + strlen(edits[i].from), edits[i].to,
                                                        strlen(edits[i].to)};
            litryn_editor_command edit = {.sequence = i + 1,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                          .changes = &change,
                                          .count = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &edit, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
            CHECK(equals_cold(session, &report));
            litryn_vector after = {0};
            CHECK(litryn_editor_session_proof(session, report.revision, report.publication, false,
                                              0, SIZE_MAX, false, &after) == LITRYN_OK);
            const bool same =
                after.length == before.length && !memcmp(after.data, before.data, after.length);
            CHECK(same == !edits[i].moves);
            litryn_vector_destroy(&before);
            litryn_vector_destroy(&after);
        }
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    session_native = saved;
    puts("PASS center-justify centres a justified paragraph's last line, end-justify ends it and "
         "full-justify justifies it, equal to cold");
    return true;
}

/* One paragraph-fields command on the paragraph holding logical stop `at`; whether it
 * committed. */
static bool own_fields_refused(litryn_editor_session *session, size_t *sequence, size_t at,
                               litryn_editor_command c, bool *committed, unsigned *problem);

static bool own_fields(litryn_editor_session *session, size_t *sequence, size_t at,
                       litryn_editor_command c, bool *committed)
{
    unsigned problem = 0;
    return own_fields_refused(session, sequence, at, c, committed, &problem);
}

/* The paragraph's fields from the character at `at` selected, or from a caret before it. */
static bool fields_at(litryn_editor_session *session, size_t *sequence, size_t at, bool caret,
                      litryn_editor_command c, bool *committed, unsigned *problem)
{
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    litryn_live_edit_target a, b;
    CHECK(stop_target(session, at, false, &a) && stop_target(session, at + 1, true, &b));
    a.focus = caret ? a.anchor : b.anchor;
    c.sequence = (*sequence)++;
    c.revision = litryn_editor_session_state(session).revision;
    c.kind = LITRYN_EDITOR_PARAGRAPH_FIELDS;
    c.target = a;
    c.format_visual = true;
    litryn_editor_receipt receipt;
    /* A command the session cannot read (a NUL in its text) is refused before it is planned. */
    const litryn_result r = litryn_editor_session_execute(session, &c, &receipt);
    CHECK(r == LITRYN_OK || r == LITRYN_ERROR_INVALID_ARGUMENT);
    *committed = r == LITRYN_OK && receipt.status == LITRYN_OK && receipt.update.committed;
    *problem = r == LITRYN_OK ? receipt.refusal_problem : 0;
    return true;
}

/* As own_fields, with the problem a refusal names. */
static bool own_fields_refused(litryn_editor_session *session, size_t *sequence, size_t at,
                               litryn_editor_command c, bool *committed, unsigned *problem)
{
    return fields_at(session, sequence, at, false, c, committed, problem);
}

static bool undo_once(litryn_editor_session *session, size_t *sequence)
{
    const litryn_editor_command c = {.sequence = (*sequence)++,
                                     .revision = litryn_editor_session_state(session).revision,
                                     .kind = LITRYN_EDITOR_UNDO};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    return true;
}

/* A field bound to a shared value (LANGUAGE §5): the option written as the `\let` value's name, or
 * an expression reading it, one Undo step each; an expression reading no declared value, one that
 * could end the option, and a value of another kind than the field takes change nothing. */
static bool bound_fields_editing(const litryn_live_policy *policy, test_allocator_state *memory,
                                 litryn_u64 identity)
{
#define HEAD \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n\\document(style: basic)\n" \
    "\\let(gutter: 6pt)\n\\let(accent: (r: 200, g: 0, b: 0))\n\\let(tagline: \"x\")\n" \
    "\\paginate(t,width:3in,height:4in,margin:0.5in){"
    static const char source[] = HEAD "First.\n\nSecond.}\n";
    static const char bound[] = HEAD "\\block(space-after: gutter){First.}\n\nSecond.}\n";
    static const char twice[] = HEAD "\\block(space-after: gutter * 2){First.}\n\nSecond.}\n";
#undef HEAD
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(memory), identity, policy,
                                                  source, sizeof(source) - 1, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    size_t sequence = 1;
    bool committed = false;
    litryn_vector page;
    CHECK(proof_of(session, &page));
    litryn_vector_destroy(&page);
    litryn_editor_command c = {.furniture_field = LITRYN_LIVE_PARAGRAPH_SET,
                               .frame_fields = 7,
                               .text = "space-after:gutter",
                               .length = 18};
    CHECK(own_fields(session, &sequence, 0, c, &committed) && committed);
    CHECK(bytes_are(session, bound));
    CHECK(proof_of(session, &page));
    litryn_vector_destroy(&page);
    CHECK(undo_once(session, &sequence) && bytes_are(session, source));
    c.text = "space-after:gutter * 2";
    c.length = strlen(c.text);
    CHECK(own_fields(session, &sequence, 0, c, &committed) && committed);
    CHECK(bytes_are(session, twice));
    CHECK(proof_of(session, &page));
    litryn_vector_destroy(&page);
    CHECK(undo_once(session, &sequence) && bytes_are(session, source));
    static const char *const refused[] = {
        "space-after:margin",  "space-after:6pt",        "space-after:accent",
        "nothing:gutter",      "space-after:",           ":gutter",
        "space-after:(gutter", "space-after:gutter,x:1", "space-after:gutter){",
        "space-after:gutters", "space-after:tagline"};
    for (size_t i = 0; i < sizeof(refused) / sizeof(*refused); ++i)
    {
        c.text = refused[i];
        c.length = strlen(refused[i]);
        CHECK(own_fields(session, &sequence, 0, c, &committed) && !committed);
        CHECK(bytes_are(session, source));
    }
    /* A value of another kind names its problem. */
    unsigned problem = 0;
    c.text = "space-after:tagline";
    c.length = strlen(c.text);
    CHECK(own_fields_refused(session, &sequence, 0, c, &committed, &problem) && !committed);
    CHECK(problem != 0);
    /* A NUL inside the expression ends nothing: it is refused, not written. */
    c.text = "space-after:gutter\0";
    c.length = 19;
    CHECK(own_fields(session, &sequence, 0, c, &committed) && !committed);
    CHECK(bytes_are(session, source));
    litryn_editor_session_destroy(session);
    CHECK(!memory->live_count);
    return true;
}

/* One `protrusion-amounts` entry as the editor sends it (litryn_protrusion_amounts_spell): its left
 * and right in thousandths, LITRYN_PROTRUSION_UNSET for a side left out, then its characters'
 * length and bytes, padded to eight; the bytes written. */
static size_t amounts_entry(unsigned char *out, litryn_u64 left, litryn_u64 right,
                            const char *characters)
{
    const size_t length = strlen(characters);
    const litryn_u64 words[3] = {left, right, length};
    for (size_t w = 0; w < 3; ++w)
    {
        for (size_t i = 0; i < 8; ++i)
        {
            out[w * 8 + i] = (unsigned char)(words[w] >> (56 - 8 * i));
        }
    }
    const size_t padded = (length + 7) / 8 * 8;
    memset(out + 24, 0, padded);
    memcpy(out + 24, characters, length);
    return 24 + padded;
}

/* One style composition command with the editor's entries as its text: whether it committed. */
static bool amounts_style(litryn_editor_session *session, size_t *sequence, const char *style,
                          const unsigned char *entries, size_t length, bool inherit,
                          bool *committed)
{
    litryn_editor_command c = {.sequence = (*sequence)++,
                               .revision = litryn_editor_session_state(session).revision,
                               .kind = LITRYN_EDITOR_STYLE_COMPOSITION,
                               .composition_field = LITRYN_COMPOSITION_PROTRUSION_AMOUNTS,
                               .composition_inherit = inherit,
                               .text = (const char *)entries,
                               .length = length};
    c.style = style;
    litryn_editor_receipt receipt;
    const litryn_result r = litryn_editor_session_execute(session, &c, &receipt);
    CHECK(r == LITRYN_OK || r == LITRYN_ERROR_INVALID_ARGUMENT);
    *committed = r == LITRYN_OK && receipt.status == LITRYN_OK && receipt.update.committed;
    return true;
}

/* A `protrusion-amounts` list (LANGUAGE "Justification") written from the editor's entries, which
 * the session spells: a paragraph's own, a named style's and the document's, the empty list and
 * its removal, one checked edit and one Undo step each, equal to cold; a side past 100%, an entry
 * with neither side or no characters, malformed UTF-8 or a control character, an unknown style and
 * entries with a reset change nothing. */
static bool protrusion_amounts_editing(const litryn_live_policy *policy,
                                       test_allocator_state *memory, litryn_u64 identity)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,align:justify,protrusion:true)\n"
        "\\document(style: basic)\n\\style(body,font-size:11pt)\n"
        "\\paginate(t,width:2in,height:4in,margin:0.5in){\\block(body){The pilots read \u201cthe "
        "channel\u201d from the colour of the water.}\n\nSecond, with a comma.}\n";
    static const char list[] =
        "[(characters: \".,\", right: 70%), (characters: \"\u201c\\\"\", left: 50.5%)])";
    static const char compact[] =
        "[(characters:\".,\",right:70%),(characters:\"\u201c\\\"\",left:50.5%)])";
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(memory), identity, policy,
                                                  source, sizeof(source) - 1, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    size_t sequence = 1;
    bool committed = false;
    litryn_vector page;
    CHECK(proof_of(session, &page));
    litryn_vector_destroy(&page);
    unsigned char entries[256];
    size_t length = amounts_entry(entries, LITRYN_PROTRUSION_UNSET, 700, ".,");
    length += amounts_entry(entries + length, 505, LITRYN_PROTRUSION_UNSET, "\u201c\"");
    /* The paragraph's own. */
    litryn_editor_command c = {.furniture_field = LITRYN_LIVE_PARAGRAPH_SET,
                               .frame_fields = 8,
                               .text = (const char *)entries,
                               .length = length};
    CHECK(own_fields(session, &sequence, 0, c, &committed) && committed);
    CHECK(session_holds(session, "\\block(body, protrusion-amounts: [") &&
          session_holds(session, list));
    CHECK(proof_of(session, &page));
    litryn_vector_destroy(&page);
    /* The paragraph's set to the empty list, then removed, as Properties writes and resets it. */
    for (unsigned step = 0; step < 2; ++step)
    {
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK);
        litryn_live_edit_target a, b;
        CHECK(stop_target(session, 0, false, &a) && stop_target(session, 1, true, &b));
        a.focus = b.anchor;
        const litryn_editor_command own = {
            .sequence = sequence++,
            .revision = litryn_editor_session_state(session).revision,
            .kind = LITRYN_EDITOR_PARAGRAPH_COMPOSITION,
            .target = a,
            .format_visual = true,
            .composition_field = LITRYN_COMPOSITION_PROTRUSION_AMOUNTS,
            .composition_inherit = step == 1};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &own, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(session_holds(session, "\\block(body, protrusion-amounts: []){") == (step == 0));
        CHECK(proof_of(session, &page));
        litryn_vector_destroy(&page);
    }
    CHECK(session_holds(session, "\\block(body){"));
    CHECK(undo_once(session, &sequence) && undo_once(session, &sequence) &&
          undo_once(session, &sequence) && bytes_are(session, source));
    /* A named style's and the document's, the empty list, then the style's removed. */
    CHECK(amounts_style(session, &sequence, "body", entries, length, false, &committed) &&
          committed);
    CHECK(session_holds(session, "\\style(body,font-size:11pt,protrusion-amounts:[") &&
          session_holds(session, compact));
    CHECK(proof_of(session, &page));
    litryn_vector_destroy(&page);
    unsigned char hyphen[32];
    const size_t one = amounts_entry(hyphen, 0, 1000, "-");
    CHECK(amounts_style(session, &sequence, LITRYN_PUBLISHING_DOCUMENT_STYLE, hyphen, one, false,
                        &committed) &&
          committed);
    /* One entry is written alone, as a new one-item list is. */
    CHECK(session_holds(session, "\\document(style: basic, protrusion-amounts: (characters: "
                                 "\"-\", left: 0%, right: 100%))"));
    CHECK(proof_of(session, &page));
    litryn_vector_destroy(&page);
    litryn_editor_command empty = {.sequence = sequence++,
                                   .revision = litryn_editor_session_state(session).revision,
                                   .kind = LITRYN_EDITOR_STYLE_COMPOSITION,
                                   .composition_field = LITRYN_COMPOSITION_PROTRUSION_AMOUNTS};
    empty.style = "body";
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &empty, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    CHECK(session_holds(session, "\\style(body,font-size:11pt,protrusion-amounts:[])"));
    CHECK(proof_of(session, &page));
    litryn_vector_destroy(&page);
    empty.sequence = sequence++;
    empty.revision = litryn_editor_session_state(session).revision;
    empty.composition_inherit = true;
    CHECK(litryn_editor_session_execute(session, &empty, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    CHECK(session_holds(session, "\\style(body,font-size:11pt)"));
    CHECK(proof_of(session, &page));
    litryn_vector_destroy(&page);
    for (unsigned step = 0; step < 4; ++step)
    {
        CHECK(undo_once(session, &sequence));
    }
    CHECK(bytes_are(session, source));

    /* Refused, nothing written: a side past 100%, neither side, no characters, malformed UTF-8
     * (a stray byte, a sequence cut short) and a control character. */
    static const struct
    {
        litryn_u64 left, right;
        const char *characters;
    } refused[] = {{1001, LITRYN_PROTRUSION_UNSET, "."},
                   {LITRYN_PROTRUSION_UNSET, LITRYN_PROTRUSION_UNSET, "."},
                   {0, 0, ""},
                   {0, 0, "\xff"},
                   {0, 0, "\xe2\x80"},
                   {0, 0, "a\tb"},
                   {0, 2000, "."}};

    for (size_t i = 0; i < sizeof(refused) / sizeof(*refused); ++i)
    {
        unsigned char bad[32];
        c.text = (const char *)bad;
        c.length = amounts_entry(bad, refused[i].left, refused[i].right, refused[i].characters);
        CHECK(own_fields(session, &sequence, 0, c, &committed) && !committed);
        CHECK(amounts_style(session, &sequence, "body", bad, c.length, false, &committed) &&
              !committed);
        CHECK(bytes_are(session, source));
    }
    /* A list cut short, an unknown style and entries with a reset. */
    c.text = (const char *)entries;
    c.length = length - 8;
    CHECK(own_fields(session, &sequence, 0, c, &committed) && !committed);
    CHECK(amounts_style(session, &sequence, "missing", entries, length, false, &committed) &&
          !committed);
    CHECK(amounts_style(session, &sequence, "body", entries, length, true, &committed) &&
          !committed);
    CHECK(bytes_are(session, source));
    litryn_editor_session_destroy(session);
    CHECK(!memory->live_count);
    return true;
}

/* A paragraph's own values of any length (DEVELOPMENT "No artificial limits"): its colour named
 * by a `\\let` paint of 300 bytes and its space after bound to a `\\let` length of 1100, each
 * written whole in one Undo step. */
static bool long_fields_editing(const litryn_live_policy *policy, test_allocator_state *memory,
                                litryn_u64 identity)
{
    static char paint[301], length[1101];
    memset(paint, 'p', sizeof(paint) - 1);
    memset(length, 'g', sizeof(length) - 1);
    static char head[2048], source[4096], expected[4096];
    snprintf(head, sizeof(head),
             "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n\\document(style: basic)\n"
             "\\let(%s: (r: 200, g: 0, b: 0))\n\\let(%s: 6pt)\n"
             "\\paginate(t,width:3in,height:4in,margin:0.5in){",
             paint, length);
    snprintf(source, sizeof(source), "%sFirst.\n\nSecond.}\n", head);
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(memory), identity, policy,
                                                  source, strlen(source), NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    size_t sequence = 1;
    bool committed = false;
    litryn_vector page;
    litryn_editor_command c = {.furniture_field = LITRYN_LIVE_PARAGRAPH_SET,
                               .frame_fields = 1,
                               .property = {.field = LITRYN_PRESENTATION_COLOR,
                                            .text = (const unsigned char *)paint,
                                            .length = sizeof(paint) - 1}};
    /* A text property from a caret is the paragraph's; on selected text it would be a \format. */
    unsigned problem = 0;
    CHECK(fields_at(session, &sequence, 0, true, c, &committed, &problem) && committed);
    snprintf(expected, sizeof(expected), "%s\\block(color: %s){First.}\n\nSecond.}\n", head, paint);
    CHECK(bytes_are(session, expected));
    CHECK(proof_of(session, &page));
    litryn_vector_destroy(&page);
    CHECK(undo_once(session, &sequence) && bytes_are(session, source));
    static char bound[1200];
    snprintf(bound, sizeof(bound), "space-after:%s", length);
    c = (litryn_editor_command){.furniture_field = LITRYN_LIVE_PARAGRAPH_SET,
                                .frame_fields = 7,
                                .text = bound,
                                .length = strlen(bound)};
    CHECK(own_fields(session, &sequence, 0, c, &committed) && committed);
    snprintf(expected, sizeof(expected), "%s\\block(space-after: %s){First.}\n\nSecond.}\n", head,
             length);
    CHECK(bytes_are(session, expected));
    CHECK(proof_of(session, &page));
    litryn_vector_destroy(&page);
    CHECK(undo_once(session, &sequence) && bytes_are(session, source));
    litryn_editor_session_destroy(session);
    CHECK(!memory->live_count);
    return true;
}

/* A paragraph's first line's style (LANGUAGE §4, §6) set from Properties: its own scope writes
 * `first-line-style:` naming the style, one Undo step; a style setting what a line cannot take,
 * or no declared style, is refused, and Reset removes it. */
static bool first_line_own_editing(const litryn_live_policy *policy, test_allocator_state *memory,
                                   litryn_u64 identity)
{
#define HEAD \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n\\document(style: basic)\n" \
    "\\style(lead,caps:small)\n\\style(note,space-after:6pt)\n" \
    "\\paginate(t,width:3in,height:4in,margin:0.5in){"
    static const char source[] = HEAD "First.\n\nSecond.}\n";
    static const char led[] = HEAD "\\block(first-line-style: lead){First.}\n\nSecond.}\n";
#undef HEAD
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(memory), identity, policy,
                                                  source, sizeof(source) - 1, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    size_t sequence = 1;
    bool committed = false;
    litryn_vector page;
    litryn_editor_command c = {.furniture_field = LITRYN_LIVE_PARAGRAPH_SET,
                               .frame_fields = 2,
                               .paragraph_field = LITRYN_PUBLISHING_FIRST_LINE_STYLE};
    c.style = "lead";
    CHECK(own_fields(session, &sequence, 0, c, &committed) && committed);
    CHECK(bytes_are(session, led));
    CHECK(proof_of(session, &page));
    litryn_vector_destroy(&page);
    /* Reset removes it, and with it the \\block written to hold it. */
    litryn_editor_command reset = c;
    reset.paragraph_inherit = true;
    reset.style = NULL;
    CHECK(own_fields(session, &sequence, 0, reset, &committed) && committed);
    CHECK(bytes_are(session, source));
    CHECK(undo_once(session, &sequence) && bytes_are(session, led));
    CHECK(undo_once(session, &sequence) && bytes_are(session, source));
    /* A style setting a paragraph's spacing, and one not declared, are refused. */
    c.style = "note";
    CHECK(own_fields(session, &sequence, 0, c, &committed) && !committed);
    c.style = "gone";
    CHECK(own_fields(session, &sequence, 0, c, &committed) && !committed);
    CHECK(bytes_are(session, source));
    litryn_editor_session_destroy(session);
    CHECK(!memory->live_count);
    return true;
}

/* A paragraph's own style removed (the style bar's None, LANGUAGE §6): a \block's subject goes, and
 * with nothing else in its list the \block; a heading's or a quote's `style:` option goes, its
 * other options stay; one Undo step each. A paragraph whose scope names no style, or with no
 * scope, has none of its own to remove. */
static bool own_style_removal(const litryn_live_policy *policy, test_allocator_state *memory,
                              litryn_u64 identity)
{
#define HEAD \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n\\document(style: basic)\n" \
    "\\style(lead,space-after:12pt)\n\\paginate(t,width:3in,height:8in,margin:0.5in){"
#define ONE "\\block(lead){First.}"
#define TWO "\\block(lead, space-after: 6pt){Other.}"
#define THREE "\\heading(style: lead){Third.}"
#define REST "\n\n\\block(space-after: 6pt){Forth.}\n\nFifth.\n\n\\block(lead){Sixth.\n\nSeven.}}\n"
    static const char source[] = HEAD ONE "\n\n" TWO "\n\n" THREE REST;
    static const char *const removed[] = {
        HEAD "First.\n\n" TWO "\n\n" THREE REST,
        HEAD ONE "\n\n\\block(space-after: 6pt){Other.}\n\n" THREE REST,
        HEAD ONE "\n\n" TWO "\n\n\\heading{Third.}" REST,
    };
    static const char quoted[] = HEAD "\\quote(style: lead){Eighth.}}\n";
    static const char quote_removed[] = HEAD "\\quote{Eighth.}}\n";
#undef HEAD
#undef ONE
#undef TWO
#undef THREE
#undef REST
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(memory), identity, policy,
                                                  source, sizeof(source) - 1, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    size_t sequence = 1;
    bool committed = false;
    const litryn_editor_command c = {.furniture_field = LITRYN_LIVE_PARAGRAPH_NO_STYLE};
    for (size_t i = 0; i < 3; ++i)
    {
        CHECK(own_fields(session, &sequence, 7 * i, c, &committed) && committed);
        CHECK(bytes_are(session, removed[i]));
        CHECK(undo_once(session, &sequence) && bytes_are(session, source));
    }
    /* A scope naming no style, a paragraph with no scope, and one of two a scope round them
     * names a style for. */
    static const size_t none[] = {21, 28, 35};
    for (size_t i = 0; i < sizeof(none) / sizeof(*none); ++i)
    {
        CHECK(own_fields(session, &sequence, none[i], c, &committed) && !committed);
        CHECK(bytes_are(session, source));
    }
    litryn_editor_session_destroy(session);
    CHECK(!memory->live_count);
    /* A quote's style is its `style:` option, as a heading's: it goes, the quote stays. */
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(memory), identity + 1, policy,
                                                  quoted, sizeof(quoted) - 1, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    CHECK(own_fields(session, &sequence, 0, c, &committed) && committed);
    CHECK(bytes_are(session, quote_removed));
    CHECK(undo_once(session, &sequence) && bytes_are(session, quoted));
    litryn_editor_session_destroy(session);
    CHECK(!memory->live_count);
    return true;
}

/* One language's hyphenation exceptions (LANGUAGE §6) from Properties: written into \document's
 * record, another language added after it, the record removed with its last language, and a
 * \document declared where there is none; a list the graph refuses names its problem (3260).
 * One Undo step each. */
static bool exceptions_editing(const litryn_live_policy *policy, test_allocator_state *memory,
                               litryn_u64 identity)
{
#define STYLE "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
#define BODY "\\paginate(t,width:4in,height:4in,margin:0.5in){The harbourmaster.}\n"
    static const char source[] = STYLE
        "\\document(style: basic, hyphenate-exceptions: (en-us: [\"harbour-master\"]))\n" BODY;
    static const char bare[] = STYLE "\\document(style: basic)\n" BODY;
    static const char none[] = STYLE BODY;

    static const struct
    {
        const char *before, *value, *after;
        unsigned problem;
    } cases[] = {
        {source, "en-us\0harbour-master, light-house",
         STYLE "\\document(style: basic, hyphenate-exceptions: (en-us: [\"harbour-master\", "
               "\"light-house\"]))\n" BODY,
         0},
        {source, "de\0Schiff-fahrt",
         STYLE "\\document(style: basic, hyphenate-exceptions: (en-us: [\"harbour-master\"], de: "
               "[\"Schiff-fahrt\"]))\n" BODY,
         0},
        {source, "en-us\0", bare, 0},
        {none, "en-us\0tide-way",
         STYLE BODY "\\document(hyphenate-exceptions: (en-us: [\"tide-way\"]))\n", 0},
        {source, "en-us\0-tide", NULL, 3260},
        {source, "en-us\0tide-way tide-way", NULL, 3260},
    };

#undef STYLE
#undef BODY
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        litryn_editor_session *session;
        const char *before = cases[i].before;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(memory), identity, policy,
                                                      before, strlen(before), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        size_t sequence = 1;
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK);
        const char *value = cases[i].value;
        const litryn_editor_command c = {.sequence = sequence++,
                                         .revision = litryn_editor_session_state(session).revision,
                                         .kind = LITRYN_EDITOR_DOCUMENT_IDENTITY,
                                         .furniture_field = 9,
                                         .text = value,
                                         .length =
                                             strlen(value) + 1 + strlen(value + strlen(value) + 1)};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
        if (cases[i].after)
        {
            CHECK(receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(bytes_are(session, cases[i].after));
            litryn_vector page;
            CHECK(proof_of(session, &page));
            litryn_vector_destroy(&page);
            CHECK(undo_once(session, &sequence) && bytes_are(session, before));
        }
        else
        {
            CHECK(receipt.status != LITRYN_OK && receipt.refusal_problem == cases[i].problem);
            CHECK(bytes_are(session, before));
        }
        litryn_editor_session_destroy(session);
        CHECK(!memory->live_count);
    }
    return true;
}

/* A paragraph's box stroke and its rules (LANGUAGE §6): its edges' paint and width set from
 * Properties, one Undo step each. A paragraph with no scope gains one holding the new stroke; a
 * scope's own stroke changes as a frame's does; over one its style draws the scope writes only the
 * edge changed, which merges with the style's, `none` too, which hides the style's rule. A width
 * is written as typed, and Reset (empty) takes the scope's own part away. A width with nothing
 * painted, `none` with nothing drawn, Reset with nothing written and a paint naming no colour
 * change nothing. */
static bool box_stroke_editing(const litryn_live_policy *policy, test_allocator_state *memory,
                               litryn_u64 identity)
{
#define HEAD \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n\\document(style: basic)\n" \
    "\\let(rust: (r: 180, g: 80, b: 40))\n\\style(callout, stroke: (top: rust))\n" \
    "\\paginate(t,width:3in,height:4in,margin:0.5in){"
#define TAIL "\n\n\\block(callout){Second.}\n\n\\block(space-after: 6pt){Third.}}\n"
    static const char source[] = HEAD "First." TAIL;
    static const char ruled[] = HEAD "\\block(stroke: (bottom: rust)){First.}" TAIL;
    static const char copied[] = HEAD "First.\n\n\\block(callout, stroke: (bottom: rust)){Second.}"
                                      "\n\n\\block(space-after: 6pt){Third.}}\n";
    static const char thick[] =
        HEAD "First.\n\n\\block(callout, stroke: (bottom: (paint: rust, "
             "width: 2pt))){Second.}\n\n\\block(space-after: 6pt){Third.}}\n";
    static const char stroked[] = HEAD "First.\n\n\\block(callout){Second.}\n\n\\block(stroke: "
                                       "rust, space-after: 6pt){Third.}}\n";
    static const char wide[] = HEAD "First.\n\n\\block(callout){Second.}\n\n\\block(stroke: "
                                    "(paint: rust, width: 2pt), space-after: 6pt){Third.}}\n";
    static const char fine[] = HEAD "First.\n\n\\block(callout){Second.}\n\n\\block(stroke: "
                                    "(paint: rust, width: 1pt), space-after: 6pt){Third.}}\n";
    static const char hidden[] = HEAD "First.\n\n\\block(callout, stroke: (top: none)){Second.}"
                                      "\n\n\\block(space-after: 6pt){Third.}}\n";
    static const char disabled[] =
        HEAD "First.\n\n\\block(callout, stroke: none, fill: none){Second.}"
             "\n\n\\block(space-after: 6pt){Third.}}\n";
    static const char enabled[] = HEAD "\\block(stroke: black){First.}" TAIL;
#undef HEAD
#undef TAIL
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(memory), identity, policy,
                                                  source, sizeof(source) - 1, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    size_t sequence = 1;
    bool committed = false;
    litryn_vector page;
    /* The switch takes both paints in one history step, leaving its style untouched.
     * Repeating the same request at the new publication cannot replace an existing rule. */
    const litryn_editor_command on = {.furniture_field = LITRYN_LIVE_PARAGRAPH_BOX_ON};
    const litryn_editor_command off = {.furniture_field = LITRYN_LIVE_PARAGRAPH_BOX_OFF};
    CHECK(own_fields(session, &sequence, 7, on, &committed) && !committed);
    CHECK(own_fields(session, &sequence, 7, off, &committed) && committed);
    CHECK(bytes_are(session, disabled));
    CHECK(proof_of(session, &page));
    litryn_vector_destroy(&page);
    CHECK(own_fields(session, &sequence, 7, off, &committed) && !committed);
    CHECK(own_fields(session, &sequence, 7, on, &committed) && committed);
    CHECK(undo_once(session, &sequence));
    CHECK(undo_once(session, &sequence) && bytes_are(session, source));
    CHECK(own_fields(session, &sequence, 0, on, &committed) && committed);
    CHECK(bytes_are(session, enabled));
    CHECK(undo_once(session, &sequence) && bytes_are(session, source));
    /* The bottom rule's paint on a paragraph with no scope. */
    litryn_editor_command c = {.furniture_field = LITRYN_LIVE_PARAGRAPH_SET,
                               .frame_fields = 3,
                               .frame_columns = 8,
                               .text = "rust",
                               .length = 4};
    CHECK(own_fields(session, &sequence, 0, c, &committed) && committed);
    CHECK(bytes_are(session, ruled));
    CHECK(proof_of(session, &page));
    litryn_vector_destroy(&page);
    CHECK(undo_once(session, &sequence) && bytes_are(session, source));
    /* On a paragraph whose style draws the top rule: the bottom edge alone, over the style's. */
    CHECK(own_fields(session, &sequence, 7, c, &committed) && committed);
    CHECK(bytes_are(session, copied));
    CHECK(proof_of(session, &page));
    litryn_vector_destroy(&page);
    /* Then its width, in the paragraph's own stroke. */
    litryn_editor_command width = c;
    width.frame_columns = 9;
    width.text = "2";
    width.length = 1;
    CHECK(own_fields(session, &sequence, 7, width, &committed) && committed);
    CHECK(bytes_are(session, thick));
    CHECK(undo_once(session, &sequence) && bytes_are(session, copied));
    CHECK(undo_once(session, &sequence) && bytes_are(session, source));
    /* `none` over the style's top rule: written on the paragraph, it hides the rule. */
    litryn_editor_command hide = c;
    hide.frame_columns = 6;
    hide.text = "none";
    hide.length = 4;
    CHECK(own_fields(session, &sequence, 7, hide, &committed) && committed);
    CHECK(bytes_are(session, hidden));
    CHECK(proof_of(session, &page));
    litryn_vector_destroy(&page);
    CHECK(undo_once(session, &sequence) && bytes_are(session, source));
    /* The whole stroke's paint, then its width, on a scope with none. */
    c.frame_columns = 4;
    CHECK(own_fields(session, &sequence, 15, c, &committed) && committed);
    CHECK(bytes_are(session, stroked));
    c.frame_columns = 5;
    c.text = "2";
    c.length = 1;
    CHECK(own_fields(session, &sequence, 15, c, &committed) && committed);
    CHECK(bytes_are(session, wide));
    CHECK(proof_of(session, &page));
    litryn_vector_destroy(&page);
    /* The default width is written as typed; Reset takes the width away, leaving the paint. */
    c.text = "1";
    CHECK(own_fields(session, &sequence, 15, c, &committed) && committed);
    CHECK(bytes_are(session, fine));
    c.text = "";
    c.length = 0;
    CHECK(own_fields(session, &sequence, 15, c, &committed) && committed);
    CHECK(bytes_are(session, stroked));
    CHECK(undo_once(session, &sequence) && bytes_are(session, fine));
    CHECK(undo_once(session, &sequence) && bytes_are(session, wide));
    CHECK(undo_once(session, &sequence) && bytes_are(session, stroked));
    CHECK(undo_once(session, &sequence) && bytes_are(session, source));
    /* Refused: Reset of a width not written, a width with nothing painted, `none` with nothing
     * drawn, an unknown paint. */
    CHECK(own_fields(session, &sequence, 15, c, &committed) && !committed);
    c.text = "1";
    c.length = 1;
    c.frame_columns = 9;
    CHECK(own_fields(session, &sequence, 0, c, &committed) && !committed);
    c.frame_columns = 8;
    c.text = "none";
    c.length = 4;
    CHECK(own_fields(session, &sequence, 0, c, &committed) && !committed);
    unsigned problem = 0;
    c.text = "linen";
    c.length = 5;
    CHECK(own_fields_refused(session, &sequence, 0, c, &committed, &problem) && !committed);
    CHECK(problem == LITRYN_PUBLISHING_HINT_PROBLEM_BASE + LITRYN_PUBLISHING_HINT_PAINT_NAME);
    CHECK(bytes_are(session, source));
    litryn_editor_session_destroy(session);
    CHECK(!memory->live_count);
    return true;
}

/* Whether `json` holds `text`. */
static bool holds(const litryn_vector *json, const char *text)
{
    const size_t n = strlen(text);
    for (size_t i = 0; n <= json->length && i <= json->length - n; ++i)
    {
        if (!memcmp((const char *)json->data + i, text, n))
        {
            return true;
        }
    }
    return false;
}

/* One side of a paragraph's box inset (LANGUAGE §6), one Undo step each: a paragraph with no
 * scope gains one with the record of that side; a side of the record its scope writes is written
 * there, beside the others; one length becomes the record of the four sides; Reset (empty) takes
 * the side away, the record with its last side. Reset of a side not written, a side of an inset
 * read from \let, a value no length and a side already written as typed change nothing. */
static bool inset_side_editing(const litryn_live_policy *policy, test_allocator_state *memory,
                               litryn_u64 identity)
{
#define HEAD \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n\\document(style: basic)\n" \
    "\\let(pad: 3pt, sand: (r: 230, g: 220, b: 200))\n" \
    "\\style(callout, fill: sand, inset: 6pt)\n" \
    "\\paginate(t,width:3in,height:4in,margin:0.5in){"
#define TAIL "\n\n\\block(fill: sand, inset: pad){Third.}}\n"
    static const char source[] = HEAD "First.\n\n\\block(callout, inset: 4pt){Second.}" TAIL;
    static const char topped[] =
        HEAD "\\block(inset: (top: 2pt)){First.}\n\n\\block(callout, inset: 4pt){Second.}" TAIL;
    static const char four[] = HEAD "First.\n\n\\block(callout, inset: (top: 4pt, right: 4pt, "
                                    "bottom: 4pt, left: 0pt)){Second.}" TAIL;
    static const char three[] = HEAD "First.\n\n\\block(callout, inset: (right: 4pt, bottom: 4pt, "
                                     "left: 0pt)){Second.}" TAIL;
    static const char left[] = HEAD "First.\n\n\\block(callout, inset: (left: 0pt)){Second.}" TAIL;
    static const char gone[] = HEAD "First.\n\n\\block(callout){Second.}" TAIL;
#undef HEAD
#undef TAIL
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(memory), identity, policy,
                                                  source, sizeof(source) - 1, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    size_t sequence = 1;
    bool committed = false;
    litryn_vector page;
    /* The top side on a paragraph with no scope. */
    litryn_editor_command c = {.furniture_field = LITRYN_LIVE_PARAGRAPH_SET,
                               .frame_fields = 3,
                               .frame_columns = 10,
                               .text = "2",
                               .length = 1};
    CHECK(own_fields(session, &sequence, 0, c, &committed) && committed);
    CHECK(bytes_are(session, topped));
    CHECK(proof_of(session, &page));
    litryn_vector_destroy(&page);
    CHECK(undo_once(session, &sequence) && bytes_are(session, source));
    /* The left side of one length: the record of the four, `0` written `0pt`. */
    c.frame_columns = 13;
    c.text = "0";
    CHECK(own_fields(session, &sequence, 7, c, &committed) && committed);
    CHECK(bytes_are(session, four));
    CHECK(proof_of(session, &page));
    litryn_vector_destroy(&page);
    /* Already written as typed: no edit. */
    CHECK(own_fields(session, &sequence, 7, c, &committed) && !committed);
    /* Reset of the top, then of the right and bottom: the record keeps the left alone. */
    c.text = NULL;
    c.length = 0;
    c.frame_columns = 10;
    CHECK(own_fields(session, &sequence, 7, c, &committed) && committed);
    CHECK(bytes_are(session, three));
    c.frame_columns = 11;
    CHECK(own_fields(session, &sequence, 7, c, &committed) && committed);
    c.frame_columns = 12;
    CHECK(own_fields(session, &sequence, 7, c, &committed) && committed);
    CHECK(bytes_are(session, left));
    /* Reset of the top, which is no longer written, changes nothing; of the left, the record. */
    c.frame_columns = 10;
    CHECK(own_fields(session, &sequence, 7, c, &committed) && !committed);
    c.frame_columns = 13;
    CHECK(own_fields(session, &sequence, 7, c, &committed) && committed);
    CHECK(bytes_are(session, gone));
    CHECK(proof_of(session, &page));
    litryn_vector_destroy(&page);
    for (size_t i = 0; i < 4; ++i)
    {
        CHECK(undo_once(session, &sequence));
    }
    CHECK(bytes_are(session, four));
    CHECK(undo_once(session, &sequence) && bytes_are(session, source));
    /* Refused: Reset of a side on a paragraph with no inset, a side of an inset read from \let,
     * and a value no length. */
    CHECK(own_fields(session, &sequence, 0, c, &committed) && !committed);
    c.text = "2";
    c.length = 1;
    CHECK(own_fields(session, &sequence, 15, c, &committed) && !committed);
    c.text = "wide";
    c.length = 4;
    CHECK(own_fields(session, &sequence, 7, c, &committed) && !committed);
    CHECK(bytes_are(session, source));
    litryn_editor_session_destroy(session);
    CHECK(!memory->live_count);
    return true;
}

/* The options of the list round an item's paragraph (LANGUAGE §6 "Lists", §8), written on the
 * `\list` as given and read back as written: a numbering and a marker gap set, one removed, one
 * Undo step each; a value the graph refuses and a paragraph in no list change nothing. */
static bool list_options_editing(const litryn_live_policy *policy, test_allocator_state *memory,
                                 litryn_u64 identity)
{
    static const char source[] = "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
                                 "\\document(style: basic)\n"
                                 "\\paginate(t,width:3in,height:4in,margin:0.5in){Steps:\n\n"
                                 "\\list(kind:numbered){\\item{Read the gauge.}\n"
                                 "\\item{Write it down.}}}\n";
    static const char numbered[] = "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
                                   "\\document(style: basic)\n"
                                   "\\paginate(t,width:3in,height:4in,margin:0.5in){Steps:\n\n"
                                   "\\list(kind:numbered,numbering:roman){\\item{Read the gauge.}\n"
                                   "\\item{Write it down.}}}\n";
    static const char gapped[] = "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
                                 "\\document(style: basic)\n"
                                 "\\paginate(t,width:3in,height:4in,margin:0.5in){Steps:\n\n"
                                 "\\list(kind:numbered,numbering:roman,marker-gap:4pt){"
                                 "\\item{Read the gauge.}\n"
                                 "\\item{Write it down.}}}\n";
    static const char removed[] = "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
                                  "\\document(style: basic)\n"
                                  "\\paginate(t,width:3in,height:4in,margin:0.5in){Steps:\n\n"
                                  "\\list(kind:numbered,marker-gap:4pt){"
                                  "\\item{Read the gauge.}\n"
                                  "\\item{Write it down.}}}\n";
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(memory), identity, policy,
                                                  source, sizeof(source) - 1, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    size_t sequence = 1;
    bool committed = false;
    litryn_vector page;
    CHECK(proof_of(session, &page));
    litryn_vector_destroy(&page);
    /* A stop inside the item "Write it down.", the third paragraph. */
    const size_t item = 30;
    litryn_editor_command numbering = {.furniture_field = LITRYN_LIVE_PARAGRAPH_SET,
                                       .frame_fields = 4,
                                       .frame_columns = 2,
                                       .text = "roman",
                                       .length = 5};
    CHECK(own_fields(session, &sequence, item, numbering, &committed) && committed);
    CHECK(bytes_are(session, numbered));
    litryn_editor_command gap = {.furniture_field = LITRYN_LIVE_PARAGRAPH_SET,
                                 .frame_fields = 4,
                                 .frame_columns = 1,
                                 .text = "4pt",
                                 .length = 3};
    CHECK(own_fields(session, &sequence, item, gap, &committed) && committed);
    CHECK(bytes_are(session, gapped));
    CHECK(proof_of(session, &page));
    litryn_vector_destroy(&page);
    {
        litryn_live_edit_target a;
        CHECK(stop_target(session, item, false, &a));
        litryn_vector json;
        CHECK(paragraph_fields(session, a, 4096, &json) == LITRYN_OK);
        static const char read[] =
            "{\"scopes\":[{\"own\":true,\"cell\":false,\"after\":null,\"style\":\"\","
            "\"fields\":[]}],\"indents\":1,\"list\":[[\"kind\",\"numbered\",139],"
            "[\"numbering\",\"roman\",158],[\"marker-gap\",\"4pt\",175]],";
        /* What the item resolves to: its style's family and size, the regular weight, and no
         * leading where nothing writes one (it follows the face). */
        static const char effective[] =
            "\"effective\":{\"font-family\":\"Tinos\",\"font-weight\":\"400\",";
        const bool matched = json.length > sizeof(read) - 1 &&
                             !memcmp(json.data, read, sizeof(read) - 1) &&
                             holds(&json, "\"counted\":null,") && holds(&json, effective) &&
                             holds(&json, "\"font-size\":\"12pt\"") && !holds(&json, "\"leading\"");
        if (!matched)
        {
            fprintf(stderr, "JSON %.*s\n", (int)json.length, (const char *)json.data);
        }
        CHECK(matched);
        litryn_vector_destroy(&json);
    }
    /* A gap the graph refuses changes nothing; the paragraph before the list stands in none. */
    litryn_editor_command wide = gap;
    wide.text = "wide";
    wide.length = 4;
    CHECK(own_fields(session, &sequence, item, wide, &committed) && !committed);
    CHECK(own_fields(session, &sequence, 0, gap, &committed) && !committed);
    CHECK(bytes_are(session, gapped));
    /* An empty value removes the option. */
    litryn_editor_command none = numbering;
    none.text = NULL;
    none.length = 0;
    CHECK(own_fields(session, &sequence, item, none, &committed) && committed);
    CHECK(bytes_are(session, removed));
    CHECK(proof_of(session, &page));
    litryn_vector_destroy(&page);
    CHECK(undo_once(session, &sequence) && bytes_are(session, gapped));
    litryn_editor_session_destroy(session);
    CHECK(!memory->live_count);
    return true;
}

/* The numbered element round a heading's paragraph (LANGUAGE §8): read with its kind, label, own
 * options and its kind's `for:` style's; its own start written on it and its kind's numbering in
 * that style, one Undo step each; a value the graph refuses and a paragraph in no numbered element
 * change nothing. */
static bool counted_options_editing(const litryn_live_policy *policy, test_allocator_state *memory,
                                    litryn_u64 identity)
{
    static const char source[] = "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
                                 "\\style(for:\\heading(level:1),numbering:upper-roman)\n"
                                 "\\document(style: basic)\n"
                                 "\\paginate(t,width:3in,height:4in,margin:0.5in){Notes.\n\n"
                                 "\\heading{Tides}\n\nHigh water.}\n";
    static const char started[] = "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
                                  "\\style(for:\\heading(level:1),numbering:upper-roman)\n"
                                  "\\document(style: basic)\n"
                                  "\\paginate(t,width:3in,height:4in,margin:0.5in){Notes.\n\n"
                                  "\\heading(start: 4){Tides}\n\nHigh water.}\n";
    static const char roman[] = "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
                                "\\style(for:\\heading(level:1),numbering:roman)\n"
                                "\\document(style: basic)\n"
                                "\\paginate(t,width:3in,height:4in,margin:0.5in){Notes.\n\n"
                                "\\heading{Tides}\n\nHigh water.}\n";
    static const char bare[] = "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
                               "\\document(style: basic)\n"
                               "\\paginate(t,width:3in,height:4in,margin:0.5in){Notes.\n\n"
                               "\\heading{Tides}\n\nHigh water.}\n";
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(memory), identity, policy,
                                                  source, sizeof(source) - 1, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    size_t sequence = 1;
    bool committed = false;
    litryn_vector page;
    CHECK(proof_of(session, &page));
    litryn_vector_destroy(&page);
    /* A stop inside "Tides", the second paragraph. */
    const size_t heading = 9;
    {
        litryn_live_edit_target a;
        CHECK(stop_target(session, heading, false, &a));
        litryn_vector json;
        CHECK(paragraph_fields(session, a, 4096, &json) == LITRYN_OK);
        static const char read[] =
            "\"counted\":{\"element\":\"heading\",\"kind\":\"\",\"number\":\"I\","
            "\"own\":[],\"style\":[[\"numbering\",\"upper-roman\",88]],\"caption\":null},"
            "\"boxPainted\":false,\"effective\":{";
        if (!holds(&json, read))
        {
            fprintf(stderr, "JSON %.*s\n", (int)json.length, (const char *)json.data);
        }
        CHECK(holds(&json, read));
        litryn_vector_destroy(&json);
    }
    litryn_editor_command start = {.furniture_field = LITRYN_LIVE_PARAGRAPH_SET,
                                   .frame_fields = 5,
                                   .frame_columns = 1,
                                   .text = "4",
                                   .length = 1};
    CHECK(own_fields(session, &sequence, heading, start, &committed) && committed);
    CHECK(bytes_are(session, started));
    CHECK(proof_of(session, &page));
    litryn_vector_destroy(&page);
    /* A start the graph refuses changes nothing; the first paragraph stands in no heading. */
    litryn_editor_command bad = start;
    bad.text = "x";
    CHECK(own_fields(session, &sequence, heading, bad, &committed) && !committed);
    CHECK(own_fields(session, &sequence, 0, start, &committed) && !committed);
    CHECK(bytes_are(session, started));
    CHECK(undo_once(session, &sequence) && bytes_are(session, source));
    /* Its own style: a declared style's name; a name no style has, or one that is no name,
     * changes nothing. */
    litryn_editor_command styled = {.furniture_field = LITRYN_LIVE_PARAGRAPH_SET,
                                    .frame_fields = 5,
                                    .frame_columns = 2,
                                    .text = "basic",
                                    .length = 5};
    CHECK(own_fields(session, &sequence, heading, styled, &committed) && committed);
    size_t styled_length = 0;
    CHECK(strstr((const char *)litryn_editor_session_bytes(session, &styled_length),
                 "\\heading(style: basic){Tides}"));
    CHECK(proof_of(session, &page));
    litryn_vector_destroy(&page);
    CHECK(undo_once(session, &sequence) && bytes_are(session, source));
    static const char *const unstyled[] = {"absent", "basic,start:2", "2basic", "basic."};
    for (size_t i = 0; i < sizeof(unstyled) / sizeof(*unstyled); ++i)
    {
        litryn_editor_command wrong = styled;
        wrong.text = unstyled[i];
        wrong.length = strlen(unstyled[i]);
        CHECK(own_fields(session, &sequence, heading, wrong, &committed) && !committed);
        CHECK(bytes_are(session, source));
    }
    /* Its kind's numbering, in the kind's `for:` style; removing the style's one option removes
     * the declaration. */
    litryn_editor_command kind = {.furniture_field = LITRYN_LIVE_PARAGRAPH_SET,
                                  .frame_fields = 6,
                                  .frame_columns = 0,
                                  .text = "roman",
                                  .length = 5};
    CHECK(own_fields(session, &sequence, heading, kind, &committed) && committed);
    CHECK(bytes_are(session, roman));
    litryn_editor_command removed = kind;
    removed.text = NULL;
    removed.length = 0;
    CHECK(own_fields(session, &sequence, heading, removed, &committed) && committed);
    CHECK(bytes_are(session, bare));
    CHECK(proof_of(session, &page));
    litryn_vector_destroy(&page);
    CHECK(undo_once(session, &sequence) && bytes_are(session, roman));
    CHECK(undo_once(session, &sequence) && bytes_are(session, source));
    litryn_editor_session_destroy(session);
    CHECK(!memory->live_count);
    return true;
}

/* A numbered kind's label style (LANGUAGE "Numbering, logical order and the outline"), a declared
 * style's name written into the kind's `for:` style: one checked edit, one Undo step. */
static bool counted_label_style_editing(const litryn_live_policy *policy,
                                        test_allocator_state *memory, litryn_u64 identity)
{
    static const char source[] = "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
                                 "\\style(for:\\heading(level:1),numbering:upper-roman)\n"
                                 "\\document(style: basic)\n"
                                 "\\paginate(t,width:3in,height:4in,margin:0.5in){Notes.\n\n"
                                 "\\heading{Tides}\n\nHigh water.}\n";
    static const char labelled[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
        "\\style(for:\\heading(level:1),label-style:basic,numbering:upper-roman)\n"
        "\\document(style: basic)\n"
        "\\paginate(t,width:3in,height:4in,margin:0.5in){Notes.\n\n"
        "\\heading{Tides}\n\nHigh water.}\n";
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(memory), identity, policy,
                                                  source, sizeof(source) - 1, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    size_t sequence = 1;
    bool committed = false;
    litryn_vector page;
    CHECK(proof_of(session, &page));
    litryn_vector_destroy(&page);
    const size_t heading = 9; /* A stop inside "Tides". */
    const litryn_editor_command label = {.furniture_field = LITRYN_LIVE_PARAGRAPH_SET,
                                         .frame_fields = 6,
                                         .frame_columns = 3,
                                         .text = "basic",
                                         .length = 5};
    CHECK(own_fields(session, &sequence, heading, label, &committed) && committed);
    CHECK(bytes_are(session, labelled));
    CHECK(proof_of(session, &page));
    litryn_vector_destroy(&page);
    CHECK(undo_once(session, &sequence) && bytes_are(session, source));
    litryn_editor_session_destroy(session);
    CHECK(!memory->live_count);
    return true;
}

/* The first stop whose paragraph's fields hold `read`, which the first paragraph's do not. */
static bool caption_stop(litryn_editor_session *session, const char *read, size_t *caption)
{
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    *caption = 0;
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
    for (size_t i = 0; i < geometry.count * 2 && !*caption; ++i)
    {
        litryn_native_edit_stop stop;
        if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) !=
                LITRYN_OK ||
            stop.after)
        {
            continue;
        }
        litryn_live_edit_target a;
        CHECK(stop_target(session, stop.logical, false, &a));
        litryn_vector json;
        CHECK(paragraph_fields(session, a, 4096, &json) == LITRYN_OK);
        const bool shown = holds(&json, read);
        CHECK(stop.logical || (!shown && holds(&json, "\"counted\":null")));
        *caption = shown ? stop.logical : 0;
        litryn_vector_destroy(&json);
    }
    CHECK(*caption);
    return true;
}

/* A caption's label separator (LANGUAGE §8): read from, and written into, the `for: \\caption`
 * style, its text spelled as a String; one checked edit, one Undo step. Only in a caption. */
static bool caption_separator_editing(const litryn_live_policy *policy,
                                      test_allocator_state *memory, litryn_u64 identity)
{
#define HEAD "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
#define TAIL \
    "\\document(style: basic)\n" \
    "\\paginate(t,width:3in,height:4in,margin:0.5in){Notes.\n\n" \
    "\\figure{\\rectangle(width:1in,height:1in,fill:black)\\caption{Ford.}}\n\nHigh water.}\n"
    static const char source[] = HEAD "\\style(for:\\caption,label-separator:\": \")\n" TAIL;
    static const char dashed[] = HEAD "\\style(for:\\caption,label-separator:\" - \")\n" TAIL;
    static const char bare[] = HEAD TAIL;
#undef HEAD
#undef TAIL
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(memory), identity, policy,
                                                  source, sizeof(source) - 1, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    size_t sequence = 1;
    bool committed = false;
    litryn_vector page;
    CHECK(proof_of(session, &page));
    litryn_vector_destroy(&page);
    /* The first stop whose paragraph is the caption reads its captions' separator; "Notes."
     * reads none. */
    static const char read[] = "\"caption\":[[\"label-separator\",\"\\\": \\\"\",";
    size_t caption = 0;
    CHECK(caption_stop(session, read, &caption));
    litryn_editor_command separator = {.furniture_field = LITRYN_LIVE_PARAGRAPH_SET,
                                       .frame_fields = 6,
                                       .frame_columns = 4,
                                       .text = " - ",
                                       .length = 3};
    CHECK(own_fields(session, &sequence, caption, separator, &committed) && committed);
    CHECK(bytes_are(session, dashed));
    CHECK(proof_of(session, &page));
    litryn_vector_destroy(&page);
    /* Its label is a byte longer now. */
    CHECK(caption_stop(session, "\"caption\":[[\"label-separator\",\"\\\" - \\\"\",", &caption));
    /* Outside a caption, or out of range, it changes nothing. */
    CHECK(own_fields(session, &sequence, 0, separator, &committed) && !committed);
    litryn_editor_command wrong = separator;
    wrong.text = "0123456789abcdef";
    wrong.length = 16;
    CHECK(own_fields(session, &sequence, caption, wrong, &committed) && !committed);
    CHECK(bytes_are(session, dashed));
    litryn_editor_command removed = separator;
    removed.text = NULL;
    removed.length = 0;
    CHECK(own_fields(session, &sequence, caption, removed, &committed) && committed);
    CHECK(bytes_are(session, bare));
    CHECK(undo_once(session, &sequence) && bytes_are(session, dashed));
    CHECK(undo_once(session, &sequence) && bytes_are(session, source));
    litryn_editor_session_destroy(session);
    CHECK(!memory->live_count);
    return true;
}

/* A value of a numbered element's or its kind's option is held at its length, however long: a
 * style name of 300 bytes written as the kind's label style and as the element's own style, each
 * one checked edit, undone and redone to the same bytes. */
static bool counted_long_value_editing(const litryn_live_policy *policy,
                                       test_allocator_state *memory, litryn_u64 identity)
{
    char name[301];
    name[0] = 's';
    memset(name + 1, 'a', sizeof(name) - 2);
    name[sizeof(name) - 1] = 0;
#define STYLES "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n\\style(%s,font-weight:700)\n"
#define BODY(heading) \
    "\\document(style: basic)\n\\paginate(t,width:3in,height:4in,margin:0.5in){Notes.\n\n" \
    "\\heading" heading "{Tides}\n\nHigh water.}\n"
    char source[1024], labelled[1024], owned[1024];
    CHECK(snprintf(source, sizeof(source),
                   STYLES "\\style(for:\\heading(level:1),numbering:upper-roman)\n" BODY(""),
                   name) < (int)sizeof(source));
    CHECK(
        snprintf(labelled, sizeof(labelled),
                 STYLES
                 "\\style(for:\\heading(level:1),label-style:%s,numbering:upper-roman)\n" BODY(""),
                 name, name) < (int)sizeof(labelled));
    CHECK(snprintf(owned, sizeof(owned),
                   STYLES
                   "\\style(for:\\heading(level:1),numbering:upper-roman)\n" BODY("(style: %s)"),
                   name, name) < (int)sizeof(owned));
#undef BODY
#undef STYLES
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(memory), identity, policy,
                                                  source, strlen(source), NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    size_t sequence = 1;
    bool committed = false;
    const size_t heading = 9; /* A stop inside "Tides". */
    const litryn_editor_command written[2] = {{.furniture_field = LITRYN_LIVE_PARAGRAPH_SET,
                                               .frame_fields = 6,
                                               .frame_columns = 3,
                                               .text = name,
                                               .length = strlen(name)},
                                              {.furniture_field = LITRYN_LIVE_PARAGRAPH_SET,
                                               .frame_fields = 5,
                                               .frame_columns = 2,
                                               .text = name,
                                               .length = strlen(name)}};
    const char *const expected[2] = {labelled, owned};
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(own_fields(session, &sequence, heading, written[i], &committed) && committed);
        CHECK(bytes_are(session, expected[i]));
        CHECK(undo_once(session, &sequence) && bytes_are(session, source));
        const litryn_editor_command redo = {.sequence = sequence++,
                                            .revision =
                                                litryn_editor_session_state(session).revision,
                                            .kind = LITRYN_EDITOR_REDO};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &redo, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(bytes_are(session, expected[i]));
        CHECK(undo_once(session, &sequence) && bytes_are(session, source));
    }
    litryn_editor_session_destroy(session);
    CHECK(!memory->live_count);
    return true;
}

/* A paragraph in a numbered element is read from the graph its publication holds: at a caret in
 * the first of many such elements the reading allocates what it does in the first of few. */
static bool counted_readings_make_no_graph(const litryn_live_policy *policy,
                                           test_allocator_state *memory, litryn_u64 identity)
{
    static const struct
    {
        const char *written, *element;
    } elements[] = {
        {"\\heading{Tides}\n\nHigh water.\n\n", "heading"},
        {"\\table{\\row{Tides | High}\\caption{Water}}\n\n", "table"},
        {"\\figure{\\rectangle(width: 1cm, height: 1cm)\\caption{Tides}}\n\n", "figure"},
        {"Tides\\footnote{High water.}\n\n", "footnote"}};

    static const size_t counts[] = {8, 200};
    for (size_t e = 0; e < sizeof(elements) / sizeof(*elements); ++e)
    {
        char counted[64];
        CHECK(snprintf(counted, sizeof(counted), "\"counted\":{\"element\":\"%s\"",
                       elements[e].element) < (int)sizeof(counted));
        size_t made[2] = {0};
        for (size_t n = 0; n < 2; ++n)
        {
            char source[16384];
            size_t length =
                (size_t)snprintf(source, sizeof(source),
                                 "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
                                 "\\document(style: basic)\n\\paginate(t,width:4in,height:5in,"
                                 "margin:0.5in){\n");
            for (size_t i = 0; i < counts[n]; ++i)
            {
                length += (size_t)snprintf(source + length, sizeof(source) - length, "%s",
                                           elements[e].written);
                CHECK(length < sizeof(source) - 4);
            }
            length += (size_t)snprintf(source + length, sizeof(source) - length, "}\n");
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create_with_files(
                      test_allocator_make(memory), identity + 2 * e + n, policy, source, length,
                      NULL, 0, NULL, &session) == LITRYN_OK);
            CHECK(ready(session));
            /* The first caret in such an element. */
            litryn_live_edit_target caret;
            litryn_vector json;
            bool found = false;
            for (size_t stop = 0; !found; ++stop)
            {
                if (!target_of(session, stop, stop, &caret))
                {
                    fprintf(stderr, "no caret of %zu stops in a %s\n", stop, elements[e].element);
                    return false;
                }
                if (paragraph_fields(session, caret, 65536, &json) == LITRYN_OK)
                {
                    found = holds(&json, counted);
                    litryn_vector_destroy(&json);
                }
            }
            const size_t before = memory->allocations;
            CHECK(paragraph_fields(session, caret, 65536, &json) == LITRYN_OK);
            made[n] = memory->allocations - before;
            litryn_vector_destroy(&json);
            litryn_editor_session_destroy(session);
            CHECK(!memory->live_count);
        }
        if (made[0] != made[1])
        {
            fprintf(stderr, "%s: %zu allocations among %zu, %zu among %zu\n", elements[e].element,
                    made[0], counts[0], made[1], counts[1]);
        }
        CHECK(made[0] == made[1]);
    }
    return true;
}

/* A paragraph's own fields (LANGUAGE §6) as one checked edit and one Undo step each: a paragraph
 * field and a box option set among its scope's options, or in a new \block round a paragraph
 * with none; moved into its style; moved into a new style based on its style, which it takes;
 * all removed. A paragraph without a style of its own has none to update, and a declared name is
 * no new style's. Each state equals a cold compile, with and without plan reuse. */
static bool paragraph_fields_editing(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
        "\\style(Body,base:basic,space-after:6pt)\n"
        "\\document(style: basic)\n"
        "\\paginate(t,width:3in,height:4in,margin:0.5in){\\block(Body){First paragraph.}\n\n"
        "Second paragraph.}\n";
    static const char set[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
        "\\style(Body,base:basic,space-after:6pt)\n"
        "\\document(style: basic)\n"
        "\\paginate(t,width:3in,height:4in,margin:0.5in){\\block(Body, keep-together: true, "
        "inset: 4pt){First paragraph.}\n\nSecond paragraph.}\n";
    static const char updated[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
        "\\style(Body,base:basic,space-after:6pt,keep-together:true,inset:4pt)\n"
        "\\document(style: basic)\n"
        "\\paginate(t,width:3in,height:4in,margin:0.5in){\\block(Body){First paragraph.}\n\n"
        "Second paragraph.}\n";
    static const char created[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
        "\\style(Body,base:basic,space-after:6pt)\n"
        "\\document(style: basic)\n"
        "\\paginate(t,width:3in,height:4in,margin:0.5in){\\block(Lead){First paragraph.}\n\n"
        "Second paragraph.}\n"
        "\\style(Lead, base: Body, keep-together: true, inset: 4pt)\n";
    static const char second[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
        "\\style(Body,base:basic,space-after:6pt)\n"
        "\\document(style: basic)\n"
        "\\paginate(t,width:3in,height:4in,margin:0.5in){\\block(Body){First paragraph.}\n\n"
        "\\block(keep-together: true){Second paragraph.}}\n";
    const litryn_live_native_policy saved = session_native;
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        session_native = saved;
        session_native.reuse_plans = reuse;
        session_native.verify_pages = reuse;
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2301 + reuse,
                                                      &policy, source, sizeof(source) - 1, NULL, 0,
                                                      NULL, &session) == LITRYN_OK);
        size_t sequence = 1;
        bool committed = false;
        litryn_vector page;
        CHECK(proof_of(session, &page));
        litryn_vector_destroy(&page);
        /* The same sequence can replay the edit, but a different em factor must be refused. */
        litryn_live_edit_target caret;
        CHECK(stop_target(session, 0, false, &caret));
        caret.focus = caret.anchor;
        litryn_editor_command spacing = {.sequence = sequence++,
                                         .revision = litryn_editor_session_state(session).revision,
                                         .kind = LITRYN_EDITOR_PARAGRAPH_FIELDS,
                                         .target = caret,
                                         .format_visual = true,
                                         .furniture_field = LITRYN_LIVE_PARAGRAPH_SET,
                                         .frame_fields = 2,
                                         .paragraph_field = LITRYN_PUBLISHING_LEADING,
                                         .paragraph_length = {{0, 1, false}, {9, 5, false}}};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &spacing, &receipt) == LITRYN_OK &&
              receipt.update.committed && session_holds(session, "leading: 1.8em"));
        CHECK(litryn_editor_session_execute(session, &spacing, &receipt) == LITRYN_OK &&
              receipt.replayed);
        spacing.paragraph_length.em.numerator = 12;
        CHECK(litryn_editor_session_execute(session, &spacing, &receipt) ==
              LITRYN_ERROR_REVISION_MISMATCH);
        CHECK(undo_once(session, &sequence) && bytes_are(session, source));
        /* Set: a paragraph field, then a box option. */
        litryn_editor_command keep = {.furniture_field = LITRYN_LIVE_PARAGRAPH_SET,
                                      .frame_fields = 2,
                                      .paragraph_field = LITRYN_PUBLISHING_KEEP_TOGETHER,
                                      .paragraph_choice = 1,
                                      .paragraph_length = {{0, 1, false}, {0, 1, false}}};
        CHECK(own_fields(session, &sequence, 0, keep, &committed) && committed);
        litryn_editor_command inset = {.furniture_field = LITRYN_LIVE_PARAGRAPH_SET,
                                       .frame_fields = 3,
                                       .frame_columns = 2,
                                       .text = "4",
                                       .length = 1};
        CHECK(own_fields(session, &sequence, 0, inset, &committed) && committed);
        CHECK(bytes_are(session, set));
        /* A fill naming no paint is refused with its problem, the source unchanged. */
        litryn_editor_command fill = {.furniture_field = LITRYN_LIVE_PARAGRAPH_SET,
                                      .frame_fields = 3,
                                      .text = "linen",
                                      .length = 5};
        unsigned problem = 0;
        CHECK(own_fields_refused(session, &sequence, 0, fill, &committed, &problem) && !committed);
        CHECK(problem == LITRYN_PUBLISHING_HINT_PROBLEM_BASE + LITRYN_PUBLISHING_HINT_PAINT_NAME);
        CHECK(bytes_are(session, set));
        CHECK(proof_of(session, &page));
        litryn_vector_destroy(&page);
        /* A box option's empty value removes it (Reset), one Undo step. */
        litryn_editor_command unset = inset;
        unset.text = "";
        unset.length = 0;
        CHECK(own_fields(session, &sequence, 0, unset, &committed) && committed);
        size_t unset_length = 0;
        CHECK(strstr((const char *)litryn_editor_session_bytes(session, &unset_length),
                     "\\block(Body, keep-together: true){First paragraph.}"));
        CHECK(proof_of(session, &page));
        litryn_vector_destroy(&page);
        CHECK(undo_once(session, &sequence) && bytes_are(session, set));
        CHECK(proof_of(session, &page));
        litryn_vector_destroy(&page);
        /* Read back: its own scope's fields as written, each with the byte its value starts at,
         * and its style. */
        {
            litryn_live_edit_target a;
            CHECK(stop_target(session, 0, false, &a));
            litryn_vector json;
            CHECK(paragraph_fields(session, a, 4096, &json) == LITRYN_OK);
            static const char read[] =
                "{\"scopes\":[{\"own\":true,\"cell\":false,\"after\":true,\"style\":"
                "\"Body\",\"fields\":[[\"keep-together\",\"true\",188],"
                "[\"inset\",\"4pt\",201]]}],\"indents\":2,\"list\":null,"
                "\"kinds\":{\"level\":0,\"problem\":0,\"named\":false,\"now\":[\"body\"],"
                "\"can\":[\"heading\",\"list\",\"numbered-list\",\"quote\",\"body\"]},"
                "\"link\":null,"
                "\"table\":null,\"counted\":null,"
                "\"boxPainted\":false,\"effective\":{\"font-family\":\"Tinos\",\"font-weight\":"
                "\"400\",\"tracking\":"
                "\"0em\","
                "\"font-size\":\"12pt\",\"baseline-shift\":\"0pt\",\"space-before\":\"0pt\","
                "\"space-after\":\"6pt\",\"start-indent\":\"0pt\",\"first-indent\":\"0pt\","
                "\"end-indent\":\"0pt\"},\"differ\":[],\"text\":{\"mixed\":[],\"given\":[],"
                "\"effective\":{\"font-family\":\"Tinos\",\"font-weight\":\"400\","
                "\"tracking\":\"0em\",\"font-size\":\"12pt\",\"baseline-shift\":\"0pt\"},"
                "\"caret\":true,\"empty\":false,\"marks\":0,\"idle\":[]}}";
            if (json.length != sizeof(read) - 1 || memcmp(json.data, read, json.length))
            {
                fprintf(stderr, "JSON %.*s\n", (int)json.length, (const char *)json.data);
            }
            CHECK(json.length == sizeof(read) - 1 && !memcmp(json.data, read, json.length));
            litryn_vector_destroy(&json);
        }
        /* Update Style from Selection, one Undo step. */
        litryn_editor_command update = {.furniture_field = LITRYN_LIVE_PARAGRAPH_UPDATE_STYLE};
        CHECK(own_fields(session, &sequence, 0, update, &committed) && committed);
        CHECK(bytes_are(session, updated));
        CHECK(proof_of(session, &page));
        litryn_vector_destroy(&page);
        CHECK(undo_once(session, &sequence) && bytes_are(session, set));
        /* New Style from Selection: a declared name refuses; a new one is based on Body. */
        litryn_editor_command fresh = {.furniture_field = LITRYN_LIVE_PARAGRAPH_NEW_STYLE};
        fresh.style = "Body";
        CHECK(own_fields(session, &sequence, 0, fresh, &committed) && !committed);
        CHECK(bytes_are(session, set));
        fresh.style = "Lead";
        CHECK(own_fields(session, &sequence, 0, fresh, &committed) && committed);
        CHECK(bytes_are(session, created));
        CHECK(proof_of(session, &page));
        litryn_vector_destroy(&page);
        CHECK(undo_once(session, &sequence) && bytes_are(session, set));
        /* Clear Overrides keeps the style. */
        litryn_editor_command clear = {.furniture_field = LITRYN_LIVE_PARAGRAPH_CLEAR};
        CHECK(own_fields(session, &sequence, 0, clear, &committed) && committed);
        CHECK(bytes_are(session, source));
        /* A paragraph with no scope gains one; it has no style of its own to update. */
        CHECK(own_fields(session, &sequence, 17, keep, &committed) && committed);
        CHECK(bytes_are(session, second));
        CHECK(proof_of(session, &page));
        litryn_vector_destroy(&page);
        CHECK(own_fields(session, &sequence, 17, update, &committed) && !committed);
        /* Removing the one thing it set takes its scope with it. */
        keep.paragraph_inherit = true;
        keep.paragraph_choice = 0;
        CHECK(own_fields(session, &sequence, 17, keep, &committed) && committed);
        CHECK(bytes_are(session, source));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
        /* A heading's style is its `style:` option. */
        static const char heading[] = "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
                                      "\\document(style: basic)\n"
                                      "\\paginate(t,width:3in,height:4in,margin:0.5in){"
                                      "\\heading(level:1,keep-together:true){Title}}\n";
        static const char styled[] = "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
                                     "\\document(style: basic)\n"
                                     "\\paginate(t,width:3in,height:4in,margin:0.5in){"
                                     "\\heading(level:1,style:H){Title}}\n"
                                     "\\style(H,keep-together:true)\n";
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2311 + reuse,
                                                      &policy, heading, sizeof(heading) - 1, NULL,
                                                      0, NULL, &session) == LITRYN_OK);
        litryn_editor_command named = {.furniture_field = LITRYN_LIVE_PARAGRAPH_NEW_STYLE,
                                       .compact_source = true};
        named.style = "H";
        CHECK(own_fields(session, &sequence, 0, named, &committed) && committed);
        CHECK(bytes_are(session, styled));
        CHECK(proof_of(session, &page));
        litryn_vector_destroy(&page);
        CHECK(undo_once(session, &sequence) && bytes_are(session, heading));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
        /* So is a quote's: it has no subject (litryn_command_subject), so a new style is never
         * written as `\quote(name){`. */
        static const char quoted[] = "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
                                     "\\document(style: basic)\n"
                                     "\\paginate(t,width:3in,height:4in,margin:0.5in){"
                                     "\\quote(keep-together:true){Said}}\n";
        static const char quote_styled[] = "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
                                           "\\document(style: basic)\n"
                                           "\\paginate(t,width:3in,height:4in,margin:0.5in){"
                                           "\\quote(style:Q){Said}}\n"
                                           "\\style(Q,keep-together:true)\n";
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2313 + reuse,
                                                      &policy, quoted, sizeof(quoted) - 1, NULL, 0,
                                                      NULL, &session) == LITRYN_OK);
        named.style = "Q";
        CHECK(own_fields(session, &sequence, 0, named, &committed) && committed);
        CHECK(bytes_are(session, quote_styled));
        CHECK(proof_of(session, &page));
        litryn_vector_destroy(&page);
        CHECK(undo_once(session, &sequence) && bytes_are(session, quoted));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
        CHECK(list_options_editing(&policy, &memory, 2321 + reuse));
        CHECK(bound_fields_editing(&policy, &memory, 2391 + reuse));
        CHECK(long_fields_editing(&policy, &memory, 2403 + reuse));
        CHECK(protrusion_amounts_editing(&policy, &memory, 2409 + reuse));
        CHECK(box_stroke_editing(&policy, &memory, 2393 + reuse));
        CHECK(inset_side_editing(&policy, &memory, 2397 + reuse));
        CHECK(first_line_own_editing(&policy, &memory, 2395 + reuse));
        CHECK(own_style_removal(&policy, &memory, 2397 + reuse));
        CHECK(exceptions_editing(&policy, &memory, 2401 + reuse));
        CHECK(counted_options_editing(&policy, &memory, 2381 + reuse));
        CHECK(counted_label_style_editing(&policy, &memory, 2403 + reuse));
        CHECK(counted_long_value_editing(&policy, &memory, 2405 + reuse));
        CHECK(caption_separator_editing(&policy, &memory, 2407 + reuse));
        CHECK(counted_readings_make_no_graph(&policy, &memory, 2421 + 8 * reuse));
    }
    session_native = saved;
    puts("PASS a paragraph's own fields set, moved into its style or a new one and cleared, and "
         "its list's and numbered element's options set and removed, a language's hyphenation "
         "exceptions written, protrusion amounts written from entries, "
         "one checked edit and one Undo step each, equal to cold");
    return true;
}

/* `direction` (LANGUAGE §6): Latin text set right to left starts at the right edge, its
 * closing full stop at the left. Source edits write it on the style, turn it and remove it (the
 * text's own direction is left to right, so removing `ltr` paints the same page); the paragraph
 * controls' writer sets it on one paragraph and inherits it again, refusing "from its text" as a
 * value; typing into the right-to-left paragraph. Each step equals a cold compile, with and
 * without plan reuse and its verification. */
static bool direction_editing(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,align:start)\n"
        "\\document(style: basic)\n"
        "\\paginate(t,width:3in,height:4in,margin:0.5in){Right to left Latin text starts at the "
        "right.\n\nThe second paragraph follows the first.}\n";
    const litryn_live_native_policy saved = session_native;
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        session_native = saved;
        session_native.reuse_plans = reuse;
        session_native.verify_pages = reuse;
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2291 + reuse,
                                                      &policy, source, sizeof(source) - 1, NULL, 0,
                                                      NULL, &session) == LITRYN_OK);
        litryn_vector plain;
        CHECK(proof_of(session, &plain));
        size_t sequence = 1;

        static const struct
        {
            const char *from, *to;
            int same_as_plain; /* 1 the plain page, 0 another, -1 the step before's. */
        } edits[] = {{"align:start", "align:start,direction:rtl", 0},
                     {"direction:rtl", "direction:ltr", 1},
                     {",direction:ltr", "", 1}};

        for (size_t i = 0; i < sizeof(edits) / sizeof(*edits); ++i)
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
                  receipt.status == LITRYN_OK && receipt.update.committed);
            litryn_vector after;
            CHECK(proof_of(session, &after));
            CHECK(same_proof(&after, &plain) == (edits[i].same_as_plain == 1));
            litryn_vector_destroy(&after);
        }
        CHECK(bytes_are(session, source));
        /* The paragraph controls' writer: the first paragraph right to left, then inherited. */
        for (long value = 0; value <= 2; value += 2)
        {
            litryn_live_edit_target a, b;
            CHECK(stop_target(session, 0, false, &a) && stop_target(session, 5, true, &b));
            a.focus = b.anchor;
            const litryn_editor_command c = {.sequence = sequence++,
                                             .revision =
                                                 litryn_editor_session_state(session).revision,
                                             .kind = LITRYN_EDITOR_PARAGRAPH_COMPOSITION,
                                             .target = a,
                                             .format_visual = true,
                                             .composition_field = LITRYN_COMPOSITION_DIRECTION,
                                             .composition_amount = value};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
            CHECK((receipt.status == LITRYN_OK && receipt.update.committed) == (value == 2));
        }
        size_t length = 0;
        CHECK(strstr((const char *)litryn_editor_session_bytes(session, &length),
                     "direction: rtl){Right to left"));
        litryn_vector turned;
        CHECK(proof_of(session, &turned));
        CHECK(!same_proof(&turned, &plain));
        CHECK(type_at(session, 6, 0, "Z", sequence++));
        litryn_vector typed;
        CHECK(proof_of(session, &typed));
        CHECK(!same_proof(&typed, &turned));
        litryn_vector_destroy(&typed);
        {
            litryn_live_edit_target a, b;
            CHECK(stop_target(session, 0, false, &a) && stop_target(session, 5, true, &b));
            a.focus = b.anchor;
            const litryn_editor_command c = {.sequence = sequence++,
                                             .revision =
                                                 litryn_editor_session_state(session).revision,
                                             .kind = LITRYN_EDITOR_PARAGRAPH_COMPOSITION,
                                             .target = a,
                                             .format_visual = true,
                                             .composition_field = LITRYN_COMPOSITION_DIRECTION,
                                             .composition_inherit = true};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
        }
        CHECK(!strstr((const char *)litryn_editor_session_bytes(session, &length), "direction"));
        litryn_vector back;
        CHECK(proof_of(session, &back));
        /* Edit style's Writing direction: the style right to left (both paragraphs move), a
         * third value refused, then inherited again. */
        for (unsigned step = 0; step < 3; ++step)
        {
            litryn_editor_command c = {.sequence = sequence++,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_STYLE_COMPOSITION,
                                       .composition_field = LITRYN_COMPOSITION_DIRECTION,
                                       .composition_amount = step == 1 ? 3 : 2,
                                       .composition_inherit = step == 2};
            c.style = "basic";
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
            CHECK((receipt.status == LITRYN_OK && receipt.update.committed) == (step != 1));
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            CHECK(!!strstr(bytes, "direction:rtl") == (step < 2));
            litryn_vector styled;
            CHECK(proof_of(session, &styled));
            CHECK(same_proof(&styled, &back) == (step == 2));
            litryn_vector_destroy(&styled);
        }
        litryn_vector_destroy(&back);
        litryn_vector_destroy(&turned);
        litryn_vector_destroy(&plain);
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    session_native = saved;
    puts("PASS direction sets Latin text right to left from Source, the paragraph controls and "
         "Edit style, equal to cold");
    return true;
}

/* What `session` shows between logical `from` and `to` selected. */
static bool range_target(litryn_editor_session *session, size_t from, size_t to,
                         litryn_live_edit_target *out)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
    size_t ends[] = {SIZE_MAX, 0};
    for (size_t i = 0; i < geometry.count * 2; ++i)
    {
        litryn_native_edit_stop stop;
        if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) == LITRYN_OK)
        {
            ends[0] = !stop.after && stop.logical >= from && stop.logical < ends[0] ? stop.logical
                                                                                    : ends[0];
            ends[1] =
                stop.after && stop.logical <= to && stop.logical > ends[1] ? stop.logical : ends[1];
        }
    }
    litryn_live_edit_target focus;
    CHECK(stop_target(session, ends[0], false, out) && stop_target(session, ends[1], true, &focus));
    out->focus = focus.anchor;
    return true;
}

/* An alignment given to a selection is the own `align` of each figure, table, equation and object
 * on lines of its own that it holds (LANGUAGE "Where a table, figure or equation stands"), and of
 * its paragraphs the composition; reset takes it away. Justified text says no place: what stands
 * apart stays. A numbered equation refuses the end, where its number stands. */
static bool elements_aligned(void)
{
#define EA_HEAD \
    "\\page(page,width:8in,height:10in){\\frame(f,x:1in,y:1in,width:5in,height:8in)}\n" \
    "\\story(a,through:[f]){"
#define EA_BOX "\\rectangle(width: 1in, height: 0.5in, fill: black)"

    enum
    {
        RESET = -1,
        START,
        CENTER,
        END,
        JUSTIFY,
    };

    static const struct
    {
        const char *text;
        size_t from, to;
        int align;
        const char *expected; /* NULL: refused. */
        unsigned problem;
    } cases[] = {
        {"\\equation{a+b}", 0, SIZE_MAX, END, "\\equation(align: end){a+b}", 0},
        {"\\equation(align: end){a+b}", 0, SIZE_MAX, START, "\\equation(align: start){a+b}", 0},
        {"\\equation(align: end){a+b}", 0, SIZE_MAX, RESET, "\\equation{a+b}", 0},
        {"\\equation(numbering: arabic){a+b}", 0, SIZE_MAX, START,
         "\\equation(numbering: arabic, align: start){a+b}", 0},
        {"\\equation(numbering: arabic){a+b}", 0, SIZE_MAX, END, NULL, 3345},
        {"\\equation{a+b}", 0, SIZE_MAX, JUSTIFY, NULL, 0},
        {"Words.\n\n\\equation{a+b}", 0, SIZE_MAX, END,
         "\\align(end){Words.}\n\n\\equation(align: end){a+b}", 0},
        {"Words.\n\n\\equation(numbering: arabic){a+b}", 0, SIZE_MAX, END,
         "\\align(end){Words.}\n\n\\equation(numbering: arabic){a+b}", 0},
        {"Words.\n\n\\equation{a+b}", 0, SIZE_MAX, JUSTIFY,
         "\\align(justify){Words.}\n\n\\equation{a+b}", 0},
        {"\\table{\\row{aa | bb}}", 0, SIZE_MAX, END, "\\table(align: end){\\row{aa | bb}}", 0},
        {"\\table{\\row{aa | bb}}", 0, SIZE_MAX, JUSTIFY,
         "\\table{\\row{\\cell(align: justify){aa} | \\cell(align: justify){bb}}}", 0},
        {"\\table{\\row{aa | bb}}", 0, 2, END, "\\table{\\row{\\cell(align: end){aa} | bb}}", 0},
        {"\\table{\\row{aa}}", 0, SIZE_MAX, END, "\\table{\\row{\\cell(align: end){aa}}}", 0},
        {"Words.\n\n\\table{\\row{aa | bb}\\caption{Cap}}\n\nMore.", 0, SIZE_MAX, END,
         "\\align(end){Words.}\n\n\\table(align: end){\\row{aa | bb}\\caption{Cap}}\n\n"
         "\\align(end){More.}",
         0},
        {"Words.\n\n\\figure(f){" EA_BOX "\\caption{Cap}}\n\nMore.", 0, SIZE_MAX, END,
         "\\align(end){Words.}\n\n\\figure(f, align: end){" EA_BOX "\\caption{Cap}}\n\n"
         "\\align(end){More.}",
         0},
        {"Words.\n\n\\figure{\\caption{Cap}" EA_BOX "}\n\nMore.", 0, SIZE_MAX, CENTER,
         "\\align(center){Words.}\n\n\\figure(align: center){\\caption{Cap}" EA_BOX
         "}\n\n\\align(center){More.}",
         0},
        {"Words.\n\n\\rectangle(anchor: above, width: 1in, height: 0.5in, fill: black)\n\nMore.", 0,
         SIZE_MAX, END,
         "\\align(end){Words.}\n\n\\rectangle(anchor: above, width: 1in, height: 0.5in, "
         "fill: black, align: end)\n\n\\align(end){More.}",
         0},
        {"Words.\n\n" EA_BOX "\n\nMore.", 0, SIZE_MAX, END,
         "\\align(end){Words.}\n\n\\align(end){" EA_BOX "}\n\n\\align(end){More.}", 0},
        {"\\align(end){Words.\n\n\\figure{" EA_BOX "}\n\nMore.}", 0, SIZE_MAX, START,
         "\\figure(align: start){" EA_BOX "}", 0},
        {"\\list{\\item{One\n\n\\equation{a+b}}}", 0, SIZE_MAX, CENTER,
         "\\equation(align: center){a+b}", 0},
    };

    litryn_vector stix;
    CHECK(read_fixture(LITRYN_TEST_ROOT "/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf",
                       &stix));
    const litryn_live_native_policy saved = session_native;
    session_native.math_font = (litryn_font_resource){.bytes = stix.data, .length = stix.length};
    size_t failures = 0;
    for (size_t k = 0; k < sizeof(cases) / sizeof(*cases); ++k)
    {
        char source[1024];
        const int length = snprintf(source, sizeof(source), "%s%s}\n", EA_HEAD, cases[k].text);
        CHECK(length > 0 && (size_t)length < sizeof(source));
        litryn_live_policy policy = session_policy();
        policy.native = &session_native;
        policy.editable = true;
        litryn_editor_session *session;
        litryn_live_report report;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 1993, &policy,
                                                      source, (size_t)length, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        litryn_live_edit_target target;
        CHECK(range_target(session, cases[k].from, cases[k].to, &target));
        litryn_composition_spec spec = {0};
        spec.justify = cases[k].align == JUSTIFY;
        spec.placement = cases[k].align == CENTER ? LITRYN_COMPOSITION_PLACE_CENTER
                         : cases[k].align == END  ? LITRYN_COMPOSITION_PLACE_END
                                                  : LITRYN_COMPOSITION_PLACE_START;
        const litryn_editor_command c = {
            .sequence = 1,
            .revision = litryn_editor_session_state(session).revision,
            .kind = LITRYN_EDITOR_PARAGRAPH_COMPOSITION,
            .target = target,
            .format_visual = true,
            .composition_field = LITRYN_COMPOSITION_ALIGNMENT,
            .composition_inherit = cases[k].align == RESET,
            .composition_amount =
                cases[k].align == RESET
                    ? 0
                    : litryn_composition_value(&spec, LITRYN_COMPOSITION_ALIGNMENT)};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
        const bool done = receipt.status == LITRYN_OK && receipt.update.committed;
        size_t written = 0;
        const char *bytes = (const char *)litryn_editor_session_bytes(session, &written);
        const unsigned problem = done ? 0 : receipt.refusal_problem;
        if (done != (cases[k].expected != NULL) || problem != cases[k].problem ||
            (done && !strstr(bytes, cases[k].expected)))
        {
            fprintf(stderr, "elements aligned %zu %s, problem %u: %.*s\n", k,
                    done ? "committed" : "refused", problem, (int)written, bytes);
            ++failures;
        }
        else if (done)
        {
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK &&
                  equals_cold(session, &report));
        }
        litryn_editor_session_destroy(session);
    }
#undef EA_HEAD
#undef EA_BOX
    session_native = saved;
    litryn_vector_destroy(&stix);
    CHECK(!failures);
    puts(
        "PASS an alignment over figures, tables, equations and objects is their own, over text its "
        "paragraphs'");
    return true;
}

/* `composer` is one composition field (LANGUAGE §6): a justified paragraph in a narrow measure
 * breaks otherwise line by line. Source writes it on the document's style and takes it back; the
 * paragraph controls' writer sets it on one paragraph and inherits it again; Edit style sets it
 * on the style, refusing a third value. Each step equals a cold compile, with and without plan
 * reuse and its verification. */
static bool composer_editing(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,align:justify)\n"
        "\\document(style: basic)\n"
        "\\paginate(t,width:2.5in,height:6in,margin:0.4in){Composition decides where lines "
        "break; a paragraph-wide composer weighs every break together while a line composer "
        "takes each line as it comes, so their results differ in narrow justified measures with "
        "long words like incomprehensibility and characteristically.\n\nA second paragraph "
        "follows.}\n";
    const litryn_live_native_policy saved = session_native;
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        session_native = saved;
        session_native.reuse_plans = reuse;
        session_native.verify_pages = reuse;
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2297 + reuse,
                                                      &policy, source, sizeof(source) - 1, NULL, 0,
                                                      NULL, &session) == LITRYN_OK);
        litryn_vector plain;
        CHECK(proof_of(session, &plain));
        size_t sequence = 1;

        static const struct
        {
            const char *from, *to;
            bool same_as_plain;
        } edits[] = {{"align:justify", "align:justify,composer:line", false},
                     {"composer:line", "composer:paragraph", true},
                     {",composer:paragraph", "", true}};

        for (size_t i = 0; i < sizeof(edits) / sizeof(*edits); ++i)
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
                  receipt.status == LITRYN_OK && receipt.update.committed);
            litryn_vector after;
            CHECK(proof_of(session, &after));
            CHECK(same_proof(&after, &plain) == edits[i].same_as_plain);
            litryn_vector_destroy(&after);
        }
        CHECK(bytes_are(session, source));
        /* The paragraph controls' writer: a third value refused, then line by line. */
        for (long value = 2; value >= 1; --value)
        {
            litryn_live_edit_target a, b;
            CHECK(stop_target(session, 0, false, &a) && stop_target(session, 5, true, &b));
            a.focus = b.anchor;
            const litryn_editor_command c = {.sequence = sequence++,
                                             .revision =
                                                 litryn_editor_session_state(session).revision,
                                             .kind = LITRYN_EDITOR_PARAGRAPH_COMPOSITION,
                                             .target = a,
                                             .format_visual = true,
                                             .composition_field = LITRYN_COMPOSITION_COMPOSER,
                                             .composition_amount = value};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
            CHECK((receipt.status == LITRYN_OK && receipt.update.committed) == (value == 1));
        }
        size_t length = 0;
        CHECK(strstr((const char *)litryn_editor_session_bytes(session, &length),
                     "composer: line){Composition"));
        litryn_vector lined;
        CHECK(proof_of(session, &lined));
        CHECK(!same_proof(&lined, &plain));
        {
            litryn_live_edit_target a, b;
            CHECK(stop_target(session, 0, false, &a) && stop_target(session, 5, true, &b));
            a.focus = b.anchor;
            const litryn_editor_command c = {.sequence = sequence++,
                                             .revision =
                                                 litryn_editor_session_state(session).revision,
                                             .kind = LITRYN_EDITOR_PARAGRAPH_COMPOSITION,
                                             .target = a,
                                             .format_visual = true,
                                             .composition_field = LITRYN_COMPOSITION_COMPOSER,
                                             .composition_inherit = true};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
        }
        CHECK(!strstr((const char *)litryn_editor_session_bytes(session, &length), "composer:"));
        litryn_vector back;
        CHECK(proof_of(session, &back));
        CHECK(same_proof(&back, &plain));
        /* Edit style's composer: the style line by line, a third value refused, then inherited. */
        for (unsigned step = 0; step < 3; ++step)
        {
            litryn_editor_command c = {.sequence = sequence++,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_STYLE_COMPOSITION,
                                       .composition_field = LITRYN_COMPOSITION_COMPOSER,
                                       .composition_amount = step == 1 ? 2 : 1,
                                       .composition_inherit = step == 2};
            c.style = "basic";
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
            CHECK((receipt.status == LITRYN_OK && receipt.update.committed) == (step != 1));
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            CHECK(!!strstr(bytes, "composer:line") == (step < 2));
            litryn_vector styled;
            CHECK(proof_of(session, &styled));
            CHECK(same_proof(&styled, &back) == (step == 2));
            litryn_vector_destroy(&styled);
        }
        litryn_vector_destroy(&back);
        litryn_vector_destroy(&lined);
        litryn_vector_destroy(&plain);
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    session_native = saved;
    puts("PASS composer is a composition field: Source, the paragraph controls and Edit style set "
         "it, equal to cold");
    return true;
}

static bool nested_composition_editing(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
        "\\document(style: basic)\n"
        "\\paginate(t,width:3.2in,height:6in,margin:0.4in){Intro.\n\n"
        "\\block(align:justify){Body text here.\n\n"
        "\\heading(level: 2){Headings long enough to wrap in a narrow justified measure, as "
        "headings sometimes are.}\n\n\\list{\\item{Listed.}}\n\n\\quote{Quoted.}\n\n"
        "\\block(hyphenate:false){Inner.}\n\n\\table{\\row{\\cell{Cell.}}}}\n\nOutro.}\n";
    const litryn_live_native_policy saved = session_native;
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        session_native = saved;
        session_native.reuse_plans = reuse;
        session_native.verify_pages = reuse;
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2311 + reuse,
                                                      &policy, source, sizeof(source) - 1, NULL, 0,
                                                      NULL, &session) == LITRYN_OK);
        litryn_vector plain;
        CHECK(proof_of(session, &plain));
        size_t sequence = 1;
        /* Logical offsets: "Intro." 0, "Body text here." 7, the heading 23. */
        const unsigned align = 1u << LITRYN_COMPOSITION_ALIGNMENT;
        litryn_live_edit_target body, heading;
        litryn_editor_composition_state state;
        CHECK(stop_target(session, 8, false, &body) && stop_target(session, 24, false, &heading));
        CHECK(litryn_editor_session_paragraph_settings(session, body, &state) == LITRYN_OK);
        CHECK(state.spec.justify && (state.specified & align) &&
              state.scopes[LITRYN_COMPOSITION_ALIGNMENT] == LITRYN_COMPOSITION_LOCAL_SCOPE);
        CHECK(litryn_editor_session_paragraph_settings(session, heading, &state) == LITRYN_OK);
        CHECK(state.spec.justify && !(state.specified & align) &&
              state.scopes[LITRYN_COMPOSITION_ALIGNMENT] == LITRYN_COMPOSITION_ENCLOSING_SCOPE &&
              state.spec.composer == LITRYN_COMPOSER_PARAGRAPH);
        /* A list item, a quote and a nested block take the block's alignment too, the nested
         * block its own hyphenation over it, and a table's cell as much (LANGUAGE §6 step 4).
         * Logical offsets inside "Listed." 111, "Quoted." 120, "Inner." 126 and "Cell." 132. */
        {
            static const size_t at[] = {111, 120, 126};
            for (size_t i = 0; i < 3; ++i)
            {
                litryn_live_edit_target nested;
                CHECK(stop_target(session, at[i], false, &nested));
                CHECK(litryn_editor_session_paragraph_settings(session, nested, &state) ==
                      LITRYN_OK);
                CHECK(state.spec.justify && state.scopes[LITRYN_COMPOSITION_ALIGNMENT] ==
                                                LITRYN_COMPOSITION_ENCLOSING_SCOPE);
                CHECK((i == 2) == (state.scopes[LITRYN_COMPOSITION_HYPHENATION] ==
                                   LITRYN_COMPOSITION_LOCAL_SCOPE));
            }
            litryn_live_edit_target cell;
            CHECK(stop_target(session, 132, false, &cell));
            CHECK(litryn_editor_session_paragraph_settings(session, cell, &state) == LITRYN_OK);
            CHECK(state.spec.justify && !(state.specified & align) &&
                  state.scopes[LITRYN_COMPOSITION_ALIGNMENT] == LITRYN_COMPOSITION_ENCLOSING_SCOPE);
        }
        /* The block's composer, written in Source (the controls refuse a paragraph of a block
         * holding several), reaches the heading. */
        {
            size_t length = 0;
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            const size_t at = (size_t)(strstr(bytes, "align:justify)") - bytes) + 13;
            const litryn_editor_source_change change = {at, at, ",composer:line", 14};
            const litryn_editor_command c = {.sequence = sequence++,
                                             .revision =
                                                 litryn_editor_session_state(session).revision,
                                             .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                             .changes = &change,
                                             .count = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
        }
        size_t length = 0;
        CHECK(strstr((const char *)litryn_editor_session_bytes(session, &length),
                     "\\block(align:justify,composer:line){Body"));
        litryn_vector lined;
        CHECK(proof_of(session, &lined));
        CHECK(!same_proof(&lined, &plain));
        CHECK(stop_target(session, 24, false, &heading));
        CHECK(litryn_editor_session_paragraph_settings(session, heading, &state) == LITRYN_OK);
        CHECK(state.spec.composer == LITRYN_COMPOSER_LINE &&
              state.scopes[LITRYN_COMPOSITION_COMPOSER] == LITRYN_COMPOSITION_ENCLOSING_SCOPE);
        /* The heading's own value over the block's, written in Source here (the paragraph
         * controls write it too: heading_composition_editing). */
        {
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            const size_t at = (size_t)(strstr(bytes, "level: 2)") - bytes) + 8;
            const litryn_editor_source_change change = {at, at, ", composer: paragraph", 21};
            const litryn_editor_command c = {.sequence = sequence++,
                                             .revision =
                                                 litryn_editor_session_state(session).revision,
                                             .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                             .changes = &change,
                                             .count = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
        }
        CHECK(strstr((const char *)litryn_editor_session_bytes(session, &length),
                     "level: 2, composer: paragraph)"));
        litryn_vector own;
        CHECK(proof_of(session, &own));
        CHECK(stop_target(session, 24, false, &heading));
        CHECK(litryn_editor_session_paragraph_settings(session, heading, &state) == LITRYN_OK);
        CHECK(state.spec.composer == LITRYN_COMPOSER_PARAGRAPH &&
              state.scopes[LITRYN_COMPOSITION_COMPOSER] == LITRYN_COMPOSITION_LOCAL_SCOPE &&
              state.scopes[LITRYN_COMPOSITION_ALIGNMENT] == LITRYN_COMPOSITION_ENCLOSING_SCOPE);
        /* Undo twice: the bytes and pages as they were. */
        litryn_live_report report;
        CHECK(undo_step(session, sequence++, false, &report));
        CHECK(undo_step(session, sequence++, false, &report));
        CHECK(bytes_are(session, source));
        litryn_vector back;
        CHECK(proof_of(session, &back));
        CHECK(same_proof(&back, &plain));
        litryn_vector_destroy(&back);
        litryn_vector_destroy(&own);
        litryn_vector_destroy(&lined);
        litryn_vector_destroy(&plain);
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    session_native = saved;
    puts("PASS a nested heading, item, quote and block take their block's composition field by "
         "field and a table's cell none: the supplier, the block's composer reaching the heading, "
         "its own value over it and Undo, equal to cold");
    return true;
}

/* A text owner's composition (LANGUAGE §6): the Story composer's command writes a field into
 * the \block wrapping all of its text, wrapping the text in a new one when there is none, and a
 * reset removes the field, and the wrapper with it once nothing else remains; a value the text
 * already resolves changes nothing. The story's settings name the wrapper as each field's local
 * supplier and equal what the paragraph controls read at the top of its text. A styled wrapper
 * keeps its style; a frame's own text and an unknown story are refused. Each step equals a cold
 * compile, with and without plan reuse and its verification; Undo restores the exact bytes. */
static bool story_settings_match(litryn_editor_session *session, const char *story,
                                 litryn_editor_composition_state *out)
{
    litryn_live_edit_target top;
    litryn_editor_composition_state paragraph;
    CHECK(litryn_editor_session_story_settings(
              session, litryn_editor_session_state(session).revision, story, out) == LITRYN_OK);
    CHECK(stop_target(session, 1, false, &top));
    CHECK(litryn_editor_session_paragraph_settings(session, top, &paragraph) == LITRYN_OK);
    CHECK(!memcmp(&out->spec, &paragraph.spec, sizeof(out->spec)) &&
          !memcmp(out->scopes, paragraph.scopes, sizeof(out->scopes)));
    return true;
}

static bool story_composition_step(litryn_editor_session *session, size_t sequence,
                                   const char *story, litryn_composition_field field, long value,
                                   bool inherit, bool commits, const char *holds)
{
    const litryn_editor_command c = {.sequence = sequence,
                                     .revision = litryn_editor_session_state(session).revision,
                                     .kind = LITRYN_EDITOR_STORY_COMPOSITION,
                                     .text = story,
                                     .length = strlen(story),
                                     .composition_field = field,
                                     .composition_amount = value,
                                     .composition_inherit = inherit};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed == commits);
    CHECK(!holds || session_holds(session, holds));
    litryn_vector proof;
    CHECK(proof_of(session, &proof)); /* Equal to cold. */
    litryn_vector_destroy(&proof);
    return true;
}

static bool story_style_step(litryn_editor_session *session, size_t sequence, const char *story,
                             const char *style)
{
    litryn_editor_command c = {.sequence = sequence,
                               .revision = litryn_editor_session_state(session).revision,
                               .kind = LITRYN_EDITOR_STORY_STYLE,
                               .text = story,
                               .length = strlen(story)};
    c.style = style;
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    return true;
}

static bool story_composition_editing(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
        "\\style(body,leading:15pt)\n"
        "\\document(style: basic)\n"
        "\\page(p,width:4in,height:4in,bleed:0in){\n"
        "  \\frame(f,x:0.5in,y:0.5in,width:3in,height:1.5in,inset:0in,gutter:0in,columns:1)\n"
        "  \\frame(g,x:0.5in,y:2.2in,width:3in,height:1.5in,inset:0in,gutter:0in,columns:1)"
        "{Own text.}\n"
        "}\n"
        "\\story(s,through:[f]){Composition decides where lines break in a narrow measure.\n\n"
        "A second paragraph.}\n";
    const litryn_live_native_policy saved = session_native;
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        session_native = saved;
        session_native.reuse_plans = reuse;
        session_native.verify_pages = reuse;
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2341 + reuse,
                                                      &policy, source, sizeof(source) - 1, NULL, 0,
                                                      NULL, &session) == LITRYN_OK);
        litryn_vector plain;
        CHECK(proof_of(session, &plain));
        size_t sequence = 1;
        litryn_editor_composition_state state;
        const unsigned composer = 1u << LITRYN_COMPOSITION_COMPOSER;
        CHECK(story_settings_match(session, "s", &state));
        CHECK(state.spec.composer == LITRYN_COMPOSER_PARAGRAPH && !state.specified &&
              state.scopes[LITRYN_COMPOSITION_COMPOSER] != LITRYN_COMPOSITION_LOCAL_SCOPE);
        /* The composer it resolves already, and a reset of a field nothing sets: no change. */
        CHECK(story_composition_step(session, sequence++, "s", LITRYN_COMPOSITION_COMPOSER,
                                     LITRYN_COMPOSER_PARAGRAPH, false, false, NULL));
        CHECK(story_composition_step(session, sequence++, "s", LITRYN_COMPOSITION_ALIGNMENT, 0,
                                     true, false, NULL));
        CHECK(bytes_are(session, source));
        /* Line by line: a new wrapper; then justified beside it. */
        CHECK(story_composition_step(session, sequence++, "s", LITRYN_COMPOSITION_COMPOSER,
                                     LITRYN_COMPOSER_LINE, false, true,
                                     "{\\block(composer: line){Composition decides"));
        CHECK(story_settings_match(session, "s", &state));
        CHECK(state.spec.composer == LITRYN_COMPOSER_LINE && state.specified == composer);
        CHECK(story_composition_step(session, sequence++, "s", LITRYN_COMPOSITION_ALIGNMENT, 1,
                                     false, true,
                                     "{\\block(composer: line, align: justify){Composition"));
        CHECK(story_settings_match(session, "s", &state));
        CHECK(state.spec.justify &&
              state.specified == (composer | 1u << LITRYN_COMPOSITION_ALIGNMENT));
        /* Each reset in turn; the last takes the wrapper. */
        CHECK(story_composition_step(session, sequence++, "s", LITRYN_COMPOSITION_COMPOSER, 0, true,
                                     true, "{\\align(justify){Composition"));
        CHECK(story_composition_step(session, sequence++, "s", LITRYN_COMPOSITION_ALIGNMENT, 0,
                                     true, true, NULL));
        CHECK(bytes_are(session, source));
        litryn_vector back;
        CHECK(proof_of(session, &back));
        CHECK(same_proof(&back, &plain));
        litryn_vector_destroy(&back);
        /* A story's `text-style:` stays when a composer comes and goes round its text. */
        CHECK(story_style_step(session, sequence++, "s", "body"));
        CHECK(
            story_composition_step(session, sequence++, "s", LITRYN_COMPOSITION_COMPOSER,
                                   LITRYN_COMPOSER_LINE, false, true,
                                   "\\story(s,text-style:body,through:[f]){\\block(composer: line){"
                                   "Composition"));
        CHECK(story_settings_match(session, "s", &state));
        CHECK(state.style && state.specified == composer);
        CHECK(story_composition_step(session, sequence++, "s", LITRYN_COMPOSITION_COMPOSER, 0, true,
                                     true, "\\story(s,text-style:body,through:[f]){Composition"));
        /* A frame's own text and an unknown story are refused. */
        for (unsigned i = 0; i < 2; ++i)
        {
            const char *story = i ? "missing" : "@g";
            const litryn_editor_command c = {.sequence = sequence++,
                                             .revision =
                                                 litryn_editor_session_state(session).revision,
                                             .kind = LITRYN_EDITOR_STORY_COMPOSITION,
                                             .text = story,
                                             .length = strlen(story),
                                             .composition_field = LITRYN_COMPOSITION_COMPOSER,
                                             .composition_amount = LITRYN_COMPOSER_LINE};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_ERROR_INVALID_ARGUMENT && !receipt.update.committed);
            CHECK(litryn_editor_session_story_settings(
                      session, litryn_editor_session_state(session).revision, story, &state) ==
                  LITRYN_ERROR_INVALID_ARGUMENT);
        }
        /* Undo every committed step: the exact bytes. */
        litryn_live_report report;
        for (unsigned i = 0; i < 7; ++i)
        {
            CHECK(undo_step(session, sequence++, false, &report));
        }
        CHECK(bytes_are(session, source));
        litryn_vector_destroy(&plain);
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    session_native = saved;
    puts("PASS a story's composition: written into its text's wrapper or a new one, reset with the "
         "wrapper going last, its settings equal to its first paragraph's, a styled wrapper kept, "
         "a frame's own text refused, equal to cold; Undo exact");
    return true;
}

/* A paragraph inside a Lua-made block (doc.block around forwarded authored text, LANGUAGE §6):
 * its settings are the block's composition as typography made it, supplied by an enclosing scope
 * with no source to edit (Reset stays off); the paragraph controls refuse it, changing nothing (its
 * text has no paragraph scope of its own to write); the story's composition, written into its
 * text's wrapper, reaches the paragraphs around it while the block's own fields win inside it.
 * Each step equals a cold trusted compile, with and without plan reuse and its verification;
 * Undo restores the exact bytes. */
static bool lua_block_composition_editing(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
        "\\document(style: basic)\n"
        "\\command(lined, takes: inline, returns: blocks){ return doc.block({composer='line', "
        "align='justify', body=doc.forward(body)}) }\n"
        "\\paginate(t,width:3.2in,height:6in,margin:0.4in){Intro.\n\n"
        "\\lined{Forwarded text long enough to wrap in a narrow justified measure, as some "
        "are.}\n\nOutro.}\n";
    const litryn_live_native_policy saved = session_native;
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        session_native = saved;
        session_native.reuse_plans = reuse;
        session_native.verify_pages = reuse;
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2331 + reuse,
                                                      &policy, source, sizeof(source) - 1, NULL, 0,
                                                      NULL, &session) == LITRYN_OK);
        size_t sequence = 1;
        litryn_editor_receipt receipt;
        {
            const litryn_editor_command c = {.sequence = sequence++,
                                             .revision =
                                                 litryn_editor_session_state(session).revision,
                                             .kind = LITRYN_EDITOR_TRUST};
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && litryn_editor_session_trusted(session));
        }
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK);
        CHECK(same_as_cold(session, true, &report));
        /* Logical offsets: "Intro." 0 to 6, the forwarded text 6 to 84, "Outro." 84 to 90. */
        const unsigned own =
            (1u << LITRYN_COMPOSITION_COMPOSER) | (1u << LITRYN_COMPOSITION_ALIGNMENT);
        litryn_live_edit_target intro, inner, outro;
        litryn_editor_composition_state state;
        CHECK(stop_target(session, 1, false, &intro) && stop_target(session, 20, false, &inner) &&
              stop_target(session, 86, false, &outro));
        CHECK(litryn_editor_session_paragraph_settings(session, inner, &state) == LITRYN_OK);
        CHECK(state.spec.composer == LITRYN_COMPOSER_LINE && state.spec.justify &&
              !(state.specified & own) &&
              state.scopes[LITRYN_COMPOSITION_COMPOSER] == LITRYN_COMPOSITION_ENCLOSING_SCOPE &&
              state.scopes[LITRYN_COMPOSITION_ALIGNMENT] == LITRYN_COMPOSITION_ENCLOSING_SCOPE &&
              state.scopes[LITRYN_COMPOSITION_HYPHENATION] == LITRYN_COMPOSITION_ENGINE_SCOPE);
        for (unsigned i = 0; i < 2; ++i)
        {
            CHECK(litryn_editor_session_paragraph_settings(session, i ? outro : intro, &state) ==
                  LITRYN_OK);
            CHECK(state.spec.composer == LITRYN_COMPOSER_PARAGRAPH && !state.spec.justify &&
                  state.scopes[LITRYN_COMPOSITION_COMPOSER] == LITRYN_COMPOSITION_ENGINE_SCOPE);
        }
        /* The paragraph controls on the forwarded text refuse; nothing changes. */
        {
            litryn_live_edit_target b;
            CHECK(stop_target(session, 30, true, &b));
            litryn_live_edit_target range = inner;
            range.focus = b.anchor;
            for (unsigned field = 0; field < 2; ++field)
            {
                const litryn_editor_command c = {
                    .sequence = sequence++,
                    .revision = litryn_editor_session_state(session).revision,
                    .kind = LITRYN_EDITOR_PARAGRAPH_COMPOSITION,
                    .target = range,
                    .format_visual = true,
                    .composition_field =
                        field ? LITRYN_COMPOSITION_ALIGNMENT : LITRYN_COMPOSITION_COMPOSER,
                    .composition_amount = field ? 2 /* center */ : LITRYN_COMPOSER_PARAGRAPH};
                CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                      receipt.status != LITRYN_OK && !receipt.update.committed);
                CHECK(bytes_are(session, source));
            }
        }
        /* The story's alignment, centred, wraps its text: the paragraphs around the block take
         * it, the forwarded one keeps the block's justification and composer. */
        {
            const litryn_editor_command c = {.sequence = sequence++,
                                             .revision =
                                                 litryn_editor_session_state(session).revision,
                                             .kind = LITRYN_EDITOR_STORY_COMPOSITION,
                                             .text = "t",
                                             .length = 1,
                                             .composition_field = LITRYN_COMPOSITION_ALIGNMENT,
                                             .composition_amount = 2};
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            size_t length = 0;
            CHECK(strstr((const char *)litryn_editor_session_bytes(session, &length),
                         "margin:0.4in){\\align(center){Intro."));
        }
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK);
        CHECK(same_as_cold(session, true, &report));
        CHECK(stop_target(session, 1, false, &intro) && stop_target(session, 20, false, &inner));
        CHECK(litryn_editor_session_paragraph_settings(session, intro, &state) == LITRYN_OK);
        /* The wrapper is the intro's own paragraph scope, the block's enclosing one. */
        CHECK(litryn_composition_value(&state.spec, LITRYN_COMPOSITION_ALIGNMENT) == 2 &&
              state.scopes[LITRYN_COMPOSITION_ALIGNMENT] == LITRYN_COMPOSITION_LOCAL_SCOPE);
        CHECK(litryn_editor_session_paragraph_settings(session, inner, &state) == LITRYN_OK);
        CHECK(state.spec.justify && state.spec.composer == LITRYN_COMPOSER_LINE &&
              state.scopes[LITRYN_COMPOSITION_ALIGNMENT] == LITRYN_COMPOSITION_ENCLOSING_SCOPE);
        {
            const litryn_editor_command c = {.sequence = sequence++,
                                             .revision =
                                                 litryn_editor_session_state(session).revision,
                                             .kind = LITRYN_EDITOR_UNDO};
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
        }
        CHECK(bytes_are(session, source));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK);
        CHECK(same_as_cold(session, true, &report));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    session_native = saved;
    puts("PASS a paragraph in a Lua-made block: its settings the block's composition from an "
         "enclosing scope, the paragraph controls refused, the story's composition around it, "
         "equal to cold; Undo exact");
    return true;
}

/* A styled Lua-made block (doc.block({style=…, composer=…}) around forwarded text): a paragraph
 * forwarded into it reads its style's fields from that style, revealable at the paragraph style
 * scope, and only the script's own field from an enclosing scope with no source. Each read
 * equals a cold trusted compile, with and without plan reuse and its verification. */
static bool lua_styled_block_composition_editing(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
        "\\style(lead,hyphenate:false)\n"
        "\\document(style: basic)\n"
        "\\command(framed, takes: inline, returns: blocks){ return doc.block({style='lead', "
        "composer='line', body=doc.forward(body)}) }\n"
        "\\paginate(t,width:3.2in,height:6in,margin:0.4in){Intro.\n\n"
        "\\framed{Plain forwarded text.}\n\nOutro.}\n";
    const litryn_live_native_policy saved = session_native;
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        session_native = saved;
        session_native.reuse_plans = reuse;
        session_native.verify_pages = reuse;
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2341 + reuse,
                                                      &policy, source, sizeof(source) - 1, NULL, 0,
                                                      NULL, &session) == LITRYN_OK);
        litryn_editor_receipt receipt;
        {
            const litryn_editor_command c = {.sequence = 1,
                                             .revision =
                                                 litryn_editor_session_state(session).revision,
                                             .kind = LITRYN_EDITOR_TRUST};
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && litryn_editor_session_trusted(session));
        }
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK);
        CHECK(same_as_cold(session, true, &report));
        /* Logical offsets: "Intro." 0 to 6, the framed text 6 to 27, "Outro." 27 to 33. */
        litryn_live_edit_target plain, outro;
        litryn_editor_composition_state state;
        CHECK(stop_target(session, 15, false, &plain) && stop_target(session, 30, false, &outro));
        const size_t lead_at = (size_t)(strstr(source, "hyphenate:false") - source);
        const unsigned hyphenation = 1u << LITRYN_COMPOSITION_HYPHENATION;
        CHECK(litryn_editor_session_paragraph_settings(session, plain, &state) == LITRYN_OK);
        CHECK(state.spec.composer == LITRYN_COMPOSER_LINE && !state.spec.hyphenation &&
              state.scopes[LITRYN_COMPOSITION_COMPOSER] == LITRYN_COMPOSITION_ENCLOSING_SCOPE &&
              !(state.revealable & (1u << LITRYN_COMPOSITION_COMPOSER)) &&
              state.scopes[LITRYN_COMPOSITION_HYPHENATION] == LITRYN_COMPOSITION_PARAGRAPH_SCOPE &&
              (state.revealable & hyphenation) &&
              state.from[LITRYN_COMPOSITION_HYPHENATION] == lead_at + strlen("hyphenate:") &&
              state.to[LITRYN_COMPOSITION_HYPHENATION] == lead_at + strlen("hyphenate:false"));
        CHECK(litryn_editor_session_paragraph_settings(session, outro, &state) == LITRYN_OK);
        CHECK(state.spec.composer == LITRYN_COMPOSER_PARAGRAPH &&
              state.scopes[LITRYN_COMPOSITION_HYPHENATION] == LITRYN_COMPOSITION_ENGINE_SCOPE &&
              state.scopes[LITRYN_COMPOSITION_COMPOSER] == LITRYN_COMPOSITION_ENGINE_SCOPE);
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    session_native = saved;
    puts("PASS a styled Lua-made block: its style's fields revealable from that style, its own "
         "enclosing with no source; equal to cold");
    return true;
}

/* Scopes written inside a Lua-made block (LANGUAGE §9, `takes: blocks`: the body is block
 * text): a heading and a \block forwarded into doc.block read the made block's composition from
 * an enclosing scope with no source, the nested block's own option locally; the paragraph controls
 * write a field among the heading's and the block's own options in the forwarded body, its
 * setting then local, while the plain forwarded paragraph, with no scope of its own, refuses.
 * Each step equals a cold trusted compile, with and without plan reuse and its verification; Undo
 * restores the exact bytes. */
static bool lua_block_nested_scope_editing(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
        "\\document(style: basic)\n"
        "\\command(boxed, takes: blocks, returns: blocks){ return doc.block({composer='line', "
        "align='justify', body=doc.forward(body)}) }\n"
        "\\paginate(t,width:3.2in,height:6in,margin:0.4in){Intro.\n\n"
        "\\boxed{Plain.\n\n\\heading(level: 2){Head}\n\n\\block(align: start){Nested.}}\n\n"
        "Outro.}\n";
    const litryn_live_native_policy saved = session_native;
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        session_native = saved;
        session_native.reuse_plans = reuse;
        session_native.verify_pages = reuse;
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2351 + reuse,
                                                      &policy, source, sizeof(source) - 1, NULL, 0,
                                                      NULL, &session) == LITRYN_OK);
        size_t sequence = 1;
        litryn_editor_receipt receipt;
        {
            const litryn_editor_command c = {.sequence = sequence++,
                                             .revision =
                                                 litryn_editor_session_state(session).revision,
                                             .kind = LITRYN_EDITOR_TRUST};
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && litryn_editor_session_trusted(session));
        }
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK);
        CHECK(same_as_cold(session, true, &report));

        /* Logical offsets: "Intro." 0 to 6, "Plain." 6 to 12, "Head" 12 to 16, "Nested." 16 to
         * 23, "Outro." 23 to 29. */
        enum
        {
            PLAIN = 8,
            HEAD = 13,
            NESTED = 18
        };

        litryn_live_edit_target at;
        litryn_editor_composition_state state;
        for (unsigned i = 0; i < 3; ++i)
        {
            const size_t where = i == 0 ? PLAIN : i == 1 ? HEAD : NESTED;
            CHECK(stop_target(session, where, false, &at));
            CHECK(litryn_editor_session_paragraph_settings(session, at, &state) == LITRYN_OK);
            CHECK(state.spec.composer == LITRYN_COMPOSER_LINE &&
                  state.scopes[LITRYN_COMPOSITION_COMPOSER] == LITRYN_COMPOSITION_ENCLOSING_SCOPE &&
                  !(state.revealable & (1u << LITRYN_COMPOSITION_COMPOSER)));
            CHECK(i == 2 ? !state.spec.justify && state.scopes[LITRYN_COMPOSITION_ALIGNMENT] ==
                                                      LITRYN_COMPOSITION_LOCAL_SCOPE
                         : state.spec.justify && state.scopes[LITRYN_COMPOSITION_ALIGNMENT] ==
                                                     LITRYN_COMPOSITION_ENCLOSING_SCOPE);
        }
        /* The controls on the heading, then on the nested block, then on the plain paragraph. */
        static const char *const written[] = {
            "\\boxed{Plain.\n\n\\heading(level: 2, composer: paragraph){Head}\n\n"
            "\\block(align: start){Nested.}}",
            "\\boxed{Plain.\n\n\\heading(level: 2, composer: paragraph){Head}\n\n"
            "\\block(align: start, composer: paragraph){Nested.}}"};
        for (unsigned i = 0; i < 3; ++i)
        {
            const size_t where = i == 0 ? HEAD : i == 1 ? NESTED : PLAIN;
            CHECK(stop_target(session, where, false, &at));
            const litryn_editor_command c = {.sequence = sequence++,
                                             .revision =
                                                 litryn_editor_session_state(session).revision,
                                             .kind = LITRYN_EDITOR_PARAGRAPH_COMPOSITION,
                                             .target = at,
                                             .format_visual = true,
                                             .composition_field = LITRYN_COMPOSITION_COMPOSER,
                                             .composition_amount = LITRYN_COMPOSER_PARAGRAPH};
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
            size_t length = 0;
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            if (i == 2)
            {
                CHECK(receipt.status != LITRYN_OK && !receipt.update.committed &&
                      strstr(bytes, written[1]));
                continue;
            }
            if (receipt.status != LITRYN_OK || !strstr(bytes, written[i]))
            {
                fprintf(stderr, "lua block step %u: status %d reason %d\n%s\n", i,
                        (int)receipt.status, (int)receipt.format.reason, bytes);
            }
            CHECK(receipt.status == LITRYN_OK && receipt.update.committed &&
                  strstr(bytes, written[i]));
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK);
            CHECK(same_as_cold(session, true, &report));
            CHECK(stop_target(session, where, false, &at));
            CHECK(litryn_editor_session_paragraph_settings(session, at, &state) == LITRYN_OK);
            CHECK(state.spec.composer == LITRYN_COMPOSER_PARAGRAPH &&
                  state.scopes[LITRYN_COMPOSITION_COMPOSER] == LITRYN_COMPOSITION_LOCAL_SCOPE &&
                  state.spec.justify == (i == 0));
        }
        for (unsigned i = 0; i < 2; ++i)
        {
            const litryn_editor_command c = {.sequence = sequence++,
                                             .revision =
                                                 litryn_editor_session_state(session).revision,
                                             .kind = LITRYN_EDITOR_UNDO};
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
        }
        CHECK(bytes_are(session, source));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK);
        CHECK(same_as_cold(session, true, &report));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    session_native = saved;
    puts("PASS a heading and a block written in a Lua-made block: the made block's composition "
         "from an enclosing scope, the controls writing their own options, the plain forwarded "
         "paragraph refused; equal to cold; Undo exact");
    return true;
}

/* The stop at logical `at` on its `after` side: its x and line. */
static bool stop_place(litryn_editor_session *session, size_t at, bool after, litryn_i64 *x,
                       size_t *line)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
    for (size_t i = 0; i < geometry.count * 2; ++i)
    {
        litryn_native_edit_stop stop;
        if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) ==
                LITRYN_OK &&
            stop.logical == at && stop.after == after)
        {
            *x = stop.x;
            *line = stop.line;
            return true;
        }
    }
    CHECK(false);
    return false;
}

/* A Source edit of `from` to `to`, and where it then leaves the letter after the first tab, in
 * hundredths of an inch from the text's edge; 0 for not looked at. */
typedef struct tab_edit
{
    const char *from, *to;
    unsigned place;
} tab_edit;

/* The edits of `source`, whose text starts a quarter inch from the page's edge with three letters
 * and a tab, one after the other, each as composing the same bytes cold has it, with plans and
 * display pages reused. */
static bool tab_edits(const char *source, const tab_edit *edits, size_t count)
{
    litryn_live_native_policy native = session_native;
    native.reuse_plans = true;
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.native = &native;
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1937, &policy,
                                                  source, strlen(source), NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, &report));
    for (size_t i = 0; i < count; ++i)
    {
        size_t length = 0;
        const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
        const char *found = strstr(bytes, edits[i].from);
        CHECK(found);
        const size_t at = (size_t)(found - bytes);
        const litryn_editor_source_change change = {at, at + strlen(edits[i].from), edits[i].to,
                                                    strlen(edits[i].to)};
        litryn_editor_command edit = {.sequence = i + 1,
                                      .revision = litryn_editor_session_state(session).revision,
                                      .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                      .changes = &change,
                                      .count = 1};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &edit, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        CHECK(equals_cold(session, &report));
        litryn_i64 x = 0;
        size_t line = 0;
        CHECK(!edits[i].place || stop_place(session, 4, true, &x, &line));
        if (edits[i].place && x != LITRYN_LAYOUT_ONE_INCH * (25 + edits[i].place) / 100)
        {
            fprintf(stderr, "%s to %s: the letter after the tab stands at %lld\n", edits[i].from,
                    edits[i].to, (long long)x);
            CHECK(false);
        }
    }
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    return true;
}

/* Tab stops are part of what a kept paragraph keeps (LANGUAGE §4): a Source edit to a stop's
 * leader alone, or to its position alone (the last by a hundredth of an inch), leaves the
 * paragraph's text as it was, yet its tab takes the new leader and stop. So with the document's
 * `tab-size` and `tab-stops`, which a plain paragraph takes though it stands in no paragraph
 * scope of its own (§6). */
static bool tab_stops_editing(void)
{
    static const tab_edit styled[] = {{"leader:\".\"", "leader:\"_ \"", 0},
                                      {"at:2.5in", "at:2in", 0},
                                      {"at:2in", "at:2.01in", 0}};
    CHECK(tab_edits("\\style(basic,font-family:\"Tinos\",font-size:12pt,align:start)\n"
                    "\\document(style: basic)\n"
                    "\\style(tabbed,tab-stops:[(at:2.5in,align:end,leader:\".\")])\n"
                    "\\page(p,width:4in,height:3in,bleed:0in){\n"
                    "  \\frame(f,x:0.5in,y:0.5in,width:3in,height:2in,inset:0in,gutter:0in,"
                    "columns:1)\n"
                    "}\n"
                    "\\story(s,through:[f]){\\block(tabbed){Boat hire\\tab 12.00\n\nMap\\tab "
                    "4.50}}\n",
                    styled, sizeof(styled) / sizeof(*styled)));

    static const tab_edit plain[] = {{"tab-size:0.5in", "tab-size:0.75in", 75},
                                     {"0.75in", "0.75in,tab-stops:[1in]", 100},
                                     {"[1in]", "[1.5in]", 150},
                                     {"[1.5in]", "[(at:1.5in,leader:\".\")]", 150},
                                     {"leader:\".\"", "leader:\"_ \"", 150},
                                     {",tab-stops:[(at:1.5in,leader:\"_ \")]", "", 75}};
    CHECK(tab_edits("\\document(font-family:\"Tinos\",font-size:12pt,tab-size:0.5in)\n"
                    "\\paginate(width:4in,height:3in,margin:0.25in){Due\\tab x\n\nMap\\tab y}\n",
                    plain, sizeof(plain) / sizeof(*plain)));
    puts("PASS a Source edit to a tab stop's leader or position alone, a style's or the "
         "document's, equals a cold compile");
    return true;
}

/* The leftmost stop's x on a line of the first page's geometry; false when it has none. */
static bool line_start_x(litryn_editor_session *session, size_t line, litryn_i64 *x)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
    bool found = false;
    for (size_t i = 0; i < geometry.count * 2; ++i)
    {
        litryn_native_edit_stop stop;
        if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) ==
                LITRYN_OK &&
            stop.line == line && (!found || stop.x < *x))
        {
            *x = stop.x;
            found = true;
        }
    }
    return found;
}

/* First and end indents (LANGUAGE §4) through the editor: the Styles writers set each indent,
 * a first-line one negative too, compose, and undo exactly; a first indent more negative than the
 * start indent writes but is a problem where the paragraph stands, its block standing as its
 * bytes (LANGUAGE "Problems and their stand-ins"), and an end indent below zero
 * never writes. The caret's stops follow the indented first line and the hanging one, and typing
 * on the first line or a Source edit of an indent equals a cold compile, plans reused. */
static bool indent_editing(void)
{
    static const char flat[] = "\\style(body)\n"
                               "\\paginate(s){\\block(body){A paragraph of text.}}\n";
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1938, &policy, flat,
                                                  sizeof(flat) - 1, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK);

    static const struct
    {
        litryn_publishing_paragraph_field field;
        litryn_quantity_length value;
        const char *after;
        bool composes;
        /* Worked out, not typed: written in points. */
    } writes[] = {
        {LITRYN_PUBLISHING_START_INDENT,
         {{1, 2, false}, {0, 1, false}},
         "\\style(body, start-indent: 36pt)",
         true},
        {LITRYN_PUBLISHING_FIRST_INDENT,
         {{1, 6, true}, {0, 1, false}},
         "\\style(body, first-indent: -12pt, start-indent: 36pt)",
         true},
        {LITRYN_PUBLISHING_END_INDENT,
         {{1, 8, false}, {0, 1, false}},
         "\\style(body, end-indent: 9pt, first-indent: -12pt,",
         true},
        {LITRYN_PUBLISHING_FIRST_INDENT,
         {{1, 1, true}, {0, 1, false}},
         "\\style(body, end-indent: 9pt, first-indent: -72pt,",
         false},
    };

    const size_t count = sizeof(writes) / sizeof(*writes);
    for (size_t i = 0; i < count; ++i)
    {
        litryn_editor_command c = {.kind = LITRYN_EDITOR_STYLE_PARAGRAPH,
                                   .sequence = i + 1,
                                   .revision = i + 1,
                                   .text = "body",
                                   .length = 4,
                                   .paragraph_field = writes[i].field,
                                   .paragraph_length = writes[i].value};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        if (!session_holds(session, writes[i].after))
        {
            size_t length = 0;
            const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
            fprintf(stderr, "indent writer %zu: %.*s\n", i, (int)length, (const char *)bytes);
        }
        CHECK(session_holds(session, writes[i].after));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        litryn_editor_problem listed[4];
        const size_t problems = litryn_editor_session_problems_from(session, 0, listed, 4);
        CHECK(writes[i].composes
                  ? !problems
                  : problems == 1 && listed[0].code < LITRYN_PUBLISHING_WARNING_BASE);
    }
    /* Below zero, an end indent never writes. */
    litryn_editor_command negative = {.kind = LITRYN_EDITOR_STYLE_PARAGRAPH,
                                      .sequence = count + 1,
                                      .revision = count + 1,
                                      .text = "body",
                                      .length = 4,
                                      .paragraph_field = LITRYN_PUBLISHING_END_INDENT,
                                      .paragraph_length = {{1, 8, true}, {0, 1, false}}};
    litryn_editor_receipt refused;
    CHECK(litryn_editor_session_execute(session, &negative, &refused) == LITRYN_OK &&
          refused.status != LITRYN_OK && !refused.update.committed);
    for (size_t i = 0; i < count; ++i)
    {
        litryn_editor_command undo = {
            .sequence = count + 2 + i, .revision = count + 1 + i, .kind = LITRYN_EDITOR_UNDO};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
    }
    CHECK(bytes_are(session, flat));
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);

#define IN_HEAD \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt,align:start)\n" \
    "\\document(style: basic)\n" \
    "\\style(book,first-indent:0.25in)\n" \
    "\\style(hang,start-indent:0.5in,first-indent:-0.5in,end-indent:0.25in)\n" \
    "\\page(p,width:5in,height:4in,bleed:0in){\n" \
    "  \\frame(f,x:0.5in,y:0.5in,width:3in,height:3in,inset:0in,gutter:0in,columns:1)\n" \
    "}\n\\story(s,through:[f]){"
#define IN_WORDS "the mist lifts off the water and the river shows its length from the weir"
    static const char source[] = IN_HEAD "\\block(book){Once " IN_WORDS ".}\n\n"
                                         "\\block(hang){Then " IN_WORDS ".}}\n";
    litryn_live_native_policy native = session_native;
    native.reuse_plans = true;
    policy = session_policy();
    policy.native = &native;
    policy.editable = true;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1938, &policy,
                                                  source, sizeof(source) - 1, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, &report));
    /* The book paragraph's first line starts a quarter inch in, its second at the edge; the
     * hanging paragraph's first line at the edge, its second half an inch in. */
    const litryn_i64 inch = LITRYN_LAYOUT_ONE_INCH;
    litryn_i64 x0, x1, first, x2, x3;
    size_t line0;
    CHECK(stop_place(session, 0, false, &first, &line0) && line_start_x(session, line0, &x0) &&
          first == x0 && line_start_x(session, line0 + 1, &x1) && x0 - x1 == inch / 4);
    /* The first line after line 0 not at the edge is the hanging paragraph's second. */
    size_t k = line0 + 1;
    while (line_start_x(session, k, &x3) && x3 == x1)
        ++k;
    CHECK(k > line0 + 2 && line_start_x(session, k, &x3) && x3 - x1 == inch / 2 &&
          line_start_x(session, k - 1, &x2) && x2 == x1);
    size_t length = 0;
    const char *bytes = NULL;
    /* Typing on the indented first line, then Source edits of the indents. */
    CHECK(type_at(session, 1, 0, "n", 1));
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, &report));

    static const struct
    {
        const char *from, *to;
    } edits[] = {{"book,first-indent:0.25in", "book,first-indent:0.5in"},
                 {"end-indent:0.25in", "end-indent:1in"},
                 {"first-indent:-0.5in", "first-indent:-0.25in"}};

    for (size_t i = 0; i < sizeof(edits) / sizeof(edits[0]); ++i)
    {
        bytes = (const char *)litryn_editor_session_bytes(session, &length);
        const char *found = strstr(bytes, edits[i].from);
        CHECK(found);
        const size_t at = (size_t)(found - bytes);
        const litryn_editor_source_change change = {at, at + strlen(edits[i].from), edits[i].to,
                                                    strlen(edits[i].to)};
        litryn_editor_command edit = {.sequence = 10 + i,
                                      .revision = litryn_editor_session_state(session).revision,
                                      .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                      .changes = &change,
                                      .count = 1};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &edit, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        CHECK(equals_cold(session, &report));
    }
    CHECK(stop_place(session, 0, false, &first, &line0) && line_start_x(session, line0 + 1, &x1) &&
          first - x1 == inch / 2);
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
#undef IN_HEAD
#undef IN_WORDS
    puts("PASS indents in the editor: writers for each indent compose and undo, a first line past "
         "the start edge refused, stops follow indented and hanging lines, edits equal cold");
    return true;
}

/* A drop cap's letters are ordinary text (LANGUAGE §4): the caret stops before and after the
 * cap stand at its edges, typing before it makes the typed letter the cap, deleting the cap makes
 * the next letter the cap, and a Source edit to the cap's lines or to the leading that sizes it
 * recomposes, as does a paragraph written before it, which moves it; each result equals composing
 * the same bytes cold, with plans reused. */
static bool drop_cap_editing(void)
{
#define DC_HEAD(leading) \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt" leading ",align:start)\n" \
    "\\document(style: basic)\n" \
    "\\style(open,drop-cap:3)\n" \
    "\\page(p,width:5in,height:4in,bleed:0in){\n" \
    "  \\frame(f,x:0.5in,y:0.5in,width:3in,height:3in,inset:0in,gutter:0in,columns:1)\n" \
    "}\n\\story(s,through:[f]){\\block(open){"
#define DC_TEXT \
    "nce the mist lifts off the water the river shows its length from the weir.}\n\nAfter.}\n"
    static const char source[] = DC_HEAD("") "O" DC_TEXT;
    litryn_live_native_policy native = session_native;
    native.reuse_plans = true;
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.native = &native;
    policy.editable = true;
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1938, &policy,
                                                  source, sizeof(source) - 1, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, &report));
    /* The cap's stops on the first line, at its edges: far wider apart than a letter's. */
    litryn_i64 before, after, next;
    size_t line0, line1, line2;
    CHECK(stop_place(session, 0, false, &before, &line0) &&
          stop_place(session, 1, true, &after, &line1) &&
          stop_place(session, 2, true, &next, &line2));
    CHECK(line0 == line1 && line1 == line2 && after - before > 3 * (next - after));
    /* Typed before the cap, the new letter is the cap. */
    CHECK(type_at(session, 0, 0, "W", 1));
    CHECK(bytes_are(session, DC_HEAD("") "WO" DC_TEXT));
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, &report));
    /* Backspace after it removes it: the O is the cap again; then the O itself. */
    CHECK(delete_adjacent(session, 1, true, false, 0, false, 2));
    CHECK(bytes_are(session, DC_HEAD("") "O" DC_TEXT));
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, &report));
    CHECK(delete_adjacent(session, 1, true, false, 0, false, 3));
    CHECK(bytes_are(session, DC_HEAD("") DC_TEXT));
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, &report));

    /* Source edits: the cap's lines, its letters, then the leading its size follows. */
    static const struct
    {
        const char *from, *to;
    } edits[] = {{"drop-cap:3", "drop-cap:2"},
                 {"drop-cap:2", "drop-cap:2,drop-cap-letters:3"},
                 {"font-size:12pt", "font-size:12pt,leading:18pt"},
                 {"through:[f]){", "through:[f]){A paragraph before it moves it down.\n\n"}};

    for (size_t i = 0; i < sizeof(edits) / sizeof(edits[0]); ++i)
    {
        size_t length = 0;
        const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
        const char *found = strstr(bytes, edits[i].from);
        CHECK(found);
        const size_t at = (size_t)(found - bytes);
        const litryn_editor_source_change change = {at, at + strlen(edits[i].from), edits[i].to,
                                                    strlen(edits[i].to)};
        litryn_editor_command edit = {.sequence = 4 + i,
                                      .revision = litryn_editor_session_state(session).revision,
                                      .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                      .changes = &change,
                                      .count = 1};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &edit, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        CHECK(equals_cold(session, &report));
    }
    CHECK(session_holds(session, "drop-cap:2,drop-cap-letters:3") &&
          session_holds(session, "leading:18pt"));
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
#undef DC_HEAD
#undef DC_TEXT
    puts("PASS drop caps: stops at the cap's edges; typing before it or deleting it makes another "
         "letter the cap; Source edits to its lines, letters or leading equal a cold compile");
    return true;
}

/* An authored soft hyphen, `\-` or a raw U+00AD, with its break taken (the line ends in a hyphen
 * that is not in the source) or not (it shows nothing). Either way it has no stops of its own: the
 * caret stands after the `e` before it and before the `h` after it, and nowhere inside. It bridges
 * a range like a suppressed space, so Backspace after it and Delete before it remove it whole, a
 * selection across it replaces it with its neighbours, typing after it keeps it, and a Source edit
 * that adds it breaks the word there again; each result equals composing the same bytes cold. */
static bool discretionary_hyphen_editing(void)
{
#define DH_HEAD(width) \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt,align:start)\n" \
    "\\document(style: basic)\n" \
    "\\page(p,width:3in,height:3in,bleed:0in){\n" \
    "  \\frame(f,x:0.5in,y:0.5in,width:" width ",height:2in,inset:0in,gutter:0in,columns:1)\n" \
    "}\n\\story(s,through:[f]){Long words: incompre"
#define DH_TAIL "}\n"
    /* "Long words: incompre" is 20 logical bytes, the soft hyphen 2 more (U+00AD either way). */
    static const char *const heads[] = {DH_HEAD("1.6in"), DH_HEAD("2.9in")};
    static const char *const marks[] = {"\\-", "\302\255"};
    char source[512], expected[512];
    for (size_t variant = 0; variant < 4; ++variant)
    {
        const char *head = heads[variant / 2];
        const char *mark = marks[variant % 2];
        snprintf(source, sizeof(source), "%s%shensibilities" DH_TAIL, head, mark);
        for (int step = 0; step < 4; ++step)
        {
            test_allocator_state memory = {0};
            litryn_live_policy policy = session_policy();
            policy.editable = true;
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1936,
                                                          &policy, source, strlen(source), NULL, 0,
                                                          NULL, &session) == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
            CHECK(equals_cold(session, &report));
            {
                /* After `e` (20) and before `h` (22); none inside the soft hyphen. Taken, they
                 * stand on two lines; untaken, at one x. */
                litryn_live_snapshot snap;
                litryn_native_edit_view geometry;
                CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
                      litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
                bool after_e = false, before_h = false;
                litryn_native_edit_stop sides[2];
                for (size_t i = 0; i < geometry.count * 2; ++i)
                {
                    litryn_native_edit_stop stop;
                    if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i,
                                                    &stop) != LITRYN_OK)
                    {
                        continue;
                    }
                    CHECK(stop.logical != 21 && (stop.logical != 20 || stop.after) &&
                          (stop.logical != 22 || !stop.after));
                    if (stop.logical == 20)
                    {
                        after_e = true;
                        sides[0] = stop;
                    }
                    if (stop.logical == 22)
                    {
                        before_h = true;
                        sides[1] = stop;
                    }
                }
                CHECK(after_e && before_h);
                CHECK(variant / 2 ? sides[0].line == sides[1].line && sides[0].x == sides[1].x
                                  : sides[0].line + 1 == sides[1].line);
                if (!step)
                {
                    /* The browser's packet keeps the bridge: a taken one's generated hyphen
                     * region beside it, and adjacency in the decoded index passes over it. */
                    test_allocator_state packed = {0};
                    const litryn_inspection_limits limits = {200000, 32000000, 1000000, 1000,
                                                             10000,  false,    false,   0};
                    litryn_vector packet = {0};
                    litryn_native_inspection *decoded = NULL;
                    litryn_native_edit *decoded_edit = NULL;
                    litryn_native_edit_hit hit;
                    CHECK(litryn_native_inspection_encode(test_allocator_make(&packed),
                                                          snap.inspection, snap.interaction,
                                                          16000000, &packet) == LITRYN_OK);
                    CHECK(litryn_native_inspection_decode(test_allocator_make(&packed), packet.data,
                                                          packet.length, 16000000, limits, &decoded,
                                                          &decoded_edit) == LITRYN_OK);
                    CHECK(litryn_native_edit_adjacent(decoded_edit, geometry.identity, sides[1].id,
                                                      false, &hit) == LITRYN_OK &&
                          hit.outcome == LITRYN_NATIVE_EDIT_CARET && hit.stop.id == sides[0].id);
                    litryn_native_edit_destroy(decoded_edit);
                    litryn_native_inspection_destroy(decoded);
                    litryn_vector_destroy(&packet);
                    CHECK(!packed.live_count);
                }
            }
            if (step == 0)
            {
                CHECK(type_at(session, 22, 0, "X", 1));
                snprintf(expected, sizeof(expected), "%s%sXhensibilities" DH_TAIL, head, mark);
                CHECK(bytes_are(session, expected));
            }
            else if (step == 3)
            {
                /* A selection from before `e` to after `h` crosses the soft hyphen. */
                litryn_live_edit_target range, end;
                CHECK(stop_target(session, 19, false, &range) &&
                      stop_target(session, 23, true, &end));
                range.focus = end.anchor;
                litryn_editor_command c = {.sequence = 1,
                                           .revision =
                                               litryn_editor_session_state(session).revision,
                                           .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                           .target = range,
                                           .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                           .text = "Y",
                                           .length = 1};
                litryn_editor_receipt receipt;
                CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK && receipt.update.committed);
                snprintf(expected, sizeof(expected), "%.*sYensibilities" DH_TAIL,
                         (int)strlen(head) - 1, head);
                CHECK(bytes_are(session, expected));
            }
            else
            {
                /* Backspace after it, or Delete before it: the adjacent stop passes over it. */
                CHECK(step == 1 ? delete_adjacent(session, 22, false, false, 20, true, 1)
                                : delete_adjacent(session, 20, true, true, 22, false, 1));
                snprintf(expected, sizeof(expected), "%shensibilities" DH_TAIL, head);
                CHECK(bytes_are(session, expected));
                /* A Source edit puts it back: the word breaks there again. */
                const size_t at = strlen(head);
                const litryn_editor_source_change change = {at, at, mark, strlen(mark)};
                litryn_editor_command edit = {.sequence = 2,
                                              .revision =
                                                  litryn_editor_session_state(session).revision,
                                              .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                              .changes = &change,
                                              .count = 1};
                litryn_editor_receipt receipt;
                CHECK(litryn_editor_session_execute(session, &edit, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK && receipt.update.committed);
                CHECK(bytes_are(session, source));
            }
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
            CHECK(equals_cold(session, &report));
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count);
        }
    }
#undef DH_HEAD
#undef DH_TAIL
    puts("PASS a soft hyphen, \\- or U+00AD, taken or not: no stop inside it, typing after it "
         "keeps it, Backspace after it and Delete before it remove it whole, a selection across "
         "it replaces it, and adding it in Source breaks there; each equals a cold compile");
    return true;
}

/* The logical offset where the story's second line starts: its least stop on a line after the
 * first's. */
static bool second_line_start(litryn_editor_session *session, size_t *out)
{
    litryn_i64 x;
    size_t line0;
    CHECK(stop_place(session, 0, false, &x, &line0));
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
    *out = SIZE_MAX;
    for (size_t i = 0; i < geometry.count * 2; ++i)
    {
        litryn_native_edit_stop stop;
        if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) ==
                LITRYN_OK &&
            stop.line == line0 + 1 && stop.logical < *out)
        {
            *out = stop.logical;
        }
    }
    CHECK(*out != SIZE_MAX);
    return true;
}

/* First-line styles with spans and tables (LANGUAGE §4, §8): a spanning paragraph's first line
 * is chosen at its span's width, so it holds more than at a column's; a table cell's at the
 * cell's width. Each composes and equals a cold compile. */
static bool first_line_spans_and_cells(void)
{
#define FS_HEAD(open, columns) \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt,align:justify)\n" \
    "\\document(style: basic)\n" \
    "\\style(lead,font-weight:700,font-size:14pt)\n" \
    "\\style(open" open ")\n" \
    "\\page(p,width:7in,height:5in,bleed:0in){\n" \
    "  \\frame(f,x:0.5in,y:0.5in,width:6in,height:4in,inset:0in,gutter:0.25in,columns:" columns \
    ")\n}\n\\story(s,through:[f]){"
#define FS_TEXT \
    "\\block(open){Once the mist lifts off the water the river shows its length from the weir " \
    "to the sea wall and the reeds and the willows over the ford.}\n\nAfter.}\n"
    static const char spanning[] = FS_HEAD(",first-line-style:lead,span:all", "2") FS_TEXT;
    static const char column[] = FS_HEAD(",first-line-style:lead", "2") FS_TEXT;
    static const char cell[] =
        FS_HEAD(",first-line-style:lead", "1") "\\table(t,column-widths:[1fr,2fr]){\n"
                                               "  \\row{Short | \\cell{\\block(open){A long "
                                               "cell whose text runs over several lines so "
                                               "that its first line is styled and its second "
                                               "is not, at the cell's own width.}}}\n}\n\n"
                                               "After.}\n";
    const char *const sources[] = {spanning, column, cell};
    const size_t lengths[] = {sizeof(spanning) - 1, sizeof(column) - 1, sizeof(cell) - 1};
    size_t breaks[2] = {0, 0};
    test_allocator_state memory = {0};
    litryn_live_native_policy native = session_native;
    native.reuse_plans = true;
    litryn_live_policy policy = session_policy();
    policy.native = &native;
    policy.editable = true;
    for (size_t i = 0; i < 3; ++i)
    {
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1938, &policy,
                                                      sources[i], lengths[i], NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        CHECK(equals_cold(session, &report));
        if (i < 2)
            CHECK(second_line_start(session, &breaks[i]));
        litryn_editor_session_destroy(session);
    }
    CHECK(breaks[0] > breaks[1] && !memory.live_count);
#undef FS_HEAD
#undef FS_TEXT
    puts("PASS first-line styles with spans and tables: a spanning first line holds more than a "
         "column's, a cell's composes; each equal to cold");
    return true;
}

/* First-line styles (LANGUAGE §4) through the editor: Styles writes `first-line-style:` naming
 * a declared style, composes and undoes exactly; a style the first line cannot take (paragraph
 * properties alone) or no style at all is refused and never written. The caret's stops stand on
 * the styled glyphs (bold 14pt: wider than the same text unstyled, so line 1 ends sooner); typing
 * on the first line moves its break, and Source edits of the style and of what chooses the break
 * (the frame's width, a first indent, lanes) recompose with no stale break: each equals a cold
 * compile. */
/* Automatic hyphenation at a first line's end (LANGUAGE §4, §6): where the first-line style
 * keeps the face (here only its colour), the first line may end at an automatic hyphen, as any
 * line may; where it changes the face (here its weight) it ends at a word end. Over a range of
 * widths each layout equals a cold compile and the reference; some width ends the kept-face first
 * line inside a word and none the other's. Then a Source edit of what decides the hyphen
 * (`hyphenate-min-after`) and a zone keep no stale first line: equal to cold with plan reuse. */
#define FH_TEXT \
    "Extraordinarily comprehensive documentation accompanies international organizations " \
    "nevertheless.}\n\nAfter.}\n"

static bool first_line_hyphenation(void)
{
    static const char *const leads[] = {"color:(r:150,g:40,b:30)", "font-weight:700"};
    static const char text[] = FH_TEXT;
    litryn_live_native_policy native = session_native;
    native.reuse_plans = true;
    native.verify_pages = true;
    litryn_live_policy policy = session_policy();
    policy.native = &native;
    policy.editable = true;
    size_t inside[2] = {0, 0};
    unsigned hyphened_width = 0;
    for (size_t k = 0; k < 2; ++k)
    {
        for (unsigned width = 150; width <= 300; width += 10)
        {
            char source[1024];
            const int written = snprintf(
                source, sizeof(source),
                "\\style(basic,font-family:\"Tinos\",font-size:12pt,align:justify,"
                "hyphenate:true)\n\\document(style: basic)\n\\style(lead,%s)\n"
                "\\style(open,first-line-style:lead)\n\\page(p,width:5in,height:4in,bleed:0in){\n"
                "  \\frame(f,x:0.5in,y:0.5in,width:%upt,height:3in,inset:0in,gutter:0in,"
                "columns:1)\n}\n\\story(s,through:[f]){\\block(open){%s",
                leads[k], width, text);
            CHECK(written > 0 && (size_t)written < sizeof(source));
            test_allocator_state memory = {0};
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1939,
                                                          &policy, source, (size_t)written, NULL, 0,
                                                          NULL, &session) == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
            CHECK(equals_cold(session, &report) && equals_reference(session, &report));
            size_t second;
            CHECK(second_line_start(session, &second) && second > 0 && second < sizeof(text));
            const bool within = text[second - 1] != ' ';
            inside[k] += within;
            if (within && !k && !hyphened_width)
            {
                hyphened_width = width;
            }
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count);
        }
    }
    if (!inside[0] || inside[1])
    {
        fprintf(stderr, "first lines ending inside a word: %zu kept face, %zu changed\n", inside[0],
                inside[1]);
        CHECK(false);
    }
    /* At the first width that hyphenated, edits of what decides it, each equal to cold. */
    char source[1024];
    const int written =
        snprintf(source, sizeof(source),
                 "\\style(basic,font-family:\"Tinos\",font-size:12pt,align:justify,"
                 "hyphenate:true)\n\\document(style: basic)\n\\style(lead,%s)\n"
                 "\\style(open,first-line-style:lead,hyphenate-min-after:2)\n"
                 "\\page(p,width:5in,height:4in,bleed:0in){\n"
                 "  \\frame(f,x:0.5in,y:0.5in,width:%upt,height:3in,inset:0in,gutter:0in,"
                 "columns:1)\n}\n\\story(s,through:[f]){\\block(open){%s",
                 leads[0], hyphened_width, text);
    CHECK(written > 0 && (size_t)written < sizeof(source));
    test_allocator_state memory = {0};
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1940, &policy,
                                                  source, (size_t)written, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, &report));
    size_t first;
    CHECK(second_line_start(session, &first) && first > 0 && first < sizeof(text) &&
          text[first - 1] != ' ');

    static const struct
    {
        const char *from, *to;
    } inputs[] = {{"hyphenate-min-after:2)", "hyphenate-min-after:12)"},
                  {"hyphenate-min-after:12)", "hyphenate-min-after:2)"},
                  {"\\document(style: basic)",
                   "\\document(style: basic, hyphenate-exceptions: (en-us: [\"documentation\"]))"},
                  {"hyphenate-min-after:2)", "hyphenate-min-after:2,hyphenate-zone:1in)"}};

    litryn_u64 sequence = 1;
    for (size_t i = 0; i < sizeof(inputs) / sizeof(*inputs); ++i)
    {
        size_t length = 0;
        const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
        const char *found = strstr(bytes, inputs[i].from);
        CHECK(found);
        const size_t from = (size_t)(found - bytes);
        const litryn_editor_source_change input = {from, from + strlen(inputs[i].from),
                                                   inputs[i].to, strlen(inputs[i].to)};
        litryn_editor_command changed = {.sequence = sequence++,
                                         .revision = litryn_editor_session_state(session).revision,
                                         .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                         .changes = &input,
                                         .count = 1};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &changed, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        const litryn_result prepared = litryn_editor_session_prepare(session, &report);
        if (prepared != LITRYN_OK || report.phase != LITRYN_LIVE_READY)
        {
            fprintf(stderr, "first-line hyphenation edit %zu: %d phase %d status %d\n", i,
                    (int)prepared, (int)report.phase, (int)report.status);
            CHECK(false);
        }
        CHECK(equals_cold(session, &report) && equals_reference(session, &report));
        size_t second;
        CHECK(second_line_start(session, &second) && second > 0 && second < sizeof(text));
        /* Twelve letters after bar the hyphen, two restore it, the word written as an exception
         * without breaks keeps it whole, and a zone of an inch bars it. */
        if ((text[second - 1] != ' ') != (i == 1))
        {
            fprintf(stderr, "first-line hyphenation edit %zu: second line at %zu\n", i, second);
            CHECK(false);
        }
    }
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    printf("first-line hyphenation: %zu widths end a kept face's first line inside a word\n",
           inside[0]);
    return true;
}

#undef FH_TEXT

static bool first_line_editing(void)
{
    static const char flat[] = "\\style(lead,caps:small)\n\\style(note,space-after:6pt)\n"
                               "\\style(body)\n"
                               "\\paginate(s){\\block(body){A paragraph of text.}}\n";
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1938, &policy, flat,
                                                  sizeof(flat) - 1, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK);

    static const struct
    {
        const char *name;
        bool inherit, written;
        const char *after;
    } writes[] = {{"lead", false, true, "\\style(body, first-line-style: lead)\n"},
                  {"note", false, false, NULL},
                  {"missing", false, false, NULL},
                  {"lead", false, false, NULL}, /* Equal: no edit. */
                  {"", true, true, "\\style(body)\n"}};

    litryn_u64 sequence = 1;
    size_t committed = 0;
    for (size_t i = 0; i < sizeof(writes) / sizeof(*writes); ++i)
    {
        litryn_editor_command c = {.kind = LITRYN_EDITOR_STYLE_PARAGRAPH,
                                   .sequence = sequence++,
                                   .revision = litryn_editor_session_state(session).revision,
                                   .text = "body",
                                   .length = 4,
                                   .paragraph_field = LITRYN_PUBLISHING_FIRST_LINE_STYLE,
                                   .paragraph_inherit = writes[i].inherit};
        c.style = writes[i].name;
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
        if (writes[i].written)
        {
            CHECK(receipt.status == LITRYN_OK && receipt.update.committed &&
                  session_holds(session, writes[i].after));
            ++committed;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        }
        else
        {
            CHECK(!receipt.update.committed);
        }
    }
    for (size_t i = 0; i < committed; ++i)
    {
        litryn_editor_command undo = {.sequence = sequence++,
                                      .revision = litryn_editor_session_state(session).revision,
                                      .kind = LITRYN_EDITOR_UNDO};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
    }
    CHECK(bytes_are(session, flat));
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);

#define FL_HEAD(open) \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt,align:justify)\n" \
    "\\document(style: basic)\n" \
    "\\style(lead,font-weight:700,font-size:14pt)\n" \
    "\\style(open" open ")\n" \
    "\\page(p,width:5in,height:4in,bleed:0in){\n" \
    "  \\frame(f,x:0.5in,y:0.5in,width:3in,height:3in,inset:0in,gutter:0in,columns:1)\n" \
    "}\n\\story(s,through:[f]){\\block(open){"
#define FL_TEXT \
    "Once the mist lifts off the water the river shows its length from the weir to the sea " \
    "wall and the reeds.}\n\nAfter.}\n"
    static const char styled[] = FL_HEAD(",first-line-style:lead") FL_TEXT;
    static const char plain[] = FL_HEAD("") FL_TEXT;
    litryn_live_native_policy native = session_native;
    native.reuse_plans = true;
    policy = session_policy();
    policy.native = &native;
    policy.editable = true;
    litryn_editor_session *unstyled;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1938, &policy,
                                                  plain, sizeof(plain) - 1, NULL, 0, NULL,
                                                  &unstyled) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(unstyled, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1938, &policy,
                                                  styled, sizeof(styled) - 1, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, &report) && equals_reference(session, &report));
    /* "Once" set bold at 14pt is wider than at 12pt; line 1 ends sooner. */
    litryn_i64 a0, a4, b0, b4;
    size_t line;
    CHECK(stop_place(session, 0, false, &a0, &line) && stop_place(session, 4, false, &a4, &line) &&
          stop_place(unstyled, 0, false, &b0, &line) &&
          stop_place(unstyled, 4, false, &b4, &line) && a4 - a0 > b4 - b0);
    size_t first, unstyled_first;
    CHECK(second_line_start(session, &first) && second_line_start(unstyled, &unstyled_first) &&
          first < unstyled_first);
    litryn_editor_session_destroy(unstyled);
    /* Typing on the first line moves its break; each layout equals cold. */
    CHECK(type_at(session, 1, 0, "n", (size_t)sequence++));
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, &report));
    size_t moved;
    CHECK(type_at(session, 0, 0, "Long ago, ", (size_t)sequence++));
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, &report) && equals_reference(session, &report));
    CHECK(second_line_start(session, &moved) && moved != first);
    /* A Source edit of the style recomposes the first line. */
    size_t length = 0;
    const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
    const char *found = strstr(bytes, "font-size:14pt)");
    CHECK(found);
    const size_t at = (size_t)(found - bytes);
    const litryn_editor_source_change change = {at, at + 14, "font-size:18pt", 14};
    litryn_editor_command edit = {.sequence = sequence++,
                                  .revision = litryn_editor_session_state(session).revision,
                                  .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                  .changes = &change,
                                  .count = 1};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &edit, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, &report));
    size_t larger;
    CHECK(second_line_start(session, &larger) && larger < moved);

    /* What chooses the break, changed in Source: the frame's width and the opening's first
     * indent. Each keeps no stale break: equal to cold, the break moved. */
    static const struct
    {
        const char *from, *to;
    } inputs[] = {{"width:3in,height:3in", "width:4in,height:3in"},
                  {"first-line-style:lead)", "first-line-style:lead,first-indent:1in)"},
                  {"first-indent:1in)", "first-indent:1in,split:2,split-gutter:0in)"}};

    size_t last = larger;
    for (size_t i = 0; i < sizeof(inputs) / sizeof(*inputs); ++i)
    {
        bytes = (const char *)litryn_editor_session_bytes(session, &length);
        found = strstr(bytes, inputs[i].from);
        CHECK(found);
        const size_t from = (size_t)(found - bytes);
        const litryn_editor_source_change input = {from, from + strlen(inputs[i].from),
                                                   inputs[i].to, strlen(inputs[i].to)};
        litryn_editor_command changed = {.sequence = sequence++,
                                         .revision = litryn_editor_session_state(session).revision,
                                         .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                         .changes = &input,
                                         .count = 1};
        CHECK(litryn_editor_session_execute(session, &changed, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        CHECK(equals_cold(session, &report));
        size_t now;
        CHECK(second_line_start(session, &now) && (i ? now < last : now > last));
        last = now;
    }
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
#undef FL_HEAD
#undef FL_TEXT
    puts("PASS first-line styles in the editor: the writer names a style, composes and undoes; "
         "paragraph-only and missing styles refused; stops on styled glyphs; typing, Source "
         "edits of the style, the frame's width, the first indent and lanes move the break, each "
         "equal "
         "to cold");
    return true;
}

/* Any other cluster that shows nothing of its own bridges as a soft hyphen does: Backspace after
 * a zero-width space removes it, and the result equals a cold compile. */
static bool zero_width_space_editing(void)
{
#define ZW_HEAD \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt,align:start)\n" \
    "\\document(style: basic)\n" \
    "\\page(p,width:5in,height:3in,bleed:0in){\n" \
    "  \\frame(f,x:0.5in,y:0.5in,width:4in,height:2in,inset:0in,gutter:0in,columns:1)\n" \
    "}\n\\story(s,through:[f]){ab"
    static const char source[] = ZW_HEAD "\xe2\x80\x8b"
                                         "cd}\n";
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1936, &policy,
                                                  source, sizeof(source) - 1, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    /* "ab" is 2 logical bytes, the zero-width space 3 more. */
    CHECK(delete_adjacent(session, 5, false, false, 2, true, 1));
    CHECK(bytes_are(session, ZW_HEAD "cd}\n"));
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, &report));
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
#undef ZW_HEAD
    puts("PASS Backspace after a zero-width space removes it");
    return true;
}

/* The caret the session's last publication relocates to: its stop, SIZE_MAX for none. */
static bool relocated_stop(litryn_editor_session *session, size_t *stop)
{
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    litryn_live_snapshot snap;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK);
    test_relocation at;
    *stop = snapshot_relocation(&snap, &at) ? at.stop : SIZE_MAX;
    return true;
}

/* The current geometry's stop of logical position `logical` on line `line`, after or before. */
static size_t stop_at(const litryn_live_snapshot *snap, size_t line, size_t logical, bool after)
{
    litryn_native_edit_view geometry;
    if (litryn_native_edit_get(snap->interaction, &geometry) != LITRYN_OK)
    {
        return SIZE_MAX;
    }
    for (size_t i = 0; i < geometry.count * 2; ++i)
    {
        litryn_native_edit_stop o;
        if (litryn_native_edit_stop_get(snap->interaction, geometry.identity, i, &o) == LITRYN_OK &&
            o.line == line && o.logical == logical && o.after == after)
        {
            return i;
        }
    }
    return SIZE_MAX;
}

/* A character showing nothing of its own has a place on both its sides where it opens a line, its
 * paragraph's or the one a forced break starts, for none stands before it there: so has a soft
 * hyphen that is all of the paragraph's last line, whose hyphen shows. The preview's packets hold
 * them, wherever on its line a mark for right-to-left text stands. */
static bool line_opening_stops(void)
{
#define OPEN_HEAD \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt,align:start)\n" \
    "\\document(style: basic)\n" \
    "\\page(p,width:5in,height:3in,bleed:0in){\n" \
    "  \\frame(f,x:0.5in,y:0.5in,width:4in,height:2in,inset:0in,gutter:0in,columns:1)\n" \
    "}\n\\story(s,through:[f]){"

    static const struct
    {
        const char *source;
        size_t line, before, after; /* Its line and its two ends in the text. */
    } texts[] = {
        {OPEN_HEAD "\\-ab}\n", 0, 0, 2},
        {OPEN_HEAD "\xe2\x80\x8f\xd7\xa9\xd7\x9c}\n", 0, 0, 3},
        {OPEN_HEAD "\xe2\x80\x8f\xd7\xa9 ab}\n", 0, 0, 3},
        {OPEN_HEAD "ab\n\n\\-}\n", 1, 2, 4},
        {OPEN_HEAD "ab\\newline()\\-cd}\n", 1, 3, 5},
        {OPEN_HEAD "ab\\newline()\\-}\n", 1, 3, 5},
        {OPEN_HEAD "\\table{\\row{\\cell(rotation:90deg){\\-}}}}\n", 0, 0, 2},
        {OPEN_HEAD "ab\\newline()\xe2\x80\x8b}\n", 1, 3, 6},
        {OPEN_HEAD "\xd7\xa9\\newline()\xe2\x80\x8f\xd7\x9c}\n", 1, 3, 6},
        {OPEN_HEAD "\xd7\xa9\\newline()\\-\xd7\x9c ab}\n", 1, 3, 5},
    };

    for (size_t i = 0; i < sizeof(texts) / sizeof(*texts); ++i)
    {
        test_allocator_state memory = {0};
        const litryn_live_policy policy = session_policy();
        litryn_editor_session *session;
        litryn_live_report report;
        litryn_live_snapshot snap;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1937, &policy,
                                                      texts[i].source, strlen(texts[i].source),
                                                      NULL, 0, NULL, &session) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK);
        CHECK(stop_at(&snap, texts[i].line, texts[i].before, false) != SIZE_MAX &&
              stop_at(&snap, texts[i].line, texts[i].after, true) != SIZE_MAX);
        CHECK(table_packet_round_trip(session));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
#undef OPEN_HEAD
    puts("PASS a character showing nothing that opens a line has a stop on both its sides, in the "
         "preview's packets too");
    return true;
}

/* Home or End of line `line`: its answer's stop. */
static bool line_edge(const litryn_live_snapshot *snap, size_t line, bool end,
                      litryn_native_edit_stop *out)
{
    litryn_native_edit_view geometry;
    CHECK(litryn_native_edit_get(snap->interaction, &geometry) == LITRYN_OK);
    for (size_t i = 0; i < geometry.count * 2; ++i)
    {
        litryn_native_edit_stop o;
        litryn_native_edit_hit h;
        if (litryn_native_edit_stop_get(snap->interaction, geometry.identity, i, &o) == LITRYN_OK &&
            o.line == line)
        {
            CHECK(litryn_native_edit_line_edge(snap->interaction, geometry.identity, i, end, &h) ==
                      LITRYN_OK &&
                  h.outcome == LITRYN_NATIVE_EDIT_CARET);
            *out = h.stop;
            return true;
        }
    }
    return false;
}

/* Delete from `caret` (one grapheme after it), then the stop it relocates to. */
static bool delete_forward(litryn_editor_session *session, size_t sequence, size_t *caret)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    litryn_native_edit_stop at;
    litryn_native_edit_hit next;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK &&
          litryn_native_edit_stop_get(snap.interaction, geometry.identity, *caret, &at) ==
              LITRYN_OK &&
          litryn_native_edit_adjacent(snap.interaction, geometry.identity, *caret, true, &next) ==
              LITRYN_OK &&
          next.outcome == LITRYN_NATIVE_EDIT_CARET);
    const litryn_editor_command c = {.sequence = sequence,
                                     .revision = litryn_editor_session_state(session).revision,
                                     .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                     .target = {.epoch = snap.epoch,
                                                .generation = snap.generation,
                                                .revision = snap.revision,
                                                .attempt = snap.attempt,
                                                .publication = snap.publication,
                                                .evaluation = geometry.identity.evaluation,
                                                .resources = geometry.identity.resources,
                                                .target = at.target,
                                                .anchor = *caret,
                                                .focus = next.stop.id},
                                     .action = LITRYN_LIVE_EDIT_DELETE_FORWARD};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    CHECK(relocated_stop(session, caret) && *caret != SIZE_MAX);
    return true;
}

/* A vertical step from stop `i` with the column `x` (EDITING "Keyboard navigation"), against every
 * place of the line it lands on: with a line of its group that way it always moves, to the nearest
 * place of that line; at one x to the line's end after the space a soft wrap hangs there. */
static bool vertical_step(const litryn_native_edit *v, litryn_inspection_identity id, size_t i,
                          bool down, litryn_i64 x, litryn_native_edit_hit *out)
{
    litryn_native_edit_view g;
    litryn_native_edit_stop from, other;
    litryn_native_edit_cell own, cell;
    CHECK(litryn_native_edit_get(v, &g) == LITRYN_OK &&
          litryn_native_edit_stop_get(v, id, i, &from) == LITRYN_OK &&
          litryn_native_edit_read_cell(v, i / 2, &own) == LITRYN_OK);
    CHECK(litryn_native_edit_move(v, id, i, down ? LITRYN_NATIVE_EDIT_DOWN : LITRYN_NATIVE_EDIT_UP,
                                  x, out) == LITRYN_OK);
    bool beyond = false;
    litryn_u64 best = UINT64_MAX;
    litryn_i64 best_x = 0;
    size_t hung = SIZE_MAX;
    const bool moved = out->outcome == LITRYN_NATIVE_EDIT_CARET;
    for (size_t k = 0; k < 2 * g.count; ++k)
    {
        if (litryn_native_edit_stop_get(v, id, k, &other) != LITRYN_OK)
        {
            continue;
        }
        CHECK(litryn_native_edit_read_cell(v, k / 2, &cell) == LITRYN_OK);
        if (cell.navigation_group != own.navigation_group)
        {
            continue;
        }
        beyond = beyond || (down ? other.line > from.line : other.line < from.line);
        if (!moved || other.line != out->stop.line)
        {
            continue;
        }
        const litryn_u64 far =
            other.x < x ? (litryn_u64)x - (litryn_u64)other.x : (litryn_u64)other.x - (litryn_u64)x;
        if (far < best || (far == best && other.x < best_x))
        {
            best = far;
            best_x = other.x;
        }
        bool hangs;
        CHECK(litryn_native_edit_hanging(v, k / 2, &hangs) == LITRYN_OK);
        hung = hangs && other.after ? k : hung;
    }
    if (moved != beyond || (moved && out->stop.x != best_x))
    {
        fprintf(stderr, "%s from stop %zu (logical %zu, line %zu): outcome %d\n",
                down ? "Down" : "Up", i, from.logical, from.line, (int)out->outcome);
    }
    CHECK(moved == beyond);
    if (!moved)
    {
        return true;
    }
    CHECK(down ? out->stop.line > from.line : out->stop.line < from.line);
    CHECK(out->stop.x == best_x);
    if (hung != SIZE_MAX)
    {
        CHECK(litryn_native_edit_stop_get(v, id, hung, &other) == LITRYN_OK);
        CHECK((out->stop.id == hung) == (other.x == best_x));
    }
    /* Shift: the range from here to there is admitted. */
    size_t visits;
    CHECK(litryn_native_edit_range_stands(v, id, i, out->stop.id, &visits) == LITRYN_OK);
    return true;
}

/* Up and Down from every place of pages holding justified, ragged, hyphenated, right-to-left and
 * formatted text, columns under a spanning paragraph, a table, a page break and empty lines inside
 * a paragraph beside notes' marks and formatted words: each moves wherever
 * its text has a line that way, with Shift too, and back again to where it came from. A column far
 * right stands at each line's End, kept across the short lines, and so does a click past it. */
static bool vertical_moves(void)
{
#define HEAD "\\style(basic,font-family:\"Tinos\",font-size:12pt"
#define PAGE(size) ")\n\\document(style: basic)\n\\paginate(t," size ",margin:0.2in"
#define LONG \
    "The harbour wakes before the town does. By five the first trawlers are nosing out past " \
    "the breakwater, their lights still on, and the gulls go with them."

#define BREAK "\\newline()"

    static const struct
    {
        const char *source;
        size_t lines; /* At least. */
    } rows[] = {
        {HEAD ",align:justify" PAGE("width:2.5in,height:6in") "){" LONG "\n\nOn the quay.\n\n" LONG
                                                              "}\n",
         10},
        {HEAD ",align:start" PAGE("width:2.5in,height:6in") "){" LONG "\n\nOn.\n\n" LONG "}\n", 10},
        {HEAD ",align:start,composer:line" PAGE("width:2.5in,height:6in") "){" LONG "}\n", 4},
        {HEAD ",align:justify,hyphenate:true" PAGE("width:1.5in,height:6in") "){" LONG "}\n", 6},
        {HEAD ",align:start,direction:rtl" PAGE("width:2.5in,height:6in") "){" LONG "\n\nOn.\n\n"
                                                                          "\xd7\x94\xd7\xa0\xd7\x9e"
                                                                          "\xd7\x9c " LONG "}\n",
         8},
        {HEAD PAGE("width:2.5in,height:6in") "){\\strong{The harbour wakes before the }town "
                                             "does. \\emph{By five the first trawlers are }"
                                             "\\strong{nosing out past the breakwater}, their "
                                             "lights still on.\n\n\\list{\\item{" LONG
                                             "}\n\\item{On the quay.}}}\n",
         9},
        {"\\style(wide,span:all)\n" HEAD PAGE(
             "width:5in,height:3in") ",columns:3,gap:0.2in){"
                                     "\\block(wide){" LONG "}\n\n" LONG "\n\n" LONG "}\n",
         12},
        {HEAD PAGE("width:3in,height:6in") "){\\table{\\row{" LONG
                                           " | On the quay.}\n\\row{Ice | " LONG "}}\n\n" LONG
                                           "}\n",
         16},
        {HEAD PAGE("width:2.5in,height:1in") "){" LONG "\n\n" LONG "}\n", 8},
        {HEAD PAGE("width:2.5in,height:1.2in") "){" BREAK "One.\\footnote{A note.}" BREAK
                                               "Two." BREAK "Three.\\footnote{Another.}" BREAK
                                               "Four." BREAK BREAK "Five.\\footnote{A third.}" BREAK
                                               "Six." BREAK "Seven." BREAK "}\n",
         10},
        {HEAD PAGE("width:2.5in,height:6in") "){" BREAK "\\strong{One.}" BREAK BREAK
                                             "Two \\emph{and three}." BREAK "\\strong{" BREAK
                                             "Four." BREAK BREAK "}Five." BREAK "}\n",
         9},
        {HEAD ",align:start,direction:rtl" PAGE(
             "width:2.5in,height:6in") "){\xd7\x94\xd7\xa0\xd7\x9e" BREAK BREAK
                                       "\\strong{\xd7\x9c\xd7\x94}" BREAK BREAK "Two.}\n",
         5},
    };

#undef HEAD
#undef PAGE
#undef LONG
#undef BREAK
    for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
    {
        case_line = (int)row;
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2243, &policy,
                                                      rows[row].source, strlen(rows[row].source),
                                                      NULL, 0, NULL, &session) == LITRYN_OK);
        litryn_live_report report;
        litryn_live_snapshot snap;
        litryn_native_edit_view g;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
              litryn_native_edit_get(snap.interaction, &g) == LITRYN_OK);
        const litryn_native_edit *v = snap.interaction;
        const litryn_i64 unit = (litryn_i64)1 << 32;
        size_t moves = 0, hung = 0, lines = 0, first = SIZE_MAX;
        for (size_t i = 0; i < 2 * g.count; ++i)
        {
            litryn_native_edit_stop at;
            if (litryn_native_edit_stop_get(v, g.identity, i, &at) != LITRYN_OK)
            {
                continue;
            }
            first = first == SIZE_MAX ? i : first;
            const litryn_i64 columns[] = {at.x, at.x + unit / 32, 0, unit, 100 * unit};
            for (size_t k = 0; k < 2 * sizeof(columns) / sizeof(*columns); ++k)
            {
                litryn_native_edit_hit to, back, end;
                const litryn_i64 x = columns[k / 2];
                CHECK(vertical_step(v, g.identity, i, k % 2 != 0, x, &to));
                if (to.outcome != LITRYN_NATIVE_EDIT_CARET)
                {
                    continue;
                }
                ++moves;
                bool hangs;
                CHECK(litryn_native_edit_hanging(v, to.stop.id / 2, &hangs) == LITRYN_OK);
                hung += hangs && to.stop.after;
                /* There and back, the column its own: the same place of the line it left. */
                CHECK(vertical_step(v, g.identity, to.stop.id, k % 2 == 0, x, &back));
                CHECK(back.outcome == LITRYN_NATIVE_EDIT_CARET && back.stop.line == at.line &&
                      (k >= 2 || back.stop.x == at.x));
                if (hangs && to.stop.after)
                {
                    /* The line's end, as End and a click past it give it. */
                    CHECK(litryn_native_edit_line_edge(v, g.identity, to.stop.id, true, &end) ==
                              LITRYN_OK &&
                          end.stop.id == to.stop.id);
                    size_t letter = to.stop.id - 2;
                    while (letter > 1 &&
                           litryn_native_edit_stop_get(v, g.identity, letter, &at) != LITRYN_OK)
                    {
                        letter -= 2;
                    }
                    CHECK(litryn_native_edit_past_line_end(v, g.identity, letter, &end) ==
                              LITRYN_OK &&
                          end.stop.id == to.stop.id);
                    CHECK(litryn_native_edit_stop_get(v, g.identity, i, &at) == LITRYN_OK);
                }
            }
        }
        /* Down from the first place to the last line, the column far right and then 1in. */
        for (size_t k = 0; k < 2; ++k)
        {
            size_t at = first;
            for (lines = 1;; ++lines)
            {
                litryn_native_edit_hit to;
                CHECK(vertical_step(v, g.identity, at, true, k ? unit : 100 * unit, &to));
                if (to.outcome != LITRYN_NATIVE_EDIT_CARET)
                {
                    break;
                }
                at = to.stop.id;
            }
            CHECK(lines >= rows[row].lines);
        }
        printf("up and down, text %zu: %zu moves, %zu to a hung line end, %zu lines\n", row, moves,
               hung, lines);
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS Up and Down move from every place with a line that way, to the nearest place of it, "
         "a wrapped line's end after its space as End and a click past it, with Shift, and back");
    return true;
}

#include "undo_caret_checks.h"

/* A soft wrap's line end is the place after the space hanging there (EDITING "Keyboard
 * navigation"): End and a click past the line's end put the caret there, after that
 * space, drawn at the line's end; Home on the next line is the same position at that line's
 * start. Right from it moves past the next line's first letter, Shift+End from the line's start
 * selects through the space, and Delete there takes the next line's first letter, the caret
 * keeping its place while the wrap stays. A line ending in a hard break or a hyphen keeps its
 * end before the break and after the hyphen, and Delete there its next line's start. */
static bool wrapped_line_end(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n\\document(style: basic)\n"
        "\\paginate(t,width:2.5in,height:4in,margin:0.2in){The harbour wakes before the town "
        "does. By five the first trawlers are nosing out past the breakwater, their lights still "
        "on.\\newline On the quay the ice plant hums.\n\nA well-to-do ship-owner's "
        "seventy-two-year-old ex-trawlerman brother-in-law hand-paints sea-green "
        "gold-leaf-and-blue name-boards.}\n";
    /* "The harbour wakes before the ", the break's position, and the second paragraph's text
     * and its start, after "On the quay the ice plant hums.". */
    static const size_t wrap = 29, hard = 125, second = hard + 1 + 31;
    static const char hyphens[] = "A well-to-do ship-owner's seventy-two-year-old ex-trawlerman "
                                  "brother-in-law hand-paints sea-green gold-leaf-and-blue "
                                  "name-boards.";
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2241, &policy,
                                                  source, sizeof(source) - 1, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
    const litryn_native_edit *v = snap.interaction;
    /* End and Home at the wrap. */
    litryn_native_edit_stop end, home, start, letter;
    CHECK(line_edge(&snap, 0, true, &end) && line_edge(&snap, 1, false, &home) &&
          line_edge(&snap, 0, false, &start));
    const size_t last_letter = stop_at(&snap, 0, wrap - 1, true);
    CHECK(last_letter != SIZE_MAX &&
          litryn_native_edit_stop_get(v, geometry.identity, last_letter, &letter) == LITRYN_OK);
    CHECK(end.logical == wrap && end.after && end.line == 0 && end.x == letter.x);
    CHECK(home.logical == wrap && !home.after && home.line == 1 && home.x < end.x);
    /* A click on the last letter's right half stands before the space; one past the line's end,
     * whose nearest place that is, after it. Elsewhere on the line the nearest place stands. */
    CHECK(litryn_native_edit_prepare((litryn_native_edit *)v, true, true) == LITRYN_OK);
    litryn_native_edit_hit h;
    CHECK(litryn_native_edit_frame_point(v, geometry.identity, end.target, SIZE_MAX, end.page,
                                         end.x - 1, end.top + (end.bottom - end.top) / 2,
                                         &h) == LITRYN_OK &&
          h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.id == last_letter);
    CHECK(litryn_native_edit_past_line_end(v, geometry.identity, last_letter, &h) == LITRYN_OK &&
          h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.id == end.id);
    const size_t inside = stop_at(&snap, 0, wrap - 2, true);
    CHECK(inside != SIZE_MAX &&
          litryn_native_edit_past_line_end(v, geometry.identity, inside, &h) == LITRYN_OK &&
          h.stop.id == inside);
    /* Right from before the space stands at the next line's start, and from after it moves past
     * that line's first letter: the line's end and the next line's start are one position. */
    litryn_native_edit_hit moved;
    CHECK(litryn_native_edit_move(v, geometry.identity, end.id, LITRYN_NATIVE_EDIT_RIGHT, 0,
                                  &moved) == LITRYN_OK &&
          moved.outcome == LITRYN_NATIVE_EDIT_CARET && moved.stop.logical == wrap + 1 &&
          moved.stop.line == 1);
    CHECK(litryn_native_edit_move(v, geometry.identity, last_letter, LITRYN_NATIVE_EDIT_RIGHT, 0,
                                  &moved) == LITRYN_OK &&
          moved.outcome == LITRYN_NATIVE_EDIT_CARET && moved.stop.id == home.id);
    /* Shift+End from the line's start selects through the space. */
    size_t ids[64], count = 0, reach = 0;
    for (size_t i = 0; i < geometry.count; ++i)
    {
        litryn_native_edit_reader cells = {.index = v};
        litryn_native_edit_cell cell;
        CHECK(litryn_native_edit_read(&cells, i, &cell) == LITRYN_OK);
        if (cell.line == start.line && !cell.suppressed)
        {
            CHECK(count < 64);
            ids[count++] = i;
            reach = cell.start + cell.length > reach ? cell.start + cell.length : reach;
        }
    }
    CHECK(reach == wrap && test_highlight_is(v, geometry.identity, start.id, end.id, ids, count));
    /* Delete there takes the next line's first letters, the caret kept at the line's end while
     * the wrap stays. */
    size_t caret = end.id;
    bool kept = false, upstream = true;
    for (size_t press = 1; press <= 6; ++press)
    {
        CHECK(delete_forward(session, press, &caret));
        litryn_native_edit_stop at, next_home;
        CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
              litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK &&
              litryn_native_edit_stop_get(snap.interaction, geometry.identity, caret, &at) ==
                  LITRYN_OK &&
              line_edge(&snap, 1, false, &next_home));
        CHECK(at.logical == wrap);
        /* Kept at the line's end while the wrap stays; once the lines recompose so that it is
         * not, the caret is an ordinary one again. */
        upstream = upstream && next_home.logical == wrap;
        if (upstream)
        {
            CHECK(at.after && at.line == 0 && at.page == 0);
            kept = true;
        }
    }
    CHECK(kept);
    litryn_editor_session_destroy(session);

    /* The hard break's line and the hyphens' lines, in a fresh session. */
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2241, &policy,
                                                  source, sizeof(source) - 1, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
    size_t hard_line = SIZE_MAX, hyphen_line = SIZE_MAX, hyphen = 0;
    for (size_t line = 0; line_edge(&snap, line, true, &end); ++line)
    {
        const bool next = line_edge(&snap, line + 1, false, &home);
        if (end.logical == hard)
        {
            hard_line = line;
        }
        else if (next && hyphen_line == SIZE_MAX && end.logical > second &&
                 end.logical - second < sizeof(hyphens) && hyphens[end.logical - second - 1] == '-')
        {
            hyphen_line = line;
            hyphen = end.logical;
        }
    }
    CHECK(hard_line != SIZE_MAX && hyphen_line != SIZE_MAX);
    /* The hard break: End before it, the next line's Home after it. */
    CHECK(line_edge(&snap, hard_line, true, &end) && line_edge(&snap, hard_line + 1, false, &home));
    CHECK(end.after && home.logical == hard + 1 && !home.after);
    /* The hyphen: End after it on its line, Home the same position on the next, and Delete there
     * leaves the caret at the next line's start. */
    CHECK(line_edge(&snap, hyphen_line, true, &end) &&
          line_edge(&snap, hyphen_line + 1, false, &home));
    CHECK(end.after && end.logical == hyphen && home.logical == hyphen && !home.after);
    caret = end.id;
    CHECK(delete_forward(session, 1, &caret));
    litryn_native_edit_stop at;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK &&
          litryn_native_edit_stop_get(snap.interaction, geometry.identity, caret, &at) ==
              LITRYN_OK &&
          line_edge(&snap, hyphen_line + 1, false, &home));
    CHECK(at.logical == hyphen && (home.logical != hyphen || (!at.after && at.line == home.line)));
    /* Delete at the hard break joins the lines, the caret where the break was. */
    CHECK(line_edge(&snap, hard_line, true, &end));
    caret = end.id;
    CHECK(delete_forward(session, 2, &caret));
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK &&
          litryn_native_edit_stop_get(snap.interaction, geometry.identity, caret, &at) ==
              LITRYN_OK &&
          at.logical == hard);
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    puts("PASS a soft wrap's line end is after the space hanging there; a break's and a "
         "hyphen's are not");
    return true;
}

/* The line holding each of the story's first `count` logical bytes. */
static bool lines_before(litryn_editor_session *session, size_t count, size_t *lines)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
    for (size_t i = 0; i < geometry.count; ++i)
    {
        litryn_native_edit_cell cell;
        CHECK(litryn_native_edit_read_cell(snap.interaction, i, &cell) == LITRYN_OK);
        for (size_t at = cell.start; at < cell.start + cell.length && at < count; ++at)
        {
            lines[at] = cell.line;
        }
    }
    return true;
}

/* Delete held from each soft wrap's line end, the browser's way: word after word is taken, the
 * space after each written `\space()` once it stands beside the one before the caret, and at every
 * press the caret stays on the line of the letter before it, never at the next line's start. The
 * paragraph composer, which breaks a paragraph's lines as a whole, breaks some before the caret's
 * word anew as the text after it goes; the line composer keeps every one. The caret's own word
 * goes down a line under either where the spaces after it, `\space()` keeping its width, no
 * longer fit. */
static bool delete_held_at_line_ends(void)
{
    static const char *const composers[2] = {"paragraph", "line"};
    size_t rebroken[2] = {0}, at_wraps[2] = {0}, down[2] = {0};
    for (size_t composer = 0; composer < 2; ++composer)
    {
        char source[1024];
        CHECK((size_t)snprintf(
                  source, sizeof(source),
                  "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
                  "\\document(style: basic, composer: %s)\n"
                  "\\paginate(t,width:2.5in,height:1.4in,margin:0.2in){The harbour wakes before "
                  "the town does. By five the first trawlers are nosing out past the breakwater, "
                  "their lights still on, and the gulls that slept on the roofs lift off in ones "
                  "and twos to follow them.}\n",
                  composers[composer]) < sizeof(source));
        const litryn_live_native_policy worker = worker_policy(true);
        size_t ends = 0;
        for (size_t pick = 0; !pick || pick < ends; ++pick)
        {
            case_line = (int)(100 * composer + pick);
            test_allocator_state memory = {0};
            litryn_live_policy policy = session_policy();
            policy.native = &worker;
            policy.editable = true;
            litryn_editor_session *session;
            litryn_live_report report;
            litryn_live_snapshot snap;
            litryn_native_edit_view geometry;
            CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2243,
                                                          &policy, source, strlen(source), NULL, 0,
                                                          NULL, &session) == LITRYN_OK &&
                  litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
                  litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
            size_t found = 0, stop = SIZE_MAX;
            for (size_t i = 0; i < geometry.count; ++i)
            {
                bool hangs;
                CHECK(litryn_native_edit_hanging(snap.interaction, i, &hangs) == LITRYN_OK);
                if (hangs && found++ == pick)
                {
                    stop = 2 * i + 1;
                }
            }
            ends = found;
            CHECK(stop != SIZE_MAX && ends >= 5);
            litryn_native_edit_stop caret;
            CHECK(litryn_native_edit_stop_get(snap.interaction, geometry.identity, stop, &caret) ==
                  LITRYN_OK);
            const size_t place = caret.logical;
            static size_t first[512], now[512];
            CHECK(place < sizeof(first) / sizeof(*first) && lines_before(session, place, first));
            /* The caret's word starts after the space before it; its own space ends at `place`. */
            const char *const text = strstr(source, "The harbour");
            size_t word = place - 1;
            while (word && text[word - 1] != ' ')
            {
                --word;
            }
            for (size_t press = 0; press < 40; ++press)
            {
                litryn_native_edit_stop letter;
                litryn_live_edit_target before;
                bool hangs, committed;
                CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
                      litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK &&
                      litryn_native_edit_stop_get(snap.interaction, geometry.identity, stop,
                                                  &caret) == LITRYN_OK &&
                      stop_target(session, place - 1, true, &before) &&
                      litryn_native_edit_stop_get(snap.interaction, geometry.identity,
                                                  before.anchor, &letter) == LITRYN_OK);
                CHECK(caret.logical == place && caret.line == letter.line);
                CHECK(lines_before(session, place, now));
                rebroken[composer] += memcmp(now, first, word * sizeof(*now)) != 0;
                down[composer] += now[word] != first[word];
                CHECK(litryn_native_edit_hanging(snap.interaction, stop / 2, &hangs) == LITRYN_OK);
                at_wraps[composer] += press && hangs;
                before.target = caret.target;
                before.anchor = before.focus = stop;
                CHECK(key_delete_run(session, before, true, press + 1, 1, &committed));
                if (!committed)
                {
                    break; /* The text's end. */
                }
                CHECK(relocated_stop(session, &stop) && stop != SIZE_MAX);
            }
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count);
        }
        CHECK(at_wraps[composer] > 5);
    }
    CHECK(rebroken[0] && !rebroken[1]);
    printf("PASS Delete held at line ends keeps the caret on the line of the letter before it: "
           "paragraph composer, %zu presses at a wrap, %zu with a line before the caret's word "
           "broken anew, its word on another line at %zu; line composer, %zu, none and %zu\n",
           at_wraps[0], rebroken[0], down[0], at_wraps[1], down[1]);
    return true;
}

/* Every soft wrap's line end as the browser has it: the worker builds no movement or point index,
 * and the page reads the packet. In each text every line wrapping at a space ends after it, by End
 * and by a point past the line's end, whatever stands before the space (another text, maths), and
 * Delete there keeps the caret after the space while the line still wraps there, the document as a
 * cold open's. */
static bool wrapped_line_ends_in_the_page(void)
{
#define WRAP_HEAD \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n\\document(style: basic)\n" \
    "\\paginate(t,width:2.5in,height:1.4in,margin:0.2in){"

    static const struct
    {
        const char *source;
        size_t least; /* Hanging spaces, at least. */
    } rows[] = {
        {WRAP_HEAD "The harbour wakes before the town does. By five the first trawlers are nosing "
                   "out past the breakwater, their lights still on, and the gulls that slept on "
                   "the warehouse roofs lift off in ones and twos to follow them.}\n",
         5},
        /* Each wrap's space after a text of its own. */
        {WRAP_HEAD "\\strong{Harbour} \\strong{trawlers} \\strong{nosing} \\strong{breakwater} "
                   "\\strong{warehouse} \\strong{gulls} \\strong{lights} \\strong{harbour} "
                   "\\strong{trawlers} \\strong{nosing}}\n",
         2},
        /* A written `\space` keeps its width at a line's end, which is after it already. */
        {WRAP_HEAD "The harbour wakes before the \\space()town does, by five the first \\space()"
                   "trawlers are nosing out.}\n",
         0},
        /* A line of nothing but a space. */
        {WRAP_HEAD "\\space()Breakwaterbreakwaterbreakwaterbreakwater by five.}\n", 0},
        /* Maths before it. */
        {WRAP_HEAD "Harbour wakes before \\(x+y+z\\) trawlersnosing out past the \\(a+b\\) "
                   "breakwater and the town does.}\n",
         1},
        {WRAP_HEAD "\\block(align:justify,tracking:0.05em){The harbour wakes before the "
                   "town does. By five the first trawlers are nosing out past it.}}\n",
         1},
    };

#undef WRAP_HEAD
    litryn_vector stix;
    CHECK(read_fixture(LITRYN_TEST_ROOT "/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf",
                       &stix));
    litryn_live_native_policy worker = worker_policy(true);
    worker.math_font = (litryn_font_resource){.bytes = stix.data, .length = stix.length};
    const litryn_live_native_policy saved = session_native;
    session_native.math_font = worker.math_font; /* The cold open's. */
    for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
    {
        case_line = (int)row;
        size_t hanging = 0, kept = 0;
        for (size_t at = 0; at == 0 || at < hanging; ++at)
        {
            test_allocator_state memory = {0}, packed = {0};
            litryn_live_policy policy = session_policy();
            policy.native = &worker;
            policy.editable = true;
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create_with_files(
                      test_allocator_make(&memory), 2242, &policy, rows[row].source,
                      strlen(rows[row].source), NULL, 0, NULL, &session) == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
            litryn_live_snapshot snap;
            CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK);
            const litryn_allocator a = test_allocator_make(&packed);
            const litryn_inspection_limits limits = {200000, 32000000, 1000000, 1000,
                                                     10000,  false,    false,   0};
            litryn_vector packet = {0};
            litryn_native_inspection *decoded = NULL;
            litryn_native_edit *page = NULL;
            CHECK(litryn_native_inspection_encode(a, snap.inspection, snap.interaction, 16000000,
                                                  &packet) == LITRYN_OK);
            CHECK(litryn_native_inspection_decode(a, packet.data, packet.length, 16000000, limits,
                                                  &decoded, &page) == LITRYN_OK);
            litryn_native_edit_view geometry;
            CHECK(litryn_native_edit_prepare(page, true, true) == LITRYN_OK &&
                  litryn_native_edit_get(page, &geometry) == LITRYN_OK);
            size_t found = 0, caret = SIZE_MAX, logical = 0, focus = SIZE_MAX, target = 0;
            for (size_t i = 0; i < geometry.count; ++i)
            {
                bool hangs;
                CHECK(litryn_native_edit_hanging(page, i, &hangs) == LITRYN_OK);
                if (!hangs)
                {
                    continue;
                }
                litryn_native_edit_stop stop;
                litryn_native_edit_hit end, next;
                CHECK(litryn_native_edit_stop_get(page, geometry.identity, 2 * i + 1, &stop) ==
                          LITRYN_OK &&
                      stop.after);
                CHECK(litryn_native_edit_line_edge(page, geometry.identity, 2 * i + 1, true,
                                                   &end) == LITRYN_OK &&
                      end.outcome == LITRYN_NATIVE_EDIT_CARET && end.stop.id == stop.id);
                /* The nearest place to a point past the line's end: the right edge of the last
                 * cell before the space that shows something. */
                size_t shown = i;
                litryn_native_edit_cell cell;
                do
                {
                    CHECK(shown-- > 0 &&
                          litryn_native_edit_read_cell(page, shown, &cell) == LITRYN_OK);
                } while (cell.suppressed && cell.line == stop.line);
                CHECK(cell.line != stop.line ||
                      (litryn_native_edit_past_line_end(page, geometry.identity, 2 * shown + 1,
                                                        &end) == LITRYN_OK &&
                       end.stop.id == stop.id));
                CHECK(litryn_native_edit_adjacent(page, geometry.identity, stop.id, true, &next) ==
                      LITRYN_OK);
                if (found++ == at)
                {
                    /* As the page sends it: the key, with the range to the adjacent stop where
                     * the caret's text goes on. */
                    caret = stop.id;
                    logical = stop.logical;
                    target = stop.target;
                    focus = next.outcome == LITRYN_NATIVE_EDIT_CARET ? next.stop.id : stop.id;
                }
            }
            hanging = at ? hanging : found;
            CHECK(found >= rows[row].least);
            litryn_native_edit_destroy(page);
            litryn_native_inspection_destroy(decoded);
            litryn_vector_destroy(&packet);
            CHECK(!packed.live_count);
            if (caret != SIZE_MAX)
            {
                const litryn_editor_command c = {
                    .sequence = 1,
                    .revision = litryn_editor_session_state(session).revision,
                    .kind = LITRYN_EDITOR_VISUAL_EDIT,
                    .target = {.epoch = snap.epoch,
                               .generation = snap.generation,
                               .revision = snap.revision,
                               .attempt = snap.attempt,
                               .publication = snap.publication,
                               .evaluation = geometry.identity.evaluation,
                               .resources = geometry.identity.resources,
                               .target = target,
                               .anchor = caret,
                               .focus = focus},
                    .action = LITRYN_LIVE_EDIT_DELETE_FORWARD};
                litryn_editor_receipt receipt;
                CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK && receipt.update.committed);
                CHECK(relocated_stop(session, &caret) && caret != SIZE_MAX);
                CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
                      litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
                litryn_native_edit_stop stop;
                CHECK(litryn_native_edit_stop_get(snap.interaction, geometry.identity, caret,
                                                  &stop) == LITRYN_OK &&
                      stop.logical == logical);
                /* Where the line still wraps at the caret, it stands at that line's end. */
                for (size_t i = 0; i < geometry.count; ++i)
                {
                    bool hangs;
                    litryn_native_edit_stop o;
                    CHECK(litryn_native_edit_hanging(snap.interaction, i, &hangs) == LITRYN_OK);
                    if (hangs &&
                        litryn_native_edit_stop_get(snap.interaction, geometry.identity, 2 * i + 1,
                                                    &o) == LITRYN_OK &&
                        o.logical == logical)
                    {
                        CHECK(caret == o.id);
                        ++kept;
                    }
                }
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      equals_cold(session, &report));
            }
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count);
        }
        printf("wrapped line ends, text %zu: %zu hanging spaces, %zu kept\n", row, hanging, kept);
        CHECK(!rows[row].least || kept);
    }
    session_native = saved;
    litryn_vector_destroy(&stix);
    puts(
        "PASS every soft wrap's line end in the page, and Delete there, whatever stands before it");
    return true;
}

/* The stop at logical `at` (its `after` side) of the `nth` text holding one there (stops in
 * order), and its line; false when there is none. */
static bool nth_stop(litryn_editor_session *session, size_t at, bool after, size_t nth,
                     litryn_live_edit_target *out, size_t *line)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
    size_t last = SIZE_MAX;
    for (size_t i = 0; i < geometry.count * 2; ++i)
    {
        litryn_native_edit_stop stop;
        if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) !=
                LITRYN_OK ||
            stop.logical != at || stop.after != after || stop.target == last)
        {
            continue;
        }
        last = stop.target;
        if (nth--)
        {
            continue;
        }
        *out = (litryn_live_edit_target){.epoch = snap.epoch,
                                         .generation = snap.generation,
                                         .revision = snap.revision,
                                         .attempt = snap.attempt,
                                         .publication = snap.publication,
                                         .evaluation = geometry.identity.evaluation,
                                         .resources = geometry.identity.resources,
                                         .target = stop.target,
                                         .anchor = i,
                                         .focus = i};
        *line = stop.line;
        return true;
    }
    return false;
}

/* Backspace and Delete at each stop of a text holding a figure, and of one holding a spread
 * written in it: no key takes the figure's picture or caption, nor the spread or its page, which
 * are things of their own (EDITING "The general edit"): the texts round a spread join with it
 * between them, as round an object standing free, and keys inside their text take its
 * characters. In a text whose \\emph no brace closes, a key takes one character, never the words
 * after it, in letters past ASCII too. A committed key keeps the calls whole, and Undo gives the
 * bytes back. */
static bool backspace_keeps_held_calls(void)
{
    static const char *const texts[] = {
        "\\paginate(guide){\n"
        "Where the path drops to the water there is a ford.\n\n"
        "\\figure(post){\n\\rectangle(width: 1in, height: 0.5in)\n"
        "\\caption{The survey post.}\n}\n\n"
        "The end.\n}\n",
        "\\paginate(notes, width: 6in, height: 9in){\n"
        "The survey walked the lower reach.\n\n"
        "\\spread{\\page{\\frame(t, x: 1in, y: 1in, width: 3in, height: 1in){The reach}}\n"
        "\\page{}}\n\n"
        "The map spread stands here.\n}\n",
        "\\paginate(log){\nThe hall fills.\n\n"
        "The \\emph{\xc3\xa9\xc3\xa8\xc3\xa0\xc3\xb9\n\n"
        "The quay empties.\n}\n"};
    static const char *const held[][2] = {
        {"\\rectangle(width: 1in, height: 0.5in)\n\\caption{", "}\n}\n\n"},
        {"\\spread{\\page{\\frame(t, ", "}}\n\\page{}}"},
        {"\\paginate(log){\n", "\n}\n"}};
    for (size_t doc = 0; doc < sizeof(texts) / sizeof(*texts); ++doc)
    {
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 2413, &policy,
                                                      texts[doc], strlen(texts[doc]), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        litryn_live_snapshot snap;
        litryn_native_edit_view geometry;
        CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
              litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
        const size_t clusters = geometry.clusters;
        /* Each logical place holding a stop before it, once. */
        size_t places[512], place_count = 0;
        for (size_t i = 0; i < geometry.count * 2; ++i)
        {
            litryn_native_edit_stop stop;
            if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) !=
                    LITRYN_OK ||
                stop.after)
            {
                continue;
            }
            bool seen = false;
            for (size_t k = 0; k < place_count && !seen; ++k)
            {
                seen = places[k] == stop.logical;
            }
            if (!seen)
            {
                CHECK(place_count < sizeof(places) / sizeof(*places));
                places[place_count++] = stop.logical;
            }
        }
        size_t sequence = 1, committed_keys = 0;
        for (size_t p = 0; p < place_count; ++p)
        {
            for (int forward = 0; forward < 2; ++forward)
            {
                bool committed = false;
                CHECK(caret_delete(session, places[p], false, 0, forward, sequence++, &committed));
                if (!session_holds(session, held[doc][0]) || !session_holds(session, held[doc][1]))
                {
                    size_t length = 0;
                    const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
                    fprintf(stderr, "held calls: text %zu, %s at logical %zu took a call: %.*s\n",
                            doc, forward ? "Delete" : "Backspace", places[p], (int)length, bytes);
                    CHECK(false);
                }
                if (committed)
                {
                    ++committed_keys;
                    /* One character, or the blank lines of a join, the spread between two. */
                    size_t length = 0;
                    (void)litryn_editor_session_bytes(session, &length);
                    CHECK(length + 4 >= strlen(texts[doc]));
                    CHECK(undo_step(session, sequence++, false, &report));
                    CHECK(bytes_are(session, texts[doc]));
                }
            }
        }
        CHECK(committed_keys > clusters); /* The keys inside the text took their characters. */
        litryn_editor_session_destroy(session);
    }
    return true;
}

/* Backspace on the bundled Balanced columns example, as Word's: at the start of the first heading
 * of each text (the paginate's "Notes from the harbour", the frame's "In brief") nothing is before
 * it, so nothing changes; at "The fish market" after a paragraph the heading's text joins that
 * paragraph, its kind kept; at the start of "tion", the line after "auc-" in the frame, the "c"
 * goes, and the caret stands where it was, so typing "c" there gives the example back. Each equal
 * to cold, Undo exact. */
static bool column_balance_backspace(void)
{
    FILE *file = fopen(LITRYN_TEST_ROOT "/examples/column-balance.litryn", "rb");
    CHECK(file);
    static char example[65536];
    const size_t length = fread(example, 1, sizeof(example) - 1, file);
    CHECK(!ferror(file) && length < sizeof(example) - 1);
    fclose(file);
    example[length] = 0;
    static char joined[65536], cut[65536];
    static const char heading[] = "turns.\n\n\\heading(level: 2){The fish market}";
    const char *at = strstr(example, heading);
    CHECK(at && strstr(example, "The auction takes"));
    snprintf(joined, sizeof(joined), "%.*sturns.The fish market%s", (int)(at - example), example,
             at + strlen(heading));
    at = strstr(example, "The auction takes");
    snprintf(cut, sizeof(cut), "%.*sThe aution%s", (int)(at - example), example,
             at + strlen("The auction"));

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
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2412, &policy,
                                                      example, length, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        size_t sequence = 1, line = 0;
        /* The two texts' first stops: Backspace changes nothing. */
        for (size_t nth = 0; nth < 2; ++nth)
        {
            litryn_live_edit_target caret;
            CHECK(nth_stop(session, 0, false, nth, &caret, &line));
            bool committed = true;
            CHECK(key_delete(session, caret, false, sequence++, &committed));
            CHECK(!committed && bytes_are(session, example));
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
        }
        /* "The fish market" (logical 1124 of the paginate's text) joins "…turns." before it. */
        {
            litryn_live_edit_target caret;
            CHECK(nth_stop(session, 1124, false, 0, &caret, &line));
            bool committed = false;
            CHECK(key_delete(session, caret, false, sequence++, &committed));
            CHECK(committed && bytes_are(session, joined));
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            size_t logical = 0;
            CHECK(caret_logical(session, &logical) && logical == 1124);
            CHECK(undo_step(session, sequence++, false, &report) && bytes_are(session, example));
        }
        /* "auction" in the frame's text: "In brief" is 0-7, "auc" ends at 66, on its own line. */
        {
            litryn_live_edit_target caret, before;
            size_t first = 0;
            CHECK(nth_stop(session, 66, false, 1, &caret, &line) &&
                  nth_stop(session, 65, false, 1, &before, &first) && first != line);
            /* Backspace as the page sends it: the range to the adjacent stop, the "c". */
            litryn_live_snapshot snap;
            litryn_native_edit_view geometry;
            litryn_native_edit_hit hit;
            CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
                  litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK &&
                  litryn_native_edit_adjacent(snap.interaction, geometry.identity, caret.anchor,
                                              false, &hit) == LITRYN_OK &&
                  hit.outcome == LITRYN_NATIVE_EDIT_CARET && hit.stop.id == before.anchor);
            caret.focus = hit.stop.id;
            litryn_editor_command key = {.sequence = sequence++,
                                         .revision = litryn_editor_session_state(session).revision,
                                         .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                         .target = caret,
                                         .action = LITRYN_LIVE_EDIT_DELETE_BACKWARD};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &key, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(bytes_are(session, cut));
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            litryn_live_edit_target moved;
            CHECK(settled_caret(session, &moved));
            litryn_editor_command c = {.sequence = sequence++,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                       .target = moved,
                                       .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                       .text = "c",
                                       .length = 1};
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(bytes_are(session, example));
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        }
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS Balanced columns: Backspace at a text's first heading changes nothing, at a later "
         "one joins it to the paragraph before, and after a hyphenated break takes the letter "
         "before it, the caret where it was");
    return true;
}

/* Backspace and Delete at every place of texts with an object at an edge (a `\block`'s, an item's,
 * a cell's, a note's, the text's) edit, join or change nothing, equal to a cold open: with nothing
 * beside the object the key changes nothing, as at a letter there. */
static bool deletions_beside_edge_objects(void)
{
#define HEAD \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n\\document(style: basic)\n" \
    "\\paginate(t,width:3in,height:4in,margin:0.5in){"
    static const char *const sources[] = {
        HEAD "\\(a\\) lead.\n\nIt ends \\(b\\)}\n",
        HEAD "\\block(align:end){\\(a\\) Go \\(b\\)}\n\nMid.\n\n\\(c\\)}\n",
        HEAD "\\list{\\item{\\(a\\) one \\(b\\)}\n\\item{\\(c\\)}}\n\nEnd\\footnote{\\(d\\) n "
             "\\(e\\)}}\n",
        HEAD "\\table{\\row{\\(a\\) | b \\(c\\)}\n\\row{\\(d\\) e | f}}\n\n\\quote{\\(g\\)}}\n",
    };
#undef HEAD
    litryn_vector stix;
    CHECK(read_fixture(LITRYN_TEST_ROOT "/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf",
                       &stix));
    const litryn_live_native_policy saved = session_native;
    session_native.math_font = (litryn_font_resource){.bytes = stix.data, .length = stix.length};
    size_t committed = 0, unchanged = 0;
    for (size_t row = 0; row < sizeof(sources) / sizeof(*sources); ++row)
    {
        bool more = true;
        for (size_t i = 0; more; ++i)
        {
            for (size_t forward = 0; more && forward < 2; ++forward)
            {
                case_line = (int)(row * 1000 + 2 * i + forward);
                test_allocator_state memory = {0};
                litryn_live_policy policy = session_policy();
                policy.editable = true;
                litryn_editor_session *session;
                CHECK(litryn_editor_session_create_with_files(
                          test_allocator_make(&memory), 2246, &policy, sources[row],
                          strlen(sources[row]), NULL, 0, NULL, &session) == LITRYN_OK);
                litryn_live_report report;
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY);
                litryn_live_snapshot snap;
                litryn_native_edit_view g;
                litryn_native_edit_stop from;
                CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
                      litryn_native_edit_get(snap.interaction, &g) == LITRYN_OK);
                more = i < 2 * g.count;
                if (more && litryn_native_edit_stop_get(snap.interaction, g.identity, i, &from) ==
                                LITRYN_OK)
                {
                    litryn_native_edit_hit next;
                    CHECK(litryn_native_edit_adjacent(snap.interaction, g.identity, i, forward != 0,
                                                      &next) == LITRYN_OK);
                    const litryn_editor_command c = {
                        .sequence = 1,
                        .revision = snap.revision,
                        .kind = LITRYN_EDITOR_VISUAL_EDIT,
                        .target = {.epoch = snap.epoch,
                                   .generation = snap.generation,
                                   .revision = snap.revision,
                                   .attempt = snap.attempt,
                                   .publication = snap.publication,
                                   .evaluation = g.identity.evaluation,
                                   .resources = g.identity.resources,
                                   .target = from.target,
                                   .anchor = i,
                                   .focus =
                                       next.outcome == LITRYN_NATIVE_EDIT_CARET ? next.stop.id : i},
                        .action = forward ? LITRYN_LIVE_EDIT_DELETE_FORWARD
                                          : LITRYN_LIVE_EDIT_DELETE_BACKWARD};
                    litryn_editor_receipt receipt;
                    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
                    const bool edited = receipt.status == LITRYN_OK && receipt.update.committed;
                    CHECK(edited || bytes_are(session, sources[row]));
                    /* At the text's two ends the key is taken, and changes nothing. */
                    CHECK(next.outcome == LITRYN_NATIVE_EDIT_CARET || receipt.status == LITRYN_OK);
                    ++*(edited ? &committed : &unchanged);
                    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                          report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
                }
                litryn_editor_session_destroy(session);
                CHECK(!memory.live_count);
            }
        }
    }
    session_native = saved;
    litryn_vector_destroy(&stix);
    printf("PASS Backspace and Delete beside objects at a text's edges: %zu edits equal cold, %zu "
           "changed nothing\n",
           committed, unchanged);
    return true;
}

/* The selection the last publication relocates (its "relocation" stop and "relocationFocus", the
 * focus SIZE_MAX for a caret) and whether the view follows it. */
static bool relocated(litryn_editor_session *session, size_t *stop, size_t *focus, bool *reveal)
{
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    litryn_live_snapshot snap;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK);
    test_relocation at;
    CHECK(snapshot_relocation(&snap, &at));
    *stop = at.stop;
    *focus = at.focus;
    *reveal = at.reveal;
    return true;
}

/* Undo and Redo of a command restore the selection current at its step (EDITING "Undo and Redo"):
 * a list's numbering and a paragraph's option set at a caret, a paragraph style applied there, and
 * Strong and a text style applied over a selection. Undo's caret or range is where it was at the
 * edit, Redo's where the edit left it, and the view follows both; with no selection kept, Undo of
 * the list option leaves no caret at all, as the step's restored header holds none. */
static bool undo_restores_selection(void)
{
#define HEAD \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n" \
    "\\style(accent,font-size:14pt)\n\\document(style: basic)\n" \
    "\\paginate(t,width:3in,height:4in,margin:0.5in){Steps:\n\n"
    static const char source[] = HEAD "\\list(kind:numbered){\\item{Read the gauge.}\n"
                                      "\\item{Write the depth down.}}\n\nLast words here.}\n";
#undef HEAD

    /* "Steps:" 0-5; the items' markers take three logical bytes each: "Read the gauge." 9-23,
     * "Write the depth down." 27-47; "Last words here." 48-63. */
    enum
    {
        LIST,
        FIELD,
        PARAGRAPH_STYLE,
        STRONG,
        NAMED
    };

    static const struct
    {
        int kind;
        size_t from, to; /* Logical stops, the from's before side and the to's after side. */
    } rows[] = {{LIST, 37, 37},
                {FIELD, 52, 52},
                {PARAGRAPH_STYLE, 30, 30},
                {STRONG, 53, 57},
                {NAMED, 30, 34}};

    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
    {
        case_line = (int)row;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2240, &policy,
                                                      source, sizeof(source) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        litryn_live_edit_target a, b;
        CHECK(stop_target(session, rows[row].from, false, &a));
        const bool range = rows[row].to != rows[row].from;
        if (range)
        {
            CHECK(stop_target(session, rows[row].to, true, &b));
            a.focus = b.anchor;
        }
        litryn_editor_command c = {.sequence = 1,
                                   .revision = litryn_editor_session_state(session).revision,
                                   .target = a,
                                   .format_visual = true};
        const int kind = rows[row].kind;
        if (kind == LIST || kind == FIELD)
        {
            static const char paint[] = "(r: 200, g: 0, b: 0)";
            c.kind = LITRYN_EDITOR_PARAGRAPH_FIELDS;
            c.furniture_field = LITRYN_LIVE_PARAGRAPH_SET;
            c.frame_fields = kind == LIST ? 4 : 1;
            c.frame_columns = kind == LIST ? 2 : 0;
            c.text = kind == LIST ? "roman" : NULL;
            c.length = kind == LIST ? 5 : 0;
            if (kind == FIELD)
            {
                c.property =
                    (litryn_publishing_property_change){.field = LITRYN_PRESENTATION_COLOR,
                                                        .text = (const unsigned char *)paint,
                                                        .length = sizeof(paint) - 1};
            }
        }
        else if (kind == PARAGRAPH_STYLE || kind == NAMED)
        {
            c.kind = kind == NAMED ? LITRYN_EDITOR_TEXT_STYLE : LITRYN_EDITOR_PARAGRAPH_STYLE;
            c.style = kind == NAMED ? "accent" : "basic";
        }
        else
        {
            c.kind = LITRYN_EDITOR_SET_FORMAT;
            c.wrapper = LITRYN_AUTHORED_WRAPPER_STRONG;
            c.wrapper_state = LITRYN_AUTHORED_EDIT_WRAPPER_ON;
        }
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
        if (receipt.status != LITRYN_OK || !receipt.update.committed)
        {
            fprintf(stderr, "undo restores selection: row %zu refused\n", row);
        }
        CHECK(receipt.status == LITRYN_OK && receipt.update.committed);
        size_t edited_stop, edited_focus;
        bool reveal;
        CHECK(relocated(session, &edited_stop, &edited_focus, &reveal));
        CHECK(undo_step(session, 2, false, &report) && bytes_are(session, source) &&
              equals_cold(session, &report));
        size_t stop, focus;
        CHECK(relocated(session, &stop, &focus, &reveal));
        if (stop != a.anchor || focus != (range ? a.focus : SIZE_MAX) || !reveal)
        {
            fprintf(stderr, "undo restores selection: row %zu at %zu-%zu, was %zu-%zu\n", row, stop,
                    focus, a.anchor, range ? a.focus : SIZE_MAX);
        }
        CHECK(stop == a.anchor && focus == (range ? a.focus : SIZE_MAX) && reveal);
        CHECK(undo_step(session, 3, true, &report) && equals_cold(session, &report));
        CHECK(relocated(session, &stop, &focus, &reveal));
        CHECK(stop == edited_stop && focus == edited_focus && reveal);
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS Undo and Redo of a list's numbering, a paragraph's option and style at a caret, "
         "and Strong and a text style over a selection restore the selection at their step, the "
         "view following it");
    return true;
}

/* The current page's target with `anchor` and `focus`. */
static bool page_target(litryn_editor_session *session, size_t anchor, size_t focus,
                        litryn_live_edit_target *out)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view g;
    litryn_native_edit_stop at;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
          litryn_native_edit_get(snap.interaction, &g) == LITRYN_OK &&
          litryn_native_edit_stop_get(snap.interaction, g.identity, anchor, &at) == LITRYN_OK);
    *out = (litryn_live_edit_target){.epoch = snap.epoch,
                                     .generation = snap.generation,
                                     .revision = snap.revision,
                                     .attempt = snap.attempt,
                                     .publication = snap.publication,
                                     .evaluation = g.identity.evaluation,
                                     .resources = g.identity.resources,
                                     .target = at.target,
                                     .anchor = anchor,
                                     .focus = focus};
    return true;
}

/* A tab that ends its line, its paragraph's last or a forced break's: the text before it, in a
 * block of its options or on its own, `end` the place behind it, how many half inches from the
 * line's start edge that place stands (zero: not told), and what of a letter typed there stands at
 * it then: its start, its middle or its end, or the line moves. */
typedef struct ending_tab
{
    const char *options, *text;
    size_t end;
    litryn_i64 halves;

    enum
    {
        LETTER_STARTS,
        LETTER_IN_THE_MIDDLE,
        LETTER_ENDS,
        LINE_MOVES
    } typed;

    bool rtl, wraps;
} ending_tab;

/* The place behind such a tab stands at its stop, or at the line's end before that, though the tab
 * takes no room in its line (LANGUAGE "Tabs", EDITING "Keyboard navigation"): End gives it, a point
 * beside it too and one beside the text the place before the tab, an arrow goes from the one to the
 * other and back, and the letter typed there comes where the caret stood. Where a soft wrap
 * ends the line it stands at the text's end, as the space a soft wrap hangs does. */
static bool tab_line_end(void)
{
    static const ending_tab rows[] = {
        {NULL, "Due\\tab", 4, 0, LETTER_STARTS, false, false},
        {"tab-size:0.5in", "Due\\tab", 4, 1, LETTER_STARTS, false, false},
        {"tab-size:0.5in", "\\tab", 1, 1, LETTER_STARTS, false, false},
        {"tab-size:0.5in", "Due\\tab\\newline Friday", 4, 1, LETTER_STARTS, false, false},
        {"tab-stops:[1in]", "Due\\tab", 4, 2, LETTER_STARTS, false, false},
        {"tab-stops:[(at:2in,align:center)]", "Due\\tab", 4, 4, LETTER_IN_THE_MIDDLE, false, false},
        {"tab-stops:[(at:end,align:end)]", "Due\\tab", 4, 8, LETTER_ENDS, false, false},
        {"tab-stops:[9in]", "Due\\tab", 4, 8, LINE_MOVES, false, false},
        {"align:end", "Due\\tab", 4, 8, LINE_MOVES, false, false},
        {"tab-size:0.5in,direction:rtl", "\xd7\x90\xd7\x91\\tab", 5, 1, LETTER_STARTS, true, false},
        /* The number fits a line of its own only: the text wraps behind the tab. */
        {NULL, "Due\\tab()0123456789012345678901234567890123456789012345", 4, 0, LINE_MOVES, false,
         true},
    };
    for (size_t i = 0; i < sizeof(rows) / sizeof(*rows); ++i)
    {
        case_line = (int)i;
        const ending_tab *row = &rows[i];
        char source[512];
        const int length =
            snprintf(source, sizeof(source),
                     "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
                     "\\document(style: basic)\n\\paginate(t,width:4.5in,height:4in,"
                     "margin:0.25in){%s%s%s%s%s\n\nFriday}\n",
                     row->options ? "\\block(" : "", row->options ? row->options : "",
                     row->options ? "){" : "", row->text, row->options ? "}" : "");
        CHECK(length > 0 && (size_t)length < sizeof(source));
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2242, &policy,
                                                      source, (size_t)length, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        litryn_live_snapshot snap;
        litryn_native_edit_view g;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY &&
              litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
              litryn_native_edit_get(snap.interaction, &g) == LITRYN_OK);
        const litryn_native_edit *v = snap.interaction;
        litryn_native_edit_stop end, before, next;
        litryn_native_edit_hit h;
        const litryn_native_edit_direction back =
            row->rtl ? LITRYN_NATIVE_EDIT_RIGHT : LITRYN_NATIVE_EDIT_LEFT;
        const litryn_native_edit_direction on =
            row->rtl ? LITRYN_NATIVE_EDIT_LEFT : LITRYN_NATIVE_EDIT_RIGHT;
        CHECK(line_edge(&snap, 0, true, &end) && line_edge(&snap, 1, false, &next));
        CHECK(end.logical == row->end && end.after && end.line == 0);
        const litryn_i64 half = LITRYN_LAYOUT_ONE_INCH / 2;
        const litryn_i64 edge = half / 2 + (row->rtl ? 8 * half : 0);
        CHECK(litryn_native_edit_move(v, g.identity, end.id, back, 0, &h) == LITRYN_OK &&
              h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.logical == row->end - 1);
        before = h.stop;
        if (row->wraps
                ? end.x != before.x
                : row->halves && end.x != edge + (row->rtl ? -row->halves : row->halves) * half)
        {
            fprintf(stderr, "%s: behind the tab at %lld, before it at %lld, not %lld half inches\n",
                    row->text, (long long)end.x, (long long)before.x, (long long)row->halves);
            return false;
        }
        CHECK(litryn_native_edit_move(v, g.identity, before.id, on, 0, &h) == LITRYN_OK &&
              h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.logical == row->end &&
              h.stop.line == (row->wraps ? 1 : 0));
        /* A right-to-left line's left end leads nowhere: lines follow one another to the right. */
        CHECK(row->rtl || (litryn_native_edit_move(v, g.identity, end.id, on, 0, &h) == LITRYN_OK &&
                           h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.line == 1 &&
                           h.stop.logical == (row->wraps ? row->end + 1 : next.logical)));
        if (end.x != before.x)
        {
            const litryn_i64 step = row->rtl ? -1 : 1;
            const litryn_i64 middle = end.top + (end.bottom - end.top) / 2;
            CHECK(litryn_native_edit_prepare((litryn_native_edit *)v, true, true) == LITRYN_OK);
            CHECK(litryn_native_edit_frame_point(v, g.identity, end.target, SIZE_MAX, end.page,
                                                 end.x - step, middle, &h) == LITRYN_OK &&
                  h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.id == end.id);
            CHECK(litryn_native_edit_frame_point(v, g.identity, end.target, SIZE_MAX, end.page,
                                                 before.x + step, middle, &h) == LITRYN_OK &&
                  h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.logical == row->end - 1);
        }
        else
        {
            CHECK(row->end == 1 ||
                  (litryn_native_edit_past_line_end(v, g.identity, before.id, &h) == LITRYN_OK &&
                   h.stop.id == end.id));
        }
        if (row->typed != LINE_MOVES)
        {
            litryn_live_edit_target at;
            CHECK(page_target(session, end.id, end.id, &at));
            const char *letter = row->rtl ? "\xd7\x90" : "n";
            const litryn_editor_command c = {.sequence = 1,
                                             .revision = snap.revision,
                                             .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                             .target = at,
                                             .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                             .text = letter,
                                             .length = strlen(letter)};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report) &&
                  litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
                  litryn_native_edit_get(snap.interaction, &g) == LITRYN_OK);
            litryn_native_edit_stop sides[2];
            for (size_t side = 0; side < 2; ++side)
            {
                const size_t stop = stop_at(&snap, 0, row->end + side * strlen(letter), side != 0);
                CHECK(stop != SIZE_MAX &&
                      litryn_native_edit_stop_get(snap.interaction, g.identity, stop,
                                                  &sides[side]) == LITRYN_OK);
            }
            const litryn_i64 came = row->typed == LETTER_STARTS ? sides[0].x
                                    : row->typed == LETTER_ENDS ? sides[1].x
                                                                : (sides[0].x + sides[1].x) / 2;
            if (came - end.x > 1 || end.x - came > 1)
            {
                fprintf(stderr, "%s: the caret stood at %lld, the letter came at %lld\n", row->text,
                        (long long)end.x, (long long)came);
                return false;
            }
        }
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS the place behind a tab that ends its line is at its stop, where the letter typed "
         "comes");
    return true;
}

/* A selection typed over, deleted or pasted over comes back with Undo as it was, its moving end
 * too, within a line, over lines and over paragraphs; a run of typing and one of a held Backspace,
 * each undone as one step, return the caret to where the run began and, redone, to its end. */
static bool undo_returns_selections_and_runs(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n\\document(style: basic)\n"
        "\\paginate(t,width:2in,height:6in,margin:0.2in){The harbour \\strong{wakes before} the "
        "town does, and the first boats leave.\n\nOn the quay the \\emph{ice plant} hums.}\n";
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2245, &policy,
                                                  source, sizeof(source) - 1, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    static const size_t ranges[][2] = {{4, 11}, {8, 20}, {12, 24}, {2, 60}, {30, 75}, {0, 95}};
    static const char *const texts[] = {"x", "", "one two"};
    size_t sequence = 1, ranged = 0;
    for (size_t i = 0; i < 6 * sizeof(ranges) / sizeof(*ranges); ++i)
    {
        case_line = (int)i;
        const size_t *range = ranges[i / 6];
        const char *text = texts[i % 6 / 2];
        litryn_live_edit_target from, to, whole;
        CHECK(stop_target(session, range[0], false, &from) &&
              stop_target(session, range[1], true, &to));
        CHECK(i % 2 ? page_target(session, to.anchor, from.anchor, &whole)
                    : page_target(session, from.anchor, to.anchor, &whole));
        const litryn_editor_command c = {.sequence = sequence++,
                                         .revision = litryn_editor_session_state(session).revision,
                                         .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                         .target = whole,
                                         .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                         .text = text,
                                         .length = strlen(text)};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
        CHECK(receipt.status == LITRYN_OK && receipt.update.committed);
        size_t edited, focus, stop;
        bool reveal;
        CHECK(relocated(session, &edited, &focus, &reveal) && edited != SIZE_MAX);
        CHECK(undo_once(session, &sequence) && bytes_are(session, source));
        CHECK(relocated(session, &stop, &focus, &reveal));
        if (stop != whole.anchor || focus != whole.focus)
        {
            fprintf(stderr, "range %zu-%zu %s: Undo selects %zu-%zu\n", whole.anchor, whole.focus,
                    i % 2 ? "backward" : "forward", stop, focus);
        }
        CHECK(stop == whole.anchor && focus == whole.focus && reveal);
        ++ranged;
    }
    /* The source pane's: "wakes" selected backward typed over, its caret after; a run typed there
     * as two edits; and "before" made strong, the pane's selection restored. */
    const size_t wakes = (size_t)(strstr(source, "wakes") - source);
    for (size_t i = 0; i < 3; ++i)
    {
        case_line = 50 + (int)i;
        size_t anchor = i == 1 ? wakes : wakes + 5, head = wakes, after = wakes;
        for (size_t k = 0; k < (i == 1 ? 2u : 1u); ++k)
        {
            const litryn_editor_source_change change = {head + k, anchor + k, &"ab"[k], 1};
            litryn_editor_command c = {
                .sequence = sequence++,
                .revision = litryn_editor_session_state(session).revision,
                .kind = LITRYN_EDITOR_SOURCE_EDIT,
                .typing = 31 + i,
                .changes = &change,
                .count = 1,
                .source_places = true,
                .places = {{anchor + k, head + k}, {head + k + 1, head + k + 1}}};
            after = head + k + 1;
            if (i == 2)
            {
                c = (litryn_editor_command){.sequence = c.sequence,
                                            .revision = c.revision,
                                            .kind = LITRYN_EDITOR_SET_FORMAT,
                                            .from = wakes,
                                            .to = wakes + 5,
                                            .wrapper = LITRYN_AUTHORED_WRAPPER_EMPHASIS,
                                            .wrapper_state = LITRYN_AUTHORED_EDIT_WRAPPER_ON};
            }
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
        }
        if (i == 2)
        {
            anchor = wakes;
            head = wakes + 5;
        }
        for (size_t step = 0; step < 3; ++step)
        {
            const litryn_editor_command c = {
                .sequence = sequence++,
                .revision = litryn_editor_session_state(session).revision,
                .kind = step == 1 ? LITRYN_EDITOR_REDO : LITRYN_EDITOR_UNDO};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.has_selection);
            size_t stop;
            if (step != 1)
            {
                CHECK(receipt.selection_from == anchor && receipt.selection_to == head);
                CHECK(bytes_are(session, source) && relocated_stop(session, &stop) &&
                      stop != SIZE_MAX);
            }
            else if (i != 2)
            {
                CHECK(receipt.selection_from == after && receipt.selection_to == after);
            }
        }
    }
    /* "abc" typed after "harbour" as one run, then three letters before "town" taken. */
    for (size_t run = 0; run < 2; ++run)
    {
        case_line = 100 + (int)run;
        litryn_live_edit_target at;
        CHECK(stop_target(session, run ? 32 : 11, true, &at));
        const size_t began = at.anchor;
        size_t stop = began, focus = SIZE_MAX;
        for (size_t k = 0; k < 3; ++k)
        {
            size_t reached = stop;
            if (run)
            {
                litryn_live_snapshot snap;
                litryn_native_edit_view g;
                litryn_native_edit_hit next;
                CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
                      litryn_native_edit_get(snap.interaction, &g) == LITRYN_OK &&
                      litryn_native_edit_adjacent(snap.interaction, g.identity, stop, false,
                                                  &next) == LITRYN_OK &&
                      next.outcome == LITRYN_NATIVE_EDIT_CARET);
                reached = next.stop.id;
            }
            CHECK(page_target(session, stop, reached, &at));
            const litryn_editor_command c = {
                .sequence = sequence++,
                .revision = litryn_editor_session_state(session).revision,
                .kind = LITRYN_EDITOR_VISUAL_EDIT,
                .typing = 41 + run,
                .target = at,
                .action = run ? LITRYN_LIVE_EDIT_DELETE_BACKWARD : LITRYN_LIVE_EDIT_REPLACE_RANGE,
                .text = run ? NULL : &"abc"[k],
                .length = run ? 0 : 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(relocated_stop(session, &stop) && stop != SIZE_MAX);
        }
        const size_t ended = stop;
        bool reveal;
        CHECK(undo_once(session, &sequence) && bytes_are(session, source));
        CHECK(relocated(session, &stop, &focus, &reveal) && stop == began && focus == SIZE_MAX);
        CHECK(undo_step(session, sequence++, true, &report));
        CHECK(relocated(session, &stop, &focus, &reveal) && stop == ended && focus == SIZE_MAX);
        CHECK(undo_once(session, &sequence) && bytes_are(session, source));
        CHECK(relocated_stop(session, &stop) && stop == began);
    }
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    printf(
        "PASS Undo selects %zu ranges again as they were, either way round, and a typing run and "
        "a held Backspace go back to where they began\n",
        ranged);
    return true;
}

/* One edit at `at`, or with none Undo or Redo, no page shown after it. */
static bool unshown(litryn_editor_session *session, size_t *sequence,
                    const litryn_live_edit_target *at, litryn_live_edit_action action,
                    const char *text, bool redo)
{
    const litryn_editor_command c = {.sequence = (*sequence)++,
                                     .revision = litryn_editor_session_state(session).revision,
                                     .kind = at     ? LITRYN_EDITOR_VISUAL_EDIT
                                             : redo ? LITRYN_EDITOR_REDO
                                                    : LITRYN_EDITOR_UNDO,
                                     .target = at ? *at : (litryn_live_edit_target){0},
                                     .action = action,
                                     .text = text,
                                     .length = strlen(text)};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    return true;
}

/* The stop of logical place `at` in the header of the second page: the topmost there. */
static bool second_header_stop(litryn_editor_session *session, size_t at,
                               litryn_live_edit_target *out)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view g;
    litryn_native_edit_stop stop, best = {0};
    bool found = false;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
          litryn_native_edit_get(snap.interaction, &g) == LITRYN_OK);
    for (size_t i = 0; i < g.count * 2; ++i)
    {
        if (litryn_native_edit_stop_get(snap.interaction, g.identity, i, &stop) == LITRYN_OK &&
            stop.page == 1 && stop.logical == at && (!found || stop.top < best.top))
        {
            best = stop;
            found = true;
        }
    }
    CHECK(found && page_target(session, best.id, best.id, out));
    return true;
}

/* Undo, or Redo, of an edit no page showed leaves a text as it stands on the page, which keeps it:
 * the caret or selection comes back there all the same, where the next letter goes. In a text of
 * its own, a note, a frame, a story and a header on its second page; beside a text of the same
 * words, which takes no caret; and in a text that an edit before it has moved. */
static bool undo_before_a_page_shows(void)
{
#define HEAD "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n\\document(style: basic)\n"
#define PAGINATE "\\paginate(t,width:3in,height:4in,margin:0.5in)"
#define NEW_PAGE "\\style(new-page, break-before: page)\n"
#define TWO_PAGES "\\paginate(t){Four^.\n\n\\heading(two, style: new-page){Five}\n\nSix.}\n"
#define FRAME(id, y, text) "\\frame(" id ",x:0.5in,y:" y ",width:3in,height:1in){" text "}\n"

    static const struct
    {
        /* The selection between `<` and `>`, a letter typed and shown before at `^`. */
        const char *source;
        bool header; /* Made on its second page. */
    } rows[] = {
        {HEAD PAGINATE "{One <two> three.\n\nFour.}\n", false},
        {HEAD PAGINATE "{One^.\n\nTwo\\footnote{Three <four> five.} six.}\n", false},
        {HEAD "\\page(p,width:4in,height:4in){\n" FRAME("a", "0.5in", "One^ two three.")
             FRAME("b", "2in", "One <two> three.") "}\n",
         false},
        {HEAD "\\page(p,width:4in,height:4in){\n" FRAME("a", "0.5in", "One <two> three.")
             FRAME("b", "2in", "One^ two three.") "}\n",
         false},
        {HEAD PAGINATE "{One^ two three.}\n\\page(p,width:4in,height:4in){\n\\frame(a,x:0.5in,"
                       "y:0.5in,width:3in,height:3in)\n}\n\\story(s,through:[a]){One <two> "
                       "three.}\n",
         false},
        {NEW_PAGE "\\document(header: {One <two> three.})\n" TWO_PAGES, true},
        {NEW_PAGE "\\document(header: {<One two three.>})\n" TWO_PAGES, true},
    };

#undef HEAD
#undef PAGINATE
#undef NEW_PAGE
#undef TWO_PAGES
#undef FRAME

    static const struct
    {
        litryn_live_edit_action action;
        const char *text;
        bool range, backward;
    } edits[] = {{LITRYN_LIVE_EDIT_REPLACE_RANGE, "x", false, false},
                 {LITRYN_LIVE_EDIT_PARAGRAPH_BREAK, "", false, false},
                 {LITRYN_LIVE_EDIT_REPLACE_RANGE, "", true, false},
                 {LITRYN_LIVE_EDIT_REPLACE_RANGE, "x", true, true}};

    enum
    {
        ROWS = sizeof(rows) / sizeof(*rows),
        EDITS = sizeof(edits) / sizeof(*edits)
    };

    bool passed = true;
    for (size_t k = 0; k < 2 * ROWS * EDITS; ++k)
    {
        case_line = (int)k;
        const size_t row = k / 2 / EDITS, e = k / 2 % EDITS;
        char source[512];
        size_t length = 0, from = 0, to = 0, before = SIZE_MAX;
        for (const char *c = rows[row].source; *c; ++c)
        {
            if (*c == '<' || *c == '>' || *c == '^')
            {
                *(*c == '<' ? &from : *c == '>' ? &to : &before) = length;
                continue;
            }
            source[length++] = *c;
        }
        test_allocator_state memory = {0};
        litryn_live_native_policy worker = worker_policy(k % 2 != 0);
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        policy.native = &worker;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2246, &policy,
                                                      source, length, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_edit_target at, focus;
        size_t sequence = 1;
        if (before != SIZE_MAX)
        {
            CHECK(ready(session) && byte_stop(session, before, &at) &&
                  unshown(session, &sequence, &at, LITRYN_LIVE_EDIT_REPLACE_RANGE, "w", false));
            from += before < from;
            to += before < from;
        }
        CHECK(ready(session));
        size_t bytes;
        const unsigned char *const shown = litryn_editor_session_bytes(session, &bytes);
        char was[512];
        CHECK(bytes < sizeof(was) - 1);
        memcpy(was, shown, bytes);
        was[bytes] = 0;
        if (rows[row].header)
        {
            const size_t text = (size_t)(strstr(was, "header: {") - was) + 9;
            CHECK(second_header_stop(session, from - text, &at) &&
                  second_header_stop(session, to - text, &focus));
        }
        else
        {
            CHECK(byte_stop(session, from, &at) && byte_stop(session, to, &focus));
        }
        const size_t anchor = edits[e].backward ? focus.anchor : at.anchor;
        const size_t end = !edits[e].range     ? SIZE_MAX
                           : edits[e].backward ? at.anchor
                                               : focus.anchor;
        /* The first round shows every step, the second none but the last. */
        size_t stop, moved, left = SIZE_MAX;
        bool reveal, ok = true;
        for (size_t round = 0; ok && round < 2; ++round)
        {
            CHECK(page_target(session, anchor, end == SIZE_MAX ? anchor : end, &at) &&
                  unshown(session, &sequence, &at, edits[e].action, edits[e].text, false));
            if (!round)
            {
                CHECK(relocated(session, &left, &moved, &reveal) && left != SIZE_MAX);
            }
            CHECK(unshown(session, &sequence, NULL, 0, "", false) && bytes_are(session, was));
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  equals_cold(session, &report));
            CHECK(relocated(session, &stop, &moved, &reveal));
            ok = stop == anchor && moved == end && reveal;
        }
        /* Redo with its edit shown, then Undo and Redo of it at once. */
        CHECK(unshown(session, &sequence, NULL, 0, "", true));
        CHECK(relocated(session, &stop, &moved, &reveal));
        ok = ok && stop == left;
        CHECK(unshown(session, &sequence, NULL, 0, "", false) &&
              unshown(session, &sequence, NULL, 0, "", true));
        CHECK(relocated(session, &stop, &moved, &reveal));
        ok = ok && stop == left && moved == SIZE_MAX && reveal;
        /* And Redo and Undo at once, where the next letter goes. */
        CHECK(unshown(session, &sequence, NULL, 0, "", false) && ready(session) &&
              unshown(session, &sequence, NULL, 0, "", true) &&
              unshown(session, &sequence, NULL, 0, "", false));
        CHECK(relocated(session, &stop, &moved, &reveal));
        ok = ok && stop == anchor && moved == end && reveal;
        if (ok)
        {
            char after[512];
            snprintf(after, sizeof(after), "%.*sz%s", (int)from, was,
                     was + (edits[e].range ? to : from));
            CHECK(page_target(session, stop, end == SIZE_MAX ? stop : moved, &at) &&
                  unshown(session, &sequence, &at, LITRYN_LIVE_EDIT_REPLACE_RANGE, "z", false));
            CHECK(bytes_are(session, after));
        }
        else
        {
            fprintf(stderr, "undo before a page shows: text %zu, edit %zu: caret %zu-%zu\n", row, e,
                    stop, moved);
            passed = false;
        }
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    CHECK(passed);
    puts("PASS a letter, Enter, a deleted selection and one typed over, undone and redone before a "
         "page shows them, leave the caret or selection where it was, in a text, a note, a frame, "
         "a story and a header's second copy, beside other texts and moved by them");
    return true;
}

/* The publication session's cases (ctest's litryn.publication_session.<subject>.K), in order:
 * editing composed with the native publication stack, each against a cold open. */
/* Delete and Backspace beside an object anchored off its line written before text (`anchor:
 * free`): it stands apart, the text after it a paragraph of its own (LANGUAGE "Anchored objects"),
 * so an empty paragraph beside that text goes as beside any other, and two paragraphs join keeping
 * the object, never taking it. A join from an object in its line takes the whole blank line. */
static bool deletions_beside_objects_apart(void)
{
#define FREE "\\ellipse(anchor: free, x: 117pt, y: 54pt, width: 118.125pt, height: 118.125pt)"

    static const struct
    {
        const char *source;
        size_t line, logical;
        bool after, backward;
        const char *expected;
    } cases[] = {
        /* After the text, and on the empty paragraph after it, either key. */
        {"\\paginate(text){" FREE "test\n\n\\blankline\n\ntest\n\ntest}", 1, 4, true, false,
         "\\paginate(text){" FREE "test\n\ntest\n\ntest}"},
        {"\\paginate(text){" FREE "test\n\n\\blankline\n\ntest\n\ntest}", 2, 4, false, false,
         "\\paginate(text){" FREE "test\n\ntest\n\ntest}"},
        {"\\paginate(text){" FREE "test\n\n\\blankline\n\ntest\n\ntest}", 2, 4, false, true,
         "\\paginate(text){" FREE "test\n\ntest\n\ntest}"},
        /* The empty paragraph last in the text. */
        {"\\paginate(text){" FREE "B\n\n\\blankline}", 1, 1, true, false,
         "\\paginate(text){" FREE "B}"},
        {"\\paginate(text){" FREE "B\n\n\\blankline}", 2, 1, false, true,
         "\\paginate(text){" FREE "B}"},
        /* A paragraph before it joins the text after it; the object stays. */
        {"\\paginate(text){A\n\n" FREE "B\n\nC}", 0, 1, true, false,
         "\\paginate(text){A" FREE "B\n\nC}"},
        {"\\paginate(text){A\n\n" FREE "B\n\nC}", 2, 1, false, true,
         "\\paginate(text){A" FREE "B\n\nC}"},
        /* Delete after an object in its line ending its paragraph takes the whole blank line
         * after it, as Backspace before the next paragraph's text would. */
        {"\\paginate(text){A\n\n\\rectangle(width: 9pt, height: 9pt)\n\nB}", 1, 4, true, false,
         "\\paginate(text){A\n\n\\rectangle(width: 9pt, height: 9pt)B}"},
    };

#undef FREE
    for (size_t k = 0; k < sizeof(cases) / sizeof(*cases); ++k)
    {
        case_line = (int)k;
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2245, &policy,
                                                      cases[k].source, strlen(cases[k].source),
                                                      NULL, 0, NULL, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        litryn_live_snapshot snap;
        litryn_native_edit_view geometry;
        litryn_native_edit_stop at;
        CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
              litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
        const size_t caret = stop_at(&snap, cases[k].line, cases[k].logical, cases[k].after);
        CHECK(caret != SIZE_MAX && litryn_native_edit_stop_get(snap.interaction, geometry.identity,
                                                               caret, &at) == LITRYN_OK);
        const litryn_editor_command c = {.sequence = 1,
                                         .revision = litryn_editor_session_state(session).revision,
                                         .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                         .target = {.epoch = snap.epoch,
                                                    .generation = snap.generation,
                                                    .revision = snap.revision,
                                                    .attempt = snap.attempt,
                                                    .publication = snap.publication,
                                                    .evaluation = geometry.identity.evaluation,
                                                    .resources = geometry.identity.resources,
                                                    .target = at.target,
                                                    .anchor = caret,
                                                    .focus = caret},
                                         .action = cases[k].backward
                                                       ? LITRYN_LIVE_EDIT_DELETE_BACKWARD
                                                       : LITRYN_LIVE_EDIT_DELETE_FORWARD};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        size_t length = 0;
        const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
        if (length != strlen(cases[k].expected) || memcmp(bytes, cases[k].expected, length))
        {
            fprintf(stderr, "case %zu: %.*s\n", k, (int)length, (const char *)bytes);
            CHECK(false);
        }
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS Delete and Backspace beside an object anchored off its line take the empty "
         "paragraph beside and join paragraphs, keeping the object; a join from an object in its "
         "line takes the whole blank line");
    return true;
}

static bool publication_cases(case_selection *selection)
{
    bool passed = true;
    SESSION_CASE(empty_story_paragraph_style());
    SESSION_CASE(empty_line_caret_alignment());
    SESSION_CASE(empty_paragraph_stops());
    SESSION_CASE(tab_stops_editing());
    SESSION_CASE(hyphen_typing());
    SESSION_CASE(discretionary_hyphen_editing());
    SESSION_CASE(drop_cap_editing());
    SESSION_CASE(indent_editing());
    SESSION_CASE(first_line_editing());
    SESSION_CASE(first_line_hyphenation());
    SESSION_CASE(hyphenation_editing());
    SESSION_CASE(center_justify_editing());
    SESSION_CASE(direction_editing());
    SESSION_CASE(paragraph_fields_editing());
    SESSION_CASE(elements_aligned());
    SESSION_CASE(composer_editing());
    SESSION_CASE(nested_composition_editing());
    SESSION_CASE(story_composition_editing());
    SESSION_CASE(lua_block_composition_editing());
    SESSION_CASE(lua_styled_block_composition_editing());
    SESSION_CASE(lua_block_nested_scope_editing());
    SESSION_CASE(keeps_editing());
    SESSION_CASE(relative_lengths_editing());
    SESSION_CASE(added_indents_editing());
    SESSION_CASE(text_leading_editing());
    SESSION_CASE(kerned_ragged_editing());
    SESSION_CASE(crossing_paragraph_editing());
    SESSION_CASE(first_uses_editing());
    SESSION_CASE(first_line_spans_and_cells());
    SESSION_CASE(zero_width_space_editing());
    SESSION_CASE(line_opening_stops());
    passed = passed && undo_caret_cases(selection);
    SESSION_CASE(deletions_beside_edge_objects());
    SESSION_CASE(deletions_beside_objects_apart());
    SESSION_CASE(wrapped_line_end());
    SESSION_CASE(tab_line_end());
    SESSION_CASE(vertical_moves());
    SESSION_CASE(wrapped_line_ends_in_the_page());
    SESSION_CASE(delete_held_at_line_ends());
    SESSION_CASE(column_balance_backspace());
    SESSION_CASE(backspace_keeps_held_calls());
    SESSION_CASE(undo_restores_selection());
    SESSION_CASE(undo_returns_selections_and_runs());
    SESSION_CASE(undo_before_a_page_shows());
    return passed;
}

#undef SESSION_CASE

int main(int argc, char **argv)
{
    test_allocator_state fonts = {0};
    if (!session_fonts(&fonts))
        return 1;
    if (argc == 2 && !strcmp(argv[1], "--vertical-moves"))
    {
        const bool passed = vertical_moves();
        litryn_font_opentype_destroy(session_native.fonts);
        return passed ? 0 : 1;
    }
    if (argc == 2 && !strcmp(argv[1], "--edge-objects"))
    {
        const bool passed = deletions_beside_edge_objects();
        litryn_font_opentype_destroy(session_native.fonts);
        return passed ? 0 : 1;
    }
    if (argc == 2 && !strcmp(argv[1], "--undo-caret"))
    {
        case_selection selection = {0};
        const bool passed = undo_caret_cases(&selection);
        litryn_font_opentype_destroy(session_native.fonts);
        return passed ? 0 : 1;
    }
    if (argc == 2 && !strcmp(argv[1], "--undo-selection"))
    {
        const bool passed = undo_restores_selection() && undo_returns_selections_and_runs() &&
                            undo_before_a_page_shows();
        litryn_font_opentype_destroy(session_native.fonts);
        return passed ? 0 : 1;
    }
    if (argc == 2 && !strcmp(argv[1], "--elements-aligned"))
    {
        const bool passed = elements_aligned();
        litryn_font_opentype_destroy(session_native.fonts);
        return passed ? 0 : 1;
    }
    if (argc == 2 && !strcmp(argv[1], "--paragraph-fields"))
    {
        const bool passed = paragraph_fields_editing();
        litryn_font_opentype_destroy(session_native.fonts);
        return passed ? 0 : 1;
    }
    return run_case_lists(argc, argv, NULL, publication_cases, &fonts);
}
