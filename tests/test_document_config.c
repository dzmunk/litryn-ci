#include "document_config.h"
#include "graph_problems.h"
#include "litryn/lexer.h"
#include "litryn/syntax.h"
#include "test.h"
#include <ctype.h>
#include <string.h>

typedef struct fixture
{
    litryn_source *source;
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
    litryn_authored_result *authored;
} fixture;

static void destroy(fixture *f)
{
    litryn_authored_result_destroy(f->authored);
    litryn_syntax_tree_destroy(f->syntax);
    litryn_token_stream_destroy(f->tokens);
    litryn_source_destroy(f->source);
}

static bool composition_case(const char *text, litryn_document_config_outcome expected,
                             bool present, bool justify, unsigned stretch, unsigned shrink)
{
    fixture f = {0};
    litryn_allocator a = litryn_allocator_system();
    litryn_source_id id = {91};
    CHECK(litryn_source_create(a, text, strlen(text), &f.source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(a, &f.tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(a, &f.syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(f.tokens, f.source, 1) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(f.syntax, f.source, f.tokens, 1) == LITRYN_OK);
    CHECK(litryn_authored_lower_full(a, f.source, f.syntax, id, &f.authored) == LITRYN_OK);
    litryn_composition_resolution r;
    CHECK(litryn_composition_resolve(a, f.source, id, f.authored, NULL, &r) == LITRYN_OK);
    if (r.outcome != expected)
        fprintf(stderr, "composition %d expected %d: %s\n", r.outcome, expected, text);
    if (r.outcome != expected)
        fprintf(stderr, "at %zu %zu\n", r.origin.start, r.origin.length);
    CHECK(r.outcome == expected);
    if (expected == LITRYN_DOCUMENT_CONFIG_RESOLVED)
    {
        CHECK(r.spec.present == present && r.spec.justify == justify);
        CHECK(LITRYN_RANGE_STRETCH(r.spec.word_spacing) == stretch &&
              LITRYN_RANGE_SHRINK(r.spec.word_spacing) == shrink);
    }
    else
        CHECK(r.origin.length > 0);
    test_allocator_state memory = {0};
    litryn_composition_resolution check;
    CHECK(litryn_composition_resolve(test_allocator_make(&memory), f.source, id, f.authored, NULL,
                                     &check) == LITRYN_OK);
    size_t sites = memory.attempts;
    CHECK(!memory.live_count && !memory.metadata_error);
    for (size_t i = 1; i <= sites; ++i)
    {
        memory.fail_on_attempt = memory.attempts + i;
        check = r;
        CHECK(litryn_composition_resolve(test_allocator_make(&memory), f.source, id, f.authored,
                                         NULL, &check) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(!memcmp(&check, &r, sizeof(r)) && !memory.live_count && !memory.metadata_error);
    }
    litryn_flow_budget budget = {.max_visits = 1};
    check = r;
    CHECK(litryn_composition_resolve(a, f.source, id, f.authored, &budget, &check) ==
          LITRYN_ERROR_LIMIT);
    CHECK(!memcmp(&check, &r, sizeof(r)));
    destroy(&f);
    return true;
}

static bool composition(void)
{
    /* A style that writes no composition option declares no composition. */
    CHECK(composition_case("\\style(basic)\n\\document(style:basic)\nText",
                           LITRYN_DOCUMENT_CONFIG_RESOLVED, false, false, 33, 20));
    CHECK(composition_case("\\style(basic,align:start)\n\\document(style:basic)\nText",
                           LITRYN_DOCUMENT_CONFIG_RESOLVED, true, false, 33, 20));
    CHECK(composition_case("Text", LITRYN_DOCUMENT_CONFIG_RESOLVED, false, false, 33, 20));
    /* Line breaking defaults to optimized. */
    CHECK(composition_case("\\style(basic,align:justify)\n\\document(style:basic)\nText",
                           LITRYN_DOCUMENT_CONFIG_RESOLVED, true, true, 33, 20));
    /* \\document admits style, composition and reading order; pages belong to \\page and
     * \\paginate. */
    CHECK(composition_case("\\document(page:(width:6in,height:9in))\nText",
                           LITRYN_DOCUMENT_CONFIG_UNSUPPORTED, false, false, 0, 0));
    CHECK(composition_case("\\document(continue:main)\nText", LITRYN_DOCUMENT_CONFIG_UNSUPPORTED,
                           false, false, 0, 0));
    CHECK(composition_case("\\document(unknown:())\nText", LITRYN_DOCUMENT_CONFIG_UNSUPPORTED,
                           false, false, 0, 0));
    /* A text property beside the composition, a document option beside the style, or neither. */
    const char *styles[] = {"language:\"da\",", "", ""};
    const char *orders[] = {"", ",reading-order:[main]", ""};
    for (size_t i = 0; i < 3; ++i)
    {
        char text[512];
        snprintf(text, sizeof(text),
                 "\\style(basic,%salign:justify,"
                 "hyphenate:true,word-spacing:(min:50%%,"
                 "max:200%%),glyph-scaling:(max:102%%),"
                 "letter-spacing:(min:-5%%,max:5%%),protrusion:true)\n\\document(style:basic%s)",
                 styles[i], orders[i]);
        CHECK(composition_case(text, LITRYN_DOCUMENT_CONFIG_RESOLVED, true, true, 100, 50));
    }
    CHECK(composition_case("\\style(basic, "
                           "align:start,hyphenate:true)\n\\document(style: basic)",
                           LITRYN_DOCUMENT_CONFIG_RESOLVED, true, false, 33, 20));
    const char *bad[] = {
        "objective:fit-first",
        "policy:prose-v3",
        "align:justify,align:justify",
        "align:\"justify\"",
        "align:justify,letter-spacing:true",
        "word-spacing:(max:201%)",
        "word-spacing:(min:49%)",
        "word-spacing:(min:75)",
        "word-spacing:(min:99.9%)",
        "align:justify,glyph-scaling:(min:97.9999%)",
        "align:justify,letter-spacing:(max:5.01%)",
        "align:justify,letter-spacing:(max:0pt)",
        "align:justify,letter-spacing:(max:1% - 1%)",
        "align:justify,letter-spacing:(max:0.002)",
        "word-spacing:(max:150%,max:150%)",
        "align:justify,letter-spacing:(width:1%)",
        "align:justify,glyph-scaling:(width:1%,max:100.0001%)",
        "align:justify,protrusion:some",
        "align:justify,glyph-scaling:some",
        "align:justify,protrusion:True",
        "align:justify,protrusion:()",
        "align:justify,glyph-scaling:(max:100.0001%,max:100.0002%)",
        /* Exact Ratios refuse finer than the fixed encoding rather than rounding. */
        "align:justify,glyph-scaling:(max:100.00001%)",
        "word-spacing:(max:112.5%)",
        "align:justify,glyph-scaling:(max:101%/3)",
        "align:justify,letter-spacing:(min:-0.001%)",
        "word-spacing:(min:-75%)",
        "word-spacing:(max:10pt)",
        /* Encoded spellings are not author syntax. */
        "word-spacing:(max-percent:150)",
        "align:justify,glyph-scaling:(max-ppm:1010000)",
        /* A merged record keeps min <= desired <= max: here the defaults' desired values. */
        "align:justify,letter-spacing:(min:0.5%)",
        "align:justify,letter-spacing:(max:-0.5%)",
        "align:justify,letter-spacing:(min:-5.01%)",
        "align:justify,glyph-scaling:(min:100.0001%)",
        "align:justify,glyph-scaling:(max:99.9999%)",
        "align:justify,word-spacing:(min:101%)",
        "align:justify,word-spacing:(max:99%)",
        /* A desired value past an inherited min or max, or written twice. */
        "align:justify,word-spacing:(desired:134%)",
        "align:justify,glyph-scaling:(min:98%,max:99.5%)",
        "align:justify,letter-spacing:(desired:1%)",
        "align:justify,letter-spacing:(desired:1pt)",
        "align:justify,word-spacing:(desired:100%,desired:100%)",
        /* Removed spellings are simply unknown. */
        "align:justify,font-expansion:on",
        "align:justify,word-spacing:(stretch:20%)",
        "align:justify,word-spacing:(shrink:10%)",
    };
    const litryn_document_config_outcome expected[] = {
        LITRYN_DOCUMENT_CONFIG_UNSUPPORTED, LITRYN_DOCUMENT_CONFIG_UNSUPPORTED,
        LITRYN_DOCUMENT_CONFIG_CONFLICT,    LITRYN_DOCUMENT_CONFIG_TYPE,
        LITRYN_DOCUMENT_CONFIG_TYPE,        LITRYN_DOCUMENT_CONFIG_BOUNDS,
        LITRYN_DOCUMENT_CONFIG_BOUNDS,      LITRYN_DOCUMENT_CONFIG_TYPE,
        LITRYN_DOCUMENT_CONFIG_BOUNDS,      LITRYN_DOCUMENT_CONFIG_BOUNDS,
        LITRYN_DOCUMENT_CONFIG_BOUNDS,      LITRYN_DOCUMENT_CONFIG_TYPE,
        LITRYN_DOCUMENT_CONFIG_UNSUPPORTED, LITRYN_DOCUMENT_CONFIG_TYPE,
        LITRYN_DOCUMENT_CONFIG_CONFLICT,    LITRYN_DOCUMENT_CONFIG_UNSUPPORTED,
        LITRYN_DOCUMENT_CONFIG_UNSUPPORTED, LITRYN_DOCUMENT_CONFIG_TYPE,
        LITRYN_DOCUMENT_CONFIG_TYPE,        LITRYN_DOCUMENT_CONFIG_TYPE,
        LITRYN_DOCUMENT_CONFIG_TYPE,        LITRYN_DOCUMENT_CONFIG_CONFLICT,
        LITRYN_DOCUMENT_CONFIG_BOUNDS,      LITRYN_DOCUMENT_CONFIG_BOUNDS,
        LITRYN_DOCUMENT_CONFIG_UNSUPPORTED, LITRYN_DOCUMENT_CONFIG_BOUNDS,
        LITRYN_DOCUMENT_CONFIG_BOUNDS,      LITRYN_DOCUMENT_CONFIG_TYPE,
        LITRYN_DOCUMENT_CONFIG_UNSUPPORTED, LITRYN_DOCUMENT_CONFIG_UNSUPPORTED,
        LITRYN_DOCUMENT_CONFIG_BOUNDS,      LITRYN_DOCUMENT_CONFIG_BOUNDS,
        LITRYN_DOCUMENT_CONFIG_BOUNDS,      LITRYN_DOCUMENT_CONFIG_BOUNDS,
        LITRYN_DOCUMENT_CONFIG_BOUNDS,      LITRYN_DOCUMENT_CONFIG_BOUNDS,
        LITRYN_DOCUMENT_CONFIG_BOUNDS,      LITRYN_DOCUMENT_CONFIG_BOUNDS,
        LITRYN_DOCUMENT_CONFIG_BOUNDS,      LITRYN_DOCUMENT_CONFIG_BOUNDS,
        LITRYN_DOCUMENT_CONFIG_TYPE,        LITRYN_DOCUMENT_CONFIG_CONFLICT,
        LITRYN_DOCUMENT_CONFIG_UNSUPPORTED, LITRYN_DOCUMENT_CONFIG_UNSUPPORTED,
        LITRYN_DOCUMENT_CONFIG_UNSUPPORTED,
    };
    _Static_assert(sizeof(bad) / sizeof(*bad) == sizeof(expected) / sizeof(*expected), "rows");
    for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); ++i)
    {
        char text[512];
        snprintf(text, sizeof(text), "\\style(basic,%s)\n\\document(style:basic)\nText", bad[i]);
        CHECK(composition_case(text, expected[i], false, false, 0, 0));
    }
    return true;
}

/* Each range part to its exact absolute value, and back. */
static bool justification_ranges(void)
{
#define W(a, b, c) \
    { \
        a, b, c \
    }

    static const struct
    {
        const char *options;
        bool justify;
        litryn_i16 word[3];
        litryn_i32 glyph[3];
        litryn_i16 letter[3];
    } rows[] = {
        {"align:justify,word-spacing:(min:75%,max:150%)", true, W(75, 100, 150),
         W(1000000, 1000000, 1000000), W(0, 0, 0)},
        {"align:justify,word-spacing:(min:60%,desired:100%,max:180%)", true, W(60, 100, 180),
         W(1000000, 1000000, 1000000), W(0, 0, 0)},
        {"align:justify,word-spacing:(min:50%,max:200%)", true, W(50, 100, 200),
         W(1000000, 1000000, 1000000), W(0, 0, 0)},
        {"align:justify,word-spacing:(max:100%)", true, W(80, 100, 100),
         W(1000000, 1000000, 1000000), W(0, 0, 0)},
        {"align:justify,glyph-scaling:(min:99.9999%)", true, W(80, 100, 133),
         W(999999, 1000000, 1000000), W(0, 0, 0)},
        {"align:justify,glyph-scaling:(min:98%,max:102%)", true, W(80, 100, 133),
         W(980000, 1000000, 1020000), W(0, 0, 0)},
        {"align:justify,glyph-scaling:(desired:100%,max:100.0001%)", true, W(80, 100, 133),
         W(1000000, 1000000, 1000001), W(0, 0, 0)},
        {"align:justify,letter-spacing:(min:-2%,max:2%)", true, W(80, 100, 133),
         W(1000000, 1000000, 1000000), W(-200, 0, 200)},
        {"align:justify,letter-spacing:(min:-0.01%,desired:0%,max:5%)", true, W(80, 100, 133),
         W(1000000, 1000000, 1000000), W(-1, 0, 500)},
        {"align:justify,letter-spacing:(min:-5%,max:0.4%)", true, W(80, 100, 133),
         W(1000000, 1000000, 1000000), W(-500, 0, 40)},
        /* Accepted, and its min and max inert: a paragraph that is not justified adjusts nothing.
         */
        {"align:center,glyph-scaling:(min:99%,max:101%),letter-spacing:(min:-2%,max:2%)", false,
         W(80, 100, 133), W(990000, 1000000, 1010000), W(-200, 0, 200)},
        {"align:start,word-spacing:(min:90%)", false, W(90, 100, 133), W(1000000, 1000000, 1000000),
         W(0, 0, 0)},
        /* Empty records and a lone default desired value keep every part as it was. */
        {"align:justify,word-spacing:(),glyph-scaling:(),letter-spacing:(desired:0%)", true,
         W(80, 100, 133), W(1000000, 1000000, 1000000), W(0, 0, 0)},
        /* Desired values other than the defaults, each between its min and max. */
        {"align:justify,word-spacing:(min:80%,desired:90%,max:120%)", true, W(80, 90, 120),
         W(1000000, 1000000, 1000000), W(0, 0, 0)},
        {"align:start,word-spacing:(desired:85%)", false, W(80, 85, 133),
         W(1000000, 1000000, 1000000), W(0, 0, 0)},
        /* A desired value above the default max, with the max raised in the same record. */
        {"align:justify,word-spacing:(desired:150%,max:200%)", true, W(80, 150, 200),
         W(1000000, 1000000, 1000000), W(0, 0, 0)},
        {"align:justify,word-spacing:(min:50%,desired:50%)", true, W(50, 50, 133),
         W(1000000, 1000000, 1000000), W(0, 0, 0)},
        {"align:justify,glyph-scaling:(min:98%,desired:100%,max:100%)", true, W(80, 100, 133),
         W(980000, 1000000, 1000000), W(0, 0, 0)},
        {"align:center,letter-spacing:(min:-1%,desired:-0.5%,max:1%)", false, W(80, 100, 133),
         W(1000000, 1000000, 1000000), W(-100, -50, 100)},
        {"align:justify,letter-spacing:(desired:2%,min:1%,max:3%)", true, W(80, 100, 133),
         W(1000000, 1000000, 1000000), W(100, 200, 300)},
    };

#undef W

    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); ++i)
    {
        char text[256];
        snprintf(text, sizeof(text), "\\style(basic,%s)\n\\document(style:basic)\nText",
                 rows[i].options);
        fixture f = {0};
        const litryn_allocator a = litryn_allocator_system();
        const litryn_source_id id = {91};
        CHECK(litryn_source_create(a, text, strlen(text), &f.source) == LITRYN_OK);
        CHECK(litryn_token_stream_create(a, &f.tokens) == LITRYN_OK);
        CHECK(litryn_syntax_tree_create(a, &f.syntax) == LITRYN_OK);
        CHECK(litryn_token_stream_lex(f.tokens, f.source, 1) == LITRYN_OK);
        CHECK(litryn_syntax_tree_parse(f.syntax, f.source, f.tokens, 1) == LITRYN_OK);
        CHECK(litryn_authored_lower_full(a, f.source, f.syntax, id, &f.authored) == LITRYN_OK);
        litryn_composition_resolution r;
        CHECK(litryn_composition_resolve(a, f.source, id, f.authored, NULL, &r) == LITRYN_OK);
        if (r.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED)
            fprintf(stderr, "range row %zu: outcome %d\n", i, r.outcome);
        CHECK(r.outcome == LITRYN_DOCUMENT_CONFIG_RESOLVED && r.spec.justify == rows[i].justify);
        const litryn_composition_spec *s = &r.spec;
        CHECK(!memcmp(s->word_spacing, rows[i].word, sizeof(s->word_spacing)) &&
              !memcmp(s->glyph_scaling, rows[i].glyph, sizeof(s->glyph_scaling)) &&
              !memcmp(s->letter_spacing, rows[i].letter, sizeof(s->letter_spacing)));
        CHECK(litryn_composition_scales_glyphs(s) ==
              (rows[i].justify && rows[i].glyph[0] != rows[i].glyph[2]));
        CHECK(litryn_composition_spaces_letters(s) ==
              (rows[i].justify && rows[i].letter[0] != rows[i].letter[2]));
        CHECK(litryn_composition_desired(s) ==
              (rows[i].word[1] != 100 || rows[i].glyph[1] != 1000000 || rows[i].letter[1] != 0));
        /* Capacities are measured from the desired value. */
        CHECK(LITRYN_RANGE_STRETCH(s->word_spacing) ==
                  (unsigned)(rows[i].word[2] - rows[i].word[1]) &&
              LITRYN_RANGE_SHRINK(s->word_spacing) ==
                  (unsigned)(rows[i].word[1] - rows[i].word[0]));
        /* Every part spelled back is the value it was read from, and sets the same spec. */
        litryn_composition_spec again = litryn_composition_defaults();
        again.justify = s->justify;
        again.placement = s->placement;
        litryn_composition_settle(&again);
        for (litryn_composition_field k = LITRYN_COMPOSITION_WORD_SPACING_MIN;
             k <= LITRYN_COMPOSITION_LETTER_SPACING_MAX; ++k)
        {
            if (k == LITRYN_COMPOSITION_GLYPH_SCALING || k == LITRYN_COMPOSITION_LETTER_SPACING)
            {
                continue;
            }
            CHECK(litryn_composition_set(&again, k, litryn_composition_value(s, k)) ==
                  LITRYN_DOCUMENT_CONFIG_RESOLVED);
        }
        CHECK(!memcmp(again.word_spacing, s->word_spacing, sizeof(s->word_spacing)) &&
              !memcmp(again.glyph_scaling, s->glyph_scaling, sizeof(s->glyph_scaling)) &&
              !memcmp(again.letter_spacing, s->letter_spacing, sizeof(s->letter_spacing)) &&
              litryn_composition_validate(&again) == LITRYN_DOCUMENT_CONFIG_RESOLVED);
        destroy(&f);
    }

    /* Exact spellings of each part's absolute value, and refusals outside its range. */
    static const struct
    {
        litryn_composition_field field;
        long value;
        const char *text;
    } spelled[] = {
        {LITRYN_COMPOSITION_WORD_SPACING_MIN, 75, "75%"},
        {LITRYN_COMPOSITION_WORD_SPACING_DESIRED, 90, "90%"},
        {LITRYN_COMPOSITION_WORD_SPACING_MAX, 150, "150%"},
        {LITRYN_COMPOSITION_GLYPH_SCALING_DESIRED, 1000000, "100%"},
        {LITRYN_COMPOSITION_LETTER_SPACING_DESIRED, -50, "-0.5%"},
        {LITRYN_COMPOSITION_GLYPH_SCALING_MIN, 999999, "99.9999%"},
        {LITRYN_COMPOSITION_GLYPH_SCALING_MIN, 990000, "99%"},
        {LITRYN_COMPOSITION_GLYPH_SCALING_MAX, 1005000, "100.5%"},
        {LITRYN_COMPOSITION_GLYPH_SCALING_MAX, 1020000, "102%"},
        {LITRYN_COMPOSITION_LETTER_SPACING_MIN, -40, "-0.4%"},
        {LITRYN_COMPOSITION_LETTER_SPACING_MIN, -5, "-0.05%"},
        {LITRYN_COMPOSITION_LETTER_SPACING_MIN, -500, "-5%"},
        {LITRYN_COMPOSITION_LETTER_SPACING_MAX, 0, "0%"},
        {LITRYN_COMPOSITION_LETTER_SPACING_MAX, 80, "0.8%"},
        {LITRYN_COMPOSITION_LETTER_SPACING_MAX, 125, "1.25%"},
    };

    for (size_t i = 0; i < sizeof(spelled) / sizeof(spelled[0]); ++i)
    {
        char out[64];
        CHECK(litryn_composition_value_text(spelled[i].field, spelled[i].value, out) == LITRYN_OK &&
              !strcmp(out, spelled[i].text));
    }

    static const struct
    {
        litryn_composition_field field;
        long value;
    } outside[] = {
        {LITRYN_COMPOSITION_WORD_SPACING_MIN, 49},
        {LITRYN_COMPOSITION_WORD_SPACING_MIN, 201},
        {LITRYN_COMPOSITION_WORD_SPACING_DESIRED, 49},
        {LITRYN_COMPOSITION_WORD_SPACING_DESIRED, 201},
        {LITRYN_COMPOSITION_WORD_SPACING_MAX, 49},
        {LITRYN_COMPOSITION_WORD_SPACING_MAX, 201},
        {LITRYN_COMPOSITION_GLYPH_SCALING_MIN, 979999},
        {LITRYN_COMPOSITION_GLYPH_SCALING_DESIRED, 979999},
        {LITRYN_COMPOSITION_GLYPH_SCALING_DESIRED, 1020001},
        /* Desired glyph scaling other than 100% is not built: refused, never ignored. */
        {LITRYN_COMPOSITION_GLYPH_SCALING_DESIRED, 990000},
        {LITRYN_COMPOSITION_GLYPH_SCALING_MAX, 1020001},
        {LITRYN_COMPOSITION_LETTER_SPACING_MIN, -501},
        {LITRYN_COMPOSITION_LETTER_SPACING_DESIRED, -501},
        {LITRYN_COMPOSITION_LETTER_SPACING_DESIRED, 501},
        {LITRYN_COMPOSITION_LETTER_SPACING_MAX, 501},
        {LITRYN_COMPOSITION_WORD_SPACING, 100},
        {LITRYN_COMPOSITION_GLYPH_SCALING, 1000000},
        {LITRYN_COMPOSITION_LETTER_SPACING, 0},
        {LITRYN_COMPOSITION_SCORING, 0},
    };

    for (size_t i = 0; i < sizeof(outside) / sizeof(outside[0]); ++i)
    {
        char out[64];
        litryn_composition_spec s = litryn_composition_defaults();
        const litryn_composition_spec before = s;
        CHECK(litryn_composition_value_text(outside[i].field, outside[i].value, out) != LITRYN_OK);
        CHECK(litryn_composition_set(&s, outside[i].field, outside[i].value) !=
                  LITRYN_DOCUMENT_CONFIG_RESOLVED &&
              !memcmp(&s, &before, sizeof(s)));
    }

    /* A refused part is located at its value, and named with its range in the explanation. */
    static const struct
    {
        const char *options, *value, *message;
    } located[] = {
        {"align:justify,word-spacing:(min:40%)", "40%",
         "composition `word-spacing.min` expects a Ratio from 50% to 200%"},
        {"align:justify,letter-spacing:(max:6%)", "6%",
         "composition `letter-spacing.max` expects a Ratio from -5% to 5%"},
        {"align:justify,glyph-scaling:(min:97%)", "97%",
         "composition `glyph-scaling.min` expects a Ratio from 98% to 102%"},
        {"align:justify,word-spacing:(desired:91.5%)", "91.5%",
         "composition `word-spacing.desired` expects a Ratio from 50% to 200%"},
        /* min <= desired <= max, checked on the merged record, located at this record's part. */
        {"align:justify,word-spacing:(desired:140%)", "140%",
         "composition `word-spacing.desired` must keep min <= desired <= max; here min is 80%, "
         "desired 140% and max 133%"},
        {"align:justify,word-spacing:(min:110%)", "110%",
         "composition `word-spacing.min` must keep min <= desired <= max; here min is 110%, "
         "desired 100% and max 133%"},
        {"align:justify,letter-spacing:(desired:-1%)", "-1%",
         "composition `letter-spacing.desired` must keep min <= desired <= max; here min is 0%, "
         "desired -1% and max 0%"},
        /* Both written here: the bound past the desired value is the one located. */
        {"align:justify,word-spacing:(desired:90%,max:85%)", "85%",
         "composition `word-spacing.max` must keep min <= desired <= max; here min is 80%, "
         "desired 90% and max 85%"},
        {"align:justify,glyph-scaling:(min:100.5%,max:101%)", "100.5%",
         "composition `glyph-scaling.min` must keep min <= desired <= max; here min is 100.5%, "
         "desired 100% and max 101%"},
        {"align:justify,glyph-scaling:(min:98%,desired:99%)", "99%",
         "composition `glyph-scaling.desired` expects the Ratio 100%: desired glyph scaling other "
         "than 100% is not implemented"},
        {"align:justify,glyph-scaling:(desired:100%,desired:100%)", "desired:100%",
         "composition `glyph-scaling.desired` is supplied more than once"},
        {"align:justify,word-spacing:(stretch:20%)", "stretch",
         "composition `word-spacing` has no field `stretch`; it accepts min, desired, max"},
        {"align:justify,font-expansion:on", "font-expansion",
         "composition has no field `font-expansion`"},
    };

    for (size_t i = 0; i < sizeof(located) / sizeof(located[0]); ++i)
    {
        char text[256];
        const int length =
            snprintf(text, sizeof(text), "\\style(basic,%s)\n\\document(style:basic)\nText",
                     located[i].options);
        fixture f = {0};
        const litryn_allocator a = litryn_allocator_system();
        const litryn_source_id id = {91};
        CHECK(litryn_source_create(a, text, (size_t)length, &f.source) == LITRYN_OK);
        CHECK(litryn_token_stream_create(a, &f.tokens) == LITRYN_OK);
        CHECK(litryn_syntax_tree_create(a, &f.syntax) == LITRYN_OK);
        CHECK(litryn_token_stream_lex(f.tokens, f.source, 1) == LITRYN_OK);
        CHECK(litryn_syntax_tree_parse(f.syntax, f.source, f.tokens, 1) == LITRYN_OK);
        CHECK(litryn_authored_lower_full(a, f.source, f.syntax, id, &f.authored) == LITRYN_OK);
        litryn_composition_resolution r;
        CHECK(litryn_composition_resolve(a, f.source, id, f.authored, NULL, &r) == LITRYN_OK &&
              r.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED);
        /* The last occurrence of the value is the refused one. */
        const char *at = NULL;
        for (const char *p = strstr(text, located[i].value); p; p = strstr(p + 1, located[i].value))
        {
            at = p;
        }
        /* A value is located exactly; an unknown name with its binding. */
        const bool exact = located[i].value[0] == '-' ||
                           (located[i].value[0] >= '0' && located[i].value[0] <= '9');
        const bool spans = at && r.origin.start == (size_t)(at - text) &&
                           (exact ? r.origin.length == strlen(located[i].value)
                                  : r.origin.length >= strlen(located[i].value));
        if (!spans)
            fprintf(stderr, "located row %zu: at %zu+%zu\n", i, r.origin.start, r.origin.length);
        CHECK(spans);
        unsigned char message[256] = {0};
        const size_t n = litryn_composition_explain(&r, message, sizeof(message) - 1);
        if (!strstr((const char *)message, located[i].message))
            fprintf(stderr, "located row %zu: %.*s\n", i, (int)n, message);
        CHECK(strstr((const char *)message, located[i].message));
        destroy(&f);
    }
    puts("PASS justification ranges: exact parts, spellings, bounds, desired, inert unless "
         "justified, located refusals");
    return true;
}

static bool scoring_values(void)
{
    const char *names[] = {"line-penalty", "auto-hyphen-penalty"};
    for (size_t i = 0; i < 2; ++i)
    {
        char text[256];
        snprintf(text, sizeof(text),
                 "\\style(basic,scoring:(%s:12345))\n\\document(style:basic)\nText", names[i]);
        fixture f = {0};
        const litryn_allocator a = litryn_allocator_system();
        const litryn_source_id id = {91};
        CHECK(litryn_source_create(a, text, strlen(text), &f.source) == LITRYN_OK);
        CHECK(litryn_token_stream_create(a, &f.tokens) == LITRYN_OK);
        CHECK(litryn_syntax_tree_create(a, &f.syntax) == LITRYN_OK);
        CHECK(litryn_token_stream_lex(f.tokens, f.source, 1) == LITRYN_OK);
        CHECK(litryn_syntax_tree_parse(f.syntax, f.source, f.tokens, 1) == LITRYN_OK);
        CHECK(litryn_authored_lower_full(a, f.source, f.syntax, id, &f.authored) == LITRYN_OK);
        litryn_composition_resolution r;
        CHECK(litryn_composition_resolve(a, f.source, id, f.authored, NULL, &r) == LITRYN_OK &&
              r.outcome == LITRYN_DOCUMENT_CONFIG_RESOLVED);
        /* Unwritten, a hyphen costs 5 in ragged text (TEXT_COMPOSITION "Scoring"). */
        for (size_t j = 0; j < 2; ++j)
        {
            CHECK(r.spec.scoring[j] == (i == j ? 12345u : j == 0 ? 10u : 5u));
        }
        CHECK(r.spec.hyphen_penalty_written == (i == 1) &&
              litryn_composition_value(&r.spec, LITRYN_COMPOSITION_AUTOMATIC_PENALTY) ==
                  (i == 1 ? 12345 : 5));
        const size_t field = LITRYN_COMPOSITION_LINE_PENALTY + i;
        CHECK((r.specified & (1u << field)) && r.origins[field].length == 5 &&
              !memcmp(text + r.origins[field].start, "12345", 5));
        destroy(&f);
        const char *bad[] = {"1000001", "-1", "1.5", "1pt"};
        for (size_t j = 0; j < 4; ++j)
        {
            snprintf(text, sizeof(text),
                     "\\style(basic,scoring:(%s:%s))\n\\document(style:basic)\nText", names[i],
                     bad[j]);
            CHECK(composition_case(
                text, j < 2 ? LITRYN_DOCUMENT_CONFIG_BOUNDS : LITRYN_DOCUMENT_CONFIG_TYPE, false,
                false, 0, 0));
        }
    }

    /* An unwritten penalty follows the alignment wherever it is set, before or after; a written
     * one is kept: 100 justified, 5 otherwise. */
    static const struct
    {
        const char *text;
        unsigned penalty;
        bool written;
    } settled[] = {
        {"\\style(basic,align:justify)\n\\document(style:basic)\nText", 100, false},
        {"\\style(basic,align:center-justify)\n\\document(style:basic)\nText", 100, false},
        {"\\style(basic,align:center)\n\\document(style:basic)\nText", 5, false},
        {"\\style(base,align:justify)\n\\style(basic,base:base,align:end)\n"
         "\\document(style:basic)\nText",
         5, false},
        {"\\style(base,scoring:(auto-hyphen-penalty:7))\n\\style(basic,base:base,align:justify)\n"
         "\\document(style:basic)\nText",
         7, true},
        {"\\style(basic,align:justify,scoring:(auto-hyphen-penalty:0))\n\\document(style:basic)\n"
         "Text",
         0, true}};

    for (size_t i = 0; i < sizeof(settled) / sizeof(*settled); ++i)
    {
        fixture f = {0};
        const litryn_allocator a = litryn_allocator_system();
        const litryn_source_id id = {91};
        const char *text = settled[i].text;
        CHECK(litryn_source_create(a, text, strlen(text), &f.source) == LITRYN_OK);
        CHECK(litryn_token_stream_create(a, &f.tokens) == LITRYN_OK);
        CHECK(litryn_syntax_tree_create(a, &f.syntax) == LITRYN_OK);
        CHECK(litryn_token_stream_lex(f.tokens, f.source, 1) == LITRYN_OK);
        CHECK(litryn_syntax_tree_parse(f.syntax, f.source, f.tokens, 1) == LITRYN_OK);
        CHECK(litryn_authored_lower_full(a, f.source, f.syntax, id, &f.authored) == LITRYN_OK);
        litryn_composition_resolution r;
        CHECK(litryn_composition_resolve(a, f.source, id, f.authored, NULL, &r) == LITRYN_OK &&
              r.outcome == LITRYN_DOCUMENT_CONFIG_RESOLVED);
        CHECK(r.spec.scoring[1] == settled[i].penalty &&
              r.spec.hyphen_penalty_written == settled[i].written &&
              !(r.specified & (1u << LITRYN_COMPOSITION_AUTOMATIC_PENALTY)) == !settled[i].written);
        destroy(&f);
    }
    /* The typed setters settle alike: justified 100, a written 9 kept through a later alignment. */
    litryn_composition_spec spec = litryn_composition_defaults();
    CHECK(spec.scoring[1] == 5 && !spec.hyphen_penalty_written);
    CHECK(litryn_composition_set(&spec, LITRYN_COMPOSITION_ALIGNMENT, 1) ==
              LITRYN_DOCUMENT_CONFIG_RESOLVED &&
          spec.scoring[1] == 100);
    CHECK(litryn_composition_set(&spec, LITRYN_COMPOSITION_ALIGNMENT, 0) ==
              LITRYN_DOCUMENT_CONFIG_RESOLVED &&
          spec.scoring[1] == 5);
    CHECK(litryn_composition_set(&spec, LITRYN_COMPOSITION_AUTOMATIC_PENALTY, 9) ==
              LITRYN_DOCUMENT_CONFIG_RESOLVED &&
          spec.hyphen_penalty_written);
    CHECK(litryn_composition_set(&spec, LITRYN_COMPOSITION_ALIGNMENT, 1) ==
              LITRYN_DOCUMENT_CONFIG_RESOLVED &&
          spec.scoring[1] == 9);
    litryn_composition_spec made = litryn_composition_defaults();
    CHECK(litryn_composition_apply(&made, "align", (const unsigned char *)"justify", 7, NULL) ==
              LITRYN_DOCUMENT_CONFIG_RESOLVED &&
          made.scoring[1] == 100 && !made.hyphen_penalty_written);
    CHECK(composition_case("\\style(basic,policy:prose-v1)\n\\document(style:basic)\nText",
                           LITRYN_DOCUMENT_CONFIG_UNSUPPORTED, false, false, 0, 0));
    CHECK(composition_case(
        "\\style(basic,scoring:(line-penalty:1,line-penalty:1))\n\\document(style:basic)\nText",
        LITRYN_DOCUMENT_CONFIG_CONFLICT, false, false, 0, 0));
    return true;
}

static bool named_composition(void)
{
    static const struct
    {
        const char *leaf;
        litryn_document_config_outcome outcome;
    } rows[] = {
        {"hyphenate:false,word-spacing:(min:90%),glyph-scaling:(max:100.4%)",
         LITRYN_DOCUMENT_CONFIG_RESOLVED},
        {"hyphenate:false,hyphenate:true", LITRYN_DOCUMENT_CONFIG_CONFLICT},
        {"word-spacing:(min:49%)", LITRYN_DOCUMENT_CONFIG_BOUNDS},
        {"unknown:true", LITRYN_DOCUMENT_CONFIG_UNSUPPORTED},
        {"hyphenate:\"off\"", LITRYN_DOCUMENT_CONFIG_TYPE},
        {"glyph-scaling:(max:100.1%)", LITRYN_DOCUMENT_CONFIG_RESOLVED},
        {"align:start", LITRYN_DOCUMENT_CONFIG_RESOLVED},
        /* Merge by name: the leaf's min beside the base's max. */
        {"letter-spacing:(min:-0.4%)", LITRYN_DOCUMENT_CONFIG_RESOLVED},
        {"hyphenate:false,word-spacing:(min:90%),glyph-scaling:(max:100.4%),"
         "letter-spacing:(max:0.3%)",
         LITRYN_DOCUMENT_CONFIG_RESOLVED},
        /* Empty records and a lone desired keep each part's nearest supplier. */
        {"glyph-scaling:(),letter-spacing:(desired:0%),protrusion:true",
         LITRYN_DOCUMENT_CONFIG_RESOLVED},
        /* A desired value merges by name too, between the min and the base's max it inherits; past
         * that max the merged record is refused at the desired value the leaf wrote. */
        {"word-spacing:(desired:110%)", LITRYN_DOCUMENT_CONFIG_RESOLVED},
        {"word-spacing:(desired:125%)", LITRYN_DOCUMENT_CONFIG_BOUNDS},
        /* The leaf moves the max as well: then the same desired value is admitted. */
        {"word-spacing:(desired:125%,max:150%)", LITRYN_DOCUMENT_CONFIG_RESOLVED},
    };

    for (size_t row = 0; row < sizeof(rows) / sizeof(rows[0]); ++row)
    {
        char text[2048];
        const int length =
            snprintf(text, sizeof(text),
                     "\\style(basic, align:justify)\n"
                     "\\document(style: basic)\n"
                     "\\page(p,width:6in,height:8in,bleed:0in)\n"
                     "\\style(base,font-weight:700,hyphenate:true,word-spacing:(max:120%%)%s)\n"
                     "\\style(middle,base:base,font-weight:400,%s)\n"
                     "\\style(leaf,base:middle,italic:true,%s)\n"
                     "\\story(s,through:[]){\\block(leaf){Text}}\n",
                     row && row < 7 ? "" : ",glyph-scaling:(min:99.7%),letter-spacing:(max:0.8%)",
                     row >= 8 ? "glyph-scaling:(min:100%,max:100%),letter-spacing:(min:0%,max:0%)"
                              : "hyphenate:true",
                     rows[row].leaf);
        CHECK(length > 0 && (size_t)length < sizeof(text));
        fixture f = {0};
        litryn_allocator a = litryn_allocator_system();
        const litryn_source_id id = {91};
        CHECK(litryn_source_create(a, text, (size_t)length, &f.source) == LITRYN_OK);
        CHECK(litryn_token_stream_create(a, &f.tokens) == LITRYN_OK);
        CHECK(litryn_syntax_tree_create(a, &f.syntax) == LITRYN_OK);
        CHECK(litryn_token_stream_lex(f.tokens, f.source, 1) == LITRYN_OK);
        CHECK(litryn_syntax_tree_parse(f.syntax, f.source, f.tokens, 1) == LITRYN_OK);
        CHECK(litryn_authored_lower_full(a, f.source, f.syntax, id, &f.authored) == LITRYN_OK);
        litryn_publishing_report graph;
        CHECK(litryn_publishing_build_libraries(a, f.source, id, f.authored, NULL, NULL, &graph) ==
              LITRYN_OK);
        if (rows[row].outcome == LITRYN_DOCUMENT_CONFIG_CONFLICT ||
            rows[row].outcome == LITRYN_DOCUMENT_CONFIG_UNSUPPORTED)
        {
            /* A flat style's options are the graph's: a repeated or unknown name is its problem,
             * left out there. */
            graph_first_problem(&graph);
            CHECK(!graph.result && graph.outcome != LITRYN_PUBLISHING_READY);
            destroy(&f);
            continue;
        }
        CHECK(graph.result);
        test_allocator_state memory = {0};
        litryn_composition_resolution r;
        CHECK(litryn_composition_resolve_scope(test_allocator_make(&memory), f.source, id,
                                               f.authored, NULL, graph.result, 0, "leaf",
                                               litryn_authored_handle_null(), &r) == LITRYN_OK &&
              r.outcome == rows[row].outcome);
        if (!row || row == 8)
        {
            CHECK(r.spec.present && r.spec.optimized && r.spec.justify && !r.spec.hyphenation &&
                  LITRYN_RANGE_STRETCH(r.spec.word_spacing) == 20 &&
                  LITRYN_RANGE_SHRINK(r.spec.word_spacing) == 10 &&
                  LITRYN_RANGE_STRETCH(r.spec.glyph_scaling) == 4000 &&
                  LITRYN_RANGE_SHRINK(r.spec.glyph_scaling) == (row ? 0u : 3000u));
            CHECK(r.origins[LITRYN_COMPOSITION_WORD_SPACING_MAX].start <
                  r.origins[LITRYN_COMPOSITION_WORD_SPACING_MIN].start);
            CHECK(row ? LITRYN_RANGE_STRETCH(r.spec.letter_spacing) == 30 &&
                            LITRYN_RANGE_SHRINK(r.spec.letter_spacing) == 0
                      : LITRYN_RANGE_STRETCH(r.spec.letter_spacing) == 80 &&
                            LITRYN_RANGE_SHRINK(r.spec.letter_spacing) == 0);
        }
        else if (row == 5)
        {
            /* A part writes only itself: the other keeps its default. */
            CHECK(LITRYN_RANGE_STRETCH(r.spec.glyph_scaling) == 1000 &&
                  LITRYN_RANGE_SHRINK(r.spec.glyph_scaling) == 0 &&
                  !LITRYN_RANGE_STRETCH(r.spec.letter_spacing) &&
                  !LITRYN_RANGE_SHRINK(r.spec.letter_spacing) &&
                  r.scopes[LITRYN_COMPOSITION_GLYPH_SCALING_MAX] ==
                      LITRYN_COMPOSITION_PARAGRAPH_SCOPE &&
                  !(r.specified & (1u << LITRYN_COMPOSITION_GLYPH_SCALING_MIN)));
        }
        else if (row == 6)
        {
            CHECK(r.spec.optimized && !r.spec.justify && r.spec.hyphenation &&
                  !litryn_composition_scales_glyphs(&r.spec) &&
                  !litryn_composition_spaces_letters(&r.spec));
        }
        else if (row == 7)
        {
            CHECK(LITRYN_RANGE_STRETCH(r.spec.letter_spacing) == 80 &&
                  LITRYN_RANGE_SHRINK(r.spec.letter_spacing) == 40 &&
                  LITRYN_RANGE_SHRINK(r.spec.glyph_scaling) == 3000 &&
                  LITRYN_RANGE_STRETCH(r.spec.glyph_scaling) == 0 &&
                  litryn_composition_spaces_letters(&r.spec));
        }
        else if (row == 10 || row == 12)
        {
            static const litryn_i16 merged[2][3] = {{80, 110, 120}, {80, 125, 150}};
            CHECK(!memcmp(r.spec.word_spacing, merged[row == 12], sizeof(merged[0])) &&
                  r.scopes[LITRYN_COMPOSITION_WORD_SPACING_DESIRED] ==
                      LITRYN_COMPOSITION_PARAGRAPH_SCOPE &&
                  r.scopes[LITRYN_COMPOSITION_WORD_SPACING_MAX] ==
                      LITRYN_COMPOSITION_PARAGRAPH_SCOPE &&
                  r.scopes[LITRYN_COMPOSITION_WORD_SPACING_MIN] == LITRYN_COMPOSITION_ENGINE_SCOPE);
        }
        else if (row == 11)
        {
            /* Located at the leaf's desired value, and explained with the merged parts. */
            const char *at = strstr(text, "desired:125%");
            CHECK(at && r.origin.start == (size_t)(at - text) + 8 && r.origin.length == 4 &&
                  r.refused_field == LITRYN_COMPOSITION_WORD_SPACING_DESIRED && r.disordered);
            unsigned char message[256] = {0};
            litryn_composition_explain(&r, message, sizeof(message) - 1);
            CHECK(!strcmp((const char *)message,
                          "composition `word-spacing.desired` must keep min <= desired <= max; "
                          "here min is 80%, desired 125% and max 120%"));
        }
        else if (row != 9)
        {
            CHECK(r.origin.length > 0);
        }
        if (row == 9)
        {
            CHECK(!LITRYN_RANGE_STRETCH(r.spec.glyph_scaling) &&
                  !LITRYN_RANGE_SHRINK(r.spec.glyph_scaling) &&
                  !LITRYN_RANGE_STRETCH(r.spec.letter_spacing) &&
                  !LITRYN_RANGE_SHRINK(r.spec.letter_spacing) && r.spec.protrusion &&
                  r.scopes[LITRYN_COMPOSITION_GLYPH_SCALING_MIN] ==
                      LITRYN_COMPOSITION_PARAGRAPH_SCOPE &&
                  r.scopes[LITRYN_COMPOSITION_WORD_SPACING_MIN] == LITRYN_COMPOSITION_ENGINE_SCOPE);
        }
        const size_t sites = memory.attempts;
        for (size_t fail = 1; fail <= sites; ++fail)
        {
            memory.fail_on_attempt = memory.attempts + fail;
            litryn_composition_resolution unchanged = r;
            CHECK(litryn_composition_resolve_scope(test_allocator_make(&memory), f.source, id,
                                                   f.authored, NULL, graph.result, 0, "leaf",
                                                   litryn_authored_handle_null(),
                                                   &unchanged) == LITRYN_ERROR_OUT_OF_MEMORY &&
                  !memcmp(&unchanged, &r, sizeof(r)) && !memory.live_count &&
                  !memory.metadata_error);
        }
        memory.fail_on_attempt = 0;
        litryn_composition_resolution unchanged = r;
        const litryn_source_edit edit = {.start = 0, .insert = " ", .insert_length = 1};
        CHECK(litryn_source_apply(f.source, 1, &edit, 1) == LITRYN_OK);
        CHECK(litryn_composition_resolve_scope(a, f.source, id, f.authored, NULL, graph.result, 0,
                                               "leaf", litryn_authored_handle_null(),
                                               &unchanged) != LITRYN_OK &&
              !memcmp(&unchanged, &r, sizeof(r)));
        CHECK(!memory.live_count && !memory.metadata_error);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    return true;
}

/* A style's `base:` chain of any length (DEVELOPMENT "No artificial limits"), here 40 styles: the
 * leaf's composition takes what the root sets, as the graph and the cascade walk it. */
static bool long_style_chain(void)
{
    char text[4096];
    int used = snprintf(text, sizeof(text),
                        "\\page(p,width:6in,height:8in,bleed:0in)\n"
                        "\\style(s0,hyphenate:false)\n");
    for (int i = 1; i < 40 && used > 0 && (size_t)used < sizeof(text); ++i)
    {
        used +=
            snprintf(text + used, sizeof(text) - (size_t)used, "\\style(s%d,base:s%d)\n", i, i - 1);
    }
    CHECK(used > 0 && (size_t)used < sizeof(text));
    used += snprintf(text + used, sizeof(text) - (size_t)used,
                     "\\story(s,through:[]){\\block(s39){Text}}\n");
    CHECK(used > 0 && (size_t)used < sizeof(text));
    fixture f = {0};
    litryn_allocator a = litryn_allocator_system();
    const litryn_source_id id = {91};
    CHECK(litryn_source_create(a, text, (size_t)used, &f.source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(a, &f.tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(a, &f.syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(f.tokens, f.source, 1) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(f.syntax, f.source, f.tokens, 1) == LITRYN_OK);
    CHECK(litryn_authored_lower_full(a, f.source, f.syntax, id, &f.authored) == LITRYN_OK);
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(a, f.source, id, f.authored, NULL, NULL, &graph) ==
              LITRYN_OK &&
          graph.result);
    test_allocator_state memory = {0};
    litryn_composition_resolution r;
    CHECK(litryn_composition_resolve_scope(test_allocator_make(&memory), f.source, id, f.authored,
                                           NULL, graph.result, 0, "s39",
                                           litryn_authored_handle_null(), &r) == LITRYN_OK &&
          r.outcome == LITRYN_DOCUMENT_CONFIG_RESOLVED && !r.spec.hyphenation);
    CHECK(!memory.live_count && !memory.metadata_error);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    puts("PASS a 40-style base chain: the leaf takes what its root sets");
    return true;
}

static bool composition_declaration_changes(void)
{
    static const struct
    {
        const char *before, *after;
        litryn_composition_field field;
        long value;
        bool inherit;
    } rows[] = {
        {"", "scoring:(auto-hyphen-penalty:500),", LITRYN_COMPOSITION_AUTOMATIC_PENALTY, 500,
         false},
        {"scoring:(auto-hyphen-penalty:500),", "scoring:(auto-hyphen-penalty:0),",
         LITRYN_COMPOSITION_AUTOMATIC_PENALTY, 0, false},
        /* A record's last part goes with its record. */
        {"scoring:(auto-hyphen-penalty:0),", "", LITRYN_COMPOSITION_AUTOMATIC_PENALTY, 0, true},
        {"scoring:(auto-hyphen-penalty:0),", "scoring:(line-penalty:10,auto-hyphen-penalty:0),",
         LITRYN_COMPOSITION_LINE_PENALTY, 10, false},
        {"", "hyphenate:false,", LITRYN_COMPOSITION_HYPHENATION, 0, false},
        {"", "hyphenate:true,", LITRYN_COMPOSITION_HYPHENATION, 1, false},
        {"hyphenate:true,", "hyphenate:false,", LITRYN_COMPOSITION_HYPHENATION, 0, false},
        {"hyphenate:false,", "hyphenate:false,", LITRYN_COMPOSITION_HYPHENATION, 0, false},
        {"hyphenate:false,", "", LITRYN_COMPOSITION_HYPHENATION, 0, true},
        {"hyphenate:false,\r\n -- keep\r\n protrusion:false,", "\r\n -- keep\r\n protrusion:false,",
         LITRYN_COMPOSITION_HYPHENATION, 0, true},
        {"protrusion:false,\r\n -- keep\r\n hyphenate:false,", "protrusion:false,\r\n -- keep\r\n ",
         LITRYN_COMPOSITION_HYPHENATION, 0, true},
        {"", "word-spacing:(max:120%),", LITRYN_COMPOSITION_WORD_SPACING_MAX, 120, false},
        {"hyphenate:true,", "word-spacing:(max:120%),hyphenate:true,",
         LITRYN_COMPOSITION_WORD_SPACING_MAX, 120, false},
        /* A part writes only itself; its siblings stay as written. */
        {"word-spacing:(min:90%),", "word-spacing:(max:120%,min:90%),",
         LITRYN_COMPOSITION_WORD_SPACING_MAX, 120, false},
        {"word-spacing:(max:120%,min:90%),", "word-spacing:(min:90%),",
         LITRYN_COMPOSITION_WORD_SPACING_MAX, 0, true},
        {"word-spacing:(max:120%),", "", LITRYN_COMPOSITION_WORD_SPACING_MAX, 0, true},
        {"hyphenate:true,word-spacing:(max:120%),", "hyphenate:true,",
         LITRYN_COMPOSITION_WORD_SPACING_MAX, 0, true},
        {"word-spacing:(\r\n -- keep\r\n ),", "word-spacing:(\r\n -- keep\r\n max:120%),",
         LITRYN_COMPOSITION_WORD_SPACING_MAX, 120, false},
        {"word-spacing:(min:90%,desired:100%),", "word-spacing:(min:80%,desired:100%),",
         LITRYN_COMPOSITION_WORD_SPACING_MIN, 80, false},
        {"", "glyph-scaling:(max:100.4%),", LITRYN_COMPOSITION_GLYPH_SCALING_MAX, 1004000, false},
        {"glyph-scaling:(max:100.4%),", "", LITRYN_COMPOSITION_GLYPH_SCALING_MAX, 0, true},
        {"glyph-scaling:(max:100.4%,min:99.999%),", "glyph-scaling:(min:99.999%),",
         LITRYN_COMPOSITION_GLYPH_SCALING_MAX, 0, true},
        /* A commented record cannot be replaced; removing its last part keeps the comment. */
        {"glyph-scaling:(\r\n -- keep\r\n max:100.4%),", "glyph-scaling:(\r\n -- keep\r\n ),",
         LITRYN_COMPOSITION_GLYPH_SCALING_MAX, 0, true},
        {"letter-spacing:(min:-0.2%),", "letter-spacing:(max:0.3%,min:-0.2%),",
         LITRYN_COMPOSITION_LETTER_SPACING_MAX, 30, false},
        {"letter-spacing:(min:-0.2%),", "letter-spacing:(min:-0.5%),",
         LITRYN_COMPOSITION_LETTER_SPACING_MIN, -50, false},
        {"letter-spacing:(min:-0.5%),", "letter-spacing:(min:-0.5%),",
         LITRYN_COMPOSITION_LETTER_SPACING_MIN, -50, false},
        /* A written desired value is a part like the others: it stays beside the part set or
         * reset. */
        {"letter-spacing:(desired:0%),", "letter-spacing:(min:-0.5%,desired:0%),",
         LITRYN_COMPOSITION_LETTER_SPACING_MIN, -50, false},
        {"letter-spacing:(desired:0%,max:0.3%),", "letter-spacing:(min:-0.5%,desired:0%,max:0.3%),",
         LITRYN_COMPOSITION_LETTER_SPACING_MIN, -50, false},
        {"letter-spacing:(min:-0.5%,desired:0%),", "letter-spacing:(desired:0%),",
         LITRYN_COMPOSITION_LETTER_SPACING_MIN, 0, true},
        {"letter-spacing:(desired:0%,min:-0.5%),", "letter-spacing:(desired:0%),",
         LITRYN_COMPOSITION_LETTER_SPACING_MIN, 0, true},
        /* Desired values are set and reset as parts. */
        {"", "word-spacing:(desired:90%),", LITRYN_COMPOSITION_WORD_SPACING_DESIRED, 90, false},
        {"word-spacing:(min:70%),", "word-spacing:(desired:95%,min:70%),",
         LITRYN_COMPOSITION_WORD_SPACING_DESIRED, 95, false},
        {"word-spacing:(desired:95%,min:70%),", "word-spacing:(desired:105%,min:70%),",
         LITRYN_COMPOSITION_WORD_SPACING_DESIRED, 105, false},
        {"word-spacing:(desired:95%,min:70%),", "word-spacing:(min:70%),",
         LITRYN_COMPOSITION_WORD_SPACING_DESIRED, 0, true},
        {"glyph-scaling:(min:98%),", "glyph-scaling:(desired:100%,min:98%),",
         LITRYN_COMPOSITION_GLYPH_SCALING_DESIRED, 1000000, false},
        {"glyph-scaling:(min:98%),", NULL, LITRYN_COMPOSITION_GLYPH_SCALING_DESIRED, 990000, false},
        {"letter-spacing:(max:1%),", "letter-spacing:(desired:0.25%,max:1%),",
         LITRYN_COMPOSITION_LETTER_SPACING_DESIRED, 25, false},
        {"letter-spacing:(desired:0%),", "letter-spacing:(desired:0%),",
         LITRYN_COMPOSITION_LETTER_SPACING_MIN, 0, true},
        {"", "protrusion:true,", LITRYN_COMPOSITION_PROTRUSION, 1, false},
        {"protrusion:true,", "protrusion:false,", LITRYN_COMPOSITION_PROTRUSION, 0, false},
        {"protrusion:true,", "", LITRYN_COMPOSITION_PROTRUSION, 0, true},
        {"", "", LITRYN_COMPOSITION_HYPHENATION, 0, true},
        /* Outside a part's range, a record field, and a value of another kind. */
        {"letter-spacing:(min:-0.2%),", NULL, LITRYN_COMPOSITION_LETTER_SPACING_MIN, -501, false},
        {"word-spacing:(max:120%),", NULL, LITRYN_COMPOSITION_WORD_SPACING_MAX, 49, false},
        {"glyph-scaling:(min:99%),", NULL, LITRYN_COMPOSITION_GLYPH_SCALING_MIN, 1020001, false},
        {"word-spacing:(min:70%),", NULL, LITRYN_COMPOSITION_WORD_SPACING_DESIRED, 201, false},
        {"glyph-scaling:(min:99%),", NULL, LITRYN_COMPOSITION_GLYPH_SCALING, 1000000, false},
        /* An option of no name is left out, kept as written beside the field set. */
        {"font-expansion:on,", "glyph-scaling:(max:101%),font-expansion:on,",
         LITRYN_COMPOSITION_GLYPH_SCALING_MAX, 1010000, false},
        {"protrusion:yes,", NULL, LITRYN_COMPOSITION_PROTRUSION, 0, false},
        {"hyphenate:\n -- inside binding\n false,", NULL, LITRYN_COMPOSITION_HYPHENATION, 0, true},
        {"unknown:off,", "hyphenate:false,unknown:off,", LITRYN_COMPOSITION_HYPHENATION, 0, false},
        {"hyphenate:true,hyphenate:false,", NULL, LITRYN_COMPOSITION_HYPHENATION, 0, false},
    };

    for (size_t row = 0; row < sizeof(rows) / sizeof(rows[0]); ++row)
    {
        const char *prefix = "\xef\xbb\xbf\\style(basic,align:justify)"
                             "\n\\document(style:basic)\n"
                             "\\page(p,width:6in,height:8in,bleed:0in)\n"
                             "\\style(base,hyphenate:true,"
                             "word-spacing:(max:120%))\n"
                             "\\style(leaf,";
        const char *suffix = "base:base)\n"
                             "\\story(s,through:[]){\\block(leaf){Exact\r\n"
                             "-- comment\r\n"
                             "Text --help}}\n";
        char text[2048], expected[2048], result[2048];
        const int length = snprintf(text, sizeof(text), "%s%s%s", prefix, rows[row].before, suffix);
        const int wanted = snprintf(expected, sizeof(expected), "%s%s%s", prefix,
                                    rows[row].after ? rows[row].after : rows[row].before, suffix);
        CHECK(length > 0 && (size_t)length < sizeof(text) && wanted > 0 &&
              (size_t)wanted < sizeof(expected));
        fixture f = {0};
        const litryn_allocator a = litryn_allocator_system();
        const litryn_source_id id = {91};
        CHECK(litryn_source_create(a, text, (size_t)length, &f.source) == LITRYN_OK);
        CHECK(litryn_token_stream_create(a, &f.tokens) == LITRYN_OK);
        CHECK(litryn_syntax_tree_create(a, &f.syntax) == LITRYN_OK);
        CHECK(litryn_token_stream_lex(f.tokens, f.source, 1) == LITRYN_OK);
        CHECK(litryn_syntax_tree_parse(f.syntax, f.source, f.tokens, 1) == LITRYN_OK);
        CHECK(litryn_authored_lower_full(a, f.source, f.syntax, id, &f.authored) == LITRYN_OK);
        litryn_publishing_report graph;
        CHECK(litryn_publishing_build_libraries(a, f.source, id, f.authored, NULL, NULL, &graph) ==
              LITRYN_OK);
        if (!rows[row].after && !graph.result)
        {
            /* Refused in the graph, before any plan. */
            destroy(&f);
            continue;
        }
        CHECK(graph.result);
        char bytes[640];
        memset(bytes, 0x5a, sizeof(bytes));
        litryn_publishing_style_plan plan = {0};
        if (!rows[row].after)
        {
            const litryn_publishing_style_plan untouched = plan;
            CHECK(litryn_composition_style_plan(a, f.source, id, f.authored, graph.result, 1,
                                                "leaf", rows[row].field, rows[row].value,
                                                rows[row].inherit, bytes, sizeof(bytes),
                                                &plan) != LITRYN_OK);
            CHECK(!memcmp(&plan, &untouched, sizeof(plan)));
            for (size_t i = 0; i < sizeof(bytes); ++i)
            {
                CHECK(bytes[i] == 0x5a);
            }
            litryn_publishing_report_destroy(&graph);
            destroy(&f);
            continue;
        }
        CHECK(litryn_composition_style_plan(a, f.source, id, f.authored, graph.result, 1, "leaf",
                                            rows[row].field, rows[row].value, rows[row].inherit,
                                            bytes, sizeof(bytes), &plan) == LITRYN_OK);
        CHECK((plan.count == 0) == !strcmp(rows[row].before, rows[row].after));
        const litryn_publishing_style_plan original = plan;
        const litryn_composition_field invalid_fields[] = {
            LITRYN_COMPOSITION_FIELD_COUNT,      LITRYN_COMPOSITION_WORD_SPACING,
            LITRYN_COMPOSITION_SCORING,          LITRYN_COMPOSITION_PROTRUSION,
            LITRYN_COMPOSITION_WORD_SPACING_MAX, LITRYN_COMPOSITION_LETTER_SPACING_MAX,
            LITRYN_COMPOSITION_GLYPH_SCALING,    LITRYN_COMPOSITION_LETTER_SPACING,
            LITRYN_COMPOSITION_GLYPH_SCALING_MIN};
        for (size_t i = 0; i < sizeof(invalid_fields) / sizeof(invalid_fields[0]); ++i)
        {
            CHECK(litryn_composition_style_plan(a, f.source, id, f.authored, graph.result, 1,
                                                "leaf", invalid_fields[i], 20001, false, bytes,
                                                sizeof(bytes), &plan) != LITRYN_OK);
            CHECK(!memcmp(&plan, &original, sizeof(plan)));
        }
        test_allocator_state memory = {0};
        CHECK(litryn_composition_style_plan(test_allocator_make(&memory), f.source, id, f.authored,
                                            graph.result, 1, "leaf", rows[row].field,
                                            rows[row].value, rows[row].inherit, bytes,
                                            sizeof(bytes), &plan) == LITRYN_OK);
        const size_t sites = memory.attempts;
        for (size_t fail = 1; fail <= sites; ++fail)
        {
            memory.fail_on_attempt = memory.attempts + fail;
            CHECK(litryn_composition_style_plan(
                      test_allocator_make(&memory), f.source, id, f.authored, graph.result, 1,
                      "leaf", rows[row].field, rows[row].value, rows[row].inherit, bytes,
                      sizeof(bytes), &plan) == LITRYN_ERROR_OUT_OF_MEMORY);
            CHECK(!memcmp(&plan, &original, sizeof(plan)) && !memory.live_count &&
                  !memory.metadata_error);
        }
        memory.fail_on_attempt = 0;

        if (plan.count)
        {
            char unchanged[sizeof(bytes)];
            memset(unchanged, 0x5a, sizeof(unchanged));
            memcpy(bytes, unchanged, sizeof(bytes));
            litryn_publishing_style_plan keep = plan;
            CHECK(litryn_composition_style_plan(a, f.source, id, f.authored, graph.result, 2,
                                                "leaf", rows[row].field, rows[row].value,
                                                rows[row].inherit, bytes, sizeof(bytes),
                                                &plan) != LITRYN_OK);
            CHECK(!memcmp(&keep, &plan, sizeof(plan)) && !memcmp(bytes, unchanged, sizeof(bytes)));
            CHECK(litryn_composition_style_plan(a, f.source, id, f.authored, graph.result, 1,
                                                "leaf", rows[row].field, rows[row].value,
                                                rows[row].inherit, bytes, sizeof(bytes),
                                                &plan) == LITRYN_OK);
        }
        CHECK(litryn_source_apply(f.source, 1, plan.edits, plan.count) == LITRYN_OK);
        if (litryn_source_length(f.source) != (size_t)wanted)
        {
            const size_t got = litryn_source_length(f.source);
            if (got < sizeof(result) &&
                litryn_source_copy(f.source, litryn_source_revision(f.source), 0, got, result) ==
                    LITRYN_OK)
            {
                fprintf(stderr, "composition declaration row %zu: got %.*s\n", row, (int)got,
                        result);
            }
        }
        CHECK(litryn_source_length(f.source) == (size_t)wanted);
        CHECK(litryn_source_copy(f.source, litryn_source_revision(f.source), 0, (size_t)wanted,
                                 result) == LITRYN_OK);
        if (memcmp(result, expected, (size_t)wanted))
        {
            fprintf(stderr, "composition declaration row %zu: %.*s\n", row, wanted, result);
        }
        CHECK(!memcmp(result, expected, (size_t)wanted));
        litryn_publishing_report_destroy(&graph);
        litryn_authored_result_destroy(f.authored);
        f.authored = NULL;
        const litryn_u64 revision = litryn_source_revision(f.source);
        CHECK(litryn_token_stream_lex(f.tokens, f.source, revision) == LITRYN_OK);
        CHECK(litryn_syntax_tree_parse(f.syntax, f.source, f.tokens, revision) == LITRYN_OK);
        CHECK(litryn_authored_lower_full(a, f.source, f.syntax, id, &f.authored) == LITRYN_OK);
        CHECK(litryn_publishing_build_libraries(a, f.source, id, f.authored, NULL, NULL, &graph) ==
                  LITRYN_OK &&
              graph.result);
        litryn_composition_resolution resolution;
        CHECK(litryn_composition_resolve_publishing(a, f.source, id, f.authored, NULL, graph.result,
                                                    0, &resolution) == LITRYN_OK);
        CHECK(resolution.outcome == LITRYN_DOCUMENT_CONFIG_RESOLVED);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    return true;
}

/* `composer` is one composition field (LANGUAGE §6): each cascade level supplies it, a style
 * or block writing only it resolves a composition of its own, and an unknown choice refuses. */
static bool composer_levels(void)
{
    const char *text = "\\style(basic,composer:line)\n"
                       "\\document(style:basic)\n"
                       "\\style(Parent,composer:paragraph)\n"
                       "\\style(Body,base:Parent,leading:14pt)\n"
                       "\\style(Plain,leading:12pt)\n"
                       "\\story(s,through:[]){\\block(Body,composer:line){Text}}\n";
    fixture f = {0};
    const litryn_allocator a = litryn_allocator_system();
    const litryn_source_id id = {91};
    CHECK(litryn_source_create(a, text, strlen(text), &f.source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(a, &f.tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(a, &f.syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(f.tokens, f.source, 1) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(f.syntax, f.source, f.tokens, 1) == LITRYN_OK);
    CHECK(litryn_authored_lower_full(a, f.source, f.syntax, id, &f.authored) == LITRYN_OK);
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(a, f.source, id, f.authored, NULL, NULL, &graph) ==
              LITRYN_OK &&
          graph.result);
    litryn_composition_resolution r;
    /* The document's style: every story's, present though it writes nothing else. */
    CHECK(litryn_composition_resolve_publishing(a, f.source, id, f.authored, NULL, graph.result, 0,
                                                &r) == LITRYN_OK);
    CHECK(r.outcome == LITRYN_DOCUMENT_CONFIG_RESOLVED && r.spec.present &&
          r.spec.composer == LITRYN_COMPOSER_LINE &&
          r.scopes[LITRYN_COMPOSITION_COMPOSER] == LITRYN_COMPOSITION_DOCUMENT_SCOPE);
    /* A paragraph style's base over the document's. */
    CHECK(litryn_composition_resolve_scope(a, f.source, id, f.authored, NULL, graph.result, 0,
                                           "Body", litryn_authored_handle_null(), &r) == LITRYN_OK);
    CHECK(r.outcome == LITRYN_DOCUMENT_CONFIG_RESOLVED &&
          r.spec.composer == LITRYN_COMPOSER_PARAGRAPH &&
          r.scopes[LITRYN_COMPOSITION_COMPOSER] == LITRYN_COMPOSITION_PARAGRAPH_SCOPE);
    /* A style writing none takes the document's. */
    CHECK(litryn_composition_resolve_scope(a, f.source, id, f.authored, NULL, graph.result, 0,
                                           "Plain", litryn_authored_handle_null(),
                                           &r) == LITRYN_OK);
    CHECK(r.spec.composer == LITRYN_COMPOSER_LINE &&
          r.scopes[LITRYN_COMPOSITION_COMPOSER] == LITRYN_COMPOSITION_DOCUMENT_SCOPE);
    /* Whether an element styled by it resolves a composition of its own: a composer is one. */
    bool writes = false;
    litryn_flow_budget budget = {.max_visits = 1000, .max_bytes = 100000};
    CHECK(litryn_composition_style_writes(f.source, id, f.authored, &budget, graph.result, "Body",
                                          &writes) == LITRYN_OK &&
          writes);
    CHECK(litryn_composition_style_writes(f.source, id, f.authored, &budget, graph.result, "Plain",
                                          &writes) == LITRYN_OK &&
          !writes);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    /* The field's values, generated and from a script, as source spells them. */
    litryn_composition_spec spec = litryn_composition_defaults();
    char spelled[64];
    CHECK(spec.composer == LITRYN_COMPOSER_PARAGRAPH);
    CHECK(litryn_composition_set(&spec, LITRYN_COMPOSITION_COMPOSER, 1) ==
              LITRYN_DOCUMENT_CONFIG_RESOLVED &&
          litryn_composition_value(&spec, LITRYN_COMPOSITION_COMPOSER) == 1 &&
          litryn_composition_value_text(LITRYN_COMPOSITION_COMPOSER, 1, spelled) == LITRYN_OK &&
          !strcmp(spelled, "line"));
    CHECK(litryn_composition_set(&spec, LITRYN_COMPOSITION_COMPOSER, 2) ==
          LITRYN_DOCUMENT_CONFIG_BOUNDS);
    CHECK(litryn_composition_apply(&spec, "composer", (const unsigned char *)"paragraph", 9,
                                   NULL) == LITRYN_DOCUMENT_CONFIG_RESOLVED &&
          spec.composer == LITRYN_COMPOSER_PARAGRAPH);
    CHECK(litryn_composition_apply(&spec, "composer", (const unsigned char *)"best", 4, NULL) ==
          LITRYN_DOCUMENT_CONFIG_UNSUPPORTED);
    CHECK(composition_case("\\style(basic,composer:line)\n\\document(style:basic)\nText",
                           LITRYN_DOCUMENT_CONFIG_RESOLVED, true, false, 33, 20));
    CHECK(composition_case("\\style(basic,composer:best)\n\\document(style:basic)\nText",
                           LITRYN_DOCUMENT_CONFIG_UNSUPPORTED, false, false, 0, 0));
    puts("PASS composer is one composition field: document, paragraph style chain and default "
         "levels, composer-only styles resolve, generated and script values");
    return true;
}

static bool composition_scopes(void)
{
    const char *text = "\\style(basic,align:justify,word-spacing:(max:130%))\n"
                       "\\document(style:basic)\n"
                       "\\page(p,width:6in,height:9in)\n"
                       "\\style(Parent,word-spacing:(max:120%))\n"
                       "\\style(Body,base:Parent,hyphenate:false)\n"
                       "\\style(Local,hyphenate:true,scoring:(line-penalty:10))\n"
                       "\\story(s,through:[]){\\block(Body){Text}}\n";
    fixture f = {0};
    const litryn_allocator a = litryn_allocator_system();
    const litryn_source_id id = {91};
    CHECK(litryn_source_create(a, text, strlen(text), &f.source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(a, &f.tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(a, &f.syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(f.tokens, f.source, 1) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(f.syntax, f.source, f.tokens, 1) == LITRYN_OK);
    CHECK(litryn_authored_lower_full(a, f.source, f.syntax, id, &f.authored) == LITRYN_OK);
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(a, f.source, id, f.authored, NULL, NULL, &graph) ==
              LITRYN_OK &&
          graph.result);
    litryn_publishing_view view;
    /* The three declared styles, then the document's own (the `\\document` call's), last. */
    CHECK(litryn_publishing_get(graph.result, &view) == LITRYN_OK && view.style_count == 5);
    litryn_composition_resolution r;
    test_allocator_state memory = {0};
    const litryn_authored_handle local = view.styles[3].composition;
    CHECK(litryn_composition_resolve_scope(test_allocator_make(&memory), f.source, id, f.authored,
                                           NULL, graph.result, 0, "Body", local, &r) == LITRYN_OK);
    CHECK(r.outcome == LITRYN_DOCUMENT_CONFIG_RESOLVED && r.spec.hyphenation &&
          LITRYN_RANGE_STRETCH(r.spec.word_spacing) == 20 &&
          LITRYN_RANGE_SHRINK(r.spec.word_spacing) == 20 && r.spec.scoring[0] == 10 &&
          r.spec.scoring[1] == 100);
    CHECK(r.scopes[LITRYN_COMPOSITION_ALIGNMENT] == LITRYN_COMPOSITION_DOCUMENT_SCOPE);
    CHECK(r.scopes[LITRYN_COMPOSITION_WORD_SPACING_MIN] == LITRYN_COMPOSITION_ENGINE_SCOPE);
    CHECK(r.scopes[LITRYN_COMPOSITION_AUTOMATIC_PENALTY] == LITRYN_COMPOSITION_ENGINE_SCOPE);
    CHECK(r.scopes[LITRYN_COMPOSITION_WORD_SPACING_MAX] == LITRYN_COMPOSITION_PARAGRAPH_SCOPE);
    CHECK(r.scopes[LITRYN_COMPOSITION_HYPHENATION] == LITRYN_COMPOSITION_LOCAL_SCOPE);
    /* A deliberate local value equal to the default retains its actual supplier. */
    CHECK(r.scopes[LITRYN_COMPOSITION_LINE_PENALTY] == LITRYN_COMPOSITION_LOCAL_SCOPE &&
          litryn_authored_handle_equal(r.records[LITRYN_COMPOSITION_LINE_PENALTY], local));
    CHECK(litryn_authored_handle_equal(r.records[LITRYN_COMPOSITION_WORD_SPACING_MAX],
                                       view.styles[1].composition));
    const size_t sites = memory.attempts;
    for (size_t fail = 1; fail <= sites; ++fail)
    {
        memory.fail_on_attempt = memory.attempts + fail;
        litryn_composition_resolution untouched = r;
        CHECK(litryn_composition_resolve_scope(test_allocator_make(&memory), f.source, id,
                                               f.authored, NULL, graph.result, 0, "Body", local,
                                               &untouched) == LITRYN_ERROR_OUT_OF_MEMORY &&
              !memcmp(&untouched, &r, sizeof(r)) && !memory.live_count);
    }
    CHECK(litryn_composition_resolve_scope(a, f.source, id, f.authored, NULL, graph.result, 0,
                                           "Body", litryn_authored_handle_null(), &r) == LITRYN_OK);
    CHECK(!r.spec.hyphenation &&
          r.scopes[LITRYN_COMPOSITION_HYPHENATION] == LITRYN_COMPOSITION_PARAGRAPH_SCOPE &&
          r.scopes[LITRYN_COMPOSITION_LINE_PENALTY] == LITRYN_COMPOSITION_ENGINE_SCOPE);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    puts("PASS native composition cascade and exact supplying scopes: "
         "document/base/paragraph/local, explicit equal value, reset and allocation refusal");
    return true;
}

/* Whether place `at` stands between two bytes of one name or number. */
static bool inside_word(const char *text, size_t at)
{
    static const char more[] = ".-_%";
    return at && text[at] && (isalnum((unsigned char)text[at - 1]) || strchr(more, text[at - 1])) &&
           (isalnum((unsigned char)text[at]) || strchr(more, text[at]));
}

/* The first \\block of `text` with its own options changed by the planner: `expected` is the
 * text after the edit, which changes whole words, or NULL when the planner refuses. */
static bool options_case(const char *text, const char *subject, const litryn_option_change *changes,
                         size_t count, const char *expected)
{
    fixture f = {0};
    const litryn_allocator a = litryn_allocator_system();
    const litryn_source_id id = {93};
    CHECK(litryn_source_create(a, text, strlen(text), &f.source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(a, &f.tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(a, &f.syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(f.tokens, f.source, 1) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(f.syntax, f.source, f.tokens, 1) == LITRYN_OK);
    CHECK(litryn_authored_lower_full(a, f.source, f.syntax, id, &f.authored) == LITRYN_OK);
    const size_t at = (size_t)(strstr(text, "\\block") - text);
    litryn_authored_handle call = litryn_authored_handle_null();
    for (litryn_authored_handle h = litryn_authored_handle_null();
         litryn_authored_result_next_node(f.authored, &h);)
    {
        litryn_authored_node_info n;
        litryn_authored_origin o;
        if (litryn_authored_result_node(f.authored, h, &n) == LITRYN_OK &&
            n.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION && n.origin_count &&
            litryn_authored_result_origin(f.authored, h, 0, &o) == LITRYN_OK && o.start == at)
        {
            call = h;
        }
    }
    CHECK(litryn_authored_handle_is_valid(call));
    litryn_vector bytes;
    CHECK(litryn_vector_init(&bytes, a, 1, 1) == LITRYN_OK);
    litryn_source_edit edit;
    const litryn_result r = litryn_options_plan(a, f.source, id, 1, f.authored, call, subject,
                                                changes, count, &bytes, &edit, false);
    if (!expected)
    {
        if (r != LITRYN_ERROR_INVALID_ARGUMENT)
            fprintf(stderr, "options plan not refused (%d): %s\n", r, text);
        CHECK(r == LITRYN_ERROR_INVALID_ARGUMENT);
    }
    else
    {
        CHECK(r == LITRYN_OK);
        char after[512];
        const size_t length = strlen(text);
        CHECK(length - edit.delete_length + edit.insert_length < sizeof(after));
        memcpy(after, text, edit.start);
        /* An edit inserting nothing carries no bytes (source.h: NULL iff the length is 0). */
        if (edit.insert_length)
            memcpy(after + edit.start, edit.insert, edit.insert_length);
        memcpy(after + edit.start + edit.insert_length, text + edit.start + edit.delete_length,
               length - edit.start - edit.delete_length);
        after[length - edit.delete_length + edit.insert_length] = 0;
        if (strcmp(after, expected))
            fprintf(stderr, "options plan: %s\nexpected %s\n", after, expected);
        CHECK(!strcmp(after, expected));
        CHECK(!(edit.delete_length || edit.insert_length) ||
              (!inside_word(text, edit.start) && !inside_word(after, edit.start) &&
               !inside_word(text, edit.start + edit.delete_length) &&
               !inside_word(after, edit.start + edit.insert_length)));
        /* Every allocation refused in turn: refused whole, nothing kept. */
        test_allocator_state memory = {0};
        litryn_source_edit untouched = {0};
        CHECK(litryn_options_plan(test_allocator_make(&memory), f.source, id, 1, f.authored, call,
                                  subject, changes, count, &bytes, &untouched, false) == LITRYN_OK);
        const size_t sites = memory.attempts;
        for (size_t fail = 1; fail <= sites; ++fail)
        {
            memory.fail_on_attempt = memory.attempts + fail;
            CHECK(litryn_options_plan(test_allocator_make(&memory), f.source, id, 1, f.authored,
                                      call, subject, changes, count, &bytes, &untouched,
                                      false) == LITRYN_ERROR_OUT_OF_MEMORY &&
                  !memory.live_count);
        }
    }
    litryn_vector_destroy(&bytes);
    destroy(&f);
    return true;
}

#define SPELLED(s) .spelling = (const unsigned char *)(s), .length = sizeof(s) - 1

static bool own_options(void)
{
    const litryn_option_change hyphenate_off = {.name = "hyphenate"};
    const litryn_option_change size = {.name = "font-size", SPELLED("12pt")};
    const litryn_option_change leading_off = {.name = "leading"};
    const litryn_option_change family_off = {.name = "font-family"};
    CHECK(options_case("\\block(Body,hyphenate:false){T}", NULL, &hyphenate_off, 1,
                       "\\block(Body){T}"));
    /* A list losing its last entry goes whole; a call with none gains one after its name. */
    CHECK(options_case("\\block(hyphenate:false){T}", NULL, &hyphenate_off, 1, "\\block{T}"));
    CHECK(options_case("\\block{T}", NULL, &size, 1, "\\block(font-size: 12pt){T}"));
    CHECK(options_case("\\block{T}", NULL, &hyphenate_off, 1, "\\block{T}"));
    /* The list's spacing is followed; a subject alone has none. */
    const litryn_option_change both[] = {size, leading_off};
    CHECK(options_case("\\block(Body, leading: 14pt){T}", NULL, both, 2,
                       "\\block(Body, font-size: 12pt){T}"));
    CHECK(options_case("\\block(Body, font-size: 9pt, leading: 14pt){T}", NULL, both, 2,
                       "\\block(Body, font-size: 12pt){T}"));
    /* One added takes a line of its own where each option there has one; in a list wrapped by
     * hand it goes on the last line. */
    CHECK(options_case("\\block(\n  leading: 14pt,\n  hyphenate: false\n){T}", NULL, &size, 1,
                       "\\block(\n  leading: 14pt,\n  hyphenate: false,\n  font-size: 12pt\n){T}"));
    CHECK(options_case("\\block(Body,\r\n  leading: 14pt){T}", NULL, &size, 1,
                       "\\block(Body,\r\n  leading: 14pt,\r\n  font-size: 12pt){T}"));
    CHECK(options_case("\\block(Body, leading: 14pt,\n  hyphenate: false){T}", NULL, &size, 1,
                       "\\block(Body, leading: 14pt,\n  hyphenate: false, font-size: 12pt){T}"));
    /* Parts of a record merge by name: written in place, removed, added together. */
    const litryn_option_change parts[] = {{.name = "word-spacing", .part = "min"},
                                          {.name = "word-spacing", .part = "max", SPELLED("130%")}};
    CHECK(options_case("\\block(Body,word-spacing:(min:80%,max:120%)){T}", NULL, parts, 2,
                       "\\block(Body,word-spacing:(max:130%)){T}"));
    const litryn_option_change gone[] = {{.name = "word-spacing", .part = "min"},
                                         {.name = "word-spacing", .part = "max"}};
    CHECK(options_case("\\block(Body,word-spacing:(min:80%,max:120%)){T}", NULL, gone, 2,
                       "\\block(Body){T}"));
    const litryn_option_change added[] = {{.name = "word-spacing", .part = "min", SPELLED("90%")},
                                          {.name = "word-spacing", .part = "max", SPELLED("110%")}};
    CHECK(options_case("\\block(Body){T}", NULL, added, 2,
                       "\\block(Body, word-spacing: (min: 90%, max: 110%)){T}"));
    CHECK(options_case("\\block(Body,leading:2pt){T}", NULL, added, 2,
                       "\\block(Body,leading:2pt,word-spacing:(min:90%,max:110%)){T}"));
    CHECK(options_case("\\block(Body,word-spacing:100%){T}", NULL, added, 2, NULL));
    /* The subject replaced or written first. */
    CHECK(options_case("\\block(Body,hyphenate:false){T}", "New", &hyphenate_off, 1,
                       "\\block(New){T}"));
    CHECK(options_case("\\block(hyphenate:false){T}", "New", NULL, 0,
                       "\\block(New,hyphenate:false){T}"));
    CHECK(options_case("\\block{T}", "New", NULL, 0, "\\block(New){T}"));
    /* Before an option that starts its line it takes a line of its own. */
    CHECK(options_case("\\block(\n  hyphenate: false\n){T}", "New", NULL, 0,
                       "\\block(\n  New,\n  hyphenate: false\n){T}"));
    CHECK(options_case("\\block(\r\n\t-- a\r\n\tleading: 2pt, hyphenate: false){T}", "New", NULL, 0,
                       "\\block(\r\n\t-- a\r\n\tNew,\r\n\tleading: 2pt, hyphenate: false){T}"));
    /* An empty subject removes it; with nothing else written, the list goes too. */
    CHECK(options_case("\\block(Body, hyphenate: false){T}", "", NULL, 0,
                       "\\block(hyphenate: false){T}"));
    CHECK(options_case("\\block(Body){T}", "", NULL, 0, "\\block{T}"));
    CHECK(options_case("\\block(hyphenate:false){T}", "", NULL, 0, "\\block(hyphenate:false){T}"));
    CHECK(options_case("\\block{T}", "", NULL, 0, "\\block{T}"));
    /* One written by its name keeps it, wherever it stands, and an option beside it changes. */
    CHECK(options_case("\\block(leading: 2pt, style: Body){T}", "New", &size, 1,
                       "\\block(leading: 2pt, style: New, font-size: 12pt){T}"));
    CHECK(
        options_case("\\block(leading:2pt,style:Body){T}", "", NULL, 0, "\\block(leading:2pt){T}"));
    CHECK(options_case("\\block(style:Body){T}", NULL, &size, 1,
                       "\\block(style:Body,font-size:12pt){T}"));
    CHECK(options_case("\\block(leading: 2pt, hyphenate: false, style: Body){T}", NULL,
                       &leading_off, 1, "\\block(hyphenate: false, style: Body){T}"));
    CHECK(options_case("\\block(style: -- note\n Body){T}", "New", NULL, 0,
                       "\\block(style: -- note\n New){T}"));
    /* A comment in what goes refuses; one beside what stays is kept. */
    CHECK(
        options_case("\\block(Body, -- note\n hyphenate:false){T}", NULL, &hyphenate_off, 1, NULL));
    CHECK(options_case("\\block(Body,hyphenate:false -- note\n){T}", NULL, &hyphenate_off, 1,
                       "\\block(Body -- note\n){T}"));
    CHECK(options_case("\\block(Body,leading:2pt,hyphenate:false -- note\n){T}", NULL, &leading_off,
                       1, "\\block(Body,hyphenate:false -- note\n){T}"));
    CHECK(options_case("\\block(font-family:\"A--B\",leading:2pt){T}", NULL, &family_off, 1,
                       "\\block(leading:2pt){T}"));
    /* An option written twice, or changed twice, refuses. */
    CHECK(options_case("\\block(leading:1pt,leading:2pt){T}", NULL, &leading_off, 1, NULL));
    /* One written in place of another stands where that was, in the list's spacing; written
     * already, it stands where it is and the other goes; with neither written it comes last. */
    const litryn_option_change sized[] = {
        {.name = "font-size", SPELLED("12pt"), .instead = "leading"}};
    CHECK(options_case("\\block(Body, leading: 14pt, hyphenate: false){T}", NULL, sized, 1,
                       "\\block(Body, font-size: 12pt, hyphenate: false){T}"));
    CHECK(options_case("\\block(leading:14pt){T}", NULL, sized, 1, "\\block(font-size:12pt){T}"));
    CHECK(options_case("\\block(font-size: 9pt, hyphenate: false, leading: 14pt){T}", NULL, sized,
                       1, "\\block(font-size: 12pt, hyphenate: false){T}"));
    CHECK(options_case("\\block(hyphenate: false){T}", NULL, sized, 1,
                       "\\block(hyphenate: false, font-size: 12pt){T}"));
    CHECK(options_case("\\block(leading: -- note\n 14pt){T}", NULL, sized, 1, NULL));
    const litryn_option_change both_ways[] = {sized[0], leading_off};
    CHECK(options_case("\\block(leading: 14pt){T}", NULL, both_ways, 2, NULL));
    const litryn_option_change twice[] = {leading_off, leading_off};
    CHECK(options_case("\\block(leading:1pt){T}", NULL, twice, 2, NULL));
    /* A value changed in part keeps its comments; written anew it would lose them. */
    const litryn_option_change part_changed = {
        .name = "column-widths", SPELLED("[1fr, -- wide\n 3fr]"), .exact = true};
    const litryn_option_change anew = {.name = "column-widths", SPELLED("[1fr, 3fr]")};
    static const char widths[] = "\\block(column-widths:[1fr, -- wide\n 2fr]){T}";
    CHECK(options_case(widths, NULL, &part_changed, 1,
                       "\\block(column-widths:[1fr, -- wide\n 3fr]){T}"));
    CHECK(options_case(widths, NULL, &anew, 1, NULL));
    /* A problem in the call's body is no matter, one in its options refuses. */
    CHECK(options_case("\\block(leading: 2pt){\\nosuch{T}}", NULL, &leading_off, 1,
                       "\\block{\\nosuch{T}}"));
    CHECK(options_case("\\block(leading: 2pt, hyphenate:){T}", NULL, &leading_off, 1, NULL));
    puts("PASS a call's own options written, removed and added as one edit: records by part, "
         "subject written or removed, spacing followed, comments kept or refused, problems in the "
         "body left alone, allocation refusal");
    return true;
}

/* `text` with `language`'s exceptions written as `words`: `expected` is the text after the edit
 * (NULL when refused); `declared`, when given, the \document declared in its place. */
static bool exceptions_case(const char *text, const char *language, const char *words,
                            const char *expected, const char *declared)
{
    fixture f = {0};
    const litryn_allocator a = litryn_allocator_system();
    const litryn_source_id id = {93};
    CHECK(litryn_source_create(a, text, strlen(text), &f.source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(a, &f.tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(a, &f.syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(f.tokens, f.source, 1) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(f.syntax, f.source, f.tokens, 1) == LITRYN_OK);
    CHECK(litryn_authored_lower_full(a, f.source, f.syntax, id, &f.authored) == LITRYN_OK);
    litryn_vector bytes;
    CHECK(litryn_vector_init(&bytes, a, 1, 1) == LITRYN_OK);
    litryn_source_edit edit;
    bool declare = false;
    const litryn_result r =
        litryn_exceptions_plan(a, f.source, id, 1, f.authored, language, strlen(language), words,
                               strlen(words), &bytes, &edit, &declare, false);
    if (!expected)
    {
        CHECK(r == LITRYN_ERROR_INVALID_ARGUMENT && !bytes.length);
    }
    else
    {
        CHECK(r == LITRYN_OK);
        CHECK(declare == !!declared);
        CHECK(!declared ||
              (bytes.length == strlen(declared) && !memcmp(bytes.data, declared, bytes.length)));
        char after[512];
        const size_t length = strlen(text);
        CHECK(length - edit.delete_length + edit.insert_length < sizeof(after));
        memcpy(after, text, edit.start);
        if (edit.insert_length)
            memcpy(after + edit.start, edit.insert, edit.insert_length);
        memcpy(after + edit.start + edit.insert_length, text + edit.start + edit.delete_length,
               length - edit.start - edit.delete_length);
        after[length - edit.delete_length + edit.insert_length] = 0;
        if (strcmp(after, expected))
            fprintf(stderr, "exceptions plan: %s\nexpected %s\n", after, expected);
        CHECK(!strcmp(after, expected));
        test_allocator_state memory = {0};
        litryn_vector_clear(&bytes);
        CHECK(litryn_exceptions_plan(test_allocator_make(&memory), f.source, id, 1, f.authored,
                                     language, strlen(language), words, strlen(words), &bytes,
                                     &edit, &declare, false) == LITRYN_OK);
        const size_t sites = memory.attempts;
        for (size_t fail = 1; fail <= sites; ++fail)
        {
            litryn_vector_clear(&bytes);
            memory.fail_on_attempt = memory.attempts + fail;
            CHECK(litryn_exceptions_plan(test_allocator_make(&memory), f.source, id, 1, f.authored,
                                         language, strlen(language), words, strlen(words), &bytes,
                                         &edit, &declare, false) == LITRYN_ERROR_OUT_OF_MEMORY &&
                  !memory.live_count && !bytes.length);
        }
    }
    litryn_vector_destroy(&bytes);
    destroy(&f);
    return true;
}

static bool exceptions(void)
{
    static const char listed[] =
        "\\document(style: basic, hyphenate-exceptions: (en-us: [\"harbour-master\", "
        "\"lighthouse\"]))\n";
    /* A language's words written in place, added after the others, removed with the record when
     * the last. */
    CHECK(exceptions_case(listed, "en-us", "harbour-master",
                          "\\document(style: basic, hyphenate-exceptions: (en-us: "
                          "[\"harbour-master\"]))\n",
                          NULL));
    CHECK(exceptions_case(listed, "de", " Schiff-fahrt,See-hafen ",
                          "\\document(style: basic, hyphenate-exceptions: (en-us: "
                          "[\"harbour-master\", \"lighthouse\"], de: [\"Schiff-fahrt\", "
                          "\"See-hafen\"]))\n",
                          NULL));
    CHECK(exceptions_case(listed, "en-us", " , ", "\\document(style: basic)\n", NULL));
    CHECK(exceptions_case("\\document(style: basic)\n", "en-gb", "tide-way",
                          "\\document(style: basic, hyphenate-exceptions: (en-gb: "
                          "[\"tide-way\"]))\n",
                          NULL));
    /* A quote or backslash is escaped, for the graph to refuse as no word. */
    CHECK(exceptions_case("\\document(style: basic)\n", "en", "a\"b",
                          "\\document(style: basic, hyphenate-exceptions: (en: "
                          "[\"a\\\"b\"]))\n",
                          NULL));
    /* No \document: one to declare; nothing to remove is no edit. */
    CHECK(exceptions_case("\\style(basic)\n", "en-us", "tide-way", "\\style(basic)\n",
                          "\\document(hyphenate-exceptions: (en-us: [\"tide-way\"]))"));
    CHECK(exceptions_case("\\style(basic)\n", "en-us", "", "\\style(basic)\n", NULL));
    /* A tag that is no name, a control character. */
    CHECK(exceptions_case(listed, "en us", "tide-way", NULL, NULL));
    CHECK(exceptions_case(listed, "", "tide-way", NULL, NULL));
    CHECK(exceptions_case(listed, "en", "tide\x01way", NULL, NULL));
    puts("PASS one language's hyphenation exceptions written, added or removed as one part of "
         "\\document's record, or the record to declare one with; allocation refusal");
    return true;
}

/* Resolves `text`'s document composition: a refusal at `at` (its first `at_length` bytes) that
 * says `words` where given, or the list `table` it interns, sorted by scalar. */
static bool amounts_case(const char *text, litryn_document_config_outcome expected, const char *at,
                         size_t at_length, const char *words, const litryn_protrusion_amount *table,
                         size_t count)
{
    fixture f = {0};
    litryn_allocator a = litryn_allocator_system();
    litryn_source_id id = {91};
    CHECK(litryn_source_create(a, text, strlen(text), &f.source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(a, &f.tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(a, &f.syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(f.tokens, f.source, 1) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(f.syntax, f.source, f.tokens, 1) == LITRYN_OK);
    CHECK(litryn_authored_lower_full(a, f.source, f.syntax, id, &f.authored) == LITRYN_OK);
    litryn_composition_resolution r;
    CHECK(litryn_composition_resolve(a, f.source, id, f.authored, NULL, &r) == LITRYN_OK);
    unsigned char said[256];
    const size_t told = litryn_composition_explain(&r, said, sizeof(said));
    if (r.outcome != expected ||
        (at && (r.origin.start != (size_t)(at - text) || r.origin.length != at_length)) ||
        (words && (told != strlen(words) || memcmp(said, words, told))))
    {
        fprintf(stderr, "outcome %d at %zu+%zu, %.*s: %s\n", r.outcome, r.origin.start,
                r.origin.length, (int)told, (const char *)said, text);
        return false;
    }
    litryn_protrusion_tables tables;
    litryn_protrusion_tables_init(&tables, a);
    CHECK(litryn_composition_amounts_intern(a, &r, NULL, &tables) == LITRYN_OK);
    if (expected == LITRYN_DOCUMENT_CONFIG_RESOLVED && count)
    {
        const litryn_protrusion_amount *found = NULL;
        size_t found_count = 0;
        CHECK(r.spec.protrusion_amounts == litryn_protrusion_digest(table, count));
        CHECK(litryn_protrusion_find(&tables, r.spec.protrusion_amounts, &found, &found_count) &&
              found_count == count && !memcmp(found, table, count * sizeof(*table)));
    }
    else if (expected == LITRYN_DOCUMENT_CONFIG_RESOLVED)
    {
        CHECK(!r.spec.protrusion_amounts && !tables.lists.length);
    }
    litryn_protrusion_tables_destroy(&tables);
    /* Every allocation's failure is reported and leaves nothing behind. */
    test_allocator_state memory = {0};
    litryn_composition_resolution check;
    CHECK(litryn_composition_resolve(test_allocator_make(&memory), f.source, id, f.authored, NULL,
                                     &check) == LITRYN_OK);
    const size_t sites = memory.attempts;
    for (size_t i = 1; i <= sites; ++i)
    {
        memory.fail_on_attempt = memory.attempts + i;
        CHECK(litryn_composition_resolve(test_allocator_make(&memory), f.source, id, f.authored,
                                         NULL, &check) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    destroy(&f);
    return true;
}

/* `protrusion-amounts` (LANGUAGE "Justification"): a list of entries, each giving the characters
 * of its `characters` String their left and right hangs, in tenths of a percent from 0% to 100%;
 * a later entry overrides an earlier one side by side. A list along the style chain replaces the
 * one it inherits whole, `[]` being none. Each wrong value is a problem located at itself. */
static bool protrusion_amounts(void)
{
    const unsigned short unset = LITRYN_PROTRUSION_UNSET;
    const litryn_protrusion_amount two[] = {
        {0x2c, unset, 700}, {0x2e, 100, 1000}, {0x201c, 500, 0}};
    CHECK(amounts_case("\\style(basic,protrusion:true,protrusion-amounts:[(characters:\".,\","
                       "right:70%),(characters:\"\xe2\x80\x9c\",left:50%,right:0%),"
                       "(characters:\".\",left:10%,right:100%)])\n\\document(style:basic)\nText",
                       LITRYN_DOCUMENT_CONFIG_RESOLVED, NULL, 0, NULL, two, 3));
    const litryn_protrusion_amount tenth[] = {{0x41, 1, unset}};
    CHECK(amounts_case("\\style(basic,protrusion-amounts:[(characters:\"A\",left:0.1%)])\n"
                       "\\document(style:basic)\nText",
                       LITRYN_DOCUMENT_CONFIG_RESOLVED, NULL, 0, NULL, tenth, 1));
    /* A derived style's list replaces its base's whole; `[]` writes none. */
    const litryn_protrusion_amount derived[] = {{0x2c, 200, unset}};
    CHECK(amounts_case("\\style(base,protrusion-amounts:[(characters:\".\",right:50%)])\n"
                       "\\style(basic,base:base,protrusion-amounts:[(characters:\",\",left:20%)])\n"
                       "\\document(style:basic)\nText",
                       LITRYN_DOCUMENT_CONFIG_RESOLVED, NULL, 0, NULL, derived, 1));
    const litryn_protrusion_amount inherited[] = {{0x2e, unset, 500}};
    CHECK(amounts_case("\\style(base,protrusion-amounts:[(characters:\".\",right:50%)])\n"
                       "\\style(basic,base:base,align:justify)\n\\document(style:basic)\nText",
                       LITRYN_DOCUMENT_CONFIG_RESOLVED, NULL, 0, NULL, inherited, 1));
    CHECK(amounts_case(
        "\\style(base,protrusion-amounts:[(characters:\".\",right:50%)])\n"
        "\\style(basic,base:base,protrusion-amounts:[])\n\\document(style:basic)\nText",
        LITRYN_DOCUMENT_CONFIG_RESOLVED, NULL, 0, NULL, NULL, 0));

    static const struct
    {
        const char *value, *at;
        litryn_document_config_outcome outcome;
        const char *words;
    } bad[] = {
        /* Finer than a tenth of a percent, or past 0% to 100%, is refused, never rounded. */
        {"[(characters:\".\",right:100.05%)]", "100.05%", LITRYN_DOCUMENT_CONFIG_BOUNDS,
         "composition `protrusion-amounts.right` expects a Ratio from 0% to 100% of the edge "
         "cluster's unexpanded advance, to 0.1%: what it hangs at a line's right edge; an entry "
         "sets left, right or both"},
        {"[(characters:\".\",right:50.05%)]", "50.05%", LITRYN_DOCUMENT_CONFIG_BOUNDS, NULL},
        {"[(characters:\".\",left:101%)]", "101%", LITRYN_DOCUMENT_CONFIG_BOUNDS, NULL},
        {"[(characters:\".\",left:-1%)]", "-1%", LITRYN_DOCUMENT_CONFIG_BOUNDS, NULL},
        {"[(characters:\".\",left:1pt)]", "1pt", LITRYN_DOCUMENT_CONFIG_TYPE, NULL},
        {"[(characters:\".\",left:0.5)]", "0.5", LITRYN_DOCUMENT_CONFIG_TYPE, NULL},
        {"[(characters:\".\",left:true)]", "true", LITRYN_DOCUMENT_CONFIG_TYPE, NULL},
        {"[(characters:\"\",right:10%)]", "\"\"", LITRYN_DOCUMENT_CONFIG_BOUNDS,
         "composition `protrusion-amounts.characters` expects a nonempty String: each character "
         "of it takes its entry's left and right; required"},
        {"[(characters:3,left:1%)]", "3", LITRYN_DOCUMENT_CONFIG_TYPE, NULL},
        {"[(characters:\".\")]", "(characters:\".\")", LITRYN_DOCUMENT_CONFIG_MISSING,
         "composition `protrusion-amounts` entry sets neither left nor right; write one or both"},
        {"[(right:10%)]", "(right:10%)", LITRYN_DOCUMENT_CONFIG_MISSING, NULL},
        {"[(characters:\".\",top:1%)]", "top:1%", LITRYN_DOCUMENT_CONFIG_UNSUPPORTED,
         "composition `protrusion-amounts` entry has no field `top`; it accepts characters, left, "
         "right"},
        {"[(characters:\".\",left:1%,left:2%)]", "left:2%", LITRYN_DOCUMENT_CONFIG_CONFLICT, NULL},
        {"[1]", "1", LITRYN_DOCUMENT_CONFIG_TYPE,
         "composition `protrusion-amounts` expects an entry, or a list of entries, each with "
         "characters and left, right or both"},
        /* One entry alone is the list of it, refused as that entry would be. */
        {"(characters:\".\")", "(characters:\".\")", LITRYN_DOCUMENT_CONFIG_MISSING, NULL},
        {"true", "true", LITRYN_DOCUMENT_CONFIG_TYPE, NULL},
    };

    for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); ++i)
    {
        char text[512];
        snprintf(text, sizeof(text),
                 "\\style(basic,protrusion-amounts:%s)\n\\document(style:basic)\nText",
                 bad[i].value);
        /* Located within the value, not at an earlier byte that spells the same. */
        const char *where = strstr(strstr(text, bad[i].value), bad[i].at);
        CHECK(where != NULL &&
              amounts_case(text, bad[i].outcome, where, strlen(bad[i].at), bad[i].words, NULL, 0));
    }
    puts("PASS protrusion-amounts lists, their style-chain replacement and located refusals");
    return true;
}

/* An entry as the editor sends it: left, right, the characters' length, then the bytes padded to
 * eight; the bytes written. */
static size_t spelled_entry(unsigned char *out, litryn_u64 left, litryn_u64 right,
                            const char *characters, size_t count)
{
    const litryn_u64 words[3] = {left, right, count};
    for (size_t w = 0; w < 3; ++w)
    {
        for (size_t i = 0; i < 8; ++i)
        {
            out[w * 8 + i] = (unsigned char)(words[w] >> (56 - 8 * i));
        }
    }
    const size_t padded = (count + 7) / 8 * 8;
    memset(out + 24, 0, padded);
    memcpy(out + 24, characters, count);
    return 24 + padded;
}

/* `protrusion-amounts` spelled from the editor's entries: each side written as its exact shortest
 * percentage, `"` and `\` escaped, appended to what the vector holds; none spells nothing; a side
 * past 1000 or neither set, no characters, a length past the entries, padding cut short, malformed
 * UTF-8 or a control character refuses and leaves the vector as it was. */
static bool amounts_spelling(void)
{
    test_allocator_state memory = {0};
    litryn_vector out;
    CHECK(litryn_vector_init(&out, test_allocator_make(&memory), 1, 1) == LITRYN_OK);
    CHECK(litryn_vector_append(&out, "x", 1) == LITRYN_OK);
    unsigned char entries[256];
    size_t length = spelled_entry(entries, LITRYN_PROTRUSION_UNSET, 700, ".,", 2);
    length += spelled_entry(entries + length, 505, 0, "\xe2\x80\x9c\"\\", 5);
    length += spelled_entry(entries + length, 1000, LITRYN_PROTRUSION_UNSET, "12345678", 8);
    CHECK(litryn_protrusion_amounts_spell(entries, length, &out) == LITRYN_OK);
    static const char expected[] =
        "x[(characters: \".,\", right: 70%), (characters: \"\xe2\x80\x9c\\\"\\\\\", left: 50.5%, "
        "right: 0%), (characters: \"12345678\", left: 100%)]";
    CHECK(out.length == sizeof(expected) - 1 && !memcmp(out.data, expected, out.length));
    out.length = 1;
    CHECK(litryn_protrusion_amounts_spell(NULL, 0, &out) == LITRYN_OK && out.length == 1);
    /* One entry stands alone, without brackets. */
    length = spelled_entry(entries, LITRYN_PROTRUSION_UNSET, 700, ".,", 2);
    CHECK(litryn_protrusion_amounts_spell(entries, length, &out) == LITRYN_OK);
    static const char alone[] = "x(characters: \".,\", right: 70%)";
    CHECK(out.length == sizeof(alone) - 1 && !memcmp(out.data, alone, out.length));
    out.length = 1;

    static const struct
    {
        litryn_u64 left, right;
        const char *characters;
        size_t count;
    } refused[] = {{1001, LITRYN_PROTRUSION_UNSET, ".", 1},
                   {LITRYN_PROTRUSION_UNSET, LITRYN_PROTRUSION_UNSET, ".", 1},
                   {0, 0, "", 0},
                   {0, 0, "\xff", 1},
                   {0, 0, "\xe2\x80", 2},
                   {0, 0, "a\x7f", 2},
                   {0, 0, "a\nb", 3}};

    for (size_t i = 0; i < sizeof(refused) / sizeof(*refused); ++i)
    {
        /* After a good entry, so a refusal takes back what that one appended too. */
        size_t n = spelled_entry(entries, 0, 0, ".", 1);
        n += spelled_entry(entries + n, refused[i].left, refused[i].right, refused[i].characters,
                           refused[i].count);
        CHECK(litryn_protrusion_amounts_spell(entries, n, &out) != LITRYN_OK && out.length == 1);
    }
    /* A length past the entries, padding cut short, and entries not whole words. */
    length = spelled_entry(entries, 0, 0, "abc", 3);
    entries[23] = 40;
    CHECK(litryn_protrusion_amounts_spell(entries, length, &out) != LITRYN_OK && out.length == 1);
    entries[23] = 3;
    CHECK(litryn_protrusion_amounts_spell(entries, 24 + 3, &out) != LITRYN_OK && out.length == 1);
    CHECK(litryn_protrusion_amounts_spell(entries, 24, &out) != LITRYN_OK && out.length == 1);
    CHECK(litryn_protrusion_amounts_spell(entries, length, &out) == LITRYN_OK);
    litryn_vector_destroy(&out);
    CHECK(!memory.live_count);
    puts("PASS protrusion-amounts spelled from the editor's entries, exact and escaped, and "
         "refused whole");
    return true;
}

int main(void)
{
    return composition() && justification_ranges() && scoring_values() && named_composition() &&
                   long_style_chain() && composition_declaration_changes() &&
                   composition_scopes() && composer_levels() && own_options() && exceptions() &&
                   protrusion_amounts() && amounts_spelling()
               ? 0
               : 1;
}
