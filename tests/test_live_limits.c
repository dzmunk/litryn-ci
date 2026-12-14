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
    CHECK(litryn_platform_cgroup_room("2147483648\n", 11, "1073741824\n", 11, &bytes) &&
          bytes == UINT64_C(1073741824));
    CHECK(litryn_platform_cgroup_room("100\n", 4, "200\n", 4, &bytes) && bytes == 0);
    CHECK(!litryn_platform_cgroup_room("max\n", 4, "200\n", 4, &bytes));
    CHECK(!litryn_platform_cgroup_room("", 0, "200\n", 4, &bytes));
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
