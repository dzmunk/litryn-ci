#include "font_expansion.h"
#include "fragment_measure.h"
#include "line_composition_fixture.h"
#ifdef LITRYN_TEST_HARFBUZZ
#include "harfbuzz_trace.h"
#include "typesetting_harfbuzz.h"
#endif

static uint64_t suite = UINT64_C(14695981039346656037);

static uint64_t hash(uint64_t h, uint64_t v)
{
    for (unsigned i = 0; i < 8; ++i)
    {
        h ^= (v >> (i * 8)) & 255;
        h *= UINT64_C(1099511628211);
    }
    return h;
}

#define H(v) h = hash(h, (uint64_t)(v))

static uint64_t fingerprint(const litryn_font_expansion_view *v,
                            const litryn_font_expansion_work *w)
{
    uint64_t h = UINT64_C(14695981039346656037);
    H(v->line_count);
    H(v->opportunity_count);
    H(v->adjustment_count);
    for (size_t i = 0; i < v->line_count; ++i)
    {
        const litryn_font_expansion_line *l = &v->lines[i];
        H(l->input_line);
        H(l->first_opportunity);
        H(l->opportunity_count);
        H(l->first_adjustment);
        H(l->adjustment_count);
        H(l->justified_advance);
        H(l->requested_residual);
        H(l->total_stretch);
        H(l->total_shrink);
        H(l->applied_expansion);
        H(l->final_advance);
        H(l->residual);
        H(l->expanded);
        H(l->underfull);
        H(l->overfull);
    }
    for (size_t i = 0; i < v->opportunity_count; ++i)
    {
        const litryn_font_expansion_opportunity *o = &v->opportunities[i];
        H(o->line);
        H(o->measurement_fragment);
        H(o->first_cluster);
        H(o->cluster_count);
        H(o->key.family.offset);
        H(o->key.family.length);
        H(o->key.language.offset);
        H(o->key.language.length);
        H(o->key.size.absolute.numerator);
        H(o->key.size.absolute.denominator);
        H(o->key.size.absolute.negative);
        H(o->key.size.em.numerator);
        H(o->key.size.em.denominator);
        H(o->key.size.em.negative);
        H(o->key.weight);
        H(o->key.style);
        H(o->face.value);
        for (size_t k = 0; k < 4; ++k)
            H(o->script.tag[k]);
        H(o->shaping_direction);
        H(o->units_per_em);
        H(o->origin_mask);
        H(o->design_advance);
        H(o->base_advance);
        H(o->adjustable);
        H(o->stretch_ppm);
        H(o->shrink_ppm);
        H(o->stretch);
        H(o->shrink);
    }
    for (size_t i = 0; i < v->adjustment_count; ++i)
    {
        const litryn_font_expansion_adjustment *a = &v->adjustments[i];
        H(a->line);
        H(a->opportunity);
        H(a->measurement_fragment);
        H(a->first_cluster);
        H(a->cluster_count);
        H(a->base_advance);
        H(a->advance_delta);
        H(a->scale_numerator);
        H(a->scale_denominator);
    }
    H(w->lines);
    H(w->eligible_lines);
    H(w->fragments);
    H(w->opportunities);
    H(w->policy_calls);
    H(w->adjustable_opportunities);
    H(w->stretch_lines);
    H(w->shrink_lines);
    H(w->adjustments);
    H(w->expanded_clusters);
    H(w->glyphs_inspected);
    H(w->mappings_inspected);
    H(w->suppressed_clusters_excluded);
    H(w->peak_opportunities);
    return h;
}

#undef H

static uint64_t bytes(uint64_t h, const void *p, size_t n)
{
    const unsigned char *b = p;
    for (size_t i = 0; i < n; ++i)
        h = hash(h, b[i]);
    return h;
}

static uint64_t snapshot(const litryn_line_compose_view *c, const litryn_justification_view *j)
{
    uint64_t h = 0;
#define SNAP(v, p, n) h = bytes(h, (v)->p, (v)->n * sizeof(*(v)->p))
    SNAP(c, display_utf8, display_length);
    SNAP(c, line_array, line_count);
    SNAP(c, runs, run_count);
    for (size_t i = 0; i < c->glyph_count; ++i)
    {
        const litryn_typesetting_glyph g = litryn_line_compose_glyph_at(c, i);
        h = bytes(h, &g, sizeof g);
    }
    for (size_t i = 0; i < c->cluster_count; ++i)
    {
        const litryn_line_compose_cluster k = litryn_line_compose_cluster_at(c, i);
        h = bytes(h, &k, sizeof k);
    }
    SNAP(c, mappings, mapping_count);
    SNAP(c, bidi_array, bidi_run_count);
    SNAP(c, visual_clusters, visual_cluster_count);
    SNAP(j, lines, line_count);
    SNAP(j, opportunities, opportunity_count);
    SNAP(j, adjustments, adjustment_count);
#undef SNAP
    return h;
}

typedef struct limits
{
    litryn_u32 stretch, shrink;
    size_t calls;
    unsigned invalid;
    bool fail, decline_generated, unequal;
} limits;

static litryn_result expand_policy(void *user, const litryn_font_expansion_policy_request *q,
                                   litryn_font_expansion_limit *out)
{
    limits *p = user;
    ++p->calls;
    if (p->fail)
        return LITRYN_ERROR_OUT_OF_MEMORY;
    if (p->decline_generated && (q->origin_mask & ~LITRYN_FONT_EXPANSION_ORIGINAL))
    {
        *out = (litryn_font_expansion_limit){0};
        return LITRYN_OK;
    }
    *out = (litryn_font_expansion_limit){
        .adjustable = true, .stretch_ppm = p->stretch, .shrink_ppm = p->shrink};
    if (p->unequal)
    {
        const litryn_u32 v[] = {100000, 200000, 500000};
        out->stretch_ppm = out->shrink_ppm = v[(p->calls - 1) % 3];
    }
    if (p->invalid == 1)
        out->adjustable = false;
    if (p->invalid == 2)
        out->shrink_ppm = 1000000;
    return LITRYN_OK;
}

static litryn_result spaces(void *user, const litryn_spacing_policy_request *q,
                            litryn_spacing_capacity *out)
{
    (void)q;
    int64_t v = *(int64_t *)user;
    *out = (litryn_spacing_capacity){.adjustable = true, .stretch = v, .shrink = v};
    return LITRYN_OK;
}

static bool justify(const litryn_line_compose_result *c, int64_t cap,
                    litryn_justification_report *j, litryn_justification_view *v)
{
    litryn_justification_request q = {
        .composition = c, .policy = cap ? spaces : NULL, .policy_user = &cap};
    CHECK(litryn_justification_build(litryn_allocator_system(), &q, j) == LITRYN_OK && j->result);
    CHECK(litryn_justification_get(j->result, v) == LITRYN_OK);
    return true;
}

static bool expand(litryn_allocator a, const litryn_justification_result *j, limits *p,
                   litryn_font_expansion_report *r, litryn_font_expansion_view *v)
{
    litryn_font_expansion_request q = {
        .justification = j, .policy = p ? expand_policy : NULL, .policy_user = p};
    CHECK(litryn_font_expansion_build(a, &q, r) == LITRYN_OK && r->result);
    CHECK(litryn_font_expansion_get(r->result, v) == LITRYN_OK);
    suite = hash(suite, fingerprint(v, &r->work));
    return true;
}

static bool planned(setup *s, backend *b, size_t boundary, int64_t measure,
                    litryn_line_compose_report *c, litryn_line_compose_view *v)
{
    size_t index = SIZE_MAX;
    for (size_t i = 0; i < s->bv.opportunity_count; ++i)
        if (litryn_linebreak_opportunity_at(&s->bv, &(litryn_linebreak_paragraph){0}, i)
                .logical_boundary == boundary)
            index = i;
    CHECK(index != SIZE_MAX);
    litryn_line_plan_line lines[2] = {{.visible_end = boundary,
                                       .consumed_boundary = boundary,
                                       .end = LITRYN_LINEFLOW_SOFT_WRAP,
                                       .source_index = index},
                                      {.logical_start = boundary,
                                       .visible_end = s->text.utf8_length,
                                       .consumed_boundary = s->text.utf8_length,
                                       .end = LITRYN_LINEFLOW_PARAGRAPH_END,
                                       .source_index = s->bv.opportunity_count - 1}};
    litryn_line_plan plan = {.linebreak = s->breaks.result, .lines = lines, .line_count = 2};
    litryn_line_compose_request q = request(s, b, measure);
    CHECK(litryn_line_compose_build_plan(litryn_allocator_system(), &q, &plan, c) == LITRYN_OK &&
          c->result);
    CHECK(litryn_line_compose_get(c->result, v) == LITRYN_OK);
    return true;
}

/* Take the same earlier slice at two different positions around fresh
 * paragraphs. Prefix sums and shifted cluster, fragment and opportunity
 * numbers must survive both a failed build and release of the first build. */
static bool moved_ranges(void)
{
    setup s = {0};
    backend b = {0};
    static const char text[] =
        "some words here\n\nsome words here\n\nsome words here\n\nsome words here\n\n"
        "some words here\n\nsome words here\n\nsome words here\n\nsome words here";
    CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_LTR));
    litryn_line_compose_report c;
    litryn_line_compose_view cv;
    CHECK(compose(&s, &b, 65, &c, &cv) && cv.paragraph_count == 8);
    litryn_justification_request q = {.composition = c.result, .keep = true};
    litryn_justification_report j, current;
    CHECK(litryn_justification_build(litryn_allocator_system(), &q, &j) == LITRYN_OK && j.result);
    limits p = {.stretch = 500000, .shrink = 500000};
    litryn_font_expansion_request e = {
        .justification = j.result, .keep = true, .policy = expand_policy, .policy_user = &p};
    litryn_font_expansion_report first, cold;
    CHECK(litryn_font_expansion_build(litryn_allocator_system(), &e, &first) == LITRYN_OK &&
          first.result);
    /* Eight lines kept take no block made for a chapter's. */
    test_allocator_state small = {0};
    CHECK(litryn_font_expansion_build(test_allocator_make(&small), &e, &cold) == LITRYN_OK &&
          cold.result && small.live_bytes < 20000);
    litryn_font_expansion_destroy(cold.result);
    const litryn_line_compose_take takes[] = {{.paragraph = 0, .earlier = 2, .count = 3},
                                              {.paragraph = 4, .earlier = 2, .count = 3}};
    const litryn_justification_reuse reuse = {
        .previous = j.result, .takes = takes, .take_count = 2};
    q.reuse = &reuse;
    CHECK(litryn_justification_build(litryn_allocator_system(), &q, &current) == LITRYN_OK &&
          current.result);
    CHECK(litryn_justification_equal(j.result, current.result));
    e.justification = current.result;
    e.keep = false;
    CHECK(litryn_font_expansion_build(litryn_allocator_system(), &e, &cold) == LITRYN_OK &&
          cold.result);
    const size_t scaled = litryn_font_expansion_expanded_fragments(cold.result);
    CHECK(scaled);
    const litryn_font_expansion_reuse held = {
        .previous = first.result, .takes = takes, .take_count = 2};
    e.reuse = &held;
    for (size_t fail = 1;; ++fail)
    {
        test_allocator_state a = {.fail_on_attempt = fail};
        litryn_font_expansion_report r = {.result = first.result};
        const litryn_result status = litryn_font_expansion_build(test_allocator_make(&a), &e, &r);
        if (status != LITRYN_OK)
        {
            CHECK(status == LITRYN_ERROR_OUT_OF_MEMORY && r.result == first.result &&
                  !a.live_count && !a.metadata_error &&
                  litryn_font_expansion_equal(first.result, cold.result));
            continue;
        }
        CHECK(r.result && r.work.shared_ranges == 2 && r.work.shared_lines >= 6 &&
              r.work.shared_lines == litryn_font_expansion_kept_lines(r.result));
        litryn_font_expansion_destroy(first.result);
        litryn_justification_destroy(j.result);
        CHECK(litryn_font_expansion_equal(r.result, cold.result) &&
              litryn_font_expansion_expanded_fragments(r.result) == scaled);
        litryn_font_expansion_view v, reference;
        CHECK(litryn_font_expansion_get(r.result, &v) == LITRYN_OK &&
              litryn_font_expansion_get(cold.result, &reference) == LITRYN_OK);
        litryn_font_expansion_reader reader = {.view = &v};
        for (size_t i = v.line_count; i--;)
        {
            const litryn_font_expansion_line line = litryn_font_expansion_line_at(&reader, i);
            CHECK(line.input_line == i && line.final_advance == reference.lines[i].final_advance);
            for (size_t k = 0; k < line.adjustment_count; ++k)
            {
                const size_t n = line.first_adjustment + k;
                const litryn_font_expansion_adjustment x =
                    litryn_font_expansion_adjustment_at(&reader, n);
                CHECK(x.line == i && x.first_cluster == reference.adjustments[n].first_cluster &&
                      x.opportunity == reference.adjustments[n].opportunity);
            }
        }
        litryn_font_expansion_destroy(r.result);
        CHECK(!a.live_count && !a.metadata_error);
        break;
    }
    litryn_font_expansion_destroy(cold.result);
    litryn_justification_destroy(current.result);
    litryn_line_compose_destroy(c.result);
    cleanup(&s);
    return true;
}

static bool basic(void)
{
    setup s = {0};
    backend b = {0};
    CHECK(prepare(&s, "a b c longlonglong", 0, &b, LITRYN_TYPESETTING_LTR));
    /* Passes 7 and 8 are one-sided ranges, as glyph-scaling (min: 98%, max: 100%) and
     * (min: 100%, max: 102%) write them: the closed side takes nothing. */
    const int64_t measures[] = {65, 43, 65, 43, 50, 65, 65, 65, 43};
    for (unsigned pass = 0; pass < 9; ++pass)
    {
        litryn_line_compose_report c;
        litryn_line_compose_view cv;
        CHECK(planned(&s, &b, 6, measures[pass], &c, &cv));
        litryn_justification_report j;
        litryn_justification_view jv;
        CHECK(justify(c.result, pass == 4 ? 0 : 2, &j, &jv));
        uint64_t before = snapshot(&cv, &jv);
        size_t shapes = b.shapes;
        size_t fonts = b.fonts;
        limits p = {.stretch = pass == 2   ? 100000
                               : pass == 7 ? 0
                                           : 500000,
                    .shrink = pass == 3   ? 20000
                              : pass == 8 ? 0
                                          : 500000};
        litryn_font_expansion_report r;
        litryn_font_expansion_view v;
        CHECK(expand(litryn_allocator_system(), j.result, pass == 5 ? NULL : &p, &r, &v));
        CHECK(snapshot(&cv, &jv) == before && shapes == b.shapes && fonts == b.fonts);
        /* The adjustments that scale, counted with the records. */
        size_t scaled = 0;
        for (size_t i = 0; i < v.adjustment_count; ++i)
            scaled += v.adjustments[i].advance_delta != 0;
        CHECK(litryn_font_expansion_expanded_fragments(r.result) == scaled &&
              (scaled != 0) == (pass <= 3 || pass == 6));
        if (pass == 5)
            /* Without a policy no slice can scale: none is measured or listed. */
            CHECK(!v.opportunity_count && r.work.eligible_lines && !r.work.fragments &&
                  !r.work.glyphs_inspected && !r.work.mappings_inspected);
        else
            CHECK(v.lines[0].opportunity_count == 1 && v.opportunities[0].base_advance == 50 &&
                  v.opportunities[0].cluster_count == 5 &&
                  r.work.suppressed_clusters_excluded == 1);
        CHECK(v.lines[1].opportunity_count == 0 &&
              v.lines[1].final_advance == jv.lines[1].final_advance);
        if (pass == 0 || pass == 6)
        {
            CHECK(jv.lines[0].final_advance == 54 && v.lines[0].applied_expansion == 11 &&
                  v.lines[0].final_advance == 65);
            CHECK(v.adjustments[0].scale_numerator == 61 &&
                  v.adjustments[0].scale_denominator == 50);
        }
        if (pass == 1)
            CHECK(v.lines[0].applied_expansion == -3 && v.lines[0].final_advance == 43 &&
                  v.adjustments[0].scale_numerator == 47 &&
                  v.adjustments[0].scale_denominator == 50);
        if (pass == 2)
            CHECK(v.lines[0].applied_expansion == 5 && v.lines[0].residual == 6 &&
                  v.lines[0].underfull);
        if (pass == 3)
            CHECK(v.lines[0].applied_expansion == -1 && v.lines[0].residual == -2 &&
                  v.lines[0].overfull);
        if (pass == 4 || pass == 5)
            CHECK(!v.adjustment_count && v.lines[0].final_advance == jv.lines[0].final_advance);
        if (pass == 7)
            CHECK(!v.adjustment_count && v.lines[0].applied_expansion == 0 &&
                  v.lines[0].residual == 11 && v.lines[0].underfull);
        if (pass == 8)
            CHECK(!v.adjustment_count && v.lines[0].applied_expansion == 0 &&
                  v.lines[0].residual == -3 && v.lines[0].overfull);
        litryn_font_expansion_destroy(r.result);
        litryn_justification_destroy(j.result);
        litryn_line_compose_destroy(c.result);
    }
    cleanup(&s);
    return true;
}

static bool fragments(void)
{
    const char *text[] = {"a b c longlonglong",
                          "א ב ג דדדדדדד",
                          "a אב גד b longlonglong",
                          "ab cd",
                          "ab\\space()cd",
                          "a\\newline()b",
                          "a\342\200\250b",
                          "",
                          "a"};
    for (size_t i = 0; i < sizeof(text) / sizeof(*text); ++i)
        for (unsigned mode = 0; mode < 5; ++mode)
        {
            setup s = {0};
            backend b = {.upem = i == 3 ? 4 : 1,
                         .negative = mode == 1,
                         .nonmonotonic = mode == 2,
                         .multiple = mode == 3,
                         .zero = mode == 4};
            CHECK(prepare(&s, text[i], 0, &b,
                          i == 3 ? LITRYN_TYPESETTING_RTL : LITRYN_TYPESETTING_AUTO));
            litryn_line_compose_report c;
            litryn_line_compose_view cv;
            CHECK(compose(&s, &b, i == 3 ? 8 : 65, &c, &cv));
            litryn_justification_report j;
            litryn_justification_view jv;
            CHECK(justify(c.result, 0, &j, &jv));
            limits p = {.stretch = 500000, .shrink = 500000};
            litryn_font_expansion_report r;
            litryn_font_expansion_view v;
            CHECK(expand(litryn_allocator_system(), j.result, &p, &r, &v));
            if (i == 3 && mode == 0)
            {
                CHECK(litryn_line_compose_line_at(&cv, 0).run_count == 2 &&
                      cv.runs[0].measurement_fragment == cv.runs[1].measurement_fragment);
                CHECK(v.lines[0].opportunity_count == 1 && v.opportunities[0].base_advance == 5);
                CHECK(v.opportunities[0].cluster_count == 2 && v.lines[0].final_advance == 7 &&
                      v.lines[0].residual == 1);
                CHECK(v.adjustments[0].scale_numerator == 7 &&
                      v.adjustments[0].scale_denominator == 5);
            }
            if (mode == 4)
                CHECK(!v.adjustment_count);
            for (size_t li = 0; li < v.line_count; ++li)
            {
                if (litryn_line_compose_line_at(&cv, li).end != LITRYN_LINEFLOW_SOFT_WRAP)
                    CHECK(!v.lines[li].opportunity_count && !v.lines[li].expanded);
                for (size_t oi = v.lines[li].first_opportunity;
                     oi < v.lines[li].first_opportunity + v.lines[li].opportunity_count; ++oi)
                {
                    const litryn_font_expansion_opportunity *o = &v.opportunities[oi];
                    if (oi > v.lines[li].first_opportunity)
                        CHECK(o->measurement_fragment >
                              v.opportunities[oi - 1].measurement_fragment);
                    for (size_t si = 0; si < jv.opportunity_count; ++si)
                        if (jv.opportunities[si].line_end_suppressed)
                            CHECK(jv.opportunities[si].cluster < o->first_cluster ||
                                  jv.opportunities[si].cluster >=
                                      o->first_cluster + o->cluster_count);
                }
            }
            litryn_font_expansion_destroy(r.result);
            litryn_justification_destroy(j.result);
            litryn_line_compose_destroy(c.result);
            cleanup(&s);
        }
    return true;
}

static bool unequal(void)
{
    setup s = {0};
    backend b = {0};
    CHECK(prepare(&s, "a\\strong{b}c longlonglong", 0, &b, LITRYN_TYPESETTING_LTR));
    for (unsigned shrink = 0; shrink < 2; ++shrink)
    {
        litryn_line_compose_report c;
        litryn_line_compose_view cv;
        CHECK(planned(&s, &b, 4, shrink ? 27 : 33, &c, &cv));
        litryn_justification_report j;
        litryn_justification_view jv;
        CHECK(justify(c.result, 0, &j, &jv));
        limits p = {.unequal = true};
        litryn_font_expansion_report r;
        litryn_font_expansion_view v;
        CHECK(expand(litryn_allocator_system(), j.result, &p, &r, &v));
        CHECK(v.opportunity_count == 3 && v.lines[0].total_stretch == 8 &&
              v.lines[0].total_shrink == 8);
        CHECK(v.opportunities[0].stretch == 1 && v.opportunities[1].stretch == 2 &&
              v.opportunities[2].stretch == 5);
        CHECK(v.adjustment_count == 2 && v.adjustments[0].opportunity == 1 &&
              v.adjustments[1].opportunity == 2);
        CHECK(v.adjustments[0].advance_delta == (shrink ? -1 : 1) &&
              v.adjustments[1].advance_delta == (shrink ? -2 : 2));
        CHECK(v.adjustments[1].scale_numerator == (shrink ? 4 : 6) &&
              v.adjustments[1].scale_denominator == 5);
        CHECK(v.lines[0].residual == 0);
        litryn_font_expansion_destroy(r.result);
        litryn_justification_destroy(j.result);
        litryn_line_compose_destroy(c.result);
    }
    cleanup(&s);
    return true;
}

static bool origins(void)
{
    for (unsigned mode = 0; mode < 4; ++mode)
    {
        setup s = {0};
        backend b = {.concat = true,
                     .patch_advance = 2,
                     .insertion = mode < 2,
                     .policy_kind = mode >= 2 ? 4 : 0};
        CHECK(prepare(&s, "a­b c d eeeeeeee", 0, &b, LITRYN_TYPESETTING_LTR));
        litryn_line_compose_report c;
        litryn_line_compose_view cv;
        CHECK(compose(&s, &b, 15, &c, &cv));
        litryn_justification_report j;
        litryn_justification_view jv;
        CHECK(justify(c.result, 0, &j, &jv));
        limits p = {.stretch = 500000, .shrink = 500000, .decline_generated = (mode % 2) != 0};
        litryn_font_expansion_report r;
        litryn_font_expansion_view v;
        CHECK(expand(litryn_allocator_system(), j.result, &p, &r, &v));
        bool found = false, mixed = false;
        for (size_t i = 0; i < v.opportunity_count; ++i)
        {
            const litryn_font_expansion_opportunity *o = &v.opportunities[i];
            litryn_u32 bit =
                mode < 2 ? LITRYN_FONT_EXPANSION_INSERTION : LITRYN_FONT_EXPANSION_REPLACEMENT;
            if (o->origin_mask & bit)
            {
                found = true;
                mixed |= (o->origin_mask & LITRYN_FONT_EXPANSION_ORIGINAL) != 0;
                CHECK(o->adjustable == !p.decline_generated);
            }
        }
        CHECK(found);
        if (mode < 2)
            CHECK(mixed);
        litryn_font_expansion_destroy(r.result);
        litryn_justification_destroy(j.result);
        litryn_line_compose_destroy(c.result);
        cleanup(&s);
    }
    return true;
}

static litryn_result variable_shape(void *user, const litryn_typesetting_shape_request *q,
                                    litryn_typesetting_emit_fn emit, void *sink, bool *accepted)
{
    backend *b = user;
    b->upem = q->face.value == 2 ? 4 : 1;
    return shape(user, q, emit, sink, accepted);
}

static bool varied(void)
{
    setup s = {0};
    backend b = {.alternate_faces = true};
    CHECK(create(
        &s.f, "a b \\format(font-family: \"Other\", font-size: 2em){c d} e longlonglonglong", 0));
    CHECK(resolve(&s.f, &s.typography));
    CHECK(itemize(&s.f, s.typography, &s.input, &s.text));
    litryn_typesetting_request q = {.itemization = s.input.result,
                                    .resolve_font = font,
                                    .font_user = &b,
                                    .shape = variable_shape,
                                    .shape_user = &b,
                                    .direction = LITRYN_TYPESETTING_LTR};
    CHECK(litryn_typesetting_shape(litryn_allocator_system(), &q, &s.shaped) == LITRYN_OK &&
          s.shaped.result);
    CHECK(litryn_typesetting_get(s.shaped.result, &s.tv) == LITRYN_OK);
    CHECK(litryn_linebreak_analyze(litryn_allocator_system(), s.shaped.result, NULL, &s.breaks) ==
          LITRYN_OK);
    CHECK(litryn_linebreak_get(s.breaks.result, &s.bv) == LITRYN_OK);
    litryn_line_compose_report c;
    litryn_line_compose_view cv;
    CHECK(compose(&s, &b, 100, &c, &cv));
    litryn_justification_report j;
    litryn_justification_view jv;
    CHECK(justify(c.result, 0, &j, &jv));
    limits p = {.stretch = 200000, .shrink = 5000};
    litryn_font_expansion_report r;
    litryn_font_expansion_view v;
    CHECK(expand(litryn_allocator_system(), j.result, &p, &r, &v));
    bool large = false, small = false;
    for (size_t i = 0; i < v.opportunity_count; ++i)
    {
        const litryn_font_expansion_opportunity *o = &v.opportunities[i];
        litryn_layout_unit size;
        CHECK(litryn_layout_from_length(o->key.size, &size) == LITRYN_OK);
        if (o->face.value == 2)
        {
            CHECK(o->units_per_em == 4 && size == 2);
            large = true;
        }
        else
        {
            CHECK(o->units_per_em == 1 && size == 1);
            small = true;
        }
    }
    CHECK(large && small);
    litryn_font_expansion_destroy(r.result);
    litryn_justification_destroy(j.result);
    litryn_line_compose_destroy(c.result);
    cleanup(&s);
    /* Explicit zero-glyph fragment and a zero-advance multi-cluster fragment. */
    for (unsigned empty = 0; empty < 2; ++empty)
    {
        s = (setup){0};
        b = (backend){.empty = empty != 0, .zero = !empty};
        CHECK(prepare(&s, "\\strong{ab }cd", 0, &b, LITRYN_TYPESETTING_LTR));
        CHECK(planned(&s, &b, 3, 10, &c, &cv));
        CHECK(justify(c.result, 0, &j, &jv));
        p = (limits){.stretch = UINT32_MAX, .shrink = 999999};
        CHECK(expand(litryn_allocator_system(), j.result, &p, &r, &v));
        CHECK(v.opportunity_count == 1 && !v.opportunities[0].base_advance && !v.adjustment_count &&
              p.calls == 1);
        if (empty)
            CHECK(!r.work.glyphs_inspected);
        litryn_font_expansion_destroy(r.result);
        litryn_justification_destroy(j.result);
        litryn_line_compose_destroy(c.result);
        cleanup(&s);
    }
    return true;
}

static bool failures(void)
{
    setup s = {0};
    backend b = {0};
    CHECK(prepare(&s, "a\\strong{b}c longlonglong", 0, &b, LITRYN_TYPESETTING_LTR));
    litryn_line_compose_report c;
    litryn_line_compose_view cv;
    CHECK(planned(&s, &b, 4, 33, &c, &cv));
    litryn_justification_report j;
    litryn_justification_view jv;
    CHECK(justify(c.result, 0, &j, &jv));
    uint64_t before = snapshot(&cv, &jv);
    litryn_source_destroy(s.f.source);
    s.f.source = NULL;
    litryn_token_stream_destroy(s.f.tokens);
    s.f.tokens = NULL;
    litryn_syntax_tree_destroy(s.f.syntax);
    s.f.syntax = NULL;
    limits p = {.unequal = true};
    test_allocator_state a = {0};
    litryn_font_expansion_report r;
    litryn_font_expansion_view v;
    CHECK(expand(test_allocator_make(&a), j.result, &p, &r, &v));
    size_t allocations = a.attempts;
    uint64_t expected = fingerprint(&v, &r.work);
    litryn_font_expansion_destroy(r.result);
    CHECK(!a.live_count);
    for (size_t fail = 1; fail <= allocations; ++fail)
    {
        a = (test_allocator_state){.fail_on_attempt = fail};
        p.calls = 0;
        litryn_font_expansion_request q = {
            .justification = j.result, .policy = expand_policy, .policy_user = &p};
        memset(&r, 0xa5, sizeof(r));
        litryn_font_expansion_report sentinel = r;
        CHECK(litryn_font_expansion_build(test_allocator_make(&a), &q, &r) ==
              LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(!memcmp(&r, &sentinel, sizeof(r)) && !a.live_count && !a.metadata_error);
        a.fail_on_attempt = 0;
        p.calls = 0;
        CHECK(expand(test_allocator_make(&a), j.result, &p, &r, &v));
        CHECK(fingerprint(&v, &r.work) == expected);
        litryn_font_expansion_destroy(r.result);
        CHECK(!a.live_count);
    }
    for (unsigned mode = 0; mode < 3; ++mode)
    {
        a = (test_allocator_state){0};
        p = (limits){.stretch = 500000, .invalid = mode, .fail = mode == 0};
        litryn_font_expansion_request q = {
            .justification = j.result, .policy = expand_policy, .policy_user = &p};
        memset(&r, 0xa5, sizeof(r));
        litryn_font_expansion_report sentinel = r;
        litryn_result status = litryn_font_expansion_build(test_allocator_make(&a), &q, &r);
        if (!mode)
            CHECK(status == LITRYN_ERROR_OUT_OF_MEMORY && !memcmp(&r, &sentinel, sizeof(r)));
        else
            CHECK(status == LITRYN_OK && r.outcome == LITRYN_FONT_EXPANSION_INVALID_POLICY &&
                  !r.result && r.line == 0 && r.opportunity == 0);
        CHECK(!a.live_count && !a.metadata_error);
    }
    CHECK(snapshot(&cv, &jv) == before);
    printf("font expansion allocation sweep=%zu detached source/CST; immutable lower arrays\n",
           allocations);
    litryn_justification_destroy(j.result);
    litryn_line_compose_destroy(c.result);
    cleanup(&s);
    return true;
}

static bool locality(void)
{
    const size_t unrelated[] = {0, 100, 1000};
    uint64_t expected = 0;
    size_t attempts = 0;
    for (size_t n = 0; n < 3; ++n)
    {
        char text[16000];
        size_t used = 0;
        for (size_t i = 0; i < unrelated[n]; ++i)
        {
            memcpy(text + used, "other\n\n", 7);
            used += 7;
        }
        const char *target = "a\\strong{b}c longlonglong";
        memcpy(text + used, target, strlen(target));
        used += strlen(target);
        for (size_t i = 0; i < unrelated[n]; ++i)
        {
            memcpy(text + used, "\n\nother", 7);
            used += 7;
        }
        text[used] = 0;
        setup s = {0};
        CHECK(create(&s.f, text, 0));
        litryn_typography_request tq = request_for(&s.f);
        litryn_typography_edge path = {.index = unrelated[n]};
        tq.path = &path;
        tq.path_length = 1;
        litryn_typography_resolution tr;
        CHECK(litryn_typography_resolve(litryn_allocator_system(), &tq, &tr) == LITRYN_OK &&
              tr.result);
        s.typography = tr.result;
        backend b = {0};
        CHECK(finish(&s, &b, LITRYN_TYPESETTING_LTR));
        litryn_line_compose_report c;
        litryn_line_compose_view cv;
        CHECK(planned(&s, &b, 4, 33, &c, &cv));
        litryn_justification_report j;
        litryn_justification_view jv;
        CHECK(justify(c.result, 0, &j, &jv));
        test_allocator_state a = {0};
        limits p = {.unequal = true};
        litryn_font_expansion_report r;
        litryn_font_expansion_view v;
        CHECK(expand(test_allocator_make(&a), j.result, &p, &r, &v));
        uint64_t h = fingerprint(&v, &r.work);
        if (!n)
        {
            expected = h;
            attempts = a.attempts;
        }
        CHECK(h == expected && a.attempts == attempts && p.calls == 3);
        printf("font expansion locality=%zu allocations=%zu policy=%zu fingerprint=%016llx\n",
               unrelated[n], a.attempts, p.calls, (unsigned long long)h);
        litryn_font_expansion_destroy(r.result);
        CHECK(!a.live_count);
        litryn_justification_destroy(j.result);
        litryn_line_compose_destroy(c.result);
        cleanup(&s);
    }
    for (size_t count = 32; count <= 2048; count *= 8)
    {
        char text[40000];
        size_t used = 0;
        for (size_t i = 0; i < count; ++i)
        {
            const char *part = i % 2 ? "a" : "\\strong{a}";
            memcpy(text + used, part, strlen(part));
            used += strlen(part);
        }
        strcpy(text + used, " longlonglonglong");
        setup s = {0};
        backend b = {0};
        CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_LTR));
        litryn_line_compose_report c;
        litryn_line_compose_view cv;
        CHECK(planned(&s, &b, count + 1, (int64_t)count * 10 + 3, &c, &cv));
        litryn_justification_report j;
        litryn_justification_view jv;
        CHECK(justify(c.result, 0, &j, &jv));
        limits p = {.stretch = 500000, .shrink = 500000};
        test_allocator_state a = {0};
        litryn_font_expansion_report r;
        litryn_font_expansion_view v;
        CHECK(expand(test_allocator_make(&a), j.result, &p, &r, &v));
        CHECK(v.opportunity_count == count && r.work.glyphs_inspected == count &&
              r.work.mappings_inspected == count);
        CHECK(r.work.suppressed_clusters_excluded == 1 && p.calls == count &&
              v.lines[0].residual == 0);
        CHECK(a.attempts < 100);
        printf("font expansion long fragments=%zu glyphs=%zu mappings=%zu allocations=%zu "
               "adjustments=%zu\n",
               count, r.work.glyphs_inspected, r.work.mappings_inspected, a.attempts,
               v.adjustment_count);
        litryn_font_expansion_destroy(r.result);
        CHECK(!a.live_count);
        litryn_justification_destroy(j.result);
        litryn_line_compose_destroy(c.result);
        cleanup(&s);
    }
    return true;
}

static bool retained_bidi_fragment(void)
{
    setup s = {0};
    backend b = {.upem = 4};
    CHECK(prepare(&s, "ab\\space()cd", 0, &b, LITRYN_TYPESETTING_RTL));
    litryn_line_compose_report c;
    litryn_line_compose_view cv;
    CHECK(planned(&s, &b, 3, 9, &c, &cv));
    CHECK(litryn_line_compose_line_at(&cv, 0).run_count == 2 &&
          cv.runs[0].measurement_fragment == cv.runs[1].measurement_fragment);
    CHECK(cv.runs[0].level != cv.runs[1].level);
    CHECK(cv.runs[0].direction != cv.runs[1].direction);
    CHECK(cv.runs[0].shaping_direction == cv.runs[1].shaping_direction);
    litryn_justification_report j;
    litryn_justification_view jv;
    CHECK(justify(c.result, 0, &j, &jv));
    limits p = {.stretch = 500000, .shrink = 500000};
    litryn_font_expansion_report r;
    litryn_font_expansion_view v;
    CHECK(expand(litryn_allocator_system(), j.result, &p, &r, &v));
    CHECK(v.opportunity_count == 1 && v.adjustment_count == 1 &&
          !r.work.suppressed_clusters_excluded);
    CHECK(v.opportunities[0].cluster_count == 3 && v.opportunities[0].base_advance == 8);
    CHECK(v.opportunities[0].shaping_direction == cv.runs[0].shaping_direction);
    CHECK(v.adjustments[0].cluster_count == 3 && v.adjustments[0].scale_numerator == 9 &&
          v.adjustments[0].scale_denominator == 8);
    CHECK(v.lines[0].residual == 0);
    litryn_font_expansion_destroy(r.result);
    litryn_justification_destroy(j.result);
    litryn_line_compose_destroy(c.result);
    cleanup(&s);
    return true;
}

static bool spacing_independence(void)
{
    for (unsigned explicit_space = 0; explicit_space < 2; ++explicit_space)
    {
        setup s = {0};
        backend b = {0};
        CHECK(
            prepare(&s, explicit_space ? "ab\\space()cd" : "ab cd", 0, &b, LITRYN_TYPESETTING_LTR));
        litryn_line_compose_report c;
        litryn_line_compose_view cv;
        CHECK(planned(&s, &b, 3, 35, &c, &cv));
        litryn_justification_report j;
        litryn_justification_view jv;
        CHECK(justify(c.result, 100, &j, &jv));
        limits p = {.stretch = 500000, .shrink = 500000};
        litryn_font_expansion_report r;
        litryn_font_expansion_view v;
        CHECK(expand(litryn_allocator_system(), j.result, &p, &r, &v));
        CHECK(v.opportunities[0].base_advance == (explicit_space ? 30 : 20));
        CHECK(v.opportunities[0].cluster_count == (explicit_space ? 3U : 2U));
        if (explicit_space)
            CHECK(jv.lines[0].applied_adjustment == 5 && !v.adjustment_count &&
                  v.lines[0].final_advance == 35);
        else
            CHECK(r.work.suppressed_clusters_excluded == 1 && v.lines[0].applied_expansion == 10 &&
                  v.lines[0].residual == 5);
        litryn_font_expansion_destroy(r.result);
        litryn_justification_destroy(j.result);
        litryn_line_compose_destroy(c.result);
        cleanup(&s);
    }
    return true;
}

static bool limits_and_rounding(void)
{
    for (unsigned mode = 0; mode < 4; ++mode)
    {
        setup s = {0};
        backend b = {0};
        CHECK(prepare(&s, "a b c longlonglong", 0, &b, LITRYN_TYPESETTING_LTR));
        litryn_line_compose_report c;
        litryn_line_compose_view cv;
        CHECK(planned(&s, &b, 6, mode == 3 ? 1 : 65, &c, &cv));
        litryn_justification_report j;
        litryn_justification_view jv;
        CHECK(justify(c.result, 0, &j, &jv));
        limits p = {.stretch = mode == 0   ? 19999
                               : mode == 1 ? 20000
                                           : UINT32_MAX,
                    .shrink = 999999};
        litryn_font_expansion_report r;
        litryn_font_expansion_view v;
        CHECK(expand(litryn_allocator_system(), j.result, &p, &r, &v));
        if (mode == 0)
            CHECK(!v.adjustment_count && !v.opportunities[0].stretch);
        if (mode == 1)
            CHECK(v.adjustment_count == 1 && v.adjustments[0].scale_numerator == 51 &&
                  v.adjustments[0].scale_denominator == 50);
        if (mode == 2)
            CHECK(v.lines[0].residual == 0 && v.adjustments[0].advance_delta == 15);
        if (mode == 3)
            CHECK(v.lines[0].final_advance == 1 && v.adjustments[0].scale_numerator == 1 &&
                  v.adjustments[0].scale_denominator == 50);
        litryn_font_expansion_destroy(r.result);
        litryn_justification_destroy(j.result);
        litryn_line_compose_destroy(c.result);
        cleanup(&s);
    }
    /* Product quotient overflow, then separately checked sum-of-capacities overflow. */
    for (unsigned mode = 0; mode < 2; ++mode)
    {
        setup s = {0};
        backend b = {0};
        CHECK(create(&s.f, mode ? "a\\strong{b}c long" : "abc long", 0));
        litryn_typography_request tq = request_for(&s.f);
        tq.baseline.font_size.absolute.numerator = 32768;
        tq.baseline.font_size.absolute.denominator = 1;
        litryn_typography_resolution tr;
        CHECK(litryn_typography_resolve(litryn_allocator_system(), &tq, &tr) == LITRYN_OK &&
              tr.result);
        s.typography = tr.result;
        CHECK(finish(&s, &b, LITRYN_TYPESETTING_LTR));
        litryn_line_compose_report c;
        litryn_line_compose_view cv;
        CHECK(planned(&s, &b, 4, INT64_C(7000000000000000), &c, &cv));
        litryn_justification_report j;
        litryn_justification_view jv;
        CHECK(justify(c.result, 0, &j, &jv));
        limits p = {.stretch = UINT32_MAX};
        test_allocator_state a = {0};
        litryn_font_expansion_report r;
        litryn_font_expansion_request q = {
            .justification = j.result, .policy = expand_policy, .policy_user = &p};
        memset(&r, 0xa5, sizeof(r));
        litryn_font_expansion_report sentinel = r;
        CHECK(litryn_font_expansion_build(test_allocator_make(&a), &q, &r) == LITRYN_ERROR_LIMIT);
        CHECK(!memcmp(&r, &sentinel, sizeof(r)) && !a.live_count && !a.metadata_error);
        CHECK(p.calls == (mode ? 2U : 1U));
        p.stretch = 20000;
        litryn_font_expansion_view v;
        CHECK(expand(test_allocator_make(&a), j.result, &p, &r, &v));
        litryn_font_expansion_destroy(r.result);
        CHECK(!a.live_count);
        litryn_justification_destroy(j.result);
        litryn_line_compose_destroy(c.result);
        cleanup(&s);
    }
    return true;
}
#ifdef LITRYN_TEST_HARFBUZZ
static litryn_result hb_resolve(void *user, const litryn_typesetting_font_request *q,
                                litryn_typesetting_font *out)
{
    (void)q;
    *out = (litryn_typesetting_font){.found = true, .face = {.value = 1}, .token = user};
    return LITRYN_OK;
}

static hb_bool_t hb_nominal(hb_font_t *font_object, void *data, hb_codepoint_t cp,
                            hb_codepoint_t *glyph, void *user)
{
    (void)font_object;
    (void)data;
    (void)user;
    *glyph = cp;
    return true;
}

static hb_position_t hb_advance(hb_font_t *font_object, void *data, hb_codepoint_t glyph,
                                void *user)
{
    (void)data;
    (void)glyph;
    (void)user;
    int x;
    int y;
    hb_font_get_scale(font_object, &x, &y);
    return x * 10;
}

static bool harfbuzz(void)
{
    CHECK(!strcmp(hb_version_string(), "14.5.0"));
    hb_face_t *face = hb_face_create(hb_blob_get_empty(), 0);
    hb_face_set_upem(face, 1);
    hb_font_t *font_object = hb_font_create(face);
    hb_font_set_scale(font_object, 123, 456);
    hb_font_funcs_t *funcs = hb_font_funcs_create();
    hb_font_funcs_set_nominal_glyph_func(funcs, hb_nominal, NULL, NULL);
    hb_font_funcs_set_glyph_h_advance_func(funcs, hb_advance, NULL, NULL);
    hb_font_set_funcs(font_object, funcs, NULL, NULL);
    setup s = {0};
    backend b = {0};
    CHECK(prepare(&s, "a b c longlonglong", 0, &b, LITRYN_TYPESETTING_LTR));
    litryn_linebreak_destroy(s.breaks.result);
    litryn_typesetting_destroy(s.shaped.result);
    litryn_typesetting_harfbuzz_context ctx = {.allocator = litryn_allocator_system()};
    litryn_typesetting_request q = {.itemization = s.input.result,
                                    .resolve_font = hb_resolve,
                                    .font_user = font_object,
                                    .shape = litryn_typesetting_harfbuzz_shape,
                                    .shape_user = &ctx,
                                    .direction = LITRYN_TYPESETTING_LTR};
    litryn_test_hb_trace = (litryn_test_harfbuzz_trace){0};
    CHECK(litryn_typesetting_shape(litryn_allocator_system(), &q, &s.shaped) == LITRYN_OK &&
          s.shaped.result);
    CHECK(litryn_typesetting_get(s.shaped.result, &s.tv) == LITRYN_OK);
    CHECK(litryn_linebreak_analyze(litryn_allocator_system(), s.shaped.result, NULL, &s.breaks) ==
          LITRYN_OK);
    CHECK(litryn_linebreak_get(s.breaks.result, &s.bv) == LITRYN_OK);
    litryn_line_compose_request cq = {.linebreak = s.breaks.result,
                                      .max_inline_advance = 65,
                                      .resolve_font = hb_resolve,
                                      .font_user = font_object,
                                      .shape = litryn_typesetting_harfbuzz_shape,
                                      .shape_user = &ctx};
    litryn_line_compose_report c;
    litryn_line_compose_view cv;
    CHECK(litryn_line_compose_build(litryn_allocator_system(), &cq, &c) == LITRYN_OK && c.result);
    CHECK(litryn_line_compose_get(c.result, &cv) == LITRYN_OK);
    litryn_justification_report j;
    litryn_justification_view jv;
    CHECK(justify(c.result, 2, &j, &jv));
    uint64_t before = snapshot(&cv, &jv);
    unsigned calls = litryn_test_hb_trace.calls;
    CHECK(calls > 0);
    limits p = {.stretch = 500000, .shrink = 500000};
    litryn_font_expansion_report r;
    litryn_font_expansion_view v;
    CHECK(expand(litryn_allocator_system(), j.result, &p, &r, &v));
    CHECK(v.adjustment_count && calls == litryn_test_hb_trace.calls &&
          snapshot(&cv, &jv) == before);
    int x;
    int y;
    hb_font_get_scale(font_object, &x, &y);
    CHECK(x == 123 && y == 456);
    printf(
        "HarfBuzz 14.5.0: %u initial shapes; zero expansion shapes; immutable glyphs/font scale\n",
        calls);
    litryn_font_expansion_destroy(r.result);
    litryn_justification_destroy(j.result);
    litryn_line_compose_destroy(c.result);
    cleanup(&s);
    hb_font_funcs_destroy(funcs);
    hb_font_destroy(font_object);
    hb_face_destroy(face);
    return true;
}
#endif
int main(void)
{
    if (!moved_ranges() || !basic() || !fragments() || !unequal() || !origins() || !varied() ||
        !failures() || !locality() || !retained_bidi_fragment() || !spacing_independence() ||
        !limits_and_rounding())
        return 1;
#ifdef LITRYN_TEST_HARFBUZZ
    if (!harfbuzz())
        return 1;
#endif
    printf("font expansion fingerprint=%016llx\n", (unsigned long long)suite);
    return 0;
}
