/* The session tests' shared checks: equal to cold, caret stops and edits, and the case runner. */
#ifndef LITRYN_TEST_EDITOR_SESSION_H
#define LITRYN_TEST_EDITOR_SESSION_H
#include "editor_session.h"
#include "font_catalogue.h"
#include "native_inspection_packet.h"
#include "native_publication.h"
#include "native_scene.h"
#include "resource_digest.h"
#include "test.h"
#include "test_inspection_read.h"
#include "test_live_native.h"
#include "test_output_whole.h"
#include "test_png_fixture.h"
#include "turn_map.h"
#include <math.h>
#include <stdlib.h>

#include <stdio.h>
#include <string.h>
#include <time.h>

static int case_line; /* The settings case being checked, for its failure message. */

static inline bool bytes_are(litryn_editor_session *s, const char *expected)
{
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
    if (length != strlen(expected) || memcmp(bytes, expected, length))
        fprintf(stderr, "BYTES line %d\nBYTES want [%s]\nBYTES got  [%.*s]\n", case_line, expected,
                (int)length, (const char *)bytes);
    CHECK(length == strlen(expected) && !memcmp(bytes, expected, length));
    return true;
}

/* The current page shows its Lua calls' stand-ins exactly when a cold session over the same bytes,
 * trusted or not, does; trusted, its facts equal the cold session's. */
static inline bool same_as_cold(litryn_editor_session *s, bool trusted,
                                const litryn_live_report *warm_report)
{
    size_t length = 0;
    const unsigned char *source = litryn_editor_session_bytes(s, &length);
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    litryn_editor_session *cold = NULL;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 9, &policy,
                                                  (const char *)source, length, NULL, 0, NULL,
                                                  &cold) == LITRYN_OK);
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
    const size_t warm_marked = snapshot_count(&warm, marked);
    const size_t cold_marked = snapshot_count(&expected, marked);
    CHECK(warm_marked != SIZE_MAX && cold_marked != SIZE_MAX);
    CHECK(!warm_marked == trusted && !cold_marked == trusted);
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

/* Block content where block content stands (LANGUAGE "Where blocks stand") composes as a cold
 * session over the same bytes does, and as the complete search does, with plans and pages kept and
 * verified or not, through edits that change its lines: a drop cap in a footnote, whose lines stay
 * together in their area and which, shorter than its cap, takes the cap's lines; lanes in a table's
 * cell, set in its content's width, its row as deep as their band, across a page break; lanes in
 * a footnote, placed whole in their least band, carried whole where they do not fit. Each edit
 * is written at the first occurrence of its anchor, past `skip` bytes, replacing `remove`, then
 * all are undone. */
static inline bool equals_cold(litryn_editor_session *s, const litryn_live_report *warm_report);
static inline bool equals_reference(litryn_editor_session *s,
                                    const litryn_live_report *warm_report);

/* The room these tests give a name or `#N` they write. */
enum
{
    KEY = 64
};

static inline bool session_holds(litryn_editor_session *s, const char *needle);

static inline bool equals_cold(litryn_editor_session *s, const litryn_live_report *warm_report);

/* The current facts equal composing the same bytes cold with the complete search, the optimizer's
 * reference oracle, with no reuse. */
static inline bool equals_reference(litryn_editor_session *s, const litryn_live_report *warm_report)
{
    size_t length = 0;
    const unsigned char *source = litryn_editor_session_bytes(s, &length);
    test_allocator_state memory = {0};
    litryn_live_native_policy native = session_native;
    native.reference_search = true;
    litryn_live_policy policy = session_policy();
    policy.native = &native;
    litryn_editor_session *cold = NULL;
    litryn_live_report report;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 7, &policy,
                                                  (const char *)source, length, NULL, 0, NULL,
                                                  &cold) == LITRYN_OK);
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

/* The caret before logical byte `at` of the published text. */
/* The caret before logical position `at` of the `nth` story that has one, in stop order. */
static inline bool caret_nth(litryn_editor_session *session, size_t at, size_t nth,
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

static inline bool caret_at(litryn_editor_session *session, size_t at, litryn_live_edit_target *out)
{
    return caret_nth(session, at, 0, out);
}

static inline bool type_at(litryn_editor_session *session, size_t at, size_t nth, const char *text,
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

/* One session's facts and PDF proof of a document whose Lua in text made pictures (LANGUAGE
 * §5, §9), shown untrusted, then trusted, before and after an edit, each composition equal to a
 * cold one, kept and verified, or not, or under the worker's policy: two generated figures on one
 * page placing an artwork with a text frame, each giving its input another value, so each draws
 * its own instance with its own text. Every query builds the graph that composed what is shown,
 * drawing what that Lua made, so the proof is that of the same figures written in source and
 * facts are given (without those pictures, both refused). */
static inline litryn_live_native_policy worker_policy(bool verify);

/* Hyphens typed in story text are written as typed, except a `--` at a line's start, which would
 * open a comment: Source writes it `\\--`. A typed `--` elsewhere stays as typed. */
static inline bool equals_cold(litryn_editor_session *s, const litryn_live_report *warm_report);

static inline bool stop_target(litryn_editor_session *session, size_t logical, bool after,
                               litryn_live_edit_target *out);

/* A cold session of the same bytes with the same project font: its facts equal the warm ones, face
 * values included, whatever instances the warm session opened before. */
static inline bool variable_equals_cold(litryn_editor_session *s,
                                        const litryn_live_report *warm_report,
                                        const litryn_vector *font)
{
    size_t length = 0;
    const unsigned char *source = litryn_editor_session_bytes(s, &length);
    litryn_live_policy policy = session_policy();
    litryn_editor_session *cold = NULL;
    litryn_live_report report;
    CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 8, &policy,
                                                  (const char *)source, length, NULL, 0, NULL,
                                                  &cold) == LITRYN_OK);
    CHECK(litryn_editor_session_library_supply(cold, "fonts/serif.ttf", font->data, font->length) ==
          LITRYN_OK);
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
    return true;
}

static inline bool stop_target(litryn_editor_session *session, size_t at, bool after,
                               litryn_live_edit_target *out);

/* A table's cells are its story's text (LANGUAGE §8): typed into in place, a `|` typed in a bare
 * cell written `\\|`, an empty written \\cell{} offering its caret, each equal to a cold compile;
 * a selection across a `|` refuses, so plain text edits never merge cells. */
/* The caret an edit leaves, as the preview takes it: the publication's sections hold the
 * relocated native stop ("relocation": [target, stop]); the next key is typed there. Null when no
 * single caret was relocated. */
static inline bool settled_caret(litryn_editor_session *session, litryn_live_edit_target *out)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
    /* The output, its pieces between the buffer's bytes (a NUL after them). */
    litryn_vector whole;
    CHECK(snapshot_whole(&snap, &whole));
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
        const litryn_inspection_limits limits = {200000, 32000000, 1000,  1000000, 1000,
                                                 10000,  false,    false, 0};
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

/* A Source edit as the editor's object commands make it: `from` replaced by `to`. */
static inline bool replace_in(litryn_editor_session *session, const char *from, const char *to,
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

static inline bool session_holds(litryn_editor_session *s, const char *needle)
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
    fprintf(stderr, "expected [%s] in:\n%.*s\n", needle, (int)length, (const char *)bytes);
    return false;
}

/* The relocated caret returned with each publication, as [target, stop]. */
static inline bool relocated_caret(litryn_editor_session *s, litryn_live_edit_target *out)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    CHECK(litryn_editor_session_snapshot(s, &snap) == LITRYN_OK &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
    const char marker[] = "\"relocation\":[";
    litryn_vector whole;
    CHECK(snapshot_whole(&snap, &whole));
    const unsigned char *html = whole.data;
    const size_t html_length = whole.length;
    for (size_t k = 0; k + sizeof(marker) - 1 <= html_length; ++k)
    {
        if (!memcmp(html + k, marker, sizeof(marker) - 1))
        {
            char text[64] = {0};
            const size_t at = k + sizeof(marker) - 1;
            memcpy(text, html + at, html_length - at < 63 ? html_length - at : 63);
            litryn_vector_destroy(&whole);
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
    litryn_vector_destroy(&whole);
    return false;
}

/* The current facts equal composing the same bytes cold, with no earlier counts. A paragraph whose
 * lines are composed exactly (hyphenated, with desired spacing) holds more allocations at once
 * than the default bookkeeping counts. */
static inline bool equals_cold(litryn_editor_session *s, const litryn_live_report *warm_report)
{
    size_t length = 0;
    const unsigned char *source = litryn_editor_session_bytes(s, &length);
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    litryn_editor_session *cold = NULL;
    litryn_live_report report;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 7, &policy,
                                                  (const char *)source, length, NULL, 0, NULL,
                                                  &cold) == LITRYN_OK);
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

static inline bool stop_target(litryn_editor_session *session, size_t at, bool after,
                               litryn_live_edit_target *out);

/* A whole page's proof, for comparing two states of one session. */
static inline bool proof_of(litryn_editor_session *session, litryn_vector *out)
{
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
    *out = (litryn_vector){0};
    CHECK(litryn_editor_session_proof(session, report.revision, report.publication, false, 0,
                                      SIZE_MAX, false, out) == LITRYN_OK);
    return true;
}

static inline bool same_proof(const litryn_vector *a, const litryn_vector *b)
{
    return a->length == b->length && !memcmp(a->data, b->data, a->length);
}

/* A nested heading's composition is its enclosing block's, field by field (LANGUAGE §6 step 4):
 * the paragraph settings name the enclosing block as its supplier, not its own options; the
 * block's composer written in Source reaches the heading, which recomposes as a cold session over
 * the same bytes does; the heading's own value wins over it; Undo restores both. A list item, a
 * quote, a nested block and a table's cell in it take the block's fields too. With and without
 * plan reuse and its verification. */
static inline bool undo_step(litryn_editor_session *session, size_t sequence, bool redo,
                             litryn_live_report *report);

/* The edit target of the stop at logical position `at` on its `after` side, and its index. */
static inline bool stop_target(litryn_editor_session *session, size_t at, bool after,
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

/* Backspace or Delete as the hosts send it (evaluated_preview.js deletionSelection): the key over
 * the range to the caret's adjacent stop, which must be the one on `to`'s `after` side. */
static inline bool delete_adjacent(litryn_editor_session *session, size_t at, bool after,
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
                               .action = forward ? LITRYN_LIVE_EDIT_DELETE_FORWARD
                                                 : LITRYN_LIVE_EDIT_DELETE_BACKWARD};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    return true;
}

/* An edit of the range between the stops at logical `from` and `to` (each on its `after` side), as
 * the hosts send it: `text` replacing it (empty: a selection's Delete or Backspace), or Enter.
 * Whether it committed; a refusal leaves the bytes exactly as they were. */
static inline bool range_edit_run(litryn_editor_session *session, size_t from, bool from_after,
                                  size_t to, bool to_after, const char *text, bool enter,
                                  size_t sequence, litryn_u64 typing, bool *committed);

static inline bool range_edit(litryn_editor_session *session, size_t from, bool from_after,
                              size_t to, bool to_after, const char *text, bool enter,
                              size_t sequence, bool *committed)
{
    return range_edit_run(session, from, from_after, to, to_after, text, enter, sequence, 0,
                          committed);
}

/* As range_edit, typed in the typing run `typing` (EDITOR_APP "Typing and Undo"; 0: none). */
static inline bool range_edit_run(litryn_editor_session *session, size_t from, bool from_after,
                                  size_t to, bool to_after, const char *text, bool enter,
                                  size_t sequence, litryn_u64 typing, bool *committed)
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
                               .typing = enter ? 0 : typing,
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
static inline bool braces_kept(const char *before, size_t before_length, const unsigned char *after,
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
static inline bool structure_kept(litryn_editor_session *session, const char *const *structure,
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
static inline bool random_range_edits(litryn_editor_session *session, litryn_u64 seed, size_t steps,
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

/* Collapsed Backspace or Delete at the caret's `nth` stop at logical `at` (its `after` side), as
 * the hosts send it at a paragraph edge with no same-Text neighbour. Whether it committed; a
 * refusal leaves the bytes exactly as they were. */
static inline bool caret_delete(litryn_editor_session *session, size_t at, bool after, size_t nth,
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

static inline bool picture_source_edit(litryn_editor_session *session, const char *from,
                                       const char *to, size_t sequence, litryn_live_report *report);

static inline bool pdf_equals_cold(litryn_editor_session *s, const litryn_live_report *warm_report,
                                   const litryn_live_policy *policy);

/* One Source edit replacing the first `from` with `to`, prepared. */
static inline bool picture_source_edit(litryn_editor_session *session, const char *from,
                                       const char *to, size_t sequence, litryn_live_report *report)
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

/* Objects at their column's top or bottom (LANGUAGE §5): paragraph breaks typed before one
 * push its anchor line onto the next page and back, the object going with it; a Source edit of its
 * anchor (above, top, bottom and back), of its caption and of its height each recompose equal to a
 * cold compile, and so does the complete search; a margin note moves with its anchor line and to
 * the other margin; as a session's default and with the worker's reuse, verified. */
static inline bool table_source_edit(litryn_editor_session *session, const char *from,
                                     const char *to, size_t sequence, litryn_live_report *report);

/* A source edit replacing `from` with `to`, committed and composed. */
static inline bool table_source_edit(litryn_editor_session *session, const char *from,
                                     const char *to, size_t sequence, litryn_live_report *report)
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
static inline bool pdf_equals_cold(litryn_editor_session *s, const litryn_live_report *warm_report,
                                   const litryn_live_policy *policy)
{
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
    litryn_vector warm = {0}, expected = {0};
    CHECK(litryn_editor_session_proof(s, warm_report->revision, warm_report->publication, true,
                                      SIZE_MAX, 64 * 1024 * 1024, false, &warm) == LITRYN_OK);
    litryn_editor_session *cold;
    CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 1991, policy,
                                                  (const char *)bytes, length, NULL, 0, NULL,
                                                  &cold) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(cold, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    CHECK(litryn_editor_session_proof(cold, report.revision, report.publication, true, SIZE_MAX,
                                      64 * 1024 * 1024, false, &expected) == LITRYN_OK);
    const bool same =
        warm.length == expected.length && !memcmp(warm.data, expected.data, expected.length);
    litryn_vector_destroy(&warm);
    litryn_vector_destroy(&expected);
    litryn_editor_session_destroy(cold);
    CHECK(same);
    return true;
}

/* A session's proof against a cold session of the same bytes holding the same font and drawing. */
static inline bool svg_text_equals_cold(litryn_editor_session *s,
                                        const litryn_live_report *warm_report,
                                        const litryn_live_policy *policy, const litryn_vector *font,
                                        const char *drawing)
{
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
    litryn_vector warm = {0}, expected = {0};
    CHECK(litryn_editor_session_proof(s, warm_report->revision, warm_report->publication, true,
                                      SIZE_MAX, 64 * 1024 * 1024, false, &warm) == LITRYN_OK);
    litryn_editor_session *cold;
    CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 1991, policy,
                                                  (const char *)bytes, length, NULL, 0, NULL,
                                                  &cold) == LITRYN_OK);
    CHECK(litryn_editor_session_library_supply(cold, "fonts/tinos.ttf", font->data, font->length) ==
              LITRYN_OK &&
          litryn_editor_session_library_supply(cold, "images/label.svg", drawing,
                                               strlen(drawing)) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(cold, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    CHECK(litryn_editor_session_proof(cold, report.revision, report.publication, true, SIZE_MAX,
                                      64 * 1024 * 1024, false, &expected) == LITRYN_OK);
    const bool same =
        warm.length == expected.length && !memcmp(warm.data, expected.data, expected.length);
    litryn_vector_destroy(&warm);
    litryn_vector_destroy(&expected);
    litryn_editor_session_destroy(cold);
    CHECK(same);
    return true;
}

/* A table breaking between rows under edits (LANGUAGE §8), each equal to a cold compile: frames
 * a and b hold four 18pt lines each and frame c on the next page six. The header row keeps with
 * the first body row, the last body row with the footer row. Typing in a row after the break, a
 * paragraph added before the table (rows move across both breaks), a row made two lines deep, a
 * header cell's text changed at its height, rows deleted (rows move back), the paragraph
 * removed again, and the counts of header and footer rows changed. */
/* A broken table's inspection packet (OUTPUT): encoded and decoded whole, and in
 * publication units flattened to the same bytes and decoded as the browser's reader does, its
 * repeated rows' read-only bands included. */
static inline bool table_packet_round_trip(litryn_editor_session *session)
{
    litryn_live_snapshot snap;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK);
    test_allocator_state packed = {0};
    const litryn_allocator a = test_allocator_make(&packed);
    const litryn_inspection_limits limits = {200000, 32000000, 1000,  1000000, 1000,
                                             10000,  false,    false, 0};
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
                                            16000000, &units, &ends, NULL) == LITRYN_OK);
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

/* One Undo (or Redo) command, prepared, equal to cold. */
static inline bool undo_step(litryn_editor_session *session, size_t sequence, bool redo,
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

/* The editor worker's own policy (app/editor_worker.c): plans, sections and glyph runs reused,
 * pages reused without verification, retained bytes on their own allocator, queries answered by
 * the inspection module; `verify` checks each page reused against a fresh one instead. */
static inline litryn_live_native_policy worker_policy(bool verify)
{
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse =
        verify ? LITRYN_PUBLICATION_REUSE_VERIFY : LITRYN_PUBLICATION_REUSE_ON;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries_elsewhere = true;
    return worker;
}

/* Backspace or Delete from the stop `stop` of `caret`'s snapshot, as the hosts send it
 * (evaluated_preview.js deletionSelection): the range to the adjacent stop where the caret has a
 * same-target neighbour, else the collapsed action. Whether it committed; a refusal keeps the
 * bytes. */
static inline bool key_delete_run(litryn_editor_session *session, litryn_live_edit_target caret,
                                  bool forward, size_t sequence, litryn_u64 typing,
                                  bool *committed);

static inline bool key_delete(litryn_editor_session *session, litryn_live_edit_target caret,
                              bool forward, size_t sequence, bool *committed)
{
    return key_delete_run(session, caret, forward, sequence, 0, committed);
}

/* As key_delete, typed in the typing run `typing` (EDITOR_APP "Typing and Undo"; 0: none). */
static inline bool key_delete_run(litryn_editor_session *session, litryn_live_edit_target caret,
                                  bool forward, size_t sequence, litryn_u64 typing, bool *committed)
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
                               .typing = typing,
                               .target = caret};
    /* As the hosts send it: the key, with the range to its adjacent stop where there is one. */
    c.action = forward ? LITRYN_LIVE_EDIT_DELETE_FORWARD : LITRYN_LIVE_EDIT_DELETE_BACKWARD;
    if (hit.outcome == LITRYN_NATIVE_EDIT_CARET)
    {
        c.target.focus = hit.stop.id;
    }
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
    static char before[65536];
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
static inline bool caret_logical(litryn_editor_session *session, size_t *out)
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

static inline bool composes_cold(litryn_editor_session *s);

static inline bool composes_cold(litryn_editor_session *s);

/* Whether the session's bytes compose cold without a refusal: a \\block inside a paragraph
 * (LANGUAGE §12) refuses the publication. */
static inline bool composes_cold(litryn_editor_session *s)
{
    size_t length = 0;
    const unsigned char *source = litryn_editor_session_bytes(s, &length);
    litryn_live_policy policy = session_policy();
    litryn_editor_session *cold = NULL;
    litryn_live_report report;
    CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 7, &policy,
                                                  (const char *)source, length, NULL, 0, NULL,
                                                  &cold) == LITRYN_OK);
    const bool composed = litryn_editor_session_prepare(cold, &report) == LITRYN_OK &&
                          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK;
    litryn_editor_session_destroy(cold);
    if (!composed)
        fprintf(stderr, "refused cold: %.*s\n", (int)length, (const char *)source);
    return composed;
}

/* A case list's cases in order. ctest runs each list in shards (--shard K/M takes every M-th
 * case from the K-th, so long neighbours spread), each shard its own process with its own fonts;
 * --list K/M names a shard's cases, and --check-shards M proves the M shards together take every
 * case exactly once. After a failure a shard's remaining cases are skipped. */
typedef enum
{
    CASES_RUN,
    CASES_LIST,
    CASES_COUNT, /* Count the selected cases in taken, running nothing. */
} case_mode;

typedef struct
{
    size_t shard; /* 1-based; 0 takes every case. */
    size_t shards;
    case_mode mode;
    size_t *taken; /* CASES_COUNT: per case, how many shards took it. */
    size_t taken_count;
    size_t count; /* Cases seen, selected or not. */
} case_selection;

/* Whether this case runs: every case is counted, whether or not it is selected. */
static inline bool case_runs(case_selection *selection, const char *name)
{
    const size_t index = selection->count++;
    if (selection->shard && index % selection->shards != selection->shard - 1)
    {
        return false;
    }
    if (selection->mode == CASES_LIST)
    {
        printf("%s\n", name);
    }
    if (selection->mode == CASES_COUNT && index < selection->taken_count)
    {
        ++selection->taken[index];
    }
    return selection->mode == CASES_RUN;
}

#define SESSION_CASE(call) \
    do \
    { \
        if (case_runs(selection, #call) && passed) \
        { \
            const clock_t started = clock(); \
            passed = (call); \
            printf("case %s %s %.1fs\n", #call, passed ? "passed" : "FAILED", \
                   (double)(clock() - started) / CLOCKS_PER_SEC); \
        } \
    } while (0)

/* Every case in exactly one of the shards: the selection ctest's shard entries run. */
static inline bool shards_partition(bool (*cases)(case_selection *), const char *list,
                                    size_t shards)
{
    case_selection all = {.mode = CASES_COUNT};
    CHECK(cases(&all) && all.count > 0);
    CHECK(shards > 0 && shards <= all.count);
    size_t *taken = calloc(all.count, sizeof(*taken));
    CHECK(taken);
    bool each_once = true;
    for (size_t k = 1; k <= shards; ++k)
    {
        case_selection one = {.shard = k,
                              .shards = shards,
                              .mode = CASES_COUNT,
                              .taken = taken,
                              .taken_count = all.count};
        each_once = each_once && cases(&one) && one.count == all.count;
    }
    for (size_t i = 0; i < all.count; ++i)
    {
        if (taken[i] != 1)
        {
            fprintf(stderr, "case %zu taken by %zu of %zu shards\n", i, taken[i], shards);
            each_once = false;
        }
    }
    free(taken);
    CHECK(each_once);
    printf("PASS %s shards: %zu cases in %zu shards, each exactly once\n", list, all.count, shards);
    return true;
}

/* The session's list, or with --publication first the publication session's (NULL where an
 * executable holds no such list): all of it, one shard (ctest runs each), a shard's names, or the
 * check that the shards take every case exactly once. */
static inline int run_case_lists(int argc, char **argv, bool (*session_list)(case_selection *),
                                 bool (*publication_list)(case_selection *),
                                 const test_allocator_state *fonts)
{
    const bool publication = argc >= 2 && !strcmp(argv[1], "--publication");
    bool (*const cases)(case_selection *) = publication ? publication_list : session_list;
    const int first = publication ? 2 : 1;
    if (!cases)
    {
        fprintf(stderr, "no %s cases here\n",
                publication ? "publication session" : "editor session");
        litryn_font_opentype_destroy(session_native.fonts);
        return 2;
    }
    if (argc == first + 2 && !strcmp(argv[first], "--check-shards"))
    {
        const bool passed =
            shards_partition(cases, publication ? "publication session" : "editor session",
                             strtoul(argv[first + 1], NULL, 10));
        litryn_font_opentype_destroy(session_native.fonts);
        return passed ? 0 : 1;
    }
    case_selection selection = {.shards = 1};
    if (argc == first + 2 && (!strcmp(argv[first], "--shard") || !strcmp(argv[first], "--list")))
    {
        char *end = NULL;
        selection.shard = strtoul(argv[first + 1], &end, 10);
        selection.shards = *end == '/' ? strtoul(end + 1, &end, 10) : 0;
        selection.mode = !strcmp(argv[first], "--list") ? CASES_LIST : CASES_RUN;
        if (*end || !selection.shards || !selection.shard || selection.shard > selection.shards)
        {
            fprintf(stderr, "usage: %s [--publication] [--shard|--list K/M]\n", argv[0]);
            litryn_font_opentype_destroy(session_native.fonts);
            return 2;
        }
    }
    else if (argc > first)
    {
        fprintf(stderr, "unknown arguments\n");
        litryn_font_opentype_destroy(session_native.fonts);
        return 2;
    }
    const bool passed = cases(&selection);
    litryn_font_opentype_destroy(session_native.fonts);
    return !passed || fonts->live_count || fonts->metadata_error;
}

/* The caret a click on source byte `at` gives, false for none. */
static inline bool byte_stop(litryn_editor_session *session, size_t at,
                             litryn_live_edit_target *out)
{
    litryn_editor_receipt receipt;
    const litryn_editor_command q = {
        .revision = litryn_editor_session_state(session).revision, .from = at, .to = at};
    const bool found = litryn_editor_session_reveal(session, &q, &receipt) == LITRYN_OK &&
                       receipt.status == LITRYN_OK;
    *out = receipt.reveal;
    return found;
}

/* The paragraph's fields at a target, nothing chosen for text typed there. */
static inline litryn_result paragraph_fields(litryn_editor_session *session,
                                             litryn_live_edit_target at, size_t cap,
                                             litryn_vector *out)
{
    const litryn_editor_command read = {.target = at};
    return litryn_editor_session_paragraph_fields(session, &read, cap, out);
}

static inline bool target_of(litryn_editor_session *session, size_t anchor, size_t focus,
                             litryn_live_edit_target *out)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    litryn_native_edit_stop stop;
    if (litryn_editor_session_snapshot(session, &snap) != LITRYN_OK || !snap.interaction ||
        litryn_native_edit_get(snap.interaction, &geometry) != LITRYN_OK ||
        litryn_native_edit_stop_get(snap.interaction, geometry.identity, anchor, &stop) !=
            LITRYN_OK)
    {
        return false;
    }
    *out = (litryn_live_edit_target){.epoch = snap.epoch,
                                     .generation = snap.generation,
                                     .revision = snap.revision,
                                     .attempt = snap.attempt,
                                     .publication = snap.publication,
                                     .evaluation = geometry.identity.evaluation,
                                     .resources = geometry.identity.resources,
                                     .target = stop.target,
                                     .anchor = anchor,
                                     .focus = focus};
    return true;
}

static inline bool ready(litryn_editor_session *session)
{
    litryn_live_report report;
    return litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
           report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK;
}

/* The caret or selection an edit leaves, as the page takes it (native_relocation.c). */
static inline bool settled_selection(litryn_editor_session *session, litryn_live_edit_target *out)
{
    litryn_live_snapshot snap;
    litryn_vector whole;
    if (!ready(session) || litryn_editor_session_snapshot(session, &snap) != LITRYN_OK ||
        !snapshot_whole(&snap, &whole))
    {
        return false;
    }
    static const char marker[] = "\"relocation\":[", focus_marker[] = "\"relocationFocus\":";
    unsigned long long target = 0, anchor = 0, focus = 0;
    bool found = false, range = false;
    const char *const bytes = whole.data;
    for (size_t i = 0; i + sizeof(focus_marker) - 1 <= whole.length; ++i)
    {
        if (!memcmp(bytes + i, marker, sizeof(marker) - 1))
        {
            found = sscanf(bytes + i + sizeof(marker) - 1, "%llu,%llu]", &target, &anchor) == 2;
        }
        else if (!memcmp(bytes + i, focus_marker, sizeof(focus_marker) - 1))
        {
            range = sscanf(bytes + i + sizeof(focus_marker) - 1, "%llu", &focus) == 1;
            break;
        }
    }
    litryn_vector_destroy(&whole);
    return found && target_of(session, (size_t)anchor, (size_t)(range ? focus : anchor), out);
}

#endif
