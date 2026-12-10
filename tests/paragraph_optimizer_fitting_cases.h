#ifdef LITRYN_TEST_PROSE_FITTING
#include "composition_policy.h"
#endif
/* Independent optical callback with the product's individual-glyph guard. */
static litryn_result guarded_fitting(void *user, const litryn_optical_fitting_request *q,
                                     litryn_optical_fitting_allowance *out)
{
    (void)user;
    const litryn_line_compose_view *v = q->composition;
    const litryn_line_compose_line *line = &v->lines[q->line];
    *out = (litryn_optical_fitting_allowance){.justify = true};
    for (size_t i = 0; i < line->visual_cluster_count; ++i)
    {
        size_t ci = v->visual_clusters[line->first_visual_cluster + i].cluster;
        if (ci >= q->first_suppressed && ci < q->after_suppressed)
            continue;
        const litryn_line_compose_cluster *c = &v->clusters[ci];
        if (!i && c->display_length == 1 && v->display_utf8[c->display_start] == '(')
            out->left = 1;
        out->right =
            (c->display_length == 1 && v->display_utf8[c->display_start] == '.') ||
                    (c->display_length == 3 && !memcmp(v->display_utf8 + c->display_start, "‐", 3))
                ? 1
                : 0;
    }
    if (out->left || out->right)
        for (size_t i = 0; i < line->run_count; ++i)
        {
            const litryn_line_compose_run *r = &v->runs[line->first_run + i];
            for (size_t j = 0; j < r->glyph_count; ++j)
                if (v->glyphs[r->first_glyph + j].x_advance < 0)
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

static bool fitting_backtracking(void)
{
    const char *texts[] = {"a b. c d e f g", "a b. c d e f g", "(a abcdefgh. zz",
                           "aa abcdefgh. zz"};
    const litryn_u32 scalars[] = {'a', ' ', 0x2010, 'd'};
    for (unsigned fixture_index = 0; fixture_index < 4; ++fixture_index)
        for (unsigned mode = 0; mode < 2; ++mode)
        {
            setup s = {0};
            backend b = {.concat = true,
                         .backtracking_scalar = scalars[fixture_index],
                         .backtracking_patch_only = fixture_index >= 2};
            spacing p = {0};
            CHECK(prepare(&s, texts[fixture_index], 0, &b, LITRYN_TYPESETTING_AUTO));
            if (!fixture_index)
                CHECK(s.tv.clusters[0].glyph_count == 2 && s.tv.glyphs[0].x_advance == 20 &&
                      s.tv.glyphs[1].x_advance == -5);
            language l = {0};
            if (fixture_index >= 2)
                l = (language){.words = {3}, .lengths = {8}, .boundaries = {6}, .count = 1};
            litryn_hyphenation_result *h;
            CHECK(hyphenate(&s, &l, &h));
            litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, 20);
            q.selection =
                mode ? LITRYN_PARAGRAPH_SELECTION_FIT_FIRST : LITRYN_PARAGRAPH_SELECTION_SCORE_ONLY;
            q.fitting = guarded_fitting;
            litryn_paragraph_interactive_options options = {.spacing_intrinsic = intrinsic,
                                                            .spacing_intrinsic_user = &p,
                                                            .discretionary_intrinsic =
                                                                certify_bounded,
                                                            .discretionary_intrinsic_user = &b,
                                                            .fitting_intrinsic = guarded_intrinsic};
#ifdef LITRYN_TEST_PROSE_FITTING
            litryn_composition_spec product = litryn_composition_defaults();
            product.justify = true;
            q.fitting = litryn_prose_fitting;
            q.fitting_user = &product;
            options.fitting_intrinsic = litryn_prose_fitting_intrinsic;
            options.fitting_intrinsic_user = &product;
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
                printf("nonbacktracking fixture=%u mode=%u interactive=%u status=%d\n",
                       fixture_index, mode, interactive, status);
                CHECK(status == LITRYN_ERROR_INVALID_ARGUMENT &&
                      !memcmp(&result, &sentinel, sizeof(result)) && !a.live_count &&
                      !a.metadata_error);
            }
            litryn_hyphenation_destroy(h);
            cleanup(&s);
        }
    return true;
}
