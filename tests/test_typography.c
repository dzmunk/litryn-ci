#include "authored_check.h"
#include "authored_reuse.h"
#include "authored_update.h"
#include "litryn/lexer.h"
#include "litryn/syntax.h"
#include "syntax_evidence.h"
#include "test.h"
#include "typography.h"
#include "typography_basis.h"

#include <stdint.h>
#include <string.h>

typedef struct fixture
{
    litryn_source *source;
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
    litryn_authored_result *authored;
} fixture;

static const litryn_source_id source_id = {103};

static void destroy(fixture *f)
{
    litryn_authored_result_destroy(f->authored);
    litryn_syntax_tree_destroy(f->syntax);
    litryn_token_stream_destroy(f->tokens);
    litryn_source_destroy(f->source);
}

static bool create(fixture *f, const char *text, unsigned mode)
{
    *f = (fixture){0};
    CHECK(litryn_source_create(litryn_allocator_system(), text, strlen(text), &f->source) ==
          LITRYN_OK);
    if (mode == 2)
    {
        for (size_t i = 0; i < strlen(text); ++i)
        {
            litryn_source_edit edit = {
                .start = i, .delete_length = 1, .insert = "?", .insert_length = 1};
            CHECK(litryn_source_apply(f->source, litryn_source_revision(f->source), &edit, 1) ==
                  LITRYN_OK);
            edit.insert = text + i;
            CHECK(litryn_source_apply(f->source, litryn_source_revision(f->source), &edit, 1) ==
                  LITRYN_OK);
        }
    }
    CHECK(litryn_token_stream_create(litryn_allocator_system(), &f->tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(litryn_allocator_system(), &f->syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(f->tokens, f->source, litryn_source_revision(f->source)) ==
          LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(f->syntax, f->source, f->tokens,
                                   litryn_source_revision(f->source)) == LITRYN_OK);
    CHECK(litryn_authored_lower_full(litryn_allocator_system(), f->source, f->syntax, source_id,
                                     &f->authored) == LITRYN_OK);
    if (mode == 1)
    {
        litryn_authored_result *reusable = NULL;
        CHECK(litryn_authored_reuse_initialize(f->authored, &reusable, NULL) == LITRYN_OK);
        bool equal = false;
        CHECK(litryn_authored_reuse_result_equal(f->authored, reusable, &equal) == LITRYN_OK &&
              equal);
        litryn_authored_result_destroy(f->authored);
        f->authored = reusable;
    }
    return true;
}

static litryn_typography_request request_for(fixture *f)
{
    return (litryn_typography_request){
        .source = f->source,
        .source_id = source_id,
        .authored = f->authored,
        .baseline = {.font_family = "Requested Serif",
                     .font_family_length = 15,
                     .font_size = {.absolute = {.numerator = 5, .denominator = 36},
                                   .em = {.denominator = 1}},
                     .language = "en-US",
                     .language_length = 5,
                     .origin_id = 42}};
}

static bool text_equal(const litryn_typography_result *result, litryn_typography_text value,
                       const char *expected)
{
    const char *bytes;
    CHECK(litryn_typography_get_text(result, value, &bytes) == LITRYN_OK);
    CHECK(value.length == strlen(expected) && memcmp(bytes, expected, value.length) == 0);
    return true;
}

static bool resolved(fixture *f, litryn_typography_resolution *out)
{
    const litryn_typography_request request = request_for(f);
    CHECK(litryn_typography_resolve(litryn_allocator_system(), &request, out) == LITRYN_OK);
    if (out->outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        fprintf(stderr, "resolution outcome %d node %u property %d\n", (int)out->outcome,
                out->subject.index, (int)out->property);
    CHECK(out->outcome == LITRYN_TYPOGRAPHY_RESOLVED && out->result != NULL);
    CHECK(litryn_typography_authored(out->result) == f->authored);
    CHECK(litryn_typography_summary_matches(out->result));
    litryn_authored_source_entry source;
    CHECK(litryn_typography_source(out->result, &source) == LITRYN_OK &&
          source.id.value == source_id.value &&
          source.revision == litryn_source_revision(f->source));
    return true;
}

static bool fragment_context(const litryn_typography_result *result, size_t index,
                             litryn_typography_context *out)
{
    litryn_typography_fragment fragment;
    CHECK(litryn_typography_get_fragment(result, index, &fragment) == LITRYN_OK);
    CHECK(litryn_typography_get_context(result, fragment.context, out) == LITRYN_OK);
    CHECK(litryn_authored_handle_equal(fragment.text, out->owner));
    return true;
}

/* OpenType properties (LANGUAGE §6) resolve to features asked on and off; each owns its own
 * features, so a nested setting replaces only those and inherits the rest. */
static bool value_at(fixture *f, litryn_authored_handle node, const char *source, const char *text);

static bool opentype_properties(void)
{
#define BIT(name) (UINT64_C(1) << LITRYN_TYPOGRAPHY_FEATURE_##name)

    static const struct
    {
        const char *source;
        litryn_u64 on, off;
    } cases[] = {
        {"\\format(caps: small){x}", BIT(SMCP), 0},
        {"\\format(caps: all-small, figures: oldstyle){x}", BIT(SMCP) | BIT(C2SC) | BIT(ONUM), 0},
        {"\\format(figure-spacing: tabular, fractions: true, ordinals: true){x}",
         BIT(TNUM) | BIT(FRAC) | BIT(ORDN), 0},
        {"\\format(ligatures: false, kerning: none){x}", 0, BIT(LIGA) | BIT(CLIG) | BIT(KERN)},
        {"\\format(discretionary-ligatures: true, swash: true){x}", BIT(DLIG) | BIT(SWSH), 0},
        {"\\format(stylistic-sets: [1, 20]){x}", BIT(SS01) | (BIT(SS01) << 19), 0},
        /* Nested: the inner caps replace the outer's; the outer figures stay. */
        {"\\format(caps: small, figures: lining){\\format(caps: default){x}}", BIT(LNUM), 0},
        /* `all` sets letters as capitals, owned by caps: it replaces small capitals. */
        {"\\format(caps: all){x}", BIT(CAPITALS), 0},
        {"\\format(caps: all){\\format(caps: small){x}}", BIT(SMCP), 0},
        {"\\format(caps: small){\\format(caps: all){x}}", BIT(CAPITALS), 0},
        {"\\format(ligatures: false){\\format(ligatures: true){x}}", 0, 0},
        /* `optical`: the outlines' spacing with the face's kerning off; kerning owns both. */
        {"\\format(kerning: optical){x}", BIT(OPTICAL), BIT(KERN)},
        {"\\format(kerning: optical){\\format(kerning: metrics){x}}", 0, 0},
        {"\\format(kerning: none){\\format(kerning: optical){x}}", BIT(OPTICAL), BIT(KERN)},
        {"\\format(kerning: optical){\\format(kerning: none){x}}", 0, BIT(KERN)},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        fixture f;
        CHECK(create(&f, cases[i].source, 0));
        litryn_typography_resolution result;
        if (!resolved(&f, &result))
        {
            fprintf(stderr, "fixture: %s\n", cases[i].source);
            return false;
        }
        litryn_typography_context context;
        CHECK(fragment_context(result.result, 0, &context));
        if (context.values->features_on != cases[i].on ||
            context.values->features_off != cases[i].off)
        {
            fprintf(stderr, "%s: on %llx off %llx\n", cases[i].source,
                    (unsigned long long)context.values->features_on,
                    (unsigned long long)context.values->features_off);
        }
        CHECK(context.values->features_on == cases[i].on &&
              context.values->features_off == cases[i].off);
        litryn_typography_destroy(result.result);
        destroy(&f);
    }
#undef BIT
    /* Values a property does not take: refused at the value. */
    static const char *const refused[] = {
        "\\format(caps: loud){x}",           "\\format(kerning: closest){x}",
        "\\format(italic: flip){x}",         "\\format(figures: true){x}",
        "\\format(kerning: optically){x}",   "\\format(ligatures: small){x}",
        "\\format(stylistic-sets: [21]){x}", "\\format(stylistic-sets: [0]){x}",
        "\\format(fractions: \"yes\"){x}",
    };
    for (size_t i = 0; i < sizeof(refused) / sizeof(*refused); ++i)
    {
        fixture f;
        CHECK(create(&f, refused[i], 0));
        litryn_typography_request request = request_for(&f);
        litryn_typography_resolution result;
        CHECK(litryn_typography_resolve(litryn_allocator_system(), &request, &result) == LITRYN_OK);
        const litryn_typography_outcome expected = LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE;
        if (result.outcome != expected)
        {
            fprintf(stderr, "%s: outcome %d\n", refused[i], (int)result.outcome);
        }
        CHECK(result.outcome == expected && !result.result);
        if (i == 1)
        {
            CHECK(value_at(&f, result.subject, refused[i], "closest"));
        }
        destroy(&f);
    }
    puts("PASS OpenType properties: features on and off, owned per property, refused values");
    return true;
}

/* The value's whole origin, where a refusal is located. */
static bool value_at(fixture *f, litryn_authored_handle node, const char *source, const char *text)
{
    litryn_authored_node_info info;
    CHECK(litryn_authored_result_node(f->authored, node, &info) == LITRYN_OK);
    for (size_t i = 0; i < info.origin_count; ++i)
    {
        litryn_authored_origin o;
        CHECK(litryn_authored_result_origin(f->authored, node, i, &o) == LITRYN_OK);
        if (o.role == LITRYN_AUTHORED_ORIGIN_WHOLE)
        {
            const char *at = strstr(source, text);
            CHECK(at && o.start == (size_t)(at - source) && o.length == strlen(text));
            return true;
        }
    }
    return false;
}

/* `features` (LANGUAGE §6): the other OpenType tags, a canonical list (`+`/`-` and the tag,
 * sorted, each once) in the result's pool; a nearer `features` replaces the inherited list whole,
 * `[]` is none, and the properties' bits are untouched. Refusals are located at the entry, a
 * duplicate at the list, the value's kind at the value. */
static bool features_property(void)
{
    static const struct
    {
        const char *source;
        const char *list;
        litryn_u64 on;
    } cases[] = {
        {"\\format(features: [\"zero\"]){x}", "+zero", 0},
        {"\\format(features: [\"zero\", \"-calt\", \"case\"]){x}", "-calt+case+zero", 0},
        {"\\format(features: [\"zero\"]){\\format(features: [\"-zero\"]){x}}", "-zero", 0},
        {"\\format(features: [\"zero\"]){\\format(features: []){x}}", "", 0},
        {"\\format(features: []){x}", "", 0},
        /* Owned bits and the list are independent. */
        {"\\format(caps: small, features: [\"cv01\"]){\\format(features: [\"salt\"]){x}}", "+salt",
         UINT64_C(1) << LITRYN_TYPOGRAPHY_FEATURE_SMCP},
        /* A tag is any four printable characters but a space; case matters. */
        {"\\format(features: [\"SALT\", \"salt\", \"a~b!\"]){x}", "+SALT+a~b!+salt", 0},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        fixture f;
        CHECK(create(&f, cases[i].source, 0));
        litryn_typography_resolution result;
        if (!resolved(&f, &result))
        {
            fprintf(stderr, "fixture: %s\n", cases[i].source);
            return false;
        }
        litryn_typography_context context;
        CHECK(fragment_context(result.result, 0, &context));
        const char *bytes = "";
        if (context.values->features.length)
        {
            CHECK(litryn_typography_get_text(result.result, context.values->features, &bytes) ==
                  LITRYN_OK);
        }
        const size_t length = strlen(cases[i].list);
        if (context.values->features.length != length || memcmp(bytes, cases[i].list, length))
        {
            fprintf(stderr, "%s: %.*s\n", cases[i].source, (int)context.values->features.length,
                    bytes);
        }
        CHECK(context.values->features.length == length && !memcmp(bytes, cases[i].list, length));
        CHECK(!length ||
              litryn_presentation_features_canonical((const unsigned char *)bytes, length));
        CHECK(length || context.values->features.offset == 0);
        CHECK(context.values->features_on == cases[i].on && !context.values->features_off);
        litryn_typography_destroy(result.result);
        destroy(&f);
    }

    static const struct
    {
        const char *source;
        litryn_typography_outcome outcome;
        const char *at;
    } refused[] = {
        {"\\format(features: [\"liga\"]){x}", LITRYN_TYPOGRAPHY_OWNED_FEATURE, "\"liga\""},
        {"\\format(features: [\"zero\", \"-kern\"]){x}", LITRYN_TYPOGRAPHY_OWNED_FEATURE,
         "\"-kern\""},
        {"\\format(features: [\"ss20\"]){x}", LITRYN_TYPOGRAPHY_OWNED_FEATURE, "\"ss20\""},
        {"\\format(features: [\"sups\"]){x}", LITRYN_TYPOGRAPHY_OWNED_FEATURE, "\"sups\""},
        {"\\format(features: [\"zer\"]){x}", LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, "\"zer\""},
        {"\\format(features: [\"zero0\"]){x}", LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE,
         "\"zero0\""},
        {"\\format(features: [\"ze o\"]){x}", LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, "\"ze o\""},
        {"\\format(features: [\"-zer\"]){x}", LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, "\"-zer\""},
        {"\\format(features: [\"zero\", \"-zero\"]){x}", LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE,
         "[\"zero\", \"-zero\"]"},
        {"\\format(features: [zero]){x}", LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, "zero"},
        /* One tag alone is the list of it, refused as that tag would be. */
        {"\\format(features: \"liga\"){x}", LITRYN_TYPOGRAPHY_OWNED_FEATURE, "\"liga\""},
        {"\\format(features: zero){x}", LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, "zero"},
    };

    for (size_t i = 0; i < sizeof(refused) / sizeof(*refused); ++i)
    {
        fixture f;
        CHECK(create(&f, refused[i].source, 0));
        litryn_typography_request request = request_for(&f);
        litryn_typography_resolution result;
        CHECK(litryn_typography_resolve(litryn_allocator_system(), &request, &result) == LITRYN_OK);
        if (result.outcome != refused[i].outcome)
        {
            fprintf(stderr, "%s: outcome %d\n", refused[i].source, (int)result.outcome);
        }
        CHECK(result.outcome == refused[i].outcome && !result.result);
        CHECK(value_at(&f, result.subject, refused[i].source, refused[i].at));
        destroy(&f);
    }
    puts("PASS features: canonical lists, replaced whole, owned tags and bad entries refused");
    return true;
}

/* `tracking` (LANGUAGE §6) is an exact em coefficient of the text's own size, inherited and
 * replaced like any text property; zero is none; any other length, a number or a value out of
 * -0.1em to 1em is refused at the value. */
static bool tracking_property(void)
{
    static const struct
    {
        const char *source;
        litryn_u64 numerator, denominator;
        bool negative;
    } cases[] = {
        {"\\format(tracking: 0.05em){x}", 1, 20, false},
        {"\\format(tracking: -0.1em){x}", 1, 10, true},
        {"\\format(tracking: 1em){x}", 1, 1, false},
        {"\\format(tracking: 0.125em){\\format(font-size: 2em){x}}", 1, 8, false},
        {"\\format(tracking: 0.2em){\\format(tracking: -0.02em){x}}", 1, 50, true},
        {"\\format(tracking: 0.2em){\\format(tracking: 0em){x}}", 0, 0, false},
        {"\\format(tracking: 0pt){x}", 0, 0, false},
        {"\\format(tracking: 1em / 40){x}", 1, 40, false},
        {"x", 0, 0, false},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        fixture f;
        CHECK(create(&f, cases[i].source, 0));
        litryn_typography_resolution result;
        if (!resolved(&f, &result))
        {
            fprintf(stderr, "fixture: %s\n", cases[i].source);
            return false;
        }
        litryn_typography_context context;
        CHECK(fragment_context(result.result, 0, &context));
        const litryn_quantity_rational t = context.values->tracking;
        if (t.numerator != cases[i].numerator || t.denominator != cases[i].denominator ||
            t.negative != cases[i].negative)
        {
            fprintf(stderr, "%s: %llu/%llu%s\n", cases[i].source, (unsigned long long)t.numerator,
                    (unsigned long long)t.denominator, t.negative ? " negative" : "");
            return false;
        }
        litryn_typography_destroy(result.result);
        destroy(&f);
    }

    static const struct
    {
        const char *source, *value;
        litryn_typography_outcome outcome;
    } refused[] = {
        {"\\format(tracking: 1pt){x}", "1pt", LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR},
        {"\\format(tracking: 0.1em + 1pt){x}", "0.1em + 1pt",
         LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR},
        {"\\format(tracking: 0.1){x}", "0.1", LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR},
        {"\\format(tracking: 5%){x}", "5%", LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR},
        {"\\format(tracking: true){x}", "true", LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR},
        {"\\format(tracking: 1.001em){x}", "1.001em", LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE},
        {"\\format(tracking: -0.1001em){x}", "-0.1001em", LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE},
    };

    for (size_t i = 0; i < sizeof(refused) / sizeof(*refused); ++i)
    {
        fixture f;
        CHECK(create(&f, refused[i].source, 0));
        litryn_typography_request request = request_for(&f);
        litryn_typography_resolution result;
        CHECK(litryn_typography_resolve(litryn_allocator_system(), &request, &result) == LITRYN_OK);
        if (result.outcome != refused[i].outcome)
        {
            fprintf(stderr, "%s: outcome %d\n", refused[i].source, (int)result.outcome);
        }
        CHECK(result.outcome == refused[i].outcome && !result.result);
        CHECK(result.property == LITRYN_TYPOGRAPHY_TRACKING);
        CHECK(value_at(&f, result.subject, refused[i].source, refused[i].value));
        destroy(&f);
    }
    puts("PASS tracking: an exact em of the text's own size, inherited, replaced, refused at the "
         "value");
    return true;
}

/* The character transforms (LANGUAGE §6): a baseline shift kept as written (its em part
 * unresolved), the scales and the slant exact, inherited and replaced like any text property; a
 * 100% scale and a zero shift or slant are none, all zero; a slant also has its exact tangent. Any
 * other kind or a value outside its range is refused at the value. */
/* A weight from 1 to 1000 and a width in thousandths, the regular ones zero (LANGUAGE §6). */
static bool weight_and_width(void)
{
    static const struct
    {
        const char *source;
        unsigned weight, width;
    } cases[] = {
        {"\\format(font-weight: 530){x}", 530, 0},
        {"\\format(font-weight: 700){\\format(font-weight: 400){x}}", 0, 0},
        {"\\format(font-weight: 1){x}", 1, 0},
        {"\\format(font-weight: 1000, font-width: 87.5%){x}", 1000, 875},
        {"\\format(font-width: 75%){\\format(font-width: 100%){x}}", 0, 0},
        {"\\format(font-width: 1%){x}", 0, 10},
        {"\\strong{\\format(font-width: 1000%){x}}", 700, 10000},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        fixture f;
        CHECK(create(&f, cases[i].source, 0));
        litryn_typography_resolution result;
        CHECK(resolved(&f, &result));
        litryn_typography_context context;
        CHECK(fragment_context(result.result, 0, &context));
        if (context.values->weight != cases[i].weight || context.values->width != cases[i].width)
        {
            fprintf(stderr, "%s: weight %u width %u\n", cases[i].source,
                    (unsigned)context.values->weight, (unsigned)context.values->width);
            return false;
        }
        litryn_typography_destroy(result.result);
        destroy(&f);
    }

    static const struct
    {
        const char *source;
        litryn_typography_outcome outcome;
        litryn_typography_property property;
    } refused[] = {
        {"\\format(font-weight: 0){x}", LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE,
         LITRYN_TYPOGRAPHY_FONT_WEIGHT},
        {"\\format(font-weight: 1001){x}", LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE,
         LITRYN_TYPOGRAPHY_FONT_WEIGHT},
        {"\\format(font-weight: 450.5){x}", LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE,
         LITRYN_TYPOGRAPHY_FONT_WEIGHT},
        {"\\format(font-width: 87.55%){x}", LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE,
         LITRYN_TYPOGRAPHY_FONT_WIDTH},
        {"\\format(font-width: 0.5%){x}", LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE,
         LITRYN_TYPOGRAPHY_FONT_WIDTH},
        {"\\format(font-width: 2pt){x}", LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR,
         LITRYN_TYPOGRAPHY_FONT_WIDTH},
    };

    for (size_t i = 0; i < sizeof(refused) / sizeof(*refused); ++i)
    {
        fixture f;
        CHECK(create(&f, refused[i].source, 0));
        litryn_typography_resolution result;
        litryn_typography_request request = request_for(&f);
        CHECK(litryn_typography_resolve(litryn_allocator_system(), &request, &result) == LITRYN_OK);
        if (result.outcome != refused[i].outcome || result.property != refused[i].property)
        {
            fprintf(stderr, "%s: outcome %d property %d\n", refused[i].source, (int)result.outcome,
                    (int)result.property);
            return false;
        }
        CHECK(!result.result);
        destroy(&f);
    }
    puts("PASS font-weight 1 to 1000 and font-width in thousandths, regular ones zero");
    return true;
}

static bool transform_properties(void)
{
    static const struct
    {
        const char *source;
        /* baseline-shift absolute (inches) and em, horizontal, vertical, slant. */
        litryn_u64 values[5][2];
        bool negative[5];
    } cases[] = {
        {"\\format(baseline-shift: 9pt){x}", {{1, 8}, {0, 0}, {0, 0}, {0, 0}, {0, 0}}, {0}},
        {"\\format(baseline-shift: -0.25em){x}",
         {{0, 0}, {1, 4}, {0, 0}, {0, 0}, {0, 0}},
         {false, true}},
        {"\\format(baseline-shift: 1000pt){x}", {{125, 9}, {0, 0}, {0, 0}, {0, 0}, {0, 0}}, {0}},
        {"\\format(baseline-shift: 9pt + 0.5em){x}", {{1, 8}, {1, 2}, {0, 0}, {0, 0}, {0, 0}}, {0}},
        {"\\format(horizontal-scale: 80%){x}", {{0, 0}, {0, 0}, {4, 5}, {0, 0}, {0, 0}}, {0}},
        {"\\format(horizontal-scale: 1%){x}", {{0, 0}, {0, 0}, {1, 100}, {0, 0}, {0, 0}}, {0}},
        {"\\format(horizontal-scale: 1000%){x}", {{0, 0}, {0, 0}, {10, 1}, {0, 0}, {0, 0}}, {0}},
        {"\\format(horizontal-scale: 80%){\\format(horizontal-scale: 100%){x}}",
         {{0, 0}, {0, 0}, {0, 0}, {0, 0}, {0, 0}},
         {0}},
        {"\\format(vertical-scale: 150%){\\format(slant: 12deg){x}}",
         {{0, 0}, {0, 0}, {0, 0}, {3, 2}, {12, 1}},
         {0}},
        {"\\format(slant: -85deg){x}", {{0, 0}, {0, 0}, {0, 0}, {0, 0}, {85, 1}}, {[4] = true}},
        {"\\format(slant: 12deg){\\format(slant: 0deg){x}}",
         {{0, 0}, {0, 0}, {0, 0}, {0, 0}, {0, 0}},
         {0}},
        {"x", {{0, 0}, {0, 0}, {0, 0}, {0, 0}, {0, 0}}, {0}},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        fixture f;
        CHECK(create(&f, cases[i].source, 0));
        litryn_typography_resolution result;
        if (!resolved(&f, &result))
        {
            fprintf(stderr, "fixture: %s\n", cases[i].source);
            return false;
        }
        litryn_typography_context context;
        CHECK(fragment_context(result.result, 0, &context));
        const litryn_typography_values *v = context.values;
        const litryn_quantity_rational got[5] = {v->baseline_shift.absolute, v->baseline_shift.em,
                                                 v->horizontal_scale, v->vertical_scale, v->slant};
        for (size_t k = 0; k < 5; ++k)
        {
            if (got[k].numerator != cases[i].values[k][0] ||
                got[k].denominator != cases[i].values[k][1] ||
                got[k].negative != cases[i].negative[k])
            {
                fprintf(stderr, "%s: part %zu %llu/%llu%s\n", cases[i].source, k,
                        (unsigned long long)got[k].numerator,
                        (unsigned long long)got[k].denominator, got[k].negative ? " negative" : "");
                return false;
            }
        }
        /* tan(12deg) is 0.21255656167..., 912923481 in Q31.32; tan(-85deg) -11.4300523...,
         * -49091700832. */
        const int64_t tangent = v->slant_tangent;
        CHECK(!v->slant.numerator ? tangent == 0
              : v->slant.numerator == 12
                  ? tangent > INT64_C(912923000) && tangent < INT64_C(912924000)
                  : tangent < -INT64_C(49091000000) && tangent > -INT64_C(49092000000));
        litryn_typography_destroy(result.result);
        destroy(&f);
    }

    static const struct
    {
        const char *source, *value;
        litryn_typography_outcome outcome;
        litryn_typography_property property;
    } refused[] = {
        {"\\format(baseline-shift: 50%){x}", "50%", LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR,
         LITRYN_TYPOGRAPHY_BASELINE_SHIFT},
        {"\\format(baseline-shift: 2){x}", "2", LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR,
         LITRYN_TYPOGRAPHY_BASELINE_SHIFT},
        {"\\format(baseline-shift: 1001pt){x}", "1001pt", LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE,
         LITRYN_TYPOGRAPHY_BASELINE_SHIFT},
        {"\\format(baseline-shift: -101em){x}", "-101em", LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE,
         LITRYN_TYPOGRAPHY_BASELINE_SHIFT},
        {"\\format(horizontal-scale: 1pt){x}", "1pt", LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR,
         LITRYN_TYPOGRAPHY_HORIZONTAL_SCALE},
        {"\\format(horizontal-scale: 0%){x}", "0%", LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE,
         LITRYN_TYPOGRAPHY_HORIZONTAL_SCALE},
        {"\\format(horizontal-scale: 0.5%){x}", "0.5%", LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE,
         LITRYN_TYPOGRAPHY_HORIZONTAL_SCALE},
        {"\\format(vertical-scale: 1001%){x}", "1001%", LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE,
         LITRYN_TYPOGRAPHY_VERTICAL_SCALE},
        {"\\format(vertical-scale: -50%){x}", "-50%", LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE,
         LITRYN_TYPOGRAPHY_VERTICAL_SCALE},
        {"\\format(vertical-scale: true){x}", "true", LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR,
         LITRYN_TYPOGRAPHY_VERTICAL_SCALE},
        {"\\format(slant: 12){x}", "12", LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR,
         LITRYN_TYPOGRAPHY_SLANT},
        {"\\format(slant: 86deg){x}", "86deg", LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE,
         LITRYN_TYPOGRAPHY_SLANT},
        {"\\format(slant: -90deg){x}", "-90deg", LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE,
         LITRYN_TYPOGRAPHY_SLANT},
    };

    for (size_t i = 0; i < sizeof(refused) / sizeof(*refused); ++i)
    {
        fixture f;
        CHECK(create(&f, refused[i].source, 0));
        litryn_typography_request request = request_for(&f);
        litryn_typography_resolution result;
        CHECK(litryn_typography_resolve(litryn_allocator_system(), &request, &result) == LITRYN_OK);
        if (result.outcome != refused[i].outcome)
        {
            fprintf(stderr, "%s: outcome %d\n", refused[i].source, (int)result.outcome);
        }
        CHECK(result.outcome == refused[i].outcome && !result.result);
        CHECK(result.property == refused[i].property);
        CHECK(value_at(&f, result.subject, refused[i].source, refused[i].value));
        destroy(&f);
    }
    puts("PASS character transforms: exact, inherited, replaced, none when neutral, refused at the "
         "value by kind and range");
    return true;
}

static bool marks_and_inheritance(void)
{
    const struct
    {
        const char *source;
        const char *marks;
    } cases[] = {
        {"", ""},
        {"abc", "0"},
        {"\\strong{a}", "1"},
        {"\\emph{a}", "2"},
        {"\\strike{a}", "4"},
        {"\\strong{\\emph{a}}", "3"},
        {"\\strong{\\strong{a}}", "1"},
        /* \\emph's default style is `italic: toggle`: upright inside italic, so nested it flips
         * back. */
        {"\\emph{a\\emph{b}c}", "202"},
        {"\\format(italic: true){a\\emph{b}}", "20"},
        {"\\strike{\\strike{a}}", "4"},
        /* Underline (8) and Strike are two lines; `underline: false` clears its own alone. */
        {"\\underline{a}", "8"},
        {"\\strike{a\\underline{b}}c", "4c0"},
        {"\\underline{a\\format(underline: false){b}\\format(strike: true){c}}", "80c"},
        {"a\\strong{b\\emph{c}d}e\\strike{f}g", "0131040"},
        {"\\strong{a\\format(font-weight: 400){b}c}d", "1010"},
        {"\\emph{a\\format(italic: false){b}c}d", "2020"},
        {"\\format(font-weight: 700, italic: true){a}", "3"},
        /* `italic: toggle` (LANGUAGE §6): italic over upright text, upright inside italic. */
        {"\\format(italic: true){a\\format(italic: toggle){b}c}", "202"},
        {"\\format(italic: toggle){a\\format(italic: toggle){b}}", "20"},
        {"\\document\n\\strong{a}b ", "10"},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        for (unsigned mode = 0; mode < 3; ++mode)
        {
            fixture f;
            CHECK(create(&f, cases[i].source, mode));
            litryn_typography_resolution result;
            if (!resolved(&f, &result))
            {
                fprintf(stderr, "fixture: %s\n", cases[i].source);
                return false;
            }
            CHECK(litryn_typography_fragment_count(result.result) == strlen(cases[i].marks));
            for (size_t j = 0; j < strlen(cases[i].marks); ++j)
            {
                litryn_typography_context context;
                CHECK(fragment_context(result.result, j, &context));
                const char digit = cases[i].marks[j];
                const unsigned mark =
                    (unsigned)(digit <= '9' ? digit - '0' : digit - 'a' + 10); /* Hexadecimal. */
                CHECK((context.values->weight == LITRYN_TYPOGRAPHY_BOLD) == ((mark & 1u) != 0));
                CHECK((context.values->style == LITRYN_TYPOGRAPHY_ITALIC) == ((mark & 2u) != 0));
                CHECK(context.values->decoration ==
                      (((mark & 4u) ? LITRYN_TYPOGRAPHY_STRIKE : 0u) |
                       ((mark & 8u) ? LITRYN_TYPOGRAPHY_UNDERLINE : 0u)));
                if (mark & 8u)
                {
                    /* \\underline's own contribution, its whole the origin, as \\strike's is. */
                    const litryn_typography_provenance line =
                        context.properties[LITRYN_TYPOGRAPHY_UNDERLINE_LINE];
                    CHECK(line.contribution == LITRYN_TYPOGRAPHY_UNDERLINE_CONTRIBUTION &&
                          line.has_origin);
                }
                CHECK(text_equal(result.result, context.values->font_family, "Requested Serif"));
                CHECK(text_equal(result.result, context.values->language, "en-us"));
                CHECK(context.values->font_size.absolute.numerator == 5 &&
                      context.values->font_size.absolute.denominator == 36 &&
                      context.values->font_size.em.numerator == 0);
                CHECK(context.properties[LITRYN_TYPOGRAPHY_FONT_SIZE].route ==
                      LITRYN_TYPOGRAPHY_INHERITED);
                CHECK(context.properties[LITRYN_TYPOGRAPHY_FONT_SIZE].rank ==
                          LITRYN_TYPOGRAPHY_ENGINE_DEFAULT &&
                      context.properties[LITRYN_TYPOGRAPHY_FONT_SIZE].baseline_origin == 42 &&
                      !context.properties[LITRYN_TYPOGRAPHY_FONT_SIZE].has_origin);
                if (context.values->weight == LITRYN_TYPOGRAPHY_BOLD &&
                    !strstr(cases[i].source, "font-weight: 700"))
                {
                    litryn_authored_node_info supplier;
                    CHECK(litryn_authored_result_node(
                              f.authored,
                              context.properties[LITRYN_TYPOGRAPHY_FONT_WEIGHT].supplier,
                              &supplier) == LITRYN_OK);
                    CHECK(supplier.kind == LITRYN_AUTHORED_STRONG);
                    CHECK(context.properties[LITRYN_TYPOGRAPHY_FONT_WEIGHT].rank ==
                          LITRYN_TYPOGRAPHY_LOCAL_OVERRIDE);
                }
            }
            CHECK(litryn_source_compact(f.source, litryn_source_revision(f.source)) == LITRYN_OK);
            litryn_typography_resolution compacted;
            CHECK(resolved(&f, &compacted));
            CHECK(litryn_typography_fragment_count(compacted.result) ==
                  litryn_typography_fragment_count(result.result));
            litryn_typography_destroy(compacted.result);
            litryn_typography_destroy(result.result);
            destroy(&f);
        }
    }
    return true;
}

static bool properties_and_provenance(void)
{
    const struct
    {
        const char *source;
        litryn_u64 numerator, denominator;
        const char *family, *language;
    } cases[] = {
        {"\\format(font-size: 12pt){x}", 1, 6, "Requested Serif", "en-us"},
        {"\\format(font-size: 1.2em){x}", 1, 6, "Requested Serif", "en-us"},
        {"\\format(font-size: 12pt){\\format(font-size: 0.5em){x}}", 1, 12, "Requested Serif",
         "en-us"},
        {"\\format(font-size: 12pt){\\format(font-size: 6pt + 0.5em){x}}", 1, 6, "Requested Serif",
         "en-us"},
        {"\\format(font-family: \"STIX Two Text\", language: da){x}", 5, 36, "STIX Two Text", "da"},
        {"\\format(font-family: \"Libertinus \\u{53}erif\", language: \"DE-latn-DE\"){x}", 5, 36,
         "Libertinus Serif", "de-latn-de"},
        {"\\format(font-family: \"é \\u{1F600} \\\"Q\\\" \\\\\", language: \"\\u{65}n-US\"){x}", 5,
         36, "é 😀 \"Q\" \\", "en-us"},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        for (unsigned mode = 0; mode < 3; ++mode)
        {
            fixture f;
            CHECK(create(&f, cases[i].source, mode));
            litryn_typography_resolution result;
            if (!resolved(&f, &result))
            {
                fprintf(stderr, "fixture: %s\n", cases[i].source);
                return false;
            }
            CHECK(litryn_typography_fragment_count(result.result) == 1);
            litryn_typography_context context;
            CHECK(fragment_context(result.result, 0, &context));
            CHECK(context.values->font_size.absolute.numerator == cases[i].numerator &&
                  context.values->font_size.absolute.denominator == cases[i].denominator &&
                  !context.values->font_size.absolute.negative &&
                  context.values->font_size.em.numerator == 0);
            CHECK(text_equal(result.result, context.values->font_family, cases[i].family));
            CHECK(text_equal(result.result, context.values->language, cases[i].language));
            litryn_typography_destroy(result.result);
            destroy(&f);
        }
    }
    fixture f;
    CHECK(create(&f, "\\format(font-size: 12pt){a\\format(font-size: 1em){b}c}d", 0));
    litryn_typography_resolution result;
    CHECK(resolved(&f, &result));
    litryn_typography_context a;
    litryn_typography_context b;
    litryn_typography_context c;
    litryn_typography_context d;
    CHECK(fragment_context(result.result, 0, &a) && fragment_context(result.result, 1, &b) &&
          fragment_context(result.result, 2, &c) && fragment_context(result.result, 3, &d));
    const litryn_typography_provenance pa = a.properties[LITRYN_TYPOGRAPHY_FONT_SIZE];
    const litryn_typography_provenance pb = b.properties[LITRYN_TYPOGRAPHY_FONT_SIZE];
    CHECK(pa.rank == LITRYN_TYPOGRAPHY_LOCAL_OVERRIDE && pb.rank == pa.rank && pa.has_origin &&
          pb.has_origin && pa.origin.start != pb.origin.start);
    CHECK(a.values->font_size.absolute.numerator == b.values->font_size.absolute.numerator &&
          a.values->font_size.absolute.denominator == b.values->font_size.absolute.denominator);
    char spelling[8] = {0};
    CHECK(pa.origin.length == 4 && pb.origin.length == 3);
    CHECK(litryn_authored_result_copy_origin(f.authored, &pb.origin, source_id, f.source,
                                             spelling) == LITRYN_OK &&
          strcmp(spelling, "1em") == 0);
    CHECK(litryn_authored_handle_equal(pa.supplier,
                                       c.properties[LITRYN_TYPOGRAPHY_FONT_SIZE].supplier));
    CHECK(!d.properties[LITRYN_TYPOGRAPHY_FONT_SIZE].has_origin &&
          d.properties[LITRYN_TYPOGRAPHY_FONT_SIZE].baseline_origin == 42);
    litryn_typography_context inherited;
    litryn_typography_context local;
    /* An inherited property is its parent's: up the parents to where it is set, its basis that
     * context's parent. */
    CHECK(pb.route == LITRYN_TYPOGRAPHY_INHERITED &&
          litryn_typography_get_context(result.result, b.parent.held, &inherited) == LITRYN_OK);
    size_t id = b.parent.held;
    do
    {
        CHECK(litryn_typography_get_context(result.result, id, &local) == LITRYN_OK);
        id = local.parent.held;
    } while (local.properties[LITRYN_TYPOGRAPHY_FONT_SIZE].route == LITRYN_TYPOGRAPHY_INHERITED);
    CHECK(local.properties[LITRYN_TYPOGRAPHY_FONT_SIZE].route == LITRYN_TYPOGRAPHY_LOCAL &&
          local.properties[LITRYN_TYPOGRAPHY_FONT_SIZE].parent_basis &&
          local.parent.held != LITRYN_TYPOGRAPHY_NONE);
    litryn_typography_destroy(result.result);
    destroy(&f);
    return true;
}

static bool refusals(void)
{
    const struct
    {
        const char *source;
        litryn_typography_outcome outcome;
    } cases[] = {
        {"\\document(subtitle: \"Report\")\n\nText", LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE},
        {"\\document{Text}", LITRYN_TYPOGRAPHY_INVALID_AUTHORED_STRUCTURE},
        {"\\document\n\n\\document\n\nText", LITRYN_TYPOGRAPHY_INVALID_AUTHORED_STRUCTURE},
        {"\\format(font-size: \"large\"){x}", LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR},
        {"\\format(font-size: true){x}", LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR},
        {"\\format(font-size: 0pt){x}", LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE},
        {"\\format(font-size: -1pt){x}", LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE},
        {"\\format(font-size: 50%){x}", LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR},
        {"\\format(font-size: 50% + 1pt){x}", LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR},
        {"\\format(font-size: 2){x}", LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR},
        {"\\format(font-size: 1foo){x}", LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE},
        {"\\format(font-size: 1ex){x}", LITRYN_TYPOGRAPHY_QUANTITY_CONTEXT_ERROR},
        {"\\format(font-size: 1rem){x}", LITRYN_TYPOGRAPHY_QUANTITY_CONTEXT_ERROR},
        {"\\format(font-size: 1em / 1pt){x}", LITRYN_TYPOGRAPHY_QUANTITY_CONTEXT_ERROR},
        {"\\format(font-size: 1pt + 1){x}", LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR},
        /* A magnitude past the exact domain: 1 followed by 100 zeros, in points. */
        {"\\format(font-size: "
         "10000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"
         "000000000000pt){x}",
         LITRYN_TYPOGRAPHY_OVERFLOW},
        {"\\format(font-size: 18446744073709551615in){\\format(font-size: 2em){x}}",
         LITRYN_TYPOGRAPHY_OVERFLOW},
        {"\\format(font-size: \\lua{return 12}){x}", LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE},
        {"\\format(font-size: 12pt, font-size: 10pt){x}", LITRYN_TYPOGRAPHY_AMBIGUOUS_CONTRIBUTION},
        {"\\format(font-weight: 700, font-weight: 700){x}",
         LITRYN_TYPOGRAPHY_AMBIGUOUS_CONTRIBUTION},
        {"\\format(color: plum){x}", LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR},
        {"\\format(shadow: red){x}", LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE},
        {"\\format(name: true){x}", LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE},
        {"\\format(target: true){x}", LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE},
        {"\\format(where: true){x}", LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE},
        {"\\format(extends: true){x}", LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE},
        {"\\format(properties: true){x}", LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE},
        {"\\format(font-weight: true){x}", LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR},
        {"\\format(font-family: symbol){x}", LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR},
        {"\\format(font-family: \"\"){x}", LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE},
        {"\\format(font-family: \"a\\n\"){x}", LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE},
        {"\\format(font-family: \"\\u{d800}\"){x}", LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE},
        {"\\format(font-family: \"\xc0\xaf\"){x}", LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE},
        {"\\format(language: \"en--US\"){x}", LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE},
        {"\\format(language: \"-en\"){x}", LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE},
        {"\\format(language: \"en-\"){x}", LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE},
        {"\\format(language: \"1en\"){x}", LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE},
        {"\\format(language: \"en_US\"){x}", LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE},
        {"\\format(language: \"é\"){x}", LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE},
        {"\\format(language: \"abcdefghi\"){x}", LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE},
        {"\\format(language: true){x}", LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR},
        {"\\format(language: en.US){x}", LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE},
        {"\\format(font-size: 12pt)", LITRYN_TYPOGRAPHY_INVALID_AUTHORED_STRUCTURE},
        {"\\format(12pt){x}", LITRYN_TYPOGRAPHY_INVALID_AUTHORED_STRUCTURE},
        {"\\strong(foo: true){x}", LITRYN_TYPOGRAPHY_INVALID_AUTHORED_STRUCTURE},
        {"\\other{x}", LITRYN_TYPOGRAPHY_INVALID_AUTHORED_STRUCTURE},
        {"\xc0\xaf", LITRYN_TYPOGRAPHY_INVALID_AUTHORED_STRUCTURE},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        fixture f;
        CHECK(create(&f, cases[i].source, 0));
        const litryn_typography_request request = request_for(&f);
        const litryn_u64 revision = litryn_source_revision(f.source);
        litryn_typography_resolution result;
        CHECK(litryn_typography_resolve(litryn_allocator_system(), &request, &result) == LITRYN_OK);
        if (result.outcome != cases[i].outcome)
            fprintf(stderr, "refusal: %s got %d expected %d\n", cases[i].source,
                    (int)result.outcome, (int)cases[i].outcome);
        CHECK(result.outcome == cases[i].outcome && result.result == NULL);
        CHECK(litryn_source_revision(f.source) == revision);
        char bytes[256];
        CHECK(strlen(cases[i].source) < sizeof(bytes));
        CHECK(litryn_source_copy(f.source, revision, 0, strlen(cases[i].source), bytes) ==
              LITRYN_OK);
        CHECK(memcmp(bytes, cases[i].source, strlen(cases[i].source)) == 0);
        const size_t n = strlen(cases[i].source);
        /* As the document styles: refused there too, but for an object styles property (a
         * shadow), which a style may hold and text never reads. */
        if (strncmp(cases[i].source, "\\format(", 8) == 0 && n > 12 &&
            strcmp(cases[i].source + n - 4, "){x}") == 0 && strchr(cases[i].source, ':') != NULL &&
            strncmp(cases[i].source + 8, "shadow", 6) != 0)
        {
            char document[512];
            CHECK(snprintf(document, sizeof(document),
                           "\\style(basic, %.*s)\n\\document(style: basic)\n\nx", (int)(n - 12),
                           cases[i].source + 8) > 0);
            fixture defaults;
            CHECK(create(&defaults, document, 0));
            const litryn_typography_request defaults_request = request_for(&defaults);
            CHECK(litryn_typography_resolve(litryn_allocator_system(), &defaults_request,
                                            &result) == LITRYN_OK);
            if (result.outcome != cases[i].outcome)
                fprintf(stderr, "default refusal: %s got %d expected %d\n", document,
                        (int)result.outcome, (int)cases[i].outcome);
            CHECK(result.outcome == cases[i].outcome && result.result == NULL);
            destroy(&defaults);
        }
        destroy(&f);
    }
    return true;
}

static bool decoded_storage_failure_case(const char *source)
{
    fixture f;
    CHECK(create(&f, source, 2));
    const litryn_typography_request request = request_for(&f);
    test_allocator_state state = {0};
    litryn_typography_resolution result;
    CHECK(litryn_typography_resolve(test_allocator_make(&state), &request, &result) == LITRYN_OK &&
          result.outcome == LITRYN_TYPOGRAPHY_RESOLVED);
    const size_t attempts = state.attempts;
    litryn_typography_destroy(result.result);
    CHECK(state.live_count == 0 && !state.metadata_error);
    for (size_t fail = 1; fail <= attempts; ++fail)
    {
        state = (test_allocator_state){.fail_on_attempt = fail};
        memset(&result, 0xA5, sizeof(result));
        unsigned char sentinel[sizeof(result)];
        memcpy(sentinel, &result, sizeof(result));
        CHECK(litryn_typography_resolve(test_allocator_make(&state), &request, &result) ==
              LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(memcmp(sentinel, &result, sizeof(result)) == 0 && state.live_count == 0 &&
              !state.metadata_error);
        state.fail_on_attempt = 0;
        CHECK(litryn_typography_resolve(test_allocator_make(&state), &request, &result) ==
                  LITRYN_OK &&
              result.outcome == LITRYN_TYPOGRAPHY_RESOLVED);
        litryn_typography_context context;
        CHECK(fragment_context(result.result, 0, &context));
        CHECK(text_equal(result.result, context.values->font_family,
                         "A deliberately long requested family name with unicode 😀"));
        CHECK(text_equal(result.result, context.values->language, "da-latn-dk"));
        CHECK(context.values->font_size.absolute.numerator == 11 &&
              context.values->font_size.absolute.denominator == 72 &&
              context.values->style == LITRYN_TYPOGRAPHY_ITALIC);
        litryn_typography_destroy(result.result);
        CHECK(state.live_count == 0 && !state.metadata_error);
    }
    CHECK(resolved(&f, &result));
    litryn_source_destroy(f.source);
    f.source = NULL;
    litryn_token_stream_destroy(f.tokens);
    f.tokens = NULL;
    litryn_syntax_tree_destroy(f.syntax);
    f.syntax = NULL;
    litryn_typography_context retained;
    CHECK(fragment_context(result.result, 0, &retained));
    CHECK(text_equal(result.result, retained.values->font_family,
                     "A deliberately long requested family name with unicode 😀"));
    CHECK(text_equal(result.result, retained.values->language, "da-latn-dk"));
    litryn_typography_destroy(result.result);
    destroy(&f);
    return true;
}

static bool decoded_storage_failures(void)
{
    CHECK(decoded_storage_failure_case(
        "\\format(font-family: \"A deliberately long requested family name with unicode "
        "\\u{1F600}\", language: \"da-Latn-DK\", font-size: 6pt + 0.5em){\\emph{x}}"));
    CHECK(decoded_storage_failure_case(
        "\\style(basic, font-family: \"A deliberately long requested family name with unicode "
        "\\u{1F600}\", language: \"da-Latn-DK\", font-size: 6pt + 0.5em)\n\\document(style: "
        "basic)\n\n\\emph{x}"));
    return true;
}

static bool lifetime_failures_and_work(void)
{
    const size_t unrelated[] = {0, 100, 1000};
    const char *target = "\\format(font-size: 1.2em, language: da){\\strong{x}}";
    litryn_typography_work first = {0};
    size_t allocations = 0;
    for (unsigned backend = 0; backend < 2; ++backend)
    {
        for (size_t u = 0; u < 3; ++u)
        {
            const size_t length = strlen(target) + unrelated[u] * 12;
            char *source;
            CHECK(litryn_allocate(litryn_allocator_system(), length + 1, 1, (void **)&source) ==
                  LITRYN_OK);
            size_t at = 0;
            for (size_t i = 0; i < unrelated[u]; ++i)
            {
                memcpy(source + at, "Tail\n\n", 6);
                at += 6;
            }
            memcpy(source + at, target, strlen(target));
            at += strlen(target);
            for (size_t i = 0; i < unrelated[u]; ++i)
            {
                memcpy(source + at, "\n\nTail", 6);
                at += 6;
            }
            source[at] = '\0';
            fixture f;
            CHECK(create(&f, source, backend));
            litryn_deallocate(litryn_allocator_system(), source, length + 1, 1);
            const litryn_typography_edge edge = {.index = unrelated[u]};
            litryn_typography_request request = request_for(&f);
            request.path = &edge;
            request.path_length = 1;
            litryn_typography_resolution output;
            test_allocator_state state = {0};
            CHECK(litryn_typography_resolve(test_allocator_make(&state), &request, &output) ==
                      LITRYN_OK &&
                  output.outcome == LITRYN_TYPOGRAPHY_RESOLVED);
            CHECK(litryn_typography_fragment_count(output.result) == 1);
            litryn_typography_context context;
            CHECK(fragment_context(output.result, 0, &context));
            CHECK(context.values->font_size.absolute.numerator == 1 &&
                  context.values->font_size.absolute.denominator == 6 &&
                  context.values->weight == LITRYN_TYPOGRAPHY_BOLD);
            CHECK(text_equal(output.result, context.values->language, "da"));
            const size_t attempts = state.attempts;
            if (u == 0 && backend == 0)
            {
                first = output.work;
                allocations = attempts;
            }
            CHECK(output.work.ancestry_edges == 1 && output.work.nodes == first.nodes &&
                  output.work.candidates == first.candidates &&
                  output.work.contexts == first.contexts &&
                  output.work.fragments == first.fragments &&
                  output.work.source_bytes == first.source_bytes &&
                  output.work.quantity_nodes == first.quantity_nodes &&
                  output.work.quantity_spelling_bytes == first.quantity_spelling_bytes &&
                  attempts == allocations);
            printf("typography work reusable=%u unrelated_each=%zu nodes=%zu candidates=%zu "
                   "contexts=%zu fragments=%zu source_bytes=%zu quantity_nodes=%zu "
                   "quantity_bytes=%zu allocations=%zu\n",
                   backend, unrelated[u], output.work.nodes, output.work.candidates,
                   output.work.contexts, output.work.fragments, output.work.source_bytes,
                   output.work.quantity_nodes, output.work.quantity_spelling_bytes, attempts);
            litryn_typography_destroy(output.result);
            CHECK(state.live_count == 0 && !state.metadata_error);
            if (u == 0)
            {
                for (size_t fail = 1; fail <= attempts; ++fail)
                {
                    state = (test_allocator_state){.fail_on_attempt = fail};
                    memset(&output, 0xa5, sizeof(output));
                    unsigned char sentinel[sizeof(output)];
                    memcpy(sentinel, &output, sizeof(output));
                    CHECK(litryn_typography_resolve(test_allocator_make(&state), &request,
                                                    &output) == LITRYN_ERROR_OUT_OF_MEMORY);
                    CHECK(memcmp(&output, sentinel, sizeof(output)) == 0 && state.live_count == 0 &&
                          !state.metadata_error);
                    state.fail_on_attempt = 0;
                    CHECK(litryn_typography_resolve(test_allocator_make(&state), &request,
                                                    &output) == LITRYN_OK &&
                          output.outcome == LITRYN_TYPOGRAPHY_RESOLVED);
                    litryn_typography_destroy(output.result);
                    CHECK(state.live_count == 0 && !state.metadata_error);
                }
            }
            destroy(&f);
        }
    }
    fixture f;
    CHECK(create(&f, "\\format(font-family: \"Owned Name\", language: \"DE\", font-size: 12pt){x}",
                 2));
    litryn_typography_resolution output;
    CHECK(resolved(&f, &output));
    litryn_typography_request request = request_for(&f);
    litryn_typography_result *saved = output.result;
    unsigned char sentinel[sizeof(output)];
    memcpy(sentinel, &output, sizeof(output));
    const litryn_typography_edge path[] = {
        {.index = 0}, {.index = 0}, {.entry = true, .index = 3}, {.index = 0}};
    request.path = path;
    request.path_length = 4;
    litryn_typography_resolution selected;
    CHECK(litryn_typography_resolve(litryn_allocator_system(), &request, &selected) == LITRYN_OK &&
          selected.outcome == LITRYN_TYPOGRAPHY_RESOLVED && selected.work.ancestry_edges == 4 &&
          selected.work.fragments == 1);
    litryn_typography_context selected_context;
    CHECK(fragment_context(selected.result, 0, &selected_context));
    CHECK(text_equal(selected.result, selected_context.values->font_family, "Owned Name") &&
          selected_context.values->font_size.absolute.numerator == 1 &&
          selected_context.values->font_size.absolute.denominator == 6);
    litryn_typography_destroy(selected.result);
    request = request_for(&f);
    request.source_id.value++;
    CHECK(litryn_typography_resolve(litryn_allocator_system(), &request, &output) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          memcmp(&output, sentinel, sizeof(output)) == 0);
    request = request_for(&f);
    litryn_typography_edge edge = {.index = 999};
    request.path = &edge;
    request.path_length = 1;
    CHECK(litryn_typography_resolve(litryn_allocator_system(), &request, &output) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          memcmp(&output, sentinel, sizeof(output)) == 0);
    edge.entry = true;
    edge.index = 0;
    CHECK(litryn_typography_resolve(litryn_allocator_system(), &request, &output) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          memcmp(&output, sentinel, sizeof(output)) == 0);
    request = request_for(&f);
    CHECK(litryn_source_compact(f.source, litryn_source_revision(f.source)) == LITRYN_OK);
    litryn_typography_resolution compacted;
    CHECK(litryn_typography_resolve(litryn_allocator_system(), &request, &compacted) == LITRYN_OK &&
          compacted.outcome == LITRYN_TYPOGRAPHY_RESOLVED);
    litryn_typography_destroy(compacted.result);
    litryn_source_edit edit = {.start = 0, .delete_length = 1, .insert = "?", .insert_length = 1};
    CHECK(litryn_source_apply(f.source, litryn_source_revision(f.source), &edit, 1) == LITRYN_OK);
    CHECK(litryn_typography_resolve(litryn_allocator_system(), &request, &output) ==
              LITRYN_ERROR_REVISION_MISMATCH &&
          memcmp(&output, sentinel, sizeof(output)) == 0);
    litryn_source_destroy(f.source);
    f.source = NULL;
    litryn_syntax_tree_destroy(f.syntax);
    f.syntax = NULL;
    litryn_token_stream_destroy(f.tokens);
    f.tokens = NULL;
    litryn_typography_context context;
    CHECK(fragment_context(saved, 0, &context));
    CHECK(text_equal(saved, context.values->font_family, "Owned Name") &&
          text_equal(saved, context.values->language, "de"));
    CHECK(context.values->font_size.absolute.numerator == 1 &&
          context.values->font_size.absolute.denominator == 6);
    litryn_authored_node_info owner;
    CHECK(litryn_authored_result_node(f.authored, context.owner, &owner) == LITRYN_OK &&
          owner.kind == LITRYN_AUTHORED_TEXT);
    litryn_typography_destroy(saved);
    destroy(&f);
    return true;
}

static bool baseline_validation_and_projection(void)
{
    fixture f;
    CHECK(create(&f, "plain", 0));
    for (unsigned bad = 0; bad < 9; ++bad)
    {
        litryn_typography_request request = request_for(&f);
        switch (bad)
        {
            case 0:
                request.baseline.font_size.absolute.numerator = 0;
                request.baseline.font_size.absolute.denominator = 1;
                break;
            case 1:
                request.baseline.font_size.absolute.negative = true;
                break;
            case 2:
                request.baseline.font_size.em.numerator = 1;
                break;
            case 3:
                request.baseline.font_size.absolute.denominator = 0;
                break;
            case 4:
                request.baseline.language = "en--us";
                request.baseline.language_length = 6;
                break;
            case 5:
                request.baseline.font_family_length = 0;
                break;
            case 6:
                request.baseline.weight = (litryn_typography_weight)1001;
                break;
            case 7:
                request.baseline.decoration = 8;
                break;
            case 8:
                request.baseline.style = (litryn_typography_style)2;
                break;
        }
        test_allocator_state state = {0};
        litryn_typography_resolution result;
        CHECK(litryn_typography_resolve(test_allocator_make(&state), &request, &result) ==
              LITRYN_OK);
        CHECK(result.outcome == LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE && result.result == NULL &&
              state.live_count == 0 && !state.metadata_error);
    }
    /* Equal size, different baseline versus local intent, with copied baseline text. */
    destroy(&f);
    CHECK(create(&f, "\\format(font-size: 12pt){x}y", 0));
    litryn_typography_request request = request_for(&f);
    request.baseline.font_size.absolute =
        (litryn_quantity_rational){.numerator = 1, .denominator = 6};
    char family[] = "Base";
    char language[] = "da";
    request.baseline.font_family = family;
    request.baseline.font_family_length = 4;
    request.baseline.language = language;
    request.baseline.language_length = 2;
    litryn_typography_resolution result;
    CHECK(litryn_typography_resolve(litryn_allocator_system(), &request, &result) == LITRYN_OK &&
          result.outcome == LITRYN_TYPOGRAPHY_RESOLVED);
    family[0] = '?';
    language[0] = '?';
    litryn_typography_context local;
    litryn_typography_context inherited;
    CHECK(fragment_context(result.result, 0, &local) &&
          fragment_context(result.result, 1, &inherited));
    CHECK(local.values->font_size.absolute.numerator ==
              inherited.values->font_size.absolute.numerator &&
          local.values->font_size.absolute.denominator ==
              inherited.values->font_size.absolute.denominator);
    CHECK(local.properties[LITRYN_TYPOGRAPHY_FONT_SIZE].has_origin &&
          !inherited.properties[LITRYN_TYPOGRAPHY_FONT_SIZE].has_origin);
    CHECK(local.properties[LITRYN_TYPOGRAPHY_FONT_SIZE].rank == LITRYN_TYPOGRAPHY_LOCAL_OVERRIDE &&
          inherited.properties[LITRYN_TYPOGRAPHY_FONT_SIZE].rank ==
              LITRYN_TYPOGRAPHY_ENGINE_DEFAULT);
    CHECK(text_equal(result.result, local.values->font_family, "Base") &&
          text_equal(result.result, local.values->language, "da"));
    litryn_typography_destroy(result.result);
    destroy(&f);
    CHECK(create(&f, "é\\.\\space()  b\nc\\newline()d", 2));
    CHECK(resolved(&f, &result));
    size_t logical = 0;
    const litryn_authored_text_fragment_kind kinds[] = {
        LITRYN_AUTHORED_TEXT_LITERAL_BYTES,  LITRYN_AUTHORED_TEXT_ESCAPED_PUNCTUATION,
        LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE, LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE,
        LITRYN_AUTHORED_TEXT_LITERAL_BYTES,  LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE,
        LITRYN_AUTHORED_TEXT_LITERAL_BYTES,  LITRYN_AUTHORED_TEXT_HARD_BREAK,
        LITRYN_AUTHORED_TEXT_LITERAL_BYTES};
    CHECK(litryn_typography_fragment_count(result.result) == sizeof(kinds) / sizeof(kinds[0]));
    for (size_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); ++i)
    {
        litryn_typography_fragment fragment;
        CHECK(litryn_typography_get_fragment(result.result, i, &fragment) == LITRYN_OK);
        CHECK(fragment.authored.kind == kinds[i] && fragment.logical_start == logical &&
              fragment.logical_length == (i == 0 ? 2u : 1u));
        logical += fragment.logical_length;
        litryn_authored_text_fragment canonical;
        CHECK(litryn_authored_result_text_fragment(
                  f.authored, fragment.text, fragment.fragment_index, &canonical) == LITRYN_OK &&
              canonical.origin.start == fragment.authored.origin.start &&
              canonical.origin.length == fragment.authored.origin.length);
    }
    CHECK(logical == 10);
    litryn_typography_destroy(result.result);
    destroy(&f);
    /* Supported deep semantic ancestry, without C recursion. */
    char deep[512];
    size_t length = 0;
    for (size_t i = 0; i < 20; ++i)
    {
        memcpy(deep + length, "\\strong{", 8);
        length += 8;
    }
    deep[length++] = 'x';
    for (size_t i = 0; i < 20; ++i)
        deep[length++] = '}';
    deep[length] = '\0';
    CHECK(create(&f, deep, 0));
    CHECK(resolved(&f, &result));
    CHECK(fragment_context(result.result, 0, &local) &&
          local.values->weight == LITRYN_TYPOGRAPHY_BOLD && result.work.candidates == 20);
    litryn_typography_destroy(result.result);
    destroy(&f);
    return true;
}

static bool empty_configuration_baseline(void)
{
    const char *sources[] = {"A\n\nB", "\\document\n\nA\n\nB", "A\n\n\\document\n\nB",
                             "A\n\nB\n\n\\document\n-- [empty]\n",
                             "\\style(basic)\n\\document(style: basic)\n\nA\n\nB"};
    for (unsigned storage = 0; storage < 3; ++storage)
        for (size_t i = 0; i < sizeof(sources) / sizeof(sources[0]); ++i)
        {
            fixture f;
            CHECK(create(&f, sources[i], storage));
            litryn_typography_resolution result;
            CHECK(resolved(&f, &result));
            CHECK(litryn_typography_fragment_count(result.result) == 2);
            for (size_t j = 0; j < 2; ++j)
            {
                litryn_typography_context context;
                CHECK(fragment_context(result.result, j, &context));
                CHECK(text_equal(result.result, context.values->font_family, "Requested Serif") &&
                      context.values->font_size.absolute.numerator == 5 &&
                      context.values->font_size.absolute.denominator == 36);
            }
            litryn_typography_destroy(result.result);
            destroy(&f);
        }
    return true;
}

static bool local_style_work(void)
{
    const size_t depths[] = {1, 8, 16};
    const size_t paragraphs[] = {1, 16, 64};
    const size_t gaps[] = {0, 32, 1024};
    for (size_t d = 0; d < 3; ++d)
    {
        for (size_t n = 0; n < 3; ++n)
        {
            litryn_typography_work reference = {0};
            for (size_t g = 0; g < 3; ++g)
            {
                char text[4096];
                size_t used = 0;
                for (size_t level = 0; level < depths[d]; ++level)
                {
                    /* Paragraphs in a style scope: a \\block's body (a \\format's is inline). */
                    memcpy(text + used, "\\block(", 7);
                    used += 7;
                    if (level == 0)
                    {
                        memcpy(text + used, "\n-- [", 5);
                        used += 5;
                        memset(text + used, ' ', gaps[g]);
                        used += gaps[g];
                        memcpy(text + used, "]\n", 2);
                        used += 2;
                    }
                    const char tail[] = "font-weight:700){\n";
                    memcpy(text + used, tail, sizeof(tail) - 1);
                    used += sizeof(tail) - 1;
                }
                for (size_t paragraph = 0; paragraph < paragraphs[n]; ++paragraph)
                {
                    memcpy(text + used, "x\n\n", 3);
                    used += 3;
                }
                for (size_t level = 0; level < depths[d]; ++level)
                {
                    memcpy(text + used, "}\n", 2);
                    used += 2;
                }
                text[used] = 0;
                fixture f;
                CHECK(create(&f, text, 0));
                litryn_typography_resolution result;
                CHECK(resolved(&f, &result));
                CHECK(result.work.fragments == 2 * paragraphs[n] + 2 * depths[d] - 1 &&
                      result.work.candidates == depths[d]);
                CHECK(result.work.nodes <= 6 * depths[d] + 3 * paragraphs[n] + 5);
                for (size_t k = 0; k < paragraphs[n]; ++k)
                {
                    litryn_typography_context context;
                    CHECK(fragment_context(result.result, k, &context));
                    CHECK(context.values->weight == LITRYN_TYPOGRAPHY_BOLD);
                }
                if (g == 0)
                    reference = result.work;
                CHECK(result.work.nodes == reference.nodes &&
                      result.work.contexts == reference.contexts &&
                      result.work.source_bytes == reference.source_bytes);
                printf("style work depth=%zu paragraphs=%zu trivia=%zu nodes=%zu contexts=%zu "
                       "fragments=%zu source_bytes=%zu\n",
                       depths[d], paragraphs[n], gaps[g], result.work.nodes, result.work.contexts,
                       result.work.fragments, result.work.source_bytes);
                litryn_typography_destroy(result.result);
                destroy(&f);
            }
        }
    }
    return true;
}

static bool local_style_paragraphs(void)
{
    const char source[] = "Before.\n\n\\block(font-size: 1.5em){\nOuter.\n\n"
                          "\\format(font-size: 0.5em){Inner.}\n\nOuter again.\n}\n\nOutside.";
    for (unsigned mode = 0; mode < 3; ++mode)
    {
        fixture f;
        CHECK(create(&f, source, mode));
        litryn_typography_request request = request_for(&f);
        request.baseline.font_size.absolute =
            (litryn_quantity_rational){.numerator = 1, .denominator = 6};
        litryn_typography_resolution result;
        CHECK(litryn_typography_resolve(litryn_allocator_system(), &request, &result) ==
                  LITRYN_OK &&
              result.outcome == LITRYN_TYPOGRAPHY_RESOLVED);
        const size_t denominators[] = {6, 4, 8, 4, 6};
        size_t texts = 0;
        for (size_t i = 0; i < litryn_typography_fragment_count(result.result); ++i)
        {
            litryn_typography_fragment fragment;
            CHECK(litryn_typography_get_fragment(result.result, i, &fragment) == LITRYN_OK);
            if (fragment.authored.kind != LITRYN_AUTHORED_TEXT_LITERAL_BYTES)
                continue;
            litryn_typography_context context;
            CHECK(fragment_context(result.result, i, &context));
            CHECK(texts < 5 && context.values->font_size.absolute.numerator == 1 &&
                  context.values->font_size.absolute.denominator == denominators[texts++]);
        }
        CHECK(texts == 5);
        litryn_typography_destroy(result.result);
        /* Select the complete source flow owner; its Style spans three logical Paragraphs. */
        const litryn_typography_edge path[] = {{.index = 1}};
        request.path = path;
        request.path_length = 1;
        CHECK(litryn_typography_resolve(litryn_allocator_system(), &request, &result) ==
                  LITRYN_OK &&
              result.outcome == LITRYN_TYPOGRAPHY_RESOLVED && result.work.ancestry_edges == 1);
        litryn_typography_context context;
        CHECK(fragment_context(result.result, 0, &context));
        CHECK(context.values->font_size.absolute.numerator == 1 &&
              context.values->font_size.absolute.denominator == 4);
        litryn_typography_destroy(result.result);
        destroy(&f);
    }
    return true;
}

static bool size_is(litryn_quantity_length size, litryn_u64 numerator, litryn_u64 denominator)
{
    litryn_u64 a = numerator;
    litryn_u64 b = denominator;
    while (b != 0)
    {
        const litryn_u64 remainder = a % b;
        a = b;
        b = remainder;
    }
    numerator /= a;
    denominator /= a;
    const litryn_quantity actual = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = size};
    const litryn_quantity expected = {
        .kind = LITRYN_QUANTITY_LENGTH,
        .as.length = {.absolute = {.numerator = numerator, .denominator = denominator},
                      .em = {.denominator = 1}}};
    bool equal = false;
    CHECK(litryn_quantity_equal(actual, expected, &equal) == LITRYN_OK && equal);
    return true;
}

static bool document_supplier(fixture *f, litryn_typography_provenance p)
{
    CHECK(p.rank == LITRYN_TYPOGRAPHY_DOCUMENT_DEFAULT &&
          p.contribution == LITRYN_TYPOGRAPHY_DOCUMENT_CONTRIBUTION && p.has_origin &&
          p.baseline_origin == 0);
    const litryn_authored_handle root = litryn_authored_result_root(f->authored);
    litryn_authored_reference configuration;
    CHECK(litryn_authored_result_reference(f->authored, root, 1, &configuration) == LITRYN_OK &&
          litryn_authored_handle_equal(configuration.target, p.configuration));
    litryn_authored_entry style;
    litryn_authored_entry record;
    litryn_authored_entry value;
    CHECK(litryn_authored_result_entry(f->authored, p.configuration, 0, &style) == LITRYN_OK &&
          style.kind == LITRYN_AUTHORED_ENTRY_ARGUMENT &&
          litryn_authored_handle_equal(style.target, p.style_binding));
    CHECK(litryn_authored_result_entry(f->authored, p.style_binding, 0, &record) == LITRYN_OK &&
          record.kind == LITRYN_AUTHORED_ENTRY_VALUE &&
          litryn_authored_handle_equal(record.target, p.style_value));
    /* The document names its style; the supplier is a binding of that root `\\style` call. */
    litryn_authored_node_info info;
    CHECK(litryn_authored_result_node(f->authored, p.style_value, &info) == LITRYN_OK &&
          info.kind == LITRYN_AUTHORED_SYMBOL);
    litryn_authored_handle content;
    CHECK(litryn_authored_result_root_content(f->authored, &content) == LITRYN_OK &&
          litryn_authored_result_node(f->authored, content, &info) == LITRYN_OK);
    bool found = false;
    for (size_t c = 0; c < info.child_count; ++c)
    {
        litryn_authored_handle call;
        litryn_authored_node_info n;
        CHECK(litryn_authored_result_child(f->authored, content, c, &call) == LITRYN_OK &&
              litryn_authored_result_node(f->authored, call, &n) == LITRYN_OK);
        for (size_t i = 0; n.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION && i < n.entry_count; ++i)
        {
            litryn_authored_entry field;
            CHECK(litryn_authored_result_entry(f->authored, call, i, &field) == LITRYN_OK);
            found |= field.kind == LITRYN_AUTHORED_ENTRY_ARGUMENT &&
                     litryn_authored_handle_equal(field.target, p.supplier);
        }
    }
    CHECK(found);
    CHECK(litryn_authored_result_entry(f->authored, p.supplier, 0, &value) == LITRYN_OK &&
          litryn_authored_handle_equal(value.target, p.value));
    CHECK(p.origin.length != 0 && p.origin.source_entry == 0);
    return true;
}

static bool document_defaults(void)
{
    const char *properties[] = {
        "font-family: \"Noto é\", font-size: 1.2em, language: \"EN-GB\", font-weight: 700, italic: "
        "true",
        "italic: true, font-weight: 700, language: EN-GB, font-size: 1.2em, font-family: \"Noto "
        "é\""};
    const char *endings[] = {"\n", "\r\n", "\r"};
    for (unsigned mode = 0; mode < 3; ++mode)
    {
        for (size_t order = 0; order < 2; ++order)
        {
            for (size_t position = 0; position < 3; ++position)
            {
                char configuration[512];
                char source[1024];
                const char *eol = endings[mode];
                CHECK(snprintf(configuration, sizeof(configuration),
                               "\\style(basic,%s-- note%s%s)%s\\document(style: basic)", eol, eol,
                               properties[order], eol) > 0);
                const char *parts[] = {"A", "B", configuration};
                const char *first = position == 0 ? parts[2] : parts[0];
                const char *second = position == 0 ? parts[0] : position == 1 ? parts[2] : parts[1];
                const char *third = position == 2 ? parts[2] : parts[1];
                CHECK(snprintf(source, sizeof(source), "%s%s%s%s%s%s%s", first, eol, eol, second,
                               eol, eol, third) > 0);
                fixture f;
                CHECK(create(&f, source, mode));
                for (unsigned scale = 1; scale <= 2; ++scale)
                {
                    litryn_typography_request request = request_for(&f);
                    request.baseline.font_size.absolute.denominator /= scale;
                    request.baseline.decoration = LITRYN_TYPOGRAPHY_STRIKE;
                    for (unsigned selected = 0; selected < 3; ++selected)
                    {
                        const litryn_typography_edge edge = {
                            /* The configuration is two root children: \\style and \\document. */
                            .index = selected == 1 ? (position == 0 ? 2u : 0u)
                                                   : (position == 2 ? 1u : 3u)};
                        request.path = selected ? &edge : NULL;
                        request.path_length = selected ? 1u : 0u;
                        litryn_typography_resolution result;
                        CHECK(litryn_typography_resolve(litryn_allocator_system(), &request,
                                                        &result) == LITRYN_OK);
                        if (result.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
                            fprintf(
                                stderr, "defaults %s mode %u selected %u outcome %d subject %u\n",
                                source, mode, selected, (int)result.outcome, result.subject.index);
                        CHECK(result.outcome == LITRYN_TYPOGRAPHY_RESOLVED);
                        CHECK(result.work.configuration_queries == 1 &&
                              result.work.configuration_options == 1 &&
                              result.work.property_bindings == 5 && result.work.candidates == 5);
                        CHECK(litryn_typography_fragment_count(result.result) ==
                              (selected ? 1u : 2u));
                        litryn_typography_context baseline_context;
                        litryn_typography_context root_context;
                        CHECK(litryn_typography_get_context(result.result, 0, &baseline_context) ==
                              LITRYN_OK);
                        CHECK(litryn_typography_get_context(result.result, 1, &root_context) ==
                              LITRYN_OK);
                        CHECK(root_context.parent.held == 0 &&
                              size_is(baseline_context.values->font_size, scale * 5u, 36));
                        for (size_t i = 0; i < litryn_typography_fragment_count(result.result); ++i)
                        {
                            litryn_typography_context context;
                            CHECK(fragment_context(result.result, i, &context));
                            CHECK(size_is(context.values->font_size, scale, 6));
                            CHECK(
                                text_equal(result.result, context.values->font_family, "Noto é") &&
                                text_equal(result.result, context.values->language, "en-gb"));
                            CHECK(context.values->weight == LITRYN_TYPOGRAPHY_BOLD &&
                                  context.values->style == LITRYN_TYPOGRAPHY_ITALIC &&
                                  context.values->decoration == LITRYN_TYPOGRAPHY_STRIKE);
                            for (size_t p = 0; p < LITRYN_TYPOGRAPHY_TEXT_DECORATION; ++p)
                            {
                                CHECK(document_supplier(&f, context.properties[p]));
                                CHECK(root_context.properties[p].route == LITRYN_TYPOGRAPHY_LOCAL);
                            }
                            CHECK(test_context_basis(result.result, &context,
                                                     LITRYN_TYPOGRAPHY_FONT_SIZE) == 0);
                            CHECK(context.properties[LITRYN_TYPOGRAPHY_FONT_SIZE].origin.start ==
                                      (size_t)(strstr(source, "1.2em") - source) &&
                                  context.properties[LITRYN_TYPOGRAPHY_FONT_SIZE].origin.length ==
                                      5);
                            CHECK(context.properties[LITRYN_TYPOGRAPHY_TEXT_DECORATION]
                                      .baseline_origin == 42);
                        }
                        litryn_typography_destroy(result.result);
                    }
                }
                CHECK(litryn_source_compact(f.source, litryn_source_revision(f.source)) ==
                      LITRYN_OK);
                litryn_typography_resolution compacted;
                CHECK(resolved(&f, &compacted));
                litryn_typography_destroy(compacted.result);
                destroy(&f);
            }
        }
    }

    const struct
    {
        const char *properties;
        litryn_typography_property property;
    } fields[] = {{"font-family: \"Noto\"", LITRYN_TYPOGRAPHY_FONT_FAMILY},
                  {"font-size: 12pt", LITRYN_TYPOGRAPHY_FONT_SIZE},
                  {"language: da", LITRYN_TYPOGRAPHY_LANGUAGE},
                  {"font-weight: 400", LITRYN_TYPOGRAPHY_FONT_WEIGHT},
                  {"italic: false", LITRYN_TYPOGRAPHY_FONT_STYLE}};

    for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); ++i)
    {
        char source[256];
        CHECK(snprintf(source, sizeof(source), "\\style(basic, %s)\n\\document(style: basic)",
                       fields[i].properties) > 0);
        fixture f;
        CHECK(create(&f, source, 0));
        litryn_typography_resolution result;
        CHECK(resolved(&f, &result));
        CHECK(litryn_typography_fragment_count(result.result) == 0);
        litryn_typography_context context;
        CHECK(litryn_typography_get_context(result.result, 1, &context) == LITRYN_OK);
        for (size_t p = 0; p < LITRYN_TYPOGRAPHY_PROPERTY_COUNT; ++p)
        {
            if (p == (size_t)fields[i].property)
                CHECK(document_supplier(&f, context.properties[p]));
            else
                CHECK(context.properties[p].baseline_origin == 42 &&
                      !context.properties[p].has_origin);
        }
        litryn_typography_destroy(result.result);
        destroy(&f);
    }
    return true;
}

static bool document_inheritance(void)
{
    const char *source = "\\style(basic, font-size: 1.2em, font-weight: 700, italic: "
                         "true)\n\\document(style: basic)\n\n"
                         "A\\format(font-size: 1.5em, font-weight: 400, italic: false){B"
                         "\\format(font-size: 0.5em){\\strong{\\emph{C}}}D}E";
    for (unsigned scale = 1; scale <= 2; ++scale)
    {
        fixture f;
        CHECK(create(&f, source, scale));
        litryn_typography_request request = request_for(&f);
        request.baseline.font_size.absolute.denominator /= scale;
        litryn_typography_resolution result;
        CHECK(litryn_typography_resolve(litryn_allocator_system(), &request, &result) ==
                  LITRYN_OK &&
              result.outcome == LITRYN_TYPOGRAPHY_RESOLVED);
        CHECK(litryn_typography_fragment_count(result.result) == 5);
        const litryn_u64 denominators[] = {6, 4, 8, 4, 6};
        const bool bold[] = {true, false, true, false, true};
        for (size_t i = 0; i < 5; ++i)
        {
            litryn_typography_context context;
            CHECK(fragment_context(result.result, i, &context));
            CHECK(size_is(context.values->font_size, scale, denominators[i]));
            CHECK((context.values->weight == LITRYN_TYPOGRAPHY_BOLD) == bold[i] &&
                  (context.values->style == LITRYN_TYPOGRAPHY_ITALIC) == bold[i]);
            litryn_typography_context basis;
            CHECK(litryn_typography_get_context(
                      result.result,
                      test_context_basis(result.result, &context, LITRYN_TYPOGRAPHY_FONT_SIZE),
                      &basis) == LITRYN_OK);
            CHECK(size_is(basis.values->font_size, i == 0 || i == 4 ? scale * 5u : scale,
                          i == 0 || i == 4 ? 36u
                          : i == 2         ? 4u
                                           : 6u));
        }
        litryn_typography_destroy(result.result);
        destroy(&f);
    }
    return true;
}

static bool document_refusals(void)
{
    const struct
    {
        const char *source;
        litryn_typography_outcome outcome;
    } cases[] = {
        {"\\document(style: [])", LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR},
        /* Text in braces is no value: a syntax refusal before typing. */
        {"\\document(style: {A})", LITRYN_TYPOGRAPHY_INVALID_AUTHORED_STRUCTURE},
        {"\\document(style: \"x\")", LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR},
        {"\\document(style: default)", LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE},
        {"\\document(style: \\lua{return {}})", LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE},
        {"\\style(basic)\n\\document(style: basic, subtitle: \"T\")",
         LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE},
        {"\\document(paper-grain: ())", LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE},
        {"\\document(theme: t)", LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE},
        /* The document's own properties are its style's (LANGUAGE §6), held to its rules. */
        {"\\document(font-size: 12pt, font-size: 10pt)",
         LITRYN_TYPOGRAPHY_INVALID_AUTHORED_STRUCTURE}, /* A call's repeated option. */
        {"\\document(fill: black)", LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE},
        {"\\document(12pt)", LITRYN_TYPOGRAPHY_INVALID_AUTHORED_STRUCTURE},
        {"\\document(style: )", LITRYN_TYPOGRAPHY_INVALID_AUTHORED_STRUCTURE},
        {"\\document(style: (", LITRYN_TYPOGRAPHY_INVALID_AUTHORED_STRUCTURE},
        {"\\document{x}", LITRYN_TYPOGRAPHY_INVALID_AUTHORED_STRUCTURE},
        {"\\document{", LITRYN_TYPOGRAPHY_INVALID_AUTHORED_STRUCTURE},
        {"\\document{A}{B}", LITRYN_TYPOGRAPHY_INVALID_AUTHORED_STRUCTURE},
        {"\\format{\\style(basic)\n\\document(style: basic)}",
         LITRYN_TYPOGRAPHY_INVALID_AUTHORED_STRUCTURE},
        {"\\style(basic, font-size: 12pt, font-size: 10pt)\n\\document(style: basic)",
         LITRYN_TYPOGRAPHY_AMBIGUOUS_CONTRIBUTION},
        {"\\style(basic, font-size: 10pt, font-size: 12pt)\n\\document(style: basic)",
         LITRYN_TYPOGRAPHY_AMBIGUOUS_CONTRIBUTION},
        {"\\style(basic, font-weight: 700, font-weight: 700)\n\\document(style: basic)",
         LITRYN_TYPOGRAPHY_AMBIGUOUS_CONTRIBUTION},
        {"\\style(basic, this-is-a-long-unsupported-property: true)\n\\document(style: basic)",
         LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE},
        {"\\style(basic, font-size: 1pt / 0)\n\\document(style: basic)",
         LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        fixture f;
        CHECK(create(&f, cases[i].source, (unsigned)(i % 2) * 2));
        litryn_typography_request request = request_for(&f);
        litryn_typography_resolution result;
        CHECK(litryn_typography_resolve(litryn_allocator_system(), &request, &result) == LITRYN_OK);
        if (result.outcome != cases[i].outcome)
            fprintf(stderr, "document refusal %s got %d expected %d\n", cases[i].source,
                    (int)result.outcome, (int)cases[i].outcome);
        CHECK(result.outcome == cases[i].outcome && result.result == NULL);
        CHECK(!litryn_authored_handle_equal(result.subject, litryn_authored_handle_null()));
        destroy(&f);
    }
    /* Root validation cannot be bypassed by a selected local override. */
    fixture f;
    CHECK(create(
        &f,
        "\\format(font-size: 12pt){x}\n\n\\style(basic, font-size: 0pt)\n\\document(style: basic)",
        1));
    litryn_typography_request request = request_for(&f);
    const litryn_typography_edge path = {.index = 0};
    request.path = &path;
    request.path_length = 1;
    litryn_typography_resolution result;
    CHECK(litryn_typography_resolve(litryn_allocator_system(), &request, &result) == LITRYN_OK &&
          result.outcome == LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE && result.result == NULL);
    request.baseline.font_size.absolute.numerator = 0;
    CHECK(litryn_typography_resolve(litryn_allocator_system(), &request, &result) == LITRYN_OK &&
          result.outcome == LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE &&
          litryn_authored_handle_equal(result.subject, litryn_authored_handle_null()));
    destroy(&f);
    return true;
}

static bool document_work_and_failures(void)
{
    const size_t unrelated[] = {0, 100, 1000};
    const char *configuration = "\\style(basic, font-size: 6pt + 0.5em, language: \"EN-GB\", "
                                "font-family: \"Owned Serif\")\n\\document(style: basic)\n\n";
    const char *target = "\\format(font-size: 1.5em){x}\n\n";
    litryn_typography_work first = {0};
    size_t allocations = 0;
    for (unsigned mode = 0; mode < 2; ++mode)
        for (size_t position = 0; position < 3; ++position)
            for (size_t u = 0; u < 3; ++u)
            {
                const size_t length =
                    2 * unrelated[u] * 12 + strlen(configuration) + strlen(target);
                char *source;
                CHECK(litryn_allocate(litryn_allocator_system(), length + 1, 1, (void **)&source) ==
                      LITRYN_OK);
                size_t at = 0;
                for (size_t part = 0; part < 3; ++part)
                {
                    if (position == part)
                    {
                        memcpy(source + at, configuration, strlen(configuration));
                        at += strlen(configuration);
                    }
                    if (part == 1)
                    {
                        memcpy(source + at, target, strlen(target));
                        at += strlen(target);
                    }
                    else
                        for (size_t i = 0; i < unrelated[u]; ++i)
                        {
                            memcpy(source + at, "\\unknown{}\n\n", 12);
                            at += 12;
                        }
                }
                source[at] = 0;
                fixture f;
                CHECK(create(&f, source, mode));
                litryn_deallocate(litryn_allocator_system(), source, length + 1, 1);
                const litryn_typography_edge path = {.index =
                                                         unrelated[u] + (position < 2 ? 2u : 0u)};
                litryn_typography_request request = request_for(&f);
                request.path = &path;
                request.path_length = 1;
                litryn_typography_resolution result;
                test_allocator_state state = {0};
                CHECK(litryn_typography_resolve(test_allocator_make(&state), &request, &result) ==
                          LITRYN_OK &&
                      result.outcome == LITRYN_TYPOGRAPHY_RESOLVED);
                litryn_typography_context context;
                CHECK(fragment_context(result.result, 0, &context));
                CHECK(size_is(context.values->font_size, 11, 48)); /* (6pt + 5pt) * 1.5 */
                CHECK(text_equal(result.result, context.values->language, "en-gb"));
                CHECK(document_supplier(&f, context.properties[LITRYN_TYPOGRAPHY_LANGUAGE]));
                const size_t attempts = state.attempts;
                if (mode == 0 && position == 0 && u == 0)
                {
                    first = result.work;
                    allocations = attempts;
                }
                CHECK(memcmp(&first, &result.work, sizeof(first)) == 0 && allocations == attempts);
                printf("document defaults work reusable=%u position=%zu unrelated=%zu queries=%zu "
                       "options=%zu properties=%zu names=%zu decoded=%zu nodes=%zu contexts=%zu "
                       "source_bytes=%zu quantity_nodes=%zu allocations=%zu\n",
                       mode, position, unrelated[u], result.work.configuration_queries,
                       result.work.configuration_options, result.work.property_bindings,
                       result.work.name_queries, result.work.decoded_bytes, result.work.nodes,
                       result.work.contexts, result.work.source_bytes, result.work.quantity_nodes,
                       attempts);
                litryn_typography_destroy(result.result);
                CHECK(state.live_count == 0 && !state.metadata_error);
                if (u == 0 && position == 0)
                    for (size_t fail = 1; fail <= attempts; ++fail)
                    {
                        state = (test_allocator_state){.fail_on_attempt = fail};
                        memset(&result, 0xa5, sizeof(result));
                        unsigned char sentinel[sizeof(result)];
                        memcpy(sentinel, &result, sizeof(result));
                        CHECK(litryn_typography_resolve(test_allocator_make(&state), &request,
                                                        &result) == LITRYN_ERROR_OUT_OF_MEMORY);
                        CHECK(memcmp(sentinel, &result, sizeof(result)) == 0 &&
                              state.live_count == 0 && !state.metadata_error);
                        state.fail_on_attempt = 0;
                        CHECK(litryn_typography_resolve(test_allocator_make(&state), &request,
                                                        &result) == LITRYN_OK &&
                              result.outcome == LITRYN_TYPOGRAPHY_RESOLVED);
                        litryn_typography_destroy(result.result);
                        CHECK(state.live_count == 0 && !state.metadata_error);
                    }
                destroy(&f);
            }
    return true;
}

static bool document_updates(void)
{
    const struct
    {
        const char *source;
        litryn_typography_outcome outcome;
        litryn_u64 n, d;
    } cases[] = {
        {"A\n\nB", LITRYN_TYPOGRAPHY_RESOLVED, 5, 36},
        {"\\document\n\nA\n\nB", LITRYN_TYPOGRAPHY_RESOLVED, 5, 36},
        {"\\style(basic)\n\\document(style: basic)\n\nA\n\nB", LITRYN_TYPOGRAPHY_RESOLVED, 5, 36},
        {"\\style(basic, font-size: 1.2em)\n\\document(style: basic)\n\nA\n\nB",
         LITRYN_TYPOGRAPHY_RESOLVED, 1, 6},
        {"A\n\n\\style(basic, font-size: 1.2em)\n\\document(style: basic)\n\nB",
         LITRYN_TYPOGRAPHY_RESOLVED, 1, 6},
        {"A\n\nB\n\n\\style(basic, font-size: 1.2em)\n\\document(style: basic)",
         LITRYN_TYPOGRAPHY_RESOLVED, 1, 6},
        {"A\n\nB\n\n\\style(basic, font-size: 1.2em, font-size: 10pt)\n\\document(style: basic)",
         LITRYN_TYPOGRAPHY_AMBIGUOUS_CONTRIBUTION, 0, 0},
        {"A\n\nB\n\n\\style(basic, font-size: 1.2em)\n\\document(style: basic)\n\n\\document",
         LITRYN_TYPOGRAPHY_INVALID_AUTHORED_STRUCTURE, 0, 0},
        {"A\n\nB\n\n\\style(basic, font-size: 0pt)\n\\document(style: basic)",
         LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, 0, 0},
        {"A\n\nB\n\n\\style(basic, font-size: 12pt)\n\\document(style: basic)",
         LITRYN_TYPOGRAPHY_RESOLVED, 1, 6},
        {"A\n\nB\n\n\\document(style: (font-size: 12pt)",
         LITRYN_TYPOGRAPHY_INVALID_AUTHORED_STRUCTURE, 0, 0},
        {"A\n\nB", LITRYN_TYPOGRAPHY_RESOLVED, 5, 36},
    };

    fixture f;
    CHECK(create(&f, cases[0].source, 2));
    litryn_authored_result_destroy(f.authored);
    litryn_authored_sidecar *sidecar = NULL;
    CHECK(litryn_authored_update_initialize(litryn_allocator_system(), f.source, f.syntax,
                                            source_id, &f.authored, &sidecar, NULL) == LITRYN_OK);
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        if (i != 0)
        {
            const char *before = cases[i - 1].source;
            const char *after = cases[i].source;
            size_t start = 0;
            size_t tail = 0;
            const size_t old_length = strlen(before);
            const size_t new_length = strlen(after);
            while (start < old_length && start < new_length && before[start] == after[start])
                ++start;
            while (tail < old_length - start && tail < new_length - start &&
                   before[old_length - tail - 1] == after[new_length - tail - 1])
                ++tail;
            const litryn_u64 revision = litryn_source_revision(f.source);
            const litryn_source_edit edit = {.start = start,
                                             .delete_length = old_length - start - tail,
                                             .insert = after + start,
                                             .insert_length = new_length - start - tail};
            const litryn_text_change change = {start, edit.delete_length, edit.insert_length};
            const litryn_text_transition transition = {revision,   revision + 1, old_length,
                                                       new_length, &change,      1};
            CHECK(litryn_source_apply(f.source, revision, &edit, 1) == LITRYN_OK);
            /* A stale authored association must not publish a replacement result. */
            litryn_typography_request stale = request_for(&f);
            litryn_typography_resolution output;
            memset(&output, 0xa5, sizeof(output));
            unsigned char sentinel[sizeof(output)];
            memcpy(sentinel, &output, sizeof(output));
            CHECK(litryn_typography_resolve(litryn_allocator_system(), &stale, &output) !=
                      LITRYN_OK &&
                  memcmp(sentinel, &output, sizeof(output)) == 0);
            CHECK(litryn_token_stream_update(f.tokens, f.source, &transition) == LITRYN_OK);
            litryn_syntax_evidence *evidence = NULL;
            CHECK(litryn_syntax_tree_update_evidenced(f.syntax, f.source, f.tokens, &transition,
                                                      &evidence) == LITRYN_OK);
            litryn_authored_result *next;
            litryn_authored_sidecar *next_sidecar;
            litryn_authored_update_measurement work;
            CHECK(litryn_authored_update(f.authored, sidecar, f.source, f.syntax, source_id,
                                         &transition, evidence, &next, &next_sidecar,
                                         &work) == LITRYN_OK);
            printf("document defaults update case=%zu full_lower=%zu reusable=%zu reason=%d\n", i,
                   work.full_lower_calls, work.reusable_initializations, (int)work.reason);
            litryn_syntax_evidence_destroy(evidence);
            litryn_authored_result_destroy(f.authored);
            litryn_authored_sidecar_destroy(sidecar);
            f.authored = next;
            sidecar = next_sidecar;
        }
        fixture fresh = {.source = f.source};
        CHECK(litryn_token_stream_create(litryn_allocator_system(), &fresh.tokens) == LITRYN_OK);
        CHECK(litryn_syntax_tree_create(litryn_allocator_system(), &fresh.syntax) == LITRYN_OK);
        CHECK(litryn_token_stream_lex(fresh.tokens, f.source, litryn_source_revision(f.source)) ==
              LITRYN_OK);
        CHECK(litryn_syntax_tree_parse(fresh.syntax, f.source, fresh.tokens,
                                       litryn_source_revision(f.source)) == LITRYN_OK);
        CHECK(litryn_authored_lower_full(litryn_allocator_system(), f.source, fresh.syntax,
                                         source_id, &fresh.authored) == LITRYN_OK);
        bool equal = false;
        CHECK(litryn_authored_result_equal(f.authored, fresh.authored, &equal) == LITRYN_OK &&
              equal);
        litryn_typography_resolution a;
        litryn_typography_resolution b;
        litryn_typography_request qa = request_for(&f);
        litryn_typography_request qb = request_for(&fresh);
        CHECK(litryn_typography_resolve(litryn_allocator_system(), &qa, &a) == LITRYN_OK &&
              litryn_typography_resolve(litryn_allocator_system(), &qb, &b) == LITRYN_OK);
        CHECK(a.outcome == cases[i].outcome && b.outcome == cases[i].outcome);
        if (a.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
        {
            CHECK(litryn_typography_fragment_count(a.result) == 2 &&
                  litryn_typography_fragment_count(b.result) == 2);
            for (size_t j = 0; j < 2; ++j)
            {
                litryn_typography_context x;
                litryn_typography_context y;
                CHECK(fragment_context(a.result, j, &x) && fragment_context(b.result, j, &y));
                CHECK(size_is(x.values->font_size, cases[i].n, cases[i].d) &&
                      size_is(y.values->font_size, cases[i].n, cases[i].d));
                const litryn_typography_provenance xp = x.properties[LITRYN_TYPOGRAPHY_FONT_SIZE];
                const litryn_typography_provenance yp = y.properties[LITRYN_TYPOGRAPHY_FONT_SIZE];
                CHECK(xp.rank == yp.rank && xp.contribution == yp.contribution &&
                      xp.route == yp.route && xp.origin.start == yp.origin.start &&
                      xp.origin.length == yp.origin.length);
                if (xp.has_origin)
                    CHECK(document_supplier(&f, xp) && document_supplier(&fresh, yp));
            }
            CHECK(litryn_source_compact(f.source, litryn_source_revision(f.source)) == LITRYN_OK);
            litryn_typography_resolution compacted;
            CHECK(resolved(&f, &compacted));
            litryn_typography_destroy(compacted.result);
        }
        litryn_typography_destroy(a.result);
        litryn_typography_destroy(b.result);
        fresh.source = NULL;
        destroy(&fresh);
    }
    litryn_authored_sidecar_destroy(sidecar);
    destroy(&f);
    return true;
}

static bool document_property_work(void)
{
    const size_t counts[] = {1, 32, 1024};
    for (size_t n = 0; n < 3; ++n)
    {
        char source[32768];
        size_t at = (size_t)snprintf(source, sizeof(source), "\\style(basic, ");
        for (size_t i = 0; i < counts[n]; ++i)
        {
            const char *field = "font-size: 12pt,";
            CHECK(at + strlen(field) < sizeof(source));
            memcpy(source + at, field, strlen(field));
            at += strlen(field);
        }
        static const char close[] = ")\n\\document(style: basic)";
        CHECK(at + sizeof(close) < sizeof(source));
        memcpy(source + at, close, sizeof(close));
        fixture f;
        CHECK(create(&f, source, 0));
        const litryn_typography_request request = request_for(&f);
        litryn_typography_resolution result;
        CHECK(litryn_typography_resolve(litryn_allocator_system(), &request, &result) == LITRYN_OK);
        CHECK(result.outcome ==
              (n == 0 ? LITRYN_TYPOGRAPHY_RESOLVED : LITRYN_TYPOGRAPHY_AMBIGUOUS_CONTRIBUTION));
        CHECK(result.work.property_bindings == counts[n] && result.work.candidates == counts[n] &&
              result.work.name_queries == 2 * counts[n] + (n == 0 ? 3 : 2) &&
              result.work.configuration_queries == 1);
        /* The `\\document` call's `style` binding, the style's name and subject, then each binding
         * read for its class and its value; a refused document never reaches the root walk, which
         * reads the `\\style` name once. */
        CHECK(result.work.source_bytes == (n == 0 ? 15 : 10) + counts[n] * 18);
        printf("document property work fields=%zu candidates=%zu names=%zu source_bytes=%zu\n",
               counts[n], result.work.candidates, result.work.name_queries,
               result.work.source_bytes);
        litryn_typography_destroy(result.result);
        destroy(&f);
    }
    for (size_t n = 0; n < 3; ++n)
    {
        char source[1200];
        size_t at = (size_t)snprintf(source, sizeof(source), "\\style(basic, ");
        memset(source + at, 'x', counts[n]);
        at += counts[n];
        static const char close[] = ": true)\n\\document(style: basic)";
        memcpy(source + at, close, sizeof(close));
        fixture f;
        CHECK(create(&f, source, 0));
        const litryn_typography_request request = request_for(&f);
        litryn_typography_resolution result;
        CHECK(litryn_typography_resolve(litryn_allocator_system(), &request, &result) ==
                  LITRYN_OK &&
              result.outcome == LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE);
        /* An unknown name is refused as it is read, before any binding is collected: the
         * `\\document` call's `style` and the style's name are all that are read before it. */
        CHECK(result.work.name_queries == 3 && result.work.property_bindings == 0 &&
              result.work.source_bytes == (counts[n] < 16 ? 10 + counts[n] : 10));
        destroy(&f);
    }
    return true;
}

/* `text` resolved into `out`, with `allocator`. */
static litryn_result resolve_text(const char *text, litryn_allocator allocator, fixture *f,
                                  litryn_typography_resolution *out)
{
    if (!create(f, text, 0))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_typography_request request = request_for(f);
    const litryn_result status = litryn_typography_resolve(allocator, &request, out);
    if (status != LITRYN_OK)
    {
        destroy(f);
    }
    return status;
}

/* Whether `b` holds `a`'s strings, or as many of them as it holds, at their offsets
 * (litryn_typography_store_strings). */
static bool same_strings(const litryn_typography_store *a, const litryn_typography_store *b)
{
    litryn_vector bytes;
    size_t count = 0;
    CHECK(litryn_vector_init(&bytes, litryn_allocator_system(), 1, 1) == LITRYN_OK &&
          litryn_typography_store_strings(a, &count, &bytes) == LITRYN_OK && count != 0);
    const bool same = litryn_typography_store_same_strings(b, bytes.data, bytes.length, count);
    litryn_vector_destroy(&bytes);
    return same;
}

/* Whether every context of `a` reads its strings at the offsets its counterpart in `b` does. */
static bool same_offsets(const litryn_typography_store *a, const litryn_typography_store *b)
{
    const size_t count = litryn_typography_store_count(a);
    litryn_typography_cursor at_a = {0};
    litryn_typography_cursor at_b = {0};
    CHECK(count == litryn_typography_store_count(b) && count != 0);
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_typography_context *ca = litryn_typography_context_in(a, &at_a, i);
        const litryn_typography_context *cb = litryn_typography_context_in(b, &at_b, i);
        const litryn_typography_values *u = ca->values;
        const litryn_typography_values *v = cb->values;
        CHECK(!memcmp(&u->font_family, &v->font_family, sizeof(u->font_family)) &&
              !memcmp(&u->language, &v->language, sizeof(u->language)) &&
              !memcmp(&u->features, &v->features, sizeof(u->features)) &&
              !memcmp(&u->math_font, &v->math_font, sizeof(u->math_font)) &&
              ca->semantic_text == cb->semantic_text &&
              ca->semantic_text_length == cb->semantic_text_length);
    }
    return true;
}

/* A store's strings are interned, so its text holds each distinct string once, and an offset is
 * determined by content: the same text resolved again, independently, holds the same strings at
 * the same offsets (what litryn_typesetting_rebind relies on), and so does text whose strings
 * are the same; text asking for another string does not. Every allocation failure is clean. */
static bool store_strings(void)
{
    static const char base[] = "\\style(basic, font-family: \"Alpha Sans\", language: \"da\")\n"
                               "\\document(style: basic)\n\nOne \\strong{two} "
                               "\\format(font-family: \"Beta\"){three} "
                               "\\format(font-family: \"Alpha Sans\"){four}";
    static const char edited[] = "\\style(basic, font-family: \"Alpha Sans\", language: \"da\")\n"
                                 "\\document(style: basic)\n\nOne more \\strong{two} "
                                 "\\format(font-family: \"Beta\"){three} "
                                 "\\format(font-family: \"Alpha Sans\"){four}\n\nfive";
    static const char other[] = "\\style(basic, font-family: \"Alpha Sans\", language: \"da\")\n"
                                "\\document(style: basic)\n\nOne \\strong{two} "
                                "\\format(font-family: \"Gamma\"){three} "
                                "\\format(font-family: \"Alpha Sans\"){four}";
    const litryn_allocator system = litryn_allocator_system();
    fixture f[4];
    litryn_typography_resolution r[4];
    CHECK(resolve_text(base, system, &f[0], &r[0]) == LITRYN_OK &&
          resolve_text(base, system, &f[1], &r[1]) == LITRYN_OK &&
          resolve_text(edited, system, &f[2], &r[2]) == LITRYN_OK &&
          resolve_text(other, system, &f[3], &r[3]) == LITRYN_OK);
    const litryn_typography_store *s[4];
    for (size_t i = 0; i < 4; ++i)
    {
        CHECK(r[i].outcome == LITRYN_TYPOGRAPHY_RESOLVED);
        s[i] = litryn_typography_store_of(r[i].result);
    }
    /* Each distinct string once: "Alpha Sans", asked for twice, is held once. */
    litryn_vector told;
    size_t count = 0;
    CHECK(litryn_vector_init(&told, system, 1, 1) == LITRYN_OK &&
          litryn_typography_store_strings(s[0], &count, &told) == LITRYN_OK);
    size_t found = 0;
    for (size_t at = 0; at + 10 <= told.length; ++at)
    {
        found += !memcmp((const char *)told.data + at, "Alpha Sans", 10);
    }
    litryn_vector_destroy(&told);
    CHECK(found == 1);
    CHECK(same_strings(s[0], s[1]) && same_offsets(s[0], s[1]));
    CHECK(same_strings(s[0], s[2]));
    CHECK(!same_strings(s[0], s[3]));
    CHECK(!litryn_typography_store_same_strings(s[0], NULL, 0, 1));
    /* Distinct records change nothing of the strings. */
    fixture fd;
    CHECK(create(&fd, base, 0));
    litryn_typography_request distinct = request_for(&fd);
    distinct.distinct_records = true;
    litryn_typography_resolution rd;
    CHECK(litryn_typography_resolve(system, &distinct, &rd) == LITRYN_OK &&
          rd.outcome == LITRYN_TYPOGRAPHY_RESOLVED);
    CHECK(same_strings(s[0], litryn_typography_store_of(rd.result)) &&
          same_offsets(s[0], litryn_typography_store_of(rd.result)));
    litryn_typography_destroy(rd.result);
    destroy(&fd);
    /* Every allocation failure frees all it made; then the same strings again. */
    test_allocator_state state = {0};
    fixture ff;
    litryn_typography_resolution rf;
    CHECK(resolve_text(edited, test_allocator_make(&state), &ff, &rf) == LITRYN_OK);
    const size_t attempts = state.attempts;
    litryn_typography_destroy(rf.result);
    destroy(&ff);
    CHECK(state.live_count == 0 && !state.metadata_error && attempts != 0);
    for (size_t fail = 1; fail <= attempts; ++fail)
    {
        state = (test_allocator_state){.fail_on_attempt = fail};
        const litryn_result status = resolve_text(edited, test_allocator_make(&state), &ff, &rf);
        CHECK(status == LITRYN_ERROR_OUT_OF_MEMORY || status == LITRYN_ERROR_LIMIT);
        CHECK(state.live_count == 0 && !state.metadata_error);
    }
    state = (test_allocator_state){0};
    CHECK(resolve_text(edited, test_allocator_make(&state), &ff, &rf) == LITRYN_OK &&
          same_strings(s[2], litryn_typography_store_of(rf.result)) &&
          same_offsets(s[2], litryn_typography_store_of(rf.result)));
    litryn_typography_destroy(rf.result);
    destroy(&ff);
    CHECK(state.live_count == 0 && !state.metadata_error);
    for (size_t i = 0; i < 4; ++i)
    {
        litryn_typography_destroy(r[i].result);
        destroy(&f[i]);
    }
    puts("PASS: a store holds each string once, at an offset its content determines");
    return true;
}

/* A store's identity is its holders': it outlives the store and names it only while the store
 * lives. A holder that is an identity's only one moves it to a store with none, leaving the store
 * it named, so a holder taking one store after another keeps one identity; one with company takes
 * a spare reserved beforehand, and one with another allocator shares none. A failure to reserve
 * changes nothing. */
static bool store_identity(void)
{
    static const char text[] = "One \\strong{two}";
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    fixture f[3];
    litryn_typography_resolution r[3];
    const litryn_typography_store *s[3];
    for (size_t i = 0; i < 3; ++i)
    {
        CHECK(resolve_text(text, a, &f[i], &r[i]) == LITRYN_OK &&
              r[i].outcome == LITRYN_TYPOGRAPHY_RESOLVED);
        s[i] = litryn_typography_store_of(r[i].result);
        CHECK(litryn_typography_store_identity(s[i]) == NULL);
    }
    const size_t live = state.live_count;
    litryn_typography_identity *spare = NULL;
    state.fail_on_attempt = state.attempts + 1;
    CHECK(litryn_typography_identity_reserve(a, s[0], NULL, &spare) == LITRYN_ERROR_OUT_OF_MEMORY &&
          spare == NULL && state.live_count == live);
    state.fail_on_attempt = 0;
    CHECK(litryn_typography_identity_reserve(a, s[0], NULL, &spare) == LITRYN_OK && spare &&
          state.live_count == live + 1);
    const litryn_typography_identity *first = litryn_typography_identity_take(a, s[0], NULL, spare);
    CHECK(first == spare && litryn_typography_store_identity(s[0]) == first);
    /* A second holder of the same store holds the same identity, needing nothing. */
    CHECK(litryn_typography_identity_reserve(a, s[0], NULL, &spare) == LITRYN_OK && !spare);
    const litryn_typography_identity *second = litryn_typography_identity_take(a, s[0], NULL, NULL);
    CHECK(second == first && state.live_count == live + 1);
    /* With company, a holder moving to another store takes a spare. */
    CHECK(litryn_typography_identity_reserve(a, s[1], second, &spare) == LITRYN_OK && spare);
    second = litryn_typography_identity_take(a, s[1], second, spare);
    CHECK(second == spare && second != first && litryn_typography_store_identity(s[0]) == first &&
          litryn_typography_store_identity(s[1]) == second && state.live_count == live + 2);
    /* Alone, it moves its own: the store it left has none. */
    CHECK(litryn_typography_identity_reserve(a, s[2], first, &spare) == LITRYN_OK && !spare);
    CHECK(litryn_typography_identity_take(a, s[2], first, NULL) == first &&
          litryn_typography_store_identity(s[0]) == NULL &&
          litryn_typography_store_identity(s[2]) == first && state.live_count == live + 2);
    /* A holder with another allocator shares none: it holds no identity of a store that has one. */
    CHECK(litryn_typography_identity_reserve(litryn_allocator_system(), s[1], NULL, &spare) ==
              LITRYN_OK &&
          !spare);
    CHECK(litryn_typography_identity_take(litryn_allocator_system(), s[1], NULL, NULL) == NULL &&
          litryn_typography_store_identity(s[1]) == second);
    /* A store goes with its result; its identity stays while held, naming no store. */
    litryn_typography_destroy(r[2].result);
    destroy(&f[2]);
    CHECK(litryn_typography_identity_reserve(a, s[0], first, &spare) == LITRYN_OK && !spare);
    CHECK(litryn_typography_identity_take(a, s[0], first, NULL) == first &&
          litryn_typography_store_identity(s[0]) == first);
    litryn_typography_identity_drop(first);
    CHECK(litryn_typography_store_identity(s[0]) == NULL);
    litryn_typography_identity_drop(NULL);
    litryn_typography_destroy(r[1].result);
    destroy(&f[1]);
    litryn_typography_identity_drop(second);
    litryn_typography_destroy(r[0].result);
    destroy(&f[0]);
    CHECK(state.live_count == 0 && !state.metadata_error);
    puts("PASS: a store's identity is its holders', names the store only while it lives, and moves "
         "with its only holder");
    return true;
}

int main(void)
{
    return document_property_work() && document_updates() && document_work_and_failures() &&
                   document_defaults() && document_inheritance() && document_refusals() &&
                   local_style_work() && local_style_paragraphs() &&
                   empty_configuration_baseline() && decoded_storage_failures() &&
                   marks_and_inheritance() && opentype_properties() && features_property() &&
                   tracking_property() && transform_properties() && weight_and_width() &&
                   properties_and_provenance() && refusals() && lifetime_failures_and_work() &&
                   baseline_validation_and_projection() && store_strings() && store_identity()
               ? 0
               : 1;
}
