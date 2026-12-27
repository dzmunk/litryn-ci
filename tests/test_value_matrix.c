/* Drives every matrix row through the real graph builder and document resolver, proves each
 * row's default against lowering, then compares the generated contract with docs/VALUE_MATRIX.md
 * and the options tables of docs/LANGUAGE.md. Run with --write to regenerate both after an
 * intended change. */
#include "command_fixture.h"
#include "command_names.h"
#include "content_realize.h"
#include "document_config.h"
#include "document_policy.h"
#include "library.h"
#include "png_fixture.h"
#include "preview_policy.h"
#include "scope_names.h"
#include "semantic_index.h"
#include "text_bytes.h"
#include "text_itemize.h"
#include "typography.h"
#include "value_matrix.h"
#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static const litryn_value_sample defaults[LITRYN_VALUE_KIND_COUNT] = {
    [LITRYN_VALUE_STRING] = {LITRYN_VALUE_STRING, "\"en\""},
    [LITRYN_VALUE_BOOLEAN] = {LITRYN_VALUE_BOOLEAN, "true"},
    [LITRYN_VALUE_SYMBOL] = {LITRYN_VALUE_SYMBOL, "on"},
    [LITRYN_VALUE_NONE] = {LITRYN_VALUE_NONE, "none"},
    [LITRYN_VALUE_INTEGER] = {LITRYN_VALUE_INTEGER, "1"},
    [LITRYN_VALUE_FRACTION] = {LITRYN_VALUE_FRACTION, "0.5"},
    [LITRYN_VALUE_LENGTH] = {LITRYN_VALUE_LENGTH, "1pt"},
    [LITRYN_VALUE_EM] = {LITRYN_VALUE_EM, "0.001em"},
    [LITRYN_VALUE_RATIO] = {LITRYN_VALUE_RATIO, "1%"},
    [LITRYN_VALUE_ANGLE] = {LITRYN_VALUE_ANGLE, "1deg"},
    [LITRYN_VALUE_RECORD] = {LITRYN_VALUE_RECORD, "()"},
    [LITRYN_VALUE_CONTENT] = {LITRYN_VALUE_CONTENT, "{x}"},
    [LITRYN_VALUE_GEOMETRY] = {LITRYN_VALUE_GEOMETRY, "\\rectangle(width:1in,height:1in)"},
};

/* A kind's name in LANGUAGE's words, for messages. */
static const char *kind_name(litryn_value_kind kind)
{
    static const char *const names[LITRYN_VALUE_KIND_COUNT] = {
        [LITRYN_VALUE_STRING] = "String",
        [LITRYN_VALUE_BOOLEAN] = "Boolean",
        [LITRYN_VALUE_SYMBOL] = "Symbol",
        [LITRYN_VALUE_NONE] = "none",
        [LITRYN_VALUE_INTEGER] = "whole Scalar",
        [LITRYN_VALUE_FRACTION] = "fractional Scalar",
        [LITRYN_VALUE_LENGTH] = "absolute Length",
        [LITRYN_VALUE_EM] = "em Length",
        [LITRYN_VALUE_RATIO] = "Ratio",
        [LITRYN_VALUE_ANGLE] = "Angle",
        [LITRYN_VALUE_RECORD] = "Record",
        [LITRYN_VALUE_CONTENT] = "Content",
        [LITRYN_VALUE_GEOMETRY] = "geometry call"};
    return kind >= 0 && kind < LITRYN_VALUE_KIND_COUNT ? names[kind] : "";
}

/* A project holding the files a probe locates: a PNG's header, a font's one byte. */
static bool supply_project(litryn_library_bank *bank)
{
    unsigned char png[PNG_FIXTURE_BYTES];
    const size_t png_length = png_fixture(8, 6, 0, 0, 2, png);
    CHECK(litryn_library_bank_supply_asset(bank, "f.png", png, png_length) == LITRYN_OK);
    CHECK(litryn_library_bank_supply_asset(bank, "f.ttf", "x", 1) == LITRYN_OK);
    /* A collection's header naming three faces, for its `index:`. */
    static const unsigned char collection[24] = {'t', 't', 'c', 'f', 0, 1, 0, 0, 0, 0, 0, 3};
    CHECK(litryn_library_bank_supply_asset(bank, "f.ttc", collection, sizeof(collection)) ==
          LITRYN_OK);
    /* A PDF of two pages, the first with a trim box. */
    static const char *const objects[4] = {
        "<< /Type /Catalog /Pages 2 0 R >>", "<< /Type /Pages /Kids [3 0 R 4 0 R] /Count 2 >>",
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /TrimBox [10 10 90 90] >>",
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 50] >>"};
    char file[1024];
    size_t offsets[5] = {0};
    int n = snprintf(file, sizeof(file), "%%PDF-1.4\n");
    for (size_t k = 0; k < 4; ++k)
    {
        offsets[k + 1] = (size_t)n;
        n += snprintf(file + n, sizeof(file) - (size_t)n, "%zu 0 obj\n%s\nendobj\n", k + 1,
                      objects[k]);
    }
    const int xref = n;
    n += snprintf(file + n, sizeof(file) - (size_t)n, "xref\n0 5\n0000000000 65535 f \n");
    for (size_t k = 1; k <= 4; ++k)
    {
        n += snprintf(file + n, sizeof(file) - (size_t)n, "%010zu 00000 n \n", offsets[k]);
    }
    n += snprintf(file + n, sizeof(file) - (size_t)n,
                  "trailer\n<< /Size 5 /Root 1 0 R >>\nstartxref\n%d\n%%%%EOF\n", xref);
    CHECK(n > 0 && (size_t)n < sizeof(file));
    CHECK(litryn_library_bank_supply_asset(bank, "f.pdf", file, (size_t)n) == LITRYN_OK);
    return true;
}

/* Admission through the row's real route. Both stages build the graph first, as every
 * host does; evaluation then resolves and realizes the probe's one story. */
static bool admitted(const litryn_value_row *row, const char *value, bool *out)
{
    char source[1024];
    const char *hole = strchr(row->probe, '@');
    CHECK(hole != NULL);
    const size_t prefix = (size_t)(hole - row->probe);
    CHECK(prefix + strlen(value) + strlen(hole + 1) < sizeof(source));
    memcpy(source, row->probe, prefix);
    strcpy(source + prefix, value);
    strcat(source, hole + 1);
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_library_bank *bank = NULL;
    CHECK(litryn_library_bank_create(litryn_allocator_system(), &bank) == LITRYN_OK);
    CHECK(supply_project(bank));
    litryn_publishing_report graph;
    const litryn_result built = litryn_publishing_build_libraries(
        litryn_allocator_system(), f.source, source_id, f.authored, NULL, bank, &graph);
    if (built != LITRYN_OK)
    {
        fprintf(stderr, "not read: %s\n", source);
    }
    CHECK(built == LITRYN_OK);
    /* A value syntax finds a problem in, or the graph leaves out as one (LANGUAGE "Problems and
     * their stand-ins"), is not admitted. */
    litryn_authored_node_info root;
    CHECK(litryn_authored_result_node(f.authored, litryn_authored_result_root(f.authored), &root) ==
          LITRYN_OK);
    litryn_publishing_view view = {0};
    bool accepted = !(root.flags &
                      (LITRYN_AUTHORED_NODE_HAS_ISSUES | LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES)) &&
                    graph.outcome == LITRYN_PUBLISHING_READY &&
                    litryn_publishing_get(graph.result, &view) == LITRYN_OK && !view.problem_count;
    /* Nor is a label's option its semantic index reports, which stands in at its default
     * (LANGUAGE §8). */
    const litryn_semantic_index *index =
        accepted ? litryn_publishing_semantics(graph.result) : NULL;
    for (size_t k = 0; index && k < litryn_semantic_issue_count(index); ++k)
    {
        accepted &= litryn_semantic_issue_at(index, k).kind != LITRYN_SEMANTIC_LABEL_OPTION;
    }
    if (accepted && row->stage == LITRYN_VALUE_EVALUATION)
    {
        litryn_document_request q = document_policy(f.source, f.authored, source_id);
        q.document.publishing = graph.result;
        q.document.story = 0;
        litryn_document_report r;
        CHECK(litryn_document_evaluate(litryn_allocator_system(), &q, &r) == LITRYN_OK);
        /* A value standing in as a problem's bytes, or left out with its option, is not
         * admitted. */
        accepted = r.outcome == LITRYN_DOCUMENT_EVALUATED &&
                   litryn_document_problem_count(r.result) == 0 &&
                   litryn_document_left_out(r.result) == 0;
        litryn_document_destroy(r.result);
        litryn_document_report_release(&r);
    }
    litryn_publishing_report_destroy(&graph);
    litryn_library_bank_destroy(bank);
    destroy(&f);
    *out = accepted;
    return true;
}

static bool row_admits(const litryn_value_row *row, litryn_value_kind kind,
                       const litryn_value_sample **sample)
{
    for (size_t i = 0; i < LITRYN_VALUE_MATRIX_SAMPLES && row->accepted[i].spelling != NULL; ++i)
    {
        if (row->accepted[i].kind == kind)
        {
            *sample = &row->accepted[i];
            return true;
        }
    }
    *sample = &defaults[kind];
    return false;
}

static bool executable(void)
{
    size_t checks = 0;
    bool consistent = true;
    for (size_t i = 0; i < litryn_value_matrix_count(); ++i)
    {
        const litryn_value_row *row = litryn_value_matrix_row(i);
        for (int kind = 0; kind < LITRYN_VALUE_KIND_COUNT; ++kind)
        {
            const litryn_value_sample *sample;
            const bool expected = row_admits(row, (litryn_value_kind)kind, &sample);
            bool actual = false;
            CHECK(admitted(row, sample->spelling, &actual));
            ++checks;
            if (actual != expected)
            {
                fprintf(stderr, "%s `%s`: %s `%s` is %s by the resolver, %s by the matrix\n",
                        row->context, row->property, kind_name((litryn_value_kind)kind),
                        sample->spelling, actual ? "admitted" : "refused",
                        expected ? "admitted" : "refused");
                consistent = false;
            }
        }
        /* No property needs a script, and a value position never runs one. */
        {
            bool actual = false;
            CHECK(admitted(row, "\\lua{error('must not run')}", &actual));
            ++checks;
            CHECK(!actual);
        }
        for (size_t j = 0; j < LITRYN_VALUE_MATRIX_SAMPLES && row->refused[j] != NULL; ++j)
        {
            bool actual = false;
            CHECK(admitted(row, row->refused[j], &actual));
            ++checks;
            if (actual)
            {
                fprintf(stderr, "%s `%s`: out-of-range `%s` is admitted by the resolver\n",
                        row->context, row->property, row->refused[j]);
                consistent = false;
            }
        }
    }
    CHECK(consistent);
    printf("PASS value matrix: %zu rows and %zu admission checks through the real resolvers\n",
           litryn_value_matrix_count(), checks);
    return true;
}

/* A shared value stands in for a number wherever the row reads names, and only there: the same
 * sample through a name is admitted exactly as written, or refused by a closed literal schema. */
static bool named_values(void)
{
    size_t read = 0;
    bool consistent = true;
    for (size_t i = 0; i < litryn_value_matrix_count(); ++i)
    {
        const litryn_value_row *row = litryn_value_matrix_row(i);
        for (size_t j = 0; j < LITRYN_VALUE_MATRIX_SAMPLES && row->accepted[j].spelling; ++j)
        {
            const litryn_value_kind kind = row->accepted[j].kind;
            if (kind < LITRYN_VALUE_INTEGER || kind > LITRYN_VALUE_ANGLE)
            {
                continue;
            }
            char declared[1200];
            CHECK((size_t)snprintf(declared, sizeof(declared), "\\let(shared-sample:%s)\n%s",
                                   row->accepted[j].spelling, row->probe) < sizeof(declared));
            litryn_value_row probe = *row;
            probe.probe = declared;
            bool actual = false;
            CHECK(admitted(&probe, "shared-sample", &actual));
            const bool expected = litryn_value_row_reads_names(row);
            read += actual;
            if (actual != expected)
            {
                fprintf(stderr, "%s `%s`: a name holding `%s` is %s, and the matrix says %s\n",
                        row->context, row->property, row->accepted[j].spelling,
                        actual ? "admitted" : "refused", expected ? "admitted" : "refused");
                consistent = false;
            }
        }
    }
    CHECK(consistent);
    printf("PASS %zu fields read a number through a shared value's name, as the matrix says\n",
           read);
    return true;
}

/* Words LANGUAGE gives any option, besides those the rows list: each row's resolver is tried
 * with every one, so a word it admits that its row does not list is found. */
static const char *const vocabulary[] = {"a3",
                                         "a4",
                                         "a5",
                                         "a6",
                                         "above",
                                         "all",
                                         "all-small",
                                         "alpha",
                                         "arabic",
                                         "arrow",
                                         "art",
                                         "ascender",
                                         "ascent",
                                         "bar",
                                         "baseline",
                                         "below",
                                         "bevel",
                                         "black",
                                         "bleed",
                                         "blocks",
                                         "both",
                                         "bottom",
                                         "bottom-left",
                                         "bottom-right",
                                         "bounds",
                                         "bulleted",
                                         "butt",
                                         "b5",
                                         "cap-height",
                                         "center",
                                         "center-justify",
                                         "circle",
                                         "color",
                                         "color-burn",
                                         "color-dodge",
                                         "column",
                                         "contain",
                                         "cover",
                                         "crop",
                                         "darken",
                                         "decimal",
                                         "default",
                                         "descender",
                                         "difference",
                                         "down",
                                         "em",
                                         "en",
                                         "end",
                                         "end-justify",
                                         "exclusion",
                                         "figure",
                                         "fill",
                                         "first",
                                         "frame",
                                         "free",
                                         "full-justify",
                                         "gravity",
                                         "grid",
                                         "hair",
                                         "hard-light",
                                         "hue",
                                         "inline",
                                         "inside",
                                         "jump",
                                         "jump-column",
                                         "justify",
                                         "largest",
                                         "last",
                                         "leading",
                                         "left",
                                         "legal",
                                         "letter",
                                         "lighten",
                                         "line",
                                         "lining",
                                         "ltr",
                                         "luminosity",
                                         "margins",
                                         "media",
                                         "metrics",
                                         "miter",
                                         "multiply",
                                         "normal",
                                         "number",
                                         "numbered",
                                         "oldstyle",
                                         "optical",
                                         "outline",
                                         "outside",
                                         "overlay",
                                         "page",
                                         "paper",
                                         "paragraph",
                                         "proportional",
                                         "rainbow",
                                         "registration",
                                         "ribbon",
                                         "right",
                                         "roman",
                                         "round",
                                         "row",
                                         "rtl",
                                         "saturation",
                                         "screen",
                                         "skew",
                                         "skip",
                                         "small",
                                         "soft-light",
                                         "square",
                                         "stair",
                                         "start",
                                         "stretch",
                                         "stroke",
                                         "symbols",
                                         "tabloid",
                                         "tabular",
                                         "text",
                                         "thin",
                                         "title",
                                         "toggle",
                                         "top",
                                         "top-left",
                                         "top-right",
                                         "triangle",
                                         "trim",
                                         "up",
                                         "upper-alpha",
                                         "upper-roman",
                                         "visual",
                                         "white",
                                         "x-height"};

/* Words some rows admit only in a context their probe lacks: sides need a binding, a grid columns.
 * A word is admitted where either probe admits it. */
static const struct
{
    const char *context, *property, *probe;
} word_contexts[] = {
    {"paragraph", "break-before",
     "\\document(binding:left)\n\\style(s,break-before:@)\n\\paginate(body){\\block(s){x}}"},
    {"break", "kind", "\\document(binding:left)\n\\paginate(body){x\n\n\\break(@)\n\ny}"},
    {"rectangle", "wrap-side",
     "\\document(binding:left)\n\\page(p,width:8in,height:9in){\n\\rectangle(x:0in,y:0in,"
     "width:1in,height:1in,fill:black,wrap:bounds,wrap-side:@)\n}"},
    {"object style", "wrap-side",
     "\\document(binding:left)\n\\style(s,wrap:bounds,wrap-side:@)\n\\page(p,width:8in,"
     "height:9in){\n\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:black,style:s)\n}"},
    {"group", "arrange",
     "\\page(p,width:8in,height:9in){\n\\group(arrange:@,columns:2){\\rectangle(x:0in,y:0in,"
     "width:1in,height:1in,fill:(r:0,g:0,b:0))}\n}"},
};

static bool word_admitted(const litryn_value_row *row, const char *word, bool *out)
{
    CHECK(admitted(row, word, out));
    for (size_t i = 0; !*out && i < sizeof(word_contexts) / sizeof(word_contexts[0]); ++i)
    {
        if (!strcmp(word_contexts[i].context, row->context) &&
            !strcmp(word_contexts[i].property, row->property))
        {
            litryn_value_row probe = *row;
            probe.probe = word_contexts[i].probe;
            CHECK(admitted(&probe, word, out));
        }
    }
    return true;
}

static bool listed(const char *const *words, size_t count, const char *word)
{
    for (size_t i = 0; i < count && words[i]; ++i)
    {
        if (!strcmp(words[i], word))
        {
            return true;
        }
    }
    return false;
}

/* Each row's words are complete and exact through its real resolver: every word it lists is
 * admitted, and every other word any row lists or LANGUAGE gives is refused, unless its words
 * are open. They decide where a `\let` named like a word is an error (LANGUAGE §12 "Names"). */
static bool words_complete(bool discover)
{
    size_t checks = 0;
    bool consistent = true;
    for (size_t i = 0; i < litryn_value_matrix_count(); ++i)
    {
        const litryn_value_row *row = litryn_value_matrix_row(i);
        bool symbols = false;
        for (size_t j = 0; j < LITRYN_VALUE_MATRIX_SAMPLES && row->accepted[j].spelling; ++j)
        {
            symbols = symbols || row->accepted[j].kind == LITRYN_VALUE_SYMBOL;
        }
        const bool open = row->words[0] && !strcmp(row->words[0], "*");
        if (!symbols)
        {
            if (row->words[0])
            {
                fprintf(stderr, "%s `%s` lists words but admits no Symbol\n", row->context,
                        row->property);
                consistent = false;
            }
            continue;
        }
        if (discover)
        {
            printf("%s `%s`:", row->context, row->property);
        }
        /* The row's own words, then every other row's, then the vocabulary. */
        for (size_t source = 0; source <= litryn_value_matrix_count(); ++source)
        {
            const char *const *words = source < litryn_value_matrix_count()
                                           ? litryn_value_matrix_row(source)->words
                                           : vocabulary;
            const size_t count = source < litryn_value_matrix_count()
                                     ? LITRYN_VALUE_MATRIX_WORDS
                                     : sizeof(vocabulary) / sizeof(vocabulary[0]);
            for (size_t k = 0; k < count && words[k]; ++k)
            {
                const char *word = words[k];
                bool seen = !strcmp(word, "*");
                for (size_t earlier = 0; !seen && earlier < source; ++earlier)
                {
                    seen = listed(litryn_value_matrix_row(earlier)->words,
                                  LITRYN_VALUE_MATRIX_WORDS, word);
                }
                seen = seen || listed(words, k, word);
                if (seen)
                {
                    continue;
                }
                bool actual = false;
                CHECK(word_admitted(row, word, &actual));
                ++checks;
                const bool expected = litryn_value_row_word(row, word);
                if (discover && actual)
                {
                    printf(" \"%s\",", word);
                }
                if (actual != expected && !(open && !actual))
                {
                    if (!discover)
                    {
                        fprintf(stderr,
                                "%s `%s`: the word `%s` is %s by the resolver, %s by "
                                "its words\n",
                                row->context, row->property, word, actual ? "admitted" : "refused",
                                expected ? "listed" : "unlisted");
                    }
                    consistent = false;
                }
            }
        }
        if (discover)
        {
            printf("\n");
        }
    }
    if (discover)
    {
        return true;
    }
    CHECK(consistent);
    printf("PASS every row's words are exactly those its resolver admits (%zu checks)\n", checks);
    return true;
}

/* A composition refusal names its field, kind and range, or the fields it does accept. */
static bool diagnostics_name_expectation(void)
{
    const struct
    {
        const char *source, *message;
    } cases[] = {
        {"\\style(basic,word-spacing:(max:10pt))\n\\document(style:basic)\nx",
         "composition `word-spacing.max` expects a Ratio from 50% to 200%"},
        {"\\style(basic,word-spacing:(min:40%))\n\\document(style:basic)\nx",
         "composition `word-spacing.min` expects a Ratio from 50% to 200%"},
        {"\\style(basic,align:justify,glyph-scaling:(max:1))\n\\document(style:basic)\nx",
         "composition `glyph-scaling.max` expects a Ratio from 98% to 102%"},
        {"\\style(basic,align:justify,letter-spacing:(max:1pt))\n\\document(style:basic)\nx",
         "composition `letter-spacing.max` expects a Ratio from -5% to 5%"},
        {"\\style(basic,align:justify,letter-spacing:(min:1%))\n\\document(style:basic)\nx",
         "composition `letter-spacing.min` must keep min <= desired <= max; here min is 1%, "
         "desired 0% and max 0%"},
        {"\\style(basic,align:justify,word-spacing:(desired:134%))\n\\document(style:basic)\nx",
         "composition `word-spacing.desired` must keep min <= desired <= max; here min is 80%, "
         "desired 134% and max 133%"},
        {"\\style(basic,align:justify,glyph-scaling:(desired:99%))\n\\document(style:basic)\nx",
         "composition `glyph-scaling.desired` expects the Ratio 100%: desired glyph scaling other "
         "than 100% is not implemented"},
        {"\\style(basic,word-spacing:(stretch-percent:50))\n\\document(style:basic)\nx",
         "composition `word-spacing` has no field `stretch-percent`; it accepts min, desired, max"},
        {"\\style(basic,align:justify,glyph-scaling:(max-ppm:1000))\n\\document(style:basic)"
         "\nx",
         "composition `glyph-scaling` has no field `max-ppm`; it accepts min, desired, max"},
        {"\\style(basic,scoring:(authored-hyphen-penalty:1))\n\\document(style:basic)\nx",
         "composition `scoring` has no field `authored-hyphen-penalty`; the engine fixes this "
         "term"},
        {"\\style(basic,scoring:(fitness-demerits:1))\n\\document(style:basic)\nx",
         "composition `scoring` has no field `fitness-demerits`; the engine fixes this term"},
        {"\\style(basic,scoring:(consecutive-hyphen-demerits:1))\n\\document(style:basic)\nx",
         "composition `scoring` has no field `consecutive-hyphen-demerits`; the engine fixes "
         "this "},
        {"\\style(basic,scoring:(final-hyphen-demerits:1))\n\\document(style:basic)\nx",
         "composition `scoring` has no field `final-hyphen-demerits`; the engine fixes this term"},
        {"\\style(basic,scoring:(expansion-cost:1))\n\\document(style:basic)\nx",
         "composition `scoring` has no field `expansion-cost`; the engine fixes this term"},
        {"\\style(basic,scoring:(tracking-cost:1))\n\\document(style:basic)\nx",
         "composition `scoring` has no field `tracking-cost`; the engine fixes this term"},
        {"\\style(basic,scoring:(colour:1))\n\\document(style:basic)\nx",
         "composition `scoring` has no field `colour`; it accepts line-penalty, "
         "auto-hyphen-penalty"},
        {"\\style(basic,word-spacing:(max:101%,max:102%))\n\\document(style:basic)\nx",
         "composition `word-spacing.max` is supplied more than once"},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        fixture f;
        CHECK(create(&f, cases[i].source, 0));
        litryn_document_request q = document_policy(f.source, f.authored, source_id);
        litryn_document_report r;
        CHECK(litryn_document_evaluate(litryn_allocator_system(), &q, &r) == LITRYN_OK);
        const char *diagnostic = r.diagnostic ? (const char *)r.diagnostic : "";
        if (strstr(diagnostic, cases[i].message) == NULL)
            fprintf(stderr, "case %zu outcome %d: [%s]\n", i, r.outcome, diagnostic);
        CHECK(r.result == NULL && strstr(diagnostic, cases[i].message) != NULL);
        litryn_document_report_release(&r);
        destroy(&f);
    }
    puts("PASS refusal diagnostics name the expected kind and unsupported context");
    return true;
}

static void put(litryn_vector *out, const char *text)
{
    if (litryn_vector_append(out, text, strlen(text)) != LITRYN_OK)
    {
        abort();
    }
}

static const char *const begin =
    "<!-- value-matrix:begin (generated by tests/test_value_matrix.c --write) -->\n";
static const char *const end = "<!-- value-matrix:end -->\n";

/* A row's default as a table shows it: a value as code, a phrase as prose. */
static void put_default(litryn_vector *out, const litryn_value_row *row)
{
    const bool written = row->default_value.kind == LITRYN_VALUE_DEFAULT_WRITTEN;
    put(out, written ? "`" : "");
    put(out, row->default_value.text);
    put(out, written ? "`" : "");
}

static void put_basis(litryn_vector *out, const litryn_value_row *row)
{
    put(out, row->basis[0] ? row->basis : "—");
}

static void render(litryn_vector *out)
{
    put(out, begin);
    put(out, "Default is what an option is when it is omitted, as lowering reads it. Written as "
             "code, it is a value: writing it lowers exactly as leaving the option out does, "
             "which the test proves for every such row. Otherwise it is a phrase: what the "
             "option inherits at the root of its chain, the face's own, what the element holds "
             "or stands on, or `required` where leaving it out is refused. Basis is what a "
             "relative value (an em, a Ratio, a project path) is measured against; — where "
             "the row admits none.\n\n");
    put(out, "| Context | Property | Admits | Expected | Inherits | Default | Basis | Refused at | "
             "Names |\n");
    put(out, "| --- | --- | --- | --- | --- | --- | --- | --- | --- |\n");
    for (size_t i = 0; i < litryn_value_matrix_count(); ++i)
    {
        const litryn_value_row *row = litryn_value_matrix_row(i);
        put(out, "| ");
        put(out, row->context);
        put(out, " | `");
        put(out, row->property);
        put(out, "` | ");
        for (size_t j = 0; j < LITRYN_VALUE_MATRIX_SAMPLES && row->accepted[j].spelling; ++j)
        {
            put(out, j ? ", " : "");
            put(out, kind_name(row->accepted[j].kind));
        }
        put(out, " | ");
        put(out, row->expected);
        put(out, " | ");
        put(out, row->inherits);
        put(out, " | ");
        put_default(out, row);
        put(out, " | ");
        put_basis(out, row);
        put(out, " | ");
        put(out, row->stage == LITRYN_VALUE_GRAPH ? "graph" : "evaluation");
        put(out, " | ");
        put(out, !litryn_value_row_reads_names(row) ? "no" : "yes");
        put(out, " |\n");
    }
    put(out, end);
}

/* The whole file at `path`, NUL-terminated. */
static bool read_text(const char *path, litryn_vector *text)
{
    FILE *file = fopen(path, "rb");
    CHECK(file != NULL);
    CHECK(litryn_vector_init(text, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    char chunk[4096];
    for (size_t n; (n = fread(chunk, 1, sizeof(chunk), file)) != 0;)
    {
        CHECK(litryn_vector_append(text, chunk, n) == LITRYN_OK);
    }
    fclose(file);
    CHECK(litryn_vector_append(text, "", 1) == LITRYN_OK);
    return true;
}

static bool documented(const char *path, bool write)
{
    litryn_vector text, expected;
    CHECK(read_text(path, &text));
    CHECK(litryn_vector_init(&expected, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    render(&expected);
    const char *from = strstr(text.data, begin);
    const char *to = from ? strstr(from, end) : NULL;
    CHECK(from != NULL && to != NULL);
    to += strlen(end);
    if (write)
    {
        FILE *file = fopen(path, "wb");
        CHECK(file != NULL);
        CHECK(fwrite(text.data, 1, (size_t)(from - (const char *)text.data), file) ==
              (size_t)(from - (const char *)text.data));
        CHECK(fwrite(expected.data, 1, expected.length, file) == expected.length);
        CHECK(fputs(to, file) >= 0);
        CHECK(fclose(file) == 0);
        puts("WROTE value matrix section");
    }
    else
    {
        const bool same = (size_t)(to - from) == expected.length &&
                          memcmp(from, expected.data, expected.length) == 0;
        if (!same)
            fprintf(stderr, "%s differs from the matrix; rerun with --write\n", path);
        CHECK(same);
        puts("PASS generated value matrix section matches its document");
    }
    litryn_vector_destroy(&text);
    litryn_vector_destroy(&expected);
    return true;
}

/* LANGUAGE's options regions: `<!-- options: CONTEXT[, CONTEXT…] -->`, then the generated table
 * of those contexts' rows, then `<!-- options:end -->`. */
static const char *const options_begin = "<!-- options: ";
static const char *const options_close = " -->\n";
static const char *const options_end = "<!-- options:end -->\n";

typedef struct options_region
{
    const char *list; /* Its contexts, separated by ", ". */
    size_t length;
    const char *body; /* The generated table, up to `end`. */
    const char *end;
} options_region;

/* The next region at or after `*at`, advancing `*at` past it; false at the text's end. A region
 * left open fails the test. */
static bool next_region(const char **at, options_region *region, bool *open)
{
    const char *from = strstr(*at, options_begin);
    if (from == NULL)
    {
        return false;
    }
    region->list = from + strlen(options_begin);
    const char *line = strchr(region->list, '\n');
    const char *close = strstr(region->list, options_close);
    if (line == NULL || close == NULL || close + strlen(options_close) - 1 != line ||
        (region->end = strstr(line + 1, options_end)) == NULL)
    {
        *open = true;
        return false;
    }
    region->length = (size_t)(close - region->list);
    region->body = line + 1;
    *at = region->end + strlen(options_end);
    return true;
}

/* Whether a region's list names `context`. */
static bool names_context(const options_region *region, const char *context)
{
    const size_t n = strlen(context);
    for (size_t at = 0; at < region->length;)
    {
        const char *comma = memchr(region->list + at, ',', region->length - at);
        const size_t item = comma ? (size_t)(comma - region->list) - at : region->length - at;
        if (item == n && memcmp(region->list + at, context, n) == 0)
        {
            return true;
        }
        at += item + 2;
    }
    return false;
}

/* A context's first row, or the matrix's count when it has none. */
static size_t context_row(const char *context, size_t length)
{
    size_t i = 0;
    while (i < litryn_value_matrix_count() &&
           (strlen(litryn_value_matrix_row(i)->context) != length ||
            memcmp(litryn_value_matrix_row(i)->context, context, length) != 0))
    {
        ++i;
    }
    return i;
}

/* One row per matrix row of the region's contexts, in the matrix's order; a region of several
 * contexts names each row's. */
static void render_options(litryn_vector *out, const options_region *region)
{
    const bool several = memchr(region->list, ',', region->length) != NULL;
    put(out, several ? "| Context | Option | Takes | Default | Basis | Inherits |\n"
                       "| --- | --- | --- | --- | --- | --- |\n"
                     : "| Option | Takes | Default | Basis | Inherits |\n"
                       "| --- | --- | --- | --- | --- |\n");
    for (size_t i = 0; i < litryn_value_matrix_count(); ++i)
    {
        const litryn_value_row *row = litryn_value_matrix_row(i);
        if (!names_context(region, row->context))
        {
            continue;
        }
        put(out, "| ");
        if (several)
        {
            put(out, row->context);
            put(out, " | ");
        }
        put(out, "`");
        put(out, row->property);
        put(out, "` | ");
        put(out, row->expected);
        put(out, " | ");
        put_default(out, row);
        put(out, " | ");
        put_basis(out, row);
        put(out, " | ");
        put(out, row->inherits);
        put(out, " |\n");
    }
}

/* Each options region of LANGUAGE holds its contexts' generated table, every context it names is
 * the matrix's, and every context of the matrix has exactly one region. */
static bool options_documented(const char *path, bool write)
{
    litryn_vector text, out;
    CHECK(read_text(path, &text));
    CHECK(litryn_vector_init(&out, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    bool consistent = true, open = false;
    size_t regions = 0;
    const char *at = text.data;
    options_region region;
    for (const char *copied = at; next_region(&at, &region, &open); copied = at, ++regions)
    {
        for (size_t item = 0; item < region.length;)
        {
            const char *comma = memchr(region.list + item, ',', region.length - item);
            const size_t n = comma ? (size_t)(comma - region.list) - item : region.length - item;
            if (context_row(region.list + item, n) == litryn_value_matrix_count())
            {
                fprintf(stderr,
                        "%s: region `options: %.*s` names `%.*s`, no context of the matrix\n", path,
                        (int)region.length, region.list, (int)n, region.list + item);
                consistent = false;
            }
            item += n + 2;
        }
        CHECK(litryn_vector_append(&out, copied, (size_t)(region.body - copied)) == LITRYN_OK);
        const size_t start = out.length;
        render_options(&out, &region);
        const size_t length = (size_t)(region.end - region.body);
        if (!write && (out.length - start != length ||
                       memcmp((const char *)out.data + start, region.body, length) != 0))
        {
            fprintf(stderr,
                    "%s: region `options: %.*s` differs from the matrix; rerun with --write\n",
                    path, (int)region.length, region.list);
            consistent = false;
        }
        CHECK(litryn_vector_append(&out, region.end, (size_t)(at - region.end)) == LITRYN_OK);
    }
    if (open)
    {
        fprintf(stderr, "%s: an options region after %zu complete ones is not closed\n", path,
                regions);
        consistent = false;
    }
    for (size_t i = 0; i < litryn_value_matrix_count(); ++i)
    {
        const char *context = litryn_value_matrix_row(i)->context;
        if (context_row(context, strlen(context)) != i)
        {
            continue;
        }
        size_t homes = 0;
        bool ignored = false;
        for (const char *scan = text.data; next_region(&scan, &region, &ignored);)
        {
            homes += names_context(&region, context);
        }
        if (homes != 1)
        {
            fprintf(stderr, "%s: the matrix's context `%s` is in %zu options regions, not one\n",
                    path, context, homes);
            consistent = false;
        }
    }
    CHECK(consistent);
    if (write)
    {
        FILE *file = fopen(path, "wb");
        CHECK(file != NULL);
        CHECK(fwrite(out.data, 1, out.length, file) == out.length);
        CHECK(fputs(at, file) >= 0);
        CHECK(fclose(file) == 0);
        printf("WROTE %zu options regions\n", regions);
    }
    else
    {
        printf("PASS %zu options regions match the matrix, each of its contexts in one\n", regions);
    }
    litryn_vector_destroy(&text);
    litryn_vector_destroy(&out);
    return true;
}

/* Admission of `word` at the row, through its probe and any word context, with `prefix`
 * declared before it. */
static bool word_admitted_after(const litryn_value_row *row, const char *prefix, const char *word,
                                bool *out)
{
    char probe[2048];
    litryn_value_row declared = *row;
    CHECK(snprintf(probe, sizeof(probe), "%s%s", prefix, row->probe) < (int)sizeof(probe));
    declared.probe = probe;
    CHECK(admitted(&declared, word, out));
    for (size_t i = 0; !*out && i < sizeof(word_contexts) / sizeof(word_contexts[0]); ++i)
    {
        if (!strcmp(word_contexts[i].context, row->context) &&
            !strcmp(word_contexts[i].property, row->property))
        {
            CHECK(snprintf(probe, sizeof(probe), "%s%s", prefix, word_contexts[i].probe) <
                  (int)sizeof(probe));
            CHECK(admitted(&declared, word, out));
        }
    }
    return true;
}

/* LANGUAGE §12 "Names": a bare name is the word of the option it stands in when that option takes
 * it, else a declared name. At every row, each of its words stays its word whatever else is
 * declared so: a style, and a `\let` of each kind the row reads no name of. A `\let` of a kind the
 * row does read is an error at its declaration (litryn_value_word_of_kind). No option reading a
 * style's name takes a word, so a style may be named anything. */
static bool words_beside_names(void)
{
    static const struct
    {
        litryn_value_kind kind;
        const char *value;
    } kinds[] = {{LITRYN_VALUE_LENGTH, "2mm"},
                 {LITRYN_VALUE_INTEGER, "2"},
                 {LITRYN_VALUE_STRING, "\"s\""},
                 {LITRYN_VALUE_RECORD, "(r:1,g:2,b:3)"},
                 {LITRYN_VALUE_GEOMETRY, "\\ellipse(width:1in,height:1in)"}};

    size_t checks = 0;
    bool consistent = true;
    for (size_t i = 0; i < litryn_value_matrix_count(); ++i)
    {
        const litryn_value_row *row = litryn_value_matrix_row(i);
        if (!strncmp(row->expected, "a declared style's name", 23) && row->words[0])
        {
            fprintf(stderr, "%s `%s` reads a style's name and takes words\n", row->context,
                    row->property);
            consistent = false;
        }
        if (!row->words[0] || !strcmp(row->words[0], "*"))
        {
            continue;
        }
        for (size_t k = 0; k < LITRYN_VALUE_MATRIX_WORDS && row->words[k]; ++k)
        {
            const char *word = row->words[k];
            char prefix[256];
            bool actual = false;
            snprintf(prefix, sizeof(prefix), "\\style(%s,italic:true,for:\\footnote)\n", word);
            CHECK(word_admitted_after(row, prefix, word, &actual));
            ++checks;
            if (!actual)
            {
                fprintf(stderr, "%s `%s`: a style named `%s` hides the word\n", row->context,
                        row->property, word);
                consistent = false;
            }
            /* An outline is placed as a command, so no built-in command's name is one's. */
            static const char *const commands[] = {
#define NAME(name, subject) name,
                LITRYN_BUILT_IN_COMMANDS(NAME)
#undef NAME
            };
            bool command = false;
            for (size_t j = 0; j < sizeof(commands) / sizeof(commands[0]); ++j)
            {
                command = command || !strcmp(commands[j], word);
            }
            for (size_t j = 0; j < sizeof(kinds) / sizeof(kinds[0]) - command; ++j)
            {
                const bool clash = litryn_value_word_of_kind(kinds[j].kind, word);
                snprintf(prefix, sizeof(prefix), "\\let(%s:%s)\n", word, kinds[j].value);
                CHECK(word_admitted_after(row, prefix, word, &actual));
                ++checks;
                if (actual == clash)
                {
                    fprintf(stderr, "%s `%s`: `\\let(%s: %s)` %s\n", row->context, row->property,
                            word, kinds[j].value,
                            clash ? "is admitted although the row reads its kind"
                                  : "hides the word");
                    consistent = false;
                }
            }
        }
    }
    CHECK(consistent);
    printf("PASS every row reads its words beside names declared so (%zu checks)\n", checks);
    return true;
}

/* The default proof (the Default column): a row whose default is a value lowers alike with the
 * option omitted and with its default written. "Alike" is a digest of what lowering resolved as
 * its readers take it: no source position, handle or as-written record (a `specified` or `written`
 * mask, a has_ flag); where a reader takes its own default for an unset field, the field as it
 * reads it; a paint that paints nothing as none. It covers the graph's pages, paginates, stories,
 * frames, drawn shapes, outlines, images, fonts, nodes and their effects, placements and counters,
 * and the evaluated story's text, paragraphs, items, objects, contexts, tables and composition. */

static void digest_bytes(litryn_vector *out, const void *bytes, size_t length)
{
    if (litryn_vector_append(out, bytes, length) != LITRYN_OK)
    {
        abort();
    }
}

static void digest_u64(litryn_vector *out, uint64_t value)
{
    digest_bytes(out, &value, sizeof(value));
}

#define DIGEST(value) digest_u64(out, (uint64_t)(value))

static uint64_t gcd(uint64_t a, uint64_t b)
{
    while (b)
    {
        const uint64_t t = a % b;
        a = b;
        b = t;
    }
    return a;
}

/* A rational in lowest terms, zero however it is held. */
static void digest_rational(litryn_vector *out, litryn_quantity_rational r)
{
    if (!r.numerator)
    {
        DIGEST(0);
        DIGEST(1);
        DIGEST(0);
        return;
    }
    const uint64_t g = r.denominator ? gcd(r.numerator, r.denominator) : 1;
    DIGEST(r.numerator / g);
    DIGEST(r.denominator / g);
    DIGEST(r.negative);
}

static void digest_length(litryn_vector *out, litryn_quantity_length l)
{
    digest_rational(out, l.absolute);
    digest_rational(out, l.em);
}

static void digest_text(litryn_vector *out, const char *text, size_t length)
{
    DIGEST(length);
    if (length)
    {
        digest_bytes(out, text, length);
    }
}

static void digest_name(litryn_vector *out, const char *name)
{
    digest_text(out, name ? name : "", name ? strlen(name) : 0);
}

static void digest_ink(litryn_vector *out, const litryn_ink *ink)
{
    DIGEST(ink->spot);
    for (size_t i = 0; i < 4; ++i)
    {
        DIGEST(ink->value[i]);
    }
    DIGEST(ink->space);
    DIGEST(ink->flags);
}

static void digest_gradient(litryn_vector *out, const litryn_gradient *g)
{
    DIGEST(g->count);
    DIGEST(g->radial);
    digest_rational(out, g->angle);
}

static void digest_affine(litryn_vector *out, const litryn_affine *m)
{
    DIGEST(m->a);
    DIGEST(m->b);
    DIGEST(m->c);
    DIGEST(m->d);
    DIGEST(m->e);
    DIGEST(m->f);
}

/* A line as it paints: one painting nothing is no line, and its `written` mask is how it was
 * spelled, which no reader of its value takes. */
static void digest_line(litryn_vector *out, const litryn_line_value *l)
{
    DIGEST(l->painted || l->gradient.count);
    if (!l->painted && !l->gradient.count)
    {
        return;
    }
    DIGEST(l->rgb);
    digest_ink(out, &l->ink);
    digest_length(out, l->width);
    digest_length(out, l->offset);
    DIGEST(l->cap);
    DIGEST(l->join);
    DIGEST(l->align);
    DIGEST(l->start);
    DIGEST(l->end);
    DIGEST(l->skip);
    DIGEST(l->dash_count);
    digest_gradient(out, &l->gradient);
}

/* A stroke written by edge as it paints: an edge counts where it is written and paints. */
static void digest_edges(litryn_vector *out, const litryn_publishing_stroke_edges *e)
{
    for (size_t k = 0; k < 4; ++k)
    {
        const bool painted =
            (e->written & (1u << k)) && (e->edge[k].line.painted || e->edge[k].line.gradient.count);
        DIGEST(painted);
        if (painted)
        {
            digest_line(out, &e->edge[k].line);
        }
    }
}

/* A graphic's stroke line beyond its paint and width, which the graphic itself holds. */
static void digest_line_parts(litryn_vector *out, const litryn_line_value *l)
{
    digest_length(out, l->offset);
    DIGEST(l->cap);
    DIGEST(l->join);
    DIGEST(l->align);
    DIGEST(l->start);
    DIGEST(l->end);
    DIGEST(l->dash_count);
}

static void digest_corner(litryn_vector *out, const litryn_publishing_corner *c)
{
    for (size_t i = 0; i < 4; ++i)
    {
        digest_length(out, c->form ? c->radius[i] : (litryn_quantity_length){0});
    }
}

static void digest_wrap(litryn_vector *out, const litryn_publishing_wrap *w)
{
    DIGEST(w->kind);
    DIGEST(w->side);
    for (size_t i = 0; i < 6; ++i)
    {
        digest_length(out, w->gap.v[i]);
    }
}

/* Whether a paragraph's own options or its styles set `field`; where they do not, its readers
 * take their own default: one letter's drop cap, a gutter of 1em, a marker gap of 0.5em, two
 * lines of orphans and of widows and a hyphen limit of 3 (src/typesetting.c,
 * app/native_presentation.c, src/text_layout.c). */
#define SET(p, field) ((p)->specified & (1u << LITRYN_PUBLISHING_##field))

/* A paragraph's values as its readers take them, never how they were written (`specified`). */
static void digest_paragraph(litryn_vector *out, const litryn_publishing_paragraph *p)
{
    const litryn_quantity_length one_em = {.absolute = {0, 1, false}, .em = {1, 1, false}};
    const litryn_quantity_length half_em = {.absolute = {0, 1, false}, .em = {1, 2, false}};
    for (size_t i = 0; i < LITRYN_PUBLISHING_PARAGRAPH_LENGTHS; ++i)
    {
        digest_length(out, p->lengths[i]);
    }
    DIGEST(p->break_before);
    DIGEST(p->keep_with_next);
    DIGEST(p->keep_together);
    DIGEST(SET(p, ORPHANS) ? p->orphans : 2);
    DIGEST(SET(p, WIDOWS) ? p->widows : 2);
    DIGEST(p->balance_lines);
    DIGEST(p->hyphenate_across);
    digest_length(out, p->start_indent);
    digest_length(out, p->first_indent);
    digest_length(out, p->end_indent);
    digest_length(out, p->tab_size);
    DIGEST(p->tab_stops != 0);
    DIGEST(p->drop_cap);
    DIGEST(SET(p, DROP_CAP_LETTERS) ? p->drop_cap_letters : 1);
    digest_name(out, p->drop_cap_style);
    DIGEST(p->split);
    digest_length(out, SET(p, SPLIT_GUTTER) ? p->split_gutter : one_em);
    DIGEST(p->span);
    digest_name(out, p->first_line_style);
    DIGEST(p->baseline_grid_align);
    digest_name(out, p->marker);
    digest_length(out, SET(p, MARKER_GAP) ? p->marker_gap : half_em);
    /* A word of fewer letters than the minimum is never hyphenated: none and one alike. */
    DIGEST(p->hyphenate_min_word ? p->hyphenate_min_word : 1);
    DIGEST(p->hyphenate_before);
    DIGEST(p->hyphenate_after);
    DIGEST(SET(p, HYPHENATE_LIMIT) ? p->hyphenate_limit : 3);
    DIGEST(p->hyphenate_capitals_whole);
    digest_length(out, p->hyphenate_zone);
}

/* A composition as layout takes it: a paragraph's own when present, else the document's, else
 * litryn_composition_defaults(); `present` and `optimized` say where it came from, and every
 * paragraph is composed paragraph-wide alike (litryn_text_layout_compose). */
static void digest_composition(litryn_vector *out, const litryn_composition_spec *s,
                               const litryn_composition_spec *document)
{
    const litryn_composition_spec unset = litryn_composition_defaults();
    s = s->present ? s : document && document->present ? document : &unset;
    DIGEST(s->justify);
    DIGEST(s->hyphenation);
    DIGEST(s->protrusion);
    DIGEST(s->placement);
    DIGEST(s->direction);
    DIGEST(s->composer);
    for (size_t i = 0; i < 2; ++i)
    {
        DIGEST(s->scoring[i]);
    }
    for (size_t i = 0; i < 3; ++i)
    {
        DIGEST(s->word_spacing[i]);
        DIGEST(s->letter_spacing[i]);
        DIGEST(s->glyph_scaling[i]);
    }
}

static void digest_graphic(litryn_vector *out, const litryn_publishing_view *v,
                           const litryn_publishing_graphic *g)
{
    DIGEST(g->kind);
    DIGEST(g->area);
    DIGEST(g->paints);
    for (size_t i = 0; i < 5; ++i)
    {
        digest_length(out, g->lengths[i]);
    }
    for (size_t i = 0; i < 3; ++i)
    {
        DIGEST(g->paints & LITRYN_PUBLISHING_FILLED || g->kind == LITRYN_PUBLISHING_LINE ? g->rgb[i]
                                                                                         : 0);
        DIGEST(g->paints & LITRYN_PUBLISHING_STROKED ? g->stroke_rgb[i] : 0);
    }
    digest_ink(out, &g->ink);
    digest_ink(out, &g->stroke_ink);
    DIGEST(g->overprint);
    digest_wrap(out, litryn_publishing_shape_wrap(v, g));
    DIGEST(g->segment_count);
    for (size_t i = 0; i < g->segment_count; ++i)
    {
        const litryn_path_segment *s = &v->path_segments[g->segments + i];
        DIGEST(s->verb);
        for (size_t k = 0; k < 3; ++k)
        {
            DIGEST(s->x[k]);
            DIGEST(s->y[k]);
        }
    }
    const litryn_publishing_part_view parts = litryn_publishing_graphic_parts(v, g);
    digest_gradient(out, &parts.gradients->fill);
    digest_gradient(out, &parts.gradients->stroke);
    digest_line_parts(out, &parts.line->line);
    digest_corner(out, &parts.corner->corner);
    DIGEST(g->edges != 0);
    if (g->edges)
    {
        digest_edges(out, &v->box_edges[g->edges - 1]);
    }
    DIGEST(g->styled_options);
}

/* One more than a row of the frame paints, or zero for none; a row that neither fills nor strokes
 * paints nothing, as none (paint_frame_box in app/native_scene.c). */
static void digest_paint_box(litryn_vector *out, const litryn_publishing_view *v, size_t box)
{
    const bool paints = box && (v->frame_paints[box - 1].paints &
                                (LITRYN_PUBLISHING_FILLED | LITRYN_PUBLISHING_STROKED));
    DIGEST(paints);
    if (paints)
    {
        digest_graphic(out, v, &v->frame_paints[box - 1]);
    }
}

static void digest_numbering(litryn_vector *out, const litryn_publishing_numbering *n)
{
    DIGEST(n->style);
    DIGEST(n->format);
    DIGEST(n->start);
    digest_text(out, n->prefix, n->prefix ? n->prefix_length : 0);
}

/* An effect as paint takes it: its map is the node's world (digest_graph), so how the map was
 * written (`has_rotate`, a neutral row of its own) is not read here; opacity is opaque unless
 * written. */
static void digest_effect(litryn_vector *out, const litryn_publishing_effect *e)
{
    for (size_t i = 0; i < 2; ++i)
    {
        digest_length(out, e->box[i]);
        digest_rational(out, e->fit_scale[i]);
        digest_length(out, e->fit_offset[i]);
        digest_length(out, e->arrange_shift[i]);
    }
    digest_affine(out, &e->matrix);
    DIGEST(e->clip != SIZE_MAX);
    DIGEST(e->mask != SIZE_MAX);
    DIGEST(e->mask_inline);
    DIGEST(e->has_opacity ? e->opacity_fixed : LITRYN_AFFINE_ONE);
    DIGEST(e->blend);
    for (size_t k = 0; k < LITRYN_PUBLISHING_SHADES; ++k)
    {
        const litryn_publishing_shade *s = &e->shade[k];
        DIGEST(s->present);
        if (!s->present)
        {
            continue;
        }
        DIGEST(s->hard);
        for (size_t i = 0; i < 3; ++i)
        {
            DIGEST(s->rgb[i]);
        }
        digest_ink(out, &s->ink);
        DIGEST(s->device);
        digest_gradient(out, &s->gradient);
        DIGEST(s->offset_units[0]);
        DIGEST(s->offset_units[1]);
        DIGEST(s->blur_units);
        DIGEST(s->opacity_fixed);
    }
    for (size_t i = 0; i < 4; ++i)
    {
        DIGEST(e->shade_bounds[i]);
    }
    DIGEST(e->has_feather);
    DIGEST(e->has_feather ? e->feather_units : 0);
    DIGEST(e->has_box);
    DIGEST(e->clip_bounds);
    DIGEST(e->clip_outline);
    DIGEST(e->area);
    DIGEST(e->fit);
    DIGEST(e->fit || e->arrange ? e->content_align : 4u);
    digest_affine(out, &e->fit_matrix);
    DIGEST(e->arrange);
    DIGEST(e->arrange_count);
    DIGEST(e->arrange_rows);
    DIGEST(e->arranged);
    digest_length(out, e->gap);
}

static void digest_notes(litryn_vector *out, const litryn_publishing_note_area *n)
{
    DIGEST(n->unruled);
    DIGEST(n->column);
    DIGEST(n->rgb);
    digest_ink(out, &n->ink);
    digest_length(out, n->width);
    digest_length(out, n->length);
    digest_length(out, n->gap);
    digest_length(out, n->space);
}

static void digest_graph(litryn_vector *out, const litryn_publishing_view *v)
{
    DIGEST(v->page_count);
    for (size_t i = 0; i < v->page_count; ++i)
    {
        const litryn_publishing_page_view p_place = litryn_publishing_page_at(v->order, i);
        const litryn_publishing_page *p = p_place.definition;
        digest_length(out, p->paper->width);
        digest_length(out, p->paper->height);
        for (size_t k = 0; k < 4; ++k)
        {
            digest_length(out, p->paper->bleed[k]);
            digest_length(out, p->paper->slug[k]);
            digest_length(out, p->paper->margins[k]);
        }
        DIGEST(p->sequence != SIZE_MAX);
        DIGEST(p_place.occurrence);
        DIGEST(p->side);
        DIGEST(p->opening);
        DIGEST(p->in_spread);
        digest_length(out, p->spread_at[0]);
        digest_length(out, p->spread_at[1]);
        DIGEST(p->spine);
        DIGEST(p_place.number);
        DIGEST(p->label_style);
        digest_name(out, p_place.label);
    }
    DIGEST(v->sequence_count);
    for (size_t i = 0; i < v->sequence_count; ++i)
    {
        const litryn_publishing_sequence *s = &v->sequences[i];
        for (size_t k = 0; k < LITRYN_PUBLISHING_SEQUENCE_LENGTHS; ++k)
        {
            digest_length(out, s->lengths[k]);
        }
        for (size_t k = 0; k < 4; ++k)
        {
            digest_length(out, s->bleed[k]);
            digest_length(out, s->margins_left[k]);
        }
        DIGEST(s->columns);
        DIGEST(s->column_balance);
        digest_paint_box(out, v, s->rule_box);
        DIGEST(s->text_layer);
        digest_numbering(out, &s->numbering);
        DIGEST(s->occurrences);
    }
    DIGEST(v->story_count);
    for (size_t i = 0; i < v->story_count; ++i)
    {
        const litryn_publishing_story_view text = litryn_publishing_story_at(v->order, i);
        const litryn_publishing_story *s = text.definition;
        DIGEST(s->paginated);
        DIGEST(s->own);
        DIGEST(text.first_frame);
        digest_paragraph(out, &s->paragraph);
        digest_notes(out, &s->notes);
    }
    DIGEST(v->frame_count);
    for (size_t i = 0; i < v->frame_count; ++i)
    {
        const litryn_publishing_frame_view position = litryn_publishing_frame_at(v->order, i);
        const litryn_publishing_frame *f = position.definition;
        DIGEST(f->area);
        DIGEST(f->generated);
        DIGEST(f->columns);
        DIGEST(f->column_balance);
        DIGEST(f->wrap_ignore);
        DIGEST(f->vertical_align);
        DIGEST(f->first_baseline);
        digest_length(out, f->first_baseline_length);
        DIGEST(f->grow);
        digest_length(out, f->written_y);
        DIGEST(position.non_printing);
        digest_paint_box(out, v, f->paint_box);
        digest_paint_box(out, v, position.rule_box);
        for (size_t k = 0; k < LITRYN_PUBLISHING_FRAME_LENGTHS; ++k)
        {
            digest_length(out, f->lengths[k]);
        }
        DIGEST(f->shaped);
        for (size_t k = 0; k < 4; ++k)
        {
            DIGEST(f->shape_box[k]);
        }
        DIGEST(f->along);
        DIGEST(f->path_bottom);
        DIGEST(f->path_align);
        DIGEST(f->path_effect);
        DIGEST(f->along_start);
        DIGEST(f->along_end);
        DIGEST(f->along_length);
    }
    DIGEST(v->graphic_count);
    for (size_t i = 0; i < v->graphic_count; ++i)
    {
        digest_graphic(out, v, &v->graphics[i]);
    }
    DIGEST(v->shape_count);
    for (size_t i = 0; i < v->shape_count; ++i)
    {
        const litryn_publishing_shape *s = &v->shapes[i];
        DIGEST(s->kind);
        DIGEST(s->combine);
        DIGEST(s->segment_count);
        for (size_t k = 0; k < s->segment_count; ++k)
        {
            const litryn_path_segment *g = &v->path_segments[s->segments + k];
            DIGEST(g->verb);
            for (size_t j = 0; j < 3; ++j)
            {
                DIGEST(g->x[j]);
                DIGEST(g->y[j]);
            }
        }
        for (size_t k = 0; k < 4; ++k)
        {
            digest_length(out, s->lengths[k]);
        }
        digest_corner(out, &s->corner);
    }
    DIGEST(v->image_count);
    for (size_t i = 0; i < v->image_count; ++i)
    {
        const litryn_publishing_image *m = &v->images[i];
        const litryn_publishing_resource *r = &v->resources[m->resource];
        digest_name(out, r->path);
        digest_bytes(out, m->digest, sizeof(m->digest));
        DIGEST(r->pdf_page);
        DIGEST(r->pdf_box);
        litryn_quantity_length size[2];
        if (litryn_publishing_image_size(m, r, size) != LITRYN_OK)
        {
            abort();
        }
        digest_length(out, m->lengths[0]);
        digest_length(out, m->lengths[1]);
        digest_length(out, size[0]);
        digest_length(out, size[1]);
        digest_wrap(out, &m->wrap);
        DIGEST(m->format);
    }
    DIGEST(v->font_count);
    for (size_t i = 0; i < v->font_count; ++i)
    {
        const litryn_publishing_font *f = &v->fonts[i];
        digest_text(out, f->family, f->family_length);
        DIGEST(f->weight);
        DIGEST(f->width);
        DIGEST(f->italic);
        digest_name(out, f->path);
        DIGEST(f->index);
        digest_bytes(out, f->digest, sizeof(f->digest));
        DIGEST(f->embedding);
        DIGEST(f->stand_in);
    }
    DIGEST(v->node_count);
    for (size_t i = 0; i < v->node_count; ++i)
    {
        const litryn_publishing_node *n = &v->nodes[i];
        DIGEST(n->kind);
        DIGEST(n->depth);
        DIGEST(n->on);
        DIGEST(n->layer);
        digest_affine(out, &n->world);
        digest_affine(out, &n->content);
        digest_effect(out, litryn_publishing_node_effect(v, n));
        digest_wrap(out, litryn_publishing_node_wrap(v, n));
    }
    DIGEST(v->placement_count);
    for (size_t i = 0; i < v->placement_count; ++i)
    {
        const litryn_publishing_placement *p = &v->placements[i];
        DIGEST(p->use);
        digest_length(out, p->at[0]);
        digest_length(out, p->at[1]);
        DIGEST(p->layer_count);
        for (size_t k = 0; k < p->layer_count; ++k)
        {
            DIGEST(v->placement_layers[p->first_layer + k]);
        }
        DIGEST(p->spread);
        DIGEST(p->refused);
    }
    DIGEST(v->owner_count);
    for (size_t i = 0; i < v->owner_count; ++i)
    {
        const litryn_publishing_owner *o = &v->owners[i];
        DIGEST(o->kind);
        DIGEST(o->sized);
        digest_length(out, o->natural[0]);
        digest_length(out, o->natural[1]);
    }
    DIGEST(v->document_layer_count);
    for (size_t i = 0; i < v->document_layer_count; ++i)
    {
        DIGEST(v->non_printing_layers[i]);
    }
    digest_text(out, (const char *)v->hyphenate_exceptions, v->hyphenate_exceptions_length);
    digest_length(out, v->baseline_grid);
    digest_length(out, v->baseline_grid_start);
}

static void digest_typography_text(litryn_vector *out, const litryn_typography_result *t,
                                   litryn_typography_text text)
{
    const char *bytes = "";
    if (text.length && litryn_typography_get_text(t, text, &bytes) != LITRYN_OK)
    {
        abort();
    }
    digest_text(out, bytes, text.length);
}

static void digest_text_line(litryn_vector *out, const litryn_typography_line *l)
{
    DIGEST(l->color);
    digest_ink(out, &l->ink);
    DIGEST(l->set);
    digest_length(out, l->width);
    digest_length(out, l->offset);
    DIGEST(l->dash_count);
    DIGEST(l->join);
    DIGEST(l->gradient != 0);
}

static void digest_values(litryn_vector *out, const litryn_typography_result *t,
                          const litryn_typography_values *v)
{
    digest_typography_text(out, t, v->font_family);
    digest_length(out, v->font_size);
    digest_typography_text(out, t, v->language);
    DIGEST(v->weight);
    DIGEST(v->width);
    DIGEST(v->style);
    DIGEST(v->decoration);
    DIGEST(v->color);
    digest_ink(out, &v->ink);
    DIGEST(v->gradient != 0);
    digest_text_line(out, &v->underline);
    digest_text_line(out, &v->overline);
    digest_text_line(out, &v->strike);
    DIGEST(v->features_on);
    DIGEST(v->features_off);
    digest_typography_text(out, t, v->features);
    digest_rational(out, v->tracking);
    DIGEST(v->position);
    digest_typography_text(out, t, v->math_font);
    DIGEST(v->overprint);
    DIGEST(v->stroked);
    digest_text_line(out, &v->text_stroke);
    digest_length(out, v->baseline_shift);
    digest_rational(out, v->horizontal_scale);
    digest_rational(out, v->vertical_scale);
    digest_rational(out, v->slant);
    DIGEST(v->slant_tangent);
}

/* A paragraph box as it paints: its paint is a frame's, its parts beside it. */
static void digest_box(litryn_vector *out, const litryn_paragraph_box *b)
{
    const litryn_publishing_graphic *g = &b->paint;
    DIGEST(g->paints);
    for (size_t i = 0; i < 3; ++i)
    {
        DIGEST(g->paints & LITRYN_PUBLISHING_FILLED ? g->rgb[i] : 0);
        DIGEST(g->paints & LITRYN_PUBLISHING_STROKED ? g->stroke_rgb[i] : 0);
    }
    digest_ink(out, &g->ink);
    digest_ink(out, &g->stroke_ink);
    digest_length(out, g->lengths[4]);
    digest_gradient(out, &b->parts.gradients.fill);
    digest_gradient(out, &b->parts.gradients.stroke);
    digest_line_parts(out, &b->parts.line.line);
    digest_corner(out, &b->parts.corner.corner);
    DIGEST(b->edged);
    if (b->edged)
    {
        digest_edges(out, &b->edges);
    }
    for (size_t k = 0; k < 4; ++k)
    {
        digest_length(out, b->inset[k]);
    }
    DIGEST(b->width_kind);
    digest_length(out, b->width);
}

static void digest_box_of(litryn_vector *out, const litryn_paragraph_box *b)
{
    DIGEST(b != NULL);
    if (b)
    {
        digest_box(out, b);
    }
}

static void digest_context(litryn_vector *out, const litryn_typography_result *t,
                           const litryn_typography_context *c,
                           const litryn_composition_spec *document_composition)
{
    size_t length = 0;
    const char *label = litryn_typography_semantic_label(t, c, &length);
    DIGEST(c->semantic);
    digest_text(out, label, length);
    DIGEST(c->semantic_has_text);
    if (c->semantic_has_text)
    {
        digest_text(out, (const char *)litryn_typography_semantic_text(t, c),
                    c->semantic_text_length);
    }
    DIGEST(c->parent.held);
    DIGEST(c->paragraph_scope.held);
    DIGEST(c->list_item);
    DIGEST(c->container);
    DIGEST(c->inner_block);
    DIGEST(c->list_part);
    DIGEST(c->list_depth);
    DIGEST(c->list_start);
    DIGEST(c->list_ordered);
    digest_paragraph(out, c->paragraph_defaults);
    digest_box_of(out, c->paragraph_defaults->box);
    digest_composition(out, &c->paragraph_composition, document_composition);
    digest_name(out, c->paragraph_style);
    DIGEST(c->literal);
    DIGEST(c->nobreak);
    DIGEST(c->table_kind);
    DIGEST(c->table_at);
    DIGEST(c->table_ordinal);
    DIGEST(c->script_depth);
    DIGEST(c->first_line.held);
    digest_values(out, t, c->values);
}

static void digest_table(litryn_vector *out, const litryn_typography_tables *in,
                         const litryn_table *a)
{
    DIGEST(a->columns);
    DIGEST(a->rows);
    DIGEST(a->header_rows);
    DIGEST(a->footer_rows);
    DIGEST(a->widths_written);
    DIGEST(a->width_kind);
    DIGEST(a->align);
    DIGEST(a->span);
    digest_length(out, a->width);
    digest_rational(out, a->width_share);
    const litryn_table_width *widths = litryn_table_widths(in, a);
    for (size_t k = 0; widths && k < a->columns; ++k)
    {
        DIGEST(widths[k].kind);
        digest_length(out, widths[k].length);
        digest_rational(out, widths[k].share);
    }
    for (size_t k = 0; k < 4; ++k)
    {
        digest_length(out, a->cell_inset[k]);
    }
    digest_box(out, &a->box);
    /* An alternate fill or a rule painting nothing is none, and an unwritten nudge zero
     * (table painting in app/native_presentation.c). */
    const bool alternating =
        a->alternating &&
        (a->alternate.paint.paints & (LITRYN_PUBLISHING_FILLED | LITRYN_PUBLISHING_STROKED));
    DIGEST(alternating);
    if (alternating)
    {
        digest_box(out, &a->alternate);
    }
    digest_line(out, a->row_rule ? &a->rules[0].line : &(litryn_line_value){0});
    digest_line(out, a->column_rule ? &a->rules[1].line : &(litryn_line_value){0});
    digest_length(out, a->nudged ? a->nudge[0] : (litryn_quantity_length){0});
    digest_length(out, a->nudged ? a->nudge[1] : (litryn_quantity_length){0});
    digest_length(out, a->indent[0]);
    digest_length(out, a->indent[1]);
}

/* A row, a written cell or the part a row's bare cells share; NULL for none. */
static void digest_table_part(litryn_vector *out, const litryn_typography_tables *in,
                              const litryn_table_part *p)
{
    DIGEST(p != NULL);
    if (!p)
    {
        return;
    }
    DIGEST(p->ordinal);
    DIGEST(p->cells);
    DIGEST(p->covered);
    DIGEST(p->row_span);
    DIGEST(p->cell);
    DIGEST(p->header);
    DIGEST(p->footer);
    DIGEST(p->inset);
    DIGEST(p->vertical_align);
    DIGEST(p->turn);
    digest_length(out, p->min_height);
    digest_box(out, &p->box);
    const litryn_table_cell *cells = p->cell ? NULL : litryn_table_row_cells(in, p);
    for (size_t k = 0; cells && k < p->cells; ++k)
    {
        DIGEST(cells[k].column);
        DIGEST(cells[k].span);
        DIGEST(cells[k].row_span);
        DIGEST(cells[k].empty);
    }
}

/* The tables, rows and written cells the text's paragraphs stand in, each where the first one of
 * it does. */
static void digest_tables(litryn_vector *out, const litryn_text_itemization_view *v)
{
    litryn_typography_cursor contexts = {0};
    litryn_typography_table_place last = {0};
    for (size_t i = 0; i < v->paragraph_count; ++i)
    {
        const litryn_typography_table_place at = litryn_typography_table_of(
            v->contexts, &contexts, litryn_text_paragraph_get(v, i).context);
        if (at.table && at.table != last.table)
        {
            digest_table(out, &at.in, at.table);
        }
        if (at.row && at.row != last.row)
        {
            digest_table_part(out, &at.in, at.row);
            digest_table_part(out, &at.in, litryn_table_bare(&at.in, at.row));
        }
        if (at.cell && at.cell != last.cell)
        {
            digest_table_part(out, &at.in, at.cell);
        }
        last = at;
    }
}

/* An evaluated story as layout reads it: its text, paragraphs, items, objects and contexts. */
static void digest_story(litryn_vector *out, const litryn_document_result *document)
{
    litryn_composition_spec composition;
    if (litryn_document_composition(document, &composition) != LITRYN_OK)
    {
        abort();
    }
    const litryn_composition_spec *document_composition = &composition;
    litryn_text_itemization_view v;
    if (litryn_text_itemization_get(
            litryn_content_realization_items(litryn_document_realization(document)), &v) !=
        LITRYN_OK)
    {
        abort();
    }
    DIGEST(v.utf8_length);
    for (size_t i = 0; i < v.utf8_length; ++i)
    {
        digest_bytes(out, text_at(&v, i), 1);
    }
    DIGEST(v.paragraph_count);
    for (size_t i = 0; i < v.paragraph_count; ++i)
    {
        const litryn_text_paragraph p_at = litryn_text_paragraph_get(&v, i);
        const litryn_text_paragraph *p = &p_at;
        DIGEST(p->record->kind);
        DIGEST(p->context);
        DIGEST(p->logical_start);
        DIGEST(p->logical_length);
        DIGEST(p->item_count);
        digest_paragraph(out, p->record->paragraph_defaults);
        digest_box_of(out, p->record->paragraph_defaults->box);
        digest_composition(out, &p->record->paragraph_composition, document_composition);
        DIGEST(p->record->heading_level);
        DIGEST(p->record->list_marker);
        DIGEST(p->record->object);
        DIGEST(p->record->continues);
        DIGEST(p->record->continues_lead);
        DIGEST(p->record->separated_before);
        digest_length(out, p->record->object_width);
        digest_length(out, p->record->object_height);
        digest_name(out, p->record->object_resource);
        digest_bytes(out, p->record->object_digest, sizeof(p->record->object_digest));
        DIGEST(p->record->object_artwork);
        DIGEST(p->record->object_fit);
        DIGEST(p->record->object_align);
        DIGEST(p->record->object_clip);
        DIGEST(p->record->object_place);
        DIGEST(p->record->edge);
        DIGEST(p->record->object_span);
        DIGEST(p->record->object_nudged);
        digest_wrap(out, &p->record->object_wrap);
    }
    litryn_text_cursor at = {0};
    DIGEST(v.item_count);
    for (size_t i = 0; i < v.item_count; ++i)
    {
        const litryn_text_item s = litryn_text_item_at(&v, &at, i);
        DIGEST(s.kind);
        DIGEST(s.suppression);
        DIGEST(s.logical_start);
        DIGEST(s.logical_length);
        DIGEST(s.context);
    }
    size_t objects = 0;
    for (litryn_text_object_cursor object = litryn_text_sequence_object(v.chunks, 0); object.object;
         litryn_text_object_next(&object))
    {
        const litryn_text_object *o = object.object;
        ++objects;
        DIGEST(object.logical_start);
        digest_length(out, o->width);
        digest_length(out, o->height);
        digest_name(out, o->resource);
        digest_bytes(out, o->digest, sizeof(o->digest));
        DIGEST(o->artwork);
        DIGEST(o->fit);
        DIGEST(o->align);
        DIGEST(o->clip);
        DIGEST(o->margin);
        DIGEST(o->nudged);
        digest_wrap(out, &o->wrap);
        DIGEST(o->math);
        DIGEST(o->display);
        digest_text(out, (const char *)o->notation, o->math_length + o->math_family_length);
    }
    DIGEST(objects);
    const size_t contexts = litryn_typography_context_count(v.typography);
    DIGEST(contexts);
    for (size_t i = 0; i < contexts; ++i)
    {
        litryn_typography_context c;
        CHECK(litryn_typography_get_context(v.typography, i, &c) == LITRYN_OK);
        digest_context(out, v.typography, &c, document_composition);
    }
    digest_tables(out, &v);
    digest_composition(out, document_composition, NULL);
}

/* The counters' resolved numbers, kinds and titles, never how a counter option was written. */
static void digest_semantics(litryn_vector *out, const litryn_semantic_index *x)
{
    const size_t count = x ? litryn_semantic_count(x) : 0;
    DIGEST(count);
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_semantic_entry *e = litryn_semantic_at(x, i);
        DIGEST(e->kind);
        DIGEST(e->level);
        DIGEST(e->numbered);
        DIGEST(e->listed);
        digest_name(out, e->label);
        digest_name(out, e->number);
        DIGEST(e->value);
        digest_name(out, e->style);
        digest_name(out, e->title);
        digest_name(out, e->figure_kind);
    }
}

/* A lowered document: whether it lowers with no refusal and no problem, and its digest. */
typedef struct lowered
{
    bool admitted;
    litryn_vector digest;
} lowered;

/* Lowers `text` as the hosts do (litryn_preview_policy's baseline and limits), every allocation
 * through `memory`, and frees all of it. */
static bool lower(const char *text, test_allocator_state *memory, lowered *out)
{
    const litryn_allocator allocator = test_allocator_make(memory);
    fixture f;
    CHECK(create(&f, text, 0));
    litryn_library_bank *bank = NULL;
    CHECK(litryn_library_bank_create(allocator, &bank) == LITRYN_OK);
    CHECK(supply_project(bank));
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(allocator, f.source, source_id, f.authored, NULL, bank,
                                            &graph) == LITRYN_OK);
    CHECK(litryn_vector_init(&out->digest, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    litryn_publishing_view view = {0};
    out->admitted = graph.outcome == LITRYN_PUBLISHING_READY &&
                    litryn_publishing_get(graph.result, &view) == LITRYN_OK && !view.problem_count;
    if (out->admitted)
    {
        digest_graph(&out->digest, &view);
        digest_semantics(&out->digest, litryn_publishing_semantics(graph.result));
    }
    if (out->admitted && view.source_story_count)
    {
        litryn_document_request q = litryn_preview_policy(f.source, f.authored);
        q.document.source_id = source_id;
        q.document.publishing = graph.result;
        q.document.story = 0;
        litryn_document_report r;
        CHECK(litryn_document_evaluate(allocator, &q, &r) == LITRYN_OK);
        /* An option of a declaration in error is left out, listed as a problem the text has. */
        out->admitted = r.outcome == LITRYN_DOCUMENT_EVALUATED &&
                        litryn_document_problem_count(r.result) == 0 &&
                        litryn_document_left_out(r.result) == 0;
        if (out->admitted)
        {
            digest_story(&out->digest, r.result);
        }
        litryn_document_destroy(r.result);
    }
    litryn_publishing_destroy(graph.result);
    litryn_library_bank_destroy(bank);
    destroy(&f);
    CHECK(memory->live_count == 0 && !memory->metadata_error);
    return true;
}

/* The row's probe with `value` in its hole, or with its option left out (`value` NULL): the
 * option's `name:` and its value go, with the comma that separates it from the next. */
static bool probe_source(const char *probe, const char *value, char *out, size_t capacity)
{
    const char *hole = strchr(probe, '@');
    CHECK(hole != NULL);
    size_t from = (size_t)(hole - probe);
    size_t to = from + 1;
    if (value == NULL)
    {
        if (from && probe[from - 1] == ':')
        {
            --from;
            while (from && (isalnum((unsigned char)probe[from - 1]) || probe[from - 1] == '-'))
            {
                --from;
            }
        }
        if (probe[to] == ',')
        {
            ++to;
        }
        else if (from && probe[from - 1] == ',')
        {
            --from;
        }
        /* A command's argument list left empty goes too: `\\group{}`, not `\\group(){}`. */
        if (from && probe[from - 1] == '(' && probe[to] == ')' &&
            (from < 2 || probe[from - 2] != ':'))
        {
            --from;
            ++to;
        }
        value = "";
    }
    CHECK(from + strlen(value) + strlen(probe + to) < capacity);
    memcpy(out, probe, from);
    strcpy(out + from, value);
    strcat(out, probe + to);
    return true;
}

/* Rows whose probe cannot leave the option out alone, and the document their proof lowers
 * instead, `@` its value. Where the option is an alternative to others (a frame's or a shape's
 * `shape`, `along` and `area` to its box), the box is written beside it. A style that sets nothing
 * an object reads is refused, so the object style's sets another option. A paragraph box's
 * default holds within a box, since writing any box option makes one, so its rows write another.
 * A stroke's record and a stroke's edge record need a part besides the one proved, as does a tab
 * stop (`()` alone is no stop). `\space` ends before `}`, its next text no part of its name. */
static const struct
{
    const char *context, *property, *probe;
} default_contexts[] = {
    {"frame", "shape",
     "\\story(t,through:[f]){x}\n\\page(p,width:8in,height:9in){\n\\frame(f,x:0in,y:0in,"
     "width:1in,height:1in,shape:@)\n}"},
    {"frame", "along",
     "\\story(t,through:[f]){x}\n\\page(p,width:8in,height:9in){\n\\frame(f,x:0in,y:0in,"
     "width:1in,height:1in,along:@)\n}"},
    {"frame", "area",
     "\\story(t,through:[f]){x}\n\\page(p,width:8in,height:9in){\n\\frame(f,x:0in,y:0in,"
     "width:1in,height:1in,area:@)\n}"},
    {"rectangle", "area",
     "\\page(p,width:8in,height:9in){\n\\rectangle(x:0in,y:0in,width:1in,height:1in,area:@,"
     "fill:(r:0,g:0,b:0))\n}"},
    {"object style", "wrap",
     "\\style(s,overprint:fill,wrap:@)\n\\page(p,width:8in,height:9in){\n\\rectangle(x:0in,y:0in,"
     "width:1in,height:1in,fill:black,style:s)\n}"},
    {"rectangle", "stroke.top",
     "\\page(p,width:8in,height:9in){\n\\rectangle(x:0in,y:0in,width:1in,height:1in,stroke:("
     "bottom:black,top:@))\n}"},
    {"line", "stroke.end",
     "\\page(p,width:8in,height:9in){\n\\line(x:0in,y:0in,to:(x:1in,y:0in),stroke:(paint:black,"
     "end:@))\n}"},
    {"line", "stroke.start",
     "\\page(p,width:8in,height:9in){\n\\line(x:0in,y:0in,to:(x:1in,y:0in),stroke:(paint:black,"
     "start:@))\n}"},
    {"paragraph box", "fill", "\\style(s,inset:1pt,fill:@)\n\\paginate(body){\\block(s){x}}"},
    {"paragraph box", "stroke", "\\style(s,fill:black,stroke:@)\n\\paginate(body){\\block(s){x}}"},
    {"paragraph box", "corner", "\\style(s,fill:black,corner:@)\n\\paginate(body){\\block(s){x}}"},
    {"paragraph box", "inset", "\\style(s,fill:black,inset:@)\n\\paginate(body){\\block(s){x}}"},
    {"paragraph box", "box-width",
     "\\style(s,fill:black,box-width:@)\n\\paginate(body){\\block(s){x}}"},
    {"paragraph", "tab-stops.at",
     "\\style(s,tab-stops:[(align:end,at:@)])\n\\paginate(body){\\block(s){x}}"},
    {"space", "kind", "\\paginate(body){x \\space(@)}"},
};

static const char *default_probe(const litryn_value_row *row)
{
    for (size_t i = 0; i < sizeof(default_contexts) / sizeof(default_contexts[0]); ++i)
    {
        if (!strcmp(default_contexts[i].context, row->context) &&
            !strcmp(default_contexts[i].property, row->property))
        {
            return default_contexts[i].probe;
        }
    }
    return row->probe;
}

/* Every row's default is what lowering does with the option left out. A written default is a
 * value the row admits, and the probe lowers to the same digest with it written as with the
 * option left out. A required one is refused when left out; every other kind is admitted left
 * out, its phrase no value the row admits, and an inherited one's row inherits. */
static bool defaults_proved(void)
{
    size_t proved = 0;
    bool consistent = true;
    for (size_t i = 0; i < litryn_value_matrix_count(); ++i)
    {
        const litryn_value_row *row = litryn_value_matrix_row(i);
        const litryn_value_default *d = &row->default_value;
        const bool written = d->kind == LITRYN_VALUE_DEFAULT_WRITTEN;
        bool admits = false;
        CHECK(admitted(row, d->text, &admits));
        const char *probe = default_probe(row);
        char source[2048];
        test_allocator_state memory = {0};
        lowered omitted;
        CHECK(probe_source(probe, NULL, source, sizeof(source)));
        CHECK(lower(source, &memory, &omitted));
        const char *wrong = NULL;
        if (written != admits)
        {
            wrong = written ? "is no value the row admits" : "is a value but not marked written";
        }
        else if (d->kind == LITRYN_VALUE_DEFAULT_REQUIRED ? omitted.admitted : !omitted.admitted)
        {
            wrong = omitted.admitted ? "is admitted left out" : "is refused left out";
        }
        else if (d->kind == LITRYN_VALUE_DEFAULT_INHERITED && !strcmp(row->inherits, "no"))
        {
            wrong = "is inherited, but the row inherits nothing";
        }
        else if (written)
        {
            lowered given;
            CHECK(probe_source(probe, d->text, source, sizeof(source)));
            CHECK(lower(source, &memory, &given));
            if (!given.admitted)
            {
                wrong = "is refused written";
            }
            else if (given.digest.length != omitted.digest.length ||
                     memcmp(given.digest.data, omitted.digest.data, given.digest.length))
            {
                wrong = "lowers otherwise than leaving it out";
            }
            ++proved;
            litryn_vector_destroy(&given.digest);
        }
        litryn_vector_destroy(&omitted.digest);
        if (wrong)
        {
            fprintf(stderr, "%s `%s`: its default `%s` %s\n", row->context, row->property, d->text,
                    wrong);
            consistent = false;
        }
    }
    CHECK(consistent);
    printf("PASS every row's default is lowering's, %zu written ones lowered alike left out\n",
           proved);
    return true;
}

/* The rows of the properties an element takes as its own say which of them inherit as the graph
 * reads it, and `\\document`, the root they inherit from, takes those alone, refusing the others
 * at the option. A part of a record (`word-spacing.min`) is its whole's. */
static bool inheritance_proved(void)
{
    static const char *const contexts[] = {"text", "named text", "paragraph", "composition",
                                           "paragraph box"};
    size_t taken = 0;
    size_t refused = 0;
    bool consistent = true;
    for (size_t i = 0; i < litryn_value_matrix_count(); ++i)
    {
        const litryn_value_row *row = litryn_value_matrix_row(i);
        size_t context = 0;
        while (context < sizeof(contexts) / sizeof(*contexts) &&
               strcmp(contexts[context], row->context))
        {
            ++context;
        }
        if (context == sizeof(contexts) / sizeof(*contexts) || strchr(row->property, '.'))
        {
            continue;
        }
        const bool inherits = litryn_publishing_property_inherits(row->property);
        char source[512];
        snprintf(source, sizeof(source),
                 "\\style(t,caps:small)\n\\document(%s:%s)\n\\paginate(body){x}", row->property,
                 row->accepted[0].spelling);
        test_allocator_state memory = {0};
        lowered given;
        CHECK(lower(source, &memory, &given));
        litryn_vector_destroy(&given.digest);
        if (!strstr(row->inherits,
                    inherits ? "nearest enclosing element, document" : "; never inherited") ||
            given.admitted != inherits)
        {
            fprintf(stderr, "%s `%s`: %s, its row says `%s`, and \\document %s it\n", row->context,
                    row->property, inherits ? "it inherits" : "it never inherits", row->inherits,
                    given.admitted ? "takes" : "refuses");
            consistent = false;
        }
        ++*(inherits ? &taken : &refused);
    }
    CHECK(consistent && refused == 7);
    printf("PASS what inherits, %zu properties, is what \\document takes, and %zu are their "
           "element's own\n",
           taken, refused);
    return true;
}

/* A record merges by name with the style's under it (LANGUAGE "Records and lines"): each short
 * form written over a style lowers as its written-out form over the same style, and otherwise than
 * the short form alone, so the style's parts are what it keeps. `@` is where each goes. */
static bool records_merge(void)
{
    static const char *const kinds[][2] = {
        {"\\style(s, @)\n\\paginate(a){\\block(s, #){Words in a box.}}\n", "block"},
        {"\\style(s, @)\n\\paginate(a){\\table(style: s, #){\\row{A | B}\\row{C | D}}}\n", "table"},
        {"\\style(s, @)\n\\paginate(a){\\table{\\row{\\cell(style: s, #){A} | B}}}\n", "cell"},
        {"\\style(s, @)\n\\page(p){\\frame(x: 1in, y: 1in, width: 2in, height: 1in, style: s, #)"
         "{Words in a frame.}}\n",
         "frame"},
        {"\\style(s, @)\n\\page(p){\\rectangle(x: 1in, y: 1in, width: 2in, height: 1in, style: s, "
         "#)}\n",
         "rectangle"},
    };
    static const char *const rows[][3] = {
        /* The style's, the short form written over it, and what that stands for. */
        {"stroke: (paint: black, width: 2pt)", "stroke: red", "stroke: (paint: red, width: 2pt)"},
        {"stroke: (paint: black, width: 2pt)", "stroke: (top: red)",
         "stroke: (top: (paint: red, width: 2pt), right: (paint: black, width: 2pt), bottom: "
         "(paint: black, width: 2pt), left: (paint: black, width: 2pt))"},
        {"stroke: (bottom: (paint: black, width: 2pt))", "stroke: red",
         "stroke: (top: red, right: red, bottom: (paint: red, width: 2pt), left: red)"},
        {"stroke: (bottom: blue)", "stroke: (width: 2pt)",
         "stroke: (top: (width: 2pt), right: (width: 2pt), bottom: (paint: blue, width: 2pt), "
         "left: (width: 2pt))"},
        {"fill: yellow, corner: (bottom-right: 6pt)", "corner: (top-left: 3pt)",
         "corner: (top-left: 3pt, bottom-right: 6pt)"},
    };
    static const char *const others[][4] = {
        /* The document, the style's value, the short form and what it stands for. */
        {"\\style(s, @)\n\\paginate(a){\\block(s, #){Words in a box.}}\n",
         "fill: yellow, inset: (left: 12pt)", "inset: (top: 9pt)",
         "inset: (top: 9pt, right: 4pt, bottom: 4pt, left: 12pt)"},
        {"\\style(for: \\cell, @)\n\\paginate(a){\\table{\\row{\\cell(#){A} | B}}}\n",
         "inset: (left: 12pt)", "inset: (top: 9pt)",
         "inset: (top: 9pt, right: 4pt, bottom: 2pt, left: 12pt)"},
        {"\\style(s, @)\n\\page(p){\\frame(x: 1in, y: 1in, width: 2in, height: 2in){Words round a "
         "shape, words round a shape, words round a shape.}\\rectangle(style: s, x: 1.5in, y: "
         "1.2in, width: 0.5in, height: 0.5in, wrap: bounds, wrap-side: both, #)}\n",
         "wrap-gap: (left: 14mm)", "wrap-gap: (right: 2mm)", "wrap-gap: (left: 14mm, right: 2mm)"},
        {"\\style(s, @)\n\\page(p){\\group(style: s, #){\\rectangle(x: 1in, y: 1in, width: 2in, "
         "height: 1in, fill: blue)}}\n",
         "shadow: (blur: 3mm)", "shadow: (paint: red)", "shadow: (blur: 3mm, paint: red)"},
    };

    enum
    {
        KINDS = sizeof(kinds) / sizeof(kinds[0]),
        ROWS = sizeof(rows) / sizeof(rows[0]),
        OTHERS = sizeof(others) / sizeof(others[0])
    };

    size_t proved = 0;
    bool consistent = true;
    for (size_t i = 0; i < KINDS * ROWS + OTHERS; ++i)
    {
        const bool grid = i < KINDS * ROWS;
        const char *frame = grid ? kinds[i / ROWS][0] : others[i - KINDS * ROWS][0];
        const char *const *row = grid ? rows[i % ROWS] : others[i - KINDS * ROWS] + 1;
        const char *style = row[0], *written = row[1], *full = row[2];
        char base[512], source[3][2048];
        const char *const forms[3] = {written, full, written};
        lowered out[3];
        test_allocator_state memory = {0};
        for (size_t k = 0; k < 3; ++k)
        {
            /* The short form over the style, the written-out form over it, the short form alone
             * (its style setting nothing the element reads but a fill). */
            CHECK(snprintf(base, sizeof(base), "\\document(size: a6)\n%s", frame) <
                  (int)sizeof(base));
            const char *own = k < 2                      ? style
                              : strstr(frame, "\\group") ? "blend: multiply"
                                                         : "fill: yellow";
            char *hole = strchr(base, '@');
            CHECK(hole != NULL);
            *hole = '\0';
            char *mark = strchr(hole + 1, '#');
            CHECK(mark != NULL);
            *mark = '\0';
            CHECK(snprintf(source[k], sizeof(source[k]), "%s%s%s%s%s", base, own, hole + 1,
                           forms[k], mark + 1) < (int)sizeof(source[k]));
            CHECK(lower(source[k], &memory, &out[k]));
        }
        const char *wrong = NULL;
        if (!out[0].admitted || !out[1].admitted || !out[2].admitted)
        {
            wrong = "is refused";
        }
        else if (out[0].digest.length != out[1].digest.length ||
                 memcmp(out[0].digest.data, out[1].digest.data, out[0].digest.length))
        {
            wrong = "lowers otherwise than written out";
        }
        else if (out[0].digest.length == out[2].digest.length &&
                 !memcmp(out[0].digest.data, out[2].digest.data, out[0].digest.length))
        {
            wrong = "keeps nothing of its style";
        }
        for (size_t k = 0; k < 3; ++k)
        {
            litryn_vector_destroy(&out[k].digest);
        }
        if (wrong)
        {
            fprintf(stderr, "`%s` over `%s` %s:\n%s\n", written, style, wrong, source[0]);
            consistent = false;
        }
        ++proved;
    }
    CHECK(consistent);
    printf("PASS %zu records written short over a style lower as written out\n", proved);
    return true;
}

/* What `litryn compile` and the editor say a refused value's option takes fits the note its
 * caller holds (litryn_scope_option_takes): the longest is a nested option, `field` in `record`. */
static bool notes_fit(void)
{
    size_t longest = 0;
    for (size_t i = 0; i < litryn_value_matrix_count(); ++i)
    {
        const litryn_value_row *row = litryn_value_matrix_row(i);
        const size_t note =
            strlen("`` in `` takes ") + 2 * strlen(row->property) + strlen(row->expected) + 1;
        longest = note > longest ? note : longest;
    }
    CHECK(longest <= LITRYN_SCOPE_NOTE_BYTES);
    printf("PASS every option's note fits its %d bytes (the longest %zu)\n",
           LITRYN_SCOPE_NOTE_BYTES, longest);
    return true;
}

static bool word_byte(char c)
{
    return isalnum((unsigned char)c) || c == '-' || c == '_' || c == '.';
}

/* A document is read whatever of an option's value is not written yet or cannot be read: none of
 * it, a list or a record without what it needs or of such values alone, and each value the row
 * admits after every key that writes it and with each of its words left out. */
static bool read_while_typed(void)
{
    static const char *const unfinished[] = {
        "",    "(",     "(:1pt)",           "(,1pt)", "(x:)", "(x:\\nosuch)",    "[",
        "[,]", "[a.b]", "[\\nosuch,1in/0]", "\"",     "\\",   "\\tint(,amount:)"};
    size_t checks = 0;
    bool actual = false;
    for (size_t i = 0; i < litryn_value_matrix_count(); ++i)
    {
        const litryn_value_row *row = litryn_value_matrix_row(i);
        for (size_t u = 0; u < sizeof(unfinished) / sizeof(unfinished[0]); ++u)
        {
            CHECK(admitted(row, unfinished[u], &actual));
            ++checks;
        }
        for (size_t j = 0; j < LITRYN_VALUE_MATRIX_SAMPLES && row->accepted[j].spelling; ++j)
        {
            const char *spelling = row->accepted[j].spelling;
            const size_t length = strlen(spelling);
            char left[1024];
            for (size_t at = 1; at < length; ++at, ++checks)
            {
                (void)snprintf(left, sizeof(left), "%.*s", (int)at, spelling);
                CHECK(admitted(row, left, &actual));
            }
            for (size_t at = 0, past; at < length; at = past + 1)
            {
                for (past = at; past < length && word_byte(spelling[past]);)
                {
                    ++past;
                }
                if (past > at)
                {
                    (void)snprintf(left, sizeof(left), "%.*s%s", (int)at, spelling,
                                   spelling + past);
                    CHECK(admitted(row, left, &actual));
                    ++checks;
                }
            }
        }
    }
    printf("PASS a document is read while any value of it is still being typed (%zu texts)\n",
           checks);
    return true;
}

int main(int argc, char **argv)
{
    (void)realization_text;
    const bool write = argc == 4 && strcmp(argv[3], "--write") == 0;
    if (argc == 3 && strcmp(argv[2], "--words") == 0)
    {
        return words_complete(true) ? 0 : 1;
    }
    if (argc < 3 || (argc > 3 && !write))
    {
        fputs("usage: litryn_value_matrix_tests VALUE_MATRIX.md LANGUAGE.md [--write]\n", stderr);
        return 2;
    }
    if (!documented(argv[1], write) || !options_documented(argv[2], write) || !executable() ||
        !named_values() || !notes_fit() || !words_complete(false) || !words_beside_names() ||
        !defaults_proved() || !inheritance_proved() || !read_while_typed() || !records_merge() ||
        !diagnostics_name_expectation())
    {
        return 1;
    }
    puts("PASS normative value admission matrix");
    return 0;
}
