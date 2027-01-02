#ifndef LITRYN_NATIVE_SCENE_CHECKS_H
#define LITRYN_NATIVE_SCENE_CHECKS_H
#include "graph_problems.h"
#include "layout_checks.h"
#include "library.h"
#include "native_inspection_packet.h"
#include "native_publication.h"
#include "native_scene.h"
#include "page_paint.h"
#include "pdf_streams.h"
#include "test_inspection_read.h"
#include "test_native_highlight.h"
#include "test_native_hit_answers.h"
#include "test_pdf_samples.h"
#include "test_png_fixture.h"
#if LITRYN_NATIVE_RASTER
#include "png_seeds.h"
#include "tiff_fixtures.h"
#endif

#include "native_scene_shared_checks.h"

#include "packet_page_checks.h"

#include "native_scene_publication_checks.h"

#include "native_scene_paragraph_checks.h"

#include "native_scene_leading_checks.h"

#include "native_scene_proof_checks.h"

#include "native_scene_composed_checks.h"

#include "native_scene_effect_checks.h"

#include "native_scene_table_checks.h"

/* One immutable part per name. The batch sees the memory reserved to
 * assemble it before the driver writes the resulting pages. */
typedef struct part_fixture
{
    test_allocator_state scratch, store;
    litryn_section_segment *segment;
    size_t bytes;
} part_fixture;

static void release_part(litryn_page_part *part)
{
    litryn_deallocate(part->allocator, part, sizeof(*part), _Alignof(litryn_page_part));
}

static bool same_part(const litryn_page_part *a, const litryn_page_part *b)
{
    return a->segment == b->segment;
}

static litryn_result make_parts(void *user, const size_t *pages, litryn_page_part *const *near,
                                size_t count, litryn_page_part **out)
{
    part_fixture *f = user;
    f->bytes = f->scratch.live_bytes;
    const litryn_allocator a = test_allocator_make(&f->store);
    for (size_t i = 0; i < count; ++i)
    {
        CHECK(!i || pages[i - 1] < pages[i]);
        CHECK(!near[i] || near[i]->segment == f->segment);
        litryn_page_part *p = NULL;
        CHECK(litryn_allocate(a, sizeof(*p), _Alignof(litryn_page_part), (void **)&p) == LITRYN_OK);
        *p = (litryn_page_part){
            .allocator = a, .references = 1, .release = release_part, .segment = f->segment};
        litryn_section_segment_hold(f->segment);
        out[i] = p;
    }
    return LITRYN_OK;
}

/* Two distant changes share one new name. The page between them that is
 * pending still shows its previous part. */
static size_t page_batch_bytes(size_t count)
{
    part_fixture f = {0};
    const litryn_allocator a = test_allocator_make(&f.store);
    const litryn_section_entry entry = {.length = 1, .kind = 3};
    CHECK(litryn_section_segment_create(a, &entry, 1, (const unsigned char *)"x", 1, &f.segment) ==
          LITRYN_OK);
    size_t names[264], ends[264];
    bool pending[264] = {false};
    CHECK(count > 7 && count <= 264);
    for (size_t i = 0; i < count; ++i)
    {
        names[i] = i;
        ends[i] = (i + 1) * sizeof(*names);
    }
    litryn_pages_request request = {.scratch = test_allocator_make(&f.scratch),
                                    .store = a,
                                    .count = count,
                                    .names = (const unsigned char *)names,
                                    .ends = ends,
                                    .pending = pending,
                                    .make = make_parts,
                                    .same = same_part,
                                    .user = &f};
    litryn_vector changes;
    CHECK(litryn_vector_init(&changes, a, sizeof(litryn_edit_range), _Alignof(litryn_edit_range)) ==
          LITRYN_OK);
    litryn_rows last = {0};
    size_t made;
    CHECK(litryn_pages_build(&request, &changes, &made, &last) == LITRYN_OK && made == count);
    request.last = &last;
    names[3] = names[5] = names[count - 2] = count;
    pending[5] = true;
    size_t bytes = 0;
    for (unsigned verify = 0; verify < 2; ++verify)
    {
        request.verify = verify != 0;
        const size_t before = f.scratch.attempts;
        litryn_rows now = {0};
        litryn_vector_clear(&changes);
        CHECK(litryn_pages_build(&request, &changes, &made, &now) == LITRYN_OK &&
              made == (verify ? count - 1 : 1) && changes.length == 2);
        litryn_driver_reader reader = {0};
        for (size_t i = 0; i < count; ++i)
        {
            const size_t name = pending[i] ? i : names[i];
            const litryn_page_part *part = litryn_pages_part(&now, &reader, i);
            CHECK(part && part->name_length == sizeof(name) &&
                  !memcmp(part->name, &name, sizeof(name)));
        }
        if (!verify)
        {
            const litryn_page_part *first = litryn_pages_part(&now, &reader, 3);
            CHECK(first == litryn_pages_part(&now, &reader, count - 2));
            bytes = f.bytes;
        }
        litryn_driver_sequence_drop(now.sequence);
        const size_t attempts = f.scratch.attempts - before;
        const size_t held = f.store.live_count;
        for (size_t i = 1; i <= attempts && count == 17; ++i)
        {
            litryn_vector_clear(&changes);
            f.scratch.fail_on_attempt = f.scratch.attempts + i;
            CHECK(litryn_pages_build(&request, &changes, &made, &now) ==
                      LITRYN_ERROR_OUT_OF_MEMORY &&
                  !now.sequence && !f.scratch.live_count && f.store.live_count == held);
            f.scratch.fail_on_attempt = 0;
        }
    }
    litryn_driver_sequence_drop(last.sequence);
    litryn_vector_destroy(&changes);
    litryn_section_segment_drop(f.segment);
    CHECK(!f.store.live_count && !f.scratch.live_count && !f.store.metadata_error &&
          !f.scratch.metadata_error);
    return bytes;
}

static bool native_scene_checks(const char *html_path, const char *proof_path)
{
    const size_t bytes = page_batch_bytes(17);
    CHECK(bytes && page_batch_bytes(264) == bytes);
    const char *source =
        "\\style(basic, font-family:\"Tinos\",font-size:12pt, align:justify)\n"
        "\\document(style: basic)\n"
        "\\page(p1,width:6in,height:8in,bleed:0in){\n"
        "  "
        "\\rectangle(x:0.5in,y:0.5in,width:4in,height:1in,fill:(r:255,g:128,"
        "b:0))\n"
        "  \\frame(last,x:1in,y:1in,width:3in,height:1in/4,inset:0in,gutter:0in,columns:1)\n"
        "  "
        "\\line(x:4in,y:2in,to:(x:-2in,y:-1in),stroke:(paint:(r:0,g:64,b:255),width:1in/"
        "16))\n"
        "  \\frame(other,x:1in,y:1in,width:3in,height:2in,inset:0in,gutter:0in,columns:1)\n"
        "}\n"
        "\\page(p2,width:7in,height:9in,bleed:0in){\n"
        "  "
        "\\line(x:1in,y:3in,to:(x:2in,y:0in),stroke:(paint:(r:20,g:20,b:20),width:1in/"
        "32))\n"
        "  \\frame(blank,x:1in,y:4in,width:2in,height:1in,inset:0in,gutter:0in,columns:1)\n"
        "  \\frame(first,x:1in,y:1in,width:2in,height:1in/4,inset:0in,gutter:0in,columns:1)\n"
        "  "
        "\\rectangle(x:1in,y:1in,width:1in,height:1in,fill:(r:0,g:255,b:0))"
        "\n"
        "}\n"
        "\\story(a,through:[first,last]){\\block(composer:line){A\\newline()B}}\n"
        "\\story(b,through:[other]){\\block(composer:line){D \\echo{forwarded} \\letter "
        "\\repeat{read only}}}\n"
        "\\story(c,through:[blank]){\\blankline()}\n"
        "\\story(d,through:[]){Unplaced \\letter source\n"
        "\n"
        "Second paragraph.}\n"
        "\n"
        "\n"
        "\n"
        "\n"
        "\n"
        "\n"
        "\n"
        "\n"
        "\\command(letter){ return doc.text('C') }\n"
        "\\command(echo, takes: inline){ return doc.forward(body) }\n"
        "\\command(repeat, takes: inline){ return "
        "doc.content({doc.forward(body),doc.forward(body)}) }\n";
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, &graph) == LITRYN_OK &&
          graph.result);
    test_allocator_state fm = {0};
    test_allocator_state producer = {0};
    test_allocator_state memory = {0};
    litryn_font_opentype *fonts;
    CHECK(open_fonts(&fm, &fonts, 0));
    CHECK(native_proof_alpha(fonts, proof_path));
    CHECK(native_jpeg_paint(fonts));
    CHECK(native_pdf_paint(fonts));
    CHECK(native_svg_paint(fonts));
    CHECK(native_svg_repeated(fonts));
    CHECK(native_proof_strike(fonts, proof_path));
    CHECK(native_proof_shapes(fonts, proof_path));
    CHECK(native_proof_lines(fonts, proof_path));
    CHECK(native_proof_dashes(fonts, proof_path));
    CHECK(native_proof_boxes(fonts, proof_path));
    CHECK(native_proof_edges(fonts, proof_path));
    CHECK(native_proof_rounded_edges(fonts, proof_path));
    CHECK(native_rounded_paragraph_edges(fonts));
    CHECK(native_proof_paragraphs(fonts, proof_path));
    CHECK(native_proof_colours(fonts, proof_path));
    CHECK(native_print_profile(fonts));
    CHECK(native_print_blend_space(fonts));
    CHECK(native_svg_black(fonts));
    CHECK(native_png_pdf_samples(fonts));
    CHECK(native_tiff_output(fonts));
    CHECK(native_print_gradients(fonts));
    CHECK(native_box_insets(fonts));
    CHECK(native_table_geometry(fonts));
    CHECK(native_table_narrowed(fonts));
    CHECK(native_table_filled(fonts));
    CHECK(native_table_spaces(fonts));
    CHECK(native_table_insets(fonts));
    CHECK(native_table_turned(fonts));
    CHECK(native_table_quarter(fonts));
    CHECK(native_table_quarter_terms(fonts));
    CHECK(native_table_turned_blank(fonts));
    CHECK(native_table_turned_rules(fonts));
    CHECK(native_table_turned_pictures(fonts));
    CHECK(native_table_moves(fonts));
    CHECK(native_table_frames_turned(fonts));
    CHECK(native_table_feet(fonts));
    CHECK(native_short_caps(fonts));
    CHECK(native_table_lanes(fonts));
    CHECK(native_table_breaks(fonts));
    CHECK(native_table_repeat_limits(fonts));
    CHECK(native_table_repeated(fonts, proof_path));
    CHECK(native_table_repeat_columns(fonts));
    CHECK(native_table_alternate(fonts));
    CHECK(native_table_row_span(fonts));
    CHECK(native_table_spanning(fonts));
    CHECK(native_table_columns(fonts));
    CHECK(native_artwork_boxes(fonts));
    CHECK(native_proof_bleed(fonts));
    CHECK(native_page_box(fonts));
    CHECK(native_grown_frames(fonts));
    CHECK(native_wide_frames(fonts));
    CHECK(written_page_positions(fonts));
    CHECK(flows_are_sized_whole(fonts));
    CHECK(native_flow_sizing_graphs(fonts));
    CHECK(native_layer_parts(fonts));
    CHECK(native_image_resources(fonts, proof_path));
    CHECK(composed_paint_outlives_graph(fonts) && composed_blend(fonts) &&
          composed_text_overprint(fonts) && composed_line_dots(fonts) &&
          composed_text_stroke(fonts) && composed_text_gradient(fonts) &&
          composed_gradient_stroke(fonts) && composed_gradient_lines(fonts) &&
          composed_many_stops(fonts) && composed_bent_rules(fonts) && composed_bent_boxes(fonts) &&
          composed_shadow(fonts) && composed_shadow_cache(fonts) && composed_shadow_alpha(fonts) &&
          composed_shadow_text(fonts) && composed_shadow_device(fonts) &&
          composed_shadow_sources(fonts) && composed_many_masks(fonts) &&
          composed_effect_quota(fonts) && composed_shadow_ink(fonts) &&
          composed_shadow_places(fonts) && composed_text_lines(fonts) &&
          composed_column_rules(fonts) && composed_artwork_frame_paints(fonts) &&
          composed_page_bodies(fonts) && composed_pages_apart(fonts) &&
          composed_scene_visits(fonts) && composed_line_copies(fonts) &&
          composed_standalone_rules(fonts) && composed_form_budget(fonts) &&
          composed_tagged_failures(fonts) && composed_records_have_no_ceiling(fonts) &&
          composed_reading_bounds(fonts) && composed_outline_once(fonts) &&
          composed_line_order_budget(fonts) && composed_object_streams(fonts) &&
          composed_pdf_needs_pages(fonts) && composed_marked_pages(fonts) &&
          composed_storage_sweep(fonts));
#if LITRYN_NATIVE_RASTER
    CHECK(composed_bodies_follow(fonts));
#endif
    CHECK(native_paragraph_styles(fonts) && native_region_tops(fonts) &&
          native_column_balance(fonts) && native_named_composition(fonts) &&
          native_split_lanes(fonts) && native_split_in_table(fonts) &&
          native_split_rounding(fonts) && native_span_bands(fonts) && native_span_edges(fonts) &&
          native_span_tables(fonts) && native_baseline_grid(fonts) &&
          native_nested_list_first(fonts) && native_indents_added(fonts) &&
          native_marker_gaps(fonts) && native_markers_apart(fonts) &&
          native_item_baselines(fonts) && native_marker_below_its_column(fonts) &&
          native_line_leading(fonts) && native_paragraph_inheritance(fonts) &&
          native_indent_next_heading(fonts) && native_paragraph_keeps(fonts) &&
          native_short_runs(fonts) && native_decorations(fonts) &&
          paged_story_bases(fonts, STORIES_ON_PAGES, false) &&
          paged_story_bases(fonts, STORIES_TOGETHER, false) &&
          paged_story_bases(fonts, STORIES_TOGETHER, true) &&
          paged_story_bases(fonts, STORIES_BETWEEN, true) && retained_story_plans(fonts));
    litryn_native_presentation children[4] = {0};
    litryn_native_scene_text owners[4] = {0};
    litryn_inspection_view old[4];
    litryn_native_edit_view edits[4];
    size_t expected_lines = 0, expected_clusters = 0, expected_regions = 0;
    size_t expected_components = 0, expected_targets = 0, expected_cells = 0;
    for (size_t i = 0; i < 4; ++i)
    {
        litryn_document_request request = document_request(&f);
        request.document.publishing = graph.result;
        request.document.story = i;
        litryn_document_report document;
        CHECK(litryn_document_evaluate(litryn_allocator_system(), &request, &document) ==
                  LITRYN_OK &&
              document.result);
        CHECK(litryn_text_stand_make(litryn_allocator_system(), graph.result, i,
                                     &owners[i].stand) == LITRYN_OK);
        const litryn_live_native_policy policy = {.fonts = fonts,
                                                  .hyphenation = TEST_HYPHENATION,
                                                  .publishing = graph.result,
                                                  .story = i,
                                                  .stand = &owners[i].stand,
                                                  .direct_story = true};
        litryn_native_report report;
        CHECK(litryn_native_presentation_capture(
                  test_allocator_make(&producer), document.result, f.source, f.syntax, f.authored,
                  91, &policy, (litryn_evaluated_limits){4000000, 200000, 2000000, 1000, 64000000},
                  &children[i], &report) == LITRYN_OK);
        CHECK(!children[i].source && !children[i].html.data && !report.svg_bytes &&
              !report.packet_bytes);
        litryn_document_destroy(document.result);
        litryn_document_report_release(&document);
        owners[i].native = &children[i];
        litryn_inspection_work work;
        CHECK(litryn_native_inspection_get(children[i].inspection, &old[i], &work) == LITRYN_OK);
        CHECK(litryn_native_edit_get(children[i].interaction.geometry, &edits[i]) == LITRYN_OK);
        expected_lines += old[i].lines;
        expected_clusters += old[i].clusters;
        expected_regions += old[i].region_count;
        expected_components += old[i].component_count;
        expected_targets += old[i].edit_target_count;
        expected_cells += edits[i].count;
    }
    CHECK(children[3].layout.overset && !old[3].lines && !old[3].region_count);
    litryn_native_scene *scene = NULL;
    const size_t start = memory.attempts;
    CHECK(litryn_native_scene_create(test_allocator_make(&memory), f.source, f.authored,
                                     graph.result, 91, owners, 4, NULL, 0, scene_limits(), NULL,
                                     &scene) == LITRYN_OK);
    const size_t sites = memory.attempts - start;
    litryn_native_preflight preflight;
    CHECK(litryn_native_scene_preflight(scene, f.source, f.authored, graph.result, &preflight) ==
              LITRYN_OK &&
          preflight.pages == 2 && preflight.stories == 4 && preflight.blocked >= 1 &&
          (preflight.flags[3] & LITRYN_NATIVE_PROOF_UNPLACED) &&
          (preflight.flags[3] & LITRYN_NATIVE_PROOF_OVERSET));
    litryn_native_preflight_release(&preflight);
    CHECK(publication_producer_checks(&f, graph.result, fonts, scene));
    CHECK(retained_output_outlives(fonts));
    CHECK(publication_cardinality_checks(fonts));
    CHECK(scene_html_checks(&f, graph.result, scene, children, html_path));
    litryn_native_scene_view view;
    CHECK(litryn_native_scene_get(scene, &view) == LITRYN_OK && view.story_count == 4 &&
          view.line_count == expected_lines && view.peak_bytes >= view.storage_bytes);
    litryn_inspection_view combined;
    litryn_inspection_work work;
    litryn_native_edit_view edit;
    CHECK(litryn_native_inspection_get(view.inspection, &combined, &work) == LITRYN_OK &&
          litryn_native_edit_get(view.interaction, &edit) == LITRYN_OK && combined.pages == 2 &&
          combined.lines == expected_lines && combined.clusters == expected_clusters &&
          combined.region_count == expected_regions &&
          combined.component_count == expected_components &&
          combined.edit_target_count == expected_targets && edit.count == expected_cells &&
          !combined.page_boxes[0].blank && !combined.page_boxes[1].blank);
    /* Actual paint order differs from authored story and thread order. Same-z
     * frames use stable ID order: last, other; page 2 uses blank(z1), first(z5). */
    CHECK(expected_lines == 4 && view.run_count == 4 && view.runs[0].owner.story == 0 &&
          view.runs[0].owner.local == 0 && view.runs[1].owner.story == 1 &&
          view.runs[2].owner.story == 2 && view.runs[3].owner.story == 0 &&
          view.runs[3].owner.local == 1 && test_inspection_order(view.inspection, 0) == 1 &&
          test_inspection_order(view.inspection, 3) == 0);
    size_t first[4] = {SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX};
    size_t last[4] = {SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX};
    size_t bridges = 0;
    for (size_t i = 0; i < edit.count * 2; ++i)
    {
        litryn_native_scene_ref ref = {97, 98};
        litryn_native_edit_stop global;
        const litryn_result valid =
            litryn_native_edit_stop_get(view.interaction, view.identity, i, &global);
        if (valid != LITRYN_OK)
        {
            CHECK(litryn_native_scene_stop(scene, view.identity, i, &ref) == valid &&
                  ref.story == 97 && ref.local == 98);
            bridges += test_cell(view.interaction, i / 2).kind == LITRYN_NATIVE_EDIT_SOURCE_BREAK;
            continue;
        }
        CHECK(litryn_native_scene_stop(scene, view.identity, i, &ref) == LITRYN_OK &&
              ref.story < 4);
        litryn_native_edit_stop local;
        CHECK(litryn_native_edit_stop_get(children[ref.story].interaction.geometry,
                                          edits[ref.story].identity, ref.local,
                                          &local) == LITRYN_OK);
        CHECK(litryn_text_stand_page(&owners[ref.story].stand, (litryn_text_page){local.page}) ==
                  global.page &&
              local.logical == global.logical && local.after == global.after &&
              local.x == global.x && local.top == global.top && local.bottom == global.bottom);
        litryn_native_scene_ref target;
        CHECK(litryn_native_scene_target(scene, view.identity, global.target, &target) ==
                  LITRYN_OK &&
              target.story == ref.story && target.local == local.target);
        if (first[ref.story] == SIZE_MAX || global.logical == 0)
        {
            first[ref.story] = i;
        }
        if (last[ref.story] == SIZE_MAX || global.logical == 3)
        {
            last[ref.story] = i;
        }
    }
    CHECK(bridges == 2 && first[0] != SIZE_MAX && first[1] != SIZE_MAX && first[2] != SIZE_MAX &&
          first[3] == SIZE_MAX);
    size_t visits = 99;
    CHECK(litryn_native_edit_range_stands(view.interaction, view.identity, first[0], first[1],
                                          &visits) == LITRYN_ERROR_INVALID_ARGUMENT &&
          visits == 99);
    CHECK(test_highlight_is(view.interaction, view.identity, first[0], last[0],
                            (const size_t[]){first[0] / 2, last[0] / 2}, 2));
    size_t component_base = 0;
    for (size_t story = 0; story < 4; ++story)
    {
        const litryn_native_presentation *owner = NULL;
        CHECK(litryn_native_scene_child(scene, story, &owner) == LITRYN_OK &&
              owner == owners[story].native);
        for (size_t i = 0; i < old[story].component_count; ++i)
        {
            litryn_native_scene_ref ref;
            CHECK(litryn_native_scene_component(scene, view.identity, component_base + i, &ref) ==
                      LITRYN_OK &&
                  ref.story == story && ref.local == i);
        }
        component_base += old[story].component_count;
    }
    /* Real overlapping native cells remain mixed, not authority inferred from z. */
    const litryn_native_edit_cell overlap = test_cell(children[0].interaction.geometry, 1);
    size_t scratch[32], components[32];
    litryn_inspection_hit hit;
    CHECK(litryn_native_inspection_hit(
              view.inspection, view.identity, 0, overlap.left + (overlap.right - overlap.left) / 4,
              overlap.top + (overlap.bottom - overlap.top) / 2,
              (litryn_inspection_scratch){scratch, 32}, components, 32, &hit) == LITRYN_OK &&
          hit.edit_state == LITRYN_INSPECTION_EDIT_MIXED);
    bool generated = false, repeated = false;
    for (size_t i = 0; i < combined.region_count; ++i)
    {
        const litryn_inspection_region r = test_region(view.inspection, i);
        generated |= r.edit_state == LITRYN_INSPECTION_EDIT_NONE && r.contributor_count != 0;
        repeated |= r.edit_state == LITRYN_INSPECTION_EDIT_REPEATED;
    }
    CHECK(generated && repeated);
    /* Independent record oracle: preserve every original region fact and translate
     * only its explicit dense namespaces, using the observed paint-line permutation. */
    size_t region_at = 0, cluster_at = 0;
    size_t region_cursor[4] = {0};
    for (size_t line = 0; line < view.line_count; ++line)
    {
        const litryn_native_scene_run *run = scene_run(&view, line);
        const litryn_native_scene_ref ref = litryn_native_scene_run_line(run, line);
        litryn_text_display_view display;
        CHECK(litryn_text_display_get(litryn_render_frame_display(children[ref.story].frame),
                                      &display) == LITRYN_OK);
        size_t target_base = 0, origin_base = 0;
        for (size_t i = 0; i < ref.story; ++i)
        {
            target_base += old[i].edit_target_count;
            origin_base += old[i].component_count;
        }
        const litryn_glyph_geometry_line physical =
            litryn_text_display_line_at(&display, ref.local);
        CHECK(run->first_cluster + physical.first_cluster -
                  litryn_text_display_line_at(&display, run->owner.local).first_cluster ==
              cluster_at);
        while (region_cursor[ref.story] < old[ref.story].region_count &&
               test_region(children[ref.story].inspection, region_cursor[ref.story]).line ==
                   ref.local)
        {
            const litryn_inspection_region a =
                test_region(children[ref.story].inspection, region_cursor[ref.story]++);
            const litryn_inspection_region b = test_region(view.inspection, region_at++);
            CHECK(a.left == b.left && a.top == b.top && a.right == b.right &&
                  a.bottom == b.bottom &&
                  litryn_text_stand_page(&owners[ref.story].stand, (litryn_text_page){a.page}) ==
                      b.page &&
                  b.line == line && a.kind == b.kind && a.ordinary == b.ordinary &&
                  a.layout_generated == b.layout_generated && a.direct_source == b.direct_source &&
                  a.stands_in == b.stands_in && a.edit_state == b.edit_state &&
                  a.contributor_count == b.contributor_count);
            CHECK(b.cluster == (a.cluster == SIZE_MAX
                                    ? SIZE_MAX
                                    : cluster_at + a.cluster - physical.first_cluster));
            CHECK(
                b.edit_target ==
                (a.edit_state == LITRYN_INSPECTION_EDIT_TARGET ? target_base + a.edit_target : 0));
            for (size_t k = 0; k < a.contributor_count; ++k)
            {
                CHECK(test_contributor(view.inspection, b.first_contributor + k) ==
                      origin_base + test_contributor(children[ref.story].inspection,
                                                     a.first_contributor + k));
            }
        }
        cluster_at += physical.cluster_count;
    }
    CHECK(region_at == combined.region_count && cluster_at == combined.clusters);
    litryn_vector packet;
    CHECK(litryn_native_inspection_encode(test_allocator_make(&memory), view.inspection,
                                          view.interaction, 16000000, &packet) == LITRYN_OK);
    litryn_native_inspection *roundtrip = NULL;
    litryn_native_edit *interaction = NULL;
    CHECK(litryn_native_inspection_decode(test_allocator_make(&memory), packet.data, packet.length,
                                          16000000, scene_limits().inspection, &roundtrip,
                                          &interaction) == LITRYN_OK);
    litryn_native_edit_view decoded;
    CHECK(litryn_native_edit_get(interaction, &decoded) == LITRYN_OK &&
          decoded.count == edit.count);
    for (size_t i = 0; i < edit.count * 2; ++i)
    {
        litryn_native_edit_stop a, b;
        const litryn_result result =
            litryn_native_edit_stop_get(view.interaction, view.identity, i, &a);
        CHECK(litryn_native_edit_stop_get(interaction, decoded.identity, i, &b) == result);
        if (result == LITRYN_OK)
        {
            CHECK(a.target == b.target && a.page == b.page && a.line == b.line &&
                  a.cluster == b.cluster && a.logical == b.logical && a.x == b.x &&
                  a.top == b.top && a.bottom == b.bottom && a.after == b.after);
        }
    }
    litryn_native_edit_destroy(interaction);
    litryn_native_inspection_destroy(roundtrip);
    litryn_vector_destroy(&packet);
    litryn_native_scene_ref sentinel = {97, 98};
    litryn_inspection_identity stale = view.identity;
    ++stale.frame;
    CHECK(litryn_native_scene_stop(scene, stale, first[0], &sentinel) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          sentinel.story == 97);
    CHECK(litryn_native_scene_target(scene, view.identity, expected_targets, &sentinel) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          sentinel.local == 98);
    CHECK(litryn_native_scene_component(scene, view.identity, expected_components, &sentinel) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    const size_t live = memory.live_count;
    for (size_t i = 1; i <= sites; ++i)
    {
        memory.fail_on_attempt = memory.attempts + i;
        litryn_native_scene *out = scene;
        CHECK(litryn_native_scene_create(test_allocator_make(&memory), f.source, f.authored,
                                         graph.result, 91, owners, 4, NULL, 0, scene_limits(), NULL,
                                         &out) == LITRYN_ERROR_OUT_OF_MEMORY &&
              out == scene && memory.live_count == live && !memory.metadata_error);
        memory.fail_on_attempt = 0;
    }
    litryn_native_scene *out = scene;
    CHECK(litryn_native_scene_create(test_allocator_make(&memory), f.source, f.authored,
                                     graph.result, 92, owners, 4, NULL, 0, scene_limits(), NULL,
                                     &out) == LITRYN_ERROR_REVISION_MISMATCH &&
          out == scene);
    owners[0].native = &children[1];
    CHECK(litryn_native_scene_create(test_allocator_make(&memory), f.source, f.authored,
                                     graph.result, 91, owners, 4, NULL, 0, scene_limits(), NULL,
                                     &out) == LITRYN_ERROR_REVISION_MISMATCH &&
          out == scene);
    owners[0].native = &children[0];
    for (unsigned i = 0; i < 3; ++i)
    {
        litryn_native_scene_limits limits = scene_limits();
        if (i == 0)
        {
            limits.records = 4;
        }
        if (i == 1)
        {
            limits.visits = 4;
        }
        if (i == 2)
        {
            limits.storage_bytes = view.storage_bytes;
        }
        CHECK(litryn_native_scene_create(test_allocator_make(&memory), f.source, f.authored,
                                         graph.result, 91, owners, 4, NULL, 0, limits, NULL,
                                         &out) == LITRYN_ERROR_LIMIT &&
              out == scene && memory.live_count == live);
    }
    CHECK(scene_paint_checks(scene, children));
    CHECK(scene_pdf_checks(scene, proof_path, "text", 2, 0, 0));
    /* Complete output also owns stable IDs and source bytes; original graph and
     * frontend owners may retire without dangling serialization inputs. */
    litryn_native_publication_request detached_request = {
        .document = document_request(&f),
        .syntax = f.syntax,
        .fonts = fonts,
        .hyphenation = TEST_HYPHENATION,
        .publication = 91,
        .projection = {4000000, 200000, 2000000, 1000, 64000000},
        .capture = litryn_native_capture_default_limits(),
        .scene = scene_limits(),
        .storage_bytes = 256 * 1024 * 1024};
    detached_request.document.document.publishing = graph.result;
    litryn_native_publication *detached = NULL;
    litryn_native_publication_report detached_report;
    CHECK(litryn_native_publication_create(litryn_allocator_system(), &detached_request, &detached,
                                           &detached_report) == LITRYN_OK);
    /* Detached queries keep working after original graph/source owners retire;
     * this does not make an old child's source authority current. */
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    litryn_native_report serialized = {0};
    CHECK(litryn_native_publication_serialize(detached, false, 16000000, NULL, SIZE_MAX,
                                              &serialized, NULL) == LITRYN_OK);
    litryn_native_publication_destroy(detached);
    CHECK(litryn_native_scene_stop(scene, view.identity, first[0], &sentinel) == LITRYN_OK);
    litryn_native_scene_destroy(scene);
    for (size_t i = 0; i < 4; ++i)
    {
        litryn_native_presentation_destroy(&children[i]);
        litryn_text_stand_destroy(litryn_allocator_system(), &owners[i].stand);
    }
    litryn_font_opentype_destroy(fonts);
    CHECK(!memory.live_count && !memory.metadata_error && !producer.live_count &&
          !producer.metadata_error && !fm.live_count && !fm.metadata_error);
    printf("native scene: four real stories, page/z order, exact child authority maps, "
           "generated/repeated refusal, hard-break range, %zu allocation failures\n",
           sites);
    return true;
}
#endif
