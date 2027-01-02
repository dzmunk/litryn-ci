#if defined(__linux__)
#define _DEFAULT_SOURCE /* syscall, for the counter of counted_depth_checks.h. */
#endif
/* What one local edit costs while unrelated stories grow, in work a test can assert. */
#include "editor_protocol.h"
#include "editor_response.h"
#include "editor_session.h"
#include "native_publication.h"
#include "page_demand.h"
#include "paragraph_optimizer.h"
#include "problems_told.h"
#include "publication_compile.h"
#include "session_problems.h"
#include "test.h"
#include "test_case_lists.h"
#include "test_live_native.h"
#include "test_output_whole.h"
#include "test_session_families.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum
{
    CAP = 1 << 22
};

static char source[CAP];

static size_t build_source(size_t unrelated_stories, size_t paragraphs, size_t *out_at)
{
    size_t n = (size_t)snprintf(source, CAP, "\\paginate(edited,margin:0.75in){Words to edit.}\n");
    *out_at = (size_t)(strstr(source, "Words") - source);
    for (size_t s = 0; s < unrelated_stories; ++s)
    {
        n += (size_t)snprintf(source + n, CAP - n, "\\paginate(other%zu,margin:0.75in){", s);
        for (size_t p = 0; p < paragraphs; ++p)
        {
            n += (size_t)snprintf(source + n, CAP - n,
                                  "Unrelated paragraph %zu has enough words to wrap across "
                                  "several lines of its generated page body.\n\n",
                                  p);
        }
        n += (size_t)snprintf(source + n, CAP - n, "}\n");
    }
    return n;
}

static double now_ms(void)
{
    struct timespec t;
    timespec_get(&t, TIME_UTC);
    return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6;
}

static size_t offset_of(litryn_editor_session *s, const char *needle)
{
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
    const size_t n = strlen(needle);
    for (size_t i = 0; i + n <= length; ++i)
    {
        if (!memcmp(bytes + i, needle, n))
            return i;
    }
    return SIZE_MAX;
}

/* The UTF-16 code units of `length` bytes of well-formed UTF-8. */
static size_t utf16_units(const unsigned char *bytes, size_t length)
{
    size_t units = 0;
    for (size_t i = 0; i < length; ++i)
    {
        units += (bytes[i] & 0xc0u) != 0x80u ? (bytes[i] >= 0xf0u ? 2u : 1u) : 0u;
    }
    return units;
}

/* The editor's position of needle: UTF-16 code units of the text before it (the session's
 * source changes address UTF-16, `source_projection.h`), for text that is not all ASCII. */
static size_t position_of(litryn_editor_session *s, const char *needle)
{
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
    const size_t at = offset_of(s, needle);
    return at == SIZE_MAX ? SIZE_MAX : utf16_units(bytes, at);
}

/* As position_of, in time the profile's measurements can ignore: the needle's first byte found by
 * memchr, the units summed by a loop the compiler vectorizes. Its byte offset is put in *byte. */
static size_t profile_position(litryn_editor_session *s, const char *needle, size_t *byte)
{
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
    const size_t n = strlen(needle);
    const unsigned char *at = bytes;
    while (n && at + n <= bytes + length)
    {
        at = memchr(at, (unsigned char)needle[0], (size_t)(bytes + length - at));
        if (!at || at + n > bytes + length)
            return SIZE_MAX;
        if (!memcmp(at, needle, n))
            break;
        ++at;
    }
    if (!n || at + n > bytes + length)
        return SIZE_MAX;
    size_t units = 0;
    size_t wide = 0;
    for (size_t i = 0; i < (size_t)(at - bytes); ++i)
    {
        units += (bytes[i] & 0xc0u) != 0x80u;
        wide += bytes[i] >= 0xf0u;
    }
    *byte = (size_t)(at - bytes);
    return units + wide;
}

/* The byte offset `units` UTF-16 code units before byte offset `at` of well-formed UTF-8, or
 * SIZE_MAX where the text before `at` holds fewer. */
static size_t units_before(const unsigned char *bytes, size_t at, size_t units)
{
    while (units)
    {
        if (!at)
            return SIZE_MAX;
        --at;
        while (at && (bytes[at] & 0xc0u) == 0x80u)
            --at;
        const size_t width = bytes[at] >= 0xf0u ? 2u : 1u;
        if (width > units)
            return SIZE_MAX;
        units -= width;
    }
    return at;
}

/* Pages [from, end) in view, those within `near` of them kept (negative: every page); every page
 * where `end` is zero. */
static litryn_page_demand viewed_pages(size_t from, size_t end, long near)
{
    const size_t beside = near < 0 ? SIZE_MAX - end : (size_t)near;
    return (litryn_page_demand){.some = end != 0,
                                .built = {{from, end}},
                                .kept = {{from > beside ? from - beside : 0, end + beside}}};
}

static bool session_trust_now(litryn_editor_session *s, litryn_u64 sequence)
{
    litryn_editor_command trust = {.sequence = sequence,
                                   .revision = litryn_editor_session_state(s).revision,
                                   .kind = LITRYN_EDITOR_TRUST};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(s, &trust, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && litryn_editor_session_authorized(s));
    return true;
}

static bool profile(size_t stories, size_t paragraphs, size_t edits, size_t retention)
{
    litryn_live_native_policy native = session_native;
    native.reuse_plans = true;
    native.retention_allocator = litryn_allocator_system();
    /* LITRYN_PROFILE_VERIFY: every reuse compared with the full build, as a session's verify. */
    native.publication_reuse = getenv("LITRYN_PROFILE_VERIFY") ? LITRYN_PUBLICATION_REUSE_VERIFY
                                                               : LITRYN_PUBLICATION_REUSE_ON;
    litryn_serialization_profile serialization = {0};
    native.serialization = &serialization;
    native.update_sections = true;
    native.story_retention_bytes = retention;
    /* The worker's: the host answers queries, the paint is lines of glyph run text. */
    native.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    native.glyph_runs = true;
    /* The pages in view, as the editor states them: LITRYN_PROFILE_VIEW "FROM,END" makes those
     * exact with the edit's, every other page pending; unset, every page is exact. With
     * LITRYN_PROFILE_COMPLETED only from the first edit on: every page was completed before it.
     * LITRYN_PROFILE_NEAR: how many pages on either side are kept where they cost nothing, the
     * editor's number unless it says another; negative: every page. */
    const char *view = getenv("LITRYN_PROFILE_VIEW");
    unsigned long view_from = 0, view_end = 0;
    if (!view || sscanf(view, "%lu,%lu", &view_from, &view_end) != 2 || view_from >= view_end)
    {
        view_from = view_end = 0;
    }
    const char *near_view = getenv("LITRYN_PROFILE_NEAR");
    const long near = near_view ? strtol(near_view, NULL, 10) : LITRYN_APP_LIMIT_NEAR_PAGES;
    const bool completed = getenv("LITRYN_PROFILE_COMPLETED") != NULL;
    /* LITRYN_PROFILE_COMPLETING: the pages near the view are made exact after each edit by a
     * publication of their own, as the editor asks for them once typing rests. */
    const bool completing = view_end && getenv("LITRYN_PROFILE_COMPLETING");
    const litryn_page_demand asked = viewed_pages(view_from, view_end, near);
    native.demand = completed ? (litryn_page_demand){0} : asked;
    litryn_live_policy policy = session_policy();
    policy.native = &native;
    size_t at;
    size_t length = build_source(stories, paragraphs, &at);
    size_t byte = at; /* The generated source is ASCII: its position is its byte offset. */
    const char *file = getenv("LITRYN_PROFILE_SOURCE");
    if (file)
    {
        FILE *f = fopen(file, "rb");
        CHECK(f);
        length = fread(source, 1, CAP, f);
        fclose(f);
        CHECK(length < CAP);
    }
    /* A source naming a maths face is set with the bundled STIX Two Math. */
    static unsigned char stix[1u << 20];
    if (file && (source[length] = '\0', strstr(source, "math-font")))
    {
        FILE *m = fopen(
            LITRYN_TEST_ROOT "/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf", "rb");
        CHECK(m);
        const size_t read = fread(stix, 1, sizeof(stix), m);
        fclose(m);
        CHECK(read && read < sizeof(stix));
        native.math_font = (litryn_font_resource){.bytes = stix, .length = read};
    }
    /* One naming EB Garamond, whose letters join, with its bundled faces. */
    litryn_font_resource *const faces = file && strstr(source, session_usual_families[0])
                                            ? session_families_open(session_usual_families, 1)
                                            : NULL;
    native.catalogue = faces ? faces : native.catalogue;
    const char *numbered = getenv("LITRYN_PROFILE_AT");
    numbered = file && numbered && strstr(numbered, "%d") ? numbered : NULL;
    const char *from = getenv("LITRYN_PROFILE_FROM");
    /* LITRYN_PROFILE_STEP: how far the number counts up each edit, 1 by default (2 joins a fresh
     * pair of paragraphs each Backspace, where 1 joins every next one into the same). */
    const char *stepping = getenv("LITRYN_PROFILE_STEP");
    const size_t step = stepping ? (size_t)atoi(stepping) : 1;
    /* LITRYN_PROFILE_ROUND: after how many edits the number begins again, for a long session. */
    const char *rounding = getenv("LITRYN_PROFILE_ROUND");
    const size_t each_round = rounding && atoi(rounding) > 0 ? (size_t)atoi(rounding) : SIZE_MAX;
    /* LITRYN_PROFILE_DELETE: the UTF-16 units before the place each edit deletes (a Backspace
     * joining two paragraphs deletes the blank line between them). */
    const char *removed = getenv("LITRYN_PROFILE_DELETE");
    const size_t deleted = removed ? (size_t)atoi(removed) : 0;
    /* LITRYN_PROFILE_ALL N: each edit is one command, a Replace All inserting before N of the
     * occurrences of LITRYN_PROFILE_AT spread evenly through the text (every k-th of them). */
    const char *replace_all = getenv("LITRYN_PROFILE_ALL");
    const size_t all = replace_all ? (size_t)atoi(replace_all) : 0;
    litryn_editor_source_change *alls = NULL;
    if (all)
    {
        CHECK(file && !numbered && !deleted);
        alls = calloc(all, sizeof(*alls));
        CHECK(alls != NULL);
    }

    /* LITRYN_PROFILE_FILES "a.png b.png": project files the source names (an \\image's), read
     * from beside the source and opened at those paths. */
    enum
    {
        PROFILE_FILES = 8
    };

    static unsigned char file_bytes[PROFILE_FILES][1u << 20];
    static char file_paths[PROFILE_FILES][256];
    litryn_live_file files[PROFILE_FILES];
    size_t file_count = 0;
    const char *listed = getenv("LITRYN_PROFILE_FILES");
    for (const char *name = listed; file && name && *name && file_count < PROFILE_FILES;)
    {
        const char *end = strchr(name, ' ');
        const size_t n = end ? (size_t)(end - name) : strlen(name);
        CHECK(n && n < sizeof(file_paths[0]));
        memcpy(file_paths[file_count], name, n);
        file_paths[file_count][n] = '\0';
        char path[1024];
        const char *slash = strrchr(file, '/');
        const int dir = slash ? (int)(slash - file + 1) : 0;
        const int written =
            snprintf(path, sizeof(path), "%.*s%s", dir, file, file_paths[file_count]);
        CHECK(written >= 0 && (size_t)written < sizeof(path));
        FILE *g = fopen(path, "rb");
        CHECK(g);
        const size_t read = fread(file_bytes[file_count], 1, sizeof(file_bytes[0]), g);
        fclose(g);
        CHECK(read < sizeof(file_bytes[0]));
        files[file_count] = (litryn_live_file){.path = file_paths[file_count],
                                               .path_length = n,
                                               .bytes = file_bytes[file_count],
                                               .length = read};
        ++file_count;
        name = end ? end + 1 : name + n;
    }
    test_allocator_state memory = {.unfilled = true};
    litryn_editor_session *s = NULL;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 8, &policy, source,
                                                  length, file_count ? files : NULL, file_count,
                                                  NULL, &s) == LITRYN_OK);
    litryn_u64 sequence = 0;
    /* LITRYN_PROFILE_TRUST: the source's Lua is trusted before the first publication. */
    CHECK(!getenv("LITRYN_PROFILE_TRUST") || session_trust_now(s, ++sequence));
    /* LITRYN_PROFILE_CUT "FROM|TO": deleted once, published, before anything is measured, from
     * the first FROM to the first TO (the store left with that many holes: PUBLISHING "Node
     * handles"). */
    const char *cut = getenv("LITRYN_PROFILE_CUT");
    if (cut && strchr(cut, '|'))
    {
        char first[128];
        size_t byte_from = 0, byte_to = 0;
        snprintf(first, sizeof(first), "%.*s", (int)(strchr(cut, '|') - cut), cut);
        litryn_live_report opened;
        CHECK(litryn_editor_session_prepare(s, &opened) == LITRYN_OK);
        const size_t cut_from = profile_position(s, first, &byte_from);
        const size_t cut_to = profile_position(s, strchr(cut, '|') + 1, &byte_to);
        CHECK(cut_from != SIZE_MAX && cut_to != SIZE_MAX && cut_from < cut_to);
        const litryn_editor_source_change change = {cut_from, cut_to, "", 0};
        litryn_editor_command command = {.sequence = ++sequence,
                                         .revision = opened.revision,
                                         .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                         .changes = &change,
                                         .count = 1};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
    }
    if (file && !numbered)
    {
        /* Where to edit: before the first LITRYN_PROFILE_AT, "Paragraph" by default, as the
         * editor states it (a UTF-16 position, not a byte offset). One holding "%d" names each
         * edit's place anew in the text as it stands, the number counting up from
         * LITRYN_PROFILE_FROM: each edit then splits or joins a paragraph of its own. */
        const char *needle = getenv("LITRYN_PROFILE_AT");
        byte = offset_of(s, needle ? needle : "Paragraph");
        at = position_of(s, needle ? needle : "Paragraph");
        CHECK(at != SIZE_MAX);
    }
    if (!numbered)
    {
        /* Where each edit's text stands: the deleted units before the place. */
        CHECK(at >= deleted);
        byte = units_before(litryn_editor_session_bytes(s, &(size_t){0}), byte, deleted);
        CHECK(byte != SIZE_MAX);
    }
    litryn_live_report report;
    double t = now_ms();
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK);
    if (report.phase != LITRYN_LIVE_READY)
        fprintf(stderr, "phase=%d status=%d flow=%u\n", (int)report.phase, (int)report.status,
                (unsigned)report.flow_speculation);
    CHECK(report.phase == LITRYN_LIVE_READY);
    printf("stories=%zu paragraphs=%zu bytes=%zu cold=%.1fms\n", stories, paragraphs, length,
           now_ms() - t);
    native.demand = asked;
    litryn_u64 revision = report.revision;
    double total = 0;
    litryn_u64 cpu[10] = {0};
    /* What each edit inserts there: LITRYN_PROFILE_INSERT, "Z" by default. */
    const char *insert = getenv("LITRYN_PROFILE_INSERT");
    insert = insert ? insert : removed ? "" : "Z";
    for (size_t e = 0; e < edits; ++e)
    {
        if (numbered)
        {
            /* The needle with its number in place of "%d". */
            const char *mark = strstr(numbered, "%d");
            char name[256];
            snprintf(name, sizeof(name), "%.*s%zu%s", (int)(mark - numbered), numbered,
                     (from ? (size_t)atoi(from) : 0) + step * (e % each_round), mark + 2);
            at = profile_position(s, name, &byte);
            CHECK(at != SIZE_MAX && at >= deleted);
            byte = units_before(litryn_editor_session_bytes(s, &(size_t){0}), byte, deleted);
            CHECK(byte != SIZE_MAX);
        }
        const litryn_editor_source_change change = {at - deleted, at, insert, strlen(insert)};
        litryn_editor_command command = {.sequence = ++sequence,
                                         .revision = revision,
                                         .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                         .changes = &change,
                                         .count = 1};
        if (all)
        {
            /* Every k-th occurrence of the needle, as many as asked. */
            const char *needle = getenv("LITRYN_PROFILE_AT");
            needle = needle ? needle : "Paragraph";
            const size_t n = strlen(needle);
            size_t size = 0;
            const unsigned char *bytes = litryn_editor_session_bytes(s, &size);
            size_t found = 0;
            for (size_t i = 0; i + n <= size; ++i)
                found += !memcmp(bytes + i, needle, n);
            CHECK(found >= all);
            const size_t every = found / all;
            size_t units = 0;
            size_t k = 0;
            size_t seen = 0;
            for (size_t i = 0; i + n <= size && k < all; ++i)
            {
                if (!memcmp(bytes + i, needle, n) && seen++ % every == 0)
                    alls[k++] = (litryn_editor_source_change){units, units, insert, strlen(insert)};
                units += (bytes[i] & 0xc0u) != 0x80u ? (bytes[i] >= 0xf0u ? 2u : 1u) : 0u;
            }
            CHECK(k == all);
            command.changes = alls;
            command.count = all;
        }
        litryn_editor_receipt receipt;
        t = now_ms();
        CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        /* The edit stands where it was meant to: each inserts before the last one's text, or
         * where its deletion began. */
        size_t edited = 0;
        const unsigned char *bytes = litryn_editor_session_bytes(s, &edited);
        CHECK(all ||
              (byte + strlen(insert) <= edited && !memcmp(bytes + byte, insert, strlen(insert))));
        revision = receipt.update.revision;
        const litryn_result prepared = litryn_editor_session_prepare(s, &report);
        if (prepared != LITRYN_OK || report.phase != LITRYN_LIVE_READY)
            fprintf(stderr, "edit %zu: prepare %d phase %d status %d flow %u/%zu\n", e,
                    (int)prepared, (int)report.phase, (int)report.status,
                    (unsigned)report.flow_speculation, report.flow_failed);
        CHECK(report.phase == LITRYN_LIVE_READY);
        if (completing)
        {
            native.demand.built[1] = asked.kept[0];
            CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
            native.demand = asked;
        }
        total += now_ms() - t;
        if (getenv("LITRYN_PROFILE_FLOW"))
            printf("  edit %zu: flow speculation %u passes %zu\n", e,
                   (unsigned)report.flow_speculation, report.flow_passes);
        for (size_t i = 0; i < 10; ++i)
            cpu[i] += report.cpu_us[i];
    }
    litryn_live_state state = litryn_editor_session_state(s);
    printf("  live %zu MiB peak %zu MiB\n", state.live_bytes >> 20, state.peak_bytes >> 20);
    /* The last publication's plan and page reuse (litryn_native_presentation_parts). */
    litryn_live_snapshot snap;
    litryn_vector whole = {0};
    if (litryn_editor_session_snapshot(s, &snap) == LITRYN_OK && snap.html &&
        snapshot_whole(&snap, &whole))
    {
        const char *html = whole.data;
        static const char *const tuples[] = {"\"planReuse\":[", "\"shapeReuse\":[",
                                             "\"pageReuse\":[", "\"paragraphEdits\":["};
        for (size_t k = 0; k < 4; ++k)
        {
            const size_t n = strlen(tuples[k]);
            for (size_t i = 0; i + n <= whole.length; ++i)
            {
                if (!memcmp(html + i, tuples[k], n))
                {
                    size_t j = i;
                    while (j < whole.length && html[j] != ']')
                        ++j;
                    printf("  last edit %.*s]\n", (int)(j - i), html + i);
                    break;
                }
            }
        }
    }
    litryn_vector_destroy(&whole);
    printf("  captured %zu retained %zu edit+prepare mean=%.1fms cpu_us:", report.stories_evaluated,
           report.stories_retained, total / (double)(edits ? edits : 1));
    for (size_t i = 0; i < 10; ++i)
        printf(" %llu", (unsigned long long)(cpu[i] / (edits ? edits : 1)));
    printf("\n");
    printf("  serialization (last edit) us: source %llu packet %llu svg %llu parts %llu html %llu "
           "cleanup %llu; bytes packet %zu svg %zu output %zu\n",
           (unsigned long long)serialization.us[0], (unsigned long long)serialization.us[1],
           (unsigned long long)serialization.us[2], (unsigned long long)serialization.us[3],
           (unsigned long long)serialization.us[4], (unsigned long long)serialization.us[5],
           serialization.packet_bytes, serialization.svg_bytes, serialization.output_bytes);
    free(alls);
    litryn_editor_session_destroy(s);
    if (faces)
    {
        session_families_close(faces);
    }
    return true;
}

static bool bytes_contain(litryn_editor_session *s, const char *needle)
{
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
    const size_t n = strlen(needle);
    for (size_t i = 0; i + n <= length; ++i)
    {
        if (!memcmp(bytes + i, needle, n))
            return true;
    }
    return false;
}

/* The independent oracle: a new session with nothing retained, composing the same bytes. */
/* Project files the cold oracle is given too: it shares no state with the session under test. */
typedef struct cold_file
{
    const char *path;
    const unsigned char *bytes;
    size_t length;
} cold_file;

static cold_file cold_files[2];
static size_t cold_file_count;

/* Whether the sessions the next helpers open trust their document's Lua, and whether they keep
 * no Lua-valued results across builds (the cache-off control). */
static bool trust_sessions;
static bool results_uncached;

static bool session_trust(litryn_editor_session *s, litryn_u64 sequence)
{
    litryn_editor_command trust = {.sequence = sequence,
                                   .revision = litryn_editor_session_state(s).revision,
                                   .kind = LITRYN_EDITOR_TRUST};
    litryn_editor_receipt receipt;
    CHECK(!trust_sessions || (litryn_editor_session_execute(s, &trust, &receipt) == LITRYN_OK &&
                              receipt.status == LITRYN_OK));
    return true;
}

/* What two publications answer for the parts their sections leave out of the snapshot: the same
 * source, stories, text, mappings and contexts, whatever number each gives its evaluation. */
static bool answers_agree(litryn_editor_session *a, litryn_u64 a_publication,
                          litryn_editor_session *b, litryn_u64 b_publication)
{
    static const char named[] = "\"evaluation\":\"";
    litryn_vector told[2] = {0};
    CHECK(litryn_editor_session_inspection(a, a_publication, SIZE_MAX, &told[0]) == LITRYN_OK &&
          litryn_editor_session_inspection(b, b_publication, SIZE_MAX, &told[1]) == LITRYN_OK);
    const char *at[2];
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(litryn_vector_push(&told[i], "", 1) == LITRYN_OK);
        at[i] = strstr(told[i].data, ",\"source\":");
        CHECK(at[i]);
    }
    for (bool more = true; more;)
    {
        size_t length[2];
        for (size_t i = 0; i < 2; ++i)
        {
            const char *next = strstr(at[i], named);
            more = next != NULL;
            length[i] = more ? (size_t)(next - at[i]) + sizeof(named) - 1 : strlen(at[i]);
        }
        CHECK(length[0] == length[1] && !memcmp(at[0], at[1], length[0]));
        for (size_t i = 0; i < 2; ++i)
        {
            at[i] = more ? strchr(at[i] + length[i], '"') : at[i];
        }
    }
    litryn_vector_destroy(&told[0]);
    litryn_vector_destroy(&told[1]);
    return true;
}

static bool compare_cold(litryn_editor_session *s, const litryn_live_report *warm_report,
                         litryn_result facts)
{
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    litryn_editor_session *cold = NULL;
    litryn_live_report report;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 7, &policy,
                                                  (const char *)bytes, length, NULL, 0, NULL,
                                                  &cold) == LITRYN_OK);
    for (size_t i = 0; i < cold_file_count; ++i)
    {
        CHECK(litryn_editor_session_library_supply(cold, cold_files[i].path, cold_files[i].bytes,
                                                   cold_files[i].length) == LITRYN_OK);
    }
    CHECK(session_trust(cold, 1));
    const litryn_result prepared = litryn_editor_session_prepare(cold, &report);
    if (prepared != LITRYN_OK || report.status != LITRYN_OK)
        fprintf(stderr, "cold: result %d phase %d status %d document %d: %.*s\n%.*s\n", prepared,
                report.phase, report.status, report.document.outcome,
                (int)report.document.runtime.diagnostic_length, report.document.diagnostic,
                (int)length, (const char *)bytes);
    CHECK(prepared == LITRYN_OK && report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    litryn_vector warm = {0}, expected = {0};
    CHECK(litryn_editor_session_facts(s, warm_report->revision, warm_report->publication,
                                      (size_t)1 << 30, &warm) == facts);
    CHECK(litryn_editor_session_facts(cold, report.revision, report.publication, (size_t)1 << 30,
                                      &expected) == facts);
    if (facts == LITRYN_OK)
    {
        CHECK(warm.length == expected.length && !memcmp(warm.data, expected.data, expected.length));
    }
    else
    {
        CHECK(facts == LITRYN_ERROR_INVALID_ARGUMENT && !warm.data && !expected.data);
    }
    litryn_vector_destroy(&warm);
    litryn_vector_destroy(&expected);
    CHECK(answers_agree(s, warm_report->publication, cold, report.publication));
    /* The editing index, cell for cell: however it was assembled (from kept page chunks), it is
     * the one a cold publication builds. */
    litryn_live_snapshot ws, cs;
    CHECK(litryn_editor_session_snapshot(s, &ws) == LITRYN_OK &&
          litryn_editor_session_snapshot(cold, &cs) == LITRYN_OK &&
          !ws.interaction == !cs.interaction);
    if (ws.interaction)
    {
        litryn_native_edit_view wv, cv;
        CHECK(litryn_native_edit_get(ws.interaction, &wv) == LITRYN_OK &&
              litryn_native_edit_get(cs.interaction, &cv) == LITRYN_OK && wv.count == cv.count &&
              wv.targets == cv.targets && wv.lines == cv.lines && wv.pages == cv.pages);
        for (size_t i = 0; i < wv.count; ++i)
        {
            litryn_native_edit_cell a, b;
            CHECK(litryn_native_edit_read_cell(ws.interaction, i, &a) == LITRYN_OK &&
                  litryn_native_edit_read_cell(cs.interaction, i, &b) == LITRYN_OK);
            CHECK(a.target == b.target && a.cluster == b.cluster && a.start == b.start &&
                  a.navigation_group == b.navigation_group && a.left == b.left && a.top == b.top &&
                  a.right == b.right && a.bottom == b.bottom && a.page == b.page &&
                  a.line == b.line && a.length == b.length && a.kind == b.kind &&
                  a.logical_before_word == b.logical_before_word &&
                  a.logical_after_word == b.logical_after_word && a.units == b.units &&
                  a.rtl == b.rtl && a.suppressed == b.suppressed &&
                  a.singleton_right == b.singleton_right && a.bent == b.bent &&
                  a.continuation == b.continuation && a.continued == b.continued &&
                  a.opening == b.opening && a.joined_before == b.joined_before &&
                  a.joined_after == b.joined_after && a.paragraph_start == b.paragraph_start);
        }
    }
    /* The inspection, region for region and contributor for contributor, likewise. */
    CHECK(!ws.inspection == !cs.inspection);
    if (ws.inspection)
    {
        litryn_inspection_view wi, ci;
        litryn_inspection_work ww, cw;
        CHECK(litryn_native_inspection_get(ws.inspection, &wi, &ww) == LITRYN_OK &&
              litryn_native_inspection_get(cs.inspection, &ci, &cw) == LITRYN_OK &&
              wi.region_count == ci.region_count && wi.contributor_count == ci.contributor_count &&
              wi.component_count == ci.component_count && wi.lines == ci.lines);
        for (size_t i = 0; i < wi.region_count; ++i)
        {
            litryn_inspection_region a, b;
            CHECK(litryn_native_inspection_region(ws.inspection, i, &a) == LITRYN_OK &&
                  litryn_native_inspection_region(cs.inspection, i, &b) == LITRYN_OK);
            CHECK(a.left == b.left && a.top == b.top && a.right == b.right &&
                  a.bottom == b.bottom && a.cluster == b.cluster && a.page == b.page &&
                  a.line == b.line && a.first_contributor == b.first_contributor &&
                  a.contributor_count == b.contributor_count && a.kind == b.kind &&
                  a.ordinary == b.ordinary && a.layout_generated == b.layout_generated &&
                  a.direct_source == b.direct_source && a.stands_in == b.stands_in &&
                  a.edit_state == b.edit_state && a.edit_target == b.edit_target);
        }
        for (size_t i = 0; i < wi.contributor_count; ++i)
        {
            size_t a, b;
            CHECK(litryn_native_inspection_contributor(ws.inspection, i, &a) == LITRYN_OK &&
                  litryn_native_inspection_contributor(cs.inspection, i, &b) == LITRYN_OK &&
                  a == b);
        }
    }
    litryn_editor_session_destroy(cold);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

static bool equals_cold(litryn_editor_session *s, const litryn_live_report *warm_report)
{
    return compare_cold(s, warm_report, LITRYN_OK);
}

typedef struct session
{
    test_allocator_state memory;
    litryn_live_native_policy native;
    litryn_live_policy policy;
    litryn_editor_session *s;
    litryn_live_report report;
    litryn_stage_work work; /* Its last publication's (open_sessions). */
    litryn_u64 sequence;
} session;

static bool keep_bytes(void *user, const void *bytes, size_t length)
{
    return litryn_vector_append(user, bytes, length) == LITRYN_OK;
}

static litryn_u64 be64_at(const unsigned char *p)
{
    litryn_u64 value = 0;
    for (size_t i = 0; i < 8; ++i)
    {
        value = value * 256 + p[i];
    }
    return value;
}

static void be64_put(unsigned char *p, litryn_u64 value)
{
    for (size_t i = 8; i > 0; --i)
    {
        p[i - 1] = (unsigned char)(value & 255u);
        value >>= 8;
    }
}

/* What a host does with a sections response's paint (PUBLISHING "Update transport"): whole
 * sections (LITRYNU3) replace those it holds; a wire (LITRYNR1) is resolved against them, each
 * run copying consecutive units of the held sections, each literal unit taken in order. */
static bool host_receive(litryn_vector *held, const unsigned char *paint, size_t length)
{
    CHECK(length >= 48);
    litryn_vector next;
    CHECK(litryn_vector_init(&next, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    if (!memcmp(paint, "LITRYNU3", 8))
    {
        CHECK(litryn_vector_append(&next, paint, length) == LITRYN_OK);
    }
    else
    {
        CHECK(!memcmp(paint, "LITRYNR1", 8) && held->length >= 48);
        const unsigned char *old = held->data;
        const size_t old_directory = (size_t)be64_at(old + 40);
        const unsigned char *old_entries = old + held->length - old_directory;
        const size_t old_count = old_directory / 16;
        const size_t wire_directory = (size_t)be64_at(paint + 40);
        CHECK(wire_directory % 16 == 0 && wire_directory <= length - 48);
        const unsigned char *wire = paint + length - wire_directory;
        /* Each held unit's offset. */
        size_t *starts = calloc(old_count + 1, sizeof(size_t));
        CHECK(starts);
        starts[0] = 48;
        for (size_t i = 0; i < old_count; ++i)
        {
            starts[i + 1] = starts[i] + (size_t)be64_at(old_entries + 16 * i + 8);
        }
        litryn_vector directory;
        CHECK(litryn_vector_init(&directory, litryn_allocator_system(), 1, 1) == LITRYN_OK);
        unsigned char header[48];
        memcpy(header, "LITRYNU3", 8);
        memcpy(header + 8, paint + 8, 40);
        bool good = litryn_vector_append(&next, header, 48) == LITRYN_OK;
        size_t literal = 48;
        for (size_t i = 0; good && i < wire_directory / 16; ++i)
        {
            const unsigned char *e = wire + 16 * i;
            if (e[6] == 0xFF && e[7] == 0xFF)
            {
                size_t from = 0;
                for (size_t j = 0; j < 6; ++j)
                {
                    from = from * 256 + e[j];
                }
                const size_t count = (size_t)be64_at(e + 8);
                good = from >= 1 && count && from - 1 + count <= old_count &&
                       litryn_vector_append(&next, old + starts[from - 1],
                                            starts[from - 1 + count] - starts[from - 1]) ==
                           LITRYN_OK &&
                       litryn_vector_append(&directory, old_entries + 16 * (from - 1),
                                            16 * count) == LITRYN_OK;
                continue;
            }
            const size_t size = (size_t)be64_at(e + 8);
            good = size <= length - wire_directory - literal &&
                   litryn_vector_append(&next, paint + literal, size) == LITRYN_OK &&
                   litryn_vector_append(&directory, e, 16) == LITRYN_OK;
            literal += size;
        }
        good = good && literal == length - wire_directory &&
               litryn_vector_append(&next, directory.data, directory.length) == LITRYN_OK;
        if (good)
        {
            be64_put((unsigned char *)next.data + 40, directory.length);
        }
        litryn_vector_destroy(&directory);
        free(starts);
        CHECK(good);
    }
    litryn_vector_destroy(held);
    *held = next;
    return true;
}

/* The session's current sections sent through `transport` as the worker sends them, every
 * reference compared with the sections it last sent when the transport verifies; the host's
 * sections (`host`), resolved from the response, equal the whole ones. */
static bool sections_sent(litryn_editor_session *s, const litryn_live_report *report,
                          litryn_editor_section_transport *transport, litryn_vector *host)
{
    const litryn_editor_receipt receipt = {.update = {.revision = report->revision}};
    litryn_vector response;
    CHECK(litryn_vector_init(&response, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    const bool sent = litryn_editor_write_sections_response(
        s, LITRYN_APP_OP_PREPARE_SECTIONS, 8, LITRYN_OK, &receipt, report, true, 0, 0, NULL, 0,
        NULL, NULL, NULL, NULL, transport, NULL, keep_bytes, &response);
    CHECK(sent && !transport->verify_failures);
    const unsigned char *b = response.data;
    const size_t paint = (size_t)be64_at(b + 4 + LITRYN_APP_FIELD_PAINT_LENGTH * 8);
    const size_t at =
        4 + LITRYN_APP_RESPONSE_HEADER +
        (size_t)be64_at(b + 4 + LITRYN_APP_FIELD_SOURCE_LENGTH * 8) +
        (size_t)be64_at(b + 4 + LITRYN_APP_FIELD_PROJECTION_LENGTH * 8) +
        (size_t)be64_at(b + 4 + LITRYN_APP_FIELD_ATOM_COUNT * 8) * LITRYN_APP_RECORD_ATOM;
    CHECK(at <= response.length && paint <= response.length - at);
    CHECK(host_receive(host, b + at, paint));
    litryn_vector_destroy(&response);
    litryn_live_snapshot snap;
    litryn_vector whole = {0};
    CHECK(litryn_editor_session_snapshot(s, &snap) == LITRYN_OK && snapshot_whole(&snap, &whole));
    CHECK(whole.length == host->length && !memcmp(whole.data, host->data, whole.length));
    litryn_vector_destroy(&whole);
    return true;
}

static bool session_open(session *t, const char *text, size_t length, bool reuse, size_t retention)
{
    *t = (session){0};
    t->native = session_native;
    t->native.reuse_plans = reuse;
    t->native.story_retention_bytes = retention;
    t->policy = session_policy();
    t->policy.native = &t->native;
    t->policy.lua_results_uncached = results_uncached;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&t->memory), 8, &t->policy,
                                                  text, length, NULL, 0, NULL, &t->s) == LITRYN_OK);
    CHECK(session_trust(t->s, ++t->sequence));
    const litryn_result prepared = litryn_editor_session_prepare(t->s, &t->report);
    if (prepared != LITRYN_OK || t->report.phase != LITRYN_LIVE_READY)
        fprintf(stderr, "open: result %d phase %d status %d document %d publishing %d: %.*s\n",
                prepared, t->report.phase, t->report.status, t->report.document.outcome, 0,
                (int)t->report.document.runtime.diagnostic_length, t->report.document.diagnostic);
    CHECK(prepared == LITRYN_OK && t->report.phase == LITRYN_LIVE_READY);
    return true;
}

static void session_close(session *t)
{
    litryn_editor_session_destroy(t->s);
}

/* One source edit, its pages not drawn yet. An edit of the Lua reached (`lua`) lapses the
 * session's trust, which nothing then needs until it is granted again. */
static bool session_write(session *t, size_t from, size_t to, const char *text, bool lua)
{
    const litryn_editor_source_change change = {from, to, text, strlen(text)};
    litryn_editor_command command = {.sequence = ++t->sequence,
                                     .revision = litryn_editor_session_state(t->s).revision,
                                     .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                     .changes = &change,
                                     .count = 1};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(t->s, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    CHECK(litryn_editor_session_trusted(t->s) == (trust_sessions && !lua));
    if (trust_sessions && lua)
    {
        litryn_live_report refused;
        CHECK(litryn_editor_session_prepare(t->s, &refused) == LITRYN_OK);
        CHECK(session_trust(t->s, ++t->sequence) && litryn_editor_session_trusted(t->s));
    }
    return true;
}

/* One publication, held to the cold oracle. */
static bool session_draw(session *t)
{
    CHECK(litryn_editor_session_prepare(t->s, &t->report) == LITRYN_OK &&
          t->report.phase == LITRYN_LIVE_READY && t->report.status == LITRYN_OK);
    CHECK(equals_cold(t->s, &t->report));
    return true;
}

static bool session_edit_lua(session *t, size_t from, size_t to, const char *text, bool lua)
{
    return session_write(t, from, to, text, lua) && session_draw(t);
}

static bool session_edit(session *t, size_t from, size_t to, const char *text)
{
    return session_edit_lua(t, from, to, text, false);
}

#define WORK(evaluated, retained) \
    do \
    { \
        if (t.report.stories_evaluated != (evaluated) || t.report.stories_retained != (retained)) \
            fprintf(stderr, "evaluated %zu retained %zu\n", t.report.stories_evaluated, \
                    t.report.stories_retained); \
        CHECK(t.report.stories_evaluated == (evaluated) && \
              t.report.stories_retained == (retained)); \
    } while (0)

/* The same edit does the same work whatever else the document holds. */
static bool unrelated_growth(void)
{
    static const size_t stories[] = {1, 3, 6};
    for (size_t i = 0; i < 3; ++i)
    {
        size_t at;
        const size_t length = build_source(stories[i], 8, &at);
        session t;
        CHECK(session_open(&t, source, length, true, 0));
        WORK(stories[i] + 1, 0);
        CHECK(session_edit(&t, at, at, "Z"));
        WORK(1, stories[i]);
        /* An edit to a later story moves nothing before it, and every other story still reuses. */
        const size_t later = offset_of(t.s, "Unrelated paragraph 3");
        CHECK(session_edit(&t, later, later, "Y"));
        WORK(1, stories[i]);
        session_close(&t);
    }
    puts("PASS one edit evaluates one story, at 1, 3 and 6 unrelated stories");
    return true;
}

#include "session_memory_checks.h"

static const char dependencies[] = "\\style(loud,font-size:14pt)\n"
                                   "\\paginate(a,margin:0.75in){Alpha words.}\n"
                                   "\\paginate(b,margin:0.75in){\\heading(bee,level:1){Bee title}\n"
                                   "\n"
                                   "Beta words here.}\n"
                                   "\\paginate(c,margin:0.75in){See \\ref(bee) here.}\n"
                                   "\\paginate(d,margin:0.75in){\\block(loud){Delta words.}}\n";

/* Each shared dependency that really changes recomputes exactly its readers, proved cold-equal. */
static bool dependencies_invalidate(void)
{
    session t;
    CHECK(session_open(&t, dependencies, sizeof(dependencies) - 1, true, 0));
    WORK(4, 0);
    /* The story's own text. */
    size_t at = offset_of(t.s, "Alpha");
    CHECK(session_edit(&t, at, at, "A"));
    WORK(1, 3);
    /* A heading's title is read by the story that refers to it, and by nothing else. */
    at = offset_of(t.s, "Bee title");
    CHECK(session_edit(&t, at, at, "Busy "));
    WORK(2, 2);
    /* A style: the text made from it, and no other. */
    at = offset_of(t.s, "font-size:14pt");
    CHECK(session_edit(&t, at, at + 14, "font-size:13pt"));
    WORK(1, 3);
    /* Which elements take it: every story's input. */
    at = offset_of(t.s, ",font-size:13pt");
    CHECK(session_edit(&t, at, at, ",for:\\quote"));
    WORK(4, 0);
    /* A page more for an earlier story moves later stories' pages. */
    at = offset_of(t.s, "AAlpha");
    char *grown = malloc(40000);
    CHECK(grown);
    size_t used = 0;
    for (size_t i = 0; i < 120; ++i)
        used += (size_t)snprintf(grown + used, 40000 - used,
                                 "Words to fill a page, as paragraph after paragraph does.\n\n");
    CHECK(session_edit(&t, at, at, grown));
    CHECK(t.report.stories_evaluated >= 1);
    free(grown);
    /* A retained story comes back to rights when the page comes back. */
    litryn_editor_command undo = {
        .sequence = ++t.sequence, .revision = t.report.revision, .kind = LITRYN_EDITOR_UNDO};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(t.s, &undo, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
          t.report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(t.s, &t.report));
    session_close(&t);
    puts("PASS own text, a heading's readers, a style and a page each recompute their dependents");
    return true;
}

/* An option naming a style that gives its element nothing is left out, and what stands there still
 * follows the style, those it is built on among them: every story is made again as it comes to give
 * something and as it gives nothing again, and only what is made from it in between. */
static bool left_out_styles_invalidate(void)
{
    static const char text[] =
        "\\style(odd,first-indent:1em)\n"
        "\\style(built,base:odd)\n"
        "\\style(for:\\heading,numbering:\"{n}\",label-style:odd)\n"
        "\\paginate(a,margin:0.75in){\\format(odd){Alpha} words.}\n"
        "\\paginate(b,margin:0.75in){\\format(built){Beta} words.}\n"
        "\\paginate(c,margin:0.75in){\\block(first-line-style:odd){Gamma words.}}\n"
        "\\paginate(d,margin:0.75in){\\heading{Delta words}}\n"
        "\\paginate(e,margin:0.75in){Epsilon words.}\n";
    session t;
    CHECK(session_open(&t, text, sizeof(text) - 1, true, 0));
    WORK(5, 0);
    size_t at = offset_of(t.s, "Epsilon");
    CHECK(session_edit(&t, at, at, "E"));
    WORK(1, 4);
    at = offset_of(t.s, ",first-indent");
    CHECK(session_edit(&t, at, at, ",font-size:14pt"));
    WORK(5, 0);
    CHECK(session_edit(&t, at, at + 15, ",font-size:13pt"));
    WORK(4, 1);
    CHECK(session_edit(&t, at, at + 15, ""));
    WORK(5, 0);
    session_close(&t);
    puts("PASS what stands without a style that gives it nothing follows the style all the same");
    return true;
}

/* A block refused for the box its style gives it, in a box, stands as its bytes until no style
 * gives it one: its own, the one that is built on, or one for every block. */
static bool refused_blocks_follow_styles(void)
{
    static const char text[] =
        "\\style(plain,inset:0pt)\n"
        "\\style(built,base:plain)\n"
        "\\style(framed,fill:(gray:80%),font-size:0.9em)\n"
        "\\paginate(a,margin:0.75in){\\block(framed){Alpha \\block(plain){words.}}}\n"
        "\\paginate(b,margin:0.75in){\\block(framed){Beta \\block(built){words.}}}\n"
        "\\paginate(c,margin:0.75in){Gamma words.}\n";
    session t;
    CHECK(session_open(&t, text, sizeof(text) - 1, true, 0));
    WORK(3, 0);
    const size_t at = offset_of(t.s, ",inset");
    CHECK(session_edit(&t, at, at + 10, ""));
    WORK(2, 1);
    size_t words = offset_of(t.s, "Alpha");
    CHECK(session_edit(&t, words, words, "A"));
    WORK(1, 2);
    CHECK(session_edit(&t, at, at, ",font-size:13pt"));
    WORK(2, 1);
    CHECK(session_edit(&t, at, at + 15, ",inset:1pt"));
    WORK(2, 1);
    words = offset_of(t.s, "Beta");
    CHECK(session_edit(&t, words, words, "B"));
    WORK(1, 2);
    CHECK(session_edit(&t, at, at + 10, ""));
    WORK(2, 1);
    session_close(&t);
    puts("PASS a block refused for what a style gives follows the style");
    return true;
}

/* Changing the only side break clears both the opening and the inserted
 * blank, preserving the marks of the following paginate. */
static bool side_marks_follow_breaks(void)
{
    static const char text[] = "\\document(binding:left,header:(first:{Chapter},rest:{Running}))\n"
                               "\\paginate(a){First.\n\n\\block(break-before:none){Second.}}\n"
                               "\\paginate(b){Third.\n\n\\block(break-before:page){Fourth.}}\n";
    session t;
    CHECK(session_open(&t, text, sizeof(text) - 1, true, 0));
    const size_t at = offset_of(t.s, "break-before:none") + strlen("break-before:");
    const char *breaks[] = {"none", "right", "none", "page", "right", "none"};
    const size_t pages[] = {3, 5, 3, 4, 5, 3};
    for (size_t i = 0; i < sizeof(pages) / sizeof(*pages); ++i)
    {
        if (i)
        {
            CHECK(session_edit(&t, at, at + strlen(breaks[i - 1]), breaks[i]));
        }
        litryn_live_snapshot snap;
        litryn_native_edit_view view;
        CHECK(litryn_editor_session_snapshot(t.s, &snap) == LITRYN_OK &&
              litryn_native_edit_get(snap.interaction, &view) == LITRYN_OK &&
              view.pages == pages[i]);
    }
    session_close(&t);
    CHECK(!t.memory.live_count && !t.memory.metadata_error);
    return true;
}

/* Each page's copy reads its own margin text, and pages that show the same share one. Changing the
 * header shifts the footer and the body in source, and changes no glyph or target in either of
 * them. */
static bool margin_text_readers(void)
{
    static const char text[] =
        "\\document(font-size:10pt,header:{The Reach},footer:{Page \\page-number})\n"
        "\\paginate(a){First.\n\n\\block(break-before:page){Second.}}\n";
    session t;
    CHECK(session_open(&t, text, sizeof(text) - 1, true, 0));
    size_t at = offset_of(t.s, "Reach");
    CHECK(session_edit(&t, at, at, "Lower "));
    WORK(1, 3);
    at = offset_of(t.s, "Page ");
    CHECK(session_edit(&t, at, at + 5, ""));
    WORK(2, 3);
    at = offset_of(t.s, "10pt");
    CHECK(session_edit(&t, at, at + 4, "11pt"));
    WORK(4, 0);
    session_close(&t);
    static const char sides[] =
        "\\document(binding:left,header:(right:{Title}, left:{Other}),footer:{End})\n"
        "\\paginate(a){First.\n\n\\block(break-before:page){Second.}}\n";
    CHECK(session_open(&t, sides, sizeof(sides) - 1, true, 0));
    at = offset_of(t.s, "Title");
    CHECK(session_edit(&t, at, at + 5, "T"));
    WORK(1, 4);
    at = offset_of(t.s, "Other");
    CHECK(session_edit(&t, at, at + 5, "Outer \\strong{page}"));
    WORK(1, 4);
    session_close(&t);
    /* The same edit in an artwork has the same readers. A numbered item
     * has one written marker, shared by the two copies of its frame. */
    static const char art[] =
        "\\document(font-size:10pt,decorations:[head],footer:{Page \\page-number})\n"
        "\\artwork(head){\\frame(area:header){\\list(kind:numbered){\\item{The Reach}}}}\n"
        "\\paginate(a){First.\n\n\\block(break-before:page){Second.}}\n";
    CHECK(session_open(&t, art, sizeof(art) - 1, true, 0));
    at = offset_of(t.s, "Reach");
    CHECK(session_edit(&t, at, at, "Lower "));
    WORK(1, 3);
    at = offset_of(t.s, "kind:numbered");
    CHECK(session_edit(&t, at, at, "start:7,"));
    WORK(1, 3);
    at = offset_of(t.s, "First.");
    CHECK(session_edit(&t, at, at, "A "));
    WORK(1, 4);
    session_close(&t);
    puts("PASS a margin or artwork edit invalidates just its copies, a style still reaches all");
    return true;
}

/* Repeated text keeps its work across an edit, and an enclosing transform is no input to capture:
 * what moves is the scene around it, so the warm publication still equals cold. */
static bool repeated_text_and_transforms(void)
{
    static const char text[] =
        "\\artwork(p){\\frame(folio,x:1in,y:8in,width:2in,height:0.3in){\\page-number()}}\n"
        "\\story(a,through:[fa]){Alpha words.}\n"
        "\\story(b,through:[fb]){Beta words.}\n"
        "\\page(q,width:6in,height:9in,decorations:[p]){\n"
        "\\frame(fa,x:1in,y:1in,width:3in,height:1in)\n"
        "\\group(x:0in,y:2in){\\frame(fb,x:1in,y:1in,width:3in,height:1in)}\n"
        "}\n";
    session t;
    CHECK(session_open(&t, text, sizeof(text) - 1, true, 0));
    WORK(3, 0);
    size_t at = offset_of(t.s, "Alpha");
    CHECK(session_edit(&t, at, at, "A"));
    WORK(1, 2);
    at = offset_of(t.s, "y:2in");
    CHECK(session_edit(&t, at, at + 5, "y:3in"));
    CHECK(t.report.stories_retained > 0);
    session_close(&t);
    puts("PASS repeated text retains; an enclosing transform stays equal to cold");
    return true;
}

/* The problem standing in a story is listed wherever the story's result is retained, at its
 * place in the source as it now stands: a later edit elsewhere, and a completion of the same
 * revision, neither of which evaluates its story again, keep it in Problems. */
static bool retained_problem_listed(session *t, const char *place, const char *at)
{
    const size_t listed = problems_told(t->s, 3170, offset_of(t->s, place), NULL);
    if (listed != 1)
    {
        fprintf(stderr, "%s: %zu listed\n", at, listed);
        problems_print(t->s);
    }
    CHECK(listed == 1);
    return true;
}

static bool retained_problems(void)
{
    static const char text[] =
        "\\paginate(b,margin:0.75in){Beta words.}\n"
        "\\paginate(a,margin:0.75in){Alpha \\heading(level:1,style:nope){words}.}\n";
    session t;
    CHECK(session_open(&t, text, sizeof(text) - 1, true, 0));
    CHECK(retained_problem_listed(&t, "nope", "opened"));
    size_t at = offset_of(t.s, "Beta");
    CHECK(session_edit(&t, at, at, "Busy "));
    WORK(1, 1);
    CHECK(retained_problem_listed(&t, "nope", "retained, moved"));
    CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
          t.report.phase == LITRYN_LIVE_READY);
    CHECK(retained_problem_listed(&t, "nope", "prepared again"));
    session_close(&t);
    puts("PASS a retained story's problem stays listed where its source now stands");
    return true;
}

static const char shared_values[] =
    "\\let(gap:0.75in)\n"
    "\\let(quiet:1in)\n"
    "\\let(size:12pt)\n"
    "\\let(loud:14pt)\n"
    "\\let(nudge:1in)\n"
    "\\let(unused:1in)\n"
    "\\style(big,font-size:loud)\n"
    "\\story(framed,through:[f]){Text in a frame that uses gap.}\n"
    "\\page(p,width:6in,height:9in){\\frame(f,x:gap,y:1in,width:4in,height:2in)\n"
    "\\rectangle(x:nudge,y:1in,width:1in,height:1in,fill:(r:1,g:2,b:3))}\n"
    "\\paginate(flowing,margin:(left:quiet)){Text on a \\format(big){flow} that uses quiet.}\n"
    "\\paginate(sized,margin:0.75in){\\format(font-size:size){Text sized by a shared value.}}\n"
    "\\paginate(free,margin:0.75in){Prose that says size, quiet and gap reads none of them.}\n";

/* Change a shared definition and count who recomputes: its real readers, proved cold-equal. */
static bool shared_value_invalidates(const char *name, const char *from, const char *to,
                                     size_t evaluated, size_t retained, session *t)
{
    char spelled[96];
    snprintf(spelled, sizeof(spelled), "\\let(%s:%s)", name, from);
    const size_t at = offset_of(t->s, spelled) + strlen(spelled) - strlen(from) - 1;
    CHECK(session_edit(t, at, at + strlen(from), to));
    if (t->report.stories_evaluated != evaluated || t->report.stories_retained != retained)
        fprintf(stderr, "evaluated %zu retained %zu\n", t->report.stories_evaluated,
                t->report.stories_retained);
    CHECK(t->report.stories_evaluated == evaluated && t->report.stories_retained == retained);
    return true;
}

static bool shared_values_invalidate(void)
{
    session t;
    CHECK(session_open(&t, shared_values, sizeof(shared_values) - 1, true, 0));
    WORK(4, 0);
    /* A value read by one frame's geometry: that frame's story, nothing else. */
    CHECK(shared_value_invalidates("gap", "0.75in", "0.5in", 1, 3, &t));
    /* By one flow's body geometry: the story on those pages. */
    CHECK(shared_value_invalidates("quiet", "1in", "1.5in", 1, 3, &t));
    /* By a story's own Content, not by another story's prose that only spells its name. */
    CHECK(shared_value_invalidates("size", "12pt", "13pt", 1, 3, &t));
    /* By paint alone: composing no story changes. */
    CHECK(shared_value_invalidates("nudge", "1in", "2in", 0, 4, &t));
    /* By no one: nothing changes. */
    CHECK(shared_value_invalidates("unused", "1in", "2in", 0, 4, &t));
    /* A different spelling of the same value is the same input. */
    CHECK(shared_value_invalidates("gap", "0.5in", "36pt", 0, 4, &t));
    /* By a style: the text made from it, as editing the style would be. */
    CHECK(shared_value_invalidates("loud", "14pt", "15pt", 1, 3, &t));
    session_close(&t);
    puts("PASS a shared value recomputes its real readers and leaves unrelated stories retained");
    return true;
}

static const char shown_values[] =
    "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
    "\\document(style:basic)\n"
    "\\let(edition:\"third edition\")\n"
    "\\paginate(shows,margin:0.75in){Text of the \\edition of it.}\n"
    "\\paginate(free,margin:0.75in){Prose that says edition and calls nothing.}\n";

/* A value shown as text by its name is an input of the stories whose text may show one: an edit of
 * it recomputes them and no other, and the publication equals a cold one. */
static bool shown_values_invalidate(void)
{
    session t;
    CHECK(session_open(&t, shown_values, sizeof(shown_values) - 1, true, 0));
    WORK(2, 0);
    const size_t at = offset_of(t.s, "third");
    CHECK(session_edit(&t, at, at + 5, "fourth"));
    WORK(1, 1);
    session_close(&t);
    puts("PASS a value shown as text recomputes the story that shows it");
    return true;
}

static const char value_functions[] =
    "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
    "\\document(style:basic)\n"
    "\\command(half, inputs: (m: length), subject: m, value: m / 2)\n"
    "\\command(gutter, inputs: (n: 1), subject: n, value: n * 0.25in)\n"
    "\\story(framed,through:[f]){Text in a frame placed by a call.}\n"
    "\\page(p,width:6in,height:9in){\\frame(f,x:\\gutter(3),y:1in,width:4in,height:2in)}\n"
    "\\paginate(sized,margin:0.75in){\\format(font-size:\\half(24pt)){Text sized by a call.}}\n"
    "\\paginate(free,margin:0.75in){Prose that says half and gutter calls neither.}\n";

/* A value function's call is an input of its field: an argument edit recomputes that reader, an
 * edit to the declaration recomputes every story, and each publication equals a cold one. */
static bool value_functions_invalidate(void)
{
    session t;
    CHECK(session_open(&t, value_functions, sizeof(value_functions) - 1, true, 0));
    WORK(3, 0);
    size_t at = offset_of(t.s, "\\half(24pt)") + 6;
    CHECK(session_edit(&t, at, at + 4, "30pt"));
    WORK(1, 2);
    at = offset_of(t.s, "\\gutter(3)") + 8;
    CHECK(session_edit(&t, at, at + 1, "4"));
    WORK(1, 2);
    at = offset_of(t.s, "value: m / 2") + 11;
    CHECK(session_edit(&t, at, at + 1, "3"));
    WORK(3, 0);
    session_close(&t);
    puts("PASS a value function's call recomputes its reader; its declaration, every story");
    return true;
}

static const char lua_arguments[] =
    "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
    "\\document(style:basic)\n"
    "\\let(w: 9mm)\n"
    "\\command(half, inputs: (m: length), subject: m, value: m / 2)\n"
    "\\command(check, inputs: (w: length, want: length)){\n"
    "  if w ~= want then return nil end\n"
    "  return 'Read ' .. doc.show(w, 'mm')\n"
    "}\n"
    "\\paginate(reads,margin:0.75in){\\check(w: w, want: 9mm) and \\check(w: \\half(w), want: "
    "4.5mm)}\n"
    "\\paginate(free,margin:0.75in){Prose that names w and calls nothing.}\n";

/* A Lua command's argument reads a shared value or calls a value function, as a field does (the
 * body refuses unless each arrives exact); editing the value re-evaluates that story alone. */
static bool lua_arguments_read_values(void)
{
    session t = {0};
    t.native = session_native;
    t.native.reuse_plans = true;
    t.policy = session_policy();
    t.policy.native = &t.native;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&t.memory), 8, &t.policy,
                                                  lua_arguments, sizeof(lua_arguments) - 1, NULL, 0,
                                                  NULL, &t.s) == LITRYN_OK);
    litryn_editor_command trust = {
        .sequence = ++t.sequence, .revision = 1, .kind = LITRYN_EDITOR_TRUST};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(t.s, &trust, &receipt) == LITRYN_OK);
    const litryn_result prepared = litryn_editor_session_prepare(t.s, &t.report);
    if (t.report.status != LITRYN_OK)
        fprintf(stderr, "lua arguments: status %d outcome %d: %.*s\n", (int)t.report.status,
                (int)t.report.document.outcome, (int)t.report.document.runtime.diagnostic_length,
                t.report.document.diagnostic);
    CHECK(prepared == LITRYN_OK && t.report.phase == LITRYN_LIVE_READY &&
          t.report.status == LITRYN_OK);
    WORK(2, 0);
    /* The value alone: the reader runs again, both its calls in error since each now reads 8mm. */
    size_t at = offset_of(t.s, "\\let(w: 9mm)") + 8;
    const litryn_editor_source_change value = {at, at + 1, "8", 1};
    litryn_editor_command edit = {.sequence = ++t.sequence,
                                  .revision = t.report.revision,
                                  .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                  .changes = &value,
                                  .count = 1};
    CHECK(litryn_editor_session_execute(t.s, &edit, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
          t.report.status == LITRYN_OK);
    litryn_editor_problem listed[3];
    CHECK(litryn_editor_session_problems_from(t.s, 0, listed, 3) == 2 && listed[0].code == 3037 &&
          listed[1].code == 3037);
    WORK(1, 1);
    /* Expecting what the value now gives: the reader runs again, the prose is retained. */
    const size_t whole = offset_of(t.s, "want: 9mm") + 6;
    const size_t half = offset_of(t.s, "want: 4.5mm") + 6;
    const litryn_editor_source_change wants[] = {{whole, whole + 1, "8", 1},
                                                 {half, half + 3, "4", 1}};
    edit = (litryn_editor_command){.sequence = ++t.sequence,
                                   .revision = t.report.revision,
                                   .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                   .changes = wants,
                                   .count = 2};
    CHECK(litryn_editor_session_execute(t.s, &edit, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
          t.report.status == LITRYN_OK);
    WORK(1, 1);
    session_close(&t);
    puts("PASS a Lua command's argument reads a shared value and a value function");
    return true;
}

static bool read_file(const char *relative, unsigned char *bytes, size_t capacity, size_t *length)
{
    char path[1024];
    snprintf(path, sizeof(path), "%s/%s", LITRYN_TEST_ROOT, relative);
    FILE *f = fopen(path, "rb");
    CHECK(f);
    *length = fread(bytes, 1, capacity, f);
    fclose(f);
    CHECK(*length && *length < capacity);
    return true;
}

static const char located[] =
    "\\paginate(plain,margin:0.75in){Words on a page.}\n"
    "\\paginate(figured,margin:0.75in){\\figure(numbering: "
    "none){\\group(width:1in,height:1in,fit:contain){"
    "\\image(\"images/art.png\")}}\n"
    "\n"
    "Words after it.}\n"
    "\\page(p,width:6in,height:9in){\\image(\"images/mark.png\",x:1in,y:1in,"
    "width:1in)}\n";

/* Different bytes at a path an image names reach only what reads them: a page's image only its
 * paint, every story's composition retained; a path a story's text names, by its natural size,
 * that story alone. Each result equals the cold route's; a figure picture's fit is paint. */
static bool resources_invalidate(void)
{
    static unsigned char fade[4096];
    static unsigned char gradient[4096];
    size_t fade_length = 0;
    size_t gradient_length = 0;
    CHECK(read_file("examples/resources/fade.png", fade, sizeof(fade), &fade_length));
    CHECK(
        read_file("examples/resources/gradient.png", gradient, sizeof(gradient), &gradient_length));
    session t;
    t = (session){0};
    t.native = session_native;
    t.native.reuse_plans = true;
    t.policy = session_policy();
    t.policy.native = &t.native;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&t.memory), 8, &t.policy,
                                                  located, sizeof(located) - 1, NULL, 0, NULL,
                                                  &t.s) == LITRYN_OK);
    /* Each path resolves as it is supplied; before, each image stands in, left out. */
    CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
          t.report.phase == LITRYN_LIVE_READY && t.report.status == LITRYN_OK);
    CHECK(litryn_editor_session_library_supply(t.s, "images/art.png", fade, fade_length) ==
          LITRYN_OK);
    CHECK(litryn_editor_session_library_supply(t.s, "images/mark.png", gradient, gradient_length) ==
          LITRYN_OK);
    CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
          t.report.phase == LITRYN_LIVE_READY && t.report.status == LITRYN_OK);
    WORK(1, 1); /* The story whose figure names a file composes again; the other is kept. */
    /* A placed image's file changes: one image's paint, no story. */
    CHECK(litryn_editor_session_library_supply(t.s, "images/mark.png", fade, fade_length) ==
          LITRYN_OK);
    CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
          t.report.phase == LITRYN_LIVE_READY && t.report.status == LITRYN_OK);
    WORK(0, 2);
    cold_files[0] = (cold_file){"images/art.png", fade, fade_length};
    cold_files[1] = (cold_file){"images/mark.png", fade, fade_length};
    cold_file_count = 2;
    CHECK(equals_cold(t.s, &t.report));
    /* A file a story's text names changes size: that story composes again (an image or a group
     * with no box there would take the new natural size; this figure's declared box does not,
     * and its result still equals the cold route's), the other is retained. */
    CHECK(litryn_editor_session_library_supply(t.s, "images/art.png", gradient, gradient_length) ==
          LITRYN_OK);
    CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
          t.report.phase == LITRYN_LIVE_READY && t.report.status == LITRYN_OK);
    WORK(1, 1);
    cold_files[0] = (cold_file){"images/art.png", gradient, gradient_length};
    CHECK(equals_cold(t.s, &t.report));
    /* A figure picture's fit, content-align and clip: retained or not, what paints is the cold
     * route's. */
    const size_t fit = offset_of(t.s, "fit:contain");
    CHECK(fit != SIZE_MAX && session_edit(&t, fit, fit + strlen("fit:contain"),
                                          "fit:cover,content-align:top,clip:bounds"));
    const size_t cover = offset_of(t.s, "fit:cover,content-align:top,");
    CHECK(session_edit(&t, cover, cover + strlen("fit:cover,content-align:top,"), "fit:stretch,"));
    cold_file_count = 0;
    session_close(&t);
    puts("PASS an image file's bytes reach paint, and the stories naming it by its natural size");
    return true;
}

/* A change on either side of a keep places the pair together. */
static bool edits_inside_keep_groups(void)
{
    size_t n = (size_t)snprintf(source, CAP, "\\style(k,keep-with-next:1)\n\\paginate(text){");
    size_t leader = 0;
    size_t follower = 0;
    for (size_t i = 0; i < 160; ++i)
    {
        if (i == 80)
        {
            leader = n + strlen("\\block(k){One");
        }
        n += (size_t)snprintf(source + n, CAP - n, "\\block(k){One %zu}\n\n", i);
        if (i == 80)
        {
            follower = n + strlen("Two");
        }
        n += (size_t)snprintf(source + n, CAP - n, "Two %zu%s", i, i == 159 ? "}\n" : "\n\n");
        CHECK(n < CAP);
    }
    litryn_stage_work work = {0};
    const litryn_live_native_policy saved = session_native;
    session_native.retention_allocator = litryn_allocator_system();
    session_native.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    session_native.work = &work;
    session t;
    CHECK(session_open(&t, source, n, true, 0));
    session_native = saved;
    const size_t positions[] = {leader, leader, follower, follower};
    for (size_t i = 0; i < sizeof(positions) / sizeof(*positions); ++i)
    {
        work = (litryn_stage_work){0};
        const size_t at = positions[i];
        CHECK(session_edit(&t, at, at + i % 2, i % 2 ? "" : "x"));
        const litryn_stage_count plans = work.stage[LITRYN_STAGE_COMPOSER];
        CHECK(plans.compared && plans.compared <= 2 && plans.copied <= 5);
    }
    session_close(&t);
    return true;
}

/* Cache off is the independent cold route: nothing is retained, every time. */
static bool cache_off(void)
{
    session t;
    CHECK(session_open(&t, dependencies, sizeof(dependencies) - 1, false, 0));
    const size_t at = offset_of(t.s, "Alpha");
    CHECK(session_edit(&t, at, at, "A"));
    WORK(4, 0);
    session_close(&t);
    /* A bound too small for any result keeps nothing and changes no output. */
    CHECK(session_open(&t, dependencies, sizeof(dependencies) - 1, true, 1));
    CHECK(session_edit(&t, offset_of(t.s, "Alpha"), offset_of(t.s, "Alpha"), "A"));
    WORK(4, 0);
    session_close(&t);
    puts("PASS cache off and an exhausted retention bound compute every story");
    return true;
}

static size_t reuse_tuple(litryn_editor_session *s, const char *name, size_t *out, size_t count);

/* An edit reads the semantic lists of the paragraphs it changes alone, taking every other
 * paragraph's from the last ones: for a letter its paragraph, and for a paragraph added or taken
 * away whole its own and the one beside it, whatever the document's length. */
static bool an_edit_collects_its_paragraphs(void)
{
    static const size_t lengths[2] = {40, 200};
    for (size_t d = 0; d < 2; ++d)
    {
        size_t n = (size_t)snprintf(source, CAP, "\\paginate(body){");
        for (size_t p = 0; p < lengths[d]; ++p)
        {
            n += (size_t)snprintf(source + n, CAP - n,
                                  "Paragraph %03zu of the body has enough words to wrap across "
                                  "several lines of its generated page, and then a few more.\n\n",
                                  p);
        }
        n += (size_t)snprintf(source + n, CAP - n, "End.}\n");
        session t = {0};
        t.native = session_native;
        t.native.reuse_plans = true;
        t.native.update_sections = true;
        t.native.publication_reuse = LITRYN_PUBLICATION_REUSE_ON;
        t.native.retention_allocator = litryn_allocator_system();
        t.policy = session_policy();
        t.policy.native = &t.native;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&t.memory), 8, &t.policy,
                                                      source, n, NULL, 0, NULL, &t.s) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
              t.report.phase == LITRYN_LIVE_READY);
        size_t counts[22];
        CHECK(reuse_tuple(t.s, "paragraphEdits", counts, 22) == 22 && counts[21] == lengths[d] + 1);
        const size_t letter = offset_of(t.s, "Paragraph 020") + 13;
        CHECK(session_edit(&t, letter, letter, "x"));
        CHECK(reuse_tuple(t.s, "paragraphEdits", counts, 22) == 22 && counts[21] == 1);
        static const char added[] = "One more.\n\n";
        const size_t at = offset_of(t.s, "Paragraph 030");
        CHECK(session_edit(&t, at, at, added));
        CHECK(reuse_tuple(t.s, "paragraphEdits", counts, 22) == 22 && counts[21] == 2);
        CHECK(equals_cold(t.s, &t.report));
        CHECK(session_edit(&t, at, at + sizeof(added) - 1, ""));
        CHECK(reuse_tuple(t.s, "paragraphEdits", counts, 22) == 22 && counts[21] == 1);
        CHECK(equals_cold(t.s, &t.report));
        /* A later empty paragraph moves its marker as ordinary paragraphs move their bases. */
        const size_t end = offset_of(t.s, "End.");
        CHECK(session_edit(&t, end, end, "\\blankline\n\n"));
        CHECK(session_edit(&t, letter, letter + 1, ""));
        CHECK(reuse_tuple(t.s, "paragraphEdits", counts, 22) == 22 && counts[21] == 1);
        session_close(&t);
        CHECK(!t.memory.live_count && !t.memory.metadata_error);
    }
    /* Marks before and after and their bodies: the lists made from the last ones, which the
     * verifying session compares with the lists made whole. */
    size_t n = (size_t)snprintf(source, CAP, "\\paginate(body){");
    for (size_t p = 0; p < 24; ++p)
    {
        n += (size_t)snprintf(source + n, CAP - n,
                              "Paragraph %03zu%s has enough words to wrap across several lines "
                              "of its page.\n\n",
                              p, p % 3 == 1 ? "\\footnote{A note on it.}" : "");
        if (p == 12)
        {
            n += (size_t)snprintf(source + n, CAP - n, "A paragraph of its own.\n\n");
        }
    }
    n += (size_t)snprintf(source + n, CAP - n, "End.}\n");
    session t = {0};
    t.native = session_native;
    t.native.reuse_plans = true;
    t.native.update_sections = true;
    t.native.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    t.native.retention_allocator = litryn_allocator_system();
    t.policy = session_policy();
    t.policy.native = &t.native;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&t.memory), 8, &t.policy,
                                                  source, n, NULL, 0, NULL, &t.s) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
          t.report.phase == LITRYN_LIVE_READY);

    static const struct
    {
        const char *at, *text;
        size_t read;
    } edits[] = {{"Paragraph 003 has", "x", 1},
                 {"Paragraph 007", "x", 1},
                 {"Paragraph 006 has", "One more.\n\n", 2},
                 {"Paragraph 015 has", "Two more.\n\n", 2},
                 {"of its own", "x", 1},
                 {"A note on it.", "x", 3}};

    for (size_t e = 0; e < sizeof(edits) / sizeof(*edits); ++e)
    {
        const size_t at = offset_of(t.s, edits[e].at);
        CHECK(session_edit(&t, at, at, edits[e].text));
        size_t counts[22];
        CHECK(reuse_tuple(t.s, "paragraphEdits", counts, 22) == 22);
        if (counts[13 + LITRYN_PARAGRAPH_STAGE_SEMANTICS] != 1 || counts[21] > edits[e].read)
            fprintf(stderr, "\"%s\": semantics taken %zu, %zu paragraphs read\n", edits[e].at,
                    counts[13 + LITRYN_PARAGRAPH_STAGE_SEMANTICS], counts[21]);
        CHECK(counts[13 + LITRYN_PARAGRAPH_STAGE_SEMANTICS] == 1 && counts[21] <= edits[e].read);
        CHECK(equals_cold(t.s, &t.report));
    }
    session_close(&t);
    CHECK(!t.memory.live_count && !t.memory.metadata_error);
    puts("PASS an edit makes the semantic lists of its own paragraphs, at two document lengths; "
         "beside marks and their bodies, a paragraph added takes the rest, verified");
    return true;
}

/* The snapshot units (kind 3) of a session's sections, each held so that its identity outlives
 * them, to tell later which units an edit kept. */
static bool snapshot_units_hold(litryn_editor_session *s, litryn_vector *out)
{
    litryn_live_snapshot snap;
    CHECK(litryn_editor_session_snapshot(s, &snap) == LITRYN_OK);
    CHECK(litryn_vector_init(out, litryn_allocator_system(), sizeof(litryn_section_unit *),
                             _Alignof(litryn_section_unit *)) == LITRYN_OK);
    for (size_t j = 0; j < snap.segment_count; ++j)
    {
        for (size_t k = 0; k < snap.segments[j]->count; ++k)
        {
            litryn_section_unit *u = snap.segments[j]->entries[k].unit;
            if (u && snap.segments[j]->entries[k].kind == 3)
            {
                CHECK(litryn_vector_push(out, &u, sizeof(u)) == LITRYN_OK);
                litryn_section_unit_hold(u);
            }
        }
    }
    return true;
}

static void snapshot_units_drop(litryn_vector *held)
{
    litryn_section_unit **u = held->data;
    for (size_t k = 0; k < held->length; ++k)
    {
        litryn_section_unit_drop(u[k]);
    }
    litryn_vector_destroy(held);
}

/* Whether the snapshot unit at whole offset `at` of `length` bytes is one of `before`: kept from
 * then rather than written again. */
static bool unit_kept(const litryn_live_snapshot *snap, const litryn_vector *before, size_t at,
                      size_t length)
{
    size_t from = 48;
    const litryn_section_entry *found = NULL;
    for (size_t j = 0; j < snap->segment_count && !found; ++j)
    {
        for (size_t k = 0; k < snap->segments[j]->count && !found; ++k)
        {
            const litryn_section_entry *e = &snap->segments[j]->entries[k];
            found = from == at && e->length == length ? e : NULL;
            from += e->length;
        }
    }
    litryn_section_unit *const *u = before->data;
    for (size_t k = 0; found && found->unit && k < before->length; ++k)
    {
        if (u[k] == found->unit)
        {
            return true;
        }
    }
    return false;
}

/* The units of `kind` in a whole sections output, in directory order: [start, end) pairs. */
static bool kind_units(const litryn_vector *whole, unsigned kind, litryn_vector *out)
{
    const unsigned char *b = whole->data;
    CHECK(whole->length > 48 && !memcmp(b, "LITRYNU3", 8));
    size_t directory = 0;
    for (size_t j = 0; j < 8; ++j)
    {
        directory = directory * 256 + b[40 + j];
    }
    CHECK(directory % 16 == 0 && directory <= whole->length - 48);
    CHECK(litryn_vector_init(out, litryn_allocator_system(), sizeof(size_t), _Alignof(size_t)) ==
          LITRYN_OK);
    size_t at = 48;
    for (size_t e = whole->length - directory; e < whole->length; e += 16)
    {
        size_t length = 0;
        for (size_t j = 0; j < 8; ++j)
        {
            length = length * 256 + b[e + 8 + j];
        }
        const size_t pair[2] = {at, at + length};
        CHECK(b[e + 7] != kind || litryn_vector_append(out, pair, 2) == LITRYN_OK);
        at += length;
    }
    CHECK(at == whole->length - directory);
    return true;
}

/* A paragraph inserted, then one split: the editing targets and semantic lists of every other are
 * taken, though every line after them moved (under verify, checked against the full capture). */
static bool a_paragraph_more_takes_the_others(void)
{
    for (int verify = 0; verify < 2; ++verify)
    {
        session t = {0};
        size_t n = (size_t)snprintf(source, CAP, "\\paginate(body,margin:0.75in){");
        for (size_t p = 0; p < 400; ++p)
        {
            n += (size_t)snprintf(source + n, CAP - n,
                                  "Paragraph %zu has a \\strong{few} words.\n\n", p);
        }
        n += (size_t)snprintf(source + n, CAP - n, "Last of it.}\n");
        t.native = session_native;
        t.native.reuse_plans = true;
        t.native.update_sections = true;
        t.native.publication_reuse =
            verify ? LITRYN_PUBLICATION_REUSE_VERIFY : LITRYN_PUBLICATION_REUSE_ON;
        t.native.retention_allocator = litryn_allocator_system();
        t.policy = session_policy();
        t.policy.native = &t.native;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&t.memory), 8, &t.policy,
                                                      source, n, NULL, 0, NULL, &t.s) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
              t.report.phase == LITRYN_LIVE_READY);
        const size_t at = offset_of(t.s, "Paragraph 200 ");
        CHECK(session_edit(&t, at, at, "A paragraph \\emph{inserted}.\n\n"));
        const size_t split = offset_of(t.s, "Paragraph 300 has") + 13;
        CHECK(session_edit(&t, split, split, "\n\n"));
        size_t edits[20] = {0};
        CHECK(reuse_tuple(t.s, "paragraphEdits", edits, 20) == 20 &&
              edits[13 + LITRYN_PARAGRAPH_STAGE_TARGETS] == 1 &&
              edits[13 + LITRYN_PARAGRAPH_STAGE_SEMANTICS] == 1);
        CHECK(equals_cold(t.s, &t.report));
        session_close(&t);
    }
    puts("PASS a paragraph inserted and one split take every other's targets and semantic lists");
    return true;
}

/* Of the snapshot units (kind 3) of the last publication starting with `head` and then a byte of
 * `next` (any, when NULL): how many there are, and how many were written rather than kept from
 * `before` (snapshot_units_hold). */
static bool written_units(litryn_editor_session *s, const litryn_vector *before, const char *head,
                          const char *next, size_t *count, size_t *written)
{
    litryn_live_snapshot snap;
    litryn_vector now = {0};
    litryn_vector units = {0};
    CHECK(litryn_editor_session_snapshot(s, &snap) == LITRYN_OK && snapshot_whole(&snap, &now) &&
          kind_units(&now, 3, &units));
    const size_t *u = units.data;
    const size_t n = strlen(head);
    *count = *written = 0;
    for (size_t k = 0; k < units.length / 2; ++k)
    {
        const unsigned char *bytes = (const unsigned char *)now.data + u[2 * k];
        const size_t length = u[2 * k + 1] - u[2 * k];
        if (length <= n || memcmp(bytes, head, n) || (next && !strchr(next, bytes[n])))
        {
            continue;
        }
        ++*count;
        *written += !unit_kept(&snap, before, u[2 * k], length);
    }
    litryn_vector_destroy(&units);
    litryn_vector_destroy(&now);
    return true;
}

/* A letter writes the snapshot's unit of edit targets that holds its own paragraph's: every other
 * unit is taken unread. An insertion replaces one row with two. Under verify the output equals
 * a cold one. With each allocation of a letter failing
 * in turn, a write that could not keep what it wrote leaves the next one to write it, equal to
 * cold. */
static bool a_letter_writes_its_own_targets(void)
{
    for (int verify = 0; verify < 2; ++verify)
    {
        session t = {0};
        size_t n = (size_t)snprintf(source, CAP, "\\paginate(body,margin:0.75in){");
        for (size_t p = 0; p < 400; ++p)
        {
            n += (size_t)snprintf(source + n, CAP - n, "Paragraph %zu has a few words.\n\n", p);
        }
        n += (size_t)snprintf(source + n, CAP - n, "Last of it.}\n");
        litryn_stage_work work = {0};
        t.native = session_native;
        t.native.work = &work;
        t.native.reuse_plans = true;
        t.native.update_sections = true;
        t.native.publication_reuse =
            verify ? LITRYN_PUBLICATION_REUSE_VERIFY : LITRYN_PUBLICATION_REUSE_ON;
        t.native.retention_allocator = litryn_allocator_system();
        t.policy = session_policy();
        t.policy.native = &t.native;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&t.memory), 8, &t.policy,
                                                      source, n, NULL, 0, NULL, &t.s) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
              t.report.phase == LITRYN_LIVE_READY);
        const size_t letter = offset_of(t.s, "Paragraph 200 ") + 10;
        const size_t inserted = offset_of(t.s, "Paragraph 300 ");

        const struct
        {
            size_t at;
            const char *text;
        } edits[] = {{letter, "x"}, {letter, "y"}, {inserted + 2, "A paragraph inserted.\n\n"}};

        for (size_t e = 0; e < sizeof(edits) / sizeof(*edits); ++e)
        {
            litryn_vector before = {0};
            CHECK(snapshot_units_hold(t.s, &before));
            work = (litryn_stage_work){0};
            CHECK(session_edit(&t, edits[e].at, edits[e].at, edits[e].text));
            size_t targets = 0;
            size_t written = 0;
            CHECK(written_units(t.s, &before, "[", "0123456789", &targets, &written));
            /* 401 paragraphs and one empty row. A new row and its tuple cost two.
             * Every other unit keeps its identity. */
            CHECK(before.length == 402 && targets == before.length + (e == 2) &&
                  written == 1u + (e == 2));
            const litryn_stage_count html = work.stage[LITRYN_STAGE_HTML];
            /* The independent cold pass writes all rows and one fewer tuples. */
            const size_t cold = verify ? 2 * targets - 1 : 0;
            CHECK(!html.compared && html.made == 2 * written + cold &&
                  html.copied < LITRYN_BLOCK_CAPACITY);
            snapshot_units_drop(&before);
        }
        session_close(&t);
        CHECK(!t.memory.live_count && !t.memory.metadata_error);
    }
    /* Each allocation of a letter fails in turn: a failed edit leaves the session as it was, and
     * one committed despite a failure (a write that could not keep what it wrote) published what
     * a cold build does, and so does the next letter. */
    session t = {0};
    size_t n = (size_t)snprintf(source, CAP, "\\paginate(body,margin:0.75in){");
    for (size_t p = 0; p < 60; ++p)
    {
        n += (size_t)snprintf(source + n, CAP - n, "Paragraph %zu has a few words.\n\n", p);
    }
    n += (size_t)snprintf(source + n, CAP - n, "Last of it.}\n");
    t.native = session_native;
    t.native.reuse_plans = true;
    t.native.update_sections = true;
    t.native.publication_reuse = LITRYN_PUBLICATION_REUSE_ON;
    t.native.retention_allocator = litryn_allocator_system();
    t.policy = session_policy();
    t.policy.native = &t.native;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&t.memory), 8, &t.policy,
                                                  source, n, NULL, 0, NULL, &t.s) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
          t.report.phase == LITRYN_LIVE_READY);
    size_t sites = 0;
    size_t committed = 0;
    for (;; ++sites)
    {
        const size_t typed = offset_of(t.s, "Paragraph 30 ") + 10;
        const litryn_editor_source_change change = {typed, typed, "z", 1};
        litryn_editor_command command = {.sequence = ++t.sequence,
                                         .revision = t.report.revision,
                                         .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                         .changes = &change,
                                         .count = 1};
        litryn_editor_receipt receipt;
        t.memory.fail_on_attempt = t.memory.attempts + 1 + sites;
        const size_t started = t.memory.attempts;
        const litryn_result r = litryn_editor_session_execute(t.s, &command, &receipt);
        const bool reached = t.memory.attempts >= started + 1 + sites;
        t.memory.fail_on_attempt = 0;
        CHECK(!t.memory.metadata_error);
        if (r == LITRYN_OK && receipt.status == LITRYN_OK && receipt.update.committed)
        {
            ++committed;
            CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
                  t.report.phase == LITRYN_LIVE_READY);
            CHECK(equals_cold(t.s, &t.report));
            CHECK(session_edit(&t, typed, typed + 1, ""));
        }
        if (!reached)
        {
            break;
        }
        CHECK(sites < 400000);
    }
    session_close(&t);
    CHECK(!t.memory.live_count && !t.memory.metadata_error);
    printf("PASS a letter writes only its own unit of edit targets; %zu allocation failures of a "
           "letter, %zu committed, cold-equal\n",
           sites, committed);
    return true;
}

/* Pending pages (PUBLISHING "Pending pages"): a publication made exact up to a page paints those
 * pages as the whole one does and leaves every later page with the paint it last had, marked
 * pending, and made whole again it equals a cold open. The stopping session verifies every reused
 * page and unit, and each stopped capture against a whole cold one. */
static bool pending_pages_keep_their_paint(void)
{
    session t[2] = {0};
    size_t n = (size_t)snprintf(source, CAP, "\\paginate(body,margin:0.75in){");
    for (size_t p = 0; p < 120; ++p)
    {
        n += (size_t)snprintf(source + n, CAP - n,
                              "Paragraph %zu of the body has enough words to wrap across several "
                              "lines of its generated page, and then a few more words.\n\n",
                              p);
    }
    n += (size_t)snprintf(source + n, CAP - n, "Last of it.}\n");
    for (size_t i = 0; i < 2; ++i)
    {
        t[i].native = session_native;
        t[i].native.reuse_plans = true;
        t[i].native.update_sections = true;
        /* The always-whole session is the reference; the stopping one verifies. */
        t[i].native.publication_reuse =
            i ? LITRYN_PUBLICATION_REUSE_VERIFY : LITRYN_PUBLICATION_REUSE_ON;
        t[i].native.retention_allocator = litryn_allocator_system();
        t[i].policy = session_policy();
        t[i].policy.native = &t[i].native;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&t[i].memory), 8,
                                                      &t[i].policy, source, n, NULL, 0, NULL,
                                                      &t[i].s) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(t[i].s, &t[i].report) == LITRYN_OK &&
              t[i].report.phase == LITRYN_LIVE_READY);
    }
    litryn_vector last = {0};
    litryn_live_snapshot snap;
    CHECK(litryn_editor_session_snapshot(t[1].s, &snap) == LITRYN_OK &&
          snapshot_whole(&snap, &last));
    size_t pages = 0;
    for (char tag[48]; snprintf(tag, sizeof(tag), "<section data-page=\"%zu\"", pages),
                       whole_find(&last, last.data, tag);
         ++pages)
    {
    }
    CHECK(pages >= 5);
    const size_t exact = 2;
    /* Each edit changes the first page's length and the ranges on every later page.
     * With no placement to keep beyond the view, those pages remain pending, even
     * when a shortening edit restores the text of an earlier capture. */
    for (size_t e = 0; e < 5; ++e)
    {
        const bool whole_again = e == 4;
        some_pages(&t[1].native.demand, e < 4 ? exact : 0);
        litryn_vector whole[2] = {0};
        for (size_t i = 0; i < 2; ++i)
        {
            const size_t at = offset_of(t[i].s, "Paragraph 1 ");
            static const char added[] =
                "Added words that make the paragraph longer by more than two whole lines of "
                "its page, so that every later line moves down and each later page changes. ";
            const litryn_editor_source_change change =
                e % 2 ? (litryn_editor_source_change){at - strlen(added), at, "", 0}
                      : (litryn_editor_source_change){at, at, added, strlen(added)};
            litryn_editor_command command = {.sequence = ++t[i].sequence,
                                             .revision = t[i].report.revision,
                                             .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                             .changes = &change,
                                             .count = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(t[i].s, &command, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(t[i].s, &t[i].report) == LITRYN_OK &&
                  t[i].report.phase == LITRYN_LIVE_READY && t[i].report.status == LITRYN_OK);
            CHECK(litryn_editor_session_snapshot(t[i].s, &snap) == LITRYN_OK &&
                  snapshot_whole(&snap, &whole[i]));
        }
        unsigned char states[64];
        CHECK(pages <= sizeof(states) && page_states(&whole[1], pages, states));
        size_t stale = 0; /* Pending pages whose last paint is not the whole one's. */
        for (size_t p = 0; p < pages; ++p)
        {
            const unsigned char *a, *b, *was;
            size_t an, bn, wasn;
            CHECK(page_paint(&whole[0], p, &a, &an) && page_paint(&whole[1], p, &b, &bn) &&
                  page_paint(&last, p, &was, &wasn));
            CHECK(states[p] == (p < exact || whole_again));
            if (p < exact || whole_again)
            {
                CHECK(an == bn && !memcmp(a, b, an));
            }
            else
            {
                CHECK(bn == wasn && !memcmp(b, was, bn));
                stale += an != bn || memcmp(a, b, an);
            }
        }
        CHECK(e || stale);
        /* Made whole again: its facts equal a cold open's (its work counters are its own). */
        CHECK(e < 4 || equals_cold(t[1].s, &t[1].report));
        litryn_vector_destroy(&last);
        last = whole[1];
        litryn_vector_destroy(&whole[0]);
    }
    litryn_vector_destroy(&last);
    session_close(&t[0]);
    session_close(&t[1]);
    puts("PASS pending pages keep their last paint; exact pages and the completed whole equal");
    return true;
}

/* A pending page's exact lines (its decorations') are not the lines of the paint it keeps: here
 * trust shortens its folio, so the running head is the page's first line where the kept paint
 * has the folio's second. Completed with no edit, no line's text is copied from that paint. */
static bool pending_pages_copy_no_line(void)
{
    static const char text[] =
        "\\command(folio){ return doc.page_number() }\n"
        "\\style(furniture, font-size: 12pt, composer: line)\n"
        "\\artwork(editorial){\n"
        " \\frame(folio, x: 1in, y: 8.5in, width: 3in, height: 0.5in, text-style: furniture){Page "
        "\\folio}\n"
        " \\frame(header, x: 1in, y: 0.5in, width: 5in, height: 0.5in, text-style: "
        "furniture){Running head}\n"
        "}\n"
        "\\page(opening, width: 8in, height: 10in, decorations: [editorial]){\n"
        "  \\frame(text, x: 1in, y: 2in, width: 6in, height: 4in)\n"
        "}\n"
        "\\page(continuation, width: 8in, height: 10in, decorations: [editorial])\n"
        "\\story(article, through: [text]){The article's text.}\n";
    session t[2] = {0};
    for (size_t i = 0; i < 2; ++i)
    {
        t[i].native = session_native;
        t[i].native.reuse_plans = true;
        t[i].native.update_sections = true;
        /* Glyph runs, as the editor paints, whose lines' text is copied where they moved. */
        t[i].native.glyph_runs = true;
        /* The always-whole session is the reference; the stopping one verifies every copy. */
        t[i].native.publication_reuse =
            i ? LITRYN_PUBLICATION_REUSE_VERIFY : LITRYN_PUBLICATION_REUSE_ON;
        t[i].native.retention_allocator = litryn_allocator_system();
        t[i].policy = session_policy();
        t[i].policy.native = &t[i].native;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&t[i].memory), 8,
                                                      &t[i].policy, text, strlen(text), NULL, 0,
                                                      NULL, &t[i].s) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(t[i].s, &t[i].report) == LITRYN_OK &&
              t[i].report.phase == LITRYN_LIVE_READY);
    }
    some_pages(&t[1].native.demand, 1);
    for (size_t i = 0; i < 2; ++i)
    {
        litryn_editor_command trust = {.sequence = ++t[i].sequence,
                                       .revision = t[i].report.revision,
                                       .kind = LITRYN_EDITOR_TRUST};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(t[i].s, &trust, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(t[i].s, &t[i].report) == LITRYN_OK &&
              t[i].report.phase == LITRYN_LIVE_READY && t[i].report.status == LITRYN_OK);
    }
    litryn_live_snapshot snap;
    litryn_vector whole[2] = {0};
    unsigned char states[2];
    CHECK(litryn_editor_session_snapshot(t[1].s, &snap) == LITRYN_OK &&
          snapshot_whole(&snap, &whole[1]) && page_states(&whole[1], 2, states) && states[0] &&
          !states[1]);
    litryn_vector_destroy(&whole[1]);
    t[1].native.demand.some = false;
    CHECK(litryn_editor_session_prepare(t[1].s, &t[1].report) == LITRYN_OK &&
          t[1].report.phase == LITRYN_LIVE_READY && t[1].report.status == LITRYN_OK);
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(litryn_editor_session_snapshot(t[i].s, &snap) == LITRYN_OK &&
              snapshot_whole(&snap, &whole[i]));
    }
    for (size_t p = 0; p < 2; ++p)
    {
        const unsigned char *a, *b;
        size_t an, bn;
        CHECK(page_paint(&whole[0], p, &a, &an) && page_paint(&whole[1], p, &b, &bn) && an == bn &&
              !memcmp(a, b, an));
    }
    CHECK(page_states(&whole[1], 2, states) && states[0] && states[1]);
    trust_sessions = true;
    const bool cold = equals_cold(t[1].s, &t[1].report);
    trust_sessions = false;
    CHECK(cold);
    litryn_vector_destroy(&whole[0]);
    litryn_vector_destroy(&whole[1]);
    session_close(&t[0]);
    session_close(&t[1]);
    puts("PASS a pending page's exact lines, trusted then completed, copy no line of its kept "
         "paint");
    return true;
}

/* Whether every picture each pending page's paint places (a <use> of its symbol) is defined in a
 * whole sections output; `placed` counts the placements. */
static bool pending_pictures_defined(const litryn_vector *whole, size_t pages, size_t exact,
                                     size_t *placed)
{
    static const char use[] = " href=\"#litryn-image-";
    for (size_t p = exact; p < pages; ++p)
    {
        char tag[48];
        snprintf(tag, sizeof(tag), "<section data-page=\"%zu\"", p);
        const char *at = whole_find(whole, whole->data, tag);
        CHECK(at);
        const char *end = whole_find(whole, at, "</section>");
        CHECK(end);
        while ((at = whole_find(whole, at, use)) && at < end)
        {
            at += strlen(use) - strlen("litryn-image-");
            char symbol[128] = "<symbol id=\"";
            CHECK((size_t)(end - at) > 77 && at[77] == '"');
            memcpy(symbol + strlen(symbol), at, 77);
            CHECK(whole_find(whole, whole->data, symbol));
            ++*placed;
        }
    }
    return true;
}

/* A pending page never paints less than it last did: a picture its kept paint places stays
 * defined though no exact page places it any longer and its own line is pending, over several
 * pending publications, until the publication is whole again (PUBLISHING "Pending pages"). */
static bool pending_pages_keep_their_pictures(void)
{
    static unsigned char star[65536];
    size_t star_length = 0;
    CHECK(read_file("examples/resources/star.png", star, sizeof(star), &star_length));
    static const char picture[] = "\\image(\"images/star.png\", width: 4mm)";
    size_t n = (size_t)snprintf(source, CAP, "\\paginate(body,margin:0.75in){");
    for (size_t p = 0; p < 120; ++p)
    {
        n += (size_t)snprintf(source + n, CAP - n,
                              "Paragraph %zu of the body %s has enough words to wrap across "
                              "several lines of its generated page, and then a few more words.\n\n",
                              p, p == 0 || p == 100 ? picture : "");
    }
    n += (size_t)snprintf(source + n, CAP - n, "Last of it.}\n");
    session t = {0};
    t.native = session_native;
    t.native.reuse_plans = true;
    t.native.update_sections = true;
    t.native.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    t.native.retention_allocator = litryn_allocator_system();
    t.policy = session_policy();
    t.policy.native = &t.native;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&t.memory), 8, &t.policy,
                                                  source, n, NULL, 0, NULL, &t.s) == LITRYN_OK);
    CHECK(litryn_editor_session_library_supply(t.s, "images/star.png", star, star_length) ==
          LITRYN_OK);
    CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
          t.report.phase == LITRYN_LIVE_READY && t.report.status == LITRYN_OK);
    litryn_vector whole = {0};
    litryn_live_snapshot snap;
    CHECK(litryn_editor_session_snapshot(t.s, &snap) == LITRYN_OK && snapshot_whole(&snap, &whole));
    size_t pages = 0;
    for (char tag[48]; snprintf(tag, sizeof(tag), "<section data-page=\"%zu\"", pages),
                       whole_find(&whole, whole.data, tag);
         ++pages)
    {
    }
    const size_t exact = 2;
    size_t placed = 0;
    CHECK(pages >= 5 && pending_pictures_defined(&whole, pages, exact, &placed) && placed == 1);
    litryn_vector_destroy(&whole);
    /* Words added on the first page move every later line, leaving the later pages pending; then
     * the first page's picture goes and more words come: every later page stays pending on the
     * paint that places the second picture, whose line is pending too. */
    for (size_t e = 0; e < 4; ++e)
    {
        some_pages(&t.native.demand, e < 3 ? exact : 0);
        const size_t at = offset_of(t.s, e == 1   ? picture
                                         : e == 2 ? "Paragraph 2 "
                                                  : "Paragraph 1 ");
        static const char added[] = "Added words that make the paragraph longer by more than two "
                                    "whole lines of its page, so that every later line moves. ";
        const litryn_editor_source_change change =
            e == 1 ? (litryn_editor_source_change){at, at + strlen(picture), "", 0}
                   : (litryn_editor_source_change){at, at, added, strlen(added)};
        litryn_editor_command command = {.sequence = ++t.sequence,
                                         .revision = t.report.revision,
                                         .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                         .changes = &change,
                                         .count = 1};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(t.s, &command, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
              t.report.phase == LITRYN_LIVE_READY && t.report.status == LITRYN_OK);
        CHECK(litryn_editor_session_snapshot(t.s, &snap) == LITRYN_OK &&
              snapshot_whole(&snap, &whole));
        unsigned char states[64];
        CHECK(pages <= sizeof(states) && page_states(&whole, pages, states));
        for (size_t p = 0; p < pages; ++p)
        {
            CHECK(states[p] == (p < exact || e == 3));
        }
        placed = 0;
        CHECK(pending_pictures_defined(&whole, pages, e < 3 ? exact : pages, &placed));
        CHECK(placed == (e < 3));
        litryn_vector_destroy(&whole);
    }
    cold_files[0] = (cold_file){"images/star.png", star, star_length};
    cold_file_count = 1;
    CHECK(equals_cold(t.s, &t.report));
    cold_file_count = 0;
    session_close(&t);
    puts("PASS a pending page's pictures stay defined while it keeps the paint placing them");
    return true;
}

/* A retained story grants nothing by itself: its edit target is derived from the current source. */
static bool retained_story_edits(void)
{
    session t;
    CHECK(session_open(&t, dependencies, sizeof(dependencies) - 1, true, 0));
    /* Moves d's bytes, so all its retained offsets are stale by exactly this much. */
    const size_t at = offset_of(t.s, "Alpha");
    CHECK(session_edit(&t, at, at, "Moved "));
    WORK(1, 3);
    const size_t from = offset_of(t.s, "Delta");
    litryn_editor_command command = {.revision = t.report.revision, .from = from, .to = from + 5};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_reveal(t.s, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.has_selection);
    command.sequence = ++t.sequence;
    command.kind = LITRYN_EDITOR_SET_FORMAT;
    command.wrapper = LITRYN_AUTHORED_WRAPPER_STRONG;
    command.wrapper_state = LITRYN_AUTHORED_EDIT_WRAPPER_ON;
    CHECK(litryn_editor_session_execute(t.s, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    CHECK(bytes_contain(t.s, "\\strong{Delta} words."));
    CHECK(bytes_contain(t.s, "Moved Alpha words."));
    CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
          t.report.phase == LITRYN_LIVE_READY);
    WORK(1, 3);
    CHECK(equals_cold(t.s, &t.report));
    /* The target of the previous publication is refused, retained or not. */
    command.sequence = ++t.sequence;
    command.revision = t.report.revision - 1;
    CHECK(litryn_editor_session_execute(t.s, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_ERROR_REVISION_MISMATCH);
    /* Undo restores exact bytes, and a publication equal to cold. */
    litryn_editor_command undo = {
        .sequence = ++t.sequence, .revision = t.report.revision, .kind = LITRYN_EDITOR_UNDO};
    CHECK(litryn_editor_session_execute(t.s, &undo, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && bytes_contain(t.s, "{Delta words.}"));
    CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
          t.report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(t.s, &t.report));
    session_close(&t);
    CHECK(!t.memory.live_count && !t.memory.metadata_error);
    puts("PASS a retained story's edit authority comes from the current source; stale refused");
    return true;
}

/* A session over the `n` bytes of `source` that makes what it takes again and compares. */
static bool verifying_open(session *t, size_t n)
{
    *t = (session){0};
    t->native = session_native;
    t->native.reuse_plans = true;
    t->native.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    t->native.retention_allocator = litryn_allocator_system();
    t->policy = session_policy();
    t->policy.native = &t->native;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&t->memory), 8, &t->policy,
                                                  source, n, NULL, 0, NULL, &t->s) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(t->s, &t->report) == LITRYN_OK &&
          t->report.phase == LITRYN_LIVE_READY && t->report.status == LITRYN_OK);
    return true;
}

/* A verifying session over a text of `paragraphs` plain paragraphs and, among them, a heading, a
 * note, a styled block and a page written in a paragraph. */
static bool text_chunks_open(session *t, size_t paragraphs)
{
    size_t n = (size_t)snprintf(source, CAP,
                                "\\style(b,leading:15pt)\n\\paginate(s,margin:0.75in){"
                                "\\heading{A heading}\n\n");
    for (size_t p = 0; p < paragraphs; ++p)
    {
        n += (size_t)snprintf(source + n, CAP - n, "Paragraph %03zu has a few words.\n\n", p);
        if (p == 2)
            n += (size_t)snprintf(source + n, CAP - n, "A note\\footnote{Its body.} here.\n\n");
        if (p == 4)
            n += (size_t)snprintf(source + n, CAP - n, "\\block(b){Styled words.}\n\n");
        if (p == 6)
            n += (size_t)snprintf(source + n, CAP - n,
                                  "Text \\page(p,width:2in,height:2in) inline.\n\n");
    }
    n += (size_t)snprintf(source + n, CAP - n, "End.}\n");
    return verifying_open(t, n);
}

#define MADE(count) \
    do \
    { \
        if (t.report.text_items_made != (count)) \
            fprintf(stderr, "text items made: %zu, not %d\n", t.report.text_items_made, count); \
        CHECK(t.report.text_items_made == (count)); \
    } while (0)

/* A publication may leave pages pending while its graph is current.
 * Completing it does not edit the text. An edit and Undo each make their
 * one changed text item, and neither rereads all declarations. */
static bool graph_across_completion(void)
{
    size_t n = (size_t)snprintf(source, CAP, "\\paginate(body,margin:0.75in){");
    for (size_t p = 0; p < 120; ++p)
    {
        n += (size_t)snprintf(source + n, CAP - n,
                              "Paragraph %zu has enough words to wrap across lines of its page. "
                              "Every following paragraph adds another two or three lines.\n\n",
                              p);
    }
    n += (size_t)snprintf(source + n, CAP - n, "End.}\n");
    session t = {0};
    t.native = session_native;
    t.native.reuse_plans = true;
    t.native.update_sections = true;
    t.native.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    t.native.retention_allocator = litryn_allocator_system();
    litryn_stage_work work = {0};
    t.native.work = &work;
    t.policy = session_policy();
    t.policy.native = &t.native;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&t.memory), 8, &t.policy,
                                                  source, n, NULL, 0, NULL, &t.s) == LITRYN_OK);
    CHECK(session_draw(&t));
    const size_t at = offset_of(t.s, "Paragraph 1 ");
    some_pages(&t.native.demand, 1);
    work = (litryn_stage_work){0};
    CHECK(session_write(&t, at, at,
                        "A phrase long enough to make another line on this page. "
                        "More text to push the later paragraphs along. ",
                        false));
    CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
          t.report.phase == LITRYN_LIVE_READY && t.report.status == LITRYN_OK);
    litryn_live_snapshot snap;
    litryn_vector whole = {0};
    CHECK(litryn_editor_session_snapshot(t.s, &snap) == LITRYN_OK && snapshot_whole(&snap, &whole));
    unsigned char states[64];
    const size_t pages = sections_pages(&whole);
    CHECK(pages >= 3 && pages <= sizeof(states) && page_states(&whole, pages, states) &&
          states[0] && !states[1]);
    litryn_vector_destroy(&whole);
    CHECK(work.graph_text_made == 1 && work.stage[LITRYN_STAGE_GRAPH].made == 1);
    const litryn_u64 revision = t.report.revision;
    t.native.demand.some = false;
    CHECK(session_draw(&t) && t.report.revision == revision);
    const size_t other = offset_of(t.s, "Paragraph 20 ") + 10;
    work = (litryn_stage_work){0};
    CHECK(session_edit(&t, other, other, "X") && bytes_contain(t.s, "Paragraph X20 "));
    CHECK(work.graph_text_made == 1 && work.stage[LITRYN_STAGE_GRAPH].made == 1);
    work = (litryn_stage_work){0};
    const litryn_editor_command undo = {
        .sequence = ++t.sequence, .revision = t.report.revision, .kind = LITRYN_EDITOR_UNDO};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(t.s, &undo, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && bytes_contain(t.s, "Paragraph 20 "));
    CHECK(session_draw(&t));
    CHECK(work.graph_text_made == 1 && work.stage[LITRYN_STAGE_GRAPH].made == 1);
    session_close(&t);
    CHECK(!t.memory.live_count && !t.memory.metadata_error);
    puts("PASS graph declarations kept across a pending page, completion, an edit and Undo");
    return true;
}

/* The graph's text chunks follow the edit: a letter makes its own item's chunk again, Enter two,
 * a join one, at 40 and 400 paragraphs alike, beside a heading, a note, a style's use and a page
 * written in text, and adding or removing such a call; the verifying session makes every chunk
 * again and compares. Then every allocation of the publication after a letter fails in turn,
 * leaving no leak, and a retry is cold-equal. */
static bool graph_text_chunks_follow_edits(void)
{
    static const size_t lengths[] = {40, 400};
    for (size_t l = 0; l < 2; ++l)
    {
        session t;
        CHECK(text_chunks_open(&t, lengths[l]));
        /* Splitting two distant paragraphs in one transaction changes
         * four items. None of the intervening graph chunks changed. */
        const size_t first = offset_of(t.s, "Paragraph 001") + 9;
        const size_t last = offset_of(t.s, "Paragraph 038") + 9;
        const litryn_editor_source_change edits[] = {{first, first, "\n\n", 2},
                                                     {last, last, "\n\n", 2}};
        const litryn_editor_command split = {.sequence = ++t.sequence,
                                             .revision = t.report.revision,
                                             .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                             .changes = edits,
                                             .count = 2};
        litryn_editor_receipt accepted;
        CHECK(litryn_editor_session_execute(t.s, &split, &accepted) == LITRYN_OK &&
              accepted.status == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
              t.report.phase == LITRYN_LIVE_READY);
        CHECK(equals_cold(t.s, &t.report));
        MADE(4);
        size_t at = offset_of(t.s, "Paragraph 020") + 9;
        CHECK(session_edit(&t, at, at, "x"));
        MADE(1);
        CHECK(session_edit(&t, at, at, "\n\n"));
        MADE(2);
        CHECK(session_edit(&t, at, at + 2, ""));
        MADE(1);
        at = offset_of(t.s, "A note") + 1;
        CHECK(session_edit(&t, at, at, "y"));
        MADE(1);
        at = offset_of(t.s, "Styled") + 1;
        CHECK(session_edit(&t, at, at, "z"));
        MADE(1);
        at = offset_of(t.s, "Paragraph 010");
        CHECK(session_edit(&t, at, at, "\\heading{Another}\n\n"));
        MADE(2);
        at = offset_of(t.s, "Paragraph 030") + 9;
        static const char page[] = " \\page(q,width:2in,height:2in)";
        CHECK(session_edit(&t, at, at, page));
        MADE(1);
        CHECK(session_edit(&t, at, at + sizeof(page) - 1, ""));
        MADE(1);
        session_close(&t);
        CHECK(!t.memory.live_count && !t.memory.metadata_error);
    }
    session t;
    CHECK(text_chunks_open(&t, 12));
    const size_t at = offset_of(t.s, "Paragraph 008") + 9;
    const litryn_editor_source_change change = {at, at, "x", 1};
    litryn_editor_command command = {.sequence = ++t.sequence,
                                     .revision = t.report.revision,
                                     .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                     .changes = &change,
                                     .count = 1};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(t.s, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    size_t sites = 0;
    for (;; ++sites)
    {
        t.memory.fail_on_attempt = t.memory.attempts + 1 + sites;
        const size_t started = t.memory.attempts;
        litryn_live_report report;
        const litryn_result r = litryn_editor_session_prepare(t.s, &report);
        const bool reached = t.memory.attempts >= started + 1 + sites;
        t.memory.fail_on_attempt = 0;
        CHECK(!t.memory.metadata_error);
        if (!reached)
        {
            CHECK(r == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            break;
        }
        CHECK(sites < 400000);
    }
    CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
          t.report.phase == LITRYN_LIVE_READY && t.report.status == LITRYN_OK);
    CHECK(equals_cold(t.s, &t.report));
    session_close(&t);
    CHECK(!t.memory.live_count && !t.memory.metadata_error);
    printf("PASS the graph's text chunks follow the edit at 40 and 400 paragraphs, verified; %zu "
           "allocation failures leave no leak\n",
           sites);
    return true;
}

/* A verifying session over a numbered list of `items`, among them one with a list and a note, a
 * block round another as long, and a quote of as many paragraphs. */
static bool long_containers_open(session *t, size_t items)
{
    size_t n = (size_t)snprintf(source, CAP,
                                "\\paginate(s,margin:0.75in){\nBefore the list.\n\n"
                                "\\list(kind: numbered){");
    for (size_t i = 0; i < items; ++i)
    {
        n += (size_t)snprintf(source + n, CAP - n, "\\item{Entry %03zu has words%s.}\n", i,
                              i == 6 ? "\\footnote{Its note.}" : "");
    }
    n += (size_t)snprintf(
        source + n, CAP - n,
        "\\item{Last\n\n\\list{\\item{inner one}\\item{inner two}}}}\n\nBetween.\n\n"
        "\\block{\nOpening words.\n\n\\list{");
    for (size_t i = 0; i < items; ++i)
    {
        n += (size_t)snprintf(source + n, CAP - n, "\\item{Bullet %03zu here.}\n", i);
    }
    n += (size_t)snprintf(source + n, CAP - n,
                          "\\item{Last bullet.}\n}\n\nClosing words.}\n\n\\quote{");
    for (size_t i = 0; i < items; ++i)
    {
        n += (size_t)snprintf(source + n, CAP - n, "Quoted %03zu here.\n\n", i);
    }
    n += (size_t)snprintf(source + n, CAP - n, "Its end.}\n\nThe end.}\n");
    CHECK(n < CAP);
    return verifying_open(t, n);
}

/* An edit of that text, `removed` bytes `skip` past where `find` is replaced by `text`, and how
 * many chunks of the graph it makes: SIZE_MAX for as many as what it makes anew holds. */
typedef struct container_edit
{
    const char *find;
    size_t skip, removed;
    const char *text;
    size_t made;
} container_edit;

/* It is drawn with the next. */
#define WITH_THE_NEXT (SIZE_MAX - 1)

/* What a long list, block or quote holds are chunks of their own, so an edit in one makes what it
 * changed and, of the paragraph each stands in, the piece before what it holds and the one after,
 * at 40 and 400 items alike; an edit beside it leaves what it holds as it stands. The verifying
 * session makes every chunk again and compares, and what shows equals a session of the same bytes.
 */
static bool graph_chunks_inside_long_containers(void)
{
    static const container_edit edits[] = {
        {"Entry 020", 5, 0, "x", 3},                       /* A letter in an item, */
        {"Entryx 020", 6, 1, "}\n\\item{", 4},             /* it split, */
        {"Entryx}\n\\item{", 6, 8, " ", 3},                /* the two joined, */
        {"\\item{Entry 030", 0, 0, "\\item{New.}\n", 4},   /* an item more, */
        {"\\item{New.}\n", 0, 12, "", 2},                  /* and gone again. */
        {"\\item{Entry 000", 0, 0, "\\item{First.}\n", 4}, /* One before the first, */
        {"\\item{First.}\n", 0, 14, "", 3},                /* and gone again; */
        {"inner two}}}", 12, 0, "\n\\item{After.}", 4},    /* one after the last, */
        {"\n\\item{After.}", 0, 14, "", 3},                /* and gone again. */
        {"inner two}}}}", 13, 0, "\n\n\\block{New.}",
         WITH_THE_NEXT},                                 /* A block after the list and */
        {"inner two}}}", 12, 0, "\n\\item{After.}", 5},  /* that at once, */
        {"\n\n\\block{New.}", 0, 14, "", WITH_THE_NEXT}, /* and both gone again. */
        {"\n\\item{After.}", 0, 14, "", 3},
        {"inner two}}}}", 13, 0, "\n\nMore.", 2},         /* Words written right after it, */
        {"\n\nMore.", 0, 7, "", 0},                       /* and gone again; */
        {"\n\nBetween.", 0, 0, "x", 2},                   /* a letter in its own paragraph, */
        {"x\n\nBetween.", 0, 3, "", 2},                   /* which joins the next one's. */
        {"Between.", 0, 0, "\n\n", 3},                    /* */
        {"\\list(kind", 0, 0, "More.\n\n", 2},            /* Words written right before it, */
        {"More.\n\n", 5, 2, "", 2},                       /* in its own paragraph, */
        {"More.\\list", 0, 5, "", 2},                     /* and gone again. */
        {"inner one", 5, 1, "}\\item{", 3},               /* A list in an item is its item's. */
        {"kind: numbered", 14, 0, ", start: 7", 2},       /* The list\'s own options, */
        {", start: 7", 0, 10, "", 2},                     /* which its head has. */
        {"Its note", 3, 0, "s", 3},                       /* A note in an item. */
        {"\\list(kind", 0, 0, "Another.\n\n", 2},         /* A paragraph before the list, */
        {"Another.\n\n", 0, 10, "", 0},                   /* and gone again: */
        {"Before the list.\n\n", 0, 18, "", 0},           /* the first of the text too, */
        {"\\list(kind", 0, 0, "Before the list.\n\n", 2}, /* and written again. */
        {"Bullet 020", 6, 0, "y", 3},                     /* A letter in an item in a block, */
        {"Bullety 020", 7, 1, "}\n\\item{", 4},           /* it split; */
        {"Opening words.\n\n", 0, 16, "", 2},             /* the block's first paragraph gone, */
        {"Closing words", 7, 0, "z", 2},                  /* a letter in its last. */
        {"Quoted 020", 6, 0, "x", 3},                     /* A letter in a quote, */
        {"Quotedx 020", 7, 1, "\n\n", 5},                 /* a paragraph of it split. */
        {"\\item{Last bullet", 0, 0, "\\item{A.}\n",
         WITH_THE_NEXT},                             /* An item before its list's last */
        {"Last bullet.}", 13, 0, "\n\\item{B.}", 5}, /* and one after it at once, */
        {"\\item{A.}\n", 0, 10, "", WITH_THE_NEXT},  /* and both gone again. */
        {"\n\\item{B.}", 0, 10, "", 3},
        {"Closingz words.}", 16, 0, "\n\nMore.", 2},    /* Words written right after the block, */
        {"\n\nMore.", 0, 7, "", 0},                     /* and gone again. */
        {"\\quote{", 0, 0, "Beside it. ", 2},           /* Words in its paragraph, */
        {"Beside it", 3, 0, "x", 2},                    /* a letter in those, */
        {"Quoted 010", 6, 0, "w", 3},                   /* and one in it again; */
        {"\\quote{", 0, 0, "\\footnote{Its note.}", 2}, /* a note there too, */
        {"Quoted 011", 6, 0, "w", 3},                   /* a letter in it beside that, */
        {"\\footnote{Its note.}\\quote", 0, 20, "", 2}, /* and that gone. */
        {"Quoted 012", 6, 0, "w", 3},                   /* */
        {"\n\nThe end.", 0, 10, "", 2},                 /* The text's last paragraph gone, */
        {"Its end.}", 9, 0, "\n\nThe end.", WITH_THE_NEXT}, /* and written again after it, */
        {"Its end.}", 3, 0, "s", 4},                        /* at once with a letter in it. */
        {"\\quote{", 1, 5, "block", 2},                     /* The quote made a block, */
        {"Quoted 030", 6, 0, " \\page(p,width:2in,height:2in)", 5}, /* a page in it, */
        {"Quoted 031", 6, 0, "p", 3},                               /* a letter after that, */
        {" \\page(p,width:2in,height:2in)", 0, 30, "", 3},          /* and the page gone. */
        {"\\block{Quoted", 0, 7, "", SIZE_MAX},     /* No block: its brace is over, */
        {"Quoted 000", 0, 0, "\\block{", SIZE_MAX}, /* and again one. */
    };
    static const size_t lengths[] = {40, 400};
    for (size_t l = 0; l < 2; ++l)
    {
        session t;
        bool all = true;
        CHECK(long_containers_open(&t, lengths[l]));
        for (size_t i = 0; i < sizeof(edits) / sizeof(*edits); ++i)
        {
            const container_edit *e = &edits[i];
            const size_t at = offset_of(t.s, e->find) + e->skip;
            CHECK(session_write(&t, at, at + e->removed, e->text, false));
            if (e->made == WITH_THE_NEXT)
            {
                continue;
            }
            CHECK(session_draw(&t));
            const size_t made = t.report.text_items_made;
            if (e->made != SIZE_MAX && made != e->made)
            {
                fprintf(stderr, "`%s` at `%s` among %zu items: %zu chunks made, not %zu\n", e->text,
                        e->find, lengths[l], made, e->made);
                all = false;
            }
        }
        CHECK(all);
        /* The first block gone and a letter in the next, drawn once: that one's head and what
         * follows its body are found. Of the longer text so much is gone that what is left is
         * stored, and all made, anew. */
        const size_t letter = offset_of(t.s, "Quoted 015");
        CHECK(session_write(&t, letter, letter, "s", false) &&
              session_write(&t, offset_of(t.s, "\\block{\n"), offset_of(t.s, "\\block{Quoted"), "",
                            false) &&
              session_draw(&t) && (l || t.report.text_items_made == 3));
        session_close(&t);
        CHECK(!t.memory.live_count && !t.memory.metadata_error);
    }
    puts("PASS what a long list, block or quote holds is chunks of the graph of its own");
    return true;
}

/* A host that moves carets and hit-tests elsewhere (the worker): a matched page's editing chunk
 * passes into the next index unread (litryn_native_edit_assemble_pages). Several pages, edits in
 * the middle of one and at a page's end, each cold-equal; then every allocation of one more
 * preparation fails in turn, leaving no leak, and a retry succeeds cold-equal. */
static bool elsewhere_pages(void)
{
    static char text[64 * 1024];
    size_t n = (size_t)snprintf(text, sizeof(text), "\\paginate(s,margin:0.75in){");
    for (int p = 0; p < 60; ++p)
    {
        n += (size_t)snprintf(text + n, sizeof(text) - n,
                              "Paragraph %d has enough words to wrap across several lines of the "
                              "page, and then some more words so that it wraps again.\n\n",
                              p);
    }
    n += (size_t)snprintf(text + n, sizeof(text) - n, "End.}\n");
    session t = {0};
    t.native = session_native;
    t.native.reuse_plans = true;
    t.native.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    t.native.update_sections = true;
    t.native.publication_reuse = LITRYN_PUBLICATION_REUSE_ON;
    t.native.retention_allocator = litryn_allocator_system();
    t.policy = session_policy();
    t.policy.native = &t.native;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&t.memory), 8, &t.policy,
                                                  text, n, NULL, 0, NULL, &t.s) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
          t.report.phase == LITRYN_LIVE_READY);
    /* A letter ending each paragraph: one that ends its page is read by the next page too. */
    for (int p = 1; p < 60; ++p)
    {
        char next[32];
        (void)snprintf(next, sizeof(next), "\n\nParagraph %d ", p);
        const size_t end = offset_of(t.s, next);
        CHECK(session_edit(&t, end, end, "z"));
    }
    CHECK(session_edit(&t, offset_of(t.s, "Paragraph 30 "), offset_of(t.s, "Paragraph 30 "), "x"));
    CHECK(
        session_edit(&t, offset_of(t.s, "Paragraph 31 "), offset_of(t.s, "Paragraph 31 ") + 1, ""));
    CHECK(session_edit(&t, offset_of(t.s, "Paragraph 12 "), offset_of(t.s, "Paragraph 12 "),
                       "More words here. "));
    /* The edit prepares its publication as it executes: fail each allocation of that in turn.
     * A failed edit leaves the session as it was, and the same command applies afterwards. */
    const size_t at = offset_of(t.s, "Paragraph 45 ");
    const litryn_editor_source_change change = {at, at, "y", 1};
    const litryn_u64 revision = t.report.revision;
    size_t sites = 0;
    for (;; ++sites)
    {
        /* A new sequence each time: a sequence replays its first answer. */
        litryn_editor_command command = {.sequence = ++t.sequence,
                                         .revision = revision,
                                         .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                         .changes = &change,
                                         .count = 1};
        litryn_editor_receipt receipt;
        t.memory.fail_on_attempt = t.memory.attempts + 1 + sites;
        const size_t started = t.memory.attempts;
        const litryn_result r = litryn_editor_session_execute(t.s, &command, &receipt);
        const bool reached = t.memory.attempts >= started + 1 + sites;
        t.memory.fail_on_attempt = 0;
        CHECK(!t.memory.metadata_error);
        if (!reached)
        {
            CHECK(r == LITRYN_OK && receipt.status == LITRYN_OK);
            break;
        }
        if (r == LITRYN_OK && receipt.status == LITRYN_OK && receipt.update.committed)
        {
            break; /* Committed despite the failure (a later stage's): it stands. */
        }
        CHECK(litryn_editor_session_state(t.s).revision == revision);
        CHECK(sites < 400000);
    }
    CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
          t.report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(t.s, &t.report));
    session_close(&t);
    CHECK(!t.memory.live_count && !t.memory.metadata_error);
    printf("PASS pages passed through elsewhere: 62 edits cold-equal, %zu allocation failures "
           "leave no leak\n",
           sites);
    return true;
}

/* How the last publication took its edit (the snapshot's paragraphEdits): the count of stories
 * that took it as their paragraph's, or SIZE_MAX when the snapshot says nothing. */
static size_t paragraph_edits_taken(litryn_editor_session *s)
{
    litryn_live_snapshot snap;
    litryn_vector whole = {0};
    size_t taken = SIZE_MAX;
    if (litryn_editor_session_snapshot(s, &snap) == LITRYN_OK && snap.html &&
        snapshot_whole(&snap, &whole))
    {
        static const char key[] = "\"paragraphEdits\":[1,";
        const char *html = whole.data;
        for (size_t i = 0; i + sizeof(key) - 1 <= whole.length; ++i)
        {
            if (!memcmp(html + i, key, sizeof(key) - 1))
            {
                /* The outcome none, then taken. */
                size_t j = i + sizeof(key) - 1;
                while (j < whole.length && html[j] != ',')
                    ++j;
                taken = 0;
                for (++j; j < whole.length && html[j] >= '0' && html[j] <= '9'; ++j)
                    taken = taken * 10 + (size_t)(html[j] - '0');
                break;
            }
        }
    }
    litryn_vector_destroy(&whole);
    return taken;
}

/* Whether the last publication's semantic lists were made from the last ones. */
static size_t semantics_listed(litryn_editor_session *s)
{
    size_t counts[19] = {0};
    return reuse_tuple(s, "paragraphEdits", counts, 19) == 19
               ? counts[13 + LITRYN_PARAGRAPH_STAGE_SEMANTICS]
               : SIZE_MAX;
}

/* An opening for a text of short paragraphs: a contents with its pages, a heading it lists and a
 * page of text before them, so that their heading is set on the second page. */
static const char *contents_opening(void)
{
    static char text[4096];
    size_t n = (size_t)snprintf(text, sizeof(text), "\\contents(page-numbers: true)\n\n");
    for (int p = 0; p < 40; ++p)
    {
        n += (size_t)snprintf(text + n, sizeof(text) - n,
                              "Opening %d has words enough to wrap across a few of the lines.\n\n",
                              p);
    }
    snprintf(text + n, sizeof(text) - n, "\\heading{Part A}\n\n");
    return text;
}

/* `typed` typed at `at`, executed and not yet published; the next command follows it. */
static bool type_unpublished(session *t, size_t at, const char *typed)
{
    const litryn_editor_source_change change = {at, at, typed, strlen(typed)};
    litryn_editor_command command = {.sequence = ++t->sequence,
                                     .revision = t->report.revision,
                                     .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                     .changes = &change,
                                     .count = 1};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(t->s, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    t->report.revision = receipt.update.revision;
    return true;
}

/* The same document composed twice over one plan store keeps the identities its paragraphs
 * showed: a publication fails at its last allocation, after its composition joined the store,
 * and the next composes the unchanged document again. The edit after it is then one
 * paragraph's, as it is after a single composition: its paragraphs show the identities the
 * second composition showed. */
static bool plans_composed_twice(void)
{
    static char text[8 * 1024];
    size_t n =
        (size_t)snprintf(text, sizeof(text), "\\paginate(s,margin:0.75in){%s", contents_opening());
    for (int p = 0; p < 12; ++p)
    {
        n += (size_t)snprintf(text + n, sizeof(text) - n,
                              "Paragraph %d has enough words to wrap across several lines of the "
                              "page, and then some more words so that it wraps again.\n\n",
                              p);
    }
    n += (size_t)snprintf(text + n, sizeof(text) - n, "End.}\n");
    session t = {0};
    t.native = session_native;
    t.native.reuse_plans = true;
    t.native.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    t.native.update_sections = true;
    t.native.glyph_runs = true;
    t.native.publication_reuse = LITRYN_PUBLICATION_REUSE_ON;
    t.native.retention_allocator = litryn_allocator_system();
    t.policy = session_policy();
    t.policy.native = &t.native;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&t.memory), 8, &t.policy,
                                                  text, n, NULL, 0, NULL, &t.s) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
          t.report.phase == LITRYN_LIVE_READY);
    const size_t at = offset_of(t.s, "Paragraph 4 ") + 20;
    /* A letter typed and published, counting the publication's allocations, then taken away:
     * each a paragraph's edit. */
    CHECK(type_unpublished(&t, at, "z"));
    const size_t started = t.memory.attempts;
    CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
          t.report.phase == LITRYN_LIVE_READY && t.report.status == LITRYN_OK);
    const size_t used = t.memory.attempts - started;
    CHECK(paragraph_edits_taken(t.s) == 1);
    CHECK(session_edit(&t, at, at + 1, ""));
    CHECK(paragraph_edits_taken(t.s) == 1);
    size_t normal[3] = {0};
    CHECK(reuse_tuple(t.s, "pageReuse", normal, 3) == 3 && normal[0] == 2 && normal[1] == 1 &&
          normal[2] == 1);
    /* A successful prepare can be repeated too, for instance when only
     * an optional allocation failed. Keep the settled story's plans. */
    CHECK(session_edit(&t, at, at, "z"));
    CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
          t.report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(t.s, &t.report));
    CHECK(session_edit(&t, at, at + 1, ""));
    size_t repeated[3] = {0};
    CHECK(reuse_tuple(t.s, "pageReuse", repeated, 3) == 3 &&
          !memcmp(repeated, normal, sizeof(normal)));
    /* Typed again, its publication failing at the latest allocation that fails it. */
    bool failed = false;
    for (size_t k = used; !failed && k > 0; --k)
    {
        CHECK(type_unpublished(&t, at, "z"));
        t.memory.fail_on_attempt = t.memory.attempts + k;
        litryn_live_report report;
        const litryn_result r = litryn_editor_session_prepare(t.s, &report);
        t.memory.fail_on_attempt = 0;
        CHECK(!t.memory.metadata_error);
        failed = r != LITRYN_OK || report.phase != LITRYN_LIVE_READY || report.status != LITRYN_OK;
        if (!failed)
        {
            t.report = report;
            CHECK(session_edit(&t, at, at + 1, ""));
        }
    }
    CHECK(failed);
    /* The unchanged document composed again, exact; then the letter taken away. */
    CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
          t.report.phase == LITRYN_LIVE_READY && t.report.status == LITRYN_OK);
    CHECK(equals_cold(t.s, &t.report));
    CHECK(session_edit(&t, at, at + 1, ""));
    size_t retry[3] = {0};
    CHECK(reuse_tuple(t.s, "pageReuse", retry, 3) == 3);
    CHECK(paragraph_edits_taken(t.s) == 1 && !memcmp(retry, normal, sizeof(normal)));
    session_close(&t);
    CHECK(!t.memory.live_count && !t.memory.metadata_error);
    return true;
}

/* Several stories with page reuse: a page is taken unchanged only when every story's records on
 * it are (pages_same). A cover carries two stories' frames, a body flows over several pages; each
 * story is edited in turn, then the cover's frames swap their paint order (no story's records
 * change, the page does), each publication equal to a cold one. */
static bool several_stories_pages(void)
{
    static char text[96 * 1024];
    size_t n =
        (size_t)snprintf(text, sizeof(text),
                         "\\page(cover,width:6in,height:9in){\n"
                         "  \\frame(a-frame,x:0.75in,y:1in,width:4.5in,height:2in)\n"
                         "  \\frame(b-frame,x:0.75in,y:4in,width:4.5in,height:2in)\n"
                         "}\n"
                         "\\story(a,through:[a-frame]){Alpha words on the cover page.}\n"
                         "\\story(b,through:[b-frame]){Beta words on the cover page as well.}\n"
                         "\\paginate(body,margin:0.75in){");
    for (int p = 0; p < 50; ++p)
    {
        n += (size_t)snprintf(text + n, sizeof(text) - n,
                              "Guide paragraph %d has enough words to wrap across several lines of "
                              "its page, and then some more words so that it wraps again.\n\n",
                              p);
    }
    n += (size_t)snprintf(text + n, sizeof(text) - n, "End.}\n");
    session t = {0};
    t.native = session_native;
    t.native.reuse_plans = true;
    t.native.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    t.native.update_sections = true;
    t.native.publication_reuse = LITRYN_PUBLICATION_REUSE_ON;
    t.native.retention_allocator = litryn_allocator_system();
    t.policy = session_policy();
    t.policy.native = &t.native;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&t.memory), 8, &t.policy,
                                                  text, n, NULL, 0, NULL, &t.s) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
          t.report.phase == LITRYN_LIVE_READY);
    CHECK(session_edit(&t, offset_of(t.s, "Guide paragraph 20 "),
                       offset_of(t.s, "Guide paragraph 20 "), "x"));
    CHECK(session_edit(&t, offset_of(t.s, "Alpha words"), offset_of(t.s, "Alpha words"), "A "));
    CHECK(session_edit(&t, offset_of(t.s, "Guide paragraph 40 "),
                       offset_of(t.s, "Guide paragraph 40 "), "y"));
    CHECK(session_edit(&t, offset_of(t.s, "Beta words"), offset_of(t.s, "Beta words"), "B "));
    CHECK(session_edit(&t, offset_of(t.s, "Guide paragraph 5 "),
                       offset_of(t.s, "Guide paragraph 5 "), "z"));
    /* The cover's frames in the other paint order: the same records, another page. */
    const size_t a = offset_of(t.s, "  \\frame(a-frame");
    const size_t b = offset_of(t.s, "  \\frame(b-frame");
    const size_t b_end = offset_of(t.s, "}\n"
                                        "\\story(a,through:[a-frame])");
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(t.s, &length);
    CHECK(a < b && b < b_end && b_end <= length && b_end - a < 512);
    char replacement[512];
    memcpy(replacement, bytes + b, b_end - b);
    memcpy(replacement + (b_end - b), bytes + a, b - a);
    replacement[b_end - a] = 0;
    CHECK(session_edit(&t, a, b_end, replacement));
    CHECK(session_edit(&t, offset_of(t.s, "Guide paragraph 30 "),
                       offset_of(t.s, "Guide paragraph 30 "), "w"));
    session_close(&t);
    CHECK(!t.memory.live_count && !t.memory.metadata_error);
    puts("PASS several stories: pages taken unchanged only when every story's are, each edit and "
         "a paint-order swap cold-equal");
    return true;
}

/* No arguments: the assertions. Otherwise stories, paragraphs, edits and optionally a retention
 * bound in bytes (1 keeps nothing, the comparison control): print timings. */
/* The first page's proof SVG of the session and of a cold session of its bytes are the same: what
 * a paragraph box paints follows the current source, whatever was retained or reused. */
static bool proof_equals_cold(litryn_editor_session *s, const litryn_live_report *warm_report)
{
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
    litryn_live_policy policy = session_policy();
    litryn_editor_session *cold = NULL;
    litryn_live_report report;
    CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 7, &policy,
                                                  (const char *)bytes, length, NULL, 0, NULL,
                                                  &cold) == LITRYN_OK);
    CHECK(session_trust(cold, 1));
    const litryn_result prepared = litryn_editor_session_prepare(cold, &report);
    if (prepared != LITRYN_OK || report.status != LITRYN_OK)
        fprintf(stderr, "cold: result %d phase %d status %d document %d: %.*s\n%.*s\n", prepared,
                report.phase, report.status, report.document.outcome,
                (int)report.document.runtime.diagnostic_length, report.document.diagnostic,
                (int)length, (const char *)bytes);
    CHECK(prepared == LITRYN_OK && report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    litryn_vector warm = {0}, expected = {0};
    CHECK(litryn_editor_session_proof(s, warm_report->revision, warm_report->publication, false, 0,
                                      16 * 1024 * 1024, false, &warm) == LITRYN_OK);
    CHECK(litryn_editor_session_proof(cold, report.revision, report.publication, false, 0,
                                      16 * 1024 * 1024, false, &expected) == LITRYN_OK);
    CHECK(warm.length == expected.length && !memcmp(warm.data, expected.data, expected.length));
    litryn_vector_destroy(&warm);
    litryn_vector_destroy(&expected);
    litryn_editor_session_destroy(cold);
    return true;
}

/* An artwork's colour input (LANGUAGE §3): editing what one use gives repaints that use alone,
 * as a cold session over the same bytes, with plan reuse and without; editing the colour it
 * names does the same through the value. */
static bool artwork_paint_inputs_follow_edits(void)
{
    static const char text[] =
        "\\let(sand: (r: 200, g: 180, b: 150), rust: (c: 0%, m: 60%, y: 80%, k: 20%))\n"
        "\\artwork(tag, inputs: (tone: sand)){\n"
        "  \\rectangle(x: 0mm, y: 0mm, width: 12mm, height: 12mm, fill: tone)\n"
        "  \\line(x: 0mm, y: 16mm, to: (x: 30mm, y: 0mm), stroke: tone)\n"
        "}\n"
        "\\page(p, size: a6){\n  \\tag(x: 10mm, y: 20mm)\n  \\tag(x: 50mm, y: 20mm, tone: "
        "rust)\n}\n"
        "\\paginate(r, size: a6){Text beside the tags.}\n";
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        session t;
        CHECK(session_open(&t, text, strlen(text), reuse != 0, 0));
        litryn_vector before = {0}, after = {0};
        CHECK(litryn_editor_session_proof(t.s, t.report.revision, t.report.publication, false, 0,
                                          16 * 1024 * 1024, false, &before) == LITRYN_OK);
        const size_t at = offset_of(t.s, "tone: rust)") + 6;
        CHECK(session_edit(&t, at, at + 4, "(r: 0, g: 90, b: 160)"));
        CHECK(proof_equals_cold(t.s, &t.report));
        CHECK(litryn_editor_session_proof(t.s, t.report.revision, t.report.publication, false, 0,
                                          16 * 1024 * 1024, false, &after) == LITRYN_OK);
        CHECK(before.length != after.length || memcmp(before.data, after.data, after.length));
        const size_t value = offset_of(t.s, "200, g: 180");
        CHECK(session_edit(&t, value, value + 3, "90"));
        CHECK(proof_equals_cold(t.s, &t.report));
        litryn_vector_destroy(&before);
        litryn_vector_destroy(&after);
        session_close(&t);
        CHECK(!t.memory.live_count && !t.memory.metadata_error);
    }
    puts("PASS an artwork's colour input: a use's colour and the value it names repaint as cold, "
         "with and without reuse");
    return true;
}

/* The graph of an untrusted session over `text` (LANGUAGE §9): nothing runs, and the Lua-valued
 * call at `call` stands in as an inch for the frame's width, warning NEEDS_TRUST at itself. */
static bool session_open_untrusted_graph(const char *text, size_t call)
{
    litryn_live_policy policy = session_policy();
    litryn_editor_session *s = NULL;
    CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 7, &policy, text,
                                                  strlen(text), NULL, 0, NULL, &s) == LITRYN_OK);
    litryn_publishing_report graph = {0};
    CHECK(litryn_editor_session_publishing(s, litryn_editor_session_state(s).revision, &graph) ==
          LITRYN_OK);
    litryn_publishing_view view;
    const bool stood_in =
        graph.outcome == LITRYN_PUBLISHING_READY &&
        litryn_publishing_get(graph.result, &view) == LITRYN_OK && view.frame_count == 1 &&
        litryn_publishing_frame_at(view.order, 0)
                .definition->lengths[LITRYN_PUBLISHING_WIDTH]
                .absolute.numerator == 1 &&
        litryn_publishing_frame_at(view.order, 0)
                .definition->lengths[LITRYN_PUBLISHING_WIDTH]
                .absolute.denominator == 1 &&
        view.warning_count == 1 && view.warnings[0].kind == LITRYN_PUBLISHING_WARNING_NEEDS_TRUST &&
        view.warnings[0].origin.start == call;
    litryn_publishing_report_destroy(&graph);
    CHECK(stood_in && litryn_editor_session_state(s).lua_runs == 0);
    /* A command planned from that graph could write the stand-in into source: it waits for
     * trust, every byte unchanged; granted, it commits. */
    litryn_editor_command columns = {.sequence = 1,
                                     .revision = litryn_editor_session_state(s).revision,
                                     .kind = LITRYN_EDITOR_FRAME_PROPERTIES,
                                     .text = "f",
                                     .length = 1,
                                     .frame_columns = 2};
    litryn_editor_receipt receipt;
    size_t length = 0;
    CHECK(litryn_editor_session_execute(s, &columns, &receipt) == LITRYN_OK &&
          receipt.status != LITRYN_OK && !receipt.update.committed);
    const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
    CHECK(length == strlen(text) && !memcmp(bytes, text, length));
    CHECK(session_trust_now(s, 2));
    columns.sequence = 3;
    CHECK(litryn_editor_session_execute(s, &columns, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    litryn_editor_session_destroy(s);
    return true;
}

/* How many Lua-valued calls a question of the current revision's graph runs. */
static bool graph_runs(session *t, litryn_u64 *runs)
{
    const litryn_live_state asked = litryn_editor_session_state(t->s);
    litryn_publishing_report graph = {0};
    CHECK(litryn_editor_session_publishing(t->s, asked.revision, &graph) == LITRYN_OK &&
          graph.outcome == LITRYN_PUBLISHING_READY);
    litryn_publishing_report_destroy(&graph);
    *runs = litryn_editor_session_state(t->s).lua_runs - asked.lua_runs;
    return true;
}

/* Lua-valued calls in options (LANGUAGE §9): a frame's width from a Lua command that a root
 * helper serves prints as the length written out; untrusted, nothing runs and the call stands in as
 * an inch, warning NEEDS_TRUST at itself (4010); and each edit (the value an argument names, the
 * command's body, the helper, a new call) composes as a cold session over the same bytes, with plan
 * reuse and without. */
static bool lua_valued_options_follow_edits(void)
{
#define LUA_COLUMNS(width) \
    "\\lua{ function share(count, gap) return (120 - (count - 1) * gap) / count end }\n" \
    "\\command(column-width, inputs: (count: 2), subject: count, returns: length){\n" \
    "  share(count, 5) * mm\n}\n" \
    "\\let(cols: 2)\n" \
    "\\story(s, through: [f]){A column of text whose measure Lua computes from the count.}\n" \
    "\\page(p, size: a6){\\frame(f, x: 10mm, y: 10mm, width: " width ", height: 40mm)}\n"
    static const char text[] = LUA_COLUMNS("\\column-width(cols)");
    static const char literal[] = LUA_COLUMNS("57.5mm");
#undef LUA_COLUMNS
    session t;
    CHECK(
        session_open_untrusted_graph(text, (size_t)(strstr(text, "\\column-width(cols)") - text)));
    trust_sessions = true;
    for (unsigned run = 0; run < 4; ++run)
    {
        const unsigned reuse = run & 1;
        results_uncached = run >= 2;
        litryn_vector computed = {0}, written = {0}, held = {0};
        CHECK(session_open(&t, literal, strlen(literal), reuse != 0, 0));
        CHECK(litryn_editor_session_proof(t.s, t.report.revision, t.report.publication, false, 0,
                                          16 * 1024 * 1024, false, &held) == LITRYN_OK);
        /* The proof is in the session's memory: kept past it in the system's. */
        CHECK(litryn_vector_init(&written, litryn_allocator_system(), 1, 1) == LITRYN_OK &&
              litryn_vector_append(&written, held.data, held.length) == LITRYN_OK);
        litryn_vector_destroy(&held);
        session_close(&t);
        /* Opened untrusted, the page composes with the call stood in and outputs nothing; granted,
         * it is the page written out, nothing kept from the stand-in. */
        trust_sessions = false;
        CHECK(session_open(&t, text, strlen(text), reuse != 0, 0));
        CHECK(litryn_editor_session_proof(t.s, t.report.revision, t.report.publication, false, 0,
                                          16 * 1024 * 1024, false, &held) != LITRYN_OK &&
              !held.length);
        trust_sessions = true;
        CHECK(session_trust(t.s, ++t.sequence));
        CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
              t.report.phase == LITRYN_LIVE_READY);
        CHECK(litryn_editor_session_proof(t.s, t.report.revision, t.report.publication, false, 0,
                                          16 * 1024 * 1024, false, &held) == LITRYN_OK &&
              held.length == written.length && !memcmp(held.data, written.data, written.length));
        litryn_vector_destroy(&held);
        session_close(&t);
        CHECK(session_open(&t, text, strlen(text), reuse != 0, 0));
        CHECK(litryn_editor_session_proof(t.s, t.report.revision, t.report.publication, false, 0,
                                          16 * 1024 * 1024, false, &computed) == LITRYN_OK);
        CHECK(computed.length == written.length &&
              !memcmp(computed.data, written.data, written.length));
        /* A question about the current publication reads its graph without running Lua. */
        litryn_u64 runs;
        const litryn_u64 first = litryn_editor_session_state(t.s).lua_runs;
        CHECK(first >= 1 && graph_runs(&t, &runs) && runs == 0);
        /* Ask before the new pages are drawn, then ask again. With unchanged arguments
         * a session keeping results reads the value it computed during the first draw. */
        size_t at = offset_of(t.s, "A column") + 2;
        CHECK(session_write(&t, at, at, "narrow ", false) && graph_runs(&t, &runs) &&
              (runs == 0) == !results_uncached);
        CHECK(graph_runs(&t, &runs) && runs == 0);
        CHECK(session_draw(&t) && proof_equals_cold(t.s, &t.report));
        const litryn_u64 before = litryn_editor_session_state(t.s).lua_runs;
        CHECK((before == first) == !results_uncached);
        /* One new argument runs the call once across the question and draw where
         * results are kept, independently for each with reuse switched off. */
        at = offset_of(t.s, "cols: 2") + 6;
        CHECK(session_write(&t, at, at + 1, "3", false) && graph_runs(&t, &runs) && runs >= 1);
        CHECK(session_draw(&t) && proof_equals_cold(t.s, &t.report));
        const litryn_u64 again = litryn_editor_session_state(t.s).lua_runs - before;
        CHECK(results_uncached ? again > 1 : again == 1);
        litryn_vector after = {0};
        CHECK(litryn_editor_session_proof(t.s, t.report.revision, t.report.publication, false, 0,
                                          16 * 1024 * 1024, false, &after) == LITRYN_OK);
        CHECK(after.length != computed.length || memcmp(after.data, computed.data, after.length));
        /* The command's body and the helper are Lua: each edit asks for trust again. */
        at = offset_of(t.s, "count, 5)") + 7;
        CHECK(session_edit_lua(&t, at, at + 1, "4", true));
        CHECK(proof_equals_cold(t.s, &t.report));
        at = offset_of(t.s, "(120");
        CHECK(session_edit_lua(&t, at + 1, at + 4, "110", true));
        CHECK(proof_equals_cold(t.s, &t.report));
        at = offset_of(t.s, "height: 40mm");
        CHECK(session_edit(&t, at + 8, at + 12, "\\column-width(1)"));
        CHECK(proof_equals_cold(t.s, &t.report));
        /* A call taking its input's default, then that default changed: the call's arguments
         * are as before, its declaration is not, so its value is run again (a kept one would
         * be stale). The default is no Lua: trust holds. */
        at = offset_of(t.s, "\\column-width(1)");
        CHECK(session_write(&t, at, at + 16, "\\column-width", false) && graph_runs(&t, &runs));
        CHECK(session_draw(&t) && proof_equals_cold(t.s, &t.report));
        at = offset_of(t.s, "(count: 2)") + 8;
        CHECK(session_write(&t, at, at + 1, "3", false) && graph_runs(&t, &runs) && runs >= 1);
        CHECK(session_draw(&t) && proof_equals_cold(t.s, &t.report));
        litryn_vector_destroy(&computed);
        litryn_vector_destroy(&written);
        litryn_vector_destroy(&after);
        session_close(&t);
        CHECK(!t.memory.live_count && !t.memory.metadata_error);
    }
    trust_sessions = false;
    results_uncached = false;
    puts("PASS Lua-valued options: computed as written out, refused untrusted, and each edit "
         "composes as cold, with and without reuse and kept results");
    return true;
}

/* Lua's text stroke by name (LANGUAGE §9): the `\\let` line it names is read where the text is
 * realized, so editing the line, then the command's choice of name, each compose as cold, with
 * plan reuse and without; the stroked publication differs from the one before each edit. */
static bool lua_text_stroke_follows_edits(void)
{
    static const char text[] =
        "\\let(pen: (paint: (r: 0, g: 0, b: 255), width: 0.3pt), ink: (r: 200, g: 0, b: 0))\n"
        "\\command(stroked, takes: inline){ return doc.format{text_stroke = 'pen', "
        "body = doc.forward(body)} }\n"
        "\\paginate(s,margin:0.75in){Plain \\stroked{outlined} text.}\n";
    trust_sessions = true;
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        session t;
        CHECK(session_open(&t, text, strlen(text), reuse != 0, 0));
        CHECK(equals_cold(t.s, &t.report));

        static const struct
        {
            const char *from, *to;
            bool lua;
        } steps[] = {{"0.3pt", "1.5pt", false},
                     {"b: 255)", "b: 90)", false},
                     {"'pen'", "'ink'", true},
                     {"'ink'", "{paint = 'ink', width = 2 * pt}", true},
                     {"(r: 200", "(r: 20", false}};

        for (size_t k = 0; k < sizeof(steps) / sizeof(*steps); ++k)
        {
            litryn_vector before = {0}, after = {0};
            CHECK(litryn_editor_session_proof(t.s, t.report.revision, t.report.publication, false,
                                              0, 16 * 1024 * 1024, false, &before) == LITRYN_OK);
            const size_t at = offset_of(t.s, steps[k].from);
            CHECK(at != SIZE_MAX &&
                  session_edit_lua(&t, at, at + strlen(steps[k].from), steps[k].to, steps[k].lua));
            CHECK(proof_equals_cold(t.s, &t.report));
            CHECK(litryn_editor_session_proof(t.s, t.report.revision, t.report.publication, false,
                                              0, 16 * 1024 * 1024, false, &after) == LITRYN_OK);
            CHECK(after.length != before.length || memcmp(after.data, before.data, after.length));
            litryn_vector_destroy(&before);
            litryn_vector_destroy(&after);
        }
        session_close(&t);
    }
    trust_sessions = false;
    puts("PASS Lua's text stroke by name follows edits to the line it names and to its choice, "
         "as cold");
    return true;
}

/* Named lists (LANGUAGE §12 "Names"): a table's `column-widths: widths` and a frame's stroke
 * `dash: kit.dash` read the `\\let` lists they name, so editing a list, then naming another, each
 * compose as cold, with plan reuse and without, and the proof differs from the one before. */
static bool named_lists_follow_edits(void)
{
    static const char text[] =
        "\\let(widths: [16mm, 1fr], wide: [40mm, 1fr], kit: (dash: [2pt, 1pt], gap: 1pt))\n"
        "\\page(p, width: 4in, height: 4in){\\frame(x: 0.5in, y: 0.5in, width: 3in, height: 3in, "
        "stroke: (paint: black, width: 1pt, dash: kit.dash)){\\table(column-widths: widths)"
        "{\\row{a | b}\\row{c | d}}}}\n";
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        session t;
        CHECK(session_open(&t, text, strlen(text), reuse != 0, 0));
        CHECK(equals_cold(t.s, &t.report));

        static const struct
        {
            const char *from, *to;
        } steps[] = {{"[16mm", "[24mm"},
                     {"(dash: [2pt", "(dash: [5pt"},
                     {"column-widths: widths", "column-widths: wide"}};

        for (size_t k = 0; k < sizeof(steps) / sizeof(*steps); ++k)
        {
            litryn_vector before = {0}, after = {0};
            CHECK(litryn_editor_session_proof(t.s, t.report.revision, t.report.publication, false,
                                              0, 16 * 1024 * 1024, false, &before) == LITRYN_OK);
            const size_t at = offset_of(t.s, steps[k].from);
            CHECK(at != SIZE_MAX && session_edit(&t, at, at + strlen(steps[k].from), steps[k].to));
            CHECK(proof_equals_cold(t.s, &t.report));
            CHECK(litryn_editor_session_proof(t.s, t.report.revision, t.report.publication, false,
                                              0, 16 * 1024 * 1024, false, &after) == LITRYN_OK);
            CHECK(after.length != before.length || memcmp(after.data, before.data, after.length));
            litryn_vector_destroy(&before);
            litryn_vector_destroy(&after);
        }
        session_close(&t);
    }
    puts("PASS named lists in column-widths and dash follow edits to the lists and to the names, "
         "as cold");
    return true;
}

/* The `#N` of the k-th use in source order of the current revision. */
static bool use_node(session *t, size_t k, char key[24])
{
    litryn_publishing_report graph = {0};
    litryn_publishing_view view;
    CHECK(litryn_editor_session_publishing(t->s, t->report.revision, &graph) == LITRYN_OK &&
          graph.outcome == LITRYN_PUBLISHING_READY &&
          litryn_publishing_get(graph.result, &view) == LITRYN_OK);
    size_t node = SIZE_MAX;
    for (size_t p = 0, seen = 0; p < view.placement_count && node == SIZE_MAX; ++p)
    {
        node = view.placements[p].use && seen++ == k ? view.placements[p].node : SIZE_MAX;
    }
    litryn_publishing_report_destroy(&graph);
    CHECK(node != SIZE_MAX);
    snprintf(key, 24, "#%zu", node);
    return true;
}

/* One input of a use from the use inspector: a command, its receipt and, when it commits, a
 * publication held to the cold oracle. The same sequence again replays; another payload under it
 * refuses. */
static bool use_input(session *t, size_t use, const char *input, const char *expression,
                      litryn_result expected)
{
    char key[24];
    CHECK(use_node(t, use, key));
    litryn_editor_command command = {.sequence = ++t->sequence,
                                     .revision = t->report.revision,
                                     .kind = LITRYN_EDITOR_USE_INPUT,
                                     .text = expression,
                                     .length = strlen(expression)};
    command.style = key;
    command.input = input;
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(t->s, &command, &receipt) == LITRYN_OK);
    if (receipt.status != expected)
        fprintf(stderr, "use input %s = '%s': status %d\n", input, expression, receipt.status);
    CHECK(receipt.status == expected);
    litryn_editor_receipt again;
    CHECK(litryn_editor_session_execute(t->s, &command, &again) == LITRYN_OK &&
          again.status == expected && again.replayed);
    if (expected == LITRYN_OK)
    {
        litryn_editor_command changed = command;
        changed.text = "0in";
        changed.length = 3;
        CHECK(litryn_editor_session_execute(t->s, &changed, &again) != LITRYN_OK ||
              again.status != LITRYN_OK);
        CHECK(litryn_editor_session_prepare(t->s, &t->report) == LITRYN_OK &&
              t->report.phase == LITRYN_LIVE_READY && t->report.status == LITRYN_OK);
        CHECK(equals_cold(t->s, &t->report));
        CHECK(proof_equals_cold(t->s, &t->report));
    }
    return true;
}

static bool source_is(session *t, const char *expected)
{
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(t->s, &length);
    if (length != strlen(expected) || memcmp(bytes, expected, length))
        fprintf(stderr, "source:\n%.*s\nexpected:\n%s\n", (int)length, bytes, expected);
    CHECK(length == strlen(expected) && !memcmp(bytes, expected, length));
    return true;
}

/* The use inspector (LANGUAGE §3): a value replaced, given where none was (after the last
 * option, or in a list of its own), and removed (the list with its last option), each one Undo
 * step whose publication equals a cold one, with and without reuse; a value of another kind, an
 * input the artwork lacks and a required input left out refuse with source unchanged. */
static bool use_inputs_follow_the_inspector(void)
{
    static const char text[] =
        "\\let(sand: (r: 200, g: 180, b: 150), rust: (c: 0%, m: 60%, y: 80%, k: 20%))\n"
        "\\artwork(tag, inputs: (tone: sand, size: 12mm)){\n"
        "  \\rectangle(x: 0mm, y: 0mm, width: size, height: 12mm, fill: tone)\n"
        "}\n"
        "\\artwork(mark, inputs: (ink: color)){\\rectangle(x: 0mm, y: 0mm, width: 4mm, height: "
        "4mm, fill: ink)}\n"
        "\\page(p, size: a6){\n  \\tag(x: 10mm, y: 20mm)\n  \\tag(x: 50mm, y: 20mm, tone: "
        "rust)\n  \\tag\n  \\mark(x: 5mm, y: 5mm, ink: rust)\n}\n";
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        session t;
        CHECK(session_open(&t, text, strlen(text), reuse != 0, 0));
        CHECK(use_input(&t, 1, "tone", "(r: 0, g: 90, b: 160)", LITRYN_OK));
        CHECK(use_input(&t, 0, "tone", "rust", LITRYN_OK));
        CHECK(use_input(&t, 0, "size", "20mm", LITRYN_OK));
        CHECK(use_input(&t, 2, "tone", "rust", LITRYN_OK));
        CHECK(use_input(&t, 1, "tone", "", LITRYN_OK));
        CHECK(source_is(&t, "\\let(sand: (r: 200, g: 180, b: 150), rust: (c: 0%, m: 60%, y: 80%, "
                            "k: 20%))\n"
                            "\\artwork(tag, inputs: (tone: sand, size: 12mm)){\n"
                            "  \\rectangle(x: 0mm, y: 0mm, width: size, height: 12mm, fill: tone)\n"
                            "}\n"
                            "\\artwork(mark, inputs: (ink: color)){\\rectangle(x: 0mm, y: 0mm, "
                            "width: 4mm, height: 4mm, fill: ink)}\n"
                            "\\page(p, size: a6){\n  \\tag(x: 10mm, y: 20mm, tone: rust, size: "
                            "20mm)\n  \\tag(x: 50mm, y: 20mm)\n  \\tag(tone: rust)\n"
                            "  \\mark(x: 5mm, y: 5mm, ink: rust)\n}\n"));
        /* Its last option gone, its list goes too. */
        CHECK(use_input(&t, 2, "tone", "", LITRYN_OK));
        CHECK(offset_of(t.s, "  \\tag\n  \\mark") != SIZE_MAX);
        /* Unchanged: nothing to do. */
        CHECK(use_input(&t, 0, "size", "20mm", LITRYN_OK));
        const litryn_u64 revision = t.report.revision;
        CHECK(use_input(&t, 0, "tone", "2mm", LITRYN_ERROR_INVALID_ARGUMENT));
        CHECK(use_input(&t, 0, "size", "rust", LITRYN_ERROR_INVALID_ARGUMENT));
        CHECK(use_input(&t, 0, "depth", "2mm", LITRYN_ERROR_INVALID_ARGUMENT));
        CHECK(use_input(&t, 3, "ink", "", LITRYN_ERROR_INVALID_ARGUMENT));
        CHECK(use_input(&t, 3, "ink", "(r: 10", LITRYN_ERROR_INVALID_ARGUMENT));
        CHECK(litryn_editor_session_state(t.s).revision == revision);
        /* Each was one Undo step: five back to the opened bytes. */
        for (size_t i = 0; i < 6; ++i)
        {
            litryn_editor_command undo = {.sequence = ++t.sequence,
                                          .revision = litryn_editor_session_state(t.s).revision,
                                          .kind = LITRYN_EDITOR_UNDO};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(t.s, &undo, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
        }
        CHECK(source_is(&t, text));
        /* Its own size (LANGUAGE §5 "Placed pictures size alike"): one length, written over the
         * other's binding in one edit, and removed for its natural size. */
        CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK);
        CHECK(use_input(&t, 0, "width", "30mm", LITRYN_OK));
        CHECK(use_input(&t, 0, "height", "6mm", LITRYN_OK));
        CHECK(offset_of(t.s, "\\tag(x: 10mm, y: 20mm, height: 6mm)\n") != SIZE_MAX);
        CHECK(use_input(&t, 0, "height", "", LITRYN_OK));
        CHECK(source_is(&t, text));
        CHECK(use_input(&t, 3, "width", "1mm", LITRYN_OK));
        CHECK(offset_of(t.s, "\\mark(x: 5mm, y: 5mm, ink: rust, width: 1mm)") != SIZE_MAX);
        session_close(&t);
        CHECK(!t.memory.live_count && !t.memory.metadata_error);
    }
    puts("PASS the use inspector: a use's input replaced, given, removed and refused, each "
         "publication equal to cold, with and without reuse");
    return true;
}

/* A use placed on a page (LANGUAGE §3): its artwork's name and the inputs it gives, as a
 * command and its receipt; a refusal names the problem its call has. */
static bool use_place(session *t, const char *artwork, const char *page, const char *inputs,
                      size_t length, litryn_result expected, unsigned problem)
{
    litryn_editor_command command = {.sequence = ++t->sequence,
                                     .revision = t->report.revision,
                                     .kind = LITRYN_EDITOR_USE_PLACE,
                                     .text = inputs,
                                     .length = length,
                                     .style = artwork,
                                     .input = page};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(t->s, &command, &receipt) == LITRYN_OK);
    if (receipt.status != expected || receipt.refusal_problem != problem)
        fprintf(stderr, "use place %s: status %d problem %u\n", artwork, receipt.status,
                receipt.refusal_problem);
    CHECK(receipt.status == expected && receipt.refusal_problem == problem);
    if (expected == LITRYN_OK)
    {
        CHECK(litryn_editor_session_prepare(t->s, &t->report) == LITRYN_OK &&
              t->report.phase == LITRYN_LIVE_READY && t->report.status == LITRYN_OK);
        CHECK(equals_cold(t->s, &t->report));
        CHECK(proof_equals_cold(t->s, &t->report));
    }
    return true;
}

/* Placing a use from the page (LANGUAGE §3): `\name` at the end of the page's body, drawn where
 * its artwork is drawn, or with the inputs it gives, a required one among them, each one Undo
 * step equal to cold; a required input left out names its problem, and an input the artwork
 * lacks, an unknown artwork or page refuse, source unchanged. */
static bool uses_placed_from_the_page(void)
{
    static const char text[] =
        "\\artwork(tag, inputs: (tone: black)){\\rectangle(x: 2mm, y: 2mm, width: 12mm, height: "
        "12mm, fill: tone)}\n"
        "\\artwork(mark, inputs: (ink: color)){\\rectangle(width: 4mm, height: 4mm, fill: ink)}\n"
        "\\page(p, size: a6){\n  \\rectangle(width: 1in, height: 1in, fill: black)\n}\n";
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        session t;
        CHECK(session_open(&t, text, strlen(text), reuse != 0, 0));
        CHECK(use_place(&t, "tag", "p", "", 0, LITRYN_OK, 0));
        CHECK(offset_of(t.s, "fill: black)\n  \\tag\n}\n") != SIZE_MAX);
        static const char given[] = "ink\0white";
        CHECK(use_place(&t, "mark", "p", given, sizeof(given), LITRYN_OK, 0));
        CHECK(offset_of(t.s, "  \\tag\n  \\mark(ink: white)\n}\n") != SIZE_MAX);
        const litryn_u64 revision = t.report.revision;
        CHECK(use_place(&t, "mark", "p", "", 0, LITRYN_ERROR_INVALID_ARGUMENT, 3196));
        static const char lacks[] = "depth\0002mm";
        CHECK(use_place(&t, "tag", "p", lacks, sizeof(lacks), LITRYN_ERROR_INVALID_ARGUMENT, 0));
        CHECK(use_place(&t, "badge", "p", "", 0, LITRYN_ERROR_INVALID_ARGUMENT, 0));
        CHECK(use_place(&t, "tag", "q", "", 0, LITRYN_ERROR_INVALID_ARGUMENT, 0));
        CHECK(litryn_editor_session_state(t.s).revision == revision);
        for (size_t i = 0; i < 2; ++i)
        {
            litryn_editor_command undo = {.sequence = ++t.sequence,
                                          .revision = litryn_editor_session_state(t.s).revision,
                                          .kind = LITRYN_EDITOR_UNDO};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(t.s, &undo, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
        }
        CHECK(source_is(&t, text));
        session_close(&t);
        CHECK(!t.memory.live_count && !t.memory.metadata_error);
    }
    puts("PASS a use placed from the page, with the inputs it gives, each publication equal to "
         "cold, with and without reuse; a required input left out, an unknown input, artwork or "
         "page refused");
    return true;
}

/* A paragraph box (LANGUAGE §6): its insets are layout inputs, so changing one recomputes its
 * readers' lines; its paint is not, yet a fill changed in a style or in a \block's own options
 * repaints exactly as a cold open does. */
/* Whether the current publication's layout facts hold these bytes: each story's display text is
 * in them, so a running head's resolved text can be read there, page by page. */
static bool facts_contain(session *t, const char *needle)
{
    litryn_vector facts = {0};
    CHECK(litryn_editor_session_facts(t->s, t->report.revision, t->report.publication,
                                      16 * 1024 * 1024, &facts) == LITRYN_OK);
    const size_t n = strlen(needle);
    bool found = false;
    for (size_t i = 0; !found && i + n <= facts.length; ++i)
    {
        found = !memcmp((const unsigned char *)facts.data + i, needle, n);
    }
    if (!found)
        fprintf(stderr, "facts lack \"%s\"\n", needle);
    litryn_vector_destroy(&facts);
    return found;
}

/* Running heads and the page count are read after layout (LANGUAGE §8): each page's head shows
 * the heading current there, and an edit that renames a heading, adds one to a page, adds a page or
 * renumbers the pages changes every head and folio it reaches, as a cold publication does. */
/* Prose scripts (LANGUAGE §12): typing in a script in a script, beside a tab set at its text's
 * own size there, and maths written in a script, each step equal to a cold publication, with and
 * without reuse. */
static bool scripts_follow_edits(void)
{
    static const char text[] =
        "\\paginate(t,margin:0.75in){Water a^{b^{c\td}} and e^{x_{i}} here.\n\n"
        "Then m^{s} too.}\n";
    for (int reuse = 0; reuse < 2; ++reuse)
    {
        session t;
        CHECK(session_open(&t, text, sizeof(text) - 1, reuse, 0));
        size_t at = offset_of(t.s, "c\td") + 1;
        CHECK(session_edit(&t, at, at, "Z"));
        at = offset_of(t.s, "x_{i}") + 4;
        CHECK(session_edit(&t, at, at, "^{2}"));
        at = offset_of(t.s, "Then m^{");
        CHECK(session_edit(&t, at, at, "b^{c^{d^{e}}} "));
        session_close(&t);
    }
    /* A script is set at any depth, its size the nearest there is: text and maths typed in the
     * deepest of 40, and back. */
    char deep[256] = "\\paginate(t,margin:0.75in){a";
    for (int level = 0; level < 40; ++level)
    {
        strcat(deep, "^{x");
    }
    for (int level = 0; level < 40; ++level)
    {
        strcat(deep, "}");
    }
    strcat(deep, "}\n");
    for (int reuse = 0; reuse < 2; ++reuse)
    {
        session t;
        CHECK(session_open(&t, deep, strlen(deep), reuse, 0));
        const size_t at = offset_of(t.s, "}") - 1;
        CHECK(session_edit(&t, at, at + 1, "_{\\(\\frac{a}{b}\\)}"));
        CHECK(session_edit(&t, at, at + 1, "y_"));
        litryn_editor_problem listed[4];
        /* This session has no maths face. */
        CHECK(litryn_editor_session_problems_from(t.s, 0, listed, 4) == 1 &&
              listed[0].code == 3153);
        session_close(&t);
        CHECK(!t.memory.live_count && !t.memory.metadata_error);
    }
    puts("PASS scripts: typing in nested scripts, beside a tab, and in maths in a script equal "
         "cold, with and without reuse, in the deepest of 40 too");
    return true;
}

/* Text that layout fails at, at each of its stages, stands in (LANGUAGE "Problems and their
 * stand-ins", 3443): the commands in it as their bytes; where that fails too, or it holds none, all
 * of it, its formulas too, as marks told once; and then the command around it as its bytes. The
 * rest of the document is set, an edit takes the problem away, and text nothing can stand in for
 * refuses the document. The formula, for which this session has no face, stands in by itself and
 * is told for that (3153). */
static bool text_layout_fails_at_stands_in(void)
{
    static const char text[] = "\\paginate(t,margin:0.75in){First.\n\n"
                               "a\\format(color: red){b}c goes on.\n\n"
                               "sum \\(x+y\\) \\strong{here} Walrus.\n\n"
                               "\\block(start-indent: 1em){needle \\emph{and} thread}\n\n"
                               "\\list{\\item{one}\\item{Otter}}\n\nLast.}\n";

    static const struct
    {
        const char *texts[4];
        const char *from, *shows, *hides;
        size_t length; /* Of what the problem marks, from `from`. */
    } cases[] = {
        {{"abc"}, "\\format", "a\\format(color: red){b}c goes on.", "abc", 22},
        {{"sum "}, "sum", "First.", "Walrus", 33},
        {{"needle "}, "needle", "First.", "thread", 24},
        {{"needle ", "\xef\xbf\xbd"}, "\\block", "\\block(start-indent: 1em){needle", NULL, 51},
        {{"Otter"}, "Otter", "Last.", "Otter", 5},
    };

    const litryn_text_layout_phase phases[] = {
        LITRYN_TEXT_LAYOUT_SHAPE, LITRYN_TEXT_LAYOUT_BREAK, LITRYN_TEXT_LAYOUT_COMPOSE,
        LITRYN_TEXT_LAYOUT_GEOMETRY, LITRYN_TEXT_LAYOUT_CAPTURE};
    static const char *const none[] = {NULL};
    for (size_t n = 0; n < sizeof(phases) / sizeof(*phases) * sizeof(cases) / sizeof(*cases); ++n)
    {
        const size_t i = n % (sizeof(cases) / sizeof(*cases));
        litryn_text_layout_fault fault = {phases[n / (sizeof(cases) / sizeof(*cases))], none};
        session t;
        CHECK(session_open(&t, text, sizeof(text) - 1, true, 0));
        t.native.fault = &fault;
        fault.texts = cases[i].texts;
        CHECK(session_write(&t, offset_of(t.s, "Last"), offset_of(t.s, "Last"), "At ", false));
        CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK);
        if (t.report.phase != LITRYN_LIVE_READY)
            fprintf(stderr, "case %zu at phase %d: refused in phase %d\n", i, fault.phase,
                    t.report.phase);
        CHECK(t.report.phase == LITRYN_LIVE_READY);
        litryn_editor_problem listed[8];
        const size_t count = litryn_editor_session_problems_from(t.s, 0, listed, 8);
        const size_t from = offset_of(t.s, cases[i].from);
        size_t failed = 0;
        size_t formulas = 0;
        for (size_t k = 0; k < count; ++k)
        {
            const bool at = listed[k].from == from && listed[k].to == from + cases[i].length;
            failed += listed[k].code == 3443 && at;
            formulas += listed[k].code == 3153 && listed[k].from == offset_of(t.s, "\\(");
        }
        const bool told = failed == 1 && formulas == (i != 1) && count == failed + formulas;
        for (size_t k = 0; !told && k < count; ++k)
            fprintf(stderr, "case %zu at phase %d: problem %zu at %zu to %zu\n", i, fault.phase,
                    listed[k].code, listed[k].from, listed[k].to);
        CHECK(told);
        CHECK(facts_contain(&t, cases[i].shows));
        CHECK(!cases[i].hides || !facts_contain(&t, cases[i].hides));
        /* Set as written again, as cold, and with what was typed meanwhile. */
        fault.texts = none;
        CHECK(session_edit(&t, offset_of(t.s, "Last"), offset_of(t.s, "Last"), "the "));
        CHECK(litryn_editor_session_problems_from(t.s, 0, listed, 8) == 1 &&
              listed[0].code == 3153);
        CHECK(session_edit(&t, offset_of(t.s, "First"), offset_of(t.s, "First"), "The "));
        static const char *const all[] = {"", NULL};
        fault.texts = all;
        CHECK(session_write(&t, offset_of(t.s, "Last"), offset_of(t.s, "Last"), "very ", false));
        CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
              t.report.phase != LITRYN_LIVE_READY && t.report.status != LITRYN_OK);
        fault.texts = none;
        CHECK(session_edit(&t, offset_of(t.s, "Last"), offset_of(t.s, "Last"), "and "));
        session_close(&t);
        CHECK(!t.memory.live_count && !t.memory.metadata_error);
    }
    puts("PASS layout's failures: text each stage fails at stands in as its bytes or one mark, and "
         "is set again after");
    return true;
}

/* What a value in error, or a frame that cannot take its text as written, leaves (LANGUAGE
 * "Problems and their stand-ins"): the pages, with one problem at what is wrong, and every word of
 * the text. Typing there keeps equal to a cold publication, with and without reuse. */
static bool options_in_error_keep_the_text(void)
{
#define TEXT "{Mark one.\n\nMark two.}\n"
#define FRAMED(options, text) \
    "\\page(p, width: 4in, height: 4in){\\frame(f, x: 0.5in, y: 0.5in" options "){" text "}}\n"
#define BESIDE(options, text) \
    "\\page(p, width: 4in, height: 4in){\\frame(f, x: 0.5in, y: 0.5in" options "){" text "}\n" \
    "\\rectangle(x: 2in, y: 0.6in, width: 1in, height: 0.5in, wrap: bounds)}\n"
#define DIAMOND \
    ", shape: \\path{\\move(x: 1in, y: 0in) \\to(x: 2in, y: 1in) \\to(x: 1in, y: 2in) \\to(x: " \
    "0in, y: 1in)}"
#define ALONG \
    ", along: \\path{\\move(x: 0in, y: 1in) \\to(x: 3in, y: 1in, via: (x: 1.5in, y: 0in))}"

    static const struct
    {
        const char *text;
        unsigned code;
        const char *at;
    } cases[] = {
        /* A first line that hangs past its text's edge. */
        {"\\document(first-indent: -12pt)\n\\paginate(t, margin: 0.5in)" TEXT, 3302, "-12pt"},
        {"\\style(s, first-indent: -1em)\n\\paginate(t, margin: 0.5in, text-style: s)" TEXT, 3302,
         "-1em"},
        /* What a frame does not take. */
        {FRAMED(DIAMOND, "Mark one.\n\n\\list{\\item{Mark two.}}"), 3122, "Mark two."},
        {FRAMED(DIAMOND, "Mark one.\n\n\\table{\\row{Mark two.}}"), 3122, "Mark two."},
        {FRAMED(ALONG, "Mark one.\n\n\\table{\\row{Mark two.}}"), 3122, "Mark two."},
        {BESIDE(", width: 3in, height: 3in, first-baseline: cap-height", "Mark one.\n\nMark two."),
         3166, "cap-height"},
        {BESIDE(", width: 3in", "Mark one.\n\nMark two."), 3176, "(f,"},
        {"\\artwork(tag){\\rectangle(x: 0in, y: 0in, width: 1in, height: 0.5in)}\n" FRAMED(
             ", width: 3in", "Mark one.\n\n\\group(anchor: bottom, width: 1in, height: "
                             "0.5in){\\tag}\n\nMark two."),
         3096, "\\group"},
        /* Lengths past the greatest, and of none. */
        {"\\paginate(t, width: 4097in, margin: 0.5in)" TEXT, 3033, "4097in"},
        {"\\let(a: 4096in)\n\\paginate(t, width: 2 * a, margin: 0.5in)" TEXT, 3033, "2 * a"},
        {"\\paginate(t, width: 0in, margin: 0.5in)" TEXT, 3035, "0in"},
        {"\\page(p, width: 4in, height: 0in){\\frame(x: 0in, y: 0in, width: 2in, height: 2in){Mark "
         "one. Mark two.}}\n",
         3035, "0in"},
        /* A formula without a maths face, whose heading is listed too: told once, where it is. */
        {"\\paginate(t){\\contents\n\n\\heading{Mark one. \\(x\\)}\n\nMark two.}\n", 3153, "\\("},
        /* No room for the text. */
        {"\\paginate(t, width: 4in, height: 4in, margin: 2in)" TEXT, 3701, "2in)"},
        {"\\paginate(t, width: 4in, height: 4in, margin: 0.5in, columns: 2, gutter: 3in)" TEXT,
         3701, "3in)"},
        {"\\paginate(t, width: 4in, height: 4in, margin: 0.5in, columns: 40)" TEXT, 3701, "40"},
        {"\\document(width: 4in, height: 4in, margin: 3in)\n\\paginate(t)" TEXT, 3701, "3in"},
        {"\\document(margin: 1in)\n\\paginate(t, width: 1.5in, height: 4in)" TEXT, 3701, "1.5in"},
        /* A page's place, a spread's arrangement, a subject written twice. */
        {"\\page(p, x: 1in, width: 4in, height: 4in){\\frame(x: 0in, y: 0in, width: 2in, height: "
         "2in){Mark one. Mark two.}}\n",
         3702, "1in"},
        {"\\page(p, width: 4in, id: q, height: 4in){\\frame(x: 0in, y: 0in, width: 2in, height: "
         "2in){Mark one. Mark two.}}\n",
         3330, "id: q"},
    };

#undef TEXT
#undef FRAMED
#undef BESIDE
#undef DIAMOND
#undef ALONG
    bool all = true;
    for (size_t n = 0; n < 2 * sizeof(cases) / sizeof(*cases); ++n)
    {
        const char *text = cases[n / 2].text;
        session t;
        CHECK(session_open(&t, text, strlen(text), n % 2, 0));
        litryn_editor_problem listed[8];
        const size_t count = litryn_editor_session_problems_from(t.s, 0, listed, 8);
        const size_t at = (size_t)(strstr(text, cases[n / 2].at) - text);
        const bool told = count == 1 && listed[0].code == cases[n / 2].code && listed[0].from == at;
        for (size_t k = 0; !told && k < (count ? count : 1); ++k)
            fprintf(stderr, "case %zu, %u at %zu: %zu problems, %zu at %zu\n", n / 2,
                    cases[n / 2].code, at, count, count ? listed[k].code : 0,
                    count ? listed[k].from : 0);
        all = all && told && facts_contain(&t, "Mark one.") && facts_contain(&t, "Mark two.");
        const size_t letter = offset_of(t.s, "one.");
        CHECK(session_edit(&t, letter, letter, "n"));
        CHECK(session_edit(&t, letter, letter + 1, ""));
        session_close(&t);
        CHECK(!t.memory.live_count && !t.memory.metadata_error);
    }
    CHECK(all);
    puts("PASS options in error and frames that cannot take their text keep every word of it");
    return true;
}

/* A page label of any length (LANGUAGE §7 "numbering"): a reference to a page whose numbering
 * prefix is longer than any fixed buffer reads it whole, before and after an edit. */
static bool long_page_labels(void)
{
    static const char text[] =
        "\\document(width:6in,height:5in,margin:0.75in)\n"
        "\\paginate(book, numbering: \"The long account of the river, its weir, its ford and its "
        "banks, page {n}\"){\\heading(weir){Weir}\n\nSee \\ref(weir, show: page).\n}\n";
    static const char label[] =
        "The long account of the river, its weir, its ford and its banks, page 1";
    session t;
    CHECK(session_open(&t, text, sizeof(text) - 1, true, 0));
    CHECK(facts_contain(&t, label));
    const size_t at = offset_of(t.s, "See ");
    CHECK(session_edit(&t, at, at, "Now "));
    CHECK(facts_contain(&t, label));
    session_close(&t);
    puts("PASS a reference reads a page label of any length whole, cold and after an edit");
    return true;
}

static bool running_heads_follow_edits(void)
{
    static const char text[] =
        "\\document(width:6in,height:5in,margin:0.75in,decorations:[head])\n"
        "\\style(for: \\heading(level: 1), numbering: \"Chapter {n}\", break-before: page)\n"
        "\\style(for: \\heading(level: 2), numbering: \"{1}.{n}\")\n"
        "\\artwork(head){\\frame(h,x:0.5in,y:0.1in,width:5in,height:0.4in){"
        "\\page-number()/\\page-count():\\ref(\\heading(level: 1), show: title)|"
        "\\ref(\\heading(level: 2), which: first, show: title)|\\ref(\\heading(level: 1))|"
        "\\ref(\\heading(level: 2), which: last, show: number)}}\n"
        "\\paginate(book){Opening words before any heading.\n\n"
        "\\heading(level: 1){The river}\n\n\\heading(level: 2){Weir}\n\nBelow the weir.\n\n"
        "\\heading(level: 2){Ford}\n\nAt the ford.\n\n"
        "\\heading(level: 1){The banks}\n\n\\heading(level: 2){Pasture}\n\nThe left bank.\n}\n";
    session t;
    CHECK(session_open(&t, text, sizeof(text) - 1, true, 0));
    /* Before any heading nothing qualifies; without which: the last heading of an earlier page;
     * with it, the first or last on the page, else the last earlier one. */
    CHECK(facts_contain(&t, "1/3:|||"));
    CHECK(facts_contain(&t, "2/3:|Weir||1.2"));
    CHECK(facts_contain(&t, "3/3:The river|Pasture|Chapter 1|2.1"));
    /* Text that moves no heading across a page keeps every head. */
    size_t at = offset_of(t.s, "the weir.");
    CHECK(session_edit(&t, at, at, "the old "));
    WORK(1, 3);
    at = offset_of(t.s, "river}");
    CHECK(session_edit(&t, at, at + 5, "stream"));
    CHECK(facts_contain(&t, "3/3:The stream|Pasture|Chapter 1|2.1"));
    at = offset_of(t.s, "The left bank.");
    CHECK(session_edit(&t, at, at, "\\heading(level: 2){Quay}\n\n"));
    CHECK(facts_contain(&t, "3/3:The stream|Pasture|Chapter 1|2.2"));
    at = offset_of(t.s, "The left bank.") + strlen("The left bank.");
    CHECK(session_edit(&t, at, at, "\n\n\\heading(level: 1){The tide}\n\nTwice a day."));
    CHECK(facts_contain(&t, "1/4:|||") && facts_contain(&t, "2/4:|Weir||1.2") &&
          facts_contain(&t, "4/4:The banks|Quay|Chapter 2|2.2"));
    at = offset_of(t.s, "\\paginate(book") + strlen("\\paginate(book");
    CHECK(session_edit(&t, at, at, ",numbering:roman"));
    CHECK(facts_contain(&t, "iii/iv:The stream|Pasture|Chapter 1|2.2"));
    /* A heading moved to an earlier page: what it heads follows it. */
    at = offset_of(t.s, "\\heading(level: 2){Ford}");
    CHECK(session_edit(&t, at, at + strlen("\\heading(level: 2){Ford}"), ""));
    CHECK(facts_contain(&t, "ii/iv:|Weir||1.1"));
    session_close(&t);
    puts("PASS running heads and the page count follow every edit that moves them, as cold");
    return true;
}

/* Whose headings a running head reads (LANGUAGE §8): on a paginate's page that paginate's, on a
 * page written in its text too; on any other designed page every text owner's, in reading order;
 * from: names one. A head in a use's body follows edits to its heading as one in an artwork's text
 * does, and reading order decides which heading of an earlier page is the last. */
static bool running_heads_by_owner(void)
{
    static const char text[] =
        "\\document(width:6in,height:5in,margin:0.75in)\n"
        "\\style(new-page, break-before: page)\n"
        "\\artwork(head){\\frame(h,x:0.5in,y:0.1in,width:5in,height:0.4in){\\page-number():"
        "\\ref(\\heading(level: 1), show: title)|\\ref(\\heading, which: first, show: title)|"
        "\\ref(\\heading(level: 1), from: notes, show: title)}}\n"
        "\\artwork(title-head){\\frame(h,x:0.5in,y:0.1in,width:5in,height:0.4in){\\body}}\n"
        "\\page(cover, decorations: [head]){\\frame(c,x:1in,y:1in,width:3in,height:1in){Cover.}}\n"
        "\\paginate(book, decorations: [head]){\\heading(level: 1){One}\n\nBody one.\n\n"
        "\\page(plate, decorations: [head])\n\n"
        "\\heading(level: 1, style: new-page){Two}\n\nBody two.\n}\n"
        "\\page(between, decorations: [head])\n"
        "\\paginate(notes, decorations: [\\title-head{Notes: "
        "\\ref(\\heading(level: 1), which: first, show: title)}]){"
        "\\heading(level: 1){Note A}\n\nText.\n}\n"
        "\\page(end, decorations: [head])\n";
    session t;
    CHECK(session_open(&t, text, sizeof(text) - 1, true, 0));
    CHECK(facts_contain(&t, "1:||") && facts_contain(&t, "2:|One|") &&
          facts_contain(&t, "3:One|One|") && facts_contain(&t, "4:One|Two|") &&
          facts_contain(&t, "5:Two|Two|") && facts_contain(&t, "Notes: Note A") &&
          facts_contain(&t, "7:Note A|Note A|Note A"));
    size_t at = offset_of(t.s, "Note A}");
    CHECK(session_edit(&t, at + 5, at + 6, "B"));
    CHECK(facts_contain(&t, "Notes: Note B") && facts_contain(&t, "7:Note B|Note B|Note B"));
    /* Read first, the notes' heading comes before the book's: of the headings on earlier pages,
     * the last in reading order is the book's. */
    at = offset_of(t.s, "height:5in") + strlen("height:5in");
    CHECK(session_edit(&t, at, at, ",reading-order:[notes,book]"));
    CHECK(facts_contain(&t, "5:Two|Two|") && facts_contain(&t, "7:Two|Two|Note B"));
    session_close(&t);
    puts("PASS running heads read their paginate's headings, a designed page's every owner's, "
         "or from:'s");
    return true;
}

/* A reference shows its target's formatted label, only its number with show: number, and its
 * title with show: title (LANGUAGE §8); the number is the label without its format's text. */
static bool reference_shows(void)
{
    static const char text[] =
        "\\style(for: \\heading(level: 1), numbering: \"Chapter {n:I}\")\n"
        "\\style(for: \\figure, numbering: \"Fig. {1}-{n}\")\n"
        "\\artwork(mark){\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:black)}\n"
        "\\paginate(main,margin:0.75in){\\heading(t, level: 1){Tide}\n\n"
        "\\figure(f){\n\\group(width:1in,height:1in){\\mark}\n\\caption{Mark.}\n}\n\n"
        "Refs: \\ref(t)/\\ref(t, show: number)/\\ref(t, show: label)/\\ref(t, show: title)/"
        "\\ref(f)/\\ref(f, show: number)/\\ref(f, show: title).\n}\n";
    session t;
    CHECK(session_open(&t, text, sizeof(text) - 1, true, 0));
    CHECK(facts_contain(&t, "Refs: Chapter I/I/Chapter I/Tide/Fig. I-1/I-1/Mark."));
    session_close(&t);
    puts("PASS a reference shows the label, the number or the title");
    return true;
}

#define SETTLE_PARAGRAPH \
    "Below the weir the river widens and slows, and the path keeps to the higher ground.\n\n"

/* Page references' fixture (LANGUAGE §12): a paragraph of refs references to a heading after
 * paragraphs paragraphs, on A6 pages numbered in arabic or roman; no keep moves a line, so the
 * heading's page is the lines' count. */
static size_t settle_text(char *out, size_t cap, unsigned refs, unsigned paragraphs, bool roman)
{
    size_t n = (size_t)snprintf(out, cap,
                                "\\style(for:\\heading,font-size:2em)\n\\document(size: a6, "
                                "margin: 0.75in, orphans: 0, widows: 0)\n\\paginate(body%s){\nSee",
                                roman ? ", numbering: roman" : "");
    for (unsigned i = 0; i < refs && n < cap; ++i)
    {
        n += (size_t)snprintf(out + n, cap - n, " \\ref(late, show: page)");
    }
    n += (size_t)snprintf(out + n, cap - n, ".\n\n");
    for (unsigned i = 0; i < paragraphs && n < cap; ++i)
    {
        n += (size_t)snprintf(out + n, cap - n, "%s", SETTLE_PARAGRAPH);
    }
    n += (size_t)snprintf(out + n, cap - n, "\\heading(late, level: 1){Late}\n}\n");
    return n < cap ? n : 0;
}

/* Page references settle (LANGUAGE §12): composition repeats until every reference reads the
 * page its target was set on. The first pass reads a fixed assumption, so a layout is a function
 * of the source alone: across a page boundary, where the wider value moves the heading onto a page
 * the paginate gains, cold, retained (ON) and verified edit histories give the same bytes. Text
 * that reads no page composes once; one that never settles is an error at its first reference. */
static bool page_references_settle(void)
{
    static char text[16384];
    size_t n = settle_text(text, sizeof(text), 60, 60, false);
    CHECK(n);
    session t;
    CHECK(session_open(&t, text, n, true, 0));
    CHECK(t.report.page_passes == 2 && facts_contain(&t, "See 10 10 10"));
    /* One paragraph more: set with the assumption the heading is on page 10; read as 10, the
     * references widen and move it to an eleventh page; read as 11 they settle. */
    size_t at = offset_of(t.s, "\\heading(late");
    CHECK(session_edit(&t, at, at, SETTLE_PARAGRAPH));
    CHECK(t.report.page_passes == 3 && facts_contain(&t, "See 11 11 11"));
    CHECK(proof_equals_cold(t.s, &t.report));
    CHECK(session_edit(&t, at, at + strlen(SETTLE_PARAGRAPH), ""));
    CHECK(t.report.page_passes == 2 && facts_contain(&t, "See 10 10 10"));
    CHECK(proof_equals_cold(t.s, &t.report));
    /* A missing target reads no page: it stands as `?`. */
    at = offset_of(t.s, "\\ref(late");
    CHECK(session_edit(&t, at + 5, at + 9, "gone"));
    CHECK(facts_contain(&t, "See ? 10"));
    session_close(&t);
    /* \\page-number and \\page-count in a text owner's own text settle the same way: each field
     * reads its own line's page, and follows an edit that moves it, as cold. */
    {
        size_t m = (size_t)snprintf(
            text, sizeof(text),
            "\\document(size: a6, margin: 0.75in)\n\\paginate(body){\nOpening: page "
            "\\page-number of \\page-count.\n\n");
        for (unsigned i = 0; i < 12; ++i)
        {
            m += (size_t)snprintf(text + m, sizeof(text) - m, "%s", SETTLE_PARAGRAPH);
        }
        m += (size_t)snprintf(text + m, sizeof(text) - m,
                              "Middle: page \\page-number of \\page-count.\n}\n");
        CHECK(m < sizeof(text));
        CHECK(session_open(&t, text, m, true, 0));
        CHECK(t.report.page_passes == 2 && facts_contain(&t, "Opening: page 1 of 2") &&
              facts_contain(&t, "Middle: page 2 of 2"));
        at = offset_of(t.s, "Middle:");
        for (unsigned i = 0; i < 8; ++i)
        {
            CHECK(session_edit(&t, at, at, SETTLE_PARAGRAPH));
        }
        CHECK(facts_contain(&t, "Opening: page 1 of 4") &&
              facts_contain(&t, "Middle: page 4 of 4"));
        CHECK(proof_equals_cold(t.s, &t.report));
        session_close(&t);
        n = settle_text(text, sizeof(text), 60, 60, false);
    }
    /* Contents page numbers (LANGUAGE §12): each entry's page, after a tab, settles with the
     * rest; an edit that moves a heading renumbers its entry, as cold. */
    {
        size_t m = (size_t)snprintf(text, sizeof(text),
                                    "\\style(for:\\heading,font-size:2em)\n\\document(size: a6, "
                                    "margin: 0.75in)\n\\style(for: \\heading(level: 1), "
                                    "break-before: page)\n\\paginate(body){\n\\contents(depth: 1, "
                                    "page-numbers: true)\n\n\\heading(level: 1){Weir}\n\n");
        for (unsigned i = 0; i < 3; ++i)
        {
            m += (size_t)snprintf(text + m, sizeof(text) - m, "%s", SETTLE_PARAGRAPH);
        }
        m += (size_t)snprintf(text + m, sizeof(text) - m, "\\heading(level: 1){Ford}\n\nEnd.\n}\n");
        CHECK(m < sizeof(text));
        CHECK(session_open(&t, text, m, true, 0));
        CHECK(facts_contain(&t, "Weir\t2") && facts_contain(&t, "Ford\t3"));
        at = offset_of(t.s, "\\heading(level: 1){Ford}");
        for (unsigned i = 0; i < 6; ++i)
        {
            CHECK(session_edit(&t, at, at, SETTLE_PARAGRAPH));
        }
        CHECK(facts_contain(&t, "Weir\t2") && facts_contain(&t, "Ford\t4"));
        CHECK(proof_equals_cold(t.s, &t.report));
        session_close(&t);
        n = settle_text(text, sizeof(text), 60, 60, false);
    }
    /* A list of tables (LANGUAGE §8), in a story of its own: each table by its number and
     * caption, with the page of its first line (its caption above, or its first row), settled the
     * same way; a table with no caption by its number alone; an edit that moves a table renumbers
     * its entry, as cold. */
    {
        size_t m = (size_t)snprintf(
            text, sizeof(text),
            "\\style(for:\\heading,font-size:2em)\n\\document(size: a6, margin: "
            "0.75in)\n\\style(for: \\heading(level: 1), break-before: "
            "page)\n"
            "\\paginate(front){\\contents(\\table, page-numbers: true)}\n"
            "\\paginate(body){\n"
            "\\heading(level: 1){Weir}\n\n\\table{\\caption{Weirs}\n\\row{a | b}}\n\n");
        for (unsigned i = 0; i < 3; ++i)
        {
            m += (size_t)snprintf(text + m, sizeof(text) - m, "%s", SETTLE_PARAGRAPH);
        }
        m += (size_t)snprintf(text + m, sizeof(text) - m,
                              "\\heading(level: 1){Ford}\n\n\\table{\\row{c | d}}\n\nEnd.\n}\n");
        CHECK(m < sizeof(text));
        CHECK(session_open(&t, text, m, true, 0));
        CHECK(facts_contain(&t, "Table 1 Weirs\t2") && facts_contain(&t, "Table 2\t3"));
        at = offset_of(t.s, "\\heading(level: 1){Ford}");
        for (unsigned i = 0; i < 6; ++i)
        {
            CHECK(session_edit(&t, at, at, SETTLE_PARAGRAPH));
        }
        CHECK(facts_contain(&t, "Table 1 Weirs\t2") && facts_contain(&t, "Table 2\t4"));
        CHECK(proof_equals_cold(t.s, &t.report));
        session_close(&t);
        n = settle_text(text, sizeof(text), 60, 60, false);
    }
    static const char plain[] = "\\paginate(p,margin:0.75in){No page is named here.}\n";
    CHECK(session_open(&t, plain, sizeof(plain) - 1, true, 0));
    CHECK(t.report.page_passes == 1);
    session_close(&t);

    /* The same edits retained (ON) and verified (VERIFY): equal sections after every one. */
    session pair[2] = {0};
    for (size_t i = 0; i < 2; ++i)
    {
        pair[i].native = session_native;
        pair[i].native.reuse_plans = true;
        pair[i].native.update_sections = true;
        pair[i].native.publication_reuse =
            i ? LITRYN_PUBLICATION_REUSE_VERIFY : LITRYN_PUBLICATION_REUSE_ON;
        pair[i].native.retention_allocator = litryn_allocator_system();
        pair[i].policy = session_policy();
        pair[i].policy.native = &pair[i].native;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&pair[i].memory), 8,
                                                      &pair[i].policy, text, n, NULL, 0, NULL,
                                                      &pair[i].s) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(pair[i].s, &pair[i].report) == LITRYN_OK &&
              pair[i].report.phase == LITRYN_LIVE_READY);
    }

    static const struct
    {
        const char *before, *text;
        bool remove;
    } edits[] = {{"\\heading(late", SETTLE_PARAGRAPH, false},
                 {"See \\ref", "Now ", false},
                 {"\\heading(late", SETTLE_PARAGRAPH, true},
                 {"Now ", "Now ", true}};

    for (size_t e = 0; e < sizeof(edits) / sizeof(edits[0]); ++e)
    {
        litryn_vector whole[2] = {0};
        unsigned passes[2] = {0};
        for (size_t i = 0; i < 2; ++i)
        {
            size_t from = offset_of(pair[i].s, edits[e].before);
            CHECK(from != SIZE_MAX);
            size_t to = from;
            const char *insert = edits[e].text;
            if (edits[e].remove)
            {
                from = edits[e].before[0] == '\\' ? from - strlen(SETTLE_PARAGRAPH) : from;
                to = from + strlen(edits[e].text);
                insert = "";
            }
            const litryn_editor_source_change change = {from, to, insert, strlen(insert)};
            litryn_editor_command command = {.sequence = ++pair[i].sequence,
                                             .revision = pair[i].report.revision,
                                             .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                             .changes = &change,
                                             .count = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(pair[i].s, &command, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(pair[i].s, &pair[i].report) == LITRYN_OK &&
                  pair[i].report.phase == LITRYN_LIVE_READY);
            passes[i] = pair[i].report.page_passes;
            litryn_live_snapshot snap;
            CHECK(litryn_editor_session_snapshot(pair[i].s, &snap) == LITRYN_OK);
            CHECK(snapshot_whole(&snap, &whole[i]));
        }
        CHECK(passes[0] == passes[1] && passes[0] > 1);
        CHECK(whole[0].length == whole[1].length &&
              !memcmp(whole[0].data, whole[1].data, whole[0].length));
        litryn_vector_destroy(&whole[0]);
        litryn_vector_destroy(&whole[1]);
    }
    session_close(&pair[0]);
    session_close(&pair[1]);

    /* The cost, printed and not asserted: typing in the text with page references composes the
     * assumption and then the settled values; with plain references, once. */
    double medians[2] = {0};
    for (size_t v = 0; v < 2; ++v)
    {
        n = settle_text(text, sizeof(text), 60, 60, false);
        for (char *at_show = strstr(text, ", show: page"); v && at_show;
             at_show = strstr(at_show, ", show: page"))
        {
            memmove(at_show, at_show + 12, (size_t)(text + n - (at_show + 12)) + 1);
            n -= 12;
        }
        CHECK(session_open(&t, text, n, true, 0));
        double times[9];
        for (size_t e = 0; e < 9; ++e)
        {
            const size_t place = offset_of(t.s, "Below the weir") + 6;
            const litryn_editor_source_change change = {place, place, "x", 1};
            litryn_editor_command command = {.sequence = ++t.sequence,
                                             .revision = t.report.revision,
                                             .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                             .changes = &change,
                                             .count = 1};
            litryn_editor_receipt receipt;
            const double start = now_ms();
            CHECK(litryn_editor_session_execute(t.s, &command, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
                  t.report.phase == LITRYN_LIVE_READY);
            times[e] = now_ms() - start;
            CHECK(t.report.page_passes == (v ? 1u : 2u));
        }
        for (size_t i = 1; i < 9; ++i)
        {
            for (size_t j = i; j && times[j - 1] > times[j]; --j)
            {
                const double swap = times[j];
                times[j] = times[j - 1];
                times[j - 1] = swap;
            }
        }
        medians[v] = times[4];
        session_close(&t);
    }
    printf("page references: an edit %.1f ms with 60 page references, %.1f ms with plain ones\n",
           medians[0], medians[1]);

    /* Roman numbers: read as ix the references set the heading on page x, read as x on page ix. */
    n = settle_text(text, sizeof(text), 60, 55, true);
    CHECK(n);
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    litryn_editor_session *s = NULL;
    litryn_live_report report;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 9, &policy, text, n,
                                                  NULL, 0, NULL, &s) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK);
    CHECK(report.status != LITRYN_OK && report.page_passes == LITRYN_SEMANTIC_PAGE_PASSES &&
          report.publishing_hint == LITRYN_PUBLISHING_HINT_PAGE_SETTLE &&
          report.native_has_origin &&
          report.native_origin_start == (size_t)(strstr(text, "\\ref") - text));
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    puts("PASS page references settle: one source, one layout, across a gained page; an "
         "oscillation is located");
    return true;
}

/* A change of hyphenation's word rules alone breaks the lines again, in text with one plan store (a
 * story in a fixed frame is never sized): shaping reads no such rule and keeps every paragraph. */
static bool hyphenation_rules_follow_edits(void)
{
    static const char text[] =
        "\\style(body, align: justify, hyphenate: true, hyphenate-min-word: 5)\n"
        "\\story(s, text-style: body, through: [f]){Extraordinary communications concerning "
        "international organizations demonstrate considerable misunderstanding regarding "
        "institutional responsibilities.\n\nThe river widens below the weir.}\n"
        "\\page(p, size: a6){\\frame(f, x: 10mm, y: 10mm, width: 38mm, height: 100mm)}\n";

    static const struct
    {
        const char *before, *text;
        size_t removed;
    } edits[] = {{"hyphenate-min-word: ", "15", 1},
                 {"hyphenate-min-word: ", "5", 2},
                 {"hyphenate-min-word: 5", ", hyphenate-min-after: 6", 0},
                 {"hyphenate-min-after: 6", ", hyphenate-min-before: 6", 0},
                 {"concerning", "x", 0}};

    session t;
    CHECK(session_open(&t, text, sizeof(text) - 1, true, 0));
    size_t hyphens = SIZE_MAX;
    for (size_t i = 0; i < sizeof(edits) / sizeof(*edits); ++i)
    {
        const size_t at = offset_of(t.s, edits[i].before);
        CHECK(at != SIZE_MAX);
        const size_t from = at + strlen(edits[i].before);
        CHECK(session_edit(&t, from, from + edits[i].removed, edits[i].text));
        if (t.report.automatic_candidates == hyphens && i + 1 < sizeof(edits) / sizeof(*edits))
        {
            fprintf(stderr, "edit %zu left %zu candidates\n", i, hyphens);
            CHECK(false);
        }
        CHECK(t.report.status == LITRYN_OK);
        hyphens = t.report.automatic_candidates;
    }
    session_close(&t);
    puts("PASS a change of hyphenation's word rules alone breaks a fixed frame's lines again");
    return true;
}

/* A contents with page numbers over `chapters` chapters of two paragraphs, on pages of a few
 * lines. */
static size_t numbered_text(char *out, size_t cap, const char *head, const char *before,
                            unsigned chapters)
{
    size_t n = (size_t)snprintf(out, cap, "%s\\paginate(p){\n\\contents(page-numbers: true)\n\n%s",
                                head, before);
    for (unsigned i = 0; i < chapters && n < cap; ++i)
    {
        n += (size_t)snprintf(out + n, cap - n,
                              "\\heading(level: 2){Part %u}\n\nBelow weir %u the river widens and "
                              "slows, and the bars stand clear all day.\n\n%s",
                              i, i, SETTLE_PARAGRAPH);
    }
    n += (size_t)snprintf(out + n, cap - n, "\\heading(level: 2){Sea}\n\nThe end.\n}\n");
    return n < cap ? n : 0;
}

/* One session of `text` in each of the two modes the product and its oracle run. */
static bool numbered_open(session t[2], const char *text, size_t n)
{
    for (size_t i = 0; i < 2; ++i)
    {
        t[i] = (session){0};
        t[i].native = session_native;
        t[i].native.reuse_plans = true;
        t[i].native.update_sections = true;
        t[i].native.retention_allocator = litryn_allocator_system();
        t[i].native.publication_reuse =
            i ? LITRYN_PUBLICATION_REUSE_VERIFY : LITRYN_PUBLICATION_REUSE_ON;
        t[i].policy = session_policy();
        t[i].policy.native = &t[i].native;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&t[i].memory), 8,
                                                      &t[i].policy, text, n, NULL, 0, NULL,
                                                      &t[i].s) == LITRYN_OK);
        CHECK(session_trust(t[i].s, ++t[i].sequence));
        const litryn_result prepared = litryn_editor_session_prepare(t[i].s, &t[i].report);
        const litryn_live_report *r = &t[i].report;
        if (prepared != LITRYN_OK || r->phase != LITRYN_LIVE_READY || r->status != LITRYN_OK)
        {
            fprintf(stderr, "open: result %d phase %d status %d hint %d at %zu\n", prepared,
                    r->phase, r->status, r->publishing_hint, r->native_origin_start);
        }
        CHECK(prepared == LITRYN_OK && r->phase == LITRYN_LIVE_READY && r->status == LITRYN_OK);
    }
    return true;
}

/* One command of `count` changes and its publication. */
static bool session_change(session *t, const litryn_editor_source_change *changes, size_t count)
{
    litryn_editor_command command = {.sequence = ++t->sequence,
                                     .revision = t->report.revision,
                                     .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                     .changes = changes,
                                     .count = count};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(t->s, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    const litryn_result prepared = litryn_editor_session_prepare(t->s, &t->report);
    if (prepared != LITRYN_OK || t->report.phase != LITRYN_LIVE_READY ||
        t->report.status != LITRYN_OK)
    {
        fprintf(stderr, "change \"%.*s\": result %d phase %d status %d\n", (int)changes->length,
                (const char *)changes->text, prepared, t->report.phase, t->report.status);
    }
    CHECK(prepared == LITRYN_OK && t->report.phase == LITRYN_LIVE_READY &&
          t->report.status == LITRYN_OK);
    return true;
}

/* `text` in place of `removed` bytes after the first `before` in both, each then as cold. */
static bool numbered_edit(session t[2], const char *before, size_t removed, const char *text)
{
    for (size_t i = 0; i < 2; ++i)
    {
        const size_t found = offset_of(t[i].s, before);
        CHECK(found != SIZE_MAX);
        const size_t at = found + strlen(before);
        CHECK(session_change(
            &t[i], &(litryn_editor_source_change){at, at + removed, text, strlen(text)}, 1));
        CHECK(proof_equals_cold(t[i].s, &t[i].report));
    }
    CHECK(t[0].report.page_passes == t[1].report.page_passes);
    return true;
}

static void numbered_close(session t[2])
{
    session_close(&t[0]);
    session_close(&t[1]);
}

#include "word_edge_checks.h"

/* A contents list's pages follow the edits of its text: letters, lines more, edits of two
 * paragraphs at once, a longer title, letters that move later headings over page breaks one by one,
 * notes, a change of face, and publications that stop before the last page; each as cold composes
 * it. */
static bool page_numbers_follow_edits(void)
{
    static const char head[] = "\\style(for: \\heading, font-size: 14pt)\n"
                               "\\document(width: 3in, height: 2in, margin: 0.25in)\n";
    static char text[65536];
    session t[2];

    size_t n = numbered_text(text, sizeof(text), head, "", 4);
    CHECK(n && numbered_open(t, text, n));
    CHECK(numbered_edit(t, "Below weir 2 the ri", 0, "i"));
    /* The first composition searches the paragraph edited alone: at the end of a page, and on the
     * next one, to which it goes with its heading. */
    CHECK(t[0].report.page_passes == 2 && t[0].report.page_pass_searches == 2);
    CHECK(numbered_edit(t, "Below weir 2 the ri", 1, ""));
    CHECK(numbered_edit(t, "Below weir 2", 0, " and the lock beside it and the old mill"));
    CHECK(numbered_edit(t, "Below weir 2", 0, "x"));
    CHECK(numbered_edit(t, "Part 2", 0, "x"));
    CHECK(numbered_edit(t, "Part 2x", 0, " and the long reach below the old mill and the lock"));
    CHECK(numbered_edit(t, "Below weir 3", 0, "x"));
    /* Two edits in one command, and two commands before one publication. */
    for (size_t i = 0; i < 2; ++i)
    {
        const size_t at[2] = {offset_of(t[i].s, "Below weir 0") + 5,
                              offset_of(t[i].s, "Below weir 1") + 5};
        const litryn_editor_source_change changes[2] = {{at[0], at[0], "x", 1},
                                                        {at[1], at[1], "y", 1}};
        CHECK(session_change(&t[i], changes, 2) && proof_equals_cold(t[i].s, &t[i].report));
        for (size_t k = 0; k < 2; ++k)
        {
            CHECK(type_unpublished(
                &t[i], offset_of(t[i].s, k ? "Below weir 3" : "Below weir 2") + 5, "z"));
        }
        CHECK(litryn_editor_session_prepare(t[i].s, &t[i].report) == LITRYN_OK &&
              t[i].report.phase == LITRYN_LIVE_READY && t[i].report.status == LITRYN_OK);
        CHECK(proof_equals_cold(t[i].s, &t[i].report));
    }
    numbered_close(t);

    /* Letter by letter over a line and more on pages of three lines, which moves later headings
     * over page breaks and their numbers from 9 to 10, and in a longer document from 99 to 100. */
    static const char tiny[] = "\\style(for: \\heading, font-size: 14pt)\n"
                               "\\document(width: 2in, height: 1.2in, margin: 0.25in)\n";
    static const char gauge[] = "The gauge is old and reads the river's height at the bridge.\n\n";
    static const char typed[] = "and the long bars stand clear ";

    static const struct
    {
        unsigned chapters, gauges;
        const char *at, *from, *to;
    } sweeps[] = {{3, 2, "Below weir 0 ", "\t9", "\t10"},
                  {25, 1, "Below weir 1 ", "\t99", "\t100"}};

    for (size_t k = 0; k < sizeof(sweeps) / sizeof(*sweeps); ++k)
    {
        char before[sizeof(gauge) * 2] = "";
        for (unsigned g = 0; g < sweeps[k].gauges; ++g)
        {
            strcat(before, gauge);
        }
        n = numbered_text(text, sizeof(text), tiny, before, sweeps[k].chapters);
        CHECK(n && numbered_open(t, text, n));
        CHECK(facts_contain(&t[0], sweeps[k].from) && !facts_contain(&t[0], sweeps[k].to));
        char at[sizeof(typed) + 16];
        strcpy(at, sweeps[k].at);
        for (size_t i = 0; i < sizeof(typed) - 1; ++i)
        {
            const char letter[2] = {typed[i], 0};
            CHECK(numbered_edit(t, at, 0, letter));
            strcat(at, letter);
        }
        CHECK(facts_contain(&t[0], sweeps[k].to));
        numbered_close(t);
    }

    /* A note, whose height moves the text when its body takes another line, and a page number in
     * the text's own words. */
    n = numbered_text(text, sizeof(text), head, "The gauge\\footnote{Read daily.} is old.\n\n", 3);
    CHECK(n && numbered_open(t, text, n));
    CHECK(numbered_edit(t, "The ga", 0, "x"));
    CHECK(numbered_edit(t, "Read da", 0, "x"));
    CHECK(numbered_edit(t, "Read da", 0,
                        " at the bridge and the weir and the old mill and the lock"));
    CHECK(numbered_edit(t, "Below weir 1", 0, "x"));
    numbered_close(t);
    n = numbered_text(text, sizeof(text), head, "This is page \\page-number.\n\n", 3);
    CHECK(n && numbered_open(t, text, n));
    CHECK(numbered_edit(t, "Below weir 1", 0, "x"));
    numbered_close(t);

    /* Columns of two measures: the lines of a paragraph are not the same wherever it stands. */
    n = (size_t)snprintf(
        text, sizeof(text),
        "\\story(s, through: [a, b]){\\contents(page-numbers: true)\n\n\\heading{One}\n\nBelow "
        "weir "
        "1 the river widens.\n\n\\heading{Two}\n\nEnd.}\n\\page(p, size: a6){\\frame(a, x: 10mm, "
        "y: 10mm, width: 60mm, height: 20mm)}\n\\page(q, size: a6){\\frame(b, x: 10mm, y: 10mm, "
        "width: 70mm, height: 100mm)}\n");
    CHECK(n < sizeof(text) && numbered_open(t, text, n));
    CHECK(numbered_edit(t, "Below weir 1", 0, "x"));
    numbered_close(t);

    n = numbered_text(text, sizeof(text), head, "", 3);
    CHECK(n && numbered_open(t, text, n));
    CHECK(numbered_edit(t, "Below weir 1", 0, " \\emph{and the bars}"));
    CHECK(numbered_edit(t, "Below weir 2", 0, "x"));

    /* After publications that stopped before their last page. */
    for (size_t i = 0; i < 2; ++i)
    {
        some_pages(&t[i].native.demand, 1);
        for (size_t k = 0; k < 2; ++k)
        {
            static const char *const words[2] = {
                " and the lock and the old mill and the long bars that stand clear", "x"};
            const size_t at = offset_of(t[i].s, "Below weir 0") + 12;
            const litryn_editor_source_change change = {at, at, words[k], strlen(words[k])};
            CHECK(session_change(&t[i], &change, 1));
        }
        t[i].native.demand.some = false;
    }
    CHECK(numbered_edit(t, "Below weir 2", 0, "x"));

    /* Each allocation of a letter at two carets failing in turn: a failed edit leaves the session
     * as it was, and the next publication is the cold one. */
    const size_t at[2] = {offset_of(t[0].s, "Below weir 1") + 5,
                          offset_of(t[0].s, "Below weir 2") + 5};
    const litryn_editor_source_change changes[2] = {{at[0], at[0], "y", 1}, {at[1], at[1], "y", 1}};
    const litryn_u64 revision = t[0].report.revision;
    size_t sites = 0;
    for (;; ++sites)
    {
        litryn_editor_command command = {.sequence = ++t[0].sequence,
                                         .revision = revision,
                                         .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                         .changes = changes,
                                         .count = 2};
        litryn_editor_receipt receipt;
        t[0].memory.fail_on_attempt = t[0].memory.attempts + 1 + sites;
        const size_t started = t[0].memory.attempts;
        const litryn_result r = litryn_editor_session_execute(t[0].s, &command, &receipt);
        const bool reached = t[0].memory.attempts >= started + 1 + sites;
        t[0].memory.fail_on_attempt = 0;
        CHECK(!t[0].memory.metadata_error);
        if (!reached || (r == LITRYN_OK && receipt.status == LITRYN_OK && receipt.update.committed))
        {
            CHECK(reached || (r == LITRYN_OK && receipt.status == LITRYN_OK));
            break;
        }
        CHECK(litryn_editor_session_state(t[0].s).revision == revision);
        CHECK(sites < 400000);
    }
    /* And of its publication: each failure publishes nothing, and then the next is the cold one. */
    size_t published = 0;
    for (;; ++published)
    {
        t[0].memory.fail_on_attempt = t[0].memory.attempts + 1 + published;
        const size_t started = t[0].memory.attempts;
        const litryn_result r = litryn_editor_session_prepare(t[0].s, &t[0].report);
        const bool reached = t[0].memory.attempts >= started + 1 + published;
        t[0].memory.fail_on_attempt = 0;
        CHECK(!t[0].memory.metadata_error);
        if (!reached)
        {
            CHECK(r == LITRYN_OK && t[0].report.phase == LITRYN_LIVE_READY &&
                  t[0].report.status == LITRYN_OK);
            break;
        }
        CHECK(published < 400000);
    }
    CHECK(proof_equals_cold(t[0].s, &t[0].report));
    numbered_close(t);
    CHECK(!t[0].memory.live_count && !t[0].memory.metadata_error);
    printf("page numbers: %zu allocation failures in the edit, %zu in its publication\n", sites,
           published);
    puts("PASS a contents list's pages follow the edits of its text, as cold composes them");
    return true;
}

/* The same edits on a retained (ON) and a verified (VERIFY) session: equal sections after each.
 * An edit inserts text before the first occurrence of `at`, or removes `text` found there. */
typedef struct pair_edit
{
    const char *at, *text;
    bool remove;
} pair_edit;

static bool pair_equal(const char *text, size_t n, const pair_edit *edits, size_t count)
{
    session pair[2] = {0};
    for (size_t i = 0; i < 2; ++i)
    {
        pair[i].native = session_native;
        pair[i].native.reuse_plans = true;
        pair[i].native.update_sections = true;
        pair[i].native.publication_reuse =
            i ? LITRYN_PUBLICATION_REUSE_VERIFY : LITRYN_PUBLICATION_REUSE_ON;
        pair[i].native.retention_allocator = litryn_allocator_system();
        pair[i].policy = session_policy();
        pair[i].policy.native = &pair[i].native;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&pair[i].memory), 8,
                                                      &pair[i].policy, text, n, NULL, 0, NULL,
                                                      &pair[i].s) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(pair[i].s, &pair[i].report) == LITRYN_OK &&
              pair[i].report.phase == LITRYN_LIVE_READY);
    }
    for (size_t e = 0; e < count; ++e)
    {
        litryn_vector whole[2] = {0};
        for (size_t i = 0; i < 2; ++i)
        {
            const size_t from = offset_of(pair[i].s, edits[e].at);
            CHECK(from != SIZE_MAX);
            const char *insert = edits[e].remove ? "" : edits[e].text;
            const litryn_editor_source_change change = {
                from, edits[e].remove ? from + strlen(edits[e].text) : from, insert,
                strlen(insert)};
            litryn_editor_command command = {.sequence = ++pair[i].sequence,
                                             .revision = pair[i].report.revision,
                                             .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                             .changes = &change,
                                             .count = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(pair[i].s, &command, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(pair[i].s, &pair[i].report) == LITRYN_OK &&
                  pair[i].report.phase == LITRYN_LIVE_READY);
            litryn_live_snapshot snap;
            CHECK(litryn_editor_session_snapshot(pair[i].s, &snap) == LITRYN_OK);
            CHECK(snapshot_whole(&snap, &whole[i]));
        }
        CHECK(whole[0].length == whole[1].length &&
              !memcmp(whole[0].data, whole[1].data, whole[0].length));
        litryn_vector_destroy(&whole[0]);
        litryn_vector_destroy(&whole[1]);
    }
    session_close(&pair[0]);
    session_close(&pair[1]);
    return true;
}

/* A paginate `a` with headings early and late (after ten paragraphs), then the given text. */
static size_t across_text(char *out, size_t cap, const char *after)
{
    size_t n =
        (size_t)snprintf(out, cap,
                         "\\style(for:\\heading,font-size:2em)\n\\document(size: a6, margin: "
                         "0.75in)\n\\paginate(a){\\heading(early, level: 1){Early}\n\n");
    for (unsigned i = 0; i < 10 && n < cap; ++i)
    {
        n += (size_t)snprintf(out + n, cap - n, "%s", SETTLE_PARAGRAPH);
    }
    if (n < cap)
    {
        n += (size_t)snprintf(out + n, cap - n,
                              "\\heading(late, level: 1){Late}\n\nAfter late.}\n%s", after);
    }
    return n < cap ? n : 0;
}

/* Page values read across stories (LANGUAGE §12): b reads where a's heading was set and its
 * own page, c a target on page 1. An edit that moves the heading changes b; one that moves
 * nothing keeps every story, each admitted with the pages it read; an edit in a retained story
 * takes its authority from a story recomposed with the same page table. Each is cold-equal, and
 * retained and verified sessions agree. */
static bool page_references_across_stories(void)
{
    static char text[8192];
    size_t n = across_text(text, sizeof(text),
                           "\\paginate(b,margin:0.75in){Late is on page \\ref(late, show: page); "
                           "this is page \\page-number.}\n"
                           "\\paginate(c,margin:0.75in){Early is on page \\ref(early, show: "
                           "page).\n\nDelta words.}\n");
    CHECK(n);
    session t;
    CHECK(session_open(&t, text, n, true, 0));
    CHECK(facts_contain(&t, "Late is on page 2; this is page 3.") &&
          facts_contain(&t, "Early is on page 1."));
    /* Five paragraphs more move the heading, b and c a page on. */
    size_t at = offset_of(t.s, "\\heading(late");
    for (unsigned i = 0; i < 5; ++i)
    {
        CHECK(session_edit(&t, at, at, SETTLE_PARAGRAPH));
    }
    CHECK(facts_contain(&t, "Late is on page 3; this is page 4.") &&
          facts_contain(&t, "Early is on page 1."));
    /* Text after the heading moves nothing: the last pass keeps every story, a composed by the
     * first, b and c with the pages they read (b's settled result kept beside its assumed one). */
    at = offset_of(t.s, "After late.");
    CHECK(session_edit(&t, at + 10, at + 10, ", and more"));
    WORK(0, 3);
    /* A retained story's edit: the reveal and the format read the story recomposed now. */
    const size_t from = offset_of(t.s, "Delta");
    litryn_editor_command command = {.revision = t.report.revision, .from = from, .to = from + 5};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_reveal(t.s, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.has_selection);
    command.sequence = ++t.sequence;
    command.kind = LITRYN_EDITOR_SET_FORMAT;
    command.wrapper = LITRYN_AUTHORED_WRAPPER_STRONG;
    command.wrapper_state = LITRYN_AUTHORED_EDIT_WRAPPER_ON;
    CHECK(litryn_editor_session_execute(t.s, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    CHECK(bytes_contain(t.s, "\\strong{Delta} words."));
    CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
          t.report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(t.s, &t.report));
    CHECK(facts_contain(&t, "Late is on page 3; this is page 4."));
    session_close(&t);
    CHECK(!t.memory.live_count && !t.memory.metadata_error);
    static const pair_edit edits[] = {
        {"\\heading(late",
         SETTLE_PARAGRAPH SETTLE_PARAGRAPH SETTLE_PARAGRAPH SETTLE_PARAGRAPH SETTLE_PARAGRAPH,
         false},
        {"After late.", "More. ", false},
        {"Delta", "Now ", false},
        {"More. ", "More. ", true}};
    CHECK(pair_equal(text, n, edits, sizeof(edits) / sizeof(edits[0])));

    /* The cost when many stories read a page other than 1, printed: each is composed with the
     * assumption and again with the settled value on every edit, wherever it is. */
    for (unsigned readers = 1; readers <= 16; readers *= 4)
    {
        char after[2048];
        size_t a = 0;
        for (unsigned r = 0; r < readers && a < sizeof(after); ++r)
        {
            a += (size_t)snprintf(
                after + a, sizeof(after) - a,
                "\\paginate(r%u,margin:0.75in){Late is on page \\ref(late, show: page).}\n", r);
        }
        CHECK(a < sizeof(after));
        const size_t m = across_text(text, sizeof(text), after);
        CHECK(m);
        CHECK(session_open(&t, text, m, true, 0));
        double times[5];
        for (size_t e = 0; e < 5; ++e)
        {
            const size_t place = offset_of(t.s, "After");
            const litryn_editor_source_change change = {place, place, "x", 1};
            litryn_editor_command typed = {.sequence = ++t.sequence,
                                           .revision = t.report.revision,
                                           .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                           .changes = &change,
                                           .count = 1};
            const double start = now_ms();
            CHECK(litryn_editor_session_execute(t.s, &typed, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
                  t.report.phase == LITRYN_LIVE_READY);
            times[e] = now_ms() - start;
        }
        for (size_t i = 1; i < 5; ++i)
        {
            for (size_t j = i; j && times[j - 1] > times[j]; --j)
            {
                const double swap = times[j];
                times[j] = times[j - 1];
                times[j - 1] = swap;
            }
        }
        printf("page references: %u reading stories, an edit elsewhere %.1f ms, %zu evaluated\n",
               readers, times[2], t.report.stories_evaluated);
        session_close(&t);
    }
    puts("PASS page values read across stories: kept where they hold, cold-equal, ON = VERIFY");
    return true;
}

static bool paragraph_boxes_invalidate(void)
{
    static const char text[] =
        "\\style(callout,fill:black,inset:(left:0.5in,top:6pt,right:0pt,bottom:0pt))\n"
        "\\paginate(a,margin:0.75in){Alpha words before the box.\n"
        "\n"
        "\\block(callout){The boxed paragraph has words enough to wrap over lines in its column, "
        "and a few more.}\n"
        "\n"
        "\\block(stroke:(top:black)){Ruled.}\n"
        "\n"
        "Omega.}\n"
        "\\paginate(b,margin:0.75in){Bravo words.}\n";
    session t;
    CHECK(session_open(&t, text, sizeof(text) - 1, true, 0));
    WORK(2, 0);
    CHECK(proof_equals_cold(t.s, &t.report));
    /* Its own story's other text: the other story stays retained. */
    size_t at = offset_of(t.s, "Omega");
    CHECK(session_edit(&t, at, at, "O"));
    WORK(1, 1);
    CHECK(proof_equals_cold(t.s, &t.report));
    /* The inset, in the style: its lines move, proved against a cold composition. */
    litryn_vector before = {0}, after = {0};
    CHECK(litryn_editor_session_facts(t.s, t.report.revision, t.report.publication,
                                      16 * 1024 * 1024, &before) == LITRYN_OK);
    at = offset_of(t.s, "left:0.5in");
    CHECK(session_edit(&t, at, at + 10, "left:0.25in"));
    WORK(1, 1);
    CHECK(litryn_editor_session_facts(t.s, t.report.revision, t.report.publication,
                                      16 * 1024 * 1024, &after) == LITRYN_OK);
    CHECK(before.length != after.length || memcmp(before.data, after.data, after.length));
    CHECK(proof_equals_cold(t.s, &t.report));
    /* The fill alone: painted anew (the facts hold every paint record), equal to cold. */
    litryn_vector_destroy(&before);
    before = after;
    after = (litryn_vector){0};
    at = offset_of(t.s, "fill:black");
    CHECK(session_edit(&t, at, at + 10, "fill:white"));
    CHECK(litryn_editor_session_facts(t.s, t.report.revision, t.report.publication,
                                      16 * 1024 * 1024, &after) == LITRYN_OK);
    CHECK(before.length == after.length && memcmp(before.data, after.data, after.length));
    CHECK(proof_equals_cold(t.s, &t.report));
    litryn_vector_destroy(&before);
    litryn_vector_destroy(&after);
    /* A \block's own box option is its story's text: that story alone recomposes. */
    at = offset_of(t.s, "stroke:(top:black)");
    CHECK(session_edit(&t, at, at + 18, "stroke:(top:black,bottom:black)"));
    WORK(1, 1);
    CHECK(proof_equals_cold(t.s, &t.report));
    session_close(&t);
    puts("PASS a box's inset recomposes its lines; its paint repaints as a cold open does");

    /* The editor's retained page paint: the same edits under verify, which paints every page
     * afresh, give the same sections byte for byte, the box's paint included. */
    session pair[2] = {0};
    for (size_t i = 0; i < 2; ++i)
    {
        pair[i].native = session_native;
        pair[i].native.reuse_plans = true;
        pair[i].native.update_sections = true;
        pair[i].native.publication_reuse =
            i ? LITRYN_PUBLICATION_REUSE_VERIFY : LITRYN_PUBLICATION_REUSE_ON;
        pair[i].native.retention_allocator = litryn_allocator_system();
        pair[i].policy = session_policy();
        pair[i].policy.native = &pair[i].native;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&pair[i].memory), 8,
                                                      &pair[i].policy, text, sizeof(text) - 1, NULL,
                                                      0, NULL, &pair[i].s) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(pair[i].s, &pair[i].report) == LITRYN_OK &&
              pair[i].report.phase == LITRYN_LIVE_READY);
    }

    static const struct
    {
        const char *from, *to;
    } edits[] = {{"fill:black", "fill:white"},
                 {"stroke:(top:black)", "stroke:(top:black,bottom:black)"},
                 {"left:0.5in", "left:0.25in"}};

    for (size_t e = 0; e < sizeof(edits) / sizeof(edits[0]); ++e)
    {
        litryn_vector whole[2] = {0};
        for (size_t i = 0; i < 2; ++i)
        {
            const size_t from = offset_of(pair[i].s, edits[e].from);
            CHECK(from != SIZE_MAX);
            const litryn_editor_source_change change = {from, from + strlen(edits[e].from),
                                                        edits[e].to, strlen(edits[e].to)};
            litryn_editor_command command = {.sequence = ++pair[i].sequence,
                                             .revision = pair[i].report.revision,
                                             .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                             .changes = &change,
                                             .count = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(pair[i].s, &command, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(pair[i].s, &pair[i].report) == LITRYN_OK &&
                  pair[i].report.phase == LITRYN_LIVE_READY);
            litryn_live_snapshot snap;
            CHECK(litryn_editor_session_snapshot(pair[i].s, &snap) == LITRYN_OK);
            CHECK(snapshot_whole(&snap, &whole[i]));
        }
        CHECK(whole[0].length == whole[1].length &&
              !memcmp(whole[0].data, whole[1].data, whole[0].length));
        litryn_vector_destroy(&whole[0]);
        litryn_vector_destroy(&whole[1]);
    }
    session_close(&pair[0]);
    session_close(&pair[1]);
    puts("PASS a box's paint in retained sections equals verify's, edit after edit");
    return true;
}

/* A length box-width stands at its paragraph's start edge (LANGUAGE §6): turning the
 * paragraph right to left, by its direction or its text, moves its rule to the column's right
 * edge, and back; each step's proof equals a cold open's, with and without reuse. */
static bool box_width_follows_direction(void)
{
    static const char text[] = "\\style(rule,stroke:(top:black),box-width:30mm)\n"
                               "\\paginate(a,margin:0.75in){Alpha words.\n"
                               "\n"
                               "\\block(rule){The ruled paragraph.}\n"
                               "\n"
                               "Omega.}\n";
    for (int reuse = 0; reuse < 2; ++reuse)
    {
        session t;
        CHECK(session_open(&t, text, sizeof(text) - 1, reuse, 0));
        CHECK(proof_equals_cold(t.s, &t.report));
        litryn_vector before = {0}, after = {0};
        CHECK(litryn_editor_session_facts(t.s, t.report.revision, t.report.publication,
                                          16 * 1024 * 1024, &before) == LITRYN_OK);
        size_t at = offset_of(t.s, "rule){") + 4;
        CHECK(session_edit(&t, at, at, ",direction:rtl"));
        CHECK(proof_equals_cold(t.s, &t.report));
        CHECK(litryn_editor_session_facts(t.s, t.report.revision, t.report.publication,
                                          16 * 1024 * 1024, &after) == LITRYN_OK);
        CHECK(before.length != after.length || memcmp(before.data, after.data, after.length));
        litryn_vector_destroy(&after);
        at = offset_of(t.s, ",direction:rtl");
        CHECK(session_edit(&t, at, at + 14, ""));
        CHECK(proof_equals_cold(t.s, &t.report));
        CHECK(litryn_editor_session_facts(t.s, t.report.revision, t.report.publication,
                                          16 * 1024 * 1024, &after) == LITRYN_OK);
        CHECK(before.length == after.length && !memcmp(before.data, after.data, after.length));
        litryn_vector_destroy(&after);
        /* Its text alone: a Hebrew paragraph reads right to left from its first strong letter.
         */
        at = offset_of(t.s, "The ruled paragraph.");
        CHECK(session_edit(&t, at, at + 20, "\xd7\x91\xd7\xa8\xd7\x95\xd7\x9b\xd7\x99\xd7\x9d"));
        CHECK(proof_equals_cold(t.s, &t.report));
        litryn_vector_destroy(&before);
        session_close(&t);
    }
    puts("PASS a length box-width follows its paragraph's direction, equal to cold");
    return true;
}

/* Tabs in a right-to-left paragraph (LANGUAGE §4, §6): turning a tabbed paragraph with a
 * decimal stop and a leader right to left, typing before its tab, giving it Hebrew text and
 * turning it back each compose, and each step's pages and proof equal a cold open's, with and
 * without reuse. */
static bool tabs_follow_direction(void)
{
    static const char text[] =
        "\\style(tabbed,tab-stops:[(at:1in,align:decimal),(at:end,align:end,leader:\". \")])\n"
        "\\paginate(a,margin:0.75in){Alpha words.\n"
        "\n"
        "\\block(tabbed){Fare\\tab 12.5\\tab Pier}\n"
        "\n"
        "Omega.}\n";
    for (int reuse = 0; reuse < 2; ++reuse)
    {
        session t;
        CHECK(session_open(&t, text, sizeof(text) - 1, reuse, 0));
        CHECK(equals_cold(t.s, &t.report) && proof_equals_cold(t.s, &t.report));
        size_t at = offset_of(t.s, "tabbed){") + 6;
        CHECK(session_edit(&t, at, at, ",direction:rtl"));
        CHECK(equals_cold(t.s, &t.report) && proof_equals_cold(t.s, &t.report));
        at = offset_of(t.s, "Fare") + 4;
        CHECK(session_edit(&t, at, at, " return"));
        CHECK(equals_cold(t.s, &t.report) && proof_equals_cold(t.s, &t.report));
        at = offset_of(t.s, "Fare return");
        CHECK(session_edit(&t, at, at + 11, "\xd7\x9e\xd7\x97\xd7\x99\xd7\xa8"));
        CHECK(equals_cold(t.s, &t.report) && proof_equals_cold(t.s, &t.report));
        at = offset_of(t.s, ",direction:rtl");
        CHECK(session_edit(&t, at, at + 14, ""));
        CHECK(equals_cold(t.s, &t.report) && proof_equals_cold(t.s, &t.report));
        session_close(&t);
    }
    puts("PASS tabs in a right-to-left paragraph compose under edits, equal to cold");
    return true;
}

/* Drop caps in a right-to-left paragraph (LANGUAGE §4, §6): giving a Hebrew paragraph a cap,
 * deepening it, typing before it (a new letter becomes the cap), setting the paragraph's direction,
 * giving it a Latin first word (its cap moving to the left edge), all Latin text and a Hebrew first
 * word again each compose, and
 * each step's pages and proof equal a cold open's, with and without reuse. */
static bool drop_caps_follow_direction(void)
{
    static const char text[] =
        "\\style(open,font-size:10pt)\n"
        "\\paginate(a,margin:0.75in){Alpha words.\n"
        "\n"
        "\\block(open){\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d \xd7\xa2\xd7\x9c \xd7\x94\xd7\xa0\xd7\x94"
        "\xd7\xa8 \xd7\x94\xd7\x92\xd7\x93\xd7\x95\xd7\x9c "
        "\xd7\x95\xd7\x94\xd7\xa9\xd7\xa7\xd7\x98 "
        "\xd7\x91\xd7\x91\xd7\x95\xd7\xa7\xd7\xa8 \xd7\x94\xd7\x9e\xd7\x95\xd7\xa7\xd7\x93\xd7\x9d "
        "\xd7\x9b\xd7\xa9\xd7\x94\xd7\xa2\xd7\xa8\xd7\xa4\xd7\x9c \xd7\xa2\xd7\x95\xd7\x9c\xd7\x94 "
        "\xd7\x9e\xd7\x9f \xd7\x94\xd7\x9e\xd7\x99\xd7\x9d "
        "\xd7\x95\xd7\x94\xd7\xa0\xd7\x94\xd7\xa8 "
        "\xd7\x9e\xd7\xa8\xd7\x90\xd7\x94 \xd7\x90\xd7\xaa \xd7\x9b\xd7\x9c "
        "\xd7\x90\xd7\xa8\xd7\x9b"
        "\xd7\x95.}\n"
        "\n"
        "Omega.}\n";
    for (int reuse = 0; reuse < 2; ++reuse)
    {
        session t;
        CHECK(session_open(&t, text, sizeof(text) - 1, reuse, 0));
        CHECK(equals_cold(t.s, &t.report) && proof_equals_cold(t.s, &t.report));
        size_t at = offset_of(t.s, "font-size:10pt");
        CHECK(session_edit(&t, at, at, "drop-cap:2,"));
        CHECK(equals_cold(t.s, &t.report) && proof_equals_cold(t.s, &t.report));
        at = offset_of(t.s, "drop-cap:2");
        CHECK(session_edit(&t, at + 9, at + 10, "3"));
        CHECK(equals_cold(t.s, &t.report) && proof_equals_cold(t.s, &t.report));
        at = offset_of(t.s, "open){") + 6;
        CHECK(session_edit(&t, at, at, "\xd7\x90"));
        CHECK(equals_cold(t.s, &t.report) && proof_equals_cold(t.s, &t.report));
        at = offset_of(t.s, "font-size:10pt");
        CHECK(session_edit(&t, at, at, "direction:rtl,"));
        CHECK(equals_cold(t.s, &t.report) && proof_equals_cold(t.s, &t.report));
        CHECK(session_edit(&t, at, at + 14, ""));
        CHECK(equals_cold(t.s, &t.report) && proof_equals_cold(t.s, &t.report));
        /* Its first word Latin (four letters for the five of the Hebrew word): it reads left to
         * right, its cap at the left edge. */
        at = offset_of(t.s, "open){") + 6;
        CHECK(session_edit(&t, at, at + 5, "Once"));
        CHECK(equals_cold(t.s, &t.report) && proof_equals_cold(t.s, &t.report));
        /* All its text Latin, then Hebrew again. */
        CHECK(session_edit(&t, at, position_of(t.s, ".}\n\nOmega"),
                           "Once the mist lifts off the water the river shows its whole length "
                           "from the weir to the sea wall"));
        CHECK(equals_cold(t.s, &t.report) && proof_equals_cold(t.s, &t.report));
        CHECK(session_edit(&t, at, at + 4, "\xd7\x90\xd7\x91"));
        CHECK(equals_cold(t.s, &t.report) && proof_equals_cold(t.s, &t.report));
        session_close(&t);
    }
    puts("PASS drop caps in a right-to-left paragraph compose under edits, equal to cold");
    return true;
}

/* LANGUAGE §7 under edits: a paragraph an edit moves to or from a column's or a page's top
 * loses or regains its space-before, the page break keeps it, a box keeps its top inset; reused
 * plans always equal a cold composition, the editing index and inspection included. */
static bool region_tops_follow_edits(void)
{
    static const char text[] =
        "\\style(gap,space-before:14pt,space-after:10pt)\n"
        "\\style(opener,base:gap,break-before:page)\n"
        "\\style(boxed,base:gap,fill:black,inset:(top:6pt,right:0pt,bottom:0pt,left:0pt))\n"
        "\\paginate(a,width:3in,height:2in,margin:0.25in,columns:2,gutter:0.2in){"
        "\\block(gap){Alpha opens the first column.}\n"
        "\n"
        "\\block(gap){Bravo follows it.}\n"
        "\n"
        "\\block(gap){Charlie is next in line.}\n"
        "\n"
        "\\block(boxed){Delta sits in a box.}\n"
        "\n"
        "\\block(gap){Echo comes after the box.}\n"
        "\n"
        "\\block(opener){Foxtrot opens a page.}\n"
        "\n"
        "\\block(gap){Golf closes the text.}}\n";
    session t;
    CHECK(session_open(&t, text, sizeof(text) - 1, true, 0));
    CHECK(equals_cold(t.s, &t.report));
    CHECK(proof_equals_cold(t.s, &t.report));
    /* Lengthen, then shorten, the first paragraph: every later one moves across column tops. */
    static const char *const words[] = {" more words to fill a line", " and more again for another",
                                        " and a third line of words"};
    size_t at = offset_of(t.s, " opens the first column");
    for (size_t i = 0; i < sizeof(words) / sizeof(*words); ++i)
    {
        CHECK(session_edit(&t, at, at, words[i]));
        CHECK(proof_equals_cold(t.s, &t.report));
    }
    for (size_t i = sizeof(words) / sizeof(*words); i > 0; --i)
    {
        at = offset_of(t.s, words[i - 1]);
        CHECK(at != SIZE_MAX && session_edit(&t, at, at + strlen(words[i - 1]), ""));
        CHECK(proof_equals_cold(t.s, &t.report));
    }
    /* The spacing itself, and the page break: each publication equals a cold one. */
    at = offset_of(t.s, "space-before:14pt");
    CHECK(session_edit(&t, at, at + 17, "space-before:40pt"));
    at = offset_of(t.s, "break-before:page");
    CHECK(session_edit(&t, at, at + 17, "break-before:column"));
    CHECK(session_edit(&t, at, at + 19, "break-before:page"));
    session_close(&t);
    puts("PASS region tops under edits: before-space dropped and regained, equal to cold");
    return true;
}

/* A paginate starts on a new page (LANGUAGE §7): its first paragraph keeps its space-before
 * at the top of its first page, while a paragraph starting a later column or page drops it. The
 * same 26pt lines stand 3pt (178956971) lower on the opening top than on the later one. */
static bool paginate_opening_tops(void)
{
    for (unsigned columns = 1; columns <= 2; ++columns)
    {
        char text[1024];
        const int n =
            snprintf(text, sizeof(text),
                     "\\style(base,leading:26pt,space-before:3pt,space-after:0pt,composer:line)\n"
                     "\\paginate(t,width:8in,height:2.5in,margin:0.5in,columns:%u,gutter:0.5in){"
                     "\\block(base){A\\newline()A\\newline()A\\newline()A}\n"
                     "\n"
                     "\\block(base){E}}\n",
                     columns);
        CHECK(n > 0 && (size_t)n < sizeof(text));
        session t;
        CHECK(session_open(&t, text, (size_t)n, true, 0));
        litryn_live_snapshot snap;
        litryn_inspection_view v;
        litryn_inspection_work w;
        CHECK(litryn_editor_session_snapshot(t.s, &snap) == LITRYN_OK && snap.inspection &&
              litryn_native_inspection_get(snap.inspection, &v, &w) == LITRYN_OK && v.region_count);
        /* The first line's first region against the last line's. */
        litryn_inspection_region first, last;
        CHECK(litryn_native_inspection_region(snap.inspection, 0, &first) == LITRYN_OK);
        last = first;
        for (size_t i = 0; i < v.region_count; ++i)
        {
            litryn_inspection_region r;
            CHECK(litryn_native_inspection_region(snap.inspection, i, &r) == LITRYN_OK);
            if (r.line < first.line || (r.line == first.line && r.left < first.left))
                first = r;
            if (r.line > last.line || (r.line == last.line && r.left < last.left))
                last = r;
        }
        if (first.top - last.top != 178956971 || v.pages != (columns == 1 ? 2u : 1u))
            fprintf(
                stderr, "paginate tops, %u columns, %zu pages: first %lld on %u, last %lld on %u\n",
                columns, v.pages, (long long)first.top, first.page, (long long)last.top, last.page);
        CHECK(first.top - last.top == 178956971 && v.pages == (columns == 1 ? 2u : 1u) &&
              last.page == (columns == 1 ? 1u : 0u) && (columns == 1 || last.left > first.left));
        session_close(&t);
    }
    puts("PASS a paginate's first page keeps its opening space-before; later columns and pages "
         "drop it");
    return true;
}

/* The lines on page `page` (SIZE_MAX: the last) of a session's publication, in its first column
 * and in later ones, by the inspection's cells, and the page count. */
static bool page_columns(session *t, size_t page, size_t *first, size_t *later, size_t *pages)
{
    litryn_live_snapshot snap;
    litryn_inspection_view v;
    litryn_inspection_work w;
    CHECK(litryn_editor_session_snapshot(t->s, &snap) == LITRYN_OK && snap.inspection &&
          litryn_native_inspection_get(snap.inspection, &v, &w) == LITRYN_OK && v.region_count &&
          v.pages);
    *pages = v.pages;
    *first = *later = 0;
    const size_t shown = page == SIZE_MAX ? v.pages - 1 : page;
    /* A line whose first cell is left of the middle of the page's cells is in the first column. */
    litryn_i64 least = INT64_MAX, most = INT64_MIN;
    for (size_t pass = 0; pass < 2; ++pass)
    {
        size_t line = SIZE_MAX;
        for (size_t i = 0; i < v.region_count; ++i)
        {
            litryn_inspection_region r;
            CHECK(litryn_native_inspection_region(snap.inspection, i, &r) == LITRYN_OK);
            if (r.page != shown || r.kind != LITRYN_INSPECTION_CELL)
                continue;
            if (!pass)
            {
                least = r.left < least ? r.left : least;
                most = r.left > most ? r.left : most;
            }
            else if (r.line != line)
            {
                line = r.line;
                ++*(r.left - least <= (most - least) / 2 ? first : later);
            }
        }
    }
    return true;
}

/* `column-balance` (LANGUAGE §5) under edits: a paginate's last page sets its lines in even
 * columns, 2 and 2, then 3 and 2 with a line more; turned off they all stand in its first column.
 * Twelve lines more add a third page: the second is full again, 6 and 6, the third balances, and
 * taking them away gives the two pages back. Every publication equals a cold one, its proof
 * included: the flag is part of the story's key. */
static bool balanced_columns_follow_edits(void)
{
    static const char text[] =
        "\\style(base,leading:18pt,space-before:0pt,space-after:0pt,composer:line)\n"
        "\\paginate(a,width:3in,height:2.1in,margin:0.25in,columns:2,gutter:0.2in,"
        "column-balance:true){"
        "\\block(base){A\\newline()B\\newline()C\\newline()D\\newline()E\\newline()F\\newline()"
        "G\\newline()H\\newline()I\\newline()J\\newline()K\\newline()L\\newline()"
        "M\\newline()N\\newline()O\\newline()P}}\n";
    session t;
    CHECK(session_open(&t, text, sizeof(text) - 1, true, 0));
    CHECK(equals_cold(t.s, &t.report));
    CHECK(proof_equals_cold(t.s, &t.report));

    static const char twelve[] = "\\newline()X\\newline()X\\newline()X\\newline()X\\newline()X"
                                 "\\newline()X\\newline()X\\newline()X\\newline()X\\newline()X"
                                 "\\newline()X\\newline()X";
    char grown[256];
    snprintf(grown, sizeof(grown), "\\newline()Q%s", twelve);

    static const struct
    {
        const char *from, *to;
        size_t first, later, pages;
    } steps[] = {{NULL, NULL, 2, 2, 2},
                 {"column-balance:true", "column-balance:false", 4, 0, 2},
                 {"column-balance:false", "column-balance:true", 2, 2, 2},
                 {"\\newline()P", "\\newline()P\\newline()Q", 3, 2, 2},
                 {"\\newline()Q", NULL, 3, 2, 3},
                 {NULL, "\\newline()Q", 3, 2, 2},
                 {",column-balance:true", "", 5, 0, 2}};

    for (size_t k = 0; k < sizeof(steps) / sizeof(*steps); ++k)
    {
        const char *from = k == 5 ? grown : steps[k].from;
        const char *to = k == 4 ? grown : steps[k].to;
        if (from)
        {
            const size_t at = offset_of(t.s, from);
            CHECK(at != SIZE_MAX && session_edit(&t, at, at + strlen(from), to));
            CHECK(proof_equals_cold(t.s, &t.report));
        }
        size_t first = 0, later = 0, pages = 0;
        CHECK(page_columns(&t, SIZE_MAX, &first, &later, &pages));
        if (first != steps[k].first || later != steps[k].later || pages != steps[k].pages)
            fprintf(stderr, "balanced columns step %zu: %zu and %zu lines on page %zu\n", k, first,
                    later, pages);
        CHECK(first == steps[k].first && later == steps[k].later && pages == steps[k].pages);
        if (pages == 3)
        {
            /* The page before the last is full: only the last balances. */
            CHECK(page_columns(&t, 1, &first, &later, &pages) && first == 6 && later == 6);
        }
    }
    session_close(&t);
    puts("PASS balanced columns under edits: the last page's columns even, off and on, a page "
         "more and less, equal to cold");
    return true;
}

/* A balanced page holding a short paragraph's drop cap, a box's top inset and a list's marker:
 * all of it fits the first column, and balanced the cap's paragraph keeps its missing lines there
 * while the box, its inset kept at the next column's top, and the list stand in the second; with
 * the option off all of it stands in the first column. Each publication equals a cold one. */
static bool balanced_columns_mixed(void)
{
    static const char text[] =
        "\\style(base,leading:18pt,space-before:4pt,space-after:0pt,composer:line)\n"
        "\\style(capped,base:base,drop-cap:3)\n"
        "\\style(boxed,base:base,fill:(r:220,g:220,b:220),inset:(top:6pt))\n"
        "\\paginate(a,width:3in,height:2.6in,margin:0.25in,columns:2,gutter:0.2in,"
        "column-balance:true){"
        "\\block(capped){Short.}\n"
        "\n"
        "\\block(boxed){Boxed.}\n"
        "\n"
        "\\block(base){\\list{\\item{One}}}}\n";
    session t;
    CHECK(session_open(&t, text, sizeof(text) - 1, true, 0));
    CHECK(equals_cold(t.s, &t.report));
    CHECK(proof_equals_cold(t.s, &t.report));
    size_t first = 0, later = 0, pages = 0;
    CHECK(page_columns(&t, SIZE_MAX, &first, &later, &pages));
    if (first != 1 || later < 2 || pages != 1)
        fprintf(stderr, "mixed balanced columns: %zu and %zu lines on page %zu\n", first, later,
                pages);
    CHECK(first == 1 && later >= 2 && pages == 1);
    const size_t at = offset_of(t.s, "column-balance:true");
    CHECK(at != SIZE_MAX && session_edit(&t, at, at + 19, "column-balance:false"));
    CHECK(proof_equals_cold(t.s, &t.report));
    CHECK(page_columns(&t, SIZE_MAX, &first, &later, &pages) && first >= 3 && !later && pages == 1);
    session_close(&t);
    puts("PASS balanced columns with a drop cap, a box's top inset and a list, equal to cold");
    return true;
}

/* A point lands on the line whose lane holds it (`split`, LANGUAGE §4): each split line's cell
 * is found at its own centre, and a point in the second lane level with the first lane's third
 * line, below the second lane's last, finds that last line, not the first lane's line beside it. */
static bool lane_points(session *t)
{
    litryn_live_snapshot snap;
    litryn_inspection_view v;
    litryn_inspection_work w;
    CHECK(litryn_editor_session_snapshot(t->s, &snap) == LITRYN_OK && snap.inspection &&
          litryn_native_inspection_get(snap.inspection, &v, &w) == LITRYN_OK);
    litryn_inspection_region cells[5];
    size_t found = 0;
    for (size_t i = 0; i < v.region_count && found < 5; ++i)
    {
        litryn_inspection_region r;
        CHECK(litryn_native_inspection_region(snap.inspection, i, &r) == LITRYN_OK);
        if (r.kind == LITRYN_INSPECTION_CELL && r.page == 0 && r.line == found + 1)
            cells[found++] = r; /* The lead paragraph's line is line 0. */
    }
    CHECK(found == 5 && cells[3].left > cells[2].right && cells[3].top == cells[0].top);
    for (size_t i = 0; i < 5; ++i)
    {
        const litryn_i64 x = (cells[i].left + cells[i].right) / 2;
        const litryn_i64 y = (cells[i].top + cells[i].bottom) / 2;
        litryn_i64 nx, ny;
        bool near;
        size_t work;
        CHECK(litryn_native_inspection_frame_nearest(snap.inspection, v.identity, SIZE_MAX, 0, x, y,
                                                     NULL, &nx, &ny, &near, &work) == LITRYN_OK &&
              near && nx == x && ny == y);
        size_t components[8], values[64];
        litryn_inspection_hit hit;
        CHECK(litryn_native_inspection_hit(snap.inspection, v.identity, 0, x, y,
                                           (litryn_inspection_scratch){values, 64}, components, 8,
                                           &hit) == LITRYN_OK &&
              hit.region_count);
        litryn_inspection_region at;
        CHECK(litryn_native_inspection_region(snap.inspection, hit.first_region, &at) ==
                  LITRYN_OK &&
              at.line == i + 1);
    }
    const litryn_i64 x = cells[4].left + 1;
    const litryn_i64 y = (cells[2].top + cells[2].bottom) / 2;
    litryn_i64 nx, ny;
    bool near;
    size_t work;
    CHECK(litryn_native_inspection_frame_nearest(snap.inspection, v.identity, SIZE_MAX, 0, x, y,
                                                 NULL, &nx, &ny, &near, &work) == LITRYN_OK &&
          near && nx == x && ny >= cells[4].top && ny <= cells[4].bottom);
    return true;
}

/* `split: n` (LANGUAGE §4) under edits: a paginate's split paragraph after a one-line lead fills
 * its lanes to the least band, 3 and 2 lines; a line more in the lead moves the band down (its
 * plan restored at the new place), three more push it past the page's foot, which its lanes fill
 * to, two rows, the last line split again on a second page; a line more makes 3 and 3; three lanes
 * fit two lines each, the first two lanes left of the body's middle; fifteen lines more fill the
 * first page's lanes to its end and continue, split again, on a second; taking them away and the
 * split off gives one column of lines over two pages, no keep moving a line. Points land on the
 * lane holding them; every publication equals a cold one, its proof included. */
static bool split_lanes_follow_edits(void)
{
    static const char text[] =
        "\\style(base,leading:18pt,space-before:0pt,space-after:0pt,composer:line,split:2,"
        "split-gutter:0.2in,orphans:0,widows:0)\n"
        "\\style(lead,leading:18pt,space-before:0pt,space-after:0pt,composer:line)\n"
        "\\paginate(a,width:3in,height:2.1in,margin:0.25in){\\block(lead){Lead}\n\n"
        "\\block(base){A\\newline()B\\newline()C\\newline()D\\newline()E}}\n";
    session t;
    CHECK(session_open(&t, text, sizeof(text) - 1, true, 0));
    CHECK(equals_cold(t.s, &t.report));
    CHECK(proof_equals_cold(t.s, &t.report));
    CHECK(lane_points(&t));
    static const char twelve[] = "\\newline()X\\newline()X\\newline()X\\newline()X\\newline()X"
                                 "\\newline()X\\newline()X\\newline()X\\newline()X\\newline()X"
                                 "\\newline()X\\newline()X";
    char grown[256];
    snprintf(grown, sizeof(grown), "\\newline()F%s\\newline()X\\newline()X\\newline()X", twelve);

    static const struct
    {
        const char *from, *to;
        size_t first, later, pages, page_first, page_later;
    } steps[] = {{NULL, NULL, 4, 2, 1, 0, 0},
                 /* The lead grows a line: the kept band moves down a line. */
                 {"{Lead}", "{Lead\\newline()More}", 5, 2, 1, 0, 0},
                 /* Two more: the band no longer fits and fills the page's foot, two rows. */
                 {"More}", "More\\newline()M\\newline()M}", 1, 0, 2, 6, 2},
                 {"{Lead\\newline()More\\newline()M\\newline()M}", "{Lead}", 4, 2, 1, 0, 0},
                 {"D\\newline()E", "D\\newline()DE\\newline()F", 4, 3, 1, 0, 0},
                 {"split:2", "split:3", 5, 2, 1, 0, 0},
                 {"\\newline()F", NULL, 4, 2, 2, 11, 5},
                 {NULL, "\\newline()F", 5, 2, 1, 0, 0},
                 {",split:3", "", 1, 0, 2, 6, 0},
                 {"\\newline()F", "\\newline()F\\newline()G", 2, 0, 2, 6, 0}};

    for (size_t k = 0; k < sizeof(steps) / sizeof(*steps); ++k)
    {
        const char *from = k == 7 ? grown : steps[k].from;
        const char *to = k == 6 ? grown : steps[k].to;
        if (from)
        {
            const size_t at = offset_of(t.s, from);
            CHECK(at != SIZE_MAX && session_edit(&t, at, at + strlen(from), to));
            CHECK(proof_equals_cold(t.s, &t.report));
        }
        size_t first = 0, later = 0, pages = 0;
        CHECK(page_columns(&t, SIZE_MAX, &first, &later, &pages));
        if (first != steps[k].first || later != steps[k].later || pages != steps[k].pages)
            fprintf(stderr, "split lanes step %zu: %zu and %zu lines on page %zu\n", k, first,
                    later, pages);
        CHECK(first == steps[k].first && later == steps[k].later && pages == steps[k].pages);
        if (pages == 2)
        {
            CHECK(page_columns(&t, 0, &first, &later, &pages) && first == steps[k].page_first &&
                  later == steps[k].page_later);
        }
    }
    session_close(&t);
    puts("PASS split lanes under edits: the least band, a line more, three lanes, a page more and "
         "less, split off; points land in their lanes; equal to cold");
    return true;
}

/* Lines' first cells on page `page` with distinct left edges: one per column or lane used. */
static bool distinct_lefts(session *t, size_t page, size_t *count)
{
    litryn_live_snapshot snap;
    litryn_inspection_view v;
    litryn_inspection_work w;
    CHECK(litryn_editor_session_snapshot(t->s, &snap) == LITRYN_OK && snap.inspection &&
          litryn_native_inspection_get(snap.inspection, &v, &w) == LITRYN_OK);
    litryn_i64 lefts[64];
    size_t n = 0, line = SIZE_MAX;
    for (size_t i = 0; i < v.region_count; ++i)
    {
        litryn_inspection_region r;
        CHECK(litryn_native_inspection_region(snap.inspection, i, &r) == LITRYN_OK);
        if (r.page != page || r.kind != LITRYN_INSPECTION_CELL || r.line == line)
            continue;
        line = r.line;
        size_t j = 0;
        while (j < n && lefts[j] != r.left)
            ++j;
        if (j == n)
        {
            CHECK(n < 64);
            lefts[n++] = r.left;
        }
    }
    *count = n;
    return true;
}

/* Columns, spans and lanes are any count (LANGUAGE §12 "Limits"): forty columns with a span of
 * twenty of them, and a paragraph split in twenty lanes on a second paginate's page, one line in
 * each lane, compose equal to a cold publication; changed to thirty lanes under edit, the same. */
static bool many_columns(void)
{
    static const char text[] =
        "\\style(base,leading:12pt,space-before:0pt,space-after:0pt,composer:line)\n"
        "\\paginate(a,width:44in,height:3in,margin:0.25in,columns:40,gutter:0.1in){"
        "\\block(base,span:20){Wide}\n\n\\block(base){A\\newline()B}}\n"
        "\\paginate(b,width:20in,height:3in,margin:0.25in){"
        "\\block(base,split:20,split-gutter:0.05in){1\\newline()2\\newline()3\\newline()"
        "4\\newline()5\\newline()6\\newline()7\\newline()8\\newline()9\\newline()10\\newline()"
        "11\\newline()12\\newline()13\\newline()14\\newline()15\\newline()16\\newline()"
        "17\\newline()18\\newline()19\\newline()20}}\n";
    session t;
    CHECK(session_open(&t, text, sizeof(text) - 1, true, 0));
    CHECK(equals_cold(t.s, &t.report));
    CHECK(proof_equals_cold(t.s, &t.report));
    /* The twenty lanes stand side by side, a line in each. */
    size_t lefts = 0;
    CHECK(distinct_lefts(&t, 1, &lefts) && lefts == 20);
    const size_t at = offset_of(t.s, "split:20");
    CHECK(at != SIZE_MAX && session_edit(&t, at, at + strlen("split:20"), "split:30"));
    CHECK(equals_cold(t.s, &t.report));
    CHECK(proof_equals_cold(t.s, &t.report));
    session_close(&t);
    puts("PASS many columns: forty columns with a span of twenty, twenty lanes then thirty, equal "
         "to cold");
    return true;
}

/* A point lands on the region holding it (`span`): in the span's right half, over the second
 * column, on the spanning line; in the second column below the span, on that band's line there,
 * not on the first column's line beside it. */
static bool span_points(session *t)
{
    litryn_live_snapshot snap;
    litryn_inspection_view v;
    litryn_inspection_work w;
    CHECK(litryn_editor_session_snapshot(t->s, &snap) == LITRYN_OK && snap.inspection &&
          litryn_native_inspection_get(snap.inspection, &v, &w) == LITRYN_OK);
    /* Each line's first cell, and the span's (line 4). */
    litryn_inspection_region cells[16];
    size_t count = 0;
    for (size_t i = 0; i < v.region_count && count < 16; ++i)
    {
        litryn_inspection_region r;
        CHECK(litryn_native_inspection_region(snap.inspection, i, &r) == LITRYN_OK);
        if (r.kind == LITRYN_INSPECTION_CELL && r.page == 0 && r.line == count)
            cells[count++] = r;
    }
    CHECK(count >= 9);
    const litryn_inspection_region span = cells[4];
    litryn_i64 right = 0;
    for (size_t i = 0; i < v.region_count; ++i)
    {
        litryn_inspection_region r;
        CHECK(litryn_native_inspection_region(snap.inspection, i, &r) == LITRYN_OK);
        if (r.kind == LITRYN_INSPECTION_CELL && r.line == 4 && r.right > right)
            right = r.right;
    }
    /* Past the span's last letter, over the second column: still the span's line. */
    const litryn_i64 x = cells[2].left + 1, y = (span.top + span.bottom) / 2;
    CHECK(x > right);
    litryn_i64 nx, ny;
    bool near;
    size_t work;
    CHECK(litryn_native_inspection_frame_nearest(snap.inspection, v.identity, SIZE_MAX, 0, x, y,
                                                 NULL, &nx, &ny, &near, &work) == LITRYN_OK &&
          near && ny == y && nx <= right);
    /* In the second column level with the band's first column's last line, below the second
     * column's own last: that column's last line. */
    const litryn_inspection_region below = cells[7], beside = cells[8];
    CHECK(below.left < beside.left);
    CHECK(litryn_native_inspection_frame_nearest(
              snap.inspection, v.identity, SIZE_MAX, 0, beside.left + 1,
              (cells[6].top + cells[6].bottom) / 2, NULL, &nx, &ny, &near, &work) == LITRYN_OK &&
          near && nx == beside.left + 1);
    return true;
}

/* `span` (LANGUAGE §4) under edits: a paginate of two columns with four lead lines, a span and
 * four more lines; the lead's band balances two and two above the span and the rest fill the band
 * below. A lead line more balances three and two; a second line in the span leaves the band below
 * one row and two lines go to a second page; taken away and the span made plain, the lines fill
 * the columns, no keep moving a line. Every publication equals a cold one, its proof included;
 * points land on the region holding them. */
static bool span_bands_follow_edits(void)
{
    static const char text[] =
        "\\style(base,leading:18pt,space-before:0pt,space-after:0pt,composer:line,orphans:0,"
        "widows:0)\n"
        "\\style(wide,base:base,span:all)\n"
        "\\paginate(a,width:3in,height:2.1in,margin:0.25in,columns:2,gutter:0.2in){"
        "\\block(base){L\\newline()L\\newline()L\\newline()L}\n\n\\block(wide){Span}\n\n"
        "\\block(base){M\\newline()M\\newline()M\\newline()M}}\n";
    session t;
    CHECK(session_open(&t, text, sizeof(text) - 1, true, 0));
    CHECK(equals_cold(t.s, &t.report));
    CHECK(proof_equals_cold(t.s, &t.report));
    CHECK(span_points(&t));

    static const struct
    {
        const char *from, *to;
        size_t first, later, pages, page_first, page_later;
    } steps[] = {{NULL, NULL, 6, 3, 1, 0, 0},
                 {"L}", "L\\newline()L}", 6, 4, 1, 0, 0},
                 {"{Span}", "{Span\\newline()Two}", 2, 0, 2, 6, 3},
                 {"{Span\\newline()Two}", "{Span}", 6, 4, 1, 0, 0},
                 {"\\block(wide){Span}", "\\block(base){Span}", 6, 4, 1, 0, 0},
                 {"\\block(base){Span}", "\\block(wide){Span}", 6, 4, 1, 0, 0}};

    for (size_t k = 0; k < sizeof(steps) / sizeof(*steps); ++k)
    {
        if (steps[k].from)
        {
            const size_t at = offset_of(t.s, steps[k].from);
            CHECK(at != SIZE_MAX && session_edit(&t, at, at + strlen(steps[k].from), steps[k].to));
            CHECK(proof_equals_cold(t.s, &t.report));
        }
        size_t first = 0, later = 0, pages = 0;
        CHECK(page_columns(&t, SIZE_MAX, &first, &later, &pages));
        if (first != steps[k].first || later != steps[k].later || pages != steps[k].pages)
            fprintf(stderr, "span bands step %zu: %zu and %zu lines on page %zu\n", k, first, later,
                    pages);
        CHECK(first == steps[k].first && later == steps[k].later && pages == steps[k].pages);
        if (pages == 2)
        {
            CHECK(page_columns(&t, 0, &first, &later, &pages) && first == steps[k].page_first &&
                  later == steps[k].page_later);
        }
    }
    session_close(&t);
    puts("PASS span bands under edits: a balanced band above the span, a lead line more, a span "
         "line more and a page more, the span plain and back; points land in their regions; "
         "equal to cold");
    return true;
}

/* Spanning chapter titles that start a page (`span` with `break-before: page`): the band before
 * one closes balanced on its page, and the title stands at the next page's top, keeping its
 * before-space as after any explicit page break. Lines added to the band, the title lengthened to
 * two lines, the break removed (the title follows the band, or the next page's top when it does
 * not fit) and restored: every publication equals a cold one, its proof included. */
static bool span_chapters_follow_edits(void)
{
    static const char text[] =
        "\\style(base,leading:18pt,space-before:0pt,space-after:0pt,composer:line)\n"
        "\\style(chapter,base:base,span:all,break-before:page,leading:24pt,space-before:12pt,"
        "space-after:6pt)\n"
        "\\paginate(a,width:3in,height:2.1in,margin:0.25in,columns:2,gutter:0.2in){"
        "\\block(chapter){One}\n\n\\block(base){L\\newline()L\\newline()L}\n\n"
        "\\block(chapter){Two}\n\n\\block(base){M\\newline()M\\newline()M}}\n";
    session t;
    CHECK(session_open(&t, text, sizeof(text) - 1, true, 0));
    CHECK(equals_cold(t.s, &t.report));
    CHECK(proof_equals_cold(t.s, &t.report));

    static const struct
    {
        const char *from, *to;
        size_t first, later, pages; /* On the first page. */
    } steps[] = {{NULL, NULL, 3, 1, 2},
                 {"L}", "L\\newline()L\\newline()L}", 4, 2, 2},
                 {"{Two}", "{Two\\newline()Again}", 4, 2, 2},
                 {"break-before:page,", "", 4, 2, 2},
                 {"space-before:12pt,", "break-before:page,space-before:12pt,", 4, 2, 2},
                 {"{Two\\newline()Again}", "{Two}", 4, 2, 2}};

    for (size_t k = 0; k < sizeof(steps) / sizeof(*steps); ++k)
    {
        if (steps[k].from)
        {
            const size_t at = offset_of(t.s, steps[k].from);
            CHECK(at != SIZE_MAX && session_edit(&t, at, at + strlen(steps[k].from), steps[k].to));
            CHECK(proof_equals_cold(t.s, &t.report));
        }
        size_t first = 0, later = 0, pages = 0;
        CHECK(page_columns(&t, 0, &first, &later, &pages));
        if (first != steps[k].first || later != steps[k].later || pages != steps[k].pages)
            fprintf(stderr, "span chapters step %zu: %zu and %zu lines on the first of %zu\n", k,
                    first, later, pages);
        CHECK(first == steps[k].first && later == steps[k].later && pages == steps[k].pages);
    }
    session_close(&t);
    puts("PASS spanning chapter titles under edits: the band before each closes balanced on its "
         "page, the title at the next page's top; equal to cold");
    return true;
}

/* The top of the first line on page `page` of a session's publication, by the inspection's cells.
 */
static bool first_top(session *t, size_t page, litryn_i64 *top)
{
    litryn_live_snapshot snap;
    litryn_inspection_view v;
    litryn_inspection_work w;
    CHECK(litryn_editor_session_snapshot(t->s, &snap) == LITRYN_OK && snap.inspection &&
          litryn_native_inspection_get(snap.inspection, &v, &w) == LITRYN_OK);
    bool found = false;
    for (size_t i = 0; i < v.region_count; ++i)
    {
        litryn_inspection_region r;
        CHECK(litryn_native_inspection_region(snap.inspection, i, &r) == LITRYN_OK);
        if (r.page == page && r.kind == LITRYN_INSPECTION_CELL && (!found || r.top < *top))
        {
            *top = r.top;
            found = true;
        }
    }
    return found;
}

/* A break ends a keep with next (LANGUAGE §7): a heading kept with a chapter title that starts a
 * page stays on its page, alone, and the title opens the next; the whole text is never overset. A
 * chain of headings stays together before the break; a break before a list item is its marker's,
 * a heading before the list stays too, and the item keeps its before-space at the page's top. Every
 * step's publication equals a cold one, its proof included. */
static bool breaks_end_keeps(void)
{
#define FIGURE \
    "\\figure(anchor:top){\\group(width:0.5in,height:0.3in,alt:\"x\"){\\mark}\n\\caption{A.}}\n\n"
    static const char text[] =
        "\\style(base,leading:18pt,space-before:0pt,space-after:0pt,composer:line)\n"
        "\\style(for: \\heading(level: 1),base:base,break-before:page)\n"
        "\\style(for: \\heading,base:base)\n"
        "\\style(item-page,break-before:page,space-before:12pt)\n"
        "\\paginate(a,width:3in,height:2.1in,margin:0.25in){"
        "\\heading(level: 3){Three}\n\n\\heading(level: 1){One}\n\nText.}\n";
    session t;
    CHECK(session_open(&t, text, sizeof(text) - 1, true, 0));
    CHECK(equals_cold(t.s, &t.report));
    CHECK(proof_equals_cold(t.s, &t.report));

    static const struct
    {
        const char *from, *to;
        size_t first, pages; /* Lines on the first page, and the page count. */
        bool object; /* An object at a column's edge, which the proof does not take: none. */
    } steps[] = {
        {NULL, NULL, 1, 2, false},
        {"{Three}\n\n", "{Three}\n\n\\heading(level: 2){Two}\n\n", 2, 2, false},
        {"\\heading(level: 1){One}\n\nText.",
         "\\list{\\item{a} \\item(style: item-page){b}}\n\n\\heading(level: 1){One}", 4, 3, false},
        {"{a}", "{ab}", 4, 3, false},
        {"\\item{ab} ", "", 2, 3, false},
        {"\\list{\\item(style: item-page){b}}\n\n", "", 2, 2, false},
        {"\\heading(level: 1){One}", FIGURE "\\heading(level: 1){One}", 5, 2, true},
        {"{Two}", "{Twos}", 5, 2, true},
        {FIGURE, "", 2, 2, false},
        {"break-before:page", "space-before:0pt", 3, 1, false},
    };

    for (size_t k = 0; k < sizeof(steps) / sizeof(*steps); ++k)
    {
        if (steps[k].from)
        {
            const size_t at = offset_of(t.s, steps[k].from);
            CHECK(at != SIZE_MAX && session_edit(&t, at, at + strlen(steps[k].from), steps[k].to));
            CHECK(steps[k].object ? equals_cold(t.s, &t.report)
                                  : proof_equals_cold(t.s, &t.report));
        }
        size_t first = 0, later = 0, pages = 0;
        CHECK(page_columns(&t, 0, &first, &later, &pages));
        if (first + later != steps[k].first || pages != steps[k].pages)
            fprintf(stderr, "breaks and keeps step %zu: %zu lines on the first of %zu\n", k,
                    first + later, pages);
        CHECK(first + later == steps[k].first && pages == steps[k].pages);
        if (k == 4)
        {
            /* The item opening page 2 keeps its 12pt before-space, as the chapter title opening
             * page 3 keeps its none. */
            litryn_i64 item = 0, title = 0;
            CHECK(first_top(&t, 1, &item) && first_top(&t, 2, &title) && item > title);
        }
    }
    session_close(&t);
#undef FIGURE
    puts("PASS a break ends a keep with next: the heading before a chapter that starts a page "
         "stays, a list item's break is its marker's; equal to cold");
    return true;
}

/* A maths face for every session opened from here on, and the cold ones: until session_native is
 * *saved again. */
static bool give_maths_face(litryn_live_native_policy *saved)
{
    static unsigned char stix[1u << 20];
    size_t length = 0;
    CHECK(read_file("dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf", stix, sizeof(stix),
                    &length));
    *saved = session_native;
    session_native.math_font = (litryn_font_resource){.bytes = stix, .length = length};
    return true;
}

/* A page's lines in order: each one's left edge, its cells, and whether its last cell is generated
 * (an automatic hyphen). */
typedef struct
{
    litryn_i64 left;
    size_t cells;
    bool hyphen;
} page_line;

static bool page_lines(session *t, size_t page, page_line *lines, size_t capacity, size_t *count)
{
    litryn_live_snapshot snap;
    litryn_inspection_view v;
    litryn_inspection_work w;
    CHECK(litryn_editor_session_snapshot(t->s, &snap) == LITRYN_OK && snap.inspection &&
          litryn_native_inspection_get(snap.inspection, &v, &w) == LITRYN_OK);
    size_t n = 0, line = SIZE_MAX;
    for (size_t i = 0; i < v.region_count; ++i)
    {
        litryn_inspection_region r;
        CHECK(litryn_native_inspection_region(snap.inspection, i, &r) == LITRYN_OK);
        if (r.page != page || r.kind != LITRYN_INSPECTION_CELL)
            continue;
        if (r.line != line)
        {
            CHECK(n < capacity);
            line = r.line;
            lines[n++] = (page_line){.left = r.left};
        }
        ++lines[n - 1].cells;
        lines[n - 1].hyphen = r.layout_generated;
    }
    *count = n;
    return true;
}

/* `balance-lines` (LANGUAGE §6) under edits: a heading's built-in look balances its two lines, so
 * its first stands short; written false, the first line fills and one word stands on the second.
 * Balanced, a heading whose two lines unbalanced end at a hyphen moves the word whole; a one-line
 * heading is unchanged. Each publication equal to cold, its proof included. */
static bool balanced_lines_follow_edits(void)
{
    static const char text[] = "\\style(for:\\heading,font-size:2em)\n"
                               "\\paginate(a,width:3in,height:3in,margin:0.25in){"
                               "\\heading{Notes for Visiting Skippers}\n\nShort.}\n";
    session t;
    CHECK(session_open(&t, text, sizeof(text) - 1, true, 0));
    CHECK(equals_cold(t.s, &t.report));

    static const struct
    {
        const char *from, *to;
        size_t lines, first; /* The heading's lines, and its first line's cells. */
    } steps[] = {
        {NULL, NULL, 2, 9},
        {"\\heading{", "\\heading(balance-lines: false){", 2, 18},
        {"(balance-lines: false)", "", 2, 9},
        {"Visiting Skippers", "Skippers", 2, 9},
        {"\\heading{", "\\heading(balance-lines: false){", 2, 15},
        {"Skippers}", "Ships}", 1, 15},
        {"(balance-lines: false)", "", 1, 15},
    };

    for (size_t k = 0; k < sizeof(steps) / sizeof(*steps); ++k)
    {
        if (steps[k].from)
        {
            const size_t at = offset_of(t.s, steps[k].from);
            CHECK(at != SIZE_MAX && session_edit(&t, at, at + strlen(steps[k].from), steps[k].to));
            CHECK(proof_equals_cold(t.s, &t.report));
        }
        page_line lines[16];
        size_t n = 0;
        CHECK(page_lines(&t, 0, lines, 16, &n));
        if (n != steps[k].lines + 1 || lines[0].cells != steps[k].first)
            fprintf(stderr, "balance step %zu: %zu lines, the first of %zu cells\n", k, n,
                    lines[0].cells);
        CHECK(n == steps[k].lines + 1 && lines[0].cells == steps[k].first);
    }
    session_close(&t);
    puts("PASS balance-lines under edits: a heading's two lines balanced by its built-in look, "
         "unbalanced written false, a one-line heading unchanged; equal to cold");
    return true;
}

/* Orphans and widows are 2 unless written (LANGUAGE §6), under edits: a paragraph that would leave
 * one line at a column's foot opens the next column; `orphans: 0` lets that line stay, `orphans: 2`
 * written is the default. A three-line paragraph after one line would leave one line alone at the
 * next column's top: it opens that column whole, and `widows: 0` lets the line go on alone. Each
 * publication equal to cold, its proof included. */
static bool orphans_and_widows_default(void)
{
    static const char text[] =
        "\\style(base,leading:18pt,space-before:0pt,space-after:0pt)\n"
        "\\paginate(a,width:4in,height:1.4in,margin:0.25in,columns:2,gutter:0.25in){"
        "\\block(base){One.}\n\n\\block(base){Two.}\n\n\\block(base){Three three three three "
        "three three three three three.}}\n";
    session t;
    CHECK(session_open(&t, text, sizeof(text) - 1, true, 0));
    CHECK(equals_cold(t.s, &t.report));

    static const struct
    {
        const char *from, *to;
        size_t first, later;
    } steps[] = {
        {NULL, NULL, 2, 3},
        {"space-after:0pt)", "space-after:0pt,orphans:0)", 3, 2},
        {"orphans:0", "orphans:2", 2, 3},
        {"\\block(base){Two.}\n\n", "", 1, 3},
        {"orphans:2", "widows:0", 3, 1},
        {",widows:0", "", 1, 3},
    };

    for (size_t k = 0; k < sizeof(steps) / sizeof(*steps); ++k)
    {
        if (steps[k].from)
        {
            const size_t at = offset_of(t.s, steps[k].from);
            CHECK(at != SIZE_MAX && session_edit(&t, at, at + strlen(steps[k].from), steps[k].to));
            CHECK(proof_equals_cold(t.s, &t.report));
        }
        size_t first = 0, later = 0, pages = 0;
        CHECK(page_columns(&t, 0, &first, &later, &pages));
        if (first != steps[k].first || later != steps[k].later)
            fprintf(stderr, "orphans step %zu: %zu and %zu lines\n", k, first, later);
        CHECK(first == steps[k].first && later == steps[k].later);
    }
    session_close(&t);
    puts("PASS orphans and widows 2 unless written, 0 turning them off, under edits; equal to "
         "cold");
    return true;
}

#define TIDE_TEXT \
    "The tide tables for the year are pinned beside the harbour office door, and every " \
    "skipper is expected to consult them before sailing. The flood reaches the outer bar " \
    "nearly an hour before it reaches the inner quay, so a vessel leaving on the ebb must " \
    "allow for the difference. "

/* A widow takes lines from the column before it (LANGUAGE §6), never moving its paragraph: two
 * columns six lines high, a one-line paragraph and a long one. The long one starts beside the
 * first, its last line alone on the third page's top until the second page's last column ends a
 * line early, so it has two; `widows: 0` lets the line stand alone, and the default takes the
 * line again. One-line frames and a path keep no orphans or widows: each holds its line, nothing
 * overset. Each publication equal to cold, its proof included. */
static bool widows_end_a_column_early(void)
{
    static const char text[] = "\\document(orphans:2)\n"
                               "\\paginate(a,width:4in,height:1.6in,margin:0.2in,columns:2){Short "
                               "one.\n\n" TIDE_TEXT TIDE_TEXT "}\n";
    session t;
    CHECK(session_open(&t, text, sizeof(text) - 1, true, 0));
    CHECK(equals_cold(t.s, &t.report));
    CHECK(proof_equals_cold(t.s, &t.report));

    static const struct
    {
        const char *from, *to;
        size_t pages, first[3], later[3];
    } steps[] = {
        {NULL, NULL, 3, {5, 6, 2}, {6, 5, 0}},
        {"orphans:2)", "orphans:2,widows:0)", 3, {5, 6, 1}, {6, 6, 0}},
        {",widows:0", "", 3, {5, 6, 2}, {6, 5, 0}},
    };

    for (size_t k = 0; k < sizeof(steps) / sizeof(*steps); ++k)
    {
        if (steps[k].from)
        {
            const size_t at = offset_of(t.s, steps[k].from);
            CHECK(at != SIZE_MAX && session_edit(&t, at, at + strlen(steps[k].from), steps[k].to));
            CHECK(proof_equals_cold(t.s, &t.report));
        }
        for (size_t page = 0; page < steps[k].pages; ++page)
        {
            size_t first = 0, later = 0, pages = 0;
            CHECK(page_columns(&t, page, &first, &later, &pages));
            if (pages != steps[k].pages || first != steps[k].first[page] ||
                later != steps[k].later[page])
                fprintf(stderr, "widows step %zu page %zu of %zu: %zu and %zu lines\n", k, page,
                        pages, first, later);
            CHECK(pages == steps[k].pages && first == steps[k].first[page] &&
                  later == steps[k].later[page]);
        }
    }
    session_close(&t);

    /* Three frames a line high, a path and a frame, through which one story runs: placed as with no
     * keeps at all, a line in each small frame and on the path. */
#define SMALL(keeps) \
    keeps "\\page(p,width:4in,height:6in){\\frame(a,x:0.5in,y:0.5in,width:3in,height:0.2in)" \
          "\\frame(b,x:0.5in,y:1in,width:3in,height:0.2in)" \
          "\\frame(c,x:0.5in,y:1.5in,width:3in,height:0.2in)" \
          "\\frame(d,x:0.5in,y:2in,along:\\ellipse(width:3in,height:1.5in))" \
          "\\frame(e,x:0.5in,y:4in,width:3in,height:1.5in)}\n" \
          "\\story(s,through:[a,b,c,d,e]){" TIDE_TEXT "}\n"
    static const char small[] = SMALL(""), none[] = SMALL("\\document(orphans:0,widows:0)\n");
#undef SMALL
    page_line kept[32], bare[32];
    size_t n = 0, m = 0;
    CHECK(session_open(&t, small, sizeof(small) - 1, true, 0));
    CHECK(equals_cold(t.s, &t.report));
    CHECK(page_lines(&t, 0, kept, 32, &n));
    session_close(&t);
    CHECK(session_open(&t, none, sizeof(none) - 1, true, 0));
    CHECK(page_lines(&t, 0, bare, 32, &m));
    session_close(&t);
    if (n != m || n < 4)
        fprintf(stderr, "small frames: %zu lines, %zu with no keeps\n", n, m);
    CHECK(n == m && n >= 4);
    for (size_t i = 0; i < n; ++i)
    {
        CHECK(kept[i].left == bare[i].left && kept[i].cells == bare[i].cells &&
              kept[i].hyphen == bare[i].hyphen);
    }
    puts("PASS widows take a line from the column before, never moving the paragraph; frames and "
         "paths too small for a keep each hold their line; equal to cold");
    return true;
}

#undef TIDE_TEXT

#define ACROSS_TEXT \
    "Navigational considerations surrounding intertidal anchorages necessitate extraordinary " \
    "circumspection; harbourmasters' recommendations, notwithstanding contemporary " \
    "instrumentation, emphasise unquestionable responsibilities concerning approaching vessels, " \
    "particularly throughout unpredictable meteorological circumstances, when established " \
    "characteristically conservative procedures become indispensable."

/* Whether page `page`'s first column ends at an automatic hyphen, and its lines there. */
static bool first_column_hyphen(session *t, size_t page, bool *hyphen, size_t *count)
{
    page_line lines[64];
    size_t n = 0;
    CHECK(page_lines(t, page, lines, 64, &n) && n);
    litryn_i64 least = INT64_MAX, most = INT64_MIN;
    for (size_t i = 0; i < n; ++i)
    {
        least = lines[i].left < least ? lines[i].left : least;
        most = lines[i].left > most ? lines[i].left : most;
    }
    *count = 0;
    for (size_t i = 0; i < n && lines[i].left - least <= (most - least) / 2; ++i)
    {
        *hyphen = lines[i].hyphen;
        ++*count;
    }
    return true;
}

/* `hyphenate-across` (LANGUAGE §6) under edits, in one paragraph over two pages of two columns:
 * `true` lets automatic hyphens end the first column and the first page; `false` keeps them from
 * both; `spread` from the page's end alone, a page turn without a binding. Each publication equal
 * to cold, its proof included. */
static bool hyphens_across_follow_edits(void)
{
    static const char text[] =
        "\\document(align:justify,hyphenate:true,hyphenate-across:true)\n"
        "\\paginate(a,width:3in,height:2in,margin:0.2in,columns:2){" ACROSS_TEXT " " ACROSS_TEXT
        "}\n";
    session t;
    CHECK(session_open(&t, text, sizeof(text) - 1, true, 0));
    CHECK(equals_cold(t.s, &t.report));

    static const struct
    {
        const char *from, *to;
        bool column, page; /* An automatic hyphen ends the first column, the first page. */
    } steps[] = {
        {NULL, NULL, true, true},
        {"across:true", "across:false", false, false},
        {"across:false", "across:spread", true, false},
        {"across:spread", "across:true", true, true},
    };

    for (size_t k = 0; k < sizeof(steps) / sizeof(*steps); ++k)
    {
        if (steps[k].from)
        {
            const size_t at = offset_of(t.s, steps[k].from);
            CHECK(at != SIZE_MAX && session_edit(&t, at, at + strlen(steps[k].from), steps[k].to));
            CHECK(proof_equals_cold(t.s, &t.report));
        }
        bool column = false;
        size_t count = 0;
        CHECK(first_column_hyphen(&t, 0, &column, &count));
        page_line lines[64];
        size_t n = 0;
        CHECK(page_lines(&t, 0, lines, 64, &n) && n);
        if (column != steps[k].column || lines[n - 1].hyphen != steps[k].page)
            fprintf(stderr, "across step %zu: column %d, page %d\n", k, column,
                    lines[n - 1].hyphen);
        CHECK(column == steps[k].column && lines[n - 1].hyphen == steps[k].page);
    }
    /* Typing where no column may end at a hyphen: the search that kept one from it is not gone on
     * with, whose column ends elsewhere now. */
    const size_t set = offset_of(t.s, "across:true");
    CHECK(set != SIZE_MAX && session_edit(&t, set, set + strlen("across:true"), "across:false"));
    static const char *const words[] = {"intertidal", "recommendations", "vessels", "established",
                                        "conservative"};
    for (size_t k = 0; k < 3 * sizeof(words) / sizeof(*words); ++k)
    {
        const size_t at = offset_of(t.s, words[k % (sizeof(words) / sizeof(*words))]);
        CHECK(at != SIZE_MAX && session_edit(&t, at, at, k % 2 ? "ab " : "c"));
        CHECK(equals_cold(t.s, &t.report));
    }
    session_close(&t);
    puts("PASS hyphenate-across under edits: true, false and spread at a column's and a page's "
         "end; equal to cold");
    return true;
}

/* Endnotes under edits (LANGUAGE §8): editing a collected body, adding a note in the first
 * text (which renumbers the second's), moving \\endnotes, a page more and back, each publication
 * equal to a cold compile with its proof. */
static bool endnotes_follow_edits(void)
{
    static const char text[] =
        "\\style(for: \\endnote, font-size: 9pt, leading: 11pt)\n"
        "\\paginate(a,width:3in,height:2in,margin:0.25in){A one\\endnote{First note.} two.\n\n"
        "\\endnotes\n}\n"
        "\\paginate(b,width:3in,height:2in,margin:0.25in){B three\\endnote{Second note.} four"
        "\\endnote{Third.}.\n\n\\endnotes\n}\n";
    session t;
    CHECK(session_open(&t, text, sizeof(text) - 1, true, 0));
    CHECK(equals_cold(t.s, &t.report));
    CHECK(proof_equals_cold(t.s, &t.report));

    static const struct
    {
        const char *from, *to;
    } steps[] = {{"First note.", "First note, now longer, so that it takes a second line."},
                 {"two.", "two\\endnote{Added.}."},
                 {"Second note.",
                  "Second note, which now runs on for several lines of the small page and "
                  "pushes the text onto another page of its own."},
                 {"{Added.}", "(numbering: roman){Added.}"},
                 {"two\\endnote", "two.\n\n\\endnotes\n\nThen\\endnote"},
                 {"Third.", "Third, changed."},
                 {"which now runs on for several lines of the small page and pushes the text onto "
                  "another page of its own.",
                  "back."}};

    for (size_t k = 0; k < sizeof(steps) / sizeof(*steps); ++k)
    {
        const size_t at = offset_of(t.s, steps[k].from);
        CHECK(at != SIZE_MAX && session_edit(&t, at, at + strlen(steps[k].from), steps[k].to));
        CHECK(equals_cold(t.s, &t.report));
        CHECK(proof_equals_cold(t.s, &t.report));
    }
    session_close(&t);
    puts("PASS endnotes under edits: bodies, a note added and renumbering the next text, "
         "a second \\endnotes, a page more and back; equal to cold");
    return true;
}

/* The baseline grid (`baseline-grid`, LANGUAGE §4) under edits: aligned paragraphs in two
 * columns, a line added above them (each later paragraph moves by whole grid steps, which a kept
 * plan may follow), a before-space that is no step, an unaligned paragraph made aligned, the grid
 * made finer and given a start, and each undone in turn; every publication equals a cold one, its
 * proof included, and a point on an aligned line lands on it. */
static bool grid_follows_edits(void)
{
    static const char text[] =
        "\\style(base,leading:15pt,space-before:0pt,space-after:0pt,composer:line,"
        "baseline-grid-align:true)\n"
        "\\style(plain,leading:15pt,space-before:0pt,space-after:0pt,composer:line)\n"
        "\\document(baseline-grid: 18pt)\n"
        "\\paginate(a,width:3in,height:3in,margin:0.25in,columns:2,gutter:0.2in){"
        "\\block(base){L\\newline()L\\newline()L}\n\n\\block(plain){P\\newline()P}\n\n"
        "\\block(base){M\\newline()M\\newline()M\\newline()M}}\n";
    session t;
    CHECK(session_open(&t, text, sizeof(text) - 1, true, 0));
    CHECK(equals_cold(t.s, &t.report));
    CHECK(proof_equals_cold(t.s, &t.report));

    static const struct
    {
        const char *from, *to;
    } steps[] = {{"L}", "L\\newline()L}"},
                 {"\\style(plain,leading:15pt,space-before:0pt",
                  "\\style(plain,leading:15pt,space-before:5pt"},
                 {"\\block(plain){P", "\\block(base){P"},
                 {"baseline-grid: 18pt", "baseline-grid: 6pt, baseline-grid-start: 3pt"},
                 {"baseline-grid: 6pt, baseline-grid-start: 3pt", "baseline-grid: 18pt"},
                 {"\\block(base){P", "\\block(plain){P"},
                 {"\\style(plain,leading:15pt,space-before:5pt",
                  "\\style(plain,leading:15pt,space-before:0pt"},
                 {"L\\newline()L}", "L}"}};

    for (size_t k = 0; k < sizeof(steps) / sizeof(*steps); ++k)
    {
        const size_t at = offset_of(t.s, steps[k].from);
        CHECK(at != SIZE_MAX && session_edit(&t, at, at + strlen(steps[k].from), steps[k].to));
        CHECK(proof_equals_cold(t.s, &t.report));
    }
    /* A point in the middle of the first column's second line lands on that line. */
    litryn_live_snapshot snap;
    litryn_inspection_view v;
    litryn_inspection_work w;
    CHECK(litryn_editor_session_snapshot(t.s, &snap) == LITRYN_OK && snap.inspection &&
          litryn_native_inspection_get(snap.inspection, &v, &w) == LITRYN_OK);
    litryn_inspection_region second = {0};
    bool found = false;
    for (size_t i = 0; i < v.region_count && !found; ++i)
    {
        litryn_inspection_region r;
        CHECK(litryn_native_inspection_region(snap.inspection, i, &r) == LITRYN_OK);
        if (r.kind == LITRYN_INSPECTION_CELL && r.page == 0 && r.line == 1)
        {
            second = r;
            found = true;
        }
    }
    CHECK(found);
    litryn_i64 nx, ny;
    bool near;
    size_t work;
    const litryn_i64 x = (second.left + second.right) / 2, y = (second.top + second.bottom) / 2;
    CHECK(litryn_native_inspection_frame_nearest(snap.inspection, v.identity, SIZE_MAX, 0, x, y,
                                                 NULL, &nx, &ny, &near, &work) == LITRYN_OK &&
          near && ny == y && nx == x);
    session_close(&t);
    puts("PASS baseline grid under edits: lines added above, a before-space off the grid, a "
         "paragraph aligned, the grid made finer with a start, and back; points land on aligned "
         "lines; equal to cold");
    return true;
}

/* A table's body row that fits no page of its paginate beside the header and footer rows repeated
 * there (LANGUAGE §8): the paginate stops growing pages and the row and what follows are
 * overset, the publication ready and equal to cold. Pages 1in high in their text hold four 18pt
 * lines; the second body row is three deep. */
static bool repeated_rows_never_fit(void)
{
    static const char text[] =
        "\\style(basic,font-size:12pt,leading:18pt,space-before:0pt,space-after:0pt)\n"
        "\\document(style:basic)\n"
        "\\paginate(s,width:4in,height:1.5in,margin:0.25in){"
        "\\table(cell-inset:0in,header-rows:1,footer-rows:1){\\row{H | h}\n\\row{A | B}\n"
        "\\row{C\\newline()c\\newline()c | D}\n\\row{E | F}\n\\row{G | g}}\n\nAfter.}\n";
    session t;
    CHECK(session_open(&t, text, sizeof(text) - 1, true, 0));
    CHECK(equals_cold(t.s, &t.report));
    session_close(&t);
    puts("PASS a table row that fits no page beside its repeated rows ends overset, with no pages "
         "without end");
    return true;
}

/* A table's header and footer rows repeated after its breaks (LANGUAGE §8) are painted on pages
 * holding no line of theirs: a header cell edited at its height (the continuation pages' own lines
 * unchanged), the footer edited likewise, a letter in a row between them (which moves the text of
 * every page after it, and the footer's from those before it), a row added before the first break
 * (rows move across every break) and removed again. Each publication's sections are byte for byte
 * those of a session making the same edits under verify, which serializes every page afresh, and
 * each page's proof those of a cold open. */
static bool repeated_rows_follow_edits(void)
{
    char text[4096];
    size_t n = (size_t)snprintf(
        text, sizeof(text),
        "\\style(basic,font-size:12pt,leading:18pt,space-before:0pt,space-after:0pt)\n"
        "\\document(style:basic)\n"
        "\\paginate(a,width:3in,height:2.5in,margin:0.25in){\\table(cell-inset:0in,"
        "header-rows:1,footer-rows:1,stroke:black){\\row{Head | Note}\n");
    for (size_t k = 0; k < 18; ++k)
    {
        n += (size_t)snprintf(text + n, sizeof(text) - n, "\\row{Row %zu | %zu}\n", k, k);
    }
    n += (size_t)snprintf(text + n, sizeof(text) - n, "\\row{Foot | End}}}\n");
    session t[2] = {0};
    for (size_t i = 0; i < 2; ++i)
    {
        t[i].native = session_native;
        t[i].native.reuse_plans = true;
        t[i].native.update_sections = true;
        t[i].native.publication_reuse =
            i ? LITRYN_PUBLICATION_REUSE_VERIFY : LITRYN_PUBLICATION_REUSE_ON;
        t[i].native.retention_allocator = litryn_allocator_system();
        t[i].policy = session_policy();
        t[i].policy.native = &t[i].native;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&t[i].memory), 8,
                                                      &t[i].policy, text, n, NULL, 0, NULL,
                                                      &t[i].s) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(t[i].s, &t[i].report) == LITRYN_OK &&
              t[i].report.phase == LITRYN_LIVE_READY);
    }
    static const char *const edits[][2] = {{"{Head |", "{Hexd |"},
                                           {"{Foot |", "{Fxot |"},
                                           {"\\row{Row 9 |", "\\row{Row 9x |"},
                                           {"\\row{Row 0 |", "\\row{Row A | a}\n\\row{Row 0 |"},
                                           {"\\row{Row A | a}\n", ""}};
    for (size_t e = 0; e < sizeof(edits) / sizeof(edits[0]); ++e)
    {
        litryn_vector whole[2] = {0};
        for (size_t i = 0; i < 2; ++i)
        {
            const size_t at = offset_of(t[i].s, edits[e][0]);
            CHECK(at != SIZE_MAX);
            const litryn_editor_source_change change = {at, at + strlen(edits[e][0]), edits[e][1],
                                                        strlen(edits[e][1])};
            litryn_editor_command command = {.sequence = ++t[i].sequence,
                                             .revision = t[i].report.revision,
                                             .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                             .changes = &change,
                                             .count = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(t[i].s, &command, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            const litryn_result prepared = litryn_editor_session_prepare(t[i].s, &t[i].report);
            if (prepared != LITRYN_OK || t[i].report.phase != LITRYN_LIVE_READY ||
                t[i].report.status != LITRYN_OK)
                fprintf(stderr, "repeated rows edit %zu session %zu: %d phase %d status %d\n", e, i,
                        (int)prepared, (int)t[i].report.phase, (int)t[i].report.status);
            CHECK(prepared == LITRYN_OK && t[i].report.phase == LITRYN_LIVE_READY &&
                  t[i].report.status == LITRYN_OK);
            litryn_live_snapshot snap;
            CHECK(litryn_editor_session_snapshot(t[i].s, &snap) == LITRYN_OK);
            CHECK(snapshot_whole(&snap, &whole[i]));
        }
        if (whole[0].length != whole[1].length ||
            memcmp(whole[0].data, whole[1].data, whole[0].length))
            fprintf(stderr, "repeated rows edit %zu: sections differ from verify's\n", e);
        CHECK(whole[0].length == whole[1].length &&
              !memcmp(whole[0].data, whole[1].data, whole[0].length));
        litryn_vector_destroy(&whole[0]);
        litryn_vector_destroy(&whole[1]);
        CHECK(equals_cold(t[0].s, &t[0].report));
        /* Each page's proof as a cold open paints it, the continuation pages' repeated rows
         * included. */
        size_t length = 0;
        const unsigned char *bytes = litryn_editor_session_bytes(t[0].s, &length);
        litryn_live_policy policy = session_policy();
        litryn_editor_session *cold = NULL;
        litryn_live_report report;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 7, &policy,
                                                      (const char *)bytes, length, NULL, 0, NULL,
                                                      &cold) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(cold, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        for (size_t page = 0; page < 3; ++page)
        {
            litryn_vector warm = {0}, expected = {0};
            CHECK(litryn_editor_session_proof(t[0].s, t[0].report.revision, t[0].report.publication,
                                              false, page, 16 * 1024 * 1024, false,
                                              &warm) == LITRYN_OK);
            CHECK(litryn_editor_session_proof(cold, report.revision, report.publication, false,
                                              page, 16 * 1024 * 1024, false,
                                              &expected) == LITRYN_OK);
            CHECK(warm.length == expected.length &&
                  !memcmp(warm.data, expected.data, expected.length));
            litryn_vector_destroy(&warm);
            litryn_vector_destroy(&expected);
        }
        litryn_editor_session_destroy(cold);
    }
    for (size_t i = 0; i < 2; ++i)
    {
        session_close(&t[i]);
        CHECK(!t[i].memory.live_count && !t[i].memory.metadata_error);
    }
    puts("PASS repeated table rows follow edits to them and rows moved across breaks, sections "
         "equal to verify's and pages to cold");
    return true;
}

/* The last publication's diagnostic reuse tuple `name` ("planReuse", "pageReuse"): its numbers
 * after the version, up to `count`. */
static size_t reuse_tuple(litryn_editor_session *s, const char *name, size_t *out, size_t count)
{
    litryn_live_snapshot snap;
    litryn_vector whole;
    CHECK(litryn_editor_session_snapshot(s, &snap) == LITRYN_OK && snap.html &&
          snapshot_whole(&snap, &whole));
    const char *html = whole.data;
    char key[32];
    const int k = snprintf(key, sizeof(key), "\"%s\":[", name);
    CHECK(k > 0 && (size_t)k < sizeof(key));
    size_t n = 0;
    for (size_t i = 0; i + (size_t)k <= whole.length; ++i)
    {
        if (memcmp(html + i, key, (size_t)k))
            continue;
        size_t j = i + (size_t)k;
        while (j < whole.length && html[j] >= '0' && html[j] <= '9')
            ++j; /* The version. */
        for (; j < whole.length && html[j] == ',' && n < count;)
        {
            size_t v = 0;
            for (++j; j < whole.length && html[j] >= '0' && html[j] <= '9'; ++j)
                v = 10 * v + (size_t)(html[j] - '0');
            out[n++] = v;
        }
        break;
    }
    litryn_vector_destroy(&whole);
    return n;
}

static bool undo_step(session *t)
{
    litryn_editor_command undo = {
        .sequence = ++t->sequence, .revision = t->report.revision, .kind = LITRYN_EDITOR_UNDO};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(t->s, &undo, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    t->report.revision = receipt.update.revision;
    return true;
}

/* Edits applied in turn, an Undo where there is no `from`, each its own transaction, the same in
 * each of `count` sessions, then one publication: with more than one, every one equal to cold, and
 * the reusing one's sections equal to verify's (without plan reuse they refer to other units: cold
 * is its oracle). */
static bool edits_all(session *t, size_t count, const char *const *from, const char *const *to,
                      size_t edits, const char *name)
{
    litryn_vector whole[2] = {0};
    for (size_t i = 0; i < count; ++i)
    {
        for (size_t k = 0; k < edits; ++k)
        {
            if (!from[k])
            {
                CHECK(undo_step(&t[i]));
                continue;
            }
            const size_t byte = offset_of(t[i].s, from[k]), at = position_of(t[i].s, from[k]);
            CHECK(at != SIZE_MAX);
            const size_t end = at + utf16_units((const unsigned char *)from[k], strlen(from[k]));
            const litryn_editor_source_change change = {at, end, to[k], strlen(to[k])};
            litryn_editor_command command = {.sequence = ++t[i].sequence,
                                             .revision = t[i].report.revision,
                                             .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                             .changes = &change,
                                             .count = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(t[i].s, &command, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            t[i].report.revision = receipt.update.revision;
            size_t length = 0;
            const unsigned char *bytes = litryn_editor_session_bytes(t[i].s, &length);
            CHECK(byte + strlen(to[k]) <= length && !memcmp(bytes + byte, to[k], strlen(to[k])));
        }
        t[i].work = (litryn_stage_work){0};
        const litryn_result prepared = litryn_editor_session_prepare(t[i].s, &t[i].report);
        if (prepared != LITRYN_OK || t[i].report.phase != LITRYN_LIVE_READY ||
            t[i].report.status != LITRYN_OK)
            fprintf(stderr, "%s: \"%s\" in session %zu: %d phase %d status %d\n", name, from[0], i,
                    (int)prepared, (int)t[i].report.phase, (int)t[i].report.status);
        CHECK(prepared == LITRYN_OK && t[i].report.phase == LITRYN_LIVE_READY &&
              t[i].report.status == LITRYN_OK);
        if (i < 2)
        {
            litryn_live_snapshot snap;
            CHECK(litryn_editor_session_snapshot(t[i].s, &snap) == LITRYN_OK);
            CHECK(snapshot_whole(&snap, &whole[i]));
        }
        CHECK(count == 1 || equals_cold(t[i].s, &t[i].report));
    }
    const bool differ = count > 1 && (whole[0].length != whole[1].length ||
                                      memcmp(whole[0].data, whole[1].data, whole[0].length));
    if (differ)
        fprintf(stderr, "%s: \"%s\": sections differ from verify's\n", name, from[0]);
    CHECK(!differ);
    litryn_vector_destroy(&whole[0]);
    litryn_vector_destroy(&whole[1]);
    return true;
}

/* One edit, the same in each session (edits_all). */
static bool edit_all(session *t, size_t count, const char *from, const char *to, const char *name)
{
    return edits_all(t, count, &from, &to, 1, name);
}

/* The first `count` of a session that reuses, one that verifies every copy, and one without plan
 * reuse. */
static bool open_sessions(session *t, size_t count, const char *text, size_t n, bool worker)
{
    for (size_t i = 0; i < count; ++i)
    {
        t[i] = (session){0};
        t[i].native = session_native;
        t[i].native.reuse_plans = i != 2;
        t[i].native.update_sections = true;
        t[i].native.publication_reuse =
            i == 1 ? LITRYN_PUBLICATION_REUSE_VERIFY : LITRYN_PUBLICATION_REUSE_ON;
        t[i].native.retention_allocator = litryn_allocator_system();
        /* The worker's: the host answers queries, the paint is lines of glyph run text. */
        const bool of_worker = worker && i != 2;
        t[i].native.queries =
            of_worker ? LITRYN_PUBLICATION_QUERIES_ELSEWHERE : LITRYN_PUBLICATION_QUERIES_HERE;
        t[i].native.glyph_runs = of_worker;
        t[i].native.work = &t[i].work;
        t[i].policy = session_policy();
        t[i].policy.native = &t[i].native;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&t[i].memory), 8,
                                                      &t[i].policy, text, n, NULL, 0, NULL,
                                                      &t[i].s) == LITRYN_OK);
        CHECK(session_trust(t[i].s, trust_sessions ? ++t[i].sequence : 0));
        CHECK(litryn_editor_session_prepare(t[i].s, &t[i].report) == LITRYN_OK &&
              t[i].report.phase == LITRYN_LIVE_READY);
    }
    return true;
}

static bool open_three(session *t, const char *text, size_t n, bool worker)
{
    return open_sessions(t, 3, text, n, worker);
}

static bool close_sessions(session *t, size_t count)
{
    for (size_t i = 0; i < count; ++i)
    {
        session_close(&t[i]);
        CHECK(!t[i].memory.live_count && !t[i].memory.metadata_error);
    }
    return true;
}

static bool close_three(session *t)
{
    return close_sessions(t, 3);
}

/* A copy of a repeated text has the page it draws on and no other, so a change of the text makes
 * one again for each paper it stands on. A text through frames may leave its last pages empty, on
 * different paper: only equal boxes may match empty pages. */
static bool pages_on_mixed_paper(void)
{
    static const struct
    {
        const char *text;
        size_t pages, empty;
    } rows[] = {{"\\document(header:{Draft})\n"
                 "\\paginate(a,width:5in,height:7in){A.\n\n\\block(break-before:page){B.}}\n"
                 "\\paginate(b,width:6in,height:7in){C.}\n"
                 "\\paginate(c,width:5in,height:8in){D.}\n",
                 3, 0},
                {"\\page(a,width:5in,height:7in){\\frame(fa,x:0in,y:0in,width:4in,height:2in)}\n"
                 "\\page(b,width:5in,height:7in){\\frame(fb,x:0in,y:0in,width:4in,height:2in)}\n"
                 "\\page(c,width:6in,height:7in){\\frame(fc,x:0in,y:0in,width:4in,height:2in)}\n"
                 "\\page(d,width:5in,height:8in){\\frame(fd,x:0in,y:0in,width:4in,height:2in)}\n"
                 "\\page(e,width:5in,height:7in){\\frame(fe,x:0in,y:0in,width:4in,height:2in)}\n"
                 "\\story(lead,through:[fa,fb,fc,fd,fe]){Draft}\n",
                 5, 4}};

    for (size_t i = 0; i < sizeof(rows) / sizeof(*rows); ++i)
    {
        session t[3];
        CHECK(open_three(t, rows[i].text, strlen(rows[i].text), true));
        CHECK(edit_all(t, 3, "Draft", "First draft", "a text on mixed paper"));
        size_t pages[3] = {0};
        CHECK(reuse_tuple(t[0].s, "pageReuse", pages, 3) == 3);
        CHECK(pages[0] == rows[i].pages && pages[1] == rows[i].empty && pages[2] == rows[i].empty);
        CHECK(edit_all(t, 3, "6in", "7in", "add an unseen paper width"));
        CHECK(edit_all(t, 3, "First draft", "Last", "the text after a paper change"));
        CHECK(close_three(t));
    }
    puts("PASS a repeated text's copies have no empty pages; a text's own match by paper");
    return true;
}

/* A letter's editing index and inspection hold one table of their pages' lines, and every page but
 * the edited one holds the last publication's box chunk, its boxes unread; a verifying session's
 * index equals the cold one's, boxes included. */
static bool a_letter_takes_its_other_pages(void)
{
    size_t n = (size_t)snprintf(source, CAP, "\\paginate(a,width:4in,height:3in){");
    for (size_t i = 0; i < 60; ++i)
    {
        n += (size_t)snprintf(source + n, CAP - n,
                              "Paragraph %zu of the long text, set across its pages.\n\n", i);
    }
    n += (size_t)snprintf(source + n, CAP - n, "End.}\n");
    CHECK(n < CAP);
    session t[3];
    CHECK(open_three(t, source, n, true));
    const litryn_page_line_boxes *was[64] = {0};
    size_t was_pages = 0;
    for (size_t k = 0; k < 2; ++k)
    {
        CHECK(edit_all(t, 3, k ? "Paragraph 31x" : "Paragraph 31",
                       k ? "Paragraph 31xy" : "Paragraph 31x", "a letter mid-text"));
        litryn_live_snapshot snap;
        litryn_native_edit_view view;
        litryn_inspection_view own;
        litryn_inspection_work work;
        CHECK(litryn_editor_session_snapshot(t[0].s, &snap) == LITRYN_OK && snap.interaction &&
              snap.inspection && litryn_native_edit_get(snap.interaction, &view) == LITRYN_OK &&
              litryn_native_inspection_get(snap.inspection, &own, &work) == LITRYN_OK &&
              own.pages == view.pages);
        CHECK(view.framed && view.pages >= 6 && view.pages <= 64 && view.rows == own.rows);
        size_t kept = 0;
        for (size_t p = 0; p < view.pages; ++p)
        {
            kept += k && p < was_pages && view.rows->pages[p].runs->chunk == was[p];
        }
        CHECK(!k || kept + 1 == view.pages);
        for (size_t p = 0; p < was_pages; ++p)
        {
            litryn_page_line_boxes_drop(was[p]);
        }
        was_pages = view.pages;
        for (size_t p = 0; p < view.pages; ++p)
        {
            was[p] = view.rows->pages[p].runs->chunk;
            litryn_page_line_boxes_hold(was[p]);
        }
    }
    for (size_t p = 0; p < was_pages; ++p)
    {
        litryn_page_line_boxes_drop(was[p]);
    }
    CHECK(close_three(t));
    puts("PASS a letter's indexes share their rows, and every other page keeps its box chunk");
    return true;
}

/* A session's retention holds the page box chunks its story store made, and none that a
 * publication or its scene made (a page of a running header's lines and the body's): each is
 * released before what made it, by a session reusing, verifying or not reusing. */
static bool retained_page_chunks_end_with_their_session(void)
{
    size_t n = (size_t)snprintf(source, CAP,
                                "\\document(header:{Draft})\n\\paginate(a,width:4in,height:3in){");
    for (size_t i = 0; i < 40; ++i)
    {
        n += (size_t)snprintf(source + n, CAP - n,
                              "Paragraph %zu of the long text, set across its pages.\n\n", i);
    }
    n += (size_t)snprintf(source + n, CAP - n, "End.}\n");
    CHECK(n < CAP);
    session t[3];
    CHECK(open_three(t, source, n, true));
    CHECK(edit_all(t, 3, "Paragraph 21", "Paragraph 21x", "a letter under a running header"));
    CHECK(edit_all(t, 3, "Paragraph 21x", "Paragraph 21xy", "another letter there"));
    for (size_t i = 0; i < 3; ++i)
    {
        litryn_live_snapshot snap;
        litryn_inspection_view view;
        litryn_inspection_work work;
        CHECK(litryn_editor_session_snapshot(t[i].s, &snap) == LITRYN_OK && snap.inspection &&
              litryn_native_inspection_get(snap.inspection, &view, &work) == LITRYN_OK &&
              view.framed && view.pages >= 4);
        /* The body's lines and the header's, two texts' runs, wherever both are. */
        for (size_t p = 0; p < view.pages; ++p)
        {
            const litryn_page_lines *lines = &view.rows->pages[p];
            CHECK(lines->run_count == 2 && lines->runs[0].chunk != lines->runs[1].chunk);
        }
    }
    CHECK(close_three(t));
    puts("PASS retained page box chunks end with their session, whichever owner made them");
    return true;
}

/* Each page paints its running stories before the body, which continues one
 * target across several pages. Only the segment order needs to change. */
static bool margin_story_order(void)
{
    size_t n = (size_t)snprintf(source, CAP,
                                "\\document(header:{Draft},footer:{\\page-number})\n"
                                "\\paginate(article,width:5in,height:4in,margin:1in){");
    for (size_t i = 0; i < 160; ++i)
    {
        n += (size_t)snprintf(source + n, CAP - n, "The lower reach. ");
    }
    n += (size_t)snprintf(source + n, CAP - n, "}\n");
    CHECK(n < CAP);
    session t[3];
    CHECK(open_three(t, source, n, true));
    CHECK(edit_all(t, 3, "Draft", "A longer title", "interleaved running stories"));
    litryn_live_snapshot snap;
    litryn_native_edit_view view;
    CHECK(litryn_editor_session_snapshot(t[0].s, &snap) == LITRYN_OK && snap.interaction &&
          litryn_native_edit_get(snap.interaction, &view) == LITRYN_OK);
    CHECK(view.pages >= 3 && view.segment_count >= 3 * view.pages && !view.checked_cells);
    CHECK(edit_all(t, 3, "The lower", "The upper", "continuing body"));
    CHECK(close_three(t));
    puts("PASS interleaved running stories keep the body's editing segments");
    return true;
}

/* A header edit moves the body's source and leaves each paragraph's records as they were. */
static bool margin_moves_body(void)
{
    size_t n = (size_t)snprintf(source, CAP, "\\document(header:{Draft})\n\\paginate(a){");
    for (size_t i = 0; i < 24; ++i)
    {
        n += (size_t)snprintf(source + n, CAP - n, "Paragraph %zu with \\strong{ink}.\n\n", i);
    }
    n += (size_t)snprintf(source + n, CAP - n, "End.}\n");
    CHECK(n < CAP);
    session t[3];
    CHECK(open_three(t, source, n, true));
    const char *const titles[] = {"Draft", "A longer title", "Go"};
    for (size_t i = 1; i < 3; ++i)
    {
        CHECK(edit_all(t, 3, titles[i - 1], titles[i], "shifted body"));
    }
    /* The body and running head share a page. Mix repeated glyphs and faces,
     * then change a middle line: a slice of the old body cannot name all its
     * glyphs. Verify reads every draw in order, even on a retained page. */
    CHECK(edit_all(t, 3, "Go", "GG \\strong{ii} G", "shared glyphs"));
    CHECK(edit_all(t, 3, "Paragraph 11", "ZZZ Middle", "partial body glyphs"));
    CHECK(edit_all(t, 3, "GG ", "ZZ ", "move first glyph use"));
    CHECK(close_three(t));
    puts("PASS a header moving the body, and glyphs both show, equal cold");
    return true;
}

/* Every allocation of the worker's sections transport may fail, the wire's or the list of
 * segments it holds: the response then carries the sections whole, or the host is sent them whole
 * next, and what the host resolves always equals the whole sections. A letter typed and taken
 * back by turns, each response failing its next allocation, under verify. */
static bool section_transport_allocation_failures(void)
{
    static char text[16 * 1024];
    size_t n = (size_t)snprintf(text, sizeof(text), "\\paginate(s){");
    for (int p = 0; p < 24; ++p)
    {
        n += (size_t)snprintf(text + n, sizeof(text) - n,
                              "Paragraph %d has enough words to wrap across several lines of "
                              "the page, and then some more words.\n\n",
                              p);
    }
    n += (size_t)snprintf(text + n, sizeof(text) - n, "End.}\n");
    CHECK(n < sizeof(text));
    session t = {0};
    t.native = session_native;
    t.native.reuse_plans = t.native.update_sections = true;
    t.native.publication_reuse = LITRYN_PUBLICATION_REUSE_ON;
    t.native.retention_allocator = litryn_allocator_system();
    /* The worker's. */
    t.native.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    t.native.glyph_runs = true;
    t.policy = session_policy();
    t.policy.native = &t.native;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&t.memory), 8, &t.policy,
                                                  text, n, NULL, 0, NULL, &t.s) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
          t.report.phase == LITRYN_LIVE_READY);
    test_allocator_state memory = {0};
    litryn_editor_section_transport transport;
    CHECK(litryn_editor_section_transport_init(&transport, test_allocator_make(&memory)) ==
          LITRYN_OK);
    transport.verify = true;
    litryn_vector host = {0};
    CHECK(sections_sent(t.s, &t.report, &transport, &host));
    const size_t typed = offset_of(t.s, "Paragraph 12 ") + 12;
    size_t sites = 0;
    for (;; ++sites)
    {
        CHECK(sites % 2 ? session_edit(&t, typed, typed + 1, "")
                        : session_edit(&t, typed, typed, "z"));
        memory.fail_on_attempt = memory.attempts + 1 + sites;
        const size_t started = memory.attempts;
        CHECK(sections_sent(t.s, &t.report, &transport, &host));
        const bool reached = memory.attempts >= started + 1 + sites;
        memory.fail_on_attempt = 0;
        CHECK(!memory.metadata_error);
        if (!reached)
        {
            break;
        }
        CHECK(sites < 10000);
    }
    /* The next response after the last failure refers to the host's sections. */
    CHECK(session_edit(&t, typed, typed, "y"));
    CHECK(sections_sent(t.s, &t.report, &transport, &host) && transport.held);
    litryn_editor_section_transport_destroy(&transport);
    litryn_vector_destroy(&host);
    CHECK(!memory.live_count && !memory.metadata_error);
    session_close(&t);
    CHECK(!t.memory.live_count && !t.memory.metadata_error);
    printf("PASS each of %zu allocation failures of the sections transport leaves the host's "
           "sections equal to the whole ones\n",
           sites);
    return true;
}

/* What a publication answers for the text its sections leave out is of that one alone: as long as
 * it is shown, at its own revision's source, though an edit has come since; refused for any other;
 * and refused for want of room or memory it leaves nothing behind. */
static bool answers_are_of_the_publication_shown(bool trusted)
{
    static const char text[] =
        "\\document(header:{Draft})\n\\command(x){ return doc.text('Made.') }\n"
        "\\paginate(a){One \\strong{two}. \\x\n\nThree.\\footnote{Four.}}\n";
    session t;
    trust_sessions = trusted;
    CHECK(open_sessions(&t, 1, text, sizeof(text) - 1, true));
    const litryn_u64 shown = t.report.publication;
    litryn_vector whole;
    CHECK(litryn_editor_session_inspection(t.s, shown, SIZE_MAX, &whole) == LITRYN_OK);
    litryn_vector told;
    const litryn_u64 others[] = {0, shown - 1, shown + 1};
    for (size_t i = 0; i < sizeof(others) / sizeof(*others); ++i)
    {
        CHECK(litryn_editor_session_inspection(t.s, others[i], SIZE_MAX, &told) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
    }
    CHECK(litryn_editor_session_inspection(t.s, shown, whole.length - 1, &told) ==
          LITRYN_ERROR_LIMIT);
    /* An edit whose publication has not come. */
    const size_t at = offset_of(t.s, "One");
    const litryn_editor_source_change change = {at, at, "Zero. ", 6};
    const litryn_editor_command command = {.sequence = ++t.sequence,
                                           .revision = t.report.revision,
                                           .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                           .changes = &change,
                                           .count = 1};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(t.s, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    const size_t live = t.memory.live_count;
    litryn_result r = LITRYN_ERROR_OUT_OF_MEMORY;
    size_t sites = 0;
    for (; r == LITRYN_ERROR_OUT_OF_MEMORY; ++sites)
    {
        CHECK(sites < 1000 && t.memory.live_count == live && !t.memory.metadata_error);
        t.memory.fail_on_attempt = t.memory.attempts + 1 + sites;
        r = litryn_editor_session_inspection(t.s, shown, whole.length, &told);
        t.memory.fail_on_attempt = 0;
    }
    CHECK(r == LITRYN_OK && told.length == whole.length &&
          !memcmp(told.data, whole.data, whole.length));
    litryn_vector_destroy(&told);
    litryn_vector_destroy(&whole);
    CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
          t.report.phase == LITRYN_LIVE_READY && t.report.publication != shown);
    CHECK(litryn_editor_session_inspection(t.s, shown, SIZE_MAX, &told) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    /* A document with Lua permits inspection before trust. Exporting facts requires trust. */
    CHECK(compare_cold(t.s, &t.report, trusted ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT));
    CHECK(close_sessions(&t, 1));
    trust_sessions = false;
    printf("PASS a %s publication answers for its own text while it is shown, %zu allocation "
           "failures\n",
           trusted ? "trusted" : "restricted", sites - 1);
    return true;
}

/* The only contexts carrying paint, a footnote mark and nested scripts
 * enter, survive a change before them and disappear. Verify folds all the
 * current contexts again and each publication must also equal cold. */
static bool context_summary_edits(void)
{
    static const char text[] = "\\paginate(s){Before.\n\nMiddle.\n\nAfter.}";
    static const char marked[] = "\\strike{Middle} x^{a^{b}}\\footnote{Only note.}.";
    session t[3];
    CHECK(open_three(t, text, sizeof(text) - 1, true));
    CHECK(edit_all(t, 3, "Middle.", marked, "first marked context"));
    CHECK(edit_all(t, 3, "Before.", "Earlier.", "keep marked contexts"));
    CHECK(edit_all(t, 3, marked, "Middle.", "remove last marked context"));
    return close_three(t);
}

/* Lines a letter moves keep their notes. A note's mark and number are generated text at no source
 * position, the same wherever the text moves: a line holding one is the last display's moved by the
 * edit when all else on it moved alike, and passes its editing cells on; a note's number line,
 * which has none (read-only where the body is collected), passes with none. A letter ending
 * paragraphs, a letter in a note, a note added and removed: each publication equal to a cold one
 * and, reused, to verify's; after each letter every line the display took passes its cells (with a
 * generated origin moved by the source delta 17 of 55 did after the first letter, with a line of no
 * cells built 41). Then a letter placing pages the last index left pending, under verify. */
static bool notes_keep_their_lines(void)
{
    static char text[64 * 1024];
    size_t n = (size_t)snprintf(text, sizeof(text), "\\paginate(s){");
    for (int p = 0; p < 30; ++p)
    {
        n += (size_t)snprintf(text + n, sizeof(text) - n,
                              "Paragraph %d has enough words to wrap across several lines of the "
                              "page, and then some more words.\\footnote{Note %d says where this "
                              "came from.} So that it wraps again.\n\n",
                              p, p);
    }
    n += (size_t)snprintf(text + n, sizeof(text) - n, "End.}\n");
    session t[3];
    CHECK(open_three(t, text, n, true));

    static const struct
    {
        const char *from, *to, *name;
    } edits[] = {
        {"\n\nParagraph 2 ", "z\n\nParagraph 2 ", "a letter ending paragraph 1"},
        {"\n\nParagraph 9 ", "z\n\nParagraph 9 ", "a letter ending paragraph 8"},
        {"\n\nParagraph 17 ", "z\n\nParagraph 17 ", "a letter ending paragraph 16"},
        {"\n\nParagraph 26 ", "z\n\nParagraph 26 ", "a letter ending paragraph 25"},
        {"Note 12 says", "Note 12z says", "a letter in a note"},
        {"Paragraph 14 has", "Paragraph 14\\footnote{Added.} has", "a note added"},
        {"\\footnote{Added.}", "", "a note removed"},
    };

    for (size_t e = 0; e < sizeof(edits) / sizeof(*edits); ++e)
    {
        CHECK(edit_all(t, 3, edits[e].from, edits[e].to, edits[e].name));
        /* Lines taken from the last display, and those whose editing cells were: after a letter
         * every one (a note's number line, which has none, with none), after a letter in a note
         * all but that note's line. */
        size_t pages[6] = {0};
        CHECK(reuse_tuple(t[0].s, "pageReuse", pages, 6) == 6);
        if (e < 5 && pages[4] + (e == 4) < pages[3])
            fprintf(stderr, "%s: %zu of %zu lines passed their cells\n", edits[e].name, pages[4],
                    pages[3]);
        CHECK(e >= 5 || pages[4] + (e == 4) >= pages[3]);
    }
    /* A line the last index gave no cells because it did not build its page (pending there,
     * PUBLISHING "Pending pages") is built: the reusing and the verifying sessions leave every
     * page after the first pending for a letter, then place them all at the next, each line of
     * the later pages moved from a page the last index did not build. */
    for (size_t i = 0; i < 2; ++i)
    {
        some_pages(&t[i].native.demand, 1);
        const size_t at = offset_of(t[i].s, "\n\nParagraph 3 ");
        CHECK(at != SIZE_MAX);
        const litryn_editor_source_change change = {at, at, "z", 1};
        litryn_editor_command command = {.sequence = ++t[i].sequence,
                                         .revision = t[i].report.revision,
                                         .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                         .changes = &change,
                                         .count = 1};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(t[i].s, &command, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(t[i].s, &t[i].report) == LITRYN_OK &&
              t[i].report.phase == LITRYN_LIVE_READY && t[i].report.status == LITRYN_OK);
        t[i].native.demand.some = false;
    }
    CHECK(edit_all(t, 3, "\n\nParagraph 4 ", "z\n\nParagraph 4 ",
                   "a letter placing the pending pages"));
    CHECK(close_three(t));
    puts("PASS lines a letter moves keep their notes");
    return true;
}

/* The first footnote's line reads the end of the text before it, which an edit on a later page
 * moves and nothing else on its page: that line's cells are new, and the page's others the last
 * index's, also where the display matched no line singly: every other page is matched whole. */
static bool a_page_far_from_an_edit_keeps_its_cells(void)
{
    static char text[64 * 1024];
    size_t n = (size_t)snprintf(text, sizeof(text), "\\paginate(s){");
    for (int p = 0; p < 120; ++p)
    {
        n += (size_t)snprintf(text + n, sizeof(text) - n,
                              "Paragraph %d has enough words to wrap across several lines of the "
                              "page%s, and then some more words.\n\n",
                              p, p % 3 == 1 ? "\\footnote{A note on it.}" : "");
    }
    n += (size_t)snprintf(text + n, sizeof(text) - n, "End.}\n");
    session t[3];
    CHECK(open_three(t, text, n, true));
    CHECK(edit_all(t, 3, "Paragraph 90 has", "\n\nParagraph 90 has", "an Enter on a later page"));
    for (size_t i = 0; i < 2; ++i)
    {
        size_t reuse[6] = {0};
        CHECK(reuse_tuple(t[i].s, "pageReuse", reuse, 6) == 6);
        if (reuse[4] + 1 < reuse[5])
        {
            fprintf(stderr, "of %zu lines whose items stand %zu passed their cells\n", reuse[5],
                    reuse[4]);
        }
        CHECK(reuse[1] > 4 && !reuse[3] && reuse[5] > 20 && reuse[4] + 1 >= reuse[5]);
    }
    CHECK(close_three(t));
    puts("PASS an edit on a later page leaves a page its cells but for its first note's line");
    return true;
}

/* A letter in a paragraph of a story whose paragraphs hold footnotes: the driver makes its
 * realization from the last one, making again the chunks of the item the edit replaced, a body
 * written before the edit keeping its source where it was, and so is its evaluated view, each
 * later chunk's bases moved only where its source moved. A letter in a paragraph holding a note's
 * mark, or in the note's body, is taken the same way: the mark's number is a value the chunk
 * reads, which did not change, and the paragraph around the body is made again in the view, its
 * sources standing on both sides of the edit. The editing targets and the semantic lists are
 * taken for every chunk the view took, the mark's object moved through the edit. Three sessions
 * (open_three) agree with each other and with cold, the verifying one comparing each taken
 * realization, view, target list and semantic list with the full one, boxes included. */
static bool letters_by_notes_take_the_realization(void)
{
    static char text[64 * 1024];
    size_t n = (size_t)snprintf(text, sizeof(text), "\\paginate(s){");
    for (int p = 0; p < 24; ++p)
    {
        n += (size_t)snprintf(text + n, sizeof(text) - n,
                              "Paragraph %d has enough words to wrap across several lines of the "
                              "page%s, and then some more words.\n\n",
                              p, p % 3 == 1 ? "\\footnote{A note on it.}" : "");
    }
    n += (size_t)snprintf(text + n, sizeof(text) - n, "End.}\n");
    session t[3];
    CHECK(open_three(t, text, n, true));

    static const struct
    {
        const char *from, *to, *name;
        size_t targets;
    } edits[] = {
        {"Paragraph 0 has", "Paragraph 0z has", "a letter before every note", 1},
        {"Paragraph 11 has", "Paragraph 11z has", "a letter after notes", 1},
        {"Paragraph 23 has", "Paragraph 23z has", "a letter in the last paragraph", 1},
        {"Paragraph 13 has", "Paragraph 13z has", "a letter in a paragraph holding a note", 1},
        {"A note on", "A notez on", "a letter in a note", 1},
        {"Paragraph 12 has", "Paragraph 12 hasz", "a letter after a changed note", 1},
    };

    for (size_t e = 0; e < sizeof(edits) / sizeof(*edits); ++e)
    {
        CHECK(edit_all(t, 3, edits[e].from, edits[e].to, edits[e].name));
        for (size_t i = 0; i < 2; ++i)
        {
            size_t taken[19] = {0};
            CHECK(reuse_tuple(t[i].s, "paragraphEdits", taken, 19) == 19);
            if (taken[13 + LITRYN_PARAGRAPH_STAGE_REALIZATION] != 1 ||
                taken[13 + LITRYN_PARAGRAPH_STAGE_VIEW] != 1 ||
                taken[13 + LITRYN_PARAGRAPH_STAGE_TARGETS] != edits[e].targets ||
                taken[13 + LITRYN_PARAGRAPH_STAGE_SEMANTICS] != 1)
                fprintf(stderr,
                        "%s: realization taken %zu, view %zu, targets %zu, semantics %zu in "
                        "session %zu\n",
                        edits[e].name, taken[13 + LITRYN_PARAGRAPH_STAGE_REALIZATION],
                        taken[13 + LITRYN_PARAGRAPH_STAGE_VIEW],
                        taken[13 + LITRYN_PARAGRAPH_STAGE_TARGETS],
                        taken[13 + LITRYN_PARAGRAPH_STAGE_SEMANTICS], i);
            CHECK(taken[13 + LITRYN_PARAGRAPH_STAGE_REALIZATION] == 1);
            CHECK(taken[13 + LITRYN_PARAGRAPH_STAGE_VIEW] == 1);
            CHECK(taken[13 + LITRYN_PARAGRAPH_STAGE_TARGETS] == edits[e].targets);
            CHECK(taken[13 + LITRYN_PARAGRAPH_STAGE_SEMANTICS] == 1);
        }
    }
    /* The mark's paragraph straddles the second edit. Both of its sides
     * follow the first edit but their source positions move by different amounts. */
    const char *from[] = {"Paragraph 0z", "A notez on"};
    const char *to[] = {"Paragraph 0zz", "A notezzz on"};
    CHECK(edits_all(t, 3, from, to, 2, "a change before and inside the same note"));
    CHECK(edits_all(t, 3, to, from, 2, "remove both changes at the note"));
    CHECK(close_three(t));
    puts("PASS a letter beside, in or under a footnote takes the last realization, view, targets "
         "and semantic lists but for the chunks made again, a note's body keeping its source");
    return true;
}

/* A story whose paragraphs hold inline maths, with an equation among them: an inline object's
 * record and notation lie in its chunk, so the driver makes the realization from the last one,
 * making again only the chunks the edit replaced and taking every other chunk's objects with it,
 * and the evaluated view takes the last one's records but for them. A letter beside maths, in a
 * paragraph holding it, in its notation or in the equation's, a split and a join beside it and
 * maths added are taken so. Three sessions (open_three) agree with each other and with cold, the
 * verifying one comparing each taken realization and view, objects included, with the full one. */
static bool letters_by_maths_take_the_realization(void)
{
    static char text[64 * 1024];
    size_t n = (size_t)snprintf(text, sizeof(text),
                                "\\document(math-font: \"STIX Two Math\")\n\\paginate(s){");
    for (int p = 0; p < 24; ++p)
    {
        n += (size_t)snprintf(text + n, sizeof(text) - n,
                              "Paragraph %d has enough words to wrap across several lines of the "
                              "page%s, and then some more words.\n\n",
                              p, p % 3 == 1 ? " where \\(a^{2} + b\\) holds" : "");
        if (p == 12)
        {
            n += (size_t)snprintf(text + n, sizeof(text) - n, "\\equation{x^2 = y}\n\n");
        }
    }
    n += (size_t)snprintf(text + n, sizeof(text) - n, "End.}\n");
    litryn_live_native_policy saved;
    CHECK(give_maths_face(&saved));
    session t[3];
    CHECK(open_three(t, text, n, true));

    static const struct
    {
        const char *from, *to, *name;
    } edits[] = {
        {"Paragraph 0 has", "Paragraph 0z has", "a letter before every maths"},
        {"Paragraph 11 has", "Paragraph 11z has", "a letter after maths"},
        {"Paragraph 13 has", "Paragraph 13z has", "a letter in a paragraph holding maths"},
        {"Paragraph 16 has enough words to wrap across several lines of the page where \\(a^{2} + "
         "b",
         "Paragraph 16 has enough words to wrap across several lines of the page where \\(a^{2} + "
         "bc",
         "a letter in a maths notation"},
        {"x^2 = y", "x^2 = yz", "a letter in an equation"},
        {"Paragraph 19 has enough", "Paragraph 19 has\n\nenough",
         "a paragraph holding maths split"},
        {"more words.\n\nParagraph 20 has", "more words. Paragraph 20 has",
         "a paragraph holding maths joined to the next"},
        {"Paragraph 21 has", "Paragraph 21 \\(z\\) has", "maths added"},
    };

    for (size_t e = 0; e < sizeof(edits) / sizeof(*edits); ++e)
    {
        CHECK(edit_all(t, 3, edits[e].from, edits[e].to, edits[e].name));
        for (size_t i = 0; i < 2; ++i)
        {
            size_t taken[19] = {0};
            CHECK(reuse_tuple(t[i].s, "paragraphEdits", taken, 15) == 15);
            /* A view is taken only from a realization the driver made from the last one
             * (litryn_evaluated_taken_from). */
            if (taken[9 + LITRYN_PARAGRAPH_STAGE_VIEW] != 1)
                fprintf(stderr, "%s: view not taken in session %zu\n", edits[e].name, i);
            CHECK(taken[9 + LITRYN_PARAGRAPH_STAGE_VIEW] == 1);
        }
    }
    CHECK(close_three(t));
    session_native = saved;
    puts("PASS a letter beside or in maths, a split, a join and maths added take the last "
         "realization and view but for the chunks made again, each object's record its chunk's");
    return true;
}

/* A story opening with a contents of its headings, their pages beside them: each entry is a
 * paragraph and a chunk of its own, reading its heading's entry, the page that heading was set on
 * and which headings there are, so the driver makes the realization from the last one. A letter in
 * the text takes every entry, and a letter in a heading's title makes that heading's chunk and its
 * entry again, the rest taken; the evaluated view takes the last one's records but for them. A
 * split, a letter in the first heading, whose entry shares the text's first chunk, a heading added
 * and one removed agree too. Three sessions (open_three) agree with each other and with cold, the
 * verifying one comparing each driven realization and view with the full one and the page reads it
 * records with those the full one records. */
static bool letters_by_contents_take_the_realization(void)
{
    static char text[64 * 1024];
    size_t n =
        (size_t)snprintf(text, sizeof(text), "\\paginate(s){\\contents(page-numbers: true)\n\n");
    for (int p = 0; p < 48; ++p)
    {
        if (p % 6 == 0)
        {
            n += (size_t)snprintf(text + n, sizeof(text) - n, "\\heading(level: %d){Part %d}\n\n",
                                  1 + p % 12 / 6, p / 6);
        }
        n += (size_t)snprintf(text + n, sizeof(text) - n,
                              "Paragraph %d has enough words to wrap across several lines of the "
                              "page, and then some more words.\n\n",
                              p);
    }
    n += (size_t)snprintf(text + n, sizeof(text) - n, "End.}\n");
    session t[3];
    CHECK(open_three(t, text, n, true));

    static const struct
    {
        const char *from, *to, *name;
        bool taken;
    } edits[] = {
        {"Paragraph 2 has", "Paragraph 2z has", "a letter in the text", true},
        {"Paragraph 40 has", "Paragraph 40z has", "a letter on a later page", true},
        {"Part 3", "Part 3z", "a letter in a heading", true},
        {"Part 0", "Part 0z", "a letter in the first heading", false},
        {"Paragraph 9 has enough", "Paragraph 9 has\n\nenough", "a paragraph split", false},
        {"Paragraph 20 has", "\\heading(level: 2){Added}\n\nParagraph 20 has", "a heading added",
         false},
        {"\\heading(level: 2){Part 5}\n\n", "", "a heading removed", false},
    };

    for (size_t e = 0; e < sizeof(edits) / sizeof(*edits); ++e)
    {
        CHECK(edit_all(t, 3, edits[e].from, edits[e].to, edits[e].name));
        for (size_t i = 0; edits[e].taken && i < 2; ++i)
        {
            size_t taken[19] = {0};
            CHECK(reuse_tuple(t[i].s, "paragraphEdits", taken, 19) == 19);
            if (taken[13 + LITRYN_PARAGRAPH_STAGE_REALIZATION] != 1 ||
                taken[13 + LITRYN_PARAGRAPH_STAGE_VIEW] != 1)
                fprintf(stderr, "%s: realization taken %zu, view %zu in session %zu\n",
                        edits[e].name, taken[13 + LITRYN_PARAGRAPH_STAGE_REALIZATION],
                        taken[13 + LITRYN_PARAGRAPH_STAGE_VIEW], i);
            CHECK(taken[13 + LITRYN_PARAGRAPH_STAGE_REALIZATION] == 1);
            CHECK(taken[13 + LITRYN_PARAGRAPH_STAGE_VIEW] == 1);
        }
    }
    CHECK(close_three(t));
    puts("PASS a letter in the text or a heading beside a contents takes the last realization and "
         "view but for the chunks made again, each entry a chunk reading its heading and page");
    return true;
}

/* Each of the first two sessions' last capture took its edit as one paragraph's, its pages and
 * display by the proof (taken), or did not. */
static bool paragraph_local(session *t, bool taken, const char *name)
{
    for (size_t i = 0; i < 2; ++i)
    {
        size_t tuple[19] = {0};
        CHECK(reuse_tuple(t[i].s, "paragraphEdits", tuple, 19) == 19);
        const bool local = tuple[LITRYN_PARAGRAPH_EDIT_TAKEN] == 1 &&
                           tuple[13 + LITRYN_PARAGRAPH_STAGE_PAGES] == 1 &&
                           tuple[13 + LITRYN_PARAGRAPH_STAGE_DISPLAY] == 1;
        if (local != taken)
            fprintf(stderr, "%s: paragraph-local %d in session %zu\n", name, local, i);
        CHECK(local == taken);
    }
    return true;
}

/* A story whose contents lists its headings with their pages, and whose text shows one heading's
 * title and page by \ref: a letter in a plain paragraph changes no value the text reads, so it is
 * one paragraph's edit, its pages and display taken, though the story holds headings, labels and
 * links. Words that push a heading onto the next page move its entry's page and the reference's,
 * and a letter in the heading a reference shows changes what it reads: neither is one paragraph's,
 * and each agrees with the full computation and cold, as the next letter, taken again, does. */
static bool letters_beside_contents_are_one_paragraphs(void)
{
    static char text[64 * 1024];
    size_t n =
        (size_t)snprintf(text, sizeof(text), "\\paginate(s){\\contents(page-numbers: true)\n\n");
    for (int p = 0; p < 40; ++p)
    {
        if (p % 5 == 0)
        {
            n += (size_t)snprintf(text + n, sizeof(text) - n,
                                  "\\heading(h%d, level: 1){Part %d}\n\n", p / 5, p / 5);
        }
        n += (size_t)snprintf(text + n, sizeof(text) - n,
                              "Paragraph %d has enough words to wrap across several lines of the "
                              "page, and then some more words.\n\n",
                              p);
        if (p == 2)
        {
            n += (size_t)snprintf(text + n, sizeof(text) - n, "See \\ref(h4, show: title).\n\n");
        }
    }
    n += (size_t)snprintf(text + n, sizeof(text) - n, "End.}\n");
    session t[3];
    CHECK(open_three(t, text, n, true));
    CHECK(edit_all(t, 3, "Paragraph 12 has", "Paragraph 12z has", "a letter in the text"));
    CHECK(paragraph_local(t, true, "a letter in the text"));
    CHECK(edit_all(t, 3, "Paragraph 18 has enough",
                   "Paragraph 18 has enough words and many more words that wrap onto further "
                   "lines of the page, then more and more and more words again, as many as fill "
                   "the rest of the page and push the heading after them onto the next page, "
                   "with yet more words beyond those, and more, and more, and more of them; "
                   "then a sentence as long again, whose words fill line after line of the page, "
                   "and another after it, and one more after that, until the page is full and "
                   "everything after it, headings and their paragraphs, sets a page later",
                   "words pushing a heading on"));
    CHECK(paragraph_local(t, false, "words pushing a heading on"));
    CHECK(edit_all(t, 3, "Paragraph 13 has", "Paragraph 13z has", "a letter after the push"));
    CHECK(paragraph_local(t, true, "a letter after the push"));
    CHECK(edit_all(t, 3, "Part 4}", "Part 4z}", "a letter in the heading a reference shows"));
    CHECK(paragraph_local(t, false, "a letter in the heading a reference shows"));
    CHECK(edit_all(t, 3, "Paragraph 8 has", "Paragraph 8z has", "a letter after the title"));
    CHECK(paragraph_local(t, true, "a letter after the title"));
    CHECK(close_three(t));
    puts("PASS a letter beside a contents and references is one paragraph's edit, and one moving "
         "or changing what they read is not");
    return true;
}

/* A colour changes no line, so the lines drawn before it say it is another, and not the
 * composition. The contents lay the text out more than once: a heading's page may be drawn from
 * lines that the composition cannot tell from the last ones. */
static bool colours_follow_their_styles(void)
{
    static const char text[] = "\\style(for: \\heading())\n"
                               "\\paginate(t){\\contents\n\n"
                               "\\heading(level: 2){Title}\n\n"
                               "Some words.\n\n"
                               "The last words}\n";
    session t[3];
    CHECK(open_three(t, text, sizeof(text) - 1, true));
    CHECK(edit_all(t, 3, "last words", "last words here", "words after a heading"));
    CHECK(edit_all(t, 3, "heading())", "heading(), color: (gray: 40%))", "a heading's colour"));
    CHECK(edit_all(t, 3, "last words here", "last words", "words after a coloured heading"));
    CHECK(edit_all(t, 3, "gray: 40%", "gray: 70%", "a heading's other colour"));
    CHECK(edit_all(t, 3, ", color: (gray: 70%)", "", "no colour of its own"));
    CHECK(close_three(t));
    puts("PASS a heading beside its contents is drawn in the colour its style gives");
    return true;
}

/* Supplies a file to each session at once, then publishes and compares each with cold. */
static bool supply_all(session *t, size_t count, const char *path, const unsigned char *bytes,
                       size_t length)
{
    for (size_t i = 0; i < count; ++i)
    {
        CHECK(litryn_editor_session_library_supply(t[i].s, path, bytes, length) == LITRYN_OK);
    }
    return true;
}

/* Whether each of the first two sessions took the last realization (taken) or made it whole. The
 * last composition of a text that shows its pages takes the first's then, which made chunks for all
 * the source's paragraphs. */
static bool realization_taken(session *t, bool taken, const char *name)
{
    for (size_t i = 0; i < 2; ++i)
    {
        size_t tuple[19] = {0};
        CHECK(reuse_tuple(t[i].s, "paragraphEdits", tuple, 19) == 19);
        const bool last = tuple[13 + LITRYN_PARAGRAPH_STAGE_REALIZATION] == 1;
        size_t length = 0, paragraphs = 1;
        const unsigned char *bytes = litryn_editor_session_bytes(t[i].s, &length);
        for (size_t k = 0; k + 1 < length; ++k)
            paragraphs += bytes[k] == '\n' && bytes[k + 1] == '\n';
        const size_t made = t[i].work.stage[LITRYN_STAGE_REALIZATION].made;
        const bool whole = !last || (t[i].report.page_passes > 1 && made >= paragraphs);
        if (taken ? !last : !whole)
            fprintf(stderr, "%s: realization taken %d in session %zu, %zu chunks made of %zu\n",
                    name, (int)last, i, made, paragraphs);
        CHECK(taken ? last : whole);
    }
    return true;
}

/* Paragraphs with a drop cap's and a first line's own style: each block names those contexts from
 * its scope's, so contexts more or fewer before them leave them as they are and the last
 * realization is taken; so with the document's drop cap, which every plain paragraph takes. */
static bool styled_openings_move(void)
{
    static const char styled[] =
        "\\style(small,font-size:9pt)\n"
        "\\style(capital,color:(r:150,g:40,b:30))\n"
        "\\style(chapter,drop-cap:2,drop-cap-style:capital,first-line-style:small)\n"
        "\\style(opening,first-line-style:small)\n"
        "\\paginate(a,width:3in,height:4in,margin:0.25in){Alpha one two.\n\nBeta.\n\n"
        "\\block(chapter){Gamma \\emph{delta} epsilon zeta eta theta iota kappa lambda mu nu.}\n\n"
        "\\block(opening){Xi \\emph{omicron} pi rho sigma tau upsilon phi chi psi omega.}\n\n"
        "\\block(chapter){Again \\strong{capped} words that run on for two lines or more.}\n\n"
        "Omega.}\n";
    static const char plain[] =
        "\\style(capital,color:(r:150,g:40,b:30))\n"
        "\\document(drop-cap:2,drop-cap-style:capital)\n"
        "\\paginate(a,width:3in,height:4in,margin:0.25in){Alpha one two.\n\nBeta.\n\n"
        "Gamma \\emph{delta} epsilon zeta eta theta iota kappa lambda mu nu.\n\n"
        "Xi \\emph{omicron} pi rho sigma tau upsilon phi chi psi omega.\n\n"
        "Again \\strong{capped} words that run on for two lines or more.\n\n"
        "Omega.}\n";

    static const struct
    {
        const char *from, *to, *name;
    } edits[] = {{"Alpha one", "Alpha \\emph{new} one", "a context more before a styled opening"},
                 {"new} one", "new}\n\none", "a paragraph more before a styled opening"},
                 {"epsilon", "epsilons", "a letter in a capped paragraph"},
                 {"Xi ", "\\strong{Xi} ", "a context more in a styled first line"},
                 {"new}\n\none", "new} one", "a paragraph fewer before a styled opening"},
                 {"\\emph{new} one", "one", "a context fewer before a styled opening"}};

    for (size_t documents = 0; documents < 2; ++documents)
    {
        const char *const text = documents ? plain : styled;
        session t[3];
        CHECK(open_three(t, text, strlen(text), true));
        for (size_t k = 0; k < sizeof(edits) / sizeof(*edits); ++k)
        {
            CHECK(edit_all(t, 3, edits[k].from, edits[k].to, edits[k].name));
            CHECK(realization_taken(t, true, edits[k].name));
        }
        /* The capped line's glyphs stand where they read the cap to, painted otherwise. */
        CHECK(edit_all(t, 3, "r:150", "r:20", "the color of a drop cap's style"));
        CHECK(close_three(t));
    }
    puts(
        "PASS a paragraph with a drop cap's or a first line's style keeps it as contexts before it "
        "come and go");
    return true;
}

/* A story that shows \\let values, a string, a number and a record's field: each chunk names the
 * values it shows, so an edit of the text takes the last realization, a name no value has standing
 * in its own chunk too, and one of a value makes the story whole. */
static bool shown_values_are_read_by_name(void)
{
    static const char text[] =
        "\\let(edition:\"third edition\")\n"
        "\\let(volume:3)\n"
        "\\let(card:(title:\"A guide\",size:10pt))\n"
        "\\paginate(a,width:3in,height:4in,margin:0.25in){Alpha \\edition one two.\n\n"
        "Beta \\volume of it.\n\nGamma \\card.title text.\n\n"
        "Delta \\edition and \\volume again\\footnote{On the \\edition here.}.\n\nOmega.}\n";

    static const struct
    {
        const char *from, *to, *name;
        bool taken;
    } edits[] = {
        {"one two", "one too", "a letter beside a shown value", true},
        {"\\edition one", "\\edition\n\none", "a paragraph split after a shown value", true},
        {"\\edition\n\none", "\\edition one", "a paragraph joined after a shown value", true},
        {"Beta ", "Beta \\card.title and ", "another value shown", true},
        {"\\card.title and ", "", "a shown value removed", true},
        {"On the ", "On a ", "a letter in a note that shows a value", true},
        {"third edition", "fourth edition", "a shown value changed", false},
        {"volume:3", "volume:4", "a shown number changed", false},
        {"Omega", "Omegas", "a letter after the values changed", true},
        {"\\volume of", "\\volumes of", "a name that no value has", true},
        {"\\volumes of", "\\volume of", "the name a value has again", true},
        {"Omegas", "Omega", "a letter after the name is known again", true}};

    session t[3];
    CHECK(open_three(t, text, sizeof(text) - 1, true));
    for (size_t k = 0; k < sizeof(edits) / sizeof(*edits); ++k)
    {
        CHECK(edit_all(t, 3, edits[k].from, edits[k].to, edits[k].name));
        CHECK(realization_taken(t, edits[k].taken, edits[k].name));
    }
    CHECK(close_three(t));
    puts("PASS a story that shows shared values takes its last realization past an edit");
    return true;
}

/* A story with a picture on lines of its own and one in a line: each lies in its chunk, so a letter
 * in the text takes the last realization. The project's files are read by the pictures alone, by
 * their natural size: a file that comes or changes between two publications, with a letter in the
 * text, makes the story again; a missing file's stand-in, until it comes, and the picture after,
 * agree with the full computation and cold, and the next letter takes the last realization again.
 */
static bool letters_by_pictures_take_the_realization(void)
{
    static unsigned char fade[4096];
    static unsigned char gradient[4096];
    size_t fade_length = 0;
    size_t gradient_length = 0;
    CHECK(read_file("examples/resources/fade.png", fade, sizeof(fade), &fade_length));
    CHECK(
        read_file("examples/resources/gradient.png", gradient, sizeof(gradient), &gradient_length));
    static char text[64 * 1024];
    size_t n = (size_t)snprintf(text, sizeof(text), "\\paginate(s){");
    for (int p = 0; p < 24; ++p)
    {
        n += (size_t)snprintf(text + n, sizeof(text) - n,
                              "Paragraph %d has enough words to wrap across several lines of the "
                              "page, and then some more words.\n\n",
                              p);
        if (p == 6)
        {
            n += (size_t)snprintf(text + n, sizeof(text) - n,
                                  "\\image(\"images/a.png\", height: 1in, anchor: top)\n\n");
        }
        if (p == 14)
        {
            n += (size_t)snprintf(text + n, sizeof(text) - n,
                                  "In a line \\image(\"images/b.png\", height: 12pt) it sits.\n\n");
        }
    }
    n += (size_t)snprintf(text + n, sizeof(text) - n, "End.}\n");
    session t[3];
    CHECK(open_three(t, text, n, true));
    cold_files[0] = (cold_file){"images/a.png", fade, fade_length};
    cold_file_count = 1;
    CHECK(supply_all(t, 3, "images/a.png", fade, fade_length));
    CHECK(edit_all(t, 3, "Paragraph 2 has", "Paragraph 2z has", "a file supplied, a letter"));
    CHECK(realization_taken(t, false, "a file supplied, a letter"));
    /* images/b.png is missing: its stand-in makes the story whole. */
    CHECK(edit_all(t, 3, "Paragraph 3 has", "Paragraph 3z has", "a letter beside a stand-in"));
    cold_files[1] = (cold_file){"images/b.png", gradient, gradient_length};
    cold_file_count = 2;
    CHECK(supply_all(t, 3, "images/b.png", gradient, gradient_length));
    CHECK(edit_all(t, 3, "Paragraph 4 has", "Paragraph 4z has", "a missing file comes"));
    CHECK(realization_taken(t, false, "a missing file comes"));
    CHECK(edit_all(t, 3, "Paragraph 20 has", "Paragraph 20z has", "a letter after a picture"));
    CHECK(realization_taken(t, true, "a letter after a picture"));
    CHECK(edit_all(t, 3, "Paragraph 1 has", "Paragraph 1z has", "a letter before both"));
    CHECK(realization_taken(t, true, "a letter before both"));
    cold_files[0] = (cold_file){"images/a.png", gradient, gradient_length};
    CHECK(supply_all(t, 3, "images/a.png", gradient, gradient_length));
    CHECK(edit_all(t, 3, "Paragraph 5 has", "Paragraph 5z has", "a file changes size"));
    CHECK(realization_taken(t, false, "a file changes size"));
    CHECK(edit_all(t, 3, "Paragraph 8 has", "Paragraph 8z has", "a letter after the change"));
    CHECK(realization_taken(t, true, "a letter after the change"));
    cold_file_count = 0;
    CHECK(close_three(t));
    puts("PASS a letter beside pictures takes the last realization, and a file that comes or "
         "changes makes the story again");
    return true;
}

#include "page_places_checks.h"
#include "several_places_checks.h"

/* Backspace joins near the start of prose of 247, 1545 and 3955 paragraphs (17, 103 and 264
 * pages), after a split made new nodes before them: no edit gives a live node another handle, so
 * each join takes the last realization, view and composition and makes as many semantic lists at
 * every length. The smallest agrees with cold and the verifying session too; the longer ones, one
 * reusing session alone, are not compared with cold, for their memory. */
static bool joins_near_the_start_are_taken_at_any_length(void)
{
    static const size_t sizes[] = {247, 1545, 3955};

    static const struct
    {
        const char *from, *to, *name;
    } edits[] = {
        {"Paragraph 1. ", "Paragraph 1.\n\n", "a split near the start"},
        {"font.\n\nParagraph 4.", "font.Paragraph 4.", "a join after it"},
        {"font.\n\nParagraph 3.", "font.Paragraph 3.", "a join before that one"},
        {"Paragraph 1.\n\n", "Paragraph 1. ", "a join of what the split made"},
    };

    size_t lists[sizeof(edits) / sizeof(*edits)] = {0};
    const size_t capacity = 4000 * 300;
    char *text = NULL;
    CHECK(litryn_allocate(litryn_allocator_system(), capacity, 1, (void **)&text) == LITRYN_OK);
    for (size_t z = 0; z < sizeof(sizes) / sizeof(*sizes); ++z)
    {
        size_t n =
            (size_t)snprintf(text, capacity,
                             "\\style(basic, font-family:\"Tinos\", font-size:12pt, "
                             "align:justify, hyphenate:true)\n\\document(style: basic)\n"
                             "\\paginate(text, margin:(top:0.75in, right:1in, bottom:0.75in, "
                             "left:1in)){\n\n");
        for (size_t p = 0; p < sizes[z]; ++p)
        {
            n += (size_t)snprintf(
                text + n, capacity - n,
                "Paragraph %zu. Typography begins with words and spaces. A paragraph can choose "
                "its lines together so that a short word on one line leaves more room for the "
                "next sentence. The native engine measures every glyph from the supplied font.\n\n",
                p);
        }
        n += (size_t)snprintf(text + n, capacity - n, "}\n");
        CHECK(n < capacity);
        session t[3];
        const size_t count = z == 0 ? 3 : 1;
        CHECK(open_sessions(t, count, text, n, true));
        for (size_t e = 0; e < sizeof(edits) / sizeof(*edits); ++e)
        {
            CHECK(edit_all(t, count, edits[e].from, edits[e].to, edits[e].name));
            for (size_t i = 0; i < (count < 2 ? count : 2); ++i)
            {
                size_t c[22] = {0};
                CHECK(reuse_tuple(t[i].s, "paragraphEdits", c, 22) == 22);
                if (c[13 + LITRYN_PARAGRAPH_STAGE_REALIZATION] != 1 ||
                    c[13 + LITRYN_PARAGRAPH_STAGE_VIEW] != 1 ||
                    c[8 + LITRYN_PARAGRAPH_SPLICE_TAKEN] != 1 || (z && c[21] != lists[e]))
                    fprintf(stderr, "%s at %zu: realization %zu view %zu composer %zu lists %zu\n",
                            edits[e].name, sizes[z], c[13 + LITRYN_PARAGRAPH_STAGE_REALIZATION],
                            c[13 + LITRYN_PARAGRAPH_STAGE_VIEW],
                            c[8 + LITRYN_PARAGRAPH_SPLICE_TAKEN], c[21]);
                CHECK(c[13 + LITRYN_PARAGRAPH_STAGE_REALIZATION] == 1);
                CHECK(c[13 + LITRYN_PARAGRAPH_STAGE_VIEW] == 1);
                CHECK(c[8 + LITRYN_PARAGRAPH_SPLICE_TAKEN] == 1);
                CHECK(z == 0 ? (lists[e] = c[21]) <= 2 : c[21] == lists[e]);
            }
        }
        CHECK(close_sessions(t, count));
    }
    litryn_deallocate(litryn_allocator_system(), text, capacity, 1);
    puts("PASS Backspace joins near the start of 17, 103 and 264 pages take the realization, view "
         "and composition, making as many semantic lists at every length");
    return true;
}

/* One edit applied to three sessions (edit_all), and whether the driver took the realization and
 * the view: 1 or 0 as `taken` states, either for 2; and the semantic lists, made from the last
 * ones in both reusing sessions as `listed` states, either for 2. */
static bool edit_taken(session *t, const char *from, const char *to, const char *name, size_t taken,
                       size_t listed)
{
    CHECK(edit_all(t, 3, from, to, name));
    for (size_t i = 0; i < 2; ++i)
    {
        size_t counts[19] = {0};
        CHECK(reuse_tuple(t[i].s, "paragraphEdits", counts, 19) == 19);
        const size_t realized = counts[13 + LITRYN_PARAGRAPH_STAGE_REALIZATION];
        const size_t viewed = counts[13 + LITRYN_PARAGRAPH_STAGE_VIEW];
        const size_t semantic = counts[13 + LITRYN_PARAGRAPH_STAGE_SEMANTICS];
        if ((taken != 2 && (realized != taken || viewed != taken)) ||
            (listed != 2 && semantic != listed))
            fprintf(stderr, "%s: realization taken %zu, view %zu, semantics %zu in session %zu\n",
                    name, realized, viewed, semantic, i);
        CHECK(taken == 2 || (realized == taken && viewed == taken));
        CHECK(listed == 2 || semantic == listed);
    }
    return true;
}

/* One edit to the three sessions of pages_past_the_view (or none, to publish the same revision
 * again), the stopping ones exact on the window [from, end): their page states, alike, and each
 * exact page painted as the whole session paints it. */
static bool viewed_edit(session t[3], const char *from, const char *to, size_t window_from,
                        size_t window_end, unsigned char *states, size_t *pages)
{
    litryn_vector whole[3] = {0};
    for (size_t i = 0; i < 3; ++i)
    {
        if (from)
        {
            const size_t at = offset_of(t[i].s, from);
            CHECK(at != SIZE_MAX);
            const litryn_editor_source_change change = {at, at + strlen(from), to, strlen(to)};
            litryn_editor_command command = {.sequence = ++t[i].sequence,
                                             .revision = t[i].report.revision,
                                             .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                             .changes = &change,
                                             .count = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(t[i].s, &command, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
        }
        t[i].native.demand.built[0].first = i ? window_from : 0;
        some_pages(&t[i].native.demand, i ? window_end : 0);
        CHECK(litryn_editor_session_prepare(t[i].s, &t[i].report) == LITRYN_OK &&
              t[i].report.phase == LITRYN_LIVE_READY && t[i].report.status == LITRYN_OK);
        litryn_live_snapshot snap;
        CHECK(litryn_editor_session_snapshot(t[i].s, &snap) == LITRYN_OK &&
              snapshot_whole(&snap, &whole[i]));
    }
    *pages = sections_pages(&whole[0]);
    unsigned char other[64];
    CHECK(*pages && *pages <= 64 && sections_pages(&whole[1]) == *pages &&
          sections_pages(&whole[2]) == *pages && page_states(&whole[1], *pages, states) &&
          page_states(&whole[2], *pages, other) && !memcmp(states, other, *pages));
    const char *at[3] = {0};
    for (size_t p = 0; p < *pages; ++p)
    {
        const unsigned char *paint[3];
        size_t n[3];
        for (size_t i = 0; i < 3; ++i)
        {
            CHECK(page_paint_from(&whole[i], &at[i], p, &paint[i], &n[i]));
        }
        CHECK(states[p] != 1 ||
              (n[0] == n[1] && n[0] == n[2] && !memcmp(paint[0], paint[1], n[0]) &&
               !memcmp(paint[0], paint[2], n[0])));
    }
    for (size_t i = 0; i < 3; ++i)
    {
        litryn_vector_destroy(&whole[i]);
    }
    return true;
}

/* Pages past the view (PUBLISHING "Pending pages"): a whole session, and a verifying and a reusing
 * one shown the first page alone. A split near the start moves every later line, so every page
 * past the edit's changes and stays pending to the end, a new last page among them. The
 * first page still reads the page count and the last heading's page past the view as the whole
 * session does. A letter far past the view makes exact its own page and those the last capture
 * made exact alone. The last page, shown later with no edit, is exact and paints as the whole
 * session's, as it does after a key there; made whole again, each session equals a cold one. */
/* pages_past_the_view on one text of short paragraphs, "P0. Short." on, between `head` and `tail`.
 * The first edit adds lines enough for a page more, or with `room` (and two paragraphs fewer) two
 * lines that the last page has room for; the pages past the view stay pending
 * (pageReuse's seventh count). */
static bool past_the_view_of(const char *head, const char *tail, bool room)
{
    static char text[16 * 1024];
    size_t n = (size_t)snprintf(text, sizeof(text), "%s", head);
    for (int p = 0; p < (room ? 38 : 40); ++p)
    {
        n += (size_t)snprintf(text + n, sizeof(text) - n, "P%d. Short.\n\n", p);
    }
    n += (size_t)snprintf(text + n, sizeof(text) - n, "%sLast.}\n", tail);
    CHECK(n < sizeof(text));
    session t[3];
    for (size_t i = 0; i < 3; ++i)
    {
        t[i] = (session){0};
        t[i].native = session_native;
        t[i].native.reuse_plans = true;
        t[i].native.update_sections = true;
        t[i].native.publication_reuse =
            i == 1 ? LITRYN_PUBLICATION_REUSE_VERIFY : LITRYN_PUBLICATION_REUSE_ON;
        t[i].native.retention_allocator = litryn_allocator_system();
        t[i].policy = session_policy();
        t[i].policy.native = &t[i].native;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&t[i].memory), 8,
                                                      &t[i].policy, text, n, NULL, 0, NULL,
                                                      &t[i].s) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(t[i].s, &t[i].report) == LITRYN_OK &&
              t[i].report.phase == LITRYN_LIVE_READY && t[i].report.status == LITRYN_OK);
    }
    unsigned char states[64];
    size_t pages = 0, was = 0;
    CHECK(viewed_edit(t, NULL, NULL, 0, 1, states, &was));
    CHECK(viewed_edit(t, "P1. ",
                      room ? "P1.\n\nA.\n\n"
                           : "P1.\n\nA.\n\nB.\n\nC.\n\nD.\n\nE.\n\nF.\n\nG.\n\nH.\n\nI.\n\n",
                      0, 1, states, &pages));
    /* The view's page and the edit's, then every later page pending to the end: the last one as it
     * was painted, or a new one, blank. */
    size_t first = 0;
    while (first < pages && states[first] == 1)
    {
        ++first;
    }
    CHECK((room ? pages == was : pages > was) && first && first + 3 < pages &&
          states[pages - 1] == (room ? 0 : 4));
    for (size_t p = first; p < pages; ++p)
    {
        CHECK(states[p] != 1);
    }
    for (size_t i = 1; i < 3; ++i)
    {
        size_t reuse[7] = {0};
        CHECK(reuse_tuple(t[i].s, "pageReuse", reuse, 7) == 7 && reuse[6] != 0);
    }
    CHECK(equals_cold(t[0].s, &t[0].report));
    CHECK(viewed_edit(t, "P30. ", "P30. Z", 0, 1, states, &pages));
    /* The view's page, those the last capture made exact (taken whole from it), and the edit's
     * (with the one after it, which its source reaches) alone. */
    size_t edited = first;
    while (edited < pages && states[edited] != 1)
    {
        ++edited;
    }
    for (size_t p = 0; p < first; ++p)
    {
        CHECK(states[p] == 1);
    }
    CHECK(edited > first && edited < pages);
    for (size_t p = edited + 2; p < pages; ++p)
    {
        CHECK(states[p] != 1);
    }
    CHECK(viewed_edit(t, NULL, NULL, pages - 1, pages, states, &pages));
    CHECK(states[pages - 1] == 1);
    /* A key there reads that capture, the latest, stopped: its page exact, painted as the whole
     * session's. */
    CHECK(viewed_edit(t, "Last.", "Last!", pages - 1, pages, states, &pages));
    CHECK(states[pages - 1] == 1);
    for (size_t i = 0; i < 3; ++i)
    {
        t[i].native.demand = (litryn_page_demand){0};
        CHECK(litryn_editor_session_prepare(t[i].s, &t[i].report) == LITRYN_OK &&
              t[i].report.phase == LITRYN_LIVE_READY && t[i].report.status == LITRYN_OK);
        CHECK(equals_cold(t[i].s, &t[i].report));
    }
    CHECK(close_three(t));
    return true;
}

/* Pages past the view (PUBLISHING "Pending pages"): a split far from the end moves every later
 * page, and they stay pending to the end; the page count and numbers read past the view are exact
 * on the pages shown, and the last page, shown later, paints as the whole session's; each session
 * equals cold. The text reads its page numbers and a reference to its heading itself, so the edit
 * changes that paragraph too, or in a footer alone. */
static bool pages_past_the_view(void)
{
    return past_the_view_of("\\paginate(s,width:3in,height:2.2in,margin:0.25in){"
                            "Page \\page-number of \\page-count; the end on page "
                            "\\ref(end, show: page).\n\n",
                            "\\heading(end, level: 1){End}\n\n", false) &&
           past_the_view_of("\\paginate(s,width:3in,height:2.2in,margin:0.25in){", "", true);
}

/* One edit applied to three sessions (edit_all) whose realization the driver made from the last
 * one, walking the text again over the items the edit made, in both reusing sessions; and whose
 * evaluated view, semantic lists and editing targets were taken but for those it made. */
static bool edit_realized(session *t, const char *from, const char *to, const char *name)
{
    CHECK(edit_all(t, 3, from, to, name));
    static const unsigned stages[] = {LITRYN_PARAGRAPH_STAGE_REALIZATION,
                                      LITRYN_PARAGRAPH_STAGE_VIEW, LITRYN_PARAGRAPH_STAGE_SEMANTICS,
                                      LITRYN_PARAGRAPH_STAGE_TARGETS};
    for (size_t i = 0; i < 2; ++i)
    {
        size_t counts[19] = {0};
        CHECK(reuse_tuple(t[i].s, "paragraphEdits", counts, 19) == 19);
        for (size_t k = 0; k < sizeof(stages) / sizeof(*stages); ++k)
        {
            const size_t taken = counts[13 + stages[k]];
            if (taken != 1)
                fprintf(stderr, "%s: stage %u taken %zu in session %zu\n", name, stages[k], taken,
                        i);
            CHECK(taken == 1);
        }
    }
    return true;
}

/* Replacing a style name preserves the item's nodes but changes bytes
 * outside its text. Its empty paragraph must retain its authored owner. */
static bool empty_item_marker_edits(void)
{
    static const char text[] =
        "\\style(star, marker: \"*\")\n\\style(plus, marker: \"+\")\n"
        "\\paginate(body){Before.\n\n\\list{\\item(style: star){}\\item{Other.}}\n\nAfter.}";
    session t[3] = {0};
    CHECK(open_three(t, text, sizeof(text) - 1, false));
    CHECK(edit_realized(t, "star){}", "plus){}", "change an empty item's marker"));
    CHECK(edit_realized(t, "plus){}", "star){}", "restore an empty item's marker"));
    CHECK(edit_realized(t, "star){}", "star){First.}", "fill the empty item"));
    CHECK(edit_realized(t, "star){First.}", "star){}", "empty the item again"));
    CHECK(close_three(t));
    return true;
}

/* A body holding nothing has one caret, at a place in the source its own spaces, line endings and
 * comments give; text put in before the body moves it, and what is typed beside it leaves it. */
static bool empty_bodies_follow_their_source(void)
{
    static const char text[] =
        "\\paginate(body){Before.\n\n\\list{\\item{}\\item{Other.}}\n\n"
        "\\quote{}\n\n\\table{\\row{\\cell{}\\cell{Full.}}}\n\n\\blankline\n\n"
        "A mark\\footnote{}.\n\nAfter.}\n\\paginate(second){}\n";
    static const char *const owners[] = {"\\item", "\\quote", "\\cell", "\\footnote",
                                         "\\paginate(second)"};
    static const char *const bodies[] = {"{}",     "{ }",      "{\n}", "{ -- unsaid\n}",
                                         "{ \n }", "{Words.}", "{}"};
    session t[3] = {0};
    CHECK(open_three(t, text, sizeof(text) - 1, false));
    for (size_t o = 0; o < sizeof(owners) / sizeof(*owners); ++o)
    {
        for (size_t b = 1; b < sizeof(bodies) / sizeof(*bodies); ++b)
        {
            char from[64];
            char to[64];
            (void)snprintf(from, sizeof(from), "%s%s", owners[o], bodies[b - 1]);
            (void)snprintf(to, sizeof(to), "%s%s", owners[o], bodies[b]);
            CHECK(edit_all(t, 3, from, to, "an empty body's own bytes"));
            CHECK(!t[0].work.stage[LITRYN_STAGE_TARGETS].copied);
            CHECK(edit_all(t, 3, b % 2 ? "Before." : "Before it.", b % 2 ? "Before it." : "Before.",
                           "text before an empty body"));
            CHECK(!t[0].work.stage[LITRYN_STAGE_TARGETS].copied);
            CHECK(edit_all(t, 3, b % 2 ? "After." : "After it.", b % 2 ? "After it." : "After.",
                           "text after an empty body"));
            CHECK(!t[0].work.stage[LITRYN_STAGE_TARGETS].copied);
        }
    }
    CHECK(close_three(t));
    puts("PASS a body holding nothing keeps its caret where its source puts it");
    return true;
}

/* A command's empty input has a caret's place that stands in no paragraph. The lines an edit makes
 * again on its page take the edges of their words, and the place takes none. */
static bool empty_inputs_take_no_word_edges(void)
{
    size_t n = (size_t)snprintf(source, CAP,
                                "\\command(said, takes: inline){return "
                                "doc.content{'[', doc.forward(body), ']'}}\n"
                                "\\paginate(a,width:4in,height:3in,margin:0.5in){");
    for (size_t i = 0; i < 40; ++i)
    {
        n += (size_t)snprintf(source + n, CAP - n,
                              "Paragraph %zu of the text%s, whose words fill a line and some more "
                              "of the next.\n\n",
                              i, i % 3 == 1 ? " \\said{}" : "");
    }
    n += (size_t)snprintf(source + n, CAP - n, "}\n");
    CHECK(n < CAP);
    trust_sessions = true;
    session t[3];
    CHECK(open_three(t, source, n, false));
    CHECK(edit_all(t, 3, "Paragraph 0 of", "Paragraph 0x of", "a letter above an empty input"));
    CHECK(t[0].work.stage[LITRYN_STAGE_TARGETS].made == 1);
    CHECK(edit_all(t, 3, "Paragraph 1 of", "Paragraph 1x of", "a letter beside an empty input"));
    CHECK(t[0].work.stage[LITRYN_STAGE_TARGETS].made == 1);
    CHECK(edit_all(t, 3, NULL, NULL, "the line as it was"));
    CHECK(close_three(t));
    trust_sessions = false;
    puts("PASS the words beside a command's empty input have their edges, and the input none");
    return true;
}

/* A split walks on a store derived from the last one, sharing its records: the shaping keeps every
 * other paragraph by its records' identity, shaping and signing the two halves alone; a join
 * shapes and signs the one paragraph it makes, and a letter, on the last store, its own. */
static bool splits_shape_alone(void)
{
    session t[3] = {0};
    char text[2048];
    size_t n = (size_t)snprintf(text, sizeof(text), "\\paginate(s){");
    for (int p = 0; p < 8; ++p)
    {
        n += (size_t)snprintf(text + n, sizeof(text) - n,
                              "Paragraph %d has words enough to wrap across the line, and then "
                              "it has more words after it.\n\n",
                              p);
    }
    n += (size_t)snprintf(text + n, sizeof(text) - n, "End.}\n");
    CHECK(open_three(t, text, n, true));
    {
        static const char *const edits[][2] = {
            {"Paragraph 4 has words enough", "Paragraph 4 has words\n\nenough"},
            {"Paragraph 4 has words\n\nenough", "Paragraph 4 has words enough"},
            {"Paragraph 6 has", "Paragraph 6 had"},
        };
        static const size_t made[] = {2, 1, 1};
        for (size_t e = 0; e < 3; ++e)
        {
            CHECK(edit_all(t, 3, edits[e][0], edits[e][1],
                           "a split, a join and a letter, shaped alone"));
            size_t shaped[2] = {0};
            CHECK(reuse_tuple(t[0].s, "shapeReuse", shaped, 2) == 2);
            if (shaped[0] != made[e] || shaped[1] != made[e])
                fprintf(stderr, "edit %zu: %zu shaped, %zu signed\n", e, shaped[0], shaped[1]);
            CHECK(shaped[0] == made[e] && shaped[1] == made[e]);
        }
    }
    CHECK(close_three(t));
    puts("PASS a split or a join walked on a store sharing the last one's records, and a letter "
         "on the last store, shape and sign only the paragraphs they make");
    return true;
}

/* Each kind of input a chunk of the realization declares, changed in turn: its own node (a letter
 * in plain text, in a paragraph holding a note's mark, in the note's body, in a list item, a
 * heading, a span), the numbers its generated text reads (a note's mark added before others and
 * removed, a numbered item and a numbered heading added). Three sessions (open_three) agree with
 * each other and with cold at every edit, the verifying one comparing each realization and view
 * the driver made with the full ones. A letter in one item is taken by the driver, every other
 * chunk's inputs unchanged; an edit that changes an item's shape or a number later chunks read is
 * made whole, as is one that changes how many paragraphs there are (one added and removed again,
 * one split in its middle or at its end, two joined, a list item or a heading split, a mark added
 * before every other and deleted). Then a story with a table and references: a letter in a cell or
 * in a reference's paragraph is taken, as is one in a heading whose references read its number
 * alone; one in a title a reference reads, the heading's own note reading it, is made whole. A
 * paragraph split, joined, added or removed, after a list, a heading, a box, a table or a
 * gradient, or a box or table added, is walked again from the nearest chunk a walk resumes at, its
 * view, semantic lists and targets taken but for the range (edit_realized); in a footnoted story
 * too, between marks, before or after one, holding one added or removed, the bodies of the notes
 * it replaced or renumbered walked again among the others. A mark added or removed before others
 * renumbers every later one, in the text and in a list item, a number growing or losing a digit. */
static bool declared_inputs_equal_cold(void)
{
    static char text[64 * 1024];
    size_t n = (size_t)snprintf(text, sizeof(text), "\\paginate(s){");
    for (int p = 0; p < 12; ++p)
    {
        n += (size_t)snprintf(text + n, sizeof(text) - n,
                              "Paragraph %d has enough words to wrap across several lines of the "
                              "page%s, and then \\strong{some more %d} words.\n\n",
                              p, p % 4 == 1 ? "\\footnote{A note on it.}" : "", p);
        if (p == 3)
        {
            n += (size_t)snprintf(text + n, sizeof(text) - n,
                                  "\\heading(intro, level: 1){An introduction}\n\n"
                                  "\\list(kind: numbered){\\item{First item} \\item{Second "
                                  "item}}\n\n");
        }
    }
    n += (size_t)snprintf(text + n, sizeof(text) - n, "End.}\n");
    session t[3];
    CHECK(open_three(t, text, n, true));
    CHECK(edit_taken(t, "Paragraph 0 has", "Paragraph 0z has", "a letter in plain text", 1, 1));
    CHECK(edit_taken(t, "Paragraph 5 has", "Paragraph 5z has", "a letter in a mark's paragraph", 1,
                     1));
    CHECK(edit_taken(t, "A note on", "A notez on", "a letter in a note's body", 1, 1));
    CHECK(edit_taken(t, "some more 7", "some morez 7", "a letter in a span", 1, 1));
    CHECK(edit_taken(t, "Second item", "Second itemz", "a letter in a list item", 1, 1));
    CHECK(edit_taken(t, "An introduction", "An introductionz", "a letter in a heading", 1, 1));
    CHECK(edit_taken(t, "Paragraph 2 has", "Paragraph 2\\footnote{Added.} has",
                     "a mark added before others", 2, 2));
    CHECK(edit_taken(t, "\\footnote{Added.}", "", "a mark removed", 2, 2));
    CHECK(edit_taken(t, "\\item{First item}", "\\item{New item} \\item{First item}",
                     "a numbered item added", 2, 2));
    CHECK(edit_taken(t, "\\heading(intro, level: 1)",
                     "\\heading(early, level: 1){Early}\n\n\\heading(intro, level: 1)",
                     "a heading added before", 2, 2));
    CHECK(
        edit_taken(t, "Paragraph 10 has", "Paragraph 10z has", "a letter after all of them", 1, 1));
    /* Edits that change how many paragraphs there are: each equals cold. */
    CHECK(edit_taken(t, "Paragraph 4 has", "One more.\n\nParagraph 4 has", "a paragraph added", 2,
                     2));
    CHECK(edit_taken(t, "One more.\n\n", "", "the added paragraph removed", 2, 2));
    CHECK(edit_taken(t, "Paragraph 6 has enough", "Paragraph 6 has\n\nenough",
                     "a paragraph split in its middle", 2, 2));
    CHECK(edit_taken(t, "some more 8} words.", "some more 8} words.\n\n",
                     "a paragraph broken at its end", 2, 2));
    CHECK(edit_taken(t, "some more 8} words.\n\n", "some more 8} words.\n\nTyped.",
                     "a paragraph typed after it", 2, 2));
    CHECK(edit_taken(t, "Paragraph 6 has\n\nenough", "Paragraph 6 hasenough",
                     "two paragraphs joined", 2, 2));
    CHECK(edit_taken(t, "Typed.\n\nParagraph 9 has", "Typed.Paragraph 9 has",
                     "a paragraph joined to the one before it", 2, 2));
    CHECK(edit_taken(t, "Second itemz", "Second\n\nitemz", "a list item split", 2, 2));
    CHECK(edit_taken(t, "{An introductionz}", "{An intro}\n\nductionz", "a heading split", 2, 2));
    CHECK(edit_taken(t, "Paragraph 0z has", "Paragraph 0z\\footnote{Early.} has",
                     "a mark added before every other", 2, 2));
    CHECK(
        edit_taken(t, "Paragraph 1 has", "Paragraph 1\n\nhas", "a paragraph split after it", 2, 2));
    CHECK(edit_taken(t, "\\footnote{Early.}", "", "the early mark deleted", 2, 2));
    CHECK(edit_taken(t, "Paragraph 11 has", "Paragraph 11z has", "a letter after them all", 1, 1));
    CHECK(close_three(t));

    static const char beside[] =
        "\\style(for: \\heading, numbering: \"1\")\n"
        "\\paginate(s){\\heading(intro, level: 1){An introduction}\n\n"
        "Paragraph 0 has words\\footnote{A note.} and \\strong{a span}.\n\n"
        "\\table{\\row{alpha | beta} \\row{gamma | delta}}\n\n"
        "See \\ref(intro) and \\ref(intro, show: number) for more.\n\n"
        "\\heading(later, level: 1){Later\\footnote{As \\ref(later, show: title) says.}}\n\n"
        "Paragraph 1 has words.\n\nEnd.}\n";
    CHECK(open_three(t, beside, sizeof(beside) - 1, true));
    CHECK(edit_taken(t, "Paragraph 1 has", "Paragraph 1z has", "a letter beside a table", 1, 2));
    CHECK(edit_taken(t, "gamma", "gammaz", "a letter in a table's cell", 1, 2));
    CHECK(edit_taken(t, "A note.", "A notez.", "a letter in a note beside a table", 1, 2));
    CHECK(edit_taken(t, "for more", "forz more", "a letter in a reference's paragraph", 1, 2));
    CHECK(edit_taken(t, "An introduction", "An introductionz",
                     "a letter in a title its references read no part of", 1, 2));
    CHECK(edit_taken(t, "{Later", "{Laterz", "a letter in a title a note in its heading reads", 1,
                     2));
    CHECK(edit_taken(t, "See \\ref(intro)", "See \\ref(intro) and \\ref(intro)",
                     "a reference added", 2, 2));
    CHECK(edit_taken(t, "\\heading(intro, level: 1)",
                     "\\heading(early, level: 1){Early}\n\n\\heading(intro, level: 1)",
                     "a heading added before a reference's target", 2, 2));
    CHECK(close_three(t));
    /* Paragraphs of one, three and five lines on short pages: an edit that adds or removes a line
     * moves every later line, and the layout places the paragraphs after it from their plans only
     * until placing carries the cursor the last layout's did, taking the rest as they stood, or to
     * the end where no page absorbs the change. */
    static const char *const lengths[] = {"Short.",
                                          "This one has words enough to wrap across three lines "
                                          "of a narrow page and then stop.",
                                          "This one is longer still: its words wrap across five "
                                          "lines of the narrow page, a sentence after another, "
                                          "until at last it comes to its end."};
    n = (size_t)snprintf(text, sizeof(text), "\\paginate(s,width:3in,height:2.2in,margin:0.25in){");
    for (int p = 0; p < 30; ++p)
    {
        n += (size_t)snprintf(text + n, sizeof(text) - n, "P%d. %s%s\n\n", p,
                              lengths[(p * 7 + p / 3) % 3],
                              p == 17 ? "\\footnote{A note long enough to need two lines of the "
                                        "foot of its page.}"
                                      : "");
    }
    n += (size_t)snprintf(text + n, sizeof(text) - n, "End.}\n");
    CHECK(open_three(t, text, n, true));
    CHECK(edit_placed(t, "P4. ", "P4.\n\nSplit ", "a split adding a line, later pages moved"));
    CHECK(edit_placed(t, "P4.\n\nSplit ", "P4. Split ", "a join removing a line"));
    CHECK(edit_placed(t, "P9. ", "P9. Longer and longer, a line longer than it was: ",
                      "a paragraph growing a line"));
    CHECK(edit_placed(t, "P16. ", "P16.\n\nSplit ", "a split before a note's mark"));
    CHECK(edit_placed(t, "P18. ", "P18.\n\nSplit ", "a split after it, its note pending"));
    CHECK(edit_placed(t, "P16.\n\nSplit ", "P16. Split ", "a join before the mark"));
    CHECK(edit_placed(t, "P25. ", "P25.\n\nSplit ", "a split near the end"));
    CHECK(close_three(t));
    CHECK(pages_past_the_view());

    /* A story with no note: an edit that changes how many items there are walks its text again
     * from the first item it made to the next item it kept, taking every other chunk. */
    static const char plain[] = "\\style(for: \\heading, numbering: \"1\")\n"
                                "\\paginate(s){Paragraph 0 has words and \\strong{a span}.\n\n"
                                "\\heading(intro, level: 1){An introduction}\n\n"
                                "Paragraph 1 has words enough to wrap across the line.\n\n"
                                "\\list{\\item{First item} \\item{Second item}}\n\n"
                                "Paragraph 2 has words.\n\nParagraph 3 has words.\n\nEnd.}\n";
    CHECK(open_three(t, plain, sizeof(plain) - 1, true));
    CHECK(edit_realized(t, "Paragraph 1 has words enough", "Paragraph 1 has\n\nwords enough",
                        "a paragraph split"));
    CHECK(edit_realized(t, "Paragraph 1 has\n\nwords", "Paragraph 1 haswords",
                        "two paragraphs joined"));
    CHECK(edit_realized(t, "Paragraph 2 has", "One more.\n\nParagraph 2 has", "a paragraph added"));
    CHECK(edit_realized(t, "One more.\n\n", "", "a paragraph removed"));
    CHECK(edit_realized(t, "Paragraph 3 has", "\\heading(late, level: 1){Late}\n\nParagraph 3 has",
                        "a heading added"));
    CHECK(edit_realized(t, "Paragraph 2 has words.", "Paragraph 2 has\n\nwords.\n\nThree.",
                        "a paragraph made three"));
    CHECK(close_three(t));
    /* Past a box, a table and a gradient a walk resumes too, each numbered as before it; one
     * adding a box, a table or a gradient walks on to the end, the numbers after it moved. */
    static const char numbered[] =
        "\\style(callout, fill: black)\n"
        "\\paginate(s){Paragraph 0 has words.\n\n\\block(callout){A boxed paragraph.}\n\n"
        "\\table{\\row{a | b} \\row{c | d}}\n\n"
        "Paragraph 1 has \\color(\\linear-gradient([red, blue], angle: 90deg)){graded} words "
        "enough to wrap across the line.\n\n"
        "Paragraph 2 has words.\n\nParagraph 3 has "
        "\\color(\\linear-gradient([blue, red], angle: 90deg)){graded} words.\n\nEnd.}\n";
    CHECK(open_three(t, numbered, sizeof(numbered) - 1, true));
    CHECK(edit_realized(t, "Paragraph 2 has words", "Paragraph 2 has\n\nwords",
                        "a paragraph split after a box, a table and a gradient"));
    CHECK(edit_realized(t, "Paragraph 2 has\n\nwords", "Paragraph 2 haswords",
                        "two paragraphs joined after a box, a table and a gradient"));
    CHECK(edit_realized(t, "Paragraph 1 has", "Paragraph 1\n\nhas",
                        "a paragraph holding a gradient split"));
    CHECK(edit_realized(t, "Paragraph 2 has", "\\block(callout){Another box.}\n\nParagraph 2 has",
                        "a box added"));
    CHECK(edit_realized(t, "Paragraph 2 has", "\\table{\\row{e | f}}\n\nParagraph 2 has",
                        "a table added"));
    CHECK(edit_realized(t, "Paragraph 2 has",
                        "\\color(\\linear-gradient([red, black])){New.}\n\nParagraph 2 has",
                        "a gradient added before another"));
    CHECK(edit_realized(t, "\\color(\\linear-gradient([red, black])){New.}\n\n", "",
                        "the added gradient removed"));
    CHECK(close_three(t));
    /* A page that begins with a paragraph says nothing of the one before it. */
    static const char turned[] = "\\paginate(s){Its words end in \\color(red){red ones}\n\n"
                                 "\\break(page)\n\nThe next page has words.\n\nEnd.}\n";
    CHECK(open_three(t, turned, sizeof(turned) - 1, true));
    CHECK(edit_realized(t, "\\color(red)", "\\color(blue)", "a colour before a page's first line"));
    CHECK(close_three(t));
    /* Tab stops, dashes and gradient stops are lists each graph numbers in its own order: one added
     * before others leaves theirs what they were, in what a walk takes too. */
    static const char listed[] =
        "\\paginate(s){Paragraph 0 has words.\n\n\\block(tab-stops: [1in]){A\\tab B}\n\n"
        "Paragraph 1 has words.\n\n\\block(tab-stops: [2in], stroke: (paint: "
        "\\linear-gradient([red, blue]), dash: [3pt, 1pt])){C\\tab D}\n\n"
        "Paragraph 2 has \\format(underline: (dash: [6pt, 2pt])){dashed} words.\n\nEnd.}\n";
    CHECK(open_three(t, listed, sizeof(listed) - 1, true));
    CHECK(edit_realized(t, "Paragraph 1 has",
                        "\\block(tab-stops: [3in], stroke: (paint: \\linear-gradient([blue, "
                        "red]), dash: [9pt, 1pt])){E\\tab F}\n\nParagraph 1 has",
                        "lists added before others"));
    CHECK(edit_realized(t, "Paragraph 2 has", "Paragraph 2\n\nhas",
                        "a paragraph split after the added lists"));
    CHECK(edit_realized(t, "A\\tab", "Az\\tab", "a letter in the first list's paragraph"));
    CHECK(edit_realized(t, "C\\tab", "C\n\n\\tab", "a split in the last list's paragraph"));
    CHECK(edit_realized(t, "\\format(underline: (dash: [6pt", "\\format(underline: (dash: [3pt",
                        "a dash given another's first length"));
    CHECK(edit_realized(t,
                        "\\block(tab-stops: [3in], stroke: (paint: \\linear-gradient([blue, "
                        "red]), dash: [9pt, 1pt])){E\\tab F}\n\n",
                        "", "the added lists removed"));
    CHECK(edit_realized(t, "[1in]", "[4in]", "the first list changed"));
    CHECK(close_three(t));
    /* The same of a `\\let` line Lua's table names: read again after another took its number. */
    static const char named[] =
        "\\let(rule: (paint: \\linear-gradient([red, blue]), width: 1pt, dash: [6pt, 2pt]))\n"
        "\\command(ruled, inputs: (word: \"a\"), returns: blocks){ return doc.table{stroke = "
        "'rule', body = {doc.row{body = {word, 'b'}}}} }\n"
        "\\paginate(s){Paragraph 0 has words.\n\n\\ruled\n\nParagraph 1 has words.\n\n"
        "\\ruled(word: \"c\")\n\nEnd.}\n";
    trust_sessions = true;
    CHECK(open_three(t, named, sizeof(named) - 1, true));
    for (size_t i = 0; i < 3; ++i)
    {
        CHECK(session_trust(t[i].s, ++t[i].sequence) &&
              litryn_editor_session_prepare(t[i].s, &t[i].report) == LITRYN_OK &&
              t[i].report.phase == LITRYN_LIVE_READY && t[i].report.status == LITRYN_OK);
    }
    CHECK(edit_all(t, 3, "\\let(rule:",
                   "\\style(boxed, stroke: (paint: \\linear-gradient([blue, red]), dash: [1pt, "
                   "1pt]))\n\\let(rule:",
                   "a style's line before the named one"));
    CHECK(edit_all(t, 3, "\\ruled(word: \"c\")", "\\ruled(word: \"d\")",
                   "a table naming the line made again"));
    CHECK(edit_all(t, 3, "1 has", "1\n\nhas", "a paragraph split between the tables"));
    CHECK(close_three(t));
    trust_sessions = false;
    /* With footnotes, their bodies collected after the text: a walk pauses before them, and a
     * body is made again where its note's mark was made again or its number moved. */
    static const char footnoted[] =
        "\\paginate(s){Paragraph 0 has words\\footnote{Note zero.} enough to wrap.\n\n"
        "Paragraph 1 has words.\n\nParagraph 2 has\\footnote{Note two.} words.\n\n"
        "Paragraph 3 has words.\n\nParagraph 4 has\\footnote{Note four.} words.\n\n"
        "Paragraph 5 has words.\n\nEnd.}\n";
    CHECK(open_three(t, footnoted, sizeof(footnoted) - 1, true));
    CHECK(edit_realized(t, "Paragraph 3 has words", "Paragraph 3 has\n\nwords",
                        "a paragraph split between notes"));
    CHECK(edit_realized(t, "Paragraph 3 has\n\nwords", "Paragraph 3 haswords",
                        "two paragraphs joined between notes"));
    CHECK(edit_realized(t, "Paragraph 2 has", "Paragraph 2\n\nhas",
                        "a paragraph split before its mark"));
    CHECK(edit_realized(t, "Note two.} words", "Note two.} wo\n\nrds",
                        "a paragraph split after its mark"));
    CHECK(edit_realized(t, "wo\n\nrds", "words", "a paragraph holding a mark joined to the next"));
    CHECK(edit_realized(t, "Paragraph 2\n\nhas", "Paragraph 2 has",
                        "a paragraph joined to one holding a mark"));
    CHECK(edit_realized(t, "Paragraph 1 has", "Added\\footnote{Note added.}.\n\nParagraph 1 has",
                        "a paragraph holding a mark added, the numbers after it moved"));
    CHECK(edit_realized(t, "Added\\footnote{Note added.}.\n\n", "",
                        "a paragraph holding a mark removed"));
    CHECK(edit_realized(t, "Paragraph 4 has", "Paragraph 4\n\nhas",
                        "the last mark's paragraph split"));
    CHECK(edit_realized(t, "Paragraph 4\n\nhas", "Paragraph 4 has",
                        "the last mark's paragraph joined"));
    CHECK(edit_realized(t, "Paragraph 5 has", "Paragraph\n\n5 has", "the last paragraph split"));
    CHECK(close_three(t));
    /* A text its \\block wraps has a line end after the notes, which goes on from none of them,
     * whatever is written in one that others follow. */
    static const char wrapped[] =
        "\\paginate(s){\n\\block(align: start){Words\\footnote{Note one.} and"
        "\\footnote{Note two.} more\\footnote{Note three.} still.}\n}\n";
    CHECK(open_three(t, wrapped, sizeof(wrapped) - 1, true));
    CHECK(edit_realized(t, "Note two.", "Note two.\n\n\\heading{Of it}\n\nIts end.",
                        "a heading written in a note before another"));
    CHECK(edit_realized(t, "\\heading{Of it}\n\n", "", "the note's heading removed"));
    CHECK(close_three(t));
    /* Renumbering: a mark added or removed before others moves every later number, one of them
     * from one digit to two and back, in the text and in a list item; every session equals cold.
     */
    n = (size_t)snprintf(text, sizeof(text), "\\paginate(s){");
    for (int p = 0; p < 22; ++p)
    {
        n += (size_t)snprintf(text + n, sizeof(text) - n,
                              "Paragraph %d has enough words to wrap across the line%s.\n\n", p,
                              p % 2 == 0 ? "\\footnote{A note on it.}" : "");
        if (p == 9)
        {
            n += (size_t)snprintf(text + n, sizeof(text) - n,
                                  "\\list{\\item{An item\\footnote{An item's note.}} "
                                  "\\item{Another}}\n\n");
        }
    }
    n += (size_t)snprintf(text + n, sizeof(text) - n, "End.}\n");
    CHECK(open_three(t, text, n, true));
    CHECK(edit_all(t, 3, "Paragraph 1 has", "Paragraph 1\\footnote{Early.} has",
                   "a mark added before others, a number growing a digit"));
    CHECK(edit_all(t, 3, "\\footnote{Early.}", "", "the mark removed, the number losing it"));
    CHECK(edit_all(t, 3, "Another}", "Another\\footnote{In the list.}}",
                   "a mark added in a list item"));
    CHECK(edit_all(t, 3, "\\footnote{In the list.}", "", "the list item's mark removed"));
    CHECK(edit_all(t, 3, "Paragraph 0 has", "Paragraph 0\\footnote{First.}\\footnote{Second.} has",
                   "two marks added before every other"));
    CHECK(close_three(t));
    /* A renumber keeps the lines of each paragraph whose numbers keep as many digits, which are
     * read where the text is shown (litryn_text_digits): it shows the new ones all the same (each
     * session equals cold, page by page). Marks 1 to 9 become 2 to 10: the edited paragraph
     * composes, its note's text, the number 10 before its note's text, and 9 to 10, a width change.
     * Protrusion changes nothing: such a digit hangs as a 0 does, whichever it is. Taking the mark
     * away again composes the paragraph it stood in and the one whose number loses a digit: each
     * number before a note's text is one it had. */
    for (int protrude = 0; protrude < 2; ++protrude)
    {
        n = (size_t)snprintf(text, sizeof(text),
                             "\\style(body, protrusion: %s)\n\\document(style: body)\n"
                             "\\paginate(s){",
                             protrude ? "true" : "false");
        for (int p = 0; p < 10; ++p)
        {
            n += (size_t)snprintf(text + n, sizeof(text) - n,
                                  "Paragraph %d has words enough to wrap across the line%s%d%s "
                                  "and more words after it.\n\n",
                                  p, p ? "\\footnote{A note on " : "", p, p ? ".}" : "");
        }
        n += (size_t)snprintf(text + n, sizeof(text) - n, "End.}\n");
        CHECK(open_three(t, text, n, true));
        static const char *const edits[][2] = {
            {"Paragraph 0 has", "Paragraph 0\\footnote{Early.} has"},
            {"\\footnote{Early.}", ""},
        };
        const size_t composed[2] = {4, 2};
        for (size_t e = 0; e < 2; ++e)
        {
            CHECK(edit_all(t, 3, edits[e][0], edits[e][1], "a renumber within the same width"));
            size_t plans[2] = {0};
            CHECK(reuse_tuple(t[0].s, "planReuse", plans, 2) == 2);
            if (plans[1] != composed[e])
                fprintf(stderr, "renumbered marks, protrusion %d, edit %zu: %zu composed\n",
                        protrude, e, plans[1]);
            CHECK(plans[1] == composed[e]);
            /* Of the nine marks that change only 9 to 10 or back is shaped, once in the text and
             * once before its note. */
            CHECK(t[0].report.shaper_calls > 0 && t[0].report.shaper_calls <= (e ? 3u : 7u));
        }
        CHECK(close_three(t));
    }
    n = (size_t)snprintf(text, sizeof(text),
                         "\\paginate(s){\\table(first){\\caption{First.}\n\\row{a | b}}\n\n"
                         "\\table(second){\\caption{Second.}\n\\row{c | d}}\n\n"
                         "See table \\ref(second, show: number) for words enough to wrap across "
                         "the line.\n\nEnd.}\n");
    CHECK(open_three(t, text, n, true));
    CHECK(edit_all(t, 3, "\\table(first)", "\\table(early){\\row{e | f}}\n\n\\table(first)",
                   "a number sharing its run, renumbered"));
    {
        size_t plans[2] = {0};
        CHECK(reuse_tuple(t[0].s, "planReuse", plans, 2) == 2);
        /* The new table's two cells: both captions and the reference's paragraph keep their
         * lines, their numbers as many digits. */
        if (plans[1] != 2)
            fprintf(stderr, "a number sharing its run: %zu composed\n", plans[1]);
        CHECK(plans[1] == 2);
    }
    CHECK(close_three(t));
    puts("PASS each input a realization's chunk declares, changed in turn, equals cold; a letter "
         "in text, a span, a list item, a heading, a mark's paragraph, a note, a table's cell or "
         "a reference's paragraph is taken, and an item split, joined, added or removed, after "
         "boxes, tables and gradients and beside footnotes too, is walked again alone, its "
         "view, semantic lists and targets made for the range alone; a split or join that "
         "moves later lines is placed from the paragraphs' plans; pages past the view stay "
         "pending to the end under a paragraph's proof, the count and numbers read "
         "past it exact, and a page shown later paints as the whole one's");
    return true;
}

/* The paragraph composed with the complete search, the optimizer's reference oracle, from the
 * same bytes cold: equal to the session's facts. */
static bool equals_reference_search(litryn_editor_session *s, const litryn_live_report *warm_report)
{
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
    test_allocator_state memory = {0};
    litryn_live_native_policy native = session_native;
    native.reference_search = true;
    litryn_live_policy policy = session_policy();
    policy.native = &native;
    litryn_editor_session *cold = NULL;
    litryn_live_report report;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 7, &policy,
                                                  (const char *)bytes, length, NULL, 0, NULL,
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

/* What precedes a paragraph is in its plan's key (LANGUAGE §4 "Indents"): the first paragraph
 * after a heading takes no first indent, so writing the heading's `indent-next`, a `for:
 * \heading` style setting it, and deleting the heading each compose the paragraph after it alone
 * (one per heading), every other plan reused, and taking either back composes none; each
 * publication equal to cold, to verify's, to one without plan reuse and to the complete
 * search's. */
static bool indent_next_recomposes_next(void)
{
    char text[8192];
    size_t n = (size_t)snprintf(
        text, sizeof(text),
        "\\document(first-indent: 1.5em)\n\\paginate(a,width:3in,height:9in,margin:0.25in){");
    for (size_t k = 0; k < 8; ++k)
    {
        n +=
            (size_t)snprintf(text + n, sizeof(text) - n,
                             "%sParagraph %zu has words enough to wrap across a line or two of its "
                             "column.\n\n",
                             k == 3   ? "\\heading{Middle}\n\n"
                             : k == 6 ? "\\heading{Late}\n\n"
                                      : "",
                             k);
    }
    n += (size_t)snprintf(text + n, sizeof(text) - n, "The end.\n}\n");
    CHECK(n < sizeof(text));
    session t[3];
    CHECK(open_three(t, text, n, false));

    /* Paragraphs the reusing session composes: as many where an edit is taken back, as a layout
     * sets out from the plans of the text last shown alone. */
    static const struct
    {
        const char *from, *to;
        size_t composed;
    } edits[] = {{"\\heading{Middle}", "\\heading(indent-next: true){Middle}", 1},
                 {"\\heading(indent-next: true){Middle}", "\\heading{Middle}", 1},
                 {"\\document(first-indent: 1.5em)",
                  "\\document(first-indent: 1.5em)\n\\style(for: \\heading, indent-next: true)", 2},
                 {"\n\\style(for: \\heading, indent-next: true)", "", 2},
                 {"\\heading{Middle}\n\n", "", 1}};

    for (size_t e = 0; e < sizeof(edits) / sizeof(edits[0]); ++e)
    {
        CHECK(edit_all(t, 3, edits[e].from, edits[e].to, "indent after"));
        size_t plans[2] = {0};
        CHECK(reuse_tuple(t[0].s, "planReuse", plans, 2) == 2);
        if (plans[1] != edits[e].composed)
            fprintf(stderr, "indent after \"%s\": %zu plans found, %zu composed, not %zu\n",
                    edits[e].from, plans[0], plans[1], edits[e].composed);
        CHECK(plans[1] == edits[e].composed && plans[0] >= 6);
        CHECK(equals_reference_search(t[0].s, &t[0].report));
    }
    CHECK(close_three(t));
    puts("PASS indent-next: a heading's, its style's and the heading itself each recompose the "
         "paragraph after it alone, equal to cold, verify, no plan reuse and the complete search");
    return true;
}

/* Moved lines (PUBLISHING "Proportionate updates"): lines of several styles each, with and
 * without rules drawn over them, moved by a paragraph inserted, a paragraph broken in two and both
 * taken back; without rules most moved lines are matched to the lines they were. Each publication
 * equal to cold, to verify's and to one without plan reuse. */
static bool moved_lines_equal_built(void)
{
    for (unsigned ruled = 0; ruled < 2; ++ruled)
    {
        char text[16384];
        size_t n = (size_t)snprintf(text, sizeof(text),
                                    "\\paginate(a,width:3in,height:4in,margin:0.25in){");
        for (size_t k = 0; k < 24; ++k)
        {
            n += (size_t)snprintf(
                text + n, sizeof(text) - n,
                "Paragraph %zu has \\color(#a03020){coloured words} and \\strong{strong ones} "
                "%s across a line or two of its column, and then a few more.\n\n",
                k, ruled ? "\\underline{underlined} as it wraps" : "as it wraps");
        }
        n += (size_t)snprintf(text + n, sizeof(text) - n, "The end.\n}\n");
        CHECK(n < sizeof(text));
        session t[3];
        CHECK(open_three(t, text, n, false));

        static const struct
        {
            const char *from, *to;
        } edits[] = {{"Paragraph 2 ", "An inserted paragraph.\n\nParagraph 2 "},
                     {"An inserted paragraph.\n\nParagraph 2 ", "Paragraph 2 "},
                     {"strong ones} ", "strong ones}\n\n"},
                     {"strong ones}\n\n", "strong ones} "}};

        for (size_t e = 0; e < sizeof(edits) / sizeof(edits[0]); ++e)
        {
            CHECK(edit_all(t, 3, edits[e].from, edits[e].to, ruled ? "moved, ruled" : "moved"));
            size_t pages[4] = {0};
            CHECK(reuse_tuple(t[0].s, "pageReuse", pages, 4) == 4);
            /* Unruled lines moved after an insertion are matched to the lines they were. */
            if (e == 0 && !ruled && pages[3] <= 20)
                fprintf(stderr, "moved: %zu moved lines matched\n", pages[3]);
            CHECK(e || ruled || pages[3] > 20);
        }
        CHECK(close_three(t));
    }
    puts("PASS moved lines: styled and ruled lines moved by an edit matched, equal to cold, verify "
         "and no plan reuse");
    return true;
}

/* Two sessions of `text` for pending pages (PUBLISHING "Pending pages"): t[0] always whole, the
 * reference; t[1] verifying, asked to stop, its first publication at `exact` pages. */
static bool open_stopping(session t[2], const char *text, size_t n, size_t exact)
{
    for (size_t i = 0; i < 2; ++i)
    {
        t[i] = (session){0};
        t[i].native = session_native;
        t[i].native.reuse_plans = true;
        t[i].native.update_sections = true;
        t[i].native.publication_reuse =
            i ? LITRYN_PUBLICATION_REUSE_VERIFY : LITRYN_PUBLICATION_REUSE_ON;
        t[i].native.retention_allocator = litryn_allocator_system();
        some_pages(&t[i].native.demand, i ? exact : 0);
        t[i].policy = session_policy();
        t[i].policy.native = &t[i].native;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&t[i].memory), 8,
                                                      &t[i].policy, text, n, NULL, 0, NULL,
                                                      &t[i].s) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(t[i].s, &t[i].report) == LITRYN_OK &&
              t[i].report.phase == LITRYN_LIVE_READY && t[i].report.status == LITRYN_OK);
        t[i].native.demand.some = false;
    }
    return true;
}

/* Both sessions have the `removed` bytes at `offset` in the first `from` replaced by `to`. */
static bool stopping_change(session t[2], size_t exact, const char *from, size_t offset,
                            size_t removed, const char *to, litryn_vector whole[2])
{
    CHECK(offset <= strlen(from) && removed <= strlen(from) - offset);
    const unsigned char *const bytes = (const unsigned char *)from;
    some_pages(&t[1].native.demand, exact);
    for (size_t i = 0; i < 2; ++i)
    {
        const size_t found = position_of(t[i].s, from);
        CHECK(found != SIZE_MAX);
        const size_t at = found + utf16_units(bytes, offset);
        const litryn_editor_source_change change = {at, at + utf16_units(bytes + offset, removed),
                                                    to, strlen(to)};
        litryn_editor_command command = {.sequence = ++t[i].sequence,
                                         .revision = t[i].report.revision,
                                         .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                         .changes = &change,
                                         .count = 1};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(t[i].s, &command, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(t[i].s, &t[i].report) == LITRYN_OK &&
              t[i].report.phase == LITRYN_LIVE_READY && t[i].report.status == LITRYN_OK);
        litryn_live_snapshot snap;
        CHECK(litryn_editor_session_snapshot(t[i].s, &snap) == LITRYN_OK &&
              snapshot_whole(&snap, &whole[i]));
    }
    t[1].native.demand.some = false;
    return true;
}

/* Replaces `from` by `to` in both sessions, t[1] asked to make `exact` pages exact, and gives each
 * one's whole sections output. */
static bool stopping_edit(session t[2], size_t exact, const char *from, const char *to,
                          litryn_vector whole[2])
{
    return stopping_change(t, exact, from, 0, strlen(from), to, whole);
}

/* What an edit left of each page: whether the stopping session's is exact, and whether its paint
 * changed in the whole session. */
typedef struct stopped_pages
{
    size_t count;
    bool exact[512], changed[512];
} stopped_pages;

/* Of both sessions' output after an edit (`was` the whole one's before it): the stopping session's
 * exact pages are painted as the whole one's. */
static bool stopped_pages_of(const litryn_vector whole[2], const litryn_vector *was,
                             stopped_pages *out)
{
    unsigned char states[512];
    out->count = sections_pages(&whole[0]);
    CHECK(out->count && out->count <= sizeof(states) && sections_pages(&whole[1]) == out->count &&
          page_states(&whole[1], out->count, states));
    const char *from[3] = {0};
    for (size_t p = 0; p < out->count; ++p)
    {
        const unsigned char *a, *b, *c;
        size_t an, bn, cn;
        CHECK(page_paint_from(&whole[0], &from[0], p, &a, &an) &&
              page_paint_from(&whole[1], &from[1], p, &b, &bn) &&
              page_paint_from(was, &from[2], p, &c, &cn));
        out->exact[p] = states[p] & 1;
        out->changed[p] = an != cn || memcmp(a, c, an) != 0;
        CHECK(!out->exact[p] || (an == bn && !memcmp(a, b, an)));
    }
    return true;
}

/* The stopping session's first pending page (its page count when none is), every page from there
 * on pending, and the first page whose paint the edit changed in the whole session (`was` its last
 * output). */
static bool stopped_at(const litryn_vector whole[2], const litryn_vector *was, size_t *stop,
                       size_t *changed)
{
    static stopped_pages pages;
    CHECK(stopped_pages_of(whole, was, &pages));
    *stop = 0;
    while (*stop < pages.count && pages.exact[*stop])
    {
        ++*stop;
    }
    *changed = SIZE_MAX;
    for (size_t p = 0; p < pages.count; ++p)
    {
        CHECK(pages.exact[p] == (p < *stop));
        *changed = *changed == SIZE_MAX && pages.changed[p] ? p : *changed;
    }
    return true;
}

/* Completes the stopping session (every page exact) and gives each session's whole sections output,
 * every page painted alike. */
static bool completed_alike(session t[2], litryn_vector whole[2])
{
    t[1].native.demand.some = false;
    CHECK(litryn_editor_session_prepare(t[1].s, &t[1].report) == LITRYN_OK &&
          t[1].report.phase == LITRYN_LIVE_READY && t[1].report.status == LITRYN_OK);
    for (size_t i = 0; i < 2; ++i)
    {
        litryn_live_snapshot snap;
        CHECK(litryn_editor_session_snapshot(t[i].s, &snap) == LITRYN_OK &&
              snapshot_whole(&snap, &whole[i]));
    }
    const size_t pages = sections_pages(&whole[0]);
    unsigned char states[512];
    CHECK(pages && pages <= sizeof(states) && sections_pages(&whole[1]) == pages &&
          page_states(&whole[1], pages, states));
    const char *from[2] = {0};
    for (size_t p = 0; p < pages; ++p)
    {
        const unsigned char *a, *b;
        size_t an, bn;
        CHECK(states[p] && page_paint_from(&whole[0], &from[0], p, &a, &an) &&
              page_paint_from(&whole[1], &from[1], p, &b, &bn) && an == bn && !memcmp(a, b, an));
    }
    return true;
}

/* Whether the last publication took its edit as one paragraph's in every stage, in each of
 * `count` sessions: the outcome taken, and realization, view, targets and semantic lists taken;
 * pages too when `pages`. */
static bool every_stage_taken(session *t, size_t count, bool pages, const char *name)
{
    for (size_t i = 0; i < count; ++i)
    {
        size_t taken[19] = {0};
        CHECK(reuse_tuple(t[i].s, "paragraphEdits", taken, 19) == 19);
        const size_t stage[] = {LITRYN_PARAGRAPH_STAGE_REALIZATION, LITRYN_PARAGRAPH_STAGE_VIEW,
                                LITRYN_PARAGRAPH_STAGE_TARGETS, LITRYN_PARAGRAPH_STAGE_SEMANTICS,
                                LITRYN_PARAGRAPH_STAGE_PAGES};
        bool all = taken[LITRYN_PARAGRAPH_EDIT_TAKEN] == 1;
        for (size_t k = 0; k < (pages ? 5u : 4u); ++k)
        {
            all = all && taken[13 + stage[k]] == 1;
        }
        if (!all)
        {
            fprintf(stderr, "%s: session %zu: outcome %zu, stages", name, i,
                    taken[LITRYN_PARAGRAPH_EDIT_TAKEN]);
            for (size_t k = 0; k < LITRYN_PARAGRAPH_STAGES; ++k)
                fprintf(stderr, " %zu", taken[13 + k]);
            fputc('\n', stderr);
        }
        CHECK(all);
    }
    return true;
}

/* Sixty paragraphs over three pages, the first after a blank line and the thirty-first after a
 * line of spaces: each an empty paragraph whose records the next paragraph's chunk holds. */
static size_t blank_led_text(char *text, size_t capacity)
{
    size_t n = (size_t)snprintf(text, capacity, "\\paginate(s){\n\n");
    for (int p = 0; p < 60; ++p)
    {
        n += (size_t)snprintf(text + n, capacity - n,
                              "%sParagraph %d has enough words to wrap across several lines of the "
                              "page, and then some more words.\n\n",
                              p == 30 ? "   \n\n" : "", p);
    }
    return n + (size_t)snprintf(text + n, capacity - n, "\n}\n");
}

/* A story's first paragraph after a blank line, one after a line of spaces, its last, and a
 * story's only paragraph: the chunk of each also holds the records of the empty paragraph before
 * it (a gap's space), which the realization makes again with it, so a letter there takes the last
 * realization, view, targets and semantic lists but for that paragraph, and every page holding
 * none of its lines. Three sessions (open_three) agree with each other and with cold. */
static bool first_and_last_paragraphs_take_their_edits(void)
{
    static char text[64 * 1024];
    const size_t n = blank_led_text(text, sizeof(text));

    static const struct
    {
        const char *from, *to, *name;
    } edits[] = {
        {"Paragraph 0 has", "zParagraph 0 has", "a letter opening the first paragraph"},
        {"Paragraph 0 has", "Paragraph 0 hasz", "a letter in the first paragraph"},
        {"Paragraph 30 has", "Paragraph 30 hasz", "a letter after a line of spaces"},
        {"Paragraph 59 has", "Paragraph 59 hasz", "a letter in the last paragraph"},
    };

    session t[3];
    CHECK(open_three(t, text, n, true));
    for (size_t e = 0; e < sizeof(edits) / sizeof(*edits); ++e)
    {
        CHECK(edit_all(t, 3, edits[e].from, edits[e].to, edits[e].name));
        CHECK(every_stage_taken(t, 2, true, edits[e].name));
    }
    CHECK(close_three(t));

    static const char only[] = "\\paginate(s){\n\nThe only paragraph of its story.\n\n}\n";
    CHECK(open_three(t, only, sizeof(only) - 1, true));
    CHECK(edit_all(t, 3, "The only", "zThe only", "a letter opening the only paragraph"));
    for (size_t i = 0; i < 2; ++i)
    {
        size_t taken[19] = {0};
        CHECK(reuse_tuple(t[i].s, "paragraphEdits", taken, 19) == 19);
        CHECK(taken[LITRYN_PARAGRAPH_EDIT_TAKEN] == 1 &&
              taken[13 + LITRYN_PARAGRAPH_STAGE_REALIZATION] == 1 &&
              taken[13 + LITRYN_PARAGRAPH_STAGE_VIEW] == 1);
    }
    CHECK(close_three(t));
    puts("PASS a letter in a story's first, last or only paragraph, or after a line of spaces, "
         "takes every stage but for its paragraph");
    return true;
}

/* Whether the last publication's realization was the driver's, made from the last one, in each
 * of `count` sessions. */
static bool edit_realized_in(session *t, size_t count, const char *name)
{
    for (size_t i = 0; i < count; ++i)
    {
        size_t taken[19] = {0};
        CHECK(reuse_tuple(t[i].s, "paragraphEdits", taken, 19) == 19);
        if (taken[13 + LITRYN_PARAGRAPH_STAGE_REALIZATION] != 1)
            fprintf(stderr, "%s: session %zu: realization not taken\n", name, i);
        CHECK(taken[13 + LITRYN_PARAGRAPH_STAGE_REALIZATION] == 1);
    }
    return true;
}

/* Paragraphs whose layout inputs read their neighbours' (a list's markers their items', an item
 * kept with the next) beside a letter, a split and a join: each edit takes every stage, the
 * verifying session making every paragraph's layout inputs as well and finding the ones taken
 * from the last capture the same. Three sessions (open_three) agree with each other and cold. */
static bool layout_inputs_follow_neighbouring_edits(void)
{
    static const char text[] =
        "\\style(for: \\item, keep-with-next: 1, space-after: 3pt)\n"
        "\\paginate(s){Paragraph 0 has words enough to wrap across the line.\n\n"
        "\\list{\\item{First item} \\item{Second item}}\n\n"
        "Paragraph 1 has words.\n\n"
        "\\list(kind: numbered){\\item{One} \\item{Two}}\n\n"
        "Paragraph 2 has words.\n\nEnd.}\n";

    static const struct
    {
        const char *from, *to, *name;
        bool lines; /* Its lines keep their count, so every stage takes it. */
    } edits[] = {
        {"Paragraph 0 has", "Paragraph 0z has", "a letter before a list", true},
        {"Second item", "Second itemz", "a letter in a list's last item", true},
        {"Paragraph 1 has words.", "Paragraph 1\n\nhas words.", "a split between lists", false},
        {"Paragraph 1\n\nhas words.", "Paragraph 1 has words.", "a join between lists", false},
        {"Paragraph 2 has", "Paragraph 2z has", "a letter after a numbered list", true},
    };

    session t[3];
    CHECK(open_three(t, text, sizeof(text) - 1, true));
    for (size_t e = 0; e < sizeof(edits) / sizeof(*edits); ++e)
    {
        CHECK(edit_all(t, 3, edits[e].from, edits[e].to, edits[e].name));
        CHECK(edits[e].lines ? every_stage_taken(t, 2, false, edits[e].name)
                             : edit_realized_in(t, 2, edits[e].name));
    }
    CHECK(close_three(t));
    puts("PASS layout inputs beside lists follow a letter, a split and a join, equal to verify's");
    return true;
}

/* Text typed at the start of a paragraph of each kind, after text that is not all ASCII, stands
 * where the editor's UTF-16 position puts it, and the publication equals a cold open: a paragraph
 * of formatting commands, maths and prose scripts, an aside block's body, a heading block after a
 * paragraph and a paragraph after it, a paragraph with a footnote and the note's own text. */
static bool text_typed_at_paragraph_starts(void)
{
    static const char text[] =
        "\\style(basic, font-family: \"Tinos\", font-size: 11pt, language: \"en-us\", "
        "align: justify, hyphenate: true, protrusion: true)\n"
        "\\style(headline, font-size: 18pt, font-weight: 700)\n"
        "\\style(aside, font-size: 9pt, italic: true)\n"
        "\\document(style: basic)\n"
        "\\paginate(text, size: a5, margin: 14mm){\n\n"
        "\\block(headline){Section 0}\n\n"
        "Para 1. The pilots read the channel \\emph{before the tide turns}, \\format(language: "
        "\"de\"){deutsche W\xc3\xb6rter} words.\n\n"
        "\\block(aside){Para 2. Every face is the release own bytes, so the page is the same "
        "\\strong{on every machine}.}\n\n"
        "Para 3. Mixed \\format(font-weight: 700, italic: true){bold italic} with "
        "\\color(red){coloured text} and \\strike{struck} words, \\underline{underlined} as "
        "well, then x^{2} and H_{2}O.\n\n"
        "Para 4. Plain words follow with a footnote\\footnote{A note with \\emph{emphasis} 4.} "
        "and more text after it to fill the line.\n\n"
        "\\block(headline){Section 5}\n\n"
        "Para 6. The pilots read the channel \\emph{before the tide turns}, \\format(language: "
        "\"de\"){deutsche W\xc3\xb6rter} words.\n\n}\n";

    static const struct
    {
        const char *from, *to, *name;
    } edits[] = {
        {"Para 3. ", " Para 3. ", "a space opening a paragraph of formatting"},
        {" Para 3. ", "word  Para 3. ", "a word opening it"},
        {"word  Para 3. ", "\\emph{e} word  Para 3. ", "emphasis opening it"},
        {"Para 2. ", " Para 2. ", "a space opening an aside's body"},
        {"\\block(headline){Section 5}", " \\block(headline){Section 5}",
         "a space before a heading block"},
        {"Para 6. ", " Para 6. ", "a space opening the paragraph after a heading"},
        {"Para 4. ", " Para 4. ", "a space opening a paragraph with a footnote"},
        {"A note with", " A note with", "a space opening a footnote's text"},
    };

    session t[3];
    CHECK(open_three(t, text, sizeof(text) - 1, true));
    for (size_t e = 0; e < sizeof(edits) / sizeof(*edits); ++e)
    {
        CHECK(edit_all(t, 3, edits[e].from, edits[e].to, edits[e].name));
    }
    CHECK(close_three(t));
    puts("PASS text typed at the start of each kind of paragraph after non-ASCII text stands where "
         "the editor's position puts it, equal to cold");
    return true;
}

/* A verifying session asked for two exact pages leaves the later ones pending, which hold no
 * records: their lines standing where they stood keep the placement proof, so a letter in the
 * first paragraph, with no page before it, still takes every stage and the exact page after it,
 * its exact pages equal to the whole session's. */
static bool pending_pages_keep_the_placement_proof(void)
{
    static char text[64 * 1024];
    const size_t n = blank_led_text(text, sizeof(text));
    session t[2];
    CHECK(open_stopping(t, text, n, 2));
    litryn_vector whole[2] = {0};
    CHECK(stopping_edit(t, 2, "Paragraph 0 has", "Paragraph 0 hasz", whole));
    size_t stop = 0, changed = 0;
    CHECK(stopped_at(whole, &whole[0], &stop, &changed));
    CHECK(stop == 2 && sections_pages(&whole[0]) > 2);
    CHECK(every_stage_taken(&t[1], 1, true, "a letter before pending pages"));
    litryn_vector_destroy(&whole[0]);
    litryn_vector_destroy(&whole[1]);
    session_close(&t[0]);
    session_close(&t[1]);
    CHECK(!t[0].memory.live_count && !t[1].memory.live_count);
    puts("PASS pending pages whose lines stand where they stood keep the placement proof");
    return true;
}

/* A stopped capture completed (PUBLISHING "Pending pages"), after one stopped edit or two, the
 * second reading the first, stopped, equals the whole session's. */
static bool completions_after_stopped_edits(void)
{
    size_t n = (size_t)snprintf(source, CAP, "\\paginate(body,margin:0.75in){");
    for (size_t p = 0; p < 80; ++p)
    {
        n += (size_t)snprintf(source + n, CAP - n,
                              "Paragraph %zu of the body has enough words to wrap across several "
                              "lines of its generated page, and then a few more words.\n\n",
                              p);
    }
    n += (size_t)snprintf(source + n, CAP - n, "Last of it.}\n");
    session t[2];
    CHECK(open_stopping(t, source, n, 0));
    static const char added[] = "Added words that make the paragraph longer by more than two whole "
                                "lines of its page, so that every later line moves down. ";
    for (size_t round = 0; round < 2; ++round)
    {
        /* One edit, or two, each stopped with later pages pending: words added, then taken
         * away and fewer added further on, so that the later lines stand elsewhere than in the
         * last whole capture and no page is added past those painted. */
        for (size_t k = 0; k <= round; ++k)
        {
            char at[32], longer[256];
            snprintf(at, sizeof(at), "Paragraph %d ", k ? 5 : 3);
            snprintf(longer, sizeof(longer), "%s%s", at, k ? "A few words more. " : added);
            const bool shorten = round && !k;
            litryn_vector whole[2] = {0};
            CHECK(stopping_edit(t, 1, shorten ? longer : at, shorten ? at : longer, whole));
            litryn_vector_destroy(&whole[0]);
            litryn_vector_destroy(&whole[1]);
            size_t stops[4] = {0};
            CHECK(reuse_tuple(t[1].s, "pendingPages", stops, 4) == 4 && stops[0]);
        }
        litryn_vector whole[2] = {0};
        CHECK(completed_alike(t, whole));
        litryn_vector_destroy(&whole[0]);
        litryn_vector_destroy(&whole[1]);
    }
    CHECK(equals_cold(t[1].s, &t[1].report));
    session_close(&t[0]);
    session_close(&t[1]);
    puts("PASS a completion after one stopped capture or two equals the whole session's");
    return true;
}

/* A burst of keys after one that left later pages pending (PUBLISHING "Pending pages"), at about
 * `pages` pages: each key's capture reads the story's last one, stopped, its lines past the stop
 * are left unbuilt as the first key's are, its composition is the one paragraph's spliced into the
 * key's before it, and the completion continues the last key's layout, building the pages past the
 * stop, which the capture it read holds none of. It equals the whole session's, and a cold
 * build. */
static bool burst_then_completion(size_t pages, size_t keys, size_t exact)
{
    size_t n = (size_t)snprintf(source, CAP, "\\paginate(body,margin:0.75in){");
    for (size_t p = 0; p < pages * 21; ++p)
    {
        n += (size_t)snprintf(source + n, CAP - n,
                              "Paragraph %zu of the body has enough words to wrap across several "
                              "lines of its generated page, and then a few more words.\n\n",
                              p);
    }
    n += (size_t)snprintf(source + n, CAP - n, "Last of it.}\n");
    session t[2];
    CHECK(open_stopping(t, source, n, 0));
    /* A paragraph broken in two moves every later line down; each key then types a letter in the
     * new paragraph's first word. */
    /* With three exact pages, change the second and leave an exact prefix. */
    const size_t paragraph = exact == 1 ? 10 : 35;
    char from[64], to[64];
    snprintf(from, sizeof(from), "Paragraph %zu of", paragraph);
    snprintf(to, sizeof(to), "Paragraph %zu\n\nof", paragraph);
    size_t taken = 0;
    for (size_t k = 0; k < keys; ++k)
    {
        litryn_vector whole[2] = {0};
        /* Type inside the new paragraph. On the final edit, replace the whole search
         * string across the break, with the same effect but no single-item proof. */
        const bool typed = k && k + 1 < keys;
        CHECK(typed ? stopping_change(t, exact, from, strlen(from) - 1, 0, "Z", whole)
                    : stopping_edit(t, exact, from, to, whole));
        if (!k)
        {
            const size_t made = sections_pages(&whole[0]);
            CHECK(made * 10 >= pages * 9 && made * 10 <= pages * 15);
        }
        litryn_vector_destroy(&whole[0]);
        litryn_vector_destroy(&whole[1]);
        size_t stops[4] = {0};
        CHECK(reuse_tuple(t[1].s, "pendingPages", stops, 4) == 4 && stops[0] > pages / 2);
        /* The pending pages' lines are left unbuilt by glyph geometry, as many as the first
         * key's. */
        taken = k ? taken : stops[3];
        CHECK(taken > 20 * pages && stops[3] + 2 * pages >= taken);
        /* Each key after the first is one paragraph's to the composer, as to the whole session's:
         * its edit is proved against the stopped capture before it, whose plans the store holds. */
        size_t edits[2][19] = {{0}};
        CHECK(reuse_tuple(t[0].s, "paragraphEdits", edits[0], 19) == 19 &&
              reuse_tuple(t[1].s, "paragraphEdits", edits[1], 19) == 19);
        CHECK(!memcmp(edits[0] + 8, edits[1] + 8, 5 * sizeof(size_t)));
        /* The logical story is complete even with pages pending. Both sessions take the
         * other paragraphs' targets, the last realization, the break walking its text again
         * over the items it made, and the last view but for the chunks it made. */
        for (size_t i = 0; i < 2; ++i)
        {
            CHECK(!k || exact == 1 || edits[i][13 + LITRYN_PARAGRAPH_STAGE_DISPLAY] == 1);
            CHECK(!k || exact == 1 || edits[i][13 + LITRYN_PARAGRAPH_STAGE_PAGES] == 1);
            CHECK(!k || edits[i][13 + LITRYN_PARAGRAPH_STAGE_TARGETS] == 1);
            CHECK(edits[i][13 + LITRYN_PARAGRAPH_STAGE_REALIZATION] == 1);
            CHECK(edits[i][13 + LITRYN_PARAGRAPH_STAGE_VIEW] == 1);
        }
#ifdef LITRYN_TEXT_OPTIMIZER
        CHECK(!k || edits[1][9] == 1);
#endif
        snprintf(from, sizeof(from), "%s", to);
        const char *rest = from + strlen(from) - 1;
        snprintf(to, sizeof(to), "%.*sZ%s", (int)(rest - from), from, rest);
    }
    litryn_vector whole[2] = {0};
    CHECK(completed_alike(t, whole));
    litryn_vector_destroy(&whole[0]);
    litryn_vector_destroy(&whole[1]);
    CHECK(equals_cold(t[1].s, &t[1].report));
    session_close(&t[0]);
    session_close(&t[1]);
    printf("PASS a burst of %zu keys, then a completion, at %zu pages: each reads the stopped "
           "capture before it\n",
           keys, pages);
    return true;
}

/* The stopping session's page states after a publication of the revision both sessions have, asked
 * for these pages: `exact` lists the pages that are, ended by SIZE_MAX, each painted as the whole
 * session's; every other is pending, and with `blank` was never painted. */
static bool states_are(session t[2], litryn_page_demand demand, const size_t *exact, bool blank)
{
    t[1].native.demand = demand;
    CHECK(litryn_editor_session_prepare(t[1].s, &t[1].report) == LITRYN_OK &&
          t[1].report.phase == LITRYN_LIVE_READY && t[1].report.status == LITRYN_OK);
    t[1].native.demand = (litryn_page_demand){0};
    litryn_vector whole[2] = {0};
    for (size_t i = 0; i < 2; ++i)
    {
        litryn_live_snapshot snap;
        CHECK(litryn_editor_session_snapshot(t[i].s, &snap) == LITRYN_OK &&
              snapshot_whole(&snap, &whole[i]));
    }
    const size_t pages = sections_pages(&whole[0]);
    unsigned char states[512];
    CHECK(pages <= sizeof(states) && sections_pages(&whole[1]) == pages &&
          page_states(&whole[1], pages, states));
    const char *at[2] = {0};
    for (size_t p = 0, k = 0; p < pages; ++p)
    {
        const unsigned char *a, *b;
        size_t an, bn;
        CHECK(page_paint_from(&whole[0], &at[0], p, &a, &an) &&
              page_paint_from(&whole[1], &at[1], p, &b, &bn));
        const bool listed = exact[k] == p;
        k += listed;
        const bool stands = listed ? states[p] == 1 : blank ? states[p] == 4 : !(states[p] & 1);
        if (!stands)
        {
            fprintf(stderr, "page %zu of %zu, of the window %zu to %zu: state %u\n", p, pages,
                    demand.built[0].first, demand.built[0].end, states[p]);
        }
        CHECK(stands && (!listed || (an == bn && !memcmp(a, b, an))));
    }
    litryn_vector_destroy(&whole[0]);
    litryn_vector_destroy(&whole[1]);
    return true;
}

/* Pages [from, end) and [0, prefix), and whatever other page costs nothing. */
static litryn_page_demand windowed(size_t from, size_t end, size_t prefix)
{
    litryn_page_demand demand = {.built = {{from, 0}, {0, prefix}}};
    some_pages(&demand, end);
    return demand;
}

static bool set_states(session t[2], size_t from, size_t end, size_t prefix, const size_t *exact)
{
    return states_are(t, windowed(from, end, prefix), exact, true);
}

static bool exact_states(session t[2], size_t from, size_t end, size_t prefix, const size_t *exact)
{
    return states_are(t, windowed(from, end, prefix), exact, false);
}

/* How many edit targets each story of a snapshot has, as it tells its reader; how many stories. */
static size_t snapshot_story_targets(const litryn_live_snapshot *snap, size_t *targets, size_t most)
{
    static const char story[] = "\"evaluation\":\"";
    static const char told[] = "\",\"targets\":";
    litryn_vector whole = {0};
    if (!snapshot_whole(snap, &whole))
    {
        return 0;
    }
    const char *at = whole.data;
    const char *const end = at + whole.length;
    size_t count = 0;
    for (; (size_t)(end - at) >= sizeof(story) + sizeof(told); ++at)
    {
        if (*at != '"' || memcmp(at, story, sizeof(story) - 1))
        {
            continue;
        }
        const char *next = at + sizeof(story) - 1;
        while (*next >= '0' && *next <= '9')
        {
            ++next;
        }
        if (!memcmp(next, told, sizeof(told) - 1) && count < most)
        {
            targets[count++] = strtoul(next + sizeof(told) - 1, NULL, 10);
        }
    }
    litryn_vector_destroy(&whole);
    return count;
}

/* Each stop of the session with pages pending, found by its place (its text, its position there,
 * its side and its page) in the whole session's index, is the stop of the same place and geometry
 * there, though numbered apart, as is its text where one before it is not composed yet; a whole
 * session's stop is found in the stopped one only on an exact page. */
static bool stops_found_by_place(session t[2], const unsigned char *states)
{
    enum
    {
        STORIES = 512
    };

    litryn_live_snapshot snap[2];
    litryn_native_edit_view view[2];
    static size_t targets[2][STORIES];
    size_t stories[2];
    bool apart = false;
    for (size_t k = 0; k < 2; ++k)
    {
        CHECK(litryn_editor_session_snapshot(t[k].s, &snap[k]) == LITRYN_OK &&
              litryn_native_edit_get(snap[k].interaction, &view[k]) == LITRYN_OK);
        stories[k] = snapshot_story_targets(&snap[k], targets[k], STORIES);
    }
    CHECK(stories[0] && stories[0] == stories[1] && stories[0] < STORIES);
    for (size_t k = 0; k < 2; ++k)
    {
        const litryn_native_edit *other = snap[1 - k].interaction;
        for (size_t id = 0; id < 2 * view[k].count; ++id)
        {
            litryn_native_edit_stop at;
            litryn_native_edit_hit hit = {0};
            if (litryn_native_edit_stop_get(snap[k].interaction, view[k].identity, id, &at) !=
                LITRYN_OK)
            {
                continue;
            }
            /* Its text's number in the other session, whose stories before it may hold less. */
            size_t local = at.target;
            size_t first = 0;
            size_t story = 0;
            for (; story < stories[k] && local >= targets[k][story]; ++story)
            {
                local -= targets[k][story];
                first += targets[1 - k][story];
            }
            CHECK(story < stories[k]);
            const bool held = local < targets[1 - k][story];
            CHECK(!held ||
                  litryn_native_edit_stop_find(other, view[1 - k].identity, first + local,
                                               at.logical, at.after, at.page, &hit) == LITRYN_OK);
            CHECK((hit.outcome == LITRYN_NATIVE_EDIT_CARET) == (!k || (states[at.page] & 1)));
            if (hit.outcome != LITRYN_NATIVE_EDIT_CARET)
            {
                continue;
            }
            CHECK(hit.stop.target == first + local && hit.stop.page == at.page &&
                  hit.stop.logical == at.logical && hit.stop.after == at.after &&
                  hit.stop.x == at.x && hit.stop.top == at.top && hit.stop.bottom == at.bottom);
            apart = apart || hit.stop.id != id;
        }
    }
    return apart;
}

/* A source on its page's last line makes the next page exact too, from any other line its own page
 * alone: one-line paragraphs, eight a page, typed in one after another, take a new page at each
 * page's last one and nowhere else. */
static bool last_lines_take_the_next_page(void)
{
    enum
    {
        LINES = 8,
        PARAGRAPHS = 15 * LINES
    };

    size_t n = (size_t)snprintf(
        source, CAP,
        "\\style(basic,font-size:12pt,leading:18pt,space-before:0pt,space-after:0pt)\n"
        "\\document(style:basic)\n\\paginate(a,width:3in,height:2.5in,margin:0.25in){");
    for (size_t k = 0; k < PARAGRAPHS; ++k)
    {
        n += (size_t)snprintf(source + n, CAP - n, "%sLine %zu.", k ? "\n\n" : "", k);
    }
    n += (size_t)snprintf(source + n, CAP - n, "}\n");
    session t[2];
    CHECK(open_stopping(t, source, n, 1));
    size_t exact = 0;
    for (size_t k = 5 * LINES; k < 8 * LINES; ++k)
    {
        char from[16], to[16];
        snprintf(from, sizeof(from), "Line %zu.", k);
        snprintf(to, sizeof(to), "Line %zuZ.", k);
        litryn_vector whole[2] = {0};
        CHECK(stopping_edit(t, 1, from, to, whole));
        unsigned char states[PARAGRAPHS];
        const size_t pages = sections_pages(&whole[1]);
        CHECK(pages == PARAGRAPHS / LINES && page_states(&whole[1], pages, states));
        size_t now = 0;
        for (size_t p = 0; p < pages; ++p)
        {
            now += states[p] & 1;
        }
        /* The window and the first edit's page, then one page more at each last line. */
        const bool last = k % LINES == LINES - 1;
        CHECK(states[k / LINES] == 1 && (states[k / LINES + 1] & 1) == last &&
              now == (exact ? exact + last : 2));
        exact = now;
        litryn_vector_destroy(&whole[0]);
        litryn_vector_destroy(&whole[1]);
    }
    session_close(&t[0]);
    session_close(&t[1]);
    puts("PASS an edit on its page's last line makes the next page exact, on any other its own");
    return true;
}

/* A story retained while its pages are pending can prove an object on the first page
 * against the current source, even after its bytes moved. No completion or edit is needed. */
static bool stopped_object_read(void)
{
    size_t n = (size_t)snprintf(source, CAP,
                                "\\paginate(intro){A line here.}\n\\paginate(body){One "
                                "\\rectangle(width: 8pt, height: 8pt, fill: red) object.\n\n");
    for (size_t i = 0; i < 80; ++i)
    {
        n += (size_t)snprintf(source + n, CAP - n, "Paragraph %zu after the picture.\n\n", i);
    }
    n += (size_t)snprintf(source + n, CAP - n, "End.}\n");
    session t[2];
    CHECK(open_stopping(t, source, n, 2));
    litryn_vector whole[2] = {0}, objects[2] = {0};
    CHECK(stopping_edit(t, 2, "here", "somewhere", whole));
    const size_t pages = sections_pages(&whole[1]);
    unsigned char states[64];
    CHECK(pages > 2 && pages <= sizeof(states) && page_states(&whole[1], pages, states) &&
          (states[1] & 1) && !(states[2] & 1) && t[1].report.stories_retained);
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(litryn_editor_session_text_objects(t[i].s, t[i].report.revision, 1u << 20,
                                                 &objects[i]) == LITRYN_OK);
    }
    CHECK(objects[0].length > 32 && objects[0].length == objects[1].length &&
          !memcmp(objects[0].data, objects[1].data, objects[0].length));
    for (size_t i = 0; i < 2; ++i)
    {
        litryn_vector_destroy(&objects[i]);
        litryn_vector_destroy(&whole[i]);
        session_close(&t[i]);
        CHECK(!t[i].memory.live_count && !t[i].memory.metadata_error);
    }
    puts("PASS a retained story's first object reads at its new offset with later pages pending");
    return true;
}

/* A keep on page two is unchanged by editing a distant paragraph. The
 * paragraph causing a later keep can move to a new index. Check every
 * reported cause and its source against a session that uses no plans. */
static bool kept_paragraph_reasons(void)
{
    size_t n = (size_t)snprintf(source, CAP,
                                "\\style(k, keep-with-next: 1)\n"
                                "\\paginate(text,width: 5in,height: 2.6in,margin: 1in){"
                                "\\block(composer: line){First.\n\n");
    for (size_t i = 0; i < 32; ++i)
    {
        n += (size_t)snprintf(source + n, CAP - n,
                              "\\block(k){Kept %zu.}\n\nNext %zu.\n\nOther %zu.\n\n", i, i, i);
    }
    n += (size_t)snprintf(source + n, CAP - n, "Last.}}\n");
    session t[3] = {0};
    CHECK(n < CAP && open_three(t, source, n, false));
    const char *from[] = {"Other 30.", "Other 3.", "Extra.\n\nOther 3.", "Other 30x."};
    const char *to[] = {"Other 30x.", "Extra.\n\nOther 3.", "Other 3.", "Other 30."};
    for (size_t edit = 0; edit <= 4; ++edit)
    {
        if (edit)
        {
            CHECK(edit_all(t, 3, from[edit - 1], to[edit - 1], "keep cause after another edit"));
        }
        litryn_vector stated[3] = {0};
        for (size_t i = 0; i < 3; ++i)
        {
            CHECK(litryn_editor_session_explain(t[i].s, t[i].report.revision,
                                                t[i].report.publication, NULL, SIZE_MAX,
                                                &stated[i]) == LITRYN_OK);
            CHECK(litryn_vector_append(&stated[i], "", 1) == LITRYN_OK);
        }
        CHECK(strstr(stated[2].data, "\"reason\":\"keep-with-next\""));
        for (size_t i = 0; i < 2; ++i)
        {
            if (strcmp(stated[2].data, stated[i].data))
            {
                fprintf(stderr, "keep reasons after edit %zu, mode %zu, %zu bytes vs cold %zu\n",
                        edit, i, stated[i].length, stated[2].length);
            }
            CHECK(!strcmp(stated[2].data, stated[i].data));
        }
        for (size_t i = 0; i < 3; ++i)
        {
            litryn_vector_destroy(&stated[i]);
        }
    }
    CHECK(close_three(t));
    puts("PASS the reason and source of each keep survive distant edits and paragraph shifts");
    return true;
}

#include "exact_pages_checks.h"
#include "output_pages_checks.h"

/* Replacing and inserting text already in the story takes its existing plan. Compare
 * every publication with verify and cache-off, including a new, then repeated, blank. */
static bool repeated_paragraphs_find_their_plan(void)
{
    static const char text[] = "\\paginate(s){Hello.\n\nOne more.\n\nHello.\n\nDifferent.\n\nEnd.}";
    static const char *const edits[][2] = {
        {"Different.", "One more."},     {"End.", "One more.\n\nEnd."},
        {"End.", "\\blankline\n\nEnd."}, {"End.", "\\blankline\n\nEnd."},
        {"End.", "One more.\n\nEnd."},
    };
    session t[3];
    CHECK(open_three(t, text, sizeof(text) - 1, true));
    for (size_t i = 0; i < sizeof(edits) / sizeof(*edits); ++i)
    {
        CHECK(edit_all(t, 3, edits[i][0], edits[i][1], "a paragraph repeated at a new place"));
        size_t plans[2] = {0};
        CHECK(reuse_tuple(t[0].s, "planReuse", plans, 2) == 2);
        CHECK(plans[1] == (i == 2 ? 1u : 0u));
    }
    CHECK(close_three(t));
    puts("PASS repeated paragraphs find a matching plan at a different place");
    return true;
}

/* The cells and the hyphens of every line on the first `pages` pages. */
static bool set_lines(session *t, size_t pages, page_line *lines, size_t capacity, size_t *count)
{
    *count = 0;
    for (size_t p = 0; p < pages; ++p)
    {
        size_t n = 0;
        CHECK(page_lines(t, p, lines + *count, capacity - *count, &n));
        *count += n;
    }
    return true;
}

/* What the line search reads of a paragraph's own settings and shaping does not (LANGUAGE §6), set
 * on the style of every paragraph: no glyph is another, and each paragraph whose lines the setting
 * bears on has others, those that no edit is in among them. The first paragraph's
 * last line is short, for balanced lines to fill. */
static bool search_settings_follow_their_style(void)
{
    static const char text[] =
        "\\style(base, align: justify, hyphenate: true, hyphenate-limit: 1)\n"
        "\\document(style: base)\n"
        "\\paginate(a,width:3in,height:2in,margin:0.2in,columns:2){\\block(align: start){"
        "to be or we do go it is on up at my in of as if us so no by an he me ax ox hi lo pa ma re "
        "mi so to be}\n\n" ACROSS_TEXT " " ACROSS_TEXT "\n\nThe end.}\n";
    static const char *const edits[][2] = {
        {"-limit: 1", "-limit: 3"},        {"-limit: 3", "-limit: 3, hyphenate-zone: 0.5in"},
        {"zone: 0.5in", "zone: 5em"},      {", hyphenate-zone: 5em", ", hyphenate-across: false"},
        {"across: false", "across: true"}, {", hyphenate-across: true", ", balance-lines: true"},
        {", balance-lines: true", ""},
    };

    enum
    {
        PAGES = 12, /* More than it has; those out of view have no lines. */
        LINES = 256
    };

    session t[3];
    CHECK(open_three(t, text, sizeof(text) - 1, true));
    static page_line lines[2][LINES];
    size_t count[2];
    CHECK(set_lines(&t[2], PAGES, lines[0], LINES, &count[0]));
    for (size_t i = 0; i < sizeof(edits) / sizeof(*edits); ++i)
    {
        CHECK(edit_all(t, 3, edits[i][0], edits[i][1], "a search setting on a style"));
        CHECK(t[0].work.stage[LITRYN_STAGE_SHAPING].made == 0);
        page_line *was = lines[i % 2], *now = lines[(i + 1) % 2];
        const size_t before = count[i % 2];
        size_t *after = &count[(i + 1) % 2];
        CHECK(set_lines(&t[2], PAGES, now, LINES, after));
        bool other = before != *after;
        for (size_t k = 0; !other && k < before; ++k)
        {
            other = was[k].cells != now[k].cells || was[k].hyphen != now[k].hyphen;
        }
        if (!other)
        {
            fprintf(stderr, "\"%s\" set every line as it was\n", edits[i][1]);
        }
        CHECK(other);
    }
    CHECK(close_three(t));
    puts("PASS a hyphenation limit, zone or end across columns, or balanced lines, set on a style "
         "set every paragraph's lines again, equal to cold");
    return true;
}

/* A list's marker is a paragraph whose line takes no height, beside its item's first line, which it
 * is kept with. A paragraph of its text and settings, kept with the next, typed in its place is as
 * high as its strut, and the marker put back again stands beside its item, though each finds the
 * other's plan where it stands. */
static bool a_marker_and_a_paragraph_keep_their_heights(void)
{
    static const char text[] =
        "\\style(base,leading:18pt,space-before:0pt,space-after:0pt,composer:line)\n"
        "\\document(style:base)\n"
        "\\paginate(s){One.\n\n\\list{\\item{Two.}}\n\nThree.\n\nEnd.}\n";
    static const char *const edits[][2] = {
        {"\\list{\\item{Two.}}", "\\block(keep-with-next:1){\xe2\x80\xa2}"},
        {"\\block(keep-with-next:1){\xe2\x80\xa2}", "\\list{\\item{Two.}}"},
    };
    session t[3];
    CHECK(open_three(t, text, sizeof(text) - 1, true));
    for (size_t i = 0; i < sizeof(edits) / sizeof(*edits); ++i)
    {
        CHECK(edit_all(t, 3, edits[i][0], edits[i][1], "a marker's text typed as a paragraph"));
    }
    CHECK(close_three(t));
    puts("PASS a list's marker and a paragraph of its text take no plan of each other");
    return true;
}

/* Repeated text has many matching keys but only one previous position. A paragraph that stands is
 * found there at once. Each search for a new one may try that position and an equal plan from
 * either store: a new placement must not scan all copies for a matching cursor. */
static bool repeated_plans_have_bounded_probes(void)
{
    static const char *const units[] = {"\\blankline\n\n", "The same text.\n\n"};
    for (size_t u = 0; u < sizeof(units) / sizeof(*units); ++u)
    {
        char text[8192] = "\\paginate(s){";
        char added[512] = "";
        const size_t inserted = 16;
        for (size_t i = 0; i < 256; ++i)
        {
            strcat(text, units[u]);
            if (i < inserted)
                strcat(added, units[u]);
        }
        strcat(text, "End.}");
        strcat(added, "End.}");
        session t[3];
        CHECK(open_three(t, text, strlen(text), true));
        CHECK(edit_all(t, 3, "End.}", added, "repeated paragraphs placed again"));
        size_t plans[6] = {0};
        CHECK(reuse_tuple(t[0].s, "planReuse", plans, 6) == 6);
        CHECK(plans[0] && plans[4] && plans[4] <= plans[0] + 4 * (inserted + 1));
        CHECK(edit_all(t, 3, added, "End.}", "remove repeated paragraphs"));
        CHECK(close_three(t));
    }
    puts("PASS repeated paragraphs find an equal plan without scanning all placements");
    return true;
}

/* A split and join move later paragraphs, with and without two-line footnotes. Plans
 * found elsewhere have their lines placed as they are (PARAGRAPH_OPTIMIZATION "Owned
 * selected-plan reuse", `reuse_restacked`): equal to a cold open, the verifying session's too. */
static bool plans_found_elsewhere_are_placed_without_their_search(bool notes)
{
    size_t n = (size_t)snprintf(source, CAP, "\\paginate(body,margin:0.75in){");
    for (size_t p = 0; p < 120; ++p)
    {
        n += (size_t)snprintf(source + n, CAP - n,
                              "Paragraph %zu of the body has enough words to wrap across several "
                              "lines of its generated page, and then it goes on with more words, "
                              "so that it takes four or five lines of its page.%s\n\n",
                              p,
                              notes && p % 3 == 0
                                  ? "\\footnote{First line.\\newline A second line at the foot.}"
                                  : "");
    }
    n += (size_t)snprintf(source + n, CAP - n, "Last of it.}\n");
    session t[2];
    CHECK(open_stopping(t, source, n, 0));
    const char *joined = "Paragraph 3 of the body has enough words";
    const char *split = "Paragraph 3 of the body has\n\nenough words";
    size_t reuse[6] = {0};
    for (size_t step = 0; step < 2; ++step)
    {
        litryn_vector whole[2] = {0};
        CHECK(stopping_edit(t, 0, step ? split : joined, step ? joined : split, whole));
        for (size_t i = 0; i < 2; ++i)
        {
            CHECK(reuse_tuple(t[i].s, "planReuse", reuse, 6) == 6 && reuse[5] > 0);
            CHECK(equals_cold(t[i].s, &t[i].report));
        }
        CHECK(whole[0].length == whole[1].length);
        litryn_vector_destroy(&whole[0]);
        litryn_vector_destroy(&whole[1]);
    }
    session_close(&t[0]);
    session_close(&t[1]);
    printf("PASS %zu plans found elsewhere placed without their search equal a cold open\n",
           reuse[5]);
    return true;
}

/* The first flexible letter spacing or glyph scaling of a text comes with one paragraph, and goes
 * with it: the others, justified and ragged ones, keep their plans, made while the text had none
 * (PARAGRAPH_OPTIMIZATION "Owned selected-plan reuse"). Equal to a cold open, under verify too. */
static bool first_ranges_leave_other_plans(void)
{
    static const char text[] =
        "\\document(align: justify, hyphenate: false)\n"
        "\\paginate(a, width: 2.5in, height: 4in, margin: 0.25in){\n"
        "Counterrevolutionary incomprehensibilities internationalizations fill none of these "
        "lines.\n\n"
        "Short words fill the lines of this one well enough, or so it is to be hoped.\n\n"
        "\\block(align: start){Ragged lines leave what they leave, with these words too.}\n\n"
        "\\block(space-after: 0pt){The one that is given ranges has words for a few lines.}\n}\n";
    static const char *const ranges[] = {
        "letter-spacing: (min: -2%, max: 3%)", "glyph-scaling: (min: 98%, max: 102%)",
        "glyph-scaling: (min: 98%, max: 102%), letter-spacing: (min: -2%, max: 3%)"};
    session t[3];
    CHECK(open_three(t, text, sizeof(text) - 1, true));
    for (size_t k = 0; k < sizeof(ranges) / sizeof(*ranges); ++k)
    {
        for (size_t undone = 0; undone < 2; ++undone)
        {
            CHECK(edit_all(t, 3, undone ? NULL : "space-after: 0pt", undone ? NULL : ranges[k],
                           undone ? "without ranges again" : ranges[k]));
            size_t plans[2] = {0};
            CHECK(reuse_tuple(t[0].s, "planReuse", plans, 2) == 2);
            CHECK(plans[1] == 1); /* Its own alone is searched. */
        }
    }
    CHECK(close_three(t));
    puts("PASS a text's first letter spacing and glyph scaling leave the other paragraphs' plans");
    return true;
}

/* A name written before a paragraph's moves the text's strings, not what the paragraph says: its
 * lines stay the ones composed before, whose runs name their strings where they stood. Equal to a
 * cold open, under verify too. */
static bool moved_names_leave_kept_lines(void)
{
    static const char text[] =
        "\\document(hyphenate: true)\n"
        "\\paginate(a, width: 3in, height: 4in, margin: 0.25in){\n"
        "The first paragraph takes the language that the document names.\n\n"
        "\\block(language: \"de\", glyph-scaling: (min: 98%, max: 102%), align: justify)"
        "{Ein Absatz in seiner eigenen Sprache, der bleibt, wie er gesetzt war.}\n\n"
        "\\block(language: \"da\"){Endnu et afsnit, som beholder sine linjer.}\n}\n";
    static const char *const named[] = {
        "language: \"nl\", hyphenate: true", "font-family: \"Tinos\", hyphenate: true",
        "language: \"en-gb\", features: [\"ss01\"], hyphenate: true"};
    session t[3];
    CHECK(open_three(t, text, sizeof(text) - 1, true));
    for (size_t k = 0; k < sizeof(named) / sizeof(*named); ++k)
    {
        CHECK(edit_all(t, 3, "hyphenate: true", named[k], named[k]));
        CHECK(edit_all(t, 3, NULL, NULL, "without the name again"));
    }
    CHECK(close_three(t));
    puts("PASS a name written before a paragraph's leaves its composed lines");
    return true;
}

/* A publication of t made as the editor's are (PUBLISHING "Pending pages"): exact on the view's
 * pages [0, view) and pages [0, prefix); view 0: every page. Gives its pending pages and the pages
 * it matched in the last display. */
static bool window_prepare(session *t, size_t view, size_t prefix, size_t *pending, size_t *matched)
{
    some_pages(&t->native.demand, view);
    t->native.demand.built[1].end = prefix;
    CHECK(litryn_editor_session_prepare(t->s, &t->report) == LITRYN_OK &&
          t->report.phase == LITRYN_LIVE_READY && t->report.status == LITRYN_OK);
    t->native.demand = (litryn_page_demand){0};
    litryn_live_snapshot snap;
    litryn_vector whole = {0};
    CHECK(litryn_editor_session_snapshot(t->s, &snap) == LITRYN_OK &&
          snapshot_whole(&snap, &whole));
    const size_t pages = sections_pages(&whole);
    unsigned char states[512];
    CHECK(pages <= sizeof(states) && page_states(&whole, pages, states));
    litryn_vector_destroy(&whole);
    *pending = 0;
    for (size_t p = 0; p < pages; ++p)
    {
        *pending += states[p] != 1;
    }
    size_t reuse[2] = {0};
    CHECK(reuse_tuple(t->s, "pageReuse", reuse, 2) == 2);
    *matched = reuse[1];
    return true;
}

static bool window_edit(session *t, const char *from, size_t offset, size_t removed, const char *to)
{
    const size_t at = offset_of(t->s, from);
    CHECK(at != SIZE_MAX);
    const litryn_editor_source_change change = {at + offset, at + offset + removed, to, strlen(to)};
    litryn_editor_command command = {.sequence = ++t->sequence,
                                     .revision = t->report.revision,
                                     .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                     .changes = &change,
                                     .count = 1};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(t->s, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    return true;
}

static bool window_open(session *t, const char *text, size_t n)
{
    *t = (session){0};
    t->native = session_native;
    t->native.reuse_plans = true;
    t->native.update_sections = true;
    t->native.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    t->native.retention_allocator = litryn_allocator_system();
    t->policy = session_policy();
    t->policy.native = &t->native;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&t->memory), 8, &t->policy,
                                                  text, n, NULL, 0, NULL, &t->s) == LITRYN_OK);
    size_t pending, matched;
    return window_prepare(t, 0, 0, &pending, &matched);
}

#include "viewed_pages_checks.h"

/* A page asked for that shows a table's header or footer rows again has the page they stand on
 * built with it (PUBLISHING "Pending pages"). That page, built for its rows alone, is pending while
 * it shows rows again of a page that is not. */
static bool repeated_rows_bring_their_page(void)
{
    char text[4096];
    size_t n = (size_t)snprintf(
        text, sizeof(text),
        "\\style(basic,font-size:12pt,leading:18pt,space-before:0pt,space-after:0pt)\n"
        "\\document(style:basic)\n"
        "\\paginate(a,width:3in,height:2.5in,margin:0.25in){");
    /* The first ends in the middle of its third page, where the second begins. */
    for (size_t table = 0; table < 2; ++table)
    {
        n += (size_t)snprintf(text + n, sizeof(text) - n,
                              "\\table(cell-inset:0in,header-rows:1,footer-rows:1,"
                              "keep-together:false,stroke:black){"
                              "\\row{Head %zu | Note}\n",
                              table);
        for (size_t k = 0; k < (table ? 18u : 14u); ++k)
        {
            n += (size_t)snprintf(text + n, sizeof(text) - n, "\\row{Row %zu-%zu | %zu}\n", table,
                                  k, k);
        }
        n += (size_t)snprintf(text + n, sizeof(text) - n, "\\row{Foot %zu | End}}\n\n", table);
    }
    n += (size_t)snprintf(text + n, sizeof(text) - n, "}\n");
    CHECK(n < sizeof(text));
    session t[2];
    CHECK(open_stopping(t, text, n, 1));
    /* The first page shows the footer row of the third, which begins with the first table's rows
     * and shows the footer row of the second again, on the last page. */
    const size_t opened[] = {0, SIZE_MAX};
    CHECK(set_states(t, 0, 1, 0, opened));
    const size_t asked[] = {0, 2, 3, 5, SIZE_MAX};
    CHECK(set_states(t, 3, 4, 0, asked));
    litryn_vector whole[2] = {0};
    CHECK(completed_alike(t, whole));
    litryn_vector_destroy(&whole[0]);
    litryn_vector_destroy(&whole[1]);
    /* The first row taken out, so that every later row of its table moves up. */
    CHECK(stopping_edit(t, 1, "\\row{Row 0-0 | 0}\n", "", whole));
    stopped_pages left;
    CHECK(stopped_pages_of(whole, &whole[0], &left) && left.count == 6 && left.exact[0]);
    CHECK(left.exact[2] == left.exact[5]);
    size_t stops[3] = {0};
    CHECK(reuse_tuple(t[1].s, "pendingPages", stops, 3) == 3 && stops[0] && !stops[1]);
    litryn_vector_destroy(&whole[0]);
    litryn_vector_destroy(&whole[1]);
    CHECK(completed_alike(t, whole));
    litryn_vector_destroy(&whole[0]);
    litryn_vector_destroy(&whole[1]);
    CHECK(equals_cold(t[1].s, &t[1].report));
    session_close(&t[0]);
    session_close(&t[1]);
    /* A letter on the first page of a longer table: the last is exact for the footer row on it, and
     * those between, pending before, are none the edit changed. */
    n = (size_t)snprintf(text, sizeof(text),
                         "\\paginate(a,width:3in,height:2.5in,margin:0.25in){"
                         "\\table(header-rows:1,footer-rows:1,stroke:black){\\row{Head | Note}\n");
    for (size_t k = 0; k < 60; ++k)
    {
        n += (size_t)snprintf(text + n, sizeof(text) - n, "\\row{Row %zu | %zu}\n", k, k);
    }
    n += (size_t)snprintf(text + n, sizeof(text) - n, "\\row{Foot | End}}}\n");
    CHECK(n < sizeof(text));
    CHECK(open_stopping(t, text, n, 1));
    for (size_t k = 0; k < 2; ++k)
    {
        litryn_vector was = {0};
        litryn_live_snapshot snap;
        CHECK(litryn_editor_session_snapshot(t[0].s, &snap) == LITRYN_OK &&
              snapshot_whole(&snap, &was));
        CHECK(stopping_edit(t, 1, k ? "Row 2x |" : "Row 2 |", k ? "Row 2 |" : "Row 2x |", whole));
        CHECK(stopped_pages_of(whole, &was, &left) && left.count > 4 && left.exact[0] &&
              left.exact[left.count - 1]);
        for (size_t p = 1; p + 1 < left.count; ++p)
        {
            CHECK(!left.exact[p]);
        }
        litryn_vector_destroy(&was);
        litryn_vector_destroy(&whole[0]);
        litryn_vector_destroy(&whole[1]);
    }
    CHECK(completed_alike(t, whole));
    litryn_vector_destroy(&whole[0]);
    litryn_vector_destroy(&whole[1]);
    session_close(&t[0]);
    session_close(&t[1]);
    puts("PASS a page that shows a table's rows again brings the page they stand on, which is "
         "pending while it shows rows of one that is not built, and no page between them");
    return true;
}

/* A note read after its paragraph leaves the stop where it is, and pages never painted are blank
 * while they are pending. */
static bool stops_beside_notes_and_before_a_paint(void)
{
    char text[4096];
    size_t n;
    session t[2];
    litryn_vector whole[2] = {0};
    size_t stops[3] = {0};
    size_t stop = 0, changed = 0;
    /* A note set at the first page's foot is read after its paragraph, which runs on: the exact
     * page's lines are ranked in reading order and the stop stands, checked under verify against
     * the text captured whole. */
    n = (size_t)snprintf(text, sizeof(text),
                         "\\style(for: \\footnote, font-size: 8pt, leading: 10pt)\n"
                         "\\paginate(a,width:3in,height:2.4in,margin:0.25in){Opening "
                         "words\\footnote{A note at the foot.} of a paragraph");
    for (size_t k = 0; k < 40; ++k)
    {
        n += (size_t)snprintf(text + n, sizeof(text) - n, " that runs on and on");
    }
    n += (size_t)snprintf(text + n, sizeof(text) - n, ".}\n");
    CHECK(n < sizeof(text));
    CHECK(open_stopping(t, text, n, 0));
    /* Words added at its opening, so that every later line moves. */
    CHECK(stopping_edit(t, 1, "Opening words",
                        "Opening words, and more words than these at the opening of it,", whole));
    CHECK(sections_pages(&whole[0]) >= 3 && reuse_tuple(t[1].s, "pendingPages", stops, 3) == 3 &&
          stops[0] == sections_pages(&whole[0]) - 1 && !stops[1] && !stops[2]);
    CHECK(stopped_at(whole, &whole[0], &stop, &changed) && stop == 1);
    litryn_vector_destroy(&whole[0]);
    litryn_vector_destroy(&whole[1]);
    session_close(&t[0]);
    session_close(&t[1]);
    /* No page is shown yet, so none has a last paint to keep: the first publication stops at its
     * first page all the same, every later page pending and blank, an empty page of its paper's
     * size. Then paragraphs added at its start bring new last pages: the stop stands past the
     * edit's own page, and every pending page, the new ones too, is blank. */
    n = (size_t)snprintf(text, sizeof(text), "\\paginate(a,width:3in,height:2.4in,margin:0.25in){");
    for (size_t k = 0; k < 12; ++k)
    {
        n +=
            (size_t)snprintf(text + n, sizeof(text) - n,
                             "Paragraph %zu has words enough to wrap across a line or two.\n\n", k);
    }
    n += (size_t)snprintf(text + n, sizeof(text) - n, "The end.}\n");
    CHECK(n < sizeof(text));
    CHECK(open_stopping(t, text, n, 1));
    CHECK(reuse_tuple(t[1].s, "pendingPages", stops, 3) == 3 && stops[0] >= 2 && !stops[1] &&
          stops[2] == stops[0]);
    {
        litryn_live_snapshot snap;
        litryn_vector opened = {0};
        unsigned char states[64] = {0};
        CHECK(litryn_editor_session_snapshot(t[1].s, &snap) == LITRYN_OK &&
              snapshot_whole(&snap, &opened));
        const size_t count = sections_pages(&opened);
        CHECK(count == stops[0] + 1 && count <= sizeof(states) &&
              page_states(&opened, count, states) && states[0] == 1);
        const char *from = NULL;
        for (size_t p = 1; p < count; ++p)
        {
            const unsigned char *paint;
            size_t length;
            CHECK(states[p] == 4 && page_paint_from(&opened, &from, p, &paint, &length));
            /* Its svg's opening alone. */
            CHECK(length > 5 && !memcmp(paint, "<svg ", 5) &&
                  memchr(paint, '>', length) == (const void *)(paint + length - 1));
        }
        litryn_vector_destroy(&opened);
    }
    char added[2048];
    size_t a = 0;
    for (size_t k = 0; k < 12; ++k)
    {
        a +=
            (size_t)snprintf(added + a, sizeof(added) - a, "Added paragraph %zu has words.\n\n", k);
    }
    a += (size_t)snprintf(added + a, sizeof(added) - a, "Paragraph 0 has");
    CHECK(a < sizeof(added));
    const size_t opened_pages = stops[0] + 1;
    CHECK(stopping_edit(t, 1, "Paragraph 0 has", added, whole));
    CHECK(stopped_at(whole, &whole[0], &stop, &changed) && stop <= 3 &&
          sections_pages(&whole[0]) > opened_pages && opened_pages > stop);
    CHECK(reuse_tuple(t[1].s, "pendingPages", stops, 3) == 3 &&
          stops[0] == sections_pages(&whole[0]) - stop && stops[2] == stops[0]);
    litryn_vector_destroy(&whole[0]);
    litryn_vector_destroy(&whole[1]);
    session_close(&t[0]);
    session_close(&t[1]);
    puts("PASS a stop stands past a note at the exact page's foot, and pages without a last paint "
         "are pending and blank");
    return true;
}

#include "break_checks.h"
#include "counted_work_checks.h"

#include "counted_depth_checks.h"
#include "empty_paragraph_checks.h"
#include "glyph_run_session_checks.h"
#include "kept_cells_checks.h"
#include "kept_text_checks.h"
#include "open_scopes_checks.h"
#include "packet_name_checks.h"
#include "packet_sent_checks.h"
#include "page_moves_checks.h"
#include "page_pass_checks.h"
#include "pending_font_checks.h"
#include "problem_edits_checks.h"
#include "publication_allocation_checks.h"
#include "publication_footnote_checks.h"
#include "publication_reveal_checks.h"
#include "reference_checks.h"
#include "repeated_text_checks.h"
#include "resumed_search_session_checks.h"
#include "splice_allocation_checks.h"
#include "text_pages_checks.h"
#include "text_wrap_checks.h"
#include "trusted_lua_checks.h"
/* After it: trusted sessions. */
#include "trusted_calls_checks.h"

/* What the layout of a text warns of is told where that text now stands: of one kept as the file
 * grows before it, of a running header, and of one whose layout, stopped at the pages in view, a
 * later publication goes on with. */
static bool warnings_stand_with_their_text(void)
{
#define LONG_WORD "Immeasurablylongwordsthatfitintonoline"
#define LONG_HEAD "Interchangeableheadersthatfitintonoline"
    size_t n = (size_t)snprintf(source, CAP, "%s",
                                "\\style(whole, hyphenate: false)\n\\document(style: whole)\n"
                                "\\paginate(b, width: 3.5in, height: 5in, margin: 0.75in)"
                                "{Beta words.}\n"
                                "\\paginate(a, width: 3.5in, height: 5in, margin: 0.75in, "
                                "header: {" LONG_HEAD "}){Alpha.\n\n" LONG_WORD "\n\n");
    for (size_t p = 0; p < 60; ++p)
    {
        n += (size_t)snprintf(source + n, CAP - n, "Line %zu.\n\n", p);
    }
    n += (size_t)snprintf(source + n, CAP - n, "Last.}\n");

    static const struct
    {
        const char *from, *to;
        size_t exact;
    } edits[] = {
        {"Beta", "Busy beta", 0}, {"Line 3.", "Line 3.\n\nOne more.", 1}, {"Busy", "A", 1}};

    session t[2];
    CHECK(open_stopping(t, source, n, 0));
    const size_t count = sizeof(edits) / sizeof(*edits);
    for (size_t i = 0; i <= count + 1; ++i)
    {
        litryn_vector whole[2] = {0};
        CHECK(!i || (i <= count ? stopping_edit(t, edits[i - 1].exact, edits[i - 1].from,
                                                edits[i - 1].to, whole)
                                : completed_alike(t, whole)));
        litryn_vector_destroy(&whole[0]);
        litryn_vector_destroy(&whole[1]);
        for (size_t k = 0; k < 2; ++k)
        {
            const bool told = warned_at(&t[k], LITRYN_PUBLISHING_WARNING_OVERFULL, LONG_WORD) &&
                              warned_at(&t[k], LITRYN_PUBLISHING_WARNING_OVERFULL, LONG_HEAD);
            if (!told)
            {
                fprintf(stderr, "after %zu edits, session %zu\n", i, k);
            }
            CHECK(told);
        }
    }
    session_close(&t[0]);
    session_close(&t[1]);
#undef LONG_WORD
#undef LONG_HEAD
    puts("PASS a text's warnings stand with it, kept or completed");
    return true;
}

/* The default mode's cases, which ctest runs in shards. */
static bool locality_cases(case_selection *selection)
{
    bool passed = true;
    SESSION_CASE(unrelated_growth());
    SESSION_CASE(long_editing_keeps_memory());
    SESSION_CASE(left_stories_hold_their_own_words());
    SESSION_CASE(dependencies_invalidate());
    SESSION_CASE(left_out_styles_invalidate());
    SESSION_CASE(refused_blocks_follow_styles());
    SESSION_CASE(margin_text_readers());
    SESSION_CASE(side_marks_follow_breaks());
    SESSION_CASE(repeated_text_and_transforms());
    SESSION_CASE(retained_problems());
    SESSION_CASE(warnings_stand_with_their_text());
    SESSION_CASE(retained_blank_keeps_marker());
    SESSION_CASE(marker_edits(40));
    SESSION_CASE(marker_edits(400));
    SESSION_CASE(marker_edits(800));
    SESSION_CASE(edits_inside_keep_groups());
    SESSION_CASE(shared_values_invalidate());
    SESSION_CASE(shown_values_invalidate());
    SESSION_CASE(value_functions_invalidate());
    SESSION_CASE(lua_arguments_read_values());
    SESSION_CASE(resources_invalidate());
    SESSION_CASE(cache_off());
    SESSION_CASE(retained_story_edits());
    SESSION_CASE(an_edit_collects_its_paragraphs());
    SESSION_CASE(moved_lines_keep_their_paint_units());
    SESSION_CASE(other_text_under_the_same_glyphs());
    SESSION_CASE(context_summary_edits());
    SESSION_CASE(notes_keep_their_lines());
    SESSION_CASE(a_page_far_from_an_edit_keeps_its_cells());
    SESSION_CASE(letters_by_notes_take_the_realization());
    SESSION_CASE(letters_by_maths_take_the_realization());
    SESSION_CASE(ids_are_given_to_text_that_stands());
    SESSION_CASE(letters_by_contents_take_the_realization());
    SESSION_CASE(letters_by_pictures_take_the_realization());
    SESSION_CASE(trust_makes_the_text_again());
    SESSION_CASE(places_follow_their_paragraphs(false));
    SESSION_CASE(places_follow_their_paragraphs(true));
    SESSION_CASE(letters_beside_contents_are_one_paragraphs());
    SESSION_CASE(colours_follow_their_styles());
    SESSION_CASE(edits_between_publications_agree());
    SESSION_CASE(commands_in_several_paragraphs_agree());
    SESSION_CASE(joins_near_the_start_are_taken_at_any_length());
    SESSION_CASE(declared_inputs_equal_cold());
    SESSION_CASE(empty_item_marker_edits());
    SESSION_CASE(empty_bodies_follow_their_source());
    SESSION_CASE(empty_inputs_take_no_word_edges());
    SESSION_CASE(splits_shape_alone());
    SESSION_CASE(pages_on_mixed_paper());
    SESSION_CASE(a_letter_takes_its_other_pages());
    SESSION_CASE(retained_page_chunks_end_with_their_session());
    SESSION_CASE(margin_story_order());
    SESSION_CASE(orders_keep_their_cells());
    SESSION_CASE(kept_lines_take_their_edges());
    SESSION_CASE(comments_move_what_follows());
    SESSION_CASE(pages_show_other_paragraphs());
    SESSION_CASE(lanes_leave_other_pages());
    SESSION_CASE(pages_move_apart());
    SESSION_CASE(repeated_rows_pass_with_their_pages());
    SESSION_CASE(tables_keep_their_paint());
    SESSION_CASE(sparse_table_paint());
    SESSION_CASE(empty_inputs_pass_with_their_pages());
    SESSION_CASE(numbers_of_notes_move_with_their_lines());
    SESSION_CASE(empty_lines_move_with_their_paragraphs());
    SESSION_CASE(lines_tell_who_gives_their_words());
    SESSION_CASE(lines_tell_how_their_words_are_written());
    SESSION_CASE(lines_of_one_look_are_told_apart());
    SESSION_CASE(lines_read_their_ends_anew());
    SESSION_CASE(lines_read_the_text_of_pending_pages());
    SESSION_CASE(margin_moves_body());
    SESSION_CASE(answers_are_of_the_publication_shown(false) &&
                 answers_are_of_the_publication_shown(true));
    SESSION_CASE(section_transport_allocation_failures());
    SESSION_CASE(a_paragraph_more_takes_the_others());
    SESSION_CASE(paths_moved_apart_converge_by_cost_to_go());
    SESSION_CASE(phase_shifts_converge_by_least_completion());
    SESSION_CASE(equal_lengths_converge_past_their_change());
    SESSION_CASE(folded_completions_go_on_as_their_group());
    SESSION_CASE(lines_begun_inside_a_ligature_resume());
    SESSION_CASE(joined_letters_and_embedded_words_hang_as_cold());
    SESSION_CASE(another_way_to_an_edit_is_kept());
    SESSION_CASE(dead_starts_retire_alike_when_resumed());
    SESSION_CASE(paragraphs_with_first_lines_resume());
    SESSION_CASE(parts_between_forced_breaks_keep_their_lines());
    SESSION_CASE(a_letter_writes_its_own_targets());
    SESSION_CASE(pending_pages_keep_their_paint());
    SESSION_CASE(pending_pages_copy_no_line());
    SESSION_CASE(pending_pages_keep_their_pictures());
    SESSION_CASE(pending_pages_keep_their_faces());
    SESSION_CASE(plans_composed_twice());
    SESSION_CASE(completions_after_stopped_edits());
    SESSION_CASE(burst_then_completion(100, 6, 1));
    SESSION_CASE(burst_then_completion(30, 5, 3));
    SESSION_CASE(exact_pages_follow_the_edit());
    SESSION_CASE(exact_pages_follow_an_edit_after_a_note());
    SESSION_CASE(an_asked_page_of_several_stories_is_exact());
    SESSION_CASE(a_reveal_at_a_story_end_asks_its_page());
    SESSION_CASE(a_reveal_of_a_structural_place_finds_its_page());
    SESSION_CASE(find_counts_matches_and_rounds_them_outward());
    SESSION_CASE(stopped_object_read());
    SESSION_CASE(exact_pages_are_a_set(""));
    SESSION_CASE(exact_pages_are_a_set(A_HEADER));
    SESSION_CASE(an_edit_makes_its_page_exact_in_every_text());
    SESSION_CASE(pending_pages_hold_no_lines());
    SESSION_CASE(pending_pictures_stand_nowhere());
    SESSION_CASE(objects_past_their_lines_stand_under_text());
    SESSION_CASE(empty_inputs_stand_among_pending_pages());
    SESSION_CASE(broken_boxes_reach_their_other_pages());
    SESSION_CASE(pending_pages_hold_no_repeated_row());
    SESSION_CASE(captured_stop_intervals());
    SESSION_CASE(relocation_reads_its_page(8));
    SESSION_CASE(relocation_reads_its_page(64));
    SESSION_CASE(a_selection_makes_its_ends_exact());
    SESSION_CASE(a_moved_view_keeps_the_exact_pages());
    SESSION_CASE(a_text_in_error_keeps_its_exact_pages());
    SESSION_CASE(pages_far_from_the_view_are_let_go(""));
    SESSION_CASE(pages_far_from_the_view_are_let_go(A_HEADER));
    SESSION_CASE(blank_lines_stay_pending_beside_an_edit());
    SESSION_CASE(last_lines_take_the_next_page());
    SESSION_CASE(source_pages_by_reach());
    SESSION_CASE(taken_pages_stay_exact());
    SESSION_CASE(a_new_last_page_takes_the_splice());
    SESSION_CASE(a_view_past_the_text_makes_no_page_exact());
    SESSION_CASE(completed_pages_match_after_another_edit());
    SESSION_CASE(repeated_paragraphs_find_their_plan());
    SESSION_CASE(a_marker_and_a_paragraph_keep_their_heights());
    SESSION_CASE(repeated_plans_have_bounded_probes());
    SESSION_CASE(plans_found_elsewhere_are_placed_without_their_search(false));
    SESSION_CASE(plans_found_elsewhere_are_placed_without_their_search(true));
    SESSION_CASE(first_ranges_leave_other_plans());
    SESSION_CASE(moved_names_leave_kept_lines());
    SESSION_CASE(split_past_last_body_line());
    SESSION_CASE(a_paragraph_over_two_pages_leaves_none_pending());
    SESSION_CASE(a_completion_reads_changed_values());
    SESSION_CASE(an_edit_after_a_completion_makes_its_own_paragraphs());
    SESSION_CASE(repeated_rows_bring_their_page());
    SESSION_CASE(stops_beside_notes_and_before_a_paint());
    SESSION_CASE(allocation_failures());
    SESSION_CASE(table_paint_allocation_failures());
    SESSION_CASE(graph_text_chunks_follow_edits());
    SESSION_CASE(graph_chunks_inside_long_containers());
    SESSION_CASE(graph_across_completion());
    SESSION_CASE(cells_follow_the_exact_lines());
    SESSION_CASE(twins_keep_their_runs());
    SESSION_CASE(deleted_lines_leave_their_runs());
    SESSION_CASE(long_paragraph_takes_its_runs());
    SESSION_CASE(runs_out_of_view_follow_their_lines());
    SESSION_CASE(elsewhere_pages());
    SESSION_CASE(first_and_last_paragraphs_take_their_edits());
    SESSION_CASE(layout_inputs_follow_neighbouring_edits());
    SESSION_CASE(text_typed_at_paragraph_starts());
    SESSION_CASE(pending_pages_keep_the_placement_proof());
    SESSION_CASE(several_stories_pages());
    SESSION_CASE(paragraph_boxes_invalidate());
    SESSION_CASE(box_width_follows_direction());
    SESSION_CASE(scripts_follow_edits());
    SESSION_CASE(text_layout_fails_at_stands_in());
    SESSION_CASE(options_in_error_keep_the_text());
    SESSION_CASE(long_page_labels());
    SESSION_CASE(running_heads_follow_edits());
    SESSION_CASE(artwork_paint_inputs_follow_edits());
    SESSION_CASE(use_inputs_follow_the_inspector());
    SESSION_CASE(uses_placed_from_the_page());
    SESSION_CASE(copies_have_their_own_boxes());
    SESSION_CASE(uses_are_painted_as_they_are_written());
    SESSION_CASE(lua_valued_options_follow_edits());
    SESSION_CASE(lua_text_stroke_follows_edits());
    SESSION_CASE(named_lists_follow_edits());
    SESSION_CASE(running_heads_by_owner());
    SESSION_CASE(reference_shows());
    SESSION_CASE(hyphenation_rules_follow_edits());
    SESSION_CASE(page_references_settle());
    SESSION_CASE(page_numbers_follow_edits());
    SESSION_CASE(edges_read_the_edited_paragraphs());
    SESSION_CASE(edges_read_what_is_near_an_edit());
    SESSION_CASE(word_edges_read_the_text_beside_a_kept_line());
    SESSION_CASE(page_references_across_stories());
    SESSION_CASE(region_tops_follow_edits());
    SESSION_CASE(paginate_opening_tops());
    SESSION_CASE(balanced_columns_follow_edits());
    SESSION_CASE(balanced_columns_mixed());
    SESSION_CASE(styled_openings_move());
    SESSION_CASE(shown_values_are_read_by_name());
    SESSION_CASE(split_lanes_follow_edits());
    SESSION_CASE(many_columns());
    SESSION_CASE(span_bands_follow_edits());
    SESSION_CASE(span_chapters_follow_edits());
    SESSION_CASE(breaks_end_keeps());
    SESSION_CASE(break_atoms_follow_edits());
    SESSION_CASE(blocks_start_after_breaks());
    SESSION_CASE(space_stays_after_a_page_break());
    SESSION_CASE(balanced_lines_follow_edits());
    SESSION_CASE(orphans_and_widows_default());
    SESSION_CASE(widows_end_a_column_early());
    SESSION_CASE(hyphens_across_follow_edits());
    SESSION_CASE(search_settings_follow_their_style());
    SESSION_CASE(endnotes_follow_edits());
    SESSION_CASE(grid_follows_edits());
    SESSION_CASE(tabs_follow_direction());
    SESSION_CASE(repeated_rows_follow_edits());
    SESSION_CASE(repeated_rows_never_fit());
    SESSION_CASE(lines_found_again_show_their_numbers());
    SESSION_CASE(footnotes_follow_edits());
    SESSION_CASE(footnoted_pages_follow_edits());
    SESSION_CASE(long_paragraphs_marks_are_numbered_again());
    SESSION_CASE(notes_anywhere_read_their_paragraphs());
    SESSION_CASE(notes_stand_after_a_longer_one());
    SESSION_CASE(headings_come_back_from_the_page_after());
    SESSION_CASE(drop_caps_follow_direction());
    SESSION_CASE(indent_next_recomposes_next());
    SESSION_CASE(moved_lines_equal_built());
    SESSION_CASE(completed_pages_keep_their_runs());
    SESSION_CASE(partial_run_paint());
    SESSION_CASE(kept_paragraph_reasons());
    return passed;
}

int main(int argc, char **argv)
{
    test_allocator_state fonts = {0};
    if (!session_fonts(&fonts))
        return 1;
    int result = 0;
    if (argc == 2 && !strcmp(argv[1], "--exact-set"))
    {
        result =
            pages_far_from_the_view_are_let_go("") &&
                    pages_far_from_the_view_are_let_go(A_HEADER) && side_marks_follow_breaks() &&
                    stopped_object_read() && exact_pages_are_a_set("") &&
                    exact_pages_are_a_set(A_HEADER) &&
                    an_edit_makes_its_page_exact_in_every_text() && pending_pages_hold_no_lines() &&
                    pending_pictures_stand_nowhere() &&
                    objects_past_their_lines_stand_under_text() &&
                    broken_boxes_reach_their_other_pages() &&
                    pending_pages_hold_no_repeated_row() && captured_stop_intervals() &&
                    relocation_reads_its_page(8) && relocation_reads_its_page(64) &&
                    a_selection_makes_its_ends_exact() && a_moved_view_keeps_the_exact_pages() &&
                    a_text_in_error_keeps_its_exact_pages() &&
                    pages_far_from_the_view_are_let_go("") &&
                    pages_far_from_the_view_are_let_go(A_HEADER) &&
                    blank_lines_stay_pending_beside_an_edit() && last_lines_take_the_next_page() &&
                    source_pages_by_reach() && an_asked_page_of_several_stories_is_exact() &&
                    a_reveal_at_a_story_end_asks_its_page() &&
                    a_reveal_of_a_structural_place_finds_its_page()
                ? 0
                : 1;
    }
    else if (argc == 2 && !strcmp(argv[1], "--layout-failures"))
    {
        result = text_layout_fails_at_stands_in() && options_in_error_keep_the_text() &&
                         scripts_follow_edits()
                     ? 0
                     : 1;
    }
    else if (argc == 2 && !strcmp(argv[1], "--copies-allocation"))
    {
        result = copies_survive_refused_allocations() ? 0 : 1;
    }
    else if (argc == 3 && !strcmp(argv[1], "--splice-allocation"))
    {
        result = splices_survive_refused_allocations(false, argv[2]) ? 0 : 1;
    }
    else if (argc == 3 && !strcmp(argv[1], "--splice-allocation-calls"))
    {
        result = splices_survive_refused_allocations(true, argv[2]) ? 0 : 1;
    }
    else if (argc == 3 && !strcmp(argv[1], "--counted-work"))
    {
        work_test part = {.kind = WORK_ONE_TEXT};
        CHECK(test_part(argv[2], &part.part, &part.parts));
        result = counted_work(&part, NULL) ? 0 : 1;
    }
    else if (argc == 2 && !strcmp(argv[1], "--counted-work-texts"))
    {
        result = counted_work(&(work_test){WORK_SEVERAL_TEXTS, 1, 1}, NULL) ? 0 : 1;
    }
    else if (argc == 2 && !strcmp(argv[1], "--counted-work-worn"))
    {
        result = counted_work(&(work_test){WORK_WORN_TEXT, 1, 1}, NULL) ? 0 : 1;
    }
    else if ((argc == 2 || argc == 3) && !strcmp(argv[1], "--counted-work-table"))
    {
        result = counted_work(NULL, argc == 3 ? argv[2] : NULL) ? 0 : 1;
    }
    else if (argc == 2 &&
             (!strcmp(argv[1], "--counted-depth") || !strcmp(argv[1], "--counted-depth-table")))
    {
        result = counted_depth(argv[1][15] != '\0', NULL) ? 0 : 1;
    }
    else if (argc == 6 && !strcmp(argv[1], "--counted-depth-profile"))
    {
        /* A name as the table has it, its levels, how often it is opened, the letters typed. */
        const depth_profile profile = {argv[2], strtoul(argv[3], NULL, 10),
                                       strtoul(argv[4], NULL, 10), strtoul(argv[5], NULL, 10)};
        result = counted_depth(false, &profile) ? 0 : 1;
    }
    else if (argc == 2 && !strcmp(argv[1], "--text-wraps"))
    {
        result = anchored_wraps() && objects_past_their_line() && wraps_between_texts() &&
                         wraps_on_later_pages() && wrapped_objects_go_with_their_text() &&
                         objects_go_where_their_line_does() && objects_end_a_cell()
                     ? 0
                     : 1;
    }
    else if (argc == 2 && !strcmp(argv[1], "--references"))
    {
        result = references_follow_names() ? 0 : 1;
    }
    else if (argc == 2 && !strcmp(argv[1], "--kept-texts"))
    {
        result = kept_texts_follow_other_edits() ? 0 : 1;
    }
    else if (argc == 2 && !strcmp(argv[1], "--packet-units"))
    {
        result = names_tell_units() && a_unit_is_read_from_its_page() &&
                         a_letter_sends_its_own_line() && a_line_of_other_cells_alone_is_sent() &&
                         a_note_sends_nothing_of_the_next_text() &&
                         a_packet_of_repeated_texts_alone_is_read()
                     ? 0
                     : 1;
    }
    else if (argc == 2 && !strcmp(argv[1], "--text-pages"))
    {
        result = texts_have_their_own_pages() && copies_by_what_they_ask() &&
                         a_header_is_composed_where_it_is_seen()
                     ? 0
                     : 1;
    }
    else if (argc == 2 && !strcmp(argv[1], "--page-passes"))
    {
        result =
            breaks_are_counted_from_the_lines() && a_second_composition_sets_out_from_the_first() &&
                    page_passes_from_their_own() && contents_pages_follow_what_is_written_anew() &&
                    pages_follow_what_an_edit_moves() &&
                    pages_that_stand_as_assumed_are_set_once() &&
                    a_page_number_brought_shows_its_page() && page_passes_come_and_go() &&
                    page_passes_survive_refusals()
                ? 0
                : 1;
    }
    else if (argc == 2 && !strcmp(argv[1], "--output-pages"))
    {
        result = an_output_composes_its_pages() && an_output_checks_pending_pages() ? 0 : 1;
    }
    else if (argc == 2 && !strcmp(argv[1], "--places-apart"))
    {
        result = places_apart_are_placed_alone() ? 0 : 1;
    }
    else if (argc == 2 && !strcmp(argv[1], "--open-scopes"))
    {
        result = walks_go_on_inside_open_scopes() ? 0 : 1;
    }
    else if (argc == 2 && !strcmp(argv[1], "--problems"))
    {
        result = values_in_error_go_on() && problems_go_on_beside_page_numbers() &&
                         problems_follow_declarations() && unknown_commands_go_on() &&
                         a_letter_after_the_only_paginate_leaves_no_pages() &&
                         calls_follow_what_is_declared() && calls_awaiting_trust_are_their_bytes()
                     ? 0
                     : 1;
    }
    else if (argc == 2 && !strcmp(argv[1], "--trusted-calls"))
    {
        result = calls_follow_what_their_lua_reads() && calls_follow_their_files() &&
                         completions_follow_changed_files() && calls_are_taken_with_their_text() &&
                         any_number_of_commands_are_declared() &&
                         calls_refuse_where_a_new_session_does() && calls_name_what_goes() &&
                         calls_settle_with_the_pages()
                     ? 0
                     : 1;
    }
    else if (argc == 2 && !strcmp(argv[1], "--burst-capacity"))
    {
        /* A sanitizer tree's reduced size: the main suite's 100 pages reach the same code. */
        result = burst_then_completion(test_size_reduced() ? 100 : 400, 8, 1) ? 0 : 1;
    }
    else if (argc == 4 || argc == 5)
        result = profile((size_t)atoi(argv[1]), (size_t)atoi(argv[2]), (size_t)atoi(argv[3]),
                         argc == 5 ? (size_t)atoi(argv[4]) : 0)
                     ? 0
                     : 1;
    else
    {
        return run_case_lists(argc, argv, locality_cases, NULL, &fonts);
    }
    litryn_font_opentype_destroy(session_native.fonts);
    return result;
}
