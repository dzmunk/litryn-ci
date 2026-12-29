#include "document_fixture.h"
#include "document_preview.h"
#include "evaluated_html.h"
#include "forward_rows.h"
#include "snapshot_chunks.h"
#include "snapshot_source.h"
#include <stdio.h>

/* A unit has its own copy of its bytes and of its comparison key, or no bytes and their length
 * alone. Refusing either allocation leaves no unit. */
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
    litryn_section_unit_drop(unit);
    CHECK(unit->bytes != bytes && !memcmp(unit->bytes, bytes, sizeof(bytes)) && unit->key[2] == 3);
    litryn_section_unit_drop(unit);
    CHECK(litryn_section_unit_create(allocator, NULL, 7, &unit) == LITRYN_OK && !unit->bytes &&
          unit->length == 7 && !unit->key_length);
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

    const litryn_text_paragraph_record record = {.paragraph_defaults =
                                                     &litryn_typography_no_paragraph};
    const litryn_text_paragraph paragraph = {.record = &record};
    test_allocator_state a = {0};
    const litryn_allocator allocator = test_allocator_make(&a);
    /* The same chunk again and again, its one supplier's context another at each unit's start. */
    const litryn_text_chunk_reach reach = {
        .start = INT64_MAX, .empty_start = INT64_MAX, .end = INT64_MIN, .mapped = true};
    litryn_text_chunk chunk = {.references = 1, .supplier_count = 1, .reaches = &reach};
    litryn_text_build chunks = {0};
    for (size_t i = 0; i <= count; ++i)
    {
        const litryn_text_supplier supplier = {.owner.domain = LITRYN_FLOW_GENERATED,
                                               .context = i == UNIT_PARAGRAPHS ? 9u
                                                          : i == count         ? 17u
                                                                               : 0u};
        const litryn_text_made one = {
            .chunk = &chunk, .suppliers = &supplier, .paragraph = i < count ? &paragraph : NULL};
        CHECK(litryn_text_build_add(&chunks, allocator, &one) == LITRYN_OK);
    }
    CHECK(litryn_text_build_finish(&chunks) == LITRYN_OK);
    const litryn_evaluated_snapshot v = {
        .paragraph_count = count,
        .records = {.chunks = chunks.made, .chunk_count = count + 1},
        .context_count = 18};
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
    litryn_text_build_destroy(&chunks);
    CHECK(chunk.references == 1 && !a.live_count && !a.metadata_error);
    return true;
}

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
    CHECK(litryn_evaluated_setup(f.authored, &parts.setup) == LITRYN_OK && parts.setup.start == 0 &&
          parts.setup.length == 56);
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

static void no_hold(void *user, const void *record)
{
    (void)user;
    (void)record;
}

/* Rows that hold `user`'s counts of targets. */
static litryn_result counted_rows(void *user, litryn_row_writer *writer, size_t first,
                                  size_t length, const void *prefix)
{
    (void)prefix;
    litryn_result r = LITRYN_OK;
    for (size_t i = first; r == LITRYN_OK && i < first + length; ++i)
    {
        const size_t *const targets = (const size_t *)user + i;
        size_t count[LITRYN_DRIVER_SPACES] = {1};
        count[LITRYN_FORWARD_ROW_TARGETS] = *targets;
        r = litryn_row_emit(writer, targets, count, 0, NULL);
    }
    return r;
}

/* A unit of the chunks' targets for each cut that has one, then the forwarded inputs' gaps. */
static bool target_ranges(void)
{
    test_allocator_state a = {0};
    const litryn_allocator allocator = test_allocator_make(&a);
    size_t targets[] = {0, 2, 0, 0, 2, 1, 0};
    const litryn_driver_records records = {.hold = no_hold, .drop = no_hold};
    const litryn_row_stage stage = {.scratch = allocator,
                                    .records = &records,
                                    .store = allocator,
                                    .count = 7,
                                    .stage.user = targets,
                                    .make = counted_rows};
    litryn_forward_targets t = {.row_targets = 5, .gaps.length = 1};
    litryn_stage_count work = {0};
    CHECK(litryn_rows_build(&stage, NULL, NULL, 0, NULL, &work, &t.rows) == LITRYN_OK);
    const outline_chunk o[8] = {
        [0] = {.limit = 2}, [2] = {.limit = 4}, [4] = {.limit = 5}, [5] = {.limit = 7}};
    const size_t ends[] = {2, 4, 5, 6};
    size_t i = 0;
    size_t paragraph = 0;
    for (size_t k = 0; k < sizeof(ends) / sizeof(*ends); ++k)
    {
        i = litryn_snapshot_target_end(&t, o, 6, i, &paragraph);
        CHECK(i == ends[k]);
    }
    CHECK(i == litryn_forward_target_count(&t));
    litryn_driver_sequence_drop(t.rows.sequence);
    CHECK(!a.live_count && !a.metadata_error);
    return true;
}

/* Only complete intervals at an old unit boundary are candidates.
 * A literal gap or a change in displacement splits a retained run. */
static bool moved_target_units(void)
{
    size_t starts[] = {0, 3, 5, 9, 12};
    litryn_forward_run spans[] = {{.first = 1, .previous = 3, .count = 6},
                                  {.first = 8, .previous = 9, .count = 2},
                                  {.first = 10, .previous = 11, .count = 3}};
    const litryn_vector runs = {.data = spans, .length = 3};
    const litryn_vector firsts = {.data = starts, .length = 5};
    litryn_snapshot_target_cursor cursor = {0};
    CHECK(litryn_snapshot_target_position(&cursor, &runs, &firsts, 0, 1) == SIZE_MAX);
    CHECK(litryn_snapshot_target_position(&cursor, &runs, &firsts, 1, 3) == 1);
    CHECK(litryn_snapshot_target_position(&cursor, &runs, &firsts, 3, 7) == 2);
    CHECK(litryn_snapshot_target_position(&cursor, &runs, &firsts, 7, 8) == SIZE_MAX);
    CHECK(litryn_snapshot_target_position(&cursor, &runs, &firsts, 8, 11) == SIZE_MAX);
    CHECK(litryn_snapshot_target_position(&cursor, &runs, &firsts, 11, 13) == 4);
    return true;
}

/* Digits identify the old unit held at each cold cut, zero for fresh bytes. */
static bool source_check(const litryn_document_change *change, litryn_u64 revision, const char *now,
                         size_t length, const char *expected)
{
    test_allocator_state a = {0};
    const litryn_allocator allocator = test_allocator_make(&a);
    const unsigned char old[] = "a\n\n\0\xff\n\nb\n\nc";
    size_t before[] = {0, 3, 7, 10, 11};
    litryn_section_unit one = {0}, two = {0}, three = {0}, four = {0};
    litryn_section_unit *units[] = {&one, &two, &three, &four};
    const litryn_snapshot_source last = {6, before, units, 4};
    litryn_vector cuts, kept;
    CHECK(litryn_vector_init(&cuts, allocator, sizeof(size_t), _Alignof(size_t)) == LITRYN_OK);
    CHECK(litryn_vector_init(&kept, allocator, sizeof(*units), _Alignof(litryn_section_unit *)) ==
          LITRYN_OK);
    const unsigned char *source = (const unsigned char *)now;
    CHECK(litryn_snapshot_source_cuts(&last, change, revision, source, length, &cuts, &kept) ==
          LITRYN_OK);
    CHECK(kept.length == strlen(expected) && cuts.length == kept.length + 1);
    const size_t *at = cuts.data;
    litryn_section_unit *const *held = kept.data;
    CHECK(!at[0] && at[kept.length] == length);
    for (size_t i = 0; i < kept.length; ++i)
    {
        CHECK(at[i + 1] == litryn_source_chunk_end(source, length, at[i]));
        const size_t k = (size_t)(expected[i] - '0');
        CHECK(held[i] == (k ? units[k - 1] : NULL));
        if (k)
        {
            CHECK(at[i + 1] - at[i] == before[k] - before[k - 1]);
            CHECK(!memcmp(source + at[i], old + before[k - 1], at[i + 1] - at[i]));
        }
    }
    litryn_vector_destroy(&kept);
    litryn_vector_destroy(&cuts);
    CHECK(!a.live_count && !a.metadata_error);
    return true;
}

static bool source_cuts(void)
{
    const char original[] = "a\n\n\0\xff\n\nb\n\nc";
    litryn_document_change edit = {.stated = true, .since = 6, .revision = 6};
    CHECK(source_check(&edit, 6, original, 11, "1234"));
    CHECK(source_check(NULL, 6, original, 11, "0000"));
    litryn_content_splice changes[] = {{.start = 0, .end = 0, .length = 3},
                                       {.start = 7, .end = 10}};
    edit.splices = changes;
    edit.splice_count = 2;
    edit.revision = 8;
    const char between[] = "x\n\na\n\n\0\xff\n\nc";
    CHECK(source_check(&edit, 8, between, 11, "0124"));
    CHECK(source_check(&edit, 9, between, 11, "0000"));
    edit.since = 5;
    CHECK(source_check(&edit, 8, between, 11, "0000"));
    edit.since = 6;
    edit.splice_count = 1;
    CHECK(source_check(&edit, 8, between, 11, "0000"));
    changes[0] = (litryn_content_splice){.start = 3, .end = 4, .length = 1};
    CHECK(source_check(&edit, 8, "a\n\nX\xff\n\nb\n\nc", 11, "1034"));
    edit.splice_count = 2;
    changes[1] = changes[0];
    CHECK(source_check(&edit, 8, original, 11, "0000"));
    edit.splice_count = 1;
    changes[0] = (litryn_content_splice){.start = 11, .end = 11, .length = 1};
    CHECK(source_check(&edit, 8, "a\n\n\0\xff\n\nb\n\ncd", 12, "1230"));
    changes[0] = (litryn_content_splice){.start = 2, .end = 3};
    CHECK(source_check(&edit, 8, "a\n\0\xff\n\nb\n\nc", 10, "034"));
    changes[0] = (litryn_content_splice){.start = 0, .end = 11};
    CHECK(source_check(&edit, 8, "", 0, ""));
    return true;
}

int main(void)
{
    return unit_key() && source_cuts() && context_cuts() && target_ranges() &&
                   moved_target_units() && html_publication()
               ? 0
               : 1;
}
