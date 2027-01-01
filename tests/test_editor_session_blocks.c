/* Blocks, lists, quotes and notes: text in blocks and paragraphs, verbatim, spaces and lanes. */
#include "test_editor_session.h"

typedef struct block_edit
{
    const char *anchor;
    size_t skip, remove;
    const char *text;
} block_edit;

static bool block_edits_equal_cold(const char *original, const block_edit *edits, size_t count)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_policy policy = session_policy();
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1, &policy,
                                                  original, strlen(original), NULL, 0, NULL,
                                                  &s) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    CHECK(equals_cold(s, &report) && equals_reference(s, &report));
    litryn_u64 sequence = 0;
    for (size_t i = 0; i < count; ++i)
    {
        size_t length = 0;
        const char *bytes = (const char *)litryn_editor_session_bytes(s, &length);
        const char *at = strstr(bytes, edits[i].anchor);
        CHECK(at && (size_t)(at - bytes) + edits[i].skip + edits[i].remove <= length);
        const size_t from = (size_t)(at - bytes) + edits[i].skip;
        const litryn_editor_source_change change = {from, from + edits[i].remove, edits[i].text,
                                                    strlen(edits[i].text)};
        const litryn_editor_command c = {.sequence = ++sequence,
                                         .revision = litryn_editor_session_state(s).revision,
                                         .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                         .changes = &change,
                                         .count = 1};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        CHECK(equals_cold(s, &report) && equals_reference(s, &report));
    }
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_editor_command undo = {.sequence = ++sequence,
                                            .revision = litryn_editor_session_state(s).revision,
                                            .kind = LITRYN_EDITOR_UNDO};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(s, &undo, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
    }
    CHECK(bytes_are(s, original));
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    CHECK(equals_cold(s, &report) && equals_reference(s, &report));
    litryn_editor_session_destroy(s);
    CHECK(memory.live_count == 0);
    return true;
}

static bool block_content_equal_cold(bool reuse)
{
    session_native.reuse_plans = reuse;
    session_native.verify_pages = reuse;
    static const block_edit capped[] = {
        {"\\block(initial){", 16, 0, "W"},               /* A new first letter is the cap. */
        {"; the present", 0, 39, ""},                    /* The note shorter than its cap. */
        {"The mill", 9, 0, "at the head of the creek "}, /* Its mark's line moves. */
        {"lowest", 0, 0, "very "},                       /* The carried note's lines. */
        /* The footnote area's space and rule, the text owner's then the document's. */
        {"\\paginate(s", 11, 0, ", footnote-space: 20pt"},
        {"\\paginate(s", 11, 0, ", footnote-rule: (length: column, gap: 6pt)"},
        {"margin: 12mm", 12, 0, ", footnote-rule: none, footnote-space: 2pt"},
    };
    static const char notes[] =
        "\\document(size: a6, margin: 12mm)\n"
        "\\style(initial, drop-cap: 2)\n\\style(deep, drop-cap: 3)\n"
        "\\paginate(s){\nThe mill ground corn\\footnote{\\block(initial){Wheat came by sea; the "
        "present building dates from 1793.}} for three centuries with no other power than the "
        "sea. Twice a day the flood filled the pond behind its dam, and on the ebb the miller "
        "opened the sluice and let the water turn the wheel. A tide mill works only when the tide "
        "allows. The miller's day followed the moon, and the hours of grinding moved forward by "
        "most of an hour each day so that in a fortnight the work went round the clock. The pond "
        "covered nine acres at high water.\\footnote{\\block(deep){The wheel is undershot: the "
        "water strikes its lowest blades, and the stones turn for as long as the pond takes to "
        "empty, which in neap tides is little more than an hour.}} Its dam carried the road "
        "across the creek.\n}\n";
    static const block_edit laned[] = {
        {"water turn", 0, 0, "salt "},    /* Its lanes' lines. */
        {"[30mm", 1, 4, "45mm"},          /* Its cell narrower, its lanes too. */
        {"split: 2", 7, 1, "3"},          /* Three lanes. */
        {", cell-inset: 2mm", 0, 17, ""}, /* Its lanes stand wider, from the cell's edge. */
        {"{Wheel |", 1, 0, "Great wheel of oak "}, /* A taller first cell than the band. */
        {"Before", 0, 0, "Long before the mill was built, the creek was forded at low water. "},
    };
    static const char lanes[] =
        "\\document(size: a6, margin: 12mm)\n"
        "\\style(two, split: 2, split-gutter: 3mm)\n"
        "\\paginate(s){\nBefore the table.\n\n"
        "\\table(column-widths: [30mm, 1fr], cell-inset: 2mm){\n"
        "\\row{Tides | \\cell{\\block(two){The flood fills the pond twice a day, and on the "
        "ebb the miller lets the water turn the wheel.}}}\n"
        "\\row{Wheel | \\cell{\\block(two){Undershot: the water strikes its lowest blades, and "
        "the stones turn for as long as the pond takes to empty.}}}\n"
        "\\row{Pond | \\cell{\\block(two){Nine acres at high water, little more than an hour's "
        "grinding at neaps.}}}\n"
        "\\row{Dam | \\cell{\\block(two){It carried the road across the creek, and the "
        "carts that brought the grain came over it at low water.}}}\n"
        "}\n\nAfter the table.\n}\n";
#define LONG_FORD \
    "Long before the mill was built, the creek was forded at low water by the carts o" \
    "f the farms on either side, and the ford is still marked on the old maps of the " \
    "parish, below the place where the dam now stands; the stones of its causeway can" \
    " be seen at the lowest tides, and the children of the village dig for the coins " \
    "the carters dropped there. "
    static const block_edit noted[] = {
        {"Before the notes", 0, 0, LONG_FORD LONG_FORD LONG_FORD}, /* Its lanes carried whole. */
        {"Flood:", 5, 0, " tide"},                                 /* Its lanes' lines. */
        {"split: 2", 7, 1, "3"},                                   /* Three lanes. */
        {"The mill", 9, 0, "at the head of the creek "},           /* Its mark's line moves. */
        {"Spring:", 0, 0,
         "At spring tides the pond fills to the brim and the miller grinds for "
         "four hours or more, and at neaps for barely one. "}, /* A deeper band. */
        {"Ebb:", 0, 21, ""},                                   /* Shorter again. */
    };
    static const char laned_notes[] =
        "\\document(size: a6, margin: 12mm)\n"
        "\\style(two, split: 2, split-gutter: 3mm, align: start)\n"
        "\\paginate(s){\nBefore the notes. The mill ground corn\\footnote{The wheel is "
        "undershot.\n\n\\block(two){Spring: four hours. Neap: one hour. Flood: the gates shut. "
        "Ebb: the sluice open.}} for three centuries with no other power than the sea. Twice a "
        "day the flood filled the pond behind its dam, and on the ebb the miller opened the "
        "sluice and let the water turn the wheel. A tide mill works only when the tide allows. "
        "The miller's day followed the moon, and the hours of grinding moved forward by most of "
        "an hour each day so that in a fortnight the work went round the clock. The pond covered "
        "nine acres at high water, and its dam carried the road across the creek.\\footnote{"
        "\\block(two){The bridge was rebuilt in iron in 1871, when the turnpike trust took over "
        "the road.}} The gates were oak, renewed about once a generation.\n}\n";
    CHECK(block_edits_equal_cold(notes, capped, sizeof(capped) / sizeof(*capped)));
    CHECK(block_edits_equal_cold(lanes, laned, sizeof(laned) / sizeof(*laned)));
    CHECK(block_edits_equal_cold(laned_notes, noted, sizeof(noted) / sizeof(*noted)));
#undef LONG_FORD
    puts(reuse ? "PASS block content in notes and cells, kept and verified, composes as a cold "
                 "session's and the complete search's"
               : "PASS block content in notes and cells composes as a cold session's and the "
                 "complete search's");
    return true;
}

/* A heading keeps with the list after it at every place on a page (LANGUAGE §7): its keep with
 * next goes through the list's hanging marker, which has no extent and shares its item's line,
 * to the item, so the optimizer moves the heading with the item rather than holding it at a
 * column's very end where the marker would fit. Every count of paragraphs before them, across two
 * page ends, composes and equals a cold compile. */
static bool heading_keeps_with_list(void)
{
    char source[2048];
    for (unsigned n = 0; n < 60; ++n)
    {
        size_t at = (size_t)snprintf(source, sizeof(source), "\\paginate(a){\n");
        for (unsigned k = 0; k < n; ++k)
        {
            at += (size_t)snprintf(source + at, sizeof(source) - at, "Aa\n\n");
        }
        at += (size_t)snprintf(source + at, sizeof(source) - at,
                               "\\heading(level:2){Using}\n\\list(kind: numbered){\\item{One}\n"
                               "\\item{Two\n\\list{\\item{A.}}}}\n}\n");
        CHECK(at < sizeof(source));
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1970, &policy,
                                                      source, at, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK);
        if (report.status != LITRYN_OK || report.phase != LITRYN_LIVE_READY)
            fprintf(stderr, "heading and list after %u paragraphs refused\n", n);
        CHECK(report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(equals_cold(session, &report));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS a heading kept with a list after it composes at every place across two page ends, "
         "each equal to cold");
    return true;
}

/* An empty paragraph written as `\blankline` takes a caret and typing like any empty paragraph
 * (EDITING "Empty paragraphs"), also inside a \block wrapping a story's text: its target is proved
 * in the block's body, and its edit is planned there too. "Fresh" is typed a key at a time at the
 * caret each edit leaves, into a bare `\blankline` and a `\blankline()`, each equal to cold. */
static bool blankline_in_block_typing(void)
{
#define BLANK_DOC(body) \
    "\\style(basic,align:justify)\n\\document(style:basic)\n\n" \
    "\\page(page,width:8in,height:10in){\n  \\frame(frame,x:1in,y:1in,width:6in,height:8in)\n}\n" \
    "\\story(story,through:[frame]){\\block(composer:paragraph){" body "}}\n"
    static const char *const sources[] = {BLANK_DOC("\\blankline"), BLANK_DOC("\\blankline()")};
    static const char typed[] = BLANK_DOC("Fresh");
#undef BLANK_DOC
    for (size_t k = 0; k < 2; ++k)
    {
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1980, &policy,
                                                      sources[k], strlen(sources[k]), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        litryn_live_snapshot snap;
        litryn_native_edit_view geometry;
        CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
              litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK &&
              geometry.count == 1);
        litryn_native_edit_stop stop;
        CHECK(litryn_native_edit_stop_get(snap.interaction, geometry.identity, 0, &stop) ==
              LITRYN_OK);
        litryn_live_edit_target caret = {.epoch = snap.epoch,
                                         .generation = snap.generation,
                                         .revision = snap.revision,
                                         .attempt = snap.attempt,
                                         .publication = snap.publication,
                                         .evaluation = geometry.identity.evaluation,
                                         .resources = geometry.identity.resources,
                                         .target = stop.target,
                                         .anchor = 0,
                                         .focus = 0};
        static const char keys[] = "Fresh";
        for (size_t i = 0; i < 5; ++i)
        {
            litryn_editor_command c = {.sequence = 1 + i,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                       .target = caret,
                                       .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                       .text = keys + i,
                                       .length = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            CHECK(settled_caret(session, &caret));
        }
        CHECK(bytes_are(session, typed));
        CHECK(equals_cold(session, &report));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts(
        "PASS an empty paragraph written as \\blankline inside a \\block takes a caret and typing, "
        "key by key at the caret each edit leaves, equal to cold");
    return true;
}

/* A letter deleted from a paragraph followed by a \blankline paragraph, and Enter then Backspace
 * at its end, with plans reused and every reused stage verified: each prepare equals its cold
 * build, the empty paragraph's bytes having moved though no chunk maps them. */
static bool deletion_before_blankline(void)
{
    static const char source[] =
        "\\style(b,leading:15pt,font-size:11pt)\n"
        "\\artwork(mark){\\rectangle(x:0in,y:0in,width:0.25in,height:0.25in)}\n"
        "\\paginate(s,width:3in,height:3in,margin:0.25in){Ztai\n\n\\blankline()}\n";
    test_allocator_state memory = {0};
    litryn_live_native_policy worker = worker_policy(true);
    litryn_live_policy policy = session_policy();
    policy.native = &worker;
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1981, &policy,
                                                  source, strlen(source), NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    litryn_live_edit_target caret;
    CHECK(stop_target(session, 3, false, &caret));
    bool committed = false;
    CHECK(key_delete(session, caret, false, 1, &committed) && committed);
    CHECK(bytes_are(session,
                    "\\style(b,leading:15pt,font-size:11pt)\n"
                    "\\artwork(mark){\\rectangle(x:0in,y:0in,width:0.25in,height:0.25in)}\n"
                    "\\paginate(s,width:3in,height:3in,margin:0.25in){Zti\n\n\\blankline()}\n"));
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, &report));
    /* Enter at the end of the text, then Backspace joining the empty paragraph it made. */
    CHECK(stop_target(session, 3, true, &caret));
    litryn_editor_command enter = {.sequence = 2,
                                   .revision = litryn_editor_session_state(session).revision,
                                   .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                   .target = caret,
                                   .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &enter, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, &report));
    CHECK(settled_caret(session, &caret));
    CHECK(key_delete(session, caret, false, 3, &committed) && committed);
    CHECK(bytes_are(session,
                    "\\style(b,leading:15pt,font-size:11pt)\n"
                    "\\artwork(mark){\\rectangle(x:0in,y:0in,width:0.25in,height:0.25in)}\n"
                    "\\paginate(s,width:3in,height:3in,margin:0.25in){Zti\n\n\\blankline()}\n"));
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, &report));
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    puts("PASS a letter deleted, and Enter then Backspace, before a \\blankline() paragraph, plans "
         "reused and verified, each equal to cold");
    return true;
}

/* An empty line of its own with spaces written before it, alone in a body and among others, takes
 * the caret Source puts on it (`<>`), with the publication work the editor's worker reuses and
 * without: what is typed there stands on that line. */
static bool empty_line_from_source(void)
{
    static const char *const places[] = {
        "\n<>\\blankline\n",
        "\n  One\n\n  <>\\blankline\n",
        "\n  <>\\blankline\n\n  One\n",
        "One\n\n\\quote{\n  <>\\blankline\n}\n\nTwo",
        "One\n\n\\block(align: end){\n  \\blankline\n\n  <>\\blankline\n}\n\nTwo",
        "\\list{\n  \\item{One}\n  \\item{\n    <>\\blankline\n  }\n}\n\nTwo",
        "One\\footnote{ <>\\blankline} two",
        "\\table{\n  \\row{\\cell{ <>\\blankline} | two}\n}",
    };
    static const char marker[] = "<>\\blankline";
    litryn_live_native_policy worker = worker_policy(true);
    for (size_t k = 0; k < 2 * sizeof(places) / sizeof(*places); ++k)
    {
        const char *const place = places[k / 2];
        const char *const mark = strstr(place, marker);
        const char *const rest = mark + sizeof(marker) - 1;
        const int before = (int)(mark - place);
        char source[256];
        char typed[256];
        snprintf(source, sizeof(source), "\\paginate(s){%.*s%s}\n", before, place, mark + 2);
        snprintf(typed, sizeof(typed), "\\paginate(s){%.*sx%s}\n", before, place, rest);
        const size_t at = strlen("\\paginate(s){") + (size_t)before;
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        policy.native = k % 2 ? &worker : policy.native;
        litryn_editor_session *session;
        litryn_live_report report;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1944, &policy,
                                                      source, strlen(source), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        litryn_editor_command c = {
            .revision = litryn_editor_session_state(session).revision, .from = at, .to = at};
        litryn_editor_receipt receipt = {0};
        if (litryn_editor_session_reveal(session, &c, &receipt) != LITRYN_OK ||
            receipt.status != LITRYN_OK || !receipt.has_selection)
        {
            fprintf(stderr, "no caret on the page at the empty line of %s\n", place);
            CHECK(false);
        }
        c = (litryn_editor_command){.sequence = 1,
                                    .revision = c.revision,
                                    .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                    .target = receipt.reveal,
                                    .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                    .text = "x",
                                    .length = 1};
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(bytes_are(session, typed));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS an empty line written after spaces of its own takes the caret Source puts on it, "
         "with the worker's publication work reused and without");
    return true;
}

/* A \quote's paragraphs are typed into like any block's. */
static bool quote_typing(void)
{
    static const char source[] = "\\paginate(s){\\quote{ab}}\n";
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1936, &policy,
                                                  source, sizeof(source) - 1, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    litryn_live_edit_target caret;
    CHECK(caret_at(session, 1, &caret));
    litryn_editor_command c = {.sequence = 1,
                               .revision = litryn_editor_session_state(session).revision,
                               .kind = LITRYN_EDITOR_VISUAL_EDIT,
                               .target = caret,
                               .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                               .text = "X",
                               .length = 1};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    CHECK(bytes_are(session, "\\paginate(s){\\quote{aXb}}\n"));
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    puts("PASS text typed into a \\quote lands in its body");
    return true;
}

/* A `\space(kind)` is one character to the caret: no stop falls inside its three bytes and text
 * typed after it lands after the construct, and Backspace after it deletes it whole. */
static bool space_kind_editing(void)
{
    static const char source[] = "\\paginate(s){a\\space(thin)b}\n";
    /* Published "a" U+2009 "b": the space is logical bytes 1 to 4. */
    for (unsigned step = 0; step < 2; ++step)
    {
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1937 + step,
                                                      &policy, source, sizeof(source) - 1, NULL, 0,
                                                      NULL, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        litryn_live_snapshot snap;
        litryn_native_edit_view geometry;
        CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
              litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
        for (size_t i = 0; i < geometry.count * 2; ++i)
        {
            litryn_native_edit_stop stop;
            if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) ==
                LITRYN_OK)
            {
                CHECK(stop.logical != 2 && stop.logical != 3);
            }
        }
        litryn_live_edit_target caret;
        CHECK(caret_at(session, 4, &caret));
        litryn_editor_command c = {.sequence = 1,
                                   .revision = litryn_editor_session_state(session).revision,
                                   .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                   .target = caret,
                                   .action = step ? LITRYN_LIVE_EDIT_DELETE_BACKWARD
                                                  : LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                   .text = step ? NULL : "X",
                                   .length = step ? 0 : 1};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
        CHECK(receipt.status == LITRYN_OK && receipt.update.committed);
        if (!bytes_are(session, step ? "\\paginate(s){ab}\n" : "\\paginate(s){a\\space(thin)Xb}\n"))
        {
            size_t length = 0;
            const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
            fprintf(stderr, "space kind: step %u wrote %.*s\n", step, (int)length,
                    (const char *)bytes);
            CHECK(false);
        }
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS \\space(kind) is one character to the caret; typing after it keeps it, Backspace "
         "after it deletes it whole; equal to cold");
    return true;
}

/* One visual edit from stop `anchor` to stop `focus` (equal for a caret); true when it committed,
 * false when it was refused leaving the source as it was. */
static bool note_edit(litryn_editor_session *session, size_t anchor, size_t focus,
                      litryn_live_edit_action action, const char *text, size_t sequence,
                      bool *committed)
{
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
    litryn_native_edit_stop stop;
    CHECK(litryn_native_edit_stop_get(snap.interaction, geometry.identity, anchor, &stop) ==
          LITRYN_OK);
    size_t before = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(session, &before);
    char *copy = malloc(before + 1);
    CHECK(copy);
    memcpy(copy, bytes, before);
    copy[before] = 0;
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
                                                .target = stop.target,
                                                .anchor = anchor,
                                                .focus = focus},
                                     .action = action,
                                     .text = text,
                                     .length = text ? strlen(text) : 0};
    litryn_editor_receipt receipt = {0};
    const litryn_result r = litryn_editor_session_execute(session, &c, &receipt);
    *committed = r == LITRYN_OK && receipt.status == LITRYN_OK && receipt.update.committed;
    const bool kept = *committed || bytes_are(session, copy);
    free(copy);
    CHECK(kept);
    return true;
}

/* The logical position of stop `i`. */
static size_t note_logical(litryn_editor_session *session, size_t i)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    litryn_native_edit_stop stop = {0};
    if (litryn_editor_session_snapshot(session, &snap) != LITRYN_OK ||
        litryn_native_edit_get(snap.interaction, &geometry) != LITRYN_OK ||
        litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) != LITRYN_OK)
    {
        return SIZE_MAX;
    }
    return stop.logical;
}

/* The stop before logical position `at` with no `after` affinity, the `nth` such; SIZE_MAX for the
 * last stop of the story, the end of its last text. */
static bool note_stop(litryn_editor_session *session, size_t at, size_t nth, size_t *out)
{
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
    size_t found = SIZE_MAX, last = 0;
    for (size_t i = 0; i < geometry.count * 2; ++i)
    {
        litryn_native_edit_stop stop;
        if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) !=
                LITRYN_OK ||
            stop.after)
        {
            continue;
        }
        if (at == SIZE_MAX && (found == SIZE_MAX || stop.logical >= last))
        {
            found = i;
            last = stop.logical;
        }
        else if (at != SIZE_MAX && stop.logical == at && !nth-- && found == SIZE_MAX)
        {
            found = i;
        }
    }
    CHECK(found != SIZE_MAX);
    *out = found;
    return true;
}

/* The stop at logical `at` with the given `after` affinity. */
static bool note_stop_after(litryn_editor_session *session, size_t at, size_t *out)
{
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
    for (size_t i = 0; i < geometry.count * 2; ++i)
    {
        litryn_native_edit_stop stop;
        if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) ==
                LITRYN_OK &&
            stop.after && stop.logical == at)
        {
            *out = i;
            return true;
        }
    }
    CHECK(false);
    return false;
}

/* Edits at the edges of a collected note's paragraphs: Backspace at its body's start and Delete at
 * its end do nothing, leaving the bytes; Enter inside it splits its paragraph between the note's
 * braces, and Backspace at its second paragraph's start joins the two, each undone. */
static bool endnote_edge_editing(void)
{
    static const char prefix[] = "\\paginate(s){A\\endnote{";
    static const char suffix[] = "} b.\n\n\\endnotes\n}\n";
    static const char source[] = "\\paginate(s){A\\endnote{Ab\n\nCd} b.\n\n\\endnotes\n}\n";
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1947, &policy,
                                                  source, sizeof(source) - 1, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    /* "A1 b." 0 to 5, the marker 5, "Ab" from 6, "Cd" from 8. */
    size_t last;
    CHECK(note_stop(session, SIZE_MAX, 0, &last) && note_logical(session, last) == 9);

    static const struct
    {
        size_t at;
        bool after;
        litryn_live_edit_action action;
        const char *expected; /* NULL: nothing done. */
    } cases[] = {{6, false, LITRYN_LIVE_EDIT_DELETE_BACKWARD, NULL},
                 {10, true, LITRYN_LIVE_EDIT_DELETE_FORWARD, NULL},
                 {7, false, LITRYN_LIVE_EDIT_PARAGRAPH_BREAK,
                  "\\paginate(s){A\\endnote{A\n\nb\n\nCd} b.\n\n\\endnotes\n}\n"},
                 {8, false, LITRYN_LIVE_EDIT_DELETE_BACKWARD,
                  "\\paginate(s){A\\endnote{AbCd} b.\n\n\\endnotes\n}\n"}};

    size_t sequence = 1;
    for (size_t k = 0; k < sizeof(cases) / sizeof(*cases); ++k)
    {
        size_t stop;
        CHECK(cases[k].after ? note_stop_after(session, cases[k].at, &stop)
                             : note_stop(session, cases[k].at, 0, &stop));
        bool committed = false;
        CHECK(note_edit(session, stop, stop, cases[k].action, NULL, sequence++, &committed));
        size_t length = 0;
        const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
        const size_t p = sizeof(prefix) - 1, q = sizeof(suffix) - 1;
        const bool inside =
            length >= p + q && !memcmp(bytes, prefix, p) && !memcmp(bytes + length - q, suffix, q);
        if (!inside)
            fprintf(stderr, "edge edit %zu wrote outside its note: [%.*s]\n", k, (int)length,
                    (const char *)bytes);
        CHECK(inside);
        /* The keys at the body's edges would cross it and do nothing. */
        if (committed != (cases[k].expected != NULL))
            fprintf(stderr, "edge edit %zu %s: [%.*s]\n", k, committed ? "committed" : "refused",
                    (int)length, (const char *)bytes);
        CHECK(committed == (cases[k].expected != NULL));
        CHECK(!committed || bytes_are(session, cases[k].expected));
        if (committed)
        {
            litryn_editor_command undo = {.sequence = sequence++,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_UNDO};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
        }
        CHECK(bytes_are(session, source));
    }
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    puts("PASS Enter splits a collected note's paragraph in place and Backspace joins its "
         "paragraphs; the keys at its edges do nothing");
    return true;
}

/* Backspace at the start of the paragraph after a \\break removes the break, as Word removes a
 * page break, and so does Delete at the end of the paragraph before it: one Undo step, for each
 * kind, written by name or alone; the two paragraphs stay apart. The publication equals cold. */
static bool break_backspace(void)
{
    static const char *const breaks[] = {"\\break(page)", "\\break(column)", "\\break",
                                         "\\break(kind: frame)"};
    for (size_t k = 0; k < sizeof(breaks) / sizeof(*breaks); ++k)
    {
        char source[128];
        snprintf(source, sizeof(source), "\\paginate(s){One.\n\n%s\n\nTwo.}\n", breaks[k]);
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1948, &policy,
                                                      source, strlen(source), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        /* "One." 0 to 4, "Two." from 4: no logical character stands between paragraphs. */
        size_t stop;
        bool committed = false;
        CHECK(note_stop(session, 4, 0, &stop));
        CHECK(
            note_edit(session, stop, stop, LITRYN_LIVE_EDIT_DELETE_BACKWARD, NULL, 1, &committed));
        CHECK(committed);
        CHECK(bytes_are(session, "\\paginate(s){One.\n\nTwo.}\n"));
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        litryn_editor_command undo = {.sequence = 2,
                                      .revision = litryn_editor_session_state(session).revision,
                                      .kind = LITRYN_EDITOR_UNDO};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        CHECK(bytes_are(session, source));
        /* Delete at the end of the paragraph before it removes it too. */
        CHECK(note_stop_after(session, 4, &stop));
        CHECK(note_edit(session, stop, stop, LITRYN_LIVE_EDIT_DELETE_FORWARD, NULL, 3, &committed));
        CHECK(committed && bytes_are(session, "\\paginate(s){One.\n\nTwo.}\n"));
        undo.sequence = 4;
        undo.revision = litryn_editor_session_state(session).revision;
        CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        CHECK(bytes_are(session, source));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS Backspace after a \\break, or Delete before it, removes it in one Undo step, the "
         "paragraphs kept apart");
    return true;
}

/* An endnote's mark is generated and read-only; its body, set where \\endnotes collects it, is
 * typed into and deleted in place, writing exactly the bytes inside the note. A selection with
 * ends in two notes, or in a note and the text, is refused and changes nothing. */
/* "\\paginate(s){A\\endnote{One}<after> b\\endnote{<two>}.\n\n\\endnotes\n}\n", or with
 * footnotes, whose bodies are set at the column's foot, with no \\endnotes. */
static const char *note_source(char *out, size_t size, bool foot, const char *after,
                               const char *two)
{
    const char *kind = foot ? "footnote" : "endnote";
    const int n = snprintf(out, size, "\\paginate(s){A\\%s{One}%s b\\%s{%s}.\n%s}\n", kind, after,
                           kind, two, foot ? "" : "\n\\endnotes\n");
    return n > 0 && (size_t)n < size ? out : "";
}

static bool note_editing(bool foot)
{
    char source[128], expected[128];
    note_source(source, sizeof(source), foot, "", "Two");
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1945, &policy,
                                                  source, strlen(source), NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    /* "A1 b2.": each mark, logical 1 and 4, is one object of the text: a caret before it is
     * its note's own stop, never one inside it. */
    {
        litryn_live_snapshot snap;
        litryn_native_edit_view geometry;
        CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
              litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
        size_t before = 0;
        for (size_t i = 0; i < geometry.count * 2; ++i)
        {
            litryn_native_edit_stop stop;
            if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) ==
                    LITRYN_OK &&
                !stop.after && (stop.logical == 1 || stop.logical == 4))
            {
                ++before;
            }
        }
        CHECK(before >= 2);
    }
    size_t last, text, next;
    bool committed = false;
    /* Typing at the end of the last body, "Two", writes inside its note. */
    CHECK(note_stop(session, SIZE_MAX, 0, &last));
    const size_t o = note_logical(session, last); /* Before the o of "Two". */
    CHECK(note_edit(session, last, last, LITRYN_LIVE_EDIT_REPLACE_RANGE, "X", 1, &committed) &&
          committed);
    CHECK(bytes_are(session, note_source(expected, sizeof(expected), foot, "", "TwXo")));
    /* Backspace there, the X selected and replaced by nothing as the editor sends it, deletes it
     * inside the note. */
    size_t before_x;
    CHECK(note_stop(session, o, 0, &before_x) && note_stop(session, o + 1, 0, &last));
    CHECK(note_edit(session, before_x, last, LITRYN_LIVE_EDIT_REPLACE_RANGE, "", 2, &committed) &&
          committed);
    CHECK(bytes_are(session, source));
    /* Typing in the text after a mark writes after the note's call. */
    CHECK(note_stop(session, 2, 0, &text));
    CHECK(note_edit(session, text, text, LITRYN_LIVE_EDIT_REPLACE_RANGE, "Y", 3, &committed) &&
          committed);
    CHECK(bytes_are(session, note_source(expected, sizeof(expected), foot, "Y", "Two")));
    /* The paragraph holding a mark takes deletion beside it too, as one holding a \\ref: the
     * mark is one atom of its flow, its bytes untouched. The Y deleted, the bytes are the
     * source's again; Undo brings it back and Undo again removes it. Backspace just after a mark
     * deletes its note, the mark one object of the text (EDITING "Stops"). */
    CHECK(note_stop(session, 3, 0, &text) && note_stop(session, 2, 0, &next));
    CHECK(note_edit(session, next, text, LITRYN_LIVE_EDIT_REPLACE_RANGE, "", 4, &committed) &&
          committed);
    CHECK(bytes_are(session, source));
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
    for (int step = 0; step < 2; ++step)
    {
        litryn_editor_command undo = {.sequence = 40 + (size_t)step,
                                      .revision = litryn_editor_session_state(session).revision,
                                      .kind = LITRYN_EDITOR_UNDO};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        CHECK(bytes_are(session,
                        step ? source : note_source(expected, sizeof(expected), foot, "Y", "Two")));
    }
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    CHECK(note_stop(session, 2, 0, &text));
    CHECK(note_edit(session, text, text, LITRYN_LIVE_EDIT_DELETE_BACKWARD, NULL, 42, &committed) &&
          committed);
    {
        char removed[128];
        const char *kind = foot ? "footnote" : "endnote";
        CHECK(snprintf(removed, sizeof(removed), "\\paginate(s){A b\\%s{Two}.\n%s}\n", kind,
                       foot ? "" : "\n\\endnotes\n") < (int)sizeof(removed));
        CHECK(bytes_are(session, removed));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        litryn_editor_command undo = {.sequence = 43,
                                      .revision = litryn_editor_session_state(session).revision,
                                      .kind = LITRYN_EDITOR_UNDO};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        CHECK(bytes_are(session, source));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
    }
    /* Ranges from the text into a body, and from one body into the other, are refused. */
    CHECK(note_stop(session, 3, 0, &text) && note_stop(session, SIZE_MAX, 0, &last));
    CHECK(note_edit(session, text, last, LITRYN_LIVE_EDIT_REPLACE_RANGE, "Z", 5, &committed) &&
          !committed);
    CHECK(note_stop(session, SIZE_MAX, 0, &last));
    {
        litryn_live_snapshot snap;
        litryn_native_edit_view geometry;
        CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
              litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
        litryn_native_edit_stop end;
        CHECK(litryn_native_edit_stop_get(snap.interaction, geometry.identity, last, &end) ==
              LITRYN_OK);
        /* The first body is "One", three positions before the second body's paragraph. */
        next = SIZE_MAX;
        for (size_t i = 0; i < geometry.count * 2 && next == SIZE_MAX; ++i)
        {
            litryn_native_edit_stop stop;
            if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) ==
                    LITRYN_OK &&
                !stop.after && stop.target != end.target && stop.logical > 6)
            {
                next = i;
            }
        }
        CHECK(next != SIZE_MAX);
    }
    CHECK(note_edit(session, next, last, LITRYN_LIVE_EDIT_REPLACE_RANGE, "Z", 6, &committed) &&
          !committed);
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    /* The same deletion in a paragraph holding a \\ref, whose label is one atom as the mark is. */
    static const char referring[] = "\\paginate(s){\\heading(t){T}\n\nA\\ref(t) b.\n}\n";
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1946, &policy,
                                                  referring, sizeof(referring) - 1, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    /* The space before "b.": the stops before its last three characters. */
    CHECK(note_stop(session, SIZE_MAX, 0, &last));
    const size_t dot = note_logical(session, last);
    CHECK(note_stop(session, dot - 1, 0, &text) && note_stop(session, dot - 2, 0, &next));
    CHECK(note_edit(session, next, text, LITRYN_LIVE_EDIT_REPLACE_RANGE, "", 50, &committed) &&
          committed);
    CHECK(bytes_are(session, "\\paginate(s){\\heading(t){T}\n\nA\\ref(t)b.\n}\n"));
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    puts(foot ? "PASS a footnote's mark is read-only; its body is typed into at the column's foot"
              : "PASS an endnote's mark is read-only; its body is typed into where \\endnotes "
                "sets it");
    return true;
}

/* A story of free anchors holds a writing position after them and the comments below them.
 * An empty item, endnote and footnote compose with one caret line between their braces, as an
 * empty cell's, as deep as its marker's or label's line (LANGUAGE "Notes", "Lists"), under the
 * default style and with an item at its frame's foot: typed into at
 * the story's last stop, each equal to cold, as the session's default and with the worker's plans,
 * sections and pages reused and verified. */
static bool empty_bodies_typing(void)
{
    static const struct
    {
        const char *source, *typed;
    } cases[] = {

#define ELLIPSE \
    "\\ellipse(anchor: free, x: 129.375pt, y: 165.375pt, width: 176.625pt, height: 141.75pt)"
        {"\\paginate(text){" ELLIPSE "}", "\\paginate(text){" ELLIPSE "\nX\n}"},
        {"\\paginate(text){  " ELLIPSE "\r\n" ELLIPSE "  }",
         "\\paginate(text){  " ELLIPSE "\r\n" ELLIPSE "  \r\nX\r\n}"},
        {"\\paginate(text){" ELLIPSE "\n-- keep this comment\n}",
         "\\paginate(text){" ELLIPSE "\n-- keep this comment\nX\n}"},
#undef ELLIPSE
        {"\\paginate(s){Lead.\n\n\\list{\\item{a}\n\\item{}}}\n",
         "\\paginate(s){Lead.\n\n\\list{\\item{a}\n\\item{X}}}\n"},
        {"\\paginate(s){A\\endnote{} c.\n\n\\endnotes}\n",
         "\\paginate(s){A\\endnote{X} c.\n\n\\endnotes}\n"},
        {"\\style(for:\\footnote,font-size:8pt,leading:10pt)\n\\paginate(s){A\\footnote{} c.}\n",
         "\\style(for:\\footnote,font-size:8pt,leading:10pt)\n\\paginate(s){A\\footnote{X} c.}\n"},
        {"\\paginate(s){A\\footnote{} c.}\n", "\\paginate(s){A\\footnote{X} c.}\n"},
        {"\\page(p,width:4in,height:4in){\\frame(a,x:0.5in,y:0.5in,width:3in,height:56pt)}\n"
         "\\story(s,through:[a]){Lead.\n\n\\list{\\item{a}\n\\item{}}}\n",
         "\\page(p,width:4in,height:4in){\\frame(a,x:0.5in,y:0.5in,width:3in,height:56pt)}\n"
         "\\story(s,through:[a]){Lead.\n\n\\list{\\item{a}\n\\item{X}}}\n"},
    };

    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    for (int mode = 0; mode < 2; ++mode)
    {
        for (size_t k = 0; k < sizeof(cases) / sizeof(*cases); ++k)
        {
            test_allocator_state memory = {0};
            litryn_live_policy policy = session_policy();
            policy.editable = true;
            if (mode)
            {
                policy.native = &worker;
            }
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create_with_files(
                      test_allocator_make(&memory), 2012, &policy, cases[k].source,
                      strlen(cases[k].source), NULL, 0, NULL, &session) == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            CHECK(equals_cold(session, &report));
            size_t last;
            bool committed = false;
            CHECK(note_stop(session, SIZE_MAX, 0, &last));
            CHECK(note_edit(session, last, last, LITRYN_LIVE_EDIT_REPLACE_RANGE, "X", 1,
                            &committed) &&
                  committed);
            if (!bytes_are(session, cases[k].typed))
            {
                size_t length = 0;
                const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
                fprintf(stderr, "empty body %zu: %.*s\n", k, (int)length, (const char *)bytes);
                CHECK(false);
            }
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            CHECK(equals_cold(session, &report));
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count);
        }
    }
    puts("PASS a story of free objects, an empty item, endnote and footnote hold a caret line and "
         "are typed into, equal to "
         "cold, plain and with plan, section and page reuse verified");
    return true;
}

/* \verbatim's lines as shown, by this test's own reading of LANGUAGE §12 ("Verbatim"): the
 * text of the one `\verbatim[=*[` group, a line ending right after the opener and the closer's
 * line where only spaces and tabs come before it belonging to the delimiters, without the
 * indentation shared by its lines holding more than spaces and tabs. */
static bool verbatim_shown(litryn_editor_session *s, char *out, size_t size, size_t *shown)
{
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
    char text[1024];
    CHECK(length < sizeof(text));
    memcpy(text, bytes, length);
    text[length] = 0;
    const char *open = strstr(text, "\\verbatim[");
    CHECK(open);
    size_t level = 0;
    const char *p = open + 10;
    while (*p == '=')
        ++p, ++level;
    CHECK(*p == '[');
    ++p;
    char closer[72] = "]";
    memset(closer + 1, '=', level);
    closer[level + 1] = ']';
    closer[level + 2] = 0;
    const char *end = strstr(p, closer);
    CHECK(end);
    const bool own_line = *p == '\n';
    p += own_line;
    /* Lines, then the closer's own line dropped. */
    const char *lines[64];
    size_t lengths[64], n = 0;
    for (const char *at = p;;)
    {
        const char *nl = memchr(at, '\n', (size_t)(end - at));
        CHECK(n < 64);
        lines[n] = at;
        lengths[n++] = (size_t)((nl ? nl : end) - at);
        if (!nl)
            break;
        at = nl + 1;
    }
    if ((n > 1 || own_line) && strspn(lines[n - 1], " \t") >= lengths[n - 1])
        --n;
    size_t shared = SIZE_MAX, reference = 0;
    for (size_t i = 0; i < n; ++i)
    {
        size_t lead = 0;
        while (lead < lengths[i] && (lines[i][lead] == ' ' || lines[i][lead] == '\t'))
            ++lead;
        if (lead == lengths[i])
            continue;
        if (shared == SIZE_MAX)
        {
            shared = lead;
            reference = i;
            continue;
        }
        size_t same = 0;
        while (same < shared && same < lead && lines[i][same] == lines[reference][same])
            ++same;
        shared = same;
    }
    shared = shared == SIZE_MAX ? 0 : shared;
    size_t w = 0;
    for (size_t i = 0; i < n; ++i)
    {
        size_t skip = 0;
        while (skip < shared && skip < lengths[i] &&
               (lines[i][skip] == ' ' || lines[i][skip] == '\t'))
            ++skip;
        CHECK(w + lengths[i] + 1 < size);
        if (i)
            out[w++] = '\n';
        memcpy(out + w, lines[i] + skip, lengths[i] - skip);
        w += lengths[i] - skip;
    }
    out[w] = 0;
    *shown = w;
    return true;
}

/* Whether `b` is `a` with `extra` inserted at one place. */
static bool one_inserted(const char *a, size_t a_length, const char *b, size_t b_length,
                         const char *extra)
{
    const size_t e = strlen(extra);
    if (b_length != a_length + e)
        return false;
    for (size_t k = 0; k <= a_length; ++k)
        if (!memcmp(b, a, k) && !memcmp(b + k, extra, e) && !memcmp(b + k + e, a + k, a_length - k))
            return true;
    return false;
}

/* \verbatim leaves the indentation its lines share unshown, and its closer's own line (LANGUAGE
 * §12, "Verbatim"). At every caret stop of an indented \verbatim, a typed letter, Enter, Backspace
 * and Delete each change what the block shows by exactly that edit (this test's own reading of the
 * rule), or refuse with the bytes kept, each equal to a cold compile: a caret never stands in the
 * unshown indentation, a line ending typed there takes the shared indentation, and Backspace at a
 * line's start or Delete at its end joins the lines with the indentation between. */
static bool bytes_equal(litryn_editor_session *s, const char *expected)
{
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
    return length == strlen(expected) && !memcmp(bytes, expected, length);
}

static bool verbatim_indented_editing(void)
{
    static const char source[] = "\\paginate(s){Lead.\n\n"
                                 "  \\verbatim[[\n"
                                 "    ab\n"
                                 "      cd\n"
                                 "\n"
                                 "    ef\n"
                                 "    ]]\n\n"
                                 "Last.}\n";
    const size_t length = sizeof(source) - 1;
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    policy.native = &worker;
    test_allocator_state memory = {0};
    litryn_editor_session *session;
    litryn_live_report report;
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    char before[256], after[256];
    size_t before_length = 0, after_length = 0;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1991, &policy,
                                                  source, length, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    CHECK(verbatim_shown(session, before, sizeof(before), &before_length));
    CHECK(!strcmp(before, "ab\n  cd\n\nef"));
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
    const size_t stops = geometry.count * 2;
    litryn_editor_session_destroy(session);
    size_t changed[4] = {0}, joined[2] = {0}, edges[2] = {0};
    static const char joined_lead[] =
        "\\paginate(s){Lead.ab\\newline\\space\\space()cd\\newline\\newline()ef\n\nLast.}\n";
    for (size_t i = 0; i < stops; ++i)
    {
        for (int kind = 0; kind < 4; ++kind)
        {
            CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1991,
                                                          &policy, source, length, NULL, 0, NULL,
                                                          &session) == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
            CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
                  litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
            litryn_native_edit_stop stop;
            bool committed = false;
            if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) !=
                LITRYN_OK)
            {
                litryn_editor_session_destroy(session);
                continue;
            }
            if (kind < 2)
            {
                CHECK(range_edit(session, stop.logical, stop.after, stop.logical, stop.after, "X",
                                 kind == 1, 1, &committed));
            }
            else
            {
                litryn_live_edit_target target;
                CHECK(stop_target(session, stop.logical, stop.after, &target));
                litryn_editor_command c = {.sequence = 1,
                                           .revision =
                                               litryn_editor_session_state(session).revision,
                                           .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                           .target = target,
                                           .action = kind == 2 ? LITRYN_LIVE_EDIT_DELETE_BACKWARD
                                                               : LITRYN_LIVE_EDIT_DELETE_FORWARD};
                litryn_editor_receipt receipt;
                CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
                committed = receipt.status == LITRYN_OK && receipt.update.committed;
                if (!committed)
                    CHECK(bytes_are(session, source));
            }
            /* Backspace at the block's start, or Delete at "Lead."'s end, joins the block to
             * "Lead." as text, its lines kept as line breaks (EDITING "The general edit"). */
            if (committed && kind >= 2 && bytes_equal(session, joined_lead))
            {
                ++edges[0];
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            }
            else if (committed)
            {
                CHECK(verbatim_shown(session, after, sizeof(after), &after_length));
                bool exact = after_length == before_length && !strcmp(after, before);
                /* Delete at its end, or Backspace at "Last."'s start, takes "Last." into its
                 * last line. */
                if (!exact && kind >= 2 &&
                    one_inserted(before, before_length, after, after_length, "Last."))
                {
                    exact = true;
                    ++edges[1];
                }
                if (!exact && kind < 2)
                {
                    exact =
                        one_inserted(before, before_length, after, after_length, kind ? "\n" : "X");
                    changed[kind] += exact;
                }
                else if (!exact)
                {
                    for (size_t k = 0; k < before_length && !exact; ++k)
                    {
                        exact = one_inserted(after, after_length, before, before_length,
                                             (char[]){before[k], 0});
                        joined[kind - 2] += exact && before[k] == '\n';
                    }
                    changed[kind] += exact;
                }
                if (!exact)
                    fprintf(stderr, "verbatim edit %d at stop %zu shows [%s]\n", kind, i, after);
                CHECK(exact);
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            }
            litryn_editor_session_destroy(session);
        }
    }
    CHECK(changed[0] && changed[1] && changed[2] && changed[3] && joined[0] && joined[1] &&
          edges[0] == 2 && edges[1] == 2);
    CHECK(!memory.live_count && !memory.metadata_error);
    printf("PASS indented verbatim: %zu letters, %zu line breaks, %zu Backspaces (%zu joins) and "
           "%zu Deletes (%zu joins) shown exactly\n",
           changed[0], changed[1], changed[2], joined[0], changed[3], joined[1]);
    return true;
}

/* Up and Down from the first line at a preferred x, from its first stop (`wide` false) or its last:
 * the lines Down visits from it, then Up from where Down ends, each list ended by SIZE_MAX. */
static bool vertical_walk(const char *source, bool wide, const size_t *down, const size_t *up)
{
    litryn_live_policy policy = session_policy();
    litryn_editor_session *s;
    litryn_live_report report;
    CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 2226, &policy, source,
                                                  strlen(source), NULL, 0, NULL, &s) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    CHECK(litryn_editor_session_snapshot(s, &snap) == LITRYN_OK &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
    litryn_native_edit_stop at = {0}, stop;
    for (size_t i = 0; i < geometry.count * 2; ++i)
    {
        if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) ==
                LITRYN_OK &&
            stop.line == 0 && (!i || wide))
        {
            at = stop;
        }
    }
    CHECK(at.line == 0);
    const litryn_i64 x = at.x;
    for (int pass = 0; pass < 2; ++pass)
    {
        const size_t *expected = pass ? up : down;
        size_t k = 0;
        for (;; ++k)
        {
            litryn_native_edit_hit h;
            CHECK(litryn_native_edit_move(snap.interaction, geometry.identity, at.id,
                                          pass ? LITRYN_NATIVE_EDIT_UP : LITRYN_NATIVE_EDIT_DOWN, x,
                                          &h) == LITRYN_OK);
            if (h.outcome != LITRYN_NATIVE_EDIT_CARET)
            {
                CHECK(h.outcome == LITRYN_NATIVE_EDIT_NONE);
                break;
            }
            if (expected[k] != h.stop.line)
                fprintf(stderr, "%s step %zu reached line %zu, not %zu\n", pass ? "Up" : "Down", k,
                        h.stop.line, expected[k]);
            CHECK(expected[k] == h.stop.line);
            at = h.stop;
        }
        CHECK(expected[k] == SIZE_MAX);
    }
    litryn_editor_session_destroy(s);
    return true;
}

/* Up and Down keep reading order through a split paragraph's lanes (LANGUAGE §4,
 * EDITING "Keyboard navigation"), each line visited once and Up retracing Down, from a preferred x
 * at a line's start and at its end: a split paragraph going on into the next column (each column's
 * lanes in turn), lanes of one line each (two and three, which share one band: each lane a line of
 * its own), and two lanes of two lines and one. A row of text on both sides of a wrap stays one
 * step, its nearest stretch, as before. */
static bool lane_reading_order(void)
{
#define LANE_HEAD \
    "\\style(basic,font-family:\"Tinos\",font-size:10pt,leading:12pt)\n\\document(style:basic)\n" \
    "\\page(p,width:5in,height:3in){\\frame(f,x:0.5in,y:0.5in,width:4in,"
#define LANE_STORY "\\story(s,through:[f]){Above the lanes.\n\n"
#define LANE_BELOW "\n\nBelow the lanes.}\n"
    static const char across[] =
        LANE_HEAD "height:0.84in,columns:2,gutter:0.25in,inset:0in)}\n" LANE_STORY
                  "\\block(split:2,split-gutter:0.1in){aa one\\newline()bb two\\newline()cc "
                  "three\\newline()dd four\\newline()ee five\\newline()ff six\\newline()gg "
                  "seven\\newline()hh eight\\newline()ii nine\\newline()jj ten}" LANE_BELOW;
    static const char two[] = LANE_HEAD
        "height:2in,inset:0in)}\n" LANE_STORY
        "\\block(split:2,split-gutter:0.25in){first lane\\newline()second lane}" LANE_BELOW;
    static const char three[] = LANE_HEAD
        "height:2in,inset:0in)}\n" LANE_STORY
        "\\block(split:3,split-gutter:0.25in){one\\newline()two\\newline()three}" LANE_BELOW;
    static const char uneven[] = LANE_HEAD
        "height:2in,inset:0in)}\n" LANE_STORY
        "\\block(split:2,split-gutter:0.25in){one\\newline()two\\newline()three}" LANE_BELOW;
    static const char wrapped[] =
        LANE_HEAD "height:2in,inset:0in)\\rectangle(x:2in,y:0.6in,width:0.8in,height:0.3in,"
                  "wrap:bounds,wrap-side:both)}\n"
                  "\\story(s,through:[f]){Above the lanes and some more words that run on beside "
                  "the wrapped rectangle in the middle of the frame and further on.}\n";
#undef LANE_HEAD
#undef LANE_STORY
#undef LANE_BELOW
    /* The first column: the line above, the first lane's three lines, the second's; the next
     * column: each lane's two, then the line below. */
    static const size_t across_down[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, SIZE_MAX};
    static const size_t across_up[] = {10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0, SIZE_MAX};
    static const size_t two_down[] = {1, 2, 3, SIZE_MAX}, two_up[] = {2, 1, 0, SIZE_MAX};
    static const size_t three_down[] = {1, 2, 3, 4, SIZE_MAX};
    static const size_t three_up[] = {3, 2, 1, 0, SIZE_MAX};
    /* Each row of the wrap is one step, to its nearest stretch: the left one here. */
    static const size_t wrapped_down[] = {2, 4, SIZE_MAX}, wrapped_up[] = {2, 0, SIZE_MAX};
    for (int wide = 0; wide < 2; ++wide)
    {
        CHECK(vertical_walk(across, wide, across_down, across_up));
        CHECK(vertical_walk(two, wide, two_down, two_up));
        CHECK(vertical_walk(three, wide, three_down, three_up));
        CHECK(vertical_walk(uneven, wide, three_down, three_up));
    }
    CHECK(vertical_walk(wrapped, false, wrapped_down, wrapped_up));
    puts("PASS Up and Down keep reading order through lanes, into the next column and with one "
         "line a lane; a wrap's row stays one step");
    return true;
}

/* An item opening with a nested list (LANGUAGE §12: an item's body is blocks, and a list may
 * stand at a paragraph's start), the list item at the top of the second page: the text before the
 * nested list deleted, so the item opens with it, then retyped; a letter typed at every caret stop
 * and Enter at each stop of the inner item's first line, each committed edit keeping the braces
 * and equal to a cold compile, without reuse and with plans, sections and pages reused and
 * verified. */
static bool nested_list_first_editing(void)
{
#define NF_HEAD \
    "\\style(b,leading:15pt)\n\\style(out,space-before:30pt)\n\\style(inn,space-before:5pt)\n" \
    "\\document(style:b)\n" \
    "\\paginate(s,width:3in,height:2.25in,margin:0.25in){Lead.\n\nTwo.\n\nThree.\n\n" \
    "\\list(kind: numbered, style: out){\\item{"
#define NF_TAIL "\\list(kind: numbered, style: inn){\\item{inner}\\item{second}}}\\item{outer}}}\n"
    static const char with_text[] = NF_HEAD "Before " NF_TAIL;
    static const char opening[] = NF_HEAD NF_TAIL;
#undef NF_HEAD
#undef NF_TAIL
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
        litryn_live_report report;
        CHECK(litryn_editor_session_create_with_files(
                  test_allocator_make(&memory), 2224 + (unsigned)mode, &policy, with_text,
                  sizeof(with_text) - 1, NULL, 0, NULL, &session) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        CHECK(table_source_edit(session, "{Before \\list", "{\\list", 1, &report));
        CHECK(bytes_are(session, opening) && pdf_equals_cold(session, &report, &policy));
        CHECK(table_source_edit(session, "{\\list(kind: numbered, style: inn){\\item{inner",
                                "{Before \\list(kind: numbered, style: inn){\\item{inner", 2,
                                &report));
        CHECK(bytes_are(session, with_text) && pdf_equals_cold(session, &report, &policy));
        litryn_editor_session_destroy(session);
        /* Each caret stop of the opening item: a letter, and Enter on the inner item's line. */
        litryn_live_snapshot snap;
        litryn_native_edit_view geometry;
        CHECK(litryn_editor_session_create_with_files(
                  test_allocator_make(&memory), 2224 + (unsigned)mode, &policy, opening,
                  sizeof(opening) - 1, NULL, 0, NULL, &session) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
              litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
        const size_t stops = geometry.count * 2;
        litryn_editor_session_destroy(session);
        const size_t inner = (size_t)(strstr(opening, "inner") - opening);
        bool typed_inner = false;
        size_t typed = 0, broke = 0;
        for (size_t i = 0; i < stops; ++i)
        {
            for (int enter = 0; enter < 2; ++enter)
            {
                CHECK(litryn_editor_session_create_with_files(
                          test_allocator_make(&memory), 2224, &policy, opening, sizeof(opening) - 1,
                          NULL, 0, NULL, &session) == LITRYN_OK);
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY);
                litryn_native_edit_stop stop;
                bool committed = false;
                CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
                      litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
                if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) ==
                    LITRYN_OK)
                {
                    CHECK(range_edit(session, stop.logical, stop.after, stop.logical, stop.after,
                                     enter ? NULL : "X", enter != 0, 1, &committed));
                }
                if (committed)
                {
                    size_t now = 0;
                    const unsigned char *bytes = litryn_editor_session_bytes(session, &now);
                    CHECK(braces_kept(opening, sizeof(opening) - 1, bytes, now));
                    if (!enter)
                    {
                        typed_inner |= now == sizeof(opening) && bytes[inner] == 'X' &&
                                       !memcmp(bytes + inner + 1, "inner", 5);
                        ++typed;
                    }
                    broke += enter != 0;
                    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                          report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
                }
                litryn_editor_session_destroy(session);
            }
        }
        if (!typed_inner || !broke)
            fprintf(stderr, "nested list first: typed %zu (inner %d), Enter %zu\n", typed,
                    (int)typed_inner, broke);
        CHECK(typed_inner && broke);
        CHECK(!memory.live_count);
    }
    puts("PASS an item opening with a nested list: its text before the list deleted and retyped, "
         "letters and Enter at its stops, each equal to cold with and without reuse");
    return true;
}

/* A block inside a paragraph (LANGUAGE §12), written on its own line or within a line: at
 * every caret stop typing a letter either inserts exactly that letter or refuses with the bytes
 * kept, each insertion equal to a cold compile; the text before and after the block is typed into
 * in place. A blank line written after the block makes the text after it a paragraph of its own
 * and removing it makes it the continuation again, each equal to cold with plans, sections and
 * pages reused. */
static bool blocks_inside_paragraph_editing(void)
{
#define BP \
    "\\style(b,leading:15pt,first-indent:12pt,space-before:6pt)\n\\document(style:b)\n" \
    "\\artwork(mark){\\rectangle(x:0in,y:0in,width:1in,height:0.5in)}\n\\paginate(s){Lead.\n\n"
#define BP_FIGURE "\\figure{\\group(width:1in,height:0.5in,alt:\"x\"){\\mark}}"
    static const char *const rows[] = {
        BP "Before \\list{\\item{one}} after.\n\nLast.}\n",
        BP "Before\n\\list{\\item{one}}\nafter.\n\nLast.}\n",
        BP "Before \\table{\\row{a | b}} after.\n\nLast.}\n",
        BP "Before\n\\table{\\row{a | b}}\nafter.\n\nLast.}\n",
        BP "Before \\quote{Quoted.} after.\n\nLast.}\n",
        BP "Before\n" BP_FIGURE "\nafter.\n\nLast.}\n",
        BP "Before \\verbatim{x = 1} after.\n\nLast.}\n",
        BP "Before\n\\verbatim{\nx = 1\n}\nafter.\n\nLast.}\n",
        /* Typed text after a nested list continues its item's paragraph. */
        BP "\\list{\\item{Before \\list{\\item{one}} after.}}\n\nLast.}\n",
    };
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
    {
        case_line = (int)row;
        const char *source = rows[row];
        const size_t length = strlen(source);
        const size_t lead = (size_t)(strstr(source, "Before") - source) + 6;
        const size_t trail = (size_t)(strstr(source, "after.") - source);
        bool before = false, after = false;
        size_t edge[2] = {SIZE_MAX, SIZE_MAX}; /* The stops typing before and after the block. */
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        policy.native = &worker;
        test_allocator_state memory = {0};
        litryn_editor_session *session;
        litryn_live_report report;
        litryn_live_snapshot snap;
        litryn_native_edit_view geometry;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1990, &policy,
                                                      source, length, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
              litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
        const size_t stops = geometry.count * 2;
        litryn_editor_session_destroy(session);
        for (size_t i = 0; i < stops; ++i)
        {
            CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1990,
                                                          &policy, source, length, NULL, 0, NULL,
                                                          &session) == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
            CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
                  litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
            litryn_native_edit_stop stop;
            bool committed = false;
            if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) ==
                LITRYN_OK)
            {
                CHECK(range_edit(session, stop.logical, stop.after, stop.logical, stop.after, "X",
                                 false, 1, &committed));
                /* Enter at the same stop, in a session of its own: equal to cold, or refused
                 * with the bytes kept (range_edit checks). */
                litryn_editor_session *split;
                litryn_live_report split_report;
                litryn_live_snapshot split_snap;
                litryn_native_edit_view split_geometry;
                litryn_native_edit_stop split_stop;
                bool broke = false;
                CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1990,
                                                              &policy, source, length, NULL, 0,
                                                              NULL, &split) == LITRYN_OK);
                CHECK(litryn_editor_session_prepare(split, &split_report) == LITRYN_OK &&
                      split_report.phase == LITRYN_LIVE_READY);
                CHECK(litryn_editor_session_snapshot(split, &split_snap) == LITRYN_OK &&
                      litryn_native_edit_get(split_snap.interaction, &split_geometry) ==
                          LITRYN_OK &&
                      litryn_native_edit_stop_get(split_snap.interaction, split_geometry.identity,
                                                  i, &split_stop) == LITRYN_OK);
                CHECK(range_edit(split, split_stop.logical, split_stop.after, split_stop.logical,
                                 split_stop.after, NULL, true, 1, &broke));
                if (broke)
                {
                    size_t now = 0;
                    const unsigned char *bytes = litryn_editor_session_bytes(split, &now);
                    CHECK(braces_kept(source, length, bytes, now));
                    CHECK(litryn_editor_session_prepare(split, &split_report) == LITRYN_OK &&
                          split_report.phase == LITRYN_LIVE_READY &&
                          equals_cold(split, &split_report));
                }
                litryn_editor_session_destroy(split);
            }
            if (committed)
            {
                size_t now = 0;
                const unsigned char *bytes = litryn_editor_session_bytes(session, &now);
                size_t at = 0;
                while (at < length && bytes[at] == (unsigned char)source[at])
                    ++at;
                CHECK(now == length + 1 && bytes[at] == 'X' &&
                      !memcmp(bytes + at + 1, source + at, length - at));
                before |= at == lead;
                after |= at == trail;
                edge[0] = at == lead && edge[0] == SIZE_MAX ? i : edge[0];
                edge[1] = at == trail && edge[1] == SIZE_MAX ? i : edge[1];
                CHECK(braces_kept(source, length, bytes, now));
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            }
            litryn_editor_session_destroy(session);
        }
        if (!before || !after)
            fprintf(stderr, "block in paragraph: row %zu typed before %d after %d\n", row,
                    (int)before, (int)after);
        CHECK(before && after);
        /* Delete at the end of the text before the block and Backspace at the start of the text
         * after it (to the nearest stop across the seam) make an edit equal to cold or refuse with
         * the bytes kept. */
        for (int side = 0; side < 2; ++side)
        {
            CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1990,
                                                          &policy, source, length, NULL, 0, NULL,
                                                          &session) == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
            litryn_native_edit_stop from, other, near = {0};
            bool found = false;
            CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
                  litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK &&
                  litryn_native_edit_stop_get(snap.interaction, geometry.identity, edge[side],
                                              &from) == LITRYN_OK);
            for (size_t k = 0; k < geometry.count * 2; ++k)
            {
                if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, k, &other) !=
                        LITRYN_OK ||
                    (side == 0 ? other.logical <= from.logical : other.logical >= from.logical))
                    continue;
                if (!found ||
                    (side == 0 ? other.logical < near.logical : other.logical > near.logical))
                    near = other;
                found = true;
            }
            CHECK(found);
            bool committed = false;
            CHECK(side == 0 ? range_edit(session, from.logical, from.after, near.logical,
                                         near.after, "", false, 1, &committed)
                            : range_edit(session, near.logical, near.after, from.logical,
                                         from.after, "", false, 1, &committed));
            if (committed)
            {
                size_t now = 0;
                const unsigned char *bytes = litryn_editor_session_bytes(session, &now);
                CHECK(braces_kept(source, length, bytes, now));
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            }
            litryn_editor_session_destroy(session);
        }
        /* A blank line after the block, and removed again; also with no first indent or space
         * before, where only the tags tell the two apart. */
        for (int plain = 0; plain < 2; ++plain)
        {
            char text[1024];
            const char *style = "first-indent:12pt,space-before:6pt";
            const char *at = strstr(source, style);
            CHECK(at && length < sizeof(text));
            /* Without the style's indent and spacing: from its comma. */
            const size_t used = (size_t)(at - source) - (plain ? 1 : 0);
            memcpy(text, source, used);
            const size_t rest = plain ? used + 1 + strlen(style) : used;
            memcpy(text + used, source + rest, length - rest);
            text[used + length - rest] = 0;
            CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1990,
                                                          &policy, text, strlen(text), NULL, 0,
                                                          NULL, &session) == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
            const char *gap = source[trail - 1] == '\n' ? "\nafter." : " after.";
            CHECK(table_source_edit(session, gap, "\n\nafter.", 1, &report));
            CHECK(pdf_equals_cold(session, &report, &policy));
            CHECK(table_source_edit(session, "\n\nafter.", gap, 2, &report));
            CHECK(pdf_equals_cold(session, &report, &policy));
            CHECK(bytes_are(session, text));
            litryn_editor_session_destroy(session);
        }
        CHECK(!memory.live_count);
    }
#undef BP_FIGURE
#undef BP
    return true;
}

/* A heading and a \\block stand alone (LANGUAGE §12): no edit the editor writes leaves text
 * of its paragraph before one or text after it on its line. Beside a heading and a block with
 * text on the line after them, a block between paragraphs, one nested, one in an item and one
 * after a paragraph holding a list, at every caret stop a letter, Enter, Backspace and Delete (and
 * as the session's default a named paragraph style and a composition setting), and as the
 * session's default from every stop to stops ever further on a deletion and a letter typed over
 * the range, each either commits bytes that compose cold, equal to cold with and without reuse,
 * or refuses with the bytes kept: deleting the text on the lines after a heading or a block leaves
 * no `\\space()` after it. One source a case (`row`, of BLOCK_ALONE_ROWS), so the publication
 * session's shards share them. */
#define BLOCK_ALONE_ROWS 7

static bool block_alone_editing(size_t row)
{
#define BA "\\style(x,space-before:6pt)\n\\paginate(s){"
    static const char *const sources[] = {
        BA "Lead.\n\n\\heading{One.}\nAfter.}\n",
        BA "Lead.\n\n\\block(x){One.\n\nTwo.}\n\nAfter.}\n",
        BA "Lead.\n\n\\block(x){One.}\nAfter.}\n",
        BA "Lead.\n\n\\block(x){\\strong{One.}}\nAfter.}\n",
        BA "\\block{Outer.\n\n\\block(x){Inner.}\nAfter.}}\n",
        BA "\\list{\\item{One.\n\n\\block(x){In.}}}\n\nLast.}\n",
        BA "Be \\list{\\item{one}} af.\n\n\\block(x){B.}\n\nLast.}\n",
    };
#undef BA
    _Static_assert(sizeof(sources) / sizeof(*sources) == BLOCK_ALONE_ROWS, "one case a source");
    CHECK(row < BLOCK_ALONE_ROWS);
    litryn_live_native_policy worker = worker_policy(true);
    size_t committed_edits = 0;
    {
        const char *source = sources[row];
        const size_t length = strlen(source);
        for (int mode = 0; mode < 2; ++mode)
        {
            litryn_live_policy policy = session_policy();
            policy.editable = true;
            if (mode)
            {
                policy.native = &worker;
            }
            litryn_editor_session *session;
            litryn_live_report report;
            litryn_live_snapshot snap;
            litryn_native_edit_view geometry;
            CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 2228, &policy,
                                                          source, length, NULL, 0, NULL,
                                                          &session) == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
            CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
                  litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
            const size_t stops = geometry.count * 2;
            litryn_editor_session_destroy(session);
            /* Edits 0-5 at one stop; 6 and 7 from it to every later stop. */
            for (size_t i = 0; i < stops; ++i)
            {
                /* Ranges to stops ever further on, as the session's default. */
                for (size_t j = i; j < (mode ? i + 1 : stops); j += 1 + (j - i))
                {
                    for (int edit = j == i ? 0 : 6; edit < (j != i ? 8 : mode ? 4 : 6); ++edit)
                    {
                        case_line = (int)(row * 100000 + i * 1000 + j * 10 + (size_t)edit);
                        test_allocator_state memory = {0};
                        CHECK(litryn_editor_session_create_with_files(
                                  test_allocator_make(&memory), 2228, &policy, source, length, NULL,
                                  0, NULL, &session) == LITRYN_OK);
                        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                              report.phase == LITRYN_LIVE_READY);
                        CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
                              litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
                        litryn_native_edit_stop from, to;
                        bool committed = false;
                        if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i,
                                                        &from) == LITRYN_OK &&
                            litryn_native_edit_stop_get(snap.interaction, geometry.identity, j,
                                                        &to) == LITRYN_OK)
                        {
                            litryn_live_edit_target caret;
                            CHECK(stop_target(session, from.logical, from.after, &caret));
                            if (edit < 2 || edit >= 6)
                            {
                                CHECK(range_edit(session, from.logical, from.after, to.logical,
                                                 to.after, edit == 1 || edit == 6 ? "" : "X",
                                                 edit == 1, 1, &committed));
                            }
                            else if (edit < 4)
                            {
                                CHECK(key_delete(session, caret, edit == 3, 1, &committed));
                            }
                            else
                            {
                                litryn_editor_command c = {
                                    .sequence = 1,
                                    .revision = litryn_editor_session_state(session).revision,
                                    .kind = edit == 4 ? LITRYN_EDITOR_PARAGRAPH_STYLE
                                                      : LITRYN_EDITOR_PARAGRAPH_COMPOSITION,
                                    .format_visual = true,
                                    .style = "x",
                                    .composition_field = LITRYN_COMPOSITION_HYPHENATION,
                                    .target = caret};
                                litryn_editor_receipt receipt;
                                CHECK(litryn_editor_session_execute(session, &c, &receipt) ==
                                      LITRYN_OK);
                                committed = receipt.status == LITRYN_OK && receipt.update.committed;
                                if (!committed)
                                {
                                    CHECK(bytes_are(session, source));
                                }
                            }
                        }
                        if (committed)
                        {
                            ++committed_edits;
                            size_t now = 0;
                            const unsigned char *bytes = litryn_editor_session_bytes(session, &now);
                            CHECK(braces_kept(source, length, bytes, now));
                            CHECK(mode || composes_cold(session));
                            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                                  report.phase == LITRYN_LIVE_READY &&
                                  equals_cold(session, &report));
                        }
                        litryn_editor_session_destroy(session);
                        CHECK(!memory.live_count);
                    }
                }
            }
        }
    }
    CHECK(committed_edits);
    printf("block alone, source %zu: %zu committed edits, each composing cold\n", row,
           committed_edits);
    puts("PASS beside a \\block standing alone, between paragraphs, nested, in an item and after a "
         "list, every edit at a stop or over a range commits bytes that compose, equal to cold "
         "with and without reuse, or refuses with the bytes kept");
    return true;
}

static bool session_cases(case_selection *selection)
{
    bool passed = true;
    SESSION_CASE(block_content_equal_cold(false));
    SESSION_CASE(block_content_equal_cold(true));
    return passed;
}

/* The publication session's cases (ctest's litryn.publication_session.<subject>.K), in order:
 * editing composed with the native publication stack, each against a cold open. */
static bool publication_cases(case_selection *selection)
{
    bool passed = true;
    SESSION_CASE(quote_typing());
    SESSION_CASE(blocks_inside_paragraph_editing());
    SESSION_CASE(verbatim_indented_editing());
    SESSION_CASE(nested_list_first_editing());
    SESSION_CASE(block_alone_editing(0));
    SESSION_CASE(block_alone_editing(1));
    SESSION_CASE(block_alone_editing(2));
    SESSION_CASE(block_alone_editing(3));
    SESSION_CASE(block_alone_editing(4));
    SESSION_CASE(block_alone_editing(5));
    SESSION_CASE(block_alone_editing(6));
    SESSION_CASE(lane_reading_order());
    SESSION_CASE(heading_keeps_with_list());
    SESSION_CASE(blankline_in_block_typing());
    SESSION_CASE(deletion_before_blankline());
    SESSION_CASE(empty_line_from_source());
    SESSION_CASE(space_kind_editing());
    SESSION_CASE(note_editing(false));
    SESSION_CASE(note_editing(true));
    SESSION_CASE(endnote_edge_editing());
    SESSION_CASE(break_backspace());
    SESSION_CASE(empty_bodies_typing());
    return passed;
}

#undef SESSION_CASE

int main(int argc, char **argv)
{
    test_allocator_state fonts = {0};
    if (!session_fonts(&fonts))
        return 1;
    if (argc == 2 && !strcmp(argv[1], "--blocks"))
    {
        /* Blocks inside paragraphs alone, as the publication run also runs them. */
        bool passed = blocks_inside_paragraph_editing() && verbatim_indented_editing() &&
                      nested_list_first_editing() && block_content_equal_cold(false) &&
                      block_content_equal_cold(true);
        for (size_t row = 0; passed && row < BLOCK_ALONE_ROWS; ++row)
        {
            passed = block_alone_editing(row);
        }
        litryn_font_opentype_destroy(session_native.fonts);
        return passed ? 0 : 1;
    }
    if (argc == 2 && !strcmp(argv[1], "--lanes"))
    {
        /* Up and Down through lanes alone, as the publication run also runs it. */
        const bool passed = lane_reading_order();
        litryn_font_opentype_destroy(session_native.fonts);
        return passed ? 0 : 1;
    }
    return run_case_lists(argc, argv, session_cases, publication_cases, &fonts);
}
