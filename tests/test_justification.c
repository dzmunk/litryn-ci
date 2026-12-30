#include "line_composition_fixture.h"
#include "text_bytes.h"

static uint64_t fingerprint(const litryn_justification_view *v, const litryn_justification_work *w);
static uint64_t hash_value(uint64_t h, uint64_t value);
static uint64_t suite_fingerprint = UINT64_C(14695981039346656037);

typedef struct spacing
{
    size_t calls, variable;
    int64_t stretch, shrink;
    bool unequal, fixed_generated;
    unsigned failure;
} spacing;

static litryn_result space_policy(void *user, const litryn_spacing_policy_request *q,
                                  litryn_spacing_capacity *out)
{
    spacing *p = user;
    ++p->calls;
    if (p->failure == 1)
    {
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    *out =
        (litryn_spacing_capacity){.adjustable = true, .stretch = p->stretch, .shrink = p->shrink};
    if (p->unequal && !q->line_end_suppressed)
    {
        const int64_t caps[] = {1, 2, 5};
        out->stretch = out->shrink = caps[p->variable++ % 3];
    }
    if (p->fixed_generated && q->space == LITRYN_SPACING_GENERATED_SPACE)
    {
        *out = (litryn_spacing_capacity){0};
    }
    if (p->failure == 2)
    {
        out->stretch = -1;
    }
    if (p->failure == 3)
    {
        out->adjustable = false;
        out->shrink = 1;
    }
    return LITRYN_OK;
}

static bool justify(const litryn_line_compose_result *c, spacing *p, litryn_justification_report *r,
                    litryn_justification_view *v)
{
    litryn_justification_request q = {
        .composition = c, .policy = p ? space_policy : NULL, .policy_user = p};
    CHECK(litryn_justification_build(litryn_allocator_system(), &q, r) == LITRYN_OK);
    CHECK(r->outcome == LITRYN_JUSTIFICATION_READY && r->result);
    CHECK(litryn_justification_get(r->result, v) == LITRYN_OK && v->composition == c);
    for (size_t i = 0; i < v->line_count; ++i)
    {
        const litryn_justification_line *l = &v->lines[i];
        int64_t sum = l->natural_advance;
        int64_t variable = 0;
        for (size_t j = l->first_adjustment; j < l->first_adjustment + l->adjustment_count; ++j)
        {
            const litryn_spacing_adjustment *a = &v->adjustments[j];
            sum += a->advance_delta;
            if (a->kind == LITRYN_SPACING_WORD_SPACE_JUSTIFICATION)
            {
                const litryn_spacing_opportunity *o = &v->opportunities[a->opportunity];
                CHECK(a->cluster == o->cluster && a->advance_delta <= o->stretch &&
                      -a->advance_delta <= o->shrink);
                variable += a->advance_delta;
            }
        }
        CHECK(sum == l->final_advance && variable == l->applied_adjustment);
        CHECK(l->final_advance == l->effective_natural_advance + l->applied_adjustment);
        CHECK(l->residual == (l->justified ? l->target_advance - l->final_advance : 0));
    }
    suite_fingerprint = hash_value(suite_fingerprint, fingerprint(v, &r->work));
    return true;
}

static bool ratio(void)
{
    uint64_t q = 7;
    uint64_t r = 9;
    CHECK(litryn_integer_product_ratio(UINT64_MAX, UINT64_MAX, UINT64_MAX, &q, &r) == LITRYN_OK &&
          q == UINT64_MAX && r == 0);
    CHECK(litryn_integer_product_ratio(UINT64_MAX - 1, UINT64_MAX - 1, UINT64_MAX, &q, &r) ==
              LITRYN_OK &&
          q == UINT64_MAX - 2 && r == 1);
    CHECK(litryn_integer_product_ratio(UINT64_MAX, 2, 2, &q, &r) == LITRYN_OK && q == UINT64_MAX &&
          r == 0);
    CHECK(litryn_integer_product_ratio(UINT64_MAX, 2, 1, &q, &r) == LITRYN_ERROR_LIMIT &&
          q == UINT64_MAX && r == 0);
    CHECK(litryn_integer_product_ratio(1, 2, 0, &q, &r) == LITRYN_ERROR_INVALID_ARGUMENT &&
          q == UINT64_MAX && r == 0);
    q = 7;
    r = 9;
    CHECK(litryn_integer_product_ratio(UINT64_MAX, 2, 2, NULL, &r) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          r == 9);
    CHECK(litryn_integer_product_ratio(UINT64_MAX, 2, 2, &q, NULL) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          q == 7);
    CHECK(litryn_integer_product_ratio(UINT64_MAX, 2, 2, &q, &q) == LITRYN_ERROR_INVALID_ARGUMENT &&
          q == 7);
    /* Every power-of-two divisor (a shift and a mask) against ordinary division, including
     * a single-limb product with either factor wider than 32 bits. */
    for (unsigned e = 0; e < 64; ++e)
    {
        const uint64_t d = (uint64_t)1 << e;
        const uint64_t factors[][2] = {{0, 5},          {1, 1},
                                       {2047, 12345},   {UINT32_MAX, UINT32_MAX},
                                       {UINT64_MAX, 1}, {3, UINT64_MAX / 3}};
        for (size_t i = 0; i < sizeof(factors) / sizeof(*factors); ++i)
        {
            const uint64_t product = factors[i][0] * factors[i][1];
            CHECK(litryn_integer_product_ratio(factors[i][0], factors[i][1], d, &q, &r) ==
                      LITRYN_OK &&
                  q == product / d && r == product % d);
        }
    }
    /* Independent near-limb oracle: (M-a)(M-b) = M(M-a-b) + ab.
     * ab < M, so this directly specifies the wide fallback's q/r. */
    for (uint64_t a = 0; a < 32; ++a)
    {
        for (uint64_t b = 0; b < 32; ++b)
        {
            CHECK(litryn_integer_product_ratio(UINT64_MAX - a, UINT64_MAX - b, UINT64_MAX, &q,
                                               &r) == LITRYN_OK);
            CHECK(q == UINT64_MAX - a - b && r == a * b);
        }
    }
    const uint64_t edge = UINT64_C(4294967295);
    CHECK(litryn_integer_product_ratio(edge, edge + 2, 1, &q, &r) == LITRYN_OK && q == UINT64_MAX &&
          r == 0);
    CHECK(litryn_integer_product_ratio(edge, edge + 3, 1, &q, &r) == LITRYN_ERROR_LIMIT &&
          q == UINT64_MAX && r == 0);
    CHECK(litryn_integer_product_ratio(edge, edge + 3, edge, &q, &r) == LITRYN_OK &&
          q == edge + 3 && r == 0);
    CHECK(litryn_integer_product_ratio(edge + 3, edge, edge, &q, &r) == LITRYN_OK &&
          q == edge + 3 && r == 0);
    CHECK(litryn_integer_product_ratio(0, UINT64_MAX, 1, &q, &r) == LITRYN_OK && q == 0 && r == 0);
    CHECK(litryn_integer_product_ratio(1, 1, 1, &q, &q) == LITRYN_ERROR_INVALID_ARGUMENT && q == 0);
    for (uint64_t a = 0; a < 50; ++a)
    {
        for (uint64_t b = 0; b < 50; ++b)
        {
            for (uint64_t d = 1; d < 20; ++d)
            {
                CHECK(litryn_integer_product_ratio(a, b, d, &q, &r) == LITRYN_OK);
                CHECK(q == a * b / d && r == a * b % d);
            }
        }
    }
    /* Wide products of every magnitude: the result is Euclidean, q * d + r == a * b with r < d,
     * compared in 32-bit digits, and only a quotient past 64 bits (the product's high half at
     * least d) is refused. */
    uint64_t seed = UINT64_C(0x9E3779B97F4A7C15);
    for (unsigned i = 0; i < 200000; ++i)
    {
        uint64_t f[3];
        for (unsigned k = 0; k < 3; ++k)
        {
            seed = seed * UINT64_C(6364136223846793005) + UINT64_C(1442695040888963407);
            f[k] = seed >> (seed >> 58); /* Any width from 6 bits to 64. */
        }
        const uint64_t d = f[2] ? f[2] : 1;
        uint64_t want[4] = {0}; /* a * b, 32-bit digits, least first. */
        uint64_t got[4] = {0};  /* q * d + r likewise. */
        const litryn_result s = litryn_integer_product_ratio(f[0], f[1], d, &q, &r);
        for (unsigned side = 0; side < 2; ++side)
        {
            const uint64_t x = side ? q : f[0];
            const uint64_t y = side ? d : f[1];
            uint64_t *out = side ? got : want;
            for (unsigned m = 0; m < 2; ++m)
            {
                uint64_t carry = 0;
                for (unsigned n = 0; n < 2; ++n)
                {
                    const uint64_t t =
                        ((x >> (32 * m)) & UINT32_MAX) * ((y >> (32 * n)) & UINT32_MAX) +
                        out[m + n] + carry;
                    out[m + n] = t & UINT32_MAX;
                    carry = t >> 32;
                }
                out[m + 2] += carry;
            }
        }
        const uint64_t high = want[3] << 32 | want[2]; /* The product's high 64 bits. */
        if (s == LITRYN_OK)
        {
            uint64_t carry = r;
            for (unsigned k = 0; k < 4; ++k)
            {
                const uint64_t t = got[k] + (carry & UINT32_MAX);
                got[k] = t & UINT32_MAX;
                carry = (carry >> 32) + (t >> 32);
            }
            CHECK(r < d && !memcmp(got, want, sizeof(want)));
        }
        else
        {
            CHECK(s == LITRYN_ERROR_LIMIT && high >= d);
        }
    }
    return true;
}

static bool basics(void)
{
    setup s = {0};
    backend b = {0};
    CHECK(prepare(&s, "a b c longlonglong", 0, &b, LITRYN_TYPESETTING_LTR));
    /* Pass 4 is a one-sided range, as word-spacing (max: 100%) writes it: no space stretches. */
    for (unsigned pass = 0; pass < 5; ++pass)
    {
        litryn_line_compose_report c;
        litryn_line_compose_view cv;
        CHECK(compose(&s, &b, 65, &c, &cv));
        spacing p = {.stretch = pass == 1 ? 2 : pass == 4 ? 0 : 20, .shrink = 5};
        litryn_justification_report r;
        litryn_justification_view v;
        CHECK(justify(c.result, pass == 2 ? NULL : &p, &r, &v));
        CHECK(v.lines[0].natural_advance == 60 && v.lines[0].effective_natural_advance == 50);
        CHECK(v.lines[0].requested_adjustment == 15 && v.lines[0].opportunity_count == 3);
        CHECK(v.opportunities[2].line_end_suppressed && !v.opportunities[2].adjustable);
        CHECK(cv.display_utf8[litryn_line_compose_line_at(&cv, 0).display_start +
                              litryn_line_compose_line_at(&cv, 0).display_length - 1] == ' ');
        CHECK(v.lines[0].final_advance == (pass == 1 ? 54 : pass == 2 || pass == 4 ? 50 : 65));
        CHECK(v.lines[0].underfull == (pass == 1 || pass == 2 || pass == 4));
        if (pass == 4)
        {
            CHECK(v.lines[0].applied_adjustment == 0 && v.lines[0].total_stretch == 0 &&
                  v.lines[0].total_shrink > 0);
        }
        CHECK(!v.lines[v.line_count - 1].justified && !v.lines[v.line_count - 1].underfull);
        if (pass == 0)
        {
            CHECK(v.adjustments[1].advance_delta == 7 && v.adjustments[2].advance_delta == 8);
        }
        litryn_justification_destroy(r.result);
        litryn_line_compose_destroy(c.result);
    }
    cleanup(&s);
    /* Three interior spaces, tiny capacities and cumulative carry: 0,1,2. */
    b = (backend){.upem = 10};
    CHECK(prepare(&s, "a b c d longlonglong", 0, &b, LITRYN_TYPESETTING_LTR));
    litryn_line_compose_report c;
    litryn_line_compose_view cv;
    CHECK(compose(&s, &b, 10, &c, &cv));
    spacing p = {.unequal = true};
    litryn_justification_report r;
    litryn_justification_view v;
    CHECK(justify(c.result, &p, &r, &v));
    CHECK(v.lines[0].effective_natural_advance == 7 && v.lines[0].applied_adjustment == 3);
    CHECK(v.adjustments[1].advance_delta == 0 && v.adjustments[2].advance_delta == 1 &&
          v.adjustments[3].advance_delta == 2);
    litryn_justification_destroy(r.result);
    litryn_line_compose_destroy(c.result);
    cleanup(&s);
    return true;
}

static bool transformed(void)
{
    /* A generated bilateral boundary can create an overfull soft line; justification
     * consumes that actual composed artifact, without selecting a different break. */
    for (unsigned pass = 0; pass < 5; ++pass)
    {
        setup s = {0};
        backend b = {.replacement = pass == 4 ? " ב ג ד" : " b c d", .patch_advance = 10};
        CHECK(prepare(&s, pass == 4 ? "א­בבבבבבבבבב" : "a­zzzzzzzzzz", 0, &b,
                      LITRYN_TYPESETTING_AUTO));
        litryn_line_compose_report c;
        litryn_line_compose_view cv;
        CHECK(compose(&s, &b, pass == 3 ? 70 : pass == 1 ? 65 : 67, &c, &cv));
        spacing p = {
            .unequal = pass != 1, .shrink = pass == 1 ? 1 : 0, .fixed_generated = pass == 2};
        litryn_justification_report r;
        litryn_justification_view v;
        CHECK(justify(c.result, &p, &r, &v));
        CHECK(c.work.discretionaries == 1 && v.lines[0].natural_advance == 70 &&
              v.lines[0].effective_natural_advance == 70);
        CHECK(r.work.generated_spaces == 3 && !v.opportunities[0].line_end_suppressed);
        if (pass == 0 || pass == 4)
        {
            CHECK(v.lines[0].requested_adjustment == -3 && v.lines[0].applied_adjustment == -3 &&
                  v.lines[0].final_advance == 67);
            CHECK(v.adjustments[0].advance_delta == 0 && v.adjustments[1].advance_delta == -1 &&
                  v.adjustments[2].advance_delta == -2);
            CHECK(v.lines[0].composition_overfull && !v.lines[0].overfull);
        }
        if (pass == 1)
        {
            CHECK(v.lines[0].overfull && v.lines[0].applied_adjustment == -3 &&
                  v.lines[0].residual == -2);
        }
        if (pass == 2)
        {
            CHECK(v.lines[0].overfull && v.lines[0].residual == -3);
        }
        if (pass == 3)
        {
            CHECK(v.lines[0].requested_adjustment == 0 && v.lines[0].applied_adjustment == 0);
        }
        litryn_justification_destroy(r.result);
        litryn_line_compose_destroy(c.result);
        cleanup(&s);
    }
    /* Generated SPACE at the soft edge is policy-adjustable, never suppressed. */
    {
        setup s = {0};
        backend b = {.replacement = " ", .patch_advance = 10};
        CHECK(prepare(&s, "a­zzzz", 0, &b, LITRYN_TYPESETTING_LTR));
        litryn_line_compose_report c;
        litryn_line_compose_view cv;
        CHECK(compose(&s, &b, 15, &c, &cv));
        spacing p = {.shrink = 5};
        litryn_justification_report r;
        litryn_justification_view v;
        CHECK(justify(c.result, &p, &r, &v));
        CHECK(v.lines[0].natural_advance == 20 && v.lines[0].effective_natural_advance == 20 &&
              v.lines[0].final_advance == 15);
        CHECK(v.opportunities[0].space == LITRYN_SPACING_GENERATED_SPACE &&
              !v.opportunities[0].line_end_suppressed);
        litryn_justification_destroy(r.result);
        litryn_line_compose_destroy(c.result);
        cleanup(&s);
    }
    setup s = {0};
    backend b = {.replacement = " ", .insertion = true, .patch_advance = 2};
    CHECK(prepare(&s, "a­b c d eeeeeeee", 0, &b, LITRYN_TYPESETTING_LTR));
    litryn_line_compose_report c;
    litryn_line_compose_view cv;
    CHECK(compose(&s, &b, 15, &c, &cv));
    spacing p = {.stretch = 3, .shrink = 1};
    litryn_justification_report r;
    litryn_justification_view v;
    CHECK(justify(c.result, &p, &r, &v));
    CHECK(r.work.generated_spaces == 1);
    bool insertion = false;
    for (size_t i = 0; i < v.opportunity_count; ++i)
    {
        if (v.opportunities[i].space == LITRYN_SPACING_GENERATED_SPACE)
        {
            CHECK(v.opportunities[i].origin == LITRYN_LINE_DISCRETIONARY_INSERTION);
            insertion = true;
        }
    }
    CHECK(insertion);
    litryn_justification_destroy(r.result);
    litryn_line_compose_destroy(c.result);
    cleanup(&s);
    /* Unsafe same-text reconstruction is consumed through the same final cluster API. */
    b = (backend){.unsafe_spaces = true, .concat = true, .patch_advance = 12};
    CHECK(prepare(&s, "a\\space()b c", 0, &b, LITRYN_TYPESETTING_LTR));
    CHECK(compose(&s, &b, 15, &c, &cv));
    CHECK(c.work.reconstructions > 0);
    CHECK(justify(c.result, &p, &r, &v));
    CHECK(r.work.explicit_spaces == 1);
    litryn_justification_destroy(r.result);
    litryn_line_compose_destroy(c.result);
    cleanup(&s);
    return true;
}

static bool suppression(void)
{
    setup s = {0};
    backend b = {.upem = 6};
    CHECK(prepare(&s, "a b longword", 0, &b, LITRYN_TYPESETTING_LTR));
    litryn_line_compose_report c;
    litryn_line_compose_view cv;
    CHECK(compose(&s, &b, 7, &c, &cv));
    litryn_justification_report r;
    litryn_justification_view v;
    CHECK(justify(c.result, NULL, &r, &v));
    /* round(40/6)=7, round(30/6)=5: removing one space changes 2 units.
     * Next witness: round(20/6)=3 minus round(10/6)=2 changes only 1. */
    CHECK(v.lines[0].natural_advance == 7 && v.lines[0].effective_natural_advance == 5);
    litryn_justification_destroy(r.result);
    litryn_line_compose_destroy(c.result);
    CHECK(compose(&s, &b, 3, &c, &cv));
    CHECK(justify(c.result, NULL, &r, &v));
    CHECK(v.lines[0].natural_advance == 3 && v.lines[0].effective_natural_advance == 2);
    CHECK(v.adjustments[0].advance_delta == -1);
    litryn_justification_destroy(r.result);
    litryn_line_compose_destroy(c.result);
    cleanup(&s);
    b = (backend){0};
    CHECK(prepare(&s, "a\\space()longword", 0, &b, LITRYN_TYPESETTING_LTR));
    CHECK(compose(&s, &b, 25, &c, &cv));
    spacing p = {.stretch = 5, .shrink = 5};
    CHECK(justify(c.result, &p, &r, &v));
    CHECK(v.lines[0].natural_advance == 20 && v.lines[0].effective_natural_advance == 20 &&
          v.lines[0].final_advance == 25);
    CHECK(v.opportunities[0].space == LITRYN_SPACING_EXPLICIT_SPACE &&
          !v.opportunities[0].line_end_suppressed);
    litryn_justification_destroy(r.result);
    litryn_line_compose_destroy(c.result);
    cleanup(&s);
    return true;
}

static bool controls(void)
{
    const char *texts[] = {"",
                           "\\strong{ }",
                           "\\newline()",
                           "a\n\nb",
                           "a b c",
                           "a b\\newline()c d",
                           ("a b\xe2\x80\xa8"
                            "c d"),
                           "אב גד הו longlong",
                           "a אב גד b longlong",
                           "a\\strong{ b} c longlong",
                           "a b c longlong",
                           "a​b c longlong"};
    for (size_t i = 0; i < sizeof(texts) / sizeof(*texts); ++i)
    {
        for (unsigned mode = 0; mode < 3; ++mode)
        {
            setup s = {0};
            backend b = {.multiple = mode == 1, .negative = mode == 2};
            CHECK(prepare(&s, texts[i], mode, &b, LITRYN_TYPESETTING_AUTO));
            litryn_line_compose_report c;
            litryn_line_compose_view cv;
            CHECK(compose(&s, &b, 65, &c, &cv));
            spacing p = {.stretch = 20, .shrink = 5};
            litryn_justification_report r;
            litryn_justification_view v;
            CHECK(justify(c.result, &p, &r, &v));
            if (strcmp(texts[i], "\\strong{ }") == 0)
            {
                CHECK(v.line_count == 0);
            }
            if (strcmp(texts[i], "\\newline()") == 0)
            {
                CHECK(v.line_count == 2 && v.lines[0].final_advance == 0 &&
                      v.lines[1].final_advance == 0);
            }
            for (size_t o = 0; o < v.opportunity_count; ++o)
            {
                CHECK(v.opportunities[o].design_advance == (mode == 2 ? -10 : 10));
                CHECK(litryn_line_compose_cluster_at(&cv, v.opportunities[o].cluster).glyph_count ==
                      (mode == 1 ? 2U : 1U));
            }
            for (size_t l = 0; l < v.line_count; ++l)
            {
                if (litryn_line_compose_line_at(&cv, l).end != LITRYN_LINEFLOW_SOFT_WRAP)
                {
                    CHECK(!v.lines[l].justified && !v.lines[l].underfull &&
                          v.lines[l].applied_adjustment == 0 &&
                          v.lines[l].natural_advance == v.lines[l].final_advance);
                }
                if (litryn_line_compose_line_at(&cv, l).display_length == 0)
                {
                    CHECK(v.lines[l].final_advance == 0 && v.lines[l].opportunity_count == 0);
                }
            }
            litryn_justification_destroy(r.result);
            litryn_line_compose_destroy(c.result);
            cleanup(&s);
        }
    }
    /* A multi-character shaping cluster containing SPACE is atomic and not offered. */
    setup s = {0};
    backend b = {.combined = true};
    CHECK(prepare(&s, "a b c", 0, &b, LITRYN_TYPESETTING_LTR));
    litryn_line_compose_report c;
    litryn_line_compose_view cv;
    CHECK(compose(&s, &b, 100, &c, &cv));
    litryn_justification_report r;
    litryn_justification_view v;
    CHECK(justify(c.result, NULL, &r, &v));
    CHECK(v.opportunity_count == 0);
    litryn_justification_destroy(r.result);
    litryn_line_compose_destroy(c.result);
    cleanup(&s);
    /* Empty backend output still has an explicit one-space zero-glyph cluster. */
    b = (backend){.empty = true};
    CHECK(prepare(&s, "\\space()", 0, &b, LITRYN_TYPESETTING_LTR));
    CHECK(compose(&s, &b, 10, &c, &cv));
    CHECK(justify(c.result, NULL, &r, &v));
    CHECK(v.opportunity_count == 1 && v.opportunities[0].design_advance == 0);
    litryn_justification_destroy(r.result);
    litryn_line_compose_destroy(c.result);
    cleanup(&s);
    return true;
}

static bool bidi_fragments(void)
{
    const char *text[] = {"a b c longlonglong", "א ב ג דדדדדדד", "a אב גד b longlonglong"};
    for (size_t i = 0; i < 3; ++i)
    {
        setup s = {0};
        backend b = {0};
        CHECK(prepare(&s, text[i], 0, &b, LITRYN_TYPESETTING_AUTO));
        litryn_line_compose_report c;
        litryn_line_compose_view cv;
        CHECK(compose(&s, &b, 65, &c, &cv));
        spacing p = {.stretch = 100, .shrink = 5};
        litryn_justification_report r;
        litryn_justification_view v;
        CHECK(justify(c.result, &p, &r, &v));
        CHECK(v.lines[0].final_advance == 65 && v.lines[0].residual == 0);
        if (i < 2)
        {
            CHECK(v.lines[0].applied_adjustment == 15 && v.adjustments[1].advance_delta == 7 &&
                  v.adjustments[2].advance_delta == 8);
        }
        if (i == 1)
        {
            CHECK(cv.visual_clusters[0].cluster > cv.visual_clusters[1].cluster);
        }
        for (size_t j = 0; j < v.opportunity_count; ++j)
        {
            const litryn_spacing_opportunity *o = &v.opportunities[j];
            CHECK(cv.display_utf8[litryn_line_compose_cluster_at(&cv, o->cluster).display_start] ==
                  ' ');
            if (j > 0)
            {
                CHECK(v.opportunities[j - 1].cluster < o->cluster);
            }
        }
        litryn_justification_destroy(r.result);
        litryn_line_compose_destroy(c.result);
        cleanup(&s);
    }
    /* One original RTL shape fragment is divided by L1 at its trailing space.
     * round(30/4)=8 -> round(20/4)=5, not 8-round(10/4)=6. */
    setup s = {0};
    backend b = {.upem = 4};
    CHECK(prepare(&s, "ab cd", 0, &b, LITRYN_TYPESETTING_RTL));
    litryn_line_compose_report c;
    litryn_line_compose_view cv;
    CHECK(compose(&s, &b, 8, &c, &cv));
    litryn_justification_report r;
    litryn_justification_view v;
    CHECK(justify(c.result, NULL, &r, &v));
    CHECK(litryn_line_compose_line_at(&cv, 0).run_count == 2);
    CHECK(cv.runs[0].measurement_fragment == cv.runs[1].measurement_fragment);
    CHECK(v.lines[0].natural_advance == 8 && v.lines[0].effective_natural_advance == 5);
    CHECK(r.work.fragments_recomputed == 1 && v.adjustments[0].advance_delta == -3);
    litryn_justification_destroy(r.result);
    litryn_line_compose_destroy(c.result);
    cleanup(&s);
    return true;
}

static bool varied_runs(void)
{
    setup s = {0};
    backend b = {.alternate_faces = true};
    const char *text = "a b \\format(font-family: \"Other\"){\\format(font-size: 2em){c d }} e "
                       "longlonglonglonglonglonglonglonglonglong";
    CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_LTR));
    litryn_line_compose_report c;
    litryn_line_compose_view cv;
    CHECK(compose(&s, &b, 180, &c, &cv));
    spacing p = {.stretch = 100, .shrink = 5};
    litryn_justification_report r;
    litryn_justification_view v;
    CHECK(justify(c.result, &p, &r, &v));
    bool small = false, large = false;
    for (size_t i = 0; i < v.lines[0].opportunity_count; ++i)
    {
        const litryn_spacing_opportunity *o = &v.opportunities[i];
        const litryn_line_compose_run *run =
            &cv.runs[litryn_line_compose_cluster_at(&cv, o->cluster).run];
        litryn_layout_unit size;
        CHECK(litryn_layout_from_length(run->key.size, &size) == LITRYN_OK);
        if (run->face.value == 2)
        {
            CHECK(size == 2);
            large = true;
        }
        else
        {
            CHECK(size == 1);
            small = true;
        }
    }
    CHECK(small && large && v.lines[0].final_advance == 180);
    litryn_justification_destroy(r.result);
    litryn_line_compose_destroy(c.result);
    cleanup(&s);
    return true;
}

static uint64_t hash_value(uint64_t h, uint64_t value)
{
    for (unsigned i = 0; i < 8; ++i)
    {
        h ^= (value >> (8 * i)) & 255;
        h *= UINT64_C(1099511628211);
    }
    return h;
}

static uint64_t fingerprint(const litryn_justification_view *v, const litryn_justification_work *w)
{
    uint64_t h = UINT64_C(14695981039346656037);
    h = hash_value(h, v->line_count);
    for (size_t i = 0; i < v->line_count; ++i)
    {
        const litryn_justification_line *x = &v->lines[i];
        h = hash_value(h, (uint64_t)x->input_line);
        h = hash_value(h, (uint64_t)x->natural_advance);
        h = hash_value(h, (uint64_t)x->effective_natural_advance);
        h = hash_value(h, (uint64_t)x->target_advance);
        h = hash_value(h, (uint64_t)x->total_stretch);
        h = hash_value(h, (uint64_t)x->total_shrink);
        h = hash_value(h, (uint64_t)x->requested_adjustment);
        h = hash_value(h, (uint64_t)x->applied_adjustment);
        h = hash_value(h, (uint64_t)x->residual);
        h = hash_value(h, (uint64_t)x->final_advance);
        h = hash_value(h, (uint64_t)x->first_opportunity);
        h = hash_value(h, (uint64_t)x->opportunity_count);
        h = hash_value(h, (uint64_t)x->first_adjustment);
        h = hash_value(h, (uint64_t)x->adjustment_count);
        h = hash_value(h, (uint64_t)x->justified);
        h = hash_value(h, (uint64_t)x->underfull);
        h = hash_value(h, (uint64_t)x->overfull);
        h = hash_value(h, (uint64_t)x->composition_overfull);
    }
    h = hash_value(h, v->opportunity_count);
    for (size_t i = 0; i < v->opportunity_count; ++i)
    {
        const litryn_spacing_opportunity *x = &v->opportunities[i];
        h = hash_value(h, (uint64_t)x->line);
        h = hash_value(h, (uint64_t)x->cluster);
        h = hash_value(h, (uint64_t)x->kind);
        h = hash_value(h, (uint64_t)x->space);
        h = hash_value(h, (uint64_t)x->origin);
        h = hash_value(h, (uint64_t)x->design_advance);
        h = hash_value(h, (uint64_t)x->line_end_suppressed);
        h = hash_value(h, (uint64_t)x->adjustable);
        h = hash_value(h, (uint64_t)x->stretch);
        h = hash_value(h, (uint64_t)x->shrink);
    }
    h = hash_value(h, v->adjustment_count);
    for (size_t i = 0; i < v->adjustment_count; ++i)
    {
        const litryn_spacing_adjustment *x = &v->adjustments[i];
        h = hash_value(h, (uint64_t)x->line);
        h = hash_value(h, (uint64_t)x->cluster);
        h = hash_value(h, (uint64_t)x->cluster_count);
        h = hash_value(h, x->opportunity == SIZE_MAX ? UINT64_MAX : (uint64_t)x->opportunity);
        h = hash_value(h, (uint64_t)x->measurement_fragment);
        h = hash_value(h, (uint64_t)x->kind);
        h = hash_value(h, (uint64_t)x->advance_delta);
    }
    h = hash_value(h, (uint64_t)w->lines);
    h = hash_value(h, (uint64_t)w->soft_lines);
    h = hash_value(h, (uint64_t)w->ragged_lines);
    h = hash_value(h, (uint64_t)w->clusters);
    h = hash_value(h, (uint64_t)w->scalars);
    h = hash_value(h, (uint64_t)w->mappings);
    h = hash_value(h, (uint64_t)w->word_spaces);
    h = hash_value(h, (uint64_t)w->ordinary_spaces);
    h = hash_value(h, (uint64_t)w->explicit_spaces);
    h = hash_value(h, (uint64_t)w->generated_spaces);
    h = hash_value(h, (uint64_t)w->suppressed_spaces);
    h = hash_value(h, (uint64_t)w->policy_calls);
    h = hash_value(h, (uint64_t)w->adjustable_opportunities);
    h = hash_value(h, (uint64_t)w->stretch_distributions);
    h = hash_value(h, (uint64_t)w->shrink_distributions);
    h = hash_value(h, (uint64_t)w->adjustments);
    h = hash_value(h, (uint64_t)w->fragments_recomputed);
    h = hash_value(h, (uint64_t)w->glyph_advances);
    h = hash_value(h, (uint64_t)w->underfull_lines);
    h = hash_value(h, (uint64_t)w->overfull_lines);
    h = hash_value(h, (uint64_t)w->peak_opportunities);
    return h;
}

static uint64_t bytes_hash(uint64_t h, const void *p, size_t n)
{
    const unsigned char *b = p;
    for (size_t i = 0; i < n; ++i)
    {
        h ^= b[i];
        h *= UINT64_C(1099511628211);
    }
    return h;
}

static uint64_t snapshot(const litryn_line_compose_view *v)
{
    uint64_t h = 0;
    h = bytes_hash(h, v->display_utf8, v->display_length * sizeof(*v->display_utf8));
    h = bytes_hash(h, v->line_array, v->line_count * sizeof(*v->line_array));
    h = bytes_hash(h, v->mappings, v->mapping_count * sizeof(*v->mappings));
    h = bytes_hash(h, v->runs, v->run_count * sizeof(*v->runs));
    for (size_t i = 0; i < v->glyph_count; ++i)
    {
        const litryn_typesetting_glyph g = litryn_line_compose_glyph_at(v, i);
        h = bytes_hash(h, &g, sizeof g);
    }
    for (size_t i = 0; i < v->cluster_count; ++i)
    {
        const litryn_line_compose_cluster c = litryn_line_compose_cluster_at(v, i);
        h = bytes_hash(h, &c, sizeof c);
    }
    h = bytes_hash(h, v->bidi_array, v->bidi_run_count * sizeof(*v->bidi_array));
    h = bytes_hash(h, v->visual_clusters, v->visual_cluster_count * sizeof(*v->visual_clusters));
    return h;
}

static bool failures(void)
{
    setup s = {0};
    backend b = {0};
    CHECK(prepare(&s, "a b c longlong", 2, &b, LITRYN_TYPESETTING_LTR));
    litryn_line_compose_report c;
    litryn_line_compose_view cv;
    CHECK(compose(&s, &b, 65, &c, &cv));
    uint64_t before = snapshot(&cv);
    char text[256];
    CHECK(s.text.utf8_length < sizeof(text));
    uint64_t logical = bytes_hash(0, text_copy(&s.text, text, sizeof(text)), s.text.utf8_length);
    size_t fonts = b.fonts;
    size_t shapes = b.shapes;
    /* The borrowed semantic chain suffices after source/CST/token destruction. */
    litryn_syntax_tree_destroy(s.f.syntax);
    s.f.syntax = NULL;
    litryn_token_stream_destroy(s.f.tokens);
    s.f.tokens = NULL;
    litryn_source_destroy(s.f.source);
    s.f.source = NULL;
    spacing p = {.stretch = 20, .shrink = 5};
    litryn_justification_request q = {
        .composition = c.result, .policy = space_policy, .policy_user = &p};
    test_allocator_state a = {0};
    litryn_justification_report r;
    CHECK(litryn_justification_build(test_allocator_make(&a), &q, &r) == LITRYN_OK && r.result);
    size_t attempts = a.attempts;
    litryn_justification_destroy(r.result);
    CHECK(!a.live_count && !a.metadata_error);
    for (size_t i = 1; i <= attempts; ++i)
    {
        a = (test_allocator_state){.fail_on_attempt = i};
        memset(&r, 0x5a, sizeof(r));
        unsigned char sentinel[sizeof(r)];
        memcpy(sentinel, &r, sizeof(r));
        CHECK(litryn_justification_build(test_allocator_make(&a), &q, &r) ==
              LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(!memcmp((const unsigned char *)&r, sentinel, sizeof(r)) && !a.live_count &&
              !a.metadata_error);
        a.fail_on_attempt = 0;
        CHECK(litryn_justification_build(test_allocator_make(&a), &q, &r) == LITRYN_OK && r.result);
        litryn_justification_destroy(r.result);
        CHECK(!a.live_count && !a.metadata_error);
    }
    for (unsigned failure = 1; failure <= 4; ++failure)
    {
        p.failure = failure;
        if (failure == 4)
        {
            p.failure = 0;
            p.stretch = INT64_MAX;
        }
        a = (test_allocator_state){0};
        memset(&r, 0x5a, sizeof(r));
        unsigned char sentinel[sizeof(r)];
        memcpy(sentinel, &r, sizeof(r));
        litryn_result status = litryn_justification_build(test_allocator_make(&a), &q, &r);
        if (failure == 1 || failure == 4)
        {
            CHECK(status == (failure == 1 ? LITRYN_ERROR_OUT_OF_MEMORY : LITRYN_ERROR_LIMIT) &&
                  !memcmp((const unsigned char *)&r, sentinel, sizeof(r)));
        }
        else
        {
            CHECK(status == LITRYN_OK && r.outcome == LITRYN_JUSTIFICATION_INVALID_POLICY &&
                  !r.result && r.line == 0);
        }
        CHECK(!a.live_count && !a.metadata_error);
    }
    CHECK(snapshot(&cv) == before &&
          bytes_hash(0, text_copy(&s.text, text, sizeof(text)), s.text.utf8_length) == logical);
    CHECK(b.fonts == fonts && b.shapes == shapes);
    printf("justification allocation attempts=%zu; all failures/retries clean\n", attempts);
    litryn_line_compose_destroy(c.result);
    cleanup(&s);
    return true;
}

static bool locality(void)
{
    const size_t unrelated[] = {0, 100, 1000};
    uint64_t expected = 0;
    size_t attempts = 0;
    size_t calls = 0;
    for (size_t n = 0; n < 3; ++n)
    {
        char text[16000];
        size_t used = 0;
        for (size_t i = 0; i < unrelated[n]; ++i)
        {
            memcpy(text + used, "other\n\n", 7);
            used += 7;
        }
        const char *target = "a b c longlong\\newline()אב גד הו longlong";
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
        CHECK(finish(&s, &b, LITRYN_TYPESETTING_AUTO));
        litryn_line_compose_report c;
        litryn_line_compose_view cv;
        CHECK(compose(&s, &b, 65, &c, &cv));
        spacing p = {.stretch = 20, .shrink = 5};
        litryn_justification_request q = {
            .composition = c.result, .policy = space_policy, .policy_user = &p};
        test_allocator_state a = {0};
        litryn_justification_report r;
        litryn_justification_view v;
        CHECK(litryn_justification_build(test_allocator_make(&a), &q, &r) == LITRYN_OK && r.result);
        CHECK(litryn_justification_get(r.result, &v) == LITRYN_OK);
        uint64_t h = fingerprint(&v, &r.work);
        if (!n)
        {
            expected = h;
            attempts = a.attempts;
            calls = p.calls;
        }
        CHECK(h == expected && attempts == a.attempts && calls == p.calls);
        printf("justification unrelated=%zu fingerprint=%016llx allocations=%zu policy=%zu "
               "clusters=%zu\n",
               unrelated[n], (unsigned long long)h, a.attempts, p.calls, r.work.clusters);
        litryn_justification_destroy(r.result);
        CHECK(!a.live_count && !a.metadata_error);
        litryn_line_compose_destroy(c.result);
        cleanup(&s);
    }
    for (size_t words = 32; words <= 2048; words *= 8)
    {
        char text[8192];
        for (size_t i = 0; i < words; ++i)
        {
            memcpy(text + 2 * i, "a ", 2);
        }
        static const char suffix[] = "longlonglonglonglonglonglong";
        CHECK(sizeof(suffix) <= sizeof(text) - 2 * words);
        memcpy(text + 2 * words, suffix, sizeof(suffix));
        setup s = {0};
        backend b = {0};
        CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_LTR));
        litryn_line_compose_report c;
        litryn_line_compose_view cv;
        CHECK(compose(&s, &b, (litryn_layout_unit)(20 * words + 5), &c, &cv));
        spacing p = {.stretch = 20, .shrink = 5};
        litryn_justification_report r;
        litryn_justification_view v;
        CHECK(justify(c.result, &p, &r, &v));
        CHECK(v.lines[0].opportunity_count == words && r.work.clusters == cv.cluster_count);
        CHECK(r.work.glyph_advances <= 2 * cv.glyph_count && r.work.scalars <= s.tv.scalar_count);
        CHECK(r.work.policy_calls == words && r.work.fragments_recomputed == 1);
        printf("justification long words=%zu clusters=%zu glyph-visits=%zu fingerprint=%016llx\n",
               words, r.work.clusters, r.work.glyph_advances,
               (unsigned long long)fingerprint(&v, &r.work));
        litryn_justification_destroy(r.result);
        litryn_line_compose_destroy(c.result);
        cleanup(&s);
    }
    return true;
}

/* The word spaces a result's justified lines moved, read record by record. */
static size_t moved_spaces(const litryn_justification_result *r)
{
    litryn_justification_view v;
    if (litryn_justification_get(r, &v) != LITRYN_OK)
    {
        return SIZE_MAX;
    }
    litryn_justification_reader reader = {.view = &v};
    size_t count = 0;
    for (size_t i = 0; i < v.adjustment_count; ++i)
    {
        const litryn_spacing_adjustment a = litryn_justification_adjustment_at(&reader, i);
        count += a.kind == LITRYN_SPACING_WORD_SPACE_JUSTIFICATION && a.advance_delta != 0;
    }
    return count;
}

typedef struct scale_reads
{
    size_t first, count;
    litryn_layout_unit share;
} scale_reads;

static litryn_layout_unit read_scale(void *user, size_t line)
{
    scale_reads *reads = user;
    if (!reads->count++)
    {
        reads->first = line;
    }
    return reads->share;
}

/* A paragraph justified again after paragraphs that are kept: its records equal a whole build's,
 * and it reads its own scalars alone, however many paragraphs stand before it. The spaces moved
 * are counted with the records, kept with them, and summed. */
static bool kept_before(void)
{
    static const char last[] = "a b  c d longlonglong";
    for (size_t before = 1; before <= 256; before *= 16)
    {
        char text[8192];
        size_t used = 0;
        for (size_t i = 0; i < before; ++i)
        {
            memcpy(text + used, "some words here\n\n", 17);
            used += 17;
        }
        CHECK(sizeof(last) <= sizeof(text) - used);
        memcpy(text + used, last, sizeof(last));
        setup s = {0};
        backend b = {0};
        CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_LTR));
        litryn_line_compose_report c;
        litryn_line_compose_view cv;
        CHECK(compose(&s, &b, 65, &c, &cv));
        const size_t paragraphs = s.tv.paragraph_count;
        CHECK(paragraphs == before + 1 && paragraphs <= 257);
        spacing p = {.stretch = 20, .shrink = 5};
        litryn_justification_request q = {
            .composition = c.result, .policy = space_policy, .policy_user = &p, .keep = true};
        litryn_justification_report whole;
        CHECK(litryn_justification_build(litryn_allocator_system(), &q, &whole) == LITRYN_OK &&
              whole.result);
        litryn_justification_view v;
        CHECK(litryn_justification_get(whole.result, &v) == LITRYN_OK &&
              v.line_count == cv.line_count && whole.work.lines == cv.line_count);
        const litryn_line_compose_take take = whole_paragraphs(&cv, 0, 0, before);
        const litryn_lineflow_paragraph again_at = litryn_line_compose_paragraph_at(&cv, before);
        const litryn_justification_reuse reuse = {
            .previous = whole.result, .takes = &take, .take_count = 1};
        litryn_justification_retain(whole.result);
        litryn_justification_destroy(whole.result);
        q.reuse = &reuse;
        q.keep = false; /* Reuse holds the new lines beside those it kept. */
        if (before == 1)
        {
            /* The first range can already be held when a later allocation fails.
             * Every failure must let go of it and leave the earlier result usable. */
            for (size_t fail = 1;; ++fail)
            {
                test_allocator_state a = {.fail_on_attempt = fail};
                litryn_justification_report trial = {.result = whole.result};
                const litryn_result status =
                    litryn_justification_build(test_allocator_make(&a), &q, &trial);
                if (status == LITRYN_OK)
                {
                    CHECK(trial.result && litryn_justification_keepable(trial.result) &&
                          litryn_justification_equal(trial.result, whole.result));
                    litryn_justification_destroy(trial.result);
                    CHECK(!a.live_count && !a.metadata_error);
                    break;
                }
                CHECK(status == LITRYN_ERROR_OUT_OF_MEMORY && trial.result == whole.result &&
                      !a.live_count && !a.metadata_error);
            }
        }
        scale_reads reads = {0};
        q.scaled_first = read_scale;
        q.scaled_user = &reads;
        litryn_justification_report again;
        CHECK(litryn_justification_build(litryn_allocator_system(), &q, &again) == LITRYN_OK &&
              again.result && litryn_justification_equal(whole.result, again.result));
        CHECK(again.work.kept_lines == again_at.first_line && again.work.kept_ranges == 1 &&
              again.work.lines == again_at.line_count);
        CHECK(reads.first == again_at.first_line && reads.count > 0 &&
              reads.count <= again_at.line_count);
        const size_t moved = litryn_justification_adjusted_spaces(whole.result);
        CHECK(moved && moved == moved_spaces(whole.result) &&
              litryn_justification_adjusted_spaces(again.result) == moved &&
              moved_spaces(again.result) == moved);
        CHECK(again.work.scalars && again.work.scalars < strlen(last));
        litryn_justification_destroy(again.result);
        if (before >= 16)
        {
            /* The same two earlier paragraphs supply two runs at different positions.
             * The gap and the paragraphs after them have to be justified afresh. */
            const litryn_line_compose_take moved_runs[] = {
                whole_paragraphs(&cv, 1, 2, 2), whole_paragraphs(&cv, 5, 2, 2),
                whole_paragraphs(&cv, before, before, 1)};
            litryn_justification_reuse mixed = reuse;
            mixed.takes = moved_runs;
            mixed.take_count = 3;
            q.reuse = &mixed;
            CHECK(litryn_justification_build(litryn_allocator_system(), &q, &again) == LITRYN_OK &&
                  again.result && litryn_justification_equal(whole.result, again.result));
            CHECK(again.work.kept_ranges == 3 &&
                  again.work.kept_lines == 2 * moved_runs[0].lines + again_at.line_count &&
                  again.work.lines == v.line_count - again.work.kept_lines);
            litryn_justification_destroy(again.result);
        }
        reads.share = INT64_MIN;
        q.reuse = NULL;
        CHECK(litryn_justification_build(litryn_allocator_system(), &q, &again) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
        litryn_justification_destroy(whole.result);
        litryn_line_compose_destroy(c.result);
        cleanup(&s);
    }
    return true;
}

/* Paragraphs of the same words in the same many lines, one of which is justified again with lines
 * taken from wherever they stand alike: on either side of it, from an earlier paragraph, from one
 * that took them itself. The records are a whole build's, and it makes the lines not taken and no
 * other, reading their scalars alone. */
static bool kept_beside(void)
{
    enum
    {
        WORDS = 1200,
        PARAGRAPHS = 3
    };

    char text[PARAGRAPHS * (5 * WORDS + 2)];
    size_t used = 0;
    for (size_t p = 0; p < PARAGRAPHS; ++p)
    {
        used += p ? (size_t)snprintf(text + used, sizeof(text) - used, "\n\n") : 0;
        for (size_t i = 0; i < WORDS; ++i)
        {
            used += (size_t)snprintf(text + used, sizeof(text) - used, "%s%.*s", i ? " " : "",
                                     (int)(i % 50 == 20 ? 12 : 1 + i * 7 % 3), "wwwwwwwwwwww");
        }
    }
    CHECK(used < sizeof(text));
    setup s = {0};
    backend b = {0};
    CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_LTR));
    litryn_line_compose_report c;
    litryn_line_compose_view cv;
    CHECK(compose(&s, &b, 95, &c, &cv));
    const size_t lines = cv.line_count / PARAGRAPHS;
    CHECK(cv.paragraph_count == PARAGRAPHS && cv.line_count == PARAGRAPHS * lines &&
          lines > 4 * LITRYN_LINE_ROW);
    spacing p = {.stretch = 20, .shrink = 5};
    scale_reads reads = {0};
    litryn_justification_request q = {.composition = c.result,
                                      .policy = space_policy,
                                      .policy_user = &p,
                                      .scaled_first = read_scale,
                                      .scaled_user = &reads,
                                      .keep = true};
    litryn_justification_report whole;
    CHECK(litryn_justification_build(litryn_allocator_system(), &q, &whole) == LITRYN_OK &&
          whole.result);
    const size_t moved = litryn_justification_adjusted_spaces(whole.result);
    const size_t overfull = whole.work.overfull_lines;
    CHECK(moved && overfull);
    litryn_justification_result *last = whole.result;
    litryn_justification_retain(last);
    for (size_t at = 0; at <= lines; at += at < 3 || at + 3 >= lines ? 1 : 37)
    {
        /* The second paragraph's `made` lines from `at` on, the ones before them its own and the
         * ones after them the first's or its own. */
        const size_t made = at < lines ? 1 + at % 3 : 0;
        const size_t past = at + made < lines ? at + made : lines;
        const bool other = at % 2;
        litryn_line_compose_take takes[4];
        size_t count = 0;
        takes[count++] = whole_paragraphs(&cv, 0, 0, 1);
        if (at)
        {
            takes[count++] = (litryn_line_compose_take){
                .paragraph = 1, .earlier = 1, .line = lines, .earlier_line = lines, .lines = at};
        }
        if (past < lines)
        {
            takes[count++] = (litryn_line_compose_take){.paragraph = 1,
                                                        .earlier = other ? 0 : 1,
                                                        .line = lines + past,
                                                        .earlier_line = (other ? 0 : lines) + past,
                                                        .lines = lines - past};
        }
        takes[count++] = whole_paragraphs(&cv, 2, at % 3, 1);
        const litryn_justification_reuse reuse = {
            .previous = last, .takes = takes, .take_count = count};
        q.reuse = &reuse;
        reads = (scale_reads){0};
        litryn_justification_report again;
        CHECK(litryn_justification_build(litryn_allocator_system(), &q, &again) == LITRYN_OK &&
              again.result);
        CHECK(litryn_justification_equal(again.result, whole.result) &&
              litryn_justification_adjusted_spaces(again.result) == moved &&
              moved_spaces(again.result) == moved);
        CHECK(again.work.lines == past - at && again.work.kept_lines == 3 * lines - (past - at));
        CHECK(again.work.scalars <= 40 * (past - at));
        CHECK(reads.count <= past - at && (!reads.count || reads.first >= lines + at));
        litryn_justification_view v;
        CHECK(litryn_justification_get(again.result, &v) == LITRYN_OK);
        litryn_justification_reader reader = {.view = &v};
        size_t wide = 0;
        for (size_t i = v.line_count; i--;)
        {
            const litryn_justification_line l = litryn_justification_line_at(&reader, i);
            CHECK(l.input_line == i);
            wide += l.overfull;
        }
        CHECK(wide == overfull);
        litryn_justification_destroy(last);
        last = again.result;
    }
    litryn_justification_destroy(last);
    litryn_justification_destroy(whole.result);
    litryn_line_compose_destroy(c.result);
    cleanup(&s);
    return true;
}

/* A kept result holds memory in proportion to its records and in few allocations: one line, as a
 * page's header is, takes no block made for a chapter's lines. */
static bool kept_in_proportion(void)
{
    static const char paragraph[] = "some words here\n\n";
    for (size_t paragraphs = 1; paragraphs <= 256; paragraphs *= 256)
    {
        char text[256 * sizeof(paragraph)];
        for (size_t i = 0; i < paragraphs; ++i)
        {
            memcpy(text + i * (sizeof(paragraph) - 1), paragraph, sizeof(paragraph));
        }
        setup s = {0};
        backend b = {0};
        CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_LTR));
        litryn_line_compose_report c;
        litryn_line_compose_view cv;
        CHECK(compose(&s, &b, 65, &c, &cv));
        spacing p = {.stretch = 20, .shrink = 5};
        const litryn_justification_request q = {
            .composition = c.result, .policy = space_policy, .policy_user = &p, .keep = true};
        test_allocator_state a = {0};
        litryn_justification_report r;
        litryn_justification_view v;
        CHECK(litryn_justification_build(test_allocator_make(&a), &q, &r) == LITRYN_OK &&
              r.result && litryn_justification_get(r.result, &v) == LITRYN_OK);
        CHECK(v.line_count >= paragraphs);
        const size_t records = v.line_count * sizeof(litryn_justification_line) +
                               v.opportunity_count * sizeof(litryn_spacing_opportunity) +
                               v.adjustment_count * sizeof(litryn_spacing_adjustment);
        CHECK(a.live_bytes <= 1024 + records + 20 * v.line_count &&
              a.live_count <= 5 + (v.line_count + LITRYN_LINE_ROW - 1) / LITRYN_LINE_ROW);
        litryn_justification_destroy(r.result);
        CHECK(!a.live_count && !a.metadata_error);
        litryn_line_compose_destroy(c.result);
        cleanup(&s);
    }
    return true;
}

/* A maths cluster's spaces (LANGUAGE "Maths"): their capacity each rounded once and summed, and a
 * justified line's change to them split in proportion, cumulatively, rounded down, the last
 * shift the whole change; refused past their capacity. */
static bool math_glue_split(void)
{
    /* A glyph, a space, two glyphs, a space, a glyph: segments 0, 1, 1, 2 (flags on the glyphs
     * are the reader's concern; the spaces are what count). At 1000 units per em and a size of
     * one inch, a grid unit is 2^32 / 6,400,000 layout units. */
    const litryn_typesetting_glyph g[] = {
        {.flags = LITRYN_TYPESETTING_GLYPH_MATH},
        {.flags = LITRYN_TYPESETTING_GLYPH_MATH},
        {.x_offset = 711111, .y_offset = 1422222, .flags = LITRYN_TYPESETTING_GLYPH_MATH_GLUE},
        {.x_offset = 1777777, .y_offset = 0, .flags = LITRYN_TYPESETTING_GLYPH_MATH_GLUE}};
    const litryn_layout_unit inch = LITRYN_LAYOUT_ONE_INCH;
    litryn_layout_unit stretch;
    litryn_layout_unit shrink;
    litryn_layout_unit out;
    CHECK(litryn_math_glue_capacity(g, 4, inch, 1000, &stretch, &shrink) == LITRYN_OK);
    /* 711111/6400000 and 1777777/6400000 of an inch, each rounded once. */
    CHECK(stretch == 477218514 + 1193045949 && shrink == 954437028);
    CHECK(litryn_math_glue_shift(g, 4, inch, 1000, 1000, 0, &out) == LITRYN_OK && out == 0);
    CHECK(litryn_math_glue_shift(g, 4, inch, 1000, 1000, 1, &out) == LITRYN_OK &&
          out == (litryn_layout_unit)(1000 * (litryn_u64)477218514 / (litryn_u64)stretch));
    CHECK(litryn_math_glue_shift(g, 4, inch, 1000, 1000, 2, &out) == LITRYN_OK && out == 1000);
    /* Shrinking: only the medium space shrinks, so it takes all of it. */
    CHECK(litryn_math_glue_shift(g, 4, inch, 1000, -1000, 1, &out) == LITRYN_OK && out == -1000);
    CHECK(litryn_math_glue_shift(g, 4, inch, 1000, -1000, 2, &out) == LITRYN_OK && out == -1000);
    CHECK(litryn_math_glue_shift(g, 4, inch, 1000, stretch + 1, 2, &out) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_math_glue_shift(g, 4, inch, 1000, -shrink - 1, 1, &out) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    return true;
}

int main(void)
{
    if (!ratio() || !basics() || !transformed() || !suppression() || !controls() ||
        !bidi_fragments() || !varied_runs() || !failures() || !locality() || !kept_before() ||
        !kept_beside() || !kept_in_proportion() || !math_glue_split())
    {
        return 1;
    }
    printf("justification suite fingerprint=%016llx\n", (unsigned long long)suite_fingerprint);
    puts("PASS justification exact spacing, suppression, bidi, transformed provenance, "
         "allocation/locality");
    return 0;
}
