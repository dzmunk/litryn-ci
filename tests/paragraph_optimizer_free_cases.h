/* Paragraphs set free where they stand so and beside what their lines meet where they do not
 * (PARAGRAPH_OPTIMIZATION "Free and beside"), in a flow whose blocks, regions and text change at
 * random: the reference build, the interactive one and the complete traversal set the same lines,
 * a store's kept plans too at every change, and a walk over the last generation that starts where
 * the change does, and each paragraph stands as the rule states it. */

enum
{
    FREE_REGIONS = 6,
    FREE_BLOCKS = 5,
    FREE_PARAGRAPHS = 24,
    FREE_KINDS = 6,
    FREE_STEPS = 12,
    FREE_TEXT = 6000
};

/* Heights are whole steps, a shape's edges leaning one unit a step. */
#define FREE_UNIT LITRYN_PARAGRAPH_ROOM_STEP

/* What a paragraph's first letter gives it, 'A' the first kind's. */
typedef struct free_kind
{
    litryn_paragraph_block_space space;
    litryn_paragraph_keep keep;
    litryn_layout_unit indent, first;
    bool line_oriented;
} free_kind;

typedef struct free_flow
{
    litryn_paragraph_region regions[FREE_REGIONS];
    litryn_u64 shaped[FREE_REGIONS];
    litryn_paragraph_wrap wraps[FREE_BLOCKS];
    size_t region_count, wrap_count;
    free_kind kinds[FREE_KINDS];
    bool keeps, indents, composers, shapes, certified;
    /* As the text's paragraphs have them. */
    litryn_paragraph_block_space spaces[FREE_PARAGRAPHS];
    litryn_paragraph_keep keep[FREE_PARAGRAPHS];
    litryn_layout_unit indent[FREE_PARAGRAPHS], line_indents[2 * FREE_PARAGRAPHS];
    bool oriented[FREE_PARAGRAPHS];
    litryn_u64 identity[FREE_PARAGRAPHS];
} free_flow;

static litryn_result free_height(void *user, const litryn_line_compose_view *v, size_t line,
                                 litryn_paragraph_vertical *out)
{
    const litryn_result status = region_height(user, v, line, out);
    out->above *= FREE_UNIT;
    out->below *= FREE_UNIT;
    return status;
}

static litryn_result free_certify(void *user, const litryn_paragraph_vertical_intrinsic_request *q,
                                  litryn_paragraph_vertical_certificate *out)
{
    (void)user;
    (void)q;
    *out = (litryn_paragraph_vertical_certificate){
        .certified = true, .vertical = {.above = 12 * FREE_UNIT, .below = 8 * FREE_UNIT}};
    return LITRYN_OK;
}

/* A shaped region's room: whole (1), its left edge leaning in (2), or a pillar in its middle that
 * begins a third of the way down (3). */
static litryn_result free_room(void *user, size_t region, litryn_layout_unit top,
                               litryn_layout_unit height,
                               litryn_layout_unit out[2 * LITRYN_PARAGRAPH_STRETCHES],
                               size_t *count)
{
    const free_flow *f = user;
    const litryn_layout_unit full = f->regions[region].measure;
    const litryn_layout_unit end = (top + height) / FREE_UNIT;
    const unsigned kind = (unsigned)(f->shaped[region] % 4);
    *count = 1;
    out[0] = kind == 2 ? end / 2 : 0;
    out[1] = full;
    if (kind == 3 && top + height > f->regions[region].extent / 3)
    {
        *count = 2;
        out[1] = full * 2 / 5;
        out[2] = full * 3 / 5;
        out[3] = full;
    }
    if (out[1] - out[0] < full / 4 + (full % 4 != 0))
        *count = 0;
    return LITRYN_OK;
}

static litryn_paragraph_wrap free_block(uint64_t *r, const free_flow *f)
{
    litryn_paragraph_wrap w;
    w.region = draw(r, f->region_count);
    const litryn_paragraph_region at = f->regions[w.region];
    const size_t measure = (size_t)at.measure;
    w.top = (litryn_layout_unit)draw(r, (size_t)(at.extent / FREE_UNIT)) * FREE_UNIT;
    w.bottom = w.top + (litryn_layout_unit)(1 + draw(r, 70)) * FREE_UNIT;
    const size_t left = draw(r, 3) ? 0 : draw(r, measure);
    w.left = (litryn_layout_unit)left;
    w.right = w.left + 1 + (litryn_layout_unit)draw(r, measure - left);
    w.column = draw(r, 8) == 0;
    return w;
}

static void free_add(free_flow *f, litryn_paragraph_wrap w)
{
    size_t at = f->wrap_count++;
    for (; at && f->wraps[at - 1].region > w.region; --at)
        f->wraps[at] = f->wraps[at - 1];
    f->wraps[at] = w;
}

static void free_take(free_flow *f, size_t at)
{
    --f->wrap_count;
    for (; at < f->wrap_count; ++at)
        f->wraps[at] = f->wraps[at + 1];
}

static void free_region(uint64_t *r, free_flow *f, size_t at, bool alike)
{
    static const int64_t measures[] = {60, 90, 140, 200, 300};
    f->regions[at].measure = alike && at ? f->regions[at - 1].measure : measures[draw(r, 5)];
    f->regions[at].extent = (litryn_layout_unit)(20 + draw(r, 260)) * FREE_UNIT;
}

/* Blocks past a changed region's measure keep within it. */
static void free_clip(free_flow *f)
{
    for (size_t i = f->wrap_count; i-- > 0;)
    {
        const litryn_layout_unit measure = f->regions[f->wraps[i].region].measure;
        if (f->wraps[i].right > measure)
            f->wraps[i].right = measure;
        if (f->wraps[i].left >= f->wraps[i].right)
            free_take(f, i);
    }
}

static size_t free_words(uint64_t *r, char *text, size_t words, bool tall)
{
    static const char *const kinds[] = {"a", "of", "nets", "gulls", "harbour"};
    size_t n = 0;
    for (size_t i = 0; i < words; ++i)
    {
        /* A tall one now and then, which no certificate of lines alike allows (free_certify). */
        const char *word = !tall || draw(r, 40) ? kinds[draw(r, 5)] : "Q";
        n += (size_t)snprintf(text + n, 16, " %s", word);
    }
    return n;
}

/* The text with paragraph `at` put, changed (cut from a byte of it on and grown) or taken out. */
static size_t free_edit(uint64_t *r, char *text, size_t paragraphs, bool tall,
                        litryn_edit_range *changed)
{
    const size_t at = draw(r, paragraphs);
    const unsigned what = (unsigned)draw(r, 6);
    char *from = text;
    for (size_t i = 0; i < at; ++i)
        from = strstr(from, "\n\n") + 2;
    char *end = strstr(from, "\n\n");
    end = end ? end : from + strlen(from);
    char rest[FREE_TEXT];
    char grown[600];
    size_t n = 0;
    *changed = (litryn_edit_range){at, at + 1, 1};
    if (what == 0 && paragraphs < FREE_PARAGRAPHS - 1)
    {
        /* A paragraph before it. */
        n = (size_t)snprintf(grown, sizeof(grown), "%c", (int)('A' + draw(r, FREE_KINDS)));
        n += free_words(r, grown + n, draw(r, 14), tall);
        n += (size_t)snprintf(grown + n, 3, "\n\n");
        end = from;
        *changed = (litryn_edit_range){at, at, 1};
        ++paragraphs;
    }
    else if (what == 1 && at + 1 < paragraphs)
    {
        end += 2;
        *changed = (litryn_edit_range){at, at + 1, 0};
        --paragraphs;
    }
    else
    {
        /* Some words of it, from a space on. */
        const size_t length = (size_t)(end - from);
        size_t cut = 1 + draw(r, length);
        while (cut < length && from[cut] != ' ')
            ++cut;
        from += cut;
        size_t gone = draw(r, 3) ? 0 : draw(r, (size_t)(end - from) + 1);
        while (from + gone < end && from[gone] != ' ')
            ++gone;
        end = from + gone;
        n = free_words(r, grown, draw(r, 5) + (gone ? 0 : 1), tall);
    }
    const size_t tail = strlen(end);
    memcpy(rest, end, tail + 1);
    memcpy(from, grown, n);
    memcpy(from + n, rest, tail + 1);
    return paragraphs;
}

static void free_paragraphs(free_flow *f, const char *text, size_t count)
{
    for (size_t i = 0; i < count; ++i)
    {
        const free_kind *k = &f->kinds[text[0] - 'A'];
        f->spaces[i] = k->space;
        f->keep[i] = k->keep;
        f->indent[i] = k->indent;
        f->line_indents[2 * i] = k->first;
        f->line_indents[2 * i + 1] = 0;
        f->oriented[i] = k->line_oriented;
        f->identity[i] = (litryn_u64)(text[0] - 'A') + 1;
        text = strstr(text, "\n\n");
        text = text ? text + 2 : "";
    }
}

static litryn_paragraph_flow free_request(free_flow *f, size_t count)
{
    return (litryn_paragraph_flow){.regions = f->regions,
                                   .region_count = f->region_count,
                                   .vertical = free_height,
                                   .vertical_intrinsic = f->certified ? free_certify : NULL,
                                   .spacing = f->spaces,
                                   .spacing_count = count,
                                   .keeps = f->keeps ? f->keep : NULL,
                                   .keep_count = f->keeps ? count : 0,
                                   .indents = f->indents ? f->indent : NULL,
                                   .indent_count = f->indents ? count : 0,
                                   .line_indents = f->indents ? f->line_indents : NULL,
                                   .line_oriented = f->composers ? f->oriented : NULL,
                                   .composer_count = f->composers ? count : 0,
                                   .paragraph_identity = f->identity,
                                   .identity_count = count,
                                   .identity_words = 1,
                                   .wraps = f->wrap_count ? f->wraps : NULL,
                                   .wrap_count = f->wrap_count,
                                   .shaped = f->shapes ? f->shaped : NULL,
                                   .room = f->shapes ? free_room : NULL,
                                   .room_user = f};
}

/* Whether a line of `height` at `top` of the region stands free at `measure` there. */
static bool free_stands(const free_flow *f, size_t region, litryn_layout_unit top,
                        litryn_layout_unit height, litryn_layout_unit measure)
{
    const size_t at = region < f->region_count ? region : f->region_count - 1;
    if (f->regions[at].measure != measure)
        return false;
    if (region == f->region_count || !height)
        return true;
    for (size_t i = 0; i < f->wrap_count; ++i)
        if (f->wraps[i].region == region && top < f->wraps[i].bottom &&
            top + height > f->wraps[i].top)
        {
            /* Only a block that leaves the line all of the region but nothing is met; none is. */
            return false;
        }
    if (f->shapes && f->shaped[region])
    {
        litryn_layout_unit room[2 * LITRYN_PARAGRAPH_STRETCHES];
        size_t count;
        (void)free_room((void *)f, region, top, height, room, &count);
        return count == 1 && !room[0] && room[1] == measure;
    }
    return true;
}

typedef struct free_place
{
    size_t region;
    litryn_layout_unit used;
} free_place;

static void free_space(const free_flow *f, free_place *at, litryn_layout_unit space)
{
    const litryn_layout_unit left =
        at->region < f->region_count ? f->regions[at->region].extent - at->used : INT64_MAX;
    at->used += space < left ? space : left;
}

static void free_full(const free_flow *f, free_place *at)
{
    if (at->region < f->region_count && at->used == f->regions[at->region].extent)
        *at = (free_place){.region = at->region + 1};
}

/* The rule, without keeps: each paragraph, from where the one before it ended, stacks its lines as
 * a flow of one endless region of its measure breaks them; where they all stand free there they
 * are its lines, at the measure of its first region, then at that of its first line's; else some
 * line of it stands beside a block, a shape or in a region of another measure. */
static bool free_rule(const free_flow *f, const litryn_paragraph_optimizer_request *q,
                      const litryn_paragraph_optimizer_view *v, size_t *free_count,
                      size_t *beside_count)
{
    litryn_paragraph_optimizer_report endless[FREE_REGIONS];
    litryn_paragraph_optimizer_view views[FREE_REGIONS];
    for (size_t r = 0; r < f->region_count; ++r)
    {
        const litryn_paragraph_region region = {f->regions[r].measure, INT64_MAX / 4};
        litryn_paragraph_flow flow = *q->flow;
        flow.regions = &region;
        flow.region_count = 1;
        flow.wraps = NULL;
        flow.wrap_count = 0;
        flow.shaped = NULL;
        litryn_paragraph_optimizer_request alone = *q;
        alone.flow = &flow;
        CHECK(optimize(&alone, &endless[r], &views[r]));
    }
    free_place at = {0};
    for (size_t p = 0; p < v->paragraph_count; ++p)
    {
        const litryn_paragraph_optimizer_paragraph set =
            litryn_paragraph_optimizer_paragraph_at(v->result, p);
        free_full(f, &at);
        if (at.used || at.region == f->region_count)
            free_space(f, &at, f->spaces[p].before);
        free_full(f, &at);
        bool held = false;
        size_t r = at.region < f->region_count ? at.region : f->region_count - 1;
        for (unsigned k = 0; k < 2 && !held; ++k)
        {
            const litryn_paragraph_optimizer_paragraph alone =
                litryn_paragraph_optimizer_paragraph_at(views[r].result, p);
            free_place to = at;
            size_t opening = 0;
            held = true;
            for (size_t i = 0; i < alone.line_count; ++i)
            {
                const litryn_paragraph_optimizer_line line =
                    litryn_paragraph_optimizer_line_at(views[r].result, alone.first_line + i);
                const litryn_layout_unit height = line.flow.above + line.flow.below;
                while (to.region < f->region_count &&
                       height > f->regions[to.region].extent - to.used)
                    to = (free_place){.region = to.region + 1};
                opening = i ? opening : to.region;
                held = held && free_stands(f, to.region, to.used, height, f->regions[r].measure);
                to.used += height;
            }
            if (held)
            {
                CHECK(alone.line_count == set.line_count);
                for (size_t i = 0; i < set.line_count; ++i)
                {
                    const litryn_paragraph_optimizer_line x =
                        litryn_paragraph_optimizer_line_at(v->result, set.first_line + i);
                    const litryn_paragraph_optimizer_line y =
                        litryn_paragraph_optimizer_line_at(views[r].result, alone.first_line + i);
                    CHECK(x.selected.consumed_boundary == y.selected.consumed_boundary &&
                          x.selected.measure == y.selected.measure);
                }
                CHECK(!set.line_count ||
                      litryn_paragraph_optimizer_line_at(v->result, set.first_line).flow.region ==
                          opening);
            }
            const size_t next = opening < f->region_count ? opening : f->region_count - 1;
            if (f->regions[next].measure == f->regions[r].measure)
                break;
            r = next;
        }
        ++*(held ? free_count : beside_count);
        if (set.line_count)
        {
            const litryn_paragraph_flow_line last =
                litryn_paragraph_optimizer_line_at(v->result, set.first_line + set.line_count - 1)
                    .flow;
            at = (free_place){last.region, last.block_start + last.above + last.below};
        }
        free_space(f, &at, f->spaces[p].after);
    }
    for (size_t r = 0; r < f->region_count; ++r)
        litryn_paragraph_optimizer_destroy(endless[r].result);
    return true;
}

typedef struct free_counts
{
    size_t free, beside, kept, retried, walked, walks;
} free_counts;

/* The change as the caller of a local edit names it (litryn_frame_plan_change): the paragraphs it
 * replaces, one at least, from the first that reaches a region that is other now. Without a change
 * to the text, that one alone. */
static litryn_edit_range free_walk(const litryn_paragraph_reuse *store,
                                   const litryn_paragraph_flow *flow, bool edited,
                                   litryn_edit_range changed, size_t was, size_t now)
{
    if (edited && (!changed.length || changed.start == changed.end))
    {
        const bool after = changed.end < was;
        changed.start -= !after;
        changed.end += after;
        ++changed.length;
    }
    litryn_stage_count work = {0};
    const size_t from = litryn_paragraph_reuse_start(store, flow, edited ? changed.start : now,
                                                     flow->keep_count != 0, &work);
    return edited ? (litryn_edit_range){from, changed.end, changed.length + changed.start - from}
                  : (litryn_edit_range){from, from + 1, 1};
}

static bool free_flow_edits(uint64_t seed, free_counts *counts)
{
    uint64_t r = (seed + 1) * 0x9e3779b97f4a7c15u;
    spacing p = {0};
    p.stretch = (int64_t)draw(&r, 3) * 8;
    p.shrink = (int64_t)draw(&r, 3) * 5;
    size_t every = draw(&r, 2) ? 3 + draw(&r, 2) : 0;
    free_flow f = {0};
    f.region_count = 1 + draw(&r, FREE_REGIONS);
    f.keeps = draw(&r, 3) == 0;
    f.indents = draw(&r, 3) == 0;
    f.composers = draw(&r, 4) == 0;
    f.shapes = draw(&r, 3) == 0;
    f.certified = draw(&r, 2) != 0;
    const bool alike = draw(&r, 2) != 0;
    for (size_t i = 0; i < f.region_count; ++i)
    {
        free_region(&r, &f, i, alike || draw(&r, 2));
        f.shaped[i] = f.shapes ? draw(&r, 4) : 0;
        f.shaped[i] += f.shaped[i] ? 4 * (1 + i) : 0;
    }
    for (size_t i = 0; i < FREE_KINDS; ++i)
    {
        free_kind *k = &f.kinds[i];
        k->space.before = (litryn_layout_unit)(draw(&r, 3) * draw(&r, 12)) * FREE_UNIT;
        k->space.after = (litryn_layout_unit)(draw(&r, 3) * draw(&r, 12)) * FREE_UNIT;
        k->keep.minimum_before = (unsigned char)draw(&r, 4);
        k->keep.minimum_after = (unsigned char)draw(&r, 4);
        k->keep.with_next = (unsigned)(draw(&r, 4) ? 0 : 1 + draw(&r, 3));
        k->keep.together = draw(&r, 6) == 0;
        k->indent = (litryn_layout_unit)(draw(&r, 2) * draw(&r, 30));
        k->first = (litryn_layout_unit)draw(&r, 20) - (k->indent < 10 ? k->indent : 10);
        k->line_oriented = draw(&r, 2) != 0;
    }
    for (size_t n = draw(&r, FREE_BLOCKS); n; --n)
        free_add(&f, free_block(&r, &f));
    free_clip(&f);
    char text[FREE_TEXT];
    size_t n = 0;
    size_t paragraphs = 1 + draw(&r, 6);
    for (size_t i = 0; i < paragraphs; ++i)
    {
        n += (size_t)snprintf(text + n, 4, "%s%c", i ? "\n\n" : "",
                              (int)('A' + draw(&r, FREE_KINDS)));
        n += free_words(&r, text + n, draw(&r, 16), !f.certified);
    }
    static const char *const names[] = {"interactive", "complete", "kept",
                                        "verified",    "walked",   "walked and verified"};

    enum
    {
        WAYS = sizeof(names) / sizeof(*names),
        KEPT = 2, /* The first with a store. */
        WALKED = 4
    };

    litryn_paragraph_reuse *reuse[WAYS] = {NULL};
    for (unsigned way = KEPT; way < WAYS; ++way)
        CHECK(litryn_paragraph_reuse_create(litryn_allocator_system(), &reuse[way]) == LITRYN_OK);
    litryn_typesetting_result *shaping = NULL;
    for (size_t e = 0; e < FREE_STEPS; ++e)
    {
        litryn_edit_range changed = {0};
        bool edited = false;
        const size_t before = paragraphs;
        switch (e ? draw(&r, 6) : 6)
        {
            case 0:
            case 1:
                if (n < FREE_TEXT - 700)
                {
                    paragraphs = free_edit(&r, text, paragraphs, !f.certified, &changed);
                    n = strlen(text);
                    edited = true;
                }
                break;
            case 2:
            case 3:
                /* A block moved a little, or anywhere. */
                if (f.wrap_count)
                {
                    const size_t at = draw(&r, f.wrap_count);
                    litryn_paragraph_wrap w = f.wraps[at];
                    free_take(&f, at);
                    if (draw(&r, 4))
                    {
                        const litryn_layout_unit down =
                            ((litryn_layout_unit)draw(&r, 21) - 10) * FREE_UNIT;
                        w.top += down;
                        w.bottom += down;
                    }
                    else
                        w = free_block(&r, &f);
                    free_add(&f, w);
                }
                break;
            case 4:
                if (f.wrap_count && (f.wrap_count == FREE_BLOCKS || draw(&r, 2)))
                    free_take(&f, draw(&r, f.wrap_count));
                else
                    free_add(&f, free_block(&r, &f));
                break;
            case 5:
                free_region(&r, &f, draw(&r, f.region_count), alike && draw(&r, 4));
                free_clip(&f);
                break;
            default:
                break;
        }
        setup s = {0};
        backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
        const litryn_edit_source source = {.stamp = e + 1,
                                           .from = e,
                                           .ranges = &changed,
                                           .count = edited,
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
        free_paragraphs(&f, text, paragraphs);
        const litryn_paragraph_flow flow = free_request(&f, paragraphs);
        litryn_paragraph_optimizer_request q = request(&s, h.result, &b, &p, 140);
        q.flow = &flow;
        litryn_paragraph_optimizer_report cold;
        litryn_paragraph_optimizer_view expected;
        CHECK(optimize(&q, &cold, &expected));
        counts->retried += cold.work.unfree_paragraphs;
        bool good = f.keeps || free_rule(&f, &q, &expected, &counts->free, &counts->beside);
        litryn_paragraph_interactive_options o = {.spacing_intrinsic = intrinsic,
                                                  .spacing_intrinsic_user = &p,
                                                  .discretionary_intrinsic = certify_bounded,
                                                  .discretionary_intrinsic_user = &b};
        /* The last pass of a paragraph whose overflow no path avoids is searched in the window of
         * lines (PARAGRAPH_OPTIMIZATION "Window of lines"), in the reference in full: a kept plan
         * is then the interactive build's. */
        const bool overflows = expected.totals->overflow != 0;
        litryn_paragraph_optimizer_report reports[WAYS] = {{0}};
        for (unsigned way = 0; way < WAYS; ++way)
        {
            const unsigned char identity[] = {11};
            litryn_paragraph_optimizer_request w = q;
            o.complete_traversal = way == 1;
            if (way >= KEPT)
            {
                w.reuse = reuse[way];
                w.reuse_identity = identity;
                w.reuse_identity_length = sizeof(identity);
                w.reuse_verify = way % 2;
                w.shaped = &s.shaped;
            }
            if (way >= WALKED && e)
            {
                const litryn_edit_range x =
                    free_walk(w.reuse, &flow, edited, changed, before, paragraphs);
                w.local_edit = true;
                w.local_paragraph = x.start;
                w.local_count = x.length;
                w.local_was = x.end - x.start;
            }
            litryn_paragraph_optimizer_view v;
            const litryn_result status = litryn_paragraph_optimizer_build_interactive(
                litryn_allocator_system(), &w, &o, &reports[way]);
            bool same = status == LITRYN_OK && reports[way].result &&
                        litryn_paragraph_optimizer_get(reports[way].result, &v) == LITRYN_OK &&
                        totals_match(&v);
            if (same && !way && overflows)
                expected = v;
            same = same && ((way == 1 && overflows) ||
                            (v.line_count == expected.line_count &&
                             value_fingerprint(&v) == value_fingerprint(&expected) &&
                             same_placement(&v, &expected)));
            counts->kept += way == KEPT ? reports[way].reuse_hits : 0;
            if (way == WALKED && e)
            {
                ++counts->walks;
                counts->walked += reports[way].splice == LITRYN_PARAGRAPH_SPLICE_TAKEN;
            }
            if (!same)
                fprintf(stderr, "free and beside %llu, step %zu: %s differs (status %d)\n",
                        (unsigned long long)seed, e, names[way], (int)status);
            good = good && same;
        }
        for (unsigned way = 0; way < WAYS; ++way)
            litryn_paragraph_optimizer_destroy(reports[way].result);
        litryn_paragraph_optimizer_destroy(cold.result);
        litryn_hyphenation_destroy(h.result);
        if (!good)
            fprintf(stderr, "free and beside %llu, step %zu fails\n", (unsigned long long)seed, e);
        CHECK(good);
        /* The next step's is patched from this one. */
        shaping = s.shaped.result;
        litryn_linebreak_destroy(s.breaks.result);
        litryn_text_itemization_destroy(s.input.result);
        litryn_typography_destroy(s.typography);
        destroy(&s.f);
    }
    litryn_typesetting_destroy(shaping);
    for (unsigned way = KEPT; way < WAYS; ++way)
        litryn_paragraph_reuse_destroy(reuse[way]);
    return true;
}

static bool free_and_beside(uint64_t from, uint64_t count)
{
    free_counts counts = {0};
    for (uint64_t seed = from; seed < from + count; ++seed)
        CHECK(free_flow_edits(seed, &counts));
    CHECK(counts.free && counts.beside && counts.kept && counts.retried && counts.walked);
    printf("PASS free and beside: %zu paragraphs free, %zu beside, %zu set again, %zu plans kept, "
           "%zu of %zu changes walked\n",
           counts.free, counts.beside, counts.retried, counts.kept, counts.walked, counts.walks);
    return true;
}
