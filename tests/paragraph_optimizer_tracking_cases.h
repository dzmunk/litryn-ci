#define HASH(value) h = hash_value(h, (uint64_t)(value))

/* What a pair of random letters may shrink by, of some ten each is wide: a line of theirs never
 * holds the text of a whole window of lines (PARAGRAPH_OPTIMIZATION "Window of lines"). */
#define TRACKING_TEST_MOST ((int64_t)6)

typedef struct tracking_test_policy
{
    int64_t stretch, shrink;
    size_t calls, certificates, reverse, generated, tabs;
    bool lie, invalid, fail, intrinsic_fail, uncertified, swap, malformed, geometry_dependent,
        generated_malformed, generated_failure, generated_uncertified;
    size_t refuse_pair;
    /* Nonzero: the shrink of a pair with a word space on either side. */
    int64_t space_shrink;
    /* How much more a pair shrinks for each bidi level it stands at, up to TRACKING_TEST_MOST. */
    int64_t level_shrink;
} tracking_test_policy;

static bool tracking_test_space(const unsigned char *utf8, size_t length)
{
    return length == 1 && utf8[0] == ' ';
}

static int64_t tracking_identity_bias(const unsigned char *bytes, size_t length, size_t logical,
                                      uint32_t origin, uint64_t face, int64_t design,
                                      int64_t natural, unsigned direction, unsigned level)
{
    uint64_t value = (uint64_t)logical + origin + face + (uint64_t)design + (uint64_t)natural +
                     direction + level;
    for (size_t i = 0; i < length; ++i)
        value = hash_value(value, bytes[i]);
    return (int64_t)(value % 3);
}

static int64_t tracking_level_shrink(const tracking_test_policy *p, int64_t shrink, unsigned level)
{
    const int64_t more = shrink + p->level_shrink * (int64_t)level;
    return !p->level_shrink || more < TRACKING_TEST_MOST ? more
           : shrink > TRACKING_TEST_MOST                 ? shrink
                                                         : TRACKING_TEST_MOST;
}

static litryn_result track_policy(void *user, const litryn_tracking_policy_request *q,
                                  litryn_tracking_capacity *out)
{
    tracking_test_policy *p = user;
    ++p->calls;
    if (p->fail)
        return LITRYN_ERROR_OUT_OF_MEMORY;
    *out =
        (litryn_tracking_capacity){.adjustable = true, .stretch = p->stretch, .shrink = p->shrink};
    if (p->geometry_dependent)
        out->stretch += tracking_identity_bias(
            q->left.display_utf8, q->left.display_length, q->left.logical_start,
            q->left.origin_mask, q->left.face.value, q->left.design_advance,
            q->left.natural_advance, (unsigned)q->left.shaping_direction, q->left.final_level);
    if (p->swap)
        out->stretch += (q->left.logical_start & 1) ? 1 : -1;
    if (p->space_shrink && (tracking_test_space(q->left.display_utf8, q->left.display_length) ||
                            tracking_test_space(q->right.display_utf8, q->right.display_length)))
        out->shrink = p->space_shrink;
    out->shrink = tracking_level_shrink(p, out->shrink, q->left.final_level);
    if (p->invalid)
        out->shrink = -1;
    return LITRYN_OK;
}

static litryn_result track_intrinsic(void *user, const litryn_tracking_intrinsic_request *q,
                                     litryn_tracking_intrinsic_certificate *out)
{
    tracking_test_policy *p = user;
    ++p->certificates;
    p->reverse += q->left.logical_start > q->right.logical_start;
    p->tabs += q->left.display_utf8[0] == '\t' || q->right.display_utf8[0] == '\t';
    p->generated += (q->left.origin_mask | q->right.origin_mask) != LITRYN_FONT_EXPANSION_ORIGINAL;
    bool generated = (q->left.origin_mask | q->right.origin_mask) != LITRYN_FONT_EXPANSION_ORIGINAL;
    if (p->generated_failure && generated)
        return LITRYN_ERROR_OUT_OF_MEMORY;
    if (p->intrinsic_fail)
        return LITRYN_ERROR_OUT_OF_MEMORY;
    *out = (litryn_tracking_intrinsic_certificate){0};
    if (!p->uncertified && !(p->generated_uncertified && generated) &&
        (!p->refuse_pair || q->left.logical_start != p->refuse_pair))
        *out = (litryn_tracking_intrinsic_certificate){
            .certified = true,
            .capacity = {
                .adjustable = true, .stretch = p->stretch + (p->lie ? 1 : 0), .shrink = p->shrink}};
    if (p->geometry_dependent && out->certified)
        out->capacity.stretch += tracking_identity_bias(
            q->left.display_utf8, q->left.display_length, q->left.logical_start,
            q->left.origin_mask, q->left.face.value, q->left.design_advance,
            q->left.natural_advance, (unsigned)q->left.shaping_direction, q->left.final_level);
    if (p->swap)
        out->capacity.stretch += (q->left.logical_start & 1) ? -1 : 1;
    if (out->certified && p->space_shrink &&
        (tracking_test_space(q->left.display_utf8, q->left.display_length) ||
         tracking_test_space(q->right.display_utf8, q->right.display_length)))
        out->capacity.shrink = p->space_shrink;
    if (out->certified)
        out->capacity.shrink = tracking_level_shrink(p, out->capacity.shrink, q->left.final_level);
    if (p->malformed || (p->generated_malformed && generated))
        out->capacity.shrink = -1;
    return LITRYN_OK;
}

static uint64_t tracking_cluster_hash(uint64_t h, const litryn_tracking_cluster *c)
{
    HASH(c->display_length);
    for (size_t i = 0; i < c->display_length; ++i)
        HASH(c->display_utf8[i]);
    HASH(c->logical_start);
    HASH(c->logical_length);
    HASH(c->affinity);
    HASH(c->origin_mask);
    HASH(c->face.value);
    for (size_t j = 0; j < 4; ++j)
        HASH(c->script.tag[j]);
    HASH(c->shaping_direction);
    HASH(c->final_direction);
    HASH(c->final_level);
    HASH(c->units_per_em);
    HASH(c->design_advance);
    HASH(c->natural_advance);
    return h;
}

static uint64_t tracking_fingerprint(const litryn_paragraph_optimizer_view *v)
{
    uint64_t h = expansion_fingerprint(v);
    HASH(v->tracking_line_count);
    for (size_t i = 0; i < v->tracking_line_count; ++i)
    {
        const litryn_paragraph_tracking_line score =
            litryn_paragraph_optimizer_tracking_at(v->result, i);
        const litryn_paragraph_tracking_line *r = &score;
        HASH(r->line);
        HASH(r->stretch);
        HASH(r->shrink);
        HASH(r->applied);
        HASH(r->post_residual);
        HASH(r->badness);
        HASH(r->demerits);
    }
    if (v->tracking)
    {
        litryn_tracking_view t;
        litryn_line_compose_view c;
        if (litryn_tracking_get(v->tracking, &t) != LITRYN_OK ||
            litryn_line_compose_get(v->composition, &c) != LITRYN_OK)
            return 0;
        litryn_tracking_reader reader = {.view = &t};
        HASH(t.opportunity_count);
        HASH(t.adjustment_count);
        size_t opportunities = 0, adjustments = 0; /* Before the line at hand. */
        for (size_t i = 0; i < t.line_count; ++i)
        {
            const litryn_tracking_line r_read = litryn_tracking_line_at(&reader, i);
            const litryn_tracking_line *r = &r_read;
            HASH(r->input_line);
            HASH(opportunities);
            HASH(r->opportunity_count);
            HASH(adjustments);
            HASH(r->adjustment_count);
            HASH(r->expansion_final_advance);
            HASH(r->requested_residual);
            HASH(r->total_stretch);
            HASH(r->total_shrink);
            HASH(r->applied_tracking);
            HASH(r->final_advance);
            HASH(r->residual);
            HASH(r->tracked);
            HASH(r->underfull);
            HASH(r->overfull);
            opportunities += r->opportunity_count;
            adjustments += r->adjustment_count;
        }
        for (size_t i = 0; i < t.line_count; ++i)
        {
            const litryn_tracking_line owner = litryn_tracking_line_at(&reader, i);
            for (size_t k = 0; k < owner.opportunity_count; ++k)
            {
                const litryn_tracking_opportunity o_read =
                    litryn_tracking_opportunity_at(&reader, owner.first_opportunity + k);
                const litryn_tracking_opportunity *o = &o_read;
                HASH(o->line);
                HASH(o->left_cluster);
                HASH(o->right_cluster);
                litryn_tracking_work ignored = {0};
                litryn_tracking_cluster left;
                litryn_tracking_cluster right;
                if (litryn_tracking_describe(&c, o->left_cluster, &left, &ignored) != LITRYN_OK ||
                    litryn_tracking_describe(&c, o->right_cluster, &right, &ignored) != LITRYN_OK)
                    return 0;
                h = tracking_cluster_hash(h, &left);
                h = tracking_cluster_hash(h, &right);
                HASH(o->adjustable);
                HASH(o->stretch);
                HASH(o->shrink);
            }
        }
        opportunities = 0;
        for (size_t i = 0; i < t.line_count; ++i)
        {
            const litryn_tracking_line owner = litryn_tracking_line_at(&reader, i);
            for (size_t k = 0; k < owner.adjustment_count; ++k)
            {
                const litryn_tracking_adjustment a_read =
                    litryn_tracking_adjustment_at(&reader, owner.first_adjustment + k);
                const litryn_tracking_adjustment *a = &a_read;
                HASH(a->line);
                HASH(opportunities + a->opportunity - owner.first_opportunity);
                HASH(a->left_cluster);
                HASH(a->right_cluster);
                HASH(a->advance_delta);
            }
            opportunities += owner.opportunity_count;
        }
    }
    return h;
}

static uint64_t tracking_work_fingerprint(const litryn_paragraph_interactive_work *w)
{
    uint64_t h = fast_work_fingerprint(w);
    HASH(w->expansion_fragment_queries);
    HASH(w->expansion_intrinsic_calls);
    HASH(w->expansion_patch_queries);
    HASH(w->expansion_policy_calls);
    HASH(w->tracking_cluster_queries);
    HASH(w->tracking_intrinsic_original_calls);
    HASH(w->tracking_intrinsic_patch_calls);
    HASH(w->tracking_intrinsic_cross_calls);
    HASH(w->tracking_certified_pairs);
    HASH(w->tracking_uncertified_pairs);
    HASH(w->tracking_original_range_queries);
    HASH(w->tracking_patch_internal_queries);
    HASH(w->tracking_cross_pair_queries);
    HASH(w->tracking_fast_edges);
    HASH(w->tracking_exact_fallback_edges);
    HASH(w->selected_tracking_verifications);
    HASH(w->tracking_certificate_mismatches);
    HASH(w->final_tracking_policy_calls);
    return h;
}

/* Two pins over the cases before tracking_one_sided: `output` is each composition (lines, breaks,
 * adjustments and tracking opportunities), which a change to the search's routes must keep;
 * `work` is the search's counters (edges taken exactly or from certificates, prefix routes,
 * intrinsic calls), which such a change may move. Each case also checks its result equals the
 * exact search. */
static uint64_t tracking_output_hash = UINT64_C(1469598103934665603);
static uint64_t tracking_work_hash = UINT64_C(1469598103934665603);

static bool tracking_compare(setup *s, litryn_paragraph_optimizer_request *q,
                             litryn_paragraph_interactive_options *options, bool oracle,
                             litryn_paragraph_interactive_work *work)
{
    litryn_paragraph_optimizer_report a;
    litryn_paragraph_optimizer_report z;
    litryn_paragraph_optimizer_view av;
    litryn_paragraph_optimizer_view zv;
    CHECK(optimize(q, &a, &av));
    litryn_paragraph_optimizer_request verified = *q;
    verified.reuse_verify = true;
    litryn_result status = litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(),
                                                                        &verified, options, &z);
    if (status != LITRYN_OK)
        fprintf(stderr, "tracking interactive status=%d\n", status);
    CHECK(status == LITRYN_OK && z.result);
    CHECK(litryn_paragraph_optimizer_get(z.result, &zv) == LITRYN_OK);
    if (tracking_fingerprint(&av) != tracking_fingerprint(&zv))
        fprintf(stderr, "tracking mismatch %016llx != %016llx\n",
                (unsigned long long)tracking_fingerprint(&av),
                (unsigned long long)tracking_fingerprint(&zv));
    CHECK(tracking_fingerprint(&av) == tracking_fingerprint(&zv));
    if (oracle)
        CHECK(exhaustive(s, q, &zv));
#ifdef LITRYN_TEST_MARGIN_PROTRUSION
    if (zv.tracking)
    {
        uint64_t before = tracking_fingerprint(&zv);
        litryn_margin_protrusion_request pq = {.tracking = zv.tracking};
        litryn_margin_protrusion_report pr;
        CHECK(litryn_margin_protrusion_build(litryn_allocator_system(), &pq, &pr) == LITRYN_OK &&
              pr.result);
        CHECK(tracking_fingerprint(&zv) == before);
#ifdef LITRYN_TEST_LINE_GEOMETRY
        litryn_line_geometry_request gq = {
            .protrusion = pr.result, .font_metrics = geometry_metrics, .strut = geometry_strut};
        litryn_line_geometry *gr;
        CHECK(litryn_line_geometry_create(litryn_allocator_system(), &gq, &gr) == LITRYN_OK);
#ifdef LITRYN_TEST_PAGINATION
        litryn_pagination_request pageq = {.geometry = gr, .page_block_extent = 20};
        litryn_pagination_report pager;
        CHECK(litryn_pagination_build(litryn_allocator_system(), &pageq, &pager) == LITRYN_OK &&
              pager.result);
#ifdef LITRYN_TEST_GLYPH_GEOMETRY
        litryn_glyph_geometry_request glyphq = {.pagination = pager.result};
        litryn_glyph_geometry_report glyphr;
        CHECK(litryn_glyph_geometry_build(litryn_allocator_system(), &glyphq, &glyphr) ==
              LITRYN_OK);
        litryn_glyph_geometry_destroy(glyphr.result);
#endif
        litryn_pagination_destroy(pager.result);
#endif
        litryn_line_geometry_destroy(gr);
#endif
        litryn_margin_protrusion_destroy(pr.result);
        CHECK(tracking_fingerprint(&zv) == before);
    }
#endif

    if (work)
        *work = z.interactive;
    tracking_output_hash = hash_value(tracking_output_hash, tracking_fingerprint(&zv));
    tracking_work_hash = hash_value(tracking_work_hash, tracking_work_fingerprint(&z.interactive));
    litryn_paragraph_optimizer_destroy(a.result);
    litryn_paragraph_optimizer_destroy(z.result);
    return true;
}

static bool tracking_matrix(void)
{
    const char *texts[] = {"aaa bbb ccc ddd",
                           "a b c b d",
                           "ab\\space()cd ef gh",
                           "ab  cd ef gh",
                           "aa bb\\newline()cc dd",
                           "ab cd ef gh",
                           "אב גד הו זח",
                           "ab אב cd ef",
                           "ab\\format(font-size: 1.5em){ cd} ef gh",
                           "ab­cd ef gh"};
    size_t cases = 0;
    for (size_t ti = 0; ti < 10; ++ti)
        for (unsigned metric = 0; metric < 4; ++metric)
            for (unsigned mode = 0; mode < 3; ++mode)
            {
                setup s = {0};
                backend b = {.concat = true,
                             .patch_advance = 10,
                             .mark_advance = 5,
                             .upem = metric ? 7 : 1,
                             .negative = metric == 1,
                             .nonmonotonic = metric == 2,
                             .multiple = metric == 3,
                             .split_faces = ti == 1};
                CHECK(prepare(&s, texts[ti], 0, &b,
                              ti == 5 ? LITRYN_TYPESETTING_RTL : LITRYN_TYPESETTING_AUTO));
                language lp = {0};
                CHECK(hyphenate(&s, &lp));
                spacing p = {.stretch = mode == 0 ? 0 : 3, .shrink = mode == 0 ? 0 : 1};
                expansion_policy e = {
                    .stretch = 300000, .shrink = 150000, .width_dependent = mode == 2};
                litryn_paragraph_optimizer_request q = request(&s, &b, &p, metric ? 8 : 85);
                tracking_test_policy t = {.stretch = 3, .shrink = 2};
                q.tracking_policy = track_policy;
                q.tracking_user = &t;
                q.expansion_policy = expand_policy;
                q.expansion_user = &e;
                q.scoring.font_expansion_badness_demerits = mode * 7;
                q.scoring.tracking_badness_demerits = mode * 11;
                t.geometry_dependent = mode == 1;
                if (mode == 0)
                    q.expansion_policy = NULL;
                litryn_paragraph_interactive_options o = {
                    .tracking_intrinsic = track_intrinsic,
                    .tracking_intrinsic_user = &t,
                    .spacing_intrinsic = intrinsic,
                    .spacing_intrinsic_user = &p,
                    .discretionary_intrinsic = certify_bounded,
                    .discretionary_intrinsic_user = &b,
                    .expansion_intrinsic = mode == 1 ? expand_intrinsic : NULL,
                    .expansion_intrinsic_user = &e};
                CHECK(tracking_compare(&s, &q, &o, ti < 2, NULL));
                ++cases;
                cleanup(&s);
            }
    printf("tracking differential matrix=%zu; explicit "
           "spaces/suffix/L1/RTL/signed/SHY/width-dependent\n",
           cases);
    return true;
}

/* One-sided letter spacing, as letter-spacing (min: 0%, max: …) and (min: …, max: 0%) write it:
 * the exact search, the interactive search and the exhaustive oracle agree with a closed side. */
static bool tracking_one_sided(void)
{
    const char *texts[] = {"aaa bbb ccc ddd", "a b c b d", "ab cd ef gh", "ab\\space()cd ef gh"};
    size_t cases = 0;
    for (size_t ti = 0; ti < 4; ++ti)
        for (unsigned side = 0; side < 2; ++side)
            for (unsigned measure = 0; measure < 3; ++measure)
            {
                setup s = {0};
                backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5, .upem = 1};
                CHECK(prepare(&s, texts[ti], 0, &b, LITRYN_TYPESETTING_AUTO));
                language lp = {0};
                CHECK(hyphenate(&s, &lp));
                spacing p = {.stretch = 3, .shrink = 1};
                const int64_t measures[] = {60, 85, 110};
                litryn_paragraph_optimizer_request q = request(&s, &b, &p, measures[measure]);
                tracking_test_policy t = {.stretch = side ? 0 : 3, .shrink = side ? 2 : 0};
                q.tracking_policy = track_policy;
                q.tracking_user = &t;
                q.scoring.tracking_badness_demerits = 11;
                litryn_paragraph_interactive_options o = {.tracking_intrinsic = track_intrinsic,
                                                          .tracking_intrinsic_user = &t,
                                                          .spacing_intrinsic = intrinsic,
                                                          .spacing_intrinsic_user = &p,
                                                          .discretionary_intrinsic =
                                                              certify_bounded,
                                                          .discretionary_intrinsic_user = &b};
                CHECK(tracking_compare(&s, &q, &o, ti < 2, NULL));
                ++cases;
                cleanup(&s);
            }
    printf("tracking one-sided ranges=%zu\n", cases);
    return true;
}

static bool tracking_chain(void)
{
    setup s = {0};
    backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
    CHECK(prepare(&s, "aa abcdefghijklmnopqrstuvwxyz zz", 0, &b, LITRYN_TYPESETTING_AUTO));
    language lp = {
        .words = {3, 3, 3}, .lengths = {26, 26, 26}, .boundaries = {8, 16, 24}, .count = 3};
    CHECK(hyphenate(&s, &lp));
    spacing p = {.stretch = 20, .shrink = 5};
    expansion_policy e = {.stretch = 20000, .shrink = 20000};
    litryn_paragraph_optimizer_request q = request(&s, &b, &p, 86);
    tracking_test_policy t = {.stretch = 3, .shrink = 2};
    q.tracking_policy = track_policy;
    q.tracking_user = &t;
    q.expansion_policy = expand_policy;
    q.expansion_user = &e;
    litryn_paragraph_interactive_options o = {.tracking_intrinsic = track_intrinsic,
                                              .tracking_intrinsic_user = &t,
                                              .spacing_intrinsic = intrinsic,
                                              .spacing_intrinsic_user = &p,
                                              .discretionary_intrinsic = certify_bounded,
                                              .discretionary_intrinsic_user = &b,
                                              .expansion_intrinsic = expand_intrinsic,
                                              .expansion_intrinsic_user = &e};
    litryn_paragraph_interactive_work w;
    CHECK(tracking_compare(&s, &q, &o, true, &w));
    CHECK(w.compact_prefix_prepared_edges && !w.materializations && w.expansion_patch_queries);
    CHECK(t.generated && w.tracking_intrinsic_patch_calls && w.tracking_intrinsic_cross_calls);
    printf("tracking A->B->C full=%zu prefix=%zu patch_queries=%zu fragments=%zu intrinsic=%zu\n",
           w.materializations, w.compact_prefix_prepared_edges, w.expansion_patch_queries,
           w.expansion_fragment_queries, w.expansion_intrinsic_calls);
    e.decline_generated = true;
    CHECK(tracking_compare(&s, &q, &o, true, NULL));
    CHECK(e.generated);
    cleanup(&s);
    return true;
}

static bool tracking_work(size_t words, bool liang, bool reference)
{
#ifndef LITRYN_TEST_LIANG
    if (liang)
        return true;
#endif
    char text[16384];
    size_t used = 0;
    const char *word = liang ? "hyphenation" : "aaa";
    for (size_t i = 0; i < words; ++i)
    {
        if (i)
            text[used++] = ' ';
        memcpy(text + used, word, strlen(word));
        used += strlen(word);
    }
    text[used] = 0;
    setup s = {0};
    backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
    language lp = {0};
#ifdef LITRYN_TEST_LIANG
    if (liang)
    {
        CHECK(real_setup(&s, &b, text, "en-us"));
    }
    else
#endif
    {
        CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_AUTO));
        CHECK(hyphenate(&s, &lp));
    }
    spacing p = {.stretch = 20, .shrink = 5};
    expansion_policy e = {.stretch = 20000, .shrink = 20000};
    litryn_paragraph_optimizer_request q = request(&s, &b, &p, 150);
    q.reuse_verify = true;
    tracking_test_policy t = {.stretch = 3, .shrink = 2};
    q.tracking_policy = track_policy;
    q.tracking_user = &t;
    q.expansion_policy = expand_policy;
    q.expansion_user = &e;
    litryn_paragraph_interactive_options o = {.tracking_intrinsic = track_intrinsic,
                                              .tracking_intrinsic_user = &t,
                                              .spacing_intrinsic = intrinsic,
                                              .spacing_intrinsic_user = &p,
                                              .discretionary_intrinsic = certify_bounded,
                                              .discretionary_intrinsic_user = &b,
                                              .expansion_intrinsic = expand_intrinsic,
                                              .expansion_intrinsic_user = &e};
    bench_allocator alloc = {0};
    litryn_paragraph_optimizer_report r;
    CHECK(litryn_paragraph_optimizer_build_interactive(
              (litryn_allocator){&alloc, bench_allocate, bench_deallocate}, &q, &o, &r) ==
              LITRYN_OK &&
          r.result);
    CHECK(!r.work.materialized_edges && r.interactive.intrinsic_calls == words - 1);
    CHECK(r.interactive.expansion_intrinsic_calls == s.tv.run_count);
    CHECK(r.interactive.tracking_intrinsic_original_calls == s.tv.cluster_count - 1);
    /* One range query per edge the search composes. Glyph scaling's rounding and the pair a line
     * closes outweigh these narrow spaces, yet a start retires once its line overflows: a break
     * takes lines from the starts within about a measure of it. */
    CHECK(r.interactive.tracking_original_range_queries == r.interactive.tracking_fast_edges &&
          r.interactive.tracking_original_range_queries <= r.work.candidates * 8 &&
          !r.interactive.width_restarts);
    CHECK(liang || !r.interactive.search_shaper_calls);
    uint64_t work_expected =
        liang           ? words == 64 ? UINT64_C(0xca72ff2bbddb84b9) : UINT64_C(0x674e56d144bec0e5)
        : words == 1024 ? UINT64_C(0xbd643b3bca2ddf19)
                        : UINT64_C(0x982c5dc352f8bec0);
    CHECK(tracking_work_fingerprint(&r.interactive) == work_expected);
    if (liang)
    {
        /* A patch group is read once per side, even where many lines use it. */
        CHECK(r.work.candidates == words * 3 && r.interactive.expansion_patch_queries <= words * 4);
    }
    litryn_paragraph_optimizer_view v;
    CHECK(litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK);
    uint64_t expected =
        liang           ? words == 64 ? UINT64_C(0xb7c06cb10fbc634e) : UINT64_C(0x9375bd5c66f25cff)
        : words == 1024 ? UINT64_C(0xa4dc0b2fb020ae41)
                        : UINT64_C(0x8d5ac300aba202d8);
    CHECK(tracking_fingerprint(&v) == expected);
    /* The same selected opportunities must be published without asking the intrinsic policy to
     * certify the physical pairs again. */
    q.reuse_verify = false;
    litryn_paragraph_optimizer_report ordinary;
    litryn_paragraph_optimizer_view replay;
    CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &o,
                                                       &ordinary) == LITRYN_OK &&
          ordinary.result && !ordinary.interactive.selected_tracking_verifications);
    CHECK(litryn_paragraph_optimizer_get(ordinary.result, &replay) == LITRYN_OK &&
          tracking_fingerprint(&replay) == expected);
    litryn_paragraph_optimizer_destroy(ordinary.result);
    if (reference)
    {
        litryn_paragraph_optimizer_report exact;
        litryn_paragraph_optimizer_view rv;
        CHECK(optimize(&q, &exact, &rv));
        CHECK(tracking_fingerprint(&rv) == tracking_fingerprint(&v));
        litryn_paragraph_optimizer_destroy(exact.result);
    }
    printf("tracking work words=%zu liang=%u candidates=%zu full=%zu fragment_queries=%zu "
           "patch_queries=%zu intrinsic=%zu policy=%zu allocations=%zu value=%016llx\n",
           words, liang, r.work.candidates, r.work.materialized_edges,
           r.interactive.expansion_fragment_queries, r.interactive.expansion_patch_queries,
           r.interactive.expansion_intrinsic_calls, r.interactive.expansion_policy_calls,
           alloc.attempts, (unsigned long long)tracking_fingerprint(&v));
    printf("tracking work original=%zu patch=%zu cross=%zu ranges=%zu fast=%zu verify=%zu\n",
           r.interactive.tracking_intrinsic_original_calls,
           r.interactive.tracking_intrinsic_patch_calls,
           r.interactive.tracking_intrinsic_cross_calls,
           r.interactive.tracking_original_range_queries, r.interactive.tracking_fast_edges,
           r.interactive.selected_tracking_verifications);
    printf("tracking structural fingerprint words=%zu liang=%u: %016llx\n", words, liang,
           (unsigned long long)tracking_work_fingerprint(&r.interactive));
    litryn_paragraph_optimizer_destroy(r.result);
    CHECK(!alloc.live_count);
    cleanup(&s);
    return true;
}

/* The reference search allocates nothing for letter spacing or glyph scaling per edge it
 * composes. It composes nearly every pair of breaks either way (without a flow no start is
 * retired), so with both its allocations per edge are those without either: the bound allows one
 * allocation in ten edges more. Negative control: building both results for one line, as the
 * search once did for every edge, allocates, and that per edge would exceed the bound. */
static bool tracking_reference_allocations(void)
{
    char text[2048];
    size_t used = 0;
    for (size_t i = 0; i < 256; ++i)
    {
        if (i)
            text[used++] = ' ';
        memcpy(text + used, "aaa", 3);
        used += 3;
    }
    text[used] = 0;
    setup s = {0};
    backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
    language lp = {0};
    CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_AUTO));
    CHECK(hyphenate(&s, &lp));
    spacing p = {.stretch = 20, .shrink = 5};
    expansion_policy e = {.stretch = 20000, .shrink = 20000};
    tracking_test_policy t = {.stretch = 3, .shrink = 2};
    size_t attempts[2] = {0};
    size_t edges[2] = {0};
    litryn_paragraph_optimizer_report kept = {0};
    for (unsigned with = 0; with < 2; ++with)
    {
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, 150);
        if (with)
        {
            q.tracking_policy = track_policy;
            q.tracking_user = &t;
            q.expansion_policy = expand_policy;
            q.expansion_user = &e;
        }
        bench_allocator alloc = {0};
        litryn_paragraph_optimizer_report r;
        CHECK(litryn_paragraph_optimizer_build(
                  (litryn_allocator){&alloc, bench_allocate, bench_deallocate}, &q, &r) ==
                  LITRYN_OK &&
              r.result);
        attempts[with] = alloc.attempts;
        edges[with] = r.work.materialized_edges;
        if (with)
            kept = r;
        else
            litryn_paragraph_optimizer_destroy(r.result);
    }
    /* At most one allocation in ten edges more than the search makes per edge without them. */
    CHECK(edges[0] > 10000 && edges[1] > 10000);
    const size_t bound = edges[1] * (attempts[0] / edges[0]) +
                         edges[1] * (attempts[0] % edges[0]) / edges[0] + edges[1] / 10;
    CHECK(attempts[1] <= bound);
    /* The negative control: one line's builds, as the search once made them for each edge. */
    litryn_paragraph_optimizer_view v;
    CHECK(litryn_paragraph_optimizer_get(kept.result, &v) == LITRYN_OK);
    bench_allocator control = {0};
    const litryn_allocator counted = {&control, bench_allocate, bench_deallocate};
    litryn_font_expansion_request eq = {
        .justification = v.justification, .policy = expand_policy, .policy_user = &e};
    litryn_font_expansion_report er;
    CHECK(litryn_font_expansion_build(counted, &eq, &er) == LITRYN_OK && er.result);
    litryn_tracking_request tq = {
        .expansion = er.result, .policy = track_policy, .policy_user = &t};
    litryn_tracking_report tr;
    CHECK(litryn_tracking_build(counted, &tq, &tr) == LITRYN_OK && tr.result);
    litryn_tracking_destroy(tr.result);
    litryn_font_expansion_destroy(er.result);
    CHECK(control.attempts >= 2 && !control.live_count);
    CHECK(attempts[1] + edges[1] * control.attempts > bound);
    printf("tracking reference allocations: edges=%zu/%zu attempts=%zu/%zu bound=%zu; one line's "
           "builds %zu\n",
           edges[0], edges[1], attempts[0], attempts[1], bound, control.attempts);
    litryn_paragraph_optimizer_destroy(kept.result);
    cleanup(&s);
    return true;
}

static bool tracking_seeded(void)
{
    for (unsigned seed = 0; seed < 48; ++seed)
    {
        setup s = {0};
        backend b = {.concat = true,
                     .patch_advance = 10,
                     .mark_advance = 5,
                     .seed = UINT32_C(0x54315000) + seed};
        CHECK(prepare(&s, seed & 1 ? "aa abcdefghijklmnop zz" : "aa ab­cdefghijklmnop zz", 0, &b,
                      LITRYN_TYPESETTING_AUTO));
        language lp = {.words = {3, 3},
                       .lengths = {seed & 1 ? 16 : 18, seed & 1 ? 16 : 18},
                       .boundaries = {seed & 1 ? 8 : 10, seed & 1 ? 14 : 16},
                       .count = 2};
        CHECK(hyphenate(&s, &lp));
        spacing p = {.stretch = (int64_t)(seed % 9), .shrink = (int64_t)(seed % 3)};
        expansion_policy e = {.stretch = 40000 * (seed % 9),
                              .shrink = 20000 * (seed % 7),
                              .width_dependent = seed % 3 == 0};
        prefix_policy dp = {.backend = &b, .kind = seed % 6, .bounded = (seed & 8) != 0};
        if (dp.kind == 4)
            dp.bounded = false;
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, 60 + seed);
        q.discretionary_policy = prefix_ordinary;
        q.discretionary_user = &dp;
        tracking_test_policy t = {.stretch = 3, .shrink = 2};
        q.tracking_policy = track_policy;
        q.tracking_user = &t;
        q.expansion_policy = expand_policy;
        q.expansion_user = &e;
        q.scoring.font_expansion_badness_demerits = seed % 5;
        q.scoring.tracking_badness_demerits = seed % 7;
        t.uncertified = seed % 5 == 0;
        t.geometry_dependent = seed % 3 == 1;
        t.refuse_pair = seed % 4 == 0 ? 6 : 0;
        q.scoring.double_discretionary_demerits = 70;
        q.scoring.adjacent_fitness_demerits = 40;
        q.scoring.automatic_hyphenation_penalty = 3;
        q.scoring.authored_discretionary_penalty = 2;
        litryn_paragraph_interactive_options o = {.tracking_intrinsic = track_intrinsic,
                                                  .tracking_intrinsic_user = &t,
                                                  .spacing_intrinsic = intrinsic,
                                                  .spacing_intrinsic_user = &p,
                                                  .discretionary_intrinsic = prefix_intrinsic,
                                                  .discretionary_intrinsic_user = &dp,
                                                  .expansion_intrinsic = expand_intrinsic,
                                                  .expansion_intrinsic_user = &e};
        CHECK(tracking_compare(&s, &q, &o, seed < 8, NULL));
        cleanup(&s);
    }
    puts("tracking seeded v1 seed=0x54315000 cases=48; prefixes/origins/spacing/penalties");
    return true;
}

static bool tracking_real(void)
{
#ifdef LITRYN_TEST_LIANG
    const char *texts[] = {"hyphenation international associate words",
                           "HYPHENATION hy­phenation as­so­ciate words",
                           "københavn ØNSKER danske ÅRSTIDER"};
    for (size_t i = 0; i < 3; ++i)
    {
        setup s = {0};
        backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
        CHECK(real_setup(&s, &b, texts[i], i == 2 ? "da" : "en-us"));
        spacing p = {.stretch = 5, .shrink = 2};
        expansion_policy e = {.stretch = 100000, .shrink = 100000};
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, 115);
        tracking_test_policy t = {.stretch = 3, .shrink = 2};
        q.tracking_policy = track_policy;
        q.tracking_user = &t;
        q.expansion_policy = expand_policy;
        q.expansion_user = &e;
        litryn_paragraph_interactive_options o = {.tracking_intrinsic = track_intrinsic,
                                                  .tracking_intrinsic_user = &t,
                                                  .spacing_intrinsic = intrinsic,
                                                  .spacing_intrinsic_user = &p,
                                                  .discretionary_intrinsic = certify_bounded,
                                                  .discretionary_intrinsic_user = &b,
                                                  .expansion_intrinsic = expand_intrinsic,
                                                  .expansion_intrinsic_user = &e};
        CHECK(tracking_compare(&s, &q, &o, false, NULL));
        cleanup(&s);
    }
    uint64_t expected = 0;
    uint64_t expected_work = 0;
    size_t attempts = 0;
    size_t calls = 0;
    const size_t unrelated[] = {0, 100, 1000};
    for (size_t n = 0; n < 3; ++n)
    {
        char source[16000];
        size_t at = 0;
        for (size_t i = 0; i < unrelated[n]; ++i)
        {
            memcpy(source + at, "x\n\n", 3);
            at += 3;
        }
        const char *target = "aa bb hy­phenation international associate zz";
        memcpy(source + at, target, strlen(target));
        at += strlen(target);
        for (size_t i = 0; i < unrelated[n]; ++i)
        {
            memcpy(source + at, "\n\nx", 3);
            at += 3;
        }
        source[at] = 0;
        setup s = {0};
        backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
        CHECK(create(&s.f, source, 0));
        litryn_typography_request tq = request_for(&s.f);
        litryn_typography_edge path = {.index = unrelated[n]};
        tq.path = &path;
        tq.path_length = 1;
        tq.baseline.language = "en-us";
        tq.baseline.language_length = 5;
        litryn_typography_resolution tr;
        CHECK(litryn_typography_resolve(litryn_allocator_system(), &tq, &tr) == LITRYN_OK &&
              tr.result);
        s.typography = tr.result;
        CHECK(finish(&s, &b, LITRYN_TYPESETTING_AUTO));
        litryn_hyphenation_liang_context lc = {.allocator = litryn_allocator_system(),
                                               .registry = test_hyphenation()};
        CHECK(discover(&s, litryn_hyphenation_liang_provide, &lc));
        spacing p = {.stretch = 20, .shrink = 5};
        expansion_policy e = {.stretch = 20000, .shrink = 20000};
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, 95);
        q.reuse_verify = true;
        tracking_test_policy t = {.stretch = 3, .shrink = 2};
        q.tracking_policy = track_policy;
        q.tracking_user = &t;
        q.expansion_policy = expand_policy;
        q.expansion_user = &e;
        litryn_paragraph_interactive_options o = {.tracking_intrinsic = track_intrinsic,
                                                  .tracking_intrinsic_user = &t,
                                                  .spacing_intrinsic = intrinsic,
                                                  .spacing_intrinsic_user = &p,
                                                  .discretionary_intrinsic = certify_bounded,
                                                  .discretionary_intrinsic_user = &b,
                                                  .expansion_intrinsic = expand_intrinsic,
                                                  .expansion_intrinsic_user = &e};
        test_allocator_state alloc = {0};
        litryn_paragraph_optimizer_report r;
        CHECK(litryn_paragraph_optimizer_build_interactive(test_allocator_make(&alloc), &q, &o,
                                                           &r) == LITRYN_OK &&
              r.result);
        litryn_paragraph_optimizer_view v;
        CHECK(litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK);
        uint64_t value = tracking_fingerprint(&v);
        uint64_t work = tracking_work_fingerprint(&r.interactive);
        work = hash_value(work, r.interactive.expansion_fragment_queries);
        work = hash_value(work, r.interactive.expansion_patch_queries);
        work = hash_value(work, r.interactive.expansion_intrinsic_calls);
        work = hash_value(work, r.interactive.expansion_policy_calls);
        work = hash_value(work, r.interactive.tracking_intrinsic_original_calls);
        work = hash_value(work, r.interactive.tracking_intrinsic_patch_calls);
        work = hash_value(work, r.interactive.tracking_intrinsic_cross_calls);
        work = hash_value(work, r.interactive.tracking_fast_edges);
        if (!n)
        {
            expected = value;
            expected_work = work;
            attempts = alloc.attempts;
            calls = e.calls + e.certificates + t.calls + t.certificates;
        }
        CHECK(expected == value && expected_work == work && attempts == alloc.attempts &&
              calls == e.calls + e.certificates + t.calls + t.certificates);
        printf("tracking locality unrelated=%zu allocations=%zu callbacks=%zu value=%016llx "
               "work=%016llx\n",
               unrelated[n], attempts, calls, (unsigned long long)value, (unsigned long long)work);
        litryn_paragraph_optimizer_destroy(r.result);
        CHECK(!alloc.live_count);
        cleanup(&s);
    }
#endif
    return true;
}

static bool tracking_failures(void)
{
    setup s = {0};
    backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
    CHECK(prepare(&s, "aa abcdefghijklmnopqrstuvwxyz zz", 0, &b, LITRYN_TYPESETTING_AUTO));
    language lp = {
        .words = {3, 3, 3}, .lengths = {26, 26, 26}, .boundaries = {8, 16, 24}, .count = 3};
    CHECK(hyphenate(&s, &lp));
    spacing p = {.stretch = 20, .shrink = 5};
    expansion_policy e = {.stretch = 20000, .shrink = 20000};
    litryn_paragraph_optimizer_request q = request(&s, &b, &p, 86);
    tracking_test_policy t = {.stretch = 3, .shrink = 2};
    q.tracking_policy = track_policy;
    q.tracking_user = &t;
    q.expansion_policy = expand_policy;
    q.expansion_user = &e;
    litryn_paragraph_interactive_options o = {.tracking_intrinsic = track_intrinsic,
                                              .tracking_intrinsic_user = &t,
                                              .spacing_intrinsic = intrinsic,
                                              .spacing_intrinsic_user = &p,
                                              .discretionary_intrinsic = certify_bounded,
                                              .discretionary_intrinsic_user = &b,
                                              .expansion_intrinsic = expand_intrinsic,
                                              .expansion_intrinsic_user = &e};
    uint64_t before = lower_snapshot(&s);
    litryn_syntax_tree_destroy(s.f.syntax);
    s.f.syntax = NULL;
    litryn_token_stream_destroy(s.f.tokens);
    s.f.tokens = NULL;
    litryn_source_destroy(s.f.source);
    s.f.source = NULL;
    litryn_paragraph_optimizer_report sentinel;
    memset(&sentinel, 0xa5, sizeof(sentinel));
    for (unsigned fast = 0; fast < 2; ++fast)
    {
        test_allocator_state a = {0};
        litryn_paragraph_optimizer_report r;
        CHECK((fast ? litryn_paragraph_optimizer_build_interactive(test_allocator_make(&a), &q, &o,
                                                                   &r)
                    : litryn_paragraph_optimizer_build(test_allocator_make(&a), &q, &r)) ==
                  LITRYN_OK &&
              r.result);
        size_t attempts = a.attempts;
        litryn_paragraph_optimizer_destroy(r.result);
        CHECK(!a.live_count);
        for (size_t fail = 1; fail <= attempts; ++fail)
        {
            a = (test_allocator_state){.fail_on_attempt = fail};
            r = sentinel;
            CHECK((fast ? litryn_paragraph_optimizer_build_interactive(test_allocator_make(&a), &q,
                                                                       &o, &r)
                        : litryn_paragraph_optimizer_build(test_allocator_make(&a), &q, &r)) ==
                  LITRYN_ERROR_OUT_OF_MEMORY);
            CHECK(!memcmp(&r, &sentinel, sizeof(r)) && !a.live_count && !a.metadata_error);
        }
        t.fail = true;
        a = (test_allocator_state){0};
        r = sentinel;
        CHECK((fast ? litryn_paragraph_optimizer_build_interactive(test_allocator_make(&a), &q, &o,
                                                                   &r)
                    : litryn_paragraph_optimizer_build(test_allocator_make(&a), &q, &r)) ==
              LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(!memcmp(&r, &sentinel, sizeof(r)) && !a.live_count);
        t.fail = false;
        printf("tracking allocation sweep fast=%u attempts=%zu; source detached; callback error "
               "atomic\n",
               fast, attempts);
    }
    q.reuse_verify = true;
    t.lie = true;
    test_allocator_state a = {0};
    litryn_paragraph_optimizer_report r = sentinel;
    CHECK(litryn_paragraph_optimizer_build_interactive(test_allocator_make(&a), &q, &o, &r) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(!memcmp(&r, &sentinel, sizeof(r)) && !a.live_count);
    t.lie = false;
    t.intrinsic_fail = true;
    r = sentinel;
    CHECK(litryn_paragraph_optimizer_build_interactive(test_allocator_make(&a), &q, &o, &r) ==
          LITRYN_ERROR_OUT_OF_MEMORY);
    CHECK(!memcmp(&r, &sentinel, sizeof(r)) && !a.live_count);
    t.intrinsic_fail = false;
    t.generated_malformed = true;
    CHECK(litryn_paragraph_optimizer_build_interactive(test_allocator_make(&a), &q, &o, &r) ==
          LITRYN_OK);
    CHECK(!r.result && r.outcome == LITRYN_PARAGRAPH_OPTIMIZER_INVALID_INTRINSIC_POLICY &&
          !a.live_count);
    t.generated_malformed = false;
    t.generated_failure = true;
    r = sentinel;
    CHECK(litryn_paragraph_optimizer_build_interactive(test_allocator_make(&a), &q, &o, &r) ==
          LITRYN_ERROR_OUT_OF_MEMORY);
    CHECK(!memcmp(&r, &sentinel, sizeof(r)) && !a.live_count);
    t.generated_failure = false;
    CHECK(before == lower_snapshot(&s));
    CHECK(tracking_compare(&s, &q, &o, false, NULL));
    cleanup(&s);
    return true;
}

static bool tracking_allocation_free(void)
{
    setup s = {0};
    backend backend_state = {0};
    language lp = {0};
    spacing unused = {0};
    CHECK(prepare(&s, "aaa bbb ccc ddd", 0, &backend_state, LITRYN_TYPESETTING_AUTO));
    CHECK(hyphenate(&s, &lp));
    certificate_policy p = {.suppressed_byte = SIZE_MAX, .unsuppressed_byte = SIZE_MAX};
    litryn_paragraph_optimizer_request q = request(&s, &backend_state, &unused, 75);
    q.spacing_policy = certified_final;
    q.spacing_user = &p;
    tracking_test_policy t = {.stretch = 3, .shrink = 2};
    q.tracking_policy = track_policy;
    q.tracking_user = &t;
    test_allocator_state a = {0};
    litryn_paragraph_optimizer_result storage = {.allocator = test_allocator_make(&a)};
    litryn_optimizer_recall recall = {0};
    litryn_optimizer_builder b = {
        .result = &storage,
        .recall = &recall,
        .options = {.tracking_intrinsic = track_intrinsic, .tracking_intrinsic_user = &t},
        .request = &q,
        .text = s.tv,
        .intrinsic = certified_intrinsic,
        .intrinsic_user = &p};
    CHECK(litryn_optimizer_fast_create(&b) == LITRYN_OK);
    for (size_t paragraph = 0; paragraph < b.text.paragraph_count; ++paragraph)
    {
        CHECK(litryn_optimizer_fast_paragraph(&b, paragraph, true) == LITRYN_OK);
    }
    size_t attempts = a.attempts;
    size_t callbacks = p.intrinsic_calls + t.certificates;
    for (size_t i = 0; i < 10000; ++i)
    {
        size_t index = i % test_break_count(&s.tv);
        const litryn_linebreak_opportunity o_value = test_break_at(&s.tv, index);
        const litryn_linebreak_opportunity *o = &o_value;
        litryn_optimizer_candidate c = {.line = {.source = LITRYN_LINE_PLAN_BASE_OPPORTUNITY,
                                                 .visible_end = o->logical_boundary,
                                                 .consumed_boundary = o->logical_boundary,
                                                 .end = o->terminal ? LITRYN_LINEFLOW_PARAGRAPH_END
                                                                    : LITRYN_LINEFLOW_SOFT_WRAP}};
        litryn_optimizer_evaluated e = {0};
        CHECK(litryn_optimizer_fast_edge(&b, &c, 0, NULL, 0, &e) == LITRYN_OK && e.fast);
        CHECK(a.attempts == attempts && p.intrinsic_calls + t.certificates == callbacks);
    }
    CHECK(b.report.interactive.safe_queries == 10000);
    litryn_optimizer_fast_destroy(&b);
    CHECK(!a.live_count && !a.metadata_error);
    printf("10000 tracking fact queries: allocator attempts unchanged at %zu; no callbacks\n",
           attempts);
    cleanup(&s);
    return true;
}

static bool tracking_arithmetic(void)
{
    const int64_t cases[][5] = {{20, 100, 100, 0, 0},
                                {3, 7, 100, 0, 0},
                                {3, 2, 5, 5, 0},
                                {3, 2, 2, 2, 3},
                                {0, 0, 10, 10, 0},
                                {0, 0, 0, 0, 10},
                                {1, INT64_MAX, INT64_MAX, 0, 0}};
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
        for (unsigned negative = 0; negative < 2; ++negative)
        {
            litryn_paragraph_optimizer_request q = {
                .max_inline_advance = 50,
                .expansion_policy = expand_policy,
                .tracking_policy = track_policy,
                .scoring = {.line_penalty = 10,
                            .font_expansion_badness_demerits = 7,
                            .tracking_badness_demerits = 11}};
            litryn_optimizer_builder b = {.request = &q};
            litryn_optimizer_candidate c = {0};
            litryn_optimizer_state next = {.fitness = LITRYN_PARAGRAPH_DECENT};
            litryn_justification_line f = {.effective_natural_advance = negative ? 60 : 40,
                                           .total_stretch = cases[i][0],
                                           .total_shrink = cases[i][0]};
            litryn_line_compose_line line = {.end = LITRYN_LINEFLOW_SOFT_WRAP, .display_length = 1};
            litryn_paragraph_expansion_line e = {.stretch = cases[i][1], .shrink = cases[i][1]};
            litryn_paragraph_tracking_line t = {.stretch = cases[i][2], .shrink = cases[i][2]};
            CHECK(litryn_optimizer_score_line(&b, &c, &f, &line, &e, &t, &next, 0) == LITRYN_OK);
            CHECK(next.tracking_records[0].applied == (negative ? -cases[i][3] : cases[i][3]));
            CHECK(next.tracking_records[0].post_residual ==
                  (negative ? -cases[i][4] : cases[i][4]));
            /* Measured against every range's capacity. */
            const uint64_t cap =
                (uint64_t)cases[i][0] + (uint64_t)cases[i][1] + (uint64_t)cases[i][2];
            litryn_u32 bad;
            CHECK(litryn_paragraph_badness(10, cap, next.records[0].fitting_target, &bad) ==
                  LITRYN_OK);
            CHECK(next.records[0].badness == bad);
            CHECK(next.tracking_records[0].demerits == 11 * next.tracking_records[0].badness);
            if (cases[i][3])
            {
                q.scoring.tracking_badness_demerits = UINT64_MAX;
                next = (litryn_optimizer_state){.fitness = LITRYN_PARAGRAPH_DECENT};
                CHECK(litryn_optimizer_score_line(&b, &c, &f, &line, &e, &t, &next, 0) ==
                      LITRYN_ERROR_LIMIT);
            }
        }
    puts("tracking arithmetic: sequential capacity, stretch/shrink, exhausted/zero, checked "
         "demerits");
    return true;
}

static bool tracking_choice(void)
{
    setup s = {0};
    backend b = {0};
    language lp = {0};
    spacing p = {.stretch = 5, .shrink = 3};
    CHECK(prepare(&s, "aaa bbbb cc ddd e", 0, &b, LITRYN_TYPESETTING_LTR));
    CHECK(hyphenate(&s, &lp));
    tracking_test_policy t = {.stretch = 3, .shrink = 3};
    litryn_paragraph_optimizer_request q = request(&s, &b, &p, 84);
    litryn_paragraph_interactive_options o = {.spacing_intrinsic = intrinsic,
                                              .spacing_intrinsic_user = &p,
                                              .tracking_intrinsic = track_intrinsic,
                                              .tracking_intrinsic_user = &t};
    size_t first[3];
    size_t counts[3];
    unsigned long long scores[3];
    for (unsigned mode = 0; mode < 3; ++mode)
    {
        q.tracking_policy = mode ? track_policy : NULL;
        q.tracking_user = &t;
        q.scoring.tracking_badness_demerits = mode == 2 ? 1000000 : 0;
        litryn_paragraph_optimizer_report r;
        litryn_paragraph_optimizer_view v;
        CHECK(optimize(&q, &r, &v));
        CHECK(exhaustive(&s, &q, &v));
        CHECK(tracking_compare(&s, &q, &o, false, NULL));
        first[mode] = litryn_paragraph_optimizer_line_at(v.result, 0).selected.consumed_boundary;
        counts[mode] = v.line_count;
        scores[mode] =
            (unsigned long long)litryn_paragraph_optimizer_paragraph_at(v.result, 0).demerits;
        CHECK(litryn_paragraph_optimizer_paragraph_at(v.result, 0).pass == 1 &&
              !litryn_paragraph_optimizer_paragraph_at(v.result, 0).beyond_tolerance);
        printf("tracking choice mode=%u first=%zu lines=%zu score=%llu\n", mode, first[mode],
               v.line_count,
               (unsigned long long)litryn_paragraph_optimizer_paragraph_at(v.result, 0).demerits);
        litryn_paragraph_optimizer_destroy(r.result);
    }
    /* Letter spacing's capacity counts in the fit even where it takes nothing (word spacing
     * comes first): the same lines cost less, and its unused capacity costs no demerits. */
    CHECK(counts[0] == 2 && counts[1] == 2 && counts[2] == 2 && first[0] == 9 && first[1] == 9 &&
          first[2] == 9 && scores[0] == 3821 && scores[1] == 200 && scores[2] == 200);
    cleanup(&s);
    return true;
}

static bool tracking_certification(void)
{
    const char *texts[] = {"aaa bbb ccc ddd", "אב גד הו זח", "ab אב cd ef"};
    for (size_t i = 0; i < 3; ++i)
    {
        setup s = {0};
        backend b = {0};
        language lp = {0};
        spacing p = {.stretch = 2, .shrink = 1};
        CHECK(prepare(&s, texts[i], 0, &b, LITRYN_TYPESETTING_AUTO));
        CHECK(hyphenate(&s, &lp));
        tracking_test_policy t = {.stretch = 3, .shrink = 2};
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, 75);
        q.tracking_policy = track_policy;
        q.tracking_user = &t;
        litryn_paragraph_interactive_options o = {.spacing_intrinsic = intrinsic,
                                                  .spacing_intrinsic_user = &p,
                                                  .tracking_intrinsic = track_intrinsic,
                                                  .tracking_intrinsic_user = &t};
        litryn_paragraph_interactive_work w;
        CHECK(tracking_compare(&s, &q, &o, true, &w));
        CHECK(!w.materializations && w.tracking_fast_edges && !w.tracking_exact_fallback_edges);
        CHECK((t.reverse != 0) == (i != 0));
        if (!i)
        {
            t.refuse_pair = 5;
            CHECK(tracking_compare(&s, &q, &o, true, &w));
            CHECK(w.materializations && w.tracking_fast_edges);
            t.refuse_pair = 0;
            t.uncertified = true;
            CHECK(tracking_compare(&s, &q, &o, true, &w));
            CHECK(w.materializations);
            t.uncertified = false;
            o.tracking_intrinsic = NULL;
            CHECK(tracking_compare(&s, &q, &o, true, &w));
            CHECK(w.exact_fallbacks);
            o.tracking_intrinsic = track_intrinsic;
            litryn_paragraph_optimizer_report sentinel;
            litryn_paragraph_optimizer_report r;
            memset(&sentinel, 0xa5, sizeof(sentinel));
            r = sentinel;
            size_t certificates_before = t.certificates;
            q.reuse_verify = true;
            t.swap = true;
            CHECK(litryn_paragraph_optimizer_build_interactive(
                      litryn_allocator_system(), &q, &o, &r) == LITRYN_ERROR_INVALID_ARGUMENT);
            CHECK(!memcmp(&r, &sentinel, sizeof(r)));
            CHECK(t.certificates - certificates_before == s.tv.cluster_count);
            t.swap = false;
            t.malformed = true;
            CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &o,
                                                               &r) == LITRYN_OK);
            CHECK(!r.result && r.outcome == LITRYN_PARAGRAPH_OPTIMIZER_INVALID_INTRINSIC_POLICY);
            t.malformed = false;
            t.uncertified = true;
            t.invalid = true;
            CHECK(tracking_compare(&s, &q, &o, true, &w));
            CHECK(w.materializations);
            t.invalid = false;
            t.fail = true;
            r = sentinel;
            CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &o,
                                                               &r) == LITRYN_ERROR_OUT_OF_MEMORY);
            CHECK(!memcmp(&r, &sentinel, sizeof(r)));
            t.fail = false;
        }
        cleanup(&s);
    }
    puts("tracking certificates: LTR/RTL physical order and both in one line, "
         "partial/scale-dependent "
         "exact fallback");
    return true;
}

static bool tracking_prefix_queries(litryn_font_expansion_policy_fn expansion, void *expansion_user,
                                    litryn_font_expansion_intrinsic_policy_fn certificate)
{
    setup s = {0};
    backend backend_state = {.concat = true, .patch_advance = 10, .mark_advance = 5};
    language lp = {
        .words = {3, 3, 3}, .lengths = {26, 26, 26}, .boundaries = {8, 16, 24}, .count = 3};
    CHECK(prepare(&s, "aa abcdefghijklmnopqrstuvwxyz zz", 0, &backend_state,
                  LITRYN_TYPESETTING_AUTO));
    CHECK(hyphenate(&s, &lp));
    spacing p = {.stretch = 20, .shrink = 5};
    litryn_paragraph_optimizer_request q = request(&s, &backend_state, &p, 85);
    q.expansion_policy = expansion;
    q.expansion_user = expansion_user;
    tracking_test_policy t = {.stretch = 3, .shrink = 2};
    q.tracking_policy = track_policy;
    q.tracking_user = &t;
    test_allocator_state a = {0};
    litryn_paragraph_optimizer_result storage = {.allocator = test_allocator_make(&a)};
    litryn_optimizer_recall recall = {0};
    litryn_optimizer_builder b = {.result = &storage,
                                  .recall = &recall,
                                  .request = &q,
                                  .text = s.tv,
                                  .intrinsic = intrinsic,
                                  .intrinsic_user = &p,
                                  .options = {.tracking_intrinsic = track_intrinsic,
                                              .tracking_intrinsic_user = &t,
                                              .spacing_intrinsic = intrinsic,
                                              .spacing_intrinsic_user = &p,
                                              .discretionary_intrinsic = certify_bounded,
                                              .discretionary_intrinsic_user = &backend_state,
                                              .expansion_intrinsic = certificate,
                                              .expansion_intrinsic_user = expansion_user}};
    litryn_line_compose_request cq = {.typesetting = q.typesetting,
                                      .max_inline_advance = q.max_inline_advance,
                                      .resolve_font = q.resolve_font,
                                      .font_user = q.font_user,
                                      .shape = q.shape,
                                      .shape_user = q.shape_user,
                                      .policy = q.discretionary_policy,
                                      .policy_user = q.discretionary_user};
    CHECK(litryn_compose_evaluator_create(storage.allocator, &cq, &b.evaluator) == LITRYN_OK);
    CHECK(litryn_optimizer_fast_create(&b) == LITRYN_OK);
    for (size_t paragraph = 0; paragraph < b.text.paragraph_count; ++paragraph)
    {
        CHECK(litryn_optimizer_fast_paragraph(&b, paragraph, true) == LITRYN_OK);
    }
    litryn_line_plan_line line = {.paragraph = 0,
                                  .logical_start = 0,
                                  .visible_end = 8,
                                  .consumed_boundary = 8,
                                  .end = LITRYN_LINEFLOW_SOFT_WRAP,
                                  .source = LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION};
    litryn_compose_preparation first;
    litryn_compose_preparation equal;
    litryn_compose_preparation second;
    CHECK(litryn_compose_prepare(b.evaluator, &line, certify_bounded, &backend_state, &first) ==
              LITRYN_OK &&
          first.boundary);
    CHECK(litryn_compose_prepare(b.evaluator, &line, certify_bounded, &backend_state, &equal) ==
              LITRYN_OK &&
          equal.boundary);
    litryn_compose_prefix *right;
    litryn_compose_prefix *same;
    CHECK(litryn_compose_prepared_prefix(first.boundary, &right) == LITRYN_OK && right);
    CHECK(litryn_compose_prepared_prefix(equal.boundary, &same) == LITRYN_OK && same);
    litryn_compose_prefix_facts facts;
    litryn_compose_prefix_facts other;
    litryn_compose_prefix_get_facts(right, &facts);
    litryn_compose_prefix_get_facts(same, &other);
    CHECK(right != same && litryn_compose_prefix_equal(right, same) && facts.compact &&
          other.compact && facts.logical_start == other.logical_start &&
          facts.logical_end == other.logical_end &&
          facts.natural_advance == other.natural_advance && facts.run_count == other.run_count &&
          facts.cluster_count == other.cluster_count && facts.bidi == other.bidi &&
          facts.spacing == other.spacing);
    line.visible_end = line.consumed_boundary = 16;
    CHECK(litryn_compose_prepare(b.evaluator, &line, certify_bounded, &backend_state, &second) ==
              LITRYN_OK &&
          second.boundary);
    litryn_optimizer_candidate prepared = {
        .line = line, .preparation_checked = true, .prepared = second.boundary};
    size_t oi = test_break_count(&s.tv) - 1;
    litryn_optimizer_candidate safe = {
        .line = {.visible_end = test_break_at(&s.tv, oi).logical_boundary,
                 .consumed_boundary = test_break_at(&s.tv, oi).logical_boundary,
                 .end = LITRYN_LINEFLOW_PARAGRAPH_END},
        .terminal = true};
    if (expansion)
    {
        CHECK(litryn_compose_prepared_measure(b.evaluator, first.boundary) == LITRYN_OK);
        CHECK(litryn_compose_prepared_measure(b.evaluator, equal.boundary) == LITRYN_OK);
        CHECK(litryn_compose_prepared_measure(b.evaluator, second.boundary) == LITRYN_OK);
    }
    litryn_optimizer_evaluated uncached = {0};
    CHECK(litryn_optimizer_fast_edge(&b, &prepared, 8, right, 1, &uncached) == LITRYN_OK &&
          !uncached.fast);
    CHECK(litryn_optimizer_tracking_prepare(&b, first.boundary) == LITRYN_OK);
    CHECK(litryn_optimizer_tracking_prepare(&b, equal.boundary) == LITRYN_OK);
    CHECK(litryn_optimizer_tracking_prepare(&b, second.boundary) == LITRYN_OK);
    size_t attempts = a.attempts;
    size_t shapes = backend_state.shapes;
    size_t fonts = backend_state.fonts;
    size_t policies = backend_state.policies;
    size_t calls = p.calls;
    for (size_t i = 0; i < 10000; ++i)
    {
        litryn_optimizer_evaluated edge = {0};
        CHECK(litryn_optimizer_fast_edge(&b, i % 2 ? &safe : &prepared, 8, i % 4 < 2 ? right : same,
                                         1, &edge) == LITRYN_OK &&
              edge.fast && edge.usable);
        litryn_compose_prefix_destroy(edge.composed.prefix);
        CHECK(a.attempts == attempts && backend_state.shapes == shapes &&
              backend_state.fonts == fonts && backend_state.policies == policies &&
              p.calls == calls);
    }
    CHECK(b.report.interactive.compact_prefix_safe_edges == 5000 &&
          b.report.interactive.compact_prefix_prepared_edges == 5000);
    if (expansion)
        printf("expansion-enabled ");
    printf("10000 tracking compact prefix queries: %zu fixed setup allocations; 5000 safe + 5000 "
           "prepared; "
           "no shaping/spacing callbacks\n",
           attempts);
    CHECK(b.report.interactive.tracking_intrinsic_cross_calls == 10000);
    /* A separate exact-produced equal value retains exact-origin eligibility. */
    line.visible_end = line.consumed_boundary = 8;
    litryn_compose_evaluation exact;
    CHECK(litryn_compose_evaluate(b.evaluator, &line, NULL, 0, &exact) == LITRYN_OK &&
          exact.prefix);
    CHECK(litryn_compose_prefix_equal(exact.prefix, right));
    litryn_compose_prefix_get_facts(exact.prefix, &other);
    CHECK(other.origin == LITRYN_COMPOSE_PREFIX_EXACT_DISCRETIONARY && !other.compact);
    litryn_optimizer_evaluated rejected = {0};
    CHECK(litryn_optimizer_fast_edge(&b, &safe, 8, exact.prefix, 1, &rejected) == LITRYN_OK &&
          !rejected.fast);
    litryn_compose_prefix_destroy(exact.prefix);
    litryn_compose_prefix_destroy(right);
    litryn_compose_prefix_destroy(same);
    litryn_compose_prepared_destroy(first.boundary);
    litryn_compose_prepared_destroy(equal.boundary);
    litryn_compose_prepared_destroy(second.boundary);
    litryn_optimizer_fast_destroy(&b);
    litryn_compose_evaluator_destroy(b.evaluator);
    CHECK(!a.live_count && !a.metadata_error);
    cleanup(&s);
    return true;
}

/* Prefix sums include ragged suffixes and multiple mandatory segments. Their
 * representability must not manufacture a candidate-time overflow. */
static bool tracking_prefix_totals(void)
{
    const char *texts[] = {"a bcd", "ab c\\newline()de f", "abcd ef"};
    for (size_t i = 0; i < 3; ++i)
    {
        setup s = {0};
        backend b = {0};
        language lp = {0};
        spacing p = {0};
        CHECK(prepare(&s, texts[i], 0, &b, LITRYN_TYPESETTING_LTR));
        CHECK(hyphenate(&s, &lp));
        tracking_test_policy t = {.stretch = INT64_MAX, .shrink = INT64_MAX};
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, 25);
        q.tracking_policy = track_policy;
        q.tracking_user = &t;
        litryn_paragraph_interactive_options o = {.spacing_intrinsic = intrinsic,
                                                  .spacing_intrinsic_user = &p,
                                                  .tracking_intrinsic = track_intrinsic,
                                                  .tracking_intrinsic_user = &t};
        litryn_paragraph_optimizer_report sentinel;
        litryn_paragraph_optimizer_report a;
        litryn_paragraph_optimizer_report z;
        memset(&sentinel, 0xa5, sizeof(sentinel));
        a = z = sentinel;
        litryn_result as = litryn_paragraph_optimizer_build(litryn_allocator_system(), &q, &a);
        litryn_result zs =
            litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &o, &z);
        CHECK(as == zs);
        if (i == 2)
        {
            CHECK(as == LITRYN_ERROR_LIMIT && !memcmp(&a, &sentinel, sizeof(a)) &&
                  !memcmp(&z, &sentinel, sizeof(z)));
        }
        else
        {
            litryn_paragraph_optimizer_view av;
            litryn_paragraph_optimizer_view zv;
            CHECK(as == LITRYN_OK && a.result && z.result);
            CHECK(litryn_paragraph_optimizer_get(a.result, &av) == LITRYN_OK);
            CHECK(litryn_paragraph_optimizer_get(z.result, &zv) == LITRYN_OK);
            CHECK(tracking_fingerprint(&av) == tracking_fingerprint(&zv));
            CHECK(!z.work.materialized_edges);
            litryn_paragraph_optimizer_destroy(a.result);
            litryn_paragraph_optimizer_destroy(z.result);
        }
        cleanup(&s);
    }
    puts("tracking wide prefix totals: ragged suffix/mandatory segments READY; actual edge "
         "overflow atomic LIMIT");
    return true;
}

static bool tracking_rtl_chain(void)
{
    setup s = {0};
    backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
    CHECK(prepare(&s, "אב אבגדהוזחטיכלמנסעפצקרשת אב", 0, &b, LITRYN_TYPESETTING_AUTO));
    language lp = {
        .words = {5, 5, 5}, .lengths = {44, 44, 44}, .boundaries = {15, 25, 35}, .count = 3};
    CHECK(hyphenate(&s, &lp));
    spacing p = {.stretch = 20, .shrink = 5};
    expansion_policy e = {.stretch = 20000, .shrink = 20000};
    tracking_test_policy t = {.stretch = 3, .shrink = 2, .geometry_dependent = true};
    litryn_paragraph_optimizer_request q = request(&s, &b, &p, 86);
    q.expansion_policy = expand_policy;
    q.expansion_user = &e;
    q.tracking_policy = track_policy;
    q.tracking_user = &t;
    litryn_paragraph_interactive_options o = {.spacing_intrinsic = intrinsic,
                                              .spacing_intrinsic_user = &p,
                                              .expansion_intrinsic = expand_intrinsic,
                                              .expansion_intrinsic_user = &e,
                                              .tracking_intrinsic = track_intrinsic,
                                              .tracking_intrinsic_user = &t,
                                              .discretionary_intrinsic = certify_bounded,
                                              .discretionary_intrinsic_user = &b};
    litryn_paragraph_interactive_work w;
    CHECK(tracking_compare(&s, &q, &o, true, &w));
    CHECK(!w.materializations && w.compact_prefix_prepared_edges && t.reverse && t.generated);
    puts("tracking RTL prepared chain: reversed patch/original physical pairs; zero full "
         "materializations");
    cleanup(&s);
    return true;
}

/* A paragraph of several rows, each of which starts after a tab: a tab's width is its line's, so
 * that no policy is asked what it takes of one, within a row or, in a store that keeps what each
 * row's spaces take, where two meet. */
static bool tracking_beside_tabs(void)
{
    enum
    {
        WORDS = 80
    };

    static const char word[] = "abcdefghijklmnopqrstuvwxyzabcdefghijklmnopqrstuvwxyz\\tab()";
    static char text[WORDS * (sizeof(word) - 1) + 1];
    for (size_t i = 0; i < WORDS; ++i)
    {
        memcpy(text + i * (sizeof(word) - 1), word, sizeof(word));
    }
    setup s = {0};
    backend b = {.concat = true};
    CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_AUTO));
    language lp = {0};
    CHECK(hyphenate(&s, &lp));
    CHECK(s.tv.rows->count > 4);
    spacing p = {.stretch = 20, .shrink = 5};
    litryn_paragraph_optimizer_request q = request(&s, &b, &p, 1200);
    tracking_test_policy t = {.stretch = 3, .shrink = 2};
    q.tracking_policy = track_policy;
    q.tracking_user = &t;
    const unsigned char identity[] = {11};
    q.reuse_identity = identity;
    q.reuse_identity_length = sizeof(identity);
    litryn_record_ids ids = {0};
    q.ids = &ids;
    const litryn_paragraph_interactive_options o = {.tracking_intrinsic = track_intrinsic,
                                                    .tracking_intrinsic_user = &t,
                                                    .spacing_intrinsic = intrinsic,
                                                    .spacing_intrinsic_user = &p};
    litryn_paragraph_reuse *store;
    CHECK(litryn_paragraph_reuse_create(litryn_allocator_system(), &store) == LITRYN_OK);
    for (unsigned stored = 0; stored < 2; ++stored)
    {
        q.reuse = stored ? store : NULL;
        t.certificates = 0;
        litryn_paragraph_optimizer_report r;
        CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &o, &r) ==
                  LITRYN_OK &&
              r.result);
        CHECK(t.certificates && !t.tabs);
        litryn_paragraph_optimizer_destroy(r.result);
    }
    litryn_paragraph_reuse_destroy(store);
    cleanup(&s);
    return true;
}

/* A line of a divided word's last letter and an empty isolate shaped with it: the isolate's
 * characters end the line, so L1 (UAX #9) gives them the paragraph's level, where a pair of them
 * shrinks by less than in the word's. In each measure the lines are the reference's: where the line
 * is too wide but would fit at the word's level, and where it fits at both. */
static bool tracking_rest_at_line_end(void)
{
    static const char text[] = "\xd7\x90\xd7\x91\xd7\x92\xd7\x93\xd7\x94\xd7\x95\xd7\x96"
                               "\xe2\x81\xa6\xe2\x81\xa9 \xd7\x90\xd7\x91\xd7\x92";
    setup s = {0};
    backend b = {.concat = true,
                 .patch_advance = 10,
                 .mark_advance = 5,
                 .concat_unsafe_start = 14,
                 .concat_unsafe_end = 20};
    CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_LTR));
    language l = {.words = {0}, .lengths = {14}, .boundaries = {12}, .count = 1};
    CHECK(hyphenate(&s, &l));
    spacing p = {.stretch = 20, .shrink = 5};
    size_t divided = 0;
    for (litryn_layout_unit measure = 10; measure <= 120; ++measure)
    {
        tracking_test_policy t = {.stretch = 2, .shrink = 1, .space_shrink = 1, .level_shrink = 9};
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, measure);
        q.tracking_policy = track_policy;
        q.tracking_user = &t;
        const litryn_paragraph_interactive_options o = {.tracking_intrinsic = track_intrinsic,
                                                        .tracking_intrinsic_user = &t,
                                                        .spacing_intrinsic = intrinsic,
                                                        .spacing_intrinsic_user = &p,
                                                        .discretionary_intrinsic = certify_bounded,
                                                        .discretionary_intrinsic_user = &b};
        litryn_paragraph_optimizer_report reference, r;
        litryn_paragraph_optimizer_view rv, v;
        CHECK(optimize(&q, &reference, &rv));
        CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &o, &r) ==
                  LITRYN_OK &&
              r.result && litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK);
        if (value_fingerprint(&v) != value_fingerprint(&rv))
        {
            fprintf(stderr, "a divided word's rest at a line's end, measure %lld\n",
                    (long long)measure);
            return false;
        }
        divided += litryn_paragraph_optimizer_paragraph_at(rv.result, 0).automatic_hyphens;
        litryn_paragraph_optimizer_destroy(r.result);
        litryn_paragraph_optimizer_destroy(reference.result);
    }
    CHECK(divided);
    cleanup(&s);
    return true;
}

static bool tracking_aware_suite(void)
{
    CHECK(tracking_prefix_totals());
    CHECK(tracking_arithmetic());
    CHECK(tracking_choice());
    CHECK(tracking_certification());
    CHECK(tracking_matrix());
    CHECK(tracking_chain());
    CHECK(tracking_rtl_chain());
    CHECK(tracking_seeded());
    CHECK(tracking_real());
    CHECK(tracking_failures());
    CHECK(tracking_allocation_free());
    CHECK(tracking_prefix_queries(NULL, NULL, NULL));
    printf("tracking optimizer fingerprints: output %016llx work %016llx\n",
           (unsigned long long)tracking_output_hash, (unsigned long long)tracking_work_hash);
#ifdef LITRYN_TEST_LIANG
    CHECK(tracking_output_hash == UINT64_C(0xc6323cab22c3d747));
    CHECK(tracking_work_hash == UINT64_C(0xdc3fdc7ce77a797c));
#endif
    /* After the pinned fingerprints, which these cases would change. */
    CHECK(tracking_one_sided());
    CHECK(tracking_beside_tabs());
    CHECK(tracking_rest_at_line_end());
    return true;
}

#undef HASH
