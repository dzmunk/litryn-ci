#include "math_layout.h"
#include "math_mathml.h"
#include "math_parse.h"
#include "test.h"

#include <string.h>

/* Maths notation (LANGUAGE §12): the closed TeX subset into atoms, every refusal located. */

static litryn_math_tree parse_ok(const char *text, bool display)
{
    litryn_math_tree tree;
    litryn_math_parse_report report;
    CHECK(litryn_math_parse(litryn_allocator_system(), (const unsigned char *)text, strlen(text),
                            display, &tree, &report) == LITRYN_OK);
    if (report.problem != LITRYN_MATH_PARSED)
    {
        fprintf(stderr, "refused %s at %zu+%zu: %s\n", text, report.start, report.length,
                report.message);
    }
    CHECK(report.problem == LITRYN_MATH_PARSED && tree.nodes);
    return tree;
}

static void refused(const char *text, bool display, litryn_math_problem problem, size_t start,
                    size_t length)
{
    litryn_math_tree tree;
    litryn_math_parse_report report;
    CHECK(litryn_math_parse(litryn_allocator_system(), (const unsigned char *)text, strlen(text),
                            display, &tree, &report) == LITRYN_OK);
    if (report.problem != problem || report.start != start || report.length != length)
    {
        fprintf(stderr, "%s: problem %d at %zu+%zu (%s)\n", text, (int)report.problem, report.start,
                report.length, report.message ? report.message : "");
    }
    CHECK(report.problem == problem && report.start == start && report.length == length);
    CHECK(report.message && !tree.nodes && !tree.items);
}

static const litryn_math_node *root_item(const litryn_math_tree *t, size_t i)
{
    const litryn_math_node *root = &t->nodes[t->root];
    CHECK(root->kind == LITRYN_MATH_LIST && i < root->count);
    return &t->nodes[t->items[root->first + i]];
}

static size_t root_count(const litryn_math_tree *t)
{
    return t->nodes[t->root].count;
}

static void parse_atoms(void)
{
    litryn_math_tree t = parse_ok("a^2 + b^2 = c^2", false);
    CHECK(root_count(&t) == 5);
    const litryn_math_node *a = root_item(&t, 0);
    CHECK(a->kind == LITRYN_MATH_SCRIPTS && a->sup != LITRYN_MATH_NONE &&
          a->sub == LITRYN_MATH_NONE && a->start == 0 && a->length == 3);
    CHECK(t.nodes[a->a[0]].kind == LITRYN_MATH_CHAR && t.nodes[a->a[0]].codepoint == 0x1D44E);
    CHECK(t.nodes[a->sup].codepoint == '2');
    CHECK(root_item(&t, 1)->atom == LITRYN_MATH_BIN && root_item(&t, 1)->codepoint == '+');
    CHECK(root_item(&t, 3)->atom == LITRYN_MATH_REL && root_item(&t, 3)->start == 10);
    litryn_math_tree_destroy(&t);

    /* Letters in math italic, h outside the block; digits, \mathrm and \mathbf. */
    t = parse_ok("h x - 1 \\mathrm{d}x \\mathbf{v2}", false);
    CHECK(root_item(&t, 0)->codepoint == 0x210E && root_item(&t, 1)->codepoint == 0x1D465);
    CHECK(root_item(&t, 2)->codepoint == 0x2212 && root_item(&t, 2)->atom == LITRYN_MATH_BIN);
    CHECK(root_item(&t, 3)->codepoint == '1');
    const litryn_math_node *rm = root_item(&t, 4);
    CHECK(rm->kind == LITRYN_MATH_LIST && rm->count == 1 &&
          t.nodes[t.items[rm->first]].codepoint == 'd');
    const litryn_math_node *bf = root_item(&t, 6);
    CHECK(bf->count == 2 && t.nodes[t.items[bf->first]].codepoint == 0x1D42F &&
          t.nodes[t.items[bf->first + 1]].codepoint == 0x1D7D0);
    litryn_math_tree_destroy(&t);

    /* Greek: lowercase italic, uppercase upright; symbols and their classes. */
    t = parse_ok("\\alpha\\Omega\\varphi\\le\\pm\\infty,", false);
    CHECK(root_item(&t, 0)->codepoint == 0x1D6FC && root_item(&t, 1)->codepoint == 0x3A9);
    CHECK(root_item(&t, 2)->codepoint == 0x1D711);
    CHECK(root_item(&t, 3)->atom == LITRYN_MATH_REL && root_item(&t, 4)->atom == LITRYN_MATH_BIN);
    CHECK(root_item(&t, 5)->codepoint == 0x221E && root_item(&t, 6)->atom == LITRYN_MATH_PUNCT);
    litryn_math_tree_destroy(&t);
}

static void parse_forms(void)
{
    litryn_math_tree t = parse_ok("\\frac{1}{2}\\frac12\\sqrt[3]{x}\\binom n k", false);
    CHECK(root_count(&t) == 4);
    const litryn_math_node *f = root_item(&t, 0);
    CHECK(f->kind == LITRYN_MATH_FRACTION && !f->binom && f->length == 11);
    CHECK(t.nodes[f->a[0]].kind == LITRYN_MATH_LIST && t.nodes[f->a[1]].kind == LITRYN_MATH_LIST);
    const litryn_math_node *g = root_item(&t, 1);
    CHECK(t.nodes[g->a[0]].codepoint == '1' && t.nodes[g->a[1]].codepoint == '2');
    const litryn_math_node *r = root_item(&t, 2);
    CHECK(r->kind == LITRYN_MATH_RADICAL && r->a[1] != LITRYN_MATH_NONE);
    CHECK(root_item(&t, 3)->binom && root_item(&t, 3)->atom == LITRYN_MATH_INNER);
    litryn_math_tree_destroy(&t);

    t = parse_ok("\\sum_{i=1}^n i \\int\\limits_0^1 \\lim_{x\\to 0} \\sin x", false);
    const litryn_math_node *sum = root_item(&t, 0);
    CHECK(sum->kind == LITRYN_MATH_SCRIPTS && sum->atom == LITRYN_MATH_OP);
    CHECK(t.nodes[sum->a[0]].kind == LITRYN_MATH_LARGE && t.nodes[sum->a[0]].limits);
    const litryn_math_node *in = root_item(&t, 2);
    CHECK(t.nodes[in->a[0]].codepoint == 0x222B && t.nodes[in->a[0]].limits);
    const litryn_math_node *lim = root_item(&t, 3);
    CHECK(t.nodes[lim->a[0]].kind == LITRYN_MATH_TEXT && t.nodes[lim->a[0]].limits &&
          t.nodes[lim->a[0]].text_length == 3);
    const litryn_math_node *sin = root_item(&t, 4);
    CHECK(sin->kind == LITRYN_MATH_TEXT && !sin->limits && sin->atom == LITRYN_MATH_OP);
    litryn_math_tree_destroy(&t);

    t = parse_ok("\\text{if } x \\hat{a}\\vec v \\left( \\frac a b \\right] f''", false);
    CHECK(root_item(&t, 0)->kind == LITRYN_MATH_TEXT && root_item(&t, 0)->text_start == 6 &&
          root_item(&t, 0)->text_length == 3);
    CHECK(root_item(&t, 2)->kind == LITRYN_MATH_ACCENT && root_item(&t, 2)->codepoint == 0x302);
    CHECK(root_item(&t, 3)->codepoint == 0x20D7);
    const litryn_math_node *fence = root_item(&t, 4);
    CHECK(fence->kind == LITRYN_MATH_FENCED && fence->codepoint == '(' && fence->right == ']');
    const litryn_math_node *prime = root_item(&t, 5);
    CHECK(prime->kind == LITRYN_MATH_SCRIPTS && t.nodes[prime->sup].kind == LITRYN_MATH_LIST &&
          t.nodes[t.items[t.nodes[prime->sup].first]].codepoint == 0x2033);
    litryn_math_tree_destroy(&t);

    t = parse_ok("\\begin{pmatrix} a & b \\\\ c & d \\\\ \\end{pmatrix}", false);
    const litryn_math_node *m = root_item(&t, 0);
    CHECK(m->kind == LITRYN_MATH_MATRIX && m->codepoint == '(' && m->right == ')');
    const litryn_math_node *rows = &t.nodes[m->a[0]];
    CHECK(rows->count == 2 && t.nodes[t.items[rows->first]].count == 2);
    litryn_math_tree_destroy(&t);

    /* An equation's lines and alignment at its top level. */
    t = parse_ok("x &= 1 \\\\ y &= 2", true);
    CHECK(root_count(&t) == 9 && root_item(&t, 1)->kind == LITRYN_MATH_ALIGN &&
          root_item(&t, 4)->kind == LITRYN_MATH_NEWLINE && root_item(&t, 4)->start == 7);
    litryn_math_tree_destroy(&t);

    /* Spaces: \, \; \quad and ~. */
    t = parse_ok("a\\,b\\;c\\quad d~e\\!f", false);
    CHECK(root_item(&t, 1)->mu == 3 && root_item(&t, 3)->mu == 5 && root_item(&t, 5)->mu == 18 &&
          root_item(&t, 7)->kind == LITRYN_MATH_SPACE && root_item(&t, 9)->mu == -3);
    litryn_math_tree_destroy(&t);

    /* White space sets nothing, the characters that end a line of text among it. */
    t = parse_ok("a\t\xe2\x80\xa8^\xe2\x80\xa9{\xc2\x85"
                 "2}\n",
                 false);
    CHECK(root_count(&t) == 1 && root_item(&t, 0)->kind == LITRYN_MATH_SCRIPTS);
    litryn_math_tree_destroy(&t);

    t = parse_ok("", false);
    CHECK(root_count(&t) == 0);
    litryn_math_tree_destroy(&t);
}

static void parse_refusals(void)
{
    /* Unknown names (3150), located at the name; Litryn commands are unknown inside maths. */
    refused("a + \\foo{b}", false, LITRYN_MATH_UNKNOWN_NAME, 4, 4);
    refused("\\strong{x}", false, LITRYN_MATH_UNKNOWN_NAME, 0, 7);
    refused("\\begin{cases} a \\end{cases}", false, LITRYN_MATH_UNKNOWN_NAME, 7, 5);
    refused("\\left\\foo x \\right)", false, LITRYN_MATH_UNKNOWN_NAME, 5, 4);
    /* Malformed (3151). */
    refused("\\frac{a}", false, LITRYN_MATH_MALFORMED, 0, 5);
    refused("x^", false, LITRYN_MATH_MALFORMED, 1, 1);
    refused("{a", false, LITRYN_MATH_MALFORMED, 0, 1);
    refused("a}", false, LITRYN_MATH_MALFORMED, 1, 1);
    refused("\\left( x", false, LITRYN_MATH_MALFORMED, 0, 5);
    refused("x \\right)", false, LITRYN_MATH_MALFORMED, 2, 6);
    refused("\\end{pmatrix}", false, LITRYN_MATH_MALFORMED, 0, 4);
    refused("\\begin{pmatrix} a \\end{bmatrix}", false, LITRYN_MATH_MALFORMED, 18, 13);
    refused("\\begin{bmatrix} a", false, LITRYN_MATH_MALFORMED, 0, 15);
    refused("x^a^b", false, LITRYN_MATH_MALFORMED, 3, 1);
    refused("x_a_b", false, LITRYN_MATH_MALFORMED, 3, 1);
    refused("\\sqrt[3 x", false, LITRYN_MATH_MALFORMED, 5, 1);
    refused("\\text x", false, LITRYN_MATH_MALFORMED, 0, 5);
    refused("a # b", false, LITRYN_MATH_MALFORMED, 2, 1);
    refused("\\limits", false, LITRYN_MATH_MALFORMED, 0, 7);
    refused("x\\limits", false, LITRYN_MATH_MALFORMED, 1, 7);
    /* Bytes that are not text (3380), the first run of them, wherever they stand. */
    refused("a\xff", false, LITRYN_MATH_NOT_TEXT, 1, 1);
    refused("a\xe9\x01 \x02", false, LITRYN_MATH_NOT_TEXT, 1, 2);
    refused("\\frac{a} \\text{b\xe9"
            "c}",
            false, LITRYN_MATH_NOT_TEXT, 16, 1);
    /* Alignment outside an equation (3152), and inside one away from its top level. */
    refused("a & b", false, LITRYN_MATH_ALIGNMENT, 2, 1);
    refused("a \\\\ b", false, LITRYN_MATH_ALIGNMENT, 2, 2);
    refused("{a & b}", true, LITRYN_MATH_ALIGNMENT, 3, 1);
    /* Nesting is bounded where it passes the bound. */
    char deep[2 * LITRYN_MATH_DEPTH + 8];
    size_t n = 0;
    for (unsigned i = 0; i <= LITRYN_MATH_DEPTH; ++i)
    {
        deep[n++] = '{';
    }
    deep[n++] = 'x';
    for (unsigned i = 0; i <= LITRYN_MATH_DEPTH; ++i)
    {
        deep[n++] = '}';
    }
    deep[n] = 0;
    refused(deep, false, LITRYN_MATH_NESTED, LITRYN_MATH_DEPTH, 1);
}

/* Every allocation may fail: the parse reports it, leaving nothing behind. */
static void parse_allocation_failure(void)
{
    static const char text[] = "\\sum_{i=1}^n \\frac{\\alpha_i}{\\sqrt{x^2+1}} "
                               "\\begin{bmatrix} a & b \\\\ c & d \\end{bmatrix}";
    for (size_t fail = 1;; ++fail)
    {
        test_allocator_state state = {.fail_on_attempt = fail};
        litryn_math_tree tree;
        litryn_math_parse_report report;
        const litryn_result r =
            litryn_math_parse(test_allocator_make(&state), (const unsigned char *)text,
                              sizeof(text) - 1, false, &tree, &report);
        if (r == LITRYN_OK)
        {
            CHECK(report.problem == LITRYN_MATH_PARSED);
            litryn_math_tree_destroy(&tree);
            CHECK(state.live_count == 0);
            break;
        }
        CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY && !tree.nodes && state.live_count == 0);
    }
}

/* An oracle face: every glyph a 500-unit box from -200 to 700, italic letters with a 50-unit
 * correction, no variants, round constants. Positions below are TeX's rules worked by hand. */
static litryn_result fake_glyph(void *user, litryn_u32 codepoint, litryn_u32 *glyph, bool *found)
{
    (void)user;
    *glyph = codepoint;
    *found = codepoint != 0x2603; /* No snowman. */
    return LITRYN_OK;
}

static litryn_result fake_info(void *user, litryn_u32 glyph, litryn_math_glyph_info *out)
{
    (void)user;
    *out = (litryn_math_glyph_info){.advance = 500,
                                    .x_min = 0,
                                    .x_max = 500,
                                    .y_min = -200,
                                    .y_max = 700,
                                    .italic = glyph >= 0x1D400 ? 50 : 0,
                                    .accent = 250,
                                    .has_accent = true};
    return LITRYN_OK;
}

static litryn_result fake_variants(void *user, litryn_u32 glyph, bool vertical,
                                   litryn_math_variant out[LITRYN_MATH_VARIANTS], size_t *count)
{
    (void)user;
    (void)glyph;
    (void)vertical;
    (void)out;
    *count = 0;
    return LITRYN_OK;
}

static litryn_result fake_assembly(void *user, litryn_u32 glyph, bool vertical,
                                   litryn_math_part out[LITRYN_MATH_PARTS], size_t *count)
{
    (void)user;
    (void)glyph;
    (void)vertical;
    (void)out;
    *count = 0;
    return LITRYN_OK;
}

static litryn_math_face fake_face(void)
{
    litryn_math_face f = {.units_per_em = 1000,
                          .glyph = fake_glyph,
                          .info = fake_info,
                          .variants = fake_variants,
                          .assembly = fake_assembly};
    f.constants[LITRYN_MATH_SCRIPT_PERCENT] = 70;
    f.constants[LITRYN_MATH_SCRIPT_SCRIPT_PERCENT] = 50;
    f.constants[LITRYN_MATH_AXIS_HEIGHT] = 250;
    f.constants[LITRYN_MATH_SUPERSCRIPT_SHIFT_UP] = 400;
    f.constants[LITRYN_MATH_SUPERSCRIPT_SHIFT_UP_CRAMPED] = 300;
    f.constants[LITRYN_MATH_SUPERSCRIPT_BOTTOM_MIN] = 100;
    f.constants[LITRYN_MATH_SUPERSCRIPT_BASELINE_DROP_MAX] = 300;
    f.constants[LITRYN_MATH_SUBSCRIPT_SHIFT_DOWN] = 200;
    f.constants[LITRYN_MATH_SUBSCRIPT_TOP_MAX] = 400;
    f.constants[LITRYN_MATH_SUB_SUPERSCRIPT_GAP_MIN] = 160;
    f.constants[LITRYN_MATH_SUPERSCRIPT_BOTTOM_MAX_WITH_SUBSCRIPT] = 300;
    f.constants[LITRYN_MATH_SPACE_AFTER_SCRIPT] = 40;
    f.constants[LITRYN_MATH_FRACTION_NUMERATOR_DISPLAY_STYLE_SHIFT_UP] = 650;
    f.constants[LITRYN_MATH_FRACTION_DENOMINATOR_DISPLAY_STYLE_SHIFT_DOWN] = 700;
    f.constants[LITRYN_MATH_FRACTION_NUM_DISPLAY_STYLE_GAP_MIN] = 120;
    f.constants[LITRYN_MATH_FRACTION_DENOM_DISPLAY_STYLE_GAP_MIN] = 120;
    f.constants[LITRYN_MATH_FRACTION_RULE_THICKNESS] = 60;
    f.constants[LITRYN_MATH_RADICAL_VERTICAL_GAP] = 50;
    f.constants[LITRYN_MATH_RADICAL_RULE_THICKNESS] = 60;
    f.constants[LITRYN_MATH_RADICAL_EXTRA_ASCENDER] = 60;
    f.constants[LITRYN_MATH_DISPLAY_OPERATOR_MIN_HEIGHT] = 1300;
    f.constants[LITRYN_MATH_UPPER_LIMIT_GAP_MIN] = 100;
    f.constants[LITRYN_MATH_UPPER_LIMIT_BASELINE_RISE_MIN] = 300;
    f.constants[LITRYN_MATH_LOWER_LIMIT_GAP_MIN] = 100;
    f.constants[LITRYN_MATH_LOWER_LIMIT_BASELINE_DROP_MIN] = 600;
    return f;
}

/* The oracle's wide hat (U+0302: 500, 900 and 1400 units wide) and its MATH kerns: x's top right
 * corner -100 below 600 units and -20 above, its bottom right -60; a 2's bottom left -10. */
static litryn_result wide_variants(void *user, litryn_u32 glyph, bool vertical,
                                   litryn_math_variant out[LITRYN_MATH_VARIANTS], size_t *count)
{
    (void)user;
    *count = 0;
    if (glyph == 0x0302 && !vertical)
    {
        out[0] = (litryn_math_variant){0x0302, 500};
        out[1] = (litryn_math_variant){0xF001, 900};
        out[2] = (litryn_math_variant){0xF002, 1400};
        *count = 3;
    }
    return LITRYN_OK;
}

static litryn_result oracle_kern(void *user, litryn_u32 glyph, unsigned corner, int64_t height,
                                 int64_t *out)
{
    (void)user;
    *out = glyph == 0x1D465 && corner == LITRYN_MATH_KERN_TOP_RIGHT ? (height < 600 ? -100 : -20)
           : glyph == 0x1D465 && corner == LITRYN_MATH_KERN_BOTTOM_RIGHT ? -60
           : glyph == '2' && corner == LITRYN_MATH_KERN_BOTTOM_LEFT      ? -10
                                                                         : 0;
    return LITRYN_OK;
}

static litryn_math_layout lay(const char *text, bool display, const litryn_math_face *face)
{
    litryn_math_tree tree = parse_ok(text, display);
    litryn_math_layout l;
    litryn_math_layout_report report;
    CHECK(litryn_math_layout_build(litryn_allocator_system(), &tree, (const unsigned char *)text,
                                   face, display, &l, &report) == LITRYN_OK);
    CHECK(report.problem == LITRYN_MATH_LAID_OUT);
    litryn_math_tree_destroy(&tree);
    return l;
}

static void layout_oracle(void)
{
    const litryn_math_face face = fake_face();
    /* x^2 in text style: the 2 at 70%, raised by SuperscriptShiftUp after x's italic correction. */
    litryn_math_layout l = lay("x^2", false, &face);
    CHECK(l.glyph_count == 2 && l.rule_count == 0);
    CHECK(l.glyphs[0].glyph == 0x1D465 && l.glyphs[0].x == 0 && l.glyphs[0].y == 0 &&
          l.glyphs[0].level == 0);
    CHECK(l.glyphs[1].glyph == '2' && l.glyphs[1].level == 1 && l.glyphs[1].x == 3520000 &&
          l.glyphs[1].y == 2560000);
    CHECK(l.width == 6016000 && l.height == 5696000 && l.depth == 1280000);
    CHECK(l.percent[0] == 100 && l.percent[1] == 70 && l.percent[2] == 50);
    litryn_math_layout_destroy(&l);

    /* a + b: a medium space (4 mu, floored on the grid) each side of the binary operator. */
    l = lay("a+b", false, &face);
    CHECK(l.glyph_count == 3 && l.glyphs[1].x == 4622222 && l.glyphs[2].x == 9244444 &&
          l.width == 12444444);
    litryn_math_layout_destroy(&l);
    /* A leading minus is ordinary: no space. */
    l = lay("-b", false, &face);
    CHECK(l.glyphs[1].x == 3200000);
    litryn_math_layout_destroy(&l);

    /* \frac{a}{b} in display style: shifts, gaps, the rule on the axis, null delimiter space. */
    l = lay("\\frac{a}{b}", true, &face);
    CHECK(l.glyph_count == 2 && l.rule_count == 1);
    CHECK(l.glyphs[0].x == 768000 && l.glyphs[0].y == 4160000);
    CHECK(l.glyphs[1].x == 768000 && l.glyphs[1].y == -4480000);
    CHECK(l.rules[0].x == 768000 && l.rules[0].y == 1408000 && l.rules[0].width == 3200000 &&
          l.rules[0].height == 384000);
    CHECK(l.width == 4736000 && l.height == 8640000 && l.depth == 5760000);
    litryn_math_layout_destroy(&l);

    /* \sqrt{x}: the sign's ink top a gap and a rule above the radicand, the rule after it. */
    l = lay("\\sqrt{x}", false, &face);
    CHECK(l.glyph_count == 2 && l.rule_count == 1);
    /* Required 700+200+50+60 = 1010 units against the sign's 900: no excess, top at 810. */
    CHECK(l.glyphs[1].glyph == 0x221A && l.glyphs[1].x == 0 && l.glyphs[1].y == 704000);
    CHECK(l.rules[0].x == 3200000 && l.rules[0].y == 4800000 && l.rules[0].width == 3200000);
    CHECK(l.glyphs[0].x == 3200000 && l.glyphs[0].y == 0);
    CHECK(l.height == 5568000 && l.width == 6400000);
    litryn_math_layout_destroy(&l);

    /* A sum with limits in display style: the operator centred on the axis, limits centred. */
    l = lay("\\sum_i^n", true, &face);
    CHECK(l.glyph_count == 3);
    /* The sum: 900 units, centred on the 250 axis: shifted by (700-200)/2-250 = 0. */
    CHECK(l.glyphs[0].glyph == 0x2211 && l.glyphs[0].y == 0 && l.glyphs[0].x == 0);
    /* n above: 700 + max(100 + 140, 300) = 1000 units; i below: 200 + max(100 + 490, 600). */
    CHECK(l.glyphs[1].glyph == 0x1D45B && l.glyphs[1].y == 6400000 && l.glyphs[1].x == 480000);
    CHECK(l.glyphs[2].glyph == 0x1D456 && l.glyphs[2].y == -5120000 && l.glyphs[2].x == 480000);
    litryn_math_layout_destroy(&l);

    /* `\\limits` sets them above and below in a line too, and `\\nolimits` beside in display:
     * stacked limits share a centre, scripts beside stand after the operator. */
    l = lay("\\sum\\limits_i^n", false, &face);
    CHECK(l.glyph_count == 3 && l.glyphs[1].x == l.glyphs[2].x && l.glyphs[1].y > 0 &&
          l.glyphs[2].y < 0 && l.glyphs[1].x < l.width / 2);
    litryn_math_layout_destroy(&l);
    l = lay("\\sum_i^n", false, &face);
    CHECK(l.glyph_count == 3 && l.glyphs[1].x > l.glyphs[0].x && l.glyphs[1].x >= l.width / 2);
    litryn_math_layout_destroy(&l);
    l = lay("\\sum\\nolimits_i^n", true, &face);
    CHECK(l.glyph_count == 3 && l.glyphs[1].x >= l.width / 2);
    litryn_math_layout_destroy(&l);

    /* Maths that sets nothing still takes a thin space (3 mu); a fraction of nothing draws no
     * rule. */
    l = lay("", false, &face);
    CHECK(l.glyph_count == 0 && l.rule_count == 0 && l.width == 1066666 && l.height == 0 &&
          l.depth == 0);
    litryn_math_layout_destroy(&l);
    l = lay("\\frac{}{}", false, &face);
    CHECK(l.glyph_count == 0 && l.rule_count == 0 && l.width == 1536000);
    litryn_math_layout_destroy(&l);

    /* `\\text` sets each character as it is, one a backslash is before too, and a space for what
     * ends a line of text. */
    l = lay("\\text{\xc3\xa9\\\xc3\xa9\xe2\x80\xa9x}", false, &face);
    CHECK(l.glyph_count == 4 && l.glyphs[0].glyph == 0xe9 && l.glyphs[1].glyph == 0xe9 &&
          l.glyphs[2].glyph == ' ' && l.glyphs[3].glyph == 'x');
    litryn_math_layout_destroy(&l);

    /* A character the face lacks is told at its bytes, and the face's box stands for it. */
    litryn_math_tree tree = parse_ok("a + \xe2\x98\x83", false);
    litryn_math_layout_report report;
    CHECK(litryn_math_layout_build(litryn_allocator_system(), &tree,
                                   (const unsigned char *)"a + \xe2\x98\x83", &face, false, &l,
                                   &report) == LITRYN_OK);
    CHECK(report.problem == LITRYN_MATH_LAYOUT_GLYPH && report.start == 4 && report.length == 3 &&
          l.glyph_count == 3 && !l.glyphs[2].glyph && l.glyphs[2].x > l.glyphs[1].x);
    litryn_math_layout_destroy(&l);
    litryn_math_tree_destroy(&tree);
}

/* OpenType MATH's cut-ins and wide accents, worked by hand on the oracle face. */
static void layout_kerns_and_wide_accents(void)
{
    litryn_math_face face = fake_face();
    face.kern = oracle_kern;
    /* x^2: the kern sums at x's top (700 units: -20 - 10 at 70%) and at the 2's bottom (u - d =
     * 2560000 - 896000 on the grid, 260 units: -100 - 10 at 70%); the least, -640000 - 44800,
     * moves the 2 left of where the italic correction puts it (3520000). */
    litryn_math_layout l = lay("x^2", false, &face);
    CHECK(l.glyph_count == 2 && l.glyphs[1].x == 2835200 && l.glyphs[1].y == 2560000);
    CHECK(l.width == 5331200);
    litryn_math_layout_destroy(&l);
    /* x_2: x's bottom right, -60 at both heights, with the 2's top left (none). */
    l = lay("x_2", false, &face);
    CHECK(l.glyph_count == 2 && l.glyphs[1].x == 2816000);
    litryn_math_layout_destroy(&l);
    /* A base of more than one glyph has no corner (nor, a group, an italic correction). */
    l = lay("{xx}^2", false, &face);
    CHECK(l.glyph_count == 3 && l.glyphs[2].x == 6400000);
    litryn_math_layout_destroy(&l);
    /* A hat over one letter keeps its glyph; over xy (1000 units) it is the 900-unit variant, over
     * xyz (1500) the 1400-unit one, each centred over its base. */
    face = fake_face();
    face.variants = wide_variants;
    l = lay("\\hat{x}", false, &face);
    CHECK(l.glyphs[l.glyph_count - 1].glyph == 0x0302);
    litryn_math_layout_destroy(&l);
    l = lay("\\hat{xy}", false, &face);
    CHECK(l.glyphs[l.glyph_count - 1].glyph == 0xF001 &&
          l.glyphs[l.glyph_count - 1].x == 3200000 - 1600000);
    litryn_math_layout_destroy(&l);
    l = lay("\\hat{xyz}", false, &face);
    CHECK(l.glyphs[l.glyph_count - 1].glyph == 0xF002);
    litryn_math_layout_destroy(&l);
    /* \\bar does not stretch. */
    l = lay("\\bar{xyz}", false, &face);
    CHECK(l.glyphs[l.glyph_count - 1].glyph == 0x0304);
    litryn_math_layout_destroy(&l);
}

/* Where inline maths breaks (math_parse.h): after an outer Bin or Rel, as rules 5 and 6 leave
 * them, not before a Rel, not after the last atom, never inside a list of its own or in display. */
static size_t breaks_of(const char *text, bool display, litryn_math_break *out, size_t capacity)
{
    litryn_math_tree tree = parse_ok(text, display);
    size_t count = SIZE_MAX;
    CHECK(litryn_math_breaks(litryn_allocator_system(), &tree, display, NULL, &count) == LITRYN_OK);
    CHECK(count <= capacity);
    size_t again = SIZE_MAX;
    CHECK(litryn_math_breaks(litryn_allocator_system(), &tree, display, out, &again) == LITRYN_OK);
    CHECK(again == count);
    litryn_math_tree_destroy(&tree);
    return count;
}

static void math_breaks(void)
{
    litryn_math_break b[8];
    /* a + b = c: after the + (binoppenalty 700) and the = (relpenalty 500). */
    CHECK(breaks_of("a + b = c", false, b, 8) == 2);
    CHECK(b[0].item == 1 && b[0].penalty == LITRYN_MATH_BIN_PENALTY && b[0].penalty == 700);
    CHECK(b[1].item == 3 && b[1].penalty == LITRYN_MATH_REL_PENALTY && b[1].penalty == 500);
    /* A minus after a relation is ordinary (rule 5): no break after it. */
    CHECK(breaks_of("a = -b", false, b, 8) == 1 && b[0].item == 1);
    /* Between two relations none; after the second one. */
    CHECK(breaks_of("a = = b", false, b, 8) == 1 && b[0].item == 2);
    /* A binary operator before a relation or ending the list is ordinary (rule 6). */
    CHECK(breaks_of("a + = b", false, b, 8) == 1 && b[0].item == 2);
    CHECK(breaks_of("a +", false, b, 8) == 0);
    /* The last atom, and a relation only spaces follow, break nowhere; a space after one does. */
    CHECK(breaks_of("a =", false, b, 8) == 0);
    CHECK(breaks_of("a = \\,", false, b, 8) == 0);
    CHECK(breaks_of("a = \\, b", false, b, 8) == 1 && b[0].item == 1);
    /* Scripts are their nucleus's atom; groups, fractions, radicals and fences hold their own
     * lists, which never break. */
    CHECK(breaks_of("x^{a+b} + 1", false, b, 8) == 1 && b[0].item == 1);
    CHECK(breaks_of("{a + b}", false, b, 8) == 0);
    CHECK(breaks_of("\\frac{a + b}{c = d}", false, b, 8) == 0);
    CHECK(breaks_of("\\sqrt{a + b}", false, b, 8) == 0);
    CHECK(breaks_of("\\left( a + b \\right)", false, b, 8) == 0);
    CHECK(breaks_of("\\sum_i a_i , b", false, b, 8) == 0); /* Op and Punct: none. */
    /* Display maths breaks only at \\. */
    CHECK(breaks_of("a + b = c", true, b, 8) == 0);

    /* Its layout's pieces: a + b cut after the +, the medium space after it discarded there. */
    const litryn_math_face face = fake_face();
    litryn_math_layout l = lay("a+b", false, &face);
    CHECK(l.piece_count == 2 && l.glyph_count == 3);
    CHECK(l.pieces[0].start == 0 && l.pieces[0].glyph_end == 2 && l.pieces[0].rule_end == 0 &&
          l.pieces[0].penalty == 700);
    CHECK(l.pieces[0].end > l.glyphs[1].x && l.pieces[0].end < l.glyphs[2].x);
    CHECK(l.pieces[1].start == l.glyphs[2].x && l.pieces[1].start == 9244444 &&
          l.pieces[1].end == l.width && l.pieces[1].glyph_end == 3 && l.pieces[1].penalty == 0);
    /* The medium space: 4 mu of the em on the grid, floored. */
    CHECK(l.pieces[1].start - l.pieces[0].end == 4622222 - 3200000);
    litryn_math_layout_destroy(&l);
    /* A piece's height and depth are its own atoms': x^2 = y is tall, then short. */
    l = lay("x^2 = y", false, &face);
    CHECK(l.piece_count == 2 && l.pieces[0].height == l.height && l.pieces[1].height < l.height);
    litryn_math_layout_destroy(&l);
    /* One piece: no break, or display maths. */
    l = lay("a+b", true, &face);
    CHECK(l.piece_count == 1 && l.pieces[0].start == 0 && l.pieces[0].end == l.width &&
          l.pieces[0].glyph_end == l.glyph_count && l.pieces[0].height == l.height);
    litryn_math_layout_destroy(&l);
    l = lay("", false, &face);
    CHECK(l.piece_count == 1 && l.pieces[0].end == l.width);
    litryn_math_layout_destroy(&l);
    /* Negative spaces never cut a piece backwards. */
    l = lay("a = \\!\\!\\!\\!\\!\\! b", false, &face);
    CHECK(l.piece_count == 2 && l.pieces[0].end <= l.pieces[1].start && l.pieces[1].end == l.width);
    litryn_math_layout_destroy(&l);
}

/* The outermost inline list's stretchable spaces (litryn_math_glue): TeX's medium and thick
 * spaces between its atoms and `\:`, `\>` and `\;` written in it, each its stretch and shrink
 * on the grid (plain.tex's \medmuskip 4mu plus 2mu minus 4mu, \thickmuskip 5mu plus 5mu; the fake
 * face's em is 6,400,000 units), the glyphs and rules before it, and the piece or gap it stands
 * in; none inside a list of its own, which TeX sets at its natural width, and none in display. */
static void math_glue(void)
{
    const litryn_math_face face = fake_face();
    litryn_math_layout l = lay("a+b", false, &face);
    CHECK(l.glue_count == 2);
    CHECK(l.glues[0].stretch == 711111 && l.glues[0].shrink == 1422222 && l.glues[0].glyph == 1 &&
          l.glues[0].rule == 0 && l.glues[0].piece == 0 && !l.glues[0].gap);
    CHECK(l.glues[1].stretch == 711111 && l.glues[1].shrink == 1422222 && l.glues[1].glyph == 2 &&
          l.glues[1].piece == 0 && l.glues[1].gap);
    litryn_math_layout_destroy(&l);
    l = lay("a = b", false, &face);
    CHECK(l.glue_count == 2 && l.glues[0].stretch == 1777777 && l.glues[0].shrink == 0 &&
          !l.glues[0].gap && l.glues[1].stretch == 1777777 && l.glues[1].gap);
    litryn_math_layout_destroy(&l);
    /* Two breaks: the second piece's own space, then its gap. */
    l = lay("a + b = c", false, &face);
    CHECK(l.piece_count == 3 && l.glue_count == 4 && l.glues[2].piece == 1 && !l.glues[2].gap &&
          l.glues[2].stretch == 1777777 && l.glues[3].piece == 1 && l.glues[3].gap);
    litryn_math_layout_destroy(&l);
    /* Lists of their own are set at their natural width. */
    static const char *const frozen[] = {
        "{a+b}", "\\frac{a+b}{c}", "x^{a+b}", "\\left( a + b \\right)", "\\sqrt{a = b}",
        "a b",   "\\sin x",        "a, b"};
    for (size_t i = 0; i < sizeof(frozen) / sizeof(frozen[0]); ++i)
    {
        l = lay(frozen[i], false, &face);
        CHECK(l.glue_count == 0 && !l.glues);
        litryn_math_layout_destroy(&l);
    }
    /* Written spaces: \: and \> medium, \; thick; \, \! \quad and \  rigid. */
    l = lay("a \\: b \\; c \\, d \\> e \\! f \\quad g \\ h", false, &face);
    CHECK(l.piece_count == 1 && l.glue_count == 3 && l.glues[0].shrink == 1422222 &&
          l.glues[1].stretch == 1777777 && l.glues[1].shrink == 0 && l.glues[2].stretch == 711111 &&
          l.glues[0].glyph == 1 && l.glues[1].glyph == 2 && l.glues[2].glyph == 4);
    litryn_math_layout_destroy(&l);
    /* Display maths records none. */
    l = lay("a+b = c", true, &face);
    CHECK(l.glue_count == 0);
    litryn_math_layout_destroy(&l);
    /* A piece records at most LITRYN_MATH_GLUE_RUN; the rest stay rigid. */
    {
        char text[300 * 4 + 2] = "x";
        for (size_t i = 0; i < 300; ++i)
        {
            strcat(text, "\\:x");
        }
        l = lay(text, false, &face);
        CHECK(l.piece_count == 1 && l.glue_count == LITRYN_MATH_GLUE_RUN &&
              l.glues[LITRYN_MATH_GLUE_RUN - 1].glyph == LITRYN_MATH_GLUE_RUN);
        litryn_math_layout_destroy(&l);
    }
}

static void layout_allocation_failure(void)
{
    static const char text[] = "x &= \\frac{\\sqrt[3]{a_i^2}}{\\binom{n}{k}} \\\\ "
                               "&\\left( \\begin{pmatrix} 1 & 0 \\\\ 0 & 1 \\end{pmatrix} \\right)";
    const litryn_math_face face = fake_face();
    litryn_math_tree tree = parse_ok(text, true);
    for (size_t fail = 1;; ++fail)
    {
        test_allocator_state state = {.fail_on_attempt = fail};
        litryn_math_layout l;
        litryn_math_layout_report report;
        const litryn_result r =
            litryn_math_layout_build(test_allocator_make(&state), &tree,
                                     (const unsigned char *)text, &face, true, &l, &report);
        if (r == LITRYN_OK)
        {
            CHECK(report.problem == LITRYN_MATH_LAID_OUT && l.glyph_count > 10);
            litryn_math_layout_destroy(&l);
            CHECK(state.live_count == 0);
            break;
        }
        CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY && !l.glyphs && state.live_count == 0);
    }
    litryn_math_tree_destroy(&tree);
    /* Inline maths with breaks, and its breaks alone. */
    static const char inline_text[] = "a + \\frac{b}{c} = x^2 - \\sqrt{y} + z";
    tree = parse_ok(inline_text, false);
    for (size_t fail = 1;; ++fail)
    {
        test_allocator_state state = {.fail_on_attempt = fail};
        litryn_math_layout l;
        litryn_math_layout_report report;
        const litryn_result r =
            litryn_math_layout_build(test_allocator_make(&state), &tree,
                                     (const unsigned char *)inline_text, &face, false, &l, &report);
        if (r == LITRYN_OK)
        {
            CHECK(report.problem == LITRYN_MATH_LAID_OUT && l.piece_count == 5 &&
                  l.glue_count == 8);
            litryn_math_layout_destroy(&l);
            CHECK(state.live_count == 0);
            break;
        }
        CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY && !l.glyphs && !l.pieces && !l.glues &&
              state.live_count == 0);
    }
    for (size_t fail = 1;; ++fail)
    {
        test_allocator_state state = {.fail_on_attempt = fail};
        size_t count = 0;
        const litryn_result r =
            litryn_math_breaks(test_allocator_make(&state), &tree, false, NULL, &count);
        CHECK(state.live_count == 0);
        if (r == LITRYN_OK)
        {
            CHECK(count == 4);
            break;
        }
        CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY && count == 0);
    }
    litryn_math_tree_destroy(&tree);
}

/* Whether bytes are well-formed XML of elements, text and the five references MathML uses here:
 * every tag closed in order, every attribute quoted, nothing else. */
static bool well_formed(const char *x, size_t n)
{
    char stack[64][32];
    size_t depth = 0;
    for (size_t i = 0; i < n;)
    {
        if (x[i] == '&')
        {
            static const char *const entities[] = {"&amp;", "&lt;", "&gt;", "&quot;"};
            size_t k = 0;
            while (k < 4 && strncmp(x + i, entities[k], strlen(entities[k])))
            {
                ++k;
            }
            if (k == 4)
            {
                return false;
            }
            i += strlen(entities[k]);
            continue;
        }
        if (x[i] == '>')
        {
            return false;
        }
        if (x[i] != '<')
        {
            ++i;
            continue;
        }
        const bool closing = i + 1 < n && x[i + 1] == '/';
        size_t at = i + 1 + closing;
        size_t len = 0;
        while (at + len < n && x[at + len] != '>' && x[at + len] != ' ' && x[at + len] != '/')
        {
            ++len;
        }
        if (!len || len >= 32)
        {
            return false;
        }
        size_t end = at + len;
        bool quoted = false;
        while (end < n && (quoted || x[end] != '>'))
        {
            quoted ^= x[end] == '"';
            ++end;
        }
        if (end == n)
        {
            return false;
        }
        const bool empty = x[end - 1] == '/';
        if (closing)
        {
            if (!depth || strncmp(stack[depth - 1], x + at, len) || stack[depth - 1][len])
            {
                return false;
            }
            --depth;
        }
        else if (!empty)
        {
            if (depth == 64)
            {
                return false;
            }
            memcpy(stack[depth], x + at, len);
            stack[depth++][len] = '\0';
        }
        i = end + 1;
    }
    return depth == 0;
}

static void mathml_is(const char *text, bool display, const char *expected)
{
    litryn_math_tree tree = parse_ok(text, display);
    litryn_vector out;
    CHECK(litryn_vector_init(&out, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    CHECK(litryn_math_mathml(&tree, (const unsigned char *)text, strlen(text), display, &out) ==
          LITRYN_OK);
    static const char head[] = "<math xmlns=\"http://www.w3.org/1998/Math/MathML\"";
    char whole[2048];
    snprintf(whole, sizeof(whole), "%s%s><semantics>%s<annotation encoding=\"application/x-tex\">",
             head, display ? " display=\"block\"" : "", expected);
    const size_t length = strlen(whole);
    if (out.length < length || memcmp(out.data, whole, length))
    {
        fprintf(stderr, "%s:\n  got  %.*s\n  want %s\n", text, (int)out.length,
                (const char *)out.data, whole);
    }
    CHECK(out.length > length && !memcmp(out.data, whole, length));
    CHECK(well_formed(out.data, out.length));
    static const char tail[] = "</annotation></semantics></math>";
    CHECK(
        out.length > sizeof(tail) &&
        !memcmp((const char *)out.data + out.length - (sizeof(tail) - 1), tail, sizeof(tail) - 1));
    litryn_vector_destroy(&out);
    litryn_math_tree_destroy(&tree);
}

/* MathML of a parsed formula (a tagged PDF's associated file): exact elements, characters as set,
 * the TeX source as its annotation, well formed, and nothing appended when memory fails. */
static void mathml_forms(void)
{
    mathml_is("x^2", false, "<mrow><msup><mi>\xf0\x9d\x91\xa5</mi><mn>2</mn></msup></mrow>");
    mathml_is("a < b", false,
              "<mrow><mi>\xf0\x9d\x91\x8e</mi><mo>&lt;</mo><mi>\xf0\x9d\x91\x8f</mi></mrow>");
    mathml_is("\\frac{1}{2} + 3.14", false,
              "<mrow><mfrac><mn>1</mn><mn>2</mn></mfrac><mo>+</mo><mn>3.14</mn></mrow>");
    mathml_is("\\sum_{k=1}^{n} k", true,
              "<mrow><munderover><mo largeop=\"true\">\xe2\x88\x91</mo><mrow><mi>\xf0\x9d\x91\x98"
              "</mi><mo>=</mo><mn>1</mn></mrow><mi>\xf0\x9d\x91\x9b</mi></munderover><mi>"
              "\xf0\x9d\x91\x98</mi></mrow>");
    mathml_is("\\sum_{k=1}^{n} k", false,
              "<mrow><msubsup><mo largeop=\"true\">\xe2\x88\x91</mo><mrow><mi>\xf0\x9d\x91\x98"
              "</mi><mo>=</mo><mn>1</mn></mrow><mi>\xf0\x9d\x91\x9b</mi></msubsup><mi>"
              "\xf0\x9d\x91\x98</mi></mrow>");
    mathml_is("\\sum\\limits_{k} k", false,
              "<mrow><munder><mo largeop=\"true\" movablelimits=\"false\">\xe2\x88\x91</mo><mi>"
              "\xf0\x9d\x91\x98</mi></munder><mi>\xf0\x9d\x91\x98</mi></mrow>");
    mathml_is("a &= b \\\\ c &= d", true,
              "<mrow><mtable columnalign=\"right left\"><mtr><mtd><mi>\xf0\x9d\x91\x8e</mi></mtd>"
              "<mtd><mrow><mo>=</mo><mi>\xf0\x9d\x91\x8f</mi></mrow></mtd></mtr><mtr><mtd><mi>"
              "\xf0\x9d\x91\x90</mi></mtd><mtd><mrow><mo>=</mo><mi>\xf0\x9d\x91\x91</mi></mrow>"
              "</mtd></mtr></mtable></mrow>");
    mathml_is("\\sqrt[3]{x}\\,\\text{if } \\sin x", false,
              "<mrow><mroot><mi>\xf0\x9d\x91\xa5</mi><mn>3</mn></mroot><mspace width=\"0.1667em\"/>"
              "<mtext>if </mtext><mi>sin</mi><mi>\xf0\x9d\x91\xa5</mi></mrow>");
    mathml_is("\\begin{pmatrix} 1 & 0 \\\\ 0 & 1 \\end{pmatrix}", false,
              "<mrow><mrow><mo fence=\"true\">(</mo><mtable><mtr><mtd><mn>1</mn></mtd><mtd><mn>0"
              "</mn></mtd></mtr><mtr><mtd><mn>0</mn></mtd><mtd><mn>1</mn></mtd></mtr></mtable>"
              "<mo fence=\"true\">)</mo></mrow></mrow>");
    mathml_is("\\hat{x} \\binom{n}{k} \\! \\quad", false,
              "<mrow><mover accent=\"true\"><mi>\xf0\x9d\x91\xa5</mi><mo>\xcb\x86</mo></mover>"
              "<mrow><mo>(</mo><mfrac linethickness=\"0\"><mi>\xf0\x9d\x91\x9b</mi><mi>"
              "\xf0\x9d\x91\x98</mi></mfrac><mo>)</mo></mrow><mspace width=\"-0.1667em\"/>"
              "<mspace width=\"1em\"/></mrow>");
    mathml_is("\\left( x \\right.", false,
              "<mrow><mrow><mo fence=\"true\">(</mo><mi>\xf0\x9d\x91\xa5</mi></mrow></mrow>");
    /* The source, `<` and `&` escaped, is its annotation. */
    {
        static const char text[] = "a<b";
        litryn_math_tree tree = parse_ok(text, false);
        litryn_vector out;
        CHECK(litryn_vector_init(&out, litryn_allocator_system(), 1, 1) == LITRYN_OK);
        CHECK(litryn_math_mathml(&tree, (const unsigned char *)text, 3, false, &out) == LITRYN_OK);
        static const char annotated[] = "<annotation encoding=\"application/x-tex\">a&lt;b<";
        bool found = false;
        for (size_t i = 0; !found && i + sizeof(annotated) - 1 <= out.length; ++i)
        {
            found = !memcmp((const char *)out.data + i, annotated, sizeof(annotated) - 1);
        }
        CHECK(found);
        for (size_t fail = 1;; ++fail)
        {
            test_allocator_state state = {.fail_on_attempt = fail};
            litryn_vector held;
            CHECK(litryn_vector_init(&held, test_allocator_make(&state), 1, 1) == LITRYN_OK);
            /* Something already held stays, whatever fails after it. */
            state.fail_on_attempt = 0;
            CHECK(litryn_vector_append(&held, "kept", 4) == LITRYN_OK);
            state.fail_on_attempt = state.attempts + fail;
            const size_t before = held.length;
            const litryn_result r =
                litryn_math_mathml(&tree, (const unsigned char *)text, 3, false, &held);
            if (r == LITRYN_OK)
            {
                CHECK(held.length == before + out.length &&
                      !memcmp((const char *)held.data + before, out.data, out.length));
                litryn_vector_destroy(&held);
                break;
            }
            CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY && held.length == before);
            litryn_vector_destroy(&held);
            CHECK(state.live_count == 0);
        }
        litryn_vector_destroy(&out);
        litryn_math_tree_destroy(&tree);
    }
}

/* An equation's columns have no bound: with 70 `&` columns on one line, each cell's glyph stands
 * right of the one before, the 65th and later included (they once all stood at the start). */
static void layout_many_columns(void)
{
    const litryn_math_face face = fake_face();
    char text[512];
    size_t at = 0;
    for (int c = 0; c < 70; ++c)
    {
        at += (size_t)snprintf(text + at, sizeof(text) - at, "%sx", c ? " & " : "");
    }
    litryn_math_layout l = lay(text, true, &face);
    CHECK(l.glyph_count == 70);
    for (size_t i = 1; i < l.glyph_count; ++i)
    {
        CHECK(l.glyphs[i].x > l.glyphs[i - 1].x);
    }
    litryn_math_layout_destroy(&l);
}

/* A formula's length has no bound, only a piece's: past LITRYN_MATH_EXTENT from the formula's start
 * each piece still stands where the one before ends, and one piece is laid out up to the extent
 * and refused at the first character past it. */
static void layout_extent(void)
{
    const litryn_math_face face = fake_face();

    enum
    {
        TERMS = 4000
    };

    static char text[4 * TERMS + 1];
    size_t at = 0;
    for (int t = 0; t < TERMS; ++t)
    {
        at += (size_t)snprintf(text + at, sizeof(text) - at, "%sx", t ? " + " : "");
    }
    litryn_math_layout l = lay(text, false, &face);
    CHECK(l.piece_count == TERMS && l.glyph_count == 2 * TERMS - 1);
    CHECK(l.width > 4 * LITRYN_MATH_EXTENT);
    const int64_t step = l.pieces[2].start - l.pieces[1].start;
    for (size_t p = 2; p + 1 < l.piece_count; ++p)
    {
        CHECK(l.pieces[p].start - l.pieces[p - 1].start == step);
        CHECK(l.glyphs[2 * p].x - l.pieces[p].start == l.glyphs[2].x - l.pieces[1].start);
    }
    litryn_math_layout_destroy(&l);
    l = lay("xx", false, &face);
    const int64_t advance = l.glyphs[1].x - l.glyphs[0].x;
    litryn_math_layout_destroy(&l);
    const size_t most = (size_t)(LITRYN_MATH_EXTENT / advance);
    CHECK(most + 6 < sizeof(text));
    memset(text, 'x', most + 1);
    text[most] = 0;
    l = lay(text, false, &face);
    CHECK(l.piece_count == 1 && l.width <= LITRYN_MATH_EXTENT);
    litryn_math_layout_destroy(&l);
    text[most] = 'x';
    text[most + 1] = 0;
    litryn_math_tree tree = parse_ok(text, false);
    litryn_math_layout_report report;
    CHECK(litryn_math_layout_build(litryn_allocator_system(), &tree, (const unsigned char *)text,
                                   &face, false, &l, &report) == LITRYN_OK);
    CHECK(report.problem == LITRYN_MATH_LAYOUT_EXTENT && report.length == most + 1 &&
          l.glyph_count >= most && l.glyph_count <= most + 1 && l.width == LITRYN_MATH_EXTENT);
    litryn_math_layout_destroy(&l);
    litryn_math_tree_destroy(&tree);
    /* What follows a part cut so, and its spaces, stand right after it. */
    memcpy(text + most + 1, "+y=z", 5);
    tree = parse_ok(text, false);
    CHECK(litryn_math_layout_build(litryn_allocator_system(), &tree, (const unsigned char *)text,
                                   &face, false, &l, &report) == LITRYN_OK);
    CHECK(report.problem == LITRYN_MATH_LAYOUT_EXTENT && l.piece_count == 3 && l.glue_count);
    for (size_t i = 0; i < l.piece_count; ++i)
    {
        const size_t first = i ? l.pieces[i - 1].glyph_end : 0;
        CHECK(l.pieces[i].end - l.pieces[i].start <= LITRYN_MATH_EXTENT &&
              l.pieces[i].start >= (i ? l.pieces[i - 1].end : 0) && first < l.pieces[i].glyph_end);
        for (size_t k = first; k < l.pieces[i].glyph_end; ++k)
        {
            CHECK(l.glyphs[k].x >= l.pieces[i].start && l.glyphs[k].x <= l.pieces[i].end);
        }
    }
    CHECK(l.pieces[2].start < LITRYN_MATH_EXTENT + 100 * advance);
    CHECK(l.glues[l.glue_count - 1].glyph <= l.glyph_count);
    litryn_math_layout_destroy(&l);
    litryn_math_tree_destroy(&tree);
}

int main(void)
{
    parse_atoms();
    parse_forms();
    parse_refusals();
    parse_allocation_failure();
    layout_oracle();
    layout_kerns_and_wide_accents();
    layout_many_columns();
    layout_extent();
    math_breaks();
    math_glue();
    layout_allocation_failure();
    mathml_forms();
    return EXIT_SUCCESS;
}
