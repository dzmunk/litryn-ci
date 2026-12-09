/* Controlled private counter-endpoint witness. Include the owning implementation
 * so impossible-to-reach uint64 endpoints can be set without a production setter
 * or billions of source edits. All checked operations below are production APIs. */
#include "../cli/live_session.c"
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
    s->state.source_compared = SIZE_MAX;
    litryn_live_update update = {.revision = 123};
    CHECK(litryn_live_import(s, UINT64_MAX, 1, source, length, &update) == LITRYN_ERROR_LIMIT &&
          update.revision == 123);
    s->state.source_compared = 0;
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
    puts("PASS live counter endpoints: epoch, attempts/publications, source work and frontend "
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

int main(void)
{
    test_allocator_state fonts = {0};
    if (!session_fonts(&fonts))
        return 1;
    int result = counter_boundaries() ? 0 : 1;
#if LITRYN_NATIVE_RASTER
    result = result || !memory_refusal_is_3217();
#endif
    litryn_font_opentype_destroy(session_native.fonts);
    return result || fonts.live_count || fonts.metadata_error;
}
