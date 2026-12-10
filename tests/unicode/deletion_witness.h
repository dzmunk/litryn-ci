/* Included only by the optional dependency-evaluation build of test_editing.c.
 * Small, materialized TEST ORACLES, not the proposed production streaming helper. */
#include "utf8proc.h"

typedef struct unicode_map
{
    utf8proc_int32_t scalar[CAPACITY];
    size_t start[CAPACITY], end[CAPACITY], run[CAPACITY];
    bool boundary[CAPACITY + 1];
    unsigned char display[CAPACITY];
    size_t count, length, max_spans;
} unicode_map;

static bool unicode_view(const fixture *f, litryn_editor_view **view)
{
    const litryn_editor_view_request request = {f->source,
                                                f->syntax,
                                                f->authored,
                                                {SOURCE_ID},
                                                litryn_source_revision(f->source),
                                                litryn_source_length(f->source)};
    CHECK(litryn_editor_view_create(litryn_allocator_system(), &request, view) == LITRYN_OK);
    return true;
}

static bool unicode_collect(const fixture *f, const litryn_editor_view *view, unicode_map *map)
{
    *map = (unicode_map){0};
    utf8proc_int32_t state = 0, previous = 0;
    for (size_t index = 0; index < litryn_editor_view_run_count(view); ++index)
    {
        litryn_editor_view_run run;
        CHECK(litryn_editor_view_run_at(view, index, &run) == LITRYN_OK);
        const size_t base = map->length;
        size_t length;
        CHECK(litryn_editor_view_copy_run_text(
                  view, index, f->source, (litryn_source_id){SOURCE_ID},
                  litryn_source_revision(f->source), litryn_source_length(f->source),
                  map->display + base, sizeof(map->display) - base, &length, NULL) == LITRYN_OK);
        litryn_editor_caret_query_disposition disposition;
        litryn_editor_caret_reason reason;
        litryn_editor_caret_candidate candidate;
        litryn_editor_caret_query_measurement measurement;
        CHECK(litryn_editor_caret_query_display(
                  view, index, f->source, (litryn_source_id){SOURCE_ID},
                  litryn_source_revision(f->source), litryn_source_length(f->source), 0,
                  &disposition, &reason, &candidate, &measurement) == LITRYN_OK &&
              disposition == LITRYN_EDITOR_CARET_QUERY_FOUND);
        if (measurement.source_spans_visited > map->max_spans)
        {
            map->max_spans = measurement.source_spans_visited;
        }
        size_t at = 0;
        while (at < length)
        {
            const size_t left = length - at;
            utf8proc_int32_t scalar;
            const utf8proc_ssize_t width = utf8proc_iterate(
                map->display + base + at, (utf8proc_ssize_t)(left < 4 ? left : 4), &scalar);
            CHECK(width > 0 && map->count < CAPACITY);
            const size_t n = map->count;
            map->scalar[n] = scalar;
            map->boundary[n] = n == 0 || utf8proc_grapheme_break_stateful(previous, scalar, &state);
            const bool literal = run.fragment.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES;
            CHECK(literal || (at == 0 && (size_t)width == length));
            map->start[n] = run.fragment.origin.start + (literal ? run.suppressed_prefix + at : 0);
            map->end[n] = literal ? map->start[n] + (size_t)width
                                  : run.fragment.origin.start + run.fragment.origin.length;
            if (at + (size_t)width == length)
                map->end[n] += run.ordinary_extension;
            map->run[n] = index;
            CHECK(n == 0 || map->start[n] == map->end[n - 1]);
            ++map->count;
            at += (size_t)width;
            previous = scalar;
        }
        map->length += length;
    }
    map->boundary[map->count] = true;
    return true;
}

static bool unicode_fragmented(fixture *f, bytes input, size_t split)
{
    if (split == 0)
    {
        return build_fixture(f, input.data, input.length);
    }
    *f = (fixture){0};
    const litryn_allocator allocator = litryn_allocator_system();
    CHECK(litryn_source_create(allocator, input.data, split, &f->source) == LITRYN_OK);
    const litryn_source_edit append = {split, 0, input.data + split, input.length - split};
    CHECK(litryn_source_apply(f->source, 1, &append, 1) == LITRYN_OK);
    CHECK(litryn_token_stream_create(allocator, &f->tokens) == LITRYN_OK &&
          litryn_syntax_tree_create(allocator, &f->syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(f->tokens, f->source, 2) == LITRYN_OK &&
          litryn_syntax_tree_parse(f->syntax, f->source, f->tokens, 2) == LITRYN_OK);
    CHECK(litryn_authored_update_initialize(allocator, f->source, f->syntax,
                                            (litryn_source_id){SOURCE_ID}, &f->authored,
                                            &f->sidecar, NULL) == LITRYN_OK);
    return true;
}

/* Test the proposed seam decision BEFORE applying the generic source plan. */
static bool unicode_surviving_seam(const unicode_map *before, size_t a, size_t b)
{
    utf8proc_int32_t previous = 0, state = 0;
    bool first = true, seam = a == 0 || b == before->count;
    for (size_t n = 0; n < before->count; ++n)
    {
        if (n >= a && n < b)
        {
            continue;
        }
        const bool boundary =
            first || utf8proc_grapheme_break_stateful(previous, before->scalar[n], &state);
        if (n == b)
        {
            seam = boundary;
        }
        first = false;
        previous = before->scalar[n];
    }
    return seam;
}

static bool unicode_witnesses(void)
{
    const struct
    {
        const char *name;
        bytes before, after, display_before, display_after;
        size_t start, length;
        bool rejected, seam_boundary;
    } cases[] = {
        /* Unicode 18 GraphemeBreakTest line 871: GB9c, one EGC (two in Unicode 17). */
        {"balinese_conjunct", B("ᬅ᭄ᬳᬃR"), B("R"), B("ᬅ᭄ᬳᬃR"), B("R"), 0, 12, false, true},
        /* Unicode 18 GraphemeBreakTest line 875: GB9c, one EGC (two in Unicode 17). */
        {"bengali_conjunct", B("ᳵকR"), B("R"), B("ᳵকR"), B("R"), 0, 6, false, true},
        /* Unicode 18 GraphemeBreakTest line 879: GB9c, one EGC (two in Unicode 17). */
        {"zanabazar_conjunct", B("𑨺𑨋R"), B("R"), B("𑨺𑨋R"), B("R"), 0, 8, false, true},
        {"horizontal_run", B("L      R"), B("LR"), B("L R"), B("LR"), 1, 6, false, true},
        {"danish", B("\x4c\xc3\xa6\x52"), B("\x4c\x52"), B("\x4c\xc3\xa6\x52"), B("\x4c\x52"), 1, 2,
         false, true},
        {"accent", B("\x4c\xc3\xa9\x52"), B("\x4c\x52"), B("\x4c\xc3\xa9\x52"), B("\x4c\x52"), 1, 2,
         false, true},
        {"decomposed", B("\x4c\x61\xcc\x8a\x52"), B("\x4c\x52"), B("\x4c\x61\xcc\x8a\x52"),
         B("\x4c\x52"), 1, 3, false, true},
        {"greek", B("\x4c\xce\xb1\xcc\x81\x52"), B("\x4c\x52"), B("\x4c\xce\xb1\xcc\x81\x52"),
         B("\x4c\x52"), 1, 4, false, true},
        {"cyrillic", B("\x4c\xd0\xb8\xcc\x86\x52"), B("\x4c\x52"), B("\x4c\xd0\xb8\xcc\x86\x52"),
         B("\x4c\x52"), 1, 4, false, true},
        {"arabic", B("\x4c\xd9\x86\xd9\x91\xd9\x8e\x52"), B("\x4c\x52"),
         B("\x4c\xd9\x86\xd9\x91\xd9\x8e\x52"), B("\x4c\x52"), 1, 6, false, true},
        {"hebrew", B("\x4c\xd7\xa9\xd6\xb8\x52"), B("\x4c\x52"), B("\x4c\xd7\xa9\xd6\xb8\x52"),
         B("\x4c\x52"), 1, 4, false, true},
        {"indic", B("\x4c\xe0\xa4\x95\xe0\xa5\x8d\xe0\xa4\xb7\x52"), B("\x4c\x52"),
         B("\x4c\xe0\xa4\x95\xe0\xa5\x8d\xe0\xa4\xb7\x52"), B("\x4c\x52"), 1, 9, false, true},
        {"indic_spacing", B("\x4c\xe0\xa4\x95\xe0\xa4\xbe\x52"), B("\x4c\x52"),
         B("\x4c\xe0\xa4\x95\xe0\xa4\xbe\x52"), B("\x4c\x52"), 1, 6, false, true},
        {"hangul", B("\x4c\xea\xb0\x81\x52"), B("\x4c\x52"), B("\x4c\xea\xb0\x81\x52"),
         B("\x4c\x52"), 1, 3, false, true},
        {"jamo", B("\x4c\xe1\x84\x80\xe1\x85\xa1\xe1\x86\xa8\x52"), B("\x4c\x52"),
         B("\x4c\xe1\x84\x80\xe1\x85\xa1\xe1\x86\xa8\x52"), B("\x4c\x52"), 1, 9, false, true},
        {"cjk", B("\x4c\xe4\xb8\xad\x52"), B("\x4c\x52"), B("\x4c\xe4\xb8\xad\x52"), B("\x4c\x52"),
         1, 3, false, true},
        {"thai", B("\x4c\xe0\xb8\x81\xe0\xb9\x89\x52"), B("\x4c\x52"),
         B("\x4c\xe0\xb8\x81\xe0\xb9\x89\x52"), B("\x4c\x52"), 1, 6, false, true},
        {"emoji_modifier", B("\x4c\xf0\x9f\x91\x8d\xf0\x9f\x8f\xbd\x52"), B("\x4c\x52"),
         B("\x4c\xf0\x9f\x91\x8d\xf0\x9f\x8f\xbd\x52"), B("\x4c\x52"), 1, 8, false, true},
        {"variation", B("\x4c\xe2\x9d\xa4\xef\xb8\x8f\x52"), B("\x4c\x52"),
         B("\x4c\xe2\x9d\xa4\xef\xb8\x8f\x52"), B("\x4c\x52"), 1, 6, false, true},
        {"zwj", B("\x4c\xf0\x9f\x91\xa9\xe2\x80\x8d\xf0\x9f\x92\xbb\x52"), B("\x4c\x52"),
         B("\x4c\xf0\x9f\x91\xa9\xe2\x80\x8d\xf0\x9f\x92\xbb\x52"), B("\x4c\x52"), 1, 11, false,
         true},
        {"ri_pair", B("\x4c\xf0\x9f\x87\xa6\xf0\x9f\x87\xa7\x52"), B("\x4c\x52"),
         B("\x4c\xf0\x9f\x87\xa6\xf0\x9f\x87\xa7\x52"), B("\x4c\x52"), 1, 8, false, true},
        {"isolated_mark", B("\xcc\x81\x52"), B("\x52"), B("\xcc\x81\x52"), B("\x52"), 0, 2, false,
         true},
        {"nbsp", B("\x4c\xc2\xa0\x52"), B("\x4c\x52"), B("\x4c\xc2\xa0\x52"), B("\x4c\x52"), 1, 2,
         false, true},
        {"ideographic_space", B("\x4c\xe3\x80\x80\x52"), B("\x4c\x52"), B("\x4c\xe3\x80\x80\x52"),
         B("\x4c\x52"), 1, 3, false, true},
        {"joiner", B("\xe2\x80\x8d\x52"), B("\x52"), B("\xe2\x80\x8d\x52"), B("\x52"), 0, 3, false,
         true},
        {"control", B("\x4c\x01\x52"), B("\x4c\x52"), B("\x4c\x01\x52"), B("\x4c\x52"), 1, 1, false,
         true},
        {"nul", B("\x4c\x00\x52"), B("\x4c\x52"), B("\x4c\x00\x52"), B("\x4c\x52"), 1, 1, false,
         true},
        {"tab", B("\x4c\x09\x52"), B("\x4c\x52"), B("\x4c\x20\x52"), B("\x4c\x52"), 1, 1, false,
         true},
        {"separator", B("\x4c\xe2\x80\xa8\x52"), B("\x4c\x52"), B("\x4c\xe2\x80\xa8\x52"),
         B("\x4c\x52"), 1, 3, false, true},
        {"private_use", B("\x4c\xee\x80\x80\x52"), B("\x4c\x52"), B("\x4c\xee\x80\x80\x52"),
         B("\x4c\x52"), 1, 3, false, true},
        {"unassigned", B("\x4c\xcd\xb8\x52"), B("\x4c\x52"), B("\x4c\xcd\xb8\x52"), B("\x4c\x52"),
         1, 2, false, true},
        {"danish_all", B("\xc3\xa6\xc3\xb8\xc3\xa5\xc3\x86\xc3\x98\xc3\x85"),
         B("\xc3\xa6\xc3\xb8\xc3\x86\xc3\x98\xc3\x85"),
         B("\xc3\xa6\xc3\xb8\xc3\xa5\xc3\x86\xc3\x98\xc3\x85"),
         B("\xc3\xa6\xc3\xb8\xc3\x86\xc3\x98\xc3\x85"), 4, 2, false, true},
        {"ascii_in_unicode", B("\xc3\xa6\x78\xc3\xb8"), B("\xc3\xa6\xc3\xb8"),
         B("\xc3\xa6\x78\xc3\xb8"), B("\xc3\xa6\xc3\xb8"), 2, 1, false, true},
        {"normalization", B("\xc3\xa5\x78\x61\xcc\x8a"), B("\xc3\xa5\x61\xcc\x8a"),
         B("\xc3\xa5\x78\x61\xcc\x8a"), B("\xc3\xa5\x61\xcc\x8a"), 2, 1, false, true},
        {"mixed", B("\xe4\xb8\xad\xe6\x96\x87\xce\xb1\x78\xd9\x86\xd7\xa9"),
         B("\xe4\xb8\xad\xe6\x96\x87\xce\xb1\xd9\x86\xd7\xa9"),
         B("\xe4\xb8\xad\xe6\x96\x87\xce\xb1\x78\xd9\x86\xd7\xa9"),
         B("\xe4\xb8\xad\xe6\x96\x87\xce\xb1\xd9\x86\xd7\xa9"), 8, 1, false, true},
        {"escape_mark", B("\x4c\x5c\x21\xcc\x81\x52"), B("\x4c\x52"), B("\x4c\x21\xcc\x81\x52"),
         B("\x4c\x52"), 1, 4, false, true},
        {"soft_mark", B("\x4c\x0d\x0a\xcc\x81\x52"), B("\x4c\x52"), B("\x4c\x20\xcc\x81\x52"),
         B("\x4c\x52"), 1, 4, false, true},
        {"ordinary_final", B("\x61\xcc\x8a"), B("\x61\xcc\x8a"), B("\x61\xcc\x8a"),
         B("\x61\xcc\x8a"), 0, 3, true, true},
        {"ri_merge", B("\xf0\x9f\x87\xa6\x20\xf0\x9f\x87\xa7"),
         B("\xf0\x9f\x87\xa6\xf0\x9f\x87\xa7"), B("\xf0\x9f\x87\xa6\x20\xf0\x9f\x87\xa7"),
         B("\xf0\x9f\x87\xa6\xf0\x9f\x87\xa7"), 4, 1, false, false},
        {"survive_nbsp", B("\x78\xc2\xa0"), B("\xc2\xa0"), B("\x78\xc2\xa0"), B("\xc2\xa0"), 0, 1,
         false, true},
        {"survive_ideographic", B("\x78\xe3\x80\x80"), B("\xe3\x80\x80"), B("\x78\xe3\x80\x80"),
         B("\xe3\x80\x80"), 0, 1, false, true},
        {"survive_mark", B("\xcc\x81\x78"), B("\xcc\x81"), B("\xcc\x81\x78"), B("\xcc\x81"), 2, 1,
         false, true},
        {"survive_joiner", B("\x20\xe2\x80\x8d\x78"), B("\x20\xe2\x80\x8d"), B("\xe2\x80\x8d\x78"),
         B("\xe2\x80\x8d"), 4, 1, false, true},
    };

    size_t applications = 0, interiors = 0, scalar_piece_splits = 0;
    for (size_t i = 0; i < COUNT(cases); ++i)
    {
        for (size_t split = 0; split < cases[i].before.length; ++split)
        {
            fixture f;
            CHECK(unicode_fragmented(&f, cases[i].before, split));
            litryn_editor_view *view = NULL;
            CHECK(unicode_view(&f, &view));
            unicode_map before;
            CHECK(unicode_collect(&f, view, &before));
            CHECK(before.length == cases[i].display_before.length &&
                  memcmp(before.display, cases[i].display_before.data, before.length) == 0);
            size_t a = SIZE_MAX, b = SIZE_MAX;
            for (size_t n = 0; n < before.count; ++n)
            {
                if (before.scalar[n] >= 0x80 && split > before.start[n] && split < before.end[n])
                {
                    CHECK(before.max_spans >= 2);
                    ++scalar_piece_splits;
                }
                if (before.start[n] == cases[i].start)
                {
                    a = n;
                }
                if (before.end[n] == cases[i].start + cases[i].length)
                {
                    b = n + 1;
                }
            }
            CHECK(a != SIZE_MAX && b != SIZE_MAX && before.boundary[a] && before.boundary[b]);
            for (size_t n = a + 1; n < b; ++n)
            {
                CHECK(!before.boundary[n]); /* Hand-selected range is ONE complete cluster. */
                litryn_editor_caret_query_disposition disposition;
                litryn_editor_caret_reason reason;
                litryn_editor_caret_candidate candidate;
                const litryn_authored_edit_caret inside = {{SOURCE_ID},
                                                           litryn_source_revision(f.source),
                                                           before.end[n - 1],
                                                           LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS};
                CHECK(litryn_editor_caret_query_source(
                          view, before.run[n - 1], f.source, (litryn_source_id){SOURCE_ID},
                          litryn_source_revision(f.source), litryn_source_length(f.source), inside,
                          &disposition, &reason, &candidate, NULL) == LITRYN_OK &&
                      disposition == LITRYN_EDITOR_CARET_QUERY_FOUND);
                ++interiors; /* Scalar-valid but proposed deletion must reject this caret. */
            }
            const bool approved_seam = unicode_surviving_seam(&before, a, b);
            CHECK(approved_seam == cases[i].seam_boundary);
            CHECK(oracle_equal(&f, cases[i].before.data, cases[i].before.length));
            litryn_editor_view_destroy(view);
            litryn_authored_handle text;
            CHECK(find_text_at(&f, cases[i].start, &text));
            litryn_authored_text_edit_plan *plan = NULL;
            litryn_authored_edit_disposition disposition;
            litryn_authored_edit_capability capability;
            {
                const litryn_authored_text_edit_request request = planner_request(
                    &f, LITRYN_AUTHORED_EDIT_TEXT, text, cases[i].start, cases[i].length,
                    LITRYN_AUTHORED_EDIT_BEFORE_NEXT, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, NULL, 0);
                CHECK(litryn_authored_text_edit_plan_create(litryn_allocator_system(), &request,
                                                            &plan, &disposition, &capability,
                                                            NULL) == LITRYN_OK);
            }
            if (cases[i].rejected)
            {
                CHECK(plan == NULL && disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED &&
                      capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_EMPTY_BLOCK);
                CHECK(oracle_equal(&f, cases[i].before.data, cases[i].before.length));
                destroy_fixture(&f);
                continue;
            }
            CHECK(disposition == LITRYN_AUTHORED_EDIT_PREPARED && plan != NULL);
            litryn_authored_edit_caret caret;
            litryn_source_edit edit;
            CHECK(litryn_authored_text_edit_plan_caret(plan, &caret) == LITRYN_OK &&
                  litryn_authored_text_edit_plan_edit_count(plan) == 1 &&
                  litryn_authored_text_edit_plan_edit(plan, 0, &edit) == LITRYN_OK);
            CHECK(caret.position == cases[i].start &&
                  caret.affinity == LITRYN_AUTHORED_EDIT_BEFORE_NEXT);
            /* Compaction AFTER planning must not change source-object plan applicability. */
            CHECK(litryn_source_compact(f.source, litryn_source_revision(f.source)) == LITRYN_OK);
            CHECK(apply_owned_plan(&f, plan, cases[i].after.data, cases[i].after.length, NULL));
            CHECK(unicode_view(&f, &view));
            CHECK(litryn_editor_view_block_count(view) == 1);
            unicode_map after;
            CHECK(unicode_collect(&f, view, &after));
            CHECK(after.length == cases[i].display_after.length &&
                  memcmp(after.display, cases[i].display_after.data, after.length) == 0);
            bool seam = after.count == 0;
            for (size_t n = 0; n < after.count; ++n)
            {
                if (after.start[n] == caret.position && after.boundary[n])
                {
                    seam = true;
                }
                if (n + 1 == after.count && after.end[n] == caret.position)
                {
                    seam = true;
                }
            }
            CHECK(seam == cases[i].seam_boundary && seam == approved_seam);
            /* Proposed staging policy: a merging seam rejects BEFORE source application.
             * This witness applies the generic planner only to observe its exact result. */
            caret.affinity =
                a == 0 ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
            litryn_editor_caret_location_disposition located;
            litryn_editor_caret_location_reason reason;
            litryn_editor_visual_target target;
            CHECK(litryn_editor_caret_locate_source(
                      litryn_allocator_system(), view, f.source, (litryn_source_id){SOURCE_ID},
                      litryn_source_revision(f.source), litryn_source_length(f.source), caret,
                      &located, &reason, &target, NULL) == LITRYN_OK &&
                  located == LITRYN_EDITOR_CARET_LOCATION_FOUND);
            if (split == 0)
            {
                printf("{\"witness\":\"%s\",\"selection\":[%zu,%zu],\"patch\":[%zu,%zu,%zu],"
                       "\"caret\":%zu,\"seam_boundary\":%s,\"blocks\":1}\n",
                       cases[i].name, cases[i].start, cases[i].length, edit.start,
                       edit.delete_length, edit.insert_length, caret.position,
                       seam ? "true" : "false");
            }
            litryn_editor_view_destroy(view);
            litryn_authored_text_edit_plan_destroy(plan);
            destroy_fixture(&f);
            ++applications;
        }
    }
    /* Whole-run invalidity overrides a plausible prefix, independent of segmentation. */
    fixture invalid;
    CHECK(build_fixture(&invalid, "a\xff", 2));
    litryn_editor_view *view = NULL;
    CHECK(unicode_view(&invalid, &view));
    litryn_editor_caret_query_disposition disposition;
    litryn_editor_caret_reason reason;
    litryn_editor_caret_candidate candidate;
    CHECK(litryn_editor_caret_query_display(view, 0, invalid.source, (litryn_source_id){SOURCE_ID},
                                            1, 2, 0, &disposition, &reason, &candidate,
                                            NULL) == LITRYN_OK &&
          disposition == LITRYN_EDITOR_CARET_QUERY_NONINTERACTIVE &&
          reason == LITRYN_EDITOR_CARET_REASON_INVALID_UTF8);
    litryn_editor_view_destroy(view);
    destroy_fixture(&invalid);
    printf("{\"test\":\"mapping\",\"fixtures\":%zu,\"applied_variants\":%zu,"
           "\"cluster_interiors\":%zu,\"scalar_piece_splits\":%zu,\"invalid_suffix\":true}\n",
           COUNT(cases), applications, interiors, scalar_piece_splits);
    return true;
}
