#include "document_config.h"
#include "litryn/lexer.h"
#include "litryn/syntax.h"
#include "test.h"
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
        CHECK(r.spec.objective == (strstr(text, "objective:score-only") ? 1u : 2u) &&
              LITRYN_RANGE_STRETCH(r.spec.word_spacing) == stretch &&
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
    CHECK(composition_case("\\style(basic,objective:fit-first)\n\\document(style:basic)\nText",
                           LITRYN_DOCUMENT_CONFIG_RESOLVED, true, false, 33, 20));
    CHECK(composition_case("\\style(basic,align:start)\n\\document(style:basic)\nText",
                           LITRYN_DOCUMENT_CONFIG_RESOLVED, true, false, 33, 20));
    CHECK(composition_case("Text", LITRYN_DOCUMENT_CONFIG_RESOLVED, false, false, 33, 20));
    /* Line breaking defaults to optimized; score-only optimization requires justify. */
    CHECK(composition_case("\\style(basic,objective:score-only)\n\\document(style:basic)\nText",
                           LITRYN_DOCUMENT_CONFIG_COMBINATION, false, false, 0, 0));
    CHECK(composition_case(
        "\\style(basic,objective:score-only,align:justify)\n\\document(style:basic)\nText",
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
                 "\\style(basic,%sobjective:score-only,align:justify,"
                 "hyphenate:true,word-spacing:(min:50%%,"
                 "max:200%%),glyph-scaling:(max:102%%),"
                 "letter-spacing:(min:-5%%,max:5%%),protrusion:true)\n\\document(style:basic%s)",
                 styles[i], orders[i]);
        CHECK(composition_case(text, LITRYN_DOCUMENT_CONFIG_RESOLVED, true, true, 100, 50));
    }
    CHECK(composition_case("\\style(basic, objective:fit-first,"
                           "align:start,hyphenate:true)\n\\document(style: basic)",
                           LITRYN_DOCUMENT_CONFIG_RESOLVED, true, false, 33, 20));
    const char *bad[] = {
        "objective:unknown",
        "policy:prose-v3",
        "objective:score-only,objective:score-only",
        "objective:\"score-only\"",
        "objective:score-only,language:da",
        "objective:score-only",
        "objective:score-only,hyphenate:true",
        "objective:score-only,letter-spacing:(max:1%)",
        "objective:score-only,glyph-scaling:(max:101%)",
        "objective:score-only,align:justify,letter-spacing:true",
        "objective:score-only,word-spacing:(max:201%)",
        "objective:score-only,word-spacing:(min:49%)",
        "objective:score-only,word-spacing:(min:75)",
        "objective:score-only,word-spacing:(min:99.9%)",
        "objective:score-only,align:justify,glyph-scaling:(min:97.9999%)",
        "objective:score-only,align:justify,letter-spacing:(max:5.01%)",
        "objective:score-only,align:justify,letter-spacing:(max:0pt)",
        "objective:score-only,align:justify,letter-spacing:(max:1% - 1%)",
        "objective:score-only,align:justify,letter-spacing:(max:0.002)",
        "objective:score-only,word-spacing:(max:150%,max:150%)",
        "objective:fit-first,line-breaking:greedy",
        /* Former profile selectors are ordinary unsupported spellings, not aliases. */
        "objective:score-only,align:justify,letter-spacing:(profile:latin-v1)",
        "objective:score-only,align:justify,glyph-scaling:(profile:latin-v1,max:100.0001%)",
        "objective:score-only,align:justify,protrusion:latin-v1",
        "objective:score-only,align:justify,glyph-scaling:latin-v1",
        "objective:score-only,align:justify,protrusion:True",
        "objective:score-only,align:justify,protrusion:()",
        "objective:score-only,align:justify,glyph-scaling:(max:100.0001%,max:100.0002%)",
        /* Exact Ratios refuse finer than the fixed encoding rather than rounding. */
        "objective:score-only,align:justify,glyph-scaling:(max:100.00001%)",
        "objective:score-only,word-spacing:(max:112.5%)",
        "objective:score-only,align:justify,glyph-scaling:(max:101%/3)",
        "objective:score-only,align:justify,letter-spacing:(min:-0.001%)",
        "objective:score-only,word-spacing:(min:-75%)",
        "objective:score-only,word-spacing:(max:10pt)",
        /* Encoded spellings are not author syntax. */
        "objective:score-only,word-spacing:(max-percent:150)",
        "objective:score-only,align:justify,glyph-scaling:(max-ppm:1010000)",
        /* A merged record keeps min <= desired <= max: here the defaults' desired values. */
        "objective:score-only,align:justify,letter-spacing:(min:0.5%)",
        "objective:score-only,align:justify,letter-spacing:(max:-0.5%)",
        "objective:score-only,align:justify,letter-spacing:(min:-5.01%)",
        "objective:score-only,align:justify,glyph-scaling:(min:100.0001%)",
        "objective:score-only,align:justify,glyph-scaling:(max:99.9999%)",
        "objective:score-only,align:justify,word-spacing:(min:101%)",
        "objective:score-only,align:justify,word-spacing:(max:99%)",
        /* A desired value past an inherited min or max, or written twice. */
        "objective:score-only,align:justify,word-spacing:(desired:134%)",
        "objective:score-only,align:justify,glyph-scaling:(min:98%,max:99.5%)",
        "objective:score-only,align:justify,letter-spacing:(desired:1%)",
        "objective:score-only,align:justify,letter-spacing:(desired:1pt)",
        "objective:score-only,align:justify,word-spacing:(desired:100%,desired:100%)",
        /* Removed spellings are simply unknown. */
        "objective:score-only,align:justify,font-expansion:on",
        "objective:score-only,align:justify,word-spacing:(stretch:20%)",
        "objective:score-only,align:justify,word-spacing:(shrink:10%)",
    };
    const litryn_document_config_outcome expected[] = {
        LITRYN_DOCUMENT_CONFIG_UNSUPPORTED,
        LITRYN_DOCUMENT_CONFIG_UNSUPPORTED,
        LITRYN_DOCUMENT_CONFIG_CONFLICT,
        LITRYN_DOCUMENT_CONFIG_TYPE,
        /* `language` is the style's text property; the composition alone refuses. */
        LITRYN_DOCUMENT_CONFIG_COMBINATION,
        LITRYN_DOCUMENT_CONFIG_COMBINATION,
        LITRYN_DOCUMENT_CONFIG_COMBINATION,
        LITRYN_DOCUMENT_CONFIG_COMBINATION,
        LITRYN_DOCUMENT_CONFIG_COMBINATION,
        LITRYN_DOCUMENT_CONFIG_TYPE,
        LITRYN_DOCUMENT_CONFIG_BOUNDS,
        LITRYN_DOCUMENT_CONFIG_BOUNDS,
        LITRYN_DOCUMENT_CONFIG_TYPE,
        LITRYN_DOCUMENT_CONFIG_BOUNDS,
        LITRYN_DOCUMENT_CONFIG_BOUNDS,
        LITRYN_DOCUMENT_CONFIG_BOUNDS,
        LITRYN_DOCUMENT_CONFIG_TYPE,
        LITRYN_DOCUMENT_CONFIG_UNSUPPORTED,
        LITRYN_DOCUMENT_CONFIG_TYPE,
        LITRYN_DOCUMENT_CONFIG_CONFLICT,
        LITRYN_DOCUMENT_CONFIG_UNSUPPORTED,
        LITRYN_DOCUMENT_CONFIG_UNSUPPORTED,
        LITRYN_DOCUMENT_CONFIG_UNSUPPORTED,
        LITRYN_DOCUMENT_CONFIG_TYPE,
        LITRYN_DOCUMENT_CONFIG_TYPE,
        LITRYN_DOCUMENT_CONFIG_TYPE,
        LITRYN_DOCUMENT_CONFIG_TYPE,
        LITRYN_DOCUMENT_CONFIG_CONFLICT,
        LITRYN_DOCUMENT_CONFIG_BOUNDS,
        LITRYN_DOCUMENT_CONFIG_BOUNDS,
        LITRYN_DOCUMENT_CONFIG_UNSUPPORTED,
        LITRYN_DOCUMENT_CONFIG_BOUNDS,
        LITRYN_DOCUMENT_CONFIG_BOUNDS,
        LITRYN_DOCUMENT_CONFIG_TYPE,
        LITRYN_DOCUMENT_CONFIG_UNSUPPORTED,
        LITRYN_DOCUMENT_CONFIG_UNSUPPORTED,
        LITRYN_DOCUMENT_CONFIG_BOUNDS,
        LITRYN_DOCUMENT_CONFIG_BOUNDS,
        LITRYN_DOCUMENT_CONFIG_BOUNDS,
        LITRYN_DOCUMENT_CONFIG_BOUNDS,
        LITRYN_DOCUMENT_CONFIG_BOUNDS,
        LITRYN_DOCUMENT_CONFIG_BOUNDS,
        LITRYN_DOCUMENT_CONFIG_BOUNDS,
        LITRYN_DOCUMENT_CONFIG_BOUNDS,
        LITRYN_DOCUMENT_CONFIG_BOUNDS,
        LITRYN_DOCUMENT_CONFIG_BOUNDS,
        LITRYN_DOCUMENT_CONFIG_TYPE,
        LITRYN_DOCUMENT_CONFIG_CONFLICT,
        LITRYN_DOCUMENT_CONFIG_UNSUPPORTED,
        LITRYN_DOCUMENT_CONFIG_UNSUPPORTED,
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
         "than 100% is not available yet"},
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
              r.outcome == LITRYN_DOCUMENT_CONFIG_RESOLVED && r.spec.objective == 2);
        for (size_t j = 0; j < 2; ++j)
        {
            CHECK(r.spec.scoring[j] == (i == j ? 12345u : j == 0 ? 10u : 0u));
        }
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
                     "\\style(basic, objective:fit-first,align:justify)\n"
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
        CHECK(litryn_publishing_build(a, f.source, id, f.authored, &graph) == LITRYN_OK);
        if (rows[row].outcome == LITRYN_DOCUMENT_CONFIG_CONFLICT ||
            rows[row].outcome == LITRYN_DOCUMENT_CONFIG_UNSUPPORTED)
        {
            /* A flat style's options are the graph's: a repeated or unknown name refuses there. */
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
            CHECK(r.spec.present && r.spec.objective == 2 && r.spec.optimized && r.spec.justify &&
                  !r.spec.hyphenation && LITRYN_RANGE_STRETCH(r.spec.word_spacing) == 20 &&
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
        litryn_publishing_destroy(graph.result);
        destroy(&f);
    }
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
        {"scoring:(auto-hyphen-penalty:0),", "scoring:(),", LITRYN_COMPOSITION_AUTOMATIC_PENALTY, 0,
         true},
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
        {"word-spacing:(max:120%),", "word-spacing:(),", LITRYN_COMPOSITION_WORD_SPACING_MAX, 0,
         true},
        {"word-spacing:(\r\n -- keep\r\n ),", "word-spacing:(\r\n -- keep\r\n max:120%),",
         LITRYN_COMPOSITION_WORD_SPACING_MAX, 120, false},
        {"word-spacing:(min:90%,desired:100%),", "word-spacing:(min:80%,desired:100%),",
         LITRYN_COMPOSITION_WORD_SPACING_MIN, 80, false},
        {"", "glyph-scaling:(max:100.4%),", LITRYN_COMPOSITION_GLYPH_SCALING_MAX, 1004000, false},
        {"glyph-scaling:(max:100.4%),", "glyph-scaling:(),", LITRYN_COMPOSITION_GLYPH_SCALING_MAX,
         0, true},
        {"glyph-scaling:(max:100.4%,min:99.999%),", "glyph-scaling:(min:99.999%),",
         LITRYN_COMPOSITION_GLYPH_SCALING_MAX, 0, true},
        /* A commented record cannot be replaced; ordinary removal keeps the comment. */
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
        /* Outside a part's range, a record field, and removed spellings. */
        {"letter-spacing:(min:-0.2%),", NULL, LITRYN_COMPOSITION_LETTER_SPACING_MIN, -501, false},
        {"word-spacing:(max:120%),", NULL, LITRYN_COMPOSITION_WORD_SPACING_MAX, 49, false},
        {"glyph-scaling:(min:99%),", NULL, LITRYN_COMPOSITION_GLYPH_SCALING_MIN, 1020001, false},
        {"word-spacing:(min:70%),", NULL, LITRYN_COMPOSITION_WORD_SPACING_DESIRED, 201, false},
        {"glyph-scaling:(min:99%),", NULL, LITRYN_COMPOSITION_GLYPH_SCALING, 1000000, false},
        {"font-expansion:on,", NULL, LITRYN_COMPOSITION_GLYPH_SCALING_MAX, 1010000, false},
        {"protrusion:latin-v1,", NULL, LITRYN_COMPOSITION_PROTRUSION, 0, false},
        {"hyphenate:\n -- inside binding\n false,", NULL, LITRYN_COMPOSITION_HYPHENATION, 0, true},
        {"unknown:off,", NULL, LITRYN_COMPOSITION_HYPHENATION, 0, false},
        {"hyphenate:true,hyphenate:false,", NULL, LITRYN_COMPOSITION_HYPHENATION, 0, false},
    };

    for (size_t row = 0; row < sizeof(rows) / sizeof(rows[0]); ++row)
    {
        const char *prefix = "\xef\xbb\xbf\\style(basic,objective:fit-first,align:justify)"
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
        CHECK(litryn_publishing_build(a, f.source, id, f.authored, &graph) == LITRYN_OK);
        if (!rows[row].after && !graph.result)
        {
            /* A repeated or unknown flat option refuses in the graph, before any plan. */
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
            litryn_publishing_destroy(graph.result);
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
        litryn_publishing_destroy(graph.result);
        litryn_authored_result_destroy(f.authored);
        f.authored = NULL;
        const litryn_u64 revision = litryn_source_revision(f.source);
        CHECK(litryn_token_stream_lex(f.tokens, f.source, revision) == LITRYN_OK);
        CHECK(litryn_syntax_tree_parse(f.syntax, f.source, f.tokens, revision) == LITRYN_OK);
        CHECK(litryn_authored_lower_full(a, f.source, f.syntax, id, &f.authored) == LITRYN_OK);
        CHECK(litryn_publishing_build(a, f.source, id, f.authored, &graph) == LITRYN_OK &&
              graph.result);
        litryn_composition_resolution resolution;
        CHECK(litryn_composition_resolve_publishing(a, f.source, id, f.authored, NULL, graph.result,
                                                    0, &resolution) == LITRYN_OK);
        CHECK(resolution.outcome == LITRYN_DOCUMENT_CONFIG_RESOLVED);
        litryn_publishing_destroy(graph.result);
        destroy(&f);
    }
    return true;
}

static bool composition_scopes(void)
{
    const char *text = "\\style(basic,objective:fit-first,align:justify,word-spacing:(max:130%))\n"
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
    CHECK(litryn_publishing_build(a, f.source, id, f.authored, &graph) == LITRYN_OK &&
          graph.result);
    litryn_publishing_view view;
    CHECK(litryn_publishing_get(graph.result, &view) == LITRYN_OK && view.style_count == 4);
    litryn_composition_resolution r;
    test_allocator_state memory = {0};
    const litryn_authored_handle local = view.styles[3].composition;
    CHECK(litryn_composition_resolve_scope(test_allocator_make(&memory), f.source, id, f.authored,
                                           NULL, graph.result, 0, "Body", local, &r) == LITRYN_OK);
    CHECK(r.outcome == LITRYN_DOCUMENT_CONFIG_RESOLVED && r.spec.hyphenation &&
          LITRYN_RANGE_STRETCH(r.spec.word_spacing) == 20 &&
          LITRYN_RANGE_SHRINK(r.spec.word_spacing) == 20 && r.spec.scoring[0] == 10);
    CHECK(r.scopes[LITRYN_COMPOSITION_OBJECTIVE] == LITRYN_COMPOSITION_DOCUMENT_SCOPE);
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
    litryn_publishing_destroy(graph.result);
    destroy(&f);
    puts("PASS native composition cascade and exact supplying scopes: "
         "document/base/paragraph/local, explicit equal value, reset and allocation refusal");
    return true;
}

int main(void)
{
    return composition() && justification_ranges() && scoring_values() && named_composition() &&
                   composition_declaration_changes() && composition_scopes()
               ? 0
               : 1;
}
