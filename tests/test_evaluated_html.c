#include "document_fixture.h"
#include "document_preview.h"
#include "evaluated_html.h"
#include "snapshot_chunks.h"
#include <stdio.h>

/* The immutable comparison key outlives a release and restore of the
 * section's bytes. Refusing either allocation leaves no unit. */
static bool unit_key(void)
{
    test_allocator_state a = {0};
    const litryn_allocator allocator = test_allocator_make(&a);
    const unsigned char bytes[] = {0, 255, 1};
    unsigned char key[] = {1, 0, 3, 7};
    litryn_section_unit *unit = NULL;
    CHECK(litryn_section_unit_create_keyed(allocator, bytes, sizeof(bytes), key, SIZE_MAX, &unit) ==
          LITRYN_ERROR_OVERFLOW);
    CHECK(litryn_section_unit_create_keyed(allocator, bytes, sizeof(bytes), NULL, 1, &unit) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    for (size_t fail = 1; fail <= 2; ++fail)
    {
        a.fail_on_attempt = a.attempts + fail;
        CHECK(litryn_section_unit_create_keyed(allocator, bytes, sizeof(bytes), key, sizeof(key),
                                               &unit) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(!unit && !a.live_count && !a.metadata_error);
    }
    a.fail_on_attempt = 0;
    CHECK(litryn_section_unit_create_keyed(allocator, bytes, sizeof(bytes), key, sizeof(key),
                                           &unit) == LITRYN_OK);
    CHECK(unit->length == sizeof(bytes) && unit->key_length == sizeof(key) &&
          !memcmp(unit->key, key, sizeof(key)));
    key[2] = 0;
    litryn_section_unit_hold(unit);
    litryn_section_unit_release(unit);
    litryn_section_unit_drop(unit);
    CHECK(!unit->bytes && unit->key[2] == 3);
    CHECK(litryn_section_unit_restore(unit, bytes, sizeof(bytes)) == LITRYN_OK);
    CHECK(!memcmp(unit->bytes, bytes, sizeof(bytes)) && unit->key[2] == 3);
    litryn_section_unit_drop(unit);
    CHECK(!a.live_count && !a.metadata_error);
    return true;
}

/* Zero-length paragraphs at the same text position still have separate
 * context bases. The final unit contains only the trailing chunk. */
static bool context_cuts(void)
{
    enum
    {
        count = UNIT_PARAGRAPHS * 2
    };

    static const litryn_text_paragraph paragraphs[count] = {0};
    static const litryn_text_chunk_place places[count + 1] = {0};
    static const litryn_evaluated_chunk_bases bases[count + 1] = {
        [UNIT_PARAGRAPHS] = {.context = 9}, [count] = {.context = 17}};
    const litryn_evaluated_snapshot v = {.paragraphs = paragraphs,
                                         .paragraph_count = count,
                                         .records = {.chunks = places, .chunk_count = count + 1},
                                         .bases = bases,
                                         .context_count = 18};
    test_allocator_state a = {0};
    const litryn_allocator allocator = test_allocator_make(&a);
    litryn_vector firsts;
    CHECK(litryn_vector_init(&firsts, allocator, sizeof(size_t), _Alignof(size_t)) == LITRYN_OK);
    CHECK(litryn_vector_reserve(&firsts, 3) == LITRYN_OK);
    const size_t expected[] = {0, 9, 17};
    const size_t attempts = a.attempts;
    CHECK(litryn_snapshot_context_starts(&v, NULL, &firsts) == LITRYN_OK &&
          a.attempts == attempts && firsts.length == 3 &&
          !memcmp(firsts.data, expected, sizeof(expected)));
    outline_chunk *outline = NULL;
    CHECK(litryn_snapshot_outline_make(allocator, &v, 0, &outline) == LITRYN_OK);
    CHECK(litryn_snapshot_context_starts(&v, outline, &firsts) == LITRYN_OK && firsts.length == 3 &&
          !memcmp(firsts.data, expected, sizeof(expected)));
    litryn_snapshot_outline_free(allocator, &v, outline);
    litryn_vector_destroy(&firsts);
    CHECK(!a.live_count && !a.metadata_error);
    return true;
}

static bool html_publication(void)
{
    fixture f;
    CHECK(create(&f,
                 "\\command(x){ return doc.text('</script><img src=x>') }\n"
                 "\n"
                 "\\x",
                 0));
    litryn_document_report document;
    CHECK(document_success(&f, &document));
    const char *expected[] = {"</script><img src=x>"};
    CHECK(document_text(document.result, expected, 1));
    CHECK(realization_text(litryn_document_realization(document.result), expected[0], NULL));
    litryn_evaluated_report preview;
    const litryn_evaluated_limits limits = {1000000, 100000, 100000, 1000, 16000000};
    CHECK(litryn_document_preview(litryn_allocator_system(), document.result, NULL, UINT64_MAX,
                                  limits, &preview) == LITRYN_OK &&
          preview.outcome == LITRYN_EVALUATED_PROJECTED);
    const size_t source_length = litryn_source_length(f.source);
    unsigned char source[256];
    CHECK(source_length < sizeof(source));
    CHECK(litryn_source_copy(f.source, litryn_source_revision(f.source), 0, source_length,
                             source) == LITRYN_OK);
    litryn_document_destroy(document.result);
    destroy(&f);
    test_allocator_state state = {0};
    litryn_vector output;
    const unsigned char zeros[256] = {0};
    const litryn_native_html_parts parts = {
        .packet = zeros, .packet_length = sizeof(zeros), .resource_namespace = 1};
    const size_t before = state.attempts;
    CHECK(litryn_evaluated_native_html(test_allocator_make(&state), preview.view, source,
                                       source_length, &parts, 1000000, &output) == LITRYN_OK);
    const size_t native_sites = state.attempts - before;
    /* The packet as base64 of its bytes: 256 zero bytes are 342 'A' and "==". */
    char zero_text[345];
    memset(zero_text, 'A', 342);
    memcpy(zero_text + 342, "==", 3);
    char expected_packet[420];
    const int written = snprintf(
        expected_packet, sizeof(expected_packet),
        "\"packetEncoding\":\"base64-v1\",\"packetLength\":256,\"packet\":\"%s\"", zero_text);
    CHECK(written > 0 && (size_t)written < sizeof(expected_packet));
    const size_t expected_length = (size_t)written;
    bool found = false;
    for (size_t i = 0; i + expected_length <= output.length; ++i)
        found |= !memcmp((const unsigned char *)output.data + i, expected_packet, expected_length);
    CHECK(found);
    const size_t retained = state.live_count;
    for (size_t i = 1; i <= native_sites; ++i)
    {
        state.fail_on_attempt = state.attempts + i;
        litryn_vector sentinel = output;
        CHECK(litryn_evaluated_native_html(test_allocator_make(&state), preview.view, source,
                                           source_length, &parts, 1000000,
                                           &sentinel) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(sentinel.data == output.data && sentinel.length == output.length &&
              state.live_count == retained && !state.metadata_error);
        state.fail_on_attempt = 0;
    }
    for (size_t cap = output.length - 1; cap <= output.length + 1; ++cap)
    {
        litryn_vector trial = output;
        const litryn_result status = litryn_evaluated_native_html(
            test_allocator_make(&state), preview.view, source, source_length, &parts, cap, &trial);
        CHECK(status == (cap < output.length ? LITRYN_ERROR_LIMIT : LITRYN_OK));
        if (cap < output.length)
            CHECK(trial.data == output.data);
        else
        {
            CHECK(trial.length == output.length && !memcmp(trial.data, output.data, output.length));
            litryn_vector_destroy(&trial);
        }
    }
    litryn_native_html_parts section_parts = parts;
    section_parts.sections = true;
    litryn_vector sections;
    const size_t section_before = state.attempts;
    CHECK(litryn_evaluated_native_html(test_allocator_make(&state), preview.view, source,
                                       source_length, &section_parts, 1000000,
                                       &sections) == LITRYN_OK);
    const size_t section_sites = state.attempts - section_before;
    CHECK(sections.length > 48 && !memcmp(sections.data, "LITRYNU3", 8));
    size_t section_lengths[5] = {0};
    for (size_t i = 0; i < 5; ++i)
    {
        for (size_t j = 0; j < 8; ++j)
        {
            section_lengths[i] =
                section_lengths[i] * 256 + ((const unsigned char *)sections.data)[8 + i * 8 + j];
        }
    }
    /* The page table, between the packet and the directory: its page count and, with pages, one
     * run of them all exact (state word 1); the directory's last unit, kind 4. */
    const size_t table_at = 48 + section_lengths[0] + section_lengths[1] + section_lengths[2];
    const size_t table = sections.length - table_at - section_lengths[4];
    CHECK(table_at + section_lengths[4] < sections.length && (table == 16 || table == 32));
    {
        const unsigned char *t = (const unsigned char *)sections.data + table_at;
        const unsigned char *last = (const unsigned char *)sections.data + sections.length - 16;
        size_t words[4] = {0};
        size_t last_length = 0;
        for (size_t j = 0; j < 8; ++j)
        {
            for (size_t w = 0; w < 4; ++w)
            {
                words[w] = words[w] * 256 + t[w * 8 + j];
            }
            last_length = last_length * 256 + last[8 + j];
        }
        CHECK((table == 16 ? !words[0] && !words[1]
                           : words[0] && words[1] == 1 && words[2] == words[0] && words[3] == 1) &&
              last[7] == 4 && last_length == table);
    }
    CHECK(section_lengths[3] == output.length);
    /* Independent complete-output substring oracle. Neither section writer nor
     * host reconstruction supplies the expected body/snapshot bytes. */
    const unsigned char *full = output.data;
    size_t body_at = SIZE_MAX;
    size_t snapshot_at = SIZE_MAX;
    const char marker[] = "<script type=\"application/json\" id=\"snapshot\">";
    for (size_t i = 0; i + sizeof(marker) - 1 <= output.length; ++i)
    {
        if (body_at == SIZE_MAX && !memcmp(full + i, "<header>", 8))
        {
            body_at = i;
        }
        if (!memcmp(full + i, marker, sizeof(marker) - 1))
        {
            snapshot_at = i + sizeof(marker) - 1;
            break;
        }
    }
    CHECK(body_at != SIZE_MAX && snapshot_at != SIZE_MAX);
    CHECK(snapshot_at - sizeof(marker) + 1 - body_at == section_lengths[0]);
    CHECK(!memcmp(full + body_at, (const unsigned char *)sections.data + 48, section_lengths[0]));
    const unsigned char *json = (const unsigned char *)sections.data + 48 + section_lengths[0];
    size_t packet_at = SIZE_MAX;
    for (size_t i = 0; i + 13 <= section_lengths[1]; ++i)
    {
        if (!memcmp(json + i, "\"packet\":null", 13))
        {
            packet_at = i + 9;
            break;
        }
    }
    CHECK(packet_at != SIZE_MAX);
    CHECK(!memcmp(full + snapshot_at, json, packet_at));
    CHECK(full[snapshot_at + packet_at] == '"' &&
          !memcmp(full + snapshot_at + packet_at + 1, zero_text, 344) &&
          full[snapshot_at + packet_at + 345] == '"');
    CHECK(!memcmp(full + snapshot_at + packet_at + 346, json + packet_at + 4,
                  section_lengths[1] - packet_at - 4));
    /* Sections carry the packet's bytes themselves. */
    CHECK(section_lengths[2] == 256 && !memcmp(json + section_lengths[1], zeros, 256));
    for (size_t i = 1; i <= section_sites; ++i)
    {
        test_allocator_state failure = {.fail_on_attempt = i};
        litryn_vector trial = output;
        CHECK(litryn_evaluated_native_html(test_allocator_make(&failure), preview.view, source,
                                           source_length, &section_parts, 1000000,
                                           &trial) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(trial.data == output.data && !failure.live_count && !failure.metadata_error);
    }
    for (size_t cap = output.length + 39; cap <= output.length + 41; ++cap)
    {
        litryn_vector trial = output;
        const litryn_result status =
            litryn_evaluated_native_html(test_allocator_make(&state), preview.view, source,
                                         source_length, &section_parts, cap, &trial);
        CHECK(status == (cap < output.length + 48 ? LITRYN_ERROR_LIMIT : LITRYN_OK));
        if (status == LITRYN_OK)
        {
            CHECK(trial.length == sections.length &&
                  !memcmp(trial.data, sections.data, sections.length));
            litryn_vector_destroy(&trial);
        }
        else
        {
            CHECK(trial.data == output.data);
        }
    }
    litryn_vector_destroy(&sections);
    /* No fixed packet ceiling (DEVELOPMENT "No artificial limits"): only the caller's own output
     * allowance refuses. */
    static unsigned char filled[1000001];
    memset(filled, 0xab, sizeof(filled));
    litryn_native_html_parts oversized = parts;
    oversized.packet = filled;
    oversized.packet_length = sizeof(filled);
    oversized.packet_ends = NULL;
    oversized.packet_end_count = 0;
    litryn_vector sentinel = output;
    CHECK(litryn_evaluated_native_html(test_allocator_make(&state), preview.view, source,
                                       source_length, &oversized, 1000000,
                                       &sentinel) == LITRYN_ERROR_LIMIT);
    CHECK(sentinel.data == output.data && state.live_count == retained);
    const size_t output_length = output.length;
    litryn_vector_destroy(&output);
    litryn_evaluated_destroy(preview.view);
    CHECK(state.live_count == 0 && !state.metadata_error);
    printf("PASS evaluated HTML: inert transport, detached serialization, %zu allocation retries, "
           "exact %zu-byte output boundary\n",
           native_sites, output_length);
    return true;
}

/* The mapping targets, paragraph targets and forwarded gaps each
 * retain their order. A unit containing no targets is skipped. */
static bool target_ranges(void)
{
    test_allocator_state a = {0};
    const litryn_allocator allocator = test_allocator_make(&a);
    const size_t bytes = sizeof(litryn_forward_spine) + 7 * sizeof(litryn_forward_held);
    litryn_forward_spine *spine = NULL;
    CHECK(litryn_allocate(allocator, bytes, _Alignof(litryn_forward_spine), (void **)&spine) ==
          LITRYN_OK);
    spine->count = 7;
    const size_t firsts[] = {0, 0, 2, 2, 2, 3, 4};
    for (size_t i = 0; i < 7; ++i)
    {
        spine->held[i].target = firsts[i];
    }
    const outline_chunk o[8] = {[0] = {.limit = 2}, [2] = {.limit = 4}, [4] = {.limit = 7}};
    litryn_forward_target extras[] = {{.kind = LITRYN_FORWARD_TARGET_BLANKLINE, .paragraph = 2},
                                      {.kind = LITRYN_FORWARD_TARGET_BLANKLINE, .paragraph = 3},
                                      {.kind = LITRYN_FORWARD_TARGET_BLANKLINE, .paragraph = 4},
                                      {.kind = LITRYN_FORWARD_TARGET_GAP}};
    const litryn_forward_targets t = {.spine = spine,
                                      .held_targets = 4,
                                      .chunked = true,
                                      .blank_targets = 3,
                                      .extras = {.data = extras, .length = 4}};
    const size_t ends[] = {2, 4, 6, 7, 8};
    size_t i = 0;
    size_t paragraph = 0;
    for (size_t k = 0; k < sizeof(ends) / sizeof(*ends); ++k)
    {
        i = litryn_snapshot_target_end(&t, o, 6, i, &paragraph);
        CHECK(i == ends[k]);
    }
    CHECK(i == litryn_forward_target_count(&t));
    litryn_deallocate(allocator, spine, bytes, _Alignof(litryn_forward_spine));
    CHECK(!a.live_count && !a.metadata_error);
    return true;
}

int main(void)
{
    return unit_key() && context_cuts() && target_ranges() && html_publication() ? 0 : 1;
}
