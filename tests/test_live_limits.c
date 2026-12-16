/* Controlled private counter-endpoint witness. Include the owning implementation
 * so impossible-to-reach uint64 endpoints can be set without a production setter
 * or billions of source edits. All checked operations below are production APIs. */
#include "../app/live_session.c"
#include "native_policy.h"
#include "platform.h"
#include "test.h"
#include "test_live_native.h"

static bool counter_boundaries(void)
{
    static const char source[] = "\\paginate(s){X}\n";
    const size_t length = sizeof(source) - 1;
    const size_t text = (size_t)(strchr(source, 'X') - source);
    litryn_live_policy policy = session_policy();
    litryn_live_session *s = NULL;
    CHECK(litryn_live_create(litryn_allocator_system(), UINT64_MAX, &policy, source, length, &s) ==
          LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_live_prepare(s, UINT64_MAX, 1, UINT64_MAX, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    CHECK(litryn_live_adopt(s, UINT64_MAX, 1, UINT64_MAX, report.publication) == LITRYN_OK);
    s->state.attempts = UINT64_MAX;
    report.attempt = 123;
    CHECK(litryn_live_prepare(s, UINT64_MAX, 1, 1, &report) == LITRYN_ERROR_LIMIT &&
          report.attempt == 123);
    s->state.attempts = 1;
    s->state.publications = UINT64_MAX;
    CHECK(litryn_live_prepare(s, UINT64_MAX, 1, 1, &report) == LITRYN_ERROR_LIMIT &&
          report.attempt == 123);
    s->state.publications = 1;
    litryn_live_update update = {.revision = 123};
    s->state.authored_spliced = SIZE_MAX;
    const litryn_source_edit edit = {text, 1, "Y", 1};
    CHECK(litryn_live_apply(s, UINT64_MAX, 1, &edit, 1, &update) == LITRYN_ERROR_LIMIT &&
          update.revision == 123);
    s->state.authored_spliced = 0;
    s->state.canonical = SIZE_MAX;
    s->state.derived = false;
    CHECK(litryn_live_prepare(s, UINT64_MAX, 1, 1, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_FRONTEND && report.status == LITRYN_ERROR_LIMIT);
    litryn_live_snapshot old;
    CHECK(litryn_live_snapshot_get(s, false, &old) == LITRYN_OK && old.publication == 1 &&
          old.source_length == length && old.source[text] == 'X');
    CHECK(litryn_source_revision(s->source) == 1);
    litryn_live_destroy(s);
    puts("PASS live counter endpoints: epoch, attempts/publications and frontend "
         "counters never wrap; prior publication unchanged");
    return true;
}

#if LITRYN_NATIVE_RASTER
/* A decode that runs out of memory, or past a caller's allowance, names problem 3217 wherever it
 * is reported (compile and the editor's refusals share litryn_publication_image_hint); a reader's
 * own refusal wins, and another failure names no problem. */
static bool memory_refusal_is_3217(void)
{
    const litryn_raster_refusal none = {.jpeg = LITRYN_JPEG_ADMITTED,
                                        .pdf = LITRYN_PDF_ADMITTED,
                                        .svg = LITRYN_SVG_ADMITTED,
                                        .png = LITRYN_PNG_ADMITTED};
    CHECK(litryn_publication_image_hint(none, LITRYN_ERROR_OUT_OF_MEMORY) ==
          LITRYN_PUBLISHING_HINT_IMAGE_MEMORY);
    CHECK(litryn_publication_image_hint(none, LITRYN_ERROR_LIMIT) ==
          LITRYN_PUBLISHING_HINT_IMAGE_MEMORY);
    CHECK(LITRYN_PUBLISHING_HINT_PROBLEM_BASE + (unsigned)LITRYN_PUBLISHING_HINT_IMAGE_MEMORY ==
          3217);
    CHECK(litryn_publication_image_hint(none, LITRYN_ERROR_INVALID_ARGUMENT) ==
          LITRYN_PUBLISHING_HINT_NONE);
    litryn_raster_refusal cut = none;
    cut.png = LITRYN_PNG_TRUNCATED;
    CHECK(litryn_publication_image_hint(cut, LITRYN_ERROR_OUT_OF_MEMORY) ==
          LITRYN_PUBLISHING_HINT_IMAGE_TRUNCATED);
    puts("PASS an image decode out of memory or past its allowance names problem 3217");
    return true;
}
#endif

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
static bool put(const char *path, const char *text)
{
    (void)remove(path);
    if (!text)
    {
        return true;
    }
    FILE *const f = fopen(path, "wb");
    const bool written = f && fputs(text, f) >= 0;
    return f && !fclose(f) && written;
}

/* The room of a made-up cgroup, /app/job, in a folder of this test's own. */
static bool cgroup_tree(void)
{
#define CGROUP "live-limits-cgroup"
#define JOB CGROUP "/app/job/"
    static const char member[] = "0::/app/job\n";
    (void)litryn_platform_make_directory(CGROUP);
    (void)litryn_platform_make_directory(CGROUP "/app");
    (void)litryn_platform_make_directory(CGROUP "/app/job");
    uint64_t room = 0;
    CHECK(put(CGROUP "/app/memory.max", "max\n") && put(CGROUP "/app/memory.current", "980\n") &&
          put(CGROUP "/app/memory.stat", NULL) && put(JOB "memory.max", "1000\n") &&
          put(JOB "memory.current", "950\n"));
    /* Mostly file data: the inactive part counts as room, less what is not yet written. The
     * active part and shared memory do not. */
    CHECK(put(JOB "memory.stat", "anon 100\nfile 850\nshmem 100\nfile_dirty 40\nfile_writeback 20\n"
                                 "inactive_anon 50\ninactive_file 600\nactive_file 150\n") &&
          litryn_platform_cgroup_least_room(CGROUP, member, &room) && room == 590);
    /* Nothing known to be droppable leaves memory.max less memory.current: no memory.stat, one
     * without a count, a count that is no number or past 64 bits, the last line cut short, and more
     * unwritten than inactive. */
    static const char *const unknown[] = {
        NULL,
        "",
        "inactive_file 600\nfile_dirty 0\n",
        "xinactive_file 600\nfile_dirty 0\nfile_writeback 0\n",
        "inactive_file x\nfile_dirty 0\nfile_writeback 0\n",
        "inactive_file 99999999999999999999\nfile_dirty 0\nfile_writeback 0\n",
        "file_dirty 0\nfile_writeback 0\ninactive_file 60",
        "inactive_file 600\nfile_dirty 500\nfile_writeback 101\n",
    };
    for (size_t i = 0; i < sizeof(unknown) / sizeof(*unknown); ++i)
    {
        CHECK(put(JOB "memory.stat", unknown[i]) &&
              litryn_platform_cgroup_least_room(CGROUP, member, &room) && room == 50);
    }
    /* Counts read a moment apart can disagree: never more than memory.max. */
    CHECK(put(JOB "memory.stat", "file_dirty 0\nfile_writeback 0\ninactive_file 5000\n") &&
          litryn_platform_cgroup_least_room(CGROUP, member, &room) && room == 1000);
    /* An ancestor with less room binds, its own file data counted. */
    CHECK(put(CGROUP "/app/memory.max", "1000\n") &&
          put(CGROUP "/app/memory.stat", "file_dirty 0\nfile_writeback 0\ninactive_file 300\n") &&
          litryn_platform_cgroup_least_room(CGROUP, member, &room) && room == 320);
    /* No limit anywhere, a cgroup v1 membership, and a cgroup this mount has not, know nothing. */
    CHECK(!litryn_platform_cgroup_least_room(CGROUP, "5:memory:/app/job\n", &room));
    CHECK(!litryn_platform_cgroup_least_room(CGROUP, "0::/other\n", &room));
    CHECK(put(CGROUP "/app/memory.max", "max\n") && put(JOB "memory.max", "max\n") &&
          !litryn_platform_cgroup_least_room(CGROUP, member, &room) && room == 320);
    static const char *const made[] = {JOB "memory.max",
                                       JOB "memory.current",
                                       JOB "memory.stat",
                                       CGROUP "/app/memory.max",
                                       CGROUP "/app/memory.current",
                                       CGROUP "/app/memory.stat",
                                       CGROUP "/app/job",
                                       CGROUP "/app",
                                       CGROUP};
    for (size_t i = 0; i < sizeof(made) / sizeof(*made); ++i)
    {
        CHECK(!remove(made[i]));
    }
    return true;
#undef JOB
#undef CGROUP
}
#endif

/* The hosts' memory quota (DEVELOPMENT "No artificial limits"): what the platform reports
 * available, less a headroom; no fixed number. */
static bool host_memory_quota(void)
{
    static const char meminfo[] = "MemTotal:       15728640 kB\nMemFree:          1000 kB\n"
                                  "MemAvailable:    6291456 kB\nBuffers:            0 kB\n";
    uint64_t bytes = 0;
    CHECK(litryn_platform_meminfo_available(meminfo, sizeof(meminfo) - 1, &bytes) &&
          bytes == UINT64_C(6291456) * 1024);
    CHECK(!litryn_platform_meminfo_available("MemTotal: 1 kB\n", 15, &bytes));
    CHECK(!litryn_platform_meminfo_available("MemAvailable: x kB\n", 19, &bytes));
    CHECK(!litryn_platform_meminfo_available("MemAvailable: 12", 16, &bytes));
    /* A cgroup's room: memory.max less memory.current; "max" is no limit. */
    CHECK(litryn_platform_cgroup_room("2147483648\n", 11, "1073741824\n", 11, 0, &bytes) &&
          bytes == UINT64_C(1073741824));
    CHECK(litryn_platform_cgroup_room("100\n", 4, "200\n", 4, 0, &bytes) && bytes == 0);
    CHECK(!litryn_platform_cgroup_room("max\n", 4, "200\n", 4, 50, &bytes));
    CHECK(!litryn_platform_cgroup_room("", 0, "200\n", 4, 50, &bytes));
    /* What it can drop is room too, up to the whole of memory.max. */
    CHECK(litryn_platform_cgroup_room("100\n", 4, "90\n", 3, 60, &bytes) && bytes == 70);
    CHECK(litryn_platform_cgroup_room("100\n", 4, "120\n", 4, 60, &bytes) && bytes == 40);
    CHECK(litryn_platform_cgroup_room("100\n", 4, "90\n", 3, 900, &bytes) && bytes == 100);
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
    CHECK(cgroup_tree());
#endif
    /* An eighth of headroom, at least 64 MiB, never more than half. */
    const uint64_t mib = UINT64_C(1) << 20;
    if (SIZE_MAX > UINT32_MAX)
    {
        CHECK(litryn_native_memory_headroom(2048 * mib) == (size_t)(2048 * mib - 256 * mib));
    }
    CHECK(litryn_native_memory_headroom(256 * mib) == (size_t)(192 * mib));
    CHECK(litryn_native_memory_headroom(100 * mib) == (size_t)(50 * mib));
    CHECK(litryn_native_memory_headroom(0) == 0);
    /* --memory and LITRYN_MEMORY. */
    size_t size = 0;
    CHECK(litryn_native_memory_size("4096", &size) && size == 4096);
    CHECK(litryn_native_memory_size("64M", &size) && size == (size_t)(64 * mib));
    CHECK(litryn_native_memory_size("3K", &size) && size == 3072);
    CHECK(litryn_native_memory_size("1G", &size) && size == (size_t)(1024 * mib));
    CHECK(!litryn_native_memory_size("", &size) && !litryn_native_memory_size("0", &size) &&
          !litryn_native_memory_size("2GB", &size) && !litryn_native_memory_size("M", &size) &&
          !litryn_native_memory_size("-1", &size) && !litryn_native_memory_size("1.5G", &size) &&
          !litryn_native_memory_size("99999999999999999999", &size) &&
          !litryn_native_memory_size("20000000T", &size));
    /* This machine's: some memory, never zero. */
    CHECK(litryn_native_memory_quota() > 0);
    return true;
}

int main(void)
{
    test_allocator_state fonts = {0};
    if (!session_fonts(&fonts))
        return 1;
    int result = counter_boundaries() && host_memory_quota() ? 0 : 1;
#if LITRYN_NATIVE_RASTER
    result = result || !memory_refusal_is_3217();
#endif
    litryn_font_opentype_destroy(session_native.fonts);
    return result || fonts.live_count || fonts.metadata_error;
}
