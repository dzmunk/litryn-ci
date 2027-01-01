#include "library.h"
#include "live_session.h"
#include "native_scene.h"
#include "resource_digest.h"
#include "test.h"
#include "test_live_native.h"
#include "test_output_whole.h"
#include "test_png_fixture.h"
#include "text_bytes.h"
#include <string.h>

/* One paginate, s, with the default pages. */
#define STORY(text) "\\paginate(s){" text "}\n"

static const char input[] = "\\command(x, takes: inline){ n=n+1;return doc.content({doc.text(n==1 "
                            "and 'first ' or 'later '),body}) }\n"
                            "\\lua{n=0;}\n"
                            "\n" STORY("\\x{A} / \\x{B}");
static const char repaired_text[] = STORY("Repaired.");
static const char old_text[] = STORY("Old.");
static const char new_text[] = STORY("New text.");
static const char new_short[] = STORY("New.");
static const char plain_text[] = STORY("Text.");
/* A setup that refuses, with a story to evaluate. */
static const char invalid[] = "\\lua{return nil}\n" STORY("x");

/* The whole source replaced by bytes, in one edit. */
static litryn_result replace_source(litryn_live_session *s, litryn_u64 epoch, litryn_u64 revision,
                                    const void *bytes, size_t length, litryn_live_update *out)
{
    const litryn_source_edit edit = {0, litryn_live_get(s).source_length, bytes, length};
    return litryn_live_apply(s, epoch, revision, &edit, 1, out);
}

static bool text_is(const litryn_live_snapshot *s, const char *expected)
{
    litryn_evaluated_snapshot v;
    CHECK(litryn_evaluated_get(s->view, &v) == LITRYN_OK);
    CHECK(v.text_length == strlen(expected));
    CHECK(text_reads(&v.records, 0, expected, v.text_length));
    return true;
}

static bool report_ready(litryn_live_session *s, litryn_u64 generation,
                         const litryn_live_report *reported, litryn_live_snapshot *snapshot)
{
    const litryn_live_report report = *reported;
    if (report.phase != LITRYN_LIVE_READY || report.status != LITRYN_OK)
    {
        fprintf(stderr, "prepare generation=%llu phase=%u status=%u live=%zu peak=%zu\n",
                (unsigned long long)generation, (unsigned)report.phase, (unsigned)report.status,
                litryn_live_get(s).live_bytes, litryn_live_get(s).peak_bytes);
    }
    CHECK(report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    CHECK(litryn_live_snapshot_get(s, true, snapshot) == LITRYN_OK);
    return true;
}

/* A session whose Lua the caller trusts (LANGUAGE §9): its calls run. */
static litryn_result create_trusted(litryn_allocator allocator, litryn_u64 epoch,
                                    const litryn_live_policy *policy, const char *bytes,
                                    size_t length, litryn_live_session **out)
{
    litryn_result r = litryn_live_create(allocator, epoch, policy, bytes, length, out);
    if (r != LITRYN_OK)
    {
        return r;
    }
    /* A source whose frontend refuses reaches no Lua to grant; its refusal is the prepare's. */
    r = litryn_live_trust(*out);
    if (r == LITRYN_ERROR_OUT_OF_MEMORY)
    {
        litryn_live_destroy(*out);
        *out = NULL;
        return r;
    }
    return LITRYN_OK;
}

/* Prepare story s: its snapshot carries the evaluated view text_is reads. */
static bool ready(litryn_live_session *s, litryn_u64 generation, litryn_live_snapshot *snapshot)
{
    const litryn_live_state state = litryn_live_get(s);
    litryn_live_report report;
    CHECK(litryn_live_prepare_story(s, state.epoch, state.revision, generation, "s", &report) ==
          LITRYN_OK);
    return report_ready(s, generation, &report, snapshot);
}

/* Prepare the complete publication: paint and proof facts, no single evaluated view. */
static bool ready_complete(litryn_live_session *s, litryn_u64 generation,
                           litryn_live_snapshot *snapshot)
{
    const litryn_live_state state = litryn_live_get(s);
    litryn_live_report report;
    CHECK(litryn_live_prepare(s, state.epoch, state.revision, generation, &report) == LITRYN_OK);
    return report_ready(s, generation, &report, snapshot);
}

/* Typing into a paragraph or a style keeps a grant, every Lua body's bytes being as they were,
 * though the session digests no Lua for it; editing a Lua body after it lapses the grant, and the
 * bytes it was given for have it again. */
static bool grant_across_typing(void)
{
    static const char bytes[] =
        "\\lua{n=0;}\n\n\\style(a, leading: 12pt)\n" STORY("Alpha.\n\nBeta.");
    litryn_live_policy policy = session_policy();
    test_allocator_state memory = {0};
    litryn_live_session *s = NULL;
    CHECK(litryn_live_create(test_allocator_make(&memory), 1, &policy, bytes, sizeof(bytes) - 1,
                             &s) == LITRYN_OK);
    litryn_live_snapshot snapshot;
    CHECK(ready_complete(s, 1, &snapshot));
    CHECK(!litryn_live_trusted(s) && litryn_live_trust(s) == LITRYN_OK && litryn_live_trusted(s));
    litryn_source_edit edit = {(size_t)(strstr(bytes, "Beta") - bytes) + 2, 0, "x", 1};
    litryn_live_update update = {0};
    CHECK(litryn_live_apply(s, 1, 1, &edit, 1, &update) == LITRYN_OK && update.committed);
    CHECK(litryn_live_get(s).authored_spliced == 1 && litryn_live_trusted(s));
    edit = (litryn_source_edit){(size_t)(strstr(bytes, "12pt") - bytes) + 1, 1, "4", 1};
    CHECK(litryn_live_apply(s, 1, 2, &edit, 1, &update) == LITRYN_OK && update.committed);
    CHECK(litryn_live_get(s).authored_spliced == 2 && litryn_live_trusted(s));
    edit = (litryn_source_edit){(size_t)(strstr(bytes, "n=0") - bytes) + 2, 1, "1", 1};
    CHECK(litryn_live_apply(s, 1, 3, &edit, 1, &update) == LITRYN_OK && update.committed);
    CHECK(!litryn_live_trusted(s));
    edit.insert = "0";
    CHECK(litryn_live_apply(s, 1, 4, &edit, 1, &update) == LITRYN_OK && update.committed);
    CHECK(litryn_live_get(s).authored_spliced == 4 && litryn_live_trusted(s));
    litryn_live_destroy(s);
    CHECK(memory.live_count == 0 && !memory.metadata_error);
    return true;
}

/* A local edit inside a story splices its declaration, and the session says so. The counter names
 * the work done rather than the route taken, so a full lowering cannot pass for an incremental one.
 */
static bool story_edit_work_is_reported(void)
{
    static const char bytes[] = "\n"
                                "\\paginate(a){First words.}\n"
                                "\n"
                                "\n"
                                "\\paginate(b){Second words.}\n";
    litryn_live_policy policy = session_policy();
    litryn_live_session *s = NULL;
    CHECK(litryn_live_create(litryn_allocator_system(), 1, &policy, bytes, sizeof(bytes) - 1, &s) ==
          LITRYN_OK);
    /* The session derives its frontend at the first prepare. */
    litryn_live_snapshot snapshot;
    CHECK(ready_complete(s, 1, &snapshot));
    CHECK(litryn_live_get(s).derived);
    const size_t at = (size_t)(strstr(bytes, "First") - bytes);
    litryn_source_edit edit = {at, 0, "X", 1};
    litryn_live_update update = {0};
    CHECK(litryn_live_apply(s, 1, 1, &edit, 1, &update) == LITRYN_OK && update.committed);
    litryn_live_state state = litryn_live_get(s);
    CHECK(state.authored_spliced == 1 && state.authored_full_lowerings == 0);
    /* Changing the document's configuration still lowers everything. */
    static const char document[] = "\\document(title: \"T\")\n";
    litryn_source_edit first = {0, 0, document, sizeof(document) - 1};
    CHECK(litryn_live_apply(s, 1, 2, &first, 1, &update) == LITRYN_OK && update.committed);
    state = litryn_live_get(s);
    CHECK(state.authored_spliced + state.authored_full_lowerings == 2);
    litryn_live_destroy(s);
    return true;
}

static bool source_is(const litryn_live_session *s, const char *expected)
{
    const litryn_source *source = litryn_live_source(s);
    const size_t length = litryn_source_length(source);
    char bytes[256];
    CHECK(length == strlen(expected) && length < sizeof(bytes) &&
          litryn_source_copy(source, litryn_live_get(s).revision, 0, length, bytes) == LITRYN_OK);
    return !memcmp(bytes, expected, length);
}

/* A planned commitment never writes source that does not parse: emphasis edits with its closing
 * brace misplaced after the blank line, so the inline body runs past its paragraph (incomplete
 * there, LANGUAGE §12), are refused before anything commits, with the bytes, the
 * revision and the update untouched, through the planned and the structural entries alike; the same
 * edits typed in Source commit as written, and the writer's own edits commit through the planned
 * entry. A document already holding a problem takes a plan that adds none. */
static bool planned_commitments_parse(void)
{
    static const char bytes[] = "\\style(b,leading:15pt)\n\\paginate(s){More.\n\n\\endnotes}\n";
    const size_t at = (size_t)(strstr(bytes, "More.") - bytes);
    static const char opening[] = "\\block(b){";
    static const char emphasis[] = "\\emph{";
    const litryn_source_edit misplaced[] = {{at, 0, emphasis, sizeof(emphasis) - 1},
                                            {at + 7, 0, "}", 1}};
    const litryn_source_edit writer[] = {{at, 0, opening, sizeof(opening) - 1},
                                         {at + 5, 0, "}", 1}};
    for (int entry = 0; entry < 2; ++entry)
    {
        litryn_live_policy policy = session_policy();
        litryn_live_session *s = NULL;
        CHECK(litryn_live_create(litryn_allocator_system(), 1, &policy, bytes, sizeof(bytes) - 1,
                                 &s) == LITRYN_OK);
        litryn_live_snapshot snapshot;
        CHECK(ready_complete(s, 1, &snapshot));
        litryn_live_update update = {.revision = 77};
        CHECK((entry ? litryn_live_apply_structural(s, 1, 1, misplaced, 2, &update)
                     : litryn_live_apply_planned(s, 1, 1, misplaced, 2, &update)) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(update.revision == 77 && !update.committed);
        CHECK(litryn_live_get(s).revision == 1 && litryn_live_get(s).derived);
        CHECK(source_is(s, bytes));
        CHECK(litryn_live_apply_planned(s, 1, 1, writer, 2, &update) == LITRYN_OK &&
              update.committed);
        CHECK(source_is(s, "\\style(b,leading:15pt)\n\\paginate(s){\\block(b){More.}\n\n"
                           "\\endnotes}\n"));
        litryn_live_destroy(s);
        /* Typed in Source, the same bytes are written as typed. */
        CHECK(litryn_live_create(litryn_allocator_system(), 1, &policy, bytes, sizeof(bytes) - 1,
                                 &s) == LITRYN_OK);
        CHECK(ready_complete(s, 1, &snapshot));
        CHECK(litryn_live_apply(s, 1, 1, misplaced, 2, &update) == LITRYN_OK && update.committed);
        CHECK(source_is(s, "\\style(b,leading:15pt)\n\\paginate(s){\\emph{More.\n\n}"
                           "\\endnotes}\n"));
        /* Its problem stands; a plan adding none commits beside it, one adding one does not. */
        const litryn_source_edit word = {at + 7, 0, "W", 1};
        CHECK(litryn_live_apply_planned(s, 1, 2, &word, 1, &update) == LITRYN_OK &&
              update.committed);
        static const char heading[] = "\\emph{\\heading{H}} ";
        const litryn_source_edit second = {at, 0, heading, sizeof(heading) - 1};
        CHECK(litryn_live_apply_planned(s, 1, 3, &second, 1, &update) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(litryn_live_get(s).revision == 3);
        litryn_live_destroy(s);
    }
    /* Every allocation the check and the commitment make, failed in turn: out of memory with the
     * bytes, the revision and the update untouched and nothing live, or committed. */
    size_t sites = 0;
    for (size_t fail = 0; fail <= sites; ++fail)
    {
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        litryn_live_session *s = NULL;
        CHECK(litryn_live_create(test_allocator_make(&memory), 1, &policy, bytes, sizeof(bytes) - 1,
                                 &s) == LITRYN_OK);
        litryn_live_snapshot snapshot;
        CHECK(ready_complete(s, 1, &snapshot));
        const size_t before = memory.attempts;
        memory.fail_on_attempt = fail ? before + fail : 0;
        litryn_live_update update = {.revision = 77};
        const litryn_result r = litryn_live_apply_planned(s, 1, 1, writer, 2, &update);
        if (!fail)
        {
            sites = memory.attempts - before;
        }
        memory.fail_on_attempt = 0;
        if (r != LITRYN_OK)
        {
            CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY && update.revision == 77 && !update.committed &&
                  litryn_live_get(s).revision == 1 && source_is(s, bytes));
        }
        else
        {
            CHECK(update.committed && litryn_live_get(s).revision == 2);
        }
        litryn_live_destroy(s);
        CHECK(memory.live_count == 0 && !memory.metadata_error);
    }
    printf("PASS a planned commitment whose bytes would not parse is refused before it commits "
           "(%zu allocation sites)\n",
           sites);
    return true;
}

/* The bytes the bank holds at `path`, and their digest. */
static bool bank_file(const litryn_live_session *s, const char *path, char *out, size_t size,
                      unsigned char digest[32])
{
    const litryn_library_module *module = litryn_library_bank_find(litryn_live_libraries(s), path);
    CHECK(module);
    const litryn_library_view view = litryn_library_module_view(module);
    const size_t length = litryn_source_length(view.source);
    CHECK(length < size && litryn_source_copy(view.source, litryn_source_revision(view.source), 0,
                                              length, out) == LITRYN_OK);
    out[length] = 0;
    memcpy(digest, view.digest, 32);
    return true;
}

/* A book transaction never writes a file that does not parse: its Source's new
 * bytes, and each other file's, are lexed, parsed and lowered on their own before anything
 * commits; a transaction adding a syntax diagnostic to the Source, or a lowering issue (a heading
 * inside a formatting command, LANGUAGE §12) to the other file, is refused with every file, the
 * revision and the update untouched, and the same transaction without them commits both files.
 * An Undo or Redo (replay) restores bytes that were there and is not reparsed. */
static bool book_transactions_parse(void)
{
    static const char book[] = "\\paginate(opening){Opening words.}\n"
                               "\\include(\"ch/one.litryn\")\n";
    static const char chapter[] = "\\paginate(river){The weir.}\n";
    const size_t opening = (size_t)(strstr(book, "words") - book);
    const size_t weir = (size_t)(strstr(chapter, "weir") - chapter);
    const litryn_source_edit source_good = {opening, 0, "first ", 6};
    const litryn_source_edit source_broken = {opening, 0, "\\emph{first ", 12};
    const litryn_source_edit chapter_good = {weir, 0, "old ", 4};
    static const char heading[] = "\\emph{\\heading{H}}";
    const litryn_source_edit chapter_broken = {weir, 0, heading, sizeof(heading) - 1};
    litryn_live_policy policy = session_policy();
    litryn_live_session *s = NULL;
    CHECK(litryn_live_create(litryn_allocator_system(), 1, &policy, book, sizeof(book) - 1, &s) ==
          LITRYN_OK);
    CHECK(litryn_live_library_supply(s, "ch/one.litryn", chapter, sizeof(chapter) - 1) ==
          LITRYN_OK);
    litryn_live_snapshot snapshot;
    CHECK(ready_complete(s, 1, &snapshot));
    char held[256];
    unsigned char digest[32];
    CHECK(bank_file(s, "ch/one.litryn", held, sizeof(held), digest));

    const struct
    {
        const litryn_source_edit *source, *file;
    } refused[] = {{&source_broken, &chapter_good}, {&source_good, &chapter_broken}};

    for (size_t k = 0; k < 2; ++k)
    {
        const litryn_live_file_edit file = {"ch/one.litryn", digest, refused[k].file, 1};
        litryn_live_update update = {.revision = 77};
        CHECK(litryn_live_apply_book(s, 1, 1, refused[k].source, 1, &file, 1, false, &update) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(update.revision == 77 && !update.committed && litryn_live_get(s).revision == 1);
        CHECK(source_is(s, book));
        char now[256];
        unsigned char same[32];
        CHECK(bank_file(s, "ch/one.litryn", now, sizeof(now), same));
        CHECK(!strcmp(now, chapter) && !memcmp(same, digest, 32));
    }
    /* Replayed, the same broken chapter edit is not reparsed. */
    {
        const litryn_live_file_edit file = {"ch/one.litryn", digest, &chapter_broken, 1};
        litryn_live_update update;
        CHECK(litryn_live_apply_book(s, 1, 1, &source_good, 1, &file, 1, true, &update) ==
                  LITRYN_OK &&
              update.committed && litryn_live_get(s).revision == 2);
        litryn_live_destroy(s);
        CHECK(litryn_live_create(litryn_allocator_system(), 1, &policy, book, sizeof(book) - 1,
                                 &s) == LITRYN_OK);
        CHECK(litryn_live_library_supply(s, "ch/one.litryn", chapter, sizeof(chapter) - 1) ==
              LITRYN_OK);
        CHECK(ready_complete(s, 1, &snapshot));
    }
    const litryn_live_file_edit file = {"ch/one.litryn", digest, &chapter_good, 1};
    litryn_live_update update;
    CHECK(litryn_live_apply_book(s, 1, 1, &source_good, 1, &file, 1, false, &update) == LITRYN_OK &&
          update.committed && litryn_live_get(s).revision == 2);
    CHECK(source_is(s, "\\paginate(opening){Opening first words.}\n"
                       "\\include(\"ch/one.litryn\")\n"));
    CHECK(bank_file(s, "ch/one.litryn", held, sizeof(held), digest));
    CHECK(!strcmp(held, "\\paginate(river){The old weir.}\n"));
    litryn_live_destroy(s);
    puts("PASS a book transaction whose Source or other file would not parse is refused before "
         "anything commits; without them it commits both");
    return true;
}

static bool history(void)
{
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    litryn_live_session *s = NULL;
    /* A flowed story is a complete publication with its proof facts. */
    CHECK(litryn_live_create(test_allocator_make(&memory), 73, &policy, input, strlen(input), &s) ==
          LITRYN_OK);
    litryn_live_snapshot first;
    litryn_live_snapshot next;
    /* Untrusted (LANGUAGE §9), the page composes with each call a needs-trust stand-in and
     * nothing is output from it. */
    CHECK(ready_complete(s, 1, &first));
    CHECK(litryn_live_adopt(s, 73, 1, 1, first.publication) == LITRYN_OK);
    litryn_vector facts = {0};
    CHECK(litryn_live_facts(s, 73, 1, first.publication, 16 * 1024 * 1024, &facts) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          !facts.length);
    litryn_native_preflight preflight = {0};
    CHECK(litryn_live_preflight(s, 73, 1, first.publication, &preflight) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_native_preflight_release(&preflight);
    /* Granted, what was composed before the grant still outputs nothing; a new composition does. */
    CHECK(litryn_live_trust(s) == LITRYN_OK);
    CHECK(litryn_live_facts(s, 73, 1, first.publication, 16 * 1024 * 1024, &facts) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(ready_complete(s, 2, &first));
    CHECK(litryn_live_adopt(s, 73, 1, 2, first.publication) == LITRYN_OK);
    CHECK(litryn_live_facts(s, 73, 1, first.publication, 16 * 1024 * 1024, &facts) == LITRYN_OK &&
          facts.length > 0);
    litryn_vector_destroy(&facts);
    litryn_live_destroy(s);
    s = NULL;
    CHECK(create_trusted(test_allocator_make(&memory), 73, &policy, input, strlen(input), &s) ==
          LITRYN_OK);
    CHECK(ready(s, 1, &first) && text_is(&first, "first A / first B"));
    CHECK(litryn_live_adopt(s, 73, 1, 1, first.publication) == LITRYN_OK);
    litryn_live_update update = {.revision = 123};
    CHECK(replace_source(s, 74, 1, "Other", 5, &update) == LITRYN_ERROR_INVALID_ARGUMENT &&
          update.revision == 123);
    CHECK(replace_source(s, 73, 2, "Other", 5, &update) == LITRYN_ERROR_REVISION_MISMATCH &&
          update.revision == 123);
    CHECK(litryn_live_get(s).attempts == 1 && litryn_live_get(s).revision == 1);
    CHECK(ready(s, 2, &next) && text_is(&next, "first A / first B"));
    CHECK(next.publication > first.publication);
    CHECK(replace_source(s, 73, 1, invalid, strlen(invalid), &update) == LITRYN_OK &&
          update.committed && update.derived_status == LITRYN_OK);
    CHECK(litryn_live_get(s).authored_spliced + litryn_live_get(s).authored_full_lowerings == 1);
    CHECK(litryn_live_adopt(s, 73, 1, 2, next.publication) == LITRYN_ERROR_REVISION_MISMATCH);
    litryn_live_discard(s);
    litryn_live_report report;
    /* New Lua bytes lapse the grant; granted again, its setup runs and refuses. */
    CHECK(!litryn_live_trusted(s) && litryn_live_trust(s) == LITRYN_OK);
    /* A semantic refusal reports its document outcome with a refused status. */
    CHECK(litryn_live_prepare(s, 73, 2, 3, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_EVALUATION &&
          report.status == LITRYN_ERROR_INVALID_ARGUMENT &&
          report.document.outcome == LITRYN_DOCUMENT_SETUP);
    /* The selected-story route refuses with the same status and outcome. */
    CHECK(litryn_live_prepare_story(s, 73, 2, 3, "s", &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_EVALUATION &&
          report.status == LITRYN_ERROR_INVALID_ARGUMENT &&
          report.document.outcome == LITRYN_DOCUMENT_SETUP);
    CHECK(text_is(&first, "first A / first B") && first.source_length == strlen(input) &&
          memcmp(first.source, input, strlen(input)) == 0);
    CHECK(replace_source(s, 73, 2, repaired_text, strlen(repaired_text), &update) == LITRYN_OK &&
          update.committed);
    CHECK(ready(s, 4, &next) && text_is(&next, "Repaired."));
    CHECK(litryn_live_adopt(s, 73, 3, 4, next.publication) == LITRYN_OK);
    /* Actual incremental snapshot agrees with a separate canonical session. */
    litryn_live_session *fresh = NULL;
    CHECK(litryn_live_create(test_allocator_make(&memory), 74, &policy, repaired_text,
                             strlen(repaired_text), &fresh) == LITRYN_OK);
    litryn_live_snapshot canonical;
    CHECK(ready(fresh, 1, &canonical) && text_is(&canonical, "Repaired."));
    CHECK(canonical.revision == 1 && next.revision == 3);
    litryn_live_destroy(fresh);
    litryn_live_destroy(s);
    CHECK(memory.live_count == 0 && !memory.metadata_error);
    puts("PASS live session: source revisions, no-op, isolated callbacks, stale adoption, detached "
         "last-good, canonical agreement");
    return true;
}

static bool failures(void)
{
    litryn_live_policy policy = session_policy();
    size_t sites = 0;
    for (size_t fail = 0; fail <= sites; ++fail)
    {
        test_allocator_state memory = {0};
        litryn_live_session *s = NULL;
        CHECK(litryn_live_create(test_allocator_make(&memory), 9, &policy, old_text,
                                 strlen(old_text), &s) == LITRYN_OK);
        litryn_live_snapshot old;
        litryn_live_snapshot candidate;
        CHECK(ready(s, 1, &old));
        CHECK(litryn_live_adopt(s, 9, 1, 1, old.publication) == LITRYN_OK);
        const size_t before = memory.attempts;
        if (fail)
        {
            memory.fail_on_attempt = before + fail;
        }
        litryn_live_update update = {.revision = 123};
        litryn_result r = replace_source(s, 9, 1, new_text, strlen(new_text), &update);
        if (!fail)
        {
            sites = memory.attempts - before;
        }
        if (r != LITRYN_OK)
        {
            CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY && update.revision == 123 &&
                  litryn_live_get(s).revision == 1);
        }
        else
        {
            CHECK(update.committed && update.revision == 2);
        }
        CHECK(text_is(&old, "Old."));
        memory.fail_on_attempt = 0;
        CHECK(replace_source(s, 9, litryn_live_get(s).revision, new_text, strlen(new_text),
                             &update) == LITRYN_OK);
        CHECK(ready(s, 2, &candidate) && text_is(&candidate, "New text."));
        CHECK(text_is(&old, "Old."));
        litryn_live_destroy(s);
        CHECK(memory.live_count == 0 && !memory.metadata_error);
    }
    printf("PASS live source-first allocation sweep: %zu sites and exact retries\n", sites);
    sites = 0;
    for (size_t fail = 0; fail <= sites; ++fail)
    {
        test_allocator_state memory = {0};
        litryn_live_session *s = NULL;
        CHECK(create_trusted(test_allocator_make(&memory), 9, &policy, input, strlen(input), &s) ==
              LITRYN_OK);
        litryn_live_snapshot old;
        CHECK(ready(s, 1, &old));
        CHECK(litryn_live_adopt(s, 9, 1, 1, old.publication) == LITRYN_OK);
        const size_t before = memory.attempts;
        if (fail)
        {
            memory.fail_on_attempt = before + fail;
        }
        litryn_live_report report;
        CHECK(litryn_live_prepare_story(s, 9, 1, 2, "s", &report) == LITRYN_OK);
        if (!fail)
        {
            sites = memory.attempts - before;
        }
        if (fail)
        {
            CHECK(report.phase != LITRYN_LIVE_READY && report.status == LITRYN_ERROR_OUT_OF_MEMORY);
        }
        CHECK(text_is(&old, "first A / first B"));
        memory.fail_on_attempt = 0;
        litryn_live_snapshot retry;
        litryn_live_discard(s);
        CHECK(ready(s, 3, &retry) && text_is(&retry, "first A / first B"));
        litryn_live_destroy(s);
        CHECK(memory.live_count == 0 && !memory.metadata_error);
    }
    printf("PASS live evaluation/projection/serialization allocation sweep: %zu sites and exact "
           "retries\n",
           sites);
    policy.html_bytes = 10;
    litryn_live_session *s = NULL;
    CHECK(litryn_live_create(litryn_allocator_system(), 1, &policy, plain_text, strlen(plain_text),
                             &s) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_live_prepare_story(s, 1, 1, 1, "s", &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_SERIALIZATION && report.status == LITRYN_ERROR_LIMIT);
    litryn_live_destroy(s);
    return true;
}

typedef struct persistent_failure
{
    test_allocator_state memory;
    size_t stop;
} persistent_failure;

static void *fail_allocate(void *user, size_t size, size_t alignment)
{
    persistent_failure *p = user;
    if (p->stop && p->memory.attempts >= p->stop)
    {
        p->memory.fail = true;
    }
    return test_allocator_make(&p->memory).allocate(&p->memory, size, alignment);
}

static void fail_release(void *user, void *memory, size_t size, size_t alignment)
{
    persistent_failure *p = user;
    test_allocator_make(&p->memory).deallocate(&p->memory, memory, size, alignment);
}

static bool unavailable_recovery(void)
{
    bool witnessed = false;
    for (size_t point = 1; point < 40 && !witnessed; ++point)
    {
        persistent_failure memory = {0};
        const litryn_allocator allocator = {&memory, fail_allocate, fail_release};
        const litryn_live_policy policy = session_policy();
        litryn_live_session *s = NULL;
        static const char letters[] = STORY("ABCD");
        const size_t at = (size_t)(strstr(letters, "ABCD") - letters);
        CHECK(litryn_live_create(allocator, 1, &policy, letters, strlen(letters), &s) == LITRYN_OK);
        litryn_live_snapshot old;
        CHECK(ready(s, 1, &old));
        CHECK(litryn_live_adopt(s, 1, 1, 1, old.publication) == LITRYN_OK);
        litryn_source_edit bad[2] = {{at, 3, "x", 1}, {at + 2, 1, "y", 1}};
        litryn_live_update update = {.revision = 99};
        CHECK(litryn_live_apply(s, 1, 1, bad, 2, &update) == LITRYN_ERROR_INVALID_ARGUMENT &&
              update.revision == 99);
        litryn_source_edit edits[2] = {{at, 1, "a", 1}, {at + 3, 1, "d", 1}};
        memory.stop = memory.memory.attempts + point;
        const litryn_result r = litryn_live_apply(s, 1, 1, edits, 2, &update);
        if (r == LITRYN_OK && update.derived_status != LITRYN_OK)
        {
            witnessed = true;
            CHECK(update.committed && !litryn_live_get(s).derived && update.revision == 2);
            char bytes[4];
            CHECK(litryn_source_copy(litryn_live_source(s), 2, at, 4, bytes) == LITRYN_OK &&
                  memcmp(bytes, "aBCd", 4) == 0);
            CHECK(text_is(&old, "ABCD"));
            memory.stop = 0;
            memory.memory.fail = false;
            litryn_live_snapshot repaired;
            CHECK(ready(s, 2, &repaired) && text_is(&repaired, "aBCd"));
        }
        litryn_live_destroy(s);
        CHECK(memory.memory.live_count == 0 && !memory.memory.metadata_error);
    }
    CHECK(witnessed);
    puts("PASS live committed source survives unavailable frontend and canonical retry");
    return true;
}

static bool semantic_retry(void)
{
    size_t sites = 0;
    const litryn_live_policy policy = session_policy();
    for (size_t fail = 0; fail <= sites; ++fail)
    {
        test_allocator_state memory = {0};
        litryn_live_session *s = NULL;
        static const char empty_story[] = STORY("");
        CHECK(litryn_live_create(test_allocator_make(&memory), 17, &policy, empty_story,
                                 strlen(empty_story), &s) == LITRYN_OK);
        litryn_live_snapshot old;
        CHECK(ready(s, 1, &old) && text_is(&old, ""));
        CHECK(litryn_live_adopt(s, 17, 1, 1, old.publication) == LITRYN_OK);
        litryn_live_update update;
        CHECK(replace_source(s, 17, 1, invalid, strlen(invalid), &update) == LITRYN_OK &&
              update.committed);
        CHECK(litryn_live_trust(s) == LITRYN_OK); /* Its setup runs, and refuses. */
        const size_t before = memory.attempts;
        if (fail)
        {
            memory.fail_on_attempt = before + fail;
        }
        litryn_live_report report;
        CHECK(litryn_live_prepare(s, 17, 2, 2, &report) == LITRYN_OK &&
              report.phase != LITRYN_LIVE_READY);
        if (!fail)
        {
            sites = memory.attempts - before;
        }
        else
        {
            CHECK(report.status == LITRYN_ERROR_OUT_OF_MEMORY);
        }
        memory.fail_on_attempt = 0;
        CHECK(litryn_live_prepare(s, 17, 2, 3, &report) == LITRYN_OK &&
              report.status == LITRYN_ERROR_INVALID_ARGUMENT &&
              report.phase == LITRYN_LIVE_EVALUATION &&
              report.document.outcome == LITRYN_DOCUMENT_SETUP);
        CHECK(text_is(&old, "") && old.source_length == strlen(empty_story));
        litryn_live_destroy(s);
        CHECK(!memory.metadata_error && !memory.live_count);
    }
    printf(
        "PASS live semantic refusal retry sweep: %zu sites; empty previous publication retained\n",
        sites);
    return true;
}

static bool creation_failures(void)
{
    const litryn_live_policy policy = session_policy();
    test_allocator_state retained = {0};
    litryn_live_session *old = NULL;
    CHECK(litryn_live_create(test_allocator_make(&retained), 8, &policy, old_text, strlen(old_text),
                             &old) == LITRYN_OK);
    litryn_live_snapshot snapshot;
    CHECK(ready(old, 1, &snapshot));
    size_t sites = 0;
    for (size_t fail = 0; fail <= sites; ++fail)
    {
        test_allocator_state memory = {.fail_on_attempt = fail};
        litryn_live_session *out = old;
        const litryn_result r = litryn_live_create(test_allocator_make(&memory), 9, &policy,
                                                   new_short, strlen(new_short), &out);
        if (!fail)
        {
            CHECK(r == LITRYN_OK);
            sites = memory.attempts;
            litryn_live_destroy(out);
        }
        else
        {
            CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY && out == old && memory.live_count == 0);
        }
        memory.fail_on_attempt = 0;
        CHECK(litryn_live_create(test_allocator_make(&memory), 9, &policy, new_short,
                                 strlen(new_short), &out) == LITRYN_OK);
        litryn_live_snapshot next;
        CHECK(ready(out, 1, &next) && text_is(&next, "New.") && text_is(&snapshot, "Old."));
        litryn_live_destroy(out);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    litryn_live_destroy(old);
    CHECK(!retained.live_count && !retained.metadata_error);
    printf("PASS live creation failure/retry: %zu sites and prior publication\n", sites);
    return true;
}

static bool bounds_and_work(void)
{
    litryn_live_policy policy = session_policy();
    policy.source_bytes = 5;
    policy.edit_bytes = 1;
    policy.edits = 1;
    for (size_t size = 4; size <= 6; ++size)
    {
        litryn_live_session *s = NULL;
        const litryn_result r =
            litryn_live_create(litryn_allocator_system(), 1, &policy, "abcdef", size, &s);
        if (size == 6)
        {
            CHECK(r == LITRYN_ERROR_LIMIT && s == NULL);
            continue;
        }
        CHECK(r == LITRYN_OK);
        litryn_live_update update = {.revision = 77};
        litryn_source_edit edit = {0, 1, "XY", 2};
        CHECK(litryn_live_apply(s, 1, 1, &edit, 1, &update) == LITRYN_ERROR_LIMIT &&
              update.revision == 77 && litryn_live_get(s).revision == 1);
        litryn_source_edit edits[2] = {{0, 1, "A", 1}, {2, 1, "C", 1}};
        CHECK(litryn_live_apply(s, 1, 1, edits, 2, &update) == LITRYN_ERROR_LIMIT &&
              update.revision == 77);
        edit.insert_length = 1;
        CHECK(litryn_live_apply(s, 1, 1, &edit, 1, &update) == LITRYN_OK && update.committed);
        litryn_live_destroy(s);
    }
    policy = session_policy();
    size_t peak = 0;
    for (size_t trial = 0; trial < 4; ++trial)
    {
        if (trial)
        {
            policy.storage_bytes = peak + trial - 2;
        }
        litryn_live_session *s = NULL;
        CHECK(litryn_live_create(litryn_allocator_system(), 1, &policy, plain_text,
                                 strlen(plain_text), &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_live_prepare_story(s, 1, 1, 1, "s", &report) == LITRYN_OK);
        if (trial == 1)
        {
            CHECK(report.status == LITRYN_ERROR_LIMIT && report.phase != LITRYN_LIVE_READY);
        }
        else
        {
            CHECK(report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        }
        if (!trial)
        {
            peak = litryn_live_get(s).peak_bytes;
        }
        litryn_live_destroy(s);
    }
    policy = session_policy();
    for (size_t width = 1; width <= 1000; width *= 10)
    {
        char prose[1001];
        memset(prose, 'a', width);
        prose[width] = '\0';
        char bytes[1200];
        CHECK(snprintf(bytes, sizeof(bytes),
                       "\\command(x){ return doc.text('X') }\n"
                       "\n"
                       "\\paginate(s){%s\n"
                       "\n"
                       "\\x}\n",
                       prose) < (int)sizeof(bytes));
        litryn_live_session *s = NULL;
        CHECK(create_trusted(litryn_allocator_system(), 1, &policy, bytes, strlen(bytes), &s) ==
              LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_live_prepare_story(s, 1, 1, 1, "s", &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        CHECK(report.document.work.callbacks == 1 && report.document.work.replays == 1);
        printf("live work source=%zu callbacks=%zu replays=%zu projection-visits=%zu "
               "projection-bytes=%zu peak=%zu\n",
               strlen(bytes), report.document.work.callbacks, report.document.work.replays,
               report.projection.visits, report.projection.bytes, litryn_live_get(s).peak_bytes);
        litryn_live_destroy(s);
    }
    puts("PASS live independent storage boundary and synchronization/work axes");
    return true;
}

static bool story_staging(void)
{
    const char source[] =
        "\\style(basic,align:justify)\n"
        "\\document(style:basic)\n"
        "\\page(p,width:8in,height:10in,bleed:0in){\n"
        "  \\frame(f,x:1in,y:1in,width:3in,height:2in,inset:0in,gutter:0in,columns:1)\n"
        "  \\frame(g,x:1in,y:3in,width:3in,height:2in,inset:0in,gutter:0in,columns:1)\n"
        "}\n"
        "\\story(a,through:[f]){Alpha}\n"
        "\\story(b,through:[g]){Beta}\n"
        "\n"
        "\n";
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    litryn_live_session *session;
    CHECK(litryn_live_create(test_allocator_make(&memory), 1940, &policy, source,
                             sizeof(source) - 1, &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_live_prepare_story(session, 1940, 1, 1, "a", &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    litryn_live_snapshot first, staged, retained;
    CHECK(litryn_live_snapshot_get(session, true, &first) == LITRYN_OK && text_is(&first, "Alpha"));
    CHECK(litryn_live_snapshot_get(session, false, &retained) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_live_adopt(session, 1940, 1, 2, first.publication) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_live_adopt(session, 1940, 1, 1, first.publication) == LITRYN_OK);
    CHECK(litryn_live_prepare_story(session, 1940, 1, 2, "b", &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    CHECK(litryn_live_snapshot_get(session, true, &staged) == LITRYN_OK &&
          text_is(&staged, "Beta"));
    CHECK(litryn_live_snapshot_get(session, false, &retained) == LITRYN_OK &&
          retained.publication == first.publication && text_is(&retained, "Alpha"));
    CHECK(litryn_live_prepare_story(session, 1940, 1, 3, "a", &report) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_live_discard(session);
    CHECK(litryn_live_adopt(session, 1940, 1, 2, staged.publication) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_live_prepare_story(session, 1940, 1, 3, "b", &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    CHECK(litryn_live_snapshot_get(session, true, &staged) == LITRYN_OK);
    const char *alpha = strstr(source, "Alpha");
    CHECK(alpha);
    const litryn_source_edit edit = {(size_t)(alpha - source), 1, "X", 1};
    litryn_live_update update;
    CHECK(litryn_live_apply(session, 1940, 1, &edit, 1, &update) == LITRYN_OK && update.committed &&
          update.revision == 2);
    CHECK(litryn_live_adopt(session, 1940, 1, 3, staged.publication) ==
          LITRYN_ERROR_REVISION_MISMATCH);
    CHECK(litryn_live_snapshot_get(session, false, &retained) == LITRYN_OK &&
          retained.publication == first.publication && text_is(&retained, "Alpha"));
    litryn_live_discard(session);
    CHECK(litryn_live_prepare_story(session, 1940, 2, 4, "b", &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    CHECK(litryn_live_snapshot_get(session, true, &staged) == LITRYN_OK &&
          text_is(&staged, "Beta"));
    CHECK(litryn_live_adopt(session, 1940, 2, 4, staged.publication) == LITRYN_OK);
    /* edit_operations counts native visual planner attempts; this was a raw
     * checked source batch. Assert its actual committed bytes independently. */
    CHECK(litryn_live_get(session).edit_operations == 0 && litryn_live_get(session).revision == 2 &&
          staged.source_length == sizeof(source) - 1 && staged.source[edit.start] == 'X' &&
          !memcmp(staged.source, source, edit.start) &&
          !memcmp(staged.source + edit.start + 1, source + edit.start + 1,
                  sizeof(source) - 2 - edit.start));
    litryn_vector facts = {0}, refused = {0};
    CHECK(litryn_live_facts(session, 1940, 2, staged.publication, 16 * 1024 * 1024, &refused) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          !refused.data);
    litryn_native_preflight proof_state = {.blocked = 913};
    CHECK(litryn_live_preflight(session, 1940, 2, staged.publication, &proof_state) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          proof_state.blocked == 913);
    CHECK(litryn_live_proof_output(session, 1940, 2, staged.publication, true, SIZE_MAX, 16000000,
                                   NULL, false, &refused) == LITRYN_ERROR_INVALID_ARGUMENT &&
          !refused.data);
    CHECK(ready_complete(session, 5, &first));
    CHECK(litryn_live_facts(session, 1940, 2, first.publication, 16 * 1024 * 1024, &refused) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          !refused.data);
    CHECK(litryn_live_adopt(session, 1940, 2, 5, first.publication) == LITRYN_OK);
    CHECK(ready_complete(session, 6, &staged));
    CHECK(litryn_live_facts(session, 1940, 2, staged.publication, 16 * 1024 * 1024, &refused) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          !refused.data);
    CHECK(litryn_live_facts(session, 1941, 2, first.publication, 16 * 1024 * 1024, &refused) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          !refused.data);
    CHECK(litryn_live_facts(session, 1940, 2, first.publication, 16 * 1024 * 1024, &facts) ==
              LITRYN_OK &&
          facts.length > 56);
    litryn_vector_destroy(&facts);
    CHECK(litryn_live_preflight(session, 1940, 2, first.publication, &proof_state) == LITRYN_OK &&
          !proof_state.blocked);
    CHECK(litryn_live_preflight(session, 1940, 2, staged.publication, &proof_state) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_native_preflight_release(&proof_state);
    CHECK(litryn_live_proof_output(session, 1941, 2, first.publication, true, SIZE_MAX, 16000000,
                                   NULL, false, &refused) == LITRYN_ERROR_INVALID_ARGUMENT &&
          !refused.data);
    CHECK(litryn_live_proof_output(session, 1940, 2, first.publication, true, SIZE_MAX, 16000000,
                                   NULL, false, &facts) == LITRYN_OK &&
          facts.length > 80);
    litryn_vector_destroy(&facts);
    CHECK(litryn_live_adopt(session, 1940, 2, 6, staged.publication) == LITRYN_OK);
    CHECK(litryn_live_proof_output(session, 1940, 2, first.publication, true, SIZE_MAX, 16000000,
                                   NULL, false, &refused) == LITRYN_ERROR_INVALID_ARGUMENT &&
          !refused.data);
    CHECK(litryn_live_facts(session, 1940, 2, first.publication, 16 * 1024 * 1024, &refused) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          !refused.data);
    litryn_live_destroy(session);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

/* Source length stays the caller's allowance; edit-target planning sets no ceiling of its own
 * (DEVELOPMENT "No artificial limits"), so an 8 MB source prepares as a 1 MB one does. */
static bool editable_source_bound(void)
{
    const char *suffixes[] = {
        "\n" STORY("A"),
        "\n\\style(basic,font-family:\"Tinos\")\n\\document(style:basic)\n" STORY("A"), "\n\n"};
    const size_t prefixes[] = {999000, 8000001};
    for (size_t size = 0; size < 2; ++size)
    {
        for (size_t k = 0; k < 3; ++k)
        {
            const size_t prefix = prefixes[size];
            const size_t length = prefix + strlen(suffixes[k]);
            unsigned char *bytes = NULL;
            CHECK(litryn_allocate(litryn_allocator_system(), length, 1, (void **)&bytes) ==
                  LITRYN_OK);
            memset(bytes, 'x', prefix);
            bytes[0] = bytes[1] = '-';
            memcpy(bytes + prefix, suffixes[k], strlen(suffixes[k]));
            test_allocator_state memory = {0};
            litryn_live_policy policy = session_policy();
            policy.source_bytes = 16 * 1048576; /* Caller-selected ordinary source allowance. */
            litryn_live_session *session = NULL;
            CHECK(litryn_live_create(test_allocator_make(&memory), 1981, &policy, bytes, length,
                                     &session) == LITRYN_OK);
            litryn_live_report report;
            if (k == 2)
            {
                /* An empty source has no story, so no text target to plan at either size. */
                CHECK(litryn_live_prepare(session, 1981, 1, 1, &report) == LITRYN_OK);
            }
            else
            {
                CHECK(litryn_live_prepare_story(session, 1981, 1, 1, "s", &report) == LITRYN_OK);
            }
            {
                CHECK(report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
                litryn_live_snapshot candidate;
                CHECK(litryn_live_snapshot_get(session, true, &candidate) == LITRYN_OK &&
                      candidate.source_length == length &&
                      !memcmp(candidate.source, bytes, length) &&
                      (k == 2 || text_is(&candidate, "A")));
            }
            litryn_live_destroy(session);
            litryn_deallocate(litryn_allocator_system(), bytes, length, 1);
            CHECK(!memory.live_count && !memory.metadata_error);
        }
    }
    return true;
}

static const char image_document[] =
    "\\style(basic,align:start)\n"
    "\\document(style:basic)\n"
    "\\page(p,width:8in,height:10in,bleed:0in){\n"
    "  \\frame(f,x:1in,y:1in,width:3in,height:2in,inset:0in,gutter:0in,columns:1)\n"
    "}\n"
    "\\story(a,through:[f]){\\block(composer:line){Current text}}\n"
    "\n";

static litryn_publishing_image live_image_request(void)
{
    /* A new image is asked for with no key: an image has no id (LANGUAGE §3). */
    litryn_publishing_image image = {.page_id = "p",
                                     .specified = LITRYN_PUBLISHING_IMAGE_WIDTH_SET};
    memcpy(image.digest, test_png_digest, sizeof(image.digest));
    for (size_t i = 0; i < 4; ++i)
    {
        image.lengths[i] =
            (litryn_quantity_length){.absolute = {i < 2 ? 1u : 2u, 1, false}, .em = {0, 1, false}};
    }
    return image;
}

static bool current_image(litryn_live_session *s, litryn_publishing_image *out)
{
    CHECK(litryn_live_frontend_prepare(s) == LITRYN_OK);
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), litryn_live_source(s),
                                            (litryn_source_id){11103}, litryn_live_authored(s),
                                            NULL, litryn_live_libraries(s), &graph) == LITRYN_OK &&
          graph.result);
    litryn_publishing_view view;
    CHECK(litryn_publishing_get(graph.result, &view) == LITRYN_OK && view.image_count == 1);
    *out = view.images[0];
    /* Edited by its node, `#N` of this revision, on its page: held here, past the graph, until
     * the next request this makes. */
    static char id[24], page[256];
    CHECK(strlen(view.images[0].page_id) < sizeof(page));
    snprintf(id, sizeof(id), "#%zu", view.images[0].node);
    snprintf(page, sizeof(page), "%s", view.images[0].page_id);
    out->id = id;
    out->page_id = page;
    litryn_publishing_report_destroy(&graph);
    return true;
}

static litryn_result image_commit_refuse(void *user, const litryn_source *source,
                                         const litryn_source_edit *edits, size_t count,
                                         const litryn_live_file_change *files, size_t file_count,
                                         void **ticket)
{
    (void)source;
    (void)edits;
    (void)count;
    (void)files;
    (void)file_count;
    (void)ticket;
    ++*(unsigned *)user;
    return LITRYN_ERROR_OUT_OF_MEMORY;
}

static void image_commit_finish(void *user, void *ticket, bool committed)
{
    (void)ticket;
    (void)committed;
    *(unsigned *)user += 100;
}

static bool image_commit_failure(void)
{
#if LITRYN_NATIVE_RASTER
    test_allocator_state memory = {0};
    unsigned calls = 0;
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    policy.commit =
        (litryn_live_commit_participant){&calls, image_commit_refuse, image_commit_finish};
    litryn_live_session *s = NULL;
    CHECK(litryn_live_create(test_allocator_make(&memory), 776, &policy, image_document,
                             strlen(image_document), &s) == LITRYN_OK);
    /* The graph an image is put in on is held from the first who asks for it. */
    litryn_publishing_report graph;
    CHECK(litryn_live_frontend_prepare(s) == LITRYN_OK &&
          litryn_live_publishing(s, &graph) == LITRYN_OK && graph.result);
    litryn_publishing_report_destroy(&graph);
    const size_t retained = litryn_live_get(s).live_bytes;
    litryn_publishing_image request = live_image_request();
    litryn_live_update update = {.revision = 123};
    CHECK(litryn_live_image_apply(s, 776, 1, LITRYN_PUBLISHING_IMAGE_CREATE, &request,
                                  test_png_bytes, sizeof(test_png_bytes), &update, true,
                                  LITRYN_FORM_EXACT, NULL) == LITRYN_ERROR_OUT_OF_MEMORY &&
          calls == 1 && update.revision == 123 && litryn_live_get(s).revision == 1 &&
          litryn_live_get(s).live_bytes == retained);
    CHECK(litryn_live_image_apply(s, 776, 1, LITRYN_PUBLISHING_IMAGE_CREATE, &request, NULL, 0,
                                  &update, true, LITRYN_FORM_EXACT,
                                  NULL) == LITRYN_ERROR_INVALID_ARGUMENT &&
          calls == 1);
    litryn_live_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
#else
    (void)image_commit_refuse;
    (void)image_commit_finish;
#endif
    return true;
}

static bool image_acquisition(void)
{
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    test_allocator_state memory = {0};
    litryn_live_session *s = NULL;
    CHECK(litryn_live_create(test_allocator_make(&memory), 773, &policy, image_document,
                             strlen(image_document), &s) == LITRYN_OK);
    litryn_live_update update = {.revision = 123};
    litryn_publishing_image request = live_image_request();
    /* Even a difference in the last byte must give another project file. */
    char original[LITRYN_PUBLISHING_RESOURCE_PATH_SIZE];
    char alternate[sizeof(original)];
    litryn_publishing_resource_path(request.digest, LITRYN_PUBLISHING_PNG, original,
                                    sizeof(original));
    CHECK(!strcmp(original,
                  "images/27f45f710ae1d156a4710b694c25f2774f8475b8817d9d690afe2716a81ab019.png"));
    request.digest[31] ^= 1;
    litryn_publishing_resource_path(request.digest, LITRYN_PUBLISHING_PNG, alternate,
                                    sizeof(alternate));
    CHECK(strcmp(original, alternate));
    request.digest[31] ^= 1;
    CHECK(litryn_live_image_apply(s, 773, 2, LITRYN_PUBLISHING_IMAGE_CREATE, &request,
                                  test_png_bytes, sizeof(test_png_bytes), &update, true,
                                  LITRYN_FORM_EXACT, NULL) == LITRYN_ERROR_REVISION_MISMATCH &&
          update.revision == 123);
    CHECK(litryn_live_image_apply(s, 999, 1, LITRYN_PUBLISHING_IMAGE_CREATE, &request,
                                  test_png_bytes, sizeof(test_png_bytes), &update, true,
                                  LITRYN_FORM_EXACT, NULL) == LITRYN_ERROR_INVALID_ARGUMENT &&
          update.revision == 123);
    request.digest[0] ^= 1;
    CHECK(litryn_live_image_apply(s, 773, 1, LITRYN_PUBLISHING_IMAGE_CREATE, &request,
                                  test_png_bytes, sizeof(test_png_bytes), &update, true,
                                  LITRYN_FORM_EXACT, NULL) == LITRYN_ERROR_INVALID_ARGUMENT &&
          update.revision == 123);
    request.digest[0] ^= 1;
    /* A placement that cannot be materialized refuses before anything commits: two lengths are a
     * group's box. */
    request.specified = LITRYN_PUBLISHING_IMAGE_WIDTH_SET | LITRYN_PUBLISHING_IMAGE_HEIGHT_SET;
    CHECK(litryn_live_image_apply(s, 773, 1, LITRYN_PUBLISHING_IMAGE_CREATE, &request,
                                  test_png_bytes, sizeof(test_png_bytes), &update, true,
                                  LITRYN_FORM_EXACT, NULL) == LITRYN_ERROR_INVALID_ARGUMENT &&
          update.revision == 123);
    request.specified = LITRYN_PUBLISHING_IMAGE_WIDTH_SET;
#if !LITRYN_NATIVE_RASTER
    CHECK(litryn_live_image_apply(s, 773, 1, LITRYN_PUBLISHING_IMAGE_CREATE, &request,
                                  test_png_bytes, sizeof(test_png_bytes), &update, true,
                                  LITRYN_FORM_EXACT, NULL) == LITRYN_ERROR_INVALID_ARGUMENT &&
          update.revision == 123);
    /* Without a PNG provider no image's file can be supplied: its source still imports. */
    const char declared[] = "\\page(p,width:8in,height:10in,bleed:0in){\n"
                            "  "
                            "\\image(\"images/27f45f710ae1d156.png\",x:1in,y:1in,width:2in)\n"
                            "}\n"
                            "\n";
    CHECK(replace_source(s, 773, 1, declared, sizeof(declared) - 1, &update) == LITRYN_OK &&
          update.committed && update.revision == 2);
    const char undeclared[] = "\\page(p,width:8in,height:10in,bleed:0in){\n}\n";
    CHECK(replace_source(s, 773, 2, undeclared, sizeof(undeclared) - 1, &update) == LITRYN_OK &&
          update.committed && update.revision == 3);
#else
    CHECK(litryn_live_image_apply(s, 773, 1, LITRYN_PUBLISHING_IMAGE_CREATE, &request,
                                  test_png_bytes, sizeof(test_png_bytes), &update, true,
                                  LITRYN_FORM_EXACT, NULL) == LITRYN_OK &&
          update.committed && update.revision == 2 && update.derived_status == LITRYN_OK);
    CHECK(current_image(s, &request) && request.specified == LITRYN_PUBLISHING_IMAGE_WIDTH_SET);
    litryn_live_snapshot candidate;
    CHECK(ready_complete(s, 1, &candidate));
    CHECK(candidate.source_length == litryn_source_length(litryn_live_source(s)) &&
          candidate.html_length > 0);
    CHECK(litryn_live_adopt(s, 773, 2, 1, candidate.publication) == LITRYN_OK);
    litryn_vector whole;
    CHECK(snapshot_whole(&candidate, &whole));
    const bool image_painted = whole_count(&whole, "data:image/png;base64,iVBORw0KGgo") > 0;
    litryn_vector_destroy(&whole);
    CHECK(image_painted);
    const size_t retained = litryn_live_get(s).live_bytes;
    CHECK(litryn_live_image_apply(s, 773, 2, LITRYN_PUBLISHING_IMAGE_UPDATE, &request,
                                  test_png_bytes, sizeof(test_png_bytes), &update, true,
                                  LITRYN_FORM_EXACT, NULL) == LITRYN_OK &&
          !update.committed && update.revision == 2 && litryn_live_get(s).live_bytes == retained);
    /* Exact resource bytes remain owned after source removal/reintroduction;
     * this is a lifetime control, not a substitute for the editor journal test. */
    char with_image[2048];
    const size_t length = litryn_source_length(litryn_live_source(s));
    CHECK(length < sizeof(with_image) &&
          litryn_source_copy(litryn_live_source(s), 2, 0, length, with_image) == LITRYN_OK);
    const char without_image[] = "\\page(p,width:8in,height:10in){\n}\n";
    CHECK(replace_source(s, 773, 2, without_image, sizeof(without_image) - 1, &update) ==
              LITRYN_OK &&
          update.committed && update.revision == 3);
    CHECK(replace_source(s, 773, 3, with_image, length, &update) == LITRYN_OK && update.committed &&
          update.revision == 4);
    CHECK(ready_complete(s, 2, &candidate) && candidate.revision == 4);
    litryn_live_discard(s);
    /* A clean session has exact source but lacks this resource. The image stands in, left out
     * and listed as missing, with the source kept, and explicit acquisition repairs at the same
     * revision without fabricating a source/history edit. */
    litryn_live_session *fresh = NULL;
    CHECK(litryn_live_create(test_allocator_make(&memory), 774, &policy, with_image, length,
                             &fresh) == LITRYN_OK);
    litryn_live_report report;
    const litryn_result missing = litryn_live_prepare(fresh, 774, 1, 1, &report);
    const litryn_publishing_dependency *listed = NULL;
    CHECK(missing == LITRYN_OK && report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY &&
          litryn_live_composed_missing(fresh, 1, &listed) == 1 &&
          listed[0].kind == LITRYN_PUBLISHING_DEPENDENCY_MISSING);
    litryn_live_discard(fresh);
    /* The source says where the bytes are; supplying that file is the repair. */
    char located[LITRYN_PUBLISHING_RESOURCE_PATH_SIZE];
    litryn_publishing_resource_path(request.digest, LITRYN_PUBLISHING_PNG, located,
                                    sizeof(located));
    CHECK(litryn_live_library_supply(fresh, located, test_png_bytes, sizeof(test_png_bytes)) ==
          LITRYN_OK);
    CHECK(ready_complete(fresh, 2, &candidate) && candidate.revision == 1 &&
          candidate.source_length == length && !memcmp(candidate.source, with_image, length));
    litryn_live_destroy(fresh);
#endif
    litryn_live_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    puts("PASS image acquisition identity/placement refusal, exact bank lifetime and resource "
         "repair");
    return true;
}

/* A click's image: no length, its natural size read from the decoded file's header. */
static bool image_natural_acquisition(void)
{
#if LITRYN_NATIVE_RASTER
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    litryn_live_session *s = NULL;
    CHECK(litryn_live_create(litryn_allocator_system(), 777, &policy, image_document,
                             strlen(image_document), &s) == LITRYN_OK);
    litryn_publishing_image request = live_image_request();
    request.specified = 0;
    litryn_live_update update;
    CHECK(litryn_live_image_apply(s, 777, 1, LITRYN_PUBLISHING_IMAGE_CREATE, &request,
                                  test_png_bytes, sizeof(test_png_bytes), &update, true,
                                  LITRYN_FORM_EXACT, NULL) == LITRYN_OK &&
          update.committed && update.derived_status == LITRYN_OK);
    char text[2048];
    const size_t length = litryn_source_length(litryn_live_source(s));
    CHECK(length < sizeof(text) &&
          litryn_source_copy(litryn_live_source(s), 2, 0, length, text) == LITRYN_OK);
    text[length] = 0;
    CHECK(strstr(text, ".png\",x:72pt,y:72pt)") != NULL);
    CHECK(current_image(s, &request) && request.specified == 0);
    litryn_live_destroy(s);
    puts("PASS an image placed at its natural size writes no length and paints");
#endif
    return true;
}

/* A JPEG is acquired as a PNG is: its project path ends .jpg and it paints. A truncated one, or
 * one rotated by EXIF, is refused before anything commits. */
static bool image_jpeg_acquisition(void)
{
#if LITRYN_NATIVE_RASTER
    static const unsigned char jpeg[] = {
        255, 216, 255, 224, 0,   16,  74,  70,  73,  70,  0,   1,   1,   0,   0,   1,   0,   1,
        0,   0,   255, 219, 0,   67,  0,   16,  11,  12,  14,  12,  10,  16,  14,  13,  14,  18,
        17,  16,  19,  24,  40,  26,  24,  22,  22,  24,  49,  35,  37,  29,  40,  58,  51,  61,
        60,  57,  51,  56,  55,  64,  72,  92,  78,  64,  68,  87,  69,  55,  56,  80,  109, 81,
        87,  95,  98,  103, 104, 103, 62,  77,  113, 121, 112, 100, 120, 92,  101, 103, 99,  255,
        194, 0,   11,  8,   0,   8,   0,   8,   1,   1,   17,  0,   255, 196, 0,   20,  0,   1,
        0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   3,   255, 218,
        0,   8,   1,   1,   0,   0,   0,   1,   63,  255, 196, 0,   21,  16,  1,   1,   0,   0,
        0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   3,   0,   255, 218, 0,   8,
        1,   1,   0,   1,   5,   2,   48,  191, 255, 196, 0,   20,  16,  1,   0,   0,   0,   0,
        0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   255, 218, 0,   8,   1,   1,
        0,   6,   63,  2,   127, 255, 196, 0,   21,  16,  1,   1,   0,   0,   0,   0,   0,   0,
        0,   0,   0,   0,   0,   0,   0,   0,   0,   97,  255, 218, 0,   8,   1,   1,   0,   1,
        63,  33,  131, 255, 218, 0,   8,   1,   1,   0,   0,   0,   16,  255, 0,   255, 196, 0,
        21,  16,  1,   1,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,
        0,   49,  255, 218, 0,   8,   1,   1,   0,   1,   63,  16,  139, 255, 217};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    litryn_live_session *s = NULL;
    CHECK(litryn_live_create(litryn_allocator_system(), 778, &policy, image_document,
                             strlen(image_document), &s) == LITRYN_OK);
    /* The file ends in bytes after its EOI, a camera's trailer: they are the file's. */
    unsigned char file[sizeof(jpeg) + 8];
    memcpy(file, jpeg, sizeof(jpeg));
    memcpy(file + sizeof(jpeg), "trailer!", 8);
    litryn_publishing_image request = live_image_request();
    request.specified = 0;
    litryn_live_update update;
    /* Truncated, with its own digest: refused, no source change, no file. */
    CHECK(litryn_resource_digest(jpeg, sizeof(jpeg) - 9, request.digest) == LITRYN_OK);
    CHECK(litryn_live_image_apply(s, 778, 1, LITRYN_PUBLISHING_IMAGE_CREATE, &request, jpeg,
                                  sizeof(jpeg) - 9, &update, true, LITRYN_FORM_EXACT,
                                  NULL) != LITRYN_OK);
    CHECK(litryn_source_revision(litryn_live_source(s)) == 1);
    CHECK(litryn_resource_digest(file, sizeof(file), request.digest) == LITRYN_OK);
    CHECK(litryn_live_image_apply(s, 778, 1, LITRYN_PUBLISHING_IMAGE_CREATE, &request, file,
                                  sizeof(file), &update, true, LITRYN_FORM_EXACT,
                                  NULL) == LITRYN_OK &&
          update.committed && update.derived_status == LITRYN_OK);
    char text[2048];
    const size_t length = litryn_source_length(litryn_live_source(s));
    CHECK(length < sizeof(text) &&
          litryn_source_copy(litryn_live_source(s), 2, 0, length, text) == LITRYN_OK);
    text[length] = 0;
    char located[LITRYN_PUBLISHING_RESOURCE_PATH_SIZE];
    litryn_publishing_resource_path(request.digest, LITRYN_PUBLISHING_JPEG, located,
                                    sizeof(located));
    CHECK(strstr(located, ".jpg") && strstr(text, located) &&
          strstr(text, ".jpg\",x:72pt,y:72pt") != NULL);
    litryn_library_asset asset;
    CHECK(litryn_library_bank_asset(litryn_live_libraries(s), located, &asset) &&
          asset.length == sizeof(file) && !memcmp(asset.bytes, file, sizeof(file)));
    CHECK(current_image(s, &request) && request.specified == 0);
    litryn_live_destroy(s);
    /* A file at the planned name is still the user's file, even when it differs only by
     * the camera trailer. Refusal leaves the source, file and output untouched. */
    CHECK(litryn_live_create(litryn_allocator_system(), 778, &policy, image_document,
                             strlen(image_document), &s) == LITRYN_OK);
    CHECK(litryn_live_library_supply(s, located, jpeg, sizeof(jpeg)) == LITRYN_OK);
    update.revision = 123;
    request = live_image_request();
    CHECK(litryn_resource_digest(file, sizeof(file), request.digest) == LITRYN_OK);
    CHECK(litryn_live_image_apply(s, 778, 1, LITRYN_PUBLISHING_IMAGE_CREATE, &request, file,
                                  sizeof(file), &update, true, LITRYN_FORM_EXACT,
                                  NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(update.revision == 123 && litryn_source_revision(litryn_live_source(s)) == 1);
    CHECK(litryn_library_bank_asset(litryn_live_libraries(s), located, &asset) &&
          asset.length == sizeof(jpeg) && !memcmp(asset.bytes, jpeg, sizeof(jpeg)));
    litryn_live_destroy(s);
    puts("PASS a JPEG is acquired at a .jpg path and paints, its file kept whole with the bytes "
         "after its EOI; a truncated one is refused");
#endif
    return true;
}

/* A PDF acquired by the image tool: its first page's crop box placed at its natural size, the
 * file kept at a .pdf path; one whose first page has annotations, or that is no PDF behind its
 * header, refused with no source change and no file. */
static bool image_pdf_acquisition(void)
{
#if LITRYN_NATIVE_RASTER
    static char pdf[1024];
    static char annotated[1024];
    const char *pages[2] = {"", "/Annots [1 0 R]"};
    char *files[2] = {pdf, annotated};
    size_t sizes[2];
    for (size_t f = 0; f < 2; ++f)
    {
        char page[160];
        snprintf(page, sizeof(page),
                 "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 300 200] /CropBox [0 0 144 72] %s "
                 ">>",
                 pages[f]);
        const char *objects[3] = {"<< /Type /Catalog /Pages 2 0 R >>",
                                  "<< /Type /Pages /Kids [3 0 R] /Count 1 >>", page};
        size_t offsets[4] = {0};
        int n = snprintf(files[f], 1024, "%%PDF-1.4\n");
        for (size_t k = 0; k < 3; ++k)
        {
            offsets[k + 1] = (size_t)n;
            n += snprintf(files[f] + n, 1024 - (size_t)n, "%zu 0 obj\n%s\nendobj\n", k + 1,
                          objects[k]);
        }
        const int xref = n;
        n += snprintf(files[f] + n, 1024 - (size_t)n, "xref\n0 4\n0000000000 65535 f \n");
        for (size_t k = 1; k <= 3; ++k)
        {
            n += snprintf(files[f] + n, 1024 - (size_t)n, "%010zu 00000 n \n", offsets[k]);
        }
        n += snprintf(files[f] + n, 1024 - (size_t)n,
                      "trailer\n<< /Size 4 /Root 1 0 R >>\nstartxref\n%d\n%%%%EOF\n", xref);
        CHECK(n > 0 && n < 1024);
        sizes[f] = (size_t)n;
    }
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    litryn_live_session *s = NULL;
    CHECK(litryn_live_create(litryn_allocator_system(), 779, &policy, image_document,
                             strlen(image_document), &s) == LITRYN_OK);
    litryn_publishing_image request = live_image_request();
    request.specified = 0;
    litryn_live_update update;
    static const char broken[] = "%PDF-1.4\nno structure at all\n";
    CHECK(litryn_resource_digest((const unsigned char *)broken, sizeof(broken) - 1,
                                 request.digest) == LITRYN_OK);
    CHECK(litryn_live_image_apply(s, 779, 1, LITRYN_PUBLISHING_IMAGE_CREATE, &request, broken,
                                  sizeof(broken) - 1, &update, true, LITRYN_FORM_EXACT,
                                  NULL) != LITRYN_OK);
    CHECK(litryn_resource_digest((const unsigned char *)annotated, sizes[1], request.digest) ==
          LITRYN_OK);
    CHECK(litryn_live_image_apply(s, 779, 1, LITRYN_PUBLISHING_IMAGE_CREATE, &request, annotated,
                                  sizes[1], &update, true, LITRYN_FORM_EXACT, NULL) != LITRYN_OK);
    CHECK(litryn_source_revision(litryn_live_source(s)) == 1);
    CHECK(litryn_resource_digest((const unsigned char *)pdf, sizes[0], request.digest) ==
          LITRYN_OK);
    CHECK(litryn_live_image_apply(s, 779, 1, LITRYN_PUBLISHING_IMAGE_CREATE, &request, pdf,
                                  sizes[0], &update, true, LITRYN_FORM_EXACT, NULL) == LITRYN_OK &&
          update.committed && update.derived_status == LITRYN_OK);
    char text[2048];
    const size_t length = litryn_source_length(litryn_live_source(s));
    CHECK(length < sizeof(text) &&
          litryn_source_copy(litryn_live_source(s), 2, 0, length, text) == LITRYN_OK);
    text[length] = 0;
    char located[LITRYN_PUBLISHING_RESOURCE_PATH_SIZE];
    litryn_publishing_resource_path(request.digest, LITRYN_PUBLISHING_PDF, located,
                                    sizeof(located));
    CHECK(strstr(located, ".pdf") && strstr(text, located) &&
          strstr(text, ".pdf\",x:72pt,y:72pt") != NULL);
    litryn_library_asset asset;
    CHECK(litryn_library_bank_asset(litryn_live_libraries(s), located, &asset) &&
          asset.length == sizes[0] && !memcmp(asset.bytes, pdf, sizes[0]));
    CHECK(current_image(s, &request) && request.specified == 0);
    litryn_live_destroy(s);
    /* An image showing page 2 of a PDF whose page 1 has annotations moves: its placement is
     * checked at page 2's size, and its pdf-page stays. */
    static char two[1536];
    {
        const char *objects[4] = {
            "<< /Type /Catalog /Pages 2 0 R >>", "<< /Type /Pages /Kids [3 0 R 4 0 R] /Count 2 >>",
            "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 72 72] /Annots [1 0 R] >>",
            "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 144 72] >>"};
        size_t offsets[5] = {0};
        int n = snprintf(two, sizeof(two), "%%PDF-1.4\n");
        for (size_t k = 0; k < 4; ++k)
        {
            offsets[k + 1] = (size_t)n;
            n += snprintf(two + n, sizeof(two) - (size_t)n, "%zu 0 obj\n%s\nendobj\n", k + 1,
                          objects[k]);
        }
        const int xref = n;
        n += snprintf(two + n, sizeof(two) - (size_t)n, "xref\n0 5\n0000000000 65535 f \n");
        for (size_t k = 1; k <= 4; ++k)
        {
            n += snprintf(two + n, sizeof(two) - (size_t)n, "%010zu 00000 n \n", offsets[k]);
        }
        n += snprintf(two + n, sizeof(two) - (size_t)n,
                      "trailer\n<< /Size 5 /Root 1 0 R >>\nstartxref\n%d\n%%%%EOF\n", xref);
        CHECK(n > 0 && (size_t)n < sizeof(two));
        sizes[0] = (size_t)n;
    }
    static const char placed[] =
        "\\style(basic,align:start)\n"
        "\\document(style:basic)\n"
        "\\page(p,width:8in,height:10in,bleed:0in){\n"
        "  \\image(\"art/two.pdf\",x:1in,y:1in,pdf-page:2)\n"
        "  \\frame(f,x:1in,y:4in,width:3in,height:2in,inset:0in,gutter:0in,columns:1)\n"
        "}\n"
        "\\story(a,through:[f]){\\block(composer:line){Current text}}\n";
    CHECK(litryn_live_create(litryn_allocator_system(), 780, &policy, placed, strlen(placed), &s) ==
          LITRYN_OK);
    CHECK(litryn_live_library_supply(s, "art/two.pdf", two, sizes[0]) == LITRYN_OK);
    CHECK(current_image(s, &request));
    request.lengths[0] = (litryn_quantity_length){.absolute = {2, 1, false}, .em = {0, 1, false}};
    const litryn_u64 before = litryn_source_revision(litryn_live_source(s));
    CHECK(litryn_live_image_apply(s, 780, before, LITRYN_PUBLISHING_IMAGE_UPDATE, &request, NULL, 0,
                                  &update, true, LITRYN_FORM_EXACT, NULL) == LITRYN_OK &&
          update.committed && update.derived_status == LITRYN_OK);
    const size_t moved = litryn_source_length(litryn_live_source(s));
    CHECK(moved < sizeof(text) &&
          litryn_source_copy(litryn_live_source(s), before + 1, 0, moved, text) == LITRYN_OK);
    text[moved] = 0;
    CHECK(strstr(text, "\\image(\"art/two.pdf\",x:2in,y:1in,pdf-page:2)") != NULL);
    litryn_live_destroy(s);
    puts("PASS a PDF is acquired at a .pdf path and places its first page; a damaged one, or one "
         "whose first page has annotations, is refused; one showing page 2 moves at its size");
#endif
    return true;
}

/* An SVG acquired by the image tool: placed at its natural size at a .svg path; one with text,
 * or one that does not read, refused with no source change and no file. */
static bool image_svg_acquisition(void)
{
#if LITRYN_NATIVE_RASTER
    static const char svg[] = "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"1in\" "
                              "height=\"0.5in\"><circle cx=\"48\" cy=\"24\" r=\"20\"/></svg>";
    static const char text[] = "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"1in\" "
                               "height=\"0.5in\"><text>a</text></svg>";
    static const char broken[] = "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"1in\"";
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    litryn_live_session *s = NULL;
    CHECK(litryn_live_create(litryn_allocator_system(), 781, &policy, image_document,
                             strlen(image_document), &s) == LITRYN_OK);
    litryn_publishing_image request = live_image_request();
    request.specified = 0;
    litryn_live_update update;
    const char *const refused[2] = {text, broken};
    for (size_t k = 0; k < 2; ++k)
    {
        CHECK(litryn_resource_digest((const unsigned char *)refused[k], strlen(refused[k]),
                                     request.digest) == LITRYN_OK);
        CHECK(litryn_live_image_apply(s, 781, 1, LITRYN_PUBLISHING_IMAGE_CREATE, &request,
                                      refused[k], strlen(refused[k]), &update, true,
                                      LITRYN_FORM_EXACT, NULL) != LITRYN_OK);
    }
    CHECK(litryn_source_revision(litryn_live_source(s)) == 1);
    CHECK(litryn_resource_digest((const unsigned char *)svg, sizeof(svg) - 1, request.digest) ==
          LITRYN_OK);
    CHECK(litryn_live_image_apply(s, 781, 1, LITRYN_PUBLISHING_IMAGE_CREATE, &request, svg,
                                  sizeof(svg) - 1, &update, true, LITRYN_FORM_EXACT,
                                  NULL) == LITRYN_OK &&
          update.committed && update.derived_status == LITRYN_OK);
    char source[2048];
    const size_t length = litryn_source_length(litryn_live_source(s));
    CHECK(length < sizeof(source) &&
          litryn_source_copy(litryn_live_source(s), 2, 0, length, source) == LITRYN_OK);
    source[length] = 0;
    char located[LITRYN_PUBLISHING_RESOURCE_PATH_SIZE];
    litryn_publishing_resource_path(request.digest, LITRYN_PUBLISHING_SVG, located,
                                    sizeof(located));
    CHECK(strstr(located, ".svg") && strstr(source, located) &&
          strstr(source, ".svg\",x:72pt,y:72pt") != NULL);
    litryn_library_asset asset;
    CHECK(litryn_library_bank_asset(litryn_live_libraries(s), located, &asset) &&
          asset.length == sizeof(svg) - 1 && !memcmp(asset.bytes, svg, sizeof(svg) - 1));
    CHECK(current_image(s, &request) && request.specified == 0);
    /* Resized, as a corner's drag writes it: its width, the height following its aspect. */
    request.specified = LITRYN_PUBLISHING_IMAGE_WIDTH_SET;
    request.lengths[2] = (litryn_quantity_length){.absolute = {3, 1, false}, .em = {0, 1, false}};
    const litryn_u64 before = litryn_source_revision(litryn_live_source(s));
    CHECK(litryn_live_image_apply(s, 781, before, LITRYN_PUBLISHING_IMAGE_UPDATE, &request, NULL, 0,
                                  &update, true, LITRYN_FORM_EXACT, NULL) == LITRYN_OK &&
          update.committed && update.derived_status == LITRYN_OK);
    const size_t resized = litryn_source_length(litryn_live_source(s));
    CHECK(resized < sizeof(source) &&
          litryn_source_copy(litryn_live_source(s), before + 1, 0, resized, source) == LITRYN_OK);
    source[resized] = 0;
    CHECK(strstr(source, ".svg\",width:216pt,x:72pt,y:72pt") != NULL);
    litryn_live_destroy(s);
    puts("PASS an SVG is acquired at a .svg path, paints and is resized; one with text, or that "
         "does not read, is refused");
#endif
    return true;
}

static bool image_acquisition_failures(void)
{
#if LITRYN_NATIVE_RASTER
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    size_t sites = 0;
    for (size_t fail = 0; fail <= sites; ++fail)
    {
        test_allocator_state memory = {0};
        litryn_live_session *s = NULL;
        CHECK(litryn_live_create(test_allocator_make(&memory), 775, &policy, image_document,
                                 strlen(image_document), &s) == LITRYN_OK);
        CHECK(litryn_live_frontend_prepare(s) == LITRYN_OK);
        litryn_publishing_image request = live_image_request();
        litryn_live_update update = {.revision = 123};
        const size_t before = memory.attempts;
        memory.fail_on_attempt = fail ? before + fail : 0;
        const litryn_result r = litryn_live_image_apply(
            s, 775, 1, LITRYN_PUBLISHING_IMAGE_CREATE, &request, test_png_bytes,
            sizeof(test_png_bytes), &update, true, LITRYN_FORM_EXACT, NULL);
        if (!fail)
        {
            CHECK(r == LITRYN_OK && update.committed);
            sites = memory.attempts - before;
        }
        memory.fail_on_attempt = 0;
        if (r != LITRYN_OK)
        {
            CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY && update.revision == 123 &&
                  litryn_live_get(s).revision == 1);
            char exact[sizeof(image_document)];
            CHECK(litryn_source_copy(litryn_live_source(s), 1, 0, strlen(image_document), exact) ==
                      LITRYN_OK &&
                  !memcmp(exact, image_document, strlen(image_document)));
            /* A failed import must not make its staged resource available. */
            CHECK(litryn_live_image_apply(s, 775, 1, LITRYN_PUBLISHING_IMAGE_CREATE, &request, NULL,
                                          0, &update, true, LITRYN_FORM_EXACT,
                                          NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
        }
        else
        {
            CHECK(update.committed && update.revision == 2 && current_image(s, &request));
            CHECK(litryn_live_image_apply(s, 775, 2, LITRYN_PUBLISHING_IMAGE_UPDATE, &request, NULL,
                                          0, &update, true, LITRYN_FORM_EXACT, NULL) == LITRYN_OK &&
                  !update.committed);
        }
        litryn_live_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    printf("PASS image acquisition allocation sweep: %zu sites, precommit bank atomicity and "
           "committed resource survival\n",
           sites);
#endif
    return true;
}

/* A fresh session receives its project's files by path: each PNG is decoded once whatever paths
 * hold it, and bytes that are no PNG change neither the files nor the decoded images. */
static bool files_by_path(void)
{
#if LITRYN_NATIVE_RASTER
    const unsigned char source[] = {0xef, 0xbb, 0xbf, '\r', '\n', 0, 0xff, '{'};
    litryn_live_policy policy = session_policy();
    test_allocator_state memory = {0};
    litryn_live_session *s = NULL;
    CHECK(litryn_live_create(test_allocator_make(&memory), 801, &policy, source, sizeof(source),
                             &s) == LITRYN_OK);
    const litryn_library_bank *bank = litryn_live_libraries(s);
    CHECK(litryn_live_resource_count(s) == 0 && !litryn_library_bank_generation(bank));
    CHECK(litryn_live_library_supply(s, "images/a.png", test_png_bytes, sizeof(test_png_bytes)) ==
          LITRYN_OK);
    CHECK(litryn_live_library_supply(s, "images/b.png", test_png_bytes, sizeof(test_png_bytes)) ==
          LITRYN_OK);
    CHECK(litryn_live_resource_count(s) == 1 && litryn_library_bank_asset_count(bank) == 2);
    /* The second independent identity adds only a literal standard sRGB chunk. */
    const unsigned char srgb[] = {0, 0, 0, 1, 's', 'R', 'G', 'B', 0, 0xae, 0xce, 0x1c, 0xe9};
    unsigned char tagged[sizeof(test_png_bytes) + sizeof(srgb)];
    memcpy(tagged, test_png_bytes, 33);
    memcpy(tagged + 33, srgb, sizeof(srgb));
    memcpy(tagged + 33 + sizeof(srgb), test_png_bytes + 33, sizeof(test_png_bytes) - 33);
    CHECK(litryn_live_library_supply(s, "images/c.png", tagged, sizeof(tagged)) == LITRYN_OK);
    CHECK(litryn_live_resource_count(s) == 2);
    const litryn_u64 generation = litryn_library_bank_generation(bank);
    litryn_library_asset held;
    CHECK(litryn_live_library_supply(s, "images/d.png", "x", 1) != LITRYN_OK);
    CHECK(litryn_live_resource_count(s) == 2 &&
          litryn_library_bank_generation(bank) == generation &&
          !litryn_library_bank_asset(bank, "images/d.png", &held));
    CHECK(litryn_library_bank_asset(bank, "images/c.png", &held) && held.length == sizeof(tagged) &&
          !memcmp(held.bytes, tagged, sizeof(tagged)));
    /* Exact source, unparsed and unevaluated. */
    const litryn_live_state state = litryn_live_get(s);
    unsigned char exact[sizeof(source)];
    CHECK(state.revision == 1 && !state.attempts && !state.publications && !state.derived &&
          litryn_source_copy(litryn_live_source(s), 1, 0, sizeof(source), exact) == LITRYN_OK &&
          !memcmp(exact, source, sizeof(source)));
    litryn_live_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    puts("PASS a session's files by path: one decode per bytes, refused bytes change nothing");
#endif
    return true;
}

/* A shape Lua makes in text is drawn on the selected-story route as on the complete one: the
 * story's graph is read again with what its Lua made (litryn_document_semantics_pictures), so
 * the story prepares, its text holding the object, and refuses nothing the complete route draws;
 * an edit to the call's Lua prepares again. */
static bool generated_objects_focused_story(void)
{
    static const char marked[] =
        "\\let(rust: (r: 180, g: 80, b: 40))\n"
        "\\command(mark, inputs: (w: 3mm)){\n"
        "  return doc.content{'M', doc.rectangle{width = w, height = 3 * mm, fill = 'rust'}}\n"
        "}\n"
        "\\paginate(s){Lead \\mark(w: 4mm) tail.}\n";
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    litryn_live_session *s = NULL;
    CHECK(create_trusted(test_allocator_make(&memory), 5, &policy, marked, strlen(marked), &s) ==
          LITRYN_OK);
    litryn_live_snapshot story, whole;
    CHECK(ready(s, 1, &story) && text_is(&story, "Lead M\xEF\xBF\xBC tail."));
    CHECK(litryn_live_adopt(s, 5, 1, 1, story.publication) == LITRYN_OK);
    CHECK(ready_complete(s, 2, &whole));
    CHECK(litryn_live_adopt(s, 5, 1, 2, whole.publication) == LITRYN_OK);
    const size_t at = (size_t)(strstr(marked, "3 * mm") - marked);
    litryn_source_edit edit = {at, 1, "5", 1};
    litryn_live_update update = {0};
    CHECK(litryn_live_apply(s, 5, 1, &edit, 1, &update) == LITRYN_OK && update.committed);
    CHECK(litryn_live_trust(s) == LITRYN_OK);
    CHECK(ready(s, 3, &story) && text_is(&story, "Lead M\xEF\xBF\xBC tail."));
    litryn_live_destroy(s);
    CHECK(memory.live_count == 0 && !memory.metadata_error);
    puts(
        "PASS a shape Lua makes in text is drawn on the selected-story route, before and after its "
        "Lua is edited");
    return true;
}

int main(void)
{
    test_allocator_state fonts = {0};
    if (!session_fonts(&fonts))
        return 1;
    const int result =
        files_by_path() && image_commit_failure() && image_acquisition() &&
                image_acquisition_failures() && image_natural_acquisition() &&
                image_jpeg_acquisition() && image_pdf_acquisition() && image_svg_acquisition() &&
                editable_source_bound() && story_staging() && creation_failures() &&
                story_edit_work_is_reported() && grant_across_typing() &&
                planned_commitments_parse() && book_transactions_parse() && history() &&
                failures() && unavailable_recovery() && semantic_retry() && bounds_and_work() &&
                generated_objects_focused_story()
            ? 0
            : 1;
    litryn_font_opentype_destroy(session_native.fonts);
    return result || fonts.live_count || fonts.metadata_error;
}
