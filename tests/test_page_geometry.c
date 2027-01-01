#include "library.h"
#include "litryn/lexer.h"
#include "litryn/syntax.h"
#include "page_geometry.h"
#include "path_geometry.h"
#include "png_fixture.h"
#include "publishing_text.h"
#include "test.h"
#include <string.h>

static litryn_quantity_length inches(litryn_u64 n, litryn_u64 d)
{
    return (litryn_quantity_length){.absolute = {n, d, false}, .em = {0, 1, false}};
}

static bool geometry(void)
{
    litryn_page_spec spec = {.present = true};
    for (size_t i = 0; i < LITRYN_PAGE_PROPERTY_COUNT; ++i)
    {
        spec.values[i] = inches(0, 1);
    }
    spec.values[LITRYN_PAGE_WIDTH] = inches(6, 1);
    spec.values[LITRYN_PAGE_HEIGHT] = inches(9, 1);
    spec.values[LITRYN_PAGE_LEFT] = inches(3, 4);
    spec.values[LITRYN_PAGE_TOP] = inches(1, 2);
    spec.values[LITRYN_PAGE_RIGHT] = inches(1, 4);
    spec.values[LITRYN_PAGE_BOTTOM] = inches(1, 1);
    litryn_page_box p;
    CHECK(litryn_page_materialize(&spec, &p) == LITRYN_OK);
    CHECK(p.paper_width == INT64_C(25769803776) && p.paper_height == INT64_C(38654705664));
    CHECK(p.body_left == INT64_C(3221225472) && p.body_top == INT64_C(2147483648));
    CHECK(p.body_right == INT64_C(24696061952) && p.body_bottom == INT64_C(34359738368));
    CHECK(p.body_right - p.body_left == INT64_C(21474836480));
    CHECK(p.body_bottom - p.body_top == INT64_C(32212254720));
    CHECK(p.consumed_flow_extent == 0 && p.source_page);
    const litryn_page_box sentinel = p;
    spec.values[LITRYN_PAGE_WIDTH] = inches(UINT64_C(2147483648), 1);
    CHECK(litryn_page_materialize(&spec, &p) == LITRYN_ERROR_LIMIT &&
          !memcmp(&p, &sentinel, sizeof(p)));
    for (size_t i = 0; i < LITRYN_PAGE_PROPERTY_COUNT; ++i)
    {
        spec.values[i] = inches(0, 1);
    }
    spec.values[LITRYN_PAGE_HEIGHT] = inches(1, 1);
    spec.values[LITRYN_PAGE_WIDTH] = inches(1, UINT64_C(8589934592));
    CHECK(litryn_page_materialize(&spec, &p) == LITRYN_ERROR_INVALID_ARGUMENT &&
          !memcmp(&p, &sentinel, sizeof(p)));
    /* Exact-positive body 1 quantum: separately rounded endpoints coincide. */
    spec.values[LITRYN_PAGE_WIDTH] = inches(5, UINT64_C(8589934592));
    spec.values[LITRYN_PAGE_RIGHT] = inches(3, UINT64_C(8589934592));
    CHECK(litryn_page_materialize(&spec, &p) == LITRYN_ERROR_INVALID_ARGUMENT);
    /* Body derives from rounded inputs, not round(exact W-R)=1. */
    spec.values[LITRYN_PAGE_WIDTH] = inches(7, UINT64_C(8589934592));
    CHECK(litryn_page_materialize(&spec, &p) == LITRYN_OK);
    CHECK(p.paper_width == 4 && p.body_right == 2 && p.body_right - p.body_left == 2);
    /* Invalid exact body cannot become valid through asymmetric rounding. */
    spec.values[LITRYN_PAGE_WIDTH] = inches(251, UINT64_C(429496729600));
    spec.values[LITRYN_PAGE_LEFT] = inches(149, UINT64_C(429496729600));
    spec.values[LITRYN_PAGE_RIGHT] = inches(149, UINT64_C(429496729600));
    CHECK(litryn_page_materialize(&spec, &p) == LITRYN_ERROR_INVALID_ARGUMENT);
    p.consumed_flow_extent = 1;
    CHECK(litryn_page_box_valid(p));
    p.consumed_flow_extent = p.body_bottom + 1;
    CHECK(!litryn_page_box_valid(p));
    p.overfull = true;
    CHECK(litryn_page_box_valid(p));
    p.blank = true;
    CHECK(!litryn_page_box_valid(p));
    return true;
}

/* The column rule computed again at each query, the reference the graph's table of columns must
 * equal (page_geometry.h litryn_publishing_column_materialize): unshaped frames. */
static litryn_result reference_step(litryn_quantity a, litryn_quantity b,
                                    litryn_authored_operator op, litryn_quantity *out)
{
    litryn_quantity_outcome outcome;
    litryn_result r = litryn_quantity_binary(a, b, op, &outcome, out);
    if (r != LITRYN_OK)
        return r;
    if (outcome == LITRYN_QUANTITY_OVERFLOW)
        return LITRYN_ERROR_LIMIT;
    return outcome == LITRYN_QUANTITY_EVALUATED ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

static litryn_result reference_unit(litryn_quantity q, litryn_layout_unit *out)
{
    if (!litryn_quantity_is_valid(q) || q.as.length.absolute.negative || q.as.length.em.numerator)
        return LITRYN_ERROR_INVALID_ARGUMENT;
    if (!q.as.length.absolute.numerator)
    {
        *out = 0;
        return LITRYN_OK;
    }
    return litryn_layout_from_length(q.as.length, out);
}

#define REFERENCE(call) \
    do \
    { \
        litryn_result reference_ = (call); \
        if (reference_ != LITRYN_OK) \
            return reference_; \
    } while (0)

static litryn_result reference_column(const litryn_publishing_frame *f, size_t page, size_t column,
                                      litryn_publishing_column_box *out)
{
    litryn_quantity q[LITRYN_PUBLISHING_FRAME_LENGTHS];
    for (size_t i = 0; i < LITRYN_PUBLISHING_FRAME_LENGTHS; ++i)
        q[i] = (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = f->lengths[i]};
    const litryn_authored_operator add = LITRYN_AUTHORED_OPERATOR_ADD,
                                   subtract = LITRYN_AUTHORED_OPERATOR_SUBTRACT,
                                   multiply = LITRYN_AUTHORED_OPERATOR_MULTIPLY;
    litryn_quantity n = {.kind = LITRYN_QUANTITY_SCALAR, .as.scalar = {1, 1, false}};
    litryn_quantity used, width, step, left, top, bottom;
    REFERENCE(reference_step(q[LITRYN_PUBLISHING_INSET_LEFT], q[LITRYN_PUBLISHING_INSET_RIGHT], add,
                             &used));
    REFERENCE(reference_step(q[LITRYN_PUBLISHING_WIDTH], used, subtract, &width));
    n.as.scalar.numerator = f->columns - 1;
    REFERENCE(reference_step(q[LITRYN_PUBLISHING_GUTTER], n, multiply, &used));
    REFERENCE(reference_step(width, used, subtract, &width));
    n.as.scalar.numerator = f->columns;
    REFERENCE(reference_step(width, n, LITRYN_AUTHORED_OPERATOR_DIVIDE, &width));
    REFERENCE(reference_step(q[LITRYN_PUBLISHING_X], q[LITRYN_PUBLISHING_INSET_LEFT], add, &left));
    if (column)
    {
        REFERENCE(reference_step(width, q[LITRYN_PUBLISHING_GUTTER], add, &step));
        n.as.scalar.numerator = column;
        REFERENCE(reference_step(step, n, multiply, &used));
        REFERENCE(reference_step(left, used, add, &left));
    }
    REFERENCE(reference_step(q[LITRYN_PUBLISHING_Y], q[LITRYN_PUBLISHING_INSET_TOP], add, &top));
    REFERENCE(reference_step(q[LITRYN_PUBLISHING_Y], q[LITRYN_PUBLISHING_HEIGHT], add, &bottom));
    REFERENCE(reference_step(bottom, q[LITRYN_PUBLISHING_INSET_BOTTOM], subtract, &bottom));
    litryn_publishing_column_box box = {.page = page, .column = column};
    litryn_layout_unit measure;
    REFERENCE(reference_unit(left, &box.left));
    REFERENCE(reference_unit(width, &measure));
    if (measure > INT64_MAX - box.left)
        return LITRYN_ERROR_LIMIT;
    box.right = box.left + measure;
    REFERENCE(reference_unit(top, &box.top));
    REFERENCE(reference_unit(bottom, &box.bottom));
    if (box.left >= box.right || box.top >= box.bottom)
        return LITRYN_ERROR_INVALID_ARGUMENT;
    *out = box;
    return LITRYN_OK;
}

#undef REFERENCE

static bool detached_pages(const char *text, const litryn_publishing_occurrences *occurrences,
                           litryn_publishing_report *graph)
{
    litryn_allocator a = litryn_allocator_system();
    litryn_source *source = NULL;
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *syntax = NULL;
    litryn_authored_result *authored = NULL;
    CHECK(litryn_source_create(a, text, strlen(text), &source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(a, &tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(a, &syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(tokens, source, 1) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(syntax, source, tokens, 1) == LITRYN_OK);
    CHECK(litryn_authored_lower_full(a, source, syntax, (litryn_source_id){1}, &authored) ==
          LITRYN_OK);
    CHECK(litryn_publishing_build_libraries(a, source, (litryn_source_id){1}, authored, occurrences,
                                            NULL, graph) == LITRYN_OK &&
          graph->result);
    /* Materialization is detached from the parser/source owners. */
    litryn_authored_result_destroy(authored);
    litryn_syntax_tree_destroy(syntax);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(source);
    return true;
}

static bool detached_graph(const char *text, litryn_publishing_report *graph)
{
    return detached_pages(text, NULL, graph);
}

#include "text_stand_checks.h"

/* Paint and wrapping read the same decoration class, including the first
 * page after a section break and the blank page before a side break. */
static bool decoration_wraps(void)
{
    static const char text[] =
        "\\artwork(bar){\\rectangle(x:1in,y:1in,width:1in,height:1in,fill:black,wrap:bounds)}\n"
        "\\paginate(t,width:4in,height:4in,margin:0.5in,decorations:(first:[bar],rest:[])){Flow.}"
        "\n";
    const unsigned counts[] = {7};
    const litryn_publishing_page_mark marks[] = {{0, 4, LITRYN_PUBLISHING_PAGE_OPENED},
                                                 {0, 5, LITRYN_PUBLISHING_PAGE_BLANK}};
    const litryn_publishing_occurrences at = {
        .counts = counts, .count = 1, .marks = marks, .mark_count = 2};
    litryn_publishing_report graph;
    CHECK(detached_pages(text, &at, &graph));
    litryn_publishing_view v;
    CHECK(litryn_publishing_get(graph.result, &v) == LITRYN_OK && v.page_count == 7);
    for (size_t i = 0; i < v.page_count; ++i)
    {
        const bool decorated = i == 0 || i == 3;
        const litryn_publishing_page_view page = litryn_publishing_page_at(v.order, i);
        CHECK(page.layer_count == (decorated ? 2u : 1u));
        litryn_publishing_wrap_block block;
        size_t written = 0;
        CHECK(litryn_publishing_wraps(graph.result, v.sequences[0].first_frame + i, 0, &block, 1,
                                      &written) == LITRYN_OK);
        CHECK(written == (size_t)decorated);
    }
    litryn_publishing_report_destroy(&graph);
    return true;
}

/* The first page carries one running head. All later pages paint the
 * same graphic. Neither placement nor its warning needs a visit per page. */
static bool decoration_cycles(void)
{
    static const char text[] =
        "\\document(binding:left)\n"
        "\\artwork(head){\\frame(n,x:1in,y:1in,width:1in,height:1in){F}}\n"
        "\\artwork(bar){\\rectangle(x:6in,y:1in,width:1in,height:1in,fill:black)}\n"
        "\\paginate(t,width:4in,height:4in,margin:0.5in,decorations:(first:[head],rest:[bar])){"
        "Flow.}\n";
    const unsigned counts[] = {17, 103, 264};
    litryn_stage_count fixed = {0};
    for (size_t i = 0; i < sizeof(counts) / sizeof(*counts); ++i)
    {
        const litryn_publishing_occurrences at = {.counts = counts + i, .count = 1};
        litryn_publishing_report graph;
        CHECK(detached_pages(text, &at, &graph));
        litryn_publishing_view v;
        CHECK(litryn_publishing_get(graph.result, &v) == LITRYN_OK && v.page_count == counts[i] &&
              v.copy_count == 1 && litryn_publishing_copy_at(v.order, 0).page == 0);
        CHECK(v.warning_count == 1 && v.warnings[0].kind == LITRYN_PUBLISHING_WARNING_OFF_PAGE);
        CHECK(litryn_publishing_page_at(v.order, 0).instance_count == 1);
        CHECK(!litryn_publishing_page_at(v.order, counts[i] - 1).instance_count);
        if (!i)
        {
            fixed = graph.work;
        }
        CHECK(graph.work.walked == fixed.walked && graph.work.made == fixed.made);
        litryn_publishing_report_destroy(&graph);
    }
    return true;
}

/* Text places can be the only instances after a run of empty cycles.
 * Preserve the order of multiple copies on a page even when composition
 * supplies a later page first. */
static bool sparse_text_places(void)
{
    static const char text[] =
        "\\artwork(tag){\\frame(n,x:0in,y:0in,width:1in,height:1in){\\body}}\n"
        "\\paginate(t,width:4in,height:4in,margin:0.5in){Flow \\tag{A} here.}\n";
    const unsigned counts[] = {101};
    litryn_publishing_text_place places[3] = {
        {.page = 100, .frame = 100}, {.page = 56, .frame = 56}, {.page = 56, .frame = 56}};
    for (size_t i = 0; i < 3; ++i)
    {
        places[i].matrix = litryn_affine_identity();
        places[i].matrix.e = (int64_t)i + 1;
    }
    const litryn_publishing_occurrences at = {
        .counts = counts, .count = 1, .places = places, .place_count = 3};
    litryn_publishing_report graph;
    CHECK(detached_pages(text, &at, &graph));
    litryn_publishing_view v;
    CHECK(litryn_publishing_get(graph.result, &v) == LITRYN_OK && v.page_count == counts[0] &&
          v.placement_count == 1 && v.copy_count == 3 && v.instance_count == 3);
    const size_t order[] = {1, 2, 0};
    for (size_t i = 0; i < 3; ++i)
    {
        const litryn_publishing_text_place *place = &places[order[i]];
        const litryn_publishing_copy copy = litryn_publishing_copy_at(v.order, i);
        CHECK(copy.text->in_text && copy.text->host == place->frame && copy.page == place->page &&
              copy.text->matrix.e == place->matrix.e);
    }
    for (size_t i = 0; i < v.page_count; ++i)
    {
        const litryn_publishing_page_view page = litryn_publishing_page_at(v.order, i);
        CHECK(page.instance_count == (i == 56 ? 2u : i == 100 ? 1u : 0u));
        CHECK(!page.instance_count || page.first_copy == (i == 56 ? 0u : 2u));
    }
    litryn_publishing_report_destroy(&graph);
    return true;
}

/* Each page after the first holds one copy of its side's text, numbered on after the page before
 * it, with a story and a frame of its own named after the page. */
static bool copy_a_page(const litryn_publishing *graph, unsigned pages)
{
    litryn_publishing_view v;
    CHECK(litryn_publishing_get(graph, &v) == LITRYN_OK && v.page_count == pages &&
          v.instance_count == 2 && v.copy_count == pages - 1u && v.story_count == pages &&
          v.frame_count == 2u * pages - 1u);
    litryn_spelling id;
    litryn_spelling_init(&id, litryn_allocator_system());
    for (size_t i = v.page_count; i-- > 0;)
    {
        const litryn_publishing_page_view page = litryn_publishing_page_at(v.order, i);
        CHECK(page.definition == litryn_publishing_page_definition_at(v.order, i % 2));
        CHECK(page.occurrence == i + 1 && page.instance_count == (size_t)(i != 0));
        size_t bodies = 0, items = 0;
        for (size_t k = 0; k < page.layer_count; ++k)
        {
            const litryn_publishing_layer row = litryn_publishing_layer_at(&v, i, k);
            if (row.kind == LITRYN_PUBLISHING_LAYER_REGION)
            {
                CHECK(row.object == v.sequences[0].first_frame + i);
                CHECK(litryn_publishing_frame_at(v.order, row.object).paint == row.paint);
                ++bodies;
            }
            if (row.kind == LITRYN_PUBLISHING_LAYER_ITEM)
            {
                CHECK(i && row.object == i - 1 && row.object == page.first_copy);
                const litryn_publishing_copy copy = litryn_publishing_copy_at(v.order, row.object);
                const litryn_publishing_frame_view frame =
                    litryn_publishing_frame_at(v.order, copy.frame);
                const litryn_publishing_story_view story =
                    litryn_publishing_story_at(v.order, copy.story);
                CHECK(copy.page == i && copy.text == v.instances + page.first_instance);
                CHECK(frame.page == i && frame.story == copy.story && frame.paint == row.paint);
                CHECK(story.first_frame == copy.frame && story.copy.page == i);
                litryn_spelling_cut(&id, 0);
                CHECK(litryn_publishing_story_id(v.order, copy.story, &id) == LITRYN_OK);
                const size_t length = strlen(page.id);
                CHECK(id.length == length + 7 && id.bytes[0] == '@' &&
                      !memcmp(id.bytes + 1, page.id, length) &&
                      !strcmp(id.bytes + 1 + length, "/bar/n"));
                CHECK(litryn_publishing_story_named(v.order, id.bytes, id.length) == copy.story);
                ++items;
            }
        }
        CHECK(bodies == 1 && items == page.instance_count);
    }
    litryn_spelling_destroy(&id);
    return true;
}

/* A text on every page after the first interrupts both sides of a single physical run: a row a
 * side whatever the pages, and a copy a page, read back in reverse. */
static bool repeated_artwork_text(void)
{
    static const char text[] = "\\document(binding:left)\n"
                               "\\artwork(bar){\\frame(n,x:1in,y:1in,width:1in,height:1in){F}}\n"
                               "\\paginate(t,width:4in,height:4in,margin:0.5in,decorations:(first:["
                               "],rest:[bar])){Flow.}\n";
    const unsigned counts[] = {101, 17, 264};
    litryn_stage_count fixed = {0};
    for (size_t n = 0; n < sizeof(counts) / sizeof(*counts); ++n)
    {
        const litryn_publishing_occurrences at = {.counts = counts + n, .count = 1};
        litryn_publishing_report graph;
        CHECK(detached_pages(text, &at, &graph));
        fixed = n ? fixed : graph.work;
        CHECK(graph.work.walked == fixed.walked && graph.work.made == fixed.made);
        CHECK(copy_a_page(graph.result, counts[n]));
        litryn_publishing_report_destroy(&graph);
    }
    return true;
}

/* The uniform materializer is independent of the graph's rounding and
 * the output boundary still decides whether an extent is needed. */
static bool paper_matches_reference(const litryn_publishing_page *page)
{
    const litryn_publishing_paper *p = page->paper;
    litryn_page_spec spec = {.present = true};
    for (size_t i = 0; i < LITRYN_PAGE_PROPERTY_COUNT; ++i)
    {
        spec.values[i] = inches(0, 1);
    }
    spec.values[LITRYN_PAGE_WIDTH] = p->width;
    spec.values[LITRYN_PAGE_HEIGHT] = p->height;
    litryn_page_box box = {.paper_width = 77}, expected = {0};
    const litryn_result result = litryn_page_materialize(&spec, &expected);
    CHECK(litryn_publishing_page_materialize(page, &box) == result);
    if (result == LITRYN_OK)
    {
        CHECK(box.source_page && !box.body_left && !box.body_top &&
              box.paper_width == expected.paper_width &&
              box.paper_height == expected.paper_height && box.body_right == expected.body_right &&
              box.body_bottom == expected.body_bottom);
    }
    else
    {
        CHECK(box.paper_width == 77);
    }
    for (size_t k = 0; k < 4; ++k)
    {
        litryn_layout_unit bleed = 0, slug = 0;
        if (p->bleed[k].absolute.numerator)
        {
            CHECK(litryn_layout_from_length(p->bleed[k], &bleed) == LITRYN_OK);
        }
        if (p->slug[k].absolute.numerator)
        {
            CHECK(litryn_layout_from_length(p->slug[k], &slug) == LITRYN_OK);
        }
        CHECK(p->extent_status == LITRYN_OK && p->bleed_units[k] == bleed &&
              p->media_units[k] == (bleed > slug ? bleed : slug));
    }
    return true;
}

static bool paper_limits(void)
{
    litryn_publishing_report graph;
    CHECK(detached_graph("\\page(huge,width:2147483648in,height:8in){}\n"
                         "\\page(tiny,width:1in/8589934592,height:8in){}\n"
                         "\\page(proof,width:7in/3,height:8in,bleed:2147483648in){}\n",
                         &graph));
    litryn_publishing_view v;
    CHECK(litryn_publishing_get(graph.result, &v) == LITRYN_OK && v.page_count == 3);
    CHECK(litryn_publishing_page_definition_at(v.order, 0)->paper->trim_status ==
              LITRYN_ERROR_LIMIT &&
          paper_matches_reference(litryn_publishing_page_definition_at(v.order, 0)));
    CHECK(litryn_publishing_page_definition_at(v.order, 1)->paper->trim_status ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          paper_matches_reference(litryn_publishing_page_definition_at(v.order, 1)));
    litryn_page_box box;
    CHECK(litryn_publishing_page_definition_at(v.order, 2)->paper->extent_status ==
              LITRYN_ERROR_LIMIT &&
          litryn_publishing_page_materialize(litryn_publishing_page_definition_at(v.order, 2),
                                             &box) == LITRYN_OK);
    litryn_publishing_report_destroy(&graph);
    return true;
}

/* Compare the graph's shared outer bounds with the paint rectangle, including
 * columns with an inset, positioned outlines and collapsed coordinates. */
static bool bounds_equal_reference(const litryn_publishing *graph, const litryn_publishing_frame *f,
                                   size_t index)
{
    const int64_t *span = litryn_publishing_frame_bounds(graph, index);
    CHECK(span);
    litryn_publishing_graphic g = {.kind = LITRYN_PUBLISHING_RECTANGLE, .shape = SIZE_MAX};
    memcpy(g.lengths, f->lengths, 4 * sizeof(*g.lengths));
    if (f->shaped)
    {
        g.lengths[LITRYN_PUBLISHING_WIDTH] = inches(1, 1);
        g.lengths[LITRYN_PUBLISHING_HEIGHT] = inches(1, 1);
    }
    const litryn_publishing_corner square = {0};
    litryn_publishing_graphic_box box;
    if (litryn_publishing_graphic_materialize(&g, &square, &box) != LITRYN_OK)
    {
        CHECK(!span[0] && !span[1] && !span[2] && !span[3]);
    }
    else if (f->shaped)
    {
        for (size_t i = 0; i < 4; ++i)
        {
            CHECK(span[i] == (i % 2 ? box.top : box.left) + f->shape_box[i]);
        }
    }
    else
    {
        CHECK(span[0] == box.left && span[1] == box.top && span[2] == box.right &&
              span[3] == box.bottom);
    }
    return true;
}

/* Every column of every frame of the graph equals the reference rule, refusals included. */
static bool columns_equal_reference(const litryn_publishing *graph)
{
    litryn_publishing_view view;
    CHECK(litryn_publishing_get(graph, &view) == LITRYN_OK && view.frame_count);
    for (size_t i = 0; i < view.page_count; ++i)
    {
        CHECK(paper_matches_reference(litryn_publishing_page_definition_at(view.order, i)));
    }
    CHECK(!litryn_publishing_frame_bounds(NULL, 0) &&
          !litryn_publishing_frame_bounds(graph, view.frame_count));
    for (size_t f = 0; f < view.frame_count; ++f)
    {
        const litryn_publishing_frame_view position = litryn_publishing_frame_at(graph, f);
        CHECK(bounds_equal_reference(graph, position.definition, f));
        for (size_t i = 0; i < position.definition->columns; ++i)
        {
            litryn_publishing_column_box box = {0}, expected = {0};
            const litryn_result status = litryn_publishing_column_materialize(graph, f, i, &box);
            CHECK(status == reference_column(position.definition, position.page, i, &expected));
            CHECK(status != LITRYN_OK ||
                  (box.left == expected.left && box.right == expected.right &&
                   box.top == expected.top && box.bottom == expected.bottom &&
                   box.page == expected.page && box.frame == f && box.column == i &&
                   box.page < view.page_count &&
                   box.side == litryn_publishing_page_definition_at(view.order, box.page)->side));
        }
    }
    return true;
}

static bool anchored_columns(litryn_allocator a, const litryn_source *source,
                             const litryn_authored_result *authored, size_t story, size_t body,
                             size_t page, const litryn_publishing_column_box first[3])
{
    /* Out of page order, two on the same page, one past the thread and one found on a page of the
     * other side than its frame's is now: both kept, on no page.
     * A wrapped page splits the body, while the paper remains one range. */
    litryn_publishing_anchor_wrap wraps[5] = {0};
    const size_t links[] = {5, 2, SIZE_MAX, 2, 4};
    for (size_t i = 0; i < 5; ++i)
    {
        wraps[i].story = story;
        wraps[i].link = links[i];
        const litryn_publishing_column_box box = first[links[i] % 2];
        wraps[i].side = first[(links[i] + (i == 4)) % 2].side;
        wraps[i].box[0] = box.left;
        wraps[i].box[1] = box.top + (int64_t)i;
        wraps[i].box[2] = box.right;
        wraps[i].box[3] = box.bottom;
        wraps[i].wrap.kind = LITRYN_PUBLISHING_WRAP_BOUNDS;
    }
    const unsigned long_flow[] = {103};
    const litryn_publishing_occurrences placed = {
        .counts = long_flow, .count = 1, .anchor_wraps = wraps, .anchor_wrap_count = 5};
    litryn_publishing_report graph;
    litryn_publishing_view view;
    size_t boundary = 0;
    CHECK(litryn_publishing_build_libraries(a, source, (litryn_source_id){1}, authored, &placed,
                                            NULL, &graph) == LITRYN_OK &&
          graph.outcome == LITRYN_PUBLISHING_READY);
    CHECK(first[0].side != first[1].side);
    CHECK(litryn_publishing_get(graph.result, &view) == LITRYN_OK && view.anchor_wrap_count == 5);
    CHECK(view.wrap_sources.blocks && !view.wrap_sources.outlines);
    const litryn_publishing_anchor_range pair =
        litryn_publishing_page_anchors(graph.result, page + 2);
    CHECK(pair.count == 2 && pair.next == page + 5 && pair.entries[0].row == 1 &&
          pair.entries[1].row == 3);
    CHECK(view.anchor_wraps[0].frame == body + 5 && view.anchor_wraps[1].frame == body + 2 &&
          view.anchor_wraps[2].frame == SIZE_MAX && view.anchor_wraps[4].frame == SIZE_MAX);
    const litryn_publishing_geometry_range paper = litryn_publishing_geometry_at(
        graph.result, LITRYN_PUBLISHING_PAPER_GEOMETRY, page, &boundary);
    CHECK(paper.count == long_flow[0] && paper.period == 2);
    litryn_publishing_wrap_block blocks[2];
    size_t written = 0;
    CHECK(litryn_publishing_wraps(graph.result, body + 2, 0, blocks, 2, &written) == LITRYN_OK &&
          written == 2 && blocks[0].top == 1 && blocks[1].top == 3);
    CHECK(litryn_publishing_wraps(graph.result, body + 4, 0, blocks, 2, &written) == LITRYN_OK &&
          written == 0);
    boundary = 0;
    const unsigned lengths[] = {2, 1, 2, 1, 97};
    size_t cursor = page;
    for (size_t i = 0; i < sizeof(lengths) / sizeof(*lengths); ++i)
    {
        const litryn_publishing_geometry_range part = litryn_publishing_geometry_at(
            graph.result, LITRYN_PUBLISHING_BODY_GEOMETRY, cursor, &boundary);
        CHECK(part.count == lengths[i] && part.period == (lengths[i] > 1 ? 2u : 1u));
        cursor += part.count;
    }
    CHECK(cursor == page + long_flow[0] && boundary == 1);
    litryn_publishing_destroy(graph.result);
    /* Hold page construction fixed. The difference from the same graph with no
     * anchor is the work to find one wrap at the end of the generated thread. */
    const unsigned sizes[] = {17, 103, 264};
    size_t fixed_records = 0;
    for (size_t i = 0; i < sizeof(sizes) / sizeof(*sizes); ++i)
    {
        litryn_publishing_occurrences at = {.counts = sizes + i, .count = 1};
        CHECK(litryn_publishing_build_libraries(a, source, (litryn_source_id){1}, authored, &at,
                                                NULL, &graph) == LITRYN_OK &&
              graph.outcome == LITRYN_PUBLISHING_READY);
        const litryn_stage_count without = graph.work;
        /* A longer interval changes its length, never its number of samples. */
        if (!i)
        {
            fixed_records = without.made;
        }
        CHECK(without.made == fixed_records);
        const litryn_publishing_page_view head = litryn_publishing_page_at(graph.result, page);
        const size_t last_same_side = page + (sizes[i] - 1) / 2 * 2;
        const litryn_publishing_page_view tail =
            litryn_publishing_page_at(graph.result, last_same_side);
        CHECK(head.definition == tail.definition && head.occurrence == 1 &&
              tail.occurrence == last_same_side - page + 1 && tail.number > head.number &&
              strcmp(head.id, tail.id) && strcmp(head.label, tail.label));
        litryn_publishing_destroy(graph.result);

        const unsigned last = sizes[i] - 1;
        wraps[0].link = last;
        wraps[0].side = first[last % 2].side;
        wraps[0].box[0] = first[last % 2].left;
        wraps[0].box[2] = first[last % 2].right;
        at.anchor_wraps = wraps;
        at.anchor_wrap_count = 1;
        CHECK(litryn_publishing_build_libraries(a, source, (litryn_source_id){1}, authored, &at,
                                                NULL, &graph) == LITRYN_OK &&
              graph.outcome == LITRYN_PUBLISHING_READY);
        CHECK(graph.work.walked == without.walked + 1 && graph.work.made == without.made + 2);
        boundary = 0;
        const litryn_publishing_geometry_range before = litryn_publishing_geometry_at(
            graph.result, LITRYN_PUBLISHING_BODY_GEOMETRY, page, &boundary);
        CHECK(before.count == last && before.period == 2);
        const litryn_publishing_geometry_range final = litryn_publishing_geometry_at(
            graph.result, LITRYN_PUBLISHING_BODY_GEOMETRY, page + last, &boundary);
        CHECK(final.count == 1 && final.period == 1);
        CHECK(litryn_publishing_wraps(graph.result, body + last, 0, blocks, 2, &written) ==
                  LITRYN_OK &&
              written == 1 && blocks[0].top == 0);
        litryn_publishing_destroy(graph.result);
    }
    return true;
}

/* A flow's pages repeat a left and a right page's boxes, which the graph computes once each and
 * gives every page's frame with its own page: each equals the rule computed for it, between
 * frames of other boxes. */
static bool flow_columns(void)
{
    static const char text[] =
        "\\document(binding: left, bleed:(inside:1in/8,outside:1in/6), slug:1in/7)\n"
        "\\page(cover,width:8in,height:10in){\n"
        "  \\frame(f,x:1in,y:1in,width:3in,height:2in,columns:2,gutter:1in / 7)\n"
        "}\n"
        "\\story(s,through:[f]){Text.}\n"
        "\\paginate(text,width:6in,height:9in,columns:3,gutter:1in / 9,"
        "margin:(inside:1in / 3,outside:5in / 7,top:1in,bottom:1in)){Flow.}\n"
        "\\page(back,width:8in,height:10in){\n"
        "  \\frame(g,x:2in,y:1in,width:3in,height:2in)\n"
        "}\n"
        "\\story(t,through:[g]){Back.}\n";
    litryn_allocator a = litryn_allocator_system();
    litryn_source *source = NULL;
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *syntax = NULL;
    litryn_authored_result *authored = NULL;
    CHECK(litryn_source_create(a, text, sizeof(text) - 1, &source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(a, &tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(a, &syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(tokens, source, 1) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(syntax, source, tokens, 1) == LITRYN_OK);
    CHECK(litryn_authored_lower_full(a, source, syntax, (litryn_source_id){1}, &authored) ==
          LITRYN_OK);
    const unsigned counts[] = {7};
    const litryn_publishing_occurrences at = {.counts = counts, .count = 1};
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(a, source, (litryn_source_id){1}, authored, &at, NULL,
                                            &graph) == LITRYN_OK &&
          graph.outcome == LITRYN_PUBLISHING_READY);
    litryn_publishing_view view;
    CHECK(litryn_publishing_get(graph.result, &view) == LITRYN_OK && view.frame_count == 9);
    CHECK(columns_equal_reference(graph.result));
    /* Seven occurrences share the two sets of edges. The exact measure is
     * (6 - 1/3 - 5/7 - 2/9) / 3 inches on both sides. */
    const size_t body = view.sequences[0].first_frame;
    CHECK(body <= view.frame_count - counts[0]);
    const size_t page = view.sequences[0].first_page;
    size_t boundary = 0;
    const litryn_publishing_geometry_range cover =
        litryn_publishing_geometry_at(graph.result, LITRYN_PUBLISHING_PAPER_GEOMETRY, 0, &boundary);
    CHECK(cover.count == 1 && cover.period == 1);
    const litryn_publishing_geometry_range span = litryn_publishing_geometry_at(
        graph.result, LITRYN_PUBLISHING_PAPER_GEOMETRY, page, &boundary);
    CHECK(span.count == counts[0] && span.period == 2);
    CHECK(!litryn_publishing_geometry_at(graph.result, LITRYN_PUBLISHING_PAPER_GEOMETRY, page + 1,
                                         &boundary)
               .count);
    CHECK(!litryn_publishing_geometry_at(graph.result, LITRYN_PUBLISHING_PAPER_GEOMETRY,
                                         view.page_count, &boundary)
               .count);
    for (size_t k = 0; k < span.count; ++k)
    {
        const litryn_publishing_frame_view f_position =
            litryn_publishing_frame_at(view.order, body + k);
        const litryn_publishing_frame *f = f_position.definition;
        const litryn_publishing_frame *sample =
            litryn_publishing_frame_at(view.order, body + k % span.period).definition;
        CHECK(f == sample &&
              f != litryn_publishing_frame_at(view.order, body + (k + 1) % span.period).definition);
        CHECK(f_position.page == page + k && f_position.occurrence == k + 1);
        CHECK(f_position.id == litryn_publishing_page_at(view.order, page + k).id);
        CHECK(f_position.next == (k + 1 == span.count ? SIZE_MAX : body + k + 1));
        CHECK(litryn_publishing_frame_bounds(graph.result, body + k) ==
              litryn_publishing_frame_bounds(graph.result, body + k % span.period));
        for (size_t j = 0; j < LITRYN_PUBLISHING_FRAME_LENGTHS; ++j)
        {
            CHECK(litryn_quantity_length_same(f->lengths[j], sample->lengths[j]));
        }
        const litryn_publishing_page *sheet =
            litryn_publishing_page_definition_at(view.order, page + k);
        const litryn_publishing_page *paper =
            litryn_publishing_page_definition_at(view.order, page + k % span.period);
        CHECK(sheet->paper == paper->paper &&
              sheet->paper !=
                  litryn_publishing_page_definition_at(view.order, page + 1 - k % span.period)
                      ->paper);
        CHECK(sheet->side == paper->side &&
              litryn_quantity_length_same(sheet->paper->width, paper->paper->width) &&
              litryn_quantity_length_same(sheet->paper->height, paper->paper->height));
        for (size_t j = 0; j < 4; ++j)
        {
            CHECK(litryn_quantity_length_same(sheet->paper->bleed[j], paper->paper->bleed[j]) &&
                  litryn_quantity_length_same(sheet->paper->slug[j], paper->paper->slug[j]));
        }
    }
    CHECK(litryn_publishing_frame_at(view.order, body).definition->column_set !=
          litryn_publishing_frame_at(view.order, body + 1).definition->column_set);
    for (size_t n = 0; n < counts[0]; ++n)
    {
        litryn_quantity width;
        CHECK(litryn_publishing_frame_at(view.order, body + n).definition->column_set ==
              litryn_publishing_frame_at(view.order, body + n % 2).definition->column_set);
        CHECK(litryn_publishing_column_width(graph.result, body + n, &width) == LITRYN_OK);
        CHECK(width.kind == LITRYN_QUANTITY_LENGTH && !width.as.length.absolute.negative &&
              width.as.length.absolute.numerator == 298 &&
              width.as.length.absolute.denominator == 189 && !width.as.length.em.numerator);
    }
    const litryn_publishing_thread_columns *thread =
        litryn_publishing_story_at(view.order, litryn_publishing_frame_at(view.order, body).story)
            .columns;
    CHECK(!view.wrap_sources.blocks && !view.wrap_sources.outlines && !thread->shaped);
    CHECK(thread->status == LITRYN_OK && thread->regions == 21 && thread->minimum == 3 &&
          !thread->unequal && !thread->uneven_span && !thread->balanced &&
          thread->first_baseline == SIZE_MAX);
    CHECK(litryn_publishing_next_column_frame(graph.result, body) == body + 1 &&
          litryn_publishing_next_column_frame(graph.result, body + 1) == SIZE_MAX);
    litryn_quantity untouched = {.kind = LITRYN_QUANTITY_SCALAR};
    CHECK(litryn_publishing_column_width(graph.result, view.frame_count, &untouched) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          untouched.kind == LITRYN_QUANTITY_SCALAR);
    /* The flow's frames on facing pages stand apart: two boxes, alternating. */
    litryn_publishing_column_box first[3] = {{0}};
    for (size_t f = 0, flow = 0; f < view.frame_count && flow < 3; ++f)
    {
        if (litryn_publishing_frame_at(view.order, f).definition->columns == 3)
            CHECK(litryn_publishing_column_materialize(graph.result, f, 0, &first[flow++]) ==
                  LITRYN_OK);
    }
    CHECK(thread->narrowest == first[0].right - first[0].left);
    CHECK(first[0].left != first[1].left && first[0].left == first[2].left &&
          first[0].right - first[0].left == first[1].right - first[1].left &&
          first[0].page != first[2].page);
    const size_t story = litryn_publishing_frame_at(view.order, body).definition->story;
    litryn_publishing_destroy(graph.result);
    CHECK(anchored_columns(a, source, authored, story, body, page, first));
    litryn_authored_result_destroy(authored);
    litryn_syntax_tree_destroy(syntax);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(source);
    return true;
}

static bool columns_below(const char *geometry, litryn_layout_unit top,
                          const litryn_layout_unit *left, litryn_layout_unit measure, size_t count,
                          litryn_result status)
{
    char text[1024];
    int length = snprintf(text, sizeof(text),
                          "\\page(p,width:8in,height:10in,bleed:0in){\n"
                          "  \\frame(f,%s)\n"
                          "}\n"
                          "\\story(s,through:[f]){Text.}\n"
                          "\n",
                          geometry);
    CHECK(length > 0 && (size_t)length < sizeof(text));
    litryn_publishing_report graph;
    CHECK(detached_graph(text, &graph));
    CHECK(columns_equal_reference(graph.result));
    litryn_publishing_view view;
    CHECK(litryn_publishing_get(graph.result, &view) == LITRYN_OK &&
          litryn_publishing_story_at(view.order, litryn_publishing_frame_at(view.order, 0).story)
                  .columns->status == status);
    /* Failure to place or round an edge leaves the unrounded measure available. */
    litryn_quantity width;
    CHECK(litryn_publishing_column_width(graph.result, 0, &width) == LITRYN_OK &&
          width.kind == LITRYN_QUANTITY_LENGTH && width.as.length.absolute.numerator &&
          !width.as.length.absolute.negative);
    for (size_t i = 0; i < count; ++i)
    {
        litryn_publishing_column_box box = {.frame = 99}, sentinel = box;
        CHECK(litryn_publishing_column_materialize(graph.result, 0, i, &box) == status);
        if (status == LITRYN_OK)
        {
            CHECK(box.left == left[i] && box.right == left[i] + measure && box.page == 0 &&
                  box.frame == 0 && box.column == i);
            CHECK(box.top == top && box.bottom == LITRYN_LAYOUT_ONE_INCH);
        }
        else
            CHECK(!memcmp(&box, &sentinel, sizeof(box)));
    }
    litryn_publishing_column_box box = {.frame = 99}, sentinel = box;
    CHECK(litryn_publishing_column_materialize(graph.result, 0, count, &box) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(!memcmp(&box, &sentinel, sizeof(box)));
    litryn_publishing_report_destroy(&graph);
    return true;
}

static bool columns(const char *geometry, const litryn_layout_unit *left,
                    litryn_layout_unit measure, size_t count, litryn_result status)
{
    return columns_below(geometry, 0, left, measure, count, status);
}

static bool publishing_columns(void)
{
    const litryn_layout_unit one[] = {0};
    CHECK(columns("x:0in,y:0in,width:1in,height:1in,inset:0in,"
                  "gutter:18446744073709551615in,columns:1",
                  one, LITRYN_LAYOUT_ONE_INCH, 1, LITRYN_OK));
    /* Each column starts at its exact place rounded, and all share the column width rounded once:
     * a third of an inch, whose rounding leaves the middle column's right edge a unit short of the
     * last one's left. */
    const litryn_layout_unit thirds[] = {0, INT64_C(1431655765), INT64_C(2863311531)};
    CHECK(columns("x:0in,y:0in,width:1in,height:1in,inset:0in,gutter:0in,columns:3", thirds,
                  INT64_C(1431655765), 3, LITRYN_OK));
    CHECK(columns("x:2147483648in,y:0in,width:1in,height:1in,inset:0in,gutter:0in,columns:3",
                  thirds, INT64_C(1431655765), 3, LITRYN_ERROR_LIMIT));
    CHECK(columns("x:0in,y:0in,width:1in / 8589934592,height:1in,inset:0in,gutter:0in,columns:3",
                  thirds, INT64_C(1431655765), 3, LITRYN_ERROR_INVALID_ARGUMENT));
    /* An inset by edge moves each edge by its own, and a gutter left out is 4mm: the columns of a
     * frame 3in wide keep 0.5in and 0.25in at its sides. */
    const litryn_layout_unit apart[] = {INT64_C(2147483648), INT64_C(7317508257)};
    CHECK(columns_below(
        "x:0in,y:0in,width:3in,height:1in,inset:(left:0.5in,top:0.125in,right:0.25in),columns:2",
        LITRYN_LAYOUT_ONE_INCH / 8, apart, INT64_C(4493651807), 2, LITRYN_OK));
    /* Seven columns from odd fractions: (9 + 46k)/63 in from the page's left, 13/21 in wide. */
    const litryn_layout_unit sevenths[] = {
        INT64_C(613566757),   INT64_C(3749574623),  INT64_C(6885582490), INT64_C(10021590357),
        INT64_C(13157598224), INT64_C(16293606091), INT64_C(19429613958)};
    CHECK(columns("x:1in / 7,y:0in,width:5in,height:1in,inset:0in,gutter:1in / 9,columns:7",
                  sevenths, INT64_C(2658789278), 7, LITRYN_OK));
    return true;
}

static bool graphic_geometry(void)
{
    const litryn_quantity_length one = {{1, 1, false}, {0, 1, false}};
    const litryn_quantity_length zero = {{0, 1, false}, {0, 1, false}};
    /* A line from x, y by its `to:`, in its own coordinates (LANGUAGE §12): (1in, 1in) by
     * (-1in, 0in), so to (0in, 1in). */
    litryn_quantity_length back = one;
    back.absolute.negative = true;
    litryn_publishing_graphic g = {.kind = LITRYN_PUBLISHING_LINE,
                                   .paints = LITRYN_PUBLISHING_STROKED,
                                   .lengths = {one, one, back, zero, one}};
    const litryn_publishing_corner square = {0};
    litryn_publishing_graphic_box b;
    CHECK(litryn_publishing_graphic_materialize(&g, &square, &b) == LITRYN_OK);
    CHECK(b.left == LITRYN_LAYOUT_ONE_INCH && b.top == LITRYN_LAYOUT_ONE_INCH && b.right == 0 &&
          b.bottom == LITRYN_LAYOUT_ONE_INCH && b.stroke == LITRYN_LAYOUT_ONE_INCH);
    const litryn_publishing_graphic_box sentinel = b;
    g.lengths[4].absolute.denominator = UINT64_C(8589934592);
    CHECK(litryn_publishing_graphic_materialize(&g, &square, &b) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(!memcmp(&sentinel, &b, sizeof(b)));
    /* A line that ends where it starts draws nothing. */
    g.lengths[4] = one;
    g.lengths[2] = zero;
    CHECK(litryn_publishing_graphic_materialize(&g, &square, &b) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(!memcmp(&sentinel, &b, sizeof(b)));
    g.kind = LITRYN_PUBLISHING_RECTANGLE;
    g.paints = LITRYN_PUBLISHING_FILLED;
    g.lengths[0].absolute = (litryn_quantity_rational){1, UINT64_C(8589934592), false};
    g.lengths[2].absolute = (litryn_quantity_rational){1, UINT64_C(4294967296), false};
    g.lengths[3] = one;
    CHECK(litryn_publishing_graphic_materialize(&g, &square, &b) == LITRYN_OK);
    CHECK(b.left == 0 && b.right == 2 && b.stroke == 0); /* exact 0.5 + 1 -> 1.5 ties-even */
    /* An ellipse is its box; a stroked one has its stroke's width. */
    g.kind = LITRYN_PUBLISHING_ELLIPSE;
    g.paints = LITRYN_PUBLISHING_STROKED;
    g.lengths[4].absolute = (litryn_quantity_rational){1, 72, false};
    CHECK(litryn_publishing_graphic_materialize(&g, &square, &b) == LITRYN_OK);
    CHECK(b.left == 0 && b.right == 2 && b.top == LITRYN_LAYOUT_ONE_INCH &&
          b.bottom == 2 * LITRYN_LAYOUT_ONE_INCH && b.stroke == 59652324);
    g.lengths[2].absolute.negative = true;
    CHECK(litryn_publishing_graphic_materialize(&g, &square, &b) == LITRYN_ERROR_INVALID_ARGUMENT);
    return true;
}

/* A resource row as the graph reads it from a PNG's header: 72 ppi without a pHYs in metres. */
static litryn_publishing_resource file_of(uint32_t width, uint32_t height, uint32_t x_per_metre,
                                          uint32_t y_per_metre, unsigned unit)
{
    unsigned char bytes[PNG_FIXTURE_BYTES];
    const size_t length = png_fixture(width, height, x_per_metre, y_per_metre, unit, bytes);
    litryn_publishing_resource file = {0};
    CHECK(litryn_publishing_resource_read(litryn_allocator_system(), bytes, length, &file) ==
          LITRYN_OK);
    return file;
}

static litryn_publishing_image placed_image(litryn_quantity_length x, litryn_quantity_length y,
                                            unsigned specified, litryn_quantity_length size)
{
    litryn_publishing_image image = {.lengths = {x, y}, .specified = specified};
    if (specified)
    {
        image.lengths[specified == LITRYN_PUBLISHING_IMAGE_WIDTH_SET ? 2 : 3] = size;
    }
    return image;
}

static bool same_box(const litryn_layout_unit *a, const litryn_layout_unit *b)
{
    return !memcmp(a, b, 4 * sizeof(*a));
}

static bool same_rational(litryn_quantity_rational a, litryn_u64 n, litryn_u64 d)
{
    return a.numerator * d == n * a.denominator && !a.negative;
}

/* An image's natural size and its one-length scaling, by hand; a figure picture's fit. */
static bool image_placement(void)
{
    const litryn_layout_unit inch = LITRYN_LAYOUT_ONE_INCH;
    litryn_publishing_image_box box;
    /* Natural size: 144 by 72 pixels at 72 ppi is 2in by 1in. */
    const litryn_publishing_resource wide = file_of(144, 72, 0, 0, 2);
    CHECK(wide.pixels[0] == 144 && wide.pixels[1] == 72);
    CHECK(same_rational(wide.ppi[0], 72, 1) && same_rational(wide.ppi[1], 72, 1));
    litryn_publishing_image im = placed_image(inches(1, 1), inches(2, 1), 0, inches(0, 1));
    CHECK(litryn_publishing_image_materialize(&im, &wide, &box) == LITRYN_OK);
    const litryn_layout_unit natural[] = {inch, 2 * inch, 3 * inch, 3 * inch};
    CHECK(same_box(box.frame, natural) && same_box(box.image, natural) &&
          same_box(box.clip, natural) && box.visible);
    /* A pHYs in metres: 3937 pixels per metre is 3937 * 127 / 5000 ppi, exactly. */
    const litryn_publishing_resource fine = file_of(3937, 3937, 3937, 3937, 1);
    CHECK(same_rational(fine.ppi[0], 3937u * 127u, 5000u));
    CHECK(same_rational(fine.natural[0].absolute, 5000u, 127u)); /* 3937 / ppi inches */
    /* Unit 0 states only an aspect: 72 ppi. */
    const litryn_publishing_resource aspect = file_of(144, 72, 2, 1, 0);
    CHECK(same_rational(aspect.ppi[0], 72, 1) && same_rational(aspect.natural[0].absolute, 2, 1));
    /* One length scales it in its natural aspect: 4in wide is 3in tall for 8 by 6 pixels. */
    const litryn_publishing_resource six = file_of(8, 6, 0, 0, 2);
    im = placed_image(inches(1, 1), inches(2, 1), LITRYN_PUBLISHING_IMAGE_WIDTH_SET, inches(4, 1));
    CHECK(litryn_publishing_image_materialize(&im, &six, &box) == LITRYN_OK);
    const litryn_layout_unit tall[] = {inch, 2 * inch, 5 * inch, 5 * inch};
    CHECK(same_box(box.image, tall) && same_box(box.frame, tall));
    /* And a height: 2in tall gives 8/3in wide, one exact rounding at the far edge. */
    im = placed_image(inches(1, 1), inches(2, 1), LITRYN_PUBLISHING_IMAGE_HEIGHT_SET, inches(2, 1));
    CHECK(litryn_publishing_image_materialize(&im, &six, &box) == LITRYN_OK);
    litryn_layout_unit far;
    CHECK(litryn_layout_scale_ratio(inch, 11, 3, &far) == LITRYN_OK); /* 1in + 8/3in */
    CHECK(box.image[0] == inch && box.image[2] == far && box.image[3] == 4 * inch);
    /* Pixels of other widths than heights: the natural aspect, not the pixel count's. */
    const litryn_publishing_resource stretched = file_of(8, 6, 3780, 7560, 1);
    litryn_quantity_length size[2];
    im = placed_image(inches(0, 1), inches(0, 1), LITRYN_PUBLISHING_IMAGE_WIDTH_SET, inches(4, 1));
    CHECK(litryn_publishing_image_size(&im, &stretched, size) == LITRYN_OK);
    CHECK(same_rational(size[1].absolute, 3, 2)); /* 4in * (6/7560) / (8/3780) */
    /* Both lengths are a group's box, never an image's. */
    im.specified = LITRYN_PUBLISHING_IMAGE_WIDTH_SET | LITRYN_PUBLISHING_IMAGE_HEIGHT_SET;
    im.lengths[3] = inches(1, 1);
    litryn_publishing_image_box sentinel = box;
    CHECK(litryn_publishing_image_materialize(&im, &six, &box) == LITRYN_ERROR_INVALID_ARGUMENT &&
          !memcmp(&box, &sentinel, sizeof(box)));
    CHECK(litryn_publishing_image_materialize(&im, NULL, &box) == LITRYN_ERROR_INVALID_ARGUMENT);
    /* A figure's picture: 1000 by 500 into 300 by 300 gives 300 by 150 contained and 600 by 300
     * covered, each offset by half its free space on the free axis. */
    const litryn_publishing_resource thousand = file_of(1000, 500, 0, 0, 2);
    const litryn_quantity_length square[2] = {inches(300, 1), inches(300, 1)};
    CHECK(litryn_publishing_picture_materialize(square, &thousand, LITRYN_PUBLISHING_FIT_CONTAIN, 4,
                                                false, &box) == LITRYN_OK);
    const litryn_layout_unit contained[] = {0, 75 * inch, 300 * inch, 225 * inch};
    const litryn_layout_unit destination[] = {0, 0, 300 * inch, 300 * inch};
    CHECK(same_box(box.image, contained) && same_box(box.frame, destination));
    /* A fit decides placement only: without clip: bounds it shows the whole image. */
    CHECK(same_box(box.clip, contained) && box.visible);
    CHECK(litryn_publishing_picture_materialize(square, &thousand, LITRYN_PUBLISHING_FIT_COVER, 4,
                                                false, &box) == LITRYN_OK);
    const litryn_layout_unit covered[] = {-150 * inch, 0, 450 * inch, 300 * inch};
    CHECK(same_box(box.image, covered) && same_box(box.clip, covered));
    CHECK(litryn_publishing_picture_materialize(square, &thousand, LITRYN_PUBLISHING_FIT_COVER, 4,
                                                true, &box) == LITRYN_OK);
    CHECK(same_box(box.image, covered) && same_box(box.clip, destination));
    /* Content-align shares out the free space: right, then left, then the top. */
    CHECK(litryn_publishing_picture_materialize(square, &thousand, LITRYN_PUBLISHING_FIT_COVER, 5,
                                                true, &box) == LITRYN_OK);
    CHECK(box.image[0] == -300 * inch && box.image[2] == 300 * inch && box.image[1] == 0);
    CHECK(litryn_publishing_picture_materialize(square, &thousand, LITRYN_PUBLISHING_FIT_COVER, 3,
                                                true, &box) == LITRYN_OK);
    CHECK(box.image[0] == 0 && box.image[2] == 600 * inch);
    CHECK(litryn_publishing_picture_materialize(square, &thousand, LITRYN_PUBLISHING_FIT_CONTAIN, 1,
                                                false, &box) == LITRYN_OK);
    CHECK(box.image[1] == 0 && box.image[3] == 150 * inch && box.image[0] == 0);
    /* The other fitted-scale branch: the same facts with the axes swapped. */
    const litryn_publishing_resource upright = file_of(500, 1000, 0, 0, 2);
    CHECK(litryn_publishing_picture_materialize(square, &upright, LITRYN_PUBLISHING_FIT_CONTAIN, 4,
                                                false, &box) == LITRYN_OK);
    CHECK(box.image[0] == contained[1] && box.image[1] == contained[0] &&
          box.image[2] == contained[3] && box.image[3] == contained[2]);
    CHECK(litryn_publishing_picture_materialize(square, &upright, LITRYN_PUBLISHING_FIT_COVER, 4,
                                                false, &box) == LITRYN_OK);
    CHECK(box.image[0] == covered[1] && box.image[1] == covered[0] && box.image[2] == covered[3] &&
          box.image[3] == covered[2]);
    /* Stretch fills the box; no fit is the natural size from its top left, clipped by bounds. */
    CHECK(litryn_publishing_picture_materialize(square, &thousand, LITRYN_PUBLISHING_FIT_STRETCH, 4,
                                                false, &box) == LITRYN_OK);
    CHECK(same_box(box.image, destination));
    const litryn_quantity_length small_box[2] = {inches(10, 1), inches(1, 1)};
    CHECK(litryn_publishing_picture_materialize(small_box, &thousand, LITRYN_PUBLISHING_FIT_NONE, 4,
                                                true, &box) == LITRYN_OK);
    litryn_layout_unit natural_width;
    CHECK(litryn_layout_scale_ratio(inch, 125, 9, &natural_width) == LITRYN_OK); /* 1000 / 72 */
    CHECK(box.image[0] == 0 && box.image[2] == natural_width);
    CHECK(box.clip[2] == 10 * inch && box.clip[3] == inch && box.visible);
    CHECK(litryn_publishing_picture_materialize(square, &thousand, LITRYN_PUBLISHING_FIT_CONTAIN, 9,
                                                false, &box) == LITRYN_ERROR_INVALID_ARGUMENT);
    /* Negative origins are placement, not an error. */
    const litryn_publishing_resource one = file_of(1, 1, 0, 0, 2);
    im = placed_image(inches(1, 1), inches(1, 2), LITRYN_PUBLISHING_IMAGE_WIDTH_SET, inches(1, 1));
    im.lengths[0].absolute.negative = true;
    CHECK(litryn_publishing_image_materialize(&im, &one, &box) == LITRYN_OK);
    CHECK(box.image[0] == -inch && box.image[2] == 0 && box.image[1] == inch / 2);
    /* Exact half-native-unit origin plus one unit of width rounds the far edge to 2: rounding the
     * origin first and adding a width would give 1. */
    const litryn_quantity_length half = inches(1, UINT64_C(8589934592));
    const litryn_quantity_length unit = inches(1, UINT64_C(4294967296));
    im = placed_image(half, half, LITRYN_PUBLISHING_IMAGE_WIDTH_SET, unit);
    CHECK(litryn_publishing_image_materialize(&im, &one, &box) == LITRYN_OK);
    CHECK(box.frame[0] == 0 && box.image[0] == 0 && box.clip[0] == 0 && box.image[2] == 2);
    /* A size rounding to nothing, and one past the native range, refuse with output unchanged. */
    sentinel = box;
    im = placed_image(inches(0, 1), inches(0, 1), LITRYN_PUBLISHING_IMAGE_WIDTH_SET,
                      inches(1, UINT64_C(1099511627776)));
    CHECK(litryn_publishing_image_materialize(&im, &one, &box) == LITRYN_ERROR_INVALID_ARGUMENT &&
          !memcmp(&box, &sentinel, sizeof(box)));
    im.lengths[2] = inches(UINT64_MAX, 1);
    CHECK(litryn_publishing_image_materialize(&im, &one, &box) == LITRYN_ERROR_LIMIT &&
          !memcmp(&box, &sentinel, sizeof(box)));
    /* A JPEG's JFIF density: per inch, per centimetre (times 2.54), or none (72 per inch). */
    for (unsigned density_unit = 0; density_unit < 3; ++density_unit)
    {
        const unsigned char jpeg[] = {0xFF, 0xD8, 0xFF, 0xE0, 0, 16,   'J',
                                      'F',  'I',  'F',  0,    1, 1,    (unsigned char)density_unit,
                                      1,    44,   0,    150,  0, 0,    0xFF,
                                      0xC0, 0,    11,   8,    1, 44,   2,
                                      88,   1,    1,    0x11, 0, 0xFF, 0xDA,
                                      0,    8,    1,    1,    0, 0,    63,
                                      0};
        litryn_publishing_resource row = {0};
        CHECK(litryn_publishing_resource_read(litryn_allocator_system(), jpeg, sizeof(jpeg),
                                              &row) == LITRYN_OK);
        CHECK(row.pixels[0] == 600 && row.pixels[1] == 300);
        if (density_unit == 1)
            CHECK(same_rational(row.ppi[0], 300, 1) && same_rational(row.ppi[1], 150, 1));
        if (density_unit == 2)
            CHECK(same_rational(row.ppi[0], 300 * 127, 50) &&
                  same_rational(row.ppi[1], 150 * 127, 50));
        if (density_unit == 0)
            CHECK(same_rational(row.ppi[0], 72, 1) && same_rational(row.ppi[1], 72, 1));
    }
    /* A header that does not read leaves the row unchanged. */
    litryn_publishing_resource untouched = one;
    static const unsigned char not_png[4] = {'x', 'y', 'z', 'w'};
    CHECK(litryn_publishing_resource_read(litryn_allocator_system(), not_png, sizeof(not_png),
                                          &untouched) == LITRYN_ERROR_INVALID_ARGUMENT &&
          !memcmp(&untouched, &one, sizeof(one)));
    puts("PASS natural size, one length's scaling, a figure picture's fit, single rounding");
    return true;
}

/* The removed source-pixel crop, kept only as the oracle of crop_equivalence: it decides what a
 * pixel crop meant, independently of the placement and group clip that replaced it. */
typedef struct crop_oracle_input
{
    litryn_quantity_length lengths[4];
    uint32_t crop[4];
    bool cover;
} crop_oracle_input;

/* What the oracle derived, in exact quantities, for spelling the same crop in the new form. */
typedef struct crop_oracle_result
{
    litryn_layout_unit clip[4], image[4];
    litryn_quantity placed_start[2], placed_size[2], window_start[2], window_end[2];
} crop_oracle_result;

static litryn_result oracle_exact(litryn_quantity left, litryn_quantity right,
                                  litryn_authored_operator op, litryn_quantity *out)
{
    litryn_quantity_outcome outcome;
    const litryn_result result = litryn_quantity_binary(left, right, op, &outcome, out);
    if (result != LITRYN_OK)
    {
        return result;
    }
    if (outcome == LITRYN_QUANTITY_OVERFLOW)
    {
        return LITRYN_ERROR_LIMIT;
    }
    return outcome == LITRYN_QUANTITY_EVALUATED ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

static litryn_result oracle_units(litryn_quantity q, litryn_layout_unit *out)
{
    if (q.kind != LITRYN_QUANTITY_LENGTH || !litryn_quantity_is_valid(q) ||
        q.as.length.em.numerator)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const bool negative = q.as.length.absolute.negative;
    q.as.length.absolute.negative = false;
    litryn_layout_unit value = 0;
    if (q.as.length.absolute.numerator)
    {
        const litryn_result result = litryn_layout_from_length(q.as.length, &value);
        if (result != LITRYN_OK)
        {
            return result;
        }
    }
    *out = negative ? -value : value;
    return LITRYN_OK;
}

static litryn_quantity oracle_scalar(uint32_t n)
{
    return (litryn_quantity){.kind = LITRYN_QUANTITY_SCALAR, .as.scalar = {n, 1, false}};
}

static litryn_result crop_oracle(const crop_oracle_input *in, uint32_t pixel_width,
                                 uint32_t pixel_height, crop_oracle_result *out)
{
#define ORACLE_TRY(call) \
    do \
    { \
        const litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)
    const uint32_t pixels[2] = {pixel_width, pixel_height};
    litryn_quantity scales[2];
    for (size_t axis = 0; axis < 2; ++axis)
    {
        const litryn_quantity size = {.kind = LITRYN_QUANTITY_LENGTH,
                                      .as.length = in->lengths[axis + 2]};
        ORACLE_TRY(oracle_exact(size, oracle_scalar(in->crop[axis + 2]),
                                LITRYN_AUTHORED_OPERATOR_DIVIDE, &scales[axis]));
    }
    litryn_quantity_order order;
    ORACLE_TRY(litryn_quantity_compare(scales[0], scales[1], &order));
    if (order.outcome != LITRYN_QUANTITY_EVALUATED)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_quantity scale = scales[(in->cover ? order.order < 0 : order.order > 0) ? 1 : 0];
    crop_oracle_result result;
    for (size_t axis = 0; axis < 2; ++axis)
    {
        const litryn_quantity start = {.kind = LITRYN_QUANTITY_LENGTH,
                                       .as.length = in->lengths[axis]};
        const litryn_quantity size = {.kind = LITRYN_QUANTITY_LENGTH,
                                      .as.length = in->lengths[axis + 2]};
        litryn_quantity crop_size, free_space, offset, crop_start, crop_end, pixel_offset,
            full_start, full_size, full_end, frame_end;
        ORACLE_TRY(oracle_exact(scale, oracle_scalar(in->crop[axis + 2]),
                                LITRYN_AUTHORED_OPERATOR_MULTIPLY, &crop_size));
        ORACLE_TRY(oracle_exact(size, crop_size, LITRYN_AUTHORED_OPERATOR_SUBTRACT, &free_space));
        ORACLE_TRY(
            oracle_exact(free_space, oracle_scalar(2), LITRYN_AUTHORED_OPERATOR_DIVIDE, &offset));
        ORACLE_TRY(oracle_exact(start, offset, LITRYN_AUTHORED_OPERATOR_ADD, &crop_start));
        ORACLE_TRY(oracle_exact(crop_start, crop_size, LITRYN_AUTHORED_OPERATOR_ADD, &crop_end));
        ORACLE_TRY(oracle_exact(scale, oracle_scalar(in->crop[axis]),
                                LITRYN_AUTHORED_OPERATOR_MULTIPLY, &pixel_offset));
        ORACLE_TRY(
            oracle_exact(crop_start, pixel_offset, LITRYN_AUTHORED_OPERATOR_SUBTRACT, &full_start));
        ORACLE_TRY(oracle_exact(scale, oracle_scalar(pixels[axis]),
                                LITRYN_AUTHORED_OPERATOR_MULTIPLY, &full_size));
        ORACLE_TRY(oracle_exact(full_start, full_size, LITRYN_AUTHORED_OPERATOR_ADD, &full_end));
        ORACLE_TRY(oracle_exact(start, size, LITRYN_AUTHORED_OPERATOR_ADD, &frame_end));
        ORACLE_TRY(oracle_units(full_start, &result.image[axis]));
        ORACLE_TRY(oracle_units(full_end, &result.image[axis + 2]));
        /* A cover showed the frame; a contain showed the fitted crop. */
        result.window_start[axis] = in->cover ? start : crop_start;
        result.window_end[axis] = in->cover ? frame_end : crop_end;
        ORACLE_TRY(oracle_units(result.window_start[axis], &result.clip[axis]));
        ORACLE_TRY(oracle_units(result.window_end[axis], &result.clip[axis + 2]));
        result.placed_start[axis] = full_start;
        result.placed_size[axis] = full_size;
        if (result.image[axis] >= result.image[axis + 2] ||
            result.clip[axis] >= result.clip[axis + 2])
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    *out = result;
    return LITRYN_OK;
#undef ORACLE_TRY
}

/* Every (frame, pixel crop, fit) the removed crop tests exercised, with its image's pixels. `seen`
 * says where: those that were materialized and compared, and those only ever parsed, whose pixel
 * size the fixture did not state and is taken as the smallest the crop fits in. */
typedef struct crop_case
{
    litryn_quantity_length lengths[4];
    uint32_t pixels[2], crop[4];
    bool cover;
    const char *seen;
} crop_case;

static bool crop_equivalence(void)
{
#define WHOLE(n) inches((n), 1)
#define BOX(x, y, w, h) \
    { \
        WHOLE(x), WHOLE(y), WHOLE(w), WHOLE(h) \
    }
    const litryn_quantity_length half = inches(1, UINT64_C(8589934592));
    const litryn_quantity_length unit = inches(1, UINT64_C(4294967296));
    const crop_case cases[] = {
        {BOX(1, 2, 4, 2), {8, 6}, {2, 1, 4, 4}, false, "page geometry and native scene: contain"},
        {BOX(1, 2, 4, 2), {8, 6}, {2, 1, 4, 4}, true, "page geometry and native scene: cover"},
        {BOX(2, 1, 2, 4), {6, 8}, {1, 2, 4, 4}, false, "page geometry: swapped axes, contain"},
        {BOX(2, 1, 2, 4), {6, 8}, {1, 2, 4, 4}, true, "page geometry: swapped axes, cover"},
        {{half, half, unit, unit}, {1, 1}, {0, 0, 1, 1}, false, "page geometry: half a unit"},
        {{half, half, unit, unit}, {1, 1}, {0, 0, 1, 1}, true, "half a unit, covered"},
        {BOX(1, 1, 4, 4), {2, 2}, {0, 0, 2, 2}, false, "native scene alpha: whole image"},
        {{WHOLE(1), WHOLE(6), inches(1, 48), inches(1, 48)},
         {2, 2},
         {0, 0, 2, 2},
         false,
         "native scene alpha: sample"},
        {{inches(1, 2), WHOLE(6), inches(1, 48), inches(1, 48)},
         {2, 2},
         {0, 0, 2, 2},
         false,
         "native scene alpha: second sample"},
        {BOX(1, 1, 1, 1), {8, 6}, {0, 0, 8, 6}, false, "publishing: image request"},
        {BOX(2, 3, 4, 5), {8, 6}, {2, 1, 4, 3}, true, "publishing: image update"},
        {BOX(0, 0, 1, 1), {1, 1}, {0, 0, 1, 1}, false, "publishing: quota and retention, parsed"},
        {BOX(1, 2, 3, 4), {31, 42}, {1, 2, 30, 40}, false, "publishing: declarations, parsed"},
        {BOX(1, 2, 3, 4), {10, 10}, {0, 0, 10, 10}, false, "publishing: parent page, parsed"},
        {BOX(0, 0, 1, 1), {10, 10}, {0, 0, 10, 10}, false, "publishing: readable edits, parsed"},
        {BOX(1, 1, 2, 2), {8, 6}, {0, 0, 8, 6}, false, "editor and live session, semantics"},
    };
#undef BOX
#undef WHOLE
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        const crop_case *c = &cases[i];
        crop_oracle_input input = {.cover = c->cover};
        memcpy(input.lengths, c->lengths, sizeof(input.lengths));
        memcpy(input.crop, c->crop, sizeof(input.crop));
        crop_oracle_result old;
        CHECK(crop_oracle(&input, c->pixels[0], c->pixels[1], &old) == LITRYN_OK);
        /* The new form: the whole image at its exact place, its width written and its height
         * following, inside a group whose box, clip: bounds, is the window. The window's edges
         * are the group's, each rounded once from its exact value as the oracle's are. */
        const litryn_publishing_resource file = file_of(c->pixels[0], c->pixels[1], 0, 0, 2);
        litryn_publishing_image placed = {.specified = LITRYN_PUBLISHING_IMAGE_WIDTH_SET};
        for (size_t axis = 0; axis < 2; ++axis)
        {
            placed.lengths[axis] = old.placed_start[axis].as.length;
        }
        placed.lengths[2] = old.placed_size[0].as.length;
        litryn_publishing_image_box box;
        const litryn_result status = litryn_publishing_image_materialize(&placed, &file, &box);
        if (status != LITRYN_OK || !same_box(box.image, old.image) || !box.visible)
        {
            fprintf(stderr, "crop case %zu (%s) differs from the oracle\n", i, c->seen);
            return false;
        }
    }
    /* The usual cover crop is a figure picture's, `fit: cover, clip: bounds`, also exactly the
     * oracle's: a cover of the whole image, centered, through its box. */
    const litryn_quantity_length frame[2] = {inches(4, 1), inches(2, 1)};
    const litryn_publishing_resource whole = file_of(8, 6, 0, 0, 2);
    const crop_oracle_input whole_input = {
        .lengths = {inches(0, 1), inches(0, 1), inches(4, 1), inches(2, 1)},
        .crop = {0, 0, 8, 6},
        .cover = true};
    crop_oracle_result old;
    litryn_publishing_image_box box;
    CHECK(crop_oracle(&whole_input, 8, 6, &old) == LITRYN_OK);
    CHECK(litryn_publishing_picture_materialize(frame, &whole, LITRYN_PUBLISHING_FIT_COVER, 4, true,
                                                &box) == LITRYN_OK);
    CHECK(same_box(box.image, old.image) && same_box(box.clip, old.clip));
    /* And a contain of the whole image, `fit: contain`, needs no clip at all. */
    crop_oracle_input contain_input = whole_input;
    contain_input.cover = false;
    CHECK(crop_oracle(&contain_input, 8, 6, &old) == LITRYN_OK);
    CHECK(litryn_publishing_picture_materialize(frame, &whole, LITRYN_PUBLISHING_FIT_CONTAIN, 4,
                                                false, &box) == LITRYN_OK);
    CHECK(same_box(box.image, old.image) && same_box(box.clip, old.clip));
    /* Refusals keep their class: a frame rounding to nothing. */
    const litryn_quantity_length tiny = inches(1, UINT64_C(1099511627776));
    const crop_oracle_input refused = {.lengths = {inches(0, 1), inches(0, 1), tiny, tiny},
                                       .crop = {0, 0, 1, 1}};
    const litryn_quantity_length tiny_box[2] = {tiny, tiny};
    const litryn_publishing_resource one = file_of(1, 1, 0, 0, 2);
    CHECK(crop_oracle(&refused, 1, 1, &old) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_publishing_picture_materialize(tiny_box, &one, LITRYN_PUBLISHING_FIT_CONTAIN, 4,
                                                false, &box) == LITRYN_ERROR_INVALID_ARGUMENT);
    puts("PASS a source-pixel crop is exactly a placed whole image in a clipped group");
    return true;
}

/* A shaped frame's room: the inside of its outline over a line's band, the widest piece,
 * less the inset, within the column; read from a graph as text layout and pagination read it. */
static litryn_publishing *shaped_graph(const char *declarations, const char *frame)
{
    char text[2048];
    int length = snprintf(text, sizeof(text),
                          "%s\\page(p,width:8in,height:10in){\n  \\frame(f,%s)\n}\n"
                          "\\story(s,through:[f]){Text.}\n",
                          declarations, frame);
    if (length <= 0 || (size_t)length >= sizeof(text))
    {
        return NULL;
    }
    litryn_allocator a = litryn_allocator_system();
    litryn_source *source = NULL;
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *syntax = NULL;
    litryn_authored_result *authored = NULL;
    litryn_publishing_report graph = {0};
    if (litryn_source_create(a, text, (size_t)length, &source) == LITRYN_OK &&
        litryn_token_stream_create(a, &tokens) == LITRYN_OK &&
        litryn_syntax_tree_create(a, &syntax) == LITRYN_OK &&
        litryn_token_stream_lex(tokens, source, 1) == LITRYN_OK &&
        litryn_syntax_tree_parse(syntax, source, tokens, 1) == LITRYN_OK &&
        litryn_authored_lower_full(a, source, syntax, (litryn_source_id){1}, &authored) ==
            LITRYN_OK)
    {
        (void)litryn_publishing_build_libraries(a, source, (litryn_source_id){1}, authored, NULL,
                                                NULL, &graph);
    }
    litryn_authored_result_destroy(authored);
    litryn_syntax_tree_destroy(syntax);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(source);
    return graph.outcome == LITRYN_PUBLISHING_READY ? graph.result : NULL;
}

#define IN(n, d) ((litryn_layout_unit)(LITRYN_LAYOUT_ONE_INCH * (n) / (d)))

/* The room's stretches at a band: `count` of them, the first two as given (unused past count). */
static bool room_is(litryn_publishing *graph, size_t column, litryn_layout_unit top,
                    litryn_layout_unit height, size_t count, litryn_layout_unit left,
                    litryn_layout_unit right, litryn_layout_unit left2, litryn_layout_unit right2)
{
    litryn_allocator a = litryn_allocator_system();
    litryn_vector rings;
    CHECK(litryn_vector_init(&rings, a, sizeof(litryn_path_segment),
                             _Alignof(litryn_path_segment)) == LITRYN_OK);
    litryn_layout_unit inset[4] = {-1, -1, -1, -1};
    CHECK(litryn_publishing_frame_outline(graph, 0, &rings, inset) == LITRYN_OK);
    CHECK(inset[0] >= 0 && inset[1] >= 0 && inset[2] >= 0 && inset[3] >= 0);
    litryn_publishing_column_box box;
    CHECK(litryn_publishing_column_materialize(graph, 0, column, &box) == LITRYN_OK);
    litryn_layout_unit got[2 * LITRYN_PUBLISHING_STRETCHES];
    size_t n = SIZE_MAX;
    CHECK(litryn_publishing_room(rings.data, rings.length, inset, box.left, box.right,
                                 box.top + top, box.top + top + height, a, got, &n) == LITRYN_OK);
    litryn_vector_destroy(&rings);
    const litryn_layout_unit want[4] = {left, right, left2, right2};
    bool same = n == count;
    for (size_t i = 0; same && i < 2 * count && i < 4; ++i)
    {
        same = got[i] - box.left == want[i];
    }
    if (!same)
    {
        fprintf(stderr, "room at %lld+%lld: %zu stretches, %lld..%lld, expected %zu %lld..%lld\n",
                (long long)top, (long long)height, n, n ? (long long)(got[0] - box.left) : 0LL,
                n ? (long long)(got[1] - box.left) : 0LL, count, (long long)left, (long long)right);
        return false;
    }
    return true;
}

/* The physical frame chain remains independent of the measure walk. Equal
 * widths can have unequal gutters, and exact widths can differ before rounding. */
static bool thread_columns(void)
{
    static const char *const tail[] = {
        "width:2.5in,columns:2,gutter:0.5in",
        "width:2.25in + 1in / 8589934592,columns:2,gutter:0.25in",
        "width:1in",
        "width:2.25in,columns:2,gutter:0.25in",
    };
    for (size_t i = 0; i < 4; ++i)
    {
        char source[512];
        snprintf(source, sizeof(source),
                 "\\page(other,width:8in,height:10in){\n"
                 "  \\frame(a,x:0in,y:0in,width:2.25in,height:1in,columns:2,gutter:0.25in,"
                 "column-balance:true)\n"
                 "  \\frame(b,x:0in,y:1in,height:1in,%s)\n}\n"
                 "\\story(t,through:[a,b]){Text.}\n"
                 "\\story(u,through:[]){}\n",
                 tail[i]);
        litryn_publishing *g = shaped_graph(source, "x:0in,y:0in,width:4in,height:6in");
        CHECK(g);
        litryn_publishing_view v;
        CHECK(litryn_publishing_get(g, &v) == LITRYN_OK && v.story_count == 3 &&
              v.frame_count == 3);
        const litryn_publishing_thread_columns *c =
            litryn_publishing_story_at(v.order, litryn_publishing_frame_at(v.order, 0).story)
                .columns;
        CHECK(c->status == LITRYN_OK && c->regions == (i == 2 ? 3u : 4u) &&
              c->minimum == (i == 2 ? 1u : 2u) && c->balanced &&
              c->narrowest == LITRYN_LAYOUT_ONE_INCH && c->unequal == (i == 1) &&
              c->uneven_span == (i != 3));
        CHECK(litryn_publishing_next_column_frame(g, 0) == 1 &&
              litryn_publishing_next_column_frame(g, 1) == SIZE_MAX);
        const litryn_publishing_thread_columns *unplaced =
            litryn_publishing_story_at(v.order, 1).columns;
        CHECK(unplaced->status == LITRYN_OK && !unplaced->regions && !unplaced->minimum &&
              !unplaced->narrowest && unplaced->first_baseline == SIZE_MAX);
        litryn_publishing_destroy(g);
    }
    return true;
}

/* An unrepresentable coordinate refuses both kinds of wrap before a bound
 * or an outline can be constructed from the missing graphic. */
static bool refused_wrap(void)
{
    static const char *const modes[] = {"bounds", "outline"};
    for (size_t i = 0; i < 2; ++i)
    {
        char frame[256];
        snprintf(frame, sizeof(frame),
                 "x:0in,y:0in,width:4in,height:6in)\n"
                 "  \\rectangle(x:2147483648in,y:1in,width:1in,height:1in,fill:black,wrap:%s",
                 modes[i]);
        litryn_publishing *g = shaped_graph("", frame);
        CHECK(g);
        if (!i)
        {
            size_t blocks;
            CHECK(litryn_publishing_wraps(g, 0, 0, NULL, 0, &blocks) == LITRYN_ERROR_LIMIT);
        }
        else
        {
            litryn_allocator a = litryn_allocator_system();
            litryn_vector rings;
            litryn_vector outlines;
            CHECK(litryn_vector_init(&rings, a, sizeof(litryn_path_segment),
                                     _Alignof(litryn_path_segment)) == LITRYN_OK);
            CHECK(litryn_vector_init(&outlines, a, sizeof(litryn_publishing_wrap_outline),
                                     _Alignof(litryn_publishing_wrap_outline)) == LITRYN_OK);
            CHECK(litryn_publishing_wrap_outlines(g, 0, 0, &rings, &outlines) ==
                  LITRYN_ERROR_LIMIT);
            CHECK(!rings.length && !outlines.length);
            litryn_vector_destroy(&outlines);
            litryn_vector_destroy(&rings);
        }
        litryn_publishing_destroy(g);
    }
    return true;
}

/* `wrap: outline`: a triangle drawn on the page, its apex at (2in, 1in), its base from
 * (0in, 3in) to (4in, 3in), beside a 4in frame. Across a band the outline blocks its exact extent
 * there (each edge's x at the band's heights), on both sides; grown by a gap the band reaches the
 * apex above it; `left` keeps text only left of it. */
static bool outline_wrap_room(void)
{
    static const char *const sides[] = {"wrap-side:both", "wrap-gap:0.25in,wrap-side:left"};
    for (size_t k = 0; k < 2; ++k)
    {
        char frame[512];
        snprintf(frame, sizeof(frame),
                 "x:0in,y:0in,width:4in,height:6in)\n  \\path(x:2in,y:1in,fill:black,"
                 "wrap:outline,%s){\\to(x: 2in, y: 2in) \\to(x: -2in, y: 2in) \\close}\n"
                 "  \\rectangle(x:7in,y:9in,width:0.1in,height:0.1in,fill:black",
                 sides[k]);
        litryn_publishing *g = shaped_graph("", frame);
        CHECK(g);
        litryn_allocator a = litryn_allocator_system();
        litryn_vector rings, outlines;
        CHECK(litryn_vector_init(&rings, a, sizeof(litryn_path_segment),
                                 _Alignof(litryn_path_segment)) == LITRYN_OK);
        CHECK(litryn_vector_init(&outlines, a, sizeof(litryn_publishing_wrap_outline),
                                 _Alignof(litryn_publishing_wrap_outline)) == LITRYN_OK);
        CHECK(litryn_publishing_wrap_outlines(g, 0, 0, &rings, &outlines) == LITRYN_OK &&
              outlines.length == 1 && rings.length >= 4);
        litryn_publishing_view view;
        CHECK(litryn_publishing_get(g, &view) == LITRYN_OK && view.wrap_sources.outlines &&
              !view.wrap_sources.blocks);
        /* The rectangle has no wrap; a bounds block is none of these. */
        size_t blocks = 99;
        CHECK(litryn_publishing_wraps(g, 0, 0, NULL, 0, &blocks) == LITRYN_OK && blocks == 0);
        litryn_layout_unit room[2 * LITRYN_PUBLISHING_STRETCHES] = {0, IN(4, 1)};
        size_t n = 1;
        CHECK(litryn_publishing_outline_cut(rings.data, outlines.data, 1, 0, IN(4, 1), IN(1, 1),
                                            IN(5, 4), litryn_allocator_system(), room,
                                            &n) == LITRYN_OK);
        if (!k)
        {
            /* Between 1.75in and 2.25in at heights 1in to 1.25in. */
            CHECK(n == 2 && room[0] == 0 && room[1] == IN(7, 4) && room[2] == IN(9, 4) &&
                  room[3] == IN(4, 1));
            /* Below the base, and above the apex: the whole column. */
            room[0] = 0;
            room[1] = IN(4, 1);
            n = 1;
            CHECK(litryn_publishing_outline_cut(rings.data, outlines.data, 1, 0, IN(4, 1), IN(3, 1),
                                                IN(1, 4), litryn_allocator_system(), room,
                                                &n) == LITRYN_OK &&
                  n == 1 && room[1] == IN(4, 1));
            n = 1;
            CHECK(litryn_publishing_outline_cut(rings.data, outlines.data, 1, 0, IN(4, 1), IN(1, 2),
                                                IN(1, 2), litryn_allocator_system(), room,
                                                &n) == LITRYN_OK &&
                  n == 1 && room[0] == 0 && room[1] == IN(4, 1));
            /* Wide at the base: both sides narrower than a quarter, no room. */
            n = 1;
            CHECK(litryn_publishing_outline_cut(rings.data, outlines.data, 1, 0, IN(4, 1),
                                                IN(11, 4), IN(1, 4), litryn_allocator_system(),
                                                room, &n) == LITRYN_OK &&
                  n == 0);
        }
        else
        {
            /* Grown by a quarter inch, the band meets the outline from 0.75in to 1.5in: its
             * extent 1.5in to 2.5in, less the gap 1.25in, and all right of it is blocked. */
            CHECK(n == 1 && room[0] == 0 && room[1] == IN(5, 4));
        }
        litryn_vector_destroy(&rings);
        litryn_vector_destroy(&outlines);
        litryn_publishing_destroy(g);
    }
    puts("PASS outline wraps: an outline blocks its exact extent across a band, grown by its gap, "
         "on its side");
    return true;
}

/* The graph of `text` with "i.png" an 8 by 6 pixel PNG of `colour_type` (6, with alpha, or 2)
 * and, when `spans`, the alpha outline its host traced. */
static litryn_publishing *file_graph(const char *text, const char *path, const void *file,
                                     size_t length, const uint32_t *spans, size_t rows,
                                     litryn_publishing_hint *hint)
{
    litryn_allocator a = litryn_allocator_system();
    litryn_library_bank *bank = NULL;
    litryn_source *source = NULL;
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *syntax = NULL;
    litryn_authored_result *authored = NULL;
    litryn_publishing_report graph = {0};
    if (litryn_library_bank_create(a, &bank) == LITRYN_OK &&
        litryn_library_bank_supply_image(bank, path, file, length, spans, rows) == LITRYN_OK &&
        litryn_source_create(a, text, strlen(text), &source) == LITRYN_OK &&
        litryn_token_stream_create(a, &tokens) == LITRYN_OK &&
        litryn_syntax_tree_create(a, &syntax) == LITRYN_OK &&
        litryn_token_stream_lex(tokens, source, 1) == LITRYN_OK &&
        litryn_syntax_tree_parse(syntax, source, tokens, 1) == LITRYN_OK &&
        litryn_authored_lower_full(a, source, syntax, (litryn_source_id){1}, &authored) ==
            LITRYN_OK)
    {
        (void)litryn_publishing_build_libraries(a, source, (litryn_source_id){1}, authored, NULL,
                                                bank, &graph);
    }
    litryn_authored_result_destroy(authored);
    litryn_syntax_tree_destroy(syntax);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(source);
    litryn_library_bank_destroy(bank);
    /* A problem that stands in is reported as the refusal it is (LANGUAGE "Problems and their
     * stand-ins"): these cases check each problem. */
    litryn_publishing_view view;
    if (graph.result && litryn_publishing_get(graph.result, &view) == LITRYN_OK &&
        view.problem_count)
    {
        graph.outcome = view.problems[0].outcome;
        graph.hint = view.problems[0].hint;
    }
    if (hint)
    {
        *hint = graph.hint;
    }
    if (graph.outcome != LITRYN_PUBLISHING_READY)
    {
        litryn_publishing_report_destroy(&graph);
        return NULL;
    }
    return graph.result;
}

static litryn_publishing *image_graph(const char *text, unsigned colour_type,
                                      const uint32_t spans[12])
{
    unsigned char png[PNG_FIXTURE_BYTES];
    const size_t length = png_fixture(8, 6, 0, 0, 2, png);
    png[8 + 8 + 9] = (unsigned char)colour_type;
    return file_graph(text, "i.png", png, length, spans, spans ? 6 : 0, NULL);
}

/* The stretches one outline wrap leaves across a band of an 8in column: `count`, the first two. */
static bool cut_is(const litryn_vector *rings, const litryn_vector *outlines,
                   litryn_layout_unit top, litryn_layout_unit height, size_t count,
                   litryn_layout_unit l0, litryn_layout_unit r0, litryn_layout_unit l1,
                   litryn_layout_unit r1)
{
    litryn_layout_unit room[2 * LITRYN_PUBLISHING_STRETCHES] = {0, IN(8, 1)};
    size_t n = 1;
    CHECK(litryn_publishing_outline_cut(rings->data, outlines->data, outlines->length, 0, IN(8, 1),
                                        top, top + height, litryn_allocator_system(), room,
                                        &n) == LITRYN_OK);
    const litryn_layout_unit want[4] = {l0, r0, l1, r1};
    bool same = n == count;
    for (size_t i = 0; same && i < 2 * count; ++i)
    {
        same = room[i] == want[i];
    }
    if (!same)
    {
        fprintf(stderr, "cut at %lld: %zu stretches %lld..%lld %lld..%lld\n", (long long)top, n,
                (long long)room[0], (long long)room[1], (long long)room[2], (long long)room[3]);
    }
    return same;
}

/* `wrap: outline` on a picture (LANGUAGE §5): a PNG with alpha wraps the outer span of each
 * row's visible pixels as its host traced them (rows 1 and 2 columns 2 to 5, row 3 columns 1 to
 * 7, row 5 column 3; rows 0 and 4 clear), 4in wide at (2in, 1in), so half-inch pixels; one without
 * alpha wraps its rectangle; a transparent picture whose host traced nothing has no outline to
 * read. */
static bool image_outline_wrap(void)
{
    static const uint32_t spans[12] = {0, 0, 2, 5, 2, 5, 1, 7, 0, 0, 3, 4};
    const char *text = "\\page(p,width:8in,height:10in){\n"
                       "  \\frame(f,x:0in,y:0in,width:8in,height:10in)\n"
                       "  \\image(\"i.png\",x:2in,y:1in,width:4in,wrap:outline,wrap-side:both)\n"
                       "}\n\\story(s,through:[f]){Text.}\n";
    /* The same picture in a group wrapping its outline: the group's is its picture's. */
    const char *grouped = "\\page(p,width:8in,height:10in){\n"
                          "  \\frame(f,x:0in,y:0in,width:8in,height:10in)\n"
                          "  \\group(wrap:outline,wrap-side:both){\\image(\"i.png\",x:2in,y:1in,"
                          "width:4in)}\n}\n\\story(s,through:[f]){Text.}\n";
    litryn_allocator a = litryn_allocator_system();
    for (unsigned k = 0; k < 4; ++k)
    {
        litryn_publishing *g =
            image_graph(k == 3 ? grouped : text, k == 1 ? 2 : 6, k == 2 ? NULL : spans);
        CHECK(g);
        litryn_vector rings, outlines;
        CHECK(litryn_vector_init(&rings, a, sizeof(litryn_path_segment),
                                 _Alignof(litryn_path_segment)) == LITRYN_OK);
        CHECK(litryn_vector_init(&outlines, a, sizeof(litryn_publishing_wrap_outline),
                                 _Alignof(litryn_publishing_wrap_outline)) == LITRYN_OK);
        const litryn_result r = litryn_publishing_wrap_outlines(g, 0, 0, &rings, &outlines);
        if (k == 2)
        {
            CHECK(r == LITRYN_ERROR_INVALID_ARGUMENT);
        }
        else
        {
            CHECK(r == LITRYN_OK && outlines.length == 1);
        }
        if (k == 0 || k == 3)
        {
            /* Two rings (rows 1 to 3, row 5), each edge on the half-inch grid. */
            CHECK(rings.length == 9 + 5);
            CHECK(
                cut_is(&rings, &outlines, IN(7, 4), IN(1, 4), 2, 0, IN(3, 1), IN(9, 2), IN(8, 1)));
            CHECK(cut_is(&rings, &outlines, IN(21, 8), IN(1, 4), 2, 0, IN(5, 2), IN(11, 2),
                         IN(8, 1)));
            CHECK(cut_is(&rings, &outlines, IN(25, 8), IN(1, 4), 1, 0, IN(8, 1), 0, 0));
            CHECK(
                cut_is(&rings, &outlines, IN(29, 8), IN(1, 4), 2, 0, IN(7, 2), IN(4, 1), IN(8, 1)));
            CHECK(cut_is(&rings, &outlines, IN(9, 8), IN(1, 4), 1, 0, IN(8, 1), 0, 0));
        }
        else if (k == 1)
        {
            /* No alpha: the picture's rectangle, 4in by 3in. */
            CHECK(rings.length == 5);
            CHECK(
                cut_is(&rings, &outlines, IN(9, 8), IN(1, 4), 2, 0, IN(2, 1), IN(6, 1), IN(8, 1)));
            CHECK(cut_is(&rings, &outlines, IN(33, 8), IN(1, 4), 1, 0, IN(8, 1), 0, 0));
        }
        litryn_vector_destroy(&rings);
        litryn_vector_destroy(&outlines);
        litryn_publishing_destroy(g);
    }
    /* A 7 by 5 picture 1in wide: pixel edges at sevenths of an inch, off the layout grid, are
     * rounded outward, so its first row's visible span, columns 1 to 6, blocks from the floor of
     * 2in + 1/7in to the ceiling of 2in + 6/7in. */
    {
        static const uint32_t seventh[10] = {1, 6, 0, 7, 2, 3, 0, 0, 3, 5};
        unsigned char png[PNG_FIXTURE_BYTES];
        const size_t length = png_fixture(7, 5, 0, 0, 2, png);
        const char *small = "\\page(p,width:8in,height:10in){\n"
                            "  \\frame(f,x:0in,y:0in,width:8in,height:10in)\n"
                            "  \\image(\"i.png\",x:2in,y:1in,width:1in,wrap:outline,"
                            "wrap-side:both)\n}\n\\story(s,through:[f]){Text.}\n";
        litryn_publishing *g = file_graph(small, "i.png", png, length, seventh, 5, NULL);
        CHECK(g);
        litryn_vector rings, outlines;
        CHECK(litryn_vector_init(&rings, a, sizeof(litryn_path_segment),
                                 _Alignof(litryn_path_segment)) == LITRYN_OK);
        CHECK(litryn_vector_init(&outlines, a, sizeof(litryn_publishing_wrap_outline),
                                 _Alignof(litryn_publishing_wrap_outline)) == LITRYN_OK);
        CHECK(litryn_publishing_wrap_outlines(g, 0, 0, &rings, &outlines) == LITRYN_OK &&
              outlines.length == 1);
        const int64_t inch = LITRYN_LAYOUT_ONE_INCH;
        /* Row 0 is [1in, 1in + 1/7in): a band inside it. */
        CHECK(cut_is(&rings, &outlines, IN(1, 1) + 2, inch / 7 - 4, 2, 0, IN(2, 1) + inch / 7,
                     IN(2, 1) + (6 * inch + 6) / 7, IN(8, 1)));
        /* Row 2 is [1in + 2/7in, 1in + 3/7in), columns 2 to 3. */
        CHECK(cut_is(&rings, &outlines, IN(1, 1) + (2 * inch + 6) / 7 + 2, inch / 7 - 4, 2, 0,
                     IN(2, 1) + 2 * inch / 7, IN(2, 1) + (3 * inch + 6) / 7, IN(8, 1)));
        litryn_vector_destroy(&rings);
        litryn_vector_destroy(&outlines);
        litryn_publishing_destroy(g);
    }
    /* Other bytes at the path drop the outline traced from the first. */
    litryn_library_bank *bank = NULL;
    unsigned char png[PNG_FIXTURE_BYTES];
    const size_t length = png_fixture(8, 6, 0, 0, 2, png);
    litryn_library_asset asset;
    CHECK(litryn_library_bank_create(a, &bank) == LITRYN_OK &&
          litryn_library_bank_supply_image(bank, "i.png", png, length, spans, 6) == LITRYN_OK &&
          litryn_library_bank_asset(bank, "i.png", &asset) && asset.outline &&
          asset.outline_rows == 6);
    png[8 + 8 + 9] = 2;
    CHECK(litryn_library_bank_supply_asset(bank, "i.png", png, length) == LITRYN_OK &&
          litryn_library_bank_asset(bank, "i.png", &asset) && !asset.outline);
    CHECK(litryn_library_bank_supply_outline(bank, "j.png", spans, 6) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_library_bank_destroy(bank);
    /* An SVG's drawing is no outline yet: refused where written (3158). */
    static const char svg[] = "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"96\" "
                              "height=\"48\"><rect width=\"96\" height=\"48\"/></svg>";
    char drawn[512];
    snprintf(drawn, sizeof(drawn), "%s", text);
    memcpy(strstr(drawn, "i.png"), "i.svg", 5);
    litryn_publishing_hint hint = LITRYN_PUBLISHING_HINT_NONE;
    CHECK(!file_graph(drawn, "i.svg", svg, sizeof(svg) - 1, NULL, 0, &hint) &&
          hint == LITRYN_PUBLISHING_HINT_WRAP_OUTLINE);
    puts("PASS image outline wraps: a picture's alpha outline as traced, row spans on its pixel "
         "grid; its rectangle with no alpha");
    return true;
}

/* a * b as two 64-bit words, by 32-bit halves: the test's own wide product. */
static void wide(uint64_t a, uint64_t b, uint64_t *high, uint64_t *low)
{
    const uint64_t a0 = a & 0xffffffffu, a1 = a >> 32, b0 = b & 0xffffffffu, b1 = b >> 32;
    const uint64_t m = (a0 * b0 >> 32) + (a0 * b1 & 0xffffffffu) + (a1 * b0 & 0xffffffffu);
    *low = (m << 32) | (a0 * b0 & 0xffffffffu);
    *high = a1 * b1 + (a0 * b1 >> 32) + (a1 * b0 >> 32) + (m >> 32);
}

/* (h, l) <= (H, L) as 128-bit numbers. */
static bool not_above(uint64_t h, uint64_t l, uint64_t H, uint64_t L)
{
    return h < H || (h == H && l <= L);
}

/* Text on a path's arithmetic: a chord's length is the floor of the
 * exact root of (dx^2 + dy^2) * 2^32, so under 2^-32 inch short, across the grid's range; a place
 * along chords is the chord holding it (the later at a vertex), followed on before the start and
 * past the end, its direction reversed when read backwards; an open path keeps its order with no
 * closing edge, a closed one its close, and a second subpath is refused. */
static bool path_arithmetic(void)
{
    static const int64_t deltas[][2] = {{3, 4},
                                        {1, 0},
                                        {0, -7},
                                        {1, 1},
                                        {-12345, 6789},
                                        {(INT64_C(1) << 29), (INT64_C(1) << 29)},
                                        {-(INT64_C(1) << 29), 1},
                                        {65535, 65537}};
    for (size_t i = 0; i < sizeof(deltas) / sizeof(deltas[0]); ++i)
    {
        int64_t r = -1;
        CHECK(litryn_path_chord_length(deltas[i][0], deltas[i][1], &r) == LITRYN_OK && r >= 0);
        const uint64_t ax = (uint64_t)(deltas[i][0] < 0 ? -deltas[i][0] : deltas[i][0]);
        const uint64_t ay = (uint64_t)(deltas[i][1] < 0 ? -deltas[i][1] : deltas[i][1]);
        const uint64_t n = ax * ax + ay * ay;
        uint64_t h, l, h1, l1;
        wide((uint64_t)r, (uint64_t)r, &h, &l);
        wide((uint64_t)r + 1, (uint64_t)r + 1, &h1, &l1);
        /* r^2 <= n 2^32 < (r + 1)^2: r is the floor, under one unit (2^-32 inch) short. */
        CHECK(not_above(h, l, n >> 32, n << 32) && !not_above(h1, l1, n >> 32, n << 32));
    }
    int64_t r = 0;
    CHECK(litryn_path_chord_length(3, 4, &r) == LITRYN_OK && r == INT64_C(5) << 16);
    CHECK(litryn_path_chord_length((INT64_C(1) << 31), 0, &r) == LITRYN_ERROR_INVALID_ARGUMENT);

    /* Two chords: (0,0) to (3in,4in), 5in, then on to (3in,10in), 6in. */
    const int64_t in = INT64_C(1) << 32;
    const litryn_path_segment segments[] = {
        {.verb = LITRYN_PATH_MOVE, .x = {0}, .y = {0}},
        {.verb = LITRYN_PATH_LINE, .x = {3 * in}, .y = {4 * in}},
        {.verb = LITRYN_PATH_LINE, .x = {3 * in}, .y = {10 * in}}};
    litryn_vector chords;
    CHECK(litryn_vector_init(&chords, litryn_allocator_system(), sizeof(litryn_path_chord),
                             _Alignof(litryn_path_chord)) == LITRYN_OK);
    int64_t length = 0;
    bool closed = true;
    CHECK(litryn_path_chords(segments, 3, 64, in, 2 * in, &chords, &length, &closed) == LITRYN_OK &&
          chords.length == 2 && !closed && length == 11 * in);
    const litryn_path_chord *c = chords.data;
    CHECK(c[0].x0 == in && c[0].y0 == 2 * in && c[1].start == 5 * in && c[1].length == 6 * in);
    int64_t place[2], turn[2];
    /* Halfway along the first chord, turned to (3/5, 4/5). */
    CHECK(litryn_path_place(c, 2, 5 * in / 2, false, place, turn) == LITRYN_OK &&
          place[0] == in + 3 * in / 2 && place[1] == 2 * in + 2 * in && turn[0] == 3 * in / 5 &&
          turn[1] == 4 * in / 5);
    /* At the vertex: the later chord, straight down. */
    CHECK(litryn_path_place(c, 2, 5 * in, false, place, turn) == LITRYN_OK && place[0] == 4 * in &&
          place[1] == 6 * in && turn[0] == 0 && turn[1] == in);
    /* Before the start: the first chord followed back; past the end, the last followed on. */
    CHECK(litryn_path_place(c, 2, -5 * in, false, place, turn) == LITRYN_OK &&
          place[0] == in - 3 * in && place[1] == 2 * in - 4 * in);
    CHECK(litryn_path_place(c, 2, 13 * in, true, place, turn) == LITRYN_OK && place[0] == 4 * in &&
          place[1] == 14 * in && turn[0] == 0 && turn[1] == -in);
    /* Closed: the close is a chord; a second subpath, or anything after the close, refused. */
    const litryn_path_segment shut[] = {{.verb = LITRYN_PATH_LINE, .x = {in}, .y = {0}},
                                        {.verb = LITRYN_PATH_LINE, .x = {in}, .y = {in}},
                                        {.verb = LITRYN_PATH_CLOSE}};
    chords.length = 0;
    CHECK(litryn_path_chords(shut, 3, 64, 0, 0, &chords, &length, &closed) == LITRYN_OK &&
          chords.length == 3 && closed);
    int64_t diagonal = 0;
    CHECK(litryn_path_chord_length(INT64_C(1) << 16, INT64_C(1) << 16, &diagonal) == LITRYN_OK &&
          length == 2 * in + diagonal);
    const litryn_path_segment two[] = {{.verb = LITRYN_PATH_LINE, .x = {in}, .y = {0}},
                                       {.verb = LITRYN_PATH_MOVE, .x = {0}, .y = {in}},
                                       {.verb = LITRYN_PATH_LINE, .x = {in}, .y = {in}}};
    chords.length = 0;
    CHECK(litryn_path_chords(two, 3, 64, 0, 0, &chords, &length, &closed) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          chords.length == 0);
    const litryn_path_segment after[] = {{.verb = LITRYN_PATH_LINE, .x = {in}, .y = {0}},
                                         {.verb = LITRYN_PATH_CLOSE},
                                         {.verb = LITRYN_PATH_LINE, .x = {0}, .y = {in}}};
    CHECK(litryn_path_chords(after, 3, 64, 0, 0, &chords, &length, &closed) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_vector_destroy(&chords);
    puts("PASS path arithmetic: chord lengths the floor of the exact root, places along chords "
         "and past their ends, open and closed paths, one subpath");
    return true;
}

static bool shaped_room(void)
{
    /* A triangle 4in across its base, 2in high: at a band its room is its narrower end. */
    litryn_publishing *g =
        shaped_graph("\\let(tri: \\path{\\to(x: 2in, y: 2in) \\to(x: -2in, y: 2in) \\close})\n",
                     "x:3in,y:1in,shape:tri");
    CHECK(g);
    litryn_publishing_view view;
    CHECK(litryn_publishing_get(g, &view) == LITRYN_OK &&
          litryn_publishing_story_at(view.order, litryn_publishing_frame_at(view.order, 0).story)
              .columns->shaped &&
          !view.wrap_sources.blocks && !view.wrap_sources.outlines);
    CHECK(bounds_equal_reference(g, litryn_publishing_frame_at(view.order, 0).definition, 0));
    /* The box is the bounds: from x 1in, the apex at 2in across it. A stretch narrower than a
     * quarter of the column (1in) is no room. */
    CHECK(room_is(g, 0, IN(1, 1), IN(1, 2), 1, IN(1, 1), IN(3, 1), 0, 0));
    CHECK(room_is(g, 0, IN(1, 2), IN(1, 4), 1, IN(3, 2), IN(5, 2), 0, 0)); /* Just a quarter. */
    CHECK(room_is(g, 0, IN(1, 4), IN(1, 4), 0, 0, 0, 0, 0));               /* Narrower. */
    CHECK(room_is(g, 0, 0, IN(1, 4), 0, 0, 0, 0, 0));        /* At the apex, no width. */
    CHECK(room_is(g, 0, IN(2, 1), IN(1, 4), 0, 0, 0, 0, 0)); /* Below it. */
    litryn_publishing_destroy(g);
    /* A U-shape: across the notch two stretches, left to right (S2: text on both sides). */
    g = shaped_graph("\\let(cup: \\path{\\to(x: 4in, y: 0in) \\to(x: 4in, y: 3in) "
                     "\\to(x: 0in, y: 3in) \\to(x: 0in, y: 0in) \\to(x: 1in, y: 0in) "
                     "\\to(x: 1in, y: 1in) \\to(x: 2in, y: 1in) \\to(x: 2in, y: 0in) "
                     "\\close})\n",
                     "x:1in,y:1in,shape:cup");
    CHECK(g);
    CHECK(room_is(g, 0, 0, IN(1, 2), 2, 0, IN(1, 1), IN(2, 1), IN(4, 1)));
    CHECK(room_is(g, 0, IN(1, 2), IN(1, 1), 2, 0, IN(1, 1), IN(2, 1), IN(4, 1))); /* The notch. */
    CHECK(room_is(g, 0, IN(1, 1), IN(1, 2), 1, 0, IN(4, 1), 0, 0));               /* Below it. */
    litryn_publishing_destroy(g);
    /* A rectangle call in two columns with an inset: each column's piece, kept from the outline
     * on every side. */
    g = shaped_graph("", "x:1in,y:1in,shape:\\rectangle(width: 4in, height: 2in),columns:2,"
                         "gutter:0in,inset:0.25in");
    CHECK(g);
    CHECK(room_is(g, 0, 0, IN(1, 4), 1, 0, IN(7, 4), 0, 0));
    CHECK(room_is(g, 1, IN(1, 2), IN(1, 4), 1, 0, IN(7, 4), 0, 0));
    CHECK(room_is(g, 0, IN(5, 4), IN(1, 4), 1, 0, IN(7, 4), 0, 0));
    CHECK(room_is(g, 0, IN(5, 4), IN(1, 2), 0, 0, 0, 0, 0)); /* Into the bottom inset. */
    litryn_publishing_destroy(g);
    /* By edge: one side's alone narrows the first column, the bottom's alone ends the last line. */
    g = shaped_graph("", "x:1in,y:1in,shape:\\rectangle(width: 4in, height: 2in),columns:2,"
                         "gutter:0in,inset:(left: 0.5in, bottom: 0.25in)");
    CHECK(g);
    CHECK(room_is(g, 0, 0, IN(1, 4), 1, 0, IN(7, 4), 0, 0));
    CHECK(room_is(g, 1, 0, IN(1, 4), 1, 0, IN(7, 4), 0, 0));
    CHECK(room_is(g, 0, IN(3, 2), IN(1, 4), 1, 0, IN(7, 4), 0, 0));
    CHECK(room_is(g, 0, IN(3, 2), IN(1, 2), 0, 0, 0, 0, 0));
    litryn_publishing_destroy(g);
    puts("PASS shaped frame room: bands of a triangle, a notch's two stretches, columns and inset");
    return true;
}

int main(void)
{
    return image_placement() && crop_equivalence() && graphic_geometry() && geometry() &&
                   paper_limits() && decoration_wraps() && decoration_cycles() &&
                   sparse_text_places() && repeated_artwork_text() && publishing_columns() &&
                   flow_columns() && thread_columns() && shaped_room() && refused_wrap() &&
                   outline_wrap_room() && image_outline_wrap() && path_arithmetic() &&
                   texts_on_their_own_pages()
               ? 0
               : 1;
}
