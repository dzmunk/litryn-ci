#include "authored_reuse.h"
#include "litryn/lexer.h"
#include "litryn/syntax.h"
#include "quantity.h"
#include "test.h"

#include <stdint.h>
#include <string.h>

typedef struct fixture
{
    litryn_source *source;
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
    litryn_authored_result *authored;
    litryn_authored_handle value;
} fixture;

static const litryn_source_id source_id = {91};

static void destroy(fixture *f)
{
    litryn_authored_result_destroy(f->authored);
    litryn_syntax_tree_destroy(f->syntax);
    litryn_token_stream_destroy(f->tokens);
    litryn_source_destroy(f->source);
}

static bool create(fixture *f, const char *expression, size_t unrelated, bool configured_root,
                   bool fragmented)
{
    const char *prefix = configured_root ? "\\document\n\\x(value: " : "\\x(value: ";
    const char *suffix = configured_root ? ")\n" : ")";
    const size_t length = strlen(prefix) + strlen(expression) + strlen(suffix) + unrelated * 12;
    char *bytes = NULL;
    CHECK(litryn_allocate(litryn_allocator_system(), length, 1, (void **)&bytes) == LITRYN_OK);
    size_t at = 0;
    for (size_t i = 0; i < unrelated; ++i)
    {
        memcpy(bytes + at, "Tail\n\n", 6);
        at += 6;
    }
    memcpy(bytes + at, prefix, strlen(prefix));
    at += strlen(prefix);
    memcpy(bytes + at, expression, strlen(expression));
    at += strlen(expression);
    memcpy(bytes + at, suffix, strlen(suffix));
    at += strlen(suffix);
    for (size_t i = 0; i < unrelated; ++i)
    {
        memcpy(bytes + at, "\n\nTail", 6);
        at += 6;
    }
    CHECK(at == length);
    *f = (fixture){0};
    CHECK(litryn_source_create(litryn_allocator_system(), bytes, length, &f->source) == LITRYN_OK);
    if (fragmented)
    {
        for (size_t i = 0; i < length; ++i)
        {
            litryn_source_edit edit = {
                .start = i, .delete_length = 1, .insert = "?", .insert_length = 1};
            CHECK(litryn_source_apply(f->source, litryn_source_revision(f->source), &edit, 1) ==
                  LITRYN_OK);
            edit.insert = bytes + i;
            CHECK(litryn_source_apply(f->source, litryn_source_revision(f->source), &edit, 1) ==
                  LITRYN_OK);
        }
    }
    litryn_deallocate(litryn_allocator_system(), bytes, length, 1);
    CHECK(litryn_token_stream_create(litryn_allocator_system(), &f->tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(litryn_allocator_system(), &f->syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(f->tokens, f->source, litryn_source_revision(f->source)) ==
          LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(f->syntax, f->source, f->tokens,
                                   litryn_source_revision(f->source)) == LITRYN_OK);
    CHECK(litryn_authored_lower_full(litryn_allocator_system(), f->source, f->syntax, source_id,
                                     &f->authored) == LITRYN_OK);
    if (configured_root)
    {
        litryn_authored_result *reusable = NULL;
        CHECK(litryn_authored_reuse_initialize(f->authored, &reusable, NULL) == LITRYN_OK);
        bool equal = false;
        CHECK(litryn_authored_reuse_result_equal(f->authored, reusable, &equal) == LITRYN_OK &&
              equal);
        litryn_authored_result_destroy(f->authored);
        f->authored = reusable;
    }
    for (litryn_authored_handle node = litryn_authored_handle_null();
         litryn_authored_result_next_node(f->authored, &node);)
    {
        litryn_authored_node_info info;
        CHECK(litryn_authored_result_node(f->authored, node, &info) == LITRYN_OK);
        if (info.kind == LITRYN_AUTHORED_BINDING)
        {
            litryn_authored_entry entry;
            CHECK(litryn_authored_result_entry(f->authored, node, 0, &entry) == LITRYN_OK);
            CHECK(entry.kind == LITRYN_AUTHORED_ENTRY_VALUE);
            f->value = entry.target;
            return true;
        }
    }
    CHECK(false);
    return false;
}

static bool evaluate(fixture *f, litryn_quantity_evaluation *out)
{
    CHECK(litryn_quantity_evaluate(litryn_allocator_system(), f->source, source_id, f->authored,
                                   f->value, NULL, out) == LITRYN_OK);
    CHECK(out->authored == f->authored && litryn_authored_handle_equal(out->expression, f->value));
    CHECK(out->source.id.value == source_id.value &&
          out->source.revision == litryn_source_revision(f->source));
    return true;
}

typedef struct example
{
    const char *text;
    litryn_u64 numerator;
    litryn_u64 denominator;
    bool negative;
    litryn_quantity_kind kind;
} example;

static litryn_quantity_rational magnitude(litryn_quantity value)
{
    return value.kind == LITRYN_QUANTITY_SCALAR  ? value.as.scalar
           : value.kind == LITRYN_QUANTITY_RATIO ? value.as.ratio
           : value.kind == LITRYN_QUANTITY_ANGLE ? value.as.angle
                                                 : value.as.length.absolute;
}

static bool examples(void)
{
    const example cases[] = {
        {"0", 0, 1, false, LITRYN_QUANTITY_SCALAR},
        {"72pt", 1, 1, false, LITRYN_QUANTITY_LENGTH},
        {"1pt", 1, 72, false, LITRYN_QUANTITY_LENGTH},
        {"50%", 1, 2, false, LITRYN_QUANTITY_RATIO},
        {"70%", 7, 10, false, LITRYN_QUANTITY_RATIO},
        {"100%", 1, 1, false, LITRYN_QUANTITY_RATIO},
        {"-25%", 1, 4, true, LITRYN_QUANTITY_RATIO},
        {"0%", 0, 1, false, LITRYN_QUANTITY_RATIO},
        {"1000%", 10, 1, false, LITRYN_QUANTITY_RATIO},
        {"0.001%", 1, 100000, false, LITRYN_QUANTITY_RATIO},
        {"1844674407370955161500%", UINT64_MAX, 1, false, LITRYN_QUANTITY_RATIO},
        {"50% + 25%", 3, 4, false, LITRYN_QUANTITY_RATIO},
        {"50% - 75%", 1, 4, true, LITRYN_QUANTITY_RATIO},
        {"2 * 50%", 1, 1, false, LITRYN_QUANTITY_RATIO},
        {"50% * 2", 1, 1, false, LITRYN_QUANTITY_RATIO},
        {"50% / 2", 1, 4, false, LITRYN_QUANTITY_RATIO},
        {"-(50% + 25%)", 3, 4, true, LITRYN_QUANTITY_RATIO},
        {"0.000000000000000000000000000000000000000000%", 0, 1, false, LITRYN_QUANTITY_RATIO},
        {"2em / 1em", 2, 1, false, LITRYN_QUANTITY_SCALAR},
        {"(6pt + 2em) / (3pt + 1em)", 2, 1, false, LITRYN_QUANTITY_SCALAR},
        {"(6pt - 2em) / (-3pt + 1em)", 2, 1, true, LITRYN_QUANTITY_SCALAR},
        {"0pt / (1pt + 1em)", 0, 1, false, LITRYN_QUANTITY_SCALAR},
        {"(18446744073709551615in + 18446744073709551615em) / "
         "(18446744073709551615in + 18446744073709551615em)",
         1, 1, false, LITRYN_QUANTITY_SCALAR},
        {"(1in / 18446744073709551615 + 1em / 18446744073709551614) / "
         "(1in / 18446744073709551615 + 1em / 18446744073709551614)",
         1, 1, false, LITRYN_QUANTITY_SCALAR},
        {"01", 1, 1, false, LITRYN_QUANTITY_SCALAR},
        {"+1", 1, 1, false, LITRYN_QUANTITY_SCALAR},
        {"-1", 1, 1, true, LITRYN_QUANTITY_SCALAR},
        {"1.0", 1, 1, false, LITRYN_QUANTITY_SCALAR},
        {"0.5", 1, 2, false, LITRYN_QUANTITY_SCALAR},
        {"1000", 1000, 1, false, LITRYN_QUANTITY_SCALAR},
        {"0.001", 1, 1000, false, LITRYN_QUANTITY_SCALAR},
        {"2.54cm", 1, 1, false, LITRYN_QUANTITY_LENGTH},
        {"25.4mm", 1, 1, false, LITRYN_QUANTITY_LENGTH},
        {"1in", 1, 1, false, LITRYN_QUANTITY_LENGTH},
        {"12pt", 1, 6, false, LITRYN_QUANTITY_LENGTH},
        {"1pc", 1, 6, false, LITRYN_QUANTITY_LENGTH},
        {"1in + 2.54cm", 2, 1, false, LITRYN_QUANTITY_LENGTH},
        {"2 * 6pt", 1, 6, false, LITRYN_QUANTITY_LENGTH},
        {"6pt * 2", 1, 6, false, LITRYN_QUANTITY_LENGTH},
        {"12pt / 2", 1, 12, false, LITRYN_QUANTITY_LENGTH},
        {"12pt / 6pt", 2, 1, false, LITRYN_QUANTITY_SCALAR},
        /* Angles are their own kind (LANGUAGE §12): like kinds add, numbers scale them. */
        {"90deg", 90, 1, false, LITRYN_QUANTITY_ANGLE},
        {"-22.5deg", 45, 2, true, LITRYN_QUANTITY_ANGLE},
        {"30deg + 15deg", 45, 1, false, LITRYN_QUANTITY_ANGLE},
        {"2 * 15deg", 30, 1, false, LITRYN_QUANTITY_ANGLE},
        {"45deg / 2", 45, 2, false, LITRYN_QUANTITY_ANGLE},
        {"90deg / 30deg", 3, 1, false, LITRYN_QUANTITY_SCALAR},
        {"1in - 25.4mm", 0, 1, false, LITRYN_QUANTITY_LENGTH},
        {"1000pt", 125, 9, false, LITRYN_QUANTITY_LENGTH},
        {"0.001in", 1, 1000, false, LITRYN_QUANTITY_LENGTH},
        {"-6pt + 2pt", 1, 18, true, LITRYN_QUANTITY_LENGTH},
        {"-(2pt + 3pt)", 5, 72, true, LITRYN_QUANTITY_LENGTH},
        {"+ (2pt + 3pt)", 5, 72, false, LITRYN_QUANTITY_LENGTH},
        /* Sums reduced in one limb, past it, and with zero. */
        {"1 / 6 + 1 / 10", 4, 15, false, LITRYN_QUANTITY_SCALAR},
        {"1 / 6 - 1 / 10", 1, 15, false, LITRYN_QUANTITY_SCALAR},
        {"1 / 4 + 1 / 4", 1, 2, false, LITRYN_QUANTITY_SCALAR},
        {"18446744073709551615 / 2 + 1 / 2", UINT64_C(9223372036854775808), 1, false,
         LITRYN_QUANTITY_SCALAR},
        {"0 + 3 / 7", 3, 7, false, LITRYN_QUANTITY_SCALAR},
        {"-0.5 + 0", 1, 2, true, LITRYN_QUANTITY_SCALAR},
        {"0in - 3pt", 1, 24, true, LITRYN_QUANTITY_LENGTH},
        {"1 + 2 * 3", 7, 1, false, LITRYN_QUANTITY_SCALAR},
        {"(1 + 2) * 3", 9, 1, false, LITRYN_QUANTITY_SCALAR},
        {"8 / 2 / 2", 2, 1, false, LITRYN_QUANTITY_SCALAR},
        {"8 - 2 - 1", 5, 1, false, LITRYN_QUANTITY_SCALAR},
        {"1\n-- [ between ]\n + 2", 3, 1, false, LITRYN_QUANTITY_SCALAR},
        {"3\n--2\n", 3, 1, false, LITRYN_QUANTITY_SCALAR},
        {"3 - -2", 5, 1, false, LITRYN_QUANTITY_SCALAR},
        {"3\n-- [note]\n - 2", 1, 1, false, LITRYN_QUANTITY_SCALAR},
        {"-0pt", 0, 1, false, LITRYN_QUANTITY_LENGTH},
        {"0.0000000000000000000000000in", 0, 1, false, LITRYN_QUANTITY_LENGTH},
        {"18446744073709551615", UINT64_MAX, 1, false, LITRYN_QUANTITY_SCALAR},
        {"1844674407370955161.6", UINT64_C(9223372036854775808), 5, false, LITRYN_QUANTITY_SCALAR},
        {"1.00000000000000000000000000000000000000", 1, 1, false, LITRYN_QUANTITY_SCALAR},
        {"0.000000000000000000108420217248550443400745280086994171142578125", 1,
         UINT64_C(9223372036854775808), false, LITRYN_QUANTITY_SCALAR},
        {"18446744073709551615 / 2 + 18446744073709551615 / 2", UINT64_MAX, 1, false,
         LITRYN_QUANTITY_SCALAR},
        {"18446744073709551614 / 18446744073709551615 + 1 / 18446744073709551615", 1, 1, false,
         LITRYN_QUANTITY_SCALAR},
        {"18446744073709551615 / 18446744073709551614 - 18446744073709551613 / "
         "18446744073709551614",
         1, UINT64_C(9223372036854775807), false, LITRYN_QUANTITY_SCALAR},
        {"(18446744073709551615 / 18446744073709551614) * (18446744073709551614 / "
         "18446744073709551615)",
         1, 1, false, LITRYN_QUANTITY_SCALAR},
        {"0 * (1 / 18446744073709551615)", 0, 1, false, LITRYN_QUANTITY_SCALAR},
        {"(18446744069414584321 / 4294967295) - (18446744060824649729 / 4294967293)", 2,
         UINT64_C(18446744056529682435), true, LITRYN_QUANTITY_SCALAR},
        {"(18446744060824649729 / 4294967293) - (18446744069414584321 / 4294967295)", 2,
         UINT64_C(18446744056529682435), false, LITRYN_QUANTITY_SCALAR},
        {"1 / -2", 1, 2, true, LITRYN_QUANTITY_SCALAR},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        for (unsigned mode = 0; mode < 3; ++mode)
        {
            fixture f;
            litryn_quantity_evaluation result;
            CHECK(create(&f, cases[i].text, 0, mode == 1, mode == 2));
            CHECK(evaluate(&f, &result));
            if (result.outcome != LITRYN_QUANTITY_EVALUATED ||
                magnitude(result.value).numerator != cases[i].numerator ||
                magnitude(result.value).denominator != cases[i].denominator)
            {
                fprintf(stderr, "quantity: %s: outcome %d, %llu/%llu\n", cases[i].text,
                        (int)result.outcome, (unsigned long long)magnitude(result.value).numerator,
                        (unsigned long long)magnitude(result.value).denominator);
            }
            CHECK(result.outcome == LITRYN_QUANTITY_EVALUATED);
            CHECK(magnitude(result.value).numerator == cases[i].numerator &&
                  magnitude(result.value).denominator == cases[i].denominator);
            CHECK(magnitude(result.value).negative == cases[i].negative &&
                  result.value.kind == cases[i].kind);
            const litryn_quantity_evaluation before = result;
            CHECK(litryn_source_compact(f.source, litryn_source_revision(f.source)) == LITRYN_OK);
            CHECK(evaluate(&f, &result));
            bool equal = false;
            CHECK(litryn_quantity_equal(before.value, result.value, &equal) == LITRYN_OK && equal);
            CHECK(result.origin.start == before.origin.start &&
                  result.origin.length == before.origin.length);
            destroy(&f);
        }
    }
    return true;
}

static bool refusals(void)
{
    const struct
    {
        const char *text;
        litryn_quantity_outcome outcome;
    } cases[] = {
        {"1pt + 2", LITRYN_QUANTITY_TYPE_ERROR},
        {"15deg + 1", LITRYN_QUANTITY_TYPE_ERROR},
        {"15deg + 1pt", LITRYN_QUANTITY_TYPE_ERROR},
        {"15deg * 2deg", LITRYN_QUANTITY_TYPE_ERROR},
        {"10% * 15deg", LITRYN_QUANTITY_TYPE_ERROR},
        {"1em / 1pt", LITRYN_QUANTITY_CONTEXT_REQUIRED},
        {"1pt / 1em", LITRYN_QUANTITY_CONTEXT_REQUIRED},
        {"(6pt + 1em) / (3pt + 1em)", LITRYN_QUANTITY_CONTEXT_REQUIRED},
        {"(6pt - 2em) / (3pt + 1em)", LITRYN_QUANTITY_CONTEXT_REQUIRED},
        {"(18446744073709551615in + 1em) / (1in + 18446744073709551615em)",
         LITRYN_QUANTITY_CONTEXT_REQUIRED},
        {"(18446744073709551615in + 18446744073709551615em) / (0.5in + 0.5em)",
         LITRYN_QUANTITY_OVERFLOW},
        {"1em / (1em - 1em)", LITRYN_QUANTITY_DIVIDE_BY_ZERO},
        {"0em / 0pt", LITRYN_QUANTITY_DIVIDE_BY_ZERO},
        {"1 + 50%", LITRYN_QUANTITY_TYPE_ERROR},
        {"50% - 1", LITRYN_QUANTITY_TYPE_ERROR},
        {"50% * 50%", LITRYN_QUANTITY_TYPE_ERROR},
        /* A length plus or minus a percentage is a type error: no mixed kind (LANGUAGE). */
        {"70% - 1cm", LITRYN_QUANTITY_TYPE_ERROR},
        {"1cm + 50%", LITRYN_QUANTITY_TYPE_ERROR},
        {"100% - 2em", LITRYN_QUANTITY_TYPE_ERROR},
        {"50% / 50%", LITRYN_QUANTITY_TYPE_ERROR},
        {"1 / 50%", LITRYN_QUANTITY_TYPE_ERROR},
        {"(50% + 1pt) + 1", LITRYN_QUANTITY_TYPE_ERROR},
        {"1 - (50% + 1pt)", LITRYN_QUANTITY_TYPE_ERROR},
        {"(50% + 1pt) * 1pt", LITRYN_QUANTITY_TYPE_ERROR},
        {"(50% + 1pt) * 50%", LITRYN_QUANTITY_TYPE_ERROR},
        {"(50% + 1pt) * (50% + 1pt)", LITRYN_QUANTITY_TYPE_ERROR},
        {"(50% + 1pt) / (50% + 1pt)", LITRYN_QUANTITY_TYPE_ERROR},
        {"1 / (50% + 1pt)", LITRYN_QUANTITY_TYPE_ERROR},
        {"1em / 0", LITRYN_QUANTITY_DIVIDE_BY_ZERO},
        {"50% / 0", LITRYN_QUANTITY_DIVIDE_BY_ZERO},
        {"(50% + 1pt) / 0", LITRYN_QUANTITY_TYPE_ERROR},
        {"50% * 1pt / 0", LITRYN_QUANTITY_DIVIDE_BY_ZERO},
        {"18446744073709551615em * 2", LITRYN_QUANTITY_OVERFLOW},
        {"(1in + 18446744073709551615em) + 1em", LITRYN_QUANTITY_OVERFLOW},
        {"(1844674407370955161500% + 1em) + 1%", LITRYN_QUANTITY_TYPE_ERROR},
        {"1844674407370955161500% * 18446744073709551615in", LITRYN_QUANTITY_OVERFLOW},
        {"1 + 2pt", LITRYN_QUANTITY_TYPE_ERROR},
        {"1pt * 2pt", LITRYN_QUANTITY_TYPE_ERROR},
        {"2 / 1pt", LITRYN_QUANTITY_TYPE_ERROR},
        {"1pt / 0", LITRYN_QUANTITY_DIVIDE_BY_ZERO},
        {"0 / 0", LITRYN_QUANTITY_DIVIDE_BY_ZERO},
        {"1foo", LITRYN_QUANTITY_UNKNOWN_UNIT},
        {"1e", LITRYN_QUANTITY_UNKNOWN_UNIT},
        /* Numbers are plain decimals (LANGUAGE): `1e3` is 1 in an unknown unit. */
        {"1e3", LITRYN_QUANTITY_UNKNOWN_UNIT},
        {"1bp", LITRYN_QUANTITY_UNKNOWN_UNIT},
        {"1texpt", LITRYN_QUANTITY_UNKNOWN_UNIT},
        {"1ex", LITRYN_QUANTITY_CONTEXTUAL_UNIT_UNSUPPORTED},
        {"1ch", LITRYN_QUANTITY_CONTEXTUAL_UNIT_UNSUPPORTED},
        {"1rem", LITRYN_QUANTITY_CONTEXTUAL_UNIT_UNSUPPORTED},
        {"1lh", LITRYN_QUANTITY_CONTEXTUAL_UNIT_UNSUPPORTED},
        {"1rlh", LITRYN_QUANTITY_CONTEXTUAL_UNIT_UNSUPPORTED},
        {"1vw", LITRYN_QUANTITY_CONTEXTUAL_UNIT_UNSUPPORTED},
        {"1vh", LITRYN_QUANTITY_CONTEXTUAL_UNIT_UNSUPPORTED},
        {"1vmin", LITRYN_QUANTITY_CONTEXTUAL_UNIT_UNSUPPORTED},
        {"1vmax", LITRYN_QUANTITY_CONTEXTUAL_UNIT_UNSUPPORTED},
        {"1px", LITRYN_QUANTITY_UNKNOWN_UNIT},
        {"1PT", LITRYN_QUANTITY_UNKNOWN_UNIT},
        {"1dd", LITRYN_QUANTITY_UNKNOWN_UNIT},
        {"1cc", LITRYN_QUANTITY_UNKNOWN_UNIT},
        {"1sp", LITRYN_QUANTITY_UNKNOWN_UNIT},
        {"1q", LITRYN_QUANTITY_UNKNOWN_UNIT},
        {"10000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"
         "00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"
         "00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"
         "0000000000000000000000000000000000",
         LITRYN_QUANTITY_OVERFLOW},
        {"0."
         "00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"
         "00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"
         "00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"
         "000000000000000000000000000000001",
         LITRYN_QUANTITY_OVERFLOW},
        {"18446744073709551616", LITRYN_QUANTITY_OVERFLOW},
        {"18446744073709551615 * 2", LITRYN_QUANTITY_OVERFLOW},
        {"18446744073709551615 + 1", LITRYN_QUANTITY_OVERFLOW},
        {"(18446744073709551615 + 1) * 0", LITRYN_QUANTITY_OVERFLOW},
        {"0pt * 0pt", LITRYN_QUANTITY_TYPE_ERROR},
        {"18446744073709551615 * 0 + 1foo", LITRYN_QUANTITY_UNKNOWN_UNIT},
        {"\\lua{return 1}", LITRYN_QUANTITY_INVALID_VALUE},
        {"symbol", LITRYN_QUANTITY_INVALID_VALUE},
        {"{Content}", LITRYN_QUANTITY_INVALID_VALUE},
        {"\"text\"", LITRYN_QUANTITY_INVALID_VALUE},
        {"true", LITRYN_QUANTITY_INVALID_VALUE},
        {"none", LITRYN_QUANTITY_INVALID_VALUE},
        {"1 +", LITRYN_QUANTITY_INVALID_VALUE},
        {"(1,,)", LITRYN_QUANTITY_INVALID_VALUE},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        fixture f;
        litryn_quantity_evaluation result;
        CHECK(create(&f, cases[i].text, 0, false, false));
        CHECK(evaluate(&f, &result));
        if (result.outcome != cases[i].outcome)
        {
            fprintf(stderr, "refusal %s: %d expected %d\n", cases[i].text, (int)result.outcome,
                    (int)cases[i].outcome);
        }
        CHECK(result.outcome == cases[i].outcome);
        if (cases[i].outcome != LITRYN_QUANTITY_INVALID_VALUE)
        {
            CHECK(litryn_syntax_tree_diagnostic_count(f.syntax) == 0);
        }
        destroy(&f);
    }
    return true;
}

static bool equality_and_provenance(void)
{
    const char *pairs[][2] = {{"72pt", "1in"},
                              {"1pc", "12pt"},
                              {"1em", "1em"},
                              {"6pt + 0.5em", "0.5em + 6pt"},
                              {"50% * 2cm", "1cm"},
                              {"50%", "100% / 2"},
                              {"2.54cm", "1in"},
                              {"25.4mm", "1in"},
                              {"12pt", "1pc"},
                              {"1in + 2.54cm", "2in"},
                              /* A fraction too long is the nearest there is. */
                              {"18446744073709551615 / 18446744073709551614 + "
                               "18446744073709551615 / 18446744073709551613",
                               "2"},
                              {"1 / 18446744073709551615 + 1 / 18446744073709551614", "0"},
                              {"0.5in + 1in / 18446744073709551615", "0.5in"}};
    for (size_t i = 0; i < sizeof(pairs) / sizeof(pairs[0]); ++i)
    {
        fixture left;
        fixture right;
        litryn_quantity_evaluation a;
        litryn_quantity_evaluation b;
        CHECK(create(&left, pairs[i][0], 0, false, false));
        CHECK(create(&right, pairs[i][1], 0, true, false));
        CHECK(evaluate(&left, &a) && evaluate(&right, &b));
        bool equal = false;
        litryn_quantity_order order;
        CHECK(litryn_quantity_equal(a.value, b.value, &equal) == LITRYN_OK && equal);
        CHECK(litryn_quantity_compare(a.value, b.value, &order) == LITRYN_OK &&
              order.outcome == LITRYN_QUANTITY_EVALUATED && order.order == 0);
        destroy(&left);
        destroy(&right);
    }
    const char *names[] = {"01pt", "1.0pt", "1pt"};
    fixture fixtures[3];
    litryn_quantity_evaluation results[3];
    for (size_t i = 0; i < 3; ++i)
    {
        CHECK(create(&fixtures[i], names[i], 0, false, false));
        CHECK(evaluate(&fixtures[i], &results[i]));
        char spelling[8] = {0};
        CHECK(results[i].origin.length == strlen(names[i]));
        CHECK(litryn_authored_result_copy_origin(fixtures[i].authored, &results[i].origin,
                                                 source_id, fixtures[i].source,
                                                 spelling) == LITRYN_OK);
        CHECK(strcmp(spelling, names[i]) == 0);
        bool equal = false;
        CHECK(litryn_quantity_equal(results[0].value, results[i].value, &equal) == LITRYN_OK &&
              equal);
    }
    for (size_t i = 0; i < 3; ++i)
    {
        destroy(&fixtures[i]);
    }
    const litryn_quantity a = {
        .kind = LITRYN_QUANTITY_SCALAR,
        .as.scalar = {.numerator = UINT64_MAX, .denominator = UINT64_MAX - 1}};
    litryn_quantity b = {.kind = LITRYN_QUANTITY_SCALAR,
                         .as.scalar = {.numerator = UINT64_MAX - 1, .denominator = UINT64_MAX - 2}};
    litryn_quantity_order order;
    CHECK(litryn_quantity_compare(a, b, &order) == LITRYN_OK && order.order == -1 &&
          order.outcome == LITRYN_QUANTITY_EVALUATED);
    CHECK(litryn_quantity_compare(b, a, &order) == LITRYN_OK && order.order == 1);
    CHECK(litryn_quantity_compare(a, a, &order) == LITRYN_OK && order.order == 0);
    b.as.scalar.negative = true;
    CHECK(litryn_quantity_compare(a, b, &order) == LITRYN_OK && order.order == 1);
    b = (litryn_quantity){.kind = LITRYN_QUANTITY_RATIO, .as.ratio = a.as.scalar};
    bool equal = true;
    CHECK(litryn_quantity_equal(a, b, &equal) == LITRYN_OK && !equal);
    CHECK(litryn_quantity_compare(a, b, &order) == LITRYN_OK &&
          order.outcome == LITRYN_QUANTITY_TYPE_ERROR);
    b.as.ratio.denominator = 0;
    CHECK(litryn_quantity_equal(a, b, &equal) == LITRYN_ERROR_INVALID_ARGUMENT);
    order = (litryn_quantity_order){.outcome = LITRYN_QUANTITY_OVERFLOW, .order = 77};
    CHECK(litryn_quantity_compare(a, b, &order) == LITRYN_ERROR_INVALID_ARGUMENT &&
          order.outcome == LITRYN_QUANTITY_OVERFLOW && order.order == 77);

    return true;
}

#define R(n, d) {.numerator = (n), .denominator = (d)}
#define N(n, d) {.numerator = (n), .denominator = (d), .negative = true}

static bool contextual_values(void)
{
    const struct
    {
        const char *text;
        litryn_quantity_kind kind;
        litryn_quantity_rational absolute;
        litryn_quantity_rational em;
        litryn_quantity_rational ratio;
    } cases[] = {
        {"1em", LITRYN_QUANTITY_LENGTH, R(0, 1), R(1, 1), R(0, 1)},
        {"0.5em", LITRYN_QUANTITY_LENGTH, R(0, 1), R(1, 2), R(0, 1)},
        {"2 * 1em", LITRYN_QUANTITY_LENGTH, R(0, 1), R(2, 1), R(0, 1)},
        {"1em * 2", LITRYN_QUANTITY_LENGTH, R(0, 1), R(2, 1), R(0, 1)},
        {"1em / 2", LITRYN_QUANTITY_LENGTH, R(0, 1), R(1, 2), R(0, 1)},
        {"6pt + 0.5em", LITRYN_QUANTITY_LENGTH, R(1, 12), R(1, 2), R(0, 1)},
        {"2em + 3pt", LITRYN_QUANTITY_LENGTH, R(1, 24), R(2, 1), R(0, 1)},
        {"(6pt + 2em) - (3pt + 1em)", LITRYN_QUANTITY_LENGTH, R(1, 24), R(1, 1), R(0, 1)},
        {"-(6pt + 0.5em)", LITRYN_QUANTITY_LENGTH, N(1, 12), N(1, 2), R(0, 1)},
        {"+(6pt + 0.5em)", LITRYN_QUANTITY_LENGTH, R(1, 12), R(1, 2), R(0, 1)},
        {"(6pt + 0.5em) * -2", LITRYN_QUANTITY_LENGTH, N(1, 6), N(1, 1), R(0, 1)},
        {"(6pt + 0.5em) / -2", LITRYN_QUANTITY_LENGTH, N(1, 24), N(1, 4), R(0, 1)},
        {"(6pt + 0.5em) * 0", LITRYN_QUANTITY_LENGTH, R(0, 1), R(0, 1), R(0, 1)},
        {"1em - 1em", LITRYN_QUANTITY_LENGTH, R(0, 1), R(0, 1), R(0, 1)},
        {"-0em", LITRYN_QUANTITY_LENGTH, R(0, 1), R(0, 1), R(0, 1)},
        {"0.000000000000000000000000em", LITRYN_QUANTITY_LENGTH, R(0, 1), R(0, 1), R(0, 1)},
        /* A percentage times a length is a length (LANGUAGE §12). */
        {"50% * 2cm", LITRYN_QUANTITY_LENGTH, R(50, 127), R(0, 1), R(0, 1)},
        {"2em * 50%", LITRYN_QUANTITY_LENGTH, R(0, 1), R(1, 1), R(0, 1)},
        {"70% * (1cm + 2em)", LITRYN_QUANTITY_LENGTH, R(35, 127), R(7, 5), R(0, 1)},
        {"-50% * 2cm", LITRYN_QUANTITY_LENGTH, N(50, 127), R(0, 1), R(0, 1)},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        const litryn_quantity_length length = {.absolute = cases[i].absolute, .em = cases[i].em};
        const litryn_quantity expected = {.kind = cases[i].kind, .as.length = length};
        for (unsigned mode = 0; mode < 3; ++mode)
        {
            fixture f;
            litryn_quantity_evaluation result;
            CHECK(create(&f, cases[i].text, 0, mode == 1, mode == 2));
            CHECK(litryn_syntax_tree_diagnostic_count(f.syntax) == 0);
            CHECK(evaluate(&f, &result));
            bool equal = false;
            CHECK(result.outcome == LITRYN_QUANTITY_EVALUATED);
            CHECK(litryn_quantity_equal(result.value, expected, &equal) == LITRYN_OK);
            if (!equal)
            {
                fprintf(stderr, "contextual value mismatch: %s\n", cases[i].text);
            }
            CHECK(equal);
            if (strcmp(cases[i].text, "70% * (1cm + 2em)") == 0)
            {
                char spelling[32] = {0};
                CHECK(result.origin.length == strlen(cases[i].text));
                CHECK(litryn_authored_result_copy_origin(f.authored, &result.origin, source_id,
                                                         f.source, spelling) == LITRYN_OK);
                CHECK(strcmp(spelling, cases[i].text) == 0);
            }
            const litryn_quantity_evaluation previous = result;
            CHECK(litryn_source_compact(f.source, litryn_source_revision(f.source)) == LITRYN_OK);
            CHECK(evaluate(&f, &result));
            CHECK(litryn_quantity_equal(previous.value, result.value, &equal) == LITRYN_OK &&
                  equal);
            CHECK(result.origin.start == previous.origin.start &&
                  result.origin.length == previous.origin.length);
            if (mode == 0)
            {
                test_allocator_state state = {0};
                CHECK(litryn_quantity_evaluate(test_allocator_make(&state), f.source, source_id,
                                               f.authored, f.value, NULL, &result) == LITRYN_OK);
                const size_t attempts = state.attempts;
                CHECK(state.live_count == 0 && !state.metadata_error);
                for (size_t fail = 1; fail <= attempts; ++fail)
                {
                    state = (test_allocator_state){.fail_on_attempt = fail};
                    unsigned char sentinel[sizeof(result)];
                    memcpy(sentinel, &result, sizeof(result));
                    CHECK(litryn_quantity_evaluate(test_allocator_make(&state), f.source, source_id,
                                                   f.authored, f.value, NULL,
                                                   &result) == LITRYN_ERROR_OUT_OF_MEMORY);
                    CHECK(memcmp(sentinel, &result, sizeof(result)) == 0 && state.live_count == 0 &&
                          !state.metadata_error);
                    state.fail_on_attempt = 0;
                    CHECK(litryn_quantity_evaluate(test_allocator_make(&state), f.source, source_id,
                                                   f.authored, f.value, NULL,
                                                   &result) == LITRYN_OK);
                    CHECK(result.outcome == LITRYN_QUANTITY_EVALUATED && state.live_count == 0 &&
                          !state.metadata_error);
                    CHECK(litryn_quantity_equal(result.value, expected, &equal) == LITRYN_OK &&
                          equal);
                }
            }
            destroy(&f);
        }
    }

    const struct
    {
        const char *left;
        const char *right;
        litryn_quantity_outcome outcome;
        int order;
    } comparisons[] = {
        {"50%", "0.5", LITRYN_QUANTITY_TYPE_ERROR, 0},
        {"0em", "0", LITRYN_QUANTITY_TYPE_ERROR, 0},
        {"50%", "70%", LITRYN_QUANTITY_EVALUATED, -1},
        {"-70%", "-50%", LITRYN_QUANTITY_EVALUATED, -1},
        {"1em", "1pt", LITRYN_QUANTITY_CONTEXT_REQUIRED, 0},
        {"1em", "2em", LITRYN_QUANTITY_CONTEXT_REQUIRED, 0},
        {"1pt + 1em", "2pt + 1em", LITRYN_QUANTITY_EVALUATED, -1},
        {"50% * 2pt", "50% * 4pt", LITRYN_QUANTITY_EVALUATED, -1},
    };

    for (size_t i = 0; i < sizeof(comparisons) / sizeof(comparisons[0]); ++i)
    {
        fixture a;
        fixture b;
        litryn_quantity_evaluation left;
        litryn_quantity_evaluation right;
        CHECK(create(&a, comparisons[i].left, 0, false, false));
        CHECK(create(&b, comparisons[i].right, 0, false, false));
        CHECK(evaluate(&a, &left) && evaluate(&b, &right));
        CHECK(left.outcome == LITRYN_QUANTITY_EVALUATED &&
              right.outcome == LITRYN_QUANTITY_EVALUATED);
        bool equal = true;
        CHECK(litryn_quantity_equal(left.value, right.value, &equal) == LITRYN_OK && !equal);
        litryn_quantity_order order;
        CHECK(litryn_quantity_compare(left.value, right.value, &order) == LITRYN_OK);
        CHECK(order.outcome == comparisons[i].outcome);
        if (order.outcome == LITRYN_QUANTITY_EVALUATED)
        {
            CHECK(order.order == comparisons[i].order);
        }
        destroy(&a);
        destroy(&b);
    }
    return true;
}

#undef R
#undef N

static bool depth_work_and_failures(void)
{
    const size_t terms[] = {1, 16, 512, 4096};
    const size_t unrelated[] = {0, 100, 1000};
    char expression[16384];
    for (size_t t = 0; t < sizeof(terms) / sizeof(terms[0]); ++t)
    {
        size_t length = 0;
        for (size_t i = 1; i < terms[t]; ++i)
        {
            memcpy(expression + length, "1 + ", 4);
            length += 4;
        }
        expression[length++] = '1';
        expression[length] = '\0';
        size_t allocations = 0;
        for (size_t u = 0; u < sizeof(unrelated) / sizeof(unrelated[0]); ++u)
        {
            fixture f;
            litryn_quantity_evaluation value;
            test_allocator_state state = {0};
            CHECK(create(&f, expression, unrelated[u], false, false));
            CHECK(litryn_quantity_evaluate(test_allocator_make(&state), f.source, source_id,
                                           f.authored, f.value, NULL, &value) == LITRYN_OK);
            CHECK(value.outcome == LITRYN_QUANTITY_EVALUATED &&
                  value.value.as.scalar.numerator == terms[t] &&
                  value.value.as.scalar.denominator == 1);
            CHECK(value.nodes_visited == terms[t] * 2 - 1 && value.spelling_bytes == terms[t]);
            CHECK(state.live_count == 0 && !state.metadata_error);
            if (u == 0)
            {
                allocations = state.attempts;
            }
            CHECK(state.attempts == allocations);
            printf(
                "quantity work nodes=%zu unrelated_each=%zu bytes=%zu stack=%zu allocations=%zu\n",
                value.nodes_visited, unrelated[u], value.spelling_bytes, value.stack_peak,
                state.attempts);
            if (u == 0)
            {
                for (size_t fail = 1; fail <= allocations; ++fail)
                {
                    state = (test_allocator_state){.fail_on_attempt = fail};
                    litryn_quantity_evaluation output;
                    memset(&output, 0xA5, sizeof(output));
                    unsigned char sentinel[sizeof(output)];
                    memcpy(sentinel, &output, sizeof(output));
                    CHECK(litryn_quantity_evaluate(test_allocator_make(&state), f.source, source_id,
                                                   f.authored, f.value, NULL,
                                                   &output) == LITRYN_ERROR_OUT_OF_MEMORY);
                    CHECK(memcmp(&output, sentinel, sizeof(output)) == 0 && state.live_count == 0 &&
                          !state.metadata_error);
                    state.fail_on_attempt = 0;
                    CHECK(litryn_quantity_evaluate(test_allocator_make(&state), f.source, source_id,
                                                   f.authored, f.value, NULL,
                                                   &output) == LITRYN_OK);
                    CHECK(output.value.as.scalar.numerator == terms[t] && state.live_count == 0 &&
                          !state.metadata_error);
                }
            }
            destroy(&f);
        }
    }
    /* Supported unary chains evaluate iteratively; the parser's existing nesting
     * recovery remains a semantic refusal rather than an evaluator depth bypass. */
    const size_t unary_depths[] = {32, 5000};
    for (size_t d = 0; d < 2; ++d)
    {
        for (size_t i = 0; i < unary_depths[d]; ++i)
        {
            expression[i * 2] = '-';
            expression[i * 2 + 1] = ' ';
        }
        memcpy(expression + unary_depths[d] * 2, "1pt", 4);
        fixture deep;
        litryn_quantity_evaluation unary;
        CHECK(create(&deep, expression, 0, false, false));
        CHECK(evaluate(&deep, &unary));
        if (d == 0)
        {
            CHECK(unary.outcome == LITRYN_QUANTITY_EVALUATED && unary.nodes_visited == 33 &&
                  unary.stack_peak == 33 && !unary.value.as.length.absolute.negative &&
                  unary.value.as.length.absolute.numerator == 1 &&
                  unary.value.as.length.absolute.denominator == 72);
        }
        else
        {
            CHECK(litryn_syntax_tree_diagnostic_count(deep.syntax) != 0 &&
                  unary.outcome == LITRYN_QUANTITY_INVALID_VALUE);
        }
        destroy(&deep);
    }
    fixture f;
    CHECK(create(&f, "2.54cm", 0, false, true));
    litryn_quantity_evaluation output;
    CHECK(evaluate(&f, &output));
    CHECK(litryn_quantity_evaluate(litryn_allocator_system(), NULL, source_id, f.authored, f.value,
                                   NULL, &output) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_quantity_evaluate(litryn_allocator_system(), f.source, source_id, f.authored,
                                   f.value, NULL, NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
    const litryn_quantity_evaluation previous = output;
    unsigned char sentinel[sizeof(output)];
    memcpy(sentinel, &output, sizeof(output));
    CHECK(litryn_quantity_evaluate(litryn_allocator_system(), f.source, (litryn_source_id){92},
                                   f.authored, f.value, NULL,
                                   &output) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(memcmp(&output, sentinel, sizeof(output)) == 0);
    CHECK(litryn_quantity_evaluate(litryn_allocator_system(), f.source, source_id, f.authored,
                                   litryn_authored_handle_null(), NULL,
                                   &output) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(memcmp(&output, sentinel, sizeof(output)) == 0);
    litryn_source *wrong_source = NULL;
    CHECK(litryn_source_create(litryn_allocator_system(), "short", 5, &wrong_source) == LITRYN_OK);
    CHECK(litryn_quantity_evaluate(litryn_allocator_system(), wrong_source, source_id, f.authored,
                                   f.value, NULL, &output) != LITRYN_OK);
    CHECK(memcmp(&output, sentinel, sizeof(output)) == 0);
    litryn_source_destroy(wrong_source);
    const litryn_source_edit edit = {
        .start = previous.origin.start, .delete_length = 1, .insert = "3", .insert_length = 1};
    CHECK(litryn_source_apply(f.source, litryn_source_revision(f.source), &edit, 1) == LITRYN_OK);
    CHECK(litryn_quantity_evaluate(litryn_allocator_system(), f.source, source_id, f.authored,
                                   f.value, NULL, &output) == LITRYN_ERROR_REVISION_MISMATCH);
    CHECK(memcmp(&output, sentinel, sizeof(output)) == 0 &&
          previous.value.as.length.absolute.numerator == 1);
    litryn_authored_origin origin;
    CHECK(litryn_authored_result_origin(f.authored, f.value, 0, &origin) == LITRYN_OK);
    CHECK(origin.start == previous.origin.start && origin.length == previous.origin.length);
    destroy(&f);
    return true;
}

static bool em_materialization(void)
{
    const litryn_quantity_length basis = {.absolute = {.numerator = 1, .denominator = 6},
                                          .em = {.denominator = 1}};

    const struct
    {
        const char *expression;
        litryn_u64 numerator, denominator;
        bool negative;
    } cases[] = {
        {"1em", 1, 6, false},        {"1.5em", 1, 4, false},      {"6pt + 0.5em", 1, 6, false},
        {"12pt - 1em", 0, 1, false}, {"-12pt - 1em", 1, 3, true}, {"1in", 1, 1, false},
        {"0em", 0, 1, false},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        fixture f;
        litryn_quantity_evaluation input;
        CHECK(create(&f, cases[i].expression, 0, false, false) && evaluate(&f, &input));
        litryn_quantity_length value;
        litryn_quantity_outcome outcome;
        CHECK(litryn_quantity_resolve_em(input.value.as.length, basis, &outcome, &value) ==
                  LITRYN_OK &&
              outcome == LITRYN_QUANTITY_EVALUATED);
        CHECK(value.absolute.numerator == cases[i].numerator &&
              value.absolute.denominator == cases[i].denominator &&
              value.absolute.negative == cases[i].negative && value.em.numerator == 0 &&
              value.em.denominator == 1 && !value.em.negative);
        destroy(&f);
    }
    litryn_quantity_length input = {.absolute = {.denominator = 1},
                                    .em = {.numerator = UINT64_MAX, .denominator = 1}};
    litryn_quantity_length overflow_basis = {.absolute = {.numerator = 2, .denominator = 1},
                                             .em = {.denominator = 1}};
    litryn_quantity_length output = basis;
    unsigned char sentinel[sizeof(output)];
    memcpy(sentinel, &output, sizeof(output));
    litryn_quantity_outcome outcome;
    CHECK(litryn_quantity_resolve_em(input, overflow_basis, &outcome, &output) == LITRYN_OK &&
          outcome == LITRYN_QUANTITY_OVERFLOW && memcmp(sentinel, &output, sizeof(output)) == 0);
    overflow_basis.em.numerator = 1;
    CHECK(litryn_quantity_resolve_em(input, overflow_basis, &outcome, &output) == LITRYN_OK &&
          outcome == LITRYN_QUANTITY_CONTEXT_REQUIRED &&
          memcmp(sentinel, &output, sizeof(output)) == 0);
    input.em.denominator = 0;
    CHECK(litryn_quantity_resolve_em(input, basis, &outcome, &output) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          outcome == LITRYN_QUANTITY_CONTEXT_REQUIRED &&
          memcmp(sentinel, &output, sizeof(output)) == 0);
    CHECK(litryn_quantity_resolve_em(basis, basis, NULL, &output) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_quantity_resolve_em(basis, basis, &outcome, NULL) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    return true;
}

static bool value_operations(void)
{
    const litryn_quantity values[] = {
        {.kind = LITRYN_QUANTITY_SCALAR, .as.scalar = {2, 1, false}},
        {.kind = LITRYN_QUANTITY_LENGTH, .as.length = {{4, 1, false}, {2, 1, false}}},
        {.kind = LITRYN_QUANTITY_RATIO, .as.ratio = {3, 1, false}}};
    /* -1 is an inadmissible pair; all other entries are independent kind expectations. Only
     * like kinds add; a percentage times a length is a length. */
    const int kinds[4][3][3] = {{{0, -1, -1}, {-1, 1, -1}, {-1, -1, 2}},
                                {{0, -1, -1}, {-1, 1, -1}, {-1, -1, 2}},
                                {{0, 1, 2}, {1, -1, 1}, {2, 1, -1}},
                                {{0, -1, -1}, {1, 0, -1}, {2, -1, -1}}};
    const litryn_authored_operator ops[] = {
        LITRYN_AUTHORED_OPERATOR_ADD, LITRYN_AUTHORED_OPERATOR_SUBTRACT,
        LITRYN_AUTHORED_OPERATOR_MULTIPLY, LITRYN_AUTHORED_OPERATOR_DIVIDE};
    const char *spellings[] = {"2", "(4in + 2em)", "300%"};
    const char *symbols[] = {" + ", " - ", "*", "/"};
    for (size_t op = 0; op < 4; ++op)
        for (size_t a = 0; a < 3; ++a)
            for (size_t b = 0; b < 3; ++b)
            {
                litryn_quantity out = values[2];
                unsigned char before[sizeof(out)];
                memcpy(before, &out, sizeof(out));
                litryn_quantity_outcome outcome = LITRYN_QUANTITY_INVALID_VALUE;
                CHECK(litryn_quantity_binary(values[a], values[b], ops[op], &outcome, &out) ==
                      LITRYN_OK);
                if (kinds[op][a][b] < 0)
                {
                    CHECK(outcome == LITRYN_QUANTITY_TYPE_ERROR &&
                          memcmp(before, &out, sizeof(out)) == 0);
                }
                else
                {
                    CHECK(outcome == LITRYN_QUANTITY_EVALUATED &&
                          (int)out.kind == kinds[op][a][b] && litryn_quantity_is_valid(out));
                    char expression[128];
                    int n = snprintf(expression, sizeof(expression), "%s%s%s", spellings[a],
                                     symbols[op], spellings[b]);
                    CHECK(n > 0 && (size_t)n < sizeof(expression));
                    fixture f;
                    litryn_quantity_evaluation evaluated;
                    CHECK(create(&f, expression, 0, false, false) && evaluate(&f, &evaluated));
                    bool equal = false;
                    CHECK(evaluated.outcome == LITRYN_QUANTITY_EVALUATED &&
                          litryn_quantity_equal(out, evaluated.value, &equal) == LITRYN_OK &&
                          equal);
                    destroy(&f);
                }
            }
    for (size_t i = 0; i < 3; ++i)
    {
        litryn_quantity out;
        litryn_quantity again;
        bool equal = false;
        CHECK(litryn_quantity_negate(values[i], &out) == LITRYN_OK);
        CHECK(litryn_quantity_negate(out, &again) == LITRYN_OK);
        CHECK(litryn_quantity_equal(values[i], again, &equal) == LITRYN_OK && equal);
        litryn_quantity_outcome outcome;
        CHECK(litryn_quantity_binary(values[i], values[i], LITRYN_AUTHORED_OPERATOR_SUBTRACT,
                                     &outcome, &out) == LITRYN_OK);
        CHECK(outcome == LITRYN_QUANTITY_EVALUATED && out.kind == values[i].kind &&
              litryn_quantity_is_valid(out));
        CHECK(litryn_quantity_negate(out, &again) == LITRYN_OK &&
              litryn_quantity_equal(out, again, &equal) == LITRYN_OK && equal);
    }
    const litryn_quantity invalid[] = {
        {.kind = (litryn_quantity_kind)99},
        {.kind = LITRYN_QUANTITY_SCALAR, .as.scalar = {1, 0, false}},
        {.kind = LITRYN_QUANTITY_SCALAR, .as.scalar = {2, 2, false}},
        {.kind = LITRYN_QUANTITY_SCALAR, .as.scalar = {0, 1, true}},
        {.kind = LITRYN_QUANTITY_LENGTH, .as.length = {{1, 1, false}, {0, 0, false}}},
        {.kind = LITRYN_QUANTITY_RATIO, .as.ratio = {0, 2, false}}};
    litryn_quantity out = values[0];
    unsigned char before[sizeof(out)];
    memcpy(before, &out, sizeof(out));
    litryn_quantity_outcome outcome = LITRYN_QUANTITY_CONTEXT_REQUIRED;
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i)
    {
        CHECK(!litryn_quantity_is_valid(invalid[i]));
        CHECK(litryn_quantity_negate(invalid[i], &out) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(litryn_quantity_from_unit(invalid[i], LITRYN_QUANTITY_MM, &outcome, &out) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
        for (size_t op = 0; op < 4; ++op)
        {
            CHECK(litryn_quantity_binary(invalid[i], values[0], ops[op], &outcome, &out) ==
                  LITRYN_ERROR_INVALID_ARGUMENT);
            CHECK(litryn_quantity_binary(values[0], invalid[i], ops[op], &outcome, &out) ==
                  LITRYN_ERROR_INVALID_ARGUMENT);
        }
        CHECK(outcome == LITRYN_QUANTITY_CONTEXT_REQUIRED &&
              memcmp(before, &out, sizeof(out)) == 0);
    }
    CHECK(litryn_quantity_scalar(1, 0, false, &outcome, &out) == LITRYN_OK &&
          outcome == LITRYN_QUANTITY_DIVIDE_BY_ZERO && memcmp(before, &out, sizeof(out)) == 0);
    CHECK(litryn_quantity_from_unit(values[1], LITRYN_QUANTITY_MM, &outcome, &out) == LITRYN_OK &&
          outcome == LITRYN_QUANTITY_TYPE_ERROR && memcmp(before, &out, sizeof(out)) == 0);
    CHECK(litryn_quantity_scalar(1, 1, false, NULL, &out) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_quantity_scalar(1, 1, false, &outcome, NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_quantity_negate(values[0], NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_quantity_from_unit(values[0], (litryn_quantity_unit)99, &outcome, &out) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_quantity_from_unit(values[0], LITRYN_QUANTITY_MM, NULL, &out) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_quantity_from_unit(values[0], LITRYN_QUANTITY_MM, &outcome, NULL) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_quantity_binary(values[0], values[0], LITRYN_AUTHORED_OPERATOR_NONE, &outcome,
                                 &out) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_quantity_binary(values[0], values[0], ops[0], NULL, &out) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_quantity_binary(values[0], values[0], ops[0], &outcome, NULL) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(outcome == LITRYN_QUANTITY_TYPE_ERROR && memcmp(before, &out, sizeof(out)) == 0);
    const litryn_quantity huge = {.kind = LITRYN_QUANTITY_SCALAR,
                                  .as.scalar = {UINT64_MAX, 1, false}};
    const litryn_quantity zero = {.kind = LITRYN_QUANTITY_SCALAR, .as.scalar = {0, 1, false}};
    CHECK(litryn_quantity_binary(huge, values[0], ops[2], &outcome, &out) == LITRYN_OK &&
          outcome == LITRYN_QUANTITY_OVERFLOW && memcmp(before, &out, sizeof(out)) == 0);
    CHECK(litryn_quantity_binary(values[2], zero, ops[3], &outcome, &out) == LITRYN_OK &&
          outcome == LITRYN_QUANTITY_DIVIDE_BY_ZERO && memcmp(before, &out, sizeof(out)) == 0);
    CHECK(litryn_quantity_from_unit(huge, LITRYN_QUANTITY_CM, &outcome, &out) == LITRYN_OK &&
          outcome == LITRYN_QUANTITY_OVERFLOW && memcmp(before, &out, sizeof(out)) == 0);
    CHECK(litryn_quantity_scalar(UINT64_MAX, UINT64_MAX, true, &outcome, &out) == LITRYN_OK &&
          outcome == LITRYN_QUANTITY_EVALUATED);
    CHECK(out.as.scalar.numerator == 1 && out.as.scalar.denominator == 1 && out.as.scalar.negative);
    CHECK(litryn_quantity_scalar(0, UINT64_MAX, true, &outcome, &out) == LITRYN_OK &&
          outcome == LITRYN_QUANTITY_EVALUATED);
    CHECK(out.as.scalar.numerator == 0 && out.as.scalar.denominator == 1 &&
          !out.as.scalar.negative);
    puts("PASS: native checked value operations, 36 operand pairs, sentinels and authored oracle");
    return true;
}

int main(void)
{
    return value_operations() && em_materialization() && examples() && contextual_values() &&
                   refusals() && equality_and_provenance() && depth_work_and_failures()
               ? 0
               : 1;
}
