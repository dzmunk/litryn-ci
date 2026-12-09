#include "editor_session.h"
#include "native_inspection_packet.h"
#include "native_publication.h"
#include "native_scene.h"
#include "test.h"
#include "test_inspection_read.h"
#include "test_live_native.h"
#include "test_png_fixture.h"
#include "turn_map.h"
#include <math.h>
#include <stdlib.h>

#include <stdio.h>
#include <string.h>

static int case_line; /* The settings case being checked, for its failure message. */

static bool bytes_are(litryn_editor_session *s, const char *expected)
{
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
    if (length != strlen(expected) || memcmp(bytes, expected, length))
        fprintf(stderr, "BYTES line %d\nBYTES want [%s]\nBYTES got  [%.*s]\n", case_line, expected,
                (int)length, (const char *)bytes);
    CHECK(length == strlen(expected) && !memcmp(bytes, expected, length));
    return true;
}

static bool lifecycle(void)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_policy policy = session_policy();
    const char original[] = "\xef\xbb\xbfHello\r\nworld.\rTail\n";
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 42, &policy, original,
                                       sizeof(original) - 1, &s) == LITRYN_OK);
    CHECK(litryn_editor_session_eol(s) == LITRYN_SOURCE_EOL_CRLF);
    const litryn_editor_source_change changes[] = {{0, 5, "Hi", 2}, {6, 11, "earth\nAgain", 11}};
    litryn_editor_command command = {.sequence = 1,
                                     .revision = 1,
                                     .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                     .changes = changes,
                                     .count = 2};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    CHECK(receipt.update.committed && receipt.update.revision == 2);
    CHECK(bytes_are(s, "\xef\xbb\xbfHi\r\nearth\r\nAgain.\rTail\n"));
    CHECK(litryn_editor_session_history(s).steps == 1);
    CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK && receipt.replayed);
    CHECK(litryn_editor_session_state(s).revision == 2 &&
          litryn_editor_session_history(s).steps == 1);
    command.revision = 2;
    CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_ERROR_REVISION_MISMATCH);
    command = (litryn_editor_command){.sequence = 2, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
    CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    CHECK(bytes_are(s, original) && receipt.update.revision == 3);
    command = (litryn_editor_command){.sequence = 3, .revision = 3, .kind = LITRYN_EDITOR_REDO};
    CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    CHECK(bytes_are(s, "\xef\xbb\xbfHi\r\nearth\r\nAgain.\rTail\n"));
    litryn_editor_source_change malformed = {0, 0, "\\lua{error('broken')}", 21};
    command = (litryn_editor_command){.sequence = 4,
                                      .revision = 4,
                                      .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                      .changes = &malformed,
                                      .count = 1};
    CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    CHECK(receipt.update.committed && litryn_editor_session_history(s).steps == 2);
    litryn_live_report report;
    /* Untrusted it composes (root text refuses here), running nothing. */
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase != LITRYN_LIVE_READY);
    command = (litryn_editor_command){.sequence = 5, .revision = 5, .kind = LITRYN_EDITOR_TRUST};
    CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase != LITRYN_LIVE_READY);
    CHECK(litryn_editor_session_state(s).revision == 5);
    command = (litryn_editor_command){.sequence = 6, .revision = 5, .kind = LITRYN_EDITOR_UNDO};
    CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    CHECK(bytes_are(s, "\xef\xbb\xbfHi\r\nearth\r\nAgain.\rTail\n"));
    /* Old accepted request is never executed again, including after eviction. */
    for (litryn_u64 i = 7; i < 18; ++i)
    {
        command = (litryn_editor_command){
            .sequence = i, .revision = 6, .kind = LITRYN_EDITOR_SOURCE_EDIT};
        CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
              !receipt.update.committed);
    }
    command = (litryn_editor_command){.sequence = 2, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
    CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_ERROR_REVISION_MISMATCH);
    CHECK(litryn_editor_session_history(s).cursor == 1);
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

/* The current page shows its Lua calls' stand-ins exactly when a cold session over the same bytes,
 * trusted or not, does; trusted, its facts equal the cold session's. */
static bool same_as_cold(litryn_editor_session *s, bool trusted,
                         const litryn_live_report *warm_report)
{
    size_t length = 0;
    const unsigned char *source = litryn_editor_session_bytes(s, &length);
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    litryn_editor_session *cold = NULL;
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 9, &policy,
                                       (const char *)source, length, &cold) == LITRYN_OK);
    litryn_editor_receipt receipt;
    const litryn_editor_command trust = {.sequence = 1, .revision = 1, .kind = LITRYN_EDITOR_TRUST};
    CHECK(!trusted || (litryn_editor_session_execute(cold, &trust, &receipt) == LITRYN_OK &&
                       receipt.status == LITRYN_OK));
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(cold, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    litryn_live_snapshot warm, expected;
    CHECK(litryn_editor_session_snapshot(s, &warm) == LITRYN_OK &&
          litryn_editor_session_snapshot(cold, &expected) == LITRYN_OK);
    /* Generated text travels as hex in the paint: before trust both hold the stand-in, after
     * neither does; trusted, the facts are equal too. */
    static const char marked[] = "4e65656473207472757374"; /* "Needs trust" */
    bool warm_marked = false, cold_marked = false;
    for (size_t i = 0; i + sizeof(marked) - 1 <= warm.html_length; ++i)
        warm_marked |= !memcmp(warm.html + i, marked, sizeof(marked) - 1);
    for (size_t i = 0; i + sizeof(marked) - 1 <= expected.html_length; ++i)
        cold_marked |= !memcmp(expected.html + i, marked, sizeof(marked) - 1);
    CHECK(warm_marked == !trusted && cold_marked == !trusted);
    if (trusted)
    {
        litryn_vector a = {0}, b = {0};
        CHECK(litryn_editor_session_facts(s, warm_report->revision, warm_report->publication,
                                          16 * 1024 * 1024, &a) == LITRYN_OK &&
              litryn_editor_session_facts(cold, report.revision, report.publication,
                                          16 * 1024 * 1024, &b) == LITRYN_OK);
        CHECK(a.length == b.length && !memcmp(a.data, b.data, a.length));
        litryn_vector_destroy(&a);
        litryn_vector_destroy(&b);
    }
    litryn_editor_session_destroy(cold);
    CHECK(!memory.live_count);
    return true;
}

/* Trust is bound to the Lua bytes reached (LANGUAGE_12 §9a "Trust"): prose, options and offsets
 * keep it (the digest of the spliced authored result equals the full lowering's the grant read);
 * an edit of a Lua body lapses it until granted again; Lua edited back to the granted bytes is
 * trusted again, and a new grant replaces the old. A grant failing at any allocation grants
 * nothing and leaks nothing. */
static bool trust_follows_lua_bytes(bool reuse)
{
    /* With plans and pages reused and verified, a stand-in's story is never kept for trust. */
    session_native.reuse_plans = reuse;
    session_native.verify_pages = reuse;
    static const char original[] = "\\lua{function f() return 1 end}\n"
                                   "\\command(g){ return doc.text('x') }\n"
                                   "\\paginate(t){Hello \\g.}\n";
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_policy policy = session_policy();
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1, &policy, original,
                                       sizeof(original) - 1, &s) == LITRYN_OK);
    CHECK(!litryn_editor_session_trusted(s) && !litryn_editor_session_authorized(s));
    litryn_u64 sequence = 0;
    litryn_editor_receipt receipt;
#define RUN(...) \
    do \
    { \
        litryn_editor_command c = {.sequence = ++sequence, \
                                   .revision = litryn_editor_session_state(s).revision, \
                                   __VA_ARGS__}; \
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK && \
              receipt.status == LITRYN_OK); \
    } while (0)
#define EDIT(from, to, text) \
    do \
    { \
        const litryn_editor_source_change change = {(from), (to), (text), strlen(text)}; \
        RUN(.kind = LITRYN_EDITOR_SOURCE_EDIT, .changes = &change, .count = 1); \
    } while (0)
    /* Opened untrusted, the page renders with stand-ins; granted, the same bytes compose as a
     * cold trusted session's, nothing kept from before the grant. */
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    CHECK(same_as_cold(s, false, &report));
    RUN(.kind = LITRYN_EDITOR_TRUST);
    CHECK(litryn_editor_session_trusted(s) && litryn_editor_session_authorized(s));
    /* What was composed before the grant is never output, even granted. */
    litryn_vector early = {0};
    CHECK(litryn_editor_session_facts(s, report.revision, report.publication, 16 * 1024 * 1024,
                                      &early) != LITRYN_OK &&
          !early.length);
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    CHECK(same_as_cold(s, true, &report));
    /* Prose, before and after the Lua, and a new line moving every body: trust holds. */
    const size_t hello = (size_t)(strstr(original, "Hello") - original);
    EDIT(hello + 1, hello + 2, "a");
    EDIT(0, 0, "\n\n");
    CHECK(litryn_editor_session_trusted(s));
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    /* A helper's body: asks again; Undo returns the granted bytes and their trust. */
    const size_t one = (size_t)(strstr(original, "return 1") - original) + 2 + 7;
    EDIT(one, one + 1, "2");
    CHECK(!litryn_editor_session_trusted(s) && !litryn_editor_session_authorized(s));
    /* The page renders with its call a needs-trust stand-in (LANGUAGE_12 §9a), as a cold
     * untrusted session paints it; nothing is output from it. */
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    CHECK(same_as_cold(s, false, &report));
    litryn_vector out = {0};
    litryn_native_preflight preflight;
    CHECK(litryn_editor_session_facts(s, report.revision, report.publication, 1 << 20, &out) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          litryn_editor_session_preflight(s, report.revision, report.publication, &preflight) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          litryn_editor_session_proof(s, report.revision, report.publication, true, 0, 1 << 20,
                                      &out) == LITRYN_ERROR_INVALID_ARGUMENT &&
          !out.length);
    RUN(.kind = LITRYN_EDITOR_UNDO);
    CHECK(litryn_editor_session_trusted(s));
    /* Trusted again, the stand-ins are gone: the page is a cold trusted session's. */
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    CHECK(same_as_cold(s, true, &report));
    /* A command's body likewise; granted again, the earlier bytes are no longer trusted. */
    const size_t x = (size_t)(strstr(original, "'x'") - original) + 2 + 1;
    EDIT(x, x + 1, "y");
    CHECK(!litryn_editor_session_trusted(s));
    RUN(.kind = LITRYN_EDITOR_TRUST);
    CHECK(litryn_editor_session_trusted(s));
    RUN(.kind = LITRYN_EDITOR_UNDO);
    CHECK(!litryn_editor_session_trusted(s));
    RUN(.kind = LITRYN_EDITOR_REDO);
    CHECK(litryn_editor_session_trusted(s));
    /* A new Lua body is new Lua. */
    EDIT(0, 0, "\\lua{function h() end}");
    CHECK(!litryn_editor_session_trusted(s));
#undef EDIT
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    /* A grant failing at an allocation grants nothing. */
    for (size_t fail = 1;; ++fail)
    {
        memory = (test_allocator_state){0};
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1, &policy, original,
                                           sizeof(original) - 1, &s) == LITRYN_OK);
        memory.fail_on_attempt = memory.attempts + fail;
        litryn_editor_command c = {.sequence = 1, .revision = 1, .kind = LITRYN_EDITOR_TRUST};
        const litryn_result r = litryn_editor_session_execute(s, &c, &receipt);
        const bool failed =
            memory.fail_on_attempt != 0 && memory.attempts >= memory.fail_on_attempt;
        memory.fail_on_attempt = 0;
        if (!failed)
        {
            CHECK(r == LITRYN_OK && receipt.status == LITRYN_OK &&
                  litryn_editor_session_trusted(s));
            litryn_editor_session_destroy(s);
            CHECK(!memory.live_count && !memory.metadata_error);
            break;
        }
        CHECK(!litryn_editor_session_trusted(s));
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
#undef RUN
    session_native.reuse_plans = false;
    session_native.verify_pages = false;
    puts("PASS trust is bound to the Lua bytes reached: prose keeps it, Lua asks again");
    return true;
}

/* A command past the former 4 MiB keeps its exact receipt: it commits and replays, and the
 * receipt store stays budgeted by evicting what came before it (ROADMAP D11). */
static bool large_commands_replay(void)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_policy policy = session_policy();
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 7, &policy, "ab", 2, &s) ==
          LITRYN_OK);
    const size_t length = (size_t)5 * 1048576;
    char *text = malloc(length);
    CHECK(text);
    memset(text, 'x', length);
    const litryn_editor_source_change change = {1, 1, text, length};
    litryn_editor_command command = {.sequence = 1,
                                     .revision = 1,
                                     .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                     .changes = &change,
                                     .count = 1};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK && receipt.replayed);
    const litryn_editor_source_change small = {0, 0, "y", 1};
    command = (litryn_editor_command){.sequence = 2,
                                      .revision = 2,
                                      .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                      .changes = &small,
                                      .count = 1};
    CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK && receipt.replayed);
    litryn_editor_session_destroy(s);
    free(text);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

static bool allocation_failures(void)
{
    size_t sites = 0;
    size_t before = 0;
    size_t after = 0;
    for (size_t failure = 0; failure <= sites; ++failure)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        litryn_live_policy policy = session_policy();
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1, &policy, "abc", 3,
                                           &s) == LITRYN_OK);
        const size_t initial = memory.attempts;
        if (failure)
        {
            memory.fail_on_attempt = initial + failure;
        }
        const litryn_editor_source_change change = {1, 2, "XY", 2};
        litryn_editor_command command = {.sequence = 1,
                                         .revision = 1,
                                         .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                         .changes = &change,
                                         .count = 1};
        litryn_editor_receipt receipt = {0};
        const litryn_result result = litryn_editor_session_execute(s, &command, &receipt);
        if (!failure)
        {
            sites = memory.attempts - initial;
            CHECK(result == LITRYN_OK && receipt.status == LITRYN_OK && receipt.update.committed);
        }
        memory.fail_on_attempt = 0;
        if (litryn_editor_session_state(s).revision == 1)
        {
            ++before;
            CHECK(bytes_are(s, "abc") && litryn_editor_session_history(s).steps == 0);
            command.sequence = 2;
            CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK);
            CHECK(receipt.status == LITRYN_OK && receipt.update.committed);
        }
        else
        {
            ++after;
            CHECK(result == LITRYN_OK && receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_history(s).steps == 1);
        }
        CHECK(bytes_are(s, "aXYc"));
        CHECK(litryn_editor_session_projection(s).revision == 2);
        command = (litryn_editor_command){.sequence = 3, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK);
        CHECK(receipt.status == LITRYN_OK && bytes_are(s, "abc"));
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    printf("editor session: %zu mutation allocation sites; %zu precommit refusals, %zu "
           "committed/recovered cases\n",
           sites, before, after);
    return true;
}

static bool construction_and_replay_failures(void)
{
    size_t sites = 0;
    for (size_t failure = 0; failure <= sites; ++failure)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *session = (litryn_editor_session *)(uintptr_t)1;
        litryn_live_policy policy = session_policy();
        memory.fail_on_attempt = failure;
        const litryn_result r = litryn_editor_session_create(test_allocator_make(&memory), 8,
                                                             &policy, "abc", 3, &session);
        if (!failure)
        {
            sites = memory.attempts;
            CHECK(r == LITRYN_OK);
        }
        else if (r != LITRYN_OK)
        {
            CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY &&
                  session == (litryn_editor_session *)(uintptr_t)1 && !memory.live_count);
            memory.fail_on_attempt = 0;
            CHECK(litryn_editor_session_create(test_allocator_make(&memory), 8, &policy, "abc", 3,
                                               &session) == LITRYN_OK);
        }
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    printf("editor constructor: %zu allocation sites, unchanged output and retry\n", sites);
    for (unsigned redo = 0; redo < 2; ++redo)
    {
        sites = 0;
        for (size_t failure = 0; failure <= sites; ++failure)
        {
            test_allocator_state memory = {0};
            litryn_editor_session *session = NULL;
            litryn_live_policy policy = session_policy();
            CHECK(litryn_editor_session_create(test_allocator_make(&memory), 8, &policy, "abc", 3,
                                               &session) == LITRYN_OK);
            const litryn_editor_source_change change = {1, 2, "XY", 2};
            litryn_editor_command command = {.sequence = 1,
                                             .revision = 1,
                                             .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                             .changes = &change,
                                             .count = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
                  receipt.update.committed);
            command =
                (litryn_editor_command){.sequence = 2, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
            if (redo)
            {
                CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
                      receipt.update.committed);
                command = (litryn_editor_command){
                    .sequence = 3, .revision = 3, .kind = LITRYN_EDITOR_REDO};
            }
            const size_t before = memory.attempts;
            if (failure)
                memory.fail_on_attempt = before + failure;
            const litryn_result r = litryn_editor_session_execute(session, &command, &receipt);
            if (!failure)
                sites = memory.attempts - before;
            memory.fail_on_attempt = 0;
            if (litryn_editor_session_state(session).revision == command.revision)
            {
                CHECK(bytes_are(session, redo ? "abc" : "aXYc"));
                CHECK(litryn_editor_session_history(session).cursor == (redo ? 0u : 1u));
                ++command.sequence;
                CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
                      receipt.update.committed);
            }
            else
                CHECK(r == LITRYN_OK && receipt.update.committed);
            CHECK(bytes_are(session, redo ? "aXYc" : "abc"));
            CHECK(litryn_editor_session_history(session).cursor == (redo ? 1u : 0u));
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count && !memory.metadata_error);
        }
        printf("editor %s: %zu allocation sites, commit/frontier atomicity and retry\n",
               redo ? "Redo" : "Undo", sites);
    }
    return true;
}

static bool checkpoints(void)
{
    for (size_t failure = 0; failure <= 2; ++failure)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        litryn_live_policy policy = session_policy();
        const char bytes[] = "\xef\xbb\xbf"
                             "a\r\nb\rc\n";
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1, &policy, bytes,
                                           sizeof(bytes) - 1, &s) == LITRYN_OK);
        litryn_editor_receipt receipt = {0};
        litryn_editor_command c = {
            .sequence = 1, .revision = 1, .kind = LITRYN_EDITOR_EXPORT_SNAPSHOT};
        const size_t live = memory.live_count;
        if (failure)
        {
            memory.fail_on_attempt = memory.attempts + failure;
        }
        const litryn_result r = litryn_editor_session_execute(s, &c, &receipt);
        memory.fail_on_attempt = 0;
        if (failure)
        {
            CHECK(
                (r == LITRYN_ERROR_OUT_OF_MEMORY || receipt.status == LITRYN_ERROR_OUT_OF_MEMORY) &&
                bytes_are(s, bytes) && litryn_editor_session_history(s).steps == 0);
            CHECK(!litryn_editor_session_checkpoints(s).storage_bytes);
            /* A refused command may retain its exact acknowledgement signature. */
            CHECK(memory.live_count <= live + 1);
            c.sequence = 2;
            CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK);
        }
        CHECK(receipt.status == LITRYN_OK && receipt.snapshot == 1);
        const litryn_u64 token = receipt.snapshot;
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK && receipt.replayed);
        const litryn_editor_source_change change = {0, 1, "X", 1};
        c = (litryn_editor_command){.sequence = 3,
                                    .revision = 1,
                                    .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                    .changes = &change,
                                    .count = 1};
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
              receipt.update.committed);
        c = (litryn_editor_command){.sequence = 4,
                                    .revision = 2,
                                    .kind = LITRYN_EDITOR_MARK_SNAPSHOT,
                                    .snapshot = token,
                                    .saved = true};
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        CHECK(!litryn_editor_session_checkpoints(s).saved &&
              litryn_editor_session_checkpoints(s).saved_revision == 1);
        c = (litryn_editor_command){.sequence = 5, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
              receipt.update.committed);
        CHECK(litryn_editor_session_checkpoints(s).saved && bytes_are(s, bytes));
        CHECK(receipt.has_selection && receipt.selection_from == 0 && receipt.selection_to == 1);
        c = (litryn_editor_command){
            .sequence = 6, .revision = 3, .kind = LITRYN_EDITOR_EXPORT_SNAPSHOT};
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK && receipt.snapshot == 2);
        c = (litryn_editor_command){
            .sequence = 7, .revision = 3, .kind = LITRYN_EDITOR_MARK_SNAPSHOT, .snapshot = 2};
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        CHECK(litryn_editor_session_checkpoints(s).exported);
        c.sequence = 8;
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_ERROR_REVISION_MISMATCH);
        CHECK(litryn_editor_session_state(s).revision == 3 &&
              litryn_editor_session_history(s).steps == 1);
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    return true;
}

static bool problems(void)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_policy policy = session_policy();
    const char original[] = "\xef\xbb\xbf"
                            "\\paginate(s){Hi\r\n\\strong{world";
    const char closing[] = "}}\n";
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1, &policy, original,
                                       sizeof(original) - 1, &s) == LITRYN_OK);
    litryn_editor_problem out[64];
    const size_t count = litryn_editor_session_problems(s, NULL, out, 64);
    CHECK(count > 0 && count <= 64);
    for (size_t i = 0; i < count; ++i)
    {
        CHECK(out[i].from <= out[i].to && out[i].to <= sizeof(original) - 5);
    }
    litryn_editor_command c = {.sequence = 1, .revision = 1, .kind = LITRYN_EDITOR_TRUST};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_FRONTEND);
    CHECK(litryn_editor_session_state(s).revision == 1 &&
          litryn_editor_session_history(s).steps == 0);
    const size_t length = litryn_editor_session_projection(s).utf16_length;
    const litryn_editor_source_change change = {length, length, closing, sizeof(closing) - 1};
    c = (litryn_editor_command){.sequence = 2,
                                .revision = 1,
                                .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                .changes = &change,
                                .count = 1};
    CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK && receipt.update.committed);
    CHECK(litryn_editor_session_problems(s, NULL, out, 64) == 0);
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    /* Every problem, read in windows: a hundred stray braces are a hundred problems, past the
     * former 64 a response carried (ROADMAP D11). */
    char stray[512] = "\\story(s,through:[]){";
    for (int i = 0; i < 100; ++i)
    {
        strcat(stray, "a} ");
    }
    strcat(stray, "}\n");
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 2, &policy, stray,
                                       strlen(stray), &s) == LITRYN_OK);
    size_t total = 0;
    for (size_t got = 64; got == 64; total += got)
    {
        got = litryn_editor_session_problems_from(s, NULL, total, out, 64);
    }
    CHECK(total == 100);
    CHECK(litryn_editor_session_problems_from(s, NULL, 99, out, 64) == 1);
    CHECK(litryn_editor_session_problems_from(s, NULL, 100, out, 64) == 0);
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

static bool settings_case_at(const char *before, const char *after, litryn_composition_field field,
                             long value, bool admitted)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_policy policy = session_policy();
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 42, &policy, before,
                                       strlen(before), &s) == LITRYN_OK);
    litryn_editor_composition_state state;
    CHECK(litryn_editor_session_composition(s, 1, &state) == LITRYN_OK);
    CHECK(litryn_editor_session_state(s).revision == 1 && !litryn_editor_session_history(s).steps);
    litryn_editor_command command = {
        .sequence = 1,
        .revision = 1,
        .kind = field == LITRYN_COMPOSITION_FIELD_COUNT ? LITRYN_EDITOR_COMPOSITION_PRESET
                                                        : LITRYN_EDITOR_SET_COMPOSITION,
        .composition_field = field,
        /* A preset is chosen by index, a field's value is signed. */
        .composition_value = field == LITRYN_COMPOSITION_FIELD_COUNT ? (unsigned)value : 0,
        .composition_amount = field == LITRYN_COMPOSITION_FIELD_COUNT ? 0 : value};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK);
    if ((receipt.status == LITRYN_OK) != admitted)
        fprintf(stderr, "settings line %d: status %d, admitted expected %d\n", case_line,
                receipt.status, (int)admitted);
    CHECK((receipt.status == LITRYN_OK) == admitted);
    CHECK(bytes_are(s, after));
    if (admitted)
    {
        CHECK(receipt.update.committed && litryn_editor_session_history(s).steps == 1);
        CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
              receipt.replayed);
        CHECK(bytes_are(s, after));
        command.sequence = 2;
        command.revision = 2;
        CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        CHECK(!receipt.update.committed && litryn_editor_session_state(s).revision == 2);
        CHECK(litryn_editor_session_history(s).steps == 1);
        command = (litryn_editor_command){.sequence = 3, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        CHECK(bytes_are(s, before));
        command = (litryn_editor_command){.sequence = 4, .revision = 3, .kind = LITRYN_EDITOR_REDO};
        CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        CHECK(bytes_are(s, after));
        CHECK(litryn_editor_session_composition(s, 4, &state) == LITRYN_OK);
        if (field == LITRYN_COMPOSITION_FIELD_COUNT)
            CHECK(state.spec.present == (value != 0));
        else
        {
            CHECK(state.spec.present);
            CHECK(state.specified & (1u << field));
            CHECK(state.revealable & (1u << field));
        }
    }
    else
        CHECK(!receipt.update.committed && !litryn_editor_session_history(s).steps);
    litryn_editor_session_destroy(s);
    if (memory.live_count)
        fprintf(stderr, "settings leak %zu: line %d\n", memory.live_count, case_line);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

#define settings_case(...) (case_line = __LINE__, settings_case_at(__VA_ARGS__))

/* Accepted no-op: the request succeeds without commitment or history. */
static bool settings_unchanged(const char *before, litryn_composition_field field, long value)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_policy policy = session_policy();
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 42, &policy, before,
                                       strlen(before), &s) == LITRYN_OK);
    litryn_editor_command command = {.sequence = 1,
                                     .revision = 1,
                                     .kind = LITRYN_EDITOR_SET_COMPOSITION,
                                     .composition_field = field,
                                     .composition_amount = value};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && !receipt.update.committed);
    CHECK(bytes_are(s, before) && !litryn_editor_session_history(s).steps &&
          litryn_editor_session_state(s).revision == 1);
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

static bool language_settings(void)
{
    static const struct
    {
        const char *before, *after, *language;
        bool admitted;
    } cases[] = {
        {"\\paginate(s){Body}",
         "\\style(basic, language: \"da\")\n"
         "\\document(style: basic)\n"
         "\n"
         "\\paginate(s){Body}",
         "da", true},
        {"\357\273\277\\paginate(s){Body\r\n"
         "Tail\rEnd}",
         "\357\273\277\\style(basic, language: \"en-us\")\r\n"
         "\\document(style: basic)\r\n"
         "\r\n"
         "\\paginate(s){Body\r\n"
         "Tail\rEnd}",
         "EN-US", true},
        {"\\style(basic,font-size:12pt)\n"
         "\\document(style:basic)\n"
         "\\paginate(s){Body}",
         "\\style(basic,language:\"da\",font-size:12pt)\n"
         "\\document(style:basic)\n"
         "\\paginate(s){Body}",
         "da", true},
        {"\\paginate(s){Body}\n"
         "\n"
         "\\style(basic,language:en-us,objective:fit-first)\n"
         "\\document(style:basic)",
         "\\paginate(s){Body}\n"
         "\n"
         "\\style(basic,language:\"da\",objective:fit-first)\n"
         "\\document(style:basic)",
         "da", true},
        {"\\style(basic, language:\"en-US\"\n"
         "-- keep\n"
         ")\n"
         "\\document(style: basic)\n"
         "\\paginate(s){Body}",
         "\\style(basic, language:\"da\"\n"
         "-- keep\n"
         ")\n"
         "\\document(style: basic)\n"
         "\\paginate(s){Body}",
         "da", true},
        {"\\style(basic,objective:fit-first)\n"
         "\\document(style:basic)\n"
         "\\paginate(s){Body}",
         "\\style(basic,language:\"en-gb\",objective:fit-first)\n"
         "\\document(style:basic)\n"
         "\\paginate(s){Body}",
         "en-gb", true},
        {"\\style(basic,language:\"en-us\",language:\"en-us\")\n"
         "\\document(style:basic)\n"
         "\\paginate(s){Body}",
         NULL, "da", false},
        {"\\style(basic, language:\\lua{return 'en-us'})\n"
         "\\document(style: basic)\n"
         "\\paginate(s){Body}",
         NULL, "da", false},
        /* An escaped spelling is one String literal, replaced whole. */
        {"\\style(basic,language:\"en\\u{2d}us\")\n"
         "\\document(style:basic)\n"
         "\\paginate(s){Body}",
         "\\style(basic,language:\"da\")\n"
         "\\document(style:basic)\n"
         "\\paginate(s){Body}",
         "da", true},
        /* A new option follows the subject; the comment stays where it is. */
        {"\\style(basic, font-size:12pt\n"
         "-- keep\n"
         ")\n"
         "\\document(style: basic)\n"
         "\\paginate(s){Body}",
         "\\style(basic, language:\"da\", font-size:12pt\n"
         "-- keep\n"
         ")\n"
         "\\document(style: basic)\n"
         "\\paginate(s){Body}",
         "da", true},
        {"\\paginate(s){Body}", NULL, "bad_tag", false},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        litryn_live_policy policy = session_policy();
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 42, &policy,
                                           cases[i].before, strlen(cases[i].before),
                                           &s) == LITRYN_OK);
        litryn_editor_command command = {.sequence = 1,
                                         .revision = 1,
                                         .kind = LITRYN_EDITOR_SET_LANGUAGE,
                                         .text = cases[i].language,
                                         .length = strlen(cases[i].language)};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK);
        if ((receipt.status == LITRYN_OK) != cases[i].admitted)
            fprintf(stderr, "language case %zu status %d\n", i, receipt.status);
        CHECK((receipt.status == LITRYN_OK) == cases[i].admitted);
        CHECK(bytes_are(s, cases[i].admitted ? cases[i].after : cases[i].before));
        if (cases[i].admitted)
        {
            CHECK(receipt.update.committed && litryn_editor_session_history(s).steps == 1);
            CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
                  receipt.replayed);
            command.sequence = 2;
            command.revision = 2;
            CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
                  !receipt.update.committed);
            litryn_editor_composition_state state;
            CHECK(litryn_editor_session_composition(s, 2, &state) == LITRYN_OK &&
                  state.language.present && !state.language.outcome && state.language_revealable);
            command =
                (litryn_editor_command){.sequence = 3, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
            CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
                  !receipt.status);
            CHECK(bytes_are(s, cases[i].before));
            command =
                (litryn_editor_command){.sequence = 4, .revision = 3, .kind = LITRYN_EDITOR_REDO};
            CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
                  !receipt.status);
            CHECK(bytes_are(s, cases[i].after));
        }
        else
        {
            CHECK(!litryn_editor_session_history(s).steps &&
                  litryn_editor_session_state(s).revision == 1);
        }
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    return true;
}

static bool settings_allocation_case_at(const char *original, const char *expected,
                                        litryn_editor_command intention)
{
    size_t sites = 0;
    size_t refused = 0;
    for (size_t failure = 0; failure <= sites; ++failure)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        litryn_live_policy policy = session_policy();
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 42, &policy, original,
                                           strlen(original), &s) == LITRYN_OK);
        size_t initial = memory.attempts;
        if (failure)
            memory.fail_on_attempt = initial + failure;
        litryn_editor_command c = intention;
        c.sequence = 1;
        c.revision = 1;
        litryn_editor_receipt receipt = {0};
        litryn_result r = litryn_editor_session_execute(s, &c, &receipt);
        if (!failure)
        {
            sites = memory.attempts - initial;
            CHECK(r == LITRYN_OK && receipt.status == LITRYN_OK && receipt.update.committed);
        }
        memory.fail_on_attempt = 0;
        if (litryn_editor_session_state(s).revision == 1)
        {
            ++refused;
            CHECK(bytes_are(s, original) && !litryn_editor_session_history(s).steps);
            c.sequence = 2;
            CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK);
            CHECK(receipt.status == LITRYN_OK && receipt.update.committed);
        }
        CHECK(bytes_are(s, expected) && litryn_editor_session_history(s).steps == 1);
        c = (litryn_editor_command){.sequence = 3, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK);
        CHECK(receipt.status == LITRYN_OK && bytes_are(s, original));
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    printf("settings: %zu allocation sites, %zu precommit refusals; exact retry/Undo\n", sites,
           refused);
    return true;
}

#define settings_allocation_case(...) \
    (case_line = __LINE__, settings_allocation_case_at(__VA_ARGS__))

static bool settings_allocations(void)
{
    CHECK(settings_allocation_case(
        "\\style(basic,objective:fit-first)\n"
        "\\document(style:basic)\r\n"
        "\\paginate(s){Body}",
        "\\style(basic,scoring:(auto-hyphen-penalty:500),objective:fit-first)\n"
        "\\document(style:basic)\r\n"
        "\\paginate(s){Body}",
        (litryn_editor_command){.kind = LITRYN_EDITOR_SET_COMPOSITION,
                                .composition_field = LITRYN_COMPOSITION_AUTOMATIC_PENALTY,
                                .composition_amount = 500}));
    CHECK(settings_allocation_case(
        "\\style(basic,objective:score-only,align:justify)\n"
        "\\document(style:basic)\n"
        "\\paginate(s){Body}",
        "\\style(basic,objective:fit-first,align:justify)\n"
        "\\document(style:basic)\n"
        "\\paginate(s){Body}",
        (litryn_editor_command){.kind = LITRYN_EDITOR_SET_COMPOSITION,
                                .composition_field = LITRYN_COMPOSITION_OBJECTIVE,
                                .composition_amount = 2}));

    CHECK(settings_allocation_case(
        "\\style(basic,objective:fit-first,align:start)\n"
        "\\document(style:basic)\n"
        "\\paginate(s){Hello.}",
        "\\style(basic,objective:fit-first,align:justify)\n"
        "\\document(style:basic)\n"
        "\\paginate(s){Hello.}",
        (litryn_editor_command){.kind = LITRYN_EDITOR_SET_COMPOSITION,
                                .composition_field = LITRYN_COMPOSITION_ALIGNMENT,
                                .composition_amount = 1}));
    CHECK(settings_allocation_case(
        "\\style(basic,language:\"en-us\")\n"
        "\\document(style:basic)\r\n"
        "\\paginate(s){Hello.}",
        "\\style(basic,language:\"da\")\n"
        "\\document(style:basic)\r\n"
        "\\paginate(s){Hello.}",
        (litryn_editor_command){.kind = LITRYN_EDITOR_SET_LANGUAGE, .text = "da", .length = 2}));
    CHECK(settings_allocation_case(
        "\\paginate(s){Hello.}",
        "\\style(basic, language: \"da\")\n"
        "\\document(style: basic)\n"
        "\n"
        "\\paginate(s){Hello.}",
        (litryn_editor_command){.kind = LITRYN_EDITOR_SET_LANGUAGE, .text = "da", .length = 2}));
    CHECK(settings_allocation_case(
        "\\paginate(s){Hello.}",
        "\\style(basic, objective: score-only, align: justify, protrusion: true)\n"
        "\\document(style: basic)\n"
        "\n"
        "\\paginate(s){Hello.}",
        (litryn_editor_command){.kind = LITRYN_EDITOR_COMPOSITION_PRESET, .composition_value = 3}));
    /* A preset replaces a literal record whose limits are Ratios. */
    CHECK(settings_allocation_case(
        "\\style(basic, objective:fit-first,align:justify,word-spacing:(min:100%,max:150%))\n"
        "\\document(style: basic)\n"
        "\\paginate(s){Hello.}",
        "\\style(basic, objective: score-only, align: justify, protrusion: true)\n"
        "\\document(style: basic)\n"
        "\\paginate(s){Hello.}",
        (litryn_editor_command){.kind = LITRYN_EDITOR_COMPOSITION_PRESET, .composition_value = 3}));
    CHECK(settings_allocation_case(
        "\\style(basic, language:\"da\", objective:score-only,align:justify)\n"
        "\\document(style: basic)\n"
        "\\paginate(s){Hello.}",
        "\\style(basic, language:\"da\")\n"
        "\\document(style: basic)\n"
        "\\paginate(s){Hello.}",
        (litryn_editor_command){.kind = LITRYN_EDITOR_COMPOSITION_PRESET, .composition_value = 0}));
    CHECK(settings_allocation_case(
        "\\style(basic, objective:score-only,align:justify,letter-spacing:(max:0.4%))\n"
        "\\document(style: basic)\n"
        "\\paginate(s){Hello.}",
        "\\style(basic, "
        "objective:score-only,align:justify,letter-spacing:(min:-0.25%,max:0.4%))\n"
        "\\document(style: basic)\n"
        "\\paginate(s){Hello.}",
        (litryn_editor_command){.kind = LITRYN_EDITOR_SET_COMPOSITION,
                                .composition_field = LITRYN_COMPOSITION_LETTER_SPACING_MIN,
                                .composition_amount = -25}));
    return true;
}

static bool settings(void)
{
    CHECK(settings_case("\\style(basic, language:\"da\", objective:score-only,\n"
                        "-- retained\r\n"
                        "align:justify)\n"
                        "\\document(style: basic)\r\n"
                        "\\paginate(s){Body}\n",
                        "\\style(basic, language:\"da\", objective:fit-first,\n"
                        "-- retained\r\n"
                        "align:justify)\n"
                        "\\document(style: basic)\r\n"
                        "\\paginate(s){Body}\n",
                        LITRYN_COMPOSITION_OBJECTIVE, 2, true));
    CHECK(settings_case("\357\273\277\\paginate(s){Body\r\n"
                        "Tail\rEnd}\n",
                        "\357\273\277\\style(basic, objective: fit-first)\r\n"
                        "\\document(style: basic)\r\n"
                        "\r\n"
                        "\\paginate(s){Body\r\n"
                        "Tail\rEnd}\n",
                        LITRYN_COMPOSITION_OBJECTIVE, 2, true));
    CHECK(settings_case("\\style(basic,language:\"da\")\n"
                        "\\document(style:basic)\n"
                        "\\paginate(s){Body}",
                        "\\style(basic,objective:fit-first,language:\"da\")\n"
                        "\\document(style:basic)\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_OBJECTIVE, 2, true));
    /* score-only requires justify with the one optimized line breaking. */
    CHECK(settings_case("\\style(basic,objective:fit-first,align:justify)\n"
                        "\\document(style:basic)\n"
                        "\\paginate(s){Body}",
                        "\\style(basic,objective:score-only,align:justify)\n"
                        "\\document(style:basic)\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_OBJECTIVE, 1, true));
    CHECK(settings_case("\\style(basic,objective:fit-first)\n"
                        "\\document(style:basic)\n"
                        "\\paginate(s){Body}",
                        "\\style(basic,objective:fit-first)\n"
                        "\\document(style:basic)\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_OBJECTIVE, 1, false));
    CHECK(settings_case("\\style(basic,objective:fit-first)\n"
                        "\\document(style:basic)\n"
                        "\\paginate(s){Body}",
                        "\\style(basic,objective:fit-first)\n"
                        "\\document(style:basic)\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_OBJECTIVE, 3, false));

    CHECK(settings_case("\\style(basic,objective:fit-first)\n"
                        "\\document(style:basic)\n"
                        "\\paginate(s){Body}",
                        "\\style(basic)\n"
                        "\\document(style:basic)\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_FIELD_COUNT, 0, true));
    CHECK(settings_case("\\style(basic, language:\"da\", objective:fit-first)\n"
                        "\\document(style: basic)\n"
                        "\\paginate(s){Body}",
                        "\\style(basic, language:\"da\")\n"
                        "\\document(style: basic)\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_FIELD_COUNT, 0, true));
    CHECK(settings_case("\\style(basic, language:\"da\", objective:fit-first)\n"
                        "\\document(style: basic)\n"
                        "\\paginate(s){Body}",
                        "\\style(basic, language:\"da\")\n"
                        "\\document(style: basic)\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_FIELD_COUNT, 0, true));
    CHECK(settings_case("\\style(basic, language:\"da\", objective:fit-first)\n"
                        "\\document(style: basic, reading-order:[s])\r\n"
                        "\\paginate(s){Body}",
                        "\\style(basic, language:\"da\")\n"
                        "\\document(style: basic, reading-order:[s])\r\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_FIELD_COUNT, 0, true));
    CHECK(settings_case("\\style(basic, objective:fit-first\n"
                        "-- keep\n"
                        ")\n"
                        "\\document(style: basic)\n"
                        "\\paginate(s){Body}",
                        "\\style(basic, objective:fit-first\n"
                        "-- keep\n"
                        ")\n"
                        "\\document(style: basic)\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_FIELD_COUNT, 0, false));
    CHECK(settings_case("\\style(basic)\n"
                        "\\document(style: basic, \n"
                        "-- keep\n"
                        "composition:(objective:fit-first))\n"
                        "\\paginate(s){Body}",
                        "\\style(basic)\n"
                        "\\document(style: basic, \n"
                        "-- keep\n"
                        "composition:(objective:fit-first))\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_FIELD_COUNT, 0, false));
    CHECK(settings_case(
        "\\style(basic, language:\"da\", objective:fit-first)\n"
        "\\document(style: basic)\n"
        "\\paginate(s){Body}",
        "\\style(basic, objective: score-only, align: justify, protrusion: true, language:\"da\")\n"
        "\\document(style: basic)\n"
        "\\paginate(s){Body}",
        LITRYN_COMPOSITION_FIELD_COUNT, 3, true));
    CHECK(settings_case("\\paginate(s){Body}",
                        "\\style(basic, objective: score-only, align: justify, hyphenate: true, "
                        "glyph-scaling: (min: 99%, max: 101%), protrusion: true)\n"
                        "\\document(style: basic)\n"
                        "\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_FIELD_COUNT, 1, true));

    CHECK(settings_case("\\paginate(s){Body}",
                        "\\style(basic, objective: score-only, align: justify, word-spacing: (min: "
                        "100%, max: 100%), glyph-scaling: (min: 99%, max: 101%), letter-spacing: "
                        "(min: -0.4%, max: 0.8%))\n"
                        "\\document(style: basic)\n"
                        "\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_FIELD_COUNT, 2, true));
    /* Each range part is written alone, in its record, as its absolute value. */
    CHECK(settings_case("\\style(basic,objective:score-only,align:justify)\n"
                        "\\document(style:basic)\n"
                        "\\paginate(s){Body}",
                        "\\style(basic,glyph-scaling:(max:100.5%),objective:score-only,"
                        "align:justify)\n"
                        "\\document(style:basic)\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_GLYPH_SCALING_MAX, 1005000, true));
    CHECK(settings_case(
        "\\style(basic, objective:score-only,align:justify,glyph-scaling:(max:101%))\n"
        "\\document(style: basic)\n"
        "\\paginate(s){Body}",
        "\\style(basic, objective:score-only,align:justify,glyph-scaling:(min:99.9999%,max:101%))\n"
        "\\document(style: basic)\n"
        "\\paginate(s){Body}",
        LITRYN_COMPOSITION_GLYPH_SCALING_MIN, 999999, true));
    CHECK(settings_case(
        "\\style(basic, objective:score-only,align:justify,letter-spacing:(min:-1%))\n"
        "\\document(style: basic)\n"
        "\\paginate(s){Body}",
        "\\style(basic, objective:score-only,align:justify,letter-spacing:(min:-2%))\n"
        "\\document(style: basic)\n"
        "\\paginate(s){Body}",
        LITRYN_COMPOSITION_LETTER_SPACING_MIN, -200, true));
    /* The same value is no edit; a value outside its part's range, or a record, refuses. */
    CHECK(settings_unchanged(
        "\\style(basic, objective:score-only,align:justify,letter-spacing:(max:0.8%))\n"
        "\\document(style: basic)\n"
        "\\paginate(s){Body}",
        LITRYN_COMPOSITION_LETTER_SPACING_MAX, 80));
    CHECK(settings_case("\\style(basic, objective:score-only,align:justify)\n"
                        "\\document(style: basic)\n"
                        "\\paginate(s){Body}",
                        "\\style(basic, objective:score-only,align:justify)\n"
                        "\\document(style: basic)\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_LETTER_SPACING_MIN, 1, false));
    CHECK(settings_case("\\style(basic, objective:score-only,align:justify)\n"
                        "\\document(style: basic)\n"
                        "\\paginate(s){Body}",
                        "\\style(basic, objective:score-only,align:justify)\n"
                        "\\document(style: basic)\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_WORD_SPACING_MAX, 201, false));
    CHECK(settings_case("\\style(basic, objective:score-only,align:justify)\n"
                        "\\document(style: basic)\n"
                        "\\paginate(s){Body}",
                        "\\style(basic, objective:score-only,align:justify)\n"
                        "\\document(style: basic)\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_GLYPH_SCALING, 1000000, false));
    /* A range under start alignment is written and inert. */
    CHECK(settings_case("\\style(basic,objective:fit-first,align:start)\n"
                        "\\document(style:basic)\n"
                        "\\paginate(s){Body}",
                        "\\style(basic,letter-spacing:(max:2%),objective:fit-first,align:start)\n"
                        "\\document(style:basic)\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_LETTER_SPACING_MAX, 200, true));
    CHECK(settings_case("\\style(basic, objective:score-only,align:justify,protrusion:true)\n"
                        "\\document(style: basic)\n"
                        "\\paginate(s){Body}",
                        "\\style(basic, objective:score-only,align:justify,protrusion:false)\n"
                        "\\document(style: basic)\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_PROTRUSION, 0, true));
    /* A part in a commented record is written in place; the comment stays. */
    CHECK(settings_case(
        "\\style(basic, objective:score-only,align:justify,glyph-scaling:(max:100.4%\n"
        "-- keep\n"
        "))\n"
        "\\document(style: basic)\n"
        "\\paginate(s){Body}",
        "\\style(basic, objective:score-only,align:justify,glyph-scaling:(max:100.3%\n"
        "-- keep\n"
        "))\n"
        "\\document(style: basic)\n"
        "\\paginate(s){Body}",
        LITRYN_COMPOSITION_GLYPH_SCALING_MAX, 1003000, true));

    CHECK(settings_case("\\paginate(s){Hello}\n",
                        "\\style(basic, objective: fit-first, align: justify)\n"
                        "\\document(style: basic)\n"
                        "\n"
                        "\\paginate(s){Hello}\n",
                        LITRYN_COMPOSITION_ALIGNMENT, 1, true));
    CHECK(settings_case("\357\273\277\\paginate(s){Hello\r\n"
                        "Tail\rEnd}\n",
                        "\357\273\277\\style(basic, objective: fit-first, align: justify)\r\n"
                        "\\document(style: basic)\r\n"
                        "\r\n"
                        "\\paginate(s){Hello\r\n"
                        "Tail\rEnd}\n",
                        LITRYN_COMPOSITION_ALIGNMENT, 1, true));
    CHECK(settings_case("\\style(basic,language:\"da\")\n"
                        "\\document(style:basic)\r\n"
                        "\\paginate(s){Body}",
                        "\\style(basic,objective:fit-first, align: justify,language:\"da\")\n"
                        "\\document(style:basic)\r\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_ALIGNMENT, 1, true));
    CHECK(settings_case("\\style(basic, objective:fit-first,align: start\n"
                        "-- retained\r\n"
                        ")\n"
                        "\\document(style: basic)\n"
                        "\\lua{error('not executed')}\n"
                        "\\paginate(s){Body}",
                        "\\style(basic, objective:fit-first,align: justify\n"
                        "-- retained\r\n"
                        ")\n"
                        "\\document(style: basic)\n"
                        "\\lua{error('not executed')}\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_ALIGNMENT, 1, true));
    CHECK(settings_case("\\style(basic, objective:fit-first,)\n"
                        "\\document(style: basic)\n"
                        "\\paginate(s){Body}",
                        "\\style(basic, align:justify, objective:fit-first,)\n"
                        "\\document(style: basic)\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_ALIGNMENT, 1, true));
    CHECK(settings_case("\\style(basic,objective:fit-first)\n"
                        "\\document(style:basic)\n"
                        "\\paginate(s){Body}",
                        "\\style(basic,word-spacing:(max:175%),objective:fit-first)\n"
                        "\\document(style:basic)\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_WORD_SPACING_MAX, 175, true));
    CHECK(settings_case("\\style(basic,objective:fit-first,word-spacing:(min:75%))\n"
                        "\\document(style:basic)\n"
                        "\\paginate(s){Body}",
                        "\\style(basic,objective:fit-first,word-spacing:(max:175%,min:75%))\n"
                        "\\document(style:basic)\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_WORD_SPACING_MAX, 175, true));
    /* A comment in the style stays: the new option is written after the subject. */
    CHECK(settings_case("\\style(basic, objective:fit-first\n"
                        "-- keep\n"
                        ")\n"
                        "\\document(style: basic)\n"
                        "\\paginate(s){Body}",
                        "\\style(basic, align:justify, objective:fit-first\n"
                        "-- keep\n"
                        ")\n"
                        "\\document(style: basic)\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_ALIGNMENT, 1, true));
    const char *bad[] = {"\\style(basic, objective:fit-first,align:lua{return 'start'})\n"
                         "\\document(style: basic)\n"
                         "\\paginate(s){Body}",
                         "\\style(basic,objective:fit-first,align:unknown)\n"
                         "\\document(style:basic)\n"
                         "\\paginate(s){Body}",
                         "\\style(basic,objective:fit-first,align:start,align:start)\n"
                         "\\document(style:basic)\n"
                         "\\paginate(s){Body}"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); ++i)
        CHECK(settings_case(bad[i], bad[i], LITRYN_COMPOSITION_ALIGNMENT, 1, false));
    return true;
}

static const char frame_document[] =
    "\357\273\277-- project\r\n"
    "\\page(p,width:8in,height:10in,bleed:0in){\r\n"
    "  \\frame(f,x:1in,y:1in,width:3in,height:8in,inset:0in,gutter:0in,columns:1)\r\n"
    "}\r\n"
    "\\story(s,through:[f]){Exact \\emph{text}.}\r\n"
    "\r\n"
    "\\lua{error('no consent')}\r\n";

static litryn_editor_command frame_command(void)
{
    return (litryn_editor_command){
        .kind = LITRYN_EDITOR_FRAME_GEOMETRY,
        .sequence = 1,
        .revision = 1,
        .text = "f",
        .length = 1,
        .frame_fields = 1u << LITRYN_PUBLISHING_WIDTH,
        .frame_lengths = {
            [LITRYN_PUBLISHING_WIDTH] = {.absolute = {4, 1, false}, .em = {0, 1, false}}}};
}

static bool story_presentation_journal(bool named)
{
    char styled[4096];
    const char *point = strstr(frame_document, "\\page(");
    CHECK(point);
    CHECK(snprintf(styled, sizeof(styled), "%.*s\\style(body,font-size:12pt)\r\n%s",
                   (int)(point - frame_document), frame_document, point) > 0);
    const char *original = named ? styled : frame_document;
    size_t sites = 0;
    for (size_t fail = 0; fail <= sites; ++fail)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        litryn_live_policy policy = session_policy();
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 91, &policy, original,
                                           strlen(original), &s) == LITRYN_OK);
        litryn_editor_command c = {.sequence = 1,
                                   .revision = 1,
                                   .kind = named ? LITRYN_EDITOR_STORY_STYLE
                                                 : LITRYN_EDITOR_STORY_COMPOSER,
                                   .style = {"body"},
                                   .text = "s",
                                   .length = 1,
                                   .composition_value = 1};
        litryn_editor_receipt r;
        const size_t before = memory.attempts;
        if (fail)
            memory.fail_on_attempt = before + fail;
        const litryn_result status = litryn_editor_session_execute(s, &c, &r);
        if (fail)
        {
            memory.fail_on_attempt = 0;
            if (litryn_editor_session_state(s).revision == 1)
            {
                CHECK(bytes_are(s, original) && !litryn_editor_session_history(s).steps);
                c.sequence = 2;
                CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK &&
                      r.status == LITRYN_OK && r.update.committed);
            }
            else
            {
                CHECK(status == LITRYN_OK && r.status == LITRYN_OK && r.update.committed);
            }
            CHECK(litryn_editor_session_state(s).revision == 2 &&
                  litryn_editor_session_history(s).steps == 1);
            c = (litryn_editor_command){.sequence = 3, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
            CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
                  bytes_are(s, original));
        }
        else
        {
            sites = memory.attempts - before;
            CHECK(status == LITRYN_OK && r.status == LITRYN_OK && r.update.committed &&
                  r.update.revision == 2 && !litryn_editor_session_trusted(s));
            CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.replayed);
            c.composition_value = 0;
            if (named)
                c.style.bytes[0] = 0;
            CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_ERROR_REVISION_MISMATCH);
            c.sequence = 2;
            CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK &&
                  r.status == LITRYN_ERROR_REVISION_MISMATCH);
            c.sequence = 3;
            c.revision = 2;
            c.composition_value = 1;
            if (named)
                memcpy(c.style.bytes, "body", 5);
            CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
                  !r.update.committed);
            CHECK(litryn_editor_session_history(s).steps == 1);
            c = (litryn_editor_command){.sequence = 4, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
            CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
                  bytes_are(s, original));
            c = (litryn_editor_command){.sequence = 5, .revision = 3, .kind = LITRYN_EDITOR_REDO};
            CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
                  r.update.revision == 4);
            size_t length;
            const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
            /* The text is wrapped in a \\block holding the style or composer (LANGUAGE_12 §6). */
            char expected[4096];
            const char *text = strstr(original, "{Exact \\emph{text}.}");
            CHECK(text &&
                  snprintf(expected, sizeof(expected), "%.*s{\\block(%s){Exact \\emph{text}.}}%s",
                           (int)(text - original), original, named ? "body" : "composer:line",
                           text + strlen("{Exact \\emph{text}.}")) > 0);
            CHECK(length == strlen(expected) && !memcmp(bytes, expected, length));
        }
        memory.fail_on_attempt = 0;
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    printf("story %s journal: %zu allocation refusals preserve exact source\n",
           named ? "style" : "composer", sites);
    return true;
}

static bool style_declaration_journal(bool inherit, unsigned route)
{
    const bool property = route == 1;
    const bool composition = route == 2;
    const bool transition = route == 3;
    char original[4096], expected[4096];
    const char *point = strstr(frame_document, "\\page(");
    CHECK(point);
    const char *before =
        property ? (inherit ? "font-weight:400,\n-- gap\r\n font-size:12pt" : "font-size:12pt")
                 : (inherit ? "space-before:0pt,\n-- gap\r\n leading:12pt" : "leading:12pt");
    const char *after = property ? (inherit ? "font-weight:400,\n-- gap\r\n " : "font-size:0.25in")
                                 : (inherit ? "space-before:0pt,\n-- gap\r\n " : "leading:0.25in");
    if (composition)
    {
        before = inherit ? "protrusion:false,\n-- gap\r\n hyphenate:false" : "hyphenate:true";
        after = inherit ? "protrusion:false,\n-- gap\r\n " : "hyphenate:false";
    }
    if (transition)
    {
        before = inherit ? "space-before:0pt,\n-- gap\r\n break-before:frame" : "break-before:none";
        after = inherit ? "space-before:0pt,\n-- gap\r\n " : "break-before:page";
    }
    if (route == 4)
    {
        before =
            inherit ? "space-before:0pt,\n-- gap\r\n keep-with-next:true" : "keep-with-next:false";
        after = inherit ? "space-before:0pt,\n-- gap\r\n " : "keep-with-next:true";
    }
    if (route == 5)
    {
        before = inherit ? "space-before:0pt,\n-- gap\r\n widows:2" : "widows:0";
        after = inherit ? "space-before:0pt,\n-- gap\r\n " : "widows:2";
    }
    /* Lanes (LANGUAGE_12 §4): a count from 2 to 16, and their gutter a length. */
    if (route == 6)
    {
        before = inherit ? "space-before:0pt,\n-- gap\r\n split:2" : "split:2";
        after = inherit ? "space-before:0pt,\n-- gap\r\n " : "split:3";
    }
    if (route == 7)
    {
        before = inherit ? "space-before:0pt,\n-- gap\r\n split-gutter:6pt" : "split-gutter:6pt";
        after = inherit ? "space-before:0pt,\n-- gap\r\n " : "split-gutter:0.25in";
    }
    /* A span (LANGUAGE_12 §4): all its frame's columns, choice zero. */
    if (route == 8)
    {
        before = inherit ? "space-before:0pt,\n-- gap\r\n span:2" : "span:2";
        after = inherit ? "space-before:0pt,\n-- gap\r\n " : "span:all";
    }
    /* On the baseline grid (LANGUAGE_12 §4): a Boolean, its choice 1. */
    if (route == 9)
    {
        before = inherit ? "space-before:0pt,\n-- gap\r\n baseline-grid-align:true"
                         : "baseline-grid-align:false";
        after = inherit ? "space-before:0pt,\n-- gap\r\n " : "baseline-grid-align:true";
    }
    /* A style's properties are its own flat options (amendment 12). */
    CHECK(snprintf(original, sizeof(original), "%.*s\\style(body,%s)\r\n%s",
                   (int)(point - frame_document), frame_document, before, point) > 0);
    CHECK(snprintf(expected, sizeof(expected), "%.*s\\style(body,%s)\r\n%s",
                   (int)(point - frame_document), frame_document, after, point) > 0);
    size_t sites = 0;
    for (size_t fail = 0; fail <= sites; ++fail)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        litryn_live_policy policy = session_policy();
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 91, &policy, original,
                                           strlen(original), &s) == LITRYN_OK);
        litryn_editor_command c = {
            .sequence = 1,
            .revision = 1,
            .kind = LITRYN_EDITOR_STYLE_PARAGRAPH,
            .text = "body",
            .length = 4,
            .paragraph_field = LITRYN_PUBLISHING_LEADING,
            .paragraph_inherit = inherit,
            .paragraph_length = {.absolute = {1, 4, false}, .em = {0, 1, false}}};
        if (transition)
        {
            c.paragraph_field = LITRYN_PUBLISHING_BREAK_BEFORE;
            c.paragraph_choice = 3;
        }
        if (route == 4 || route == 5)
        {
            c.paragraph_field =
                route == 4 ? LITRYN_PUBLISHING_KEEP_WITH_NEXT : LITRYN_PUBLISHING_WIDOWS;
            c.paragraph_choice = route == 4 ? 1u : 2u;
        }
        if (route == 6)
        {
            c.paragraph_field = LITRYN_PUBLISHING_SPLIT;
            c.paragraph_choice = inherit ? 0u : 3u;
        }
        if (route == 7)
        {
            c.paragraph_field = LITRYN_PUBLISHING_SPLIT_GUTTER;
        }
        if (route == 8)
        {
            c.paragraph_field = LITRYN_PUBLISHING_SPAN;
            c.paragraph_choice = 0;
        }
        if (route == 9)
        {
            c.paragraph_field = LITRYN_PUBLISHING_BASELINE_GRID_ALIGN;
            c.paragraph_choice = 1;
        }
        if (property)
        {
            c.kind = LITRYN_EDITOR_STYLE_PROPERTY;
            c.text = NULL;
            c.length = 0;
            memcpy(c.style.bytes, "body", 5);
            c.property = (litryn_publishing_property_change){
                .field = LITRYN_PRESENTATION_SIZE,
                .inherit = inherit,
                .size = {.absolute = {1, 4, false}, .em = {0, 1, false}}};
        }
        if (composition)
        {
            c.kind = LITRYN_EDITOR_STYLE_COMPOSITION;
            c.text = NULL;
            c.length = 0;
            memcpy(c.style.bytes, "body", 5);
            c.composition_field = LITRYN_COMPOSITION_HYPHENATION;
            c.composition_amount = 0;
            c.composition_inherit = inherit;
        }
        litryn_editor_receipt r = {0};
        const size_t initial = memory.attempts;
        if (fail)
            memory.fail_on_attempt = initial + fail;
        const litryn_result result = litryn_editor_session_execute(s, &c, &r);
        if (!fail)
        {
            sites = memory.attempts - initial;
            CHECK(result == LITRYN_OK && r.status == LITRYN_OK && r.update.committed);
        }
        memory.fail_on_attempt = 0;
        if (litryn_editor_session_state(s).revision == 1)
        {
            CHECK(bytes_are(s, original) && !litryn_editor_session_history(s).steps);
            c.sequence = 2;
            CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
                  r.update.committed);
        }
        else
            CHECK(result == LITRYN_OK && r.status == LITRYN_OK && r.update.committed);
        CHECK(bytes_are(s, expected) && litryn_editor_session_history(s).steps == 1 &&
              !litryn_editor_session_trusted(s) &&
              litryn_editor_session_projection(s).revision == 2);
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.replayed &&
              bytes_are(s, expected));
        /* Every typed component is receipt identity, even when unused by a reset. */
        for (unsigned field = 0; field < (composition ? 4u : 9u); ++field)
        {
            litryn_editor_command changed = c;
            switch (field)
            {
                case 0:
                    changed.paragraph_field = LITRYN_PUBLISHING_SPACE_BEFORE;
                    break;
                case 1:
                    changed.paragraph_inherit = !c.paragraph_inherit;
                    break;
                case 2:
                    changed.paragraph_choice = !c.paragraph_choice;
                    break;
                case 3:
                    changed.paragraph_length.absolute.numerator++;
                    break;
                case 4:
                    changed.paragraph_length.absolute.denominator++;
                    break;
                case 5:
                    changed.paragraph_length.absolute.negative = true;
                    break;
                case 6:
                    changed.paragraph_length.em.numerator++;
                    break;
                case 7:
                    changed.paragraph_length.em.denominator++;
                    break;
                default:
                    changed.paragraph_length.em.negative = true;
                    break;
            }
            if (property)
            {
                changed = c;
                switch (field)
                {
                    case 0:
                        changed.property.field = LITRYN_PRESENTATION_STRONG;
                        break;
                    case 1:
                        changed.property.inherit = !c.property.inherit;
                        break;
                    case 2:
                        changed.property.boolean = true;
                        break;
                    case 3:
                        changed.property.size.absolute.numerator++;
                        break;
                    case 4:
                        changed.property.size.absolute.denominator++;
                        break;
                    case 5:
                        changed.property.size.absolute.negative = true;
                        break;
                    case 6:
                        changed.property.size.em.numerator++;
                        break;
                    case 7:
                        changed.property.size.em.denominator++;
                        break;
                    default:
                        changed.property.text = (const unsigned char *)"X";
                        changed.property.length = 1;
                        break;
                }
            }
            if (composition)
            {
                changed = c;
                if (field == 0)
                    changed.composition_field = LITRYN_COMPOSITION_PROTRUSION;
                else if (field == 1)
                    changed.composition_amount++;
                else if (field == 2)
                    changed.composition_inherit = !c.composition_inherit;
                else
                    memcpy(changed.style.bytes, "other", 6);
            }
            CHECK(litryn_editor_session_execute(s, &changed, &r) == LITRYN_ERROR_REVISION_MISMATCH);
        }
        c.sequence = 3;
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK &&
              r.status == LITRYN_ERROR_REVISION_MISMATCH && !r.update.committed);
        c.sequence = 4;
        c.revision = 2;
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
              !r.update.committed && litryn_editor_session_history(s).steps == 1);
        c = (litryn_editor_command){.sequence = 5, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
              r.update.committed && bytes_are(s, original));
        c = (litryn_editor_command){.sequence = 6, .revision = 3, .kind = LITRYN_EDITOR_REDO};
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
              r.update.committed && bytes_are(s, expected));
        CHECK(litryn_editor_session_history(s).steps == 1 &&
              litryn_editor_session_history(s).cursor == 1);
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    printf("%s declaration %s: %zu allocation sites, exact journal and replay\n",
           composition ? "composition"
           : property  ? "text"
                       : "paragraph",
           inherit ? "reset" : "set", sites);
    return true;
}

static bool frame_geometry(void)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_policy policy = session_policy();
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 91, &policy, frame_document,
                                       sizeof(frame_document) - 1, &s) == LITRYN_OK);
    litryn_publishing_report graph = {0};
    CHECK(litryn_editor_session_publishing(s, 1, &graph) == LITRYN_OK &&
          graph.outcome == LITRYN_PUBLISHING_READY);
    litryn_publishing_destroy(graph.result);
    CHECK(!litryn_editor_session_trusted(s));
    litryn_editor_command c = frame_command();
    litryn_editor_receipt r = {0};
    CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
          r.update.committed && r.update.revision == 2);
    size_t n;
    const unsigned char *bytes = litryn_editor_session_bytes(s, &n);
    const char *width = strstr(frame_document, "width:3in");
    CHECK(width);
    size_t at = (size_t)(width - frame_document) + 6;
    CHECK(n == sizeof(frame_document) - 1 && !memcmp(bytes, frame_document, at) &&
          !memcmp(bytes + at, "4in", 3) &&
          !memcmp(bytes + at + 3, frame_document + at + 3, sizeof(frame_document) - 1 - at - 3));
    CHECK(litryn_editor_session_history(s).steps == 1 && !litryn_editor_session_trusted(s));
    CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.replayed);
    c.frame_lengths[LITRYN_PUBLISHING_WIDTH].absolute.numerator = 5;
    CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_ERROR_REVISION_MISMATCH);
    c.sequence = 2;
    CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK &&
          r.status == LITRYN_ERROR_REVISION_MISMATCH && !r.update.committed);
    c.sequence = 3;
    c.revision = 2;
    c.frame_lengths[LITRYN_PUBLISHING_WIDTH].absolute.numerator = 4;
    CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
          !r.update.committed && litryn_editor_session_history(s).steps == 1);
    c = (litryn_editor_command){.sequence = 4, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
    CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
          r.update.committed && bytes_are(s, frame_document));
    c = (litryn_editor_command){.sequence = 5, .revision = 3, .kind = LITRYN_EDITOR_REDO};
    CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
          r.update.committed && r.update.revision == 4);
    CHECK(litryn_editor_session_history(s).steps == 1 &&
          litryn_editor_session_history(s).cursor == 1);
    CHECK(litryn_editor_session_projection(s).revision == 4);
    c = (litryn_editor_command){.sequence = 6, .revision = 4, .kind = LITRYN_EDITOR_TRUST};
    CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK);
    litryn_live_report report;
    /* This source-only fixture has no editable native capture policy. Refusal
     * leaves accepted frame history and source projection independent. */
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase != LITRYN_LIVE_READY);
    CHECK(litryn_editor_session_state(s).revision == 4 &&
          litryn_editor_session_history(s).steps == 1);
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

/* A frame's columns and `column-balance` (LANGUAGE_12 §5) as one checked edit each: on writes
 * `column-balance:true` after the subject, as a new option goes (with a new column count in one
 * insertion), off removes it with its comma, a written
 * false becomes true; an equal request changes nothing, a changed payload under the same sequence
 * is refused, and Undo restores the exact bytes. */
static bool frame_column_balance(void)
{
    static const struct
    {
        const char *before, *after;
        unsigned columns;
        bool balance;
    } cases[] = {
        {"\\frame(f,x:1in,y:1in,width:3in,height:8in,columns:2)",
         "\\frame(f,column-balance:true,x:1in,y:1in,width:3in,height:8in,columns:2)", 2, true},
        {"\\frame(f,x:1in,y:1in,width:3in,height:8in,columns:2,column-balance:true)",
         "\\frame(f,x:1in,y:1in,width:3in,height:8in,columns:2)", 2, false},
        {"\\frame(f,x:1in,y:1in,width:3in,height:8in,column-balance: false,columns:2)",
         "\\frame(f,x:1in,y:1in,width:3in,height:8in,column-balance: true,columns:3)", 3, true},
        {"\\frame(f,x:1in,y:1in,width:3in,height:8in)",
         "\\frame(f,columns:2,column-balance:true,x:1in,y:1in,width:3in,height:8in)", 2, true},
        {"\\frame(f,x:1in,y:1in,width:3in,height:8in)",
         "\\frame(f,column-balance:true,x:1in,y:1in,width:3in,height:8in)", 1, true},
    };

    for (size_t k = 0; k < sizeof(cases) / sizeof(*cases); ++k)
    {
        char before[512], after[512];
        const char *page = "\\page(p,width:8in,height:10in,bleed:0in){\n  ";
        const char *tail = "\n}\n\\story(s,through:[f]){Text.}\n";
        snprintf(before, sizeof(before), "%s%s%s", page, cases[k].before, tail);
        snprintf(after, sizeof(after), "%s%s%s", page, cases[k].after, tail);
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        litryn_live_policy policy = session_policy();
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 91, &policy, before,
                                           strlen(before), &s) == LITRYN_OK);
        litryn_editor_command c = {.sequence = 1,
                                   .revision = 1,
                                   .kind = LITRYN_EDITOR_FRAME_PROPERTIES,
                                   .text = (const unsigned char *)"f",
                                   .length = 1,
                                   .frame_columns = cases[k].columns,
                                   .frame_balance = cases[k].balance};
        litryn_editor_receipt r = {0};
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
              r.update.committed);
        if (!bytes_are(s, after))
        {
            size_t n;
            const unsigned char *bytes = litryn_editor_session_bytes(s, &n);
            fprintf(stderr, "column balance case %zu: %.*s\n", k, (int)n, bytes);
        }
        CHECK(bytes_are(s, after) && litryn_editor_session_history(s).steps == 1);
        litryn_publishing_report graph = {0};
        CHECK(litryn_editor_session_publishing(s, 2, &graph) == LITRYN_OK &&
              graph.outcome == LITRYN_PUBLISHING_READY);
        litryn_publishing_view v;
        CHECK(litryn_publishing_get(graph.result, &v) == LITRYN_OK &&
              v.frames[0].column_balance == cases[k].balance &&
              v.frames[0].columns == cases[k].columns);
        litryn_publishing_destroy(graph.result);
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.replayed);
        c.frame_balance = !c.frame_balance;
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_ERROR_REVISION_MISMATCH);
        c = (litryn_editor_command){.sequence = 2,
                                    .revision = 2,
                                    .kind = LITRYN_EDITOR_FRAME_PROPERTIES,
                                    .text = (const unsigned char *)"f",
                                    .length = 1,
                                    .frame_columns = cases[k].columns,
                                    .frame_balance = cases[k].balance};
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
              !r.update.committed && litryn_editor_session_history(s).steps == 1);
        c = (litryn_editor_command){.sequence = 3, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
              r.update.committed && bytes_are(s, before));
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    return true;
}

static bool frame_allocation_failures(void)
{
    size_t sites = 0;
    for (size_t failure = 0; failure <= sites; ++failure)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        litryn_live_policy policy = session_policy();
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 91, &policy,
                                           frame_document, sizeof(frame_document) - 1,
                                           &s) == LITRYN_OK);
        const size_t initial = memory.attempts;
        if (failure)
            memory.fail_on_attempt = initial + failure;
        litryn_editor_command c = frame_command();
        c.frame_fields |= 1u << LITRYN_PUBLISHING_X;
        c.frame_lengths[LITRYN_PUBLISHING_X] =
            (litryn_quantity_length){.absolute = {2, 1, false}, .em = {0, 1, false}};
        litryn_editor_receipt r = {0};
        litryn_result status = litryn_editor_session_execute(s, &c, &r);
        if (!failure)
        {
            sites = memory.attempts - initial;
            CHECK(status == LITRYN_OK && r.status == LITRYN_OK && r.update.committed);
        }
        memory.fail_on_attempt = 0;
        if (litryn_editor_session_state(s).revision == 1)
        {
            CHECK(bytes_are(s, frame_document) && litryn_editor_session_history(s).steps == 0);
            c.sequence = 2;
            CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
                  r.update.committed);
        }
        else
        {
            CHECK(status == LITRYN_OK && r.status == LITRYN_OK && r.update.committed);
        }
        CHECK(litryn_editor_session_state(s).revision == 2 &&
              litryn_editor_session_history(s).steps == 1);
        c = (litryn_editor_command){.sequence = 3, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
              bytes_are(s, frame_document));
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    printf("frame geometry: %zu allocation sites, atomic source/history or no effect\n", sites);
    return true;
}

static const char threaded_document[] =
    "\357\273\277-- keep\r\n"
    "\\page(p,width:8in,height:10in,bleed:0in){\r\n"
    "  \\frame(first,\n"
    "-- link\r\n"
    "x:1in,y:1in,width:3in,height:8in,inset:0in,gutter:0in,columns:1)\r\n"
    "  \\frame(last,x:4in,y:1in,width:3in,height:8in,inset:0in,gutter:0in,columns:1)\r\n"
    "}\r\n"
    "\\story(s,through:[first,last]){Exact \\emph{text}.}\r\n"
    "\r\n"
    "\r\n"
    "\\lua{error('no consent')}\r\n";

static bool order_journal(bool pages)
{
    /* Each page declaration moves as a unit, its body and any comment in it with it; the gap
     * stays in place. */
    static const char moved_page[] = "\\page(p,width:8in,height:10in,bleed:0in){\r\n"
                                     "  -- moves with its page\r\n"
                                     "  \\frame(first,x:1in,y:1in,width:3in,height:8in)\r\n"
                                     "  \\frame(last,x:4in,y:1in,width:3in,height:8in)\r\n"
                                     "}";
    static const char added_page[] = "\\page(q,width:7in,height:9in,bleed:0in)";
    static const char gap[] = "\r\n-- fixed gap\r\n";
    char document[2048];
    char page_expected[2048];
    const char *page_start = strstr(threaded_document, "\\page(");
    const char *page_end = strstr(page_start, "}\r\n");
    CHECK(page_end != NULL);
    ++page_end;
    if (pages)
    {
        const int before = (int)(page_start - threaded_document);
        CHECK(snprintf(document, sizeof(document), "%.*s%s%s%s%s", before, threaded_document,
                       moved_page, gap, added_page, page_end) > 0);
        CHECK(snprintf(page_expected, sizeof(page_expected), "%.*s%s%s%s%s", before,
                       threaded_document, added_page, gap, moved_page, page_end) > 0);
    }
    else
    {
        strcpy(document, threaded_document);
    }
    size_t sites = 0;
    for (size_t failure = 0; failure <= sites; ++failure)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        litryn_live_policy policy = session_policy();
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 91, &policy, document,
                                           strlen(document), &s) == LITRYN_OK);
        litryn_publishing_object_id order[] = {{"last"}, {"first"}};
        litryn_editor_command c = {.sequence = 1,
                                   .revision = 1,
                                   .kind = LITRYN_EDITOR_FRAME_THREAD,
                                   .text = "s",
                                   .length = 1,
                                   .frame_order = order,
                                   .frame_count = 2};
        if (pages)
        {
            strcpy(order[0].bytes, "q");
            strcpy(order[1].bytes, "p");
            c.kind = LITRYN_EDITOR_PAGE_ORDER;
            c.text = NULL;
            c.length = 0;
            c.frame_order = NULL;
            c.frame_count = 0;
            c.page_order = order;
            c.page_count = 2;
        }
        const size_t initial = memory.attempts;
        if (failure)
        {
            memory.fail_on_attempt = initial + failure;
        }
        litryn_editor_receipt r = {0};
        litryn_result status = litryn_editor_session_execute(s, &c, &r);
        if (!failure)
        {
            sites = memory.attempts - initial;
            CHECK(status == LITRYN_OK && r.status == LITRYN_OK && r.update.committed);
        }
        memory.fail_on_attempt = 0;
        if (litryn_editor_session_state(s).revision == 1)
        {
            CHECK(bytes_are(s, document) && litryn_editor_session_history(s).steps == 0);
            c.sequence = 2;
            CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
                  r.update.committed);
        }
        else
        {
            CHECK(status == LITRYN_OK && r.status == LITRYN_OK && r.update.committed);
        }
        CHECK(litryn_editor_session_state(s).revision == 2 &&
              litryn_editor_session_history(s).steps == 1 && !litryn_editor_session_trusted(s));
        size_t length;
        const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
        char expected[2048];
        /* The story's list, reordered in place. */
        const size_t list = (size_t)(strstr(threaded_document, "[first,last]") - threaded_document);
        strcpy(expected, threaded_document);
        memcpy(expected + list, "[last,first]", 12);
        if (pages)
        {
            strcpy(expected, page_expected);
        }
        CHECK(length == strlen(expected) && !memcmp(bytes, expected, length));
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.replayed);
        order[0].bytes[8] = 'x'; /* Even ignored tail bytes belong to exact receipt identity. */
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_ERROR_REVISION_MISMATCH);
        order[0].bytes[8] = 0;
        c.sequence = 3;
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK &&
              r.status == LITRYN_ERROR_REVISION_MISMATCH && !r.update.committed);
        c.sequence = 4;
        c.revision = 2;
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
              !r.update.committed && litryn_editor_session_history(s).steps == 1);
        strcpy(order[0].bytes, pages ? "p" : "first");
        c.sequence = 5;
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK &&
              r.status == LITRYN_ERROR_INVALID_ARGUMENT && !r.update.committed &&
              bytes_are(s, expected));
        c = (litryn_editor_command){.sequence = 6, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
              r.update.committed && bytes_are(s, document));
        c = (litryn_editor_command){.sequence = 7, .revision = 3, .kind = LITRYN_EDITOR_REDO};
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
              r.update.committed && bytes_are(s, expected));
        CHECK(litryn_editor_session_history(s).steps == 1 &&
              litryn_editor_session_history(s).cursor == 1 &&
              litryn_editor_session_projection(s).revision == 4);
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    printf("%s order: %zu allocation sites, exact source/history and receipt identity\n",
           pages ? "page" : "frame", sites);
    return true;
}

/* The session's one image as `#N` of its current revision: an image has no id (LANGUAGE_12 §3). */
static bool image_node(litryn_editor_session *s, char key[LITRYN_PUBLISHING_ID_BYTES])
{
    litryn_publishing_report graph = {0};
    litryn_publishing_view view;
    CHECK(litryn_editor_session_publishing(s, litryn_editor_session_state(s).revision, &graph) ==
              LITRYN_OK &&
          graph.result && litryn_publishing_get(graph.result, &view) == LITRYN_OK);
    memset(key, 0, LITRYN_PUBLISHING_ID_BYTES);
    for (size_t i = 0; i < view.node_count && !key[0]; ++i)
    {
        if (view.nodes[i].kind == LITRYN_PUBLISHING_NODE_IMAGE)
        {
            snprintf(key, LITRYN_PUBLISHING_ID_BYTES, "#%zu", i);
        }
    }
    litryn_publishing_destroy(graph.result);
    return key[0] != 0;
}

/* Fit once, crop and fit reach the image's group through the image command: one Undo step each,
 * a refusal stated as a tree refusal, and the window, fit and content-align part of the receipt. */
static bool image_group_commands(void)
{
#if LITRYN_NATIVE_RASTER
    static const char document[] =
        "\\page(p,width:8in,height:10in,bleed:0in){\n"
        "  \\image(\"images/27f45f710ae1d156.png\",x:1in,y:1in,width:4in)\n"
        "}\n";
    static const char cropped[] =
        "\\page(p,width:8in,height:10in,bleed:0in){\n"
        "  \\group(x:2in,y:1.5in,width:2in,height:1in,clip:bounds){\n"
        "  \\image(\"images/27f45f710ae1d156.png\",x:-1in,y:-0.5in,width:4in)\n"
        "  }\n"
        "}\n";
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    litryn_editor_session *session = NULL;
    CHECK(litryn_editor_session_create(litryn_allocator_system(), 782, &policy, document,
                                       strlen(document), &session) == LITRYN_OK);
    CHECK(litryn_editor_session_library_supply(session, "images/27f45f710ae1d156.png",
                                               test_png_bytes,
                                               sizeof(test_png_bytes)) == LITRYN_OK);
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    litryn_publishing_image image = {0};
    CHECK(image_node(session, image.id));
    for (size_t i = 0; i < 4; ++i)
    {
        image.lengths[i] = zero;
    }
    /* Nothing fits it: Fit once refuses with its reason, and nothing changes. */
    litryn_editor_command command = {.sequence = 1,
                                     .revision = 1,
                                     .compact_source = true,
                                     .kind = LITRYN_EDITOR_IMAGE,
                                     .image = &image,
                                     .image_operation = LITRYN_PUBLISHING_IMAGE_FIT_ONCE};
    for (size_t i = 0; i < 4; ++i)
    {
        command.image_window[i] = zero;
    }
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_ERROR_INVALID_ARGUMENT &&
          receipt.tree_refusal == LITRYN_PUBLISHING_TREE_NO_FIT && !receipt.update.committed &&
          bytes_are(session, document));
    /* A crop wraps it: the window and the image's place, in its page's coordinates. */
    const litryn_u64 window[4][2] = {{2, 1}, {3, 2}, {2, 1}, {1, 1}};
    for (size_t i = 0; i < 4; ++i)
    {
        command.image_window[i] = (litryn_quantity_length){
            .absolute = {window[i][0], window[i][1], false}, .em = {0, 1, false}};
    }
    image.lengths[0] = image.lengths[1] =
        (litryn_quantity_length){.absolute = {1, 1, false}, .em = {0, 1, false}};
    image.lengths[2] = (litryn_quantity_length){.absolute = {4, 1, false}, .em = {0, 1, false}};
    command.sequence = 2;
    command.image_operation = LITRYN_PUBLISHING_IMAGE_CROP;
    CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed && bytes_are(session, cropped) &&
          litryn_editor_session_history(session).steps == 1);
    CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
          receipt.replayed);
    /* The window is the request's: another one under the same sequence is another request. */
    command.image_window[2].absolute.numerator = 3;
    CHECK(litryn_editor_session_execute(session, &command, &receipt) ==
          LITRYN_ERROR_REVISION_MISMATCH);
    /* Fit, on the image's own group now: its fit and content-align, one more step. The image
     * is the group's child, a node later. */
    CHECK(image_node(session, image.id));
    for (size_t i = 0; i < 4; ++i)
    {
        command.image_window[i] = zero;
        image.lengths[i] = zero;
    }
    command.sequence = 3;
    command.revision = 2;
    command.image_operation = LITRYN_PUBLISHING_IMAGE_FIT;
    command.image_fit = LITRYN_PUBLISHING_FIT_COVER;
    command.image_align = 0;
    CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed &&
          litryn_editor_session_history(session).steps == 2);
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
    char text[1024];
    CHECK(length < sizeof(text));
    memcpy(text, bytes, length);
    text[length] = 0;
    CHECK(strstr(text, "fit:cover,content-align:top-left,x:2in") != NULL);
    /* The same fit again is no edit: accepted, nothing committed, no step. */
    command.sequence = 4;
    command.revision = 3;
    CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && !receipt.update.committed &&
          litryn_editor_session_history(session).steps == 2 &&
          litryn_editor_session_state(session).revision == 3);
    /* And Fit once writes that fit back as the image's own placement. */
    command.sequence = 5;
    command.revision = 3;
    command.image_operation = LITRYN_PUBLISHING_IMAGE_FIT_ONCE;
    command.image_fit = LITRYN_PUBLISHING_FIT_NONE;
    command.image_align = 0;
    CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    bytes = litryn_editor_session_bytes(session, &length);
    CHECK(length < sizeof(text));
    memcpy(text, bytes, length);
    text[length] = 0;
    CHECK(!strstr(text, "fit:") && !strstr(text, "content-align") &&
          strstr(text, "\\image(\"images/27f45f710ae1d156.png\",x:0in,y:0in,width:2in)"));
    /* None, with nothing fitting it any more, changes nothing either. */
    command.sequence = 6;
    command.revision = 4;
    command.image_operation = LITRYN_PUBLISHING_IMAGE_FIT;
    command.image_fit = LITRYN_PUBLISHING_FIT_NONE;
    CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && !receipt.update.committed &&
          litryn_editor_session_history(session).steps == 3 &&
          litryn_editor_session_state(session).revision == 4);
    litryn_editor_session_destroy(session);
    puts("PASS image group commands: refusal reasons, one Undo step each, exact receipts");
#endif
    return true;
}

/* x and y default to 0 (LANGUAGE_12_TASK amendment 17): the canvas's and the inspector's updates
 * of a frame, a rectangle and an image that state neither write the axis they change and leave an
 * unchanged one unstated, each one committed step. */
static bool unstated_positions_update(void)
{
    static const char document[] = "\\page(p,width:8in,height:10in,bleed:0in){\n"
                                   "  \\rectangle(width:2in,height:3in,fill:(r:1,g:2,b:3))\n"
                                   "  \\image(\"images/27f45f710ae1d156.png\",width:2in)\n"
                                   "  \\frame(f,width:3in,height:2in)\n"
                                   "}\n"
                                   "\\story(s,through:[f]){Text}\n";
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    litryn_editor_session *session = NULL;
    CHECK(litryn_editor_session_create(litryn_allocator_system(), 783, &policy, document,
                                       strlen(document), &session) == LITRYN_OK);
    CHECK(litryn_editor_session_library_supply(session, "images/27f45f710ae1d156.png",
                                               test_png_bytes,
                                               sizeof(test_png_bytes)) == LITRYN_OK);
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    litryn_editor_receipt receipt;
    /* The frame moved right by its X field alone. */
    litryn_editor_command frame = {
        .kind = LITRYN_EDITOR_FRAME_GEOMETRY,
        .sequence = 1,
        .revision = 1,
        .compact_source = true,
        .text = "f",
        .length = 1,
        .frame_fields = 1u << LITRYN_PUBLISHING_X,
        .frame_lengths = {
            [LITRYN_PUBLISHING_X] = {.absolute = {1, 1, false}, .em = {0, 1, false}}}};
    CHECK(litryn_editor_session_execute(session, &frame, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    CHECK(strstr((const char *)litryn_editor_session_bytes(session, &(size_t){0}),
                 "\\frame(f,x:1in,width:3in,height:2in)"));
    /* The rectangle dragged down: y written first, as a shape's new geometry is, x left 0. */
    litryn_publishing_graphic g = {
        .id = "#0", .page_id = "p", .kind = LITRYN_PUBLISHING_RECTANGLE, .rgb = {1, 2, 3}};
    for (size_t j = 0; j < 5; ++j)
    {
        g.lengths[j] = zero;
    }
    g.lengths[1].absolute.numerator = 2;
    g.lengths[2].absolute.numerator = 2;
    g.lengths[3].absolute.numerator = 3;
    litryn_editor_command graphic = {.sequence = 2,
                                     .revision = 2,
                                     .compact_source = true,
                                     .kind = LITRYN_EDITOR_GRAPHIC,
                                     .graphic = &g,
                                     .graphic_operation = LITRYN_PUBLISHING_GRAPHIC_UPDATE};
    CHECK(litryn_editor_session_execute(session, &graphic, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    CHECK(strstr((const char *)litryn_editor_session_bytes(session, &(size_t){0}),
                 "\\rectangle(y: 2in, width:2in,height:3in,"));
    /* The image moved right, its width kept: x written after its file, y left unstated. */
    litryn_publishing_image image = {
        .id = "#1", .page_id = "p", .specified = LITRYN_PUBLISHING_IMAGE_WIDTH_SET};
    memcpy(image.digest, test_png_digest, sizeof(image.digest));
    for (size_t i = 0; i < 4; ++i)
    {
        image.lengths[i] = zero;
    }
    image.lengths[0].absolute.numerator = 3;
    image.lengths[2].absolute.numerator = 2;
    litryn_editor_command placed = {.sequence = 3,
                                    .revision = 3,
                                    .compact_source = true,
                                    .kind = LITRYN_EDITOR_IMAGE,
                                    .image = &image,
                                    .image_operation = LITRYN_PUBLISHING_IMAGE_UPDATE};
    CHECK(litryn_editor_session_execute(session, &placed, &receipt) == LITRYN_OK);
#if LITRYN_NATIVE_RASTER
    CHECK(receipt.status == LITRYN_OK && receipt.update.committed);
    CHECK(strstr((const char *)litryn_editor_session_bytes(session, &(size_t){0}),
                 "\\image(\"images/27f45f710ae1d156.png\",x:3in,"));
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
#endif
    CHECK(litryn_editor_session_history(session).steps == (LITRYN_NATIVE_RASTER ? 3u : 2u));
    litryn_editor_session_destroy(session);
    puts("PASS unstated x and y: frame, shape and image updates write what they change");
    return true;
}

static bool image_journal(void)
{
    const char prefix[] = "\357\273\277-- exact\r\n"
                          "\\style(basic,objective:fit-first,align:start)\n"
                          "\\document(style:basic)\r\n"
                          "\\page(p,width:8in,height:10in,bleed:0in){\r\n"
                          "  \\frame(text,x:1in,y:1in,width:3in,height:2in)\r\n";
    const char suffix[] = "}\r\n"
                          "\\story(story,through:[text]){\\block(composer:line){Image story}}";
    /* Creation places the image last in its page's body, naming the path the editor gives the
     * bytes it acquired; an update keeps that file. */
    const char record[] = "  \\image(\"images/27f45f710ae1d156.png\",x:1in,y:1in,"
                          "width:2in)\r\n";
    const char created[] = "  \\image(\"images/27f45f710ae1d156.png\",x:1in,y:1in,"
                           "width:2in)\r\n";
    const char changed[] = "  \\image(\"images/27f45f710ae1d156.png\",x:4in,y:1in,"
                           "width:2in)\r\n";
    for (unsigned operation = 0; operation < (LITRYN_NATIVE_RASTER ? 2u : 1u); ++operation)
    {
        char document[2048], expected[2048];
        CHECK(snprintf(document, sizeof(document), "%s%s%s\r\n", prefix, operation ? record : "",
                       suffix) > 0);
        CHECK(snprintf(expected, sizeof(expected), "%s%s%s\r\n", prefix,
                       operation == 0 ? created : changed, suffix) > 0);
        size_t sites = 0;
        for (size_t failure = 0; failure <= sites; ++failure)
        {
            test_allocator_state memory = {0};
            litryn_live_policy policy = session_policy();
            policy.editable = true;
            litryn_editor_session *session = NULL;
            CHECK(litryn_editor_session_create(test_allocator_make(&memory), 781, &policy, document,
                                               strlen(document), &session) == LITRYN_OK);
            /* An update's document already holds the file its image names. */
            CHECK(!operation || litryn_editor_session_library_supply(
                                    session, "images/27f45f710ae1d156.png", test_png_bytes,
                                    sizeof(test_png_bytes)) == LITRYN_OK);
            /* An image has no id: a new one is asked for with none, and the written one is node
             * 1, after the frame. */
            litryn_publishing_image image = {.page_id = "p",
                                             .specified = LITRYN_PUBLISHING_IMAGE_WIDTH_SET};
            memcpy(image.id, operation ? "#1" : "", operation ? 3 : 1);
            memcpy(image.digest, test_png_digest, sizeof(image.digest));
            for (size_t i = 0; i < 4; ++i)
                image.lengths[i] = (litryn_quantity_length){.absolute = {i < 2 ? 1u : 2u, 1, false},
                                                            .em = {0, 1, false}};
            litryn_editor_receipt receipt;
            if (operation)
            {
                const litryn_editor_command acquire = {.sequence = 1,
                                                       .revision = 1,
                                                       .compact_source = true,
                                                       .kind = LITRYN_EDITOR_IMAGE,
                                                       .image = &image,
                                                       .image_operation =
                                                           LITRYN_PUBLISHING_IMAGE_UPDATE,
                                                       .text = test_png_bytes,
                                                       .length = sizeof(test_png_bytes)};
                CHECK(litryn_editor_session_execute(session, &acquire, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK && !receipt.update.committed &&
                      !litryn_editor_session_history(session).steps &&
                      bytes_are(session, document));
                const size_t retained = litryn_editor_session_state(session).live_bytes;
                CHECK(litryn_editor_session_execute(session, &acquire, &receipt) == LITRYN_OK &&
                      receipt.replayed && !receipt.update.committed &&
                      litryn_editor_session_state(session).revision == 1 &&
                      litryn_editor_session_state(session).live_bytes == retained &&
                      !litryn_editor_session_history(session).steps);
            }
            if (operation == 1)
                image.lengths[0].absolute.numerator = 4;
            litryn_editor_command command = {.sequence = 2,
                                             .revision = 1,
                                             .compact_source = true,
                                             .kind = LITRYN_EDITOR_IMAGE,
                                             .image = &image,
                                             .image_operation =
                                                 (litryn_publishing_image_operation)operation,
                                             .text = operation ? NULL : test_png_bytes,
                                             .length = operation ? 0 : sizeof(test_png_bytes)};
            const size_t before = memory.attempts;
            memory.fail_on_attempt = failure ? before + failure : 0;
            const litryn_result status = litryn_editor_session_execute(session, &command, &receipt);
#if !LITRYN_NATIVE_RASTER
            CHECK(status == LITRYN_OK && receipt.status == LITRYN_ERROR_INVALID_ARGUMENT &&
                  !receipt.update.committed && bytes_are(session, document) &&
                  !litryn_editor_session_history(session).steps);
            CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
                  receipt.replayed);
            (void)before;
#else
            if (!failure)
            {
                sites = memory.attempts - before;
                CHECK(status == LITRYN_OK && receipt.status == LITRYN_OK &&
                      receipt.update.committed);
            }
            memory.fail_on_attempt = 0;
            if (litryn_editor_session_state(session).revision == 1)
            {
                CHECK(bytes_are(session, document) &&
                      !litryn_editor_session_history(session).steps);
                command.sequence = 3;
                CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK && receipt.update.committed);
            }
            else
                CHECK(status == LITRYN_OK && receipt.status == LITRYN_OK &&
                      receipt.update.committed);
            CHECK(bytes_are(session, expected) &&
                  litryn_editor_session_history(session).steps == 1 &&
                  litryn_editor_session_state(session).revision == 2 &&
                  !litryn_editor_session_trusted(session));
            CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
                  receipt.replayed);
            image.id[20] = 'x';
            CHECK(litryn_editor_session_execute(session, &command, &receipt) ==
                  LITRYN_ERROR_REVISION_MISMATCH);
            image.id[20] = 0;
            image.digest[0] ^= 1;
            CHECK(litryn_editor_session_execute(session, &command, &receipt) ==
                  LITRYN_ERROR_REVISION_MISMATCH);
            image.digest[0] ^= 1;
            if (!operation)
            {
                unsigned char different[sizeof(test_png_bytes)];
                memcpy(different, test_png_bytes, sizeof(different));
                different[sizeof(different) - 1] ^= 1;
                command.text = different;
                CHECK(litryn_editor_session_execute(session, &command, &receipt) ==
                      LITRYN_ERROR_REVISION_MISMATCH);
                command.text = test_png_bytes;
            }
            command.sequence = 4;
            CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_ERROR_REVISION_MISMATCH && !receipt.update.committed);
            if (operation == 1)
            {
                command.sequence = 5;
                command.revision = 2;
                CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK && !receipt.update.committed &&
                      bytes_are(session, expected));
            }
            command =
                (litryn_editor_command){.sequence = 6, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
            CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && bytes_are(session, document));
            command =
                (litryn_editor_command){.sequence = 7, .revision = 3, .kind = LITRYN_EDITOR_REDO};
            CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && bytes_are(session, expected) &&
                  litryn_editor_session_history(session).steps == 1 &&
                  litryn_editor_session_history(session).cursor == 1);
            if (!failure)
            {
                /* Successful rendering after real shared-journal traversal needs
                 * the resource bank, native scene and explicit trust together. */
                command = (litryn_editor_command){
                    .sequence = 8, .revision = 4, .kind = LITRYN_EDITOR_TRUST};
                CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK);
                litryn_live_report report;
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY &&
                      report.revision == 4);
                /* Exact source and the acquired file, at the path the source names, into a fresh
                 * editor owner. No history, execution consent or old publication is imported. */
                CHECK(litryn_editor_session_resource_count(session) == 1);
                litryn_vector held = {0};
                litryn_live_resource file = {0};
                CHECK(litryn_editor_session_library_get(session, 0, &held, &file) == LITRYN_OK &&
                      file.length == sizeof(test_png_bytes) &&
                      !memcmp(file.bytes, test_png_bytes, file.length));
                litryn_editor_session *reopened = NULL;
                CHECK(litryn_editor_session_create(litryn_allocator_system(), 782, &policy,
                                                   expected, strlen(expected),
                                                   &reopened) == LITRYN_OK);
                CHECK(litryn_editor_session_library_supply(reopened, "images/27f45f710ae1d156.png",
                                                           file.bytes, file.length) == LITRYN_OK);
                litryn_vector_destroy(&held);
                CHECK(bytes_are(reopened, expected) && !litryn_editor_session_trusted(reopened) &&
                      !litryn_editor_session_history(reopened).steps &&
                      litryn_editor_session_state(reopened).revision == 1 &&
                      !litryn_editor_session_state(reopened).publications);
                /* Reopen imports no trust; this source holds nothing to execute. */
                CHECK(litryn_editor_session_prepare(reopened, &report) == LITRYN_OK);
                command = (litryn_editor_command){
                    .sequence = 1, .revision = 1, .kind = LITRYN_EDITOR_TRUST};
                CHECK(litryn_editor_session_execute(reopened, &command, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK);
                CHECK(litryn_editor_session_prepare(reopened, &report) == LITRYN_OK &&
                      report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
                CHECK(!litryn_editor_session_history(reopened).steps &&
                      bytes_are(reopened, expected));
                litryn_editor_session_destroy(reopened);
            }
#endif
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count && !memory.metadata_error);
        }
        printf(
            "image journal %u: %zu allocation sites, exact source/replay/history; PNG enabled=%u\n",
            operation, sites, LITRYN_NATIVE_RASTER);
    }
    return true;
}

static bool graphic_journal(unsigned operation)
{
    const char prefix[] = "\xef\xbb\xbf-- exact\r\n\\page(p,width:8in,height:10in,bleed:0in)";
    /* A page without a body gains one holding the new declaration; deleting keeps the braces. */
    const char record[] = "{\r\n  \\rectangle(x:1in,y:1in,width:2in,"
                          "height:3in,fill:(r:1,g:2,b:3))\r\n}";
    const char changed[] = "{\r\n  \\rectangle(x:4in,y:1in,width:2in,"
                           "height:3in,fill:(r:1,g:2,b:3))\r\n}";
    char document[1024], expected[1024];
    CHECK(snprintf(document, sizeof(document), "%s%s\r\n", prefix, operation ? record : "") > 0);
    CHECK(snprintf(expected, sizeof(expected), "%s%s\r\n", prefix,
                   operation == 0 ? record : changed) > 0);
    size_t sites = 0;
    for (size_t failure = 0; failure <= sites; ++failure)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *session = NULL;
        litryn_live_policy policy = session_policy();
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 91, &policy, document,
                                           strlen(document), &session) == LITRYN_OK);
        /* A new rectangle has no id; the one to update is node 0, `#0`. */
        litryn_publishing_graphic g = {
            .page_id = "p", .kind = LITRYN_PUBLISHING_RECTANGLE, .rgb = {1, 2, 3}};
        if (operation == 1)
            memcpy(g.id, "#0", 3);
        for (size_t j = 0; j < 5; ++j)
            g.lengths[j] = (litryn_quantity_length){.absolute = {j < 2    ? 1
                                                                 : j == 4 ? 0
                                                                          : j,
                                                                 1, false},
                                                    .em = {0, 1, false}};
        if (operation == 1)
            g.lengths[0].absolute.numerator = 4;
        litryn_editor_command c = {.sequence = 1,
                                   .revision = 1,
                                   .compact_source = true,
                                   .kind = LITRYN_EDITOR_GRAPHIC,
                                   .graphic = &g,
                                   .graphic_operation =
                                       (litryn_publishing_graphic_operation)operation};
        const size_t initial = memory.attempts;
        if (failure)
            memory.fail_on_attempt = initial + failure;
        litryn_editor_receipt r = {0};
        const litryn_result status = litryn_editor_session_execute(session, &c, &r);
        if (!failure)
        {
            sites = memory.attempts - initial;
            CHECK(status == LITRYN_OK && r.status == LITRYN_OK && r.update.committed);
        }
        memory.fail_on_attempt = 0;
        if (litryn_editor_session_state(session).revision == 1)
        {
            CHECK(bytes_are(session, document) &&
                  litryn_editor_session_history(session).steps == 0);
            c.sequence = 2;
            CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
                  r.status == LITRYN_OK && r.update.committed);
        }
        else
            CHECK(status == LITRYN_OK && r.status == LITRYN_OK && r.update.committed);
        CHECK(bytes_are(session, expected) && litryn_editor_session_state(session).revision == 2 &&
              litryn_editor_session_history(session).steps == 1 &&
              !litryn_editor_session_trusted(session));
        CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK && r.replayed);
        ++g.rgb[2];
        CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_ERROR_REVISION_MISMATCH);
        --g.rgb[2];
        g.id[20] = 'x';
        CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_ERROR_REVISION_MISMATCH);
        g.id[20] = 0;
        c.sequence = 3;
        CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
              r.status == LITRYN_ERROR_REVISION_MISMATCH && !r.update.committed);
        if (operation == 1)
        {
            c.sequence = 4;
            c.revision = 2;
            CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
                  r.status == LITRYN_OK && !r.update.committed && bytes_are(session, expected));
        }
        c = (litryn_editor_command){.sequence = 5, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
              r.status == LITRYN_OK && bytes_are(session, document));
        c = (litryn_editor_command){.sequence = 6, .revision = 3, .kind = LITRYN_EDITOR_REDO};
        CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
              r.status == LITRYN_OK && bytes_are(session, expected));
        CHECK(litryn_editor_session_history(session).steps == 1 &&
              litryn_editor_session_history(session).cursor == 1);
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    printf("graphic journal %u: %zu allocation sites, exact replay/source/history\n", operation,
           sites);
    return true;
}

static bool decorations_journal(unsigned operation)
{
    const char *prefix = "\xef\xbb\xbf-- exact\r\n";
    const char *suffix = "\r\n\\artwork(base){\\frame(header,x:1in,y:0in,width:3in,"
                         "height:1in){Header}}\r\n\\artwork(other){\\frame(footer,x:1in,"
                         "y:9in,width:3in,height:1in){Footer}}";
    const char *before[] = {"\\page(p,width:8in,height:10in,bleed:0in)",
                            "\\page(p,width:8in,height:10in,bleed:0in,decorations:[base])",
                            "\\page(p,width:8in,height:10in,bleed:0in,decorations:[base])"};
    const char *after[] = {"\\page(p,width:8in,height:10in,bleed:0in, decorations: [base])",
                           "\\page(p,width:8in,height:10in,bleed:0in,decorations:[base, other])",
                           "\\page(p,width:8in,height:10in,bleed:0in,decorations:[])"};
    static const litryn_publishing_object_id lists[3][2] = {
        {{"base"}}, {{"base"}, {"other"}}, {{""}}};
    static const size_t counts[] = {1, 2, 0};
    char document[1024];
    char expected[1024];
    CHECK(operation < 3 &&
          snprintf(document, sizeof(document), "%s%s%s", prefix, before[operation], suffix) > 0 &&
          snprintf(expected, sizeof(expected), "%s%s%s", prefix, after[operation], suffix) > 0);
    size_t sites = 0;
    for (size_t failure = 0; failure <= sites; ++failure)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *session = NULL;
        litryn_live_policy policy = session_policy();
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 91, &policy, document,
                                           strlen(document), &session) == LITRYN_OK);
        litryn_publishing_object_id list[2];
        memcpy(list, lists[operation], sizeof(list));
        litryn_editor_command c = {.sequence = 1,
                                   .revision = 1,
                                   .kind = LITRYN_EDITOR_OWNER_DECORATIONS,
                                   .text = "p",
                                   .length = 1,
                                   .decorations = list,
                                   .decoration_count = counts[operation]};
        const size_t initial = memory.attempts;
        if (failure)
            memory.fail_on_attempt = initial + failure;
        litryn_editor_receipt r = {0};
        const litryn_result status = litryn_editor_session_execute(session, &c, &r);
        if (!failure)
        {
            sites = memory.attempts - initial;
            CHECK(status == LITRYN_OK && r.status == LITRYN_OK && r.update.committed);
        }
        memory.fail_on_attempt = 0;
        if (litryn_editor_session_state(session).revision == 1)
        {
            CHECK(bytes_are(session, document) &&
                  litryn_editor_session_history(session).steps == 0);
            c.sequence = 2;
            CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
                  r.status == LITRYN_OK && r.update.committed);
        }
        else
            CHECK(status == LITRYN_OK && r.status == LITRYN_OK && r.update.committed);
        CHECK(bytes_are(session, expected) && litryn_editor_session_state(session).revision == 2 &&
              litryn_editor_session_history(session).steps == 1 &&
              !litryn_editor_session_trusted(session));
        CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK && r.replayed);
        /* The same sequence with a changed payload: another artwork, or another count. */
        if (counts[operation])
        {
            list[0].bytes[20] = 'x';
            CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_ERROR_REVISION_MISMATCH);
            list[0].bytes[20] = 0;
        }
        if (counts[operation])
        {
            c.decoration_count = counts[operation] - 1;
            CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_ERROR_REVISION_MISMATCH);
            c.decoration_count = counts[operation];
        }
        c.sequence = 3;
        CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
              r.status == LITRYN_ERROR_REVISION_MISMATCH && !r.update.committed);
        c.sequence = 4;
        c.revision = 2;
        CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
              r.status == LITRYN_OK && !r.update.committed && bytes_are(session, expected));
        c = (litryn_editor_command){.sequence = 5, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
              r.status == LITRYN_OK && r.update.committed && bytes_are(session, document));
        c = (litryn_editor_command){.sequence = 6, .revision = 3, .kind = LITRYN_EDITOR_REDO};
        CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
              r.status == LITRYN_OK && r.update.committed && bytes_are(session, expected));
        CHECK(litryn_editor_session_history(session).steps == 1 &&
              litryn_editor_session_history(session).cursor == 1);
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    if (operation == 0)
    {
        /* Decorations by page are edited in source: refused, and nothing changes. */
        char keyed[1024];
        CHECK(snprintf(keyed, sizeof(keyed), "%s%s%s", prefix,
                       "\\page(p,width:8in,height:10in,decorations:(rest:[base]))", suffix) > 0);
        litryn_editor_session *session = NULL;
        litryn_live_policy policy = session_policy();
        CHECK(litryn_editor_session_create(litryn_allocator_system(), 91, &policy, keyed,
                                           strlen(keyed), &session) == LITRYN_OK);
        litryn_publishing_object_id list[1] = {{"other"}};
        const litryn_editor_command c = {.sequence = 1,
                                         .revision = 1,
                                         .kind = LITRYN_EDITOR_OWNER_DECORATIONS,
                                         .text = "p",
                                         .length = 1,
                                         .decorations = list,
                                         .decoration_count = 1};
        litryn_editor_receipt r = {0};
        CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
              r.status == LITRYN_ERROR_INVALID_ARGUMENT && !r.update.committed &&
              bytes_are(session, keyed) && litryn_editor_session_history(session).steps == 0);
        litryn_editor_session_destroy(session);
    }
    printf("decorations journal %u: %zu allocation sites, exact replay/no-op/Undo/Redo\n",
           operation, sites);
    return true;
}

static bool frame_record_journal(bool create)
{
    char expected[2048];
    /* The frame line including its indent and preceding line ending; creation makes the new
     * record the last child of the page's body. */
    const size_t record = (size_t)(strstr(frame_document, "\\frame(f,") - frame_document) - 4;
    const size_t end = (size_t)(strstr(frame_document, "columns:1)") - frame_document) + 10;
    if (create)
    {
        /* One column is the default and stays absent; the story's list names the copy after
         * f. */
        const char added[] = "  \\frame(copy,x:2in,y:1in,width:3in,height:8in)\r\n";
        const size_t close = (size_t)(strstr(frame_document, "}\r\n") - frame_document);
        char placed[2048];
        memcpy(placed, frame_document, close);
        strcpy(placed + close, added);
        strcat(placed, frame_document + close);
        const size_t list = (size_t)(strstr(placed, "through:[f]") - placed) + 10;
        memcpy(expected, placed, list);
        strcpy(expected + list, ",copy");
        strcat(expected, placed + list);
    }
    else
    {
        /* Deleting the frame also drops it from its story's list. */
        char removed[2048];
        memcpy(removed, frame_document, record);
        strcpy(removed + record, frame_document + end);
        const size_t list = (size_t)(strstr(removed, "through:[f]") - removed) + 9;
        memcpy(expected, removed, list);
        strcpy(expected + list, removed + list + 1);
    }
    size_t sites = 0;
    for (size_t failure = 0; failure <= sites; ++failure)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        litryn_live_policy policy = session_policy();
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 91, &policy,
                                           frame_document, sizeof(frame_document) - 1,
                                           &s) == LITRYN_OK);
        litryn_publishing_frame_create spec = {
            .id = {"copy"}, .page = {"p"}, .story = {"s"}, .after = {"f"}, .columns = 1};
        const litryn_u64 numerators[] = {2, 1, 3, 8, 0, 0};
        for (size_t i = 0; i < LITRYN_PUBLISHING_FRAME_LENGTHS; ++i)
        {
            spec.lengths[i] = (litryn_quantity_length){.absolute = {numerators[i], 1, false},
                                                       .em = {0, 1, false}};
        }
        litryn_publishing_object_id subject = {"f"};
        litryn_publishing_tree_request removal = {
            .action = LITRYN_PUBLISHING_TREE_DELETE, .ids = &subject, .count = 1};
        litryn_editor_command c = {.sequence = 1,
                                   .revision = 1,
                                   .compact_source = true,
                                   .kind = create ? LITRYN_EDITOR_FRAME_CREATE
                                                  : LITRYN_EDITOR_PAGE_TREE,
                                   .frame_create = create ? &spec : NULL,
                                   .tree = create ? NULL : &removal};
        const size_t initial = memory.attempts;
        if (failure)
        {
            memory.fail_on_attempt = initial + failure;
        }
        litryn_editor_receipt r = {0};
        litryn_result status = litryn_editor_session_execute(s, &c, &r);
        if (!failure)
        {
            sites = memory.attempts - initial;
            CHECK(status == LITRYN_OK && r.status == LITRYN_OK && r.update.committed);
        }
        memory.fail_on_attempt = 0;
        if (litryn_editor_session_state(s).revision == 1)
        {
            CHECK(bytes_are(s, frame_document) && litryn_editor_session_history(s).steps == 0);
            c.sequence = 2;
            CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
                  r.update.committed);
        }
        else
        {
            CHECK(status == LITRYN_OK && r.status == LITRYN_OK && r.update.committed);
        }
        CHECK(bytes_are(s, expected) && litryn_editor_session_history(s).steps == 1 &&
              !litryn_editor_session_trusted(s));
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.replayed);
        if (create)
        {
            spec.columns = 2;
            CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_ERROR_REVISION_MISMATCH);
            spec.columns = 1;
        }
        else
        {
            subject.bytes[0] = 'x';
            CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_ERROR_REVISION_MISMATCH);
            subject.bytes[0] = 'f';
        }
        c.sequence = 3;
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK &&
              r.status == LITRYN_ERROR_REVISION_MISMATCH && !r.update.committed);
        c.sequence = 4;
        c.revision = 2;
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK &&
              r.status == LITRYN_ERROR_INVALID_ARGUMENT && !r.update.committed &&
              bytes_are(s, expected)); /* Existing new ID or already deleted ID. */
        litryn_publishing_report graph;
        litryn_publishing_view view;
        CHECK(litryn_editor_session_publishing(s, 2, &graph) == LITRYN_OK && graph.result);
        CHECK(litryn_publishing_get(graph.result, &view) == LITRYN_OK && view.story_count == 1);
        CHECK(view.frame_count == (create ? 2u : 0u) &&
              view.stories[0].first_frame == (create ? 0u : SIZE_MAX));
        litryn_publishing_destroy(graph.result);
        c = (litryn_editor_command){.sequence = 5, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
              r.update.committed && bytes_are(s, frame_document));
        c = (litryn_editor_command){.sequence = 6, .revision = 3, .kind = LITRYN_EDITOR_REDO};
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
              r.update.committed && bytes_are(s, expected));
        CHECK(litryn_editor_session_history(s).steps == 1 &&
              litryn_editor_session_history(s).cursor == 1 &&
              litryn_editor_session_projection(s).revision == 4);
        if (create)
        {
            litryn_publishing_object_id copy = {"copy"};
            litryn_publishing_tree_request remove_copy = {
                .action = LITRYN_PUBLISHING_TREE_DELETE, .ids = &copy, .count = 1};
            c = (litryn_editor_command){.sequence = 7,
                                        .revision = 4,
                                        .kind = LITRYN_EDITOR_PAGE_TREE,
                                        .tree = &remove_copy};
            CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
                  r.update.committed && bytes_are(s, frame_document) &&
                  litryn_editor_session_history(s).steps == 2);
        }
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    printf("frame %s: %zu allocation sites, exact source/journal and independent trust\n",
           create ? "create" : "delete", sites);
    return true;
}

/* Use actual captured stops, not guessed source offsets, for a selected story. */
static bool story_caret(litryn_editor_session *session, litryn_live_edit_target *out)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK && geometry.framed);
    for (size_t i = 0; i < geometry.count * 2; ++i)
    {
        litryn_native_edit_stop stop;
        if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) ==
                LITRYN_OK &&
            stop.logical == 0 && !stop.after)
        {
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
            return true;
        }
    }
    CHECK(false);
    return false;
}

static bool session_holds(litryn_editor_session *s, const char *needle);

/* Every style writer edits a flat style in place (amendment 12): each change composes, and Undo
 * returns the exact bytes. */
static bool flat_style_writers(void)
{
    static const char source[] = "\\style(body)\n"
                                 "\\paginate(s){\\block(body){A paragraph of text.}}\n";
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1938, &policy, source,
                                       sizeof(source) - 1, &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK);
    litryn_editor_command c[4] = {
        {.kind = LITRYN_EDITOR_STYLE_PROPERTY,
         .property = {.field = LITRYN_PRESENTATION_SIZE,
                      .size = {.absolute = {1, 6, false}, .em = {0, 1, false}}}},
        {.kind = LITRYN_EDITOR_STYLE_PARAGRAPH,
         .paragraph_field = LITRYN_PUBLISHING_LEADING,
         .paragraph_length = {.absolute = {1, 4, false}, .em = {0, 1, false}}},
        {.kind = LITRYN_EDITOR_STYLE_PARAGRAPH,
         .paragraph_field = LITRYN_PUBLISHING_COMPOSER,
         .paragraph_choice = 1},
        {.kind = LITRYN_EDITOR_STYLE_COMPOSITION,
         .composition_field = LITRYN_COMPOSITION_HYPHENATION,
         .composition_amount = 0}};
    static const char *const after[4] = {
        "\\style(body,font-size:", "\\style(body,leading:0.25in,font-size:",
        "\\style(body,composer:line,leading:", "\\style(body,hyphenate:false,composer:line,"};
    for (unsigned i = 0; i < 4; ++i)
    {
        c[i].sequence = i + 1;
        c[i].revision = i + 1;
        if (c[i].kind != LITRYN_EDITOR_STYLE_PARAGRAPH)
        {
            memcpy(c[i].style.bytes, "body", 5);
        }
        else
        {
            c[i].text = "body";
            c[i].length = 4;
        }
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &c[i], &receipt) == LITRYN_OK);
        if (receipt.status != LITRYN_OK || !receipt.update.committed)
            fprintf(stderr, "flat style writer %u: status %d\n", i, (int)receipt.status);
        CHECK(receipt.status == LITRYN_OK && receipt.update.committed);
        if (!session_holds(session, after[i]))
        {
            size_t length = 0;
            const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
            fprintf(stderr, "flat style writer %u: %.*s\n", i, (int)length, (const char *)bytes);
        }
        CHECK(session_holds(session, after[i]));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK);
        if (report.status != LITRYN_OK)
            fprintf(stderr, "flat style writer %u: %.*s\n", i,
                    (int)report.document.runtime.diagnostic_length, report.document.diagnostic);
        CHECK(report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    }
    for (unsigned i = 0; i < 4; ++i)
    {
        litryn_editor_command undo = {
            .sequence = 5 + i, .revision = 5 + i, .kind = LITRYN_EDITOR_UNDO};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
    }
    CHECK(bytes_are(session, source));
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    puts("PASS every style writer edits a flat style, composes and undoes exactly");
    return true;
}

static bool equals_cold(litryn_editor_session *s, const litryn_live_report *warm_report);

/* The current facts equal composing the same bytes cold with the complete search, the optimizer's
 * reference oracle, with no reuse. */
static bool equals_reference(litryn_editor_session *s, const litryn_live_report *warm_report)
{
    size_t length = 0;
    const unsigned char *source = litryn_editor_session_bytes(s, &length);
    static test_allocation tracking[16384];
    memset(tracking, 0, sizeof(tracking));
    test_allocator_state memory = {.tracking = tracking, .tracking_capacity = 16384};
    litryn_live_native_policy native = session_native;
    native.reference_search = true;
    litryn_live_policy policy = session_policy();
    policy.native = &native;
    litryn_editor_session *cold = NULL;
    litryn_live_report report;
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 7, &policy,
                                       (const char *)source, length, &cold) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(cold, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    litryn_vector warm = {0}, expected = {0};
    CHECK(litryn_editor_session_facts(s, warm_report->revision, warm_report->publication,
                                      16 * 1024 * 1024, &warm) == LITRYN_OK);
    CHECK(litryn_editor_session_facts(cold, report.revision, report.publication, 16 * 1024 * 1024,
                                      &expected) == LITRYN_OK);
    CHECK(warm.length == expected.length && !memcmp(warm.data, expected.data, expected.length));
    litryn_vector_destroy(&warm);
    litryn_vector_destroy(&expected);
    litryn_editor_session_destroy(cold);
    CHECK(!memory.live_count);
    return true;
}

/* The caret stops' x at logical positions 0 to count of the published text. */
static bool stop_xs(litryn_editor_session *session, size_t count, litryn_i64 *out)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
    for (size_t at = 0; at <= count; ++at)
    {
        bool found = false;
        for (size_t i = 0; i < geometry.count * 2 && !found; ++i)
        {
            litryn_native_edit_stop stop;
            if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) ==
                    LITRYN_OK &&
                stop.logical == at)
            {
                out[at] = stop.x;
                found = true;
            }
        }
        CHECK(found);
    }
    return true;
}

/* Opening a document sizes its paginate's pages, then composes the publication, replaying with
 * plans reused the plans sizing searched (each story's two stores are partners). The opening's
 * usage reports that search: the same work a composition with no plan reuse reports for one of its
 * two passes, certified fitting included, beside the result it made. An edit composes once at the
 * last page counts and reports the search of what it composed again. */
static bool opening_reports_its_search(void)
{
    static const char source[] =
        "\\style(basic, align: justify, glyph-scaling: (min: 99%, max: 101%), protrusion: true)\n"
        "\\document(style: basic)\n"
        "\\paginate(text, width: 4in, height: 5in, margin: 0.5in){Typography begins with the "
        "rhythm of ordinary prose. The same words can form an uneven edge or a carefully "
        "justified column, and the reader feels the difference before naming it.\n\n"
        "Narrow measures make the differences easy to inspect. A line may remain underfull when "
        "its spaces cannot absorb the available width, and optical margins let punctuation hang "
        "a little past the edge.}\n";
    const litryn_live_native_policy saved = session_native;
    litryn_live_report opened[2];
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        test_allocator_state memory = {0};
        session_native = saved;
        session_native.reuse_plans = reuse;
        litryn_live_policy policy = session_policy();
        litryn_editor_session *s = NULL;
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 2161 + reuse, &policy,
                                           source, sizeof(source) - 1, &s) == LITRYN_OK);
        litryn_live_report *report = &opened[reuse];
        CHECK(litryn_editor_session_prepare(s, report) == LITRYN_OK &&
              report->phase == LITRYN_LIVE_READY && report->status == LITRYN_OK);
        CHECK(report->flow_passes == 1 && report->optimized && report->optical_edges);
        CHECK(report->search_details[2] && report->search_details[3] && report->optimizer_edges);
        /* An edit's own search, reported as such. */
        const size_t at = (size_t)(strstr(source, "Narrow") - source);
        const litryn_editor_source_change change = {at, at, "Z", 1};
        litryn_editor_command c = {.sequence = 1,
                                   .revision = 1,
                                   .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                   .changes = &change,
                                   .count = 1};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        litryn_live_report edited;
        CHECK(litryn_editor_session_prepare(s, &edited) == LITRYN_OK &&
              edited.phase == LITRYN_LIVE_READY && edited.status == LITRYN_OK);
        CHECK(edited.search_details[3] && edited.optimizer_edges);
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    session_native = saved;
    /* Without reuse, both passes search; with it, the final pass replays sizing's plans. */
    const litryn_live_report *off = &opened[0], *on = &opened[1];
    CHECK(on->selected_lines == off->selected_lines && on->optical_edges == off->optical_edges &&
          on->adjusted_spaces == off->adjusted_spaces);
    for (size_t i = 2; i < 4; ++i)
    {
        CHECK(2 * on->search_details[i] == off->search_details[i]);
    }
    CHECK(2 * on->optimizer_certified == off->optimizer_certified);
    printf("PASS an opening reports the search its replayed plans came from: %zu certified "
           "fitting queries of %zu, %zu edges\n",
           on->search_details[3], on->search_details[2], on->optimizer_edges);
    return true;
}

/* `tracking` (LANGUAGE_12 §6) through the style-property writer: each caret stop between tracked
 * letters stands after its letter's spacing, exactly one rounded amount of the text's own size per
 * letter, the line's last letter takes none, and a narrow paragraph's lines break where its tracked
 * width says; Undo restores the source. */
static bool tracking_writer_and_caret(void)
{
    static const char *const sources[] = {
        "\\style(body)\n\\paginate(s){\\block(body){HHHH}}\n",
        "\\style(body)\n\\paginate(s, width: 2.5in, height: 6in, margin: 0.25in){\\block(body){The "
        "pilots read "
        "the channel from the colour of the water before the tide turns, and the harbour master "
        "writes down what they saw.}}\n",
        /* Justified and hyphenated: lines that start or end at a reshaped break are composed
         * exactly, the others through the index. */
        "\\style(body)\n\\style(basic, align: justify, hyphenate: true)\n\\document(style: basic)\n"
        "\\paginate(s, width: 2in, height: 6in, margin: 0.25in){\\block(body){Extraordinarily "
        "unmanageable circumstances notwithstanding, the harbourmaster's administrative "
        "responsibilities encompassed navigational documentation, meteorological observations and "
        "hydrographical measurements.}}\n"};
    litryn_i64 before[5], after[5];
    size_t lines[2] = {0};
    for (unsigned k = 0; k < 3; ++k)
    {
        /* A hyphenated tracked line composes exactly, holding more allocations at once. */
        static test_allocation tracking[16384];
        memset(tracking, 0, sizeof(tracking));
        test_allocator_state memory = {.tracking = tracking, .tracking_capacity = 16384};
        litryn_live_native_policy native = session_native;
        native.reuse_plans = true;
        litryn_live_policy policy = session_policy();
        policy.native = &native;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1941 + k, &policy,
                                           sources[k], strlen(sources[k]), &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK);
        lines[0] = report.selected_lines;
        if (!k)
        {
            CHECK(stop_xs(session, 4, before));
        }
        litryn_editor_command c = {
            .sequence = 1,
            .revision = 1,
            .kind = LITRYN_EDITOR_STYLE_PROPERTY,
            .property = {.field = LITRYN_PRESENTATION_TRACKING,
                         .text = (const unsigned char *)(k ? "0.1em" : "0.25em"),
                         .length = k ? 5 : 6}};
        memcpy(c.style.bytes, "body", 5);
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(session_holds(session,
                            k ? "\\style(body,tracking:0.1em)" : "\\style(body,tracking:0.25em)"));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK);
        if (report.status != LITRYN_OK)
            fprintf(stderr, "tracking %u: status %d %.*s\n", k, (int)report.status,
                    (int)report.document.runtime.diagnostic_length, report.document.diagnostic);
        CHECK(report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        lines[1] = report.selected_lines;
        if (!k)
        {
            CHECK(stop_xs(session, 4, after));
            /* 0.25em of 12pt, from the materialized size, rounded once. */
            const litryn_i64 size = (litryn_i64)((UINT64_C(4294967296) + 3) / 6);
            const litryn_i64 amount = (size + 2) / 4;
            CHECK(before[0] == after[0]);
            for (size_t i = 1; i <= 4; ++i)
            {
                const litryn_i64 moved = (after[i] - after[0]) - (before[i] - before[0]);
                if (moved != (litryn_i64)(i < 4 ? i : 3) * amount)
                    fprintf(stderr, "tracking stop %zu moved %lld, amount %lld\n", i,
                            (long long)moved, (long long)amount);
                CHECK(moved == (litryn_i64)(i < 4 ? i : 3) * amount);
            }
        }
        else
        {
            if (k == 1 && lines[1] <= lines[0])
                fprintf(stderr, "tracking lines %zu then %zu\n", lines[0], lines[1]);
            CHECK(k == 2 || (lines[0] > 1 && lines[1] > lines[0]));
            CHECK(k == 1 || report.automatic_breaks > 0);
            /* Kept plans and paragraphs give what a cold compose and the complete search give,
             * also after a Source edit of the amount alone. */
            CHECK(equals_cold(session, &report) && equals_reference(session, &report));
            size_t length = 0;
            const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
            const char *at = strstr((const char *)bytes, "0.1em");
            CHECK(at);
            const size_t from = (size_t)(at - (const char *)bytes);
            const litryn_editor_source_change change = {from, from + 5, "-0.05em", 7};
            litryn_editor_command source_edit = {.sequence = 2,
                                                 .revision =
                                                     litryn_editor_session_state(session).revision,
                                                 .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                                 .changes = &change,
                                                 .count = 1};
            CHECK(litryn_editor_session_execute(session, &source_edit, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            CHECK(k == 2 || report.selected_lines <= lines[0]);
            CHECK(equals_cold(session, &report) && equals_reference(session, &report));
            litryn_editor_command back = {.sequence = 3,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_UNDO};
            CHECK(litryn_editor_session_execute(session, &back, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
        }
        const litryn_u64 revision = litryn_editor_session_state(session).revision;
        litryn_editor_command undo = {
            .sequence = 9, .revision = revision, .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        CHECK(bytes_are(session, sources[k]));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS tracking: written to a style, carets after each letter's spacing, none after the "
         "last, lines break wider, kept plans equal cold and complete search, hyphenated too, "
         "undone");
    return true;
}

/* round(v × num / den), nearest with ties to even, for nonnegative v. */
static litryn_i64 nearest_even(litryn_i64 v, litryn_i64 num, litryn_i64 den)
{
    const litryn_i64 q = v * num / den, r = v * num % den;
    return 2 * r > den || (2 * r == den && (q & 1)) ? q + 1 : q;
}

/* One style composition part through the style writer, admitted or refused. */
static bool style_part(litryn_editor_session *session, size_t sequence,
                       litryn_composition_field field, long amount, bool admitted)
{
    litryn_editor_command c = {.sequence = sequence,
                               .revision = litryn_editor_session_state(session).revision,
                               .kind = LITRYN_EDITOR_STYLE_COMPOSITION,
                               .composition_field = field,
                               .composition_amount = amount};
    memcpy(c.style.bytes, "body", 5);
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
    if ((receipt.status == LITRYN_OK) != admitted)
        fprintf(stderr, "style part %d %ld: status %d\n", (int)field, amount, (int)receipt.status);
    CHECK((receipt.status == LITRYN_OK) == admitted && receipt.update.committed == admitted);
    return true;
}

/* Desired word and letter spacing (LANGUAGE_12 §6) through the style writer: a desired value past
 * an inherited max is refused before any edit; every caret stop after a word space moves by its
 * desired spacing, one after each letter but the last by the desired letter spacing, in a ragged
 * paragraph; lines break wider; kept plans equal a cold compose and the complete search, justified
 * and hyphenated too, also after a Source edit of the value alone. */
static bool desired_writer_and_caret(void)
{
    static const char *const sources[] = {
        "\\style(body)\n\\paginate(s){\\block(body){H H H H}}\n",
        "\\style(body)\n\\paginate(s){\\block(body){HHHH}}\n",
        "\\style(body)\n\\paginate(s, width: 2.5in, height: 6in, margin: 0.25in){\\block(body){The "
        "pilots read the channel from the colour of the water before the tide turns, and the "
        "harbour master writes down what they saw.}}\n",
        "\\style(body)\n\\style(basic, align: justify, hyphenate: true)\n\\document(style: basic)\n"
        "\\paginate(s, width: 2in, height: 6in, margin: 0.25in){\\block(body){Extraordinarily "
        "unmanageable circumstances notwithstanding, the harbourmaster's administrative "
        "responsibilities encompassed navigational documentation, meteorological observations and "
        "hydrographical measurements.}}\n"};
    litryn_i64 before[8], after[8];
    litryn_i64 space = 0;
    for (unsigned k = 0; k < 4; ++k)
    {
        static test_allocation tracking[16384];
        memset(tracking, 0, sizeof(tracking));
        test_allocator_state memory = {.tracking = tracking, .tracking_capacity = 16384};
        litryn_live_native_policy native = session_native;
        native.reuse_plans = true;
        litryn_live_policy policy = session_policy();
        policy.native = &native;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1951 + k, &policy,
                                           sources[k], strlen(sources[k]), &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK);
        const size_t lines = report.selected_lines;
        const size_t stops = k == 0 ? 7 : 4;
        if (k < 2)
        {
            CHECK(stop_xs(session, stops, before));
        }
        size_t sequence = 1;
        if (k == 0 || k == 2)
        {
            /* Past the inherited 133% max: refused, nothing written. */
            CHECK(style_part(session, sequence++, LITRYN_COMPOSITION_WORD_SPACING_DESIRED, 150,
                             false));
            CHECK(bytes_are(session, sources[k]));
            CHECK(style_part(session, sequence++, LITRYN_COMPOSITION_WORD_SPACING_MAX, 200, true));
            CHECK(style_part(session, sequence++, LITRYN_COMPOSITION_WORD_SPACING_DESIRED,
                             k ? 200 : 150, true));
            CHECK(session_holds(session, k ? "word-spacing:(desired:200%,max:200%)"
                                           : "word-spacing:(desired:150%,max:200%)"));
        }
        else if (k == 1)
        {
            CHECK(style_part(session, sequence++, LITRYN_COMPOSITION_LETTER_SPACING_DESIRED, 200,
                             false));
            CHECK(
                style_part(session, sequence++, LITRYN_COMPOSITION_LETTER_SPACING_MAX, 300, true));
            CHECK(style_part(session, sequence++, LITRYN_COMPOSITION_LETTER_SPACING_DESIRED, 200,
                             true));
        }
        else
        {
            CHECK(
                style_part(session, sequence++, LITRYN_COMPOSITION_WORD_SPACING_DESIRED, 90, true));
            CHECK(
                style_part(session, sequence++, LITRYN_COMPOSITION_LETTER_SPACING_MIN, -100, true));
            CHECK(style_part(session, sequence++, LITRYN_COMPOSITION_LETTER_SPACING_DESIRED, -50,
                             true));
        }
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK);
        if (report.status != LITRYN_OK)
            fprintf(stderr, "desired %u: status %d %.*s\n", k, (int)report.status,
                    (int)report.document.runtime.diagnostic_length, report.document.diagnostic);
        CHECK(report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        if (k == 0)
        {
            /* Tinos's 0.25em space at 12pt from the materialized size, half again, each rounded
             * once. */
            CHECK(stop_xs(session, stops, after));
            space = nearest_even(nearest_even(INT64_C(4294967296), 1, 6), 512, 2048);
            CHECK(before[2] - before[1] >= space - 1 && before[2] - before[1] <= space + 1);
            const litryn_i64 delta = nearest_even(space, 50, 100);
            for (size_t i = 0; i <= stops; ++i)
            {
                const litryn_i64 moved = (after[i] - after[0]) - (before[i] - before[0]);
                const litryn_i64 spaces = (litryn_i64)(i / 2);
                if (moved != spaces * delta)
                    fprintf(stderr, "desired word stop %zu moved %lld, delta %lld\n", i,
                            (long long)moved, (long long)delta);
                CHECK(moved == spaces * delta);
            }
        }
        else if (k == 1)
        {
            /* 2% of the face's space, the same space as above, rounded once; none after the last
             * letter. */
            CHECK(stop_xs(session, stops, after) && space > 0);
            const litryn_i64 letter = nearest_even(space, 200, 10000);
            for (size_t i = 0; i <= stops; ++i)
            {
                const litryn_i64 moved = (after[i] - after[0]) - (before[i] - before[0]);
                const litryn_i64 pairs = (litryn_i64)(i < stops ? i : stops - 1);
                if (moved != pairs * letter)
                    fprintf(stderr, "desired letter stop %zu moved %lld, letter %lld\n", i,
                            (long long)moved, (long long)letter);
                CHECK(moved == pairs * letter);
            }
        }
        else
        {
            if (k == 2 && report.selected_lines <= lines)
                fprintf(stderr, "desired lines %zu then %zu\n", lines, report.selected_lines);
            CHECK(k == 3 || report.selected_lines > lines);
            CHECK(k == 2 || report.automatic_breaks > 0);
            CHECK(equals_cold(session, &report) && equals_reference(session, &report));
            /* A Source edit of the value alone. */
            size_t length = 0;
            const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
            const char *at = strstr((const char *)bytes, k == 2 ? "desired:200%" : "desired:90%");
            CHECK(at);
            const size_t from = (size_t)(at - (const char *)bytes) + 8;
            const litryn_editor_source_change change = {from, from + (k == 2 ? 4 : 3),
                                                        k == 2 ? "110%" : "95%", k == 2 ? 4 : 3};
            litryn_editor_command source_edit = {.sequence = sequence++,
                                                 .revision =
                                                     litryn_editor_session_state(session).revision,
                                                 .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                                 .changes = &change,
                                                 .count = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &source_edit, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            CHECK(equals_cold(session, &report) && equals_reference(session, &report));
        }
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS desired spacing: written to a style, refused past an inherited bound, carets after "
         "each space's and letter's desired spacing, lines break wider, kept plans equal cold and "
         "complete search, justified and hyphenated too");
    return true;
}

/* Each document composition setting writes a value the document then composes with: the planner's
 * spellings pass typography, not only the parser (hyphenate once wrote `off`). */
static bool composition_settings_compose(void)
{
    static const struct
    {
        litryn_composition_field field;
        long value;
    } cases[] = {{LITRYN_COMPOSITION_OBJECTIVE, 1},
                 {LITRYN_COMPOSITION_OBJECTIVE, 2},
                 {LITRYN_COMPOSITION_ALIGNMENT, 0},
                 {LITRYN_COMPOSITION_ALIGNMENT, 1},
                 {LITRYN_COMPOSITION_ALIGNMENT, 2},
                 {LITRYN_COMPOSITION_ALIGNMENT, 3},
                 {LITRYN_COMPOSITION_HYPHENATION, 0},
                 {LITRYN_COMPOSITION_HYPHENATION, 1},
                 {LITRYN_COMPOSITION_WORD_SPACING_MIN, 50},
                 {LITRYN_COMPOSITION_WORD_SPACING_DESIRED, 90},
                 {LITRYN_COMPOSITION_WORD_SPACING_DESIRED, 133},
                 {LITRYN_COMPOSITION_WORD_SPACING_MAX, 200},
                 {LITRYN_COMPOSITION_LETTER_SPACING_DESIRED, 0},
                 {LITRYN_COMPOSITION_GLYPH_SCALING_MIN, 980000},
                 {LITRYN_COMPOSITION_GLYPH_SCALING_MAX, 1000001},
                 {LITRYN_COMPOSITION_LETTER_SPACING_MIN, -500},
                 {LITRYN_COMPOSITION_LETTER_SPACING_MAX, 5},
                 {LITRYN_COMPOSITION_PROTRUSION, 0},
                 {LITRYN_COMPOSITION_PROTRUSION, 1},
                 {LITRYN_COMPOSITION_LINE_PENALTY, 1000000}};

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        static const char source[] =
            "\\style(basic, language:\"en-us\", objective:fit-first,align:justify)\n"
            "\\document(style: basic)\n"
            "\\paginate(s){A paragraph.}\n";
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1937, &policy, source,
                                           sizeof(source) - 1, &session) == LITRYN_OK);
        litryn_editor_command c = {.sequence = 1,
                                   .revision = 1,
                                   .kind = LITRYN_EDITOR_SET_COMPOSITION,
                                   .composition_field = cases[i].field,
                                   .composition_amount = cases[i].value};
        litryn_editor_receipt receipt;
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK);
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
        if (receipt.status != LITRYN_OK)
            fprintf(stderr, "composition field %d value %ld: receipt %d\n", (int)cases[i].field,
                    cases[i].value, (int)receipt.status);
        CHECK(receipt.status == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK);
        if (report.status != LITRYN_OK)
            fprintf(stderr, "composition field %d value %ld: %.*s\n", (int)cases[i].field,
                    cases[i].value, (int)report.document.runtime.diagnostic_length,
                    report.document.diagnostic);
        CHECK(report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }

    /* A desired value past the min or max the document has, or desired glyph scaling other than
     * 100%, is refused before any edit. */
    static const struct
    {
        litryn_composition_field field;
        long value;
    } refused[] = {{LITRYN_COMPOSITION_WORD_SPACING_DESIRED, 134},
                   {LITRYN_COMPOSITION_WORD_SPACING_DESIRED, 79},
                   {LITRYN_COMPOSITION_WORD_SPACING_MAX, 99},
                   {LITRYN_COMPOSITION_LETTER_SPACING_DESIRED, 10},
                   {LITRYN_COMPOSITION_GLYPH_SCALING_DESIRED, 990000}};

    for (size_t i = 0; i < sizeof(refused) / sizeof(*refused); ++i)
    {
        static const char source[] =
            "\\style(basic, objective:fit-first,align:justify)\n\\document(style: basic)\n"
            "\\paginate(s){A paragraph.}\n";
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1937, &policy, source,
                                           sizeof(source) - 1, &session) == LITRYN_OK);
        litryn_editor_command c = {.sequence = 1,
                                   .revision = 1,
                                   .kind = LITRYN_EDITOR_SET_COMPOSITION,
                                   .composition_field = refused[i].field,
                                   .composition_amount = refused[i].value};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
              receipt.status != LITRYN_OK && !receipt.update.committed);
        CHECK(bytes_are(session, source));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS every document composition setting composes");
    return true;
}

/* Each preset declares a style that composes: its generated properties pass typography, not only
 * the parser (a generated `font-weight` once spelled a Boolean). */
static bool style_presets_compose(void)
{
    for (unsigned recipe = 0; recipe < 3; ++recipe)
    {
        static const char source[] = "\\paginate(s){\\block(BookBody){A paragraph.}}\n";
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1936, &policy, source,
                                           sizeof(source) - 1, &session) == LITRYN_OK);
        litryn_editor_command c = {.sequence = 1,
                                   .revision = 1,
                                   .kind = LITRYN_EDITOR_STYLE_PRESET,
                                   .composition_value = recipe};
        memcpy(c.style.bytes, "BookBody", 9);
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK);
        if (report.status != LITRYN_OK)
            fprintf(stderr, "preset %u: status %d outcome %d: %.*s\n", recipe, (int)report.status,
                    (int)report.document.outcome, (int)report.document.runtime.diagnostic_length,
                    report.document.diagnostic);
        CHECK(report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS every style preset composes");
    return true;
}

/* The caret before logical byte `at` of the published text. */
/* The caret before logical position `at` of the `nth` story that has one, in stop order. */
static bool caret_nth(litryn_editor_session *session, size_t at, size_t nth,
                      litryn_live_edit_target *out)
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
            stop.logical == at && !stop.after && !nth--)
        {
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
            return true;
        }
    }
    CHECK(false);
    return false;
}

static bool caret_at(litryn_editor_session *session, size_t at, litryn_live_edit_target *out)
{
    return caret_nth(session, at, 0, out);
}

static bool type_at(litryn_editor_session *session, size_t at, size_t nth, const char *text,
                    size_t sequence)
{
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    litryn_live_edit_target caret;
    CHECK(caret_nth(session, at, nth, &caret));
    litryn_editor_command c = {.sequence = sequence,
                               .revision = litryn_editor_session_state(session).revision,
                               .kind = LITRYN_EDITOR_VISUAL_EDIT,
                               .target = caret,
                               .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                               .text = text,
                               .length = strlen(text)};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    return true;
}

/* A frame holding its own text needs no id (LANGUAGE_12 §5): it is typed into like any story, and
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
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1936, &policy, source,
                                       sizeof(source) - 1, &session) == LITRYN_OK);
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

/* Hyphens typed in story text are written as typed, except a `--` at a line's start, which would
 * open a comment: Source writes it `\\--`. A typed `--` elsewhere stays as typed. */
static bool equals_cold(litryn_editor_session *s, const litryn_live_report *warm_report);

static bool hyphen_typing(void)
{
    static const char source[] = "\\paginate(s){\nHello\n}\n";
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1936, &policy, source,
                                       sizeof(source) - 1, &session) == LITRYN_OK);
    CHECK(type_at(session, 0, 0, "-", 1));
    CHECK(bytes_are(session, "\\paginate(s){\n-Hello\n}\n"));
    CHECK(type_at(session, 1, 0, "-", 2));
    CHECK(bytes_are(session, "\\paginate(s){\n\\--Hello\n}\n"));
    CHECK(type_at(session, 6, 0, "-", 3));
    CHECK(type_at(session, 7, 0, "-", 4));
    CHECK(bytes_are(session, "\\paginate(s){\n\\--Hell--o\n}\n"));
    /* Enter before the mid-line pair moves it to a line's start: Source writes `\\--` there. */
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
        CHECK(bytes_are(session, "\\paginate(s){\n\\--Hell\n\n\\--o\n}\n"));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        CHECK(equals_cold(session, &report));
    }
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    puts("PASS typed hyphens stay as typed; a line-start -- is written \\--");
    return true;
}

/* \underline, \color and \nobreak bodies are typed into like any format body. */
static bool short_format_typing(void)
{
    static const char source[] =
        "\\paginate(s){\\underline{ab} \\color((r: 160, g: 40, b: 20)){cd} \\nobreak{e f}}\n";
    static const char *const typed[] = {
        "\\paginate(s){\\underline{aXb} \\color((r: 160, g: 40, b: 20)){cd} \\nobreak{e f}}\n",
        "\\paginate(s){\\underline{aXb} \\color((r: 160, g: 40, b: 20)){cXd} \\nobreak{e f}}\n",
        "\\paginate(s){\\underline{aXb} \\color((r: 160, g: 40, b: 20)){cXd} \\nobreak{e Xf}}\n"};
    /* Published text "ab cd e f": inside the underline before b, the colour before d, and the
     * kept-together text before f; each moves later by the X typed before it. */
    static const size_t at[] = {1, 5, 10};
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1935, &policy, source,
                                       sizeof(source) - 1, &session) == LITRYN_OK);
    litryn_live_report report;
    for (size_t i = 0; i < 3; ++i)
    {
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        litryn_live_edit_target caret;
        CHECK(caret_at(session, at[i], &caret));
        litryn_editor_command c = {.sequence = i + 1,
                                   .revision = litryn_editor_session_state(session).revision,
                                   .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                   .target = caret,
                                   .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                   .text = "X",
                                   .length = 1};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(bytes_are(session, typed[i]));
    }
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    puts("PASS text typed into \\underline, \\color and \\nobreak lands in their bodies");
    return true;
}

/* A figure's caption is typed into in either order; Undo restores the exact bytes. */
static bool figure_caption_typing(void)
{
#define DOT \
    "\\artwork(dot){\\rectangle(x:0in,y:0in,width:1in,height:1in," \
    "fill:(r:1,g:2,b:3))}\n"

    static const struct
    {
        const char *source, *typed;
    } cases[] = {
        {DOT "\\paginate(s){\\figure{\\group(width:1in,height:1in){\\dot}\n\\caption{ab}}}\n",
         DOT "\\paginate(s){\\figure{\\group(width:1in,height:1in){\\dot}\n\\caption{aXb}}}\n"},
        {DOT "\\paginate(s){\\figure{\\caption{ab}\n\\group(width:1in,height:1in){\\dot}}}\n",
         DOT "\\paginate(s){\\figure{\\caption{aXb}\n\\group(width:1in,height:1in){\\dot}}}\n"},
        /* A picture written directly: an artwork's use, before and after its caption. */
        {DOT "\\paginate(s){\\figure{\\dot(alt:\"d\")\n\\caption{ab}}}\n",
         DOT "\\paginate(s){\\figure{\\dot(alt:\"d\")\n\\caption{aXb}}}\n"},
        {DOT "\\paginate(s){\\figure{\\caption{ab}\n\\dot}}\n",
         DOT "\\paginate(s){\\figure{\\caption{aXb}\n\\dot}}\n"},
    };

#undef DOT
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1940 + i, &policy,
                                           cases[i].source, strlen(cases[i].source),
                                           &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        /* Published "Figure 1. ab": the generated prefix takes no caret; b is logical 11. */
        litryn_live_edit_target caret;
        CHECK(caret_at(session, 11, &caret));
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
        CHECK(bytes_are(session, cases[i].typed));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        litryn_editor_command undo = {.sequence = 2,
                                      .revision = litryn_editor_session_state(session).revision,
                                      .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        CHECK(bytes_are(session, cases[i].source));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS a figure's caption is typed into above or below its picture, and undone");
    return true;
}

static bool stop_target(litryn_editor_session *session, size_t at, bool after,
                        litryn_live_edit_target *out);

/* A table's cells are its story's text (LANGUAGE_12 §8): typed into in place, a `|` typed in a bare
 * cell written `\\|`, an empty written \\cell{} offering its caret, each equal to a cold compile;
 * a selection across a `|` refuses, so plain text edits never merge cells. */
/* The caret an edit leaves, as the preview takes it: the publication's sections hold the
 * relocated native stop ("relocation": [target, stop]); the next key is typed there. Null when no
 * single caret was relocated. */
static bool settled_caret(litryn_editor_session *session, litryn_live_edit_target *out)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
    /* The sections, their pieces between the buffer's bytes. */
    litryn_vector whole;
    CHECK(litryn_vector_init(&whole, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    size_t buffer = 0, logical = 0;
    for (size_t k = 0; k <= snap.piece_count; ++k)
    {
        const size_t end = k < snap.piece_count ? snap.pieces[k].at : snap.sections_length;
        CHECK(end >= logical && end - logical <= snap.html_length - buffer);
        CHECK(litryn_vector_append(&whole, snap.html + buffer, end - logical) == LITRYN_OK);
        buffer += end - logical;
        logical = end;
        if (k < snap.piece_count)
        {
            CHECK(litryn_vector_append(&whole, snap.pieces[k].bytes, snap.pieces[k].length) ==
                  LITRYN_OK);
            logical += snap.pieces[k].length;
        }
    }
    CHECK(litryn_vector_append(&whole, "", 1) == LITRYN_OK);
    /* Binary section headers hold zero bytes: search the whole length. */
    static const char marker[] = "\"relocation\":";
    const char *at = NULL;
    for (size_t i = 0; !at && i + sizeof(marker) - 1 <= whole.length; ++i)
    {
        at = memcmp((const char *)whole.data + i, marker, sizeof(marker) - 1)
                 ? NULL
                 : (const char *)whole.data + i;
    }
    unsigned long long target = 0, stop = 0;
    const bool found = at && sscanf(at, "\"relocation\":[%llu,%llu]", &target, &stop) == 2;
    if (!found)
    {
        fprintf(stderr, "no relocated caret: %.40s\n", at ? at : "(none)");
    }
    litryn_vector_destroy(&whole);
    CHECK(found);
    /* As the preview reads it: the packet's own stop names the same target. */
    {
        test_allocator_state packed = {0};
        const litryn_allocator a = test_allocator_make(&packed);
        const litryn_inspection_limits limits = {200000, 32000000, 1000,  1000000,
                                                 1000,   10000,    false, false};
        litryn_vector packet = {0};
        litryn_native_inspection *decoded = NULL;
        litryn_native_edit *decoded_edit = NULL;
        CHECK(litryn_native_inspection_encode(a, snap.inspection, snap.interaction, 16000000,
                                              &packet) == LITRYN_OK);
        CHECK(litryn_native_inspection_decode(a, packet.data, packet.length, 16000000, limits,
                                              &decoded, &decoded_edit) == LITRYN_OK);
        litryn_native_edit_view read;
        litryn_native_edit_stop in_packet;
        CHECK(litryn_native_edit_get(decoded_edit, &read) == LITRYN_OK);
        const bool same = litryn_native_edit_stop_get(decoded_edit, read.identity, (size_t)stop,
                                                      &in_packet) == LITRYN_OK &&
                          in_packet.target == (size_t)target;
        if (!same)
            fprintf(stderr, "packet stop %llu names target %zu, relocation %llu\n", stop,
                    in_packet.target, target);
        litryn_native_edit_destroy(decoded_edit);
        litryn_native_inspection_destroy(decoded);
        litryn_vector_destroy(&packet);
        CHECK(same && !packed.live_count);
    }
    *out = (litryn_live_edit_target){.epoch = snap.epoch,
                                     .generation = snap.generation,
                                     .revision = snap.revision,
                                     .attempt = snap.attempt,
                                     .publication = snap.publication,
                                     .evaluation = geometry.identity.evaluation,
                                     .resources = geometry.identity.resources,
                                     .target = (size_t)target,
                                     .anchor = (size_t)stop,
                                     .focus = (size_t)stop};
    return true;
}

/* Keys typed one after another, each at the caret the edit before it left, in documents whose
 * text reads page numbers (LANGUAGE_12 §12: a contents with page numbers, a page reference,
 * `\page-number` in text), whose publications settle in more than one pass: the caret survives
 * every settled install, each key lands once, in order, and a key aimed at the publication
 * before is refused. A document reading no page is the control. */
static bool page_number_typing(void)
{
#define PAGED(head, tail) \
    "\\style(new-page, break-before: page)\n\\paginate(body){Alpha beta.\n\n" head \
    "\\heading(one){One}\n\nWords on the first page.\n\n\\heading(two, style: " \
    "new-page){Two}\n\n" tail "}\n"
    static const char *const sources[] = {
        PAGED("", "End."),
        PAGED("\\contents(page-numbers: true)\n\n", "End."),
        PAGED("", "See page \\ref(two, show: page)."),
        PAGED("", "This is page \\page-number."),
        /* The page numbers read in another story than the one typed into. */
        "\\style(new-page, break-before: page)\n\\paginate(body){Alpha beta.\n\n"
        "\\heading(one){One}\n\nWords on the first page.\n\n"
        "\\heading(two, style: new-page){Two}\n\nEnd.}\n"
        "\\paginate(front){\\contents(page-numbers: true)}\n",
        "\\style(new-page, break-before: page)\n\\paginate(body){Alpha beta.\n\n"
        "\\heading(one){One}\n\nWords on the first page.\n\n"
        "\\heading(two, style: new-page){Two}\n\nEnd.}\n"
        "\\paginate(front){See page \\ref(two, show: page).}\n",
    };
#undef PAGED
    /* As a session's default, and as the editor worker runs it: plans, sections and pages reused,
     * stories retained, also across the passes of one settled install. */
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_ON;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries_elsewhere = true;
    for (size_t k = 0; k < 2 * sizeof(sources) / sizeof(sources[0]); ++k)
    {
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        if (k >= sizeof(sources) / sizeof(sources[0]))
        {
            policy.native = &worker;
        }
        const char *const source = sources[k % (sizeof(sources) / sizeof(sources[0]))];
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1960, &policy, source,
                                           strlen(source), &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK);
        if (report.status != LITRYN_OK || report.phase != LITRYN_LIVE_READY)
            fprintf(stderr, "page number typing case %zu: status %d phase %d\n", k,
                    (int)report.status, (int)report.phase);
        CHECK(report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(!(k % (sizeof(sources) / sizeof(sources[0]))) || report.page_passes >= 2);
        /* "Alpha" is logical 0 to 5: the first key before its p, each next at the caret. */
        litryn_live_edit_target caret;
        CHECK(caret_nth(session, 2, 0, &caret));
        static const char keys[] = "XYZ";
        for (size_t i = 0; i < 3; ++i)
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
            CHECK(!(k % (sizeof(sources) / sizeof(sources[0]))) || report.page_passes >= 2);
            if (!settled_caret(session, &caret))
            {
                fprintf(stderr, "page number typing case %zu, key %zu\n", k, i);
                CHECK(false);
            }
        }
        size_t length = 0;
        const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(length > 22 && !memcmp(bytes + 53, "AlXYZpha", 8));
        CHECK(equals_cold(session, &report));
        /* A key aimed at the publication before the last edit is stale: refused, unapplied. */
        litryn_live_edit_target stale = caret;
        --stale.revision;
        litryn_editor_command old = {.sequence = 4,
                                     .revision = litryn_editor_session_state(session).revision,
                                     .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                     .target = stale,
                                     .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                     .text = "W",
                                     .length = 1};
        litryn_editor_receipt receipt;
        (void)litryn_editor_session_execute(session, &old, &receipt);
        CHECK(!receipt.update.committed);
        bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(!memcmp(bytes + 53, "AlXYZpha", 8));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS keys typed at the caret each edit leaves, with a contents with page numbers, a page "
         "reference and a page number in text: each settled install relocates it, every key "
         "lands once, a stale one is refused");
    return true;
}

/* The `data-image` attributes of a session's whole sections, one record per painted image. */
static size_t painted_images(litryn_editor_session *session)
{
    litryn_live_snapshot snap;
    if (litryn_editor_session_snapshot(session, &snap) != LITRYN_OK)
    {
        return SIZE_MAX;
    }
    size_t buffer = 0, logical = 0, count = 0;
    static const char marker[] = "data-image=\"";
    litryn_vector whole;
    if (litryn_vector_init(&whole, litryn_allocator_system(), 1, 1) != LITRYN_OK)
    {
        return SIZE_MAX;
    }
    for (size_t k = 0; k <= snap.piece_count; ++k)
    {
        const size_t end = k < snap.piece_count ? snap.pieces[k].at : snap.sections_length;
        (void)litryn_vector_append(&whole, snap.html + buffer, end - logical);
        buffer += end - logical;
        logical = end;
        if (k < snap.piece_count)
        {
            (void)litryn_vector_append(&whole, snap.pieces[k].bytes, snap.pieces[k].length);
            logical += snap.pieces[k].length;
        }
    }
    for (size_t i = 0; i + sizeof(marker) - 1 <= whole.length; ++i)
    {
        count += !memcmp((const char *)whole.data + i, marker, sizeof(marker) - 1);
    }
    litryn_vector_destroy(&whole);
    return count;
}

/* A Source edit as the editor's object commands make it: `from` replaced by `to`. */
static bool replace_in(litryn_editor_session *session, const char *from, const char *to,
                       size_t sequence, litryn_live_report *report)
{
    size_t length = 0;
    const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
    const char *found = strstr(bytes, from);
    CHECK(found);
    const size_t at = (size_t)(found - bytes);
    const litryn_editor_source_change change = {at, at + strlen(from), to, strlen(to)};
    litryn_editor_command edit = {.sequence = sequence,
                                  .revision = litryn_editor_session_state(session).revision,
                                  .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                  .changes = &change,
                                  .count = 1};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &edit, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    CHECK(litryn_editor_session_prepare(session, report) == LITRYN_OK &&
          report->status == LITRYN_OK && report->phase == LITRYN_LIVE_READY);
    return true;
}

/* A page tree object deleted from a page whose text did not change repaints that page, as the
 * editor worker runs it (sections, plans and pages reused): the page's paint key closes its
 * graphics part with that part's length, so one graphic fewer is no prefix of the retained key.
 * An image (its painted records counted) and a rectangle (equal to cold), each deleted and
 * restored. */
static bool deleted_page_object_repaints(void)
{
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_ON;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries_elsewhere = true;
    litryn_live_policy policy = session_policy();
    policy.native = &worker;
#if LITRYN_NATIVE_RASTER
    {
        static const char doc[] =
            "\\paginate(article){Text.\n\n\\figure(fig-a){\\group(width: 3in, height: 2in, fit: "
            "contain, alt: \"\"){\\image(\"images/27f45f710ae1d156.png\")}\\caption{Caption}}}\n"
            "\\page(width:6in,height:9in){\n"
            "  \\image(\"images/27f45f710ae1d156.png\",x:1in,y:1in,width:2in)\n}\n";
        static const char placed[] =
            "  \\image(\"images/27f45f710ae1d156.png\",x:1in,y:1in,width:2in)\n";
        litryn_editor_session *session = NULL;
        CHECK(litryn_editor_session_create(litryn_allocator_system(), 790, &policy, doc,
                                           strlen(doc), &session) == LITRYN_OK);
        CHECK(litryn_editor_session_library_supply(session, "images/27f45f710ae1d156.png",
                                                   test_png_bytes,
                                                   sizeof(test_png_bytes)) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        const size_t before = painted_images(session);
        CHECK(replace_in(session, placed, "", 2, &report));
        CHECK(painted_images(session) + 1 == before);
        CHECK(replace_in(session, "\\page(width:6in,height:9in){\n",
                         "\\page(width:6in,height:9in){\n  \\image(\"images/27f45f710ae1d156.png\","
                         "x:1in,y:1in,width:2in)\n",
                         3, &report));
        CHECK(painted_images(session) == before);
        litryn_editor_session_destroy(session);
    }
#endif
    static const char shapes[] = "\\paginate(article){Text.}\n"
                                 "\\page(width:6in,height:9in){\n"
                                 "  \\rectangle(x:1in,y:1in,width:2in,height:1in,fill:black)\n"
                                 "  \\rectangle(x:1in,y:3in,width:2in,height:1in,fill:black)\n}\n";
    static const char last[] = "  \\rectangle(x:1in,y:3in,width:2in,height:1in,fill:black)\n";
    test_allocator_state memory = {0};
    litryn_editor_session *session = NULL;
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 791, &policy, shapes,
                                       strlen(shapes), &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    CHECK(replace_in(session, last, "", 2, &report));
    CHECK(equals_cold(session, &report));
    CHECK(replace_in(session, "fill:black)\n}",
                     "fill:black)\n"
                     "  \\rectangle(x:1in,y:3in,width:2in,height:1in,fill:black)\n}",
                     3, &report));
    CHECK(equals_cold(session, &report));
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    puts("PASS a page tree object deleted from a page with unchanged text repaints it, as the "
         "worker runs it; restored, it paints again");
    return true;
}

/* A heading keeps with the list after it at every place on a page (LANGUAGE_12 §7): its keep with
 * next goes through the list's hanging marker, which has no extent and shares its item's line,
 * to the item, so the optimizer moves the heading with the item rather than holding it at a
 * column's very end where the marker would fit, which the placement check refused. Every count
 * of paragraphs before them, across two page ends, composes and equals a cold compile. */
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
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1970, &policy, source, at,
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
 * (EDITING_CONTRACT), also inside a \block wrapping a story's text: its target is proved in the
 * block's body, and its edit is planned there too. "Fresh" is typed a key at a time at the caret
 * each edit leaves, into a bare `\blankline` and a `\blankline{}`, each equal to cold. */
static bool blankline_in_block_typing(void)
{
#define BLANK_DOC(body) \
    "\\style(basic,align:justify)\n\\document(style:basic)\n\n" \
    "\\page(page,width:8in,height:10in){\n  \\frame(frame,x:1in,y:1in,width:6in,height:8in)\n}\n" \
    "\\story(story,through:[frame]){\\block(composer:paragraph){" body "}}\n"
    static const char *const sources[] = {BLANK_DOC("\\blankline"), BLANK_DOC("\\blankline{}")};
    static const char typed[] = BLANK_DOC("Fresh");
#undef BLANK_DOC
    for (size_t k = 0; k < 2; ++k)
    {
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1980, &policy, sources[k],
                                           strlen(sources[k]), &session) == LITRYN_OK);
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

static bool table_editing(void)
{
#define TABLE_SOURCE(a, b, c) \
    "\\paginate(s){Before.\n\n\\table(column-widths: [1fr, 2fr]){\\row{" a " | " b "}\n" \
    "\\row{\\cell{" c "} | ef}}\n\nAfter.}\n"
    static const char source[] = TABLE_SOURCE("ab", "cd", "");
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1950, &policy, source,
                                       sizeof(source) - 1, &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, &report));
    /* "Before." is logical 0 to 7, then each cell's text: ab, cd, the empty cell, ef. Down from
     * inside "ab" moves to the next line in reading order, the next cell's, "cd" (logical 9 to
     * 11), and Down again to the next row's first cell, the empty one. */
    {
        litryn_live_snapshot snap;
        litryn_native_edit_view geometry;
        CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
              litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
        litryn_live_edit_target caret;
        CHECK(stop_target(session, 8, false, &caret));
        litryn_native_edit_stop from;
        CHECK(litryn_native_edit_stop_get(snap.interaction, geometry.identity, caret.anchor,
                                          &from) == LITRYN_OK);
        litryn_native_edit_hit down;
        CHECK(litryn_native_edit_move(snap.interaction, geometry.identity, caret.anchor,
                                      LITRYN_NATIVE_EDIT_DOWN, from.x, &down) == LITRYN_OK &&
              down.outcome == LITRYN_NATIVE_EDIT_CARET && down.stop.line == from.line + 1 &&
              down.stop.logical >= 9 && down.stop.logical <= 11);
        litryn_native_edit_hit next;
        CHECK(litryn_native_edit_move(snap.interaction, geometry.identity, down.stop.id,
                                      LITRYN_NATIVE_EDIT_DOWN, down.stop.x, &next) == LITRYN_OK &&
              next.outcome == LITRYN_NATIVE_EDIT_CARET && next.stop.line == from.line + 2 &&
              next.stop.logical == 11);
    }
    CHECK(type_at(session, 8, 0, "X", 1));
    CHECK(bytes_are(session, TABLE_SOURCE("aXb", "cd", "")));
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, &report));
    CHECK(type_at(session, 11, 0, "|", 2));
    CHECK(bytes_are(session, TABLE_SOURCE("aXb", "c\\|d", "")));
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, &report));
    CHECK(type_at(session, 13, 0, "Y", 3));
    CHECK(bytes_are(session, TABLE_SOURCE("aXb", "c\\|d", "Y")));
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, &report));
    /* From the end of the first cell to the start of the second: across a `|`, refused. */
    litryn_live_edit_target from, to;
    CHECK(stop_target(session, 10, true, &from) && stop_target(session, 10, false, &to));
    from.focus = to.anchor;
    litryn_editor_command across = {.sequence = 4,
                                    .revision = litryn_editor_session_state(session).revision,
                                    .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                    .target = from,
                                    .action = LITRYN_LIVE_EDIT_REPLACE_RANGE};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &across, &receipt) == LITRYN_OK &&
          !receipt.update.committed);
    CHECK(bytes_are(session, TABLE_SOURCE("aXb", "c\\|d", "Y")));
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    /* A row of bare empty cells keeps its place: one read-only line each. */
    static const char empty[] = "\\paginate(s){Before.\n\n\\table{\\row{a | b}\n\\row{ | }\n"
                                "\\row{| c}}\n\nAfter.}\n";
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1951, &policy, empty,
                                       sizeof(empty) - 1, &session) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, &report));
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
#undef TABLE_SOURCE
    puts("PASS a table's cells are typed into in place, a | escaped, Down steps to the next "
         "cell, a selection across one refused");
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
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1936, &policy, source,
                                       sizeof(source) - 1, &session) == LITRYN_OK);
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
 * typed after it lands after the construct. Backspace after any explicit space is refused. */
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
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1937 + step, &policy,
                                           source, sizeof(source) - 1, &session) == LITRYN_OK);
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
        /* Backspace after an explicit space is refused, as for \\space{}, and changes nothing. */
        CHECK(step ? receipt.status != LITRYN_OK && !receipt.update.committed
                   : receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(bytes_are(session, step ? source : "\\paginate(s){a\\space(thin)Xb}\n"));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS \\space(kind) is one character to the caret; typing after it keeps it");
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

/* Edits at the edges of a collected note's paragraphs: Backspace at its body's start, Delete at
 * its end and Backspace at its second paragraph's start refuse, leaving the bytes; Enter inside it
 * splits its paragraph between the note's braces, and is undone. */
static bool endnote_edge_editing(void)
{
    static const char prefix[] = "\\paginate(s){A\\endnote{";
    static const char suffix[] = "} b.\n\n\\endnotes\n}\n";
    static const char source[] = "\\paginate(s){A\\endnote{Ab\n\nCd} b.\n\n\\endnotes\n}\n";
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1947, &policy, source,
                                       sizeof(source) - 1, &session) == LITRYN_OK);
    /* "A1 b." 0 to 5, the marker 5, "Ab" from 6, "Cd" from 8. */
    size_t last;
    CHECK(note_stop(session, SIZE_MAX, 0, &last) && note_logical(session, last) == 9);

    static const struct
    {
        size_t at;
        bool after;
        litryn_live_edit_action action;
    } cases[] = {{6, false, LITRYN_LIVE_EDIT_DELETE_BACKWARD},
                 {10, true, LITRYN_LIVE_EDIT_DELETE_FORWARD},
                 {7, false, LITRYN_LIVE_EDIT_PARAGRAPH_BREAK},
                 {8, false, LITRYN_LIVE_EDIT_DELETE_BACKWARD}};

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
        /* Only Enter commits, splitting the body's first paragraph inside the note; the others
         * would cross the body's edge or join its paragraphs, which is refused. */
        CHECK(committed == (cases[k].action == LITRYN_LIVE_EDIT_PARAGRAPH_BREAK));
        CHECK(!committed ||
              bytes_are(session, "\\paginate(s){A\\endnote{A\n\nb\n\nCd} b.\n\n\\endnotes\n}\n"));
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
    puts("PASS Enter splits a collected note's paragraph in place; edits across its edges refuse");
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
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1945, &policy, source,
                                       strlen(source), &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    /* "A1 b2.": the marks, logical 1 and 4, take no caret before them. */
    {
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
                CHECK(stop.after || (stop.logical != 1 && stop.logical != 4));
            }
        }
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
    /* The paragraph holding a mark takes typing but no deletion, as one holding a \\ref: its
     * profile has no opaque atom for the mark. Undo removes the Y; Backspace just after a mark
     * is refused. */
    CHECK(note_stop(session, 3, 0, &text) && note_stop(session, 2, 0, &next));
    CHECK(note_edit(session, next, text, LITRYN_LIVE_EDIT_REPLACE_RANGE, "", 4, &committed) &&
          !committed);
    {
        litryn_editor_command undo = {.sequence = 40,
                                      .revision = litryn_editor_session_state(session).revision,
                                      .kind = LITRYN_EDITOR_UNDO};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        CHECK(bytes_are(session, source));
    }
    CHECK(note_stop(session, 2, 0, &text));
    CHECK(note_edit(session, text, text, LITRYN_LIVE_EDIT_DELETE_BACKWARD, NULL, 41, &committed) &&
          !committed);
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
    /* The same refusal in a paragraph holding a \\ref, which the mark matches. */
    static const char referring[] = "\\paginate(s){\\heading(t){T}\n\nA\\ref(t) b.\n}\n";
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1946, &policy, referring,
                                       sizeof(referring) - 1, &session) == LITRYN_OK);
    /* The space before "b.": the stops before its last three characters. */
    CHECK(note_stop(session, SIZE_MAX, 0, &last));
    const size_t dot = note_logical(session, last);
    CHECK(note_stop(session, dot - 1, 0, &text) && note_stop(session, dot - 2, 0, &next));
    CHECK(note_edit(session, next, text, LITRYN_LIVE_EDIT_REPLACE_RANGE, "", 50, &committed) &&
          !committed);
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    puts(foot ? "PASS a footnote's mark is read-only; its body is typed into at the column's foot"
              : "PASS an endnote's mark is read-only; its body is typed into where \\endnotes "
                "sets it");
    return true;
}

/* An empty item, endnote and footnote compose with one caret line between their braces, as an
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
        {"\\paginate(s){Lead.\n\n\\list{\\item{a}\n\\item{}}}\n",
         "\\paginate(s){Lead.\n\n\\list{\\item{a}\n\\item{X}}}\n"},
        {"\\paginate(s){A\\endnote{} c.\n\n\\endnotes}\n",
         "\\paginate(s){A\\endnote{X} c.\n\n\\endnotes}\n"},
        {"\\style(for:\\footnote,font-size:8pt,leading:10pt)\n\\paginate(s){A\\footnote{} c.}\n",
         "\\style(for:\\footnote,font-size:8pt,leading:10pt)\n\\paginate(s){A\\footnote{X} c.}\n"},
        {"\\paginate(s){A\\footnote{} c.}\n", "\\paginate(s){A\\footnote{X} c.}\n"},
        {"\\page(p,width:4in,height:4in){\\frame(a,x:0.5in,y:0.5in,width:3in,height:54pt)}\n"
         "\\story(s,through:[a]){Lead.\n\n\\list{\\item{a}\n\\item{}}}\n",
         "\\page(p,width:4in,height:4in){\\frame(a,x:0.5in,y:0.5in,width:3in,height:54pt)}\n"
         "\\story(s,through:[a]){Lead.\n\n\\list{\\item{a}\n\\item{X}}}\n"},
    };

    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries_elsewhere = true;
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
            CHECK(litryn_editor_session_create(test_allocator_make(&memory), 2012, &policy,
                                               cases[k].source, strlen(cases[k].source),
                                               &session) == LITRYN_OK);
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
    puts("PASS an empty item, endnote and footnote hold a caret line and are typed into, equal to "
         "cold, plain and with plan, section and page reuse verified");
    return true;
}

static const char publication_document[] =
    "\357\273\277-- keep exact\r\n"
    "\\style(basic,objective:fit-first,align:justify)\n"
    "\\document(style:basic)\r\n"
    "\\page(page,width:8in,height:10in,bleed:0in){\r\n"
    "  \\frame(f,x:1in,y:1in,width:3in,height:2in,inset:0in,gutter:0in,columns:1)\r\n"
    "  \\frame(g,x:1in,y:3in,width:3in,height:2in,inset:0in,gutter:0in,columns:1)\r\n"
    "  \\frame(h,x:1in,y:5in,width:3in,height:2in,inset:0in,gutter:0in,columns:1)\r\n"
    "}\r\n"
    "\\story(a,through:[f]){Alpha}\r\n"
    "\\story(b,through:[g]){\\block(composer:line){Beta}}\r\n"
    "\\story(c,through:[h]){\\generated}\r\n"
    "\r\n"
    "\r\n"
    "\r\n"
    "\\command(generated){ return doc.text('Read only') }\n"
    "\r\n";

static bool selected_story_journal(void)
{
    const char *source = publication_document;
    const char *alpha = strstr(source, "Alpha");
    CHECK(alpha);
    const size_t at = (size_t)(alpha - source);
    char changed[sizeof(publication_document) + 1];
    memcpy(changed, source, at);
    changed[at] = 'X';
    memcpy(changed + at + 1, source + at, sizeof(publication_document) - at);
    test_allocator_state memory = {0};
    litryn_live_native_policy native = session_native;
    native.reuse_plans = true;
    litryn_live_policy policy = session_policy();
    policy.native = &native;
    policy.editable = true;
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1934, &policy, source,
                                       sizeof(publication_document) - 1, &session) == LITRYN_OK);
    litryn_live_report report;
    /* Untrusted, a story composes too, its Lua calls stand-ins (LANGUAGE_12 §9a). */
    CHECK(litryn_editor_session_prepare_story(session, 1, "a", &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    CHECK(litryn_editor_session_prepare_story(session, 2, "a", &report) ==
          LITRYN_ERROR_REVISION_MISMATCH);
    CHECK(!litryn_editor_session_trusted(session) && bytes_are(session, source));
    litryn_editor_command c = {.sequence = 1, .revision = 1, .kind = LITRYN_EDITOR_TRUST};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    CHECK(litryn_editor_session_prepare_story(session, 1, "a", &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY && report.optimized);
    litryn_live_edit_target old;
    CHECK(story_caret(session, &old));
    CHECK(litryn_editor_session_prepare_story(session, 1, "b", &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY && report.optimized);
    litryn_live_snapshot current, retained;
    CHECK(litryn_editor_session_snapshot(session, &current) == LITRYN_OK &&
          current.publication != old.publication && current.generation != old.generation &&
          current.revision == old.revision);
    c = (litryn_editor_command){.sequence = 2,
                                .revision = 1,
                                .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                .target = old,
                                .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                .text = "X",
                                .length = 1};
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_ERROR_REVISION_MISMATCH && !receipt.update.committed &&
          !litryn_editor_session_history(session).steps && bytes_are(session, source));
    CHECK(litryn_editor_session_prepare_story(session, 1, "missing", &report) == LITRYN_OK &&
          report.status == LITRYN_ERROR_INVALID_ARGUMENT && report.phase != LITRYN_LIVE_READY);
    CHECK(litryn_editor_session_snapshot(session, &retained) == LITRYN_OK &&
          retained.view == current.view && retained.interaction == current.interaction &&
          retained.publication == current.publication);
    CHECK(litryn_editor_session_prepare_story(session, 1, "a", &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    c.sequence = 3;
    CHECK(story_caret(session, &c.target));
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed && receipt.update.revision == 2 &&
          bytes_are(session, changed));
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK && receipt.replayed &&
          litryn_editor_session_history(session).steps == 1);
    c.text = "Y";
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_ERROR_REVISION_MISMATCH);
    c.text = "X";
    c.sequence = 4;
    c.revision = 2;
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_ERROR_REVISION_MISMATCH && !receipt.update.committed);
    CHECK(litryn_editor_session_prepare_story(session, 2, "a", &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    CHECK(story_caret(session, &old) && old.revision == 2);
    c = (litryn_editor_command){.sequence = 5, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed && receipt.update.revision == 3 &&
          bytes_are(session, source));
    CHECK(litryn_editor_session_prepare_story(session, 3, "a", &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY &&
          story_caret(session, &old));
    c = (litryn_editor_command){.sequence = 6, .revision = 3, .kind = LITRYN_EDITOR_REDO};
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed && receipt.update.revision == 4 &&
          bytes_are(session, changed));
    CHECK(litryn_editor_session_prepare_story(session, 4, "a", &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    CHECK(story_caret(session, &old) && old.revision == 4);
    /* Selection does not import another Source, change trust or enter the journal. */
    CHECK(litryn_editor_session_prepare_story(session, 4, "c", &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    litryn_native_edit_view generated;
    CHECK(litryn_editor_session_snapshot(session, &current) == LITRYN_OK &&
          litryn_native_edit_get(current.interaction, &generated) == LITRYN_OK &&
          !generated.count && !generated.targets && bytes_are(session, changed) &&
          litryn_editor_session_trusted(session) &&
          litryn_editor_session_history(session).steps == 1 &&
          litryn_editor_session_history(session).cursor == 1 &&
          litryn_editor_session_projection(session).revision == 4);
    /* A committed source error leaves the last publication detached and exact;
     * it cannot authorize input for the new revision. Undo repairs through the
     * same journal, without granting another document's trust. */
    const litryn_source_projection_info projection = litryn_editor_session_projection(session);
    size_t from = SIZE_MAX;
    for (size_t i = 0; i + 6 <= projection.text_bytes; ++i)
        if (!memcmp(projection.text + i, "XAlpha", 6))
            from = i;
    CHECK(from != SIZE_MAX);
    const litryn_editor_source_change broken = {from, from + 6, "\\unknown", 8};
    c = (litryn_editor_command){.sequence = 7,
                                .revision = 4,
                                .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                .changes = &broken,
                                .count = 1};
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed && receipt.update.revision == 5);
    char invalid[sizeof(changed) + 2];
    memcpy(invalid, changed, at);
    memcpy(invalid + at, "\\unknown", 8);
    memcpy(invalid + at + 8, changed + at + 6, sizeof(changed) - at - 6);
    CHECK(bytes_are(session, invalid) && litryn_editor_session_history(session).steps == 2);
    const litryn_result refused = litryn_editor_session_prepare_story(session, 5, "a", &report);
    /* A real setup exists: this is the runtime registry's unknown-name refusal,
     * rather than the no-setup document evaluator's UNKNOWN_COMMAND outcome. */
    CHECK(refused == LITRYN_OK && report.phase != LITRYN_LIVE_READY &&
          report.status == LITRYN_ERROR_INVALID_ARGUMENT &&
          report.document.outcome == LITRYN_DOCUMENT_CALL &&
          report.document.runtime.outcome == LITRYN_LUAJIT_COMMAND_ERROR &&
          report.document.runtime.invocation.outcome == LITRYN_LUAJIT_COMMAND_UNKNOWN_NAME);
    CHECK(litryn_editor_session_snapshot(session, &retained) == LITRYN_OK &&
          retained.view == current.view && retained.revision == 4 && bytes_are(session, invalid));
    c = (litryn_editor_command){.sequence = 8,
                                .revision = 5,
                                .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                .target = old,
                                .text = "Z",
                                .length = 1};
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_ERROR_REVISION_MISMATCH && !receipt.update.committed);
    c = (litryn_editor_command){.sequence = 9, .revision = 5, .kind = LITRYN_EDITOR_UNDO};
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed && receipt.update.revision == 6 &&
          bytes_are(session, changed));
    CHECK(litryn_editor_session_prepare_story(session, 6, "a", &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK &&
          story_caret(session, &old) && old.revision == 6);
    CHECK(litryn_editor_session_snapshot(session, &current) == LITRYN_OK);
    const size_t before = memory.attempts;
    CHECK(litryn_editor_session_prepare_story(session, 6, "a", &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    const size_t sites = memory.attempts - before;
    CHECK(litryn_editor_session_snapshot(session, &current) == LITRYN_OK);
    const size_t live = memory.live_count;
    for (size_t fail = 1; fail <= sites; ++fail)
    {
        memory.fail_on_attempt = memory.attempts + fail;
        CHECK(litryn_editor_session_prepare_story(session, 6, "a", &report) == LITRYN_OK &&
              (report.phase != LITRYN_LIVE_READY || report.status != LITRYN_OK));
        memory.fail_on_attempt = 0;
        CHECK(litryn_editor_session_snapshot(session, &retained) == LITRYN_OK &&
              retained.view == current.view && retained.interaction == current.interaction &&
              retained.publication == current.publication && memory.live_count == live &&
              !memory.metadata_error && bytes_are(session, changed) &&
              litryn_editor_session_history(session).steps == 2 &&
              litryn_editor_session_history(session).cursor == 1 &&
              litryn_editor_session_state(session).revision == 6);
    }
    CHECK(litryn_editor_session_prepare_story(session, 6, "b", &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK &&
          story_caret(session, &old));
    printf("selected-story session: %zu preparation allocation refusals preserve current owner\n",
           sites);
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

static bool publication_caret(litryn_editor_session *session, size_t line, size_t logical,
                              bool after, litryn_live_edit_target *out)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && !snap.view &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK && geometry.framed);
    for (size_t i = 0; i < geometry.count * 2; ++i)
    {
        litryn_native_edit_stop stop;
        if (test_cell(snap.interaction, i / 2).line == line &&
            litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) ==
                LITRYN_OK &&
            stop.logical == logical && stop.after == after)
        {
            *out = (litryn_live_edit_target){snap.epoch,
                                             snap.generation,
                                             snap.revision,
                                             snap.attempt,
                                             snap.publication,
                                             geometry.identity.evaluation,
                                             geometry.identity.resources,
                                             stop.target,
                                             i,
                                             i};
            return true;
        }
    }
    CHECK(false);
    return false;
}

static bool publication_extraction(void)
{
    const struct
    {
        const char *body, *plain;
        size_t line, logical;
    } cases[] = {{"B\xc3\xa9\\newline{}ta\n\nEnd", "B\xc3\xa9\nta\nEnd", 3, 9},
                 {"B\xc3\xa9\n\n\\blankline{}\n\nEnd", "B\xc3\xa9\n\nEnd", 3, 6},
                 {"\\strong{B\xc3\xa9}\\newline{}ta\n\nEnd", "B\xc3\xa9\nta\nEnd", 3, 9}};

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        const size_t prefix = (size_t)(strstr(publication_document, "Beta") - publication_document);
        char source[2048];
        CHECK(snprintf(source, sizeof(source), "%.*s%s%s", (int)prefix, publication_document,
                       cases[i].body, publication_document + prefix + 4) > 0);
        test_allocation tracking[2048] = {0};
        test_allocator_state memory = {.tracking = tracking, .tracking_capacity = 2048};
        litryn_live_native_policy native = session_native;
        litryn_live_policy policy = session_policy();
        policy.native = &native;
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1942, &policy, source,
                                           strlen(source), &session) == LITRYN_OK);
        litryn_editor_receipt receipt;
        const litryn_editor_command trust = {
            .sequence = 1, .revision = 1, .kind = LITRYN_EDITOR_TRUST};
        CHECK(litryn_editor_session_execute(session, &trust, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK);
        litryn_live_edit_target first, last;
        CHECK(publication_caret(session, 1, 0, false, &first) &&
              publication_caret(session, cases[i].line, cases[i].logical, true, &last));
        litryn_live_edit_target range = first;
        range.focus = last.focus;
        unsigned char output[64] = {0};
        size_t length = 99;
        const size_t allocations = memory.attempts;
        CHECK(litryn_editor_session_extract(session, range, output, sizeof(output), &length) ==
                  LITRYN_OK &&
              length == strlen(cases[i].plain) && !memcmp(output, cases[i].plain, length));
        range = last;
        range.focus = first.focus;
        CHECK(litryn_editor_session_extract(session, range, output, sizeof(output), &length) ==
                  LITRYN_OK &&
              length == strlen(cases[i].plain) && !memcmp(output, cases[i].plain, length) &&
              memory.attempts == allocations && bytes_are(session, source) &&
              litryn_editor_session_history(session).steps == 0);
        CHECK(litryn_editor_session_extract(session, first, output, sizeof(output), &length) ==
                  LITRYN_OK &&
              length == 0);
        litryn_editor_session_destroy(session);
        CHECK(memory.live_count == 0 && !memory.metadata_error);
    }
    return true;
}

static bool publication_multiline(void)
{
    const struct
    {
        const char *payload, *encoded;
        size_t start, end, caret, line;
    } cases[] = {{"a\nb", "a\\newline{}b", 1, 1, 4, 2},
                 {"\n", "\\newline{}", 1, 1, 2, 2},
                 {"x\n", "x\\newline{}", 4, 4, 6, 2},
                 {"\n\n", "\\newline{}\\newline{}", 0, 4, 2, 3}};

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        litryn_live_native_policy native = session_native;
        litryn_live_policy policy = session_policy();
        policy.native = &native;
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create(litryn_allocator_system(), 1950, &policy,
                                           publication_document, strlen(publication_document),
                                           &session) == LITRYN_OK);
        litryn_editor_command command = {.sequence = 1, .revision = 1, .kind = LITRYN_EDITOR_TRUST};
        litryn_editor_receipt receipt;
        litryn_live_report report;
        CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK &&
              litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK);
        litryn_live_edit_target first, last;
        CHECK(publication_caret(session, 1, cases[i].start, cases[i].start == 4, &first) &&
              publication_caret(session, 1, cases[i].end, cases[i].end != 0, &last));
        command = (litryn_editor_command){.sequence = 2,
                                          .revision = 1,
                                          .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                          .target = first,
                                          .text = cases[i].payload,
                                          .length = strlen(cases[i].payload)};
        command.target.focus = last.focus;
        CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed &&
              litryn_editor_session_history(session).steps == 1);
        const size_t at = (size_t)(strstr(publication_document, "Beta") - publication_document);
        char expected[2048];
        CHECK(snprintf(expected, sizeof(expected), "%.*s%s%s", (int)(at + cases[i].start),
                       publication_document, cases[i].encoded,
                       publication_document + at + cases[i].end) > 0 &&
              bytes_are(session, expected));
        CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
              receipt.replayed && litryn_editor_session_history(session).steps == 1);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK);
        litryn_live_snapshot snapshot;
        CHECK(litryn_editor_session_snapshot(session, &snapshot) == LITRYN_OK);
        bool relocation = false;
        const char marker[] = "\"relocation\":[";
        for (size_t k = 0; k + sizeof(marker) - 1 <= snapshot.html_length; ++k)
        {
            if (!memcmp(snapshot.html + k, marker, sizeof(marker) - 1))
                relocation = true;
        }
        if (!relocation)
            fprintf(stderr, "multiline missing relocation row=%zu lines=%zu\n", i,
                    report.selected_lines);
        CHECK(relocation &&
              publication_caret(session, cases[i].line, cases[i].caret, false, &first));
        /* The relocated empty-line stop must admit a real checked edit, not just
         * a decorative caret. Undo each transaction independently and exactly. */
        command = (litryn_editor_command){.sequence = 3,
                                          .revision = 2,
                                          .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                          .target = first,
                                          .text = "Z",
                                          .length = 1};
        CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed &&
              litryn_editor_session_history(session).steps == 2);
        char typed[2048];
        const size_t insertion = at + cases[i].start + strlen(cases[i].encoded);
        CHECK(snprintf(typed, sizeof(typed), "%.*sZ%s", (int)insertion, expected,
                       expected + insertion) > 0 &&
              bytes_are(session, typed));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK &&
              publication_caret(session, cases[i].line, cases[i].caret + 1, true, &last));
        command = (litryn_editor_command){.sequence = 4, .revision = 3, .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && bytes_are(session, expected) &&
              litryn_editor_session_history(session).cursor == 1);
        command = (litryn_editor_command){.sequence = 5, .revision = 4, .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && bytes_are(session, publication_document) &&
              litryn_editor_session_history(session).cursor == 0);
        command = (litryn_editor_command){.sequence = 6, .revision = 5, .kind = LITRYN_EDITOR_REDO};
        CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && bytes_are(session, expected) &&
              litryn_editor_session_history(session).cursor == 1);
        litryn_editor_session_destroy(session);
    }
    const char *boundaries[] = {"\\format(font-size:12pt){A }B", "\\strong{A }B",
                                "\\format(font-size:12pt){A } B", "A \\format(font-size:12pt){ B}"};
    for (size_t i = 0; i < sizeof(boundaries) / sizeof(*boundaries); ++i)
    {
        const size_t at = (size_t)(strstr(publication_document, "Beta") - publication_document);
        char source[2048];
        CHECK(snprintf(source, sizeof(source), "%.*s%s%s", (int)at, publication_document,
                       boundaries[i], publication_document + at + 4) > 0);
        litryn_live_native_policy native = session_native;
        litryn_live_policy policy = session_policy();
        policy.native = &native;
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create(litryn_allocator_system(), 1951, &policy, source,
                                           strlen(source), &session) == LITRYN_OK);
        litryn_editor_command command = {.sequence = 1, .revision = 1, .kind = LITRYN_EDITOR_TRUST};
        litryn_editor_receipt receipt;
        litryn_live_report report;
        CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK &&
              litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK);
        litryn_live_edit_target caret;
        CHECK(publication_caret(session, 1, i == 3 ? 1 : 2, i == 3, &caret));
        command = (litryn_editor_command){.sequence = 2,
                                          .revision = 1,
                                          .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                          .target = caret,
                                          .text = "\n",
                                          .length = 1};
        CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
              !receipt.update.committed && bytes_are(session, source) &&
              litryn_editor_session_history(session).steps == 0);
        litryn_editor_session_destroy(session);
    }
    return true;
}

static bool publication_facts(litryn_editor_session *session, test_allocator_state *memory)
{
    litryn_live_snapshot current, retained;
    CHECK(litryn_editor_session_snapshot(session, &current) == LITRYN_OK);
    litryn_vector facts = {0}, other = {0};
    const size_t before = memory->attempts;
    CHECK(litryn_editor_session_facts(session, current.revision, current.publication,
                                      16 * 1024 * 1024, &facts) == LITRYN_OK &&
          facts.length > 56 && !memcmp(facts.data, "LTF1LE\0", 8));
    const size_t sites = memory->attempts - before;
    const size_t live = memory->live_count;
    for (size_t i = 1; i <= sites; ++i)
    {
        memory->fail_on_attempt = memory->attempts + i;
        CHECK(litryn_editor_session_facts(session, current.revision, current.publication,
                                          16 * 1024 * 1024, &other) != LITRYN_OK);
        memory->fail_on_attempt = 0;
        CHECK(!other.data && memory->live_count == live && !memory->metadata_error);
    }
    CHECK(litryn_editor_session_facts(session, current.revision, current.publication,
                                      facts.length - 1, &other) == LITRYN_ERROR_LIMIT &&
          !other.data);
    CHECK(litryn_editor_session_facts(session, current.revision + 1, current.publication,
                                      16 * 1024 * 1024, &other) == LITRYN_ERROR_REVISION_MISMATCH &&
          !other.data);
    CHECK(litryn_editor_session_facts(session, current.revision, current.publication + 1,
                                      16 * 1024 * 1024, &other) == LITRYN_ERROR_INVALID_ARGUMENT &&
          !other.data);
    CHECK(litryn_editor_session_facts(session, current.revision, current.publication, facts.length,
                                      &other) == LITRYN_OK &&
          other.length == facts.length && !memcmp(other.data, facts.data, facts.length));
    CHECK(litryn_editor_session_snapshot(session, &retained) == LITRYN_OK &&
          retained.html == current.html && retained.interaction == current.interaction &&
          retained.publication == current.publication);
    litryn_vector_destroy(&facts);
    litryn_vector_destroy(&other);
    printf("canonical session facts: %zu query allocation refusals, exact repeat and identity "
           "bounds\n",
           sites);
    return true;
}

static bool publication_proof(litryn_editor_session *session, test_allocator_state *memory)
{
    litryn_live_snapshot current, retained;
    CHECK(litryn_editor_session_snapshot(session, &current) == LITRYN_OK);
    litryn_native_preflight report = {0};
    const size_t before = memory->attempts;
    CHECK(litryn_editor_session_preflight(session, current.revision, current.publication,
                                          &report) == LITRYN_OK &&
          report.pages == 1 && report.stories == 3 && !report.blocked);
    const size_t query_sites = memory->attempts - before;
    const size_t live = memory->live_count;
    for (size_t i = 1; i <= query_sites; ++i)
    {
        memory->fail_on_attempt = memory->attempts + i;
        litryn_native_preflight sentinel = {.blocked = 913};
        CHECK(litryn_editor_session_preflight(session, current.revision, current.publication,
                                              &sentinel) != LITRYN_OK &&
              sentinel.blocked == 913);
        memory->fail_on_attempt = 0;
        CHECK(memory->live_count == live && !memory->metadata_error);
    }
    litryn_native_preflight_release(&report);
    const size_t settled = memory->live_count; /* Without the report's flags. */
    for (size_t kind = 0; kind < 2; ++kind)
    {
        const bool pdf = kind == 1;
        const size_t page = pdf ? SIZE_MAX : 0;
        litryn_vector proof = {0}, other = {0};
        const size_t start = memory->attempts;
        CHECK(litryn_editor_session_proof(session, current.revision, current.publication, pdf, page,
                                          16 * 1024 * 1024, &proof) == LITRYN_OK &&
              proof.length > 80);
        CHECK(!memcmp(proof.data, pdf ? "%PDF-1.7" : "<svg xml", 8));
        const size_t sites = memory->attempts - start;
        const size_t with_proof = memory->live_count;
        for (size_t i = 1; i <= sites; ++i)
        {
            memory->fail_on_attempt = memory->attempts + i;
            CHECK(litryn_editor_session_proof(session, current.revision, current.publication, pdf,
                                              page, 16 * 1024 * 1024, &other) != LITRYN_OK &&
                  !other.data);
            memory->fail_on_attempt = 0;
            CHECK(memory->live_count == with_proof && !memory->metadata_error);
        }
        CHECK(litryn_editor_session_proof(session, current.revision, current.publication, pdf, page,
                                          proof.length - 1, &other) == LITRYN_ERROR_LIMIT &&
              !other.data);
        CHECK(litryn_editor_session_proof(session, current.revision + 1, current.publication, pdf,
                                          page, proof.length,
                                          &other) == LITRYN_ERROR_REVISION_MISMATCH &&
              !other.data);
        CHECK(litryn_editor_session_proof(session, current.revision, current.publication + 1, pdf,
                                          page, proof.length,
                                          &other) == LITRYN_ERROR_INVALID_ARGUMENT &&
              !other.data);
        CHECK(litryn_editor_session_proof(session, current.revision, current.publication, pdf, page,
                                          proof.length, &other) == LITRYN_OK &&
              other.length == proof.length && !memcmp(other.data, proof.data, proof.length));
        litryn_vector_destroy(&other);
        litryn_vector_destroy(&proof);
        CHECK(memory->live_count == settled);
        printf("current proof %s: %zu allocation refusals, exact repeat, cap and identity guards\n",
               pdf ? "PDF" : "SVG", sites);
    }
    CHECK(litryn_editor_session_snapshot(session, &retained) == LITRYN_OK &&
          retained.html == current.html && retained.interaction == current.interaction &&
          retained.publication == current.publication);
    return true;
}

static bool publication_blocked_proof(void)
{
    const char *replacements[] = {"width:3in,height:2in", "width:3in,height:1pt",
                                  "width:1pt,height:2in"};
    const unsigned expected[] = {LITRYN_NATIVE_PROOF_UNPLACED, LITRYN_NATIVE_PROOF_OVERSET,
                                 LITRYN_NATIVE_PROOF_OVERFULL};
    for (size_t variant = 0; variant < 3; ++variant)
    {
        char source[sizeof(publication_document) + 100];
        const char *at = strstr(publication_document, replacements[0]);
        CHECK(at);
        int n = snprintf(source, sizeof(source), "%.*s%s%s", (int)(at - publication_document),
                         publication_document, replacements[variant], at + strlen(replacements[0]));
        CHECK(n > 0 && (size_t)n < sizeof(source));
        test_allocation tracking[2048] = {0};
        test_allocator_state memory = {.tracking = tracking, .tracking_capacity = 2048};
        litryn_live_native_policy native = session_native;
        litryn_live_policy policy = session_policy();
        policy.native = &native;
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1940, &policy, source,
                                           (size_t)n, &session) == LITRYN_OK);
        litryn_editor_command command = {.sequence = 1, .revision = 1, .kind = LITRYN_EDITOR_TRUST};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        if (variant == 0)
        {
            litryn_publishing_object_id subject = {"f"};
            litryn_publishing_tree_request removal = {
                .action = LITRYN_PUBLISHING_TREE_DELETE, .ids = &subject, .count = 1};
            command = (litryn_editor_command){
                .sequence = 2, .revision = 1, .kind = LITRYN_EDITOR_PAGE_TREE, .tree = &removal};
            CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
        }
        litryn_live_report rendered;
        CHECK(litryn_editor_session_prepare(session, &rendered) == LITRYN_OK &&
              rendered.status == LITRYN_OK);
        litryn_live_snapshot current, retained;
        CHECK(litryn_editor_session_snapshot(session, &current) == LITRYN_OK);
        litryn_native_preflight report;
        CHECK(litryn_editor_session_preflight(session, current.revision, current.publication,
                                              &report) == LITRYN_OK &&
              report.blocked == 1 && (report.flags[0] & expected[variant]));
        if (variant == 2)
        {
            CHECK(
                !(report.flags[0] & (LITRYN_NATIVE_PROOF_UNPLACED | LITRYN_NATIVE_PROOF_OVERSET)));
        }
        litryn_native_preflight_release(&report);
        for (size_t kind = 0; kind < 2; ++kind)
        {
            litryn_vector sentinel = {.data = source, .length = 913};
            CHECK(litryn_editor_session_proof(session, current.revision, current.publication,
                                              kind == 1, kind == 1 ? SIZE_MAX : 0, 16000000,
                                              &sentinel) == LITRYN_ERROR_INVALID_ARGUMENT);
            CHECK(sentinel.data == source && sentinel.length == 913);
        }
        CHECK(litryn_editor_session_snapshot(session, &retained) == LITRYN_OK &&
              retained.source == current.source &&
              retained.source_length == current.source_length &&
              retained.publication == current.publication &&
              retained.interaction == current.interaction);
        CHECK(litryn_editor_session_history(session).steps == (variant == 0 ? 1u : 0u) &&
              litryn_editor_session_history(session).cursor == (variant == 0 ? 1u : 0u));
        if (variant == 0)
        {
            command =
                (litryn_editor_command){.sequence = 3, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
            CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && bytes_are(session, source));
            CHECK(litryn_editor_session_prepare(session, &rendered) == LITRYN_OK &&
                  rendered.status == LITRYN_OK);
            CHECK(litryn_editor_session_snapshot(session, &retained) == LITRYN_OK);
            CHECK(litryn_editor_session_preflight(session, retained.revision, retained.publication,
                                                  &report) == LITRYN_OK &&
                  !report.blocked);
            litryn_native_preflight_release(&report);
        }
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    return true;
}

static bool publication_journal(void)
{
    const char *source = publication_document;
    const size_t at = (size_t)(strstr(source, "Beta") - source);
    char changed[sizeof(publication_document) + 1];
    memcpy(changed, source, at);
    changed[at] = 'X';
    memcpy(changed + at + 1, source + at, sizeof(publication_document) - at);
    test_allocation tracking[2048] = {0};
    test_allocator_state memory = {.tracking = tracking, .tracking_capacity = 2048};
    litryn_live_native_policy native = session_native;
    native.reuse_plans = true;
    litryn_live_policy policy = session_policy();
    policy.native = &native;
    policy.editable = true;
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1940, &policy, source,
                                       sizeof(publication_document) - 1, &session) == LITRYN_OK);
    litryn_vector refused = {0};
    CHECK(litryn_editor_session_facts(session, 1, 1, 16 * 1024 * 1024, &refused) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          !refused.data);
    litryn_native_preflight unchecked = {.blocked = 913};
    CHECK(litryn_editor_session_preflight(session, 1, 1, &unchecked) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          unchecked.blocked == 913);
    CHECK(litryn_editor_session_proof(session, 1, 1, true, SIZE_MAX, 16000000, &refused) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          !refused.data);
    litryn_live_report report;
    /* Untrusted it renders, each Lua call a needs-trust stand-in (LANGUAGE_12 §9a). */
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    CHECK(litryn_editor_session_facts(session, report.revision, report.publication, 1 << 20,
                                      &refused) == LITRYN_ERROR_INVALID_ARGUMENT &&
          litryn_editor_session_preflight(session, report.revision, report.publication,
                                          &unchecked) == LITRYN_ERROR_INVALID_ARGUMENT &&
          litryn_editor_session_proof(session, report.revision, report.publication, true, 0,
                                      1 << 20, &refused) == LITRYN_ERROR_INVALID_ARGUMENT &&
          !refused.data && unchecked.blocked == 913);
    litryn_editor_receipt receipt;
    litryn_editor_command command = {.sequence = 1, .revision = 1, .kind = LITRYN_EDITOR_TRUST};
    CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY && report.optimized &&
          report.selected_lines == 3);
    CHECK(publication_facts(session, &memory) && publication_proof(session, &memory) &&
          bytes_are(session, source) && litryn_editor_session_history(session).steps == 0);
    litryn_live_edit_target a, b;
    CHECK(publication_caret(session, 0, 0, false, &a) &&
          publication_caret(session, 1, 0, false, &b));
    CHECK(a.target != b.target && a.evaluation == b.evaluation && a.publication == b.publication);
    /* Extraction uses real current native stops, not source slicing or browser
     * text geometry. A small destination never receives a partial copy. */
    litryn_live_edit_target end;
    CHECK(publication_caret(session, 1, 4, true, &end));
    litryn_live_edit_target selected = b;
    selected.focus = end.focus;
    size_t copied = 77;
    unsigned char copied_text[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    CHECK(litryn_editor_session_extract(session, selected, NULL, 0, &copied) == LITRYN_OK &&
          copied == 4);
    copied = 77;
    CHECK(litryn_editor_session_extract(session, selected, copied_text, 3, &copied) ==
              LITRYN_ERROR_LIMIT &&
          copied == 77 && copied_text[0] == 1 && copied_text[3] == 4);
    CHECK(litryn_editor_session_extract(session, selected, copied_text, sizeof(copied_text),
                                        &copied) == LITRYN_OK &&
          copied == 4 && !memcmp(copied_text, "Beta", 4) && copied_text[4] == 5 &&
          litryn_editor_session_history(session).steps == 0);
    selected.focus = a.focus;
    copied = 77;
    CHECK(litryn_editor_session_extract(session, selected, copied_text, sizeof(copied_text),
                                        &copied) == LITRYN_ERROR_INVALID_ARGUMENT &&
          copied == 77);
    selected = b;
    selected.revision++;
    CHECK(litryn_editor_session_extract(session, selected, NULL, 0, &copied) ==
              LITRYN_ERROR_REVISION_MISMATCH &&
          copied == 77);
    /* Crossing stories never turns coincident logical offsets into one source range. */
    command = (litryn_editor_command){.sequence = 2,
                                      .revision = 1,
                                      .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                      .target = a,
                                      .text = "X",
                                      .length = 1};
    command.target.focus = b.focus;
    CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_ERROR_INVALID_ARGUMENT && !receipt.update.committed &&
          bytes_are(session, source));
    command.sequence = 3;
    command.target = b;
    CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed && receipt.update.revision == 2 &&
          bytes_are(session, changed));
    CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
          receipt.replayed && litryn_editor_session_history(session).steps == 1);
    command.text = "Y";
    CHECK(litryn_editor_session_execute(session, &command, &receipt) ==
          LITRYN_ERROR_REVISION_MISMATCH);
    command.text = "X";
    command.sequence = 4;
    command.revision = 2;
    CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_ERROR_REVISION_MISMATCH);
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && publication_caret(session, 1, 0, false, &b) &&
          b.revision == 2);
    command = (litryn_editor_command){.sequence = 5, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
    CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && bytes_are(session, source));
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK);
    command = (litryn_editor_command){.sequence = 6, .revision = 3, .kind = LITRYN_EDITOR_REDO};
    CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && bytes_are(session, changed));
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK);
    /* A current source-only reveal returns global stops in the correct child. */
    const litryn_source_projection_info projection = litryn_editor_session_projection(session);
    size_t from = SIZE_MAX;
    for (size_t i = 0; i + 5 <= projection.text_bytes; ++i)
    {
        if (!memcmp(projection.text + i, "XBeta", 5))
        {
            from = i;
            break;
        }
    }
    CHECK(from != SIZE_MAX);
    command = (litryn_editor_command){.revision = 4, .from = from, .to = from + 5};
    CHECK(litryn_editor_session_reveal(session, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.has_selection &&
          receipt.reveal.target != a.target && receipt.reveal.revision == 4);
    command.sequence = 7;
    command.kind = LITRYN_EDITOR_SET_FORMAT;
    command.wrapper = LITRYN_AUTHORED_WRAPPER_STRONG;
    command.wrapper_state = LITRYN_AUTHORED_EDIT_WRAPPER_ON;
    CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed &&
          litryn_editor_session_history(session).steps == 2);
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK);
    command = (litryn_editor_command){.sequence = 8, .revision = 5, .kind = LITRYN_EDITOR_UNDO};
    CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && bytes_are(session, changed));
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK);
    /* Generated paint has a source-reveal component, but no editable target. */
    litryn_live_snapshot current, retained;
    litryn_native_edit_view geometry;
    CHECK(litryn_editor_session_snapshot(session, &current) == LITRYN_OK && !current.view &&
          litryn_native_edit_get(current.interaction, &geometry) == LITRYN_OK &&
          geometry.lines == 3);
    for (size_t i = 0; i < geometry.count; ++i)
    {
        CHECK(test_cell(current.interaction, i).line != 2);
    }
    command = (litryn_editor_command){.revision = 6,
                                      .reveal_component = true,
                                      .target = {current.epoch, current.generation,
                                                 current.revision, current.attempt,
                                                 current.publication, geometry.identity.evaluation,
                                                 geometry.identity.resources, 0, 0, 0}};
    CHECK(litryn_editor_session_reveal(session, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.has_selection);
    /* Repeated complete prepare is history-neutral and allocations cannot replace last-good on
     * failure. */
    const size_t before = memory.attempts;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK);
    const size_t sites = memory.attempts - before;
    CHECK(litryn_editor_session_snapshot(session, &current) == LITRYN_OK);
    const size_t live = memory.live_count;
    for (size_t i = 1; i <= sites; ++i)
    {
        memory.fail_on_attempt = memory.attempts + i;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status != LITRYN_OK);
        memory.fail_on_attempt = 0;
        CHECK(litryn_editor_session_snapshot(session, &retained) == LITRYN_OK &&
              retained.html == current.html && retained.interaction == current.interaction &&
              retained.publication == current.publication && memory.live_count == live &&
              !memory.metadata_error && bytes_are(session, changed) &&
              litryn_editor_session_history(session).steps == 2 &&
              litryn_editor_session_history(session).cursor == 1);
    }
    const litryn_editor_source_change invalid = {from, from + 5, "\\unknown", 8};
    command = (litryn_editor_command){.sequence = 9,
                                      .revision = 6,
                                      .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                      .changes = &invalid,
                                      .count = 1};
    CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed && receipt.update.revision == 7);
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_ERROR_INVALID_ARGUMENT &&
          report.phase == LITRYN_LIVE_EVALUATION &&
          report.document.runtime.invocation.outcome == LITRYN_LUAJIT_COMMAND_UNKNOWN_NAME);
    CHECK(litryn_editor_session_snapshot(session, &retained) == LITRYN_OK &&
          retained.html == current.html && retained.interaction == current.interaction &&
          retained.revision == 6);
    CHECK(litryn_editor_session_facts(session, 7, retained.publication, 16 * 1024 * 1024,
                                      &refused) == LITRYN_ERROR_INVALID_ARGUMENT &&
          !refused.data);
    command = (litryn_editor_command){.sequence = 10, .revision = 7, .kind = LITRYN_EDITOR_UNDO};
    CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && bytes_are(session, changed));
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && publication_caret(session, 1, 0, false, &b) &&
          b.revision == 8);
    printf("complete-publication session: cross-story refusal, second-story edit/reveal/format, "
           "replay, Undo/Redo, generated refusal, %zu preparation failures\n",
           sites);
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

static bool named_selection_journal(bool paragraph)
{
    char source[2048];
    const char *at = strstr(publication_document, "\\page(");
    CHECK(at && snprintf(source, sizeof(source), "%.*s\\style(accent,font-size:18pt)\r\n%s",
                         (int)(at - publication_document), publication_document, at) > 0);
    size_t sites = 0;
    for (size_t failure = 0; failure <= sites; ++failure)
    {
        test_allocation tracking[2048] = {0};
        test_allocator_state memory = {.tracking = tracking, .tracking_capacity = 2048};
        litryn_live_native_policy native = session_native;
        litryn_live_policy policy = session_policy();
        policy.native = &native;
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1960, &policy, source,
                                           strlen(source), &session) == LITRYN_OK);
        litryn_editor_command command = {.sequence = 1, .revision = 1, .kind = LITRYN_EDITOR_TRUST};
        litryn_editor_receipt receipt;
        litryn_live_report report;
        CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        const litryn_result prepared = litryn_editor_session_prepare(session, &report);
        if (prepared != LITRYN_OK || report.status != LITRYN_OK)
        {
            fprintf(stderr,
                    "named selection setup: result=%d phase=%d status=%d metadata=%d live=%zu\n",
                    (int)prepared, (int)report.phase, (int)report.status, memory.metadata_error,
                    memory.live_count);
        }
        CHECK(prepared == LITRYN_OK && report.status == LITRYN_OK);
        litryn_live_edit_target start, end;
        CHECK(publication_caret(session, 1, 0, false, &start) &&
              publication_caret(session, 1, 4, true, &end));
        start.focus = end.focus;
        command = (litryn_editor_command){.sequence = 2,
                                          .revision = 1,
                                          .kind = paragraph ? LITRYN_EDITOR_PARAGRAPH_STYLE
                                                            : LITRYN_EDITOR_TEXT_STYLE,
                                          .format_visual = true,
                                          .style = {"accent"},
                                          .target = start};
        const size_t before = memory.attempts;
        if (failure)
        {
            memory.fail_on_attempt = before + failure;
        }
        const litryn_result status = litryn_editor_session_execute(session, &command, &receipt);
        if (!failure)
        {
            sites = memory.attempts - before;
        }
        memory.fail_on_attempt = 0;
        if (litryn_editor_session_state(session).revision == 1)
        {
            CHECK(failure && bytes_are(session, source) &&
                  !litryn_editor_session_history(session).steps);
        }
        else
        {
            CHECK(status == LITRYN_OK && receipt.status == LITRYN_OK && receipt.update.committed &&
                  receipt.update.revision == 2 &&
                  litryn_editor_session_history(session).steps == 1);
            CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
                  receipt.replayed);
            command.style.bytes[0] = 'X';
            CHECK(litryn_editor_session_execute(session, &command, &receipt) ==
                  LITRYN_ERROR_REVISION_MISMATCH);
            command.style.bytes[0] = 'a';
            command.sequence = 3;
            command.revision = 2;
            CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_ERROR_REVISION_MISMATCH && !receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK);
            command =
                (litryn_editor_command){.sequence = 4, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
            CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && bytes_are(session, source));
        }
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    printf("named native selection journal: exact replay, changed duplicate/stale refusal, Undo, "
           "%zu allocation sites\n",
           sites);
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
    CHECK(litryn_editor_session_create(litryn_allocator_system(), 1961, &policy, source,
                                       strlen(source), &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK);
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    litryn_native_edit_stop stop;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK && geometry.framed &&
          litryn_native_edit_stop_get(snap.interaction, geometry.identity, 0, &stop) == LITRYN_OK);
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
                                     .style = {"accent"},
                                     .target = caret};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_ERROR_INVALID_ARGUMENT && !receipt.update.committed &&
          bytes_are(session, source) && !litryn_editor_session_history(session).steps);
    printf("empty story caret: paragraph style refused, exact bytes, no history\n");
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
        {"blank paragraph", "One.\n\n\\blankline{}\n\nTwo.", LITRYN_NATIVE_EDIT_BLANK_PARAGRAPH},
        {"empty hard line", "One.\\newline{}\\newline{}Two.", LITRYN_NATIVE_EDIT_HARDLINE}};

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
                "\\story(a,through:[f]){\\block(objective:fit-first,align:%s){%s}}\n",
                placed[row].alignment, shapes[shape].body);
            CHECK(length > 0 && (size_t)length < sizeof(source));
            litryn_live_native_policy native = session_native;
            litryn_live_policy policy = session_policy();
            policy.native = &native;
            policy.editable = true;
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create(litryn_allocator_system(), 1962, &policy, source,
                                               (size_t)length, &session) == LITRYN_OK);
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
                CHECK(litryn_native_edit_point(snap.interaction, geometry.identity, c->target,
                                               c->page, points[p], middle, &hit) == LITRYN_OK);
                CHECK(hit.outcome == LITRYN_NATIVE_EDIT_CARET && hit.stop.x == expected);
            }
            litryn_editor_session_destroy(session);
        }
    }
    printf("empty line caret: start, center and end at the native origin, whole line hit\n");
    return true;
}

/* Open runs nothing and keeps the old owner on any failure; the project's files follow it. */
static bool open_failures(void)
{
    const char source[] = "\xef\xbb\xbf-- exact\r\n\\lua{error('must not execute on open')}\r\n";
    litryn_live_policy policy = session_policy();
    litryn_editor_session *old = NULL;
    CHECK(litryn_editor_session_create(litryn_allocator_system(), 900, &policy, "Old.", 4, &old) ==
          LITRYN_OK);
    size_t sites = 0;
    for (size_t failure = 0; failure <= sites; ++failure)
    {
        test_allocator_state memory = {.fail_on_attempt = failure};
        litryn_editor_session *next = old;
        const litryn_result r = litryn_editor_session_create(
            test_allocator_make(&memory), 901, &policy, source, sizeof(source) - 1, &next);
        if (!failure)
        {
            sites = memory.attempts;
            CHECK(r == LITRYN_OK && next != old && bytes_are(next, source) &&
                  !litryn_editor_session_trusted(next) &&
                  !litryn_editor_session_history(next).steps);
#if LITRYN_NATIVE_RASTER
            CHECK(litryn_editor_session_library_supply(next, "images/27f45f710ae1d156.png",
                                                       test_png_bytes,
                                                       sizeof(test_png_bytes)) == LITRYN_OK);
            CHECK(litryn_editor_session_resource_count(next) == 1 &&
                  litryn_editor_session_files_generation(next) == 1);
#endif
            CHECK(!litryn_editor_session_state(next).attempts);
            litryn_editor_session_destroy(next);
        }
        else
        {
            CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY && next == old);
        }
        CHECK(!memory.live_count && !memory.metadata_error && bytes_are(old, "Old."));
    }
    litryn_editor_session_destroy(old);
    printf("PASS editor open: %zu allocation sites; old owner preserved, files by path\n", sites);
    return true;
}

/* Open with files builds the new owner whole: an allocation failure anywhere, a refused file or
 * the storage quota leaves the caller's session alone and names the file; a success holds what
 * Open followed by each supply holds. */
static bool open_with_files(void)
{
    const char source[] = "\\paginate(p){Text}\n";
    static const char library[] = "\\style(note, font-size: 9pt)\n";
    static const unsigned char font[65536] = {0};
    const litryn_live_file files[] = {
        {"styles/house.litryn", 19, library, sizeof(library) - 1},
#if LITRYN_NATIVE_RASTER
        {"images/27f45f710ae1d156.png", 27, test_png_bytes, sizeof(test_png_bytes)},
#endif
    };
    const size_t count = sizeof(files) / sizeof(files[0]);
    litryn_live_policy policy = session_policy();
    litryn_editor_session *old = NULL;
    CHECK(litryn_editor_session_create(litryn_allocator_system(), 900, &policy, "Old.", 4, &old) ==
          LITRYN_OK);
    size_t sites = 0;
    for (size_t failure = 0; failure <= sites; ++failure)
    {
        test_allocator_state memory = {.fail_on_attempt = failure};
        litryn_editor_session *next = old;
        size_t refused = 7;
        const litryn_result r = litryn_editor_session_create_with_files(
            test_allocator_make(&memory), 901, &policy, source, sizeof(source) - 1, files, count,
            &refused, &next);
        if (!failure)
        {
            sites = memory.attempts;
            CHECK(r == LITRYN_OK && next != old && refused == SIZE_MAX && bytes_are(next, source) &&
                  !litryn_editor_session_trusted(next) &&
                  !litryn_editor_session_history(next).steps &&
                  !litryn_editor_session_state(next).attempts &&
                  litryn_editor_session_files_generation(next) == count &&
                  litryn_editor_session_resource_count(next) == count - 1);
            litryn_editor_session *supplied = NULL;
            CHECK(litryn_editor_session_create(litryn_allocator_system(), 902, &policy, source,
                                               sizeof(source) - 1, &supplied) == LITRYN_OK);
            for (size_t i = 0; i < count; ++i)
            {
                CHECK(litryn_editor_session_library_supply(supplied, files[i].path, files[i].bytes,
                                                           files[i].length) == LITRYN_OK);
            }
            CHECK(litryn_editor_session_files_generation(supplied) ==
                      litryn_editor_session_files_generation(next) &&
                  litryn_editor_session_resource_count(supplied) ==
                      litryn_editor_session_resource_count(next));
            for (size_t i = 0; i < count; ++i)
            {
                litryn_vector a = {0}, b = {0};
                litryn_live_resource fa = {0}, fb = {0};
                CHECK(litryn_editor_session_library_get(next, i, &a, &fa) == LITRYN_OK &&
                      litryn_editor_session_library_get(supplied, i, &b, &fb) == LITRYN_OK &&
                      fa.length == files[i].length && fb.length == fa.length &&
                      !memcmp(fa.bytes, files[i].bytes, fa.length) &&
                      !memcmp(fa.digest, fb.digest, sizeof(fa.digest)));
                litryn_vector_destroy(&a);
                litryn_vector_destroy(&b);
            }
            litryn_editor_session_destroy(supplied);
            litryn_editor_session_destroy(next);
        }
        else
        {
            CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY && next == old);
        }
        CHECK(!memory.live_count && !memory.metadata_error && bytes_are(old, "Old."));
    }

    /* Each refusal names its file and leaves *out alone; path refusals allocate nothing. */
    const struct
    {
        litryn_live_file files[2];
        size_t count, refused;
        litryn_result result;
        bool allocates;
    } refusals[] = {
        {{files[0], {"styles/house.litryn", 19, library, 3}},
         2,
         1,
         LITRYN_ERROR_INVALID_ARGUMENT,
         false},
        {{{"notes.txt", 9, library, 3}}, 1, 0, LITRYN_ERROR_INVALID_ARGUMENT, false},
        {{{"images/a\0b.png", 13, test_png_bytes, sizeof(test_png_bytes)}},
         1,
         0,
         LITRYN_ERROR_INVALID_ARGUMENT,
         false},
        {{files[0], {"../house.litryn", 15, library, 3}},
         2,
         1,
         LITRYN_ERROR_INVALID_ARGUMENT,
         false},
#if LITRYN_NATIVE_RASTER
        {{files[0], {"images/a.png", 12, "no PNG", 6}}, 2, 1, LITRYN_ERROR_INVALID_ARGUMENT, true},
#endif
    };
    for (size_t i = 0; i < sizeof(refusals) / sizeof(refusals[0]); ++i)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *next = old;
        size_t refused = 7;
        const litryn_result r = litryn_editor_session_create_with_files(
            test_allocator_make(&memory), 903, &policy, source, sizeof(source) - 1,
            refusals[i].files, refusals[i].count, &refused, &next);
        CHECK(r != LITRYN_OK && (r == refusals[i].result || refusals[i].allocates) && next == old &&
              refused == refusals[i].refused && !memory.live_count &&
              (memory.attempts != 0) == refusals[i].allocates);
    }
    /* The storage quota: a font past it refuses before anything is allocated; a library, whose
     * module may be shared, refuses when the session cannot hold it. */
    {
        litryn_live_policy tight = policy;
        tight.storage_bytes = sizeof(font);
        const litryn_live_file big[] = {files[0], {"fonts/big.ttf", 13, font, sizeof(font)}};
        test_allocator_state memory = {0};
        litryn_editor_session *next = old;
        size_t refused = 7;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 904, &tight,
                                                      source, sizeof(source) - 1, big, 2, &refused,
                                                      &next) == LITRYN_ERROR_LIMIT &&
              next == old && refused == 1 && !memory.attempts);
        litryn_editor_session *probe = NULL;
        CHECK(litryn_editor_session_create(litryn_allocator_system(), 905, &policy, source,
                                           sizeof(source) - 1, &probe) == LITRYN_OK);
        tight.storage_bytes = litryn_editor_session_state(probe).live_bytes + 1024;
        litryn_editor_session_destroy(probe);
        const litryn_live_file large[] = {{"styles/large.litryn", 19, font, sizeof(font)}};
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 906, &tight,
                                                      source, sizeof(source) - 1, large, 1,
                                                      &refused, &next) == LITRYN_ERROR_LIMIT &&
              next == old && refused == 0 && !memory.live_count && !memory.metadata_error);
    }
    CHECK(bytes_are(old, "Old.") && !litryn_editor_session_history(old).steps);
    litryn_editor_session_destroy(old);
    printf("PASS editor open with files: %zu allocation sites; refused file named, quota before "
           "allocation, old owner preserved, equal to Open then supply\n",
           sites);
    return true;
}

/* Pages of the prepared current revision; generated pages are derived. */
static size_t prepared_pages(litryn_editor_session *s, litryn_live_report *report)
{
    if (litryn_editor_session_prepare(s, report) != LITRYN_OK ||
        report->phase != LITRYN_LIVE_READY || report->status != LITRYN_OK)
        return 0;
    litryn_publishing_report graph = {0};
    litryn_publishing_view view;
    size_t pages = 0;
    if (litryn_editor_session_publishing(s, litryn_editor_session_state(s).revision, &graph) ==
            LITRYN_OK &&
        graph.outcome == LITRYN_PUBLISHING_READY &&
        litryn_publishing_get(graph.result, &view) == LITRYN_OK)
        pages = view.page_count;
    litryn_publishing_destroy(graph.result);
    return pages;
}

/* Composition needs evaluation trust; this source has no Lua to run. */
static bool trusted_session(test_allocator_state *memory, const char *source, size_t length,
                            litryn_editor_session **out)
{
    litryn_live_policy policy = session_policy();
    CHECK(litryn_editor_session_create(test_allocator_make(memory), 77, &policy, source, length,
                                       out) == LITRYN_OK);
    const litryn_editor_command trust = {.sequence = 1, .revision = 1, .kind = LITRYN_EDITOR_TRUST};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(*out, &trust, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && litryn_editor_session_trusted(*out));
    return true;
}

static const char fit_document[] =
    "\\page(a,width:6in,height:9in){\n"
    "  \\frame(f,x:1in,y:1in,width:3in,height:0.25in)\n"
    "}\n"
    "\\story(s,through:[f]){One story line that needs more than a single short frame to hold "
    "every one of its words, so that the last frame of this finite thread is overset before the "
    "action.}\n"
    "\n";

static litryn_editor_command fit_command(litryn_u64 sequence, litryn_u64 revision)
{
    return (litryn_editor_command){.sequence = sequence,
                                   .revision = revision,
                                   .kind = LITRYN_EDITOR_FRAME_FIT,
                                   .text = "f",
                                   .length = 1,
                                   .composition_value = LITRYN_FRAME_FIT_HEIGHT};
}

/* A plan is bound to what it measured: any later source change, also one that
 * restores the same bytes at a new revision, refuses it before the journal. */
static bool fit_plan_binding(void)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    CHECK(trusted_session(&memory, fit_document, sizeof(fit_document) - 1, &s));
    litryn_frame_fit_plan plan = {0};
    CHECK(litryn_editor_session_frame_fit(s, 1, LITRYN_FRAME_FIT_HEIGHT, "f", false, &plan) ==
              LITRYN_OK &&
          plan.outcome == LITRYN_FRAME_FIT_READY && plan.edits.length == 1 && plan.probes >= 3);
    const litryn_editor_source_change typed = {0, 0, "\n", 1};
    litryn_editor_command c = {.sequence = 2,
                               .revision = 1,
                               .kind = LITRYN_EDITOR_SOURCE_EDIT,
                               .changes = &typed,
                               .count = 1};
    litryn_editor_receipt r = {0};
    CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK);
    c = fit_command(3, 2);
    c.fit_plan = &plan;
    CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK &&
          r.status == LITRYN_ERROR_REVISION_MISMATCH && r.fit_outcome == LITRYN_FRAME_FIT_STALE &&
          !r.update.committed && litryn_editor_session_history(s).steps == 1);
    c = (litryn_editor_command){.sequence = 4, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
    CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
          bytes_are(s, fit_document));
    c = fit_command(5, 3);
    c.fit_plan = &plan;
    CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK &&
          r.status == LITRYN_ERROR_REVISION_MISMATCH && bytes_are(s, fit_document));
    litryn_frame_fit_plan_destroy(&plan);
    /* A fresh plan at the current revision commits as one step; Undo is exact. */
    const size_t cursor = litryn_editor_session_history(s).cursor;
    plan = (litryn_frame_fit_plan){0};
    CHECK(litryn_editor_session_frame_fit(s, 3, LITRYN_FRAME_FIT_HEIGHT, "f", false, &plan) ==
          LITRYN_OK);
    c = fit_command(6, 3);
    c.fit_plan = &plan;
    CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
          r.update.committed && litryn_editor_session_history(s).cursor == cursor + 1);
    litryn_frame_fit_plan_destroy(&plan);
    c = (litryn_editor_command){.sequence = 7, .revision = 4, .kind = LITRYN_EDITOR_UNDO};
    CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && bytes_are(s, fit_document));
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

/* Sampled: every site below repeats whole compositions. Failure anywhere in the
 * measurement or the commit is either a complete step or no observable change. */
static bool fit_allocation_failures(void)
{
    enum
    {
        stride = 601
    };

    size_t sites = 0;
    for (size_t failure = 0; failure <= sites; failure += failure ? stride : 1)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        CHECK(trusted_session(&memory, fit_document, sizeof(fit_document) - 1, &s));
        const size_t initial = memory.attempts;
        if (failure)
            memory.fail_on_attempt = initial + failure;
        litryn_editor_command c = fit_command(2, 1);
        c.composition_value = LITRYN_FRAME_FIT_EXTEND;
        litryn_editor_receipt r = {0};
        const litryn_result status = litryn_editor_session_execute(s, &c, &r);
        if (!failure)
        {
            sites = memory.attempts - initial;
            CHECK(status == LITRYN_OK && r.status == LITRYN_OK && r.update.committed &&
                  r.fit_added >= 1);
        }
        memory.fail_on_attempt = 0;
        if (litryn_editor_session_state(s).revision == 1)
        {
            CHECK(bytes_are(s, fit_document) && litryn_editor_session_history(s).steps == 0);
        }
        else
        {
            CHECK(status == LITRYN_OK && r.status == LITRYN_OK &&
                  litryn_editor_session_history(s).steps == 1);
        }
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    printf("frame fit: %zu allocation sites sampled, atomic source/history or no effect\n", sites);
    return true;
}

static const char prose_closing[] = "}\n";

static size_t prose_document(char *out, size_t capacity, size_t words)
{
    size_t n = (size_t)snprintf(
        out, capacity, "\\style(basic,font-size:11pt)\n\\document(style:basic)\n\n\\paginate(s){");
    for (size_t i = 0; i < words && n < capacity; ++i)
        n += (size_t)snprintf(out + n, capacity - n, "%s%s%zu", i ? (i % 40 ? " " : ".\n\n") : "",
                              "word", i);
    n += (size_t)snprintf(out + n, capacity - n, "%s", prose_closing);
    return n;
}

/* Typing across a page boundary grows a flow's generated pages;
 * Undo restores the source bytes, and recomposition restores the page count. */
static bool continuation_journal(void)
{
    enum
    {
        capacity = 32768
    };

    static char source[capacity];
    test_allocator_state memory = {0};
    litryn_live_report report;
    /* Find the longest story that still fits on the first generated page. */
    size_t low = 40, high = 2000;
    while (low + 1 < high)
    {
        const size_t middle = (low + high) / 2;
        litryn_editor_session *s = NULL;
        CHECK(trusted_session(&memory, source, prose_document(source, capacity, middle), &s));
        const size_t pages = prepared_pages(s, &report);
        CHECK(pages >= 1);
        *(pages == 1 ? &low : &high) = middle;
        litryn_editor_session_destroy(s);
    }
    /* Typing the next word is exactly the difference to the first two-page text. */
    static char longer[capacity];
    const size_t grown = prose_document(longer, capacity, low + 1);
    const size_t length = prose_document(source, capacity, low);
    const size_t body = length - (sizeof(prose_closing) - 1);
    CHECK(grown > length && !memcmp(longer, source, body));
    litryn_editor_session *s = NULL;
    CHECK(trusted_session(&memory, source, length, &s));
    CHECK(prepared_pages(s, &report) == 1 && report.flow_outcome == 0);
    const litryn_editor_source_change typed = {body, body, longer + body, grown - length};
    litryn_editor_command c = {.sequence = 2,
                               .revision = 1,
                               .kind = LITRYN_EDITOR_SOURCE_EDIT,
                               .changes = &typed,
                               .count = 1};
    litryn_editor_receipt r;
    CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
          r.update.committed && r.update.revision == 2);
    CHECK(prepared_pages(s, &report) == 2 && report.flow_outcome == 0);
    c = (litryn_editor_command){.sequence = 3, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
    CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK);
    size_t n = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(s, &n);
    CHECK(n == length && !memcmp(bytes, source, length));
    CHECK(litryn_editor_session_history(s).steps == 1 &&
          litryn_editor_session_history(s).cursor == 0);
    CHECK(prepared_pages(s, &report) == 1);
    litryn_editor_session_destroy(s);

    CHECK(!memory.live_count && !memory.metadata_error);
    printf("continuation journal: page boundary at %zu words; typing grows, Undo restores\n", low);
    return true;
}

static bool session_holds(litryn_editor_session *s, const char *needle)
{
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
    const size_t n = strlen(needle);
    for (size_t i = 0; i + n <= length; ++i)
    {
        if (!memcmp(bytes + i, needle, n))
        {
            return true;
        }
    }
    return false;
}

/* A style's limit joins a composition record that already names its composer. */
static bool style_limit_beside_composer(void)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_report report;
    static const char source[] = "\\style(basic,objective:fit-first,align:justify)\n"
                                 "\\document(style:basic)\n"
                                 "\\style(body,composer:paragraph)\n"
                                 "\\paginate(s){\\block(body){Words.}}\n";
    CHECK(trusted_session(&memory, source, sizeof(source) - 1, &s));
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    litryn_editor_command c = {.sequence = 10,
                               .revision = 1,
                               .kind = LITRYN_EDITOR_STYLE_COMPOSITION,
                               .composition_field = LITRYN_COMPOSITION_WORD_SPACING_MAX,
                               .composition_amount = 120};
    memcpy(c.style.bytes, "body", 5);
    litryn_editor_receipt receipt;
    const litryn_result r = litryn_editor_session_execute(s, &c, &receipt);
    if (r != LITRYN_OK || receipt.status != LITRYN_OK)
        fprintf(stderr, "style limit: %d status %d\n", (int)r, (int)receipt.status);
    CHECK(r == LITRYN_OK && receipt.status == LITRYN_OK && receipt.update.committed);
    CHECK(session_holds(s, "\\style(body,word-spacing:(max:120%),composer:paragraph)"));
    /* Removing a field beside the composer keeps the composer. */
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK);
    litryn_editor_command other = {.sequence = 11,
                                   .revision = 2,
                                   .kind = LITRYN_EDITOR_STYLE_COMPOSITION,
                                   .composition_field = LITRYN_COMPOSITION_HYPHENATION,
                                   .composition_amount = 1};
    memcpy(other.style.bytes, "body", 5);
    CHECK(litryn_editor_session_execute(s, &other, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    other = (litryn_editor_command){.sequence = 12,
                                    .revision = 3,
                                    .kind = LITRYN_EDITOR_STYLE_COMPOSITION,
                                    .composition_field = LITRYN_COMPOSITION_HYPHENATION,
                                    .composition_inherit = true};
    memcpy(other.style.bytes, "body", 5);
    CHECK(litryn_editor_session_execute(s, &other, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    CHECK(session_holds(s, "\\style(body,word-spacing:(max:120%),composer:paragraph)"));
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

/* A literal payload takes visual typing, and its delimiters grow when typing would close it. */
static bool literal_visual_edits(void)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_report report;
    static const char source[] =
        "\\story(s,through:[f]){Run \\verb[[abc]] more.}\n"
        "\\page(p,width:6in,height:9in){\\frame(f,x:1in,y:1in,width:4in,height:2in)}\n";
    CHECK(trusted_session(&memory, source, sizeof(source) - 1, &s));
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    litryn_live_edit_target at;
    litryn_u64 sequence = 10, revision = 1;
    litryn_editor_receipt receipt;
#define TYPE(text_, action_, logical_, after_, expected) \
    do \
    { \
        CHECK(publication_caret(s, 0, (logical_), (after_), &at)); \
        litryn_editor_command c = {.sequence = ++sequence, \
                                   .revision = revision, \
                                   .kind = LITRYN_EDITOR_VISUAL_EDIT, \
                                   .target = at, \
                                   .action = (action_), \
                                   .text = (text_), \
                                   .length = strlen(text_)}; \
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK && \
              receipt.status == LITRYN_OK); \
        ++revision; \
        CHECK(session_holds(s, (expected))); \
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK && \
              report.phase == LITRYN_LIVE_READY); \
    } while (0)
    /* "Run abc more.": logical 4 is before a; 7 is after c. */
    TYPE("x", LITRYN_LIVE_EDIT_REPLACE_RANGE, 5, false, "\\verb[[axbc]]");
    TYPE("]]", LITRYN_LIVE_EDIT_REPLACE_RANGE, 6, false, "\\verb[=[ax]]bc]=]");
    /* A partial closer at the end would join the real one. */
    TYPE("", LITRYN_LIVE_EDIT_DELETE_FORWARD, 8, false, "\\verb[=[ax]]c]=]");
#undef TYPE
    litryn_editor_command undo = {
        .sequence = ++sequence, .revision = revision, .kind = LITRYN_EDITOR_UNDO};
    CHECK(litryn_editor_session_execute(s, &undo, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    undo = (litryn_editor_command){
        .sequence = ++sequence, .revision = ++revision, .kind = LITRYN_EDITOR_UNDO};
    CHECK(litryn_editor_session_execute(s, &undo, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    CHECK(session_holds(s, "\\verb[[axbc]]"));
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    puts("PASS literal payloads take typing, with safe delimiters and exact Undo");
    return true;
}

/* Enter at the native caret beside a space in a story: the separator
 * absorbs the space; Undo and Redo restore exact bytes. */
static bool whitespace_enter_journal(void)
{
    test_allocator_state memory = {0};
    const char original[] = "\\paginate(s){Hello world}\n";
    const char split[] = "\\paginate(s){Hello\n"
                         "\n"
                         "world}\n";
    for (unsigned side = 0; side < 2; ++side)
    {
        litryn_editor_session *s = NULL;
        CHECK(trusted_session(&memory, original, sizeof(original) - 1, &s));
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        litryn_live_snapshot snap;
        litryn_native_edit_view geometry;
        CHECK(litryn_editor_session_snapshot(s, &snap) == LITRYN_OK &&
              litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
        /* Before the space (after "Hello") or after it (before "world"). */
        const size_t logical = side ? 6 : 5;
        litryn_live_edit_target target = {0};
        bool found = false;
        for (size_t i = 0; i < geometry.count * 2 && !found; ++i)
        {
            litryn_native_edit_stop stop;
            if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) ==
                    LITRYN_OK &&
                stop.logical == logical && stop.after == (side == 0))
            {
                target = (litryn_live_edit_target){snap.epoch,
                                                   snap.generation,
                                                   snap.revision,
                                                   snap.attempt,
                                                   snap.publication,
                                                   geometry.identity.evaluation,
                                                   geometry.identity.resources,
                                                   stop.target,
                                                   i,
                                                   i};
                found = true;
            }
        }
        CHECK(found);
        litryn_editor_command c = {.sequence = 2,
                                   .revision = 1,
                                   .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                   .target = target,
                                   .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK};
        litryn_editor_receipt r;
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
              r.update.committed && bytes_are(s, split));
        c = (litryn_editor_command){.sequence = 3, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
              bytes_are(s, original));
        c = (litryn_editor_command){.sequence = 4, .revision = 3, .kind = LITRYN_EDITOR_REDO};
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
              bytes_are(s, split));
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        litryn_editor_session_destroy(s);
    }
    CHECK(!memory.live_count && !memory.metadata_error);
    printf("whitespace Enter: separator absorbs the space from either side; exact Undo/Redo\n");
    return true;
}

/* The relocated caret returned with each publication, as [target, stop]. */
static bool relocated_caret(litryn_editor_session *s, litryn_live_edit_target *out)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    CHECK(litryn_editor_session_snapshot(s, &snap) == LITRYN_OK &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
    const char marker[] = "\"relocation\":[";
    for (size_t k = 0; k + sizeof(marker) - 1 <= snap.html_length; ++k)
    {
        if (!memcmp(snap.html + k, marker, sizeof(marker) - 1))
        {
            char text[64] = {0};
            const size_t at = k + sizeof(marker) - 1;
            memcpy(text, snap.html + at, snap.html_length - at < 63 ? snap.html_length - at : 63);
            unsigned long long target, stop;
            CHECK(sscanf(text, "%llu,%llu]", &target, &stop) == 2 && stop < geometry.count * 2);
            *out = (litryn_live_edit_target){snap.epoch,
                                             snap.generation,
                                             snap.revision,
                                             snap.attempt,
                                             snap.publication,
                                             geometry.identity.evaluation,
                                             geometry.identity.resources,
                                             (size_t)target,
                                             (size_t)stop,
                                             (size_t)stop};
            return true;
        }
    }
    return false;
}

/* Repeated typing at the caret keeps a caret when the typed space ends up
 * hanging at a soft line end: its exact-affinity stop is suppressed, and the
 * one stop at the same source position (the next line start) is relocated. */
static bool typed_space_relocation(void)
{
    test_allocator_state memory = {0};
    const char original[] = "\\paginate(s,width:2in,height:6in,margin:0in){Alpha beta gamma.}\n"
                            "\n";
    litryn_editor_session *s = NULL;
    CHECK(trusted_session(&memory, original, sizeof(original) - 1, &s));
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK && report.status == LITRYN_OK);
    litryn_live_edit_target target = {0};
    {
        litryn_live_snapshot snap;
        litryn_native_edit_view geometry;
        CHECK(litryn_editor_session_snapshot(s, &snap) == LITRYN_OK &&
              litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
        bool found = false;
        for (size_t i = 0; i < geometry.count * 2 && !found; ++i)
        {
            litryn_native_edit_stop stop;
            found = litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) ==
                        LITRYN_OK &&
                    stop.logical == 6 && !stop.after;
            if (found)
                target = (litryn_live_edit_target){snap.epoch,
                                                   snap.generation,
                                                   snap.revision,
                                                   snap.attempt,
                                                   snap.publication,
                                                   geometry.identity.evaluation,
                                                   geometry.identity.resources,
                                                   stop.target,
                                                   i,
                                                   i};
        }
        CHECK(found); /* Before "beta". */
    }
    size_t wrapped = 0;
    for (size_t i = 0; i < 48; ++i)
    {
        litryn_editor_command c = {.sequence = 2 + i,
                                   .revision = 1 + i,
                                   .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                   .target = target,
                                   .text = "ab ",
                                   .length = 3};
        litryn_editor_receipt r;
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
              r.update.committed);
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK && report.status == LITRYN_OK);
        CHECK(relocated_caret(s, &target));
        litryn_live_snapshot snap;
        litryn_native_edit_view geometry;
        litryn_native_edit_stop stop;
        CHECK(litryn_editor_session_snapshot(s, &snap) == LITRYN_OK &&
              litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK &&
              litryn_native_edit_stop_get(snap.interaction, geometry.identity, target.anchor,
                                          &stop) == LITRYN_OK);
        /* After a typed space the exact stop follows it; a hanging space has
         * none, so the caret is the stop before the next line's first cluster. */
        wrapped += !stop.after;
    }
    CHECK(wrapped > 0);
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    printf("typed space at a soft line end relocates the caret to the next line\n");
    return true;
}

/* The current facts equal composing the same bytes cold, with no earlier counts. A paragraph whose
 * lines are composed exactly (hyphenated, with desired spacing) holds more allocations at once
 * than the default bookkeeping counts. */
static bool equals_cold(litryn_editor_session *s, const litryn_live_report *warm_report)
{
    size_t length = 0;
    const unsigned char *source = litryn_editor_session_bytes(s, &length);
    static test_allocation tracking[16384];
    memset(tracking, 0, sizeof(tracking));
    test_allocator_state memory = {.tracking = tracking, .tracking_capacity = 16384};
    litryn_live_policy policy = session_policy();
    litryn_editor_session *cold = NULL;
    litryn_live_report report;
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 7, &policy,
                                       (const char *)source, length, &cold) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(cold, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK &&
          report.flow_speculation == 0);
    litryn_vector warm = {0}, expected = {0};
    CHECK(litryn_editor_session_facts(s, warm_report->revision, warm_report->publication,
                                      16 * 1024 * 1024, &warm) == LITRYN_OK);
    CHECK(litryn_editor_session_facts(cold, report.revision, report.publication, 16 * 1024 * 1024,
                                      &expected) == LITRYN_OK);
    if (!(warm.length == expected.length && !memcmp(warm.data, expected.data, expected.length)))
    {
        size_t d = 0;
        while (d < warm.length && d < expected.length &&
               ((unsigned char *)warm.data)[d] == ((unsigned char *)expected.data)[d])
            ++d;
        fprintf(stderr, "facts differ from cold: %zu vs %zu at %zu: %.*s\n", warm.length,
                expected.length, d, (int)length, (const char *)source);
    }
    CHECK(warm.length == expected.length && !memcmp(warm.data, expected.data, expected.length));
    litryn_vector_destroy(&warm);
    litryn_vector_destroy(&expected);
    litryn_editor_session_destroy(cold);
    return true;
}

/* Tab stops are part of what a kept paragraph keeps (LANGUAGE_12 §4): a Source edit to a stop's
 * leader alone, or to its position alone (the last by a hundredth of an inch), leaves the
 * paragraph's text as it was, yet its tab takes the new leader and stop, as composing the same
 * bytes cold does, with plans and display pages reused. */
static bool tab_leader_editing(void)
{
#define TL_HEAD \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt,objective:fit-first,align:start)\n" \
    "\\document(style: basic)\n" \
    "\\style(row,tab-stops:[(at:2.5in,align:end,leader:\".\")])\n" \
    "\\page(p,width:4in,height:3in,bleed:0in){\n" \
    "  \\frame(f,x:0.5in,y:0.5in,width:3in,height:2in,inset:0in,gutter:0in,columns:1)\n" \
    "}\n"
    static const char source[] =
        TL_HEAD "\\story(s,through:[f]){\\block(row){Boat hire\\tab 12.00\n\nMap\\tab 4.50}}\n";
    litryn_live_native_policy native = session_native;
    native.reuse_plans = true;
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.native = &native;
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1937, &policy, source,
                                       sizeof(source) - 1, &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, &report));

    /* The leader, then the stop's position, each replaced in place. */
    static const struct
    {
        const char *from, *to;
    } edits[] = {
        {"leader:\".\"", "leader:\"_ \""}, {"at:2.5in", "at:2in"}, {"at:2in", "at:2.01in"}};

    for (size_t i = 0; i < sizeof(edits) / sizeof(edits[0]); ++i)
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
    }
    CHECK(session_holds(session, "(at:2.01in,align:end,leader:\"_ \")"));
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
#undef TL_HEAD
    puts("PASS a Source edit to a tab stop's leader or position alone equals a cold compile");
    return true;
}

/* The edit target of the stop at logical position `at` on its `after` side, and its index. */
static bool stop_target(litryn_editor_session *session, size_t at, bool after,
                        litryn_live_edit_target *out)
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
            return true;
        }
    }
    CHECK(false);
    return false;
}

/* Backspace or Delete as the hosts send it (evaluated_preview.js deletionSelection): the caret's
 * adjacent stop, which must be the one on `to`'s `after` side, and the empty replacement of the
 * range between them. */
static bool delete_adjacent(litryn_editor_session *session, size_t at, bool after, bool forward,
                            size_t to, bool to_after, size_t sequence)
{
    litryn_live_edit_target caret;
    CHECK(stop_target(session, at, after, &caret));
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    litryn_native_edit_hit hit;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK &&
          litryn_native_edit_adjacent(snap.interaction, geometry.identity, caret.anchor, forward,
                                      &hit) == LITRYN_OK);
    CHECK(hit.outcome == LITRYN_NATIVE_EDIT_CARET && hit.stop.logical == to &&
          hit.stop.after == to_after);
    caret.focus = hit.stop.id;
    litryn_editor_command c = {.sequence = sequence,
                               .revision = litryn_editor_session_state(session).revision,
                               .kind = LITRYN_EDITOR_VISUAL_EDIT,
                               .target = caret,
                               .action = LITRYN_LIVE_EDIT_REPLACE_RANGE};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    return true;
}

/* As delete_adjacent, refused: the bytes are kept. */
static bool delete_adjacent_refused(litryn_editor_session *session, size_t at, bool after,
                                    bool forward, size_t to, bool to_after, size_t sequence)
{
    litryn_live_edit_target caret;
    CHECK(stop_target(session, at, after, &caret));
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    litryn_native_edit_hit hit;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK &&
          litryn_native_edit_adjacent(snap.interaction, geometry.identity, caret.anchor, forward,
                                      &hit) == LITRYN_OK);
    CHECK(hit.outcome == LITRYN_NATIVE_EDIT_CARET && hit.stop.logical == to &&
          hit.stop.after == to_after);
    caret.focus = hit.stop.id;
    litryn_editor_command c = {.sequence = sequence,
                               .revision = litryn_editor_session_state(session).revision,
                               .kind = LITRYN_EDITOR_VISUAL_EDIT,
                               .target = caret,
                               .action = LITRYN_LIVE_EDIT_REPLACE_RANGE};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
          !(receipt.status == LITRYN_OK && receipt.update.committed));
    return true;
}

/* An edit of the range between the stops at logical `from` and `to` (each on its `after` side), as
 * the hosts send it: `text` replacing it (empty: a selection's Delete or Backspace), or Enter.
 * Whether it committed; a refusal leaves the bytes exactly as they were. */
static bool range_edit(litryn_editor_session *session, size_t from, bool from_after, size_t to,
                       bool to_after, const char *text, bool enter, size_t sequence,
                       bool *committed)
{
    litryn_live_edit_target a, b;
    CHECK(stop_target(session, from, from_after, &a) && stop_target(session, to, to_after, &b));
    a.focus = b.anchor;
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
    char before[1024];
    CHECK(length < sizeof(before));
    memcpy(before, bytes, length);
    before[length] = 0;
    litryn_editor_command c = {.sequence = sequence,
                               .revision = litryn_editor_session_state(session).revision,
                               .kind = LITRYN_EDITOR_VISUAL_EDIT,
                               .target = a,
                               .action = enter ? LITRYN_LIVE_EDIT_PARAGRAPH_BREAK
                                               : LITRYN_LIVE_EDIT_REPLACE_RANGE,
                               .text = enter ? NULL : text,
                               .length = enter ? 0 : strlen(text)};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
    *committed = receipt.status == LITRYN_OK && receipt.update.committed;
    if (!*committed)
    {
        CHECK(bytes_are(session, before));
    }
    return true;
}

/* Whether an edit kept the authored structure outside what it changed: the bytes between the
 * two texts' common prefix and suffix open as many braces as they close, before and after (an
 * escaped brace is a letter). A result that closed a body early, or left a stray brace, fails. */
static bool braces_kept(const char *before, size_t before_length, const unsigned char *after,
                        size_t after_length)
{
    size_t prefix = 0, suffix = 0;
    while (prefix < before_length && prefix < after_length &&
           (unsigned char)before[prefix] == after[prefix])
        ++prefix;
    while (suffix < before_length - prefix && suffix < after_length - prefix &&
           (unsigned char)before[before_length - 1 - suffix] == after[after_length - 1 - suffix])
        ++suffix;
    /* Start the scan at a byte no backslash escapes. */
    while (prefix && before[prefix - 1] == '\\')
        --prefix;
    long balance[2] = {0, 0};
    for (size_t side = 0; side < 2; ++side)
    {
        const unsigned char *bytes = side ? after : (const unsigned char *)before;
        const size_t end = (side ? after_length : before_length) - suffix;
        for (size_t i = prefix; i < end; ++i)
        {
            if (bytes[i] == '\\')
                ++i;
            else if (bytes[i] == '{')
                ++balance[side];
            else if (bytes[i] == '}')
                --balance[side];
        }
    }
    if (balance[0] != balance[1])
        fprintf(stderr, "BRACES changed %ld -> %ld: [%.*s]\n", balance[0], balance[1],
                (int)after_length, (const char *)after);
    CHECK(balance[0] == balance[1]);
    return true;
}

/* Whether each structure written in `source` is still whole and parted from text by a blank line
 * or its owner's brace on both sides. */
static bool structure_kept(litryn_editor_session *session, const char *const *structure,
                           size_t count)
{
    size_t length = 0;
    const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
    char text[1024];
    CHECK(length < sizeof(text));
    memcpy(text, bytes, length);
    text[length] = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const char *at = strstr(text, structure[i]);
        if (!at)
            fprintf(stderr, "STRUCTURE %s lost: %s\n", structure[i], text);
        CHECK(at);
        const char *end = at + strlen(structure[i]);
        const bool before = at[-1] == '{' || (at - text >= 2 && !memcmp(at - 2, "\n\n", 2));
        const bool after = *end == '}' || !strncmp(end, "\n\n", 2);
        if (!before || !after)
            fprintf(stderr, "STRUCTURE %s joined: %s\n", structure[i], text);
        CHECK(before && after);
    }
    return true;
}

/* Random range edits over every stop of `session`'s text (1 to 3 clusters; with `mixed`, Delete,
 * typing over the range, Enter over it, or collapsed Backspace or Delete): each commits equal to
 * cold, its braces kept outside what it changed and every listed structure whole and parted, or
 * refuses with the bytes kept. */
static bool random_range_edits(litryn_editor_session *session, litryn_u64 seed, size_t steps,
                               bool mixed, const char *const *structure, size_t structures,
                               size_t *commits)
{
    litryn_live_report report;
    for (size_t step = 1; step <= steps; ++step)
    {
        litryn_live_snapshot snap;
        litryn_native_edit_view geometry;
        CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
              litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
        if (geometry.count < 2)
            break;
        seed = seed * 6364136223846793005u + 1442695040888963407u;
        /* Cell i's stops are 2i (before it) and 2i + 1 (after it): delete 1 to 3 clusters. */
        const size_t cell = (size_t)(seed >> 33) % geometry.count;
        const size_t span = 1 + (size_t)(seed >> 20) % 3;
        const size_t anchor = 2 * cell,
                     focus = 2 * (cell + span <= geometry.count ? cell + span : geometry.count) - 1;
        litryn_native_edit_stop a, b;
        if (anchor == focus ||
            litryn_native_edit_stop_get(snap.interaction, geometry.identity, anchor, &a) !=
                LITRYN_OK ||
            litryn_native_edit_stop_get(snap.interaction, geometry.identity, focus, &b) !=
                LITRYN_OK ||
            a.logical == b.logical)
            continue;
        /* Mixed: Delete, typing "Z" over the range, Enter over it, or Backspace or Delete at
         * its first stop alone. */
        const unsigned action = mixed ? (unsigned)(seed >> 45) % 5 : 0;
        const bool enter = action == 2, collapsed = action > 2;
        const char *typed = action == 1 ? "Z" : "";
        size_t length = 0;
        const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
        char before[1024];
        CHECK(length < sizeof(before));
        memcpy(before, bytes, length);
        before[length] = 0;
        litryn_editor_command c = {.sequence = step,
                                   .revision = litryn_editor_session_state(session).revision,
                                   .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                   .target = {.epoch = snap.epoch,
                                              .generation = snap.generation,
                                              .revision = snap.revision,
                                              .attempt = snap.attempt,
                                              .publication = snap.publication,
                                              .evaluation = geometry.identity.evaluation,
                                              .resources = geometry.identity.resources,
                                              .target = a.target,
                                              .anchor = anchor,
                                              .focus = collapsed ? anchor : focus},
                                   .action = action == 3   ? LITRYN_LIVE_EDIT_DELETE_BACKWARD
                                             : action == 4 ? LITRYN_LIVE_EDIT_DELETE_FORWARD
                                             : enter       ? LITRYN_LIVE_EDIT_PARAGRAPH_BREAK
                                                           : LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                   .text = enter || collapsed ? NULL : typed,
                                   .length = enter || collapsed ? 0 : strlen(typed)};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
        if (receipt.status == LITRYN_OK && receipt.update.committed)
        {
            ++*commits;
            size_t now = 0;
            const unsigned char *after = litryn_editor_session_bytes(session, &now);
            CHECK(braces_kept(before, length, after, now));
            CHECK(structure_kept(session, structure, structures));
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        }
        else
        {
            CHECK(bytes_are(session, before));
        }
    }
    return true;
}

/* Enter over a selection in a \block stays in its body: the block is the separator's container,
 * neither closed nor reopened, while a fixed scope inside it is closed and reopened round the new
 * paragraph break; in root text as before. Random Delete, typing and Enter over ranges, and
 * Backspace and Delete at a caret, in blocks and root text
 * each commit equal to cold with their braces kept (typing may change a heading's text), or
 * refuse with the bytes kept. */
static bool enter_over_selection_in_block(void)
{
#define ES_STYLE "\\style(b,leading:15pt)\n\\paginate(s){"

    static const struct
    {
        const char *source;
        size_t from, to; /* Logical: from's before side to to's after side. */
        const char *expected;
    } rows[] = {
        {ES_STYLE "\\block(b){ab cd\n\nef gh\n\nij}}\n", 1, 4,
         ES_STYLE "\\block(b){a\n\nd\n\nef gh\n\nij}}\n"},
        {ES_STYLE "\\block(b){x \\emph{ab cd} y}}\n", 3, 6,
         ES_STYLE "\\block(b){x \\emph{a}\n\n\\emph{d} y}}\n"},
        {ES_STYLE "ab cd}\n", 1, 4, ES_STYLE "a\n\nd}\n"},
    };

    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
    {
        case_line = (int)row;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1972, &policy,
                                           rows[row].source, strlen(rows[row].source),
                                           &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        bool committed;
        CHECK(range_edit(session, rows[row].from, false, rows[row].to, true, NULL, true, 1,
                         &committed) &&
              committed && bytes_are(session, rows[row].expected));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        litryn_editor_session_destroy(session);
    }
    static const char *const sources[] = {
        ES_STYLE "\\block(b){ab cd\n\nef \\emph{gh ij}\n\nkl mn}}\n",
        ES_STYLE "\\block(b){\\heading{Head}\n\nab cd\n\n\\list{\\item{one}}\n\nef gh}}\n",
        ES_STYLE "\\block(b){ab cd\n\n\\blankline{}\n\nef gh\n\nij}}\n",
        ES_STYLE "ab cd\n\nef \\emph{gh ij}\n\nkl}\n",
    };
    for (size_t k = 0; k < sizeof(sources) / sizeof(*sources); ++k)
    {
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1973, &policy, sources[k],
                                           strlen(sources[k]), &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        size_t commits = 0;
        CHECK(random_range_edits(session, 0xb10c + k, 40, true, NULL, 0, &commits));
        printf("Enter over a selection in a block: source %zu, %zu of 40 random edits "
               "committed\n",
               k, commits);
        CHECK(commits > 5);
        litryn_editor_session_destroy(session);
    }
    CHECK(!memory.live_count);
#undef ES_STYLE
    puts("PASS Enter over a selection in a block stays in its body");
    return true;
}

/* Collapsed Backspace or Delete at the caret's `nth` stop at logical `at` (its `after` side), as
 * the hosts send it at a paragraph edge with no same-Text neighbour. Whether it committed; a
 * refusal leaves the bytes exactly as they were. */
static bool caret_delete(litryn_editor_session *session, size_t at, bool after, size_t nth,
                         bool forward, size_t sequence, bool *committed)
{
    litryn_live_edit_target caret;
    {
        /* The nth stop there: a blank paragraph's marker and the next paragraph's start share
         * one logical place. */
        litryn_live_snapshot snap;
        litryn_native_edit_view geometry;
        CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
              litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
        bool found = false;
        for (size_t i = 0; i < geometry.count * 2 && !found; ++i)
        {
            litryn_native_edit_stop stop;
            if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) ==
                    LITRYN_OK &&
                stop.logical == at && stop.after == after && !nth--)
            {
                caret = (litryn_live_edit_target){.epoch = snap.epoch,
                                                  .generation = snap.generation,
                                                  .revision = snap.revision,
                                                  .attempt = snap.attempt,
                                                  .publication = snap.publication,
                                                  .evaluation = geometry.identity.evaluation,
                                                  .resources = geometry.identity.resources,
                                                  .target = stop.target,
                                                  .anchor = i,
                                                  .focus = i};
                found = true;
            }
        }
        CHECK(found);
    }
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
    char before[1024];
    CHECK(length < sizeof(before));
    memcpy(before, bytes, length);
    before[length] = 0;
    litryn_editor_command c = {.sequence = sequence,
                               .revision = litryn_editor_session_state(session).revision,
                               .kind = LITRYN_EDITOR_VISUAL_EDIT,
                               .target = caret,
                               .action = forward ? LITRYN_LIVE_EDIT_DELETE_FORWARD
                                                 : LITRYN_LIVE_EDIT_DELETE_BACKWARD};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
    *committed = receipt.status == LITRYN_OK && receipt.update.committed;
    if (!*committed)
    {
        CHECK(bytes_are(session, before));
    }
    return true;
}

/* Backspace at a block paragraph's start and Delete at its end join it to its neighbour across
 * their blank line, as in root text, or take away an empty paragraph's marker there; beside a
 * heading or a list they refuse with the bytes kept. Each commit equals a cold compile. */
static bool paragraph_join_in_block(void)
{
#define PJ "\\style(b,leading:15pt)\n\\paginate(s){"

    static const struct
    {
        const char *source;
        size_t at;
        bool after;
        size_t nth;
        bool forward;
        const char *expected; /* NULL: refused. */
    } rows[] = {
        {PJ "\\block(b){ab cd\n\nef gh}}\n", 5, false, 0, false, PJ "\\block(b){ab cdef gh}}\n"},
        {PJ "\\block(b){ab cd\n\nef gh}}\n", 5, true, 0, true, PJ "\\block(b){ab cdef gh}}\n"},
        {PJ "ab cd\n\nef gh}\n", 5, false, 0, false, PJ "ab cdef gh}\n"},
        {PJ "\\block(b){\\heading{Head}\n\nab cd\n\nef gh}}\n", 9, false, 0, false,
         PJ "\\block(b){\\heading{Head}\n\nab cdef gh}}\n"},
        {PJ "\\block(b){\\heading{Head}\n\nab cd\n\nef gh}}\n", 4, false, 0, false, NULL},
        {PJ "\\block(b){ab cd\n\n\\list{\\item{one}}\n\nef gh}}\n", 5, true, 0, true, NULL},
        /* An empty paragraph between: Backspace from the next one, Delete from the one before,
         * Backspace and Delete on the empty one itself. */
        {PJ "\\block(b){ab cd\n\n\\blankline{}\n\nef gh}}\n", 5, false, 1, false,
         PJ "\\block(b){ab cd\n\nef gh}}\n"},
        {PJ "\\block(b){ab cd\n\n\\blankline{}\n\nef gh}}\n", 5, true, 0, true,
         PJ "\\block(b){ab cd\n\nef gh}}\n"},
        {PJ "\\block(b){ab cd\n\n\\blankline{}\n\nef gh}}\n", 5, false, 0, false,
         PJ "\\block(b){ab cd\n\nef gh}}\n"},
        {PJ "\\block(b){ab cd\n\n\\blankline{}\n\nef gh}}\n", 5, false, 0, true,
         PJ "\\block(b){ab cd\n\nef gh}}\n"},
        /* Explicit spaces each side both stay. */
        {PJ "\\block(b){ab \\space{}\n\n\\space{}cd}}\n", 4, false, 0, false,
         PJ "\\block(b){ab \\space{}\\space{}cd}}\n"},
    };

    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
    {
        case_line = (int)row;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1974, &policy,
                                           rows[row].source, strlen(rows[row].source),
                                           &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        bool committed;
        CHECK(caret_delete(session, rows[row].at, rows[row].after, rows[row].nth, rows[row].forward,
                           1, &committed));
        if (committed != (rows[row].expected != NULL))
            fprintf(stderr, "paragraph join in a block: row %zu %s\n", row,
                    committed ? "committed" : "refused");
        CHECK(committed == (rows[row].expected != NULL));
        CHECK(bytes_are(session, rows[row].expected ? rows[row].expected : rows[row].source));
        if (committed)
        {
            size_t length = 0;
            const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
            CHECK(braces_kept(rows[row].source, strlen(rows[row].source), bytes, length));
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        }
        litryn_editor_session_destroy(session);
    }
    CHECK(!memory.live_count);
#undef PJ
    puts("PASS a block's paragraphs join across their blank line");
    return true;
}

/* Text in a heading, a list item, a caption and a table's cells takes Backspace, Delete and a
 * selection's Delete in place, in a block or in root text, each equal to a cold compile (random
 * edits too, with their braces kept). Deleting
 * their last text refuses (an empty item, heading or caption keeps no caret), except in a cell: a
 * written \cell(…){…} is emptied to `{}`, a bare cell's text written `\cell{}` (an empty bare
 * cell is a generated, read-only no-break space); a range across a `|` or out of an item still
 * refuses. */
static bool deletion_in_structure_text(void)
{
#define DT "\\style(b,leading:15pt)\n\\paginate(s){"
#define DTF(caption) \
    "\\style(b,leading:15pt)\n\\artwork(mark){\\rectangle(x:0in,y:0in,width:1in,height:0.5in)}\n" \
    "\\paginate(s){\\block(b){ab\n\n\\figure{\\group(width:1in,height:0.5in,alt:\"x\"){\\mark}\n" \
    "\\caption{" caption "}}\n\ncd}}\n"

    static const struct
    {
        const char *source;
        size_t from, to;      /* Logical: from's before side to to's after side. */
        const char *expected; /* NULL: refused. */
    } rows[] = {
        /* Heading text: "Head" 0-3. */
        {DT "\\heading{Head}\n\nab}\n", 1, 2, DT "\\heading{Had}\n\nab}\n"},
        {DT "\\block(b){\\heading{Head}\n\nab}}\n", 1, 3, DT "\\block(b){\\heading{Hd}\n\nab}}\n"},
        {DT "\\heading{H}\n\nab}\n", 0, 1, NULL},
        {DT "\\heading{Head}\n\nab}\n", 3, 4, DT "\\heading{Hea}\n\nab}\n"},
        {DT "\\block(b){\\heading{Head}\n\nab}}\n", 0, 1, DT "\\block(b){\\heading{ead}\n\nab}}\n"},
        /* List items: the marker takes three logical bytes, "ab cd" 3-7, "ef" 11-12. */
        {DT "\\list{\\item{ab cd}\\item{ef}}}\n", 4, 5, DT "\\list{\\item{a cd}\\item{ef}}}\n"},
        {DT "\\block(b){x\n\n\\list{\\item{ab cd}\\item{ef}}}}\n", 5, 6,
         DT "\\block(b){x\n\n\\list{\\item{a cd}\\item{ef}}}}\n"},
        {DT "\\list{\\item{ab cd}\\item{ef}}}\n", 11, 13, NULL},
        {DT "\\list{\\item{ab\n\ncd}}}\n", 4, 5, DT "\\list{\\item{a\n\ncd}}}\n"},
        {DT "\\list{\\item{ab cd}\\item{ef}}}\n", 6, 12, NULL},
        /* Table cells: "ab" 0-1, "cd" 2-3, the written cell's "e" 4, "f" 5. */
        {DT "\\table{\\row{ab | cd}\n\\row{\\cell{e} | f}}}\n", 0, 1,
         DT "\\table{\\row{b | cd}\n\\row{\\cell{e} | f}}}\n"},
        {DT "\\block(b){x\n\n\\table{\\row{ab | cd}\n\\row{\\cell{e} | f}}}}\n", 4, 5,
         DT "\\block(b){x\n\n\\table{\\row{ab | c}\n\\row{\\cell{e} | f}}}}\n"},
        {DT "\\table{\\row{ab | cd}\n\\row{\\cell{e} | f}}}\n", 4, 5,
         DT "\\table{\\row{ab | cd}\n\\row{\\cell{} | f}}}\n"},
        {DT "\\table{\\row{ab | cd}\n\\row{\\cell{e} | f}}}\n", 5, 6,
         DT "\\table{\\row{ab | cd}\n\\row{\\cell{e} | \\cell{}}}}\n"},
        {DT "\\table{\\row{ab | cd}\n\\row{\\cell{e} | f}}}\n", 1, 3, NULL},
        /* A caption's text: "ab" 0-1, the caption 12 on. */
        {DTF("cap tion"), 13, 14, DTF("cp tion")},
        {DTF("c"), 12, 13, NULL},
    };

    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
    {
        case_line = (int)row;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1975, &policy,
                                           rows[row].source, strlen(rows[row].source),
                                           &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        bool committed;
        CHECK(range_edit(session, rows[row].from, false, rows[row].to, true, "", false, 1,
                         &committed));
        if (committed != (rows[row].expected != NULL))
            fprintf(stderr, "deletion in structure text: row %zu %s\n", row,
                    committed ? "committed" : "refused");
        CHECK(committed == (rows[row].expected != NULL));
        CHECK(bytes_are(session, rows[row].expected ? rows[row].expected : rows[row].source));
        if (committed)
        {
            size_t length = 0;
            const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
            CHECK(braces_kept(rows[row].source, strlen(rows[row].source), bytes, length));
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        }
        litryn_editor_session_destroy(session);
    }
    /* Random edits over every stop of structure in a block: each equal to cold, braces kept. */
    static const char *const sources[] = {
        DTF("cap tion"),
        DT "\\block(b){\\heading{Head line}\n\nab cd\n\n\\list{\\item{one two}\\item{three}}\n\n"
           "\\table{\\row{kl mn | op}\n\\row{\\cell{qr st} | uv}}\n\nwx}}\n",
        DT "\\heading{Head line}\n\n\\list{\\item{one two}\\item{three}}\n\n"
           "\\table{\\row{kl mn | op}\n\\row{\\cell{qr st} | uv}}}\n",
    };
    for (size_t k = 0; k < sizeof(sources) / sizeof(*sources); ++k)
    {
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1976, &policy, sources[k],
                                           strlen(sources[k]), &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        size_t commits = 0;
        CHECK(random_range_edits(session, 0x7e57 + k, 60, true, NULL, 0, &commits));
        printf("deletion in structure text: source %zu, %zu of 60 random edits committed\n", k,
               commits);
        CHECK(commits > 5);
        litryn_editor_session_destroy(session);
    }
    CHECK(!memory.live_count);
#undef DT
#undef DTF
    puts("PASS deletion in heading, item and cell text");
    return true;
}

/* Anchored objects (LANGUAGE_12 §5): a sized group written in text, anchored above and aligned,
 * stands on its own lines and moves with its text. Typing before it, enough to push it onto the
 * next page and back, equals a cold compile each time; its line has no caret; Backspace at the
 * paragraph after it refuses (it is no text to join), and deletion in that paragraph works. */
static bool anchored_objects_follow_edits(void)
{
#define AO_HEAD \
    "\\style(b,leading:15pt)\n\\artwork(mark){\\rectangle(x:0in,y:0in,width:1in,height:1in)}\n" \
    "\\paginate(s,width:3in,height:3in,margin:0.25in){"
#define AO_TAIL \
    "\n\n\\group(width:1in,height:1in,alt:\"x\",anchor:above,align:center){\\mark}\n\nAfter " \
    "it.}\n"
    static const char source[] = AO_HEAD "Lead.\n\nOne.\n\nTwo.\n\nThree.\n\nFour." AO_TAIL;
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1977, &policy, source,
                                       sizeof(source) - 1, &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, &report));
    /* Lines typed at the start push the object over a page's end, and deleting them brings it
     * back: each state is cold's. */
    for (size_t k = 0; k < 6; ++k)
    {
        litryn_live_edit_target caret;
        CHECK(caret_at(session, 0, &caret));
        litryn_editor_command c = {.sequence = 1 + k,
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
    for (size_t k = 0; k < 6; ++k)
    {
        litryn_editor_command undo = {.sequence = 20 + k,
                                      .revision = litryn_editor_session_state(session).revision,
                                      .kind = LITRYN_EDITOR_UNDO};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
    }
    CHECK(bytes_are(session, source));
    /* "Lead." 0-4, "One." 5-8, "Two." 9-12, "Three." 13-18, "Four." 19-23, "After it." 24 on:
     * the object's line takes no logical byte and no stop. */
    bool committed;
    CHECK(caret_delete(session, 24, false, 0, false, 40, &committed) && !committed &&
          bytes_are(session, source));
    CHECK(range_edit(session, 25, false, 26, true, "", false, 41, &committed) && committed);
    CHECK(bytes_are(session, AO_HEAD "Lead.\n\nOne.\n\nTwo.\n\nThree.\n\nFour."
                                     "\n\n\\group(width:1in,height:1in,alt:\"x\",anchor:above,"
                                     "align:center){\\mark}\n\nAter it.}\n"));
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
#undef AO_HEAD
#undef AO_TAIL
    puts("PASS anchored objects follow their text, equal to cold; no caret on them");
    return true;
}

/* Facts of the session's current publication against a cold session of the same bytes holding
 * one supplied file. */
static bool equals_cold_with(litryn_editor_session *s, const litryn_live_report *warm_report,
                             const char *path, const char *bytes)
{
    size_t length = 0;
    const unsigned char *source = litryn_editor_session_bytes(s, &length);
    litryn_live_policy policy = session_policy();
    litryn_editor_session *cold = NULL;
    litryn_live_report report;
    CHECK(litryn_editor_session_create(litryn_allocator_system(), 7, &policy, (const char *)source,
                                       length, &cold) == LITRYN_OK);
    CHECK(litryn_editor_session_library_supply(cold, path, bytes, strlen(bytes)) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(cold, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    litryn_vector warm = {0}, expected = {0};
    CHECK(litryn_editor_session_facts(s, warm_report->revision, warm_report->publication,
                                      16 * 1024 * 1024, &warm) == LITRYN_OK);
    CHECK(litryn_editor_session_facts(cold, report.revision, report.publication, 16 * 1024 * 1024,
                                      &expected) == LITRYN_OK);
    const bool same =
        warm.length == expected.length && !memcmp(warm.data, expected.data, expected.length);
    if (!same)
    {
        fprintf(stderr, "facts differ from cold: %zu vs %zu\n", warm.length, expected.length);
    }
    litryn_vector_destroy(&warm);
    litryn_vector_destroy(&expected);
    litryn_editor_session_destroy(cold);
    CHECK(same);
    return true;
}

/* Natural sizes (LANGUAGE_12 §5) come from outside the text that holds them: an artwork's from
 * its declaration's bounds, an image's from its file. A Source edit of the artwork's geometry,
 * outside the story, and other bytes supplied under the image's path each recompose the objects
 * at their new sizes, equal to a cold session, as a session's default and with the worker's plan,
 * section and page reuse, verified. */
static bool natural_sizes_follow_their_sources(void)
{
    static const char source[] =
        "\\style(b,leading:15pt)\n\\artwork(mark){\\rectangle(width:1in,height:0.5in)}\n"
        "\\paginate(s,width:4in,height:4in,margin:0.25in){Lead \\group(alt:\"m\"){\\mark} on "
        "the line.\n\n\\group(alt:\"n\",anchor:above){\\mark}\n\nA picture "
        "\\image(\"images/pic.svg\",height:0.25in) in its line.\n\n\\image(\"images/pic.svg\","
        "anchor:above)\n\n\\figure(f){\\group(alt:\"p\"){\\image(\"images/pic.svg\")}}\n\nLast.}\n";
    static const char narrow[] =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"96\" height=\"48\">"
        "<rect width=\"96\" height=\"48\" fill=\"#204060\"/></svg>";
    static const char wide[] =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"240\" height=\"72\">"
        "<rect width=\"240\" height=\"72\" fill=\"#604020\"/></svg>";
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries_elsewhere = true;
    for (int mode = 0; mode < 2; ++mode)
    {
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        if (mode)
        {
            policy.native = &worker;
        }
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create(litryn_allocator_system(), 1981, &policy, source,
                                           sizeof(source) - 1, &session) == LITRYN_OK);
        CHECK(litryn_editor_session_library_supply(session, "images/pic.svg", narrow,
                                                   strlen(narrow)) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        CHECK(equals_cold_with(session, &report, "images/pic.svg", narrow));
        /* The artwork grows and shrinks: both groups showing it follow. */
        static const char *const steps[][2] = {
            {"width:1in,height:0.5in", "width:2.5in,height:1.5in"},
            {"width:2.5in,height:1.5in", "x:0.5in,width:0.25in,height:0.25in"},
            {"x:0.5in,width:0.25in,height:0.25in", "width:1in,height:0.5in"}};
        for (size_t k = 0; k < 3; ++k)
        {
            size_t length = 0;
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            const char *found = strstr(bytes, steps[k][0]);
            CHECK(found);
            const size_t at = (size_t)(found - bytes);
            const litryn_editor_source_change change = {at, at + strlen(steps[k][0]), steps[k][1],
                                                        strlen(steps[k][1])};
            litryn_editor_command edit = {.sequence = 10 + k,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                          .changes = &change,
                                          .count = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &edit, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
            CHECK(equals_cold_with(session, &report, "images/pic.svg", narrow));
        }
        /* Other bytes under the same path: every image showing it takes their size. */
        CHECK(litryn_editor_session_library_supply(session, "images/pic.svg", wide, strlen(wide)) ==
              LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        CHECK(equals_cold_with(session, &report, "images/pic.svg", wide));
        CHECK(litryn_editor_session_library_supply(session, "images/pic.svg", narrow,
                                                   strlen(narrow)) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        CHECK(equals_cold_with(session, &report, "images/pic.svg", narrow));
        litryn_editor_session_destroy(session);
    }
    puts("PASS natural sizes follow their artwork's declaration and their file, equal to cold");
    return true;
}

static bool picture_source_edit(litryn_editor_session *session, const char *from, const char *to,
                                size_t sequence, litryn_live_report *report);

/* Wrap options through object styles (LANGUAGE_12 §6): a rectangle's and an artwork use's named
 * style, a group's `for:` style; each Source edit of a style's wrap (its kind, a gap, a gap left
 * with no wrap, the object's own `wrap: none` over it, the style removed, the use's style removed
 * and restored) composes equal to cold, as the session's default and with the worker's plans,
 * sections and pages reused and verified. */
static bool styled_wraps_follow_their_styles(void)
{
    static const char source[] =
        "\\style(w,wrap:bounds)\n\\style(for:\\group,wrap:jump)\n"
        "\\artwork(post){\\rectangle(width:0.2in,height:0.6in,fill:black)}\n"
        "\\page(p,width:4in,height:4in){\\frame(a,x:0.5in,y:0.5in,width:3in,height:3in)\n"
        "\\rectangle(x:1in,y:1in,width:1in,height:0.5in,fill:black,style:w)\n"
        "\\group(x:1.5in,y:2.5in){\\rectangle(width:0.5in,height:0.25in,fill:black)}\n"
        "\\post(x:2.6in,y:1.7in,style:w)}\n"
        "\\story(s,through:[a]){Lorem ipsum dolor sit amet, consectetur adipiscing elit, sed do "
        "eiusmod tempor incididunt ut labore et dolore magna aliqua. Ut enim ad minim veniam, "
        "quis nostrud exercitation ullamco laboris nisi ut aliquip ex ea commodo consequat. Duis "
        "aute irure dolor in reprehenderit in voluptate velit esse cillum dolore.}\n";
    static const char *const steps[][2] = {
        {"style(w,wrap:bounds)", "style(w,wrap:bounds,wrap-gap:9pt,wrap-side:left)"},
        {"style(for:\\group,wrap:jump)", "style(for:\\group,wrap:bounds,wrap-gap:4pt)"},
        {"style(w,wrap:bounds,", "style(w,"},
        {"fill:black,style:w", "fill:black,wrap:none,style:w"},
        {"wrap-side:left)", "wrap-side:left,wrap:jump-column)"},
        {"fill:black,wrap:none,style:w", "fill:black"},
        {"style(for:\\group,wrap:bounds,wrap-gap:4pt)", "style(for:\\group,wrap:jump)"},
        {"post(x:2.6in,y:1.7in,style:w)", "post(x:2.6in,y:1.7in)"},
        {"post(x:2.6in,y:1.7in)", "post(x:2.6in,y:1.7in,style:w)"}};
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries_elsewhere = true;
    for (int mode = 0; mode < 2; ++mode)
    {
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        if (mode)
        {
            policy.native = &worker;
        }
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create(litryn_allocator_system(), 1983, &policy, source,
                                           sizeof(source) - 1, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        CHECK(equals_cold(session, &report));
        for (size_t k = 0; k < sizeof(steps) / sizeof(*steps); ++k)
        {
            if (!picture_source_edit(session, steps[k][0], steps[k][1], 10 + k, &report) ||
                !equals_cold(session, &report))
            {
                fprintf(stderr, "styled wrap step %zu, mode %d\n", k, mode);
                CHECK(false);
            }
        }

        CHECK(picture_source_edit(session, "wrap-gap:9pt,wrap-side:left,wrap:jump-column)",
                                  "wrap:bounds,wrap-gap:9pt,wrap-side:left)", 30, &report) &&
              equals_cold(session, &report));
        CHECK(picture_source_edit(session, "height:0.5in,fill:black)",
                                  "height:0.5in,fill:black,style:w)", 31, &report) &&
              equals_cold(session, &report));

        /* The inspector's wrap fields over the square's (node #2) styled wrap (bounds, 9pt, left):
         * each writes the square's own option first in its list, and None its own `wrap: none`,
         * in place of its own gap and side; Jump then replaces that value. */
        static const struct
        {
            unsigned field;
            const char *value, *expected;
        } fields[] = {
            {11, "4", "\\rectangle(wrap-gap: 4pt, x:1in"},
            {12, "largest", "\\rectangle(wrap-side: largest, wrap-gap: 4pt, x:1in"},
            {10, "none", "\\rectangle(wrap: none, x:1in"},
            {10, "jump", "\\rectangle(wrap: jump, x:1in"},
            {10, "none", "\\rectangle(x:1in"},
            {10, "none", "\\rectangle(wrap: none, x:1in"},
        };

        for (size_t k = 0; k < sizeof(fields) / sizeof(*fields); ++k)
        {
            litryn_editor_command c = {.sequence = 40 + k,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_GRAPHIC_LINE,
                                       .furniture_field = fields[k].field,
                                       .text = fields[k].value,
                                       .length = strlen(fields[k].value)};
            snprintf(c.style.bytes, sizeof(c.style.bytes), "%s", "#2");
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
            size_t length = 0;
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            if (receipt.status != LITRYN_OK || !receipt.update.committed ||
                !strstr(bytes, fields[k].expected) ||
                litryn_editor_session_prepare(session, &report) != LITRYN_OK ||
                report.phase != LITRYN_LIVE_READY || !equals_cold(session, &report))
            {
                fprintf(stderr, "styled wrap field %zu, mode %d (%d %d): %.*s\n", k, mode,
                        (int)receipt.status, (int)receipt.update.committed, (int)length, bytes);
                CHECK(false);
            }
        }
        litryn_editor_session_destroy(session);
    }
    puts("PASS wrap options through object styles follow their styles' edits, equal to cold, "
         "plain and with plan, section and page reuse verified");
    return true;
}

static bool pdf_equals_cold(litryn_editor_session *s, const litryn_live_report *warm_report,
                            const litryn_live_policy *policy);

/* One Source edit replacing the first `from` with `to`, prepared. */
static bool picture_source_edit(litryn_editor_session *session, const char *from, const char *to,
                                size_t sequence, litryn_live_report *report)
{
    size_t length = 0;
    const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
    const char *found = strstr(bytes, from);
    CHECK(found);
    const size_t at = (size_t)(found - bytes);
    const litryn_editor_source_change change = {at, at + strlen(from), to, strlen(to)};
    litryn_editor_command edit = {.sequence = sequence,
                                  .revision = litryn_editor_session_state(session).revision,
                                  .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                  .changes = &change,
                                  .count = 1};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &edit, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    CHECK(litryn_editor_session_prepare(session, report) == LITRYN_OK &&
          report->phase == LITRYN_LIVE_READY && report->status == LITRYN_OK);
    return true;
}

/* The same refusal as a cold session of the same bytes and file (none when `path` is NULL): its
 * phase, status and place. */
static bool refusal_equals_cold(litryn_editor_session *s, const litryn_live_report *warm,
                                const char *path, const char *bytes)
{
    size_t length = 0;
    const unsigned char *source = litryn_editor_session_bytes(s, &length);
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    litryn_editor_session *cold = NULL;
    litryn_live_report report;
    CHECK(litryn_editor_session_create(litryn_allocator_system(), 7, &policy, (const char *)source,
                                       length, &cold) == LITRYN_OK);
    CHECK(!path ||
          litryn_editor_session_library_supply(cold, path, bytes, strlen(bytes)) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(cold, &report) == LITRYN_OK);
    const bool same = report.phase == warm->phase && report.status == warm->status &&
                      report.native_has_origin == warm->native_has_origin &&
                      report.native_origin_start == warm->native_origin_start &&
                      report.native_origin_length == warm->native_origin_length;
    litryn_editor_session_destroy(cold);
    CHECK(same && (warm->phase != LITRYN_LIVE_READY || warm->status != LITRYN_OK));
    return true;
}

/* A figure's picture written directly (LANGUAGE_12 §8): a use of an artwork and a bare image follow
 * their artwork's geometry, edited in Source, and other bytes supplied under the image's path, each
 * equal to a cold session; an edit of a use's `alt` and of a caption's place (first, then last)
 * changes only the tags, and each PDF is byte-identical to a cold one; the artwork's declaration
 * removed or renamed refuses the use as an unknown command, located as a cold session locates it,
 * and declared again composes equal to cold; as a session's default and with the worker's plan,
 * section and page reuse, verified. */
static bool figure_pictures_follow_edits(void)
{
    static const char source[] =
        "\\style(b,leading:15pt)\n\\artwork(mark){\\rectangle(width:1in,height:0.5in)}\n"
        "\\paginate(s,width:4in,height:4in,margin:0.25in){Lead.\n\n"
        "\\figure(f){\\mark(alt:\"m\")\n\\caption{A mark.}}\n\n"
        "\\figure(g){\\caption{A picture.}\n\\image(\"images/pic.svg\",height:0.25in,alt:\"p\")}"
        "\n\nLast.}\n";
    static const char artwork[] =
        "\\style(b,leading:15pt)\n\\artwork(mark){\\rectangle(width:1in,height:0.5in)}\n"
        "\\paginate(s,width:4in,height:4in,margin:0.25in){Lead.\n\n"
        "\\figure(f){\\mark(alt:\"m\")\n\\caption{A mark.}}\n\nLast.}\n";
    static const char narrow[] =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"96\" height=\"48\">"
        "<rect width=\"96\" height=\"48\" fill=\"#204060\"/></svg>";
    static const char wide[] =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"240\" height=\"72\">"
        "<rect width=\"240\" height=\"72\" fill=\"#604020\"/></svg>";
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries_elsewhere = true;
    for (int mode = 0; mode < 2; ++mode)
    {
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        if (mode)
        {
            policy.native = &worker;
        }
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create(litryn_allocator_system(), 1983, &policy, source,
                                           sizeof(source) - 1, &session) == LITRYN_OK);
        CHECK(litryn_editor_session_library_supply(session, "images/pic.svg", narrow,
                                                   strlen(narrow)) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        CHECK(equals_cold_with(session, &report, "images/pic.svg", narrow));
        static const char *const steps[][2] = {
            {"width:1in,height:0.5in", "width:2.5in,height:1.5in"},
            {"width:2.5in,height:1.5in", "x:0.5in,width:0.25in,height:0.25in"},
            {"x:0.5in,width:0.25in,height:0.25in", "width:1in,height:0.5in"},
            {"height:0.25in,alt", "width:2in,alt"},
            {"\\mark(alt:\"m\")", "\\mark"}};
        for (size_t k = 0; k < sizeof(steps) / sizeof(steps[0]); ++k)
        {
            CHECK(picture_source_edit(session, steps[k][0], steps[k][1], 10 + k, &report));
            CHECK(equals_cold_with(session, &report, "images/pic.svg", narrow));
        }
        CHECK(litryn_editor_session_library_supply(session, "images/pic.svg", wide, strlen(wide)) ==
              LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        CHECK(equals_cold_with(session, &report, "images/pic.svg", wide));
        /* The artwork's declaration removed, renamed and restored: a use of no declared artwork is
         * an unknown command, refused as a cold session refuses it; declared again, it is the
         * figure's picture, equal to cold. */
        static const char *const declared[][2] = {
            {"\\artwork(mark){\\rectangle(width:1in,height:0.5in)}\n", ""},
            {"\\style(b,leading:15pt)\n",
             "\\style(b,leading:15pt)\n\\artwork(mark){\\rectangle(width:1in,height:0.5in)}\n"},
            {"\\artwork(mark)", "\\artwork(spot)"},
            {"\\artwork(spot)", "\\artwork(mark)"}};
        for (size_t k = 0; k < sizeof(declared) / sizeof(declared[0]); ++k)
        {
            size_t length = 0;
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            const char *found = strstr(bytes, declared[k][0]);
            CHECK(found);
            const size_t at = (size_t)(found - bytes);
            const litryn_editor_source_change change = {at, at + strlen(declared[k][0]),
                                                        declared[k][1], strlen(declared[k][1])};
            litryn_editor_command edit = {.sequence = 30 + k,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                          .changes = &change,
                                          .count = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &edit, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK);
            if (k % 2)
            {
                CHECK(report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
                CHECK(equals_cold_with(session, &report, "images/pic.svg", wide));
            }
            else
            {
                CHECK(refusal_equals_cold(session, &report, "images/pic.svg", wide));
            }
        }
        litryn_editor_session_destroy(session);

        /* Tags alone: the use's alt and its caption's place, each PDF equal to a cold one. */
        CHECK(litryn_editor_session_create(litryn_allocator_system(), 1985, &policy, artwork,
                                           sizeof(artwork) - 1, &session) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        CHECK(pdf_equals_cold(session, &report, &policy));
        static const char *const tags[][2] = {
            {"alt:\"m\"", "alt:\"A mark on the wall\""},
            {"\\mark(alt:\"A mark on the wall\")\n\\caption{A mark.}",
             "\\caption{A mark.}\n\\mark(alt:\"A mark on the wall\")"},
            {"(alt:\"A mark on the wall\")", ""}};
        for (size_t k = 0; k < sizeof(tags) / sizeof(tags[0]); ++k)
        {
            CHECK(picture_source_edit(session, tags[k][0], tags[k][1], 20 + k, &report));
            CHECK(pdf_equals_cold(session, &report, &policy));
        }
        litryn_editor_session_destroy(session);
    }
    puts("PASS figure pictures written directly follow their artwork, their file and their alt, "
         "equal to cold");
    return true;
}

/* Objects at their column's top or bottom (LANGUAGE_12 §5): paragraph breaks typed before one
 * push its anchor line onto the next page and back, the object going with it; a Source edit of its
 * anchor (above, top, bottom and back), of its caption and of its height each recompose equal to a
 * cold compile, and so does the complete search; a margin note moves with its anchor line and to
 * the other margin; as a session's default and with the worker's reuse, verified. */
static bool table_source_edit(litryn_editor_session *session, const char *from, const char *to,
                              size_t sequence, litryn_live_report *report);

static bool edge_objects_follow_edits(void)
{
#define EO_HEAD \
    "\\style(b,leading:15pt)\n\\artwork(mark){\\rectangle(x:0in,y:0in,width:1in,height:1in)}\n" \
    "\\paginate(s,width:3in,height:3in,margin:0.25in){"
#define EO_TAIL \
    "\n\n\\figure(anchor:top){\\group(width:1in,height:1in,alt:\"x\"){\\mark}\n\\caption{A " \
    "caption.}}\n\nAfter it.\n\n\\table{\\row(min-height:0.5in){\\cell(vertical-align:bottom){a} " \
    "| b}}\n\n\\group(width:1in,height:0.5in,alt:\"y\",anchor:bottom){\\mark}\n\n" \
    "\\group(width:0.08in,height:0.15in,alt:\"z\",anchor:outside){\\mark}\n\nLast.}\n"
    static const char source[] = EO_HEAD "Lead.\n\nOne.\n\nTwo." EO_TAIL;
    /* As a session's default, and as the editor worker runs it, plans, sections and pages reused,
     * each reuse checked against a cold layout. */
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries_elsewhere = true;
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
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1979, &policy, source,
                                           sizeof(source) - 1, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        CHECK(equals_cold(session, &report) && equals_reference(session, &report));
        for (size_t k = 0; k < 8; ++k)
        {
            litryn_live_edit_target caret;
            CHECK(caret_at(session, 0, &caret));
            litryn_editor_command c = {.sequence = 1 + k,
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
        for (size_t k = 0; k < 8; ++k)
        {
            litryn_editor_command undo = {.sequence = 20 + k,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_UNDO};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        }
        CHECK(bytes_are(session, source));
        /* Its anchor changed in Source: bottom, above, top again; the other's to top. */
        CHECK(
            table_source_edit(session, "figure(anchor:top)", "figure(anchor:bottom)", 40, &report));
        CHECK(table_source_edit(session, "figure(anchor:bottom)", "figure(anchor:above)", 41,
                                &report));
        CHECK(
            table_source_edit(session, "figure(anchor:above)", "figure(anchor:top)", 42, &report));
        CHECK(table_source_edit(session, "anchor:bottom){", "anchor:top){", 43, &report));
        CHECK(equals_reference(session, &report));
        CHECK(table_source_edit(session, "anchor:top){\\mark}\n\n\\group(width:0.08in",
                                "anchor:bottom){\\mark}\n\n\\group(width:0.08in", 44, &report));
        /* Its caption and its height. */
        CHECK(table_source_edit(session, "A caption.",
                                "A longer caption, of a line or two at least.", 45, &report));
        CHECK(table_source_edit(session, "height:0.5in,", "height:0.75in,", 46, &report));
        /* Typing after both objects, and in the table beside them. */
        CHECK(table_source_edit(session, "Last.", "Last of all.", 47, &report));
        CHECK(table_source_edit(session, "{a}", "{a longer cell}", 48, &report));
        /* The margin note to the other margin, above and back. */
        CHECK(table_source_edit(session, "anchor:outside", "anchor:inside", 52, &report));
        CHECK(table_source_edit(session, "anchor:inside", "anchor:above", 53, &report));
        CHECK(
            table_source_edit(session, "\"z\",anchor:above", "\"z\",anchor:outside", 54, &report));
        CHECK(equals_reference(session, &report));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
#undef EO_HEAD
#undef EO_TAIL
    puts("PASS objects at a column's top and bottom follow their anchor lines and edits, equal to "
         "cold and to the complete search");
    return true;
}

/* Spanning objects (LANGUAGE_12 §5): a figure with its caption and an anchored group across a
 * paginate's columns follow paragraph breaks typed before them and Source edits of their span
 * (all, two, removed) and align, each equal to a cold compile and to the complete search, as a
 * session's default and with the worker's reuse verified. */
static bool spanning_objects_follow_edits(void)
{
    static const char source[] =
        "\\style(b,leading:15pt)\n\\artwork(mark){\\rectangle(x:0in,y:0in,width:1in,height:1in)}\n"
        "\\paginate(s,width:4in,height:3in,margin:0.25in,columns:3,gutter:0.1in){Lead.\n\nOne "
        "two three four five six seven.\n\n\\figure(span:all,align:center){\\group(width:1in,"
        "height:0.5in,alt:\"x\"){\\mark}\n\\caption{A caption.}}\n\nAfter it, more words to "
        "fill the columns below the figure.\n\n\\group(width:0.5in,height:0.3in,alt:\"y\","
        "anchor:above,span:2){\\mark}\n\nLast.}\n";
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries_elsewhere = true;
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
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1983, &policy, source,
                                           sizeof(source) - 1, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        CHECK(equals_cold(session, &report) && equals_reference(session, &report));
        for (size_t k = 0; k < 6; ++k)
        {
            litryn_live_edit_target caret;
            CHECK(caret_at(session, 0, &caret));
            litryn_editor_command c = {.sequence = 1 + k,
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
        for (size_t k = 0; k < 6; ++k)
        {
            litryn_editor_command undo = {.sequence = 20 + k,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_UNDO};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        }
        CHECK(bytes_are(session, source));
        CHECK(table_source_edit(session, "span:all,align:center", "span:2,align:end", 40, &report));
        CHECK(table_source_edit(session, "span:2,align:end", "align:end", 41, &report));
        CHECK(table_source_edit(session, "anchor:above,span:2", "anchor:above,span:all", 42,
                                &report));
        CHECK(table_source_edit(session, "A caption.", "A longer caption across the columns.", 43,
                                &report));
        CHECK(equals_reference(session, &report));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS spanning objects follow their text and their span edits, equal to cold and to the "
         "complete search");
    return true;
}

/* A shape's command in the shape inspector (graphic-line `part`, value), committed and composed
 * equal to cold. */
static bool wrap_command(litryn_editor_session *session, unsigned part, const char *value,
                         size_t sequence, litryn_live_report *report)
{
    litryn_editor_command c = {.sequence = sequence,
                               .revision = litryn_editor_session_state(session).revision,
                               .kind = LITRYN_EDITOR_GRAPHIC_LINE,
                               .furniture_field = part,
                               .text = value,
                               .length = strlen(value)};
    snprintf(c.style.bytes, sizeof(c.style.bytes), "%s", "#1");
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    CHECK(litryn_editor_session_prepare(session, report) == LITRYN_OK &&
          report->status == LITRYN_OK && report->phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, report));
    return true;
}

/* Text wrap (LANGUAGE_12 §5): a rectangle on a page wraps the story in the frame beside it. Its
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
    worker.queries_elsewhere = true;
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
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1985, &policy, source,
                                           sizeof(source) - 1, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        CHECK(equals_cold(session, &report));
        /* From the shape inspector: a wrap around its box, then a gap. */
        CHECK(wrap_command(session, 10, "bounds", 1, &report));
        CHECK(wrap_command(session, 11, "6", 2, &report));
        size_t length = 0;
        const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(strstr(bytes, "\\rectangle(wrap: bounds, wrap-gap: 6pt, x:2in"));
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
        CHECK(wrap_command(session, 10, "jump", 22, &report));
        CHECK(table_source_edit(session, "\\frame(a,", "\\frame(a,wrap-ignore:true,", 23, &report));
        CHECK(table_source_edit(session, "wrap-ignore:true,", "", 24, &report));
        CHECK(wrap_command(session, 10, "bounds", 25, &report));
        CHECK(equals_reference(session, &report));
        /* Text on both sides (STATUS "Text wrap"): moved inside the column, its side set to both
         * from the inspector, paragraph breaks moving lines across its rows and undone, then its
         * side back to the default. */
        CHECK(table_source_edit(session, "x:0.5in,y:1.5in", "x:1.6in,y:1.5in", 30, &report));
        CHECK(wrap_command(session, 12, "both", 31, &report));
        bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(strstr(bytes, "wrap: bounds, wrap-side: both, wrap-gap: 6pt"));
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
                if (litryn_native_edit_point(snap.interaction, geometry.identity, text, 0,
                                             one * 3 / 4, 2 * one, &left) == LITRYN_OK &&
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
            CHECK(litryn_native_edit_point(snap.interaction, geometry.identity, text, 0,
                                           at.x + one / 16, at.top + (at.bottom - at.top) / 2,
                                           &h) == LITRYN_OK &&
                  h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.line == at.line);
        }
        for (size_t k = 0; k < 3; ++k)
        {
            litryn_live_edit_target caret;
            CHECK(caret_at(session, 0, &caret));
            litryn_editor_command c = {.sequence = 32 + k,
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
            litryn_editor_command undo = {.sequence = 35 + k,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_UNDO};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        }
        CHECK(table_source_edit(session, "x:1.6in,y:1.5in", "x:1.4in,y:1.5in", 38, &report));
        CHECK(wrap_command(session, 12, "largest", 39, &report));
        bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(!strstr(bytes, "wrap-side"));
        CHECK(table_source_edit(session, "x:1.4in,y:1.5in", "x:0.5in,y:1.5in", 40, &report));
        /* Removed with its gap. */
        CHECK(wrap_command(session, 10, "none", 41, &report));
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

/* W2 (STATUS "Text wrap"): a rectangle in a moved group and a line wrap the story; the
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
    worker.queries_elsewhere = true;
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
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1986, &policy, source,
                                           sizeof(source) - 1, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        /* The group's rectangle is node #2 (the group #1). */
        litryn_editor_command c = {.sequence = 1,
                                   .revision = litryn_editor_session_state(session).revision,
                                   .kind = LITRYN_EDITOR_GRAPHIC_LINE,
                                   .furniture_field = 10,
                                   .text = "bounds",
                                   .length = 6};
        snprintf(c.style.bytes, sizeof(c.style.bytes), "%s", "#2");
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        size_t length = 0;
        const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(strstr(bytes, "\\rectangle(wrap: bounds, x:1.5in"));
        CHECK(equals_reference(session, &report));
        CHECK(table_source_edit(session, "\\group(x:0.5in,y:0.25in)",
                                "\\group(x:0.25in,y:0.75in,rotation:10deg)", 2, &report));
        CHECK(table_source_edit(session, "to:(x:1in,y:0.4in),wrap:bounds",
                                "to:(x:1in,y:0.4in),wrap:bounds,wrap-gap:6pt", 3, &report));
        CHECK(equals_reference(session, &report));
        /* The group clips (LANGUAGE_12 §12): the rectangle wraps what shows of it, its box within
         * the clip's; the clip narrowed, then the rectangle's gap set from the inspector under it,
         * and a clip hiding it all. */
        CHECK(table_source_edit(session, "\\group(x:0.25in,y:0.75in,rotation:10deg)",
                                "\\group(x:0.25in,y:0.75in,rotation:10deg,clip:\\rectangle(x:1.5in,"
                                "y:0.75in,width:1in,height:0.8in))",
                                4, &report));
        CHECK(table_source_edit(session, "width:1in,height:0.8in))", "width:0.6in,height:0.8in))",
                                5, &report));
        litryn_editor_command gap = {.sequence = 6,
                                     .revision = litryn_editor_session_state(session).revision,
                                     .kind = LITRYN_EDITOR_GRAPHIC_LINE,
                                     .furniture_field = 11,
                                     .text = "9",
                                     .length = 1};
        snprintf(gap.style.bytes, sizeof(gap.style.bytes), "%s", "#2");
        CHECK(litryn_editor_session_execute(session, &gap, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(strstr(bytes, "wrap-gap: 9pt"));
        CHECK(equals_reference(session, &report));
        CHECK(table_source_edit(session, "clip:\\rectangle(x:1.5in,", "clip:\\rectangle(x:3.5in,",
                                7, &report));
        CHECK(equals_reference(session, &report));
        /* The group's own wrap (W2c) from its inspector: around what it shows (nothing, its clip
         * moved off), then its clip removed in Source so it shows its rectangle, its gap and side
         * set, the group moved, the wrap jumped, and removed with its gap and side. */
        litryn_publishing_object_id group = {"#1"};

        const struct
        {
            litryn_publishing_tree_field field;
            const char *name;
            litryn_u64 points; /* The gap, in points. */
            bool clear;
        } steps[] = {
            {LITRYN_PUBLISHING_TREE_FIELD_WRAP, "bounds", 0, false},
            {LITRYN_PUBLISHING_TREE_FIELD_WRAP_GAP, "", 9, false},
            {LITRYN_PUBLISHING_TREE_FIELD_WRAP_SIDE, "both", 0, false},
            {LITRYN_PUBLISHING_TREE_FIELD_WRAP, "jump", 0, false},
            {LITRYN_PUBLISHING_TREE_FIELD_WRAP, "none", 0, false},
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
            litryn_publishing_tree_request set = {.action = LITRYN_PUBLISHING_TREE_SET,
                                                  .ids = &group,
                                                  .count = 1,
                                                  .field = steps[k].field,
                                                  .clear = steps[k].clear};
            snprintf(set.name, sizeof(set.name), "%s", steps[k].name);
            /* In inches, reduced: 9pt is 1/8in. */
            set.width = (litryn_quantity_length){
                .absolute = {steps[k].points ? 1 : 0, steps[k].points ? 72 / steps[k].points : 1,
                             false},
                .em = {0, 1, false}};
            litryn_editor_command tree = {.sequence = sequence++,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_PAGE_TREE,
                                          .tree = &set};
            CHECK(litryn_editor_session_execute(session, &tree, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            bytes = (const char *)litryn_editor_session_bytes(session, &length);
            /* In the group's own options, before its body. */
            const char *options = strstr(bytes, "\\group(");
            const char *body = options ? strstr(options, "){") : NULL;
            CHECK(body);
            char own[256] = {0};
            memcpy(own, options, (size_t)(body - options) < 255 ? (size_t)(body - options) : 255);
            static const char *const written[] = {"wrap: bounds", "wrap-gap: 9pt",
                                                  "wrap-side: both", "wrap: jump", NULL};
            CHECK(written[k] ? strstr(own, written[k]) != NULL : !strstr(own, "wrap"));
            if (k == 2 || k == 4)
            {
                CHECK(equals_reference(session, &report));
            }
        }
        /* A use of an artwork (W2d): placed in Source, its wrap set from its inspector, moved and
         * given another width by its input in Source, its wrap removed. */
        CHECK(table_source_edit(session, "\\story(s,",
                                "\\artwork(tag,inputs:(w:0.5in)){\\rectangle(x:0in,y:0in,"
                                "width:w,height:0.6in)}\n\\story(s,",
                                sequence++, &report));
        CHECK(table_source_edit(session, "wrap:bounds,wrap-gap:6pt)\n}",
                                "wrap:bounds,wrap-gap:6pt)\n\\tag(x:1.5in,y:2.2in)\n}", sequence++,
                                &report));
        litryn_publishing_object_id use = {"#4"};
        for (size_t k = 0; k < 2; ++k)
        {
            litryn_publishing_tree_request set = {.action = LITRYN_PUBLISHING_TREE_SET,
                                                  .ids = &use,
                                                  .count = 1,
                                                  .field = LITRYN_PUBLISHING_TREE_FIELD_WRAP};
            snprintf(set.name, sizeof(set.name), "%s", k ? "none" : "bounds");
            litryn_editor_command tree = {.sequence = sequence++,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_PAGE_TREE,
                                          .tree = &set};
            CHECK(litryn_editor_session_execute(session, &tree, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            bytes = (const char *)litryn_editor_session_bytes(session, &length);
            CHECK(!k == !!strstr(bytes, "\\tag(wrap: bounds, x:1.5in"));
            if (!k)
            {
                CHECK(equals_reference(session, &report));
                CHECK(table_source_edit(session, "\\tag(wrap: bounds, x:1.5in,y:2.2in)",
                                        "\\tag(wrap: bounds, x:1.25in,y:2.2in,w:1in)", sequence++,
                                        &report));
                CHECK(equals_reference(session, &report));
            }
        }
        /* A drawn outline (W2c): declared and drawn in Source, its wrap set from the shape
         * inspector, around its outline's bounds. */
        CHECK(table_source_edit(session, "\\artwork(tag,",
                                "\\let(lens:\\ellipse(width:0.8in,height:0.5in))\n\\artwork(tag,",
                                sequence++, &report));
        CHECK(table_source_edit(session, "w:1in)\n}", "w:1in)\n\\lens(x:2in,y:2.6in)\n}",
                                sequence++, &report));
        litryn_editor_command drawn = {.sequence = sequence++,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_GRAPHIC_LINE,
                                       .furniture_field = 10,
                                       .text = "bounds",
                                       .length = 6};
        snprintf(drawn.style.bytes, sizeof(drawn.style.bytes), "%s", "#5");
        CHECK(litryn_editor_session_execute(session, &drawn, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(strstr(bytes, "\\lens(wrap: bounds, x:2in,y:2.6in)"));
        CHECK(equals_reference(session, &report));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS wraps from a group's rectangle and a line follow their edits, equal to cold and to "
         "the complete search");
    return true;
}

/* The first decoration of the session's current revision as `#N`: a decoration has no id. */
static bool decoration_node(litryn_editor_session *s, char key[LITRYN_PUBLISHING_ID_BYTES])
{
    litryn_publishing_report graph = {0};
    litryn_publishing_view view;
    CHECK(litryn_editor_session_publishing(s, litryn_editor_session_state(s).revision, &graph) ==
              LITRYN_OK &&
          graph.result && litryn_publishing_get(graph.result, &view) == LITRYN_OK);
    memset(key, 0, LITRYN_PUBLISHING_ID_BYTES);
    for (size_t i = 0; i < view.node_count && !key[0]; ++i)
    {
        if (view.nodes[i].kind == LITRYN_PUBLISHING_NODE_INSTANCE &&
            view.nodes[i].object < view.placement_count &&
            !view.placements[view.nodes[i].object].use)
        {
            snprintf(key, LITRYN_PUBLISHING_ID_BYTES, "#%zu", i);
        }
    }
    litryn_publishing_destroy(graph.result);
    return key[0] != 0;
}

/* One wrap field set on page-tree node `key` from Layers' Text wrap form, one Undo step, equal to
 * cold; the gap in points. */
static bool tree_wrap_command(litryn_editor_session *session, const char *key,
                              litryn_publishing_tree_field field, const char *name,
                              litryn_u64 points, size_t sequence, litryn_live_report *report)
{
    litryn_publishing_object_id id;
    snprintf(id.bytes, sizeof(id.bytes), "%s", key);
    litryn_publishing_tree_request set = {
        .action = LITRYN_PUBLISHING_TREE_SET, .ids = &id, .count = 1, .field = field};
    snprintf(set.name, sizeof(set.name), "%s", name);
    /* In inches, reduced. */
    litryn_u64 d = points ? 72 : 1, a = points, b = d;
    while (b)
    {
        const litryn_u64 t = a % b;
        a = b;
        b = t;
    }
    set.width = (litryn_quantity_length){.absolute = {points / (a ? a : 1), d / (a ? a : 1), false},
                                         .em = {0, 1, false}};
    litryn_editor_command tree = {.sequence = sequence,
                                  .revision = litryn_editor_session_state(session).revision,
                                  .kind = LITRYN_EDITOR_PAGE_TREE,
                                  .tree = &set};
    litryn_editor_receipt receipt;
    const litryn_result done = litryn_editor_session_execute(session, &tree, &receipt);
    if (done != LITRYN_OK || receipt.status != LITRYN_OK || !receipt.update.committed)
    {
        fprintf(stderr, "wrap %s on %s: %d, status %d, refusal %d\n", name, key, (int)done,
                (int)receipt.status, (int)receipt.tree_refusal);
        return false;
    }
    CHECK(litryn_editor_session_prepare(session, report) == LITRYN_OK &&
          report->status == LITRYN_OK && report->phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, report));
    return true;
}

/* Wraps inside artworks and on decorations (W2e, LANGUAGE_12 §12 "Wrap"): a paginate decorated on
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
    worker.queries_elsewhere = true;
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
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1987, &policy, source,
                                           sizeof(source) - 1, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        CHECK(equals_reference(session, &report));
        char key[LITRYN_PUBLISHING_ID_BYTES];
        CHECK(decoration_node(session, key));
        size_t sequence = 1;
        size_t length = 0;
        CHECK(tree_wrap_command(session, key, LITRYN_PUBLISHING_TREE_FIELD_WRAP, "bounds", 0,
                                sequence++, &report));
        const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(strstr(bytes, "rest:[\\bar(wrap: bounds)]"));
        CHECK(equals_reference(session, &report));
        CHECK(decoration_node(session, key));
        CHECK(tree_wrap_command(session, key, LITRYN_PUBLISHING_TREE_FIELD_WRAP_GAP, "", 9,
                                sequence++, &report));
        CHECK(decoration_node(session, key));
        CHECK(tree_wrap_command(session, key, LITRYN_PUBLISHING_TREE_FIELD_WRAP_SIDE, "right", 0,
                                sequence++, &report));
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
        CHECK(tree_wrap_command(session, key, LITRYN_PUBLISHING_TREE_FIELD_WRAP, "none", 0,
                                sequence++, &report));
        bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(!strstr(bytes, "\\bar(wrap") && !strstr(bytes, "wrap-gap: 9pt"));
        /* The artwork's own rectangle wraps the story where its use places it: the use moved, the
         * rectangle's wrap jumped, then a nested use of it in another artwork. */
        CHECK(table_source_edit(session, "\\tag(x:2in,y:1in)", "\\tag(x:1.8in,y:1.3in)", sequence++,
                                &report));
        CHECK(equals_reference(session, &report));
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
    snprintf(c.style.bytes, sizeof(c.style.bytes), "%s", frame);
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    CHECK(litryn_editor_session_prepare(session, report) == LITRYN_OK &&
          report->status == LITRYN_OK && report->phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, report));
    return true;
}

/* Shaped frames (LANGUAGE_12 §5; STATUS "Shaped frames"): a story threaded from a rectangle into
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
    worker.queries_elsewhere = true;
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
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1987, &policy, source,
                                           sizeof(source) - 1, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        size_t sequence = 1;
        CHECK(shape_command(session, "b", "ellipse", sequence++, &report));
        size_t length = 0;
        const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(
            strstr(bytes, "\\frame(b,x:0.5in,y:0.5in,shape: \\ellipse(width: 3in, height: 3in))"));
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
        CHECK(strstr(bytes, "\\frame(b,x:0.25in,y:0.75in,shape: lens)"));
        CHECK(equals_reference(session, &report));
        CHECK(shape_command(session, "b", "rectangle", sequence++, &report));
        bytes = (const char *)litryn_editor_session_bytes(session, &length);
        /* The lens's bounds reach its curve's extreme, 169/48in (89.4292mm), not its control point
         * at 4.25in: rounded up to a hundredth of a millimetre where it has no plain spelling. */
        CHECK(strstr(bytes, "\\frame(b,x:0.25in,y:0.75in,width: 89.43mm, height: 2.5in)"));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS shaped frames: the inspector's shape, typing into an ellipse's narrow top and the "
         "frame moved, equal to cold and the complete search");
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
    snprintf(c.style.bytes, sizeof(c.style.bytes), "%s", frame);
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    CHECK(litryn_editor_session_prepare(session, report) == LITRYN_OK &&
          report->status == LITRYN_OK && report->phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, report));
    return true;
}

/* A frame's vertical-align (STATUS "Frame alignment and growth"): a story threaded from one frame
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
    worker.queries_elsewhere = true;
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
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1995, &policy, source,
                                           sizeof(source) - 1, &session) == LITRYN_OK);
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
            snprintf(written, sizeof(written), "\\frame(b,vertical-align: %s, x:0.5in", aligns[a]);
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
        CHECK(!strstr(bytes, "vertical-align") && strstr(bytes, "\\frame(b, x:0.5in,y:0.5in,"));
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
        CHECK(strstr(bytes, "\\frame(b,vertical-align: justify, x:0.5in"));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS frame vertical-align: set from the inspector to bottom, center, justify and top, "
         "typing into the aligned frame, one Undo step, equal to cold and the complete search");
    return true;
}

/* Auto-size (`grow`, STATUS "Frame alignment and growth"): typing and paragraph breaks into a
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
    worker.queries_elsewhere = true;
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
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1996, &policy, source,
                                           strlen(source), &session) == LITRYN_OK);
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
        CHECK(strstr(bytes, "inset:0.1in){AInside the quay,\n\nbeside") &&
              strstr(bytes, "through:[b,c]){AInside the quay,\n\nbeside"));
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

/* Copies in the page tree (LANGUAGE_12 §4, §7, §9): a decoration detached, a master page applied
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
    worker.queries_elsewhere = true;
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
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1997, &policy, source,
                                           sizeof(source) - 1, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        size_t sequence = 1;
        litryn_publishing_object_id subject = {"m"};
        litryn_publishing_tree_request requests[4] = {
            {.action = LITRYN_PUBLISHING_TREE_DETACH, .target = "m", .name = "band"},
            {.action = LITRYN_PUBLISHING_TREE_PAGE_COPY,
             .ids = &subject,
             .count = 1,
             .target = "q"},
            {.action = LITRYN_PUBLISHING_TREE_MASK, .ids = &subject, .count = 1},
            {.action = LITRYN_PUBLISHING_TREE_MASK, .ids = &subject, .count = 1, .clear = true}};
        static const char *const written[] = {
            "\\page(m,width:4in,height:6in,decorations:[]){\n  \\rectangle(x:0in,y:0in,width:4in,",
            "through:[a,a-2]", "\\group(mask: band){", NULL};
        for (size_t k = 0; k < 4; ++k)
        {
            if (k == 2)
            {
                /* The shape the copy put first on q: node 6, after band's two and m's four. */
                snprintf(subject.bytes, sizeof(subject.bytes), "#%u", 6u);
                snprintf(requests[k].name, sizeof(requests[k].name), "band");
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

/* A frame's first-baseline (STATUS "Frame alignment and growth"): a story threaded from one frame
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
    worker.queries_elsewhere = true;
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
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1996, &policy, source,
                                           sizeof(source) - 1, &session) == LITRYN_OK);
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
            snprintf(spelled, sizeof(spelled), "\\frame(b,first-baseline: %s, x:0.5in", written[v]);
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
        CHECK(strstr(bytes, "\\frame(b,first-baseline: leading, x:0.5in"));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS frame first-baseline: set from the inspector to cap-height, x-height, 18pt, leading "
         "and ascent, typing into the frame's column tops, one Undo step, equal to cold and the "
         "complete search");
    return true;
}

/* A shaped frame in groups (S2, STATUS "Shaped frames"): turned and, inside that, scaled, a page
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
    worker.queries_elsewhere = true;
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
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1992, &policy, source,
                                           sizeof(source) - 1, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        size_t sequence = 1;
        CHECK(shape_command(session, "b", "ellipse", sequence++, &report));
        size_t length = 0;
        const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(
            strstr(bytes, "\\frame(b,x:0.5in,y:0.5in,shape: \\ellipse(width: 3in, height: 3in))"));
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
        CHECK(strstr(bytes, "\\frame(b,x:0.25in,y:0.75in,width: 3in, height: 3in)"));
        CHECK(equals_reference(session, &report));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS a shaped frame in a turned and scaled group beside a page's wrap: the inspector's "
         "shape, typing into its narrow top, the turn and the frame moved, equal to cold and the "
         "complete search");
    return true;
}

/* Shaped and path frames in artworks (S2, T2d): an artwork's ellipse frame used twice and its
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
    worker.queries_elsewhere = true;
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
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1993, &policy, source,
                                           sizeof(source) - 1, &session) == LITRYN_OK);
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

/* Outline wraps (W3, STATUS "Text wrap"): an ellipse with `wrap: outline` beside a threaded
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
    worker.queries_elsewhere = true;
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
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1994, &policy, source,
                                           sizeof(source) - 1, &session) == LITRYN_OK);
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

/* Text on a path (STATUS "Text on a path"): a story threaded from a rectangle through a frame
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
        "\\frame(b,x:0.5in,y:1.5in,width:3in,height:1in)\n"
        "\\frame(c,x:0.5in,y:3in,width:3in,height:0.8in)\n}\n"
        "\\story(s,through:[a,b,c]){" PT_PARAGRAPH "\n\n" PT_PARAGRAPH "}\n";
#undef PT_PARAGRAPH
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries_elsewhere = true;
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
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1987, &policy, source,
                                           sizeof(source) - 1, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        size_t sequence = 1;
        CHECK(shape_command(session, "b", "along:arc", sequence++, &report));
        size_t length = 0;
        const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(strstr(bytes, "\\frame(b,x:0.5in,y:1.5in,along: arc)"));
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
        /* Its side from the inspector: bottom written after its path, then top removing it. */
        for (int side = 0; side < 2; ++side)
        {
            litryn_editor_command c = {.sequence = sequence++,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_BOX_EDIT,
                                       .furniture_field = 13,
                                       .text = side ? "top" : "bottom",
                                       .length = side ? 3 : 6};
            snprintf(c.style.bytes, sizeof(c.style.bytes), "%s", "b");
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            bytes = (const char *)litryn_editor_session_bytes(session, &length);
            CHECK((strstr(bytes, "along: arc, path-side: bottom)") == NULL) == (side == 1));
        }
        /* Its alignment (T2b) and effect (T2c) from the inspector: written after its path,
         * replaced where written, and the default removing it, each one step; equal to cold with
         * the worker's reuse. */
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
            snprintf(c.style.bytes, sizeof(c.style.bytes), "%s", "b");
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            bytes = (const char *)litryn_editor_session_bytes(session, &length);
            char written[64];
            snprintf(written, sizeof(written), "along: arc, path-%s: %s)",
                     a < 4 ? "align" : "effect", aligns[a]);
            CHECK(a != 3 && a != 8
                      ? strstr(bytes, written) != NULL
                      : strstr(bytes, "path-") == NULL && strstr(bytes, "along: arc)"));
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
        /* Leaving its path with options written (T2e): Shape Rectangle writes its box and removes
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
            snprintf(c.style.bytes, sizeof(c.style.bytes), "%s", "b");
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
        }
        bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(
            strstr(bytes, "along: arc, path-effect: skew, path-align: center, path-side: bottom)"));
        static char optioned[4096];
        CHECK(length < sizeof(optioned));
        memcpy(optioned, bytes, length);
        const size_t optioned_length = length;
        CHECK(shape_command(session, "b", "rectangle", sequence++, &report));
        bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(strstr(bytes, "\\frame(b,x:0.5in,y:1.5in,width: 3in, height: 1in)") &&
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
        CHECK(strstr(bytes, "\\frame(b,x:0.25in,y:1.75in,width: 3in, height: 1in)"));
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
        CHECK(litryn_native_edit_point(snap.interaction, geometry.identity, cell.target, cell.page,
                                       inside[0], inside[1], &hit) == LITRYN_OK);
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
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1989, &policy, bytes, length,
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

/* A caret on a path (STATUS "Text on a path"): the stops of a line along an arc stand at their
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
    worker.queries_elsewhere = true;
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
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1988, &policy, source,
                                           sizeof(source) - 1, &session) == LITRYN_OK);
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
            CHECK(litryn_native_edit_point(snap.interaction, geometry.identity, cell.target,
                                           cell.page, centre[0], centre[1], &hit) == LITRYN_OK &&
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
        /* Its side flipped from the inspector, its alignment set to the ascender line and back
         * (T2b), and each effect (T2c): every turned stop stands where a cold layout puts it, and
         * under skew and gravity its caret ends are its unturned ends through its bend, a point
         * inside a cell of some area landing on its line. */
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
            snprintf(c.style.bytes, sizeof(c.style.bytes), "%s", "b");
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

/* Text on a path in a turned group (T2d, STATUS "Text on a path"): its line is laid out in its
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
    worker.queries_elsewhere = true;
    /* The same frame on the page: its bends. */
    litryn_native_edit_bend expected[64];
    size_t expected_count = 0;
    {
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1990, &policy, plain,
                                           sizeof(plain) - 1, &session) == LITRYN_OK);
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
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1991, &policy, source,
                                           sizeof(source) - 1, &session) == LITRYN_OK);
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
        snprintf(c.style.bytes, sizeof(c.style.bytes), "%s", "b");
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report) &&
              bends_equal_cold(session));
        size_t length = 0;
        CHECK(strstr((const char *)litryn_editor_session_bytes(session, &length),
                     "along: arc, path-effect: skew)"));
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

/* A wrap on a later page of a threaded story (W1b): the paragraphs ahead of it are searched with
 * their window's states merged and those that may meet it in full; typing and paragraph breaks on
 * the first page move text across the wrap, the shape moves on its page and its wrap changes, each
 * equal to cold, with and without the worker's reuse verified, and to the complete search. The
 * same with footnotes (W5): marks on the first pages and beside the wrap, moved across the page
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
                           "}\n"};
#undef WW_PAGES
#undef WW_PAGE
#undef WW_PARAGRAPH
#undef WW_NOTED
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries_elsewhere = true;
    for (int run = 0; run < 4; ++run)
    {
        const int mode = run % 2;
        const char *const source = sources[run / 2];
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        if (mode)
        {
            policy.native = &worker;
        }
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1986, &policy, source,
                                           strlen(source), &session) == LITRYN_OK);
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

/* A broken formula's cells in an interaction, the session's own index or the one the preview
 * imports (LANGUAGE "Maths"): its own cell, and a continuation on each earlier line it stands on
 * with its logical range and no stop of its own; a point on a continuation's left or right eighth
 * lands at the formula's start or end, a stop of its own cell; the range from its start to its end
 * returns its own cell and every continuation. *continued counts the continuations. */
static bool continuations_answer(const litryn_native_edit *v, size_t start, size_t length,
                                 size_t *continued)
{
    litryn_native_edit_view geometry;
    CHECK(litryn_native_edit_get(v, &geometry) == LITRYN_OK);
    size_t own = SIZE_MAX, count = 0;
    litryn_native_edit_cell mine = {0};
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
    }
    CHECK(own != SIZE_MAX);
    for (size_t i = 0; i < geometry.count; ++i)
    {
        litryn_native_edit_cell cell;
        litryn_native_edit_stop none;
        CHECK(litryn_native_edit_read_cell(v, i, &cell) == LITRYN_OK);
        if (!cell.continuation)
        {
            continue;
        }
        CHECK(cell.start == start && cell.length == length && cell.line < mine.line &&
              litryn_native_edit_stop_get(v, geometry.identity, 2 * i, &none) != LITRYN_OK &&
              litryn_native_edit_stop_get(v, geometry.identity, 2 * i + 1, &none) != LITRYN_OK);
        ++count;
        for (unsigned side = 0; side < 2; ++side)
        {
            litryn_native_edit_hit hit;
            const litryn_i64 x = side ? cell.right - (cell.right - cell.left) / 8
                                      : cell.left + (cell.right - cell.left) / 8;
            CHECK(litryn_native_edit_point(v, geometry.identity, cell.target, cell.page, x,
                                           (cell.top + cell.bottom) / 2, &hit) == LITRYN_OK &&
                  hit.outcome == LITRYN_NATIVE_EDIT_CARET && hit.stop.id / 2 == own &&
                  hit.stop.logical == (side ? start + length : start));
        }
    }
    size_t ids[16], scratch[16], n = 0, work = 0;
    CHECK(litryn_native_edit_range(v, geometry.identity, 2 * own, 2 * own + 1,
                                   (litryn_inspection_scratch){scratch, 16}, ids, 16, &n,
                                   &work) == LITRYN_OK &&
          n == 1 + count);
    for (size_t k = 0; k < n; ++k)
    {
        litryn_native_edit_cell cell;
        CHECK(litryn_native_edit_read_cell(v, ids[k], &cell) == LITRYN_OK);
        CHECK(cell.start == start && (ids[k] == own || cell.continuation));
    }
    *continued = count;
    return true;
}

/* An object at its column's top beside a wrap (W5b): it moves only the lines written before it,
 * none of which the wrap lower in the column meets; words typed at the story's start move them
 * and the object's anchor line on, each equal to cold with and without the worker's reuse
 * verified and to the complete search; the anchor set to bottom would move the lines beside the
 * wrap up and is refused, the source kept, until Undo. */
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
    worker.queries_elsewhere = true;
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
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1987, &policy, source,
                                           sizeof(source) - 1, &session) == LITRYN_OK);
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
        /* At the bottom the lines written after it, beside the wrap, would move up: refused. */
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
              report.phase != LITRYN_LIVE_READY);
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
        "equal to cold and the complete search; at the bottom, beside the wrap, refused");
    return true;
}

/* An inline object (LANGUAGE_12 §5) is one cell of its line: its stops are its construct's two
 * ends. Backspace after it, Delete before it, a collapsed Backspace or Delete from the neighbouring
 * text and a selection holding it each remove its whole command in one Undo step (with one of the
 * spaces around it, so no two collapse), equal to a cold compile; typing at its stops goes into
 * the text beside it; text elsewhere in its paragraph is deleted as before; an object alone in its
 * paragraph is refused with the bytes kept; random edits commit equal to cold with their braces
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
    CHECK(
        read_fixture(LITRYN_TEST_ROOT "/tests/fonts/stix-two-math/STIXTwoMath-Regular.otf", &stix));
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
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1993 + reuse, &policy,
                                           source, sizeof(source) - 1, &session) == LITRYN_OK);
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
            const litryn_inspection_limits limits = {200000, 32000000, 1000,  1000000,
                                                     1000,   10000,    false, false};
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
        CHECK(bytes_are(session, BM_HEAD "Lead tail.}\n"));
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
            CHECK(bytes_are(session, BM_HEAD "Lead tail.}\n"));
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
         * stop stands on the line it ends on, where its one cell is (STATUS "Maths": the stop
         * before it is drawn at that line's start), so Left from its end lands there and a
         * further Left goes on into the text before it. */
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
                  hit.stop.line == end_line);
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
        /* Typing at its start stop, the one on the line it ends on, writes before it. */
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
        native.queries_elsewhere = true;
        litryn_live_policy policy = session_policy();
        policy.native = &native;
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1995, &policy, source,
                                           sizeof(source) - 1, &session) == LITRYN_OK);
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
            const litryn_inspection_limits limits = {200000, 32000000, 1000,  1000000,
                                                     1000,   10000,    false, false};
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
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1995, &policy, one_line,
                                           sizeof(one_line) - 1, &session) == LITRYN_OK);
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
            CHECK(committed && bytes_are(session, BM_HEAD "Lead tail.}\n"));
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
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1996, &policy, path,
                                           sizeof(path) - 1, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        litryn_live_snapshot snap;
        CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction);
        test_allocator_state packed = {0};
        const litryn_allocator a = test_allocator_make(&packed);
        const litryn_inspection_limits limits = {200000, 32000000, 1000,  1000000,
                                                 1000,   10000,    false, false};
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
 * STATUS, M2e): under both composers, justified and not, plain and as the editor's worker runs, it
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
        "\\frame(a,x:0.5in,y:0.5in,width:3in,height:0.9in,columns:2,gutter:0.2in)\n}\n",
        /* From a frame one line high into the next page's. */
        "\\page(p,width:4in,height:4in){\n\\frame(a,x:0.5in,y:0.5in,width:3in,height:0.35in)\n}\n"
        "\\page(q,width:4in,height:4in){\n\\frame(b,x:0.5in,y:0.5in,width:3in,height:3in)\n}\n"};
    litryn_vector stix;
    CHECK(
        read_fixture(LITRYN_TEST_ROOT "/tests/fonts/stix-two-math/STIXTwoMath-Regular.otf", &stix));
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
            native.queries_elsewhere = true;
        }
        litryn_live_policy policy = session_policy();
        policy.native = &native;
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 2193 + run, &policy,
                                           source, strlen(source), &session) == LITRYN_OK);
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
            CHECK(native.queries_elsewhere ||
                  (continuations_answer(snap.interaction, own.start, own.length, &answered) &&
                   answered == parts));
            test_allocator_state packed = {0};
            const litryn_allocator a = test_allocator_make(&packed);
            const litryn_inspection_limits limits = {200000, 32000000, 1000,  1000000,
                                                     1000,   10000,    false, false};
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

/* Inline maths' medium and thick spaces stretch and shrink in a justified line as TeX's do
 * (LANGUAGE "Maths"): under both composers, with plans reused and without, the session equals a
 * cold compose and the complete search, before and after Source edits that change the maths, its
 * spaces, the words before it, the measure and the alignment, and typing beside it. */
static bool justified_maths_editing(void)
{
#define JM_MATHS "\\((a + b + c + d + e)^2 = a^2 + b^2 + c^2 + d^2 + e^2 + 2ab + 2ac + 2ad\\)"
    litryn_vector stix;
    CHECK(
        read_fixture(LITRYN_TEST_ROOT "/tests/fonts/stix-two-math/STIXTwoMath-Regular.otf", &stix));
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
            native.queries_elsewhere = true;
        }
        litryn_live_policy policy = session_policy();
        policy.native = &native;
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 2093 + run, &policy,
                                           source, strlen(source), &session) == LITRYN_OK);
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

/* Inline maths (LANGUAGE_12 §12) in a session: the release's maths face joins the document's
 * faces, the maths is one object on the page whose stops are its construct's ends, deleting it
 * from beside it removes the whole `\( … \)`, text beside it edits as text, and Source edits
 * inside it recompose as a cold compile does, with plans reused and without. */
static bool maths_editing(void)
{
#define MA_HEAD "\\paginate(s,width:3in,height:3in,margin:0.25in){"
#define MA_MATHS "\\(\\frac{a}{b^2}\\)"
    static const char source[] = MA_HEAD "Lead " MA_MATHS " tail.}\n";
    litryn_vector stix;
    CHECK(
        read_fixture(LITRYN_TEST_ROOT "/tests/fonts/stix-two-math/STIXTwoMath-Regular.otf", &stix));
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
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1991 + reuse, &policy,
                                           source, sizeof(source) - 1, &session) == LITRYN_OK);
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
        /* "Lead " 0-4, the maths 5-7 (one U+FFFC), " tail." 8-13. */
        CHECK(delete_adjacent(session, 8, true, false, 5, false, sequence++));
        MA_SETTLED(MA_HEAD "Lead tail.}\n");
        MA_UNDO();
        CHECK(type_at(session, 8, 0, "Y", sequence++));
        MA_SETTLED(MA_HEAD "Lead " MA_MATHS "Y tail.}\n");
        MA_UNDO();
        bool committed = false;
        CHECK(range_edit(session, 9, false, 11, false, "", false, sequence++, &committed) &&
              committed);
        MA_SETTLED(MA_HEAD "Lead " MA_MATHS " il.}\n");
        MA_UNDO();
        /* Typing over a selection holding it is refused: maths is no text to replace. */
        CHECK(range_edit(session, 2, false, 10, false, "Z", false, sequence++, &committed) &&
              !committed);
        CHECK(bytes_are(session, source));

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

        /* `math-font` (LANGUAGE_12 §6): a style naming the release's face, equal to cold; Tinos,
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
            const size_t n = litryn_editor_session_problems(session, &report, problems, 8);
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
            const size_t n = litryn_editor_session_problems(session, &report, problems, 8);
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
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1997 + run, &policy, text,
                                           strlen(text), &session) == LITRYN_OK);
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
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1995, &policy, equation,
                                           sizeof(equation) - 1, &session) == LITRYN_OK);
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
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1996, &policy, mixed,
                                           sizeof(mixed) - 1, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        /* "Lead " 0-4, the maths 5-7, " more" 8-12. */
        CHECK(delete_adjacent(session, 8, true, false, 5, false, 1));
        CHECK(bytes_are(session, MA_HEAD "Lead more\n\\equation{a}\ntail.}\n"));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1997, &policy, mixed,
                                           sizeof(mixed) - 1, &session) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        CHECK(type_at(session, 8, 0, "y", 1));
        CHECK(bytes_are(session, MA_HEAD "Lead \\(x\\)y more\n\\equation{a}\ntail.}\n"));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
        static const char empty[] = MA_HEAD "Lead \\(\\) tail.}\n";
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1998, &policy, empty,
                                           sizeof(empty) - 1, &session) == LITRYN_OK);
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
                 MA_HEAD "\\contents(depth: 1)\n\n\\heading(h, level: 1){%s}\n\n"
                         "See \\ref(h, show: title).}\n",
                 heading[plain]);
        const size_t title = plain ? 11 : 12; /* "On pi discs", "On U+FFFC discs". */
        test_allocator_state memory = {0};
        litryn_live_native_policy native = session_native;
        litryn_live_policy policy = session_policy();
        policy.native = &native;
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 2010 + plain, &policy,
                                           text, strlen(text), &session) == LITRYN_OK);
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
            CHECK(!strstr(bytes, "\\ref(h") && strstr(bytes, "See .}"));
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

/* Inline objects beside a wrap (LANGUAGE_12 §5, §12): maths that breaks across lines and groups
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
    CHECK(
        read_fixture(LITRYN_TEST_ROOT "/tests/fonts/stix-two-math/STIXTwoMath-Regular.otf", &stix));
    const litryn_live_native_policy saved = session_native;
    session_native.math_font = (litryn_font_resource){.bytes = stix.data, .length = stix.length};
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries_elsewhere = true;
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
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1997, &policy, source,
                                           sizeof(source) - 1, &session) == LITRYN_OK);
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

/* An artwork's use written directly in text (LANGUAGE_12 §5) is one object in its line, as a
 * group holding it is: Backspace after it and Delete before it remove the whole `\\mark`; text
 * is typed beside it; Source edits of its artwork's geometry, of its `alt` and of its name, then
 * restored, each equal to cold (a removed declaration refused as a cold session refuses it);
 * random edits over its paragraph equal to cold or refused; as a session's default and with the
 * worker's plan, section and page reuse, verified. */
static bool artwork_use_editing(void)
{
#define AU_HEAD \
    "\\style(b,leading:15pt)\n\\artwork(mark){\\rectangle(x:0in,y:0in,width:0.25in,height:0.25in)" \
    "}\n\\paginate(s,width:3in,height:3in,margin:0.25in){"
    static const char source[] = AU_HEAD "Lead \\mark tail.}\n";
    static const char removed[] = AU_HEAD "Lead tail.}\n";
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries_elsewhere = true;
    for (int mode = 0; mode < 2; ++mode)
    {
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        if (mode)
        {
            policy.native = &worker;
        }
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create(litryn_allocator_system(), 1986, &policy, source,
                                           sizeof(source) - 1, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        size_t sequence = 1;
#define AU_SETTLED(expected) \
    do \
    { \
        CHECK(bytes_are(session, expected)); \
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK); \
        CHECK(report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK); \
        CHECK(equals_cold(session, &report)); \
    } while (0)
#define AU_UNDO() \
    do \
    { \
        litryn_editor_command undo = {.sequence = sequence++, \
                                      .revision = litryn_editor_session_state(session).revision, \
                                      .kind = LITRYN_EDITOR_UNDO}; \
        litryn_editor_receipt done; \
        CHECK(litryn_editor_session_execute(session, &undo, &done) == LITRYN_OK && \
              done.status == LITRYN_OK); \
        AU_SETTLED(source); \
    } while (0)
        /* "Lead " 0-4, the use 5-7 (one U+FFFC), " tail." 8-13. */
        CHECK(delete_adjacent(session, 8, true, false, 5, false, sequence++));
        AU_SETTLED(removed);
        AU_UNDO();
        CHECK(delete_adjacent(session, 5, false, true, 8, true, sequence++));
        AU_SETTLED(removed);
        AU_UNDO();
        CHECK(type_at(session, 5, 0, "X", sequence++));
        AU_SETTLED(AU_HEAD "Lead X\\mark tail.}\n");
        AU_UNDO();
        CHECK(type_at(session, 8, 0, "Y", sequence++));
        AU_SETTLED(AU_HEAD "Lead \\mark{}Y tail.}\n");
        AU_UNDO();
        static const char *const steps[][2] = {
            {"width:0.25in,height:0.25in", "width:0.75in,height:0.5in"},
            {"\\mark tail", "\\mark(alt:\"A mark\") tail"},
            {"x:0in,y:0in,width:0.75in", "x:0.25in,y:0in,width:0.75in"},
            {"\\artwork(mark)", "\\artwork(spot)"},
            {"\\artwork(spot)", "\\artwork(mark)"}};
        for (size_t k = 0; k < sizeof(steps) / sizeof(steps[0]); ++k)
        {
            size_t length = 0;
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            const char *found = strstr(bytes, steps[k][0]);
            CHECK(found);
            const size_t at = (size_t)(found - bytes);
            const litryn_editor_source_change change = {at, at + strlen(steps[k][0]), steps[k][1],
                                                        strlen(steps[k][1])};
            litryn_editor_command edit = {.sequence = sequence++,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                          .changes = &change,
                                          .count = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &edit, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK);
            if (k == 3)
            {
                CHECK(refusal_equals_cold(session, &report, NULL, NULL));
            }
            else
            {
                CHECK(report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
                CHECK(equals_cold(session, &report));
            }
        }
        litryn_editor_session_destroy(session);
        /* Random edits over its paragraph: equal to cold with their braces kept, or refused. */
        size_t commits = 0;
        CHECK(litryn_editor_session_create(litryn_allocator_system(), 1987, &policy, source,
                                           sizeof(source) - 1, &session) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        CHECK(random_range_edits(session, 0x1b0d, 40, true, NULL, 0, &commits));
        CHECK(commits);
        litryn_editor_session_destroy(session);

        /* Strong, Emphasis and a named text style over a word and over the whole paragraph:
         * committed as with the use held in a group, equal to cold; a paragraph style, a
         * composition change and Enter: refused in a paragraph holding an inline object of either
         * form (pending), and committed in the same paragraph without one. */
        enum
        {
            ENTER,
            STRONG,
            EMPHASIS,
            NAMED,
            PARAGRAPH_STYLE,
            COMPOSITION
        };

        static const struct
        {
            size_t from, to;
            int kind;
            bool committed; /* As the group-held twin is. */
        } formed[] = {{0, 4, STRONG, true},
                      {0, 14, STRONG, true},
                      {0, 4, EMPHASIS, true},
                      {0, 14, EMPHASIS, true},
                      {0, 4, NAMED, true},
                      {0, 14, NAMED, true},
                      {0, 4, PARAGRAPH_STYLE, false},
                      {0, 14, PARAGRAPH_STYLE, false},
                      {0, 4, COMPOSITION, false},
                      {0, 14, COMPOSITION, false},
                      {2, 2, ENTER, false},
                      {10, 10, ENTER, false}};

        for (size_t k = 0; k < sizeof(formed) / sizeof(formed[0]); ++k)
        {
            bool committed[3];
            for (int held = 0; held < 3; ++held)
            {
                const char *text = held == 2 ? AU_HEAD "Lead XYZ tail.}\n"
                                   : held    ? AU_HEAD "Lead \\group{\\mark} tail.}\n"
                                             : source;
                CHECK(litryn_editor_session_create(litryn_allocator_system(), 1988, &policy, text,
                                                   strlen(text), &session) == LITRYN_OK);
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY);
                litryn_live_edit_target a, b;
                CHECK(stop_target(session, formed[k].from, false, &a));
                if (formed[k].to != formed[k].from)
                {
                    CHECK(stop_target(session, formed[k].to, true, &b));
                    a.focus = b.anchor;
                }
                litryn_editor_command c = {.sequence = 1,
                                           .revision =
                                               litryn_editor_session_state(session).revision,
                                           .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                           .target = a,
                                           .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK};
                if (formed[k].kind == STRONG || formed[k].kind == EMPHASIS)
                {
                    c.kind = LITRYN_EDITOR_SET_FORMAT;
                    c.format_visual = true;
                    c.wrapper = formed[k].kind == STRONG ? LITRYN_AUTHORED_WRAPPER_STRONG
                                                         : LITRYN_AUTHORED_WRAPPER_EMPHASIS;
                    c.wrapper_state = LITRYN_AUTHORED_EDIT_WRAPPER_ON;
                }
                else if (formed[k].kind == NAMED || formed[k].kind == PARAGRAPH_STYLE)
                {
                    c.kind = formed[k].kind == NAMED ? LITRYN_EDITOR_TEXT_STYLE
                                                     : LITRYN_EDITOR_PARAGRAPH_STYLE;
                    c.format_visual = true;
                    strcpy(c.style.bytes, "b");
                }
                else if (formed[k].kind == COMPOSITION)
                {
                    c.kind = LITRYN_EDITOR_PARAGRAPH_COMPOSITION;
                    c.format_visual = true;
                    c.composition_field = LITRYN_COMPOSITION_HYPHENATION;
                    c.composition_amount = 0;
                }
                litryn_editor_receipt receipt;
                CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
                committed[held] = receipt.status == LITRYN_OK && receipt.update.committed;
                if (committed[held])
                {
                    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                          report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
                }
                litryn_editor_session_destroy(session);
            }
            if (committed[0] != committed[1] || committed[1] != formed[k].committed ||
                !committed[2])
            {
                fprintf(stderr, "use in text, case %zu: written %d, group-held %d, none %d\n", k,
                        committed[0], committed[1], committed[2]);
                CHECK(false);
            }
        }
#undef AU_UNDO
#undef AU_SETTLED
    }
#undef AU_HEAD
    puts("PASS an artwork's use in text is one object in its line: removed whole, typed beside, "
         "following its artwork, its alt and its name, equal to cold");
    return true;
}

static bool inline_object_editing(void)
{
#define IO_HEAD \
    "\\style(b,leading:15pt)\n\\artwork(mark){\\rectangle(x:0in,y:0in,width:0.25in,height:0.25in)" \
    "}\n\\paginate(s,width:3in,height:3in,margin:0.25in){"
#define IO_OBJECT "\\group(width:0.25in,height:0.25in){\\mark}"
    static const char source[] = IO_HEAD "Lead " IO_OBJECT " tail.}\n";
    static const char removed[] = IO_HEAD "Lead tail.}\n";
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1981, &policy, source,
                                       sizeof(source) - 1, &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
    size_t sequence = 1;
#define IO_UNDO() \
    do \
    { \
        litryn_editor_command undo = {.sequence = sequence++, \
                                      .revision = litryn_editor_session_state(session).revision, \
                                      .kind = LITRYN_EDITOR_UNDO}; \
        litryn_editor_receipt done; \
        CHECK(litryn_editor_session_execute(session, &undo, &done) == LITRYN_OK && \
              done.status == LITRYN_OK); \
        CHECK(bytes_are(session, source)); \
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK); \
        CHECK(report.phase == LITRYN_LIVE_READY); \
        CHECK(equals_cold(session, &report)); \
    } while (0)
#define IO_SETTLED(expected) \
    do \
    { \
        CHECK(bytes_are(session, expected)); \
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK); \
        CHECK(report.phase == LITRYN_LIVE_READY); \
        CHECK(equals_cold(session, &report)); \
    } while (0)
    /* "Lead " 0-4, the object 5-7 (one U+FFFC), " tail." 8-13. Backspace after it and Delete
     * before it: its own stops, one range over the construct. */
    CHECK(delete_adjacent(session, 8, true, false, 5, false, sequence++));
    IO_SETTLED(removed);
    IO_UNDO();
    CHECK(delete_adjacent(session, 5, false, true, 8, true, sequence++));
    IO_SETTLED(removed);
    IO_UNDO();
    /* From the text's own stops beside it: a collapsed Backspace or Delete. */
    bool committed = false;
    CHECK(caret_delete(session, 8, false, 0, false, sequence++, &committed) && committed);
    IO_SETTLED(removed);
    IO_UNDO();
    CHECK(caret_delete(session, 5, true, 0, true, sequence++, &committed) && committed);
    IO_SETTLED(removed);
    IO_UNDO();
    /* A selection holding it, and text elsewhere in its paragraph. */
    CHECK(range_edit(session, 2, false, 10, false, "", false, sequence++, &committed) && committed);
    IO_SETTLED(IO_HEAD "Leail.}\n");
    IO_UNDO();
    CHECK(delete_adjacent(session, 14, true, false, 13, false, sequence++));
    IO_SETTLED(IO_HEAD "Lead " IO_OBJECT " tail}\n");
    IO_UNDO();
    CHECK(range_edit(session, 9, false, 11, false, "", false, sequence++, &committed) && committed);
    IO_SETTLED(IO_HEAD "Lead " IO_OBJECT " il.}\n");
    IO_UNDO();
    /* Arrows step over it: Right from before it to after it, Left back. */
    {
        litryn_live_edit_target from;
        CHECK(stop_target(session, 5, false, &from));
        litryn_live_snapshot snap;
        litryn_native_edit_view geometry;
        litryn_native_edit_hit hit;
        CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
              litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
        CHECK(litryn_native_edit_move(snap.interaction, geometry.identity, from.anchor,
                                      LITRYN_NATIVE_EDIT_RIGHT, 0, &hit) == LITRYN_OK &&
              hit.outcome == LITRYN_NATIVE_EDIT_CARET && hit.stop.logical == 8);
        CHECK(litryn_native_edit_move(snap.interaction, geometry.identity, hit.stop.id,
                                      LITRYN_NATIVE_EDIT_LEFT, 0, &hit) == LITRYN_OK &&
              hit.outcome == LITRYN_NATIVE_EDIT_CARET && hit.stop.logical == 5);
    }
    /* Copying a selection holding it is refused: it is no text (its U+FFFC would paste as a
     * character); text beside it copies. */
    {
        litryn_live_edit_target a, b;
        CHECK(stop_target(session, 2, false, &a) && stop_target(session, 10, false, &b));
        a.focus = b.anchor;
        size_t copied = 0;
        CHECK(litryn_editor_session_extract(session, a, NULL, 0, &copied) != LITRYN_OK);
        CHECK(stop_target(session, 9, false, &a) && stop_target(session, 11, false, &b));
        a.focus = b.anchor;
        CHECK(litryn_editor_session_extract(session, a, NULL, 0, &copied) == LITRYN_OK &&
              copied == 2);
    }
    /* Typing over a selection holding it is refused: the object is no text to replace. */
    CHECK(range_edit(session, 2, false, 10, false, "Z", false, sequence++, &committed) &&
          !committed);
    /* Typing at its stops and beside them goes into the neighbouring text. */
    CHECK(type_at(session, 5, 0, "X", sequence++));
    IO_SETTLED(IO_HEAD "Lead X" IO_OBJECT " tail.}\n");
    IO_UNDO();
    CHECK(type_at(session, 8, 0, "Y", sequence++));
    IO_SETTLED(IO_HEAD "Lead " IO_OBJECT "Y tail.}\n");
    IO_UNDO();
    {
        litryn_live_edit_target after;
        CHECK(stop_target(session, 8, true, &after));
        litryn_editor_command c = {.sequence = sequence++,
                                   .revision = litryn_editor_session_state(session).revision,
                                   .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                   .target = after,
                                   .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                   .text = "Z",
                                   .length = 1};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        IO_SETTLED(IO_HEAD "Lead " IO_OBJECT "Z tail.}\n");
        IO_UNDO();
    }
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    /* Random edits over the paragraph, in a session of their own (receipts count from one): equal
     * to cold with their braces kept, or refused. */
    size_t commits = 0;
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1983, &policy, source,
                                       sizeof(source) - 1, &session) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    CHECK(random_range_edits(session, 0x1b0c, 40, true, NULL, 0, &commits));
    printf("inline objects: %zu of 40 random edits committed\n", commits);
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    /* An object alone in its paragraph leaves that paragraph empty, a `\blankline{}`, as deleting
     * a whole paragraph's text does; alone in its story it stays (Source removes it). */
    static const char alone[] = IO_HEAD "Lead.\n\n" IO_OBJECT "\n\nTail.}\n";
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1982, &policy, alone,
                                       sizeof(alone) - 1, &session) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
    CHECK(delete_adjacent(session, 8, true, false, 5, false, sequence++));
    CHECK(bytes_are(session, IO_HEAD "Lead.\n\n\\blankline{}\n\nTail.}\n"));
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    static const char only[] = IO_HEAD IO_OBJECT "}\n";
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1984, &policy, only,
                                       sizeof(only) - 1, &session) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
    CHECK(delete_adjacent_refused(session, 3, true, false, 0, false, sequence++));
    CHECK(bytes_are(session, only));
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    /* With plans reused: Source edits to an object's width, height or picture alone, its text
     * unchanged, recompose its lines as a cold compile does; between two heights below the text's
     * its lines stay and its paint moves. */
    {
#define IS_HEAD \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt,objective:fit-first,align:justify)\n" \
    "\\document(style: basic)\n\\artwork(mark){\\rectangle(x:0in,y:0in,width:0.25in," \
    "height:0.25in)}\n\\artwork(dot){\\ellipse(x:0in,y:0in,width:0.2in,height:0.2in)}\n" \
    "\\page(p,width:3in,height:3in,bleed:0in){\n" \
    "  \\frame(f,x:0.5in,y:0.5in,width:2in,height:2in,inset:0in,gutter:0in,columns:1)\n" \
    "}\n\\story(s,through:[f]){The swatch "
        static const char sized[] = IS_HEAD "\\group(width:0.25in,height:0.25in){\\mark} stands in "
                                            "a justified line of words, and the next lines follow "
                                            "it to the end of the paragraph.}\n";
        litryn_live_native_policy native = session_native;
        native.reuse_plans = true;
        litryn_live_policy reused = session_policy();
        reused.native = &native;
        reused.editable = true;
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1985, &reused, sized,
                                           sizeof(sized) - 1, &session) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));

        static const struct
        {
            const char *from, *to;
        } edits[] = {{"width:0.25in,height:0.25in){", "width:0.75in,height:0.25in){"},
                     {"width:0.75in,height:0.25in){", "width:0.75in,height:0.5in){"},
                     {"{\\mark}", "{\\dot}"},
                     {"height:0.5in){", "height:0.1in){"},
                     {"height:0.1in){", "height:0.05in){"},
                     {"The swatch ", "The small swatch "}};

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
#undef IS_HEAD
    }
#undef IO_UNDO
#undef IO_SETTLED
#undef IO_HEAD
#undef IO_OBJECT
    puts("PASS inline objects: one cell, removed whole by Backspace, Delete or a selection; typed "
         "beside; Source edits to their size or picture; equal to cold");
    return true;
}

/* Deleting beside structure: in a \block body, the paragraphs beside a heading, a list
 * and a table take Backspace, Delete and a selection's Delete, each equal to a cold compile, the
 * structure an opaque neighbour the range never projects; a range into the heading, over the
 * list or into an item's or a cell's text refuses with the bytes kept; random deletions anywhere
 * either commit equal to cold or refuse unchanged. */
static bool deletion_beside_structure(void)
{
#define DS_HEAD "\\style(b,leading:15pt)\n\\paginate(s){\\block(b){\\heading{Head}\n\n"
#define DS_TAIL "\n\n\\list{\\item{one}}\n\nij\n\n\\table{\\row{kl | mn}}\n\nop}}\n"
#define DS_NESTED(before, after) \
    "\\style(b,leading:15pt)\n\\style(c,leading:18pt)\n\\paginate(s){\\block(b){" before \
    "\n\n\\block(c){ef}\n\n" after "}}\n"
#define DS_FIGURE(first) \
    "\\style(b,leading:15pt)\n\\artwork(mark){\\rectangle(x:0in,y:0in,width:1in,height:0.5in)}\n" \
    "\\paginate(s){\\block(b){" first "\n\n\\figure{\\group(width:1in,height:0.5in,alt:\"x\"){" \
    "\\mark}\n\\caption{cap}}\n\ncd\\endnote{n}\n\n\\endnotes}}\n"
    static const char source[] = DS_HEAD "ab cd\n\nef gh" DS_TAIL;

    /* Logical bytes: Head 0-3, "ab cd" 4-8, "ef gh" 9-13, the item's marker and "one" 14-19,
     * "ij" 20-21, the cells "kl" 22-23 and "mn" 24-25, "op" 26-27. */
    static const struct
    {
        size_t from;
        bool from_after;
        size_t to;
        bool to_after;
        const char *text;     /* NULL: Enter. */
        const char *expected; /* NULL: refused. */
    } rows[] = {
        /* Backspace in "ab cd", Delete at "ef gh"'s start, a selection's Delete. */
        {6, false, 5, true, "", DS_HEAD "a cd\n\nef gh" DS_TAIL},
        {9, false, 10, true, "", DS_HEAD "ab cd\n\nf gh" DS_TAIL},
        {5, false, 8, true, "", DS_HEAD "ad\n\nef gh" DS_TAIL},
        /* Before the separator; a word after a space at a paragraph's end keeps the space and
         * the blank line. */
        {8, false, 9, true, "", DS_HEAD "ab c\n\nef gh" DS_TAIL},
        {12, false, 14, true, "", DS_HEAD "ab cd\n\nef\\space{}" DS_TAIL},
        /* Between the list and the table; after the table. */
        {20, false, 21, true, "",
         DS_HEAD "ab cd\n\nef gh\n\n\\list{\\item{one}}\n\nj\n\n"
                 "\\table{\\row{kl | mn}}\n\nop}}\n"},
        {28, true, 27, false, "",
         DS_HEAD "ab cd\n\nef gh\n\n\\list{\\item{one}}\n\nij\n\n"
                 "\\table{\\row{kl | mn}}\n\no}}\n"},
        /* Typing over a selection; a space typed at a paragraph's end. */
        {5, false, 8, true, "Z", DS_HEAD "aZd\n\nef gh" DS_TAIL},
        {14, true, 14, true, " ", DS_HEAD "ab cd\n\nef gh\\space{}" DS_TAIL},
        /* A range across "ab cd" and "ef gh"'s blank line; a whole
         * paragraph beside the heading, between the list and the table, after it: one persistent
         * blank each. */
        {8, false, 10, true, "", DS_HEAD "ab cf gh" DS_TAIL},
        {4, false, 9, true, "", DS_HEAD "\\blankline{}\n\nef gh" DS_TAIL},
        {20, false, 22, true, "",
         DS_HEAD "ab cd\n\nef gh\n\n\\list{\\item{one}}\n\n\\blankline{}\n\n"
                 "\\table{\\row{kl | mn}}\n\nop}}\n"},
        {26, false, 28, true, "",
         DS_HEAD "ab cd\n\nef gh\n\n\\list{\\item{one}}\n\nij\n\n"
                 "\\table{\\row{kl | mn}}\n\n\\blankline{}}}\n"},
        /* Enter over a selection beside the heading (enter_beside_structure has the rest). */
        {5, false, 8, true, NULL, DS_HEAD "a\n\nd\n\nef gh" DS_TAIL},
        /* Refused, the bytes kept: Backspace at "ab cd"'s start reaches the heading; a range
         * whose two kept sides are spaces; from the heading's text; over the list. */
        {4, false, 4, true, "", NULL},
        {7, false, 11, true, "", NULL},
        {2, false, 6, true, "", NULL},
        {11, false, 21, true, "", NULL},
        /* In the item's and a cell's own text, in place. */
        {17, false, 18, true, "",
         DS_HEAD "ab cd\n\nef gh\n\n\\list{\\item{ne}}\n\nij\n\n"
                 "\\table{\\row{kl | mn}}\n\nop}}\n"},
        {22, false, 23, true, "",
         DS_HEAD "ab cd\n\nef gh\n\n\\list{\\item{one}}\n\nij\n\n"
                 "\\table{\\row{l | mn}}\n\nop}}\n"},
    };

    static const char *const structure[] = {"\\heading{Head}", "\\list{\\item{one}}",
                                            "\\table{\\row{kl | mn}}"};
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
    {
        case_line = (int)row;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1970, &policy, source,
                                           sizeof(source) - 1, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        bool committed;
        CHECK(range_edit(session, rows[row].from, rows[row].from_after, rows[row].to,
                         rows[row].to_after, rows[row].text, !rows[row].text, 1, &committed));
        if (committed != (rows[row].expected != NULL))
            fprintf(stderr, "deletion beside structure: row %zu %s\n", row,
                    committed ? "committed" : "refused");
        CHECK(committed == (rows[row].expected != NULL));
        CHECK(bytes_are(session, rows[row].expected ? rows[row].expected : source));
        if (committed)
        {
            size_t length = 0;
            const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
            CHECK(braces_kept(source, sizeof(source) - 1, bytes, length));
            /* Each structure whose own text the row leaves as it was. */
            const char *kept[3];
            size_t count = 0;
            for (size_t s = 0; s < 3; ++s)
                if (strstr(rows[row].expected, structure[s]))
                    kept[count++] = structure[s];
            CHECK(structure_kept(session, kept, count));
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        }
        litryn_editor_session_destroy(session);
    }

    /* With no heading in the block, and in root text: a whole paragraph among others;
     * the only paragraph beside a heading, deleted whole, leaves the block's persistent blank. */
    static const struct
    {
        const char *source;
        size_t from, to;
        const char *expected;
    } others[] = {
        {"\\style(b,leading:15pt)\n\\paginate(s){\\block(b){ab cd\n\nef gh\n\nij}}\n", 5, 10,
         "\\style(b,leading:15pt)\n\\paginate(s){\\block(b){ab cd\n\n\\blankline{}\n\nij}}\n"},
        {"\\style(b,leading:15pt)\n\\paginate(s){ab cd\n\nef gh\n\nij}\n", 5, 10,
         "\\style(b,leading:15pt)\n\\paginate(s){ab cd\n\n\\blankline{}\n\nij}\n"},
        {"\\style(b,leading:15pt)\n\\paginate(s){\\block(b){\\heading{H}\n\nab}}\n", 1, 3,
         "\\style(b,leading:15pt)\n\\paginate(s){\\block(b){\\heading{H}\n\n\\blankline{}}}\n"},
        /* Beside a nested block: before it, after it, a word after a space before it. */
        {DS_NESTED("ab cd", "gh ij"), 1, 2, DS_NESTED("a cd", "gh ij")},
        {DS_NESTED("ab cd", "gh ij"), 8, 9, DS_NESTED("ab cd", "g ij")},
        {DS_NESTED("ab cd", "gh ij"), 3, 5, DS_NESTED("ab\\space{}", "gh ij")},
        /* Beside a figure, a paragraph holding an endnote and the endnotes: Backspace in "ab". */
        {DS_FIGURE("ab"), 1, 2, DS_FIGURE("a")},
    };

    for (size_t k = 0; k < sizeof(others) / sizeof(*others); ++k)
    {
        case_line = 100 + (int)k;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1970, &policy,
                                           others[k].source, strlen(others[k].source),
                                           &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        bool committed;
        CHECK(range_edit(session, others[k].from, false, others[k].to, true, "", false, 1,
                         &committed));
        if (committed != (others[k].expected != NULL))
            fprintf(stderr, "deletion beside structure: other %zu %s\n", k,
                    committed ? "committed" : "refused");
        CHECK(committed == (others[k].expected != NULL));
        CHECK(bytes_are(session, others[k].expected ? others[k].expected : others[k].source));
        if (committed)
        {
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        }
        litryn_editor_session_destroy(session);
    }
    /* Random one- and few-cluster deletions over every stop, the item's and cells' text among
     * them: each commits equal to cold with its braces kept, or refuses with the bytes kept. */
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1971, &policy, source,
                                       sizeof(source) - 1, &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    size_t commits = 0;
    CHECK(random_range_edits(session, 0x5eed, 40, false, NULL, 0, &commits));
    printf("deletion beside structure: %zu of 40 random deletions committed\n", commits);
    CHECK(commits > 5);
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
#undef DS_HEAD
#undef DS_TAIL
#undef DS_FIGURE
#undef DS_NESTED
    puts("PASS deletion beside a heading, a list and a table in a block");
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

/* First and end indents (LANGUAGE_12 §4) through the editor: the Styles writers set each indent,
 * a first-line one negative too, compose, and undo exactly; a first indent more negative than the
 * start indent writes but is refused where the paragraph stands, and an end indent below zero
 * never writes. The caret's stops follow the indented first line and the hanging one, and typing
 * on the first line or a Source edit of an indent equals a cold compile, plans reused. */
static bool indent_editing(void)
{
    static const char flat[] = "\\style(body)\n"
                               "\\paginate(s){\\block(body){A paragraph of text.}}\n";
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1938, &policy, flat,
                                       sizeof(flat) - 1, &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK);

    static const struct
    {
        litryn_publishing_paragraph_field field;
        litryn_quantity_length value;
        const char *after;
        bool composes;
    } writes[] = {
        {LITRYN_PUBLISHING_START_INDENT,
         {{1, 2, false}, {0, 1, false}},
         "\\style(body,start-indent:0.5in)",
         true},
        {LITRYN_PUBLISHING_FIRST_INDENT,
         {{1, 6, true}, {0, 1, false}},
         "\\style(body,first-indent:-1in / 6,start-indent:0.5in)",
         true},
        {LITRYN_PUBLISHING_END_INDENT,
         {{1, 8, false}, {0, 1, false}},
         "\\style(body,end-indent:0.125in,first-indent:-1in / 6,",
         true},
        {LITRYN_PUBLISHING_FIRST_INDENT,
         {{1, 1, true}, {0, 1, false}},
         "\\style(body,end-indent:0.125in,first-indent:-1in,",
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
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK);
        CHECK(writes[i].composes ? report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY
                                 : report.phase != LITRYN_LIVE_READY);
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
    "\\style(basic,font-family:\"Tinos\",font-size:12pt,objective:fit-first,align:start)\n" \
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
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1938, &policy, source,
                                       sizeof(source) - 1, &session) == LITRYN_OK);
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

/* A drop cap's letters are ordinary text (LANGUAGE_12 §4): the caret stops before and after the
 * cap stand at its edges, typing before it makes the typed letter the cap, deleting the cap makes
 * the next letter the cap, and a Source edit to the cap's lines or to the leading that sizes it
 * recomposes, as does a paragraph written before it, which moves it; each result equals composing
 * the same bytes cold, with plans reused. */
static bool drop_cap_editing(void)
{
#define DC_HEAD(leading) \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt" leading \
    ",objective:fit-first,align:start)\n" \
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
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1938, &policy, source,
                                       sizeof(source) - 1, &session) == LITRYN_OK);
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
    "\\style(basic,font-family:\"Tinos\",font-size:12pt,objective:fit-first,align:start)\n" \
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
            CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1936, &policy, source,
                                               strlen(source), &session) == LITRYN_OK);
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
                    const litryn_inspection_limits limits = {200000, 32000000, 1000,  1000000,
                                                             1000,   10000,    false, false};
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

/* First-line styles with spans and tables (LANGUAGE_12 §4, §8): a spanning paragraph's first line
 * is chosen at its span's width, so it holds more than at a column's; a table cell's at the
 * cell's width. Each composes and equals a cold compile. */
static bool first_line_spans_and_cells(void)
{
#define FS_HEAD(open, columns) \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt,objective:fit-first,align:justify)\n" \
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
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1938, &policy, sources[i],
                                           lengths[i], &session) == LITRYN_OK);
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

/* First-line styles (LANGUAGE_12 §4) through the editor: Styles writes `first-line-style:` naming
 * a declared style, composes and undoes exactly; a style the first line cannot take (paragraph
 * properties alone) or no style at all is refused and never written. The caret's stops stand on
 * the styled glyphs (bold 14pt: wider than the same text unstyled, so line 1 ends sooner); typing
 * on the first line moves its break, and Source edits of the style and of what chooses the break
 * (the frame's width, a first indent, lanes) recompose with no stale break: each equals a cold
 * compile. */
static bool first_line_editing(void)
{
    static const char flat[] = "\\style(lead,caps:small)\n\\style(note,space-after:6pt)\n"
                               "\\style(body)\n"
                               "\\paginate(s){\\block(body){A paragraph of text.}}\n";
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1938, &policy, flat,
                                       sizeof(flat) - 1, &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK);

    static const struct
    {
        const char *name;
        bool inherit, written;
        const char *after;
    } writes[] = {{"lead", false, true, "\\style(body,first-line-style:lead)\n"},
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
        memcpy(c.style.bytes, writes[i].name, strlen(writes[i].name));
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
    "\\style(basic,font-family:\"Tinos\",font-size:12pt,objective:fit-first,align:justify)\n" \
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
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1938, &policy, plain,
                                       sizeof(plain) - 1, &unstyled) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(unstyled, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1938, &policy, styled,
                                       sizeof(styled) - 1, &session) == LITRYN_OK);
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
    "\\style(basic,font-family:\"Tinos\",font-size:12pt,objective:fit-first,align:start)\n" \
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
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1936, &policy, source,
                                       sizeof(source) - 1, &session) == LITRYN_OK);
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

/* Trying the last ready page counts is an exactness proof, never a guess: an edit that
 * keeps the count skips sizing. One that changes it is composed again at the counts the first
 * composition implies, kept only when that is exact (1 exact, 2 rejected and sized, 3 exact at
 * the implied counts), and every result equals composing the same bytes cold. */
static bool flow_counts_tried_first(void)
{
    litryn_live_native_policy native = session_native;
    native.reuse_plans = true;
    litryn_live_policy policy = session_policy();
    policy.native = &native;

    enum
    {
        CAP = 200000
    };

    static char source[CAP];
    size_t length = (size_t)snprintf(source, CAP, "\\paginate(s){");
    const size_t body = length;
    for (int i = 0; i < 70; ++i)
    {
        length += (size_t)snprintf(source + length, CAP - length,
                                   "Paragraph %d of the flow has enough words to wrap across "
                                   "several lines of the generated page body.\n\n",
                                   i);
    }
    length += (size_t)snprintf(source + length, CAP - length, "}\n");
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 8, &policy, source, length,
                                       &s) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.flow_speculation == 0);
    litryn_u64 revision = report.revision, sequence = 0;
    const size_t half = length / 2;
    static char headings[4096];
    /* Each heading on a physical line of its own, the first after the story's opening brace. */
    headings[0] = '\n';
    for (size_t at = 1, i = 0; i < 16; ++i)
    {
        at += (size_t)snprintf(headings + at, sizeof(headings) - at,
                               "\\heading(level: 1){Part %zu}\n\n", i);
    }

    const struct
    {
        size_t from, to;
        const char *text;
        unsigned speculation;
    } edits[] = {
        /* One letter: same pages. */
        {body, body, "Z", 1},
        /* Half the document: fewer pages, as many as the first composition used. */
        {body + 1, half, "", 3},
        /* The same page count again: exact from the shrunken counts. */
        {body + 1, body + 1, "Y", 1},
    };

    for (size_t e = 0; e < sizeof(edits) / sizeof(edits[0]); ++e)
    {
        const size_t text = strlen(edits[e].text);
        const litryn_editor_source_change change = {edits[e].from, edits[e].to, edits[e].text,
                                                    text};
        litryn_editor_command command = {.sequence = ++sequence,
                                         .revision = revision,
                                         .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                         .changes = &change,
                                         .count = 1};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        revision = receipt.update.revision;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        if (report.flow_speculation != edits[e].speculation)
        {
            fprintf(stderr, "flow counts edit=%zu speculation=%u\n", e, report.flow_speculation);
        }
        CHECK(report.flow_speculation == edits[e].speculation);
        CHECK(equals_cold(s, &report));
    }
    /* Undo restores the removed half: the overset first composition's lines at its rate of
     * lines per page imply the counts, exact and equal to cold. */
    for (int undo = 0; undo < 2; ++undo)
    {
        litryn_editor_command command = {
            .sequence = ++sequence, .revision = revision, .kind = LITRYN_EDITOR_UNDO};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        revision = receipt.update.revision;
    }
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.flow_speculation == 3);
    CHECK(equals_cold(s, &report));
    /* Sixteen headings ahead of the body: the composition at the last counts places no line, so
     * it implies no counts; it is discarded and the flow sized, equal to cold. */
    const litryn_editor_source_change change = {body, body, headings, strlen(headings)};
    litryn_editor_command command = {.sequence = ++sequence,
                                     .revision = revision,
                                     .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                     .changes = &change,
                                     .count = 1};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK &&
          report.flow_speculation == 2);
    CHECK(equals_cold(s, &report));
    litryn_editor_session_destroy(s);
    return true;
}

/* A source edit replacing `from` with `to`, committed and composed. */
static bool table_source_edit(litryn_editor_session *session, const char *from, const char *to,
                              size_t sequence, litryn_live_report *report)
{
    size_t length = 0;
    const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
    const char *found = strstr(bytes, from);
    CHECK(found);
    const size_t at = (size_t)(found - bytes);
    const litryn_editor_source_change change = {at, at + strlen(from), to, strlen(to)};
    litryn_editor_command edit = {.sequence = sequence,
                                  .revision = litryn_editor_session_state(session).revision,
                                  .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                  .changes = &change,
                                  .count = 1};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &edit, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    CHECK(litryn_editor_session_prepare(session, report) == LITRYN_OK &&
          report->status == LITRYN_OK && report->phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, report));
    return true;
}

/* Whether the session's current PDF proof is byte-identical to a cold session's of its bytes:
 * tags included, which facts do not hold. */
static bool pdf_equals_cold(litryn_editor_session *s, const litryn_live_report *warm_report,
                            const litryn_live_policy *policy)
{
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
    litryn_vector warm = {0}, expected = {0};
    CHECK(litryn_editor_session_proof(s, warm_report->revision, warm_report->publication, true,
                                      SIZE_MAX, 64 * 1024 * 1024, &warm) == LITRYN_OK);
    litryn_editor_session *cold;
    CHECK(litryn_editor_session_create(litryn_allocator_system(), 1991, policy, (const char *)bytes,
                                       length, &cold) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(cold, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    CHECK(litryn_editor_session_proof(cold, report.revision, report.publication, true, SIZE_MAX,
                                      64 * 1024 * 1024, &expected) == LITRYN_OK);
    const bool same =
        warm.length == expected.length && !memcmp(warm.data, expected.data, expected.length);
    litryn_vector_destroy(&warm);
    litryn_vector_destroy(&expected);
    litryn_editor_session_destroy(cold);
    CHECK(same);
    return true;
}

/* `text-stroke` (LANGUAGE_12 §5) under edits: Styles' property command sets a style's stroke, a
 * Source edit replaces it, another makes it overprint (its ink alone changes), a third removes
 * both; each proof is byte-identical to a cold open of the same bytes, with plans and pages reused
 * and verified and without reuse, and each edit changes it. */
static bool text_stroke_editing(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
        "\\style(lead,color:(r:180,g:80,b:40))\n"
        "\\document(style:basic)\n"
        "\\paginate(t,width:4in,height:3in,margin:0.5in){\\block(lead){Outlined words.}\n\n"
        "Plain words.}\n";
    const litryn_live_native_policy saved = session_native;
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        session_native = saved;
        session_native.reuse_plans = reuse;
        session_native.verify_pages = reuse;
        litryn_live_policy policy = session_policy();
        litryn_editor_session *s = NULL;
        CHECK(litryn_editor_session_create(litryn_allocator_system(), 2211 + reuse, &policy, source,
                                           sizeof(source) - 1, &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        litryn_vector proofs[5] = {0};
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, &proofs[0]) == LITRYN_OK);
        static const char line[] = "(width: 1pt)";
        litryn_editor_command c = {.sequence = 1,
                                   .revision = 1,
                                   .kind = LITRYN_EDITOR_STYLE_PROPERTY,
                                   .property = {.field = LITRYN_PRESENTATION_TEXT_STROKE,
                                                .text = (const unsigned char *)line,
                                                .length = sizeof(line) - 1}};
        memcpy(c.style.bytes, "lead", 5);
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(session_holds(s, "\\style(lead,text-stroke:(width: 1pt),color:(r:180,g:80,b:40))"));
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(pdf_equals_cold(s, &report, &policy) && equals_cold(s, &report));
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, &proofs[1]) == LITRYN_OK);
        CHECK(table_source_edit(s, "(width: 1pt)", "(paint: black, width: 2pt, join: round)", 2,
                                &report));
        CHECK(pdf_equals_cold(s, &report, &policy) && equals_cold(s, &report));
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, &proofs[2]) == LITRYN_OK);
        /* Only the stroke's ink changes: the black stroke overprints. */
        CHECK(table_source_edit(s, "\\style(lead,", "\\style(lead,overprint:stroke,", 3, &report));
        CHECK(pdf_equals_cold(s, &report, &policy) && equals_cold(s, &report));
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, &proofs[3]) == LITRYN_OK);
        CHECK(table_source_edit(
            s, "overprint:stroke,text-stroke:(paint: black, width: 2pt, join: round),", "", 4,
            &report));
        CHECK(pdf_equals_cold(s, &report, &policy) && equals_cold(s, &report));
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, &proofs[4]) == LITRYN_OK);
        /* Each stroke its own proof; removed, the first again. */
        for (size_t i = 0; i < 4; ++i)
        {
            CHECK(proofs[i].length != proofs[i + 1].length ||
                  memcmp(proofs[i].data, proofs[i + 1].data, proofs[i + 1].length));
        }
        CHECK(proofs[4].length == proofs[0].length &&
              !memcmp(proofs[4].data, proofs[0].data, proofs[0].length));
        for (size_t i = 0; i < 5; ++i)
        {
            litryn_vector_destroy(&proofs[i]);
        }
        litryn_editor_session_destroy(s);
    }
    session_native = saved;
    return true;
}

/* Gradient text (LANGUAGE_12 §5) under edits: Styles' colour command names a `\\let` gradient, a
 * Source edit changes only its frame's height (the span moves, no glyph does), another one stop,
 * a third gives the text a colour again; each proof is byte-identical to a cold open of the same
 * bytes, with plans and pages reused and verified and without reuse, and each edit changes it. */
static bool gradient_text_editing(void)
{
    static const char source[] =
        "\\let(dusk:\\linear-gradient([(r:255,g:150,b:60),(r:150,g:70,b:230)],angle:90deg))\n"
        "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
        "\\style(lead,color:(r:180,g:80,b:40))\n"
        "\\document(style:basic)\n"
        "\\paginate(t,width:4in,height:3in,margin:0.5in){\\block(lead){Glowing words.}\n\n"
        "Plain words.}\n";
    const litryn_live_native_policy saved = session_native;
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        session_native = saved;
        session_native.reuse_plans = reuse;
        session_native.verify_pages = reuse;
        litryn_live_policy policy = session_policy();
        litryn_editor_session *s = NULL;
        CHECK(litryn_editor_session_create(litryn_allocator_system(), 2213 + reuse, &policy, source,
                                           sizeof(source) - 1, &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        litryn_vector proofs[5] = {0};
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, &proofs[0]) == LITRYN_OK);
        litryn_editor_command c = {
            .sequence = 1,
            .revision = 1,
            .kind = LITRYN_EDITOR_STYLE_PROPERTY,
            .property = {.field = LITRYN_PRESENTATION_COLOR,
                         .size = {.absolute = {0, 1, false}, .em = {0, 1, false}},
                         .text = (const unsigned char *)"dusk",
                         .length = 4}};
        memcpy(c.style.bytes, "lead", 5);
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(session_holds(s, "\\style(lead,color:dusk)"));
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(pdf_equals_cold(s, &report, &policy) && equals_cold(s, &report));
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, &proofs[1]) == LITRYN_OK);
        /* The frame's height alone: its text stands where it stood, its gradient spans more. */
        CHECK(table_source_edit(s, "height:3in", "height:4in", 2, &report));
        CHECK(pdf_equals_cold(s, &report, &policy) && equals_cold(s, &report));
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, &proofs[2]) == LITRYN_OK);
        /* One stop. */
        CHECK(table_source_edit(s, "(r:150,g:70,b:230)", "(r:40,g:70,b:230)", 3, &report));
        CHECK(pdf_equals_cold(s, &report, &policy) && equals_cold(s, &report));
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, &proofs[3]) == LITRYN_OK);
        CHECK(table_source_edit(s, "color:dusk", "color:(r:180,g:80,b:40)", 4, &report));
        CHECK(pdf_equals_cold(s, &report, &policy) && equals_cold(s, &report));
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, &proofs[4]) == LITRYN_OK);
        for (size_t i = 0; i < 4; ++i)
        {
            CHECK(proofs[i].length != proofs[i + 1].length ||
                  memcmp(proofs[i].data, proofs[i + 1].data, proofs[i + 1].length));
        }
        for (size_t i = 0; i < 5; ++i)
        {
            litryn_vector_destroy(&proofs[i]);
        }
        litryn_editor_session_destroy(s);
    }
    session_native = saved;
    return true;
}

/* A drawn shape's whole stroke from the shape inspector (box edit field 1 on its `#N`) and
 * Duplicate's copy of a shape's own bytes (the tree's copy), each proof byte-identical to a cold
 * open of the same bytes, with plans and pages reused and verified and without reuse, and each
 * edit changing it. */
static bool shape_stroke_and_copy_editing(void)
{
    static const char source[] =
        "\\page(p,width:4in,height:3in){\n"
        "  \\rectangle(x:0.5in,y:0.5in,width:1in,height:1in,fill:(r:200,g:180,b:120),corner:6pt)\n"
        "  \\ellipse(x:2in,y:0.5in,width:1in,height:1in,fill:(r:180,g:80,b:40))\n"
        "}\n";
    const litryn_live_native_policy saved = session_native;
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        session_native = saved;
        session_native.reuse_plans = reuse;
        session_native.verify_pages = reuse;
        litryn_live_policy policy = session_policy();
        litryn_editor_session *s = NULL;
        CHECK(litryn_editor_session_create(litryn_allocator_system(), 2215 + reuse, &policy, source,
                                           sizeof(source) - 1, &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        litryn_vector proofs[4] = {0};
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, &proofs[0]) == LITRYN_OK);
        static const char *const shapes[2] = {"#0", "#1"};
        for (size_t k = 0; k < 3; ++k)
        {
            litryn_editor_command c = {.sequence = k + 1,
                                       .revision = litryn_editor_session_state(s).revision};
            litryn_publishing_object_id subject = {{0}};
            litryn_publishing_tree_request copy = {
                .action = LITRYN_PUBLISHING_TREE_COPY,
                .ids = &subject,
                .count = 1,
                .dx = {.absolute = {1, 4, false}, .em = {0, 1, false}},
                .dy = {.absolute = {1, 4, false}, .em = {0, 1, false}}};
            if (k < 2)
            {
                c.kind = LITRYN_EDITOR_BOX_EDIT;
                c.furniture_field = 1;
                c.text = "black";
                c.length = 5;
                snprintf(c.style.bytes, sizeof(c.style.bytes), "%s", shapes[k]);
            }
            else
            {
                memcpy(subject.bytes, "#0", 3);
                c.kind = LITRYN_EDITOR_PAGE_TREE;
                c.tree = &copy;
            }
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            CHECK(pdf_equals_cold(s, &report, &policy) && equals_cold(s, &report));
            CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true,
                                              SIZE_MAX, 64 * 1024 * 1024,
                                              &proofs[k + 1]) == LITRYN_OK);
        }
        CHECK(session_holds(s, "  \\rectangle(stroke: black, x:0.5in,y:0.5in,width:1in,height:1in,"
                               "fill:(r:200,g:180,b:120),corner:6pt)\n"
                               "  \\rectangle(stroke: black, x:0.75in,y:0.75in,width:1in,"
                               "height:1in,fill:(r:200,g:180,b:120),corner:6pt)\n"
                               "  \\ellipse(stroke: black, x:2in,"));
        for (size_t i = 0; i < 3; ++i)
        {
            CHECK(proofs[i].length != proofs[i + 1].length ||
                  memcmp(proofs[i].data, proofs[i + 1].data, proofs[i + 1].length));
        }
        for (size_t i = 0; i < 4; ++i)
        {
            litryn_vector_destroy(&proofs[i]);
        }
        litryn_editor_session_destroy(s);
    }
    session_native = saved;
    return true;
}

/* Edges on rounded boxes (LANGUAGE_12 §5, §12) under edits: the frame inspector adds a frame's
 * left edge beside its rounded corners and sets a ruled rectangle's corner (box edit fields 7 and
 * 3), Source edits give the frame a corner record and align the rectangle's edge inside; each proof
 * is byte-identical to a cold open of the same bytes, with plans and pages reused and verified and
 * without reuse, and each edit changes it. */
static bool rounded_edges_editing(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
        "\\document(style:basic)\n"
        "\\page(p,width:4in,height:3in){\n"
        "  \\rectangle(x:0.5in,y:0.5in,width:1.5in,height:1in,fill:(r:200,g:180,b:120),"
        "corner:12pt,stroke:(top:(paint:(r:180,g:80,b:40),width:3pt)))\n"
        "  \\frame(f,x:2.2in,y:0.5in,width:1.5in,height:1in,inset:6pt,corner:6pt,"
        "stroke:(top:black,bottom:black)){Ruled words.}\n"
        "}\n";
    const litryn_live_native_policy saved = session_native;
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        session_native = saved;
        session_native.reuse_plans = reuse;
        session_native.verify_pages = reuse;
        litryn_live_policy policy = session_policy();
        litryn_editor_session *s = NULL;
        CHECK(litryn_editor_session_create(litryn_allocator_system(), 2217 + reuse, &policy, source,
                                           sizeof(source) - 1, &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        litryn_vector proofs[5] = {0};
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, &proofs[0]) == LITRYN_OK);

        static const struct
        {
            const char *box, *value, *holds;
            unsigned field;
        } edits[2] = {{"f", "black", "stroke:(top:black,bottom:black, left: black)", 7},
                      {"#0", "4", "corner:4pt", 3}};

        for (size_t k = 0; k < 2; ++k)
        {
            litryn_editor_command c = {.sequence = k + 1,
                                       .revision = litryn_editor_session_state(s).revision,
                                       .kind = LITRYN_EDITOR_BOX_EDIT,
                                       .furniture_field = edits[k].field,
                                       .text = edits[k].value,
                                       .length = strlen(edits[k].value)};
            snprintf(c.style.bytes, sizeof(c.style.bytes), "%s", edits[k].box);
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(session_holds(s, edits[k].holds));
            CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            CHECK(pdf_equals_cold(s, &report, &policy) && equals_cold(s, &report));
            CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true,
                                              SIZE_MAX, 64 * 1024 * 1024,
                                              &proofs[k + 1]) == LITRYN_OK);
        }
        CHECK(table_source_edit(s, "corner:6pt", "corner:(top-left:6pt,bottom-right:20pt)", 3,
                                &report));
        CHECK(pdf_equals_cold(s, &report, &policy) && equals_cold(s, &report));
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, &proofs[3]) == LITRYN_OK);
        CHECK(table_source_edit(s, "width:3pt)", "width:3pt,align:inside)", 4, &report));
        CHECK(pdf_equals_cold(s, &report, &policy) && equals_cold(s, &report));
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, &proofs[4]) == LITRYN_OK);
        for (size_t i = 0; i < 4; ++i)
        {
            CHECK(proofs[i].length != proofs[i + 1].length ||
                  memcmp(proofs[i].data, proofs[i + 1].data, proofs[i + 1].length));
        }
        for (size_t i = 0; i < 5; ++i)
        {
            litryn_vector_destroy(&proofs[i]);
        }
        litryn_editor_session_destroy(s);
    }
    session_native = saved;
    return true;
}

/* One corner at a time and a frame's paint through its object style (LANGUAGE_12 §5, §6) under
 * edits: a rectangle's one radius becomes the record of its four corners with one changed (box
 * edit field 34), a frame's corner record loses a corner (33), a frame's stroke width and its top
 * left corner, which it takes from its style, are written on it as the style's values with that
 * change (2, 33), and the style's own box changes one corner (38). Each proof is byte-identical
 * to a cold open of the same bytes, with plans and pages reused and verified and without reuse,
 * and each edit changes it. */
static bool corner_and_styled_editing(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
        "\\document(style:basic)\n"
        "\\style(boxed,fill:(r:236,g:242,b:250),stroke:(paint:(r:40,g:70,b:120),width:1pt),"
        "corner:8pt)\n"
        "\\page(p,width:4in,height:3in){\n"
        "  \\rectangle(x:0.5in,y:0.5in,width:1.5in,height:1in,fill:(r:200,g:180,b:120),"
        "corner:12pt)\n"
        "  \\frame(f,x:2.2in,y:0.5in,width:1.5in,height:1in,inset:6pt,"
        "corner:(top-left:6pt,bottom-right:6pt),fill:(r:240,g:230,b:210)){Cornered words.}\n"
        "  \\rectangle(x:0.5in,y:1.8in,width:1.5in,height:1in,style:boxed)\n"
        "  \\frame(g,x:2.2in,y:1.8in,width:1.5in,height:1in,inset:6pt,style:boxed){Styled.}\n"
        "}\n";
    const litryn_live_native_policy saved = session_native;
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        session_native = saved;
        session_native.reuse_plans = reuse;
        session_native.verify_pages = reuse;
        litryn_live_policy policy = session_policy();
        litryn_editor_session *s = NULL;
        CHECK(litryn_editor_session_create(litryn_allocator_system(), 2222 + reuse, &policy, source,
                                           sizeof(source) - 1, &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        litryn_vector proofs[6] = {0};
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, &proofs[0]) == LITRYN_OK);

        static const struct
        {
            const char *box, *value, *holds;
            unsigned field;
        } edits[5] = {
            {"#0", "3",
             "corner:(top-left: 12pt, top-right: 3pt, bottom-right: 12pt, "
             "bottom-left: 12pt))",
             34},
            {"f", "0", "corner:(bottom-right:6pt),fill", 33},
            {"g", "2", "\\frame(g,stroke: (paint:(r:40,g:70,b:120),width:2pt), x:2.2in", 2},
            {"g", "16",
             "\\frame(g,corner: (top-left: 16pt, top-right: 8pt, bottom-right: 8pt, "
             "bottom-left: 8pt), stroke:",
             33},
            {"boxed", "0",
             "width:1pt),corner:(top-left: 8pt, bottom-right: 8pt, bottom-left: "
             "8pt))\n",
             38}};

        for (size_t k = 0; k < 5; ++k)
        {
            litryn_editor_command c = {.sequence = k + 1,
                                       .revision = litryn_editor_session_state(s).revision,
                                       .kind = LITRYN_EDITOR_BOX_EDIT,
                                       .furniture_field = edits[k].field,
                                       .text = edits[k].value,
                                       .length = strlen(edits[k].value)};
            snprintf(c.style.bytes, sizeof(c.style.bytes), "%s", edits[k].box);
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            if (!session_holds(s, edits[k].holds))
            {
                fprintf(stderr, "corner edit %zu does not hold %s\n", k, edits[k].holds);
                return false;
            }
            CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            CHECK(pdf_equals_cold(s, &report, &policy) && equals_cold(s, &report));
            CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true,
                                              SIZE_MAX, 64 * 1024 * 1024,
                                              &proofs[k + 1]) == LITRYN_OK);
        }
        for (size_t i = 0; i < 5; ++i)
        {
            CHECK(proofs[i].length != proofs[i + 1].length ||
                  memcmp(proofs[i].data, proofs[i + 1].data, proofs[i + 1].length));
        }
        for (size_t i = 0; i < 6; ++i)
        {
            litryn_vector_destroy(&proofs[i]);
        }
        litryn_editor_session_destroy(s);
    }
    session_native = saved;
    return true;
}

/* Records named with \\let on paragraph and table boxes (LANGUAGE_12 §3) under edits to the
 * \\let alone (beside a record naming itself and records naming others twice): a corner record's
 * radius (paint only), an inset record's side (the lines narrow), a line an edge record names (two
 * names away) and the edge record itself. Each proof is byte-identical to a cold open of the same
 * bytes without reuse, and as the editor worker runs it with plans, sections and pages reused, then
 * each reuse verified; each edit changes it. A section keyed without the record's bytes would be
 * reused stale. */
static bool named_paragraph_box_editing(void)
{
    static const char source[] =
        "\\let(ink:(r:30,g:60,b:90),hair:(paint:ink,width:0.5pt),soft:(top-left:6pt),"
        "ruled:(top:hair,bottom:(paint:ink,width:2pt)),pad:(left:6pt,right:6pt),"
        /* A record naming itself, and one naming another twice through a third: each is keyed
         * once (the heading's id reads `deep`). */
        "self:(x:self),twice:(p:soft,q:soft),deep:(p:twice,q:twice,r:self))\n"
        "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
        "\\style(callout,fill:(r:222,g:203,b:164),corner:soft,stroke:ruled,inset:pad)\n"
        "\\document(style:basic)\n"
        "\\paginate(t,width:4in,height:3in,margin:0.5in){\\heading(deep){Named}\n\n"
        "\\block(callout){A callout long enough "
        "to wrap onto a second line in its narrowed measure.}\n\n"
        "\\table(stroke:ruled,corner:soft,column-widths:[1fr,1fr]){\n"
        "\\row{A | \\cell(stroke:ruled){B}}\n}}\n";
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries_elsewhere = true;
    for (unsigned mode = 0; mode < 3; ++mode)
    {
        litryn_live_policy policy = session_policy();
        if (mode)
        {
            worker.publication_reuse =
                mode == 1 ? LITRYN_PUBLICATION_REUSE_ON : LITRYN_PUBLICATION_REUSE_VERIFY;
            policy.native = &worker;
        }
        litryn_editor_session *s = NULL;
        CHECK(litryn_editor_session_create(litryn_allocator_system(), 2219 + mode, &policy, source,
                                           sizeof(source) - 1, &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        litryn_vector proofs[5] = {0};
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, &proofs[0]) == LITRYN_OK);
        static const char *const edits[4][2] = {
            {"soft:(top-left:6pt)", "soft:(top-left:12pt)"},
            {"pad:(left:6pt,", "pad:(left:24pt,"},
            {"hair:(paint:ink,width:0.5pt)", "hair:(paint:ink,width:3pt)"},
            {"ruled:(top:hair,bottom:(paint:ink,width:2pt))", "ruled:(top:hair)"}};
        for (size_t k = 0; k < 4; ++k)
        {
            CHECK(table_source_edit(s, edits[k][0], edits[k][1], k + 1, &report));
            CHECK(pdf_equals_cold(s, &report, &policy) && equals_cold(s, &report));
            CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true,
                                              SIZE_MAX, 64 * 1024 * 1024,
                                              &proofs[k + 1]) == LITRYN_OK);
        }
        for (size_t i = 0; i < 4; ++i)
        {
            CHECK(proofs[i].length != proofs[i + 1].length ||
                  memcmp(proofs[i].data, proofs[i + 1].data, proofs[i + 1].length));
        }
        for (size_t i = 0; i < 5; ++i)
        {
            litryn_vector_destroy(&proofs[i]);
        }
        litryn_editor_session_destroy(s);
    }
    puts("PASS named box records: a \\let corner, inset and edge record (and a line it names) "
         "edited, equal to cold with sections and pages reused and verified");
    return true;
}

/* Text `overprint` (LANGUAGE_12 §5) under edits: Styles' property command sets a style's
 * overprint, a Source edit replaces it and removes it; each proof is byte-identical to a cold
 * open of the same bytes, with plans and pages reused and verified and without reuse, and each
 * edit changes the proof (the preview shows no overprint, so only the PDF tells them apart). */
static bool text_overprint_editing(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
        "\\style(lead,color:(c:0%,m:100%,y:0%,k:0%))\n"
        "\\document(style:basic)\n"
        "\\paginate(t,width:4in,height:3in,margin:0.5in){\\block(lead){Magenta words.}\n\n"
        "Black words.}\n";
    const litryn_live_native_policy saved = session_native;
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        session_native = saved;
        session_native.reuse_plans = reuse;
        session_native.verify_pages = reuse;
        litryn_live_policy policy = session_policy();
        litryn_editor_session *s = NULL;
        CHECK(litryn_editor_session_create(litryn_allocator_system(), 2201 + reuse, &policy, source,
                                           sizeof(source) - 1, &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        litryn_vector proofs[4] = {0};
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, &proofs[0]) == LITRYN_OK);
        litryn_editor_command c = {.sequence = 1,
                                   .revision = 1,
                                   .kind = LITRYN_EDITOR_STYLE_PROPERTY,
                                   .property = {.field = LITRYN_PRESENTATION_OVERPRINT,
                                                .text = (const unsigned char *)"fill",
                                                .length = 4}};
        memcpy(c.style.bytes, "lead", 5);
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(session_holds(s, "\\style(lead,overprint:fill,color:(c:0%,m:100%,y:0%,k:0%))"));
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(pdf_equals_cold(s, &report, &policy));
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, &proofs[1]) == LITRYN_OK);
        CHECK(table_source_edit(s, "overprint:fill", "overprint:none", 2, &report));
        CHECK(pdf_equals_cold(s, &report, &policy));
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, &proofs[2]) == LITRYN_OK);
        CHECK(table_source_edit(s, "overprint:none,", "", 3, &report));
        CHECK(pdf_equals_cold(s, &report, &policy));
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, &proofs[3]) == LITRYN_OK);
        /* Overprinting its own proof (none knocks magenta out as unset does); removed, the first
         * again. */
        for (size_t i = 0; i < 3; i += 2)
        {
            CHECK(proofs[i].length != proofs[1].length ||
                  memcmp(proofs[i].data, proofs[1].data, proofs[1].length));
        }
        CHECK(proofs[3].length == proofs[0].length &&
              !memcmp(proofs[3].data, proofs[0].data, proofs[0].length));
        for (size_t i = 0; i < 4; ++i)
        {
            litryn_vector_destroy(&proofs[i]);
        }
        litryn_editor_session_destroy(s);
    }
    session_native = saved;
    return true;
}

/* A gradient stroke edited in Source (LANGUAGE_12 §5), equal to a cold compile with reuse off and
 * with reuse and verification: a line's colour becomes a gradient, the gradient only it reads
 * turns, and the colour returns to the first proof. */
static bool gradient_stroke_editing(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
        "\\document(style:basic)\n"
        "\\let(sky:\\linear-gradient([(r:255,g:0,b:0),(r:0,g:0,b:255)],angle:0deg))\n"
        "\\paginate(t,width:4in,height:3in,margin:0.5in){Words.}\n"
        "\\page(p,width:4in,height:3in){\n"
        "  \\line(x:0.5in,y:2in,to:(x:3in,y:0in),stroke:(paint:black,width:6pt,end:arrow))\n"
        "  \\ellipse(x:2in,y:0.5in,width:1in,height:1in,stroke:(paint:black,width:4pt))\n"
        "}\n";
    const litryn_live_native_policy saved = session_native;
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        session_native = saved;
        session_native.reuse_plans = reuse;
        session_native.verify_pages = reuse;
        litryn_live_policy policy = session_policy();
        litryn_editor_session *s = NULL;
        CHECK(litryn_editor_session_create(litryn_allocator_system(), 2203 + reuse, &policy, source,
                                           sizeof(source) - 1, &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        litryn_vector proofs[5] = {0};
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, &proofs[0]) == LITRYN_OK);
        static const char *const edits[][2] = {{"paint:black,width:6pt", "paint:sky,width:6pt"},
                                               {"paint:black,width:4pt", "paint:sky,width:4pt"},
                                               {"angle:0deg", "angle:90deg"},
                                               {"(paint:sky,width:6pt", "(paint:black,width:6pt"}};
        for (size_t i = 0; i < 4; ++i)
        {
            CHECK(table_source_edit(s, edits[i][0], edits[i][1], 2 + i, &report));
            CHECK(pdf_equals_cold(s, &report, &policy));
            CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true,
                                              SIZE_MAX, 64 * 1024 * 1024,
                                              &proofs[1 + i]) == LITRYN_OK);
        }
        /* Each its own proof: the stroke's gradient and its turn reach the PDF. */
        for (size_t i = 0; i < 5; ++i)
        {
            for (size_t j = i + 1; j < 5; ++j)
            {
                CHECK(proofs[i].length != proofs[j].length ||
                      memcmp(proofs[i].data, proofs[j].data, proofs[i].length));
            }
        }
        for (size_t i = 0; i < 5; ++i)
        {
            litryn_vector_destroy(&proofs[i]);
        }
        litryn_editor_session_destroy(s);
    }
    session_native = saved;
    return true;
}

/* Corner and edge records named with \let (LANGUAGE_12 §3, §5), edited where they are declared,
 * equal to a cold compile with reuse off and with reuse and verification. */
static bool named_box_records_editing(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
        "\\document(style:basic)\n"
        "\\let(tab:(top-left:4pt),rules:(top:black,bottom:black))\n"
        "\\paginate(t,width:4in,height:3in,margin:0.5in){Words.}\n"
        "\\page(p,width:4in,height:3in){\n"
        "  \\rectangle(x:0.5in,y:0.5in,width:1in,height:1in,fill:black,corner:tab)\n"
        "  \\frame(f,x:2in,y:0.5in,width:1in,height:1in,stroke:rules){Ruled.}\n"
        "}\n";
    const litryn_live_native_policy saved = session_native;
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        session_native = saved;
        session_native.reuse_plans = reuse;
        session_native.verify_pages = reuse;
        litryn_live_policy policy = session_policy();
        litryn_editor_session *s = NULL;
        CHECK(litryn_editor_session_create(litryn_allocator_system(), 2205 + reuse, &policy, source,
                                           sizeof(source) - 1, &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        litryn_vector proofs[4] = {0};
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, &proofs[0]) == LITRYN_OK);
        static const char *const edits[][2] = {{"top-left:4pt", "top-left:12pt"},
                                               {"bottom:black", "bottom:(r:200,g:0,b:0)"},
                                               {"(top:black,", "(left:black,top:black,"}};
        for (size_t i = 0; i < 3; ++i)
        {
            CHECK(table_source_edit(s, edits[i][0], edits[i][1], 2 + i, &report));
            CHECK(pdf_equals_cold(s, &report, &policy));
            CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true,
                                              SIZE_MAX, 64 * 1024 * 1024,
                                              &proofs[1 + i]) == LITRYN_OK);
        }
        for (size_t i = 0; i < 4; ++i)
        {
            for (size_t j = i + 1; j < 4; ++j)
            {
                CHECK(proofs[i].length != proofs[j].length ||
                      memcmp(proofs[i].data, proofs[j].data, proofs[i].length));
            }
        }
        for (size_t i = 0; i < 4; ++i)
        {
            litryn_vector_destroy(&proofs[i]);
        }
        litryn_editor_session_destroy(s);
    }
    session_native = saved;
    return true;
}

/* A group's arrangement (LANGUAGE_12 §5) edited in Source: its kind, its gap, a grid's count and
 * content-align, each equal to a cold compile with reuse off and with reuse and verification. */
static bool arrange_editing(void)
{
    static const char source[] = "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
                                 "\\document(style:basic)\n"
                                 "\\paginate(t,width:4in,height:3in,margin:0.5in){Words.}\n"
                                 "\\page(p,width:4in,height:3in){\n"
                                 "  \\group(x:0.5in,y:0.5in,arrange:row,gap:2mm){\n"
                                 "    \\rectangle(width:1in,height:0.5in,fill:black)\n"
                                 "    \\ellipse(width:0.5in,height:1in,fill:black)\n"
                                 "    \\frame(f,x:0in,y:0in,width:1in,height:0.75in){Arranged.}\n"
                                 "  }\n"
                                 "}\n";
    const litryn_live_native_policy saved = session_native;
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        session_native = saved;
        session_native.reuse_plans = reuse;
        session_native.verify_pages = reuse;
        litryn_live_policy policy = session_policy();
        litryn_editor_session *s = NULL;
        CHECK(litryn_editor_session_create(litryn_allocator_system(), 2207 + reuse, &policy, source,
                                           sizeof(source) - 1, &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        litryn_vector proofs[5] = {0};
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, &proofs[0]) == LITRYN_OK);
        static const char *const edits[][2] = {{"arrange:row", "arrange:column"},
                                               {"gap:2mm", "gap:6mm"},
                                               {"arrange:column", "arrange:grid,columns:2"},
                                               {"columns:2", "columns:2,content-align:top-left"}};
        for (size_t i = 0; i < 4; ++i)
        {
            CHECK(table_source_edit(s, edits[i][0], edits[i][1], 2 + i, &report));
            CHECK(pdf_equals_cold(s, &report, &policy));
            CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true,
                                              SIZE_MAX, 64 * 1024 * 1024,
                                              &proofs[1 + i]) == LITRYN_OK);
        }
        for (size_t i = 0; i < 5; ++i)
        {
            for (size_t j = i + 1; j < 5; ++j)
            {
                CHECK(proofs[i].length != proofs[j].length ||
                      memcmp(proofs[i].data, proofs[j].data, proofs[i].length));
            }
        }
        for (size_t i = 0; i < 5; ++i)
        {
            litryn_vector_destroy(&proofs[i]);
        }
        litryn_editor_session_destroy(s);
    }
    session_native = saved;
    return true;
}

/* `clip: outline` edited in Source (G42f): none to outline, a child's move reshaping the outline,
 * outline to bounds and back; each publication equal to cold, with reuse off and on. */
static bool clip_outline_editing(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
        "\\document(style:basic)\n"
        "\\paginate(t,width:4in,height:3in,margin:0.5in){Words.}\n"
        "\\page(p,width:4in,height:3in){\n"
        "  \\group(x:0.5in,y:0.5in,width:2in,height:1in,fit:contain){\n"
        "    \\ellipse(x:0in,y:0in,width:1in,height:1in,fill:black)\n"
        "    \\rectangle(x:0.75in,y:0.25in,width:1in,height:0.5in,fill:white)\n"
        "    \\rectangle(x:-1in,y:0.4in,width:4in,height:0.2in,fill:(r:200,g:0,b:0))\n"
        "  }\n"
        "}\n";
    const litryn_live_native_policy saved = session_native;
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        session_native = saved;
        session_native.reuse_plans = reuse;
        session_native.verify_pages = reuse;
        litryn_live_policy policy = session_policy();
        litryn_editor_session *s = NULL;
        CHECK(litryn_editor_session_create(litryn_allocator_system(), 2209 + reuse, &policy, source,
                                           sizeof(source) - 1, &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        litryn_vector proofs[5] = {0};
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, &proofs[0]) == LITRYN_OK);
        static const char *const edits[][2] = {{"fit:contain", "fit:contain,clip:outline"},
                                               {"x:0.75in", "x:0.5in"},
                                               {"clip:outline", "clip:bounds"},
                                               {"clip:bounds", "clip:outline"}};
        for (size_t i = 0; i < 4; ++i)
        {
            CHECK(table_source_edit(s, edits[i][0], edits[i][1], 2 + i, &report));
            CHECK(pdf_equals_cold(s, &report, &policy));
            CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true,
                                              SIZE_MAX, 64 * 1024 * 1024,
                                              &proofs[1 + i]) == LITRYN_OK);
        }
        /* Each edit changes the page. */
        for (size_t i = 0; i < 4; ++i)
        {
            CHECK(proofs[i].length != proofs[i + 1].length ||
                  memcmp(proofs[i].data, proofs[i + 1].data, proofs[i].length));
        }
        for (size_t i = 0; i < 5; ++i)
        {
            litryn_vector_destroy(&proofs[i]);
        }
        litryn_editor_session_destroy(s);
    }
    session_native = saved;
    return true;
}

/* \verbatim's lines as shown, by this test's own reading of LANGUAGE_12 §12 ("Verbatim"): the
 * payload of the one `\verbatim[=*[` group, its line ending after the opener and one right before
 * the closer belonging to the delimiters, without the indentation shared by its lines holding
 * more than spaces and tabs, and without a last line of only spaces and tabs (the closer's own). */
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
    if (*p == '\n')
    {
        ++p;
        if (end > p && end[-1] == '\n')
            --end;
    }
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
    if (n > 1 && lengths[n - 1] && strspn(lines[n - 1], " \t") >= lengths[n - 1])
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

/* \verbatim leaves the indentation its lines share unshown, and its closer's own line (LANGUAGE_12
 * §12, "Verbatim"). At every caret stop of an indented \verbatim, a typed letter, Enter, Backspace
 * and Delete each change what the block shows by exactly that edit (this test's own reading of the
 * rule), or refuse with the bytes kept, each equal to a cold compile: a caret never stands in the
 * unshown indentation, a line ending typed there takes the shared indentation, and Backspace at a
 * line's start or Delete at its end joins the lines with the indentation between. */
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
    worker.queries_elsewhere = true;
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
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1991, &policy, source, length,
                                       &session) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    CHECK(verbatim_shown(session, before, sizeof(before), &before_length));
    CHECK(!strcmp(before, "ab\n  cd\n\nef"));
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
    const size_t stops = geometry.count * 2;
    litryn_editor_session_destroy(session);
    size_t changed[4] = {0}, joined[2] = {0};
    for (size_t i = 0; i < stops; ++i)
    {
        for (int kind = 0; kind < 4; ++kind)
        {
            CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1991, &policy, source,
                                               length, &session) == LITRYN_OK);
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
            if (committed)
            {
                CHECK(verbatim_shown(session, after, sizeof(after), &after_length));
                bool exact = after_length == before_length && !strcmp(after, before);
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
    CHECK(changed[0] && changed[1] && changed[2] && changed[3] && joined[0] && joined[1]);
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
    CHECK(litryn_editor_session_create(litryn_allocator_system(), 2226, &policy, source,
                                       strlen(source), &s) == LITRYN_OK);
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

/* Up and Down keep reading order through a split paragraph's lanes (LANGUAGE_12 §4,
 * FORWARD_EDITING), each line visited once and Up retracing Down, from a preferred x at a line's
 * start and at its end: a split paragraph going on into the next column (each column's lanes in
 * turn), lanes of one line each (two and three, which share one band: each lane a line of its own),
 * and two lanes of two lines and one. A row of text on both sides of a wrap stays one step, its
 * nearest stretch, as before. */
static bool lane_reading_order(void)
{
#define LANE_HEAD \
    "\\style(basic,font-family:\"Tinos\",font-size:10pt,leading:12pt)\n\\document(style:basic)\n" \
    "\\page(p,width:5in,height:3in){\\frame(f,x:0.5in,y:0.5in,width:4in,"
#define LANE_STORY "\\story(s,through:[f]){Above the lanes.\n\n"
#define LANE_BELOW "\n\nBelow the lanes.}\n"
    static const char across[] =
        LANE_HEAD "height:0.84in,columns:2,gutter:0.25in,inset:0in)}\n" LANE_STORY
                  "\\block(split:2,split-gutter:0.1in){aa one\\newline{}bb two\\newline{}cc "
                  "three\\newline{}dd four\\newline{}ee five\\newline{}ff six\\newline{}gg "
                  "seven\\newline{}hh eight\\newline{}ii nine\\newline{}jj ten}" LANE_BELOW;
    static const char two[] = LANE_HEAD
        "height:2in,inset:0in)}\n" LANE_STORY
        "\\block(split:2,split-gutter:0.25in){first lane\\newline{}second lane}" LANE_BELOW;
    static const char three[] = LANE_HEAD
        "height:2in,inset:0in)}\n" LANE_STORY
        "\\block(split:3,split-gutter:0.25in){one\\newline{}two\\newline{}three}" LANE_BELOW;
    static const char uneven[] = LANE_HEAD
        "height:2in,inset:0in)}\n" LANE_STORY
        "\\block(split:2,split-gutter:0.25in){one\\newline{}two\\newline{}three}" LANE_BELOW;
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

/* An item opening with a nested list (LANGUAGE_12 §12: an item's body is blocks, and a list may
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
    worker.queries_elsewhere = true;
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
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 2224 + (unsigned)mode,
                                           &policy, with_text, sizeof(with_text) - 1,
                                           &session) == LITRYN_OK);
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
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 2224 + (unsigned)mode,
                                           &policy, opening, sizeof(opening) - 1,
                                           &session) == LITRYN_OK);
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
                CHECK(litryn_editor_session_create(test_allocator_make(&memory), 2224, &policy,
                                                   opening, sizeof(opening) - 1,
                                                   &session) == LITRYN_OK);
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

/* A block inside a paragraph (LANGUAGE_12 §12), written on its own line or within a line: at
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
    worker.queries_elsewhere = true;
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
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1990, &policy, source,
                                           length, &session) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
              litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
        const size_t stops = geometry.count * 2;
        litryn_editor_session_destroy(session);
        for (size_t i = 0; i < stops; ++i)
        {
            CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1990, &policy, source,
                                               length, &session) == LITRYN_OK);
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
                CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1990, &policy,
                                                   source, length, &split) == LITRYN_OK);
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
            CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1990, &policy, source,
                                               length, &session) == LITRYN_OK);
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
            CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1990, &policy, text,
                                               strlen(text), &session) == LITRYN_OK);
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

/* A table's structure and paint under edits (LANGUAGE_12 §8): Enter in a bare cell or a written
 * \cell writes a line break (a blank line in a bare cell would end no cell, and a cell's paragraphs
 * are written in Source), a bare cell's only letter deleted writes \cell{}; a paint-only Source
 * edit (a row's fill, the table's stroke, a rule) repaints as a cold open does; a paragraph added
 * before a table moves the row that then no longer fits to the next frame, equal to cold. */
static bool table_structure_editing(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt,"
        "space-after:0pt)\n"
        "\\document(style:basic)\n"
        "\\page(p,width:4in,height:3in,bleed:0in){\n"
        "  \\frame(a,x:0.5in,y:0.25in,width:3in,height:1in,inset:0in)\n"
        "  \\frame(b,x:0.5in,y:1.5in,width:3in,height:1in,inset:0in)\n"
        "}\n"
        "\\story(s,through:[a,b]){One.\n\nTwo.\n\n"
        "\\table(cell-inset:0in,stroke:black,row-rule:black){\\row(fill:black){ab | c}\n"
        "\\row{\\cell{de} | e}}\n\nAfter.}\n";
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1952, &policy, source,
                                       sizeof(source) - 1, &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, &report));

    /* "One." 0-4, "Two." 4-8, then ab, c, d, e. Enter inside ab writes a line break, deleting c,
     * the second cell's only letter, writes it \\cell{} (whose empty body keeps a caret), and
     * Enter inside the written \\cell's text writes a line break: each equal to cold, undone to the
     * exact bytes. */
    static const struct
    {
        size_t from, to; /* to == from: Enter at the caret. */
        const char *before, *after;
    } edits[] = {
        {9, 9, "{ab | c}", "{a\\newline{}b | c}"},
        {10, 11, "{ab | c}", "{ab | \\cell{}}"},
        {12, 12, "\\cell{de}", "\\cell{d\\newline{}e}"},
    };

    for (size_t k = 0; k < sizeof(edits) / sizeof(*edits); ++k)
    {
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        litryn_live_edit_target from, to;
        litryn_editor_command c = {.sequence = 1 + 2 * k,
                                   .revision = litryn_editor_session_state(session).revision,
                                   .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                   .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK};
        if (edits[k].to == edits[k].from)
        {
            CHECK(caret_at(session, edits[k].from, &from));
        }
        else
        {
            CHECK(stop_target(session, edits[k].from, false, &from) &&
                  stop_target(session, edits[k].to, true, &to));
            from.focus = to.anchor;
            c.action = LITRYN_LIVE_EDIT_REPLACE_RANGE;
        }
        c.target = from;
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        char expected[sizeof(source) + 32];
        const char *at = strstr(source, edits[k].before);
        CHECK(at);
        snprintf(expected, sizeof(expected), "%.*s%s%s", (int)(at - source), source, edits[k].after,
                 at + strlen(edits[k].before));
        CHECK(bytes_are(session, expected));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        litryn_editor_command undo = {.sequence = 2 + 2 * k,
                                      .revision = litryn_editor_session_state(session).revision,
                                      .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && bytes_are(session, source));
    }
    /* Paint alone. */
    CHECK(table_source_edit(session, "row(fill:black)", "row(fill:white)", 7, &report));
    CHECK(table_source_edit(session, "stroke:black", "stroke:white", 8, &report));
    CHECK(table_source_edit(session, "row-rule:black", "row-rule:white", 9, &report));
    /* Two more paragraphs before it: frame a has one line left, so the second row moves. */
    CHECK(table_source_edit(session, "Two.\n\n", "Two.\n\nThree.\n\nFour.\n\n", 10, &report));
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    puts("PASS Enter in a table cell writes a line break and a bare cell's only letter deleted "
         "writes \\cell{}; paint edits and a table moved to the next frame each equal a cold "
         "compile");
    return true;
}

/* A table breaking between rows under edits (LANGUAGE_12 §8), each equal to a cold compile: frames
 * a and b hold four 18pt lines each and frame c on the next page six. The header row keeps with
 * the first body row, the last body row with the footer row. Typing in a row after the break, a
 * paragraph added before the table (rows move across both breaks), a row made two lines deep, a
 * header cell's text changed at its height, rows deleted (rows move back), the paragraph
 * removed again, and the counts of header and footer rows changed. */
/* A broken table's inspection packet (NATIVE_INSPECTION): encoded and decoded whole, and in
 * publication units flattened to the same bytes and decoded as the browser's reader does, its
 * repeated rows' read-only bands included. */
static bool table_packet_round_trip(litryn_editor_session *session)
{
    litryn_live_snapshot snap;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK);
    test_allocator_state packed = {0};
    const litryn_allocator a = test_allocator_make(&packed);
    const litryn_inspection_limits limits = {200000, 32000000, 1000,  1000000,
                                             1000,   10000,    false, false};
    litryn_vector packet = {0}, units = {0}, ends = {0}, flat = {0};
    litryn_native_inspection *decoded = NULL, *published = NULL;
    litryn_native_edit *decoded_edit = NULL, *published_edit = NULL;
    litryn_native_inspection_pages *pages = NULL;
    CHECK(litryn_native_inspection_encode(a, snap.inspection, snap.interaction, 16000000,
                                          &packet) == LITRYN_OK);
    CHECK(litryn_native_inspection_decode(a, packet.data, packet.length, 16000000, limits, &decoded,
                                          &decoded_edit) == LITRYN_OK);
    CHECK(litryn_vector_init(&units, a, 1, 1) == LITRYN_OK &&
          litryn_vector_init(&ends, a, sizeof(size_t), _Alignof(size_t)) == LITRYN_OK);
    CHECK(litryn_native_inspection_segments(a, snap.inspection, snap.interaction, NULL, NULL,
                                            16000000, &units, &ends) == LITRYN_OK);
    CHECK(litryn_native_inspection_is_segmented(units.data, units.length));
    CHECK(litryn_native_inspection_flatten(a, units.data, units.length, 16000000, &flat) ==
              LITRYN_OK &&
          flat.length == packet.length && !memcmp(flat.data, packet.data, packet.length));
    CHECK(litryn_native_inspection_decode_publication(a, units.data, units.length, 16000000, limits,
                                                      &published, &published_edit,
                                                      &pages) == LITRYN_OK);
    litryn_native_inspection_pages_destroy(pages);
    litryn_native_edit_destroy(published_edit);
    litryn_native_inspection_destroy(published);
    litryn_native_edit_destroy(decoded_edit);
    litryn_native_inspection_destroy(decoded);
    litryn_vector_destroy(&flat);
    litryn_vector_destroy(&ends);
    litryn_vector_destroy(&units);
    litryn_vector_destroy(&packet);
    CHECK(!packed.live_count);
    return true;
}

static bool table_break_editing(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt,"
        "space-after:0pt)\n"
        "\\document(style:basic)\n"
        "\\page(p,width:4in,height:3in,bleed:0in){\n"
        "  \\frame(a,x:0.5in,y:0.25in,width:3in,height:1in,inset:0in)\n"
        "  \\frame(b,x:0.5in,y:1.5in,width:3in,height:1in,inset:0in)\n"
        "}\n"
        "\\page(q,width:4in,height:3in,bleed:0in){\n"
        "  \\frame(c,x:0.5in,y:0.25in,width:3in,height:1.5in,inset:0in)\n"
        "}\n"
        "\\story(s,through:[a,b,c]){One.\n\nTwo.\n\n"
        "\\table(cell-inset:0in,stroke:black,row-rule:black,header-rows:1,footer-rows:1){\n"
        "\\row(fill:black){H | h}\n\\row{a | 1}\n\\row{b | 2}\n\\row{c | 3}\n\\row{d | 4}\n"
        "\\row{e | 5}\n\\row{f | 6}\n\\row{F | f}}\n\nAfter.}\n";
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1953, &policy, source,
                                       sizeof(source) - 1, &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, &report));
    CHECK(table_packet_round_trip(session));
    /* "One." 0-4, "Two." 4-8, H 8, h 9, a 10, 1 11, b 12, 2 13, c 14: c stands in frame b. */
    CHECK(type_at(session, 14, 0, "x", 1));
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, &report));
    CHECK(table_source_edit(session, "Two.\n\n", "Two.\n\nThree.\n\n", 2, &report));
    CHECK(table_source_edit(session, "\\row{b | 2}", "\\row{b\\newline{}b | 2}", 3, &report));
    CHECK(table_source_edit(session, "{H | h}", "{G | g}", 4, &report));
    CHECK(table_source_edit(session, "\\row{xc | 3}\n\\row{d | 4}\n", "", 5, &report));
    CHECK(table_source_edit(session, "Three.\n\n", "", 6, &report));
    /* The repeated rows themselves: two header rows, then no footer row, then both back. */
    CHECK(table_source_edit(session, "header-rows:1", "header-rows:2", 7, &report));
    CHECK(table_source_edit(session, "footer-rows:1", "footer-rows:0", 8, &report));
    CHECK(table_source_edit(session, "header-rows:2,footer-rows:0", "header-rows:1,footer-rows:1",
                            9, &report));
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    puts("PASS a table breaking between rows under typing, rows moved across breaks both ways, a "
         "deeper row and a header edit, each equal to a cold compile");
    return true;
}

/* A cell spanning rows under edits (LANGUAGE_12 §8), each equal to a cold compile: frames a and b
 * of four 18pt lines; typing in the spanning cell, a paragraph added before the table (the rows
 * spanned move together into frame b), the spanning cell made deeper than its rows (the last row
 * spanned deepens), and each undone in Source. */
static bool table_row_span_editing(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt,"
        "space-after:0pt)\n"
        "\\document(style:basic)\n"
        "\\page(p,width:4in,height:3in,bleed:0in){\n"
        "  \\frame(a,x:0.5in,y:0.25in,width:3in,height:1in,inset:0in)\n"
        "  \\frame(b,x:0.5in,y:1.5in,width:3in,height:1in,inset:0in)\n"
        "}\n"
        "\\story(s,through:[a,b]){One.\n\n"
        "\\table(cell-inset:0in,row-rule:black){\\row{\\cell(row-span:2){Span} | x}\n\\row{y}\n"
        "\\row{p | q}}}\n";
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1954, &policy, source,
                                       sizeof(source) - 1, &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, &report));
    CHECK(table_packet_round_trip(session));
    /* "One." 0-4, "Span" 4-8: typed into before its S. */
    CHECK(type_at(session, 4, 0, "S", 1));
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, &report));
    CHECK(table_source_edit(session, "One.\n\n", "One.\n\nTwo.\n\nThree.\n\n", 2, &report));
    CHECK(
        table_source_edit(session, "{SSpan}", "{SSpan\\newline{}more\\newline{}more}", 3, &report));
    CHECK(table_source_edit(session, "\\newline{}more\\newline{}more", "", 4, &report));
    CHECK(table_source_edit(session, "Two.\n\nThree.\n\n", "", 5, &report));
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    puts("PASS a cell spanning rows under typing, rows spanned moved together, the spanning cell "
         "deepened, each equal to a cold compile");
    return true;
}

/* A spanning table under edits (LANGUAGE_12 §8), each equal to a cold compile: in a paginate of
 * two columns a table across both, long enough to break onto a second page, its header row
 * repeated; typing in a cell, rows added before the break, the span narrowed to the columns' one
 * band and back. */
static bool table_span_editing(void)
{
    char source[4096];
    int at = snprintf(source, sizeof(source),
                      "\\style(basic,font-family:\"Tinos\",font-size:10pt,leading:13pt,"
                      "space-before:0pt,space-after:0pt)\n"
                      "\\document(style:basic,size:a6,margin:10mm)\n"
                      "\\paginate(s,columns:2,gutter:5mm){Before.\n\n"
                      "\\table(span:all,header-rows:1){\\row{Head | Note}\n");
    for (int k = 0; k < 30; ++k)
    {
        at += snprintf(source + at, sizeof(source) - (size_t)at, "\\row{Row %d | %d}\n", k, k);
    }
    at += snprintf(source + at, sizeof(source) - (size_t)at, "}\n\nAfter.}\n");
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1955, &policy, source,
                                       (size_t)at, &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, &report));
    CHECK(table_packet_round_trip(session));
    CHECK(table_source_edit(session, "Row 3 | 3", "Row 3 | 3 and more", 2, &report));
    CHECK(table_source_edit(session, "\\row{Row 0 | 0}", "\\row{New | row}\n\\row{Row 0 | 0}", 3,
                            &report));
    CHECK(table_source_edit(session, "span:all,", "", 4, &report));
    CHECK(table_source_edit(session, "\\table(", "\\table(span:2,", 5, &report));
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    puts("PASS a table spanning a paginate's columns under typing, added rows, its span removed "
         "and restored, each equal to a cold compile");
    return true;
}

/* Home and End from every stop of a turned cell (litryn_native_edit_line_edge): the least and
 * greatest logical positions of every stop on its page and physical line (a `\strike{}` run's
 * target among them), start and end affinity, on the same line; at least `want` turned stops. */
static bool turned_line_edges(litryn_editor_session *session, size_t want)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
    size_t turned = 0;
    for (size_t i = 0; i < geometry.count * 2; ++i)
    {
        litryn_native_edit_cell cell;
        litryn_native_edit_stop stop;
        CHECK(litryn_native_edit_read_cell(snap.interaction, i / 2, &cell) == LITRYN_OK);
        if (!cell.bent ||
            litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) != LITRYN_OK)
        {
            continue;
        }
        size_t least = SIZE_MAX, most = 0;
        for (size_t j = 0; j < geometry.count * 2; ++j)
        {
            litryn_native_edit_stop s;
            if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, j, &s) ==
                    LITRYN_OK &&
                s.line == stop.line && s.page == stop.page)
            {
                least = s.logical < least ? s.logical : least;
                most = s.logical > most ? s.logical : most;
            }
        }
        litryn_native_edit_hit home, end;
        CHECK(litryn_native_edit_line_edge(snap.interaction, geometry.identity, i, false, &home) ==
                  LITRYN_OK &&
              home.outcome == LITRYN_NATIVE_EDIT_CARET && home.stop.line == stop.line &&
              home.stop.logical == least && !home.stop.after);
        CHECK(litryn_native_edit_line_edge(snap.interaction, geometry.identity, i, true, &end) ==
                  LITRYN_OK &&
              end.outcome == LITRYN_NATIVE_EDIT_CARET && end.stop.line == stop.line &&
              end.stop.logical == most && end.stop.after);
        ++turned;
    }
    CHECK(turned >= want);
    return true;
}

/* A turned cell (`rotation`, LANGUAGE_12 §8) under edits, each equal to a cold compile: a table
 * breaking across two frames whose header row holds a half-turned cell, repeated in the second;
 * typing in an upright cell beside it, the turned cell's text edited in Source (a strike and an
 * underline written in it, repeated turned with it), a body cell
 * turned, the header's turn cleared and set again; then turned a quarter and three quarters up
 * the row's least height, the height changed, its text made longer, and a body cell turned a
 * quarter at the foot of a deeper row. The inspection packet round-trips. */
static bool table_turn_editing(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt,"
        "space-after:0pt)\n"
        "\\document(style:basic)\n"
        "\\page(p,width:4in,height:3in,bleed:0in){\n"
        "  \\frame(a,x:0.5in,y:0.25in,width:3in,height:1in,inset:0in)\n"
        "  \\frame(b,x:0.5in,y:1.5in,width:3in,height:1in,inset:0in)\n"
        "}\n"
        "\\story(s,through:[a,b]){One.\n\n"
        "\\table(cell-inset:0in,row-rule:black,header-rows:1){\n"
        "\\row{\\cell(rotation:180deg){Turned head} | h}\n\\row{a | 1}\n\\row{b | 2}\n"
        "\\row{c | 3}\n\\row{d | 4}\n\\row{e | 5}}\n\nAfter.}\n";
    /* As a session's default, and as the editor worker runs it, plans, sections and pages reused,
     * each reuse checked against a cold layout. */
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries_elsewhere = true;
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
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1956, &policy, source,
                                           sizeof(source) - 1, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(equals_cold(session, &report));
        CHECK(table_packet_round_trip(session));
        /* "One." 0-4, "Turned head" 4-15, h 15, a 16: typed into before a. */
        CHECK(type_at(session, 16, 0, "x", 1));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(equals_cold(session, &report));
        /* A strike and an underline in the turned header, repeated with it in the second frame. */
        CHECK(table_source_edit(session, "Turned head",
                                "Turned \\strike{head} over \\underline{heels}", 2, &report));
        CHECK(table_source_edit(session, "\\row{b | 2}", "\\row{b | \\cell(rotation:180deg){2}}", 3,
                                &report));
        CHECK(table_source_edit(session, "rotation:180deg){Turned", "rotation:0deg){Turned", 4,
                                &report));
        CHECK(table_source_edit(session, "rotation:0deg){Turned", "rotation:180deg){Turned", 5,
                                &report));
        CHECK(table_packet_round_trip(session));
        /* A quarter turn in a row with a least height, then three quarters, the height changed,
         * its text lengthened (its measure, never wrapped), a body cell turned a quarter beside a
         * taller cell. A quarter-turned cell is as deep as its widest line: a shorter heading,
         * since the frames are an inch tall. */
        CHECK(table_source_edit(
            session, "\\row{\\cell(rotation:180deg){Turned \\strike{head} over \\underline{heels}}",
            "\\row(min-height:0.75in){\\cell(rotation:90deg){Head}", 6, &report));
        CHECK(table_source_edit(session, "rotation:90deg){Head", "rotation:270deg){Head", 7,
                                &report));
        CHECK(table_source_edit(session, "min-height:0.75in", "min-height:0.5in", 8, &report));
        CHECK(table_source_edit(session, "{Head}", "{Head over}", 9, &report));
        CHECK(table_source_edit(
            session, "\\row{c | 3}",
            "\\row(min-height:0.25in){\\cell(rotation:90deg,vertical-align:bottom){c} "
            "| 3\\newline{}4}",
            10, &report));
        CHECK(table_packet_round_trip(session));
        /* Without a least height the header row is as deep as the turned cell's widest line
         * (LANGUAGE_12 §8): a key typed into it, or a line break, changes its measure and the
         * row's depth, equal to cold and to the complete search. "One." 0-4, "Head over" 4-13. */
        CHECK(table_source_edit(session, "\\row(min-height:0.5in){\\cell(rotation:270deg)",
                                "\\row{\\cell(rotation:270deg)", 11, &report));
        CHECK(equals_reference(session, &report));
        CHECK(type_at(session, 5, 0, "W", 12));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        size_t typed_length = 0;
        CHECK(strstr((const char *)litryn_editor_session_bytes(session, &typed_length),
                     "{HWead over}"));
        CHECK(equals_cold(session, &report) && equals_reference(session, &report));
        CHECK(table_source_edit(session, "ead over}", "ead\\newline{}over}", 13, &report));
        CHECK(equals_reference(session, &report));
        CHECK(table_packet_round_trip(session));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
        /* Cells turned a quarter side by side in a header row, as the Tables example sets its
         * gauges: searched exactly at their own measure, never replayed as a column's plan. */
        static const char gauges[] =
            "\\style(basic,font-family:\"Tinos\",font-size:10pt,leading:13pt)\n"
            "\\document(style:basic,size:a5,margin:18mm)\n"
            "\\paginate(g){Text before.\n\n"
            "\\table(column-widths:[1fr,14mm,14mm,14mm],header-rows:1){\n"
            "\\row(min-height:24mm){Watch | \\cell(rotation:90deg){North pier} | "
            "\\cell(rotation:90deg){Outer \\strike{wall}} | \\cell(rotation:270deg){Inner basin}}\n"
            "\\row{First | 2.1 m | 2.4 m | 1.8 m}\n"
            "\\row{Middle | 1.6 m | 1.9 m | "
            "\\cell(rotation:180deg){\\underline{off}}}}\n\nAfter.}\n";
        memory = (test_allocator_state){0};
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1957, &policy, gauges,
                                           sizeof(gauges) - 1, &session) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(equals_cold(session, &report));
        CHECK(mode || turned_line_edges(session, 20));
        CHECK(table_source_edit(session, "Text before.", "Text before, longer.", 2, &report));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS a turned cell under typing beside it, its text, its turn set by halves and quarters "
         "and cleared, its row's least height changed and removed, its measure changed by a key "
         "and a line break, each equal to a cold compile and the complete search");
    return true;
}

/* `in` with each `mark` written as `name`, into `out`; false when it does not fit. */
static bool replace_all(char *out, size_t capacity, const char *in, char mark, const char *name)
{
    size_t at = 0;
    for (; *in; ++in)
    {
        const char *piece = *in == mark ? name : (const char[2]){*in, 0};
        const size_t length = strlen(piece);
        if (at + length >= capacity)
        {
            return false;
        }
        memcpy(out + at, piece, length);
        at += length;
    }
    out[at] = 0;
    return true;
}

/* One visual edit as the hosts send it, between the stops at logical `from` (before side) and `to`
 * (after side): typing "X" at `from`, deleting the range, Enter at `from` or over the range, Strong
 * Emphasis or Strike over it (Format), a line break typed over it, or Backspace at `from` (the
 * caret's adjacent stop, as evaluated_preview.js deletionSelection sends it). Whether it committed;
 * a refusal leaves the bytes exactly as they were. */
typedef enum structure_op
{
    STRUCTURE_TYPE,
    STRUCTURE_DELETE,
    STRUCTURE_ENTER,
    STRUCTURE_ENTER_RANGE,
    STRUCTURE_STRONG,
    STRUCTURE_EMPHASIS,
    STRUCTURE_STRIKE,
    STRUCTURE_LINE_BREAK,
    STRUCTURE_BACKSPACE
} structure_op;

static bool structure_edit(litryn_editor_session *session, structure_op op, size_t from, size_t to,
                           size_t sequence, bool *committed)
{
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
    char before[1024];
    CHECK(length < sizeof(before));
    memcpy(before, bytes, length);
    before[length] = 0;
    litryn_live_edit_target a, b;
    CHECK(stop_target(session, from, false, &a));
    if (op == STRUCTURE_DELETE || op == STRUCTURE_ENTER_RANGE || op == STRUCTURE_STRONG ||
        op == STRUCTURE_EMPHASIS || op == STRUCTURE_STRIKE || op == STRUCTURE_LINE_BREAK)
    {
        CHECK(stop_target(session, to, true, &b));
        a.focus = b.anchor;
    }
    litryn_editor_command c = {.sequence = sequence,
                               .revision = litryn_editor_session_state(session).revision,
                               .kind = LITRYN_EDITOR_VISUAL_EDIT,
                               .target = a,
                               .action = LITRYN_LIVE_EDIT_REPLACE_RANGE};
    if (op == STRUCTURE_TYPE)
    {
        c.text = "X";
        c.length = 1;
    }
    else if (op == STRUCTURE_LINE_BREAK)
    {
        c.text = "\n";
        c.length = 1;
    }
    else if (op == STRUCTURE_ENTER || op == STRUCTURE_ENTER_RANGE)
    {
        c.action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK;
    }
    else if (op == STRUCTURE_STRONG || op == STRUCTURE_EMPHASIS || op == STRUCTURE_STRIKE)
    {
        c.kind = LITRYN_EDITOR_SET_FORMAT;
        c.format_visual = true;
        c.wrapper = op == STRUCTURE_STRONG     ? LITRYN_AUTHORED_WRAPPER_STRONG
                    : op == STRUCTURE_EMPHASIS ? LITRYN_AUTHORED_WRAPPER_EMPHASIS
                                               : LITRYN_AUTHORED_WRAPPER_STRIKE;
        c.wrapper_state = LITRYN_AUTHORED_EDIT_WRAPPER_ON;
    }
    else if (op == STRUCTURE_BACKSPACE)
    {
        litryn_live_snapshot snap;
        litryn_native_edit_view geometry;
        litryn_native_edit_hit hit;
        CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
              litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK &&
              litryn_native_edit_adjacent(snap.interaction, geometry.identity, a.anchor, false,
                                          &hit) == LITRYN_OK);
        if (hit.outcome == LITRYN_NATIVE_EDIT_CARET)
        {
            c.target.focus = hit.stop.id;
        }
        else
        {
            c.action = LITRYN_LIVE_EDIT_DELETE_BACKWARD;
        }
    }
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
    *committed = receipt.status == LITRYN_OK && receipt.update.committed;
    if (!*committed)
    {
        CHECK(bytes_are(session, before));
    }
    return true;
}

/* A `\quote` is a block (LANGUAGE "Quotations"): its paragraphs are typed into, deleted in, broken
 * and joined, formatted and given line breaks exactly as a `\block`'s, first in its text, where
 * it stands in a Paragraph, on its own lines after other text, and last in a `\block` wrapping
 * its story's text (as the Tagged publication example writes its quote). Each edit runs on
 * `\quote` and on `\block` in the three places, with the same outcome and the same bytes but for
 * the name, and each committed one equals a cold compile. Emptying a one-paragraph quote stays
 * refused, as a block's does. Logical offsets are the body's own: "ab cd" 0-5, "ef" 5-7. */
static bool quote_editing(void)
{
    static const struct
    {
        const char *body; /* `@` stands for the command's name. */
        structure_op op;
        size_t from, to;
        const char *expected; /* NULL: refused. */
    } rows[] = {
        {"\\@{ab cd}", STRUCTURE_TYPE, 1, 1, "\\@{aXb cd}"},
        {"\\@{ab cd}", STRUCTURE_DELETE, 1, 2, "\\@{a cd}"},
        {"\\@{ab cd}", STRUCTURE_ENTER, 1, 1, "\\@{a\n\nb cd}"},
        {"\\@{ab cd}", STRUCTURE_ENTER_RANGE, 1, 2, "\\@{a\n\n\\space{}cd}"},
        {"\\@{ab cd}", STRUCTURE_STRONG, 0, 2, "\\@{\\strong{ab} cd}"},
        {"\\@{ab cd}", STRUCTURE_LINE_BREAK, 1, 2, "\\@{a\\newline{}\\space{}cd}"},
        {"\\@{ab cd}", STRUCTURE_DELETE, 0, 5, NULL},
        {"\\@{ab cd\n\nef}", STRUCTURE_DELETE, 1, 2, "\\@{a cd\n\nef}"},
        {"\\@{ab cd\n\nef}", STRUCTURE_DELETE, 0, 5, "\\@{\\blankline{}\n\nef}"},
        {"\\@{ab cd\n\nef}", STRUCTURE_BACKSPACE, 5, 5, "\\@{ab cdef}"},
        {"\\@{ab cd\n\nef}", STRUCTURE_STRONG, 5, 7, "\\@{ab cd\n\n\\strong{ef}}"},
    };

    /* First in its text, on its own lines after a paragraph, and last in a \\block wrapping a
     * story's text, as the Tagged publication example writes its quote. */
    static const char *const shapes[3] = {"\\paginate(s){", "\\paginate(s){Before.\n\n",
                                          "\\paginate(s){\\block(align:start){Before.\n\n"};
    static const char *const ends[3] = {"\n\nAfter.}\n", "\n\nAfter.}\n", "\n}}\n"};
    static const char *const names[2] = {"quote", "block"};
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
    {
        bool outcome[6];
        for (size_t run = 0; run < 6; ++run)
        {
            const size_t shape = run / 2;
            char body[128], expected_body[128], source[512], expected[512];
            CHECK(replace_all(body, sizeof(body), rows[row].body, '@', names[run % 2]) &&
                  replace_all(expected_body, sizeof(expected_body),
                              rows[row].expected ? rows[row].expected : rows[row].body, '@',
                              names[run % 2]));
            snprintf(source, sizeof(source), "%s%s%s", shapes[shape], body, ends[shape]);
            snprintf(expected, sizeof(expected), "%s%s%s", shapes[shape], expected_body,
                     ends[shape]);
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1995, &policy, source,
                                               strlen(source), &session) == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            const size_t shift = shape ? 7 : 0; /* "Before." */
            bool committed;
            CHECK(structure_edit(session, rows[row].op, rows[row].from + shift,
                                 rows[row].to + shift, 1, &committed));
            outcome[run] = committed;
            if (committed != (rows[row].expected != NULL) || !bytes_are(session, expected))
            {
                size_t length = 0;
                const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
                fprintf(stderr, "quote editing: row %zu run %zu %s: %.*s\n", row, run,
                        committed ? "committed" : "refused", (int)length, (const char *)bytes);
                CHECK(false);
            }
            if (committed)
            {
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            }
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count);
        }
        for (size_t run = 1; run < 6; ++run)
        {
            CHECK(outcome[run] == outcome[0]);
        }
    }
    puts("PASS a quote is typed into, deleted in, broken, joined and formatted as a block is, "
         "first in its text and on its own lines, each equal to cold");
    return true;
}

/* Text in a container (LANGUAGE_12 §8) edits as it does wherever the container is written: first
 * in its text, where it stands in a Paragraph, or on its own lines after other text, a standalone
 * construct, its rows, items and caption in a line of their own or not. In a table's bare cell
 * and a written \\cell, a list item (one paragraph or two), a figure's caption and a table's, each
 * edit (a letter typed, one deleted, Strong, Emphasis and Strike over a word, a line break typed
 * over a letter) commits in both places with the same bytes, each equal to a cold compile. `@`
 * stands for the text "ab cd", logical `base` onwards (a list marker takes three, a caption's
 * label its own). */
static bool container_text_editing(void)
{
#define DOT_ART "\\artwork(dot){\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:(r:1,g:2,b:3))}\n"

    static const struct
    {
        const char *body;
        size_t base;
    } bodies[] = {
        {"\\table{\\row{@ | ef}\n\\row{\\cell{gh} | i}}", 0},
        {"\\table{\n\\row{@ | ef}\n\\row{\\cell{gh} | i}\n}", 0},
        {"\\table{\\row{\\cell{@} | ef}}", 0},
        {"\\list{\\item{@}\\item{ef}}", 3},
        {"\\list{\n\\item{@}\n\\item{ef}\n}", 3},
        {"\\list{\\item{@\n\nef}}", 3},
        {"\\figure{\\group(width:1in,height:1in){\\dot}\n\\caption{@}}", 10},
        {"\\figure{\n\\group(width:1in,height:1in){\\dot}\n\\caption{@}\n}", 10},
        {"\\table{\n\\caption{@}\n\\row{x | y}\n}", 9},
    };

    static const struct
    {
        structure_op op;
        size_t from, to;
        const char *text; /* What "ab cd" becomes. */
    } edits[] = {
        {STRUCTURE_TYPE, 1, 1, "aXb cd"},
        {STRUCTURE_DELETE, 1, 2, "a cd"},
        {STRUCTURE_STRONG, 0, 2, "\\strong{ab} cd"},
        {STRUCTURE_EMPHASIS, 3, 5, "ab \\emph{cd}"},
        {STRUCTURE_STRIKE, 0, 2, "\\strike{ab} cd"},
        {STRUCTURE_LINE_BREAK, 1, 2, "a\\newline{}\\space{}cd"},
    };

    static const char *const shapes[2] = {"\\paginate(s){", "\\paginate(s){Before.\n\n"};
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    for (size_t k = 0; k < sizeof(bodies) / sizeof(*bodies); ++k)
    {
        for (size_t e = 0; e < sizeof(edits) / sizeof(*edits); ++e)
        {
            for (size_t shape = 0; shape < 2; ++shape)
            {
                char body[256], expected_body[256], source[512], expected[512];
                CHECK(replace_all(body, sizeof(body), bodies[k].body, '@', "ab cd") &&
                      replace_all(expected_body, sizeof(expected_body), bodies[k].body, '@',
                                  edits[e].text));
                snprintf(source, sizeof(source), DOT_ART "%s%s\n\nAfter.}\n", shapes[shape], body);
                snprintf(expected, sizeof(expected), DOT_ART "%s%s\n\nAfter.}\n", shapes[shape],
                         expected_body);
                litryn_editor_session *session;
                CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1996, &policy,
                                                   source, strlen(source), &session) == LITRYN_OK);
                litryn_live_report report;
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
                const size_t at = bodies[k].base + (shape ? 7 : 0);
                bool committed;
                CHECK(structure_edit(session, edits[e].op, at + edits[e].from, at + edits[e].to, 1,
                                     &committed));
                if (!committed || !bytes_are(session, expected))
                {
                    size_t length = 0;
                    const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
                    fprintf(stderr, "container text: body %zu edit %zu shape %zu %s: %.*s\n", k, e,
                            shape, committed ? "committed" : "refused", (int)length,
                            (const char *)bytes);
                    CHECK(false);
                }
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
                litryn_editor_session_destroy(session);
                CHECK(!memory.live_count);
            }
        }
    }
#undef DOT_ART
    puts("PASS text in a cell, an item and a caption is typed, deleted, formatted and broken alike "
         "in a Paragraph and on its own lines, each equal to cold");
    return true;
}

/* Enter in a table's cell (LANGUAGE "Tables") writes a line break, `\\newline{}`, at the caret as
 * over a selection, in a bare cell and a written one, wherever the table is written; Enter from one
 * cell into another refuses, named. A bare cell's last letter deleted writes the cell `\\cell{}`,
 * whose empty body keeps a caret: a letter typed there goes into it, each equal to cold, and Undo
 * restores the exact bytes. Logical offsets are the table's own: "ab cd" 0-5, "ef" 5-7, "gh" 7-9,
 * "p" 9-10. */
/* A cell's paragraphs that neither open nor close it (LANGUAGE "Tables"), upright beside a deeper
 * first cell, a list's items and the paragraph after them in a later cell, and a quarter turn's
 * middle paragraph: typed into, the first cell made shallower and deeper, each equal to cold, as
 * the session's default and with the worker's plans, sections and pages reused and verified. */
static bool cell_interior_paragraphs(void)
{
    static const char source[] =
        "\\paginate(s,width:4in,height:4in,margin:0.25in){Lead.\n\n"
        "\\table{\\row{\\cell{a\n\nb\n\nc} | \\cell{One\n\nTwo\n\nThree}}\n"
        "\\row{x | \\cell{\\list{\\item{First}\n\\item{Second}}\n\nAfter list}}\n"
        "\\row{\\cell(rotation:90deg){Up\n\nMid\n\nTop} | y}}\n\nEnd.}\n";
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries_elsewhere = true;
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
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 2011, &policy, source,
                                           sizeof(source) - 1, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(equals_cold(session, &report));
        CHECK(table_packet_round_trip(session));
        size_t length = 0;
        /* "Lead." 0-5, a 5, b 6, c 7, "One" 8-11, "Two" 11-14: typed into before its "o". */
        CHECK(type_at(session, 13, 0, "w", 1));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(strstr((const char *)litryn_editor_session_bytes(session, &length), "{One\n\nTwwo"));
        CHECK(equals_cold(session, &report));
        CHECK(table_source_edit(session, "\n\nc}", "}", 2, &report));
        CHECK(table_source_edit(session, "a\n\nb}", "a\n\nb\n\nc\n\nd\n\ne}", 3, &report));
        CHECK(table_source_edit(session, "After list}", "After the list, longer}", 4, &report));
        CHECK(
            table_source_edit(session, "{Up\n\nMid\n\nTop}", "{Up\n\nMiddle\n\nTop}", 5, &report));
        CHECK(table_packet_round_trip(session));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS a cell's middle paragraphs, a list's in a later cell and a quarter turn's, typed "
         "into and beside a first cell made shallower and deeper, each equal to cold, plain and "
         "with plan, section and page reuse verified");
    return true;
}

static bool cell_enter_and_empty(void)
{
#define CELLS2(a, b, c, d) "\\table{\\row{" a " | " b "}\n\\row{\\cell{" c "} | " d "}}"
    static const char *const shapes[2] = {"\\paginate(s){", "\\paginate(s){Before.\n\n"};
    static const size_t shift[2] = {0, 7};
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    for (size_t shape = 0; shape < 2; ++shape)
    {
        char source[512], expected[512];
        snprintf(source, sizeof(source), "%s" CELLS2("ab cd", "ef", "gh", "p") "\n\nAfter.}\n",
                 shapes[shape]);
        const size_t at = shift[shape];

        static const struct
        {
            size_t from;
            const char *expected;
        } carets[] = {
            {2, CELLS2("ab\\newline{}\\space{}cd", "ef", "gh", "p")},
            {8, CELLS2("ab cd", "ef", "g\\newline{}h", "p")},
        };

        for (size_t k = 0; k < sizeof(carets) / sizeof(*carets); ++k)
        {
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1998, &policy, source,
                                               strlen(source), &session) == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            bool committed;
            CHECK(structure_edit(session, STRUCTURE_ENTER, at + carets[k].from, 0, 1, &committed));
            snprintf(expected, sizeof(expected), "%s%s\n\nAfter.}\n", shapes[shape],
                     carets[k].expected);
            if (!committed || !bytes_are(session, expected))
            {
                size_t length = 0;
                const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
                fprintf(stderr, "cell enter: %zu shape %zu %s: %.*s\n", k, shape,
                        committed ? "committed" : "refused", (int)length, (const char *)bytes);
                CHECK(false);
            }
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count);
        }
        /* "p" deleted, then "q" typed at the caret the edit left, in the empty written cell. */
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1999, &policy, source,
                                           strlen(source), &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        bool committed;
        CHECK(range_edit(session, at + 9, false, at + 10, true, "", false, 1, &committed) &&
              committed);
        snprintf(expected, sizeof(expected), "%s%s\n\nAfter.}\n", shapes[shape],
                 CELLS2("ab cd", "ef", "gh", "\\cell{}"));
        CHECK(bytes_are(session, expected));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        CHECK(type_at(session, at + 9, 0, "q", 2));
        snprintf(expected, sizeof(expected), "%s%s\n\nAfter.}\n", shapes[shape],
                 CELLS2("ab cd", "ef", "gh", "\\cell{q}"));
        CHECK(bytes_are(session, expected));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        for (size_t step = 0; step < 2; ++step)
        {
            litryn_editor_command undo = {.sequence = 3 + step,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_UNDO};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
        }
        CHECK(bytes_are(session, source));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
#undef CELLS2
    puts("PASS Enter in a cell writes a line break at the caret and over a selection; a bare cell "
         "emptied is written \\cell{} and typed into again, each equal to cold, Undo exact");
    return true;
}

/* Enter, a typed line break and Format in a cell's edges and neighbours (LANGUAGE "Tables"), each
 * committed edit equal to cold and each refusal keeping the bytes: Enter at a bare cell's text end
 * and start, at a written cell's end, over a selection across a Strong in one cell and in an empty
 * \\cell{} writes `\\newline{}`, and so do Enter and a typed line break in a turned cell; Enter
 * over a selection across a written cell's two paragraphs refuses. A named format is written in a
 * bare and a written cell, an item, a caption and a turned cell; a paragraph style refuses in all
 * of them. Neighbouring formats elsewhere keep their outcomes: Strong beside a
 * \\format or a \\block in a paragraph refuses as before. */
static bool cell_edges_and_formats(void)
{
#define ART \
    "\\style(accent, font-size: 14pt)\n\\artwork(dot){\\rectangle(x:0in,y:0in,width:1in," \
    "height:1in,fill:(r:1,g:2,b:3))}\n"
    static const char *const sources[] = {
        ART "\\paginate(s){\\table{\\row{ab cd | ef}\n\\row{\\cell{gh} | i\\strong{jk}l}\n"
            "\\row{\\cell{m\n\nno} | p}}\n\nAfter.}\n",
        ART "\\paginate(s){\\table{\\row{ab | \\cell{}}}\n\nAfter.}\n",
        ART "\\paginate(s){\\table{\\row(min-height:20mm){\\cell(rotation:90deg){ab cd} | x}}\n\n"
            "After.}\n",
        ART "\\paginate(s){\\list{\\item{ab cd}\\item{ef}}\n\nAfter.}\n",
        ART "\\paginate(s){\\figure{\\group(width:1in,height:1in){\\dot}\n\\caption{ab cd}}\n\n"
            "After.}\n",
        "\\paginate(s){Hello \\format(italic: true){world} there.}\n",
        "\\paginate(s){Hello \\block{x}\n\nworld there.}\n",
    };

    enum
    {
        ENTER,
        NAMED,
        PARAGRAPH_STYLE,
        LINE_BREAK,
        STRONG
    };

    static const struct
    {
        size_t source;
        int kind;
        size_t from;
        bool from_after;
        size_t to;
        bool to_after;
        const char *expected; /* Bytes the edit writes, in the source; NULL: refused. */
    } rows[] = {
        {0, ENTER, 5, true, 5, true, "{ab cd\\newline{} | ef}"},
        {0, ENTER, 5, false, 5, false, "{ab cd | \\newline{}ef}"},
        {0, ENTER, 0, false, 0, false, "{\\newline{}ab cd | ef}"},
        {0, ENTER, 9, true, 9, true, "\\cell{gh\\newline{}}"},
        {0, ENTER, 9, false, 11, true, "| \\newline{}\\strong{k}l}"},
        {0, ENTER, 13, false, 15, true, NULL},
        {1, ENTER, 2, false, 2, false, "\\cell{\\newline{}}"},
        {2, ENTER, 2, false, 2, false, "{ab\\newline{}\\space{}cd}"},
        {2, LINE_BREAK, 2, false, 2, false, "{ab\\newline{}\\space{}cd}"},
        {2, NAMED, 0, false, 2, true, "{\\format(accent){ab} cd}"},
        {0, NAMED, 0, false, 2, true, "{\\format(accent){ab} cd | ef}"},
        {0, NAMED, 7, false, 8, true, "\\cell{\\format(accent){g}h}"},
        {3, NAMED, 3, false, 5, true, "\\item{\\format(accent){ab} cd}"},
        {4, NAMED, 10, false, 12, true, "\\caption{\\format(accent){ab} cd}"},
        {0, PARAGRAPH_STYLE, 0, false, 5, true, NULL},
        {0, PARAGRAPH_STYLE, 7, false, 9, true, NULL},
        {3, PARAGRAPH_STYLE, 3, false, 8, true, NULL},
        {4, PARAGRAPH_STYLE, 10, false, 15, true, NULL},
        {5, STRONG, 0, false, 5, true, NULL},
        {6, STRONG, 0, false, 5, true, NULL},
    };

#undef ART
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
    {
        case_line = (int)row;
        const char *source = sources[rows[row].source];
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 2000, &policy, source,
                                           strlen(source), &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        litryn_live_edit_target a, b;
        CHECK(stop_target(session, rows[row].from, rows[row].from_after, &a));
        if (rows[row].to != rows[row].from || rows[row].to_after != rows[row].from_after)
        {
            CHECK(stop_target(session, rows[row].to, rows[row].to_after, &b));
            a.focus = b.anchor;
        }
        litryn_editor_command c = {.sequence = 1,
                                   .revision = litryn_editor_session_state(session).revision,
                                   .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                   .target = a,
                                   .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK};
        const int kind = rows[row].kind;
        if (kind == NAMED || kind == PARAGRAPH_STYLE)
        {
            c.kind = kind == NAMED ? LITRYN_EDITOR_TEXT_STYLE : LITRYN_EDITOR_PARAGRAPH_STYLE;
            c.format_visual = true;
            strcpy(c.style.bytes, "accent");
        }
        else if (kind == STRONG)
        {
            c.kind = LITRYN_EDITOR_SET_FORMAT;
            c.format_visual = true;
            c.wrapper = LITRYN_AUTHORED_WRAPPER_STRONG;
            c.wrapper_state = LITRYN_AUTHORED_EDIT_WRAPPER_ON;
        }
        else if (kind == LINE_BREAK)
        {
            c.action = LITRYN_LIVE_EDIT_REPLACE_RANGE;
            c.text = "\n";
            c.length = 1;
        }
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
        const bool committed = receipt.status == LITRYN_OK && receipt.update.committed;
        size_t length = 0;
        const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
        if (committed != (rows[row].expected != NULL) ||
            (committed && !strstr(bytes, rows[row].expected)))
        {
            fprintf(stderr, "cell edges: row %zu %s: %.*s\n", row,
                    committed ? "committed" : "refused", (int)length, bytes);
            CHECK(false);
        }
        if (committed)
        {
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        }
        else
        {
            CHECK(bytes_are(session, source));
        }
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts(
        "PASS Enter at a cell's edges, across a Strong, in an empty \\cell{} writes a line "
        "break, "
        "and in a turned cell; across a cell's paragraphs it refuses; named formats are written in "
        "containers and turned text; paragraph styles refuse; neighbours keep their outcomes");
    return true;
}

/* Cell text deletes like story text (LANGUAGE_12 §8) wherever its table is written: first in its
 * text, where it stands in a Paragraph, or on its own lines after other text, a standalone
 * construct. Each edit runs on both shapes with the same outcome and the same bytes, and each
 * committed one equals a cold compile. A range over a `|`, a written cell's braces or a row's end,
 * Enter over a selection in a cell, emptying a bare cell and a range from the text before the
 * table into a cell stay refused, the bytes kept. Logical offsets are the table's own: "ab cd" 0-5,
 * "ef" 5-7, "gh" 7-9, "i" 9, "jk" 10-12, "l" 12, "m" 13, "no" 14-16, "p" 16. */
static bool table_cell_deletion(void)
{
#define CELLS(a, b, c, d, e, f) \
    "\\table{\\row{" a " | " b "}\n\\row{\\cell{" c "} | " d "}\n\\row{\\cell{" e "} | " f "}}"
#define TABLE CELLS("ab cd", "ef", "gh", "i\\strong{jk}l", "m\n\nno", "p")

    static const struct
    {
        size_t from, to;      /* From `from`'s before side to `to`'s after side. */
        bool from_after;      /* A range from a stop's after side: across an edge. */
        const char *text;     /* The replacement; NULL: Enter over the range. */
        const char *expected; /* NULL: refused. */
    } rows[] = {
        {1, 2, false, "", CELLS("a cd", "ef", "gh", "i\\strong{jk}l", "m\n\nno", "p")},
        {0, 3, false, "", CELLS("cd", "ef", "gh", "i\\strong{jk}l", "m\n\nno", "p")},
        {6, 7, false, "", CELLS("ab cd", "e", "gh", "i\\strong{jk}l", "m\n\nno", "p")},
        {7, 8, false, "", CELLS("ab cd", "ef", "h", "i\\strong{jk}l", "m\n\nno", "p")},
        {9, 11, false, "", CELLS("ab cd", "ef", "gh", "\\strong{k}l", "m\n\nno", "p")},
        {11, 13, false, "", CELLS("ab cd", "ef", "gh", "i\\strong{j}", "m\n\nno", "p")},
        {14, 15, false, "", CELLS("ab cd", "ef", "gh", "i\\strong{jk}l", "m\n\no", "p")},
        {1, 2, false, "|", CELLS("a\\| cd", "ef", "gh", "i\\strong{jk}l", "m\n\nno", "p")},
        {1, 2, false, "XY", CELLS("aXY cd", "ef", "gh", "i\\strong{jk}l", "m\n\nno", "p")},
        /* Letters on both sides of a `|`, of a row's end and of a written cell's brace and `|`:
         * refused (Backspace and Delete at cells' edges: table_row_lines_deletion). */
        {4, 6, false, "", NULL},
        {6, 8, false, "", NULL},
        {8, 10, false, "", NULL},
        /* Enter over a selection in a bare cell and in a written one writes a line break, as one
         * typed there; the last letter of a bare cell deleted writes it `\cell{}`. */
        {1, 2, false, NULL,
         CELLS("a\\newline{}\\space{}cd", "ef", "gh", "i\\strong{jk}l", "m\n\nno", "p")},
        {7, 8, false, NULL, CELLS("ab cd", "ef", "\\newline{}h", "i\\strong{jk}l", "m\n\nno", "p")},
        {16, 17, false, "", CELLS("ab cd", "ef", "gh", "i\\strong{jk}l", "m\n\nno", "\\cell{}")},
    };

    static const char *const shapes[2] = {"\\paginate(s){", "\\paginate(s){Before.\n\n"};
    static const size_t shift[2] = {0, 7};
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
    {
        bool outcome[2];
        for (size_t shape = 0; shape < 2; ++shape)
        {
            char source[512], expected[512];
            snprintf(source, sizeof(source), "%s" TABLE "\n\nAfter.}\n", shapes[shape]);
            snprintf(expected, sizeof(expected), "%s%s\n\nAfter.}\n", shapes[shape],
                     rows[row].expected ? rows[row].expected : TABLE);
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1990, &policy, source,
                                               strlen(source), &session) == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            bool committed;
            CHECK(range_edit(session, rows[row].from + shift[shape], rows[row].from_after,
                             rows[row].to + shift[shape], !rows[row].from_after,
                             rows[row].text ? rows[row].text : "", !rows[row].text, 1, &committed));
            outcome[shape] = committed;
            if (committed != (rows[row].expected != NULL))
                fprintf(stderr, "table cell deletion: row %zu shape %zu %s\n", row, shape,
                        committed ? "committed" : "refused");
            CHECK(committed == (rows[row].expected != NULL));
            if (!bytes_are(session, expected))
            {
                size_t length = 0;
                const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
                fprintf(stderr, "table cell deletion: row %zu shape %zu wrote %.*s\n", row, shape,
                        (int)length, (const char *)bytes);
                CHECK(false);
            }
            if (committed)
            {
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            }
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count);
        }
        CHECK(outcome[0] == outcome[1]);
    }
    /* On its own lines after "Before." (0-7): a range from that text into the first cell, or
     * Backspace at the first cell's start, and Delete at the last cell's end before "After."
     * (24): refused. A collapsed Backspace at a cell's start refuses too. */
    {
        static const char source[] = "\\paginate(s){Before.\n\n" TABLE "\n\nAfter.}\n";
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1992, &policy, source,
                                           sizeof(source) - 1, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        /* Backspace at "ef"'s start (12), as the editor sends it at a paragraph's edge (a
         * collapsed DELETE_BACKWARD), Delete at "ab cd"'s end and at "ef"'s, before the next row,
         * and a selection from "d" to "e": refused and named, located in Source at the bytes
         * between the two texts (the first Text keeps its trailing space). Enter over a
         * selection from one cell into the next is refused and named too. */
        {
            static const struct
            {
                size_t from, to;
                bool after;
                litryn_live_edit_action action;
                const char *window, *mark; /* The located bytes lie in `window` and hold `mark`. */
            } named[] = {
                {12, 12, false, LITRYN_LIVE_EDIT_DELETE_BACKWARD, "cd | ef", "|"},
                {12, 12, true, LITRYN_LIVE_EDIT_DELETE_FORWARD, "cd | ef", "|"},
                {11, 13, false, LITRYN_LIVE_EDIT_REPLACE_RANGE, "d | e", "|"},
                {14, 14, true, LITRYN_LIVE_EDIT_DELETE_FORWARD, "ef}\n\\row{\\cell{gh", "\\row"}};

            litryn_live_edit_target a, b;
            litryn_editor_receipt receipt;
            /* The editor sends a collapsed Backspace there: no stop is adjacent across a cell's
             * edge (evaluated_preview.js deletionSelection). */
            {
                litryn_live_snapshot snap;
                litryn_native_edit_view geometry;
                litryn_native_edit_hit hit;
                CHECK(stop_target(session, 12, false, &a) &&
                      litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
                      litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK &&
                      litryn_native_edit_adjacent(snap.interaction, geometry.identity, a.anchor,
                                                  false, &hit) == LITRYN_OK &&
                      hit.outcome != LITRYN_NATIVE_EDIT_CARET);
            }
            for (size_t k = 0; k < sizeof(named) / sizeof(*named); ++k)
            {
                CHECK(stop_target(session, named[k].from, named[k].after, &a));
                if (named[k].to != named[k].from)
                {
                    CHECK(stop_target(session, named[k].to, true, &b));
                    a.focus = b.anchor;
                }
                litryn_editor_command across = {.sequence = 10 + k,
                                                .revision =
                                                    litryn_editor_session_state(session).revision,
                                                .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                                .target = a,
                                                .action = named[k].action};
                CHECK(litryn_editor_session_execute(session, &across, &receipt) == LITRYN_OK &&
                      receipt.status != LITRYN_OK && !receipt.update.committed &&
                      receipt.edit_refusal == LITRYN_LIVE_EDIT_REFUSAL_CELL_BOUNDARY &&
                      receipt.has_selection);
                const size_t at = (size_t)(strstr(source, named[k].window) - source);
                const size_t length = receipt.selection_to - receipt.selection_from;
                char located[64] = {0};
                CHECK(length && length < sizeof(located));
                memcpy(located, source + receipt.selection_from, length);
                CHECK(receipt.selection_from >= at &&
                      receipt.selection_to <= at + strlen(named[k].window) &&
                      strstr(located, named[k].mark));
                CHECK(bytes_are(session, source));
                /* Sent again under its sequence, as after a lost response: the same answer. */
                litryn_editor_receipt again;
                CHECK(litryn_editor_session_execute(session, &across, &again) == LITRYN_OK &&
                      again.replayed && again.status == receipt.status &&
                      again.edit_refusal == receipt.edit_refusal && again.has_selection &&
                      again.selection_from == receipt.selection_from &&
                      again.selection_to == receipt.selection_to);
            }
            CHECK(stop_target(session, 11, false, &a) && stop_target(session, 13, true, &b));
            a.focus = b.anchor;
            litryn_editor_command enter = {.sequence = 20,
                                           .revision =
                                               litryn_editor_session_state(session).revision,
                                           .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                           .target = a,
                                           .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK};
            CHECK(litryn_editor_session_execute(session, &enter, &receipt) == LITRYN_OK &&
                  receipt.status != LITRYN_OK &&
                  receipt.edit_refusal == LITRYN_LIVE_EDIT_REFUSAL_CELL_BOUNDARY &&
                  receipt.has_selection);
        }
        bool committed = true;
        CHECK(range_edit(session, 3, false, 9, true, "", false, 30, &committed) && !committed);
        CHECK(range_edit(session, 7, true, 7, false, "", false, 31, &committed) && !committed);
        CHECK(range_edit(session, 24, true, 24, false, "", false, 32, &committed) && !committed);
        litryn_live_edit_target caret;
        CHECK(stop_target(session, 12, false, &caret));
        litryn_editor_command c = {.sequence = 33,
                                   .revision = litryn_editor_session_state(session).revision,
                                   .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                   .target = caret,
                                   .action = LITRYN_LIVE_EDIT_DELETE_BACKWARD};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
              !(receipt.status == LITRYN_OK && receipt.update.committed));
        CHECK(bytes_are(session, source));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    /* Strong over "ab" of the first cell (Format → Strong) writes its wrapper in the cell alike in
     * both shapes, equal to cold (container_text_editing holds the other containers). */
    for (size_t shape = 0; shape < 2; ++shape)
    {
        char source[512];
        snprintf(source, sizeof(source), "%s" TABLE "\n\nAfter.}\n", shapes[shape]);
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1994, &policy, source,
                                           strlen(source), &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        litryn_live_edit_target a, b;
        CHECK(stop_target(session, shift[shape], false, &a) &&
              stop_target(session, shift[shape] + 2, true, &b));
        a.focus = b.anchor;
        litryn_editor_command c = {.sequence = 1,
                                   .revision = litryn_editor_session_state(session).revision,
                                   .kind = LITRYN_EDITOR_SET_FORMAT,
                                   .format_visual = true,
                                   .target = a,
                                   .wrapper = LITRYN_AUTHORED_WRAPPER_STRONG,
                                   .wrapper_state = LITRYN_AUTHORED_EDIT_WRAPPER_ON};
        litryn_editor_receipt receipt;
        litryn_result rr = litryn_editor_session_execute(session, &c, &receipt);
        CHECK(rr == LITRYN_OK && receipt.status == LITRYN_OK && receipt.update.committed);
        char strong[512];
        snprintf(strong, sizeof(strong), "%s%s\n\nAfter.}\n", shapes[shape],
                 CELLS("\\strong{ab} cd", "ef", "gh", "i\\strong{jk}l", "m\n\nno", "p"));
        CHECK(bytes_are(session, strong));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    /* A list written on its own lines after a paragraph: its items' text deletes as a list's
     * first in its text does. The marker takes three logical bytes: "ab cd" 10-15. */
    {
        static const char source[] = "\\paginate(s){Before.\n\n\\list{\\item{ab cd}\\item{ef}}\n"
                                     "\nAfter.}\n";
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1993, &policy, source,
                                           sizeof(source) - 1, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        bool committed = false;
        CHECK(range_edit(session, 11, false, 12, true, "", false, 1, &committed) && committed);
        CHECK(bytes_are(session, "\\paginate(s){Before.\n\n\\list{\\item{a cd}\\item{ef}}\n"
                                 "\nAfter.}\n"));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
#undef TABLE
#undef CELLS
    puts("PASS table cell text deletes alike first in its text and on its own lines, each equal "
         "to cold; ranges over a cell's edge refuse; Enter writes a line break, an emptied bare "
         "cell \\cell{}");
    return true;
}

/* Line breaks in turned cells (LANGUAGE_12 §8), turned a quarter, half over and three quarters, as
 * the session's default and as the worker runs it (plans, sections and pages reused and verified):
 * Enter inside the text writes `\newline{}`, the edit index's packet round-trips, Backspace at the
 * next line's start takes the break back, and Enter at the text's end writes one too, each equal
 * to cold. The empty turned line that last opens takes the caret, turned as the line before it,
 * and a key typed there lands, equal to cold; Backspace there refuses, as in an upright cell.
 * Logical offsets: "ab cd" 0-5. */
static bool turned_cell_breaks(void)
{
    static const char *const turns[3] = {"90deg", "180deg", "270deg"};
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries_elsewhere = true;
    for (size_t run = 0; run < 6; ++run)
    {
        case_line = (int)run;
        bool committed = false;
        char source[256];
        snprintf(source, sizeof(source),
                 "\\paginate(s){\\table{\\row{\\cell(rotation:%s){ab cd} | x}}\n\nAfter.}\n",
                 turns[run % 3]);
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        if (run >= 3)
        {
            policy.native = &worker;
        }
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 2010, &policy, source,
                                           strlen(source), &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        size_t length = 0;
        const char *bytes;
        /* Enter between "ab" and " cd". */
        litryn_live_edit_target at;
        CHECK(stop_target(session, 2, false, &at));
        litryn_editor_command enter = {.sequence = 1,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                       .target = at,
                                       .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &enter, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(strstr(bytes, "{ab\\newline{}\\space{}cd}"));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        CHECK(table_packet_round_trip(session));
        /* The caret that edit left stands on the next line, where a key lands. */
        litryn_live_edit_target caret;
        CHECK(settled_caret(session, &caret));
        litryn_editor_command key = {.sequence = 2,
                                     .revision = litryn_editor_session_state(session).revision,
                                     .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                     .target = caret,
                                     .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                     .text = "K",
                                     .length = 1};
        CHECK(litryn_editor_session_execute(session, &key, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(strstr(bytes, "{ab\\newline{}K\\space{}cd}") ||
              strstr(bytes, "{ab\\newline{}\\space{}Kcd}"));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        CHECK(structure_edit(session, STRUCTURE_BACKSPACE, 4, 4, 3, &committed) && committed);
        bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(strstr(bytes, "{ab\\newline{}\\space{}cd}"));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        /* Backspace before the next line's space takes the break back. */
        CHECK(structure_edit(session, STRUCTURE_BACKSPACE, 3, 3, 4, &committed) && committed);
        bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(!strstr(bytes, "\\newline"));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        /* Enter at the text's end, then a key at the caret that edit left, on the empty line. */
        litryn_live_snapshot snap;
        litryn_native_edit_view geometry;
        CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
              litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
        size_t last = 0;
        for (size_t i = 0; i < geometry.count * 2; ++i)
        {
            litryn_native_edit_stop stop;
            if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) ==
                    LITRYN_OK &&
                stop.target == at.target && stop.logical > last)
            {
                last = stop.logical;
            }
        }
        CHECK(stop_target(session, last, true, &at));
        enter.sequence = 5;
        enter.revision = litryn_editor_session_state(session).revision;
        enter.target = at;
        CHECK(litryn_editor_session_execute(session, &enter, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(strstr(bytes, "cd\\newline{}}"));
        CHECK(table_packet_round_trip(session));
        /* The empty turned line it opens holds the caret that edit left, turned as the line
         * before it is (its hard-line cell bent), and the next key lands there. */
        CHECK(settled_caret(session, &caret));
        CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
              litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
        {
            /* A stop's cell is its id halved (litryn_native_edit_stop_ends). */
            const size_t at_cell = (size_t)caret.anchor / 2;
            litryn_native_edit_cell cell;
            CHECK(litryn_native_edit_read_cell(snap.interaction, at_cell, &cell) == LITRYN_OK &&
                  cell.kind == LITRYN_NATIVE_EDIT_HARDLINE && cell.bent);
            litryn_native_edit_bend bend, before;
            CHECK(litryn_native_edit_bend_get(snap.interaction, at_cell, &bend) == LITRYN_OK);
            /* The nearest bent cell before it, the last cluster of the text's line: the same
             * turn (one rigid map for the cell's block), whatever its anchor. */
            size_t prior = at_cell;
            bool bent = false;
            while (!bent && prior-- > 0)
            {
                CHECK(litryn_native_edit_read_cell(snap.interaction, prior, &cell) == LITRYN_OK);
                bent = cell.bent;
            }
            CHECK(bent &&
                  litryn_native_edit_bend_get(snap.interaction, prior, &before) == LITRYN_OK &&
                  !memcmp(bend.axes, before.axes, sizeof(bend.axes)));
            for (int k = 0; k < 2; ++k)
            {
                const litryn_i64 x = cell.left + k * (INT64_C(3) << 32), y = cell.top;
                litryn_i64 p[2], q[2];
                CHECK(litryn_turn_point(bend.axes, bend.place, bend.anchor, x, y, p) == LITRYN_OK &&
                      litryn_turn_point(before.axes, before.place, before.anchor, x, y, q) ==
                          LITRYN_OK &&
                      p[0] == q[0] && p[1] == q[1]);
            }
        }
        /* Backspace there removes the break (cell_empty_line_backspace); a key types there. */
        CHECK(settled_caret(session, &caret));
        key.sequence = 8;
        key.revision = litryn_editor_session_state(session).revision;
        key.target = caret;
        key.text = "S";
        CHECK(litryn_editor_session_execute(session, &key, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(strstr(bytes, "cd\\newline{}S}"));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        CHECK(table_packet_round_trip(session));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS Enter in cells turned a quarter, half over and three quarters writes \\newline{} "
         "inside the text and at its end, where the empty turned line takes the caret and the next "
         "key, Backspace takes it back: as the session's default and as the worker runs it, equal "
         "to cold");
    return true;
}

/* Inline pictures in turned cells (LANGUAGE_12 §8), as the session's default and as the worker
 * runs it: a key typed beside a picture in a quarter-turned cell, the picture removed by Backspace
 * after it, a half-turned cell's picture made taller and a quarter-turned one's wider in Source
 * (its line deeper across the cell and the cell's measure longer), each equal to cold and the
 * complete search. */
static bool turned_cell_pictures(void)
{
#define TP_PICTURE(width, height) "\\group(width:" width ",height:" height "){\\mark}"
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt,"
        "space-after:0pt)\n"
        "\\document(style:basic)\n"
        "\\artwork(mark){\\rectangle(x:0in,y:0in,width:0.25in,height:0.2in)}\n"
        "\\paginate(s,width:4in,height:4in,margin:0.25in){\\table(column-widths:[1in,1fr]){"
        "\\row{a | \\cell(rotation:90deg){Lead " TP_PICTURE(
            "0.25in", "0.2in") " tail}}\n"
                               "\\row{b | \\cell(rotation:180deg){Up " TP_PICTURE(
                                   "0.25in", "0.2in") " side}}}\n\n"
                                                      "After.}\n";
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries_elsewhere = true;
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
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1961, &policy, source,
                                           sizeof(source) - 1, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(equals_cold(session, &report) && equals_reference(session, &report));
        /* "a" 0-1, "Lead " 1-6, the picture 6-9 (one U+FFFC), " tail" 9-14: a key after "L". */
        CHECK(type_at(session, 2, 0, "X", 1));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        size_t length = 0;
        CHECK(strstr((const char *)litryn_editor_session_bytes(session, &length),
                     "{LXead \\group(width:0.25in"));
        CHECK(equals_cold(session, &report));
        /* Backspace after the picture, now 7-10: its whole command, one space kept. */
        CHECK(delete_adjacent(session, 10, true, false, 7, false, 2));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(strstr((const char *)litryn_editor_session_bytes(session, &length),
                     "rotation:90deg){LXead tail}"));
        CHECK(equals_cold(session, &report));
        CHECK(table_source_edit(session, "{LXead tail}",
                                "{LXead " TP_PICTURE("0.6in", "0.2in") " tail}", 3, &report));
        CHECK(equals_reference(session, &report));
        CHECK(table_source_edit(session, "{Up " TP_PICTURE("0.25in", "0.2in"),
                                "{Up " TP_PICTURE("0.25in", "0.5in"), 4, &report));
        CHECK(equals_reference(session, &report));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
#undef TP_PICTURE
    puts("PASS inline pictures in turned cells under typing beside them, one removed by Backspace, "
         "made wider and taller, each equal to cold and the complete search");
    return true;
}

/* Whether a deletion from `caret` (forward or backward) spans to a stop, as the page asks before
 * it sends a collapsed key. */
static bool deletion_spans(litryn_editor_session *session, litryn_live_edit_target caret,
                           bool forward)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    litryn_native_edit_hit hit;
    return litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
           litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK &&
           litryn_native_edit_adjacent(snap.interaction, geometry.identity, caret.anchor, forward,
                                       &hit) == LITRYN_OK &&
           hit.outcome == LITRYN_NATIVE_EDIT_CARET;
}

/* Backspace at `caret` as the page sends it: over the cluster the stop before it ends
 * (litryn_native_edit_adjacent), or, where it finds none, as a collapsed deletion the planner
 * decides. */
static bool preview_backspace(litryn_editor_session *session, litryn_live_edit_target caret,
                              litryn_u64 sequence, litryn_editor_command *out)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    litryn_native_edit_hit hit;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK &&
          litryn_native_edit_adjacent(snap.interaction, geometry.identity, caret.anchor, false,
                                      &hit) == LITRYN_OK);
    *out = (litryn_editor_command){.sequence = sequence,
                                   .revision = litryn_editor_session_state(session).revision,
                                   .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                   .target = caret,
                                   .action = LITRYN_LIVE_EDIT_DELETE_BACKWARD};
    if (hit.outcome == LITRYN_NATIVE_EDIT_CARET)
    {
        out->target.focus = hit.stop.id;
        out->action = LITRYN_LIVE_EDIT_REPLACE_RANGE;
    }
    return true;
}

/* Backspace on the empty line a break at a cell's text end opens (LANGUAGE "Tables"): Enter there
 * writes `\\newline{}` and leaves the caret on the new line; Backspace at it removes that break, as
 * Backspace at a line's start removes the break before it elsewhere, in a bare and a written
 * upright cell and in cells turned a quarter, half over and three quarters, as the session's
 * default and as the worker runs it, each equal to cold. The caret it leaves at the text's end
 * takes the next Backspace, deleting the last letter; Backspace at the cell's start still refuses.
 */
static bool cell_empty_line_backspace(void)
{
    static const char *const cells[5] = {"ab cd", "\\cell{ab cd}", "\\cell(rotation:90deg){ab cd}",
                                         "\\cell(rotation:180deg){ab cd}",
                                         "\\cell(rotation:270deg){ab cd}"};
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries_elsewhere = true;
    for (size_t run = 0; run < 10; ++run)
    {
        case_line = (int)run;
        char source[256], broken[256], shortened[256];
        snprintf(source, sizeof(source), "\\paginate(s){\\table{\\row{%s | x}}\n\nAfter.}\n",
                 cells[run % 5]);
        snprintf(broken, sizeof(broken), "%s", source);
        char *end = strstr(broken, "cd") + 2;
        memmove(end + 10, end, strlen(end) + 1);
        memcpy(end, "\\newline{}", 10);
        snprintf(shortened, sizeof(shortened), "%s", source);
        end = strstr(shortened, "cd") + 1;
        memmove(end, end + 1, strlen(end + 1) + 1);
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        if (run >= 5)
        {
            policy.native = &worker;
        }
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 2012, &policy, source,
                                           strlen(source), &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        /* Enter after "cd", the cell text's last stop (logical 5). */
        litryn_live_edit_target at;
        CHECK(stop_target(session, 5, true, &at));
        litryn_editor_command enter = {.sequence = 1,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                       .target = at,
                                       .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &enter, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(bytes_are(session, broken));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        /* Backspace at the caret Enter left, on the empty line. Delete there finds no stop to
         * span to: the page sends it collapsed, and it refuses at the cell's end, bytes kept. */
        litryn_live_edit_target caret;
        CHECK(settled_caret(session, &caret));
        CHECK(!deletion_spans(session, caret, true));
        litryn_editor_command forward = {.sequence = 2,
                                         .revision = litryn_editor_session_state(session).revision,
                                         .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                         .target = caret,
                                         .action = LITRYN_LIVE_EDIT_DELETE_FORWARD};
        CHECK(litryn_editor_session_execute(session, &forward, &receipt) == LITRYN_OK &&
              !receipt.update.committed && bytes_are(session, broken));
        litryn_editor_command back;
        CHECK(preview_backspace(session, caret, 3, &back));
        CHECK(litryn_editor_session_execute(session, &back, &receipt) == LITRYN_OK);
        if (receipt.status != LITRYN_OK || !receipt.update.committed)
        {
            fprintf(stderr, "empty cell line: run %zu status %u refusal %u target %zu anchor %zu\n",
                    run, (unsigned)receipt.status, receipt.edit_refusal, caret.target,
                    caret.anchor);
            CHECK(false);
        }
        CHECK(bytes_are(session, source));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        CHECK(table_packet_round_trip(session));
        /* The caret it leaves, at the text's end, takes the next Backspace. */
        CHECK(settled_caret(session, &caret));
        CHECK(preview_backspace(session, caret, 4, &back));
        CHECK(litryn_editor_session_execute(session, &back, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(bytes_are(session, shortened));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        /* Backspace at the cell's start joins nothing. */
        CHECK(stop_target(session, 0, false, &at));
        CHECK(preview_backspace(session, at, 5, &back));
        CHECK(litryn_editor_session_execute(session, &back, &receipt) == LITRYN_OK &&
              !receipt.update.committed && bytes_are(session, shortened));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    /* An empty first line (a text starting with its break), in a cell and in a paragraph after
     * another: Backspace and Delete from its stop span to nothing, so the page sends them collapsed
     * as before and the planner decides; Backspace at the line after it spans back over the break
     * to that stop and removes the break, equal to cold. */
    static const char *const leading[2] = {
        "\\paginate(s){\\table{\\row{\\cell{\\newline{}ab} | x}}\n\nAfter.}\n",
        "\\paginate(s){Before.\n\n\\newline{}ab}\n"};
    for (size_t k = 0; k < 2; ++k)
    {
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 2013, &policy, leading[k],
                                           strlen(leading[k]), &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        litryn_live_snapshot snap;
        litryn_native_edit_view geometry;
        CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
              litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
        /* The empty line's hard-line stop, and the stop before the first cluster after it. */
        size_t empty = SIZE_MAX, first = SIZE_MAX, text = SIZE_MAX;
        for (size_t i = 0; i < geometry.count * 2 && first == SIZE_MAX; ++i)
        {
            litryn_native_edit_stop stop;
            litryn_native_edit_cell cell;
            if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) !=
                    LITRYN_OK ||
                litryn_native_edit_read_cell(snap.interaction, i / 2, &cell) != LITRYN_OK ||
                cell.kind != LITRYN_NATIVE_EDIT_HARDLINE)
            {
                continue;
            }
            for (size_t j = 0; j < geometry.count * 2 && first == SIZE_MAX; ++j)
            {
                litryn_native_edit_stop next;
                litryn_native_edit_cell after;
                if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, j, &next) ==
                        LITRYN_OK &&
                    litryn_native_edit_read_cell(snap.interaction, j / 2, &after) == LITRYN_OK &&
                    after.kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER && next.target == stop.target &&
                    next.logical == stop.logical + 1 && !next.after)
                {
                    empty = i;
                    first = j;
                    text = stop.target;
                }
            }
        }
        CHECK(empty != SIZE_MAX && first != SIZE_MAX);
        litryn_live_edit_target at = {.epoch = snap.epoch,
                                      .generation = snap.generation,
                                      .revision = snap.revision,
                                      .attempt = snap.attempt,
                                      .publication = snap.publication,
                                      .evaluation = geometry.identity.evaluation,
                                      .resources = geometry.identity.resources,
                                      .target = text,
                                      .anchor = empty,
                                      .focus = empty};
        CHECK(!deletion_spans(session, at, false) && !deletion_spans(session, at, true));
        at.anchor = at.focus = first;
        CHECK(deletion_spans(session, at, false));
        litryn_editor_command back;
        litryn_editor_receipt receipt;
        CHECK(preview_backspace(session, at, 1, &back) && back.target.focus == empty);
        CHECK(litryn_editor_session_execute(session, &back, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        char joined[128];
        snprintf(joined, sizeof(joined), "%s", leading[k]);
        char *mark = strstr(joined, "\\newline{}");
        memmove(mark, mark + 10, strlen(mark + 10) + 1);
        CHECK(bytes_are(session, joined));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS Backspace on the empty line Enter opens at a cell's text end removes the break, in "
         "bare, written and turned cells, as the session's default and as the worker runs it, "
         "equal to cold");
    return true;
}

/* Links and row spans in turned cells (LANGUAGE_12 §8), as the session's default and as the worker
 * runs it: a key typed into a link in a cell turned a quarter and one turned half over, into a
 * quarter-turned cell spanning two rows (which a longer line deepens past them) and beside it,
 * and the span removed: each equal to cold and to the complete search. Logical offsets before
 * the keys: "see " 0-4, "the site" 4-12, "go " 12-15, "there" 15-20, "Spanning" 20-28; each key
 * moves the later ones by one. */
static bool turned_links_and_spans(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt,"
        "space-after:0pt)\n"
        "\\document(style:basic)\n"
        "\\paginate(s){\\table(row-rule:black){\\row{\\cell(rotation:90deg){see "
        "\\link(\"https://example.org\"){the site}} | \\cell(rotation:180deg){go "
        "\\link(\"https://example.org/b\"){there}} | \\cell(rotation:90deg,row-span:2){Spanning}}\n"
        "\\row{a | b}}\n\nAfter.}\n";
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries_elsewhere = true;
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
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 2011, &policy, source,
                                           sizeof(source) - 1, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(equals_cold(session, &report) && equals_reference(session, &report));
        CHECK(table_packet_round_trip(session));

        static const struct
        {
            size_t at;
            const char *written;
        } keys[] = {{6, "{thXe site}"}, {18, "{thYere}"}, {25, "{SpaZnning}"}};

        for (size_t k = 0; k < sizeof(keys) / sizeof(keys[0]); ++k)
        {
            CHECK(type_at(session, keys[k].at, 0, k == 0 ? "X" : k == 1 ? "Y" : "Z", 1 + k));
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            size_t length = 0;
            CHECK(strstr((const char *)litryn_editor_session_bytes(session, &length),
                         keys[k].written));
            CHECK(equals_cold(session, &report) && equals_reference(session, &report));
        }
        CHECK(table_source_edit(session, "{SpaZnning}", "{Spanning down past both rows}", 4,
                                &report));
        CHECK(equals_reference(session, &report));
        CHECK(table_source_edit(session,
                                ",row-span:2){Spanning down past both rows}}\n\\row{a | b}",
                                "){Spanning down past both rows}}\n\\row{a | b | c}", 5, &report));
        CHECK(equals_reference(session, &report));
        CHECK(table_packet_round_trip(session));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    /* A quarter-turned cell of two paragraphs is set at its widest line, over both: keys typed
     * into the shorter until it is the wider change the measure its untouched sibling is set at,
     * each equal to cold and to the complete search. "Short." 0-6, "Longer one." 6-17. */
    static const char two[] = "\\paginate(s){\\table{\\row{\\cell(rotation:90deg){Short.\n\n"
                              "Longer one.} | x}}\n\nAfter.}\n";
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
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 2012, &policy, two,
                                           sizeof(two) - 1, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(equals_cold(session, &report) && equals_reference(session, &report));
        for (size_t k = 0; k < 8; ++k)
        {
            CHECK(type_at(session, 0, 0, "W", 1 + k));
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            CHECK(equals_cold(session, &report) && equals_reference(session, &report));
        }
        size_t length = 0;
        CHECK(
            strstr((const char *)litryn_editor_session_bytes(session, &length), "{WWWWWWWWShort."));
        CHECK(table_packet_round_trip(session));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS links and row spans in turned cells under typing, a spanning cell deepened and its "
         "span removed, a two-paragraph cell's shorter paragraph made its widest, each equal to "
         "cold and the complete search");
    return true;
}

/* Deletion in turned cells (LANGUAGE_12 §8), the Tables example's gauges table as written, first
 * in its text and on its own lines after a paragraph: a letter of a heading turned a quarter and
 * of one turned three quarters, of the cell turned half over and of an upright cell, each equal to
 * cold and alike in both shapes; ranges with letters on both sides of a turned cell's edge, and
 * Backspace at its start (refused and named), refused. Logical offsets are the table's own: "Watch"
 * 0-5, "North pier" 5-15, "Outer wall" 15-25, "Inner basin" 25-36, "First" 36-41, "2.1 m" 41-46,
 * ..., "off" 72-75. */
static bool turned_cell_deletion(void)
{
#define GAUGE_DECLARATIONS \
    "\\let(ink: (r: 32, g: 40, b: 52), hairline: (paint: ink, width: 0.5pt))\n" \
    "\\style(basic, font-family: \"Tinos\", font-size: 10pt, leading: 13pt, space-after: 5pt)\n" \
    "\\document(style: basic, size: a5, margin: 18mm)\n" \
    "\\style(table-head, font-weight: 700, stroke: (top: (paint: ink, width: 1pt), bottom: " \
    "hairline))\n"
#define GAUGES(north, inner, first, off) \
    "\\table(gauges, column-widths: [1fr, 14mm, 14mm, 14mm], header-rows: 1, header-style: " \
    "table-head,\n    row-rule: hairline, column-rule: hairline){\n" \
    "  \\row(min-height: 24mm){Watch | \\cell(rotation: 90deg){" north "} | \\cell(rotation: " \
    "90deg){Outer wall} | \\cell(rotation: 270deg){" inner "}}\n" \
    "  \\row{First | " first " | 2.4 m | 1.8 m}\n" \
    "  \\row{Middle | 1.6 m | 1.9 m | \\cell(rotation: 180deg){" off "}}\n" \
    "  \\row{Morning | 0.9 m | 1.1 m | 0.7 m}\n" \
    "  \\caption{Gauges along the wall.}\n}"
#define WRITTEN GAUGES("North pier", "Inner basin", "2.1 m", "off")

    static const struct
    {
        size_t from, to;
        bool across;
        const char *expected;
    } rows[] = {
        {5, 6, false, GAUGES("orth pier", "Inner basin", "2.1 m", "off")},
        {30, 36, false, GAUGES("North pier", "Inner", "2.1 m", "off")},
        {72, 73, false, GAUGES("North pier", "Inner basin", "2.1 m", "ff")},
        {42, 43, false, GAUGES("North pier", "Inner basin", "21 m", "off")},
        {4, 6, false, NULL},
        {24, 26, false, NULL},
        {5, 5, true, NULL},
        {25, 25, true, NULL},
    };

    static const char *const shapes[2] = {"\\paginate(gauges){", "\\paginate(gauges){Before.\n\n"};
    static const size_t shift[2] = {0, 7};
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
    {
        for (size_t shape = 0; shape < 2; ++shape)
        {
            char source[2048], expected[2048];
            snprintf(source, sizeof(source), GAUGE_DECLARATIONS "%s" WRITTEN "\n}\n",
                     shapes[shape]);
            snprintf(expected, sizeof(expected), GAUGE_DECLARATIONS "%s%s\n}\n", shapes[shape],
                     rows[row].expected ? rows[row].expected : WRITTEN);
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1991, &policy, source,
                                               strlen(source), &session) == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            bool committed;
            if (rows[row].across)
            {
                /* Backspace at a turned cell's start, as the editor sends it there. */
                litryn_live_edit_target caret;
                CHECK(stop_target(session, rows[row].from + shift[shape], false, &caret));
                litryn_editor_command c = {.sequence = 1,
                                           .revision =
                                               litryn_editor_session_state(session).revision,
                                           .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                           .target = caret,
                                           .action = LITRYN_LIVE_EDIT_DELETE_BACKWARD};
                litryn_editor_receipt receipt;
                CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
                committed = receipt.status == LITRYN_OK && receipt.update.committed;
                CHECK(committed || receipt.edit_refusal == LITRYN_LIVE_EDIT_REFUSAL_CELL_BOUNDARY);
            }
            else
            {
                CHECK(range_edit(session, rows[row].from + shift[shape], false,
                                 rows[row].to + shift[shape], true, "", false, 1, &committed));
            }
            if (committed != (rows[row].expected != NULL) || !bytes_are(session, expected))
            {
                size_t length = 0;
                const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
                fprintf(stderr, "turned cell deletion: row %zu shape %zu %s: %.*s\n", row, shape,
                        committed ? "committed" : "refused", (int)length, (const char *)bytes);
                CHECK(false);
            }
            if (committed)
            {
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            }
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count);
        }
    }

    /* Format over turned text: Emphasis is written in a cell turned a quarter, and a strike in a
     * cell turned a quarter, three quarters or half over, drawn turned with its text, as in an
     * upright cell beside them; each equal to cold. */
    static const struct
    {
        structure_op op;
        size_t from, to;
        const char *expected;
    } formats[] = {
        {STRUCTURE_EMPHASIS, 5, 7, GAUGES("\\emph{No}rth pier", "Inner basin", "2.1 m", "off")},
        {STRUCTURE_STRIKE, 5, 7, GAUGES("\\strike{No}rth pier", "Inner basin", "2.1 m", "off")},
        {STRUCTURE_STRIKE, 25, 27, GAUGES("North pier", "\\strike{In}ner basin", "2.1 m", "off")},
        {STRUCTURE_STRIKE, 72, 74, GAUGES("North pier", "Inner basin", "2.1 m", "\\strike{of}f")},
        {STRUCTURE_STRIKE, 41, 44, GAUGES("North pier", "Inner basin", "\\strike{2.1} m", "off")},
    };

    for (size_t row = 0; row < sizeof(formats) / sizeof(*formats); ++row)
    {
        for (size_t shape = 0; shape < 2; ++shape)
        {
            char source[2048], expected[2048];
            snprintf(source, sizeof(source), GAUGE_DECLARATIONS "%s" WRITTEN "\n}\n",
                     shapes[shape]);
            snprintf(expected, sizeof(expected), GAUGE_DECLARATIONS "%s%s\n}\n", shapes[shape],
                     formats[row].expected ? formats[row].expected : WRITTEN);
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1997, &policy, source,
                                               strlen(source), &session) == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            bool committed;
            CHECK(structure_edit(session, formats[row].op, formats[row].from + shift[shape],
                                 formats[row].to + shift[shape], 1, &committed));
            CHECK(committed == (formats[row].expected != NULL) && bytes_are(session, expected));
            if (committed)
            {
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            }
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count);
        }
    }
#undef WRITTEN
#undef GAUGES
#undef GAUGE_DECLARATIONS
    puts("PASS letters delete in cells turned a quarter, three quarters and half over and in an "
         "upright cell beside them, alike in both shapes and each equal to cold; Backspace over a "
         "turned cell's edge refuses; Emphasis and a strike are written in turned text");
    return true;
}

/* A table written as the Tables example writes its tables, each row and its caption on their own
 * lines (standalone constructs in the table's body), first in its text and on its own lines after a
 * paragraph. Logical offsets are the table's own: "ab cd" 0-5, "ef" 5-7, "gh" 7-9, "ij" 9-11, then
 * the caption's read-only label, "Cap tion." 20-29. Letters delete in a bare and a written cell,
 * each equal to cold, alike in both shapes, and line breaks typed over a selection are written
 * `\\newline{}` as in any cell; Enter over a selection, a range over a `|` with letters on both
 * sides, a range from a row into the caption and the collapsed Backspace and Delete the editor
 * sends at a cell's edges are refused, the bytes kept. */
static bool table_row_lines_deletion(void)
{
#define ROWS(a, b) \
    "\\table{\n  \\row{" a " | ef}\n  \\row{\\cell{" b "} | ij}\n  \\caption{Cap tion.}\n}"

    static const struct
    {
        size_t from, to;
        unsigned kind;        /* 0 range replaced by text, 1 Enter, 2 Backspace, 3 Delete. */
        const char *text;     /* The replacement. */
        const char *expected; /* NULL: refused. */
    } rows[] = {
        {1, 2, 0, "", ROWS("a cd", "gh")},
        {7, 8, 0, "", ROWS("ab cd", "h")},
        {1, 3, 0, "X", ROWS("aXcd", "gh")},
        {1, 2, 1, "", ROWS("a\\newline{}\\space{}cd", "gh")},
        {7, 8, 1, "", ROWS("ab cd", "\\newline{}h")},
        {1, 2, 0, "x\n\ny", ROWS("ax\\newline{}\\newline{}y cd", "gh")},
        {1, 2, 0, "x\ny", ROWS("ax\\newline{}y cd", "gh")},
        {4, 6, 0, "", NULL},
        {10, 21, 0, "", NULL},
        {5, 5, 2, "", NULL},
        {7, 7, 2, "", NULL},
        {5, 5, 3, "", NULL},
        {11, 11, 3, "", NULL},
    };

    static const char *const shapes[2] = {"\\paginate(s){", "\\paginate(s){Before.\n\n"};
    static const size_t shift[2] = {0, 7};
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
    {
        for (size_t shape = 0; shape < 2; ++shape)
        {
            char source[512], expected[512];
            snprintf(source, sizeof(source), "%s" ROWS("ab cd", "gh") "\n\nAfter.}\n",
                     shapes[shape]);
            snprintf(expected, sizeof(expected), "%s%s\n\nAfter.}\n", shapes[shape],
                     rows[row].expected ? rows[row].expected : ROWS("ab cd", "gh"));
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1995, &policy, source,
                                               strlen(source), &session) == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            litryn_live_edit_target a, b;
            const size_t from = rows[row].from + shift[shape], to = rows[row].to + shift[shape];
            const bool collapsed = rows[row].kind >= 2;
            CHECK(stop_target(session, from, collapsed && rows[row].kind == 3, &a));
            if (!collapsed)
            {
                CHECK(stop_target(session, to, true, &b));
                a.focus = b.anchor;
            }
            litryn_editor_command c = {.sequence = 1,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                       .target = a,
                                       .action =
                                           rows[row].kind == 1   ? LITRYN_LIVE_EDIT_PARAGRAPH_BREAK
                                           : rows[row].kind == 2 ? LITRYN_LIVE_EDIT_DELETE_BACKWARD
                                           : rows[row].kind == 3 ? LITRYN_LIVE_EDIT_DELETE_FORWARD
                                                                 : LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                       .text = rows[row].kind ? NULL : rows[row].text,
                                       .length = rows[row].kind ? 0 : strlen(rows[row].text)};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
            const bool committed = receipt.status == LITRYN_OK && receipt.update.committed;
            if (committed != (rows[row].expected != NULL) || !bytes_are(session, expected))
            {
                size_t length = 0;
                const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
                fprintf(stderr, "row lines deletion: row %zu shape %zu %s: %.*s\n", row, shape,
                        committed ? "committed" : "refused", (int)length, (const char *)bytes);
                CHECK(false);
            }
            if (committed)
            {
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            }
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count);
        }
    }
#undef ROWS
    puts("PASS a table whose rows stand on their own lines: letters delete in its cells alike "
         "first in its text and after a paragraph, each equal to cold; Enter, ranges over a | or "
         "into the caption and Backspace and Delete at cells' edges refuse alike");
    return true;
}

/* One Undo (or Redo) command, prepared, equal to cold. */
static bool undo_step(litryn_editor_session *session, size_t sequence, bool redo,
                      litryn_live_report *report)
{
    litryn_editor_command c = {.sequence = sequence,
                               .revision = litryn_editor_session_state(session).revision,
                               .kind = redo ? LITRYN_EDITOR_REDO : LITRYN_EDITOR_UNDO};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    CHECK(litryn_editor_session_prepare(session, report) == LITRYN_OK &&
          report->status == LITRYN_OK && report->phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, report));
    return true;
}

/* The editor worker's own policy (cli/editor_worker.c): plans, sections and glyph runs reused,
 * pages reused without verification, retained bytes on their own allocator, queries answered by
 * the inspection module; `verify` checks each page reused against a fresh one instead. */
static litryn_live_native_policy worker_policy(bool verify)
{
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse =
        verify ? LITRYN_PUBLICATION_REUSE_VERIFY : LITRYN_PUBLICATION_REUSE_ON;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries_elsewhere = true;
    return worker;
}

/* Outline wraps across a frame's columns (W3): an ellipse's in the first of two columns and a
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
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1996, &policy, source,
                                           sizeof(source) - 1, &session) == LITRYN_OK);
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
         * each; a line has no outline to follow, and its Wrap is refused with nothing written. */
        CHECK(wrap_command(session, 10, "bounds", sequence++, &report));
        size_t at = 0;
        CHECK(strstr((const char *)litryn_editor_session_bytes(session, &at),
                     "fill:black,wrap:bounds,wrap-gap:2mm"));
        CHECK(wrap_command(session, 10, "outline", sequence++, &report));
        {
            litryn_editor_command refused = {.sequence = sequence++,
                                             .revision =
                                                 litryn_editor_session_state(session).revision,
                                             .kind = LITRYN_EDITOR_GRAPHIC_LINE,
                                             .furniture_field = 10,
                                             .text = "outline",
                                             .length = 7};
            snprintf(refused.style.bytes, sizeof(refused.style.bytes), "%s", "#3");
            CHECK(litryn_editor_session_execute(session, &refused, &receipt) == LITRYN_OK &&
                  receipt.status != LITRYN_OK && !receipt.update.committed);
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
    CHECK(litryn_editor_session_create(litryn_allocator_system(), 7, &policy, (const char *)source,
                                       length, &cold) == LITRYN_OK);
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

/* An image's outline wrap (LANGUAGE_12 §5) follows its file's alpha, traced when the session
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
    worker.queries_elsewhere = true;
    for (int mode = 0; mode < 2; ++mode)
    {
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        if (mode)
        {
            policy.native = &worker;
        }
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create(litryn_allocator_system(), 1999, &policy, source,
                                           sizeof(source) - 1, &session) == LITRYN_OK);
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
             "wrap-side: both, wrap-gap: 1.5mm)",
             star_end + strlen("wrap-gap: 1.5mm)"));
    /* Each a source edit, the next its Undo; the gap's Undo is redone and undone again. */
    static const char *const edits[][2] = {
        {"height: 30mm, fill: sand, wrap: bounds,", "height: 30mm, fill: sand, wrap: jump,"},
        {"sand, wrap: bounds,\n             wrap-gap: 3mm)",
         "sand, wrap: bounds,\n             wrap-gap: 12pt)"},
        {"\\rectangle(x: 60mm, y: 40mm", "\\rectangle(x: 4in, y: 40mm"},
        {"wrap: bounds,\n           wrap-side: both, wrap-gap: 1.5mm)",
         "wrap: bounds, wrap-gap: 1.5mm)"},
        {"\\group(x: 98mm, y: 80mm, width: 32mm,", "\\group(x: 104.35mm, y: 80mm, width: 25.65mm,"},
        {"y: 103mm, fill: weed, wrap: outline,", "y: 103mm, fill: weed, wrap: bounds,"},
    };
    static test_allocation tracking[65536];
    for (int mode = 0; mode < 2; ++mode)
    {
        litryn_live_native_policy worker = worker_policy(false);
        memset(tracking, 0, sizeof(tracking));
        test_allocator_state memory = {.tracking = tracking, .tracking_capacity = 65536};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        if (mode)
        {
            policy.native = &worker;
        }
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1997, &policy, source,
                                           strlen(source), &session) == LITRYN_OK);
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

/* Backspace or Delete from the stop `stop` of `caret`'s snapshot, as the hosts send it
 * (evaluated_preview.js deletionSelection): the range to the adjacent stop where the caret has a
 * same-target neighbour, else the collapsed action. Whether it committed; a refusal keeps the
 * bytes. */
static bool key_delete(litryn_editor_session *session, litryn_live_edit_target caret, bool forward,
                       size_t sequence, bool *committed)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    litryn_native_edit_hit hit;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK &&
          litryn_native_edit_adjacent(snap.interaction, geometry.identity, caret.anchor, forward,
                                      &hit) == LITRYN_OK);
    litryn_editor_command c = {.sequence = sequence,
                               .revision = litryn_editor_session_state(session).revision,
                               .kind = LITRYN_EDITOR_VISUAL_EDIT,
                               .target = caret};
    if (hit.outcome == LITRYN_NATIVE_EDIT_CARET)
    {
        c.target.focus = hit.stop.id;
        c.action = LITRYN_LIVE_EDIT_REPLACE_RANGE;
    }
    else
    {
        c.action = forward ? LITRYN_LIVE_EDIT_DELETE_FORWARD : LITRYN_LIVE_EDIT_DELETE_BACKWARD;
    }
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
    char before[1024];
    CHECK(length < sizeof(before));
    memcpy(before, bytes, length);
    before[length] = 0;
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
    *committed = receipt.status == LITRYN_OK && receipt.update.committed;
    if (!*committed)
    {
        CHECK(bytes_are(session, before));
    }
    return true;
}

/* The logical place of the caret an edit left (its relocated stop). */
static bool caret_logical(litryn_editor_session *session, size_t *out)
{
    litryn_live_edit_target caret;
    CHECK(settled_caret(session, &caret));
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    litryn_native_edit_stop stop;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK &&
          litryn_native_edit_stop_get(snap.interaction, geometry.identity, caret.anchor, &stop) ==
              LITRYN_OK);
    *out = stop.logical;
    return true;
}

/* Backspace and Delete inside a formatting wrapper whose body spans a paragraph break, as Enter
 * inside it leaves it (the maintainer's document): each space and the later paragraph's "v" are
 * deleted alone, Backspace before "v" and Delete after "H" join the paragraphs back, a selection
 * across the break deletes as written, each keeping the wrapper, equal to a cold compile, one Undo
 * step each, Undo and Redo exact, the caret where the deletion was. Logical: "Hej med dig. H"
 * 0-14 (spaces at 7 and 12), "vordan går?" from 14. As the session's default and as the worker
 * runs it. */
static bool wrapper_break_deletion(void)
{
#define WB(body) "\\paginate(text){Hej med\\strong{" body "}ordan g\xc3\xa5r?}\n"

    static const struct
    {
        size_t at;
        bool after, forward;
        const char *expected;
        size_t caret;
    } keys[] = {
        {8, true, false, WB("dig. H\n\nv"), 7},   {7, false, true, WB("dig. H\n\nv"), 7},
        {13, true, false, WB(" dig.H\n\nv"), 12}, {12, false, true, WB(" dig.H\n\nv"), 12},
        {15, true, false, WB(" dig. H\n\n"), 14}, {14, false, true, WB(" dig. H\n\n"), 14},
        {14, false, false, WB(" dig. Hv"), 14},   {14, true, true, WB(" dig. Hv"), 14},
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
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 2031, &policy,
                                           WB(" dig. Hv"), strlen(WB(" dig. Hv")),
                                           &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        size_t sequence = 1;
        /* Enter between "H" and "v" keeps one wrapper across the break. */
        litryn_live_edit_target at;
        CHECK(stop_target(session, 14, true, &at));
        litryn_editor_command enter = {.sequence = sequence++,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                       .target = at,
                                       .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &enter, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(bytes_are(session, WB(" dig. H\n\nv")));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        const size_t steps = litryn_editor_session_history(session).steps;
        for (size_t k = 0; k < sizeof(keys) / sizeof(*keys); ++k)
        {
            case_line = (int)k;
            bool committed = false;
            CHECK(stop_target(session, keys[k].at, keys[k].after, &at));
            CHECK(key_delete(session, at, keys[k].forward, sequence++, &committed));
            if (!committed)
                fprintf(stderr, "wrapper break deletion: key %zu refused\n", k);
            CHECK(committed && bytes_are(session, keys[k].expected));
            CHECK(litryn_editor_session_history(session).steps == steps + 1);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            size_t caret = 0;
            CHECK(caret_logical(session, &caret));
            if (caret != keys[k].caret)
                fprintf(stderr, "wrapper break deletion: key %zu caret %zu\n", k, caret);
            CHECK(caret == keys[k].caret);
            CHECK(undo_step(session, sequence++, false, &report) &&
                  bytes_are(session, WB(" dig. H\n\nv")));
            CHECK(undo_step(session, sequence++, true, &report) &&
                  bytes_are(session, keys[k].expected));
            CHECK(undo_step(session, sequence++, false, &report) &&
                  bytes_are(session, WB(" dig. H\n\nv")));
        }
        /* "v" deleted, Backspace again at the caret it left joins the paragraphs back. */
        bool committed = false;
        CHECK(stop_target(session, 15, true, &at));
        CHECK(key_delete(session, at, false, sequence++, &committed) && committed);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        CHECK(settled_caret(session, &at));
        CHECK(key_delete(session, at, false, sequence++, &committed) && committed);
        CHECK(bytes_are(session, WB(" dig. H")));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        CHECK(undo_step(session, sequence++, false, &report) &&
              bytes_are(session, WB(" dig. H\n\n")));
        CHECK(undo_step(session, sequence++, false, &report) &&
              bytes_are(session, WB(" dig. H\n\nv")));
        /* A selection across the break: "H" through "v". */
        CHECK(range_edit(session, 13, false, 15, true, "", false, sequence++, &committed) &&
              committed && bytes_are(session, WB(" dig. ")));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        CHECK(undo_step(session, sequence++, false, &report) &&
              bytes_are(session, WB(" dig. H\n\nv")));
        /* Typing over a selection: in one paragraph it replaces; across the break the two
         * paragraphs become one holding the typed text, the caret after it, as across root
         * paragraphs. */
        CHECK(range_edit(session, 8, false, 10, true, "X", false, sequence++, &committed) &&
              committed && bytes_are(session, WB(" Xg. H\n\nv")));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        CHECK(undo_step(session, sequence++, false, &report) &&
              bytes_are(session, WB(" dig. H\n\nv")));
        CHECK(range_edit(session, 13, false, 15, true, "X", false, sequence++, &committed) &&
              committed && bytes_are(session, WB(" dig. X")));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        {
            size_t caret = 0;
            CHECK(caret_logical(session, &caret) && caret == 14);
        }
        CHECK(undo_step(session, sequence++, false, &report) &&
              bytes_are(session, WB(" dig. H\n\nv")));
        CHECK(undo_step(session, sequence++, true, &report) && bytes_are(session, WB(" dig. X")));
        CHECK(undo_step(session, sequence++, false, &report) &&
              bytes_are(session, WB(" dig. H\n\nv")));
        /* A deletion aimed at the revision before is refused, the bytes kept. */
        CHECK(stop_target(session, 14, false, &at));
        litryn_editor_command stale = {.sequence = sequence++,
                                       .revision =
                                           litryn_editor_session_state(session).revision - 1,
                                       .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                       .target = at,
                                       .action = LITRYN_LIVE_EDIT_DELETE_BACKWARD};
        CHECK(litryn_editor_session_execute(session, &stale, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_ERROR_REVISION_MISMATCH && !receipt.update.committed);
        CHECK(bytes_are(session, WB(" dig. H\n\nv")));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
#undef WB
    /* Other wrappers, nested ones, CRLF and a \block around: Backspace before the later
     * paragraph's first character joins (Delete at the earlier one's end alike), deleting it
     * alone keeps the break; emptying the wrapper refuses. Each from the source as written. */
#define WP "\\paginate(text){"

    static const struct
    {
        const char *source;
        size_t at;
        bool after, forward;
        const char *expected; /* NULL: refused. */
    } rows[] = {
        {WP "Hej med\\emph{ dig. H\n\nvo}rdan}\n", 14, false, false,
         WP "Hej med\\emph{ dig. Hvo}rdan}\n"},
        {WP "Hej med\\strike{ dig. H\n\nvo}rdan}\n", 14, true, true,
         WP "Hej med\\strike{ dig. Hvo}rdan}\n"},
        {WP "Hej med\\underline{ dig. H\n\nv}ordan}\n", 14, false, false,
         WP "Hej med\\underline{ dig. Hv}ordan}\n"},
        {WP "Hej med\\underline{ dig. H\n\nv}ordan}\n", 13, true, true,
         WP "Hej med\\underline{ dig.\\space{}\n\nv}ordan}\n"},
        {WP "Hej med\\color((r: 160, g: 40, b: 20)){ dig. H\n\nv}ordan}\n", 14, true, true,
         WP "Hej med\\color((r: 160, g: 40, b: 20)){ dig. Hv}ordan}\n"},
        {WP "Hej med\\color((r: 160, g: 40, b: 20)){ dig. H\n\nv}ordan}\n", 15, true, false,
         WP "Hej med\\color((r: 160, g: 40, b: 20)){ dig. H\n\n}ordan}\n"},
        {WP "Hej med\\format(font-weight:700){ dig. H\n\nv}ordan}\n", 15, true, false,
         WP "Hej med\\format(font-weight:700){ dig. H\n\n}ordan}\n"},
        {WP "Ab \\strong{cd \\emph{ef\n\ngh} ij} kl}\n", 8, false, false,
         WP "Ab \\strong{cd \\emph{efgh} ij} kl}\n"},
        {WP "Hej med\\strong{ dig. H\r\n\r\nv}ordan}\r\n", 14, false, false,
         WP "Hej med\\strong{ dig. Hv}ordan}\r\n"},
        {WP "Hej med\\strong{ dig. H\r\n\r\nv}ordan}\r\n", 15, true, false,
         WP "Hej med\\strong{ dig. H\r\n\r\n}ordan}\r\n"},
        {WP "\\block{x \\strong{ab\n\ncd} y}}\n", 4, false, false,
         WP "\\block{x \\strong{abcd} y}}\n"},
        {WP "Hej med\\strong{\n\nv}ordan}\n", 7, false, false, WP "Hej med\\strong{v}ordan}\n"},
        {WP "Hej med\\strong{ dig. H\n\n}ordan}\n", 14, true, true,
         WP "Hej med\\strong{ dig. H}ordan}\n"},
        /* All of the later paragraph in the wrapper: a \format's body takes its `\blankline{}`
         * and the caret on it; among a fixed wrapper's own children it would take no caret,
         * refused. */
        {WP "Ab\n\n\\strong{cd\n\nv}}\n", 5, true, false, NULL},
        {WP "Ab\n\n\\format(font-weight:700){cd\n\nv}}\n", 5, true, false,
         WP "Ab\n\n\\format(font-weight:700){cd\n\n\\blankline{}}}\n"},
        /* Across the wrapper's outer edge: the single-paragraph rule, refused. */
        {WP "Hej med\\strong{ dig. H\n\nv}ordan}\n", 15, false, false, NULL},
    };

    for (int mode = 0; mode < 2; ++mode)
    {
        for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
        {
            case_line = (int)row;
            litryn_live_native_policy worker = worker_policy(false);
            test_allocator_state memory = {0};
            litryn_live_policy policy = session_policy();
            policy.editable = true;
            if (mode)
            {
                policy.native = &worker;
            }
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create(test_allocator_make(&memory), 2032, &policy,
                                               rows[row].source, strlen(rows[row].source),
                                               &session) == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
            litryn_live_edit_target at;
            bool committed = false;
            CHECK(stop_target(session, rows[row].at, rows[row].after, &at));
            CHECK(key_delete(session, at, rows[row].forward, 1, &committed));
            if (committed != (rows[row].expected != NULL))
                fprintf(stderr, "wrapper break deletion: row %zu %s\n", row,
                        committed ? "committed" : "refused");
            CHECK(committed == (rows[row].expected != NULL));
            CHECK(bytes_are(session, rows[row].expected ? rows[row].expected : rows[row].source));
            if (committed)
            {
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
                CHECK(settled_caret(session, &at));
                CHECK(undo_step(session, 2, false, &report) &&
                      bytes_are(session, rows[row].source));
            }
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count);
        }
    }
#undef WP
    puts("PASS Backspace and Delete inside a wrapper across its paragraph break delete as "
         "written and join its paragraphs back, as the session's default and as the worker runs "
         "it, equal to cold");
    return true;
}

/* Typing over a selection across a \\block's or a wrapper's blank line, and the Unicode seam a
 * join or a deletion leaves in either, as the result shows it: typed text makes the paragraphs one,
 * the caret after it; a scalar after the seam joins as written unless it would make one grapheme
 * with the text before (a combining mark; test_editor_action.c holds the stateful cases), which
 * is refused with the bytes kept, in root text as in a flow. Each commit is equal to cold, one Undo
 * step, Undo and Redo exact, the caret where the edit left it; as the session's default and as the
 * worker runs it. */
/* Home and End beside an inline picture (litryn_native_edit_line_edge), whose target is its own:
 * from every stop of the row's line, Home and End land at the written logical places, past a
 * picture last or first on the line, by a paragraph's end or by a soft wrap, or in its middle.
 * Then one key there: Backspace at End, Delete at Home or Z typed at End, exact bytes, equal to
 * cold, Undo and Redo; then the line's whole range deleted, as Shift+Home or Shift+End and
 * Backspace leave it. As the session's default and as the worker runs it (whose index answers
 * no movement queries: its edges are read from the stops). */
static bool line_edges_beside_pictures(void)
{
#define LP_HEAD \
    "\\style(b,leading:15pt)\n\\artwork(mark){\\rectangle(x:0in,y:0in,width:0.25in," \
    "height:0.25in)}\n\\paginate(s,width:3in,height:3in,margin:0.25in){"
#define LP_PICTURE "\\group(width:0.25in,height:0.25in){\\mark}"
#define LP_TURNED \
    LP_HEAD "\\table{\\row(min-height:1in){\\cell(rotation:90deg){Lead \\(x\\)} | " \
            "\\cell(rotation:270deg){\\(y\\) tail}}}}\n"

    enum
    {
        LP_BACKSPACE,
        LP_DELETE,
        LP_TYPE,
        LP_NONE
    };

    static const struct
    {
        const char *source;
        size_t line, home, end; /* The line and its first and last logical positions. */
        int key;
        const char *keyed;  /* The bytes after that key. */
        const char *ranged; /* After deleting the line's whole range (Shift+Home or End, then
                             * Backspace); NULL where that refuses with the bytes kept. */
    } rows[] = {
        /* Last in its paragraph, after a space and directly after the text. */
        {LP_HEAD "Lead tail " LP_PICTURE "}\n", 0, 0, 13, LP_BACKSPACE, LP_HEAD "Lead tail}\n",
         NULL},
        {LP_HEAD "Lead tail" LP_PICTURE "\n\nNext}\n", 0, 0, 12, LP_BACKSPACE,
         LP_HEAD "Lead tail\n\nNext}\n", NULL},
        /* Last on its line by a written line break. */
        {LP_HEAD "Lead " LP_PICTURE "\\newline{}Next}\n", 0, 0, 8, LP_BACKSPACE,
         LP_HEAD "Lead \\newline{}Next}\n", LP_HEAD "\\newline{}Next}\n"},
        /* First and last on a line ended by a written line break (the journey's). */
        {LP_HEAD LP_PICTURE " Lead " LP_PICTURE "\\newline{}Next}\n", 0, 0, 12, LP_DELETE,
         LP_HEAD "Lead " LP_PICTURE "\\newline{}Next}\n", LP_HEAD "\\newline{}Next}\n"},
        /* First in its paragraph. */
        {LP_HEAD LP_PICTURE " Lead}\n", 0, 0, 8, LP_DELETE, LP_HEAD "Lead}\n", NULL},
        /* In the middle of the line: three line records, one line. */
        {LP_HEAD "Lead " LP_PICTURE " tail}\n", 0, 0, 13, LP_BACKSPACE,
         LP_HEAD "Lead " LP_PICTURE " tai}\n", NULL},
        /* Last on its line by a soft wrap, the text going on after it: End lands after it (the
         * space after it is the wrap's) and typing there writes after its construct. */
        {LP_HEAD "Lead tail words over the " LP_PICTURE " extraordinarily long words follow}\n", 0,
         0, 28, LP_TYPE,
         LP_HEAD "Lead tail words over the " LP_PICTURE "Z extraordinarily long words follow}\n",
         LP_HEAD "extraordinarily long words follow}\n"},
        /* First on its line by a soft wrap: Home on the second line lands before it; Delete
         * there removes it and one of the two spaces that would collapse. */
        {LP_HEAD "Lead tail words over the measure " LP_PICTURE
                 " more words after it, wrapped onto the next line}\n",
         1, 33, 65, LP_DELETE,
         LP_HEAD "Lead tail words over the measure more words after it, wrapped onto the next "
                 "line}\n",
         LP_HEAD "Lead tail words over the measure onto the next line}\n"},
        /* Inline maths, its own target too: last and first in its paragraph. */
        {LP_HEAD "Lead tail \\(x+y\\)}\n", 0, 0, 19, LP_BACKSPACE, LP_HEAD "Lead tail}\n", NULL},
        {LP_HEAD "\\(x+y\\) Lead}\n", 0, 0, 14, LP_DELETE, LP_HEAD "Lead}\n", NULL},
        /* Last on a cell's line turned a quarter, first on one turned three quarters: Home and
         * End only, each cell's line its own. */
        {LP_TURNED, 0, 0, 8, LP_NONE, NULL, NULL},
        {LP_TURNED, 1, 8, 16, LP_NONE, NULL, NULL},
    };

    litryn_vector stix;
    CHECK(
        read_fixture(LITRYN_TEST_ROOT "/tests/fonts/stix-two-math/STIXTwoMath-Regular.otf", &stix));
    const litryn_live_native_policy saved = session_native;
    session_native.math_font = (litryn_font_resource){.bytes = stix.data, .length = stix.length};
    for (int mode = 0; mode < 2; ++mode)
    {
        for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
        {
            case_line = (int)row;
            litryn_live_native_policy worker = worker_policy(false);
            test_allocator_state memory = {0};
            litryn_live_policy policy = session_policy();
            policy.editable = true;
            if (mode)
            {
                policy.native = &worker;
            }
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create(test_allocator_make(&memory), 2041, &policy,
                                               rows[row].source, strlen(rows[row].source),
                                               &session) == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
            litryn_live_snapshot snap;
            litryn_native_edit_view geometry;
            CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
                  litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
            size_t first = SIZE_MAX, last = SIZE_MAX, checked = 0;
            for (size_t i = 0; i < geometry.count * 2; ++i)
            {
                litryn_native_edit_stop stop;
                if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) !=
                        LITRYN_OK ||
                    stop.line != rows[row].line)
                    continue;
                if (stop.logical == rows[row].home && !stop.after)
                    first = i;
                if (stop.logical == rows[row].end && stop.after)
                    last = i;
                if (mode)
                    continue;
                litryn_native_edit_hit home, end;
                CHECK(litryn_native_edit_line_edge(snap.interaction, geometry.identity, i, false,
                                                   &home) == LITRYN_OK &&
                      home.outcome == LITRYN_NATIVE_EDIT_CARET &&
                      home.stop.logical == rows[row].home && !home.stop.after &&
                      home.stop.line == rows[row].line);
                CHECK(litryn_native_edit_line_edge(snap.interaction, geometry.identity, i, true,
                                                   &end) == LITRYN_OK &&
                      end.outcome == LITRYN_NATIVE_EDIT_CARET &&
                      end.stop.logical == rows[row].end && end.stop.after &&
                      end.stop.line == rows[row].line);
                ++checked;
            }
            CHECK((mode || checked >= 4) && first != SIZE_MAX && last != SIZE_MAX);
            if (rows[row].key == LP_NONE)
            {
                litryn_native_edit_cell cell;
                CHECK(litryn_native_edit_read_cell(snap.interaction, first / 2, &cell) ==
                          LITRYN_OK &&
                      cell.bent);
                litryn_editor_session_destroy(session);
                CHECK(!memory.live_count);
                continue;
            }
            const size_t from = rows[row].key == LP_DELETE ? first : last;
            litryn_native_edit_stop at;
            CHECK(litryn_native_edit_stop_get(snap.interaction, geometry.identity, from, &at) ==
                  LITRYN_OK);
            const litryn_live_edit_target caret = {.epoch = snap.epoch,
                                                   .generation = snap.generation,
                                                   .revision = snap.revision,
                                                   .attempt = snap.attempt,
                                                   .publication = snap.publication,
                                                   .evaluation = geometry.identity.evaluation,
                                                   .resources = geometry.identity.resources,
                                                   .target = at.target,
                                                   .anchor = from,
                                                   .focus = from};
            if (rows[row].key == LP_TYPE)
            {
                const litryn_editor_command c = {.sequence = 1,
                                                 .revision =
                                                     litryn_editor_session_state(session).revision,
                                                 .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                                 .target = caret,
                                                 .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                                 .text = "Z",
                                                 .length = 1};
                litryn_editor_receipt receipt;
                CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK && receipt.update.committed);
            }
            else
            {
                bool committed = false;
                CHECK(key_delete(session, caret, rows[row].key == LP_DELETE, 1, &committed) &&
                      committed);
            }
            CHECK(bytes_are(session, rows[row].keyed));
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            CHECK(undo_step(session, 2, false, &report) && bytes_are(session, rows[row].source));
            CHECK(undo_step(session, 3, true, &report) && bytes_are(session, rows[row].keyed));
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            /* The line's whole range, from its Home to its End, its picture in it: a selection
             * across targets, deleted as one where text is left beside it; a whole paragraph
             * holding a picture refuses. */
            CHECK(undo_step(session, 4, false, &report) && bytes_are(session, rows[row].source));
            CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
                  litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
            first = last = SIZE_MAX;
            for (size_t i = 0; i < geometry.count * 2; ++i)
            {
                litryn_native_edit_stop stop;
                if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) ==
                        LITRYN_OK &&
                    stop.line == rows[row].line)
                {
                    first = stop.logical == rows[row].home && !stop.after ? i : first;
                    last = stop.logical == rows[row].end && stop.after ? i : last;
                }
            }
            CHECK(first != SIZE_MAX && last != SIZE_MAX &&
                  litryn_native_edit_stop_get(snap.interaction, geometry.identity, first, &at) ==
                      LITRYN_OK);
            const litryn_editor_command range = {
                .sequence = 5,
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
                           .anchor = first,
                           .focus = last},
                .action = LITRYN_LIVE_EDIT_REPLACE_RANGE};
            litryn_editor_receipt ranged;
            CHECK(litryn_editor_session_execute(session, &range, &ranged) == LITRYN_OK);
            CHECK((ranged.status == LITRYN_OK && ranged.update.committed) ==
                  (rows[row].ranged != NULL));
            CHECK(bytes_are(session, rows[row].ranged ? rows[row].ranged : rows[row].source));
            if (rows[row].ranged)
            {
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
                CHECK(undo_step(session, 6, false, &report) &&
                      bytes_are(session, rows[row].source));
            }
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count);
        }
    }
    session_native = saved;
    litryn_vector_destroy(&stix);
#undef LP_HEAD
#undef LP_PICTURE
#undef LP_TURNED
    puts("PASS Home and End reach past an inline picture or maths last or first on a line, by a "
         "paragraph's end, a soft wrap or a line break, in a turned cell, and across one in its "
         "middle; Backspace, Delete and "
         "typing there, Undo and Redo, as the session's default and as the worker runs it");
    return true;
}

/* The stop End takes from CARET's stop (*caret is moved there): its line's greatest logical
 * position, its end affinity, read from the stops; `queried` also checks that
 * litryn_native_edit_line_edge answers the same (the worker's index answers no movement
 * queries). */
static bool line_end_stop(litryn_editor_session *session, litryn_live_edit_target *caret,
                          bool queried)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    litryn_native_edit_stop from;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK &&
          litryn_native_edit_stop_get(snap.interaction, geometry.identity, caret->anchor, &from) ==
              LITRYN_OK);
    size_t best = SIZE_MAX, logical = 0;
    litryn_native_edit_stop found = {0};
    for (size_t i = 0; i < geometry.count * 2; ++i)
    {
        litryn_native_edit_stop stop;
        if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) ==
                LITRYN_OK &&
            stop.line == from.line && stop.after && (best == SIZE_MAX || stop.logical > logical))
        {
            best = i;
            logical = stop.logical;
            found = stop;
        }
    }
    CHECK(best != SIZE_MAX);
    if (queried)
    {
        litryn_native_edit_hit end;
        CHECK(litryn_native_edit_line_edge(snap.interaction, geometry.identity, caret->anchor, true,
                                           &end) == LITRYN_OK &&
              end.outcome == LITRYN_NATIVE_EDIT_CARET && end.stop.logical == logical &&
              end.stop.after);
    }
    caret->target = found.target;
    caret->anchor = caret->focus = best;
    return true;
}

/* Typing at an inline picture's or maths's end where no Text is beside it
 * (litryn_authored_anchored_type_plan): End after one last in its paragraph, Home before one first
 * in it, or a stop between it and a scope or another object. The typed text is written at that end
 * of the construct, a Text there, the caret after it, and the next key types after that; exact
 * bytes, equal to cold, one Undo step each, Undo and Redo. Edge spaces are explicit; `|` in a row's
 * body is `\\|` and Enter in a cell a typed line break; a pasted line break is `\\newline{}`; a
 * literal opener after the construct, a comment opened at a line's start, and Enter outside a
 * cell refuse with the bytes kept. Then a selection from another line to the line's end past a
 * picture (as Shift+End or a drag makes it) is deleted as one. As the session's default and as
 * the worker runs it. */
static bool typing_beside_edge_objects(void)
{
#define TO_HEAD \
    "\\style(b,leading:15pt)\n\\artwork(mark){\\rectangle(x:0in,y:0in,width:0.25in," \
    "height:0.25in)}\n\\paginate(s,width:3in,height:3in,margin:0.25in){"
#define TO_PICTURE "\\group(width:0.25in,height:0.25in){\\mark}"
#define TO_LAST TO_HEAD "Lead tail " TO_PICTURE "}\n"
#define TO_CELL TO_HEAD "\\table{\\row{a \\(x\\) | b}}}\n"
#define TO_LONG \
    "words words words words words words words words words words words words words words words " \
    "words words words words words words words words words words words words words words words " \
    "words words words words words words words words words words words words words words words " \
    "words words words words words words words words words words words words words words last"

    enum
    {
        TO_HOME, /* The stop at the line's start: before an object first in its paragraph. */
        TO_END,  /* End from there: after an object last on its line. */
        TO_AT    /* The stop (at, after). */
    };

    static const struct
    {
        const char *source;
        int edge;
        size_t at;
        bool after;
        bool enter;
        const char *text;
        const char *expected; /* NULL: refused, the bytes kept. */
        const char *second;   /* After "a" typed at the caret it left; NULL: not typed. */
    } rows[] = {
        /* Last in its paragraph, after a space and directly after the text, before a space layout
         * suppresses; then maths. */
        {TO_LAST, TO_END, 0, false, false, "Z", TO_HEAD "Lead tail " TO_PICTURE "Z}\n",
         TO_HEAD "Lead tail " TO_PICTURE "Za}\n"},
        {TO_HEAD "Lead tail" TO_PICTURE "\n\nNext}\n", TO_END, 0, false, false, "Z",
         TO_HEAD "Lead tail" TO_PICTURE "Z\n\nNext}\n",
         TO_HEAD "Lead tail" TO_PICTURE "Za\n\nNext}\n"},
        {TO_HEAD "Lead tail " TO_PICTURE " }\n", TO_END, 0, false, false, "Z",
         TO_HEAD "Lead tail " TO_PICTURE "Z }\n", TO_HEAD "Lead tail " TO_PICTURE "Za }\n"},
        {TO_HEAD "Lead tail \\(x+y\\)}\n", TO_END, 0, false, false, "Z",
         TO_HEAD "Lead tail \\(x+y\\)Z}\n", TO_HEAD "Lead tail \\(x+y\\)Za}\n"},
        /* First in its paragraph; then maths, and a paragraph starting a line. */
        {TO_HEAD TO_PICTURE " Lead}\n", TO_HOME, 0, false, false, "Z",
         TO_HEAD "Z" TO_PICTURE " Lead}\n", TO_HEAD "Za" TO_PICTURE " Lead}\n"},
        {TO_HEAD "\\(x+y\\) Lead}\n", TO_HOME, 0, false, false, "Z", TO_HEAD "Z\\(x+y\\) Lead}\n",
         TO_HEAD "Za\\(x+y\\) Lead}\n"},
        {TO_HEAD "Lead.\n\n" TO_PICTURE " tail}\n", TO_AT, 5, false, false, "Z",
         TO_HEAD "Lead.\n\nZ" TO_PICTURE " tail}\n", NULL},
        /* A space alone at the paragraph's edge is explicit; a word with spaces about it. */
        {TO_LAST, TO_END, 0, false, false, " ", TO_HEAD "Lead tail " TO_PICTURE "\\space{}}\n",
         NULL},
        {TO_HEAD TO_PICTURE " Lead}\n", TO_HOME, 0, false, false, " ",
         TO_HEAD "\\space{}" TO_PICTURE " Lead}\n", NULL},
        {TO_LAST, TO_END, 0, false, false, " more ",
         TO_HEAD "Lead tail " TO_PICTURE " more\\space{}}\n", NULL},
        /* Last in a scope's body and in a block's. */
        {TO_HEAD "Lead \\strong{bold " TO_PICTURE "}}\n", TO_END, 0, false, false, "Z",
         TO_HEAD "Lead \\strong{bold " TO_PICTURE "Z}}\n", NULL},
        {TO_HEAD "\\block{Lead " TO_PICTURE "}}\n", TO_END, 0, false, false, "Z",
         TO_HEAD "\\block{Lead " TO_PICTURE "Z}}\n", TO_HEAD "\\block{Lead " TO_PICTURE "Za}}\n"},
        /* Beside a scope and between two objects: "Lead " 0-4, the first object 5-7. */
        {TO_HEAD "Lead " TO_PICTURE "\\strong{a}}\n", TO_AT, 8, true, false, "Z",
         TO_HEAD "Lead " TO_PICTURE "Z\\strong{a}}\n", NULL},
        {TO_HEAD "Lead " TO_PICTURE TO_PICTURE "}\n", TO_AT, 8, true, false, "Z",
         TO_HEAD "Lead " TO_PICTURE "Z" TO_PICTURE "}\n", NULL},
        /* Maths last in a row's cell: `|` typed there is the cell's text; Enter a line break. */
        {TO_CELL, TO_END, 0, false, false, "|", TO_HEAD "\\table{\\row{a \\(x\\)\\| | b}}}\n",
         NULL},
        {TO_CELL, TO_END, 0, false, true, NULL,
         TO_HEAD "\\table{\\row{a \\(x\\)\\newline{} | b}}}\n", NULL},
        /* Pasted: a line break, hyphens mid-line; a literal opener after the construct (it would
         * take it as a body) and a comment opener at a line's start refuse. */
        {TO_LAST, TO_END, 0, false, false, "one\ntwo",
         TO_HEAD "Lead tail " TO_PICTURE "one\\newline{}two}\n", NULL},
        {TO_LAST, TO_END, 0, false, false, "--", TO_HEAD "Lead tail " TO_PICTURE "--}\n", NULL},
        {TO_LAST, TO_END, 0, false, false, "[[x]]", NULL, NULL},
        {TO_HEAD "Lead.\n\n" TO_PICTURE " tail}\n", TO_AT, 5, false, false, "--x", NULL, NULL},
        /* Maths in a collected endnote: "A" and its mark 0-5, the note's "see " 6-9, the maths
         * 10-12; last in the note's body, and with the note's text after it. */
        {TO_HEAD "A\\endnote{see \\(x\\)} b.\n\n\\endnotes}\n", TO_AT, 13, true, false, "Z",
         TO_HEAD "A\\endnote{see \\(x\\)Z} b.\n\n\\endnotes}\n",
         TO_HEAD "A\\endnote{see \\(x\\)Za} b.\n\n\\endnotes}\n"},
        {TO_HEAD "A\\endnote{see \\(x\\) more} b.\n\n\\endnotes}\n", TO_AT, 13, true, false, "Z",
         TO_HEAD "A\\endnote{see \\(x\\)Z more} b.\n\n\\endnotes}\n",
         TO_HEAD "A\\endnote{see \\(x\\)Za more} b.\n\n\\endnotes}\n"},
        /* A paste longer than the planner's local buffer. */
        {TO_LAST, TO_END, 0, false, false, TO_LONG, TO_HEAD "Lead tail " TO_PICTURE TO_LONG "}\n",
         NULL},
        /* Enter there outside a cell is refused, as before. */
        {TO_LAST, TO_END, 0, false, true, NULL, NULL, NULL},
    };

    litryn_vector stix;
    CHECK(
        read_fixture(LITRYN_TEST_ROOT "/tests/fonts/stix-two-math/STIXTwoMath-Regular.otf", &stix));
    const litryn_live_native_policy saved = session_native;
    session_native.math_font = (litryn_font_resource){.bytes = stix.data, .length = stix.length};
    for (int mode = 0; mode < 2; ++mode)
    {
        for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
        {
            case_line = (int)row;
            litryn_live_native_policy worker = worker_policy(false);
            test_allocator_state memory = {0};
            litryn_live_policy policy = session_policy();
            policy.editable = true;
            if (mode)
            {
                policy.native = &worker;
            }
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create(test_allocator_make(&memory), 2042, &policy,
                                               rows[row].source, strlen(rows[row].source),
                                               &session) == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
            litryn_live_edit_target at;
            CHECK(stop_target(session, rows[row].edge == TO_AT ? rows[row].at : 0,
                              rows[row].edge == TO_AT && rows[row].after, &at));
            litryn_live_snapshot snap;
            litryn_native_edit_view geometry;
            CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
                  litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
            if (rows[row].edge == TO_END)
            {
                /* The stop End takes there: after the object, its own target. */
                litryn_native_edit_stop from;
                CHECK(litryn_native_edit_stop_get(snap.interaction, geometry.identity, at.anchor,
                                                  &from) == LITRYN_OK);
                CHECK(line_end_stop(session, &at, !mode) && at.target != from.target);
            }
            litryn_native_edit_stop stop;
            CHECK(litryn_native_edit_stop_get(snap.interaction, geometry.identity, at.anchor,
                                              &stop) == LITRYN_OK);
            const litryn_editor_command c = {
                .sequence = 1,
                .revision = litryn_editor_session_state(session).revision,
                .kind = LITRYN_EDITOR_VISUAL_EDIT,
                .target = at,
                .action = rows[row].enter ? LITRYN_LIVE_EDIT_PARAGRAPH_BREAK
                                          : LITRYN_LIVE_EDIT_REPLACE_RANGE,
                .text = rows[row].text,
                .length = rows[row].text ? strlen(rows[row].text) : 0};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
            const bool committed = receipt.status == LITRYN_OK && receipt.update.committed;
            if (committed != (rows[row].expected != NULL))
                fprintf(stderr, "typing beside edge objects: row %zu %s\n", row,
                        committed ? "committed" : "refused");
            CHECK(committed == (rows[row].expected != NULL));
            CHECK(bytes_are(session, rows[row].expected ? rows[row].expected : rows[row].source));
            if (!committed)
            {
                litryn_editor_session_destroy(session);
                CHECK(!memory.live_count);
                continue;
            }
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            /* The caret after the typed text, the object's stop it was typed at moved past it. */
            if (rows[row].text && !strchr(rows[row].text, '\n'))
            {
                size_t caret = 0;
                CHECK(caret_logical(session, &caret));
                if (caret != stop.logical + strlen(rows[row].text))
                    fprintf(stderr, "typing beside edge objects: row %zu caret %zu\n", row, caret);
                CHECK(caret == stop.logical + strlen(rows[row].text));
            }
            size_t sequence = 2;
            CHECK(undo_step(session, sequence++, false, &report) &&
                  bytes_are(session, rows[row].source));
            CHECK(undo_step(session, sequence++, true, &report) &&
                  bytes_are(session, rows[row].expected));
            if (rows[row].second)
            {
                litryn_live_edit_target next;
                /* The next key goes where the edit itself left the caret: undone, typed again
                 * from the same stop, then "a" at the caret it leaves. */
                CHECK(undo_step(session, sequence++, false, &report) &&
                      bytes_are(session, rows[row].source));
                CHECK(stop_target(session, rows[row].edge == TO_AT ? rows[row].at : 0,
                                  rows[row].edge == TO_AT && rows[row].after, &next));
                CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
                      litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
                if (rows[row].edge == TO_END)
                {
                    CHECK(line_end_stop(session, &next, !mode));
                }
                litryn_editor_command first = c;
                first.sequence = sequence++;
                first.revision = litryn_editor_session_state(session).revision;
                first.target = next;
                CHECK(litryn_editor_session_execute(session, &first, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK && receipt.update.committed);
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY);
                CHECK(settled_caret(session, &next));
                const litryn_editor_command again = {
                    .sequence = sequence++,
                    .revision = litryn_editor_session_state(session).revision,
                    .kind = LITRYN_EDITOR_VISUAL_EDIT,
                    .target = next,
                    .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                    .text = "a",
                    .length = 1};
                CHECK(litryn_editor_session_execute(session, &again, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK && receipt.update.committed);
                CHECK(bytes_are(session, rows[row].second));
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
                CHECK(undo_step(session, sequence++, false, &report) &&
                      bytes_are(session, rows[row].expected));
            }
            CHECK(undo_step(session, sequence++, false, &report) &&
                  bytes_are(session, rows[row].source));
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count);
        }
    }
    /* A selection from the paragraph's first line to the end of its last, where a picture ends it
     * (Shift+End with the anchor on another line, as a drag there makes): deleted as one, the
     * text before it kept. */
    for (int mode = 0; mode < 2; ++mode)
    {
        static const char wrapped[] =
            TO_HEAD "Lead tail words over the measure and more words after it " TO_PICTURE "}\n";
        litryn_live_native_policy worker = worker_policy(false);
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        if (mode)
        {
            policy.native = &worker;
        }
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 2043, &policy, wrapped,
                                           sizeof(wrapped) - 1, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        litryn_live_edit_target anchor, focus;
        CHECK(stop_target(session, 2, false, &anchor));
        litryn_live_snapshot snap;
        litryn_native_edit_view geometry;
        CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
              litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
        size_t last = 0;
        for (size_t i = 0; i < geometry.count * 2; ++i)
        {
            litryn_native_edit_stop stop;
            if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) ==
                    LITRYN_OK &&
                stop.line > last)
            {
                last = stop.line;
                focus = anchor;
                focus.target = stop.target;
                focus.anchor = focus.focus = i;
            }
        }
        CHECK(last > 0 && line_end_stop(session, &focus, !mode) && focus.target != anchor.target);
        anchor.focus = focus.anchor;
        const litryn_editor_command range = {.sequence = 1,
                                             .revision =
                                                 litryn_editor_session_state(session).revision,
                                             .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                             .target = anchor,
                                             .action = LITRYN_LIVE_EDIT_REPLACE_RANGE};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &range, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(bytes_are(session, TO_HEAD "Le}\n"));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        CHECK(undo_step(session, 2, false, &report) && bytes_are(session, wrapped));
        CHECK(undo_step(session, 3, true, &report) && bytes_are(session, TO_HEAD "Le}\n"));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    session_native = saved;
    litryn_vector_destroy(&stix);
#undef TO_HEAD
#undef TO_PICTURE
#undef TO_LAST
#undef TO_CELL
#undef TO_LONG
    puts("PASS typing after an inline picture or maths last in its paragraph, before one first in "
         "it, beside a scope or another object, in a scope's, a block's and a cell's body, writes "
         "a Text there, the next key after it, Undo and Redo, as the session's default and as the "
         "worker runs it, equal to cold");
    return true;
}

static bool flow_typing_and_seams(void)
{
#define FS "\\paginate(text){"

    static const struct
    {
        const char *source;
        int key; /* 0 a range (`text` typed over it, "" deleting it), 1 Backspace, 2 Delete,
                  * 3 Enter, 4 `text` typed, at the stop `from`. */
        size_t from;
        bool from_after;
        size_t to;
        bool to_after;
        const char *text;
        const char *expected; /* NULL: refused. */
        size_t caret;
    } rows[] = {
        /* Typing across a \\block's blank line, CRLF too; a space typed across it. */
        {FS "\\block{ab cd\n\nef gh}}\n", 0, 3, false, 7, true, "X", FS "\\block{ab X gh}}\n", 4},
        {FS "\\block{ab\r\n\r\ncd}}\r\n", 0, 1, false, 3, true, "X", FS "\\block{aXd}}\r\n", 2},
        {FS "\\block{ab\n\ncd}}\n", 0, 1, false, 3, true, " ", FS "\\block{a d}}\n", 2},
        /* Over a wrapper's two whole paragraphs: one, holding the typed text. */
        {FS "x\\strong{ab\n\ncd}y}\n", 0, 1, false, 5, true, "Z", FS "x\\strong{Z}y}\n", 2},
        /* A non-ASCII scalar after the seam: Backspace and Delete join, typing over keeps it. */
        {FS "x\\strong{ab\n\n\xc3\xa5"
            "d}y}\n",
         1, 3, false, 0, false, NULL,
         FS "x\\strong{ab\xc3\xa5"
            "d}y}\n",
         3},
        {FS "\\block{ab\n\n\xc3\xa5"
            "d}}\n",
         2, 2, true, 0, false, NULL,
         FS "\\block{ab\xc3\xa5"
            "d}}\n",
         2},
        {FS "\\block{ab\n\n\xc3\xa5"
            "d}}\n",
         0, 1, false, 2, false, "X",
         FS "\\block{aX\xc3\xa5"
            "d}}\n",
         2},
        /* A combining mark after the seam would join the letter before: refused. */
        {FS "x\\strong{ab\n\n\xcc\x81"
            "d}y}\n",
         1, 3, false, 0, false, NULL, NULL, 0},
        {FS "\\block{ab\n\n\xcc\x81"
            "d}}\n",
         2, 2, true, 0, false, NULL, NULL, 0},
        {FS "\\block{ab\n\n\xcc\x81"
            "d}}\n",
         0, 1, false, 2, false, "", NULL, 0},
        {FS "\\block{ab\n\n\xcc\x81"
            "d}}\n",
         0, 1, false, 2, false, "X", NULL, 0},
        {FS "ab\n\n\xcc\x81"
            "d}\n",
         1, 2, false, 0, false, NULL, NULL, 0},
        /* A whole paragraph in a \format: its `\blankline{}` there takes the caret. Among a
         * fixed wrapper's own children it would take none: refused. */
        {FS "Ab\n\n\\format(font-weight:700){cd\n\nv}}\n", 0, 4, false, 5, true, "",
         FS "Ab\n\n\\format(font-weight:700){cd\n\n\\blankline{}}}\n", 4},
        {FS "Ab\n\n\\strong{cd\n\nv}}\n", 0, 4, false, 5, true, "", NULL, 0},

    /* That blank line, and one between paragraphs of a \\format or a \\block: typed into,
     * Enter after it, Backspace and Delete removing it, as in root text. */
#define FB(scope, tail) FS "Ab\n\n\\" scope "{cd\n\n\\blankline{}" tail "}}\n"
        {FB("format(font-weight:700)", ""), 1, 4, false, 0, false, NULL,
         FS "Ab\n\n\\format(font-weight:700){cd}}\n", 4},
        {FB("format(font-weight:700)", "\n\nef"), 4, 4, false, 0, false, "Z",
         FS "Ab\n\n\\format(font-weight:700){cd\n\nZ\n\nef}}\n", 5},
        {FB("format(font-weight:700)", "\n\nef"), 1, 4, false, 0, false, NULL,
         FS "Ab\n\n\\format(font-weight:700){cd\n\nef}}\n", 4},
        {FB("format(font-weight:700)", "\n\nef"), 2, 4, false, 0, false, NULL,
         FS "Ab\n\n\\format(font-weight:700){cd\n\nef}}\n", 4},
        {FB("format(font-weight:700)", "\n\nef"), 3, 4, false, 0, false, NULL,
         FB("format(font-weight:700)", "\n\n\\blankline{}\n\nef"), 4},
        {FB("block", "\n\nef"), 3, 4, false, 0, false, NULL, FB("block", "\n\n\\blankline{}\n\nef"),
         4},
#undef FB
    };
    for (int mode = 0; mode < 2; ++mode)
    {
        for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
        {
            case_line = (int)row;
            litryn_live_native_policy worker = worker_policy(false);
            test_allocator_state memory = {0};
            litryn_live_policy policy = session_policy();
            policy.editable = true;
            if (mode)
            {
                policy.native = &worker;
            }
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create(test_allocator_make(&memory), 2033, &policy,
                                               rows[row].source, strlen(rows[row].source),
                                               &session) == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
            bool committed = false;
            if (rows[row].key >= 3)
            {
                litryn_live_edit_target at;
                CHECK(stop_target(session, rows[row].from, rows[row].from_after, &at));
                const bool enter = rows[row].key == 3;
                litryn_editor_command c = {.sequence = 1,
                                           .revision =
                                               litryn_editor_session_state(session).revision,
                                           .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                           .target = at,
                                           .action = enter ? LITRYN_LIVE_EDIT_PARAGRAPH_BREAK
                                                           : LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                           .text = enter ? NULL : rows[row].text,
                                           .length = enter ? 0 : strlen(rows[row].text)};
                litryn_editor_receipt receipt;
                CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
                committed = receipt.status == LITRYN_OK && receipt.update.committed;
            }
            else if (rows[row].key)
            {
                litryn_live_edit_target at;
                CHECK(stop_target(session, rows[row].from, rows[row].from_after, &at));
                CHECK(key_delete(session, at, rows[row].key == 2, 1, &committed));
            }
            else
            {
                CHECK(range_edit(session, rows[row].from, rows[row].from_after, rows[row].to,
                                 rows[row].to_after, rows[row].text, false, 1, &committed));
            }
            if (committed != (rows[row].expected != NULL))
                fprintf(stderr, "flow typing and seams: row %zu %s\n", row,
                        committed ? "committed" : "refused");
            CHECK(committed == (rows[row].expected != NULL));
            CHECK(bytes_are(session, rows[row].expected ? rows[row].expected : rows[row].source));
            if (committed)
            {
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
                size_t caret = 0;
                CHECK(caret_logical(session, &caret));
                if (caret != rows[row].caret)
                    fprintf(stderr, "flow typing and seams: row %zu caret %zu\n", row, caret);
                CHECK(caret == rows[row].caret);
                /* The blank line left in the \format is typed into where the caret was left. */
                if (!rows[row].key && strstr(rows[row].expected, "\\blankline{}"))
                {
                    litryn_live_edit_target blank;
                    CHECK(settled_caret(session, &blank));
                    litryn_editor_command c = {.sequence = 2,
                                               .revision =
                                                   litryn_editor_session_state(session).revision,
                                               .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                               .target = blank,
                                               .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                               .text = "Z",
                                               .length = 1};
                    litryn_editor_receipt receipt;
                    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                          receipt.status == LITRYN_OK && receipt.update.committed);
                    CHECK(bytes_are(session, FS "Ab\n\n\\format(font-weight:700){cd\n\nZ}}\n"));
                    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                          report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
                    CHECK(undo_step(session, 3, false, &report) &&
                          bytes_are(session, rows[row].expected));
                }
                CHECK(undo_step(session, 4, false, &report) &&
                      bytes_are(session, rows[row].source));
                CHECK(undo_step(session, 5, true, &report) &&
                      bytes_are(session, rows[row].expected));
                CHECK(undo_step(session, 6, false, &report) &&
                      bytes_are(session, rows[row].source));
            }
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count);
        }
    }
#undef FS
    puts("PASS typing over a selection across a block's or a wrapper's blank line makes one "
         "paragraph of the typed text, and a seam inside a grapheme is refused, as the session's "
         "default and as the worker runs it, equal to cold");
    return true;
}

/* Enter over a selection in one paragraph beside structure, in a \block's body as in root text
 * (Outstanding 8): beside a heading, a list, a table, a nested block, a figure and a paragraph
 * holding a note, the selection inside a paragraph, at its start, at its end and all of it (two
 * persistent blanks), each kept structure's text as it was, equal to cold, one Undo step, Undo
 * and Redo exact, the caret at the later paragraph's start; as the session's default and as the
 * worker runs it. Refused with the bytes kept: Enter in a heading's or an item's own text (one
 * paragraph each), and over a selection in a paragraph holding a note mark. */
static bool enter_beside_structure(void)
{
#define EB "\\paginate(text){"
#define EB_FIGURE(first) \
    "\\artwork(mark){\\rectangle(x:0in,y:0in,width:1in,height:0.5in)}\n" \
    "\\paginate(s){\\block{" first "\n\n\\figure{\\group(width:1in,height:0.5in,alt:\"x\"){" \
    "\\mark}\n\\caption{cap}}\n\ncd}}\n"

    static const struct
    {
        const char *source;
        size_t from, to;      /* Logical: from's before side to to's after side. */
        const char *expected; /* NULL: refused. */
        size_t caret;
    } rows[] = {
        /* Logical: Head 0-3, "ab cd" 4-8, "ef" 9-10. */
        {EB "\\block{\\heading{Head}\n\nab cd\n\nef}}\n", 5, 8,
         EB "\\block{\\heading{Head}\n\na\n\nd\n\nef}}\n", 5},
        {EB "\\block{\\heading{Head}\n\nab cd\n\nef}}\n", 4, 6,
         EB "\\block{\\heading{Head}\n\n\\blankline{}\n\n\\space{}cd\n\nef}}\n", 4},
        {EB "\\block{\\heading{Head}\n\nab cd\n\nef}}\n", 8, 9,
         EB "\\block{\\heading{Head}\n\nab c\n\n\\blankline{}\n\nef}}\n", 8},
        {EB "\\block{\\heading{Head}\n\nab cd\n\nef}}\n", 4, 9,
         EB "\\block{\\heading{Head}\n\n\\blankline{}\n\n\\blankline{}\n\nef}}\n", 4},
        {EB "\\heading{Head}\n\nab cd\n\nef}\n", 5, 8, EB "\\heading{Head}\n\na\n\nd\n\nef}\n", 5},
        /* The item's marker and "A" 0-3, "ab cd" 4-8. */
        {EB "\\block{\\list{\\item{A}}\n\nab cd\n\nef}}\n", 5, 8,
         EB "\\block{\\list{\\item{A}}\n\na\n\nd\n\nef}}\n", 5},
        {EB "\\list{\\item{A}}\n\nab cd}\n", 5, 8, EB "\\list{\\item{A}}\n\na\n\nd}\n", 5},
        /* The cells 0-1 and 1-2, "ab cd" 2-6. */
        {EB "\\block{\\table{\\row{x|y}}\n\nab cd\n\nef}}\n", 3, 6,
         EB "\\block{\\table{\\row{x|y}}\n\na\n\nd\n\nef}}\n", 3},
        /* "ab cd" 0-4, the nested block's "xy" 5-6. */
        {EB "\\block{ab cd\n\n\\block{xy}}}\n", 1, 4, EB "\\block{a\n\nd\n\n\\block{xy}}}\n", 1},
        /* "ab" and the note's mark, "cd ef" from 3. */
        {EB "\\block{ab\\footnote{N}\n\ncd ef}}\n", 4, 7,
         EB "\\block{ab\\footnote{N}\n\nc\n\nf}}\n", 4},
        {EB "ab\\footnote{N}\n\ncd ef}\n", 4, 7, EB "ab\\footnote{N}\n\nc\n\nf}\n", 4},
        /* "ab cd" 0-4 before a figure. */
        {EB_FIGURE("ab cd"), 1, 4, EB_FIGURE("a\n\nd"), 1},
        /* Refused: in a heading's text, an item's, and in the paragraph holding the note. */
        {EB "\\heading{Hello}\n\nab cd\n\nef}\n", 1, 3, NULL, 0},
        {EB "\\list{\\item{Abcd}}\n\nef}\n", 4, 6, NULL, 0},
        {EB "\\block{ab\\footnote{N} cd\n\nef}}\n", 3, 5, NULL, 0},
    };

    for (int mode = 0; mode < 2; ++mode)
    {
        for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
        {
            case_line = (int)row;
            litryn_live_native_policy worker = worker_policy(false);
            test_allocator_state memory = {0};
            litryn_live_policy policy = session_policy();
            policy.editable = true;
            if (mode)
            {
                policy.native = &worker;
            }
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create(test_allocator_make(&memory), 2034, &policy,
                                               rows[row].source, strlen(rows[row].source),
                                               &session) == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
            bool committed = false;
            CHECK(range_edit(session, rows[row].from, false, rows[row].to, true, NULL, true, 1,
                             &committed));
            if (committed != (rows[row].expected != NULL))
                fprintf(stderr, "enter beside structure: row %zu %s\n", row,
                        committed ? "committed" : "refused");
            CHECK(committed == (rows[row].expected != NULL));
            CHECK(bytes_are(session, rows[row].expected ? rows[row].expected : rows[row].source));
            if (committed)
            {
                size_t length = 0;
                const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
                CHECK(braces_kept(rows[row].source, strlen(rows[row].source), bytes, length));
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
                size_t caret = 0;
                CHECK(caret_logical(session, &caret));
                if (caret != rows[row].caret)
                    fprintf(stderr, "enter beside structure: row %zu caret %zu\n", row, caret);
                CHECK(caret == rows[row].caret);
                CHECK(undo_step(session, 2, false, &report) &&
                      bytes_are(session, rows[row].source));
                CHECK(undo_step(session, 3, true, &report) &&
                      bytes_are(session, rows[row].expected));
                CHECK(undo_step(session, 4, false, &report) &&
                      bytes_are(session, rows[row].source));
            }
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count);
        }
    }
#undef EB
#undef EB_FIGURE
    puts("PASS Enter over a selection beside a heading, a list, a table, a nested block, a "
         "figure and a note's paragraph, in a block's body and in root text, as the session's "
         "default and as "
         "the worker runs it, equal to cold");
    return true;
}

int main(int argc, char **argv)
{
    test_allocator_state fonts = {0};
    if (!session_fonts(&fonts))
        return 1;
    if (argc == 2 && !strcmp(argv[1], "--enter-beside"))
    {
        const bool passed = enter_beside_structure() && deletion_beside_structure() &&
                            enter_over_selection_in_block() && line_edges_beside_pictures() &&
                            typing_beside_edge_objects();
        litryn_font_opentype_destroy(session_native.fonts);
        return passed ? 0 : 1;
    }
    if (argc == 2 && !strcmp(argv[1], "--figures"))
    {
        /* Figures and anchored objects alone, as the full run also runs them. */
        const bool passed = natural_sizes_follow_their_sources() &&
                            styled_wraps_follow_their_styles() && figure_pictures_follow_edits() &&
                            figure_caption_typing() && artwork_use_editing();
        litryn_font_opentype_destroy(session_native.fonts);
        return passed ? 0 : 1;
    }
    if (argc == 2 && !strcmp(argv[1], "--wrapper-break"))
    {
        const bool passed = wrapper_break_deletion() && flow_typing_and_seams();
        litryn_font_opentype_destroy(session_native.fonts);
        return passed ? 0 : 1;
    }
    if (argc == 2 && !strcmp(argv[1], "--trust"))
    {
        const bool passed = trust_follows_lua_bytes(false) && trust_follows_lua_bytes(true);
        litryn_font_opentype_destroy(session_native.fonts);
        return passed ? 0 : 1;
    }
    if (argc == 2 && !strcmp(argv[1], "--maths"))
    {
        return maths_editing() && broken_maths_editing() && justified_maths_editing() &&
                       maths_beside_wraps_and_columns() && objects_beside_wrap_follow_edits()
                   ? 0
                   : 1;
    }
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
    if (argc == 2 && !strcmp(argv[1], "--blocks"))
    {
        /* Blocks inside paragraphs alone, as the publication run also runs them. */
        const bool passed = blocks_inside_paragraph_editing() && verbatim_indented_editing() &&
                            nested_list_first_editing();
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
    if (argc == 2 && !strcmp(argv[1], "--path"))
    {
        /* Text on a path alone, as the full run also runs it. */
        return path_text_follows_edits() && path_text_caret() && path_text_in_group_edits() &&
                       shaped_frame_in_group_edits() && artwork_outline_frames_follow_edits()
                   ? 0
                   : 1;
    }
    if (argc > 1)
    {
        const bool selected = argc == 2 && !strcmp(argv[1], "--publication");
        const bool passed =
            selected && style_limit_beside_composer() && literal_visual_edits() &&
            flow_counts_tried_first() && fit_plan_binding() && fit_allocation_failures() &&
            continuation_journal() && whitespace_enter_journal() && typed_space_relocation() &&
            publication_journal() && publication_blocked_proof() && publication_extraction() &&
            publication_multiline() && named_selection_journal(false) &&
            named_selection_journal(true) && empty_story_paragraph_style() &&
            empty_line_caret_alignment() && tab_leader_editing() && short_format_typing() &&
            unnamed_frame_typing() && hyphen_typing() && discretionary_hyphen_editing() &&
            drop_cap_editing() && indent_editing() && first_line_editing() &&
            first_line_spans_and_cells() && zero_width_space_editing() && quote_typing() &&
            table_editing() && table_structure_editing() && table_break_editing() &&
            table_row_span_editing() && table_span_editing() && table_turn_editing() &&
            blocks_inside_paragraph_editing() && verbatim_indented_editing() &&
            nested_list_first_editing() && lane_reading_order() && table_cell_deletion() &&
            turned_cell_deletion() && table_row_lines_deletion() && quote_editing() &&
            container_text_editing() && cell_enter_and_empty() && cell_interior_paragraphs() &&
            cell_edges_and_formats() && turned_cell_breaks() && cell_empty_line_backspace() &&
            turned_links_and_spans() && turned_cell_pictures() && page_number_typing() &&
            deleted_page_object_repaints() && heading_keeps_with_list() &&
            blankline_in_block_typing() && figure_caption_typing() && space_kind_editing() &&
            note_editing(false) && note_editing(true) && endnote_edge_editing() &&
            empty_bodies_typing() && style_presets_compose() && composition_settings_compose() &&
            flat_style_writers() && opening_reports_its_search() && tracking_writer_and_caret() &&
            desired_writer_and_caret() && text_overprint_editing() && text_stroke_editing() &&
            gradient_text_editing() && shape_stroke_and_copy_editing() && rounded_edges_editing() &&
            corner_and_styled_editing() && named_paragraph_box_editing() &&
            gradient_stroke_editing() && named_box_records_editing() && arrange_editing() &&
            clip_outline_editing();
        litryn_font_opentype_destroy(session_native.fonts);
        return passed && !fonts.live_count && !fonts.metadata_error ? 0 : 1;
    }
    const int result =
        story_presentation_journal(false) && story_presentation_journal(true) &&
                selected_story_journal() && frame_record_journal(true) &&
                frame_record_journal(false) && order_journal(false) && order_journal(true) &&
                open_failures() && open_with_files() && unstated_positions_update() &&
                image_journal() && image_group_commands() && graphic_journal(0) &&
                graphic_journal(1) && decorations_journal(0) && decorations_journal(1) &&
                decorations_journal(2) && style_declaration_journal(false, false) &&
                style_declaration_journal(true, false) && style_declaration_journal(false, true) &&
                style_declaration_journal(true, true) && style_declaration_journal(false, 2) &&
                style_declaration_journal(true, 2) && style_declaration_journal(false, 3) &&
                style_declaration_journal(true, 3) && style_declaration_journal(false, 4) &&
                style_declaration_journal(true, 4) && style_declaration_journal(false, 5) &&
                style_declaration_journal(true, 5) && style_declaration_journal(false, 6) &&
                style_declaration_journal(true, 6) && style_declaration_journal(false, 7) &&
                style_declaration_journal(true, 7) && style_declaration_journal(false, 8) &&
                style_declaration_journal(true, 8) && anchored_objects_follow_edits() &&
                natural_sizes_follow_their_sources() && styled_wraps_follow_their_styles() &&
                figure_pictures_follow_edits() && edge_objects_follow_edits() &&
                spanning_objects_follow_edits() && text_wrap_follows_edits() &&
                nested_wrap_follows_edits() && artwork_wraps_follow_edits() &&
                text_wrap_windows_follow_edits() && outline_wraps_follow_edits() &&
                outline_wraps_across_columns() && image_outline_wraps_follow_files() &&
                edge_objects_beside_wrap() && text_wrap_example_journey() &&
                shaped_frames_follow_edits() && broken_maths_editing() &&
                justified_maths_editing() && maths_beside_wraps_and_columns() &&
                objects_beside_wrap_follow_edits() && frame_alignment_follows_edits() &&
                grown_frame_follows_edits() && page_copies_follow_edits() &&
                first_baseline_follows_edits() && path_text_follows_edits() && path_text_caret() &&
                path_text_in_group_edits() && shaped_frame_in_group_edits() &&
                artwork_outline_frames_follow_edits() && inline_object_editing() &&
                artwork_use_editing() && maths_editing() && enter_over_selection_in_block() &&
                enter_beside_structure() && line_edges_beside_pictures() &&
                typing_beside_edge_objects() && paragraph_join_in_block() &&
                wrapper_break_deletion() && flow_typing_and_seams() &&
                deletion_in_structure_text() && deletion_beside_structure() &&
                style_declaration_journal(false, 9) && style_declaration_journal(true, 9) &&
                frame_geometry() && frame_column_balance() && frame_allocation_failures() &&
                language_settings() && settings_allocations() && settings() && lifecycle() &&
                large_commands_replay() && trust_follows_lua_bytes(false) &&
                trust_follows_lua_bytes(true) && problems() && checkpoints() &&
                allocation_failures() && construction_and_replay_failures()
            ? 0
            : 1;
    litryn_font_opentype_destroy(session_native.fonts);
    return result || fonts.live_count || fonts.metadata_error;
}
