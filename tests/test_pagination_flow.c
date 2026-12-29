/* A story's text in its frames' columns (pagination_flow.c), on literal places: no composer made
 * them, so each case states where every line goes. */
#include "block_geometry_fixture.h"
#include "pagination.h"

#define UNIT "in/4294967296"

enum
{
    MOST_LINES = 24,
    MOST_COLUMNS = 16,
    LINE = 20,    /* A line's height, */
    ASCENT = 12,  /* and its baseline below its top. */
    NOWHERE = 999 /* A column no thread here has. */
};

/* A text set in one paragraph, down to its block layout, which no flow writes to. */
typedef struct text
{
    setup s;
    litryn_line_compose_view view;
    uint64_t before;
    backend b;
    litryn_line_compose_report composed;
    chain c;
    litryn_block_layout_report blocks;
} text;

/* `source` in `lines` lines: its own, or broken once at `boundary` where that is given. */
static bool text_of(text *t, const char *source, size_t boundary, size_t lines)
{
    *t = (text){0};
    CHECK(prepare(&t->s, source, 0, &t->b, LITRYN_TYPESETTING_LTR));
    CHECK(boundary ? planned(&t->s, &t->b, boundary, 100, &t->composed, &t->view)
                   : compose(&t->s, &t->b, 100, &t->composed, &t->view));
    CHECK(t->view.line_count == lines && derive(t->composed.result, false, &t->c));
    const litryn_block_layout_request request = {.geometry = t->c.g.result};
    CHECK(litryn_block_layout_build(litryn_allocator_system(), &request, &t->blocks) == LITRYN_OK);
    t->before = lower_snapshot(&t->view, &t->c);
    return true;
}

static bool text_make(text *t, size_t lines)
{
    char source[MOST_LINES * 16] = "a";
    for (size_t i = 1; i < lines; ++i)
    {
        strcat(source, "\\newline()a");
    }
    return text_of(t, source, 0, lines);
}

static bool text_drop(text *t)
{
    CHECK(t->before == lower_snapshot(&t->view, &t->c));
    litryn_block_layout_destroy(t->blocks.result);
    release(&t->c);
    litryn_line_compose_destroy(t->composed.result);
    cleanup(&t->s);
    return true;
}

static bool graph(const char *document, litryn_publishing_report *model)
{
    fixture f;
    CHECK(create(&f, document, 0));
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, model) == LITRYN_OK &&
          model->result);
    destroy(&f);
    return true;
}

/* What narrows a column's lines between `top` and `bottom` below its top. */
typedef struct narrow_stretch
{
    size_t column;
    litryn_layout_unit top, bottom;
} narrow_stretch;

/* Where composition would have set each line, and the end of each column's last table row; the
 * frames whose lines cannot be moved, a bit for each of the graph's; how often each line was asked
 * for. The first `text` lines may go on past column `thread`, where they have no place. */
typedef struct places
{
    litryn_publishing_flow_position at[MOST_LINES];
    litryn_layout_unit row_end[MOST_COLUMNS];
    unsigned fixed;
    size_t *reads;
    size_t text, thread;
    /* With `edged`, the column edge each line goes to, and stretches of columns no line may be
     * moved from, to or past. */
    bool edged;
    litryn_publishing_flow_edge edges[MOST_LINES];
    narrow_stretch narrow[2];
} places;

static litryn_publishing_flow_position place_at(const void *user, size_t line)
{
    const places *p = user;
    if (p->reads)
    {
        ++p->reads[line];
    }
    litryn_publishing_flow_position at = p->at[line];
    at.column = line < p->text && at.column >= p->thread ? NOWHERE : at.column;
    return at;
}

static litryn_layout_unit row_end(const void *user, size_t line)
{
    const places *p = user;
    return p->row_end[p->at[line].column];
}

static litryn_publishing_flow_edge edge_at(const void *user, size_t line)
{
    const places *p = user;
    return p->edges[line];
}

static litryn_result clear_at(const void *mover, size_t column, litryn_layout_unit top,
                              litryn_layout_unit height, bool *clear)
{
    const places *p = mover;
    *clear = true;
    for (size_t k = 0; k < 2; ++k)
    {
        const narrow_stretch *n = &p->narrow[k];
        *clear &= n->column != column || n->bottom <= top || n->top >= top + height;
    }
    return LITRYN_OK;
}

/* Asked once of each frame that holds lines and is not set at the top; one with an object at a
 * column's edge cannot be. */
static litryn_result may_move(const void *mover, const litryn_publishing_flow_column *columns,
                              size_t from, size_t end, bool *may)
{
    const places *p = mover;
    bool one = true;
    size_t lines = 0;
    for (size_t k = from; k < end; ++k)
    {
        one &= columns[k].vertical_align && columns[k].box.frame == columns[from].box.frame;
        lines += columns[k].line_count;
    }
    *may = !(p->fixed >> columns[from].box.frame & 1u);
    for (size_t k = from; k < end; ++k)
    {
        for (size_t i = 0; i < columns[k].line_count; ++i)
        {
            *may &= !p->edged || !p->edges[columns[k].first_line + i].edge;
        }
    }
    return one && lines ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

static litryn_publishing_flow_plan plan_of(const places *p, size_t lines)
{
    return (litryn_publishing_flow_plan){.position_at = place_at,
                                         .row_end_at = row_end,
                                         .edge_at = p->edged ? edge_at : NULL,
                                         .clear_at = p->edged ? clear_at : NULL,
                                         .user = p,
                                         .may_move = may_move,
                                         .mover = p,
                                         .line_count = lines,
                                         .text_lines = lines};
}

typedef struct built
{
    litryn_publishing_flow_result *flow;
    litryn_publishing_flow_view view;
    litryn_publishing_flow_lines lines;
} built;

static bool build(const litryn_publishing_flow_request *q, built *out)
{
    CHECK(litryn_publishing_flow_build(litryn_allocator_system(), q, &out->flow) == LITRYN_OK &&
          litryn_publishing_flow_get(out->flow, &out->view) == LITRYN_OK &&
          litryn_publishing_flow_read(out->flow, &out->lines) == LITRYN_OK);
    return true;
}

/* A line's column and box, and its top. */
typedef struct seen
{
    size_t column;
    litryn_layout_unit block_start, left, top, right, bottom;
    bool lane;
} seen;

static bool stands(built *b, size_t line, seen x)
{
    const litryn_publishing_flow_line l = litryn_publishing_flow_line_at(&b->lines, line);
    CHECK(l.input_line == line && l.column == x.column && l.lane == x.lane);
    CHECK(l.block_start == x.block_start && l.left == x.left && l.top == x.top &&
          l.right == x.right && l.bottom == x.bottom);
    CHECK(l.baseline == l.block_start + ASCENT && l.block_end == l.block_start + LINE);
    return true;
}

static bool unplaced(built *b, size_t line)
{
    const litryn_publishing_flow_line l = litryn_publishing_flow_line_at(&b->lines, line);
    CHECK(l.input_line == line && l.column == SIZE_MAX && !l.lane && !l.block_start &&
          !l.baseline && !l.block_end && !l.left && !l.top && !l.right && !l.bottom);
    return true;
}

static bool holds(const built *b, size_t column, size_t first, size_t count)
{
    CHECK(b->view.columns[column].first_line == first &&
          b->view.columns[column].line_count == count);
    return true;
}

/* Two columns 100 wide and 100 high at (10, 20) of the second page, then one 50 wide and 40 high
 * at (300, 200) of the first; a story in no frame. */
static const char two_frames[] = "\\page(p1,width:1in,height:1in,bleed:0in){\n"
                                 "  \\frame(b,x:300" UNIT ",y:200" UNIT ",width:50" UNIT
                                 ",height:40" UNIT ",inset:0in,gutter:0in,columns:1)\n}\n"
                                 "\\page(p2,width:1in,height:1in,bleed:0in){\n"
                                 "  \\frame(a,x:10" UNIT ",y:20" UNIT ",width:200" UNIT
                                 ",height:100" UNIT ",inset:0in,gutter:0in,columns:2)\n}\n"
                                 "\\story(s,through:[a,b]){}\n\\story(unplaced,through:[]){}\n";

/* Each line where it was set, in its column's box or its own stretch of it, in any order; the
 * lines no column holds; refusals and failures, which leave the result as it was. */
static bool lines_and_columns(void)
{
    litryn_publishing_report model;
    text t;
    CHECK(graph(two_frames, &model) && text_make(&t, 7));
    places p = {.at = {{.block_start = -3},
                       {.block_start = 20},
                       {.block_start = 45, .left = 10, .right = 60},
                       {.column = 1, .right = 45, .lane = true, .bottom = 40},
                       {.column = 1, .left = 55, .right = 100, .lane = true, .bottom = 40},
                       {.column = 2, .block_start = 7},
                       {.column = NOWHERE, .block_start = 1}}};
    litryn_publishing_flow_plan plan = plan_of(&p, 7);
    plan.lanes = true;
    litryn_publishing_flow_request q = {
        .publishing = model.result, .layout = t.blocks.result, .plan = &plan};
    built b;
    CHECK(build(&q, &b));
    const litryn_publishing_flow_view *v = &b.view;
    CHECK(v->column_count == 3 && v->line_count == 7 && v->placed_lines == 6 && v->overset &&
          v->lanes && !v->realigned && !v->followed && v->grown == -1 && v->sought == 3 &&
          v->layout == t.blocks.result && v->publishing == model.result);
    CHECK(v->columns[0].box.frame == 1 && v->columns[0].box.page == 1 &&
          v->columns[1].box.column == 1 && v->columns[2].box.frame == 0 &&
          v->columns[2].box.page == 0);
    CHECK(holds(&b, 0, 0, 3) && holds(&b, 1, 3, 2) && holds(&b, 2, 5, 1));
    static const seen at[6] = {
        {0, 17, 10, 20, 110, 120, false}, {0, 40, 10, 20, 110, 120, false},
        {0, 65, 20, 20, 70, 120, false},  {1, 20, 110, 20, 155, 60, true},
        {1, 20, 165, 20, 210, 60, true},  {2, 207, 300, 200, 350, 240, false}};
    static const size_t order[7] = {6, 0, 5, 2, 2, 4, 1};
    for (size_t i = 0; i < 14; ++i)
    {
        const size_t line = i < 7 ? i : order[i - 7];
        CHECK(line == 6 ? unplaced(&b, line) : stands(&b, line, at[line]));
    }
    /* Without the last flow, one run of every line. */
    CHECK(v->line_changes.count == 1 && !v->line_changes.range[0].start &&
          !v->line_changes.range[0].end && v->line_changes.range[0].length == 7);
    /* Read by another plan's places through the same flow. */
    places moved = p;
    moved.at[1].block_start = 21;
    litryn_publishing_flow_rebind(b.flow, NULL, &moved);
    CHECK(stands(&b, 1, (seen){0, 41, 10, 20, 110, 120, false}));
    litryn_publishing_flow_destroy(b.flow);
    /* A story in no frame has no column: its text is overset whole. */
    q.story = 1;
    CHECK(build(&q, &b) && !b.view.column_count && !b.view.placed_lines && b.view.overset);
    litryn_publishing_flow_destroy(b.flow);
    q.story = 0;
    CHECK(build(&q, &b));
    test_allocator_state memory = {0};
    for (unsigned k = 0; k < 12; ++k)
    {
        litryn_publishing_flow_plan bad = plan_of(&p, 7);
        litryn_publishing_flow_area areas[2] = {{.column = 0, .height = 20, .first_line = 6},
                                                {.column = 1, .height = 20, .first_line = 6}};
        litryn_publishing_flow_region regions[2] = {{.columns = 1, .measure = 100, .extent = 9},
                                                    {.frame = 1}};
        litryn_publishing_flow_request bad_q = q;
        bad_q.plan = &bad;
        bad.text_lines = 6;
        bad.areas = areas;
        bad.area_count = k > 2 && k < 9 ? 2 : 0;
        bad.note_gap = 5;
        bad.note_measure = 100;
        areas[0].line_count = 1;
        areas[1].first_line = 7;
        switch (k)
        {
            case 0:
                bad.line_count = bad.text_lines = 6;
                break;
            case 1:
                bad.text_lines = 8;
                break;
            case 2:
                bad.position_at = NULL;
                break;
            case 3:
                areas[1].column = 3;
                break;
            case 4:
                areas[1].column = 0;
                break;
            case 5:
                areas[0].height = -1;
                break;
            case 6:
                areas[0].first_line = 5;
                break;
            case 7:
                areas[1].line_count = 1;
                break;
            case 8:
                bad.note_gap = -1;
                break;
            case 9:
                bad.regions = regions;
                bad.region_count = 2;
                break;
            case 10:
                bad_q.previous = b.flow;
                break;
            default:
                bad_q.story = 2;
                break;
        }
        litryn_publishing_flow_result *out = b.flow;
        CHECK(litryn_publishing_flow_build(test_allocator_make(&memory), &bad_q, &out) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              out == b.flow && !memory.live_count && !memory.metadata_error);
    }
    litryn_publishing_flow_destroy(b.flow);
    CHECK(text_drop(&t));
    /* A list's marker stands on the baseline of the line it marks, in that one's column. */
    CHECK(text_of(&t, "a\\newline()\\format(font-size:4em){b}\\newline()c", 0, 3));
    places list = {.at = {{.column = 1, .block_start = 30, .marks = 1},
                          {.column = 1, .block_start = 30},
                          {.column = 2}}};
    plan = plan_of(&list, 3);
    q.layout = t.blocks.result;
    CHECK(build(&q, &b) && holds(&b, 0, 0, 0) && holds(&b, 1, 0, 2) && holds(&b, 2, 2, 1));
    const litryn_publishing_flow_line marker = litryn_publishing_flow_line_at(&b.lines, 0);
    const litryn_publishing_flow_line marked = litryn_publishing_flow_line_at(&b.lines, 1);
    CHECK(marked.block_start == 50 && marked.block_end == 94 && marked.baseline > 50 + ASCENT &&
          marker.baseline == marked.baseline && marker.block_start == marked.baseline - ASCENT &&
          marker.block_end == marker.block_start + LINE && marker.column == 1);
    litryn_publishing_flow_destroy(b.flow);
    CHECK(text_drop(&t));
    litryn_publishing_report_destroy(&model);
    return true;
}

/* Footnote areas at their columns' feet, a balanced frame's at the foot it is balanced to; no
 * note stands where a line of the text has no column. */
static bool areas_and_regions(void)
{
    litryn_publishing_report model;
    text t;
    CHECK(graph(two_frames, &model) && text_make(&t, 7));
    places p = {.at = {{0},
                       {.column = 1},
                       {.column = 1, .block_start = 20},
                       {.column = 2},
                       {.column = 3, .block_start = 5},
                       {.column = 3, .block_start = 25},
                       {.column = 4, .block_start = 5}}};
    const litryn_publishing_flow_area areas[2] = {
        {.column = 0, .height = 40, .first_line = 4, .line_count = 2},
        {.column = 1, .height = 20, .first_line = 6, .line_count = 1}};
    litryn_publishing_flow_plan plan = plan_of(&p, 7);
    plan.text_lines = 4;
    plan.areas = areas;
    plan.area_count = 2;
    plan.note_gap = 5;
    plan.note_measure = 90;
    litryn_publishing_flow_request q = {
        .publishing = model.result, .layout = t.blocks.result, .plan = &plan};
    built b;
    for (unsigned balanced = 0; balanced < 2; ++balanced)
    {
        const litryn_layout_unit up = balanced ? 25 : 0; /* The frame's foot above its box's. */
        plan.balance = (litryn_publishing_flow_balance){.column_count = balanced ? 2 : 0,
                                                        .extent = balanced ? 75 : 0};
        CHECK(build(&q, &b) && !b.view.overset && b.view.placed_lines == 7 &&
              b.view.column_count == 5);
        CHECK(holds(&b, 0, 0, 1) && holds(&b, 1, 1, 2) && holds(&b, 2, 3, 1) &&
              holds(&b, 3, 4, 2) && holds(&b, 4, 6, 1));
        const litryn_publishing_flow_column *c = b.view.columns;
        CHECK(c[0].reserve == 45 && c[1].reserve == 25 && !c[2].reserve && !c[0].area_of &&
              c[3].area_of == 1 && c[4].area_of == 2 && c[3].box.page == 1);
        CHECK(stands(&b, 4, (seen){3, 80 - up, 10, 75 - up, 100, 120 - up, false}) &&
              stands(&b, 5, (seen){3, 100 - up, 10, 75 - up, 100, 120 - up, false}) &&
              stands(&b, 6, (seen){4, 100 - up, 110, 95 - up, 200, 120 - up, false}));
        litryn_publishing_flow_destroy(b.flow);
    }
    plan.balance = (litryn_publishing_flow_balance){0};
    /* Notes higher than their column have all of it. */
    litryn_publishing_flow_area high[2] = {areas[0], areas[1]};
    high[0].height = 96;
    plan.areas = high;
    CHECK(build(&q, &b) && b.view.columns[0].reserve == 100 &&
          stands(&b, 4, (seen){3, 25, 10, 20, 100, 120, false}));
    litryn_publishing_flow_destroy(b.flow);
    plan.areas = areas;
    p.at[3].column = NOWHERE;
    CHECK(build(&q, &b) && b.view.overset && b.view.placed_lines == 3 && holds(&b, 2, 3, 0) &&
          holds(&b, 3, 3, 0) && holds(&b, 4, 3, 0) && b.view.columns[0].reserve == 45);
    litryn_publishing_flow_destroy(b.flow);
    /* A span across both columns, then the columns below it, are the thread's columns. */
    const litryn_publishing_flow_region regions[4] = {
        {.frame = 1, .columns = 2, .measure = 200, .extent = 20},
        {.frame = 1, .columns = 1, .measure = 100, .top = 20, .extent = 80},
        {.frame = 1, .first_column = 1, .columns = 1, .measure = 100, .top = 20, .extent = 80},
        {.frame = 0, .columns = 1, .measure = 50, .extent = 40}};
    places spans = {.at = {{0}, {.column = 1}, {.column = 2, .block_start = 60}, {.column = 3}}};
    plan = plan_of(&spans, 7);
    for (size_t i = 4; i < 7; ++i)
    {
        spans.at[i] = (litryn_publishing_flow_position){.column = 3, .block_start = 4};
    }
    plan.regions = regions;
    plan.region_count = 4;
    CHECK(build(&q, &b) && b.view.column_count == 4 && !b.view.overset);
    CHECK(stands(&b, 0, (seen){0, 20, 10, 20, 210, 40, false}) &&
          stands(&b, 1, (seen){1, 40, 10, 40, 110, 120, false}) &&
          stands(&b, 2, (seen){2, 100, 110, 40, 210, 120, false}) &&
          stands(&b, 3, (seen){3, 200, 300, 200, 350, 240, false}) &&
          b.view.columns[0].region.columns == 2);
    litryn_publishing_flow_destroy(b.flow);
    CHECK(text_drop(&t));
    litryn_publishing_report_destroy(&model);
    return true;
}

/* A frame of two columns 100 high at the page's origin, `options` its own. */
static bool aligned(const char *options, litryn_publishing_report *model)
{
    char document[512];
    CHECK(snprintf(document, sizeof(document),
                   "\\page(p,width:1in,height:1in,bleed:0in){\\frame(f,x:0in,y:0in,width:200" UNIT
                   ",height:100" UNIT ",inset:0in,gutter:0in,columns:2,%s)}\n"
                   "\\story(s,through:[f]){}\n",
                   options) < (int)sizeof(document));
    return graph(document, model);
}

/* `vertical-align`: the columns' lines move down by what the frame leaves below its lowest line,
 * table row and note; justified, each column's own room goes between its steps. */
static bool alignment(void)
{
    static const char *const options[3] = {"vertical-align:center", "vertical-align:bottom",
                                           "vertical-align:justify"};
    text t;
    CHECK(text_make(&t, 6));
    /* Three steps in the first column, a line beside another one there in the second. */
    const places set = {.at = {{0},
                               {.block_start = 20},
                               {.block_start = 41},
                               {.column = 1},
                               {.column = 1, .left = 50, .right = 100},
                               {.column = 1, .block_start = 25}}};

    static const struct
    {
        litryn_layout_unit row_end, area; /* The first column's, zero for none. */
        litryn_layout_unit moves[3][6];
    } cases[] = {
        {0, 0, {{19, 19, 19, 19, 19, 19}, {39, 39, 39, 39, 39, 39}, {0, 19, 39, 0, 0, 55}}},
        {70, 0, {{15, 15, 15, 15, 15, 15}, {30, 30, 30, 30, 30, 30}, {0, 15, 30, 0, 0, 55}}},
        {0, 10, {{12, 12, 12, 12, 12, 12}, {24, 24, 24, 24, 24, 24}, {0, 12, 24, 0, 0, 55}}},
        {200, 0, {{0}, {0}, {0, 0, 0, 0, 0, 55}}}};

    for (size_t k = 0; k < 3 * sizeof(cases) / sizeof(*cases); ++k)
    {
        const size_t c = k / 3;
        litryn_publishing_report model;
        CHECK(aligned(options[k % 3], &model));
        places p = set;
        p.row_end[0] = cases[c].row_end;
        litryn_publishing_flow_plan plan = plan_of(&p, 6);
        const litryn_publishing_flow_area area = {.height = cases[c].area, .first_line = 6};
        plan.areas = &area;
        plan.area_count = cases[c].area != 0;
        plan.note_gap = 5;
        const litryn_publishing_flow_request q = {
            .publishing = model.result, .layout = t.blocks.result, .plan = &plan};
        built b;
        CHECK(build(&q, &b) && b.view.realigned && !b.view.unmoved && b.view.grown == -1);
        for (size_t i = 0; i < 6; ++i)
        {
            const litryn_publishing_flow_line l = litryn_publishing_flow_line_at(&b.lines, i);
            CHECK(l.block_start == p.at[i].block_start + cases[c].moves[k % 3][i] && l.top == 0 &&
                  l.bottom == 100);
        }
        litryn_publishing_flow_destroy(b.flow);
        litryn_publishing_report_destroy(&model);
    }
    /* A lane moves with its lines; a frame without lines has none to move. */
    litryn_publishing_report model;
    CHECK(aligned("vertical-align:bottom", &model));
    places p = {.at = {{.right = 40, .lane = true, .top = 0, .bottom = 40},
                       {.right = 40, .lane = true, .block_start = 20, .bottom = 40},
                       {.left = 60, .right = 100, .lane = true, .bottom = 40}}};
    for (size_t i = 3; i < 6; ++i)
    {
        p.at[i].column = NOWHERE;
    }
    litryn_publishing_flow_plan plan = plan_of(&p, 6);
    const litryn_publishing_flow_request q = {
        .publishing = model.result, .layout = t.blocks.result, .plan = &plan};
    built b;
    CHECK(build(&q, &b) && stands(&b, 1, (seen){0, 80, 0, 60, 40, 100, true}) &&
          stands(&b, 2, (seen){0, 60, 60, 60, 100, 100, true}) && holds(&b, 1, 3, 0));
    litryn_publishing_flow_destroy(b.flow);
    /* Where they cannot be moved they stand as composition set them, as in a frame at the top. */
    p.fixed = 1;
    CHECK(build(&q, &b) && stands(&b, 1, (seen){0, 20, 0, 0, 40, 40, true}) && !b.view.realigned &&
          b.view.unmoved && !b.view.columns[0].vertical_align && !b.view.columns[1].vertical_align);
    litryn_publishing_flow_destroy(b.flow);
    p.fixed = 0;
    p.at[0].column = NOWHERE;
    p.at[1].column = p.at[2].column = NOWHERE;
    CHECK(build(&q, &b) && !b.view.realigned && !b.view.placed_lines);
    litryn_publishing_flow_destroy(b.flow);
    litryn_publishing_report_destroy(&model);
    /* Justified, a line that stays where it was set moves with its number in its column: the first
     * line gone and one more before the last, two stand higher and the last where it stood. */
    CHECK(aligned("vertical-align:justify", &model));
    p = (places){.at = {{.block_start = -20},
                        {0},
                        {.block_start = 20},
                        {.block_start = 60},
                        {.column = 1},
                        {.column = 1, .block_start = 20}}};
    places next = p;
    next.at[0].block_start = 0;
    next.at[1].block_start = 20;
    next.at[2].block_start = 40;
    litryn_publishing_flow_plan after = plan_of(&next, 6);
    litryn_publishing_flow_request again = q;
    again.publishing = model.result;
    CHECK(build(&again, &b));
    const litryn_edit_range set_again[2] = {{.end = 1}, {.start = 3, .end = 3, .length = 1}};
    const size_t moved[2] = {0, (size_t)-1};
    const litryn_edit_index changed = {.range = set_again, .moved = moved, .count = 2};
    again.plan = &after;
    again.previous = b.flow;
    again.changed = &changed;
    built follows;
    CHECK(build(&again, &follows));
    static const litryn_layout_unit tops[2][6] = {{-20, 6, 33, 80, 0, 80}, {0, 26, 53, 80, 0, 80}};
    for (size_t i = 0; i < 6; ++i)
    {
        CHECK(litryn_publishing_flow_line_at(&b.lines, i).block_start == tops[0][i] &&
              litryn_publishing_flow_line_at(&follows.lines, i).block_start == tops[1][i]);
    }
    CHECK(follows.view.line_changes.count == 1 && !follows.view.line_changes.range[0].start &&
          follows.view.line_changes.range[0].end == 3 &&
          follows.view.line_changes.range[0].length == 3);
    litryn_publishing_flow_destroy(follows.flow);
    litryn_publishing_flow_destroy(b.flow);
    litryn_publishing_report_destroy(&model);
    CHECK(text_drop(&t));
    return true;
}

/* The objects at a column's top and foot, each case in a frame of two columns 100 high: where
 * composition set each line, the edge it goes to and the space below it, and where it stands. */
static bool column_edges(void)
{
    enum
    {
        TOP = LITRYN_PUBLISHING_FLOW_EDGE_TOP,
        FOOT = LITRYN_PUBLISHING_FLOW_EDGE_FOOT
    };

    static const struct
    {
        size_t lines;

        struct
        {
            litryn_layout_unit set;
            unsigned char edge;
            litryn_layout_unit after;
            size_t column, marks;
        } line[5];

        litryn_layout_unit stands[5];
    } cases[] = {
        /* At the top, over the line before it, which goes below it and the space it has below; */
        {3, {{.set = 0}, {.set = 20, .edge = TOP, .after = 5}, {.set = 45}}, {25, 0, 45}},
        /* at the foot, the line after it up by as much. */
        {3, {{.set = 0}, {.set = 20, .edge = FOOT, .after = 5}, {.set = 45}}, {0, 80, 20}},
        /* Two at the foot, and two at the top, as they are written; one at each. */
        {4,
         {{.set = 0},
          {.set = 20, .edge = FOOT, .after = 5},
          {.set = 45},
          {.set = 65, .edge = FOOT}},
         {0, 60, 20, 80}},
        {5,
         {{.set = 0}, {.set = 20, .edge = TOP}, {.set = 40}, {.set = 60, .edge = TOP}, {.set = 80}},
         {40, 0, 60, 20, 80}},
        {5,
         {{.set = 0},
          {.set = 20, .edge = TOP},
          {.set = 40},
          {.set = 60, .edge = FOOT},
          {.set = 80}},
         {20, 0, 40, 80, 60}},
        /* One right after the other. */
        {3, {{.set = 0, .edge = FOOT}, {.set = 20, .edge = TOP}, {.set = 40}}, {80, 0, 20}},
        /* A picture and its caption keep their distance; only the last one's space counts. */
        {4,
         {{.set = 0},
          {.set = 20, .edge = TOP, .after = 7},
          {.set = 42, .edge = TOP, .after = 3},
          {.set = 65}},
         {45, 0, 22, 65}},
        /* No more space below it than the column has left. */
        {3, {{.set = 0}, {.set = 20}, {.set = 70, .edge = TOP, .after = 30}}, {30, 50, 0}},
        /* Each column's its own; at the edge already. */
        {3,
         {{.set = 0}, {.set = 0, .column = 1}, {.set = 20, .edge = FOOT, .column = 1}},
         {0, 0, 80}},
        {2, {{.set = 0, .edge = TOP, .after = 5}, {.set = 25}}, {0, 25}},
        /* An item's marker stands beside its text, over the object the item opens with. */
        {4,
         {{.set = 0}, {.set = 40, .marks = 2}, {.set = 20, .edge = TOP}, {.set = 40}},
         {20, 40, 0, 40}},
        /* A foot's before a top's; and the first line's and a later one's at the foot. */
        {4,
         {{.set = 0}, {.set = 20, .edge = FOOT}, {.set = 40}, {.set = 60, .edge = TOP}},
         {20, 80, 40, 0}},
        {4,
         {{.set = 0, .edge = FOOT},
          {.set = 20},
          {.set = 40, .edge = FOOT, .after = 3},
          {.set = 68}},
         {57, 0, 80, 25}},
        /* More space than the line after it is high. */
        {3, {{.set = 0}, {.set = 20, .edge = FOOT, .after = 25}, {.set = 65}}, {0, 80, 20}},
        /* One higher than its column runs over the foot, from the top. */
        {2, {{.set = 0, .edge = FOOT}, {.set = 90, .edge = FOOT, .after = 5}}, {0, 90}}};

    /* A stretch that narrows lines, in the first column but for two: the first line of the object
     * that moves the first line it bars, from there, to it or past it. An object may go past one to
     * its edge. */
    static const struct
    {
        size_t of;
        narrow_stretch narrow;
        size_t barred;
    } bars[] = {{0, {0, 41, 44}, 1},         {0, {0, 21, 24}, 1},         {0, {0, 1, 2}, 1},
                {0, {1, 0, 100}, SIZE_MAX},  {0, {0, 45, 100}, SIZE_MAX}, {1, {0, 60, 64}, 1},
                {1, {0, 90, 95}, 1},         {1, {0, 0, 20}, SIZE_MAX},   {2, {0, 46, 60}, 1},
                {2, {0, 84, 85}, 3},         {3, {0, 56, 58}, 1},         {3, {0, 75, 78}, 3},
                {4, {0, 98, 99}, 3},         {11, {0, 36, 39}, 3},        {12, {0, 77, 80}, 2},
                {10, {0, 65, 70}, SIZE_MAX}, {6, {0, 25, 40}, 1},         {13, {0, 43, 60}, 1},
                {8, {1, 50, 70}, SIZE_MAX},  {8, {1, 25, 30}, 2}};

    litryn_publishing_report model;
    CHECK(aligned("vertical-align:top", &model));
    for (size_t k = 0; k < sizeof(cases) / sizeof(*cases); ++k)
    {
        const size_t lines = cases[k].lines;
        text t;
        CHECK(text_make(&t, lines));
        places p = {.edged = true};
        for (size_t i = 0; i < lines; ++i)
        {
            p.at[i] = (litryn_publishing_flow_position){.column = cases[k].line[i].column,
                                                        .block_start = cases[k].line[i].set,
                                                        .marks = cases[k].line[i].marks};
            p.edges[i] = (litryn_publishing_flow_edge){.edge = cases[k].line[i].edge,
                                                       .after = cases[k].line[i].after};
        }
        const litryn_publishing_flow_plan plan = plan_of(&p, lines);
        const litryn_publishing_flow_request q = {
            .publishing = model.result, .layout = t.blocks.result, .plan = &plan};
        built b;
        CHECK(build(&q, &b) && b.view.realigned && b.view.barred == SIZE_MAX);
        for (size_t i = 0; i < lines; ++i)
        {
            const litryn_publishing_flow_line l = litryn_publishing_flow_line_at(&b.lines, i);
            if (l.block_start != cases[k].stands[i] || l.column != p.at[i].column)
            {
                fprintf(stderr, "case %zu line %zu stands at %lld\n", k, i,
                        (long long)l.block_start);
                CHECK(false);
            }
        }
        litryn_publishing_flow_destroy(b.flow);
        for (size_t n = 0; n < sizeof(bars) / sizeof(*bars); ++n)
        {
            if (bars[n].of == k)
            {
                p.narrow[1] = bars[n].narrow;
                CHECK(build(&q, &b));
                if (b.view.barred != bars[n].barred)
                {
                    fprintf(stderr, "bar %zu: %zu\n", n, b.view.barred);
                    CHECK(false);
                }
                litryn_publishing_flow_destroy(b.flow);
            }
        }
        CHECK(text_drop(&t));
    }
    /* At a column's foot, above its footnotes. */
    text t;
    CHECK(text_make(&t, 4));
    const places p = {.at = {{0}, {.block_start = 20}, {.block_start = 40}, {.column = 2}},
                      .edged = true,
                      .edges = {{0}, {.edge = FOOT}}};
    const litryn_publishing_flow_area area = {.height = 20, .first_line = 3, .line_count = 1};
    litryn_publishing_flow_plan plan = plan_of(&p, 4);
    plan.text_lines = 3;
    plan.areas = &area;
    plan.area_count = 1;
    plan.note_gap = 5;
    const litryn_publishing_flow_request q = {
        .publishing = model.result, .layout = t.blocks.result, .plan = &plan};
    built b;
    CHECK(build(&q, &b) && stands(&b, 0, (seen){0, 0, 0, 0, 100, 100, false}) &&
          stands(&b, 1, (seen){0, 55, 0, 0, 100, 100, false}) &&
          stands(&b, 2, (seen){0, 20, 0, 0, 100, 100, false}));
    litryn_publishing_flow_destroy(b.flow);
    CHECK(text_drop(&t));
    litryn_publishing_report_destroy(&model);
    return true;
}

/* An auto-size frame's text ends at its lowest line, table row and footnote area. */
static bool growth(void)
{
    litryn_publishing_report model;
    text t;
    CHECK(graph("\\page(p,width:1in,height:1in,bleed:0in){\\frame(f,x:0in,y:30" UNIT
                ",width:100" UNIT ",inset:0in,grow:down)}\n\\story(s,through:[f]){}\n",
                &model) &&
          text_of(&t, "a b", 2, 2));
    places p = {.at = {{.block_start = 33}, {.block_start = 21}}};
    const litryn_publishing_flow_area area = {.height = 10, .first_line = 2};
    litryn_publishing_flow_plan plan = plan_of(&p, 2);
    plan.areas = &area;
    plan.note_gap = 5;
    const litryn_publishing_flow_request q = {
        .publishing = model.result, .layout = t.blocks.result, .plan = &plan};
    static const litryn_layout_unit grown[4] = {53, 60, 68, 75};
    for (unsigned k = 0; k < 4; ++k)
    {
        built b;
        p.row_end[0] = k % 2 ? 60 : 0;
        plan.area_count = k / 2;
        CHECK(build(&q, &b) && b.view.grown == grown[k] && !b.view.realigned);
        litryn_publishing_flow_destroy(b.flow);
    }
    /* A quarter-turned table cell's lines stack without bound: what no coordinate holds ends at
     * the last one. */
    p.at[1].block_start = INT64_MAX - 5;
    p.row_end[0] = 0;
    plan.area_count = 0;
    built far;
    CHECK(build(&q, &far) && far.view.grown == INT64_MAX - 30);
    const litryn_publishing_flow_line last = litryn_publishing_flow_line_at(&far.lines, 1);
    CHECK(last.block_start == INT64_MAX && last.baseline == INT64_MAX &&
          last.block_end == INT64_MAX);
    litryn_publishing_flow_destroy(far.flow);
    CHECK(text_drop(&t));
    litryn_publishing_report_destroy(&model);
    return true;
}

static unsigned pick(uint64_t *seed, unsigned below)
{
    *seed = *seed * UINT64_C(6364136223846793005) + 1442695040888963407u;
    return (unsigned)(*seed >> 33) % below;
}

/* The thread of the edits below: frames set at the top, centered, justified and at the foot, and
 * text on a path; `longer`, another frame at its end; `moved`, a frame elsewhere and the path
 * mirrored; and `taller`, the first frame's foot and the centered one's lower, and the last's lines
 * centered. */
static bool edited_graph(bool longer, bool moved, bool taller, litryn_publishing_report *model)
{
    char document[2048];
    const int down = taller ? 15 : 0;
    CHECK(
        snprintf(document, sizeof(document),
                 "\\page(p,width:9in,height:9in,bleed:0in){\n"
                 "\\frame(a,x:0in,y:0in,width:200" UNIT ",height:%d" UNIT ",inset:0in,gutter:0in,"
                 "columns:2)\n"
                 "\\frame(j,x:0in,y:%d" UNIT ",width:200" UNIT ",height:120" UNIT
                 ",inset:0in,gutter:0in,columns:2,vertical-align:justify)\n"
                 "\\frame(c,x:0in,y:0in,width:100" UNIT ",height:%d" UNIT
                 ",inset:0in,vertical-align:center)\n"
                 "\\frame(l,x:0in,y:0in,along:\\path{\\move(x:0in,y:%din) \\to(x:3in,y:%din)})\n"
                 "\\frame(b,x:0in,y:0in,width:200" UNIT ",height:140" UNIT
                 ",inset:0in,gutter:0in,columns:2,vertical-align:%s)\n%s}\n"
                 "\\story(s,through:[a,j,c,l,b%s]){}\n",
                 100 + down, moved ? 9 : 0, 130 + down, moved, !moved, taller ? "center" : "bottom",
                 longer ? "\\frame(z,x:0in,y:0in,width:100" UNIT ",height:100" UNIT ",inset:0in)\n"
                        : "",
                 longer ? ",z" : "") < (int)sizeof(document));
    return graph(document, model);
}

/* A text's lines [0, text) set at random in `thread` columns and its notes' in areas, and how many
 * have a column. */
typedef struct made
{
    places p;
    size_t text, lines, thread;
    litryn_publishing_flow_area areas[3];
    size_t area_count;
} made;

/* A line set after the one before it, `last` (NULL: the first), in no column past `most`. */
static litryn_publishing_flow_position
set_line(uint64_t *seed, const litryn_publishing_flow_position *last, size_t most)
{
    size_t column = last ? last->column : 0;
    const size_t moves = (pick(seed, 5) + 1) / 4;
    column += moves * (1 + pick(seed, 2));
    column = column > most ? most : column;
    litryn_publishing_flow_position at = {.column = column};
    if (last && last->column == column)
    {
        at.block_start = last->block_start + (pick(seed, 6) ? LINE + (int)pick(seed, 4) : 0);
    }
    else
    {
        at.block_start = pick(seed, 3);
    }
    if (!pick(seed, 5))
    {
        at.left = 10 * (1 + pick(seed, 3));
        at.right = 60 + pick(seed, 30);
        at.lane = pick(seed, 2);
        at.bottom = at.lane ? 60 : 0;
    }
    return at;
}

/* The notes' lines shared out in areas anew, where every line of the text has a column. */
static void share_notes(uint64_t *seed, made *m)
{
    size_t line = m->text;
    m->area_count = 0;
    for (size_t column = pick(seed, 3);
         line < m->lines && column < m->thread && m->area_count < 3 &&
         (!m->text || m->p.at[m->text - 1].column < m->thread);
         column += 1 + pick(seed, 3))
    {
        size_t count = 1 + pick(seed, 3);
        count = count < m->lines - line ? count : m->lines - line;
        for (size_t i = 0; i < count; ++i)
        {
            m->p.at[line + i] =
                (litryn_publishing_flow_position){.column = m->thread + m->area_count,
                                                  .block_start = 5 + (litryn_layout_unit)i * LINE};
        }
        m->areas[m->area_count++] =
            (litryn_publishing_flow_area){.column = column,
                                          .height = 10 + (litryn_layout_unit)pick(seed, 2),
                                          .first_line = line,
                                          .line_count = count};
        line += count;
    }
    for (; line < m->lines; ++line)
    {
        m->p.at[line] = (litryn_publishing_flow_position){.column = NOWHERE};
    }
}

/* The edge a line of the text goes to, mostly none, `last` the one before it's (NULL: the first):
 * an object has one line or a few. */
static litryn_publishing_flow_edge set_edge(uint64_t *seed, const litryn_publishing_flow_edge *last)
{
    const bool goes_on = last && last->edge && pick(seed, 2);
    const unsigned drawn = pick(seed, 12);
    return (litryn_publishing_flow_edge){
        .edge = goes_on ? last->edge : (unsigned char)(drawn < 2 ? 1 + drawn : 0),
        .after = pick(seed, 3) ? 0 : (litryn_layout_unit)pick(seed, 9)};
}

/* Whether the text has such a line at all, and what narrows its columns' lines. */
static void set_edges(uint64_t *seed, made *m, bool again)
{
    m->p.edged = false;
    for (size_t i = 0; i < m->text; ++i)
    {
        m->p.edged |= m->p.edges[i].edge != 0;
    }
    for (size_t k = 0; again && k < 2; ++k)
    {
        const litryn_layout_unit top = pick(seed, 120);
        m->p.narrow[k].column = pick(seed, 12);
        m->p.narrow[k].top = top;
        m->p.narrow[k].bottom = top + 1 + (litryn_layout_unit)pick(seed, 9);
    }
}

/* Whether column `column` holds a line of such an object. */
static bool has_edge(const places *p, size_t column)
{
    bool has = false;
    for (size_t i = 0; p->edged && i < p->text; ++i)
    {
        has |= p->at[i].column == column && p->edges[i].edge;
    }
    return has;
}

static void row_ends(uint64_t *seed, made *m)
{
    for (size_t k = 0; k < MOST_COLUMNS; ++k)
    {
        m->p.row_end[k] = pick(seed, 9) ? m->p.row_end[k] : (litryn_layout_unit)pick(seed, 90);
    }
}

/* Line `from` of `was` as line `at` of `now`. */
static void keep_line(const made *was, size_t from, made *now, size_t at)
{
    now->p.at[at] = was->p.at[from];
    now->p.edges[at] = was->p.edges[from];
}

/* `now`: `was` with runs of its lines set again, as many or others, the rest as they stood; false
 * where it would be too long. */
static bool edit_lines(uint64_t *seed, uint64_t *edging, const made *was, made *now,
                       litryn_edit_list *runs)
{
    size_t from = 0;
    size_t at = 0;
    const unsigned count = pick(seed, 4);
    runs->ranges.length = 0;
    for (unsigned k = 0; k <= count; ++k)
    {
        /* The runs of the text, then one of the notes'. */
        const bool notes = k == count;
        const size_t end = notes ? was->lines : was->text;
        litryn_edit_range run = {.start = from + pick(seed, 1 + (unsigned)(end - from))};
        run.end = run.start + pick(seed, 1 + (unsigned)(end - run.start) / 2);
        run.length = pick(seed, 4);
        if (notes)
        {
            for (; from < was->text; ++from, ++at)
            {
                keep_line(was, from, now, at);
            }
            now->text = at;
            run.start = run.start < was->text ? was->text : run.start;
            run.end = run.end < run.start ? run.start : run.end;
        }
        if (at + (run.start - from) + run.length + (was->lines - run.end) > MOST_LINES)
        {
            return false;
        }
        for (; from < run.start; ++from, ++at)
        {
            keep_line(was, from, now, at);
        }
        /* The lines set stand no further on than the next that stands as it did. */
        const size_t most =
            !notes && run.end < was->text ? was->p.at[run.end].column : (size_t)NOWHERE;
        for (size_t i = 0; i < run.length; ++i, ++at)
        {
            now->p.at[at] = set_line(seed, at ? &now->p.at[at - 1] : NULL, most);
            now->p.edges[at] = set_edge(edging, at ? &now->p.edges[at - 1] : NULL);
        }
        from = run.end;
        if (run.end > run.start || run.length)
        {
            CHECK(litryn_vector_append(&runs->ranges, &run, 1) == LITRYN_OK);
        }
    }
    for (; from < was->lines; ++from, ++at)
    {
        keep_line(was, from, now, at);
    }
    now->lines = at;
    return at != 0;
}

/* A list's marker stands where the line it marks does, over the markers between them. */
static void stand_with_next(made *m, size_t i)
{
    const litryn_publishing_flow_position next = m->p.at[i + 1];
    m->p.at[i] = (litryn_publishing_flow_position){
        .column = next.column, .block_start = next.block_start, .marks = next.marks + 1};
    m->p.edges[i] = (litryn_publishing_flow_edge){0};
}

static void mark_lines(uint64_t *seed, made *m)
{
    for (size_t i = m->text; i-- > 0;)
    {
        if (i + 1 < m->text && !pick(seed, 6))
        {
            stand_with_next(m, i);
        }
    }
}

/* A column of the thread, or past them the footnote area of one. */
static size_t place_of(const built *b, const litryn_publishing_flow_line *line)
{
    if (line->column == SIZE_MAX)
    {
        return SIZE_MAX;
    }
    const litryn_publishing_flow_column *c = &b->view.columns[line->column];
    return c->area_of ? MOST_COLUMNS + c->area_of : line->column;
}

/* Whether two columns hold their text along the same path, or none. */
static bool same_path(const built *x, size_t i, const built *y, size_t k)
{
    const litryn_publishing_flow_column *a = &x->view.columns[i];
    const litryn_publishing_flow_column *b = &y->view.columns[k];
    CHECK(a->chord_count == b->chord_count);
    for (size_t n = 0; n < a->chord_count; ++n)
    {
        const litryn_path_chord *p = &x->view.chords[a->chord_first + n];
        const litryn_path_chord *q = &y->view.chords[b->chord_first + n];
        if (p->x0 != q->x0 || p->y0 != q->y0 || p->x1 != q->x1 || p->y1 != q->y1)
        {
            return false;
        }
    }
    return true;
}

/* Whether line `i` stands in `x` where line `k` does in `y`. */
static bool same_line(built *x, size_t i, built *y, size_t k)
{
    const litryn_publishing_flow_line a = litryn_publishing_flow_line_at(&x->lines, i);
    const litryn_publishing_flow_line b = litryn_publishing_flow_line_at(&y->lines, k);
    return place_of(x, &a) == place_of(y, &b) &&
           (a.column == SIZE_MAX || same_path(x, a.column, y, b.column)) &&
           a.block_start == b.block_start && a.baseline == b.baseline &&
           a.block_end == b.block_end && a.left == b.left && a.right == b.right && a.top == b.top &&
           a.bottom == b.bottom && a.lane == b.lane;
}

/* A flow made from the last one is the flow made without it; it tells as standing only lines that
 * do, and in a column that moves none every one that does outside the edit; and it reads the places
 * of no line but those of the edit and of a column that moves some. */
static bool edits(void)
{
    litryn_publishing_report models[8];
    text texts[MOST_LINES + 1];
    for (unsigned k = 0; k < 8; ++k)
    {
        CHECK(edited_graph(k & 1u, k & 2u, k & 4u, &models[k]));
    }
    for (size_t k = 1; k <= MOST_LINES; ++k)
    {
        CHECK(text_make(&texts[k], k));
    }
    uint64_t seed = 25;
    uint64_t fixes = 7;
    uint64_t edging = 3;
    size_t made_from = 0;
    size_t stood = 0;
    size_t unread = 0;
    size_t left_out = 0;
    size_t edged = 0;
    size_t barred = 0;
    for (unsigned round = 0; round < 100000; ++round)
    {
        const unsigned model = pick(&seed, 8);
        made was = {.thread = 8 + (model & 1u), .text = pick(&seed, 15)};
        was.lines = was.text + pick(&seed, 6) + !was.text;
        for (size_t i = 0; i < was.text; ++i)
        {
            was.p.at[i] = set_line(&seed, i ? &was.p.at[i - 1] : NULL, NOWHERE);
        }
        for (size_t i = 0; pick(&edging, 4) && i < was.text; ++i)
        {
            was.p.edges[i] = set_edge(&edging, i ? &was.p.edges[i - 1] : NULL);
        }
        mark_lines(&seed, &was);
        set_edges(&edging, &was, true);
        share_notes(&seed, &was);
        row_ends(&seed, &was);
        was.p.text = was.text;
        was.p.thread = was.thread;
        was.p.fixed = pick(&fixes, 3) ? 0 : pick(&fixes, 64);
        litryn_edit_list runs;
        CHECK(litryn_edit_list_init(&runs, litryn_allocator_system()) == LITRYN_OK);
        litryn_publishing_flow_plan plan;
        litryn_publishing_flow_request q = {.publishing = models[model].result,
                                            .layout = texts[was.lines].blocks.result,
                                            .plan = &plan};
        plan = plan_of(&was.p, was.lines);
        plan.text_lines = was.text;
        plan.areas = was.areas;
        plan.area_count = was.area_count;
        plan.note_gap = 5;
        plan.note_measure = 100;
        built last;
        CHECK(build(&q, &last));
        /* The same thread mostly, its frames elsewhere at times. */
        const unsigned next = pick(&seed, 4) ? model : pick(&seed, 8);
        made now = {.p = was.p, .thread = 8 + (next & 1u)};
        now.p.fixed = pick(&fixes, 3) ? was.p.fixed : pick(&fixes, 64);
        litryn_edit_index changed;
        if (edit_lines(&seed, &edging, &was, &now, &runs) &&
            (!now.text || !now.p.at[now.text - 1].marks))
        {
            CHECK(litryn_edit_list_settle(&runs, was.lines, now.lines, &changed) == LITRYN_OK);
            for (size_t i = now.text; i-- > 0;)
            {
                if (now.p.at[i].marks)
                {
                    stand_with_next(&now, i);
                }
            }
            set_edges(&edging, &now, !pick(&edging, 3));
            share_notes(&seed, &now);
            row_ends(&seed, &now);
            size_t reads[MOST_LINES] = {0};
            now.p.reads = reads;
            now.p.text = now.text;
            now.p.thread = now.thread;
            plan = plan_of(&now.p, now.lines);
            plan.text_lines = now.text;
            plan.areas = now.areas;
            plan.area_count = now.area_count;
            plan.note_gap = 5;
            plan.note_measure = 100;
            q.publishing = models[next].result;
            q.layout = texts[now.lines].blocks.result;
            q.previous = last.flow;
            q.changed = &changed;
            built follows;
            CHECK(build(&q, &follows) && follows.view.followed);
            CHECK(changed.count || now.thread > was.thread || !follows.view.sought);
            for (size_t i = 0; i < now.text; ++i)
            {
                /* A run's own lines, the markers before it and the line before those. */
                const litryn_publishing_flow_line l =
                    litryn_publishing_flow_line_at(&follows.lines, i);
                const bool top = l.column < now.thread &&
                                 !follows.view.columns[l.column].vertical_align &&
                                 !has_edge(&now.p, l.column);
                size_t after = i + 1;
                while (after < now.text && now.p.at[after].marks)
                {
                    ++after;
                }
                const bool near = litryn_edit_index_meets(&changed, i, after + 1);
                --reads[i];
                CHECK(!reads[i] || !top || near || now.thread > was.thread);
                unread += !reads[i];
            }
            q.previous = NULL;
            built cold;
            CHECK(build(&q, &cold) && litryn_publishing_flow_equal(follows.flow, cold.flow));
            const litryn_edit_index *told = &follows.view.line_changes;
            for (size_t i = 0; i < now.lines; ++i)
            {
                const size_t before = litryn_edit_index_last(told, i, NULL);
                const size_t kept = litryn_edit_index_last(&changed, i, NULL);
                const size_t column = litryn_publishing_flow_line_at(&cold.lines, i).column;
                CHECK(same_line(&follows, i, &cold, i));
                CHECK(before == SIZE_MAX ||
                      (before == kept && same_line(&follows, i, &last, before)));
                CHECK(before != SIZE_MAX || kept == SIZE_MAX || next != model || i >= now.text ||
                      now.p.at[i].marks || column >= now.thread ||
                      cold.view.columns[column].vertical_align ||
                      last.view.columns[column].vertical_align || has_edge(&now.p, column) ||
                      has_edge(&was.p, column) || !same_line(&follows, i, &last, kept));
                stood += before != SIZE_MAX;
            }
            for (size_t k = 0; k < now.thread; ++k)
            {
                const litryn_publishing_flow_column *c = &cold.view.columns[k];
                const bool fixed = now.p.fixed >> c->box.frame & 1u;
                CHECK(!fixed || !c->line_count || !c->vertical_align);
                left_out += fixed && c->line_count;
                edged += has_edge(&now.p, k) && c->move_count;
            }
            barred += cold.view.barred != SIZE_MAX;
            ++made_from;
            litryn_publishing_flow_destroy(cold.flow);
            litryn_publishing_flow_destroy(follows.flow);
        }
        litryn_publishing_flow_destroy(last.flow);
        litryn_edit_list_destroy(&runs);
    }
    CHECK(made_from > 50000 && stood > 250000 && unread > 250000 && left_out > 50000 &&
          edged > 30000 && barred > 2500);
    /* Every allocation of one made from the last fails cleanly. */
    made m = {.thread = 9, .text = 15, .lines = 18};
    for (size_t i = 0; i < m.text; ++i)
    {
        m.p.at[i] =
            (litryn_publishing_flow_position){.column = i / 2, .block_start = (i % 2) * LINE};
    }
    m.p.edges[5].edge = LITRYN_PUBLISHING_FLOW_EDGE_TOP;
    set_edges(&edging, &m, false);
    share_notes(&seed, &m);
    litryn_publishing_flow_plan plan = plan_of(&m.p, m.lines);
    plan.text_lines = m.text;
    plan.areas = m.areas;
    plan.area_count = m.area_count;
    plan.note_gap = 5;
    plan.note_measure = 100;
    litryn_publishing_flow_request q = {
        .publishing = models[1].result, .layout = texts[m.lines].blocks.result, .plan = &plan};
    built last;
    CHECK(build(&q, &last));
    const litryn_edit_range range = {.start = 4, .end = 6, .length = 2};
    const size_t moved = 0;
    const litryn_edit_index changed = {.range = &range, .moved = &moved, .count = 1};
    q.previous = last.flow;
    q.changed = &changed;
    size_t failures = 0;
    for (litryn_result s = LITRYN_ERROR_OUT_OF_MEMORY; s != LITRYN_OK; ++failures)
    {
        test_allocator_state memory = {.fail_on_attempt = failures + 1};
        litryn_publishing_flow_result *out = last.flow;
        s = litryn_publishing_flow_build(test_allocator_make(&memory), &q, &out);
        CHECK(s == LITRYN_OK ? litryn_publishing_flow_equal(out, last.flow)
                             : s == LITRYN_ERROR_OUT_OF_MEMORY && out == last.flow);
        if (s == LITRYN_OK)
        {
            litryn_publishing_flow_destroy(out);
        }
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    CHECK(failures > 6);
    litryn_publishing_flow_destroy(last.flow);
    for (size_t k = 1; k <= MOST_LINES; ++k)
    {
        CHECK(text_drop(&texts[k]));
    }
    for (unsigned k = 0; k < 8; ++k)
    {
        litryn_publishing_report_destroy(&models[k]);
    }
    printf("%zu flows made from the last one\n", made_from);
    return true;
}

int main(void)
{
    return lines_and_columns() && areas_and_regions() && alignment() && column_edges() &&
                   growth() && edits()
               ? 0
               : 1;
}
