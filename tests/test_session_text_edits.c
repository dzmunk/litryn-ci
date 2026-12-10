/* The session's text edits over the planner case corpus: typing, Enter, Backspace, Delete, a
 * line break, a range's replacement, erasure and Enter, and an inline format, each addressed by
 * source bytes and sent as the hosts send it. A commit writes exactly the expected bytes, composes
 * equal to a cold session and is one Undo step back to every byte; a refusal keeps every byte. The
 * cases are those the authored planners took from the former visual action layer;
 * `session_text_edit_cases.h` keeps each with the cause of any difference from that route. */
#include "editor_session.h"
#include "source_projection.h"
#include "test.h"
#include "test_live_native.h"
#include "test_output_whole.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* A run of bytes repeated `count` times. */
typedef struct edit_segment
{
    const char *bytes;
    size_t length, count;
} edit_segment;

/* A source's bytes, or (bytes NULL) the concatenation of its segments: a large source of the
 * former tests is generated as they generated it, a pattern repeated. */
typedef struct edit_case_source
{
    const char *bytes;
    size_t length;
    const edit_segment *segments;
    size_t segment_count;
} edit_case_source;

typedef enum edit_kind
{
    EDIT_TYPE,
    EDIT_ENTER,
    EDIT_BACKSPACE,
    EDIT_DELETE,
    EDIT_LINE_BREAK,
    EDIT_FORMAT, /* text: the wrapper kind and its state */
    EDIT_REPLACE,
    EDIT_ERASE,
    EDIT_RANGE_ENTER
} edit_kind;

typedef enum edit_at
{
    AT_BEFORE, /* a caret before the next character */
    AT_AFTER,  /* a caret after the previous one */
    AT_RANGE
} edit_at;

/* Each case's relation to the former planner route, by cause: which side is right. */
typedef enum edit_class
{
    CLASS_SAME, /* the former route wrote the same bytes, or refused alike */
    /* The session is right: */
    CLASS_LINE_ENDING,   /* a new separator takes the document's line ending, its first; the
                            former route took one from its caller */
    CLASS_STORY_EMPTIED, /* deleting a story's last text empties its braces (PUBLISHING
                            "Continuation"); the former route left `\blankline{}`, as a paragraph
                            among others still does (the cases with a `Tail` paragraph) */
    CLASS_NO_VACANCY,    /* where the former route left a right vacancy or a caret in an
                            existing gap, the session, which has no vacant-gap caret
                            (OUTPUT), writes a `\blankline{}` paragraph */
    CLASS_GAP_TARGET,    /* the former caret was a paragraph-start gap; the session's caret at
                            that byte is in the text beside it */
    CLASS_NO_STOP,       /* the former caret, before a space that follows a fixed-width
                            space, has no stop of its own: the session's is after that space,
                            which merges into it and stays (LANGUAGE §8) */
    CLASS_VISIBLE_NOOP,  /* typing over a selection what it already shows keeps its bytes
                            (a space over `\space{}` or a run of spaces) */
    CLASS_ADMITS,        /* the session writes what the former route's narrower profiles
                            refused or left alone: an empty replacement deletes, a line break
                            in a wrapper, Strong inside a `\format`, a soft space kept as
                            `\space{}` at a paragraph's edge, hyphens joined into `--` (prose),
                            text beside `--keep` (prose) or a comment line, an empty
                            paragraph deleted across a comment line (the comment is no
                            barrier, the maintainer's ruling of 4 Dec); a paragraph with a
                            comment line inside it, paragraphs joined across one, a
                            selection holding a comment line whole with its text, which
                            deletes it (the brief of 5 Dec); and what the general edit takes
                            (EDITING "The general edit"): a range over an empty wrapper or a
                            forced break, Enter over all of a paragraph's text, a deletion
                            leaving a line between forced breaks, comments kept at the edge */
    CLASS_SEAM_SPACES,   /* Enter leaves the spaces beside it where they are written, and a
                            join keeps the spaces written at the seam, the left paragraph's
                            when both have some (EDITING "Enter", "Joins"), so Enter and a
                            join undo each other byte for byte; the former route dropped them */
    CLASS_MARKER_SIDE,   /* a marker goes with the line endings of one side only, the other's
                            staying as written (EDITING "Marker correction"); the former route
                            rewrote the separator */
    /* The former route admitted what the contract refuses: */
    CLASS_BLANK_ENDPOINT,  /* a range starting or ending at a `\blankline{}` marker: blank
                              cells are no cross-target range's endpoints (OUTPUT) */
    CLASS_SEPARATORS_ONLY, /* a range holding only paragraph separators (and blank lines) has
                              no logical extent: its ends are one logical position, no native
                              range (EDITING "Range deletion"); Backspace or Delete joins the
                              paragraphs */
    CLASS_INSIDE_GRAPHEME, /* the caret stood inside a grapheme: between a space (an explicit
                              one too) and the combining mark shaped apart from it, as the
                              former route had it, or between the texts of a grapheme across
                              texts: stops stand at grapheme boundaries only (EDITING "Unicode
                              boundaries"), so the session has no caret there, which the case checks
                            */
    CLASS_ACROSS_TEXTS,    /* a grapheme across texts (a mark opening a span after its base) is
                              one caret unit, however it is shaped: Backspace or Delete beside it
                              takes it whole, the emptied span with it, and its end stop stands
                              in the span */
    CLASS_JOINED,          /* the edit brings a combining mark against the text before it, which
                              joins it, one grapheme: the caret stands after that grapheme, at the
                              first stop past the edit's end (EDITING "Displayed seams") */
    CLASS_COUNT
} edit_class;

static const char *const class_names[CLASS_COUNT] = {
    "same",           "line ending",     "story emptied",   "no vacancy",   "gap target",
    "no stop",        "visible no-op",   "admits",          "seam spaces",  "marker side",
    "blank endpoint", "separators only", "inside grapheme", "across texts", "joined"};

typedef struct edit_case
{
    unsigned source;
    edit_kind kind;
    size_t from, to;
    edit_at at;
    const char *text;
    size_t text_length;
    bool committed;
    size_t start, removed; /* the expected edit of the source, when committed */
    const char *insert;
    size_t insert_length;
    edit_class relation;
} edit_case;

/* A case's expected insert too long for one literal (its `insert` NULL), as segments. */
typedef struct edit_case_insert
{
    unsigned source;
    size_t from, to;
    const char *text;
    const edit_segment *segments;
    size_t segment_count;
} edit_case_insert;

#include "session_text_edit_cases.h"

#define PREFIX "\\paginate(s){"
#define SUFFIX "}\n"

/* The stop at the same place as `stop` on the given side, if the interaction has one. */
static bool stop_side(litryn_editor_session *s, size_t stop, bool after, size_t *out)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    litryn_native_edit_stop base;
    if (litryn_editor_session_snapshot(s, &snap) != LITRYN_OK || !snap.interaction ||
        litryn_native_edit_get(snap.interaction, &geometry) != LITRYN_OK ||
        litryn_native_edit_stop_get(snap.interaction, geometry.identity, stop, &base) != LITRYN_OK)
        return false;
    for (size_t i = 0; i < geometry.count * 2; ++i)
    {
        litryn_native_edit_stop other;
        if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &other) ==
                LITRYN_OK &&
            other.logical == base.logical && other.after == after && other.target == base.target)
        {
            *out = i;
            return true;
        }
    }
    return false;
}

/* The source range from..to as the source pane reveals it; a range's ends one at a time when the
 * whole range is not one exact selection. */
static bool reveal(litryn_editor_session *s, litryn_u64 revision, size_t from, size_t to,
                   litryn_live_edit_target *out)
{
    litryn_editor_command q = {.revision = revision, .from = from, .to = to};
    litryn_editor_receipt receipt;
    if (litryn_editor_session_reveal(s, &q, &receipt) == LITRYN_OK && receipt.has_selection)
    {
        *out = receipt.reveal;
        return true;
    }
    if (from == to)
        return false;
    litryn_editor_receipt end;
    q.to = from;
    if (litryn_editor_session_reveal(s, &q, &receipt) != LITRYN_OK || !receipt.has_selection)
        return false;
    q.from = q.to = to;
    if (litryn_editor_session_reveal(s, &q, &end) != LITRYN_OK || !end.has_selection)
        return false;
    *out = receipt.reveal;
    out->focus = end.reveal.anchor;
    return true;
}

static bool equals_cold(litryn_editor_session *warm, const litryn_live_report *warm_report)
{
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(warm, &length);
    litryn_live_policy policy = session_policy();
    litryn_editor_session *cold = NULL;
    litryn_live_report report;
    CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 7, &policy,
                                                  (const char *)bytes, length, NULL, 0, NULL,
                                                  &cold) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(cold, &report) == LITRYN_OK);
    if (report.phase != warm_report->phase || report.status != warm_report->status)
        fprintf(stderr, "cold %d/%d, warm %d/%d\n", (int)report.phase, (int)report.status,
                (int)warm_report->phase, (int)warm_report->status);
    CHECK(report.phase == warm_report->phase && report.status == warm_report->status);
    if (report.phase != LITRYN_LIVE_READY || report.status != LITRYN_OK)
    {
        litryn_editor_session_destroy(cold);
        return true;
    }
    litryn_vector a = {0}, b = {0};
    CHECK(litryn_editor_session_facts(warm, warm_report->revision, warm_report->publication,
                                      (size_t)1 << 28, &a) == LITRYN_OK);
    CHECK(litryn_editor_session_facts(cold, report.revision, report.publication, (size_t)1 << 28,
                                      &b) == LITRYN_OK);
    const bool same = a.length == b.length && !memcmp(a.data, b.data, a.length);
    litryn_vector_destroy(&a);
    litryn_vector_destroy(&b);
    litryn_editor_session_destroy(cold);
    CHECK(same);
    return true;
}

/* The caret an edit leaves, as the preview takes it: the publication holds the relocated native
 * stop ("relocation": [target, stop], with "relocationFocus" for a range). False when none was
 * relocated. */
static bool relocation(litryn_editor_session *session, size_t *stop, size_t *focus, bool *range)
{
    litryn_live_snapshot snap;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK);
    litryn_vector whole;
    CHECK(snapshot_whole(&snap, &whole));
    CHECK(litryn_vector_append(&whole, "", 1) == LITRYN_OK);
    static const char marker[] = "\"relocation\":", focused[] = "\"relocationFocus\":";
    const char *at = NULL, *other = NULL;
    for (size_t i = 0; i + sizeof(focused) - 1 <= whole.length; ++i)
    {
        const char *here = (const char *)whole.data + i;
        at = !at && !memcmp(here, marker, sizeof(marker) - 1) ? here : at;
        other = !other && !memcmp(here, focused, sizeof(focused) - 1) ? here : other;
    }
    unsigned long long target = 0, anchor = 0, end = 0;
    const bool found = at && sscanf(at, "\"relocation\":[%llu,%llu]", &target, &anchor) == 2;
    *range = found && other && sscanf(other, "\"relocationFocus\":%llu", &end) == 1;
    *stop = (size_t)anchor;
    *focus = *range ? (size_t)end : (size_t)anchor;
    litryn_vector_destroy(&whole);
    return found;
}

/* The caret a commit leaves stands where the edit ended in the displayed text, whose logical
 * offsets count the text before it (paragraphs adjoin, no separator counted): after typed text
 * (a typed line break one unit), at a deletion's start, at the new paragraph's start after Enter
 * (where a space before the caret, now ending its paragraph, reads nothing: EDITING
 * "Normalization"), and a format keeps its selection. `extent` is the edit's logical extent and
 * whether a displayed space precedes it. A story left with no caret line (one holding only a
 * comment: the gap planner owns no trivia) has nothing to relocate. */
/* Commits whose caret was checked, and those the check could not place: a format with no
 * revealed range, a commit that does not compose. */
static size_t carets_checked, carets_unplaced, carets_uncomposed;

static bool caret_settled(litryn_editor_session *s, const edit_case *c, const size_t extent[3])
{
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    CHECK(litryn_editor_session_snapshot(s, &snap) == LITRYN_OK && snap.interaction &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
    size_t stop = 0, focus = 0;
    bool range = false;
    const bool found = relocation(s, &stop, &focus, &range);
    if (!found)
    {
        if (geometry.count)
            fprintf(stderr, "  no caret relocated\n");
        return !geometry.count;
    }
    litryn_native_edit_stop a, b;
    CHECK(litryn_native_edit_stop_get(snap.interaction, geometry.identity, stop, &a) == LITRYN_OK &&
          litryn_native_edit_stop_get(snap.interaction, geometry.identity, focus, &b) == LITRYN_OK);
    if (extent[0] == SIZE_MAX)
    {
        ++carets_unplaced;
        return true; /* No stops of the edit's own to compare with (a format with no reveal). */
    }
    ++carets_checked;
    size_t want = extent[0], want_end = extent[0];
    switch (c->kind)
    {
        case EDIT_TYPE:
        case EDIT_REPLACE:
            want = want_end = extent[0] + c->text_length;
            break;
        case EDIT_LINE_BREAK:
            want = want_end = extent[0] + 1;
            break;
        case EDIT_ENTER:
        case EDIT_RANGE_ENTER:
            want = want_end = extent[0] - extent[2];
            break;
        case EDIT_FORMAT:
            want_end = extent[1];
            break;
        default:
            /* A deletion that took the space before it too (an object deleted at its paragraph's
             * end: no space is left at the edge) leaves the caret before that space. */
            if (extent[2])
            {
                want = want_end = extent[0] - extent[2];
            }
            /* Backspace's caret stays before the text it stood before, past the space the join
             * shows; Delete's stays where it was. */
            if (c->relation == CLASS_SEAM_SPACES && c->kind == EDIT_BACKSPACE)
            {
                want = want_end = extent[0] + 1;
            }
            break;
    }
    const size_t first = a.logical < b.logical ? a.logical : b.logical;
    const size_t last = a.logical < b.logical ? b.logical : a.logical;
    if (c->relation == CLASS_JOINED && first == last && first > want)
    {
        /* No stop stands between the edit's end and the caret: it is the grapheme's end. */
        for (size_t i = 0; i < geometry.count * 2; ++i)
        {
            litryn_native_edit_stop between;
            if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &between) ==
                    LITRYN_OK &&
                between.logical >= want && between.logical < first)
            {
                return false;
            }
        }
        want = want_end = first;
    }
    if (first != want || last != want_end)
        fprintf(stderr, "  caret [%zu, %zu], want [%zu, %zu] (edit [%zu, %zu])\n", first, last,
                want, want_end, extent[0], extent[1]);
    return first == want && last == want_end;
}

/* --keep-going: every case runs and each difference is reported, for keeping the table. */
static bool keep_going;
/* --allocation: the allocation attempt of the edit's execution that fails (0: none), and the
 * attempts the edit made when none failed. */
static size_t fail_at, edit_attempts;

static bool run_case(size_t index, const edit_case *c, bool corrupt)
{
    const edit_case_source *source = &edit_case_sources[c->source];
    const size_t prefix = sizeof(PREFIX) - 1, suffix = sizeof(SUFFIX) - 1;
    const size_t length = prefix + source->length + suffix;
    const size_t expected_length = c->committed ? length - c->removed + c->insert_length : length;
    /* Buffers kept and grown across cases. */
    static unsigned char *document, *expected, *text;
    static size_t capacity;
    if (capacity < length || capacity < expected_length)
    {
        capacity = length > expected_length ? length : expected_length;
        free(document);
        free(expected);
        free(text);
        document = malloc(capacity);
        expected = malloc(capacity);
        text = malloc(capacity);
        CHECK(document && expected && text);
    }
    const unsigned char *bytes = (const unsigned char *)source->bytes;
    if (!bytes)
    {
        size_t at = 0;
        for (size_t i = 0; i < source->segment_count; ++i)
            for (size_t k = 0; k < source->segments[i].count; ++k)
            {
                CHECK(at + source->segments[i].length <= source->length);
                memcpy(text + at, source->segments[i].bytes, source->segments[i].length);
                at += source->segments[i].length;
            }
        CHECK(at == source->length);
        bytes = text;
    }
    /* A leading BOM stays the file's: before the prefix, every later offset unchanged. */
    const size_t bom = source->length >= 3 && !memcmp(bytes, "\xef\xbb\xbf", 3) ? 3 : 0;
    memcpy(document, bytes, bom);
    memcpy(document + bom, PREFIX, prefix);
    memcpy(document + bom + prefix, bytes + bom, source->length - bom);
    memcpy(document + prefix + source->length, SUFFIX, suffix);
    if (c->committed)
    {
        const size_t at = prefix + c->start;
        memcpy(expected, document, at);
        if (c->insert)
            memcpy(expected + at, c->insert, c->insert_length);
        else
        {
            const edit_case_insert *long_insert = NULL;
            for (size_t i = 0; i < sizeof(edit_case_inserts) / sizeof(*edit_case_inserts); ++i)
                if (edit_case_inserts[i].source == c->source &&
                    edit_case_inserts[i].from == c->from && edit_case_inserts[i].to == c->to &&
                    !memcmp(edit_case_inserts[i].text, c->text, 2))
                    long_insert = &edit_case_inserts[i];
            CHECK(long_insert);
            size_t written = 0;
            for (size_t i = 0; i < long_insert->segment_count; ++i)
                for (size_t k = 0; k < long_insert->segments[i].count; ++k)
                {
                    CHECK(written + long_insert->segments[i].length <= c->insert_length);
                    memcpy(expected + at + written, long_insert->segments[i].bytes,
                           long_insert->segments[i].length);
                    written += long_insert->segments[i].length;
                }
            CHECK(written == c->insert_length);
        }
        memcpy(expected + at + c->insert_length, document + at + c->removed,
               length - at - c->removed);
    }
    else
        memcpy(expected, document, length);
    if (corrupt)
        expected[prefix + bom] ^= 1;

    /* A source over 4 KiB holds more blocks than the counting allocator tracks at a bearable
     * cost: its session takes the system allocator (the smaller cases and the allocation sweeps
     * check what is freed). */
    static test_allocation tracking[1 << 14];
    memset(tracking, 0, sizeof(tracking));
    test_allocator_state memory = {.tracking = tracking,
                                   .tracking_capacity = sizeof(tracking) / sizeof(*tracking)};
    const bool counted = source->length <= 4096;
    litryn_live_policy policy = session_policy();
    litryn_editor_session *s = NULL;
    litryn_live_report report;
    CHECK(litryn_editor_session_create_with_files(
              counted ? test_allocator_make(&memory) : litryn_allocator_system(), 1974, &policy,
              (const char *)document, length, NULL, 0, NULL, &s) == LITRYN_OK);
    if (litryn_editor_session_prepare(s, &report) != LITRYN_OK ||
        report.phase != LITRYN_LIVE_READY || report.status != LITRYN_OK)
        fprintf(stderr, "case %zu: source %u does not compose (%d/%d)\n", index, c->source,
                (int)report.phase, (int)report.status);
    CHECK(report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    const litryn_u64 revision = litryn_editor_session_state(s).revision;
    /* The source pane's UTF-16 units: a CRLF is one, the BOM none. */
    litryn_source_projection *units = NULL;
    size_t from = 0, to = 0;
    CHECK(litryn_source_projection_create(litryn_allocator_system(), document, length, 1,
                                          (size_t)1 << 20, &units) == LITRYN_OK);
    CHECK(litryn_source_projection_to_utf16(units, 1, prefix + c->from, &from) == LITRYN_OK &&
          litryn_source_projection_to_utf16(units, 1, prefix + c->to, &to) == LITRYN_OK);
    litryn_source_projection_destroy(units);
    litryn_editor_command command = {.sequence = 1, .revision = revision};
    litryn_editor_receipt receipt = {0};
    if (c->kind == EDIT_FORMAT)
    {
        command.kind = LITRYN_EDITOR_SET_FORMAT;
        command.from = from;
        command.to = to;
        command.wrapper = (litryn_authored_wrapper_kind)c->text[0];
        command.wrapper_state = (litryn_authored_edit_wrapper_state)c->text[1];
    }
    else
    {
        command.kind = LITRYN_EDITOR_VISUAL_EDIT;
        if (c->relation == CLASS_INSIDE_GRAPHEME)
        {
            litryn_live_edit_target none;
            CHECK(!c->committed && !reveal(s, revision, from, to, &none));
            litryn_editor_session_destroy(s);
            CHECK(!memory.live_count);
            return true;
        }
        if (!reveal(s, revision, from, to, &command.target))
        {
            fprintf(stderr, "case %zu: no stop at [%zu, %zu) of [%.*s]\n", index, c->from, c->to,
                    (int)(length > 200 ? 200 : length), (const char *)document);
            if (keep_going)
            {
                litryn_editor_session_destroy(s);
                return false;
            }
            CHECK(false);
        }
        size_t side;
        litryn_editor_command previous = {.revision = revision, .from = from - 1, .to = from};
        litryn_editor_receipt before;
        /* After the previous character: the end of a selection of it, where one maps. */
        if (c->at == AT_AFTER && from &&
            litryn_editor_session_reveal(s, &previous, &before) == LITRYN_OK &&
            before.has_selection && before.reveal.anchor != before.reveal.focus)
        {
            command.target = before.reveal;
            command.target.anchor = before.reveal.focus;
        }
        else if (c->at != AT_RANGE && stop_side(s, command.target.anchor, c->at == AT_AFTER, &side))
            command.target.anchor = command.target.focus = side;
        switch (c->kind)
        {
            case EDIT_TYPE:
            case EDIT_REPLACE:
                command.action = LITRYN_LIVE_EDIT_REPLACE_RANGE;
                command.text = c->text;
                command.length = c->text_length;
                break;
            case EDIT_LINE_BREAK:
                command.action = LITRYN_LIVE_EDIT_REPLACE_RANGE;
                command.text = "\n";
                command.length = 1;
                break;
            case EDIT_ERASE:
                command.action = LITRYN_LIVE_EDIT_REPLACE_RANGE;
                command.text = "";
                break;
            case EDIT_ENTER:
            case EDIT_RANGE_ENTER:
                command.action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK;
                break;
            case EDIT_BACKSPACE:
            case EDIT_DELETE:
            {
                /* As the hosts send it (evaluated_preview.js deletionSelection): the key, with the
                 * range to its adjacent stop where there is one. */
                const bool forward = c->kind == EDIT_DELETE;
                litryn_live_snapshot snap;
                litryn_native_edit_view geometry;
                litryn_native_edit_hit hit;
                command.action =
                    forward ? LITRYN_LIVE_EDIT_DELETE_FORWARD : LITRYN_LIVE_EDIT_DELETE_BACKWARD;
                CHECK(litryn_editor_session_snapshot(s, &snap) == LITRYN_OK && snap.interaction &&
                      litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK &&
                      litryn_native_edit_adjacent(snap.interaction, geometry.identity,
                                                  command.target.anchor, forward,
                                                  &hit) == LITRYN_OK);
                if (hit.outcome == LITRYN_NATIVE_EDIT_CARET)
                {
                    command.target.focus = hit.stop.id;
                }
                break;
            }
            case EDIT_FORMAT:
                break;
        }
    }
    /* The edit's logical extent in the displayed text, from the stops it is sent with (a
     * format's from its Source range), for the caret it must leave. Backspace from a stop at a
     * formatting boundary (the other representative of its position on its line), deletes the
     * cluster before that one (litryn_native_edit_beside); at a paragraph's start it joins. */
    size_t extent[3] = {SIZE_MAX, SIZE_MAX, 0};
    {
        litryn_live_snapshot snap;
        litryn_native_edit_view geometry;
        litryn_native_edit_stop a, b;
        litryn_live_edit_target ends = command.target;
        CHECK(litryn_editor_session_snapshot(s, &snap) == LITRYN_OK && snap.interaction &&
              litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
        const bool known = c->kind != EDIT_FORMAT || reveal(s, revision, from, to, &ends);
        if (known &&
            litryn_native_edit_stop_get(snap.interaction, geometry.identity, ends.anchor, &a) ==
                LITRYN_OK &&
            litryn_native_edit_stop_get(snap.interaction, geometry.identity, ends.focus, &b) ==
                LITRYN_OK)
        {
            extent[0] = a.logical < b.logical ? a.logical : b.logical;
            extent[1] = a.logical < b.logical ? b.logical : a.logical;
            litryn_native_edit_hit other, far;
            if (c->kind == EDIT_BACKSPACE && a.logical == b.logical &&
                litryn_native_edit_beside(snap.interaction, geometry.identity, ends.focus, false,
                                          &other) == LITRYN_OK &&
                other.outcome == LITRYN_NATIVE_EDIT_CARET && other.stop.page == b.page &&
                other.stop.line == b.line &&
                litryn_native_edit_adjacent(snap.interaction, geometry.identity, other.stop.id,
                                            false, &far) == LITRYN_OK &&
                far.outcome == LITRYN_NATIVE_EDIT_CARET)
                extent[0] = far.stop.logical;
            /* Enter after a displayed space: extent[2] is 1 when the unit before the caret on
             * its line is " " (a paragraph's start has no unit before it in its paragraph). */
            litryn_native_edit_hit previous;
            litryn_live_edit_target unit_target;
            char unit[8];
            size_t unit_length = 0;
            /* A deletion whose row also takes the space before the construct it deletes (an
             * object at its paragraph's end, where no space is left at the edge): read from the
             * row, which removes more than one byte and nothing inserted, starting at a space
             * followed by a command's backslash. The caret then stands before that space. */
            const bool deletion =
                c->kind == EDIT_BACKSPACE || c->kind == EDIT_DELETE || c->kind == EDIT_ERASE;
            if (deletion && c->committed && c->start < c->from && c->removed > 1 &&
                !c->insert_length && c->kind != EDIT_ERASE && source->bytes &&
                source->bytes[c->start] == ' ' && source->bytes[c->start + 1] == '\\')
                extent[2] = 1;
            /* Backspace taking the forced break before the caret, the line's first stop: the
             * break's one logical byte goes, the caret moving back by it. */
            if (c->kind == EDIT_BACKSPACE && c->committed && !c->insert_length && source->bytes &&
                c->removed == 10 && !memcmp(source->bytes + c->start, "\\newline{}", 10) &&
                a.logical == b.logical && extent[0] == b.logical && extent[0])
                --extent[0];
            /* The unit is read within one target: from the caret's stop, or (before an object,
             * whose start stop is its own) from the other representative of its position. */
            litryn_native_edit_hit same;
            const size_t representatives[2] = {
                ends.focus, litryn_native_edit_beside(snap.interaction, geometry.identity,
                                                      ends.focus, false, &same) == LITRYN_OK &&
                                    same.outcome == LITRYN_NATIVE_EDIT_CARET &&
                                    same.stop.logical == b.logical
                                ? same.stop.id
                                : ends.focus};
            for (size_t k = 0; k < 2 && !extent[2]; ++k)
            {
                if (c->kind == EDIT_ENTER && a.logical == b.logical &&
                    litryn_native_edit_adjacent(snap.interaction, geometry.identity,
                                                representatives[k], false,
                                                &previous) == LITRYN_OK &&
                    previous.outcome == LITRYN_NATIVE_EDIT_CARET &&
                    previous.stop.logical + 1 == b.logical &&
                    (unit_target = ends, unit_target.target = previous.stop.target,
                     unit_target.anchor = previous.stop.id, unit_target.focus = representatives[k],
                     litryn_editor_session_extract(s, unit_target, unit, sizeof(unit),
                                                   &unit_length) == LITRYN_OK) &&
                    unit_length == 1 && unit[0] == ' ')
                    extent[2] = 1;
            }
        }
    }
    const size_t initial = memory.attempts;
    if (fail_at)
    {
        /* A failed allocation keeps every byte and the revision, and leaves nothing to clean up
         * but what the session owns; the same edit then commits as it would have. */
        memory.fail_on_attempt = initial + fail_at;
        const litryn_result failed = litryn_editor_session_execute(s, &command, &receipt);
        memory.fail_on_attempt = 0;
        size_t kept_length = 0;
        const unsigned char *kept = litryn_editor_session_bytes(s, &kept_length);
        if (failed != LITRYN_OK || receipt.status != LITRYN_OK || !receipt.update.committed)
        {
            CHECK(failed == LITRYN_OK || failed == LITRYN_ERROR_OUT_OF_MEMORY);
            CHECK(kept_length == length && !memcmp(kept, document, length) &&
                  litryn_editor_session_state(s).revision == revision);
            command.sequence = 2;
            command.revision = revision;
            CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK);
        }
    }
    else
        CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK);
    edit_attempts = memory.attempts - initial;
    const bool committed = receipt.status == LITRYN_OK && receipt.update.committed;
    size_t actual_length = 0;
    const unsigned char *actual = litryn_editor_session_bytes(s, &actual_length);
    if (committed != c->committed || actual_length != expected_length ||
        memcmp(actual, expected, expected_length))
    {
        fprintf(stderr, "case %zu: %s (%d, reason %u)\n  want [%.*s]\n  got  [%.*s]\n", index,
                committed ? "committed" : "refused", (int)receipt.status, receipt.edit_refusal,
                expected_length > 600 ? 600 : (int)expected_length, (const char *)expected,
                actual_length > 600 ? 600 : (int)actual_length, (const char *)actual);
        if (keep_going)
        {
            litryn_editor_session_destroy(s);
            return false;
        }
    }
    CHECK(committed == c->committed);
    CHECK(actual_length == expected_length && !memcmp(actual, expected, expected_length));
    if (committed)
    {
        /* A commit stands on its own: text the fonts cannot set commits and then refuses to
         * compose, as a cold session does. */
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK);
        carets_uncomposed += report.phase != LITRYN_LIVE_READY || report.status != LITRYN_OK;
        if (report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK &&
            !caret_settled(s, c, extent))
        {
            fprintf(stderr, "case %zu: the caret after the edit is not where it ended\n", index);
            if (keep_going)
            {
                litryn_editor_session_destroy(s);
                return false;
            }
            CHECK(false);
        }
        CHECK(equals_cold(s, &report));
        /* One Undo step restores every byte. */
        litryn_editor_command undo = {.sequence = 3,
                                      .revision = litryn_editor_session_state(s).revision,
                                      .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(s, &undo, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        actual = litryn_editor_session_bytes(s, &actual_length);
        CHECK(actual_length == length && !memcmp(actual, document, length));
    }
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count);
    return true;
}

/* Where the Source pane's caret finds a native stop: for each byte offset of a source in
 * \paginate(s){...}, `|` where a collapsed Source selection there reveals exactly one stop, `.`
 * where it reveals none (inside a scalar, an escape, a command's spelling, folded whitespace, a
 * CRLF or a grapheme, or outside the paragraph's text). The former caret map's boundary classes,
 * as the session shows them. */
static bool stop_map(const char *text, size_t text_length, char *out)
{
    const size_t prefix = sizeof(PREFIX) - 1;
    const size_t length = prefix + text_length + sizeof(SUFFIX) - 1;
    char *document = malloc(length);
    CHECK(document);
    memcpy(document, PREFIX, prefix);
    memcpy(document + prefix, text, text_length);
    memcpy(document + prefix + text_length, SUFFIX, sizeof(SUFFIX) - 1);
    litryn_live_policy policy = session_policy();
    litryn_editor_session *s = NULL;
    litryn_live_report report;
    CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 1976, &policy,
                                                  document, length, NULL, 0, NULL,
                                                  &s) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    litryn_source_projection *units = NULL;
    CHECK(litryn_source_projection_create(litryn_allocator_system(), document, length, 1,
                                          (size_t)1 << 20, &units) == LITRYN_OK);
    const litryn_u64 revision = litryn_editor_session_state(s).revision;
    for (size_t at = 0; at <= text_length; ++at)
    {
        size_t unit = 0;
        litryn_editor_receipt receipt;
        bool found = false;
        /* A byte inside a scalar has no unit of its own. */
        if ((at == text_length || ((unsigned char)text[at] & 0xc0u) != 0x80u) &&
            litryn_source_projection_to_utf16(units, 1, prefix + at, &unit) == LITRYN_OK)
        {
            litryn_editor_command q = {.revision = revision, .from = unit, .to = unit};
            found =
                litryn_editor_session_reveal(s, &q, &receipt) == LITRYN_OK && receipt.has_selection;
        }
        out[at] = found ? '|' : '.';
    }
    out[text_length + 1] = 0;
    litryn_source_projection_destroy(units);
    litryn_editor_session_destroy(s);
    free(document);
    return true;
}

static const struct
{
    const char *text;
    const char *stops;
} stop_rows[] = {

#include "session_stop_rows.h"
};

static bool stops(bool print)
{
    for (size_t i = 0; i < sizeof(stop_rows) / sizeof(*stop_rows); ++i)
    {
        const size_t length = strlen(stop_rows[i].text);
        char got[1024];
        CHECK(length < sizeof(got));
        CHECK(stop_map(stop_rows[i].text, length, got));
        if (print || strcmp(got, stop_rows[i].stops))
            fprintf(stderr, "stops %zu %s\n", i, got);
        CHECK(print || !strcmp(got, stop_rows[i].stops));
    }
    printf("PASS %zu sources' Source caret stops\n", sizeof(stop_rows) / sizeof(*stop_rows));
    return true;
}

/* A history of edits in one session, the former persistent view's histories step for step (the
 * recorded calls' carets and bytes): each step's bytes equal an independent byte model, every
 * fiftieth composes equal to a cold session. The source is 128 paragraphs `abc.` (kinds 0 and 1)
 * or 1024 `abcdef.` (kind 2), each followed by a blank line. Kind 0 types `X` after the first
 * letter of paragraph 37k mod 128 at step k; kind 1 types twice and then deletes the second `X`,
 * by Backspace after it on paragraph 63 or by Delete before it on paragraph 37m mod 128 in turn
 * (m = k / 3); kind 2 presses Enter after `ab` of paragraph 2k. */
static bool history(int kind, size_t steps)
{
    const char *unit = kind == 2 ? "abcdef.\n\n" : "abc.\n\n";
    const size_t paragraphs = kind == 2 ? 1024 : 128;
    const size_t unit_length = strlen(unit);
    const size_t prefix = sizeof(PREFIX) - 1;
    const size_t capacity = prefix + paragraphs * (unit_length + 4) + 1000 * 2 + 8;
    char *model = malloc(capacity);
    CHECK(model);
    size_t length = prefix;
    memcpy(model, PREFIX, prefix);
    for (size_t i = 0; i < paragraphs; ++i, length += unit_length)
        memcpy(model + length, unit, unit_length);
    memcpy(model + length, SUFFIX, sizeof(SUFFIX) - 1);
    length += sizeof(SUFFIX) - 1;
    static size_t starts[2048];
    size_t inserted[128] = {0};
    litryn_live_policy policy = session_policy();
    litryn_editor_session *s = NULL;
    litryn_live_report report;
    CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 1975, &policy, model,
                                                  length, NULL, 0, NULL, &s) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    for (size_t step = 0; step < steps; ++step)
    {
        /* Each paragraph's start in the model. */
        for (size_t i = 0, at = prefix; i < paragraphs + (kind == 2 ? step : 0); ++i)
        {
            starts[i] = at;
            while (at + 1 < length && memcmp(model + at, "\n\n", 2))
                ++at;
            at += 2;
        }
        const size_t paragraph = kind == 2   ? step * 2
                                 : kind == 1 ? ((step / 3) % 2 == 0 ? 63 : (step / 3) * 37 % 128)
                                             : step * 37 % 128;
        const bool deleting = kind == 1 && step % 3 == 2;
        const bool backspace = deleting && (step / 3) % 2 == 0;
        const size_t at = starts[paragraph] + (kind == 2 ? 2 : backspace ? 2 : 1);
        const litryn_u64 revision = litryn_editor_session_state(s).revision;
        litryn_editor_command command = {
            .sequence = step + 1, .revision = revision, .kind = LITRYN_EDITOR_VISUAL_EDIT};
        litryn_editor_receipt receipt;
        CHECK(reveal(s, revision, at, at, &command.target));
        size_t side;
        if (stop_side(s, command.target.anchor, !deleting || backspace, &side))
            command.target.anchor = command.target.focus = side;
        if (deleting)
        {
            litryn_live_snapshot snap;
            litryn_native_edit_view geometry;
            litryn_native_edit_hit hit;
            command.action =
                backspace ? LITRYN_LIVE_EDIT_DELETE_BACKWARD : LITRYN_LIVE_EDIT_DELETE_FORWARD;
            CHECK(litryn_editor_session_snapshot(s, &snap) == LITRYN_OK && snap.interaction &&
                  litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK &&
                  litryn_native_edit_adjacent(snap.interaction, geometry.identity,
                                              command.target.anchor, !backspace,
                                              &hit) == LITRYN_OK &&
                  hit.outcome == LITRYN_NATIVE_EDIT_CARET);
            command.target.focus = hit.stop.id;
            const size_t removed = backspace ? at - 1 : at;
            memmove(model + removed, model + removed + 1, length - removed - 1);
            --length;
            --inserted[paragraph];
        }
        else
        {
            const char *text = kind == 2 ? "\n\n" : "X";
            const size_t text_length = strlen(text);
            command.action =
                kind == 2 ? LITRYN_LIVE_EDIT_PARAGRAPH_BREAK : LITRYN_LIVE_EDIT_REPLACE_RANGE;
            command.text = kind == 2 ? NULL : text;
            command.length = kind == 2 ? 0 : text_length;
            memmove(model + at + text_length, model + at, length - at);
            memcpy(model + at, text, text_length);
            length += text_length;
            if (kind != 2)
                ++inserted[paragraph];
        }
        CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        size_t actual_length = 0;
        const unsigned char *actual = litryn_editor_session_bytes(s, &actual_length);
        if (actual_length != length || memcmp(actual, model, length))
            fprintf(stderr, "history %d step %zu: other bytes\n", kind, step);
        CHECK(actual_length == length && !memcmp(actual, model, length));
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        if (step % 50 == 0 || step + 1 == steps)
            CHECK(equals_cold(s, &report));
    }
    litryn_editor_session_destroy(s);
    free(model);
    printf("PASS session history %d: %zu edits, each the byte model's, equal to cold\n", kind,
           steps);
    return true;
}

/* Every allocation of one edit per planner route fails in turn (the cases named, or by default
 * the routes' representatives): the session keeps its bytes and revision, frees what it took, and
 * the same edit then commits the case's bytes, equal to cold, one Undo step back. The routes are
 * row indices of the table, one per distinct set of planners the corpus reaches (the document
 * splice's `splice_headers` among them): rows are appended to the table, never inserted. */
static bool allocation_sweeps(int count, char **names)
{
    static const size_t routes[] = {396, 0,   231, 32,  555, 238, 1026, 510, 179, 377, 702,
                                    232, 696, 438, 637, 4,   26,  974,  35,  169, 228, 27,
                                    176, 226, 233, 381, 29,  227, 385,  639, 642, 644};
    const size_t n = count ? (size_t)count : sizeof(routes) / sizeof(*routes);
    for (size_t r = 0; r < n; ++r)
    {
        const size_t index = count ? strtoul(names[r], NULL, 10) : routes[r];
        CHECK(index < sizeof(edit_cases) / sizeof(*edit_cases));
        fail_at = 0;
        CHECK(run_case(index, &edit_cases[index], false));
        const size_t sites = edit_attempts;
        for (fail_at = 1; fail_at <= sites; ++fail_at)
            CHECK(run_case(index, &edit_cases[index], false));
        printf("PASS case %zu: %zu allocation attempts, each failing in turn\n", index, sites);
    }
    fail_at = 0;
    return true;
}

/* The sources of 16 KiB or less whose cases the default run takes at the sanitizer size: those
 * that together reach every line and branch of src/, app/ and cli/ all of them do, in 13% of their
 * time, and 254, whose case is the one of its relation (docs/VALIDATION.md "Sanitizer sizes"). */
static const unsigned sanitizer_sources[] = {
    3,    4,    5,    9,    14,   15,   19,   24,   25,   26,   27,   28,   30,   56,   62,
    68,   80,   94,   108,  109,  141,  143,  152,  155,  156,  161,  166,  186,  189,  195,
    197,  200,  204,  205,  215,  216,  218,  221,  223,  224,  226,  232,  234,  243,  247,
    251,  253,  254,  256,  257,  262,  265,  274,  286,  287,  291,  326,  327,  329,  331,
    333,  334,  336,  361,  363,  366,  374,  376,  377,  379,  382,  403,  418,  419,  423,
    428,  430,  431,  434,  436,  440,  443,  454,  456,  537,  567,  602,  606,  609,  615,
    627,  630,  631,  634,  635,  644,  662,  669,  674,  678,  719,  722,  723,  748,  749,
    752,  770,  812,  813,  842,  845,  879,  881,  882,  884,  892,  909,  926,  934,  940,
    944,  948,  973,  990,  992,  995,  997,  1001, 1004, 1006, 1009, 1010, 1011, 1013, 1017,
    1019, 1020, 1022, 1024, 1027, 1028, 1033, 1035, 1037, 1046, 1052, 1054, 1058, 1059, 1060,
    1061, 1062, 1063, 1064, 1065, 1067, 1068, 1070, 1071, 1075, 1076, 1077, 1078, 1080};

static bool sanitizer_source(unsigned source)
{
    for (size_t k = 0; k < sizeof(sanitizer_sources) / sizeof(*sanitizer_sources); ++k)
    {
        if (sanitizer_sources[k] == source)
            return true;
    }
    return false;
}

/* The cases of sources over 16 KiB that `--large` runs at the sanitizer size: those that together
 * reach every line and branch of src/, app/ and cli/ the whole sweep does, in 45% of its time
 * (docs/VALIDATION.md "Sanitizer sizes"). */
static const size_t sanitizer_large_cases[] = {1488, 1490, 1497, 1616, 1622,
                                               1623, 1624, 1667, 1680, 1689};

static bool sanitizer_large_case(size_t index)
{
    for (size_t k = 0; k < sizeof(sanitizer_large_cases) / sizeof(*sanitizer_large_cases); ++k)
    {
        if (sanitizer_large_cases[k] == index)
            return true;
    }
    return false;
}

int main(int argc, char **argv)
{
    if (argc == 2 && (!strcmp(argv[1], "--stops") || !strcmp(argv[1], "--print-stops")))
    {
        test_allocator_state fonts = {0};
        CHECK(session_fonts(&fonts));
        return stops(!strcmp(argv[1], "--print-stops")) ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    if (argc >= 2 && !strcmp(argv[1], "--histories"))
    {
        /* 200 steps of each; the former view's histories made 1000 (`--histories 1000`). At the
         * sanitizer size the third, whose 1024 paragraphs make it the slow one, stops at 130,
         * past the cold composition that first sizes its guide's pages from the lines composed
         * (docs/VALIDATION.md "Sanitizer sizes"); the first two need their 200 to merge and
         * redistribute the source tree's nodes. */
        const size_t steps = argc == 3 ? strtoul(argv[2], NULL, 10) : 200;
        const size_t third = argc == 3 || !test_size_reduced() ? steps : 130;
        test_allocator_state fonts = {0};
        CHECK(session_fonts(&fonts) && steps <= 1000);
        return history(0, steps) && history(1, steps) && history(2, third) ? EXIT_SUCCESS
                                                                           : EXIT_FAILURE;
    }
    if (argc >= 2 && !strcmp(argv[1], "--allocation"))
    {
        test_allocator_state fonts = {0};
        CHECK(session_fonts(&fonts));
        return allocation_sweeps(argc - 2, argv + 2) ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    const bool negative = argc == 2 && !strcmp(argv[1], "--negative-control");
    /* `--source N`: only the cases of source N, every one run. */
    const bool one = argc == 3 && !strcmp(argv[1], "--source");
    const unsigned only = one ? (unsigned)strtoul(argv[2], NULL, 10) : 0;
    keep_going = one || (argc == 2 && !strcmp(argv[1], "--keep-going"));
    /* `--large`: only the sources over 16 KiB (the former size sweeps), which the default run
     * leaves out; `--keep-going` runs both. `--large K/M` runs every Mth of those cases from the
     * Kth, so M tests together run each once. */
    const bool large = (argc == 2 || argc == 3) && !strcmp(argv[1], "--large");
    unsigned long shard = 1, shards = 1;
    if (large && argc == 3)
    {
        char *end = NULL;
        shard = strtoul(argv[2], &end, 10);
        CHECK(*end == '/' && shard >= 1);
        shards = strtoul(end + 1, &end, 10);
        CHECK(!*end && shard <= shards);
    }
    size_t taken = 0;
    size_t failures = 0;
    test_allocator_state fonts = {0};
    CHECK(session_fonts(&fonts));
    size_t classes[CLASS_COUNT] = {0};
    const size_t count = sizeof(edit_cases) / sizeof(*edit_cases);
    /* At the sanitizer size `--large` runs the cases listed above, and the default run the
     * cases of the sources listed above. */
    const bool listed_only = large && test_size_reduced();
    const bool listed_sources = !large && !one && !keep_going && !negative && test_size_reduced();
    for (size_t k = 0; k < sizeof(sanitizer_large_cases) / sizeof(*sanitizer_large_cases); ++k)
    {
        CHECK(sanitizer_large_cases[k] < count &&
              edit_case_sources[edit_cases[sanitizer_large_cases[k]].source].length > 16384);
    }
    for (size_t k = 0; k < sizeof(sanitizer_sources) / sizeof(*sanitizer_sources); ++k)
    {
        CHECK(sanitizer_sources[k] < sizeof(edit_case_sources) / sizeof(*edit_case_sources) &&
              edit_case_sources[sanitizer_sources[k]].length <= 16384);
    }
    for (size_t i = 0; i < count; ++i)
    {
        if ((one && edit_cases[i].source != only) ||
            (!keep_going && (edit_case_sources[edit_cases[i].source].length > 16384) != large) ||
            (listed_only && !sanitizer_large_case(i)) ||
            (listed_sources && !sanitizer_source(edit_cases[i].source)) ||
            taken++ % shards != shard - 1)
            continue;
        /* The control expects other bytes from the first committed case: it must fail. */
        const bool corrupt = negative && edit_cases[i].committed;
        if (!run_case(i, &edit_cases[i], corrupt))
        {
            if (!keep_going)
                return EXIT_FAILURE;
            ++failures;
        }
        ++classes[edit_cases[i].relation];
        if (corrupt)
            return EXIT_SUCCESS;
    }
    size_t ran = 0;
    for (size_t k = 0; k < CLASS_COUNT; ++k)
        ran += classes[k];
    printf("PASS %zu session text edits%s:", ran, large ? " of sources over 16 KiB" : "");
    for (size_t k = 0; k < CLASS_COUNT; ++k)
    {
        printf("%s %s %zu", k ? "," : "", class_names[k], classes[k]);
    }
    printf("\ncarets checked %zu, not placed %zu, not composing %zu\n", carets_checked,
           carets_unplaced, carets_uncomposed);
    if (failures)
        printf("FAILED %zu\n", failures);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
