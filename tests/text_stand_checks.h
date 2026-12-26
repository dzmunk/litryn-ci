/* A text's own pages: where each text of a graph stands, and the graph as the text alone sees it.
 */
#ifndef LITRYN_TEXT_STAND_CHECKS_H
#define LITRYN_TEXT_STAND_CHECKS_H

#define STAND_PAGES 64u
#define STAND_BLOCKS 8u

/* One frame of a text, as the whole graph has it (`at` of `graph`) and as the text does (`own` of
 * `view`): the same frame on the same page, with the same columns and what the text goes round. */
static bool stand_frame_holds(const litryn_publishing *graph, size_t at,
                              const litryn_publishing *view, size_t own,
                              const litryn_text_stand *stand)
{
    const litryn_publishing_frame_view a = litryn_publishing_frame_at(graph, at);
    const litryn_publishing_frame_view b = litryn_publishing_frame_at(view, own);
    CHECK(litryn_text_stand_frame(stand, (litryn_text_frame){own}) == at &&
          litryn_text_stand_own_frame(stand, at).own == own);
    CHECK(litryn_text_stand_page(stand, (litryn_text_page){b.page}) == a.page &&
          litryn_text_stand_own(stand, a.page).own == b.page);
    CHECK(b.id == a.id && b.occurrence == a.occurrence && b.paint == a.paint &&
          b.non_printing == a.non_printing && b.rule_box == a.rule_box);
    CHECK(b.next == (a.next == SIZE_MAX ? SIZE_MAX : own + 1));
    CHECK(b.definition->story == 0 && b.definition->generated == a.definition->generated &&
          b.definition->columns == a.definition->columns &&
          b.definition->column_set == a.definition->column_set &&
          !memcmp(b.definition->lengths, a.definition->lengths, sizeof(a.definition->lengths)));
    CHECK(litryn_publishing_frame_bounds(view, own) == litryn_publishing_frame_bounds(graph, at));
    const size_t next = litryn_publishing_next_column_frame(graph, at);
    CHECK(litryn_publishing_next_column_frame(view, own) ==
          litryn_text_stand_own_frame(stand, next).own);
    for (size_t i = 0; i < a.definition->columns; ++i)
    {
        litryn_publishing_column_box x = {0};
        litryn_publishing_column_box y = {0};
        const litryn_result made = litryn_publishing_column_materialize(graph, at, i, &x);
        CHECK(litryn_publishing_column_materialize(view, own, i, &y) == made && made == LITRYN_OK);
        CHECK(x.page == a.page && y.page == b.page && x.frame == at && y.frame == own &&
              x.column == i && y.column == i && x.side == y.side && x.left == y.left &&
              x.right == y.right && x.top == y.top && x.bottom == y.bottom);
        litryn_publishing_wrap_block p[STAND_BLOCKS];
        litryn_publishing_wrap_block q[STAND_BLOCKS];
        size_t there = 0;
        size_t here = 0;
        CHECK(litryn_publishing_wraps(graph, at, i, p, STAND_BLOCKS, &there) == LITRYN_OK &&
              litryn_publishing_wraps(view, own, i, q, STAND_BLOCKS, &here) == LITRYN_OK &&
              there == here && here <= STAND_BLOCKS);
        for (size_t k = 0; k < here; ++k)
        {
            CHECK(p[k].top == q[k].top && p[k].bottom == q[k].bottom && p[k].left == q[k].left &&
                  p[k].right == q[k].right && p[k].column == q[k].column);
        }
        /* An object the text stands beside the first of its frames shows in this one as there. */
        const litryn_publishing_wrap around = {.kind = LITRYN_PUBLISHING_WRAP_BOUNDS};
        const litryn_layout_unit box[4] = {x.left, x.top, x.left + LITRYN_LAYOUT_ONE_INCH,
                                           x.top + LITRYN_LAYOUT_ONE_INCH};
        litryn_publishing_wrap_block over = {0};
        litryn_publishing_wrap_block under = {0};
        bool made_there = false;
        bool made_here = false;
        CHECK(litryn_publishing_wrap_box(graph, at, box, &around, at, i, &over, &made_there) ==
                  LITRYN_OK &&
              litryn_publishing_wrap_box(view, own, box, &around, own, i, &under, &made_here) ==
                  LITRYN_OK &&
              made_there && made_here && over.top == under.top && over.left == under.left &&
              over.bottom == under.bottom && over.right == under.right);
        litryn_layout_unit shown[4];
        litryn_layout_unit shown_here[4];
        CHECK(litryn_publishing_frame_box(graph, at, box, shown) == LITRYN_OK &&
              litryn_publishing_frame_box(view, own, box, shown_here) == LITRYN_OK &&
              !memcmp(shown, shown_here, sizeof(shown)));
    }
    return true;
}

/* The pages of the text's flow in ranges of alike pages, as layout walks them: each range's pages
 * have the columns of the first period of it. */
static bool stand_ranges_hold(const litryn_publishing *view, const litryn_publishing_view *own)
{
    size_t boundary = 0;
    for (size_t at = own->stories[0].first_frame; at != SIZE_MAX;)
    {
        const litryn_publishing_frame_view head = litryn_publishing_frame_at(view, at);
        if (!head.definition->generated)
        {
            at = head.next;
            continue;
        }
        const litryn_publishing_geometry_range range = litryn_publishing_geometry_at(
            view, LITRYN_PUBLISHING_BODY_GEOMETRY, head.page, &boundary);
        CHECK(range.count && range.period && range.period <= range.count &&
              range.count <= own->frame_count - at);
        for (size_t k = 0; k < range.count; ++k)
        {
            litryn_publishing_column_box a;
            litryn_publishing_column_box b;
            CHECK(litryn_publishing_column_materialize(view, at + k, 0, &a) == LITRYN_OK &&
                  litryn_publishing_column_materialize(view, at + k % range.period, 0, &b) ==
                      LITRYN_OK);
            CHECK(a.page == head.page + k && a.side == b.side && a.left == b.left &&
                  a.right == b.right);
        }
        at = range.count == own->frame_count - at ? SIZE_MAX : at + range.count;
    }
    return true;
}

/* Whether each page and frame both stands have is one of the publication's, by their numbers. */
static bool stands_agree(const litryn_text_stand *a, const litryn_text_stand *b)
{
    bool agree = true;
    for (size_t i = 0; i < a->pages.count && i < b->pages.count; ++i)
    {
        const litryn_text_page page = {i};
        agree = agree && litryn_text_stand_page(a, page) == litryn_text_stand_page(b, page);
    }
    for (size_t i = 0; i < a->frames.count && i < b->frames.count; ++i)
    {
        const litryn_text_frame frame = {i};
        agree = agree && litryn_text_stand_frame(a, frame) == litryn_text_stand_frame(b, frame);
    }
    return agree;
}

/* Text `story` of the graph on its own pages: each of its pages and frames is the whole graph's,
 * and it has no other. */
static bool stand_holds(const litryn_publishing *graph, size_t story)
{
    const litryn_allocator a = litryn_allocator_system();
    litryn_text_stand stand;
    litryn_publishing *view = NULL;
    CHECK(litryn_text_stand_make(a, graph, story, &stand) == LITRYN_OK &&
          litryn_publishing_text_view(a, graph, story, &stand, &view) == LITRYN_OK);
    litryn_publishing_view whole;
    litryn_publishing_view own;
    CHECK(litryn_publishing_get(graph, &whole) == LITRYN_OK &&
          litryn_publishing_get(view, &own) == LITRYN_OK);
    CHECK(own.story_count == 1 && own.page_count == stand.pages.count &&
          own.frame_count == stand.frames.count && whole.page_count <= STAND_PAGES);
    bool on[STAND_PAGES] = {false};
    size_t frames = 0;
    for (size_t at = litryn_publishing_story_at(graph, story).first_frame; at != SIZE_MAX; ++frames)
    {
        CHECK(frames < own.frame_count && stand_frame_holds(graph, at, view, frames, &stand));
        const litryn_publishing_frame_view f = litryn_publishing_frame_at(graph, at);
        on[f.page] = true;
        at = f.next;
    }
    CHECK(frames == own.frame_count && own.stories[0].first_frame == (frames ? 0 : SIZE_MAX));
    CHECK(!litryn_publishing_frame_at(view, frames).definition &&
          litryn_text_stand_frame(&stand, (litryn_text_frame){frames}) == SIZE_MAX &&
          litryn_text_stand_own_frame(&stand, whole.frame_count).own == SIZE_MAX);
    size_t pages = 0;
    for (size_t p = 0; p < whole.page_count; ++p)
    {
        CHECK(litryn_text_stand_before(&stand, p) == pages &&
              litryn_text_stand_own(&stand, p).own == (on[p] ? pages : SIZE_MAX));
        if (!on[p])
        {
            continue;
        }
        const litryn_publishing_page_view x = litryn_publishing_page_at(graph, p);
        const litryn_publishing_page_view y = litryn_publishing_page_at(view, pages);
        CHECK(litryn_text_stand_page(&stand, (litryn_text_page){pages}) == p &&
              litryn_publishing_page_definition_at(view, pages) ==
                  litryn_publishing_page_definition_at(graph, p));
        CHECK(x.definition == y.definition && x.id == y.id && x.label == y.label &&
              x.number == y.number && x.occurrence == y.occurrence);
        ++pages;
    }
    CHECK(pages == own.page_count && !litryn_publishing_page_definition_at(view, pages) &&
          litryn_text_stand_before(&stand, whole.page_count) == pages &&
          litryn_text_stand_page(&stand, (litryn_text_page){pages}) == SIZE_MAX &&
          litryn_text_stand_page(&stand, (litryn_text_page){SIZE_MAX}) == SIZE_MAX &&
          litryn_text_stand_own(&stand, whole.page_count).own == SIZE_MAX &&
          litryn_text_stand_own(&stand, SIZE_MAX).own == SIZE_MAX);
    CHECK(stand_ranges_hold(view, &own));
    CHECK(litryn_publishing_alignment_side(&own, 0) ==
          litryn_publishing_alignment_side(&whole, story));
    size_t wraps = 0;
    for (size_t i = 0; i < whole.anchor_wrap_count; ++i)
    {
        const litryn_publishing_anchor_wrap *w = whole.anchor_wraps + i;
        if (w->story != story)
        {
            continue;
        }
        const litryn_publishing_anchor_wrap *mine = own.anchor_wraps + wraps++;
        CHECK(wraps <= own.anchor_wrap_count && mine->story == 0 && mine->link == w->link &&
              mine->frame == litryn_text_stand_own_frame(&stand, w->frame).own &&
              mine->page == litryn_text_stand_own(&stand, w->page).own && mine->at == w->at);
    }
    CHECK(wraps == own.anchor_wrap_count);
    /* A copy is the same place and holds nothing of the first. */
    litryn_text_stand copy;
    CHECK(litryn_text_stand_copy(a, &stand, &copy) == LITRYN_OK && stands_agree(&stand, &copy));
    litryn_publishing_destroy(view);
    litryn_text_stand_destroy(a, &stand);
    CHECK(copy.pages.count == pages && copy.frames.count == frames);
    litryn_text_stand_destroy(a, &copy);
    return true;
}

/* The names of a graph's source stories that stand where those of the same name in another graph
 * do, as far as both go: in the graph's order, a space after each. */
static bool texts_that_stay(const litryn_publishing *first, const litryn_publishing *other,
                            char *kept, size_t room)
{
    const litryn_allocator a = litryn_allocator_system();
    litryn_publishing_view v;
    litryn_publishing_view w;
    CHECK(litryn_publishing_get(first, &v) == LITRYN_OK &&
          litryn_publishing_get(other, &w) == LITRYN_OK);
    kept[0] = 0;
    for (size_t i = 0; i < v.source_story_count; ++i)
    {
        size_t k = 0;
        while (k < w.source_story_count && strcmp(v.stories[i].id, w.stories[k].id) != 0)
        {
            ++k;
        }
        litryn_text_stand x;
        litryn_text_stand y;
        CHECK(k < w.source_story_count && litryn_text_stand_make(a, first, i, &x) == LITRYN_OK &&
              litryn_text_stand_make(a, other, k, &y) == LITRYN_OK);
        if (stands_agree(&x, &y))
        {
            const size_t length = strlen(kept);
            CHECK(length + strlen(v.stories[i].id) + 2 <= room);
            snprintf(kept + length, room - length, "%s ", v.stories[i].id);
        }
        litryn_text_stand_destroy(a, &y);
        litryn_text_stand_destroy(a, &x);
    }
    return true;
}

/* Every allocation of a stand, its copy and its view refused in turn: nothing is left. */
static bool stand_refusals(const litryn_publishing *graph, size_t story)
{
    test_allocator_state memory = {0};
    const litryn_allocator a = test_allocator_make(&memory);
    for (size_t i = 1;; ++i)
    {
        memory.fail_on_attempt = memory.attempts + i;
        litryn_text_stand stand;
        litryn_text_stand copy = {0};
        litryn_publishing *view = NULL;
        litryn_result r = litryn_text_stand_make(a, graph, story, &stand);
        if (r == LITRYN_OK)
        {
            r = litryn_text_stand_copy(a, &stand, &copy);
            r = r == LITRYN_OK ? litryn_publishing_text_view(a, graph, story, &stand, &view) : r;
        }
        CHECK(r == LITRYN_OK || (r == LITRYN_ERROR_OUT_OF_MEMORY && !view));
        litryn_publishing_destroy(view);
        litryn_text_stand_destroy(a, &copy);
        litryn_text_stand_destroy(a, &stand);
        CHECK(!memory.live_count && !memory.metadata_error);
        if (r == LITRYN_OK)
        {
            CHECK(i > 2);
            return true;
        }
    }
}

/* A flow that a page written in its text interrupts, a text through frames out of the pages'
 * order, one on no page, a flow of one page and a header's copies, objects of one text reaching
 * another's columns among them. */
static bool texts_on_their_own_pages(void)
{
    static const char text[] =
        "\\document(binding: left)\n"
        "\\artwork(head){\\frame(n,x:1in,y:0.25in,width:1in,height:0.5in){Head}}\n"
        "\\artwork(bar){\\rectangle(x:1in,y:4in,width:1in,height:1in,fill:black,wrap:bounds)}\n"
        "\\page(one,width:6in,height:6in,decorations:[bar]){"
        "\\frame(a,x:1in,y:1in,width:4in,height:4in,columns:2,gutter:0.25in)}\n"
        "\\paginate(flow,width:6in,height:8in,columns:2,gutter:0.25in,"
        "margin:(inside:1in,outside:0.5in,top:1in,bottom:1in),decorations:[head,bar]){First.\n"
        "\n"
        "\\page(kept,width:6in,height:6in){"
        "\\frame(b,x:1in,y:1in,width:2in,height:2in)\\frame(c,x:3in,y:3in,width:2in,height:2in)}\n"
        "\n"
        "Last.}\n"
        "\\page(two,width:6in,height:6in){\\frame(d,x:0.5in,y:1in,width:3in,height:2in)}\n"
        "\\story(thread,through:[d,a,c,b]){Thread.}\n"
        "\\story(nowhere,through:[]){Nowhere.}\n"
        "\\paginate(short,width:6in,height:8in){Short.}\n";
    /* An object of the flow's text on its fifth page and one of the thread's in its second
     * frame, the first page's, whose columns it reaches. */
    litryn_publishing_report found;
    const unsigned counts[] = {7, 1};
    const unsigned after[] = {3};
    litryn_publishing_occurrences at = {
        .counts = counts, .count = 2, .after = after, .after_count = 1};
    CHECK(detached_pages(text, &at, &found));
    litryn_publishing_view v;
    CHECK(litryn_publishing_get(found.result, &v) == LITRYN_OK && v.page_count == 11 &&
          v.sequence_count == 2);
    litryn_publishing_anchor_wrap wraps[2] = {0};
    const size_t flow = v.sequences[0].story;
    size_t thread = 0;
    while (thread < v.source_story_count && strcmp(v.stories[thread].id, "thread") != 0)
    {
        ++thread;
    }
    CHECK(thread < v.source_story_count);
    const size_t held[2] = {
        v.sequences[0].first_frame + 4,
        litryn_publishing_frame_at(v.order, v.stories[thread].first_frame).next};
    for (size_t i = 0; i < 2; ++i)
    {
        litryn_publishing_column_box box;
        CHECK(litryn_publishing_column_materialize(found.result, held[i], 0, &box) == LITRYN_OK);
        wraps[i] = (litryn_publishing_anchor_wrap){.story = i ? thread : flow,
                                                   .link = i ? 1 : 4,
                                                   .side = box.side,
                                                   .at = 3 + i,
                                                   .box = {box.left, box.top,
                                                           box.left + LITRYN_LAYOUT_ONE_INCH,
                                                           box.top + LITRYN_LAYOUT_ONE_INCH},
                                                   .wrap = {.kind = LITRYN_PUBLISHING_WRAP_BOUNDS}};
    }
    if (flow > thread)
    {
        const litryn_publishing_anchor_wrap swap = wraps[0];
        wraps[0] = wraps[1];
        wraps[1] = swap;
    }
    litryn_publishing_report_destroy(&found);
    at.anchor_wraps = wraps;
    at.anchor_wrap_count = 2;
    litryn_publishing_report graph;
    CHECK(detached_pages(text, &at, &graph));
    CHECK(litryn_publishing_get(graph.result, &v) == LITRYN_OK && v.anchor_wrap_count == 2 &&
          v.copy_count > 7);
    for (size_t i = 0; i < v.story_count; ++i)
    {
        CHECK(stand_holds(graph.result, i) && stand_refusals(graph.result, i));
    }
    /* The thread stands on four frames of three pages, told in its own order and theirs. */
    const litryn_allocator a = litryn_allocator_system();
    litryn_text_stand stand;
    CHECK(litryn_text_stand_make(a, graph.result, thread, &stand) == LITRYN_OK &&
          stand.frames.count == 4 && stand.pages.count == 3);
    size_t pages[4];
    for (size_t i = 0; i < 4; ++i)
    {
        const size_t frame = litryn_text_stand_frame(&stand, (litryn_text_frame){i});
        pages[i] =
            litryn_text_stand_own(&stand, litryn_publishing_frame_at(v.order, frame).page).own;
    }
    CHECK(pages[0] == 2 && pages[1] == 0 && pages[2] == 1 && pages[3] == 1);
    /* Another text's stand is another, and a view of a view is refused. */
    litryn_text_stand other;
    litryn_publishing *view = NULL;
    litryn_publishing *twice = NULL;
    CHECK(litryn_text_stand_make(a, graph.result, flow, &other) == LITRYN_OK &&
          other.pages.count == 7 && other.pages.run_count == 2 && other.frames.run_count == 1);
    CHECK(litryn_publishing_text_view(a, graph.result, flow, &other, &view) == LITRYN_OK &&
          litryn_publishing_text_view(a, view, 0, &other, &twice) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          litryn_text_stand_make(a, view, 0, &stand) == LITRYN_ERROR_INVALID_ARGUMENT && !twice);
    litryn_publishing_destroy(view);
    litryn_text_stand_destroy(a, &other);
    litryn_text_stand_destroy(a, &stand);
    CHECK(litryn_text_stand_make(a, graph.result, v.story_count, &other) ==
          LITRYN_ERROR_INVALID_ARGUMENT);

    /* A page more of a text leaves the numbers of its own and of what comes before it. */
    static const struct
    {
        unsigned counts[2];
        const char *kept;
    } longer[] = {{{7, 1}, "flow thread nowhere short "},
                  {{8, 1}, "flow nowhere "},
                  {{7, 2}, "flow thread nowhere short "}};

    for (size_t i = 0; i < sizeof(longer) / sizeof(*longer); ++i)
    {
        const litryn_publishing_occurrences now = {
            .counts = longer[i].counts, .count = 2, .after = after, .after_count = 1};
        litryn_publishing_report more;
        char kept[64];
        CHECK(detached_pages(text, &now, &more) &&
              texts_that_stay(graph.result, more.result, kept, sizeof(kept)));
        if (strcmp(kept, longer[i].kept) != 0)
        {
            fprintf(stderr, "texts whose numbers stay: %s\n", kept);
        }
        CHECK(!strcmp(kept, longer[i].kept));
        litryn_publishing_report_destroy(&more);
    }
    litryn_publishing_report_destroy(&graph);
    puts("PASS a text's own pages: a flow with a page written in it, frames out of the pages' "
         "order, copies and no page, each frame, page, column and wrap the whole graph's");
    return true;
}
#endif
