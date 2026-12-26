/* The text's own objects with a wrap (PARAGRAPH_OPTIMIZATION "Objects with a wrap"), in the random
 * flows of the free cases with columns side by side on pages: the text and the objects come out as
 * the rule states them, set anew around each object in turn, however much of the text was kept
 * between, and with a store's plans, a walk's too, at every change. */

enum
{
    OBJECT_KINDS = 5, /* Letters past the text's: the paragraph is an object. */
    OBJECT_MOST = 2 * FREE_PARAGRAPHS,
    OBJECT_COLUMNS = 3,
    OBJECT_APART = 330 /* From one column's left to the next one's. */
};

typedef enum object_place
{
    OBJECT_ABOVE,
    OBJECT_TOP,
    OBJECT_BOTTOM,
    OBJECT_FREE,
    OBJECT_MARGIN
} object_place;

typedef struct object_spec
{
    object_place place;
    litryn_layout_unit x, y, width, height, gap;
    bool column;
} object_spec;

typedef struct object_flow
{
    free_flow *f;
    size_t columns;
    object_spec own[OBJECT_KINDS], in_line[FREE_KINDS][2];
    size_t at[FREE_KINDS][2]; /* Where a kind's paragraphs hold one; past their ends, none. */
    const char *text[FREE_PARAGRAPHS];
    size_t length[FREE_PARAGRAPHS], count;
} object_flow;

static const object_spec *object_named(const object_flow *f, size_t paragraph, size_t at,
                                       bool in_line)
{
    const size_t kind = (size_t)(f->text[paragraph][0] - 'A');
    return !in_line ? &f->own[kind - FREE_KINDS] : &f->in_line[kind][f->at[kind][0] == at ? 0 : 1];
}

static bool object_read(void *user, size_t paragraph, size_t at, litryn_paragraph_object *object)
{
    const object_flow *f = user;
    const size_t kind = (size_t)(f->text[paragraph][0] - 'A');
    object->paragraph = paragraph;
    if (kind >= FREE_KINDS)
    {
        object->at = 0;
        object->in_line = false;
        const object_place place = f->own[kind - FREE_KINDS].place;
        object->edge = place == OBJECT_TOP || place == OBJECT_BOTTOM;
        object->above = place == OBJECT_ABOVE;
        return !at;
    }
    for (size_t i = 0; i < 2; ++i)
        if (f->at[kind][i] >= at && f->at[kind][i] < f->length[paragraph])
        {
            object->at = f->at[kind][i];
            object->in_line = true;
            object->edge = object->above = false;
            return true;
        }
    return false;
}

static size_t object_next(void *user, size_t from)
{
    const object_flow *f = user;
    litryn_paragraph_object object;
    while (from < f->count && !object_read(user, from, 0, &object))
        ++from;
    return from < f->count ? from : SIZE_MAX;
}

static litryn_layout_unit object_reach(const litryn_paragraph_object *before, size_t count,
                                       unsigned pile, litryn_layout_unit none)
{
    while (count--)
        if (before[count].pile == pile)
            return before[count].reach;
    return none;
}

static litryn_result object_place_at(void *user, const litryn_paragraph_object_lines *lines,
                                     const litryn_paragraph_object *before, size_t count,
                                     litryn_paragraph_object *o, bool *fits, litryn_vector *blocks)
{
    const object_flow *f = user;
    const object_spec *s = object_named(f, o->paragraph, o->at, o->in_line);
    const size_t r = o->region;
    const litryn_layout_unit extent = f->f->regions[r].extent;
    const litryn_layout_unit left = (litryn_layout_unit)(r % f->columns) * OBJECT_APART;
    /* As a drag or its own text moves it. */
    const litryn_layout_unit down = (litryn_layout_unit)(f->length[o->paragraph] % 7) * FREE_UNIT;
    const litryn_layout_unit by =
        lines->next_region / f->columns == r / f->columns && lines->next_region < f->f->region_count
            ? lines->next_top
            : lines->top;
    o->page = r / f->columns;
    litryn_layout_unit x = left + s->x;
    litryn_layout_unit y = 0;
    o->pile = 0;
    o->reach = 0;
    o->left_out = false;
    switch (s->place)
    {
        case OBJECT_ABOVE:
            y = (lines->text_end == INT64_MIN ? 0 : lines->text_end) + s->gap;
            break;
        case OBJECT_TOP:
            o->pile = (unsigned)(3 * r + 1);
            y = object_reach(before, count, o->pile, 0);
            o->reach = y + s->height + s->gap;
            break;
        case OBJECT_BOTTOM:
            o->pile = (unsigned)(3 * r + 2);
            y = object_reach(before, count, o->pile, extent) - s->height;
            o->reach = y - s->gap;
            break;
        case OBJECT_FREE:
            y = by + s->y + down;
            break;
        case OBJECT_MARGIN:
        {
            o->pile = (unsigned)(3 * o->page + 3);
            y = object_reach(before, count, o->pile, INT64_MIN);
            y = y > by ? y : by;
            o->left_out = y + s->height > extent;
            x = s->x;
            break;
        }
    }
    *fits = y + s->height <= extent;
    o->box[0] = x;
    o->box[1] = y;
    o->box[2] = x + s->width;
    o->box[3] = y + s->height;
    if (o->left_out)
    {
        o->pile = 0;
        return LITRYN_OK;
    }
    if (s->place == OBJECT_MARGIN)
        o->reach = o->box[3];
    for (size_t k = 0; k < f->columns; ++k)
    {
        const size_t at = o->page * f->columns + k;
        if (at >= f->f->region_count)
            break;
        const litryn_layout_unit from = (litryn_layout_unit)k * OBJECT_APART;
        const litryn_layout_unit measure = f->f->regions[at].measure;
        litryn_paragraph_wrap w = {.region = at,
                                   .top = o->box[1] - s->gap,
                                   .bottom = o->box[3] + s->gap,
                                   .left = o->box[0] - from,
                                   .right = o->box[2] - from,
                                   .column = s->column};
        w.left = w.left < 0 ? 0 : w.left;
        w.right = w.right > measure ? measure : w.right;
        if (w.left < w.right && w.bottom > 0 && w.top < f->f->regions[at].extent)
        {
            const litryn_result status = litryn_vector_append(blocks, &w, 1);
            if (status != LITRYN_OK)
                return status;
        }
    }
    return LITRYN_OK;
}

/* A paragraph that is an object and nothing else has a line of no extent. */
static litryn_result object_height(void *user, const litryn_line_compose_view *v, size_t line,
                                   litryn_paragraph_vertical *out)
{
    const litryn_line_compose_line at = litryn_line_compose_line_at(v, line);
    if (at.display_length == 1 && *litryn_line_compose_text(v, at.display_start) > 'F' &&
        *litryn_line_compose_text(v, at.display_start) < 'Q')
    {
        *out = (litryn_paragraph_vertical){0};
        return LITRYN_OK;
    }
    return free_height(((const object_flow *)user)->f, v, line, out);
}

static litryn_result object_certify(void *user,
                                    const litryn_paragraph_vertical_intrinsic_request *q,
                                    litryn_paragraph_vertical_certificate *out)
{
    const object_flow *f = user;
    const litryn_result status = free_certify(f->f, q, out);
    if (f->length[q->paragraph] == 1 && f->text[q->paragraph][0] > 'F')
        out->vertical = (litryn_paragraph_vertical){0};
    return status;
}

/* An object placed by the rule, and the blocks its wrap makes. */
typedef struct object_stood
{
    litryn_paragraph_object object;
    litryn_paragraph_wrap blocks[OBJECT_COLUMNS];
    size_t block_count, group, floor;
    bool past; /* It went on past every region: only its group's floor stands. */
} object_stood;

typedef struct object_rule
{
    object_stood edges[OBJECT_MOST], lines[OBJECT_MOST];
    size_t edge_count, line_count, placed_count, builds;
    size_t floors[FREE_PARAGRAPHS];
    litryn_paragraph_wrap wraps[FREE_BLOCKS + OBJECT_MOST * OBJECT_COLUMNS];
    litryn_paragraph_object placed[OBJECT_MOST];
} object_rule;

/* The text set around the given blocks and those of the objects so far, from their floors. */
static bool object_plain(object_rule *w, const litryn_paragraph_optimizer_request *q,
                         const litryn_paragraph_interactive_options *o, size_t paragraphs,
                         litryn_paragraph_optimizer_report *report,
                         litryn_paragraph_optimizer_view *v)
{
    litryn_paragraph_flow flow = *q->flow;
    size_t n = 0;
    for (size_t r = 0; r < flow.region_count; ++r)
    {
        for (size_t i = 0; i < flow.wrap_count; ++i)
            if (flow.wraps[i].region == r)
                w->wraps[n++] = flow.wraps[i];
        for (size_t k = 0; k < w->edge_count + w->line_count; ++k)
        {
            const object_stood *s = k < w->edge_count ? &w->edges[k] : &w->lines[k - w->edge_count];
            for (size_t i = 0; i < s->block_count; ++i)
                if (s->blocks[i].region == r)
                    w->wraps[n++] = s->blocks[i];
        }
    }
    memset(w->floors, 0, sizeof(w->floors));
    for (size_t k = 0; k < w->line_count; ++k)
        if (w->lines[k].floor > w->floors[w->lines[k].group])
            w->floors[w->lines[k].group] = w->lines[k].floor;
    flow.objects = NULL;
    flow.wraps = n ? w->wraps : NULL;
    flow.wrap_count = n;
    flow.start_regions = w->floors;
    flow.start_region_count = paragraphs;
    litryn_paragraph_optimizer_request plain = *q;
    plain.flow = &flow;
    ++w->builds;
    CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &plain, o,
                                                       report) == LITRYN_OK &&
          report->result && litryn_paragraph_optimizer_get(report->result, v) == LITRYN_OK);
    return true;
}

static litryn_paragraph_flow_line object_flow_line(const litryn_paragraph_optimizer_view *v,
                                                   size_t i)
{
    return litryn_paragraph_optimizer_line_at(v->result, i).flow;
}

/* What the text set so far gives object `o`; false where its line is past every region. */
static bool object_lines_of(const object_flow *f, const litryn_paragraph_optimizer_view *v,
                            const litryn_paragraph_object *o, litryn_paragraph_object_lines *out)
{
    const litryn_paragraph_optimizer_paragraph p =
        litryn_paragraph_optimizer_paragraph_at(v->result, o->paragraph);
    const size_t origin =
        o->at + litryn_paragraph_optimizer_line_at(v->result, p.first_line).selected.logical_start;
    size_t line = p.first_line;
    while (line + 1 < p.first_line + p.line_count &&
           litryn_paragraph_optimizer_line_at(v->result, line).selected.consumed_boundary <= origin)
        ++line;
    const litryn_paragraph_flow_line own = object_flow_line(v, line);
    *out = (litryn_paragraph_object_lines){own.region, own.region, own.block_start, own.block_start,
                                           INT64_MIN};
    if (!o->in_line && o->paragraph + 1 < f->count && f->f->keep[o->paragraph].with_next)
    {
        const litryn_paragraph_flow_line next = object_flow_line(
            v, litryn_paragraph_optimizer_paragraph_at(v->result, o->paragraph + 1).first_line);
        out->next_region = next.region;
        out->next_top = next.block_start;
    }
    while (o->above && line--)
    {
        const litryn_paragraph_flow_line before = object_flow_line(v, line);
        if (before.region != own.region)
            break;
        if (before.above + before.below)
        {
            out->text_end = before.block_start + before.above + before.below;
            break;
        }
    }
    return own.region < f->f->region_count;
}

static int object_order(const void *a, const void *b)
{
    const litryn_paragraph_object *x = a;
    const litryn_paragraph_object *y = b;
    return x->paragraph != y->paragraph ? (x->paragraph < y->paragraph ? -1 : 1)
           : x->at != y->at             ? (x->at < y->at ? -1 : 1)
                                        : 0;
}

/* The objects placed so far, as written. */
static void object_gather(object_rule *w)
{
    w->placed_count = 0;
    for (size_t k = 0; k < w->edge_count; ++k)
        w->placed[w->placed_count++] = w->edges[k].object;
    for (size_t k = 0; k < w->line_count; ++k)
        if (!w->lines[k].past)
            w->placed[w->placed_count++] = w->lines[k].object;
    qsort(w->placed, w->placed_count, sizeof(*w->placed), object_order);
}

/* The rule by its words: every object in the order written, each placed in the text set anew
 * around those before it; after one at its column's top or foot, which stays, from the first
 * again. */
static bool object_restated(const object_flow *f, const litryn_paragraph_optimizer_request *q,
                            const litryn_paragraph_interactive_options *o, object_rule *w,
                            litryn_paragraph_optimizer_report *report,
                            litryn_paragraph_optimizer_view *v)
{
    litryn_vector blocks;
    CHECK(litryn_vector_init(&blocks, litryn_allocator_system(), sizeof(litryn_paragraph_wrap),
                             _Alignof(litryn_paragraph_wrap)) == LITRYN_OK);
    w->edge_count = w->line_count = w->builds = 0;
restart:
    w->line_count = 0;
    for (size_t p = object_next((void *)f, 0); p != SIZE_MAX; p = object_next((void *)f, p + 1))
    {
        litryn_paragraph_object read = {0};
        for (size_t at = 0; object_read((void *)f, p, at, &read); at = read.at + 1)
        {
            bool stands = false;
            for (size_t k = 0; k < w->edge_count; ++k)
                stands |= w->edges[k].object.paragraph == p && w->edges[k].object.at == read.at;
            size_t floor = 0;
            size_t group = p;
            while (f->f->keeps && group && f->f->keep[group - 1].with_next)
                --group;
            while (!stands)
            {
                object_stood *s = &w->lines[w->line_count];
                if (floor)
                {
                    /* Its group further on, which it holds there once it is placed. */
                    *s = (object_stood){.group = group, .floor = floor};
                    ++w->line_count;
                }
                CHECK(object_plain(w, q, o, f->count, report, v));
                w->line_count -= floor != 0;
                litryn_paragraph_object_lines lines;
                const bool paged = object_lines_of(f, v, &read, &lines);
                object_gather(w);
                bool fits = true;
                *s = (object_stood){.object = read, .group = group, .floor = floor, .past = !paged};
                s->object.region = lines.region;
                blocks.length = 0;
                if (paged)
                    CHECK(object_place_at((void *)f, &lines, w->placed, w->placed_count, &s->object,
                                          &fits, &blocks) == LITRYN_OK);
                const size_t first =
                    litryn_paragraph_optimizer_paragraph_at(v->result, group).first_line;
                const size_t opens = object_flow_line(v, first).region;
                const bool top = !first || object_flow_line(v, first - 1).region != opens;
                litryn_paragraph_optimizer_destroy(report->result);
                if (!paged)
                {
                    w->line_count += floor != 0;
                    break;
                }
                if (read.above && !fits && !top)
                {
                    floor = opens + 1;
                    continue;
                }
                CHECK(blocks.length <= OBJECT_COLUMNS);
                s->block_count = blocks.length;
                if (blocks.length)
                {
                    memcpy(s->blocks, blocks.data, blocks.length * sizeof(*s->blocks));
                }
                if (read.edge)
                {
                    w->edges[w->edge_count++] = *s;
                    goto restart;
                }
                ++w->line_count;
                break;
            }
        }
    }
    litryn_vector_destroy(&blocks);
    CHECK(object_plain(w, q, o, f->count, report, v));
    object_gather(w);
    return true;
}

/* The same text around the same objects; a floor's reason is the build's that raised it. */
static bool object_same(const object_rule *w, const litryn_paragraph_optimizer_view *expected,
                        const litryn_paragraph_optimizer_view *v)
{
    bool same = v->object_count == w->placed_count && v->line_count == expected->line_count &&
                value_fingerprint(v) == value_fingerprint(expected);
    for (size_t i = 0; same && i < v->object_count; ++i)
    {
        const litryn_paragraph_object *x = &v->objects[i];
        const litryn_paragraph_object *y = &w->placed[i];
        same = x->paragraph == y->paragraph && x->at == y->at && x->region == y->region &&
               x->page == y->page && x->left_out == y->left_out &&
               !memcmp(x->box, y->box, sizeof(x->box));
    }
    for (size_t i = 0; same && i < v->line_count; ++i)
    {
        const litryn_paragraph_flow_line x = object_flow_line(v, i);
        const litryn_paragraph_flow_line y = object_flow_line(expected, i);
        same = x.region == y.region && x.block_start == y.block_start && x.above == y.above &&
               x.below == y.below;
    }
    return same;
}

typedef struct object_counts
{
    size_t objects, around, builds, kept, floors, failures, walks, walked, several;
} object_counts;

static object_spec object_draw(uint64_t *r, object_place place)
{
    return (object_spec){.place = place,
                         .x = (litryn_layout_unit)draw(r, 420) - 100,
                         .y = ((litryn_layout_unit)draw(r, 160) - 80) * FREE_UNIT,
                         .width = 20 + (litryn_layout_unit)draw(r, 240),
                         .height = (litryn_layout_unit)(5 + draw(r, 90)) * FREE_UNIT,
                         .gap = (litryn_layout_unit)draw(r, 12) * FREE_UNIT,
                         .column = draw(r, 8) == 0};
}

static void object_draw_all(uint64_t *r, object_flow *o)
{
    for (size_t i = 0; i < OBJECT_KINDS; ++i)
        o->own[i] = object_draw(r, (object_place)i);
    for (size_t i = 0; i < FREE_KINDS; ++i)
    {
        const bool holds = draw(r, 3) == 0;
        o->at[i][0] = holds ? draw(r, 30) : FREE_TEXT;
        o->at[i][1] = holds && draw(r, 2) ? o->at[i][0] + 1 + draw(r, 30) : FREE_TEXT;
        for (size_t k = 0; k < 2; ++k)
            o->in_line[i][k] = object_draw(r, draw(r, 2) ? OBJECT_FREE : OBJECT_MARGIN);
    }
}

static void object_paragraphs(object_flow *o, const char *text, size_t count)
{
    free_paragraphs(o->f, text, NULL, count);
    o->count = count;
    for (size_t i = 0; i < count; ++i)
    {
        const char *end = strstr(text, "\n\n");
        o->text[i] = text;
        o->length[i] = end ? (size_t)(end - text) : strlen(text);
        text = end ? end + 2 : "";
        if (o->text[i][0] > 'F')
        {
            /* An object goes with the text after it, and has neither space nor indent. */
            o->f->spaces[i] = (litryn_paragraph_block_space){0};
            o->f->keep[i] = (litryn_paragraph_keep){.with_next = i + 1 < count};
            o->f->indent[i] = o->f->line_indents[2 * i] = 0;
        }
    }
}

/* The changes as the caller of a local edit names them. An object that the text ends with is kept
 * with a paragraph after it once there is one: it is of a change there. */
static void object_walk(const object_flow *o, const litryn_vector *changed, size_t was,
                        litryn_edit_range edits[FREE_EDITS])
{
    size_t moved = 0; /* Modular. */
    for (size_t i = 0; i < changed->length; ++i)
    {
        litryn_edit_range *x = &edits[i];
        *x = ((const litryn_edit_range *)changed->data)[i];
        if (x->end == was && x->start && o->text[x->start + moved - 1][0] > 'F')
        {
            --x->start;
            ++x->length;
        }
        moved += x->length - (x->end - x->start);
    }
}

static bool object_flow_edits(uint64_t seed, object_counts *counts)
{
    uint64_t r = (seed + 1) * 0xd1342543de82ef95u;
    spacing p = {0};
    p.stretch = (int64_t)draw(&r, 3) * 8;
    p.shrink = (int64_t)draw(&r, 3) * 5;
    size_t every = draw(&r, 2) ? 3 + draw(&r, 2) : 0;
    free_flow f = {0};
    object_flow o = {.f = &f, .columns = 1 + draw(&r, OBJECT_COLUMNS)};
    f.region_count = 1 + draw(&r, FREE_REGIONS);
    f.keeps = draw(&r, 5) != 0;
    f.indents = draw(&r, 3) == 0;
    f.composers = draw(&r, 4) == 0;
    f.shapes = draw(&r, 5) == 0;
    f.certified = draw(&r, 2) != 0;
    const size_t letters = FREE_KINDS + (f.keeps ? OBJECT_KINDS : 0);
    const bool alike = draw(&r, 4) != 0;
    for (size_t i = 0; i < f.region_count; ++i)
    {
        free_region(&r, &f, i, alike);
        f.shaped[i] = f.shapes ? draw(&r, 4) : 0;
        f.shaped[i] += f.shaped[i] ? 4 * (1 + i) : 0;
    }
    free_kinds_draw(&r, &f);
    object_draw_all(&r, &o);
    for (size_t n = draw(&r, 3); n; --n)
        free_add(&f, free_block(&r, &f));
    free_clip(&f);
    char text[FREE_TEXT];
    size_t n = 0;
    size_t paragraphs = 0;
    for (size_t i = 0, most = 2 + draw(&r, draw(&r, 3) ? 7 : FREE_PARAGRAPHS - 6);
         i < most && n < FREE_TEXT - 700; ++i, ++paragraphs)
    {
        const char letter = (char)('A' + draw(&r, letters));
        n += (size_t)snprintf(text + n, 4, "%s%c", i ? "\n\n" : "", letter);
        n += letter > 'F' ? 0 : free_words(&r, text + n, draw(&r, 16), f.certified ? 0 : FREE_TALL);
    }
    static const char *const names[] = {
        "interactive", "complete", "kept", "verified", "failing", "walked and verified", "walked"};

    enum
    {
        WAYS = sizeof(names) / sizeof(*names),
        KEPT = 2,    /* The first with a store. */
        FAILING = 4, /* As a local edit too, with every other seed. */
        WALKED = 5   /* The first that is always one. */
    };

    test_allocator_state memory = {0};
    size_t made = 0; /* The allocations of the last build with it. */
    litryn_paragraph_reuse *reuse[WAYS] = {NULL};
    for (unsigned way = KEPT; way < WAYS; ++way)
        CHECK(litryn_paragraph_reuse_create(way == FAILING ? test_allocator_make(&memory)
                                                           : litryn_allocator_system(),
                                            &reuse[way]) == LITRYN_OK);
    litryn_typesetting_result *shaping = NULL;
    static object_rule rule;
    litryn_vector changed; /* What a step changes of the text. */
    CHECK(litryn_vector_init(&changed, litryn_allocator_system(), sizeof(litryn_edit_range),
                             _Alignof(litryn_edit_range)) == LITRYN_OK);
    for (size_t e = 0; e < FREE_STEPS; ++e)
    {
        const size_t before = paragraphs;
        changed.length = 0;
        size_t what = e ? draw(&r, 7) : 7;
        if (what < 3)
        {
            paragraphs =
                free_edits(&r, text, paragraphs, letters, f.certified ? 0 : FREE_TALL, &changed);
            CHECK(paragraphs != SIZE_MAX);
            /* The flow or its objects now and then with it. */
            what = draw(&r, 3) ? 7 : 3 + draw(&r, 3);
        }
        counts->several += changed.length > 1;
        switch (what)
        {
            case 3:
                if (f.wrap_count && (f.wrap_count == FREE_BLOCKS || draw(&r, 2)))
                    free_take(&f, draw(&r, f.wrap_count));
                else
                    free_add(&f, free_block(&r, &f));
                break;
            case 4:
                free_region(&r, &f, draw(&r, f.region_count), alike);
                free_clip(&f);
                break;
            case 5:
            {
                /* The objects of one kind moved or sized. */
                const size_t kind = draw(&r, letters);
                object_spec *s =
                    kind < FREE_KINDS ? &o.in_line[kind][draw(&r, 2)] : &o.own[kind - FREE_KINDS];
                *s = object_draw(&r, s->place);
                break;
            }
            default:
                break;
        }
        setup s = {0};
        backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
        const litryn_edit_source source = {.stamp = e + 1,
                                           .from = e,
                                           .ranges = changed.data,
                                           .count = changed.length,
                                           .change = fixture_change};
        CHECK(create(&s.f, text, 0) && resolve(&s.f, &s.typography));
        CHECK(finish_shaping(&s, &b, LITRYN_TYPESETTING_AUTO, source, shaping));
        shaping = NULL;
        CHECK(s.bv.paragraph_count == paragraphs);
        const litryn_hyphenation_request points = {
            .linebreak = s.breaks.result, .provider = provide_every, .provider_user = &every};
        litryn_hyphenation_report h;
        CHECK(litryn_hyphenation_discover(litryn_allocator_system(), &points, &h) == LITRYN_OK &&
              h.result);
        object_paragraphs(&o, text, paragraphs);
        litryn_edit_range edits[FREE_EDITS];
        CHECK(changed.length <= FREE_EDITS);
        object_walk(&o, &changed, before, edits);
        const litryn_paragraph_objects objects = {
            .user = &o, .next = object_next, .read = object_read, .place = object_place_at};
        litryn_paragraph_flow flow = free_request(&f, paragraphs);
        flow.vertical = object_height;
        flow.vertical_intrinsic = f.certified ? object_certify : NULL;
        flow.vertical_user = &o;
        flow.objects = &objects;
        litryn_paragraph_optimizer_request q = request(&s, h.result, &b, &p, 140);
        q.flow = &flow;
        litryn_paragraph_interactive_options with = {.spacing_intrinsic = intrinsic,
                                                     .spacing_intrinsic_user = &p,
                                                     .discretionary_intrinsic = certify_bounded,
                                                     .discretionary_intrinsic_user = &b};
        litryn_paragraph_optimizer_report cold;
        litryn_paragraph_optimizer_view expected;
        CHECK(object_restated(&o, &q, &with, &rule, &cold, &expected));
        counts->builds += rule.builds;
        for (size_t i = 0; i < rule.line_count; ++i)
            counts->floors += rule.lines[i].floor != 0;
        bool good = true;
        for (unsigned way = 0; way < WAYS; ++way)
        {
            const unsigned char identity[] = {11};
            litryn_paragraph_optimizer_request w = q;
            with.complete_traversal = way == 1;
            if (way >= KEPT)
            {
                w.reuse = reuse[way];
                w.reuse_identity = identity;
                w.reuse_identity_length = sizeof(identity);
                w.reuse_verify = way % 2;
                w.shaped = &s.shaped;
            }
            const bool walk = e && (way >= WALKED || (way == FAILING && seed % 2));
            if (walk)
            {
                w.local_edit = true;
                w.edits = edits;
                w.edit_count = changed.length;
            }
            litryn_paragraph_optimizer_report report = {0};
            litryn_paragraph_optimizer_view v;
            const litryn_allocator from =
                way == FAILING ? test_allocator_make(&memory) : litryn_allocator_system();
            /* Every failed allocation leaves the store as it was: at two steps some of the
             * build's, about twenty, until it makes fewer and is the one compared. */
            const bool failing = way == FAILING && (e == seed % FREE_STEPS || e + 1 == FREE_STEPS);
            const size_t apart = failing ? 1 + made / 20 + (size_t)(seed % 7) : SIZE_MAX / 2;
            litryn_result status = LITRYN_ERROR_OUT_OF_MEMORY;
            for (size_t fail = apart; status != LITRYN_OK; fail += apart)
            {
                const size_t live = memory.live_count;
                const size_t began = memory.attempts;
                memory.fail_on_attempt = failing ? began + fail : 0;
                status = litryn_paragraph_optimizer_build_interactive(from, &w, &with, &report);
                memory.fail_on_attempt = 0;
                if (memory.attempts - began < fail)
                {
                    made = way == FAILING ? memory.attempts - began : made;
                    break;
                }
                CHECK(status == LITRYN_ERROR_OUT_OF_MEMORY && !report.result);
                CHECK(memory.live_count == live && !memory.metadata_error);
                ++counts->failures;
            }
            /* The last pass of a paragraph whose overflow no path avoids is searched in the window
             * of lines, but in the complete traversal. */
            const bool same =
                status == LITRYN_OK && report.result &&
                litryn_paragraph_optimizer_get(report.result, &v) == LITRYN_OK &&
                totals_match(&v) &&
                ((way == 1 && expected.totals->overflow) || object_same(&rule, &expected, &v));
            counts->objects += way ? 0 : report.work.objects_placed;
            counts->around += way ? 0 : report.work.objects_around;
            counts->kept += way == KEPT ? report.reuse_hits : 0;
            counts->walks += walk && way == WALKED;
            counts->walked +=
                walk && way == WALKED && report.splice == LITRYN_PARAGRAPH_SPLICE_TAKEN;
            if (!same)
                fprintf(stderr, "objects in text %llu, step %zu: %s differs (status %d)\n",
                        (unsigned long long)seed, e, names[way], (int)status);
            good = good && same;
            litryn_paragraph_optimizer_destroy(report.result);
        }
        litryn_paragraph_optimizer_destroy(cold.result);
        litryn_hyphenation_destroy(h.result);
        CHECK(good);
        shaping = s.shaped.result;
        litryn_linebreak_destroy(s.breaks.result);
        litryn_text_itemization_destroy(s.input.result);
        litryn_typography_destroy(s.typography);
        destroy(&s.f);
    }
    litryn_vector_destroy(&changed);
    litryn_typesetting_destroy(shaping);
    for (unsigned way = KEPT; way < WAYS; ++way)
        litryn_paragraph_reuse_destroy(reuse[way]);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

/* An object over its line that no column has room for goes past the last one with the text after
 * it. Lower, with nothing of the text changed, it has room and brings that text back. */
static bool object_finds_room(void)
{
    static const char text[] = "Aaaaa bbbbbb\n\nG\n\nBaaaa bbbbbb cccccc dddddd\n\nC";
    free_flow f = {.region_count = 1, .keeps = true};
    f.regions[0] = (litryn_paragraph_region){140, 200 * FREE_UNIT};
    object_flow o = {.f = &f, .columns = 1};
    for (size_t i = 0; i < FREE_KINDS; ++i)
        o.at[i][0] = o.at[i][1] = FREE_TEXT;
    const litryn_paragraph_objects objects = {
        .user = &o, .next = object_next, .read = object_read, .place = object_place_at};
    test_allocator_state memory = {0};
    litryn_paragraph_reuse *store = NULL;
    CHECK(litryn_paragraph_reuse_create(test_allocator_make(&memory), &store) == LITRYN_OK);
    litryn_typesetting_result *shaping = NULL;
    static object_rule rule;
    for (size_t e = 0; e < 3; ++e)
    {
        const bool low = e == 1;
        o.own[0] = (object_spec){
            .place = OBJECT_ABOVE, .width = 140, .height = (low ? 40 : 400) * FREE_UNIT};
        free_step t;
        CHECK(free_step_open(&t, text, e, NULL, 0, shaping));
        object_paragraphs(&o, text, 4);
        litryn_paragraph_flow flow = free_request(&f, 4);
        flow.vertical = object_height;
        flow.vertical_user = &o;
        flow.objects = &objects;
        t.q.flow = &flow;
        litryn_paragraph_optimizer_report cold;
        litryn_paragraph_optimizer_view expected;
        CHECK(object_restated(&o, &t.q, &t.with, &rule, &cold, &expected));
        const litryn_paragraph_optimizer_paragraph after =
            litryn_paragraph_optimizer_paragraph_at(expected.result, 2);
        CHECK(rule.placed_count == low &&
              object_flow_line(&expected, after.first_line).region == !low);
        litryn_paragraph_optimizer_report walked;
        litryn_paragraph_optimizer_view v;
        CHECK(free_step_walk(&t, &memory, store, e, NULL, 0, &walked, &v));
        CHECK(object_same(&rule, &expected, &v));
        litryn_paragraph_optimizer_destroy(walked.result);
        litryn_paragraph_optimizer_destroy(cold.result);
        shaping = free_step_close(&t);
    }
    litryn_typesetting_destroy(shaping);
    litryn_paragraph_reuse_destroy(store);
    CHECK(!memory.live_count);
    printf("PASS an object no column had room for brings its text back once it is lower\n");
    return true;
}

/* Texts of objects_in_text whose objects place others: one at a column's top stands on in a walk
 * whose text placed another by a line after it had asked for that column (2716), and one at its
 * column's edge was found when an object before it stood further on than it does now (2833). */
static bool objects_apart(void)
{
    static const uint64_t seeds[] = {2716, 2833};
    object_counts counts = {0};
    for (size_t i = 0; i < sizeof(seeds) / sizeof(*seeds); ++i)
        CHECK(object_flow_edits(seeds[i], &counts));
    CHECK(counts.walked);
    printf("PASS objects found by text further on\n");
    return true;
}

/* `count` random texts with objects: the one of seed `from` and every `apart`th after it. */
static bool objects_in_text(uint64_t from, uint64_t count, uint64_t apart)
{
    object_counts counts = {0};
    for (uint64_t i = 0; i < count; ++i)
        CHECK(object_flow_edits(from + i * apart, &counts));
    CHECK(counts.objects && counts.around && counts.kept && counts.floors && counts.failures &&
          counts.walked && counts.several);
    printf("PASS objects in text: %zu placed, %zu with text set again, %zu groups moved on, %zu "
           "plans kept, %zu of %zu changes walked, %zu in several places, %zu failed allocations; "
           "the rule took %zu settings\n",
           counts.objects, counts.around, counts.floors, counts.kept, counts.walked, counts.walks,
           counts.several, counts.failures, counts.builds);
    return true;
}
