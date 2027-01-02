#ifdef LITRYN_TEST_PROSE_FITTING
#include "composition_policy.h"
#endif
/* Independent optical callback with the product's individual-glyph guard. */
static litryn_result guarded_fitting(void *user, const litryn_optical_fitting_request *q,
                                     litryn_optical_fitting_allowance *out)
{
    (void)user;
    const litryn_line_compose_view *v = q->composition;
    const litryn_line_compose_line line_at = litryn_line_compose_line_at(v, q->line);
    const litryn_line_compose_line *line = &line_at;
    *out = (litryn_optical_fitting_allowance){.justify = true};
    for (size_t i = 0; i < line->visual_cluster_count; ++i)
    {
        size_t ci = litryn_line_compose_visual_at(v, line->first_visual_cluster + i);
        if (ci >= q->first_suppressed && ci < q->after_suppressed)
            continue;
        const litryn_line_compose_cluster cluster = litryn_line_compose_cluster_at(v, ci);
        const litryn_line_compose_cluster *c = &cluster;
        const unsigned char *text = litryn_line_compose_text(v, c->display_start);
        if (!i && c->display_length == 1 && text[0] == '(')
            out->left = 1;
        out->right = (c->display_length == 1 && text[0] == '.') ||
                             (c->display_length == 3 && !memcmp(text, "‐", 3))
                         ? 1
                         : 0;
    }
    if (out->left || out->right)
        for (size_t i = 0; i < line->run_count; ++i)
        {
            const litryn_line_compose_run_ref r =
                litryn_line_compose_run_at(v, line->first_run + i);
            const litryn_glyph_span glyphs = litryn_line_compose_glyphs(v, r.first_glyph);
            for (size_t j = 0; j < r.record->glyph_count; ++j)
                if (litryn_glyph_span_at(&glyphs, j).x_advance < 0)
                    return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    return LITRYN_OK;
}

static litryn_result guarded_intrinsic(void *user, const litryn_fitting_intrinsic_request *q,
                                       litryn_fitting_intrinsic_certificate *out)
{
    (void)user;
    *out =
        (litryn_fitting_intrinsic_certificate){.certified = true, .allowance = {.justify = true}};
    out->allowance.left =
        !q->empty && q->left.display_length == 1 && q->left.display_utf8[0] == '(' ? 1 : 0;
    out->allowance.right =
        !q->empty && ((q->right.display_length == 1 && q->right.display_utf8[0] == '.') ||
                      (q->right.display_length == 3 && !memcmp(q->right.display_utf8, "‐", 3)))
            ? 1
            : 0;
    return LITRYN_OK;
}

/* What a cluster hangs at an edge, by its text, its direction and the side, and no more than it is
 * wide: a policy that tells a line's edge from its neighbours, as a table of amounts for any letter
 * may. */
static litryn_layout_unit edge_hang(const unsigned char *text, size_t length, unsigned level,
                                    bool right, int64_t advance)
{
    const bool invisible = length == 2 && text[0] == 0xc2 && text[1] == 0xad;
    uint64_t h = hash_value(UINT64_C(14695981039346656037), (level & 1) * 2 + right);
    for (size_t i = 0; i < length; ++i)
    {
        h = hash_value(h, text[i]);
    }
    const litryn_layout_unit hang = invisible ? 0 : (litryn_layout_unit)((h >> 32) % 3);
    return hang < advance ? hang : advance > 0 ? advance : 0;
}

/* A line with a glyph that goes back hangs nothing: what its edges may hang is certified only of
 * pens that go forward, as the product's policy has it. */
static litryn_result edge_fitting(void *user, const litryn_optical_fitting_request *q,
                                  litryn_optical_fitting_allowance *out)
{
    (void)user;
    const litryn_line_compose_view *v = q->composition;
    const litryn_line_compose_line line = litryn_line_compose_line_at(v, q->line);
    *out = (litryn_optical_fitting_allowance){.justify = true};
    bool any = false;
    bool back = false;
    for (size_t i = 0; i < line.visual_cluster_count; ++i)
    {
        const size_t ci = litryn_line_compose_visual_at(v, line.first_visual_cluster + i);
        const litryn_line_compose_cluster c = litryn_line_compose_cluster_at(v, ci);
        if ((ci >= q->first_suppressed && ci < q->after_suppressed) || !c.display_length)
        {
            continue;
        }
        const unsigned char *text = litryn_line_compose_text(v, c.display_start);
        const unsigned level = litryn_line_compose_run_at(v, c.run).record->level;
        int64_t advance = 0;
        for (size_t g = 0; g < c.glyph_count; ++g)
        {
            const int64_t a = litryn_line_compose_glyph_at(v, c.first_glyph + g).x_advance;
            advance += a;
            back = back || a < 0;
        }
        out->left = any ? out->left : edge_hang(text, c.display_length, level, false, advance);
        out->right = edge_hang(text, c.display_length, level, true, advance);
        any = true;
    }
    if (back)
    {
        out->left = out->right = 0;
    }
    return LITRYN_OK;
}

static litryn_result edge_intrinsic(void *user, const litryn_fitting_intrinsic_request *q,
                                    litryn_fitting_intrinsic_certificate *out)
{
    (void)user;
    *out =
        (litryn_fitting_intrinsic_certificate){.certified = true, .allowance = {.justify = true}};
    if (!q->empty)
    {
        out->allowance.left = edge_hang(q->left.display_utf8, q->left.display_length,
                                        q->left.final_level, false, q->left.design_advance);
        out->allowance.right = edge_hang(q->right.display_utf8, q->right.display_length,
                                         q->right.final_level, true, q->right.design_advance);
    }
    return LITRYN_OK;
}

static bool fitting_backtracking(void)
{
    const char *texts[] = {"a b. c d e f g", "a b. c d e f g", "(a abcdefgh. zz",
                           "aa abcdefgh. zz"};
    const litryn_u32 scalars[] = {'a', ' ', 0x2010, 'd'};
    for (unsigned fixture_index = 0; fixture_index < 4; ++fixture_index)
    {
        setup s = {0};
        backend b = {.concat = true,
                     .backtracking_scalar = scalars[fixture_index],
                     .backtracking_patch_only = fixture_index >= 2};
        spacing p = {0};
        CHECK(prepare(&s, texts[fixture_index], 0, &b, LITRYN_TYPESETTING_AUTO));
        if (!fixture_index)
            CHECK(litryn_typesetting_cluster_at(&s.tv, 0).glyph_count == 2 &&
                  litryn_typesetting_glyph_at(&s.tv, 0).x_advance == 20 &&
                  litryn_typesetting_glyph_at(&s.tv, 1).x_advance == -5);
        language l = {0};
        if (fixture_index >= 2)
            l = (language){.words = {3}, .lengths = {8}, .boundaries = {6}, .count = 1};
        CHECK(hyphenate(&s, &l));
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, 20);
        q.fitting = guarded_fitting;
        litryn_paragraph_interactive_options options = {.spacing_intrinsic = intrinsic,
                                                        .spacing_intrinsic_user = &p,
                                                        .discretionary_intrinsic = certify_bounded,
                                                        .discretionary_intrinsic_user = &b,
                                                        .fitting_intrinsic = guarded_intrinsic};
#ifdef LITRYN_TEST_PROSE_FITTING
        litryn_composition_spec product = litryn_composition_defaults();
        product.justify = true;
        litryn_prose_margins margins = {.spec = &product};
        q.fitting = litryn_prose_fitting;
        q.fitting_user = &margins;
        options.fitting_intrinsic = litryn_prose_fitting_intrinsic;
        options.fitting_intrinsic_user = &margins;
#endif
        litryn_paragraph_optimizer_report sentinel;
        memset(&sentinel, 0xa5, sizeof(sentinel));
        for (unsigned interactive = 0; interactive < 2; ++interactive)
        {
            test_allocator_state a = {0};
            litryn_paragraph_optimizer_report result = sentinel;
            litryn_result status =
                interactive
                    ? litryn_paragraph_optimizer_build_interactive(test_allocator_make(&a), &q,
                                                                   &options, &result)
                    : litryn_paragraph_optimizer_build(test_allocator_make(&a), &q, &result);
            printf("nonbacktracking fixture=%u interactive=%u status=%d\n", fixture_index,
                   interactive, status);
            CHECK(status == LITRYN_ERROR_INVALID_ARGUMENT &&
                  !memcmp(&result, &sentinel, sizeof(result)) && !a.live_count &&
                  !a.metadata_error);
        }
        cleanup(&s);
    }
    return true;
}
