/* Drives every matrix row through the real graph builder and document resolver, then
 * compares the generated contract with docs/VALUE_MATRIX.md. Run with --write to
 * regenerate that section after an intended change. */
#include "command_fixture.h"
#include "document_config.h"
#include "document_policy.h"
#include "library.h"
#include "png_fixture.h"
#include "value_matrix.h"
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
    /* A project holding the files a probe locates: a PNG's header, a font's one byte. */
    litryn_library_bank *bank = NULL;
    CHECK(litryn_library_bank_create(litryn_allocator_system(), &bank) == LITRYN_OK);
    unsigned char png[PNG_FIXTURE_BYTES];
    const size_t png_length = png_fixture(8, 6, 0, 0, 2, png);
    CHECK(litryn_library_bank_supply_asset(bank, "f.png", png, png_length) == LITRYN_OK);
    CHECK(litryn_library_bank_supply_asset(bank, "f.ttf", "x", 1) == LITRYN_OK);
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
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, bank, &graph) == LITRYN_OK);
    bool accepted = graph.outcome == LITRYN_PUBLISHING_READY;
    if (accepted && row->stage == LITRYN_VALUE_EVALUATION)
    {
        litryn_document_request q = document_policy(f.source, f.authored, source_id);
        q.document.publishing = graph.result;
        q.document.story = 0;
        litryn_document_report r;
        CHECK(litryn_document_evaluate(litryn_allocator_system(), &q, &r) == LITRYN_OK);
        accepted = r.outcome == LITRYN_DOCUMENT_EVALUATED;
        litryn_document_destroy(r.result);
    }
    litryn_publishing_destroy(graph.result);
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
                        row->context, row->property,
                        litryn_value_kind_name((litryn_value_kind)kind), sample->spelling,
                        actual ? "admitted" : "refused", expected ? "admitted" : "refused");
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
         "than 100% is not available yet"},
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
        {"\\style(basic,objective:score-only,letter-spacing:(max:1%))\n\\document(style:basic)"
         "\nx",
         "these composition settings cannot combine"},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        fixture f;
        CHECK(create(&f, cases[i].source, 0));
        litryn_document_request q = document_policy(f.source, f.authored, source_id);
        litryn_document_report r;
        CHECK(litryn_document_evaluate(litryn_allocator_system(), &q, &r) == LITRYN_OK);
        char diagnostic[sizeof(r.diagnostic) + 1] = {0};
        memcpy(diagnostic, r.diagnostic, r.runtime.diagnostic_length);
        if (strstr(diagnostic, cases[i].message) == NULL)
            fprintf(stderr, "case %zu outcome %d: [%s]\n", i, r.outcome, diagnostic);
        CHECK(r.result == NULL && strstr(diagnostic, cases[i].message) != NULL);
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

static void render(litryn_vector *out)
{
    put(out, begin);
    put(out,
        "| Context | Property | Admits | Expected | Inherits | Basis | Refused at | Names |\n");
    put(out, "| --- | --- | --- | --- | --- | --- | --- | --- |\n");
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
            put(out, litryn_value_kind_name(row->accepted[j].kind));
        }
        put(out, " | ");
        put(out, row->expected);
        put(out, " | ");
        put(out, row->inherits);
        put(out, " | ");
        put(out, row->basis);
        put(out, " | ");
        put(out, row->stage == LITRYN_VALUE_GRAPH ? "graph" : "evaluation");
        put(out, " | ");
        put(out, !litryn_value_row_reads_names(row) ? "no" : "yes");
        put(out, " |\n");
    }
    put(out, end);
}

static bool documented(const char *path, bool write)
{
    FILE *file = fopen(path, "rb");
    CHECK(file != NULL);
    litryn_vector text, expected;
    CHECK(litryn_vector_init(&text, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    CHECK(litryn_vector_init(&expected, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    char chunk[4096];
    for (size_t n; (n = fread(chunk, 1, sizeof(chunk), file)) != 0;)
    {
        CHECK(litryn_vector_append(&text, chunk, n) == LITRYN_OK);
    }
    fclose(file);
    CHECK(litryn_vector_append(&text, "", 1) == LITRYN_OK);
    render(&expected);
    const char *from = strstr(text.data, begin);
    const char *to = from ? strstr(from, end) : NULL;
    CHECK(from != NULL && to != NULL);
    to += strlen(end);
    if (write)
    {
        file = fopen(path, "wb");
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

int main(int argc, char **argv)
{
    (void)realization_text;
    const bool write = argc == 3 && strcmp(argv[2], "--write") == 0;
    if (argc < 2 || (argc > 2 && !write))
    {
        fputs("usage: litryn_value_matrix_tests VALUE_MATRIX.md [--write]\n", stderr);
        return 2;
    }
    if (!documented(argv[1], write) || !executable() || !named_values() ||
        !diagnostics_name_expectation())
    {
        return 1;
    }
    puts("PASS normative value admission matrix");
    return 0;
}
