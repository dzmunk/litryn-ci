#include "document_fixture.h"
#include "document_preview.h"
#include "evaluated_html.h"
#include "snapshot_units.h"
#include <stdio.h>

static bool holds(const litryn_vector *bytes, const char *text)
{
    const size_t length = strlen(text);
    bool found = false;
    for (size_t i = 0; !found && i + length <= bytes->length; ++i)
    {
        found = !memcmp((const unsigned char *)bytes->data + i, text, length);
    }
    return found;
}

static bool html_publication(void)
{
    fixture f;
    CHECK(create(&f,
                 "\\lua{function shown() return '</script><img src=x>' end}\n"
                 "\\command(x, takes: inline){ return doc.text(shown()) }\n"
                 "\n"
                 "\\x{given}",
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
    test_allocator_state state = {0};
    litryn_vector output;
    const unsigned char zeros[256] = {0};
    litryn_native_html_parts parts = {
        .packet = zeros, .packet_length = sizeof(zeros), .resource_namespace = 1};
    /* The document's setup is told once, and none where it has none. */
    CHECK(litryn_evaluated_native_html(test_allocator_make(&state), preview.view, source,
                                       source_length, &parts, 1000000, &output) == LITRYN_OK &&
          holds(&output, ",\"setup\":null,") && !holds(&output, "\"library\""));
    litryn_vector_destroy(&output);
    CHECK(litryn_evaluated_setup(NULL, f.authored, &parts.setup) == LITRYN_OK &&
          parts.setup.start == 0 && parts.setup.length == 56);
    litryn_document_destroy(document.result);
    destroy(&f);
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
    CHECK(holds(&output, expected_packet) && holds(&output, ",\"setup\":[\"0\",\"56\"],"));
    /* A Content field keeps its supplying range and caller across lowerings. */
    CHECK(holds(&output,
                "\"value\":{\"ordinal\":0,\"identity\":\"1\",\"version\":\"0\"},\"origin\":[") &&
          !holds(&output, "\"handle\":"));
    const size_t retained = state.live_count;
    /* A complete output must have the bytes of every page, even where a section could
     * have referred to a unit by its length alone. Adjacent entries share one unit. */
    const litryn_allocator allocator = test_allocator_make(&state);
    static const unsigned char page[] = "<svg id='page'/>";
    const size_t length = sizeof(page) - 1;
    for (unsigned present = 0; present < 2; ++present)
    {
        litryn_section_unit *unit = NULL;
        CHECK(litryn_section_unit_create(allocator, present ? page : NULL, length, &unit) ==
              LITRYN_OK);
        const litryn_section_entry entries[] = {{.unit = unit, .length = 4},
                                                {.unit = unit, .offset = 4, .length = length - 4}};
        litryn_section_segment *segment = NULL;
        CHECK(litryn_section_segment_create(allocator, entries, 2, NULL, 0, &segment) == LITRYN_OK);
        litryn_section_unit_drop(unit);
        const litryn_section_list pages = {&segment, 1, length};
        litryn_native_html_parts with_pages = parts;
        with_pages.body = &pages;
        litryn_vector trial = output;
        const litryn_result result = litryn_evaluated_native_html(
            allocator, preview.view, source, source_length, &with_pages, 1000000, &trial);
        litryn_section_segment_drop(segment);
        if (present)
        {
            CHECK(result == LITRYN_OK && holds(&trial, (const char *)page));
            litryn_vector_destroy(&trial);
        }
        else
        {
            CHECK(result == LITRYN_ERROR_INVALID_ARGUMENT && trial.data == output.data &&
                  trial.length == output.length);
        }
        CHECK(state.live_count == retained && !state.metadata_error);
    }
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

enum
{
    ROWS = 410
};

typedef struct target_rows
{
    litryn_allocator allocator;
    size_t made;
    size_t value[ROWS];
} target_rows;

static litryn_result write_row(void *user, size_t i, litryn_section_unit **out)
{
    target_rows *rows = user;
    char bytes[64];
    CHECK(i < ROWS);
    const int n = snprintf(bytes, sizeof(bytes), "[%zu,1,[-2,1,-1]],", rows->value[i]);
    CHECK(n > 0 && (size_t)n < sizeof(bytes));
    ++rows->made;
    return litryn_section_unit_create(rows->allocator, (const unsigned char *)bytes, (size_t)n,
                                      out);
}

/* One unit per capture row. Insert and delete at different places in a
 * block, keep a block between changes, then replace five more rows. Compare
 * every entry of the result with a fresh write. */
static bool target_units(void)
{
    test_allocator_state a = {0};
    const litryn_allocator allocator = test_allocator_make(&a);
    litryn_driver_build build;
    CHECK(litryn_driver_build_init(&build, allocator, 0, NULL) == LITRYN_OK);
    target_rows rows = {.allocator = allocator};
    const size_t count[LITRYN_DRIVER_SPACES] = {1};
    for (size_t i = 0; i < ROWS; ++i)
    {
        rows.value[i] = i;
        CHECK(litryn_driver_build_chunk(&build, i + 1, count, NULL) == LITRYN_OK);
    }
    litryn_rows sequence = {0};
    CHECK(litryn_driver_build_commit(&build, &sequence.sequence) == LITRYN_OK);
    litryn_driver_build_destroy(&build);
    litryn_snapshot_written *last = NULL;
    CHECK(litryn_snapshot_write_rows(allocator, &sequence, NULL, NULL, write_row, &rows, SIZE_MAX,
                                     NULL, &last) == LITRYN_OK &&
          rows.made == ROWS && last->list.count > 2);
    litryn_edit_range changed[] = {{10, 11, 2}, {40, 41, 0}, {300, 305, 5}};
    const litryn_vector edits = {.data = changed, .length = 3, .element_size = sizeof(changed[0])};
    for (size_t i = 10; i < 41; ++i)
    {
        rows.value[i] = i < 12 ? 0 : i - 1;
    }
    for (size_t i = 300; i < 305; ++i)
    {
        rows.value[i] += ROWS;
    }
    litryn_snapshot_written *fresh = NULL;
    rows.made = 0;
    CHECK(litryn_snapshot_write_rows(allocator, &sequence, NULL, NULL, write_row, &rows, SIZE_MAX,
                                     NULL, &fresh) == LITRYN_OK &&
          rows.made == ROWS && fresh->list.count == last->list.count);
    litryn_snapshot_written *next = NULL;
    litryn_stage_count work = {0};
    const size_t before = a.attempts;
    rows.made = 0;
    CHECK(litryn_snapshot_write_rows(allocator, &sequence, last, &edits, write_row, &rows,
                                     fresh->list.length, &work, &next) == LITRYN_OK &&
          rows.made == 7 && next->list.length == fresh->list.length &&
          next->list.count == fresh->list.count && work.encoded == work.copied + rows.made);
    const size_t attempts = a.attempts - before;
    bool shared = false;
    for (size_t i = 0; i < next->list.count; ++i)
    {
        CHECK(litryn_section_segment_same(next->list.segments[i], fresh->list.segments[i]));
        shared |= next->list.segments[i] == last->list.segments[i];
    }
    CHECK(shared);
    CHECK(next->list.segments[0]->entries[12].unit == last->list.segments[0]->entries[11].unit);
    litryn_snapshot_written_drop(next);
    next = NULL;
    const size_t held = a.live_bytes;
    for (size_t i = 1; i <= attempts; ++i)
    {
        a.fail_on_attempt = a.attempts + i;
        CHECK(litryn_snapshot_write_rows(allocator, &sequence, last, &edits, write_row, &rows,
                                         SIZE_MAX, NULL, &next) == LITRYN_ERROR_OUT_OF_MEMORY &&
              !next && a.live_bytes == held && !a.metadata_error);
    }
    a.fail_on_attempt = 0;
    CHECK(litryn_snapshot_write_rows(allocator, &sequence, last, &edits, write_row, &rows,
                                     fresh->list.length - 1, NULL, &next) == LITRYN_ERROR_LIMIT &&
          !next && a.live_bytes == held);
    const litryn_vector unchanged = {.element_size = sizeof(litryn_edit_range)};
    rows.made = 0;
    CHECK(litryn_snapshot_write_rows(allocator, &sequence, last, &unchanged, write_row, &rows,
                                     SIZE_MAX, NULL, &next) == LITRYN_OK &&
          !rows.made);
    for (size_t i = 0; i < next->list.count; ++i)
    {
        CHECK(next->list.segments[i] == last->list.segments[i]);
    }
    litryn_snapshot_written_drop(last);
    litryn_snapshot_written_drop(next);
    litryn_snapshot_written_drop(fresh);
    litryn_driver_sequence_drop(sequence.sequence);
    CHECK(!a.live_count && !a.metadata_error);
    return true;
}

int main(void)
{
    return target_units() && html_publication() ? 0 : 1;
}
