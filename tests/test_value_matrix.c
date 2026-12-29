/* Drives every matrix row through the real graph builder and document resolver, proves each
 * row's default against lowering, then compares the generated contract with docs/VALUE_MATRIX.md
 * and the options tables of docs/LANGUAGE.md. Run with --write to regenerate both after an
 * intended change. */
#include "command_fixture.h"
#include "command_names.h"
#include "content_realize.h"
#include "document_config.h"
#include "document_policy.h"
#include "document_problems.h"
#include "library.h"
#include "png_fixture.h"
#include "presentation_value.h"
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

typedef struct sample
{
    litryn_value_kind kind;
    const char *spelling;
} sample;

/* What proves a row, as src/value_matrix_rows.h says of each part. */
#define SAMPLES 11u

typedef struct proof
{
    const char *inherits;
    const char *basis;

    enum
    {
        GRAPH,
        EVALUATION
    } stage;

    const char *probe;
    sample accepted[SAMPLES + 1];     /* The last has no spelling. */
    const char *refused[SAMPLES + 1]; /* The last is NULL. */
} proof;

/* Every probe is a complete document: Content belongs to a paginate's text. */
#define STORY(content) "\\paginate(body){" content "}"
/* A named paragraph scope reaches the paragraph settings through a real story. */
#define PARAGRAPH(field) "\\style(s," field ":@)\n" STORY("\\block(s){x}")
#define PROPERTY(field) "\\style(s," field ":@)\n" STORY("\\format(s){x}")
#define COMPOSITION(prefix, field, suffix) \
    "\\style(basic, align:justify," prefix field ":@" suffix \
    ")\n\\document(style: basic)\n" STORY("x")
#define FRAME(field, others) \
    "\\story(t,through:[f]){x}\n" \
    "\\page(p,width:8in,height:9in){\n" \
    "\\frame(f," others field ":@)\n}"
#define PAGINATE(field, others) "\\paginate(body," others field ":@){x}"
#define DOCUMENT(field) "\\document(" field ":@)\n" STORY("x")
/* A part of a record that is one of its options' values. */
#define DOCUMENT_PART(field, part) "\\document(" field ":(" part ":@))\n" STORY("x")
#define FIGURE(field, others) STORY("\\figure{\\group(" others field ":@){\\image(\"f.png\")}}")
/* A figure's own options, around a sized picture. */
#define FIGURE_OWN(field) \
    STORY("\\figure(" field ":@){\\group(width:1in,height:1in){\\image(\"f.png\")}}")
/* A table's, a row's and a written cell's options (LANGUAGE §8), in a one-row table. */
#define TABLE(field) STORY("\\table(" field ":@){\\row{a | b}}")
#define TABLE_ROW(field) STORY("\\table{\\row(" field ":@){a | b}}")
#define CELL(field) STORY("\\table{\\row{\\cell(" field ":@){a} | b}}")

#define GROUP(field) \
    "\\let(lens:\\ellipse(width:1in,height:1in))\n" \
    "\\artwork(emblem){\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:(r:0,g:0,b:0))}\n" \
    "\\page(p,width:8in,height:9in){\n\\group(" field "){}\n}"
/* A fitted group needs content with an area. */
#define FITTED(field) \
    "\\page(p,width:8in,height:9in){\n\\group(" field "){\\rectangle(" \
    "x:0in,y:0in,width:1in,height:1in,fill:(r:0,g:0,b:0))}\n}"
#define IMAGE(fields) "\\page(p,width:8in,height:9in){\n\\image(\"f.png\"," fields ")\n}"
/* A declared outline drawn by writing its name as a command, and a geometry value's options. */
#define OUTLINE(fields) \
    "\\let(lens:\\ellipse(width:1in,height:1in))\n" \
    "\\page(p,width:8in,height:9in){\n\\lens(" fields ",fill:(r:0,g:0,b:0))\n}"
#define GEOMETRY(call) "\\let(o:" call ")\n\\page(p,width:8in,height:9in){\n\\o(fill:black)\n}"
/* A drawn shape (LANGUAGE §3): a rectangle with its box, or a line with its end. */
#define RECTANGLE(fields) "\\page(p,width:8in,height:9in){\n\\rectangle(" fields ")\n}"
#define LINE(fields) "\\page(p,width:8in,height:9in){\n\\line(x:0in,y:0in," fields ")\n}"
/* A path (LANGUAGE §3): its options, or one of its segments. */
#define PATH(fields) "\\page(p,width:8in,height:9in){\n\\path(" fields "){\\to(x:1in,y:1in)}\n}"
#define SEGMENTS(body) "\\page(p,width:8in,height:9in){\n\\path(fill:black){" body "}\n}"
#define OPERANDS "\\rectangle(width:1in,height:1in)\\ellipse(x:0.5in,width:1in,height:1in)"
#define USE(fields) \
    "\\artwork(emblem){\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:(r:0,g:0,b:0))}\n" \
    "\\page(p,width:8in,height:9in){\\emblem(" fields ")}"

/* LANGUAGE §6 resolution: an element's own options (a \format's or \block's, or a heading's,
 * list's, item's, caption's, quote's, title's, author's, cell's, link's or \verb's), its style:
 * through its bases,
 * its for: styles, then, for text, paragraph and composition properties alike, the nearest
 * enclosing element setting it, up to the document style. */
static const char *const inherit = "local (an element's own), named style chain, for: styles, "
                                   "nearest enclosing element, document";
/* What never inherits: the paragraph box, which a block draws round all of it, and the paragraph
 * properties of their element alone (LITRYN_PUBLISHING_PARAGRAPH_OWN). */
static const char *const never =
    "local (an element's own), named style chain, for: styles; never inherited";

#define S(kind, spelling) {LITRYN_VALUE_##kind, spelling},
#define REFUSED(...) {__VA_ARGS__, NULL}
#define ROW(context, property, means, expected, inherits, omitted, default_text, basis, stage, \
            probe, accepted, refused, words, names) \
    {inherits, basis, stage, probe, {accepted{0}}, refused},
static const proof proofs[] = {
#include "value_matrix_rows.h"
};
#undef ROW
#undef REFUSED
#undef S

static const proof *proof_of(const litryn_value_row *row)
{
    return &proofs[row - litryn_value_matrix_row(0)];
}

static const sample defaults[LITRYN_VALUE_KIND_COUNT] = {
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
    [LITRYN_VALUE_LIST] = {LITRYN_VALUE_LIST, "[1]"},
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
        [LITRYN_VALUE_LIST] = "List",
        [LITRYN_VALUE_CONTENT] = "Content",
        [LITRYN_VALUE_GEOMETRY] = "geometry call"};
    return kind >= 0 && kind < LITRYN_VALUE_KIND_COUNT ? names[kind] : "";
}

/* A project holding the files a probe locates: a PNG's header, a font's one byte, a library, and a
 * printing profile's header. Every document stands in it. */
static litryn_library_bank *bank;

static bool supply_project(void)
{
    CHECK(litryn_library_bank_create(litryn_allocator_system(), &bank) == LITRYN_OK);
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
    static const char library[] = "\\let(ink:black)\n";
    CHECK(litryn_library_bank_supply(bank, "l.litryn", library, sizeof(library) - 1) == LITRYN_OK);
    unsigned char profile[128] = {0, 0, 0, 128};
    memcpy(profile + 16, "CMYK", 4);
    memcpy(profile + 36, "acsp", 4);
    CHECK(litryn_library_bank_supply_asset(bank, "f.icc", profile, sizeof(profile)) == LITRYN_OK);
    return true;
}

/* A document's graph over that project, as every host builds it: of the book its files make. One
 * whose files make no book has none, and *graph says why. */
static bool built(const fixture *f, litryn_allocator allocator, litryn_library_book *book,
                  litryn_publishing_report *graph)
{
    return litryn_library_book_compose(allocator, f->source, f->syntax, source_id, f->authored,
                                       bank, NULL, NULL, book, graph) == LITRYN_OK &&
           (graph->outcome != LITRYN_PUBLISHING_READY ||
            litryn_publishing_build_libraries(allocator, f->source, source_id,
                                              book->authored ? book->authored : f->authored, NULL,
                                              bank, graph) == LITRYN_OK);
}

static litryn_result count_problem(void *user, const litryn_document_problem *problem)
{
    (void)problem;
    ++*(size_t *)user;
    return LITRYN_OK;
}

/* Whether a document has no problem, by the real route: its graph is built, as every host does,
 * and with `evaluate` each of its texts is then resolved and realized. A value that stands in, or
 * is left out with its option, is a problem (LANGUAGE "Problems and their stand-ins"). */
static bool source_admitted(const char *source, bool evaluate, bool *out)
{
    const litryn_allocator allocator = litryn_allocator_system();
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_library_book book;
    litryn_publishing_report graph;
    const bool read = built(&f, allocator, &book, &graph);
    if (!read)
    {
        fprintf(stderr, "not read: %s\n", source);
    }
    CHECK(read);
    const litryn_authored_result *authored = book.authored ? book.authored : f.authored;
    size_t problems =
        litryn_syntax_tree_diagnostic_count(f.syntax) + (graph.outcome != LITRYN_PUBLISHING_READY);
    CHECK(problems ||
          litryn_document_problems(graph.result, authored, count_problem, &problems) == LITRYN_OK);
    litryn_vector texts;
    CHECK(litryn_vector_init(&texts, allocator, sizeof(size_t), _Alignof(size_t)) == LITRYN_OK);
    CHECK(problems || !evaluate || litryn_document_texts(graph.result, &texts) == LITRYN_OK);
    const size_t *stories = texts.data;
    for (size_t i = 0; !problems && i < texts.length; ++i)
    {
        litryn_document_request q = document_policy(f.source, authored, source_id);
        q.document.publishing = graph.result;
        q.document.story = stories[i];
        const litryn_content_document_context document = q.document;
        litryn_document_report r;
        CHECK(litryn_document_text_problems(allocator, &q, &document, &r, count_problem,
                                            &problems) == LITRYN_OK);
        problems += r.outcome != LITRYN_DOCUMENT_EVALUATED ||
                    litryn_document_problem_count(r.result) || litryn_document_left_out(r.result);
        litryn_document_evaluation_release(&r);
    }
    litryn_vector_destroy(&texts);
    litryn_publishing_report_destroy(&graph);
    litryn_library_book_destroy(&book);
    destroy(&f);
    *out = !problems;
    return true;
}

/* Admission of a value in `probe`, where the row refuses. */
static bool admitted_in(const litryn_value_row *row, const char *probe, const char *value,
                        bool *out)
{
    char source[4096];
    const char *hole = strchr(probe, '@');
    CHECK(hole != NULL);
    CHECK(snprintf(source, sizeof(source), "%.*s%s%s", (int)(hole - probe), probe, value,
                   hole + 1) < (int)sizeof(source));
    return source_admitted(source, proof_of(row)->stage == EVALUATION, out);
}

/* Admission of a value in the row's probe. */
static bool admitted(const litryn_value_row *row, const char *value, bool *out)
{
    return admitted_in(row, proof_of(row)->probe, value, out);
}

static bool row_admits(const litryn_value_row *row, litryn_value_kind kind, const char **spelling)
{
    *spelling = defaults[kind].spelling;
    for (const sample *s = proof_of(row)->accepted; s->spelling; ++s)
    {
        if (s->kind == kind)
        {
            *spelling = s->spelling;
            break;
        }
    }
    return row->kinds >> kind & 1u;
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
            const char *spelling;
            const bool expected = row_admits(row, (litryn_value_kind)kind, &spelling);
            bool actual = false;
            CHECK(admitted(row, spelling, &actual));
            ++checks;
            if (actual != expected)
            {
                fprintf(stderr, "%s `%s`: %s `%s` is %s by the resolver, %s by the matrix\n",
                        row->context, row->property, kind_name((litryn_value_kind)kind), spelling,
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
        for (const char *const *refused = proof_of(row)->refused; *refused; ++refused)
        {
            bool actual = false;
            CHECK(admitted(row, *refused, &actual));
            ++checks;
            if (actual)
            {
                fprintf(stderr, "%s `%s`: out-of-range `%s` is admitted by the resolver\n",
                        row->context, row->property, *refused);
                consistent = false;
            }
        }
    }
    CHECK(consistent);
    printf("PASS value matrix: %zu rows and %zu admission checks through the real resolvers\n",
           litryn_value_matrix_count(), checks);
    return true;
}

/* What a row may name (litryn_value_row.names) and the declarations of one, called `named`, that
 * are tried before its probe; a style of objects is not one of text. A `lone` one leaves a probe
 * that has its own like it with a problem, so that only being admitted shows anything, and a
 * sample of the row's names one too. */
static const struct
{
    const char *thing;
    const char *declared;
    bool lone;
} things[] = {
    {"colour", "\\let(named:(r:1,g:2,b:3))\n", false},
    {"colour", "\\let(named:(c:0%,m:60%,y:80%,k:0%))\n", false},
    {"gradient", "\\let(named:\\linear-gradient([black,white]))\n", false},
    {"line", "\\let(named:(paint:black,width:1pt))\n", false},
    {"outline", "\\let(named:\\ellipse(width:1in,height:1in))\n", false},
    {"record", "\\let(named:(top:1pt))\n", false},
    {"record", "\\let(named:(top:black))\n", false},
    {"record", "\\let(named:(top-left:1pt))\n", false},
    {"record", "\\let(named:(x:1mm,y:1mm))\n", false},
    {"record", "\\let(named:(min:90%))\n", false},
    {"record", "\\let(named:(at:1in,align:end))\n", false},
    {"record", "\\let(named:(first:[]))\n", false},
    {"list", "\\let(named:[1fr])\n", false},
    {"list", "\\let(named:[3pt,2pt])\n", false},
    {"list", "\\let(named:[black,white])\n", false},
    {"list", "\\let(named:[1in,2in])\n", false},
    {"string", "\\let(named:\"en\")\n", false}, /* No option reads one by its name. */
    {"style", "\\style(named,italic:true)\n", false},
    {"style", "\\style(named,fill:black)\n", false},
    {"artwork",
     "\\artwork(named){\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:(r:0,g:0,b:0))}\n", false},
    {"layer", "\\document(layers:[named,other],default-layer:other)\n", true},
    {"story", "\\paginate(named){x}\n", false},
    {"page", "\\page(named,width:1in,height:1in){}\n", false},
    {"frame",
     "\\page(sheet,width:1in,height:1in){\\frame(named,x:0in,y:0in,width:1in,height:1in){x}}\n",
     true},
};

/* What only the row's own samples name: it stands in the same call, or a String names it. */
static const char *const things_sampled[] = {"input",        "place",       "family",
                                             "image file",   "font file",   "library file",
                                             "chapter file", "profile file"};

/* A call of each command as a value: its name alone, and these. */
static const struct
{
    const char *command, *call;
} calls_written[] = {
    {"tint", "\\tint(black,amount:50%)"},
    {"linear-gradient", "\\linear-gradient([black,white])"},
    {"radial-gradient", "\\radial-gradient([black,white])"},
    {"rectangle", "\\rectangle(width:1in,height:1in)"},
    {"ellipse", "\\ellipse(width:1in,height:1in)"},
    {"path", "\\path{\\move(x:0in,y:0in) \\to(x:3in,y:0in) \\to(x:3in,y:3in) \\close}"},
    {"union", "\\union{" OPERANDS "}"},
    {"intersect", "\\intersect{" OPERANDS "}"},
    {"subtract", "\\subtract{" OPERANDS "}"},
    {"group", "\\group{\\rectangle(width:1in,height:1in,fill:black)}"},
    {"choice", "\\choice([one,other])"},
    {"heading", "\\heading(level:1)"},
};

/* Where a `\\ref` takes a kind of heading and `\\title`: in a text that pages repeat. */
#define RUNNING_HEAD \
    "\\style(for:\\heading,numbering:\"{n}\")\n" \
    "\\artwork(head){\\frame(x:1in,y:0.2in,width:4in,height:0.3in){\\ref(@)}}\n" \
    "\\paginate(body,decorations:head){\\heading(h,level:1){x}}"

/* Admission of a value in `probe`, by itself or as the first entry of a list. A list that is given
 * a name is read where the name is. */
static bool entry_admitted(const litryn_value_row *row, const char *probe, const char *value,
                           bool *out)
{
    CHECK(admitted_in(row, probe, value, out));
    if (litryn_value_row_in(row, "value"))
    {
        return true;
    }
    for (const sample *s = proof_of(row)->accepted; !*out && s->spelling; ++s)
    {
        if (s->kind != LITRYN_VALUE_LIST || s->spelling[1] == ']')
        {
            continue;
        }
        char list[512];
        size_t first = 1;
        for (size_t depth = 0; depth || !strchr(",]", s->spelling[first]); ++first)
        {
            depth += strchr("([", s->spelling[first]) != NULL;
            depth -= strchr(")]", s->spelling[first]) != NULL;
        }
        CHECK((size_t)snprintf(list, sizeof(list), "[%s%s", value, s->spelling + first) <
              sizeof(list));
        CHECK(admitted_in(row, probe, list, out));
    }
    return true;
}

/* Whether the row takes a call of `command`, in one of its forms. */
static bool call_admitted(const litryn_value_row *row, const char *command, bool *out)
{
    const char *const probes[] = {
        proof_of(row)->probe,
        litryn_value_row_in(row, "ref") && !strcmp(row->property, "target") ? RUNNING_HEAD : NULL};
    char name[LITRYN_COMMAND_NAME_BYTES + 1];
    (void)snprintf(name, sizeof(name), "\\%s", command);
    *out = false;
    for (size_t p = 0; p < 2 && probes[p] && !*out; ++p)
    {
        CHECK(entry_admitted(row, probes[p], name, out));
        for (size_t n = 0; n < sizeof(calls_written) / sizeof(calls_written[0]) && !*out; ++n)
        {
            if (!strcmp(calls_written[n].command, command))
            {
                CHECK(entry_admitted(row, probes[p], calls_written[n].call, out));
            }
        }
    }
    return true;
}

/* The row's value may be a call of what its `names` say, and of no other command. */
static bool called_values(void)
{
    size_t checks = 0;
    size_t taken = 0;
    bool consistent = true;
    for (size_t i = 0; i < litryn_value_matrix_count(); ++i)
    {
        const litryn_value_row *row = litryn_value_matrix_row(i);
        const litryn_built_in_command *command;
        for (size_t k = 0; (command = litryn_command_at(k)); ++k)
        {
            bool actual = false;
            CHECK(call_admitted(row, command->name, &actual));
            const bool expected = litryn_value_row_calls(row, command);
            ++checks;
            taken += actual;
            if (actual != expected)
            {
                fprintf(stderr, "%s `%s`: `\\%s` is %s, and the matrix says %s\n", row->context,
                        row->property, command->name, actual ? "admitted" : "refused",
                        expected ? "admitted" : "refused");
                consistent = false;
            }
        }
        /* And of what is called only there, as `\\header` is. */
        size_t at = 0;
        size_t length = 0;
        for (const char *name; (name = litryn_value_name_next(row->names, &at, &length));)
        {
            char call[LITRYN_COMMAND_NAME_BYTES + 1];
            bool actual = true;
            (void)snprintf(call, sizeof(call), "%.*s", (int)length - 1, name + 1);
            if (name[0] == '\\' &&
                !litryn_command_find((const unsigned char *)name + 1, length - 1))
            {
                CHECK(call_admitted(row, call, &actual));
                ++checks;
                taken += actual;
            }
            if (!actual)
            {
                fprintf(stderr, "%s `%s`: `\\%s` is refused, and the matrix says admitted\n",
                        row->context, row->property, call);
                consistent = false;
            }
        }
    }
    CHECK(consistent);
    printf("PASS every row takes a call of the commands it says and of no other (%zu taken of "
           "%zu)\n",
           taken, checks);
    return true;
}

/* Whether the row admits `named` after its declaration. */
static bool name_admitted(const litryn_value_row *row, const char *declared, bool *out)
{
    char probe[2048];
    CHECK((size_t)snprintf(probe, sizeof(probe), "%s%s", declared, proof_of(row)->probe) <
          sizeof(probe));
    return entry_admitted(row, probe, "named", out);
}

static bool name_agrees(const litryn_value_row *row, const char *thing, const char *declared,
                        bool actual, bool *consistent)
{
    const bool expected = litryn_value_row_names(row, thing);
    if (actual != expected)
    {
        fprintf(stderr, "%s `%s`: the name of a %s, `%.*s`, is %s, and the matrix says %s\n",
                row->context, row->property, thing, (int)strcspn(declared, "\n"), declared,
                actual ? "admitted" : "refused", expected ? "admitted" : "refused");
        *consistent = false;
    }
    return actual;
}

/* Each number the row's samples write, through a name: admitted exactly as written, or refused by
 * a row that reads none. */
static bool named_numbers(const litryn_value_row *row, size_t *read, bool *consistent)
{
    for (const sample *s = proof_of(row)->accepted; s->spelling; ++s)
    {
        if (s->kind < LITRYN_VALUE_INTEGER || s->kind > LITRYN_VALUE_ANGLE)
        {
            continue;
        }
        char declared[256];
        CHECK((size_t)snprintf(declared, sizeof(declared), "\\let(named:%s)\n", s->spelling) <
              sizeof(declared));
        bool actual = false;
        CHECK(name_admitted(row, declared, &actual));
        *read += name_agrees(row, "number", declared, actual, consistent);
    }
    return true;
}

/* Whether the row's `names` are all known things, and those its samples alone can name are named
 * by one: a word of its own names nothing. */
static bool names_known(const litryn_value_row *row)
{
    size_t at = 0;
    size_t length = 0;
    for (const char *name; (name = litryn_value_name_next(row->names, &at, &length));)
    {
        bool known = name[0] == '\\' || (length == 6 && !memcmp(name, "number", 6));
        bool sampled = false;
        for (size_t k = 0; k < sizeof(things) / sizeof(things[0]); ++k)
        {
            const bool this_one =
                strlen(things[k].thing) == length && !memcmp(things[k].thing, name, length);
            known = known || this_one;
            sampled = sampled || (this_one && things[k].lone);
        }
        for (size_t k = 0; k < sizeof(things_sampled) / sizeof(things_sampled[0]); ++k)
        {
            sampled = sampled || (strlen(things_sampled[k]) == length &&
                                  !memcmp(things_sampled[k], name, length));
        }
        bool named = !sampled;
        for (const sample *s = proof_of(row)->accepted; !named && s->spelling; ++s)
        {
            named = s->kind == LITRYN_VALUE_STRING || s->kind == LITRYN_VALUE_LIST ||
                    (s->kind == LITRYN_VALUE_SYMBOL &&
                     (!strcmp(row->words, "*") || !litryn_value_row_word(row, s->spelling)));
        }
        if (!(known || sampled) || !named)
        {
            fprintf(stderr, "%s `%s` names `%.*s`, which %s\n", row->context, row->property,
                    (int)length, name, named ? "is nothing" : "no sample of it does");
            return false;
        }
    }
    return true;
}

/* A name stands for what it names wherever the row says so, and only there: every row is given
 * the name of everything there is. A row that admits a name declared nowhere, as an element's own
 * id does, shows nothing so; nor is a second `\document` one that may stand. */
static bool named_values(void)
{
    size_t checks = 0;
    size_t read = 0;
    bool consistent = true;
    for (size_t i = 0; i < litryn_value_matrix_count(); ++i)
    {
        const litryn_value_row *row = litryn_value_matrix_row(i);
        consistent = names_known(row) && consistent;
        bool any = false;
        CHECK(name_admitted(row, "", &any));
        if (any)
        {
            continue;
        }
        CHECK(named_numbers(row, &read, &consistent));
        for (size_t k = 0; k < sizeof(things) / sizeof(things[0]); ++k)
        {
            const char *thing = things[k].thing;
            const char *declared = things[k].declared;
            const bool lone = things[k].lone;
            bool actual = false;
            CHECK(name_admitted(row, declared, &actual));
            while (k + 1 < sizeof(things) / sizeof(things[0]) &&
                   !strcmp(things[k + 1].thing, thing))
            {
                bool other = false;
                CHECK(name_admitted(row, things[++k].declared, &other));
                actual = actual || other;
            }
            ++checks;
            if (actual || !lone)
            {
                read += name_agrees(row, thing, declared, actual, &consistent);
            }
        }
    }
    CHECK(consistent);
    printf("PASS every row reads the names of what it says and of nothing else (%zu read, %zu "
           "things tried)\n",
           read, checks);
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

/* Values some rows admit only in a context their probe lacks: sides need a binding, a grid
 * columns, arrowheads an open path. One is admitted where either probe admits it. */
static const struct
{
    const char *context, *property, *probe;
} more_contexts[] = {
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
    {"path", "stroke", PATH("stroke:@")},
};

static bool admitted_anywhere(const litryn_value_row *row, const char *value, bool *out)
{
    CHECK(entry_admitted(row, proof_of(row)->probe, value, out));
    for (size_t i = 0; !*out && i < sizeof(more_contexts) / sizeof(more_contexts[0]); ++i)
    {
        if (litryn_value_row_in(row, more_contexts[i].context) &&
            !strcmp(more_contexts[i].property, row->property))
        {
            CHECK(admitted_in(row, more_contexts[i].probe, value, out));
        }
    }
    return true;
}

/* Every word a row lists or LANGUAGE gives, each once. */
static size_t all_words(char (*out)[32], size_t capacity)
{
    size_t count = 0;
    const size_t given = sizeof(vocabulary) / sizeof(vocabulary[0]);
    for (size_t i = 0; i < litryn_value_matrix_count() + given; ++i)
    {
        const char *list = i < litryn_value_matrix_count()
                               ? litryn_value_matrix_row(i)->words
                               : vocabulary[i - litryn_value_matrix_count()];
        size_t at = 0;
        size_t length = 0;
        for (const char *name; (name = litryn_value_name_next(list, &at, &length));)
        {
            char word[32];
            if (count == capacity || length >= sizeof(word))
            {
                abort();
            }
            snprintf(word, sizeof(word), "%.*s", (int)length, name);
            size_t k = 0;
            while (k < count && strcmp(out[k], word))
            {
                ++k;
            }
            if (k == count && strcmp(word, "*"))
            {
                strcpy(out[count++], word);
            }
        }
    }
    return count;
}

/* Each row's words are complete and exact through its real resolver: every word it lists is
 * admitted, and every other word any row lists or LANGUAGE gives is refused, unless its words
 * are open. They decide where a `\let` named like a word is an error (LANGUAGE §12 "Names"). */
static bool words_complete(bool discover)
{
    static char words[512][32];
    const size_t count = all_words(words, sizeof(words) / sizeof(words[0]));
    size_t checks = 0;
    bool consistent = true;
    for (size_t i = 0; i < litryn_value_matrix_count(); ++i)
    {
        const litryn_value_row *row = litryn_value_matrix_row(i);
        const bool open = !strcmp(row->words, "*");
        const bool symbol = row->kinds >> LITRYN_VALUE_SYMBOL & 1u;
        if (!symbol && !(row->kinds >> LITRYN_VALUE_LIST & 1u))
        {
            if (row->words[0])
            {
                fprintf(stderr, "%s `%s` lists words but admits no Symbol\n", row->context,
                        row->property);
                consistent = false;
            }
            continue;
        }
        if (symbol && !row->words[0] && !row->names[0])
        {
            fprintf(stderr,
                    "%s `%s` admits a Symbol and says neither its words nor what it names\n",
                    row->context, row->property);
            consistent = false;
        }
        if (discover)
        {
            printf("%s `%s`:", row->context, row->property);
        }
        for (size_t k = 0; k < count; ++k)
        {
            bool actual = false;
            CHECK(admitted_anywhere(row, words[k], &actual));
            ++checks;
            const bool expected = litryn_value_row_word(row, words[k]);
            if (discover && actual)
            {
                printf(" %s", words[k]);
            }
            if (actual != expected && !(open && !actual))
            {
                if (!discover)
                {
                    fprintf(stderr,
                            "%s `%s`: the word `%s` is %s by the resolver, %s by its words\n",
                            row->context, row->property, words[k], actual ? "admitted" : "refused",
                            expected ? "listed" : "unlisted");
                }
                consistent = false;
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

static void put_bytes(litryn_vector *out, const char *text, size_t length)
{
    if (litryn_vector_append(out, text, length) != LITRYN_OK)
    {
        abort();
    }
}

static void put(litryn_vector *out, const char *text)
{
    put_bytes(out, text, strlen(text));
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
    put(out, proof_of(row)->basis[0] ? proof_of(row)->basis : "—");
}

/* The length of the first of a row's contexts: the one its options table is written for. */
static size_t home(const litryn_value_row *row)
{
    return strcspn(row->context, ",");
}

/* The first row whose first context this is, or the matrix's count when none is. */
static size_t context_row(const char *context, size_t length)
{
    size_t i = 0;
    while (i < litryn_value_matrix_count() &&
           (home(litryn_value_matrix_row(i)) != length ||
            memcmp(litryn_value_matrix_row(i)->context, context, length) != 0))
    {
        ++i;
    }
    return i;
}

/* The commands that take every option of a context that is no command's own (`text`), each such
 * context a row: a command takes one when it takes some row of it that does not name the command.
 */
static void put_shared(litryn_vector *out)
{
    put(out, "\nThe options of these contexts are several commands':\n\n"
             "| Context | Options of |\n| --- | --- |\n");
    for (size_t i = 0; i < litryn_value_matrix_count(); ++i)
    {
        const char *context = litryn_value_matrix_row(i)->context;
        const size_t length = home(litryn_value_matrix_row(i));
        if (context_row(context, length) != i ||
            litryn_command_subject((const unsigned char *)context, length))
        {
            continue;
        }
        size_t found = 0;
        const litryn_built_in_command *command;
        for (size_t c = 0; (command = litryn_command_at(c)); ++c)
        {
            bool takes = false;
            for (size_t k = i; !takes && k < litryn_value_matrix_count(); ++k)
            {
                const litryn_value_row *row = litryn_value_matrix_row(k);
                takes = home(row) == length && !memcmp(row->context, context, length) &&
                        !litryn_value_row_in(row, command->name) &&
                        litryn_command_option(command->name, command->length, row->property) == row;
            }
            if (!takes)
            {
                continue;
            }
            put(out, found ? ", `\\" : "| ");
            if (!found++)
            {
                put_bytes(out, context, length);
                put(out, " | `\\");
            }
            put(out, command->name);
            put(out, "`");
        }
        put(out, found ? " |\n" : "");
    }
}

/* The options whose record holds parts others hold too, but for a colour's. */
static void put_records(litryn_vector *out)
{
    put(out, "\nThe parts in a record of these options are those of `a line` and `an edge` named "
             "here, besides the ones with rows of their own; one that may be a colour holds a "
             "colour's too:\n\n"
             "| Context | Property | Parts |\n| --- | --- | --- |\n");
    for (size_t i = 0; i < litryn_value_matrix_count(); ++i)
    {
        const litryn_value_row *row = litryn_value_matrix_row(i);
        const char *before = NULL;
        size_t at = 0;
        for (const litryn_value_row *part; (part = litryn_value_part_next(row, &at));)
        {
            if (litryn_value_row_in(part, "a colour"))
            {
                continue;
            }
            if (!before)
            {
                put(out, "| ");
                put(out, row->context);
                put(out, " | `");
                put(out, row->property);
                before = "` | `";
            }
            put(out, before);
            put(out, part->property);
            before = "`, `";
        }
        put(out, before ? "` |\n" : "");
    }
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
             "the row admits none. Refuses is samples of what it does not admit. Names is what "
             "a declared name, or a String, written there may name.\n\n");
    put(out, "| Context | Property | Admits | Expected | Refuses | Inherits | Default | Basis | "
             "Refused at | Names |\n");
    put(out, "| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |\n");
    for (size_t i = 0; i < litryn_value_matrix_count(); ++i)
    {
        const litryn_value_row *row = litryn_value_matrix_row(i);
        put(out, "| ");
        put(out, row->context);
        put(out, " | `");
        put(out, row->property);
        put(out, "` | ");
        const char *before = "";
        for (int kind = 0; kind < LITRYN_VALUE_KIND_COUNT; ++kind)
        {
            if (row->kinds >> kind & 1u)
            {
                put(out, before);
                put(out, kind_name((litryn_value_kind)kind));
                before = ", ";
            }
        }
        put(out, " | ");
        put(out, row->expected);
        put(out, " | ");
        for (size_t j = 0; proof_of(row)->refused[j]; ++j)
        {
            put(out, j ? ", `" : "`");
            put(out, proof_of(row)->refused[j]);
            put(out, "`");
        }
        put(out, " | ");
        put(out, proof_of(row)->inherits);
        put(out, " | ");
        put_default(out, row);
        put(out, " | ");
        put_basis(out, row);
        put(out, " | ");
        put(out, proof_of(row)->stage == GRAPH ? "graph" : "evaluation");
        put(out, " | ");
        put(out, row->names[0] ? row->names : "—");
        put(out, " |\n");
    }
    put_shared(out);
    put_records(out);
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

/* Whether a region's list names the first of a row's contexts. */
static bool names_home(const options_region *region, const litryn_value_row *row)
{
    const char *context = row->context;
    const size_t n = home(row);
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

/* A row's further contexts, after what it takes: "; also on `\\ellipse` and a declared outline". */
static void put_others(litryn_vector *out, const litryn_value_row *row)
{
    const char *at = row->context + home(row);
    for (const char *before = "; also on "; *at; before = strchr(at, ',') ? ", " : " and ")
    {
        char name[64];
        at += 2;
        const size_t n = strcspn(at, ",");
        if (n >= sizeof(name))
        {
            abort();
        }
        memcpy(name, at, n);
        name[n] = 0;
        at += n;
        const bool command = litryn_command_subject((const unsigned char *)name, n) != NULL;
        put(out, before);
        put(out, command ? "`\\" : strchr("aeiou", *name) ? "an " : "a ");
        put(out, name);
        put(out, command ? "`" : "");
    }
}

/* One row per matrix row whose first context is one of the region's, in the matrix's order; a
 * region of several contexts names each row's. */
static void render_options(litryn_vector *out, const options_region *region)
{
    const bool several = memchr(region->list, ',', region->length) != NULL;
    put(out, several ? "| Context | Option | Meaning | Takes | Default | Basis | Inherits |\n"
                       "| --- | --- | --- | --- | --- | --- | --- |\n"
                     : "| Option | Meaning | Takes | Default | Basis | Inherits |\n"
                       "| --- | --- | --- | --- | --- | --- |\n");
    for (size_t i = 0; i < litryn_value_matrix_count(); ++i)
    {
        const litryn_value_row *row = litryn_value_matrix_row(i);
        if (!names_home(region, row))
        {
            continue;
        }
        put(out, "| ");
        if (several)
        {
            put_bytes(out, row->context, home(row));
            put(out, " | ");
        }
        put(out, "`");
        put(out, row->property);
        put(out, "` | ");
        put(out, row->means);
        put(out, " | ");
        put(out, row->expected);
        put_others(out, row);
        put(out, " | ");
        put_default(out, row);
        put(out, " | ");
        put_basis(out, row);
        put(out, " | ");
        put(out, proof_of(row)->inherits);
        put(out, " |\n");
    }
}

/* Each options region of LANGUAGE holds its contexts' generated table, every context it names is
 * the first of some row's, and every such context has exactly one region. */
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
        const litryn_value_row *row = litryn_value_matrix_row(i);
        if (context_row(row->context, home(row)) != i)
        {
            continue;
        }
        size_t homes = 0;
        bool ignored = false;
        for (const char *scan = text.data; next_region(&scan, &region, &ignored);)
        {
            homes += names_home(&region, row);
        }
        if (homes != 1)
        {
            fprintf(stderr, "%s: the matrix's context `%.*s` is in %zu options regions, not one\n",
                    path, (int)home(row), row->context, homes);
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
    CHECK(snprintf(probe, sizeof(probe), "%s%s", prefix, proof_of(row)->probe) <
          (int)sizeof(probe));
    CHECK(entry_admitted(row, probe, word, out));
    for (size_t i = 0; !*out && i < sizeof(more_contexts) / sizeof(more_contexts[0]); ++i)
    {
        if (litryn_value_row_in(row, more_contexts[i].context) &&
            !strcmp(more_contexts[i].property, row->property))
        {
            CHECK(snprintf(probe, sizeof(probe), "%s%s", prefix, more_contexts[i].probe) <
                  (int)sizeof(probe));
            CHECK(entry_admitted(row, probe, word, out));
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
        size_t at = 0;
        size_t length = 0;
        for (const char *name;
             strcmp(row->words, "*") && (name = litryn_value_name_next(row->words, &at, &length));)
        {
            char word[32];
            CHECK(snprintf(word, sizeof(word), "%.*s", (int)length, name) < (int)sizeof(word));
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
            const bool command = litryn_command_find((const unsigned char *)word, strlen(word));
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
    litryn_library_book book;
    litryn_publishing_report graph;
    CHECK(built(&f, allocator, &book, &graph));
    CHECK(litryn_vector_init(&out->digest, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    litryn_publishing_view view = {0};
    out->admitted = graph.outcome == LITRYN_PUBLISHING_READY &&
                    litryn_publishing_get(graph.result, &view) == LITRYN_OK && !view.problem_count;
    if (out->admitted)
    {
        digest_graph(&out->digest, &view);
        digest_semantics(&out->digest, litryn_publishing_semantics(graph.result));
    }
    if (out->admitted && view.single_story_count)
    {
        litryn_document_request q =
            litryn_preview_policy(f.source, book.authored ? book.authored : f.authored);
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
    litryn_library_book_destroy(&book);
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
    {"rectangle", "stroke.right",
     "\\page(p,width:8in,height:9in){\n\\rectangle(x:0in,y:0in,width:1in,height:1in,stroke:("
     "top:black,right:@))\n}"},
    {"rectangle", "stroke.bottom",
     "\\page(p,width:8in,height:9in){\n\\rectangle(x:0in,y:0in,width:1in,height:1in,stroke:("
     "top:black,bottom:@))\n}"},
    {"rectangle", "stroke.left",
     "\\page(p,width:8in,height:9in){\n\\rectangle(x:0in,y:0in,width:1in,height:1in,stroke:("
     "top:black,left:@))\n}"},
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
    {"document", "layers", "\\document(title:\"x\",layers:@)\n\\paginate(body){x}"},
    {"style", "name", "\\style(@,for:\\quote,font-size:12pt)\n\\paginate(body){\\quote{x}}"},
    {"style", "for", "\\style(s,for:@,font-size:12pt)\n\\paginate(body){\\format(s){x}}"},
};

static const char *default_probe(const litryn_value_row *row)
{
    for (size_t i = 0; i < sizeof(default_contexts) / sizeof(default_contexts[0]); ++i)
    {
        if (litryn_value_row_in(row, default_contexts[i].context) &&
            !strcmp(default_contexts[i].property, row->property))
        {
            return default_contexts[i].probe;
        }
    }
    return proof_of(row)->probe;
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
        else if (d->kind == LITRYN_VALUE_DEFAULT_INHERITED &&
                 !strcmp(proof_of(row)->inherits, "no"))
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
 * reads it, and `\\document`, the root they inherit from, takes those alone, which
 * taken_everywhere proves of each. A part of a record (`word-spacing.min`) is its whole's. */
static bool inheritance_proved(void)
{
    static const char *const contexts[] = {"text",        "named text",      "paragraph",
                                           "composition", "paragraph's own", "paragraph box"};
    size_t taken = 0;
    size_t refused = 0;
    bool consistent = true;
    for (size_t i = 0; i < litryn_value_matrix_count(); ++i)
    {
        const litryn_value_row *row = litryn_value_matrix_row(i);
        size_t context = 0;
        while (context < sizeof(contexts) / sizeof(*contexts) &&
               !litryn_value_row_in(row, contexts[context]))
        {
            ++context;
        }
        if (context == sizeof(contexts) / sizeof(*contexts) || strchr(row->property, '.'))
        {
            continue;
        }
        const char *says = proof_of(row)->inherits;
        const bool inherits = litryn_publishing_property_inherits(row->property);
        const bool takes =
            litryn_command_option("document", strlen("document"), row->property) != NULL;
        if (!strstr(says, inherits ? "nearest enclosing element, document" : "; never inherited") ||
            takes != inherits)
        {
            fprintf(stderr, "%s `%s`: %s, its row says `%s`, and \\document %s it\n", row->context,
                    row->property, inherits ? "it inherits" : "it never inherits", says,
                    takes ? "takes" : "refuses");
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

#define ON_PAGE(call) "\\page(p,width:8in,height:9in){\n" call "\n}"
#define IN_TEXT(call) "\\paginate(body){x\n\n" call "\n\ny}"
#define BOX "\\rectangle(x:0in,y:0in,width:1in,height:1in)"
#define PAINTED(paint) ON_PAGE("\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:" paint ")")

/* A call of each built-in command, and of what a declared name draws, `@` where an option is
 * written beside what the call needs: on a page and in a text where both hold it, which take
 * options of their own. One without `@` takes no parentheses. */
static const struct
{
    const char *context, *call;
} calls[] = {
    {"document", "\\document(binding:left,@)\n\\paginate(body){x}"},
    {"let", "\\let(v:1pt)"},
    {"style", "\\style(own,@)\n\\paginate(body){\\block(own){x}}"},
    {"style",
     "\\style(own,@)\n" ON_PAGE("\\rectangle(x:0in,y:0in,width:1in,height:1in,style:own)")},
    {"style", "\\style(own,@)\n" ON_PAGE("\\frame(x:0in,y:0in,width:1in,height:1in,style:own){x}")},
    {"style", "\\style(own,@)\n" ON_PAGE("\\group(style:own){" BOX "}")},
    {"style", "\\style(for:\\heading,@)\n\\paginate(body){\\heading{x}}"},
    {"font", "\\font(family:\"House Serif\",file:\"f.ttf\",@)"},
    {"use", "\\use(house,@)"},
    {"artwork", "\\artwork(art,@){" BOX "}\n" ON_PAGE("\\art(x:0in,y:0in)")},
    {"body", "\\artwork(art){\\frame(x:0in,y:0in,width:1in,height:1in){\\body(@)}}\n" ON_PAGE(
                 "\\art(x:0in,y:0in){x}")},
    {"choice", "\\artwork(art,inputs:(side:\\choice([a,b],@))){" BOX "}"},
    {"command", "\\command(k,@){return \"a\"}\n\\paginate(body){x}"},
    {"command", "\\command(k,inputs:(n:1),value:n,@)\n\\paginate(body){x}"},
    {"lua", "\\lua{x = 1}"},
    {"paginate", "\\paginate(body,@){x}"},
    {"page", "\\page(p,@){}"},
    {"page", "\\document(binding:left)\n\\page(p,@){}"},
    {"page", "\\spread(arrange:free){\\page(p,x:0in,y:0in){}\\page(q,y:0in,x:9in,@){}}"},
    {"spread", "\\spread(@){\\page(p){}\\page(q){}}"},
    {"story",
     ON_PAGE("\\frame(f,x:0in,y:0in,width:1in,height:1in)") "\n\\story(own,through:[f],@){x}"},
    {"include", "\\include(\"c.litryn\",@)"},
    {"frame", ON_PAGE("\\frame(x:0in,y:0in,width:1in,height:1in,@){x}")},
    {"image", ON_PAGE("\\image(\"f.png\",x:0in,y:0in,@)")},
    {"image", IN_TEXT("\\image(\"f.png\",anchor:above,@)")},
    {"rectangle", ON_PAGE("\\rectangle(x:0in,y:0in,width:1in,height:1in,@)")},
    {"rectangle", ON_PAGE("\\rectangle(@)")},
    {"rectangle", IN_TEXT("\\rectangle(width:1in,height:1in,anchor:above,@)")},
    {"ellipse", ON_PAGE("\\ellipse(x:0in,y:0in,width:1in,height:1in,@)")},
    {"ellipse", ON_PAGE("\\ellipse(@)")},
    {"ellipse", IN_TEXT("\\ellipse(width:1in,height:1in,anchor:above,@)")},
    {"line", ON_PAGE("\\line(x:0in,y:0in,to:(x:1in,y:1in),@)")},
    {"line", IN_TEXT("\\line(to:(x:1in,y:1in),anchor:above,@)")},
    {"path", ON_PAGE("\\path(@){\\to(x:1in,y:1in)}")},
    {"path", ON_PAGE("\\path(fill:black,@){\\to(x:1in,y:1in)\\to(x:1in,y:0in)\\close}")},
    {"path", IN_TEXT("\\path(anchor:above,@){\\to(x:1in,y:1in)}")},
    {"move", ON_PAGE("\\path{\\move(x:0in,y:0in,@)\\to(x:1in,y:1in)}")},
    {"to", ON_PAGE("\\path{\\to(x:1in,y:1in,@)}")},
    {"close", ON_PAGE("\\path{\\to(x:1in,y:0in)\\to(x:1in,y:1in)\\close(@)}")},
    {"union", ON_PAGE("\\union(@){" OPERANDS "}")},
    {"intersect", ON_PAGE("\\intersect(@){" OPERANDS "}")},
    {"subtract", ON_PAGE("\\subtract(@){" OPERANDS "}")},
    {"group", ON_PAGE("\\group(@){" BOX "}")},
    {"group", IN_TEXT("\\group(anchor:above,@){" BOX "}")},
    {"linear-gradient", PAINTED("\\linear-gradient([black,white],@)")},
    {"radial-gradient", PAINTED("\\radial-gradient([black,white],@)")},
    {"tint", PAINTED("\\tint(amount:50%,@)")},
    {"a colour", PAINTED("(@)")},
    {"heading", "\\paginate(body){\\heading(@){x}}"},
    {"emph", "\\paginate(body){\\emph(@){x}}"},
    {"strong", "\\paginate(body){\\strong(@){x}}"},
    {"strike", "\\paginate(body){\\strike(@){x}}"},
    {"underline", "\\paginate(body){\\underline(@){x}}"},
    {"color", "\\paginate(body){\\color(@){x}}"},
    {"format", "\\paginate(body){\\format(@){x}}"},
    {"block", "\\paginate(body){\\block(@){x}}"},
    {"quote", "\\paginate(body){\\quote(@){x}}"},
    {"title", "\\paginate(body){\\title(@){x}}"},
    {"author", "\\paginate(body){\\author(@){x}}"},
    {"list", "\\paginate(body){\\list(@){\\item{x}}}"},
    {"item", "\\paginate(body){\\list{\\item(@){x}}}"},
    {"link", "\\paginate(body){\\heading(id:h){x}\n\n\\link(h,@){y}}"},
    {"ref", "\\paginate(body){\\heading(id:h,numbering:\"{n}\"){x}\n\n\\ref(h,@)}"},
    {"ref",
     "\\artwork(head){\\frame(x:1in,y:0.2in,width:4in,height:0.3in){\\ref(\\heading(level:1),"
     "show:title,@)}}\n\\paginate(body,decorations:head){\\heading(level:1){x}}"},
    {"verb", "\\paginate(body){\\verb(@){x}}"},
    {"verbatim", "\\paginate(body){\\verbatim(@){x}}"},
    {"equation", "\\paginate(body){\\equation(@){x}}"},
    {"figure", "\\paginate(body){\\figure(@){\\image(\"f.png\")\\caption{c}}}"},
    {"caption", "\\paginate(body){\\figure{\\image(\"f.png\")\\caption(@){c}}}"},
    {"table", "\\paginate(body){\\table(@){\\row{a | b}}}"},
    {"row", "\\paginate(body){\\table{\\row(@){a | b}}}"},
    {"cell", "\\paginate(body){\\table{\\row{\\cell(@){a} | b}\\row{c | d}}}"},
    {"contents", "\\paginate(body){\\heading{x}\n\n\\contents(@)}"},
    {"space", "\\paginate(body){a\\space(@)b}"},
    {"newline", "\\paginate(body){a\\newline(@)b}"},
    {"tab", "\\paginate(body){a\\tab(@)b}"},
    {"blankline", "\\paginate(body){a\n\n\\blankline(@)\n\nb}"},
    {"break", "\\paginate(body){a\n\n\\break(@)\n\nb}"},
    {"nobreak", "\\paginate(body){\\nobreak(@){a}}"},
    {"footnote", "\\paginate(body){x\\footnote(@){n}}"},
    {"endnote", "\\paginate(body){x\\endnote(@){n}\n\n\\endnotes}"},
    {"endnotes", "\\paginate(body){x\\endnote{n}\n\n\\endnotes(@)}"},
    {"page-number", "\\paginate(body){\\page-number(@)}"},
    {"page-count", "\\paginate(body){\\page-count(@)}"},
    {"today", "\\document(date:\"2026-12-14\")\n\\paginate(body){\\today(@)}"},
    {"artwork's use", "\\artwork(art){" BOX "}\n" ON_PAGE("\\art(x:0in,y:0in,@)")},
    {"artwork's use", "\\artwork(art){" BOX "}\n" IN_TEXT("\\art(anchor:above,@)")},
    {"declared outline",
     "\\let(own:\\ellipse(width:1in,height:1in))\n" ON_PAGE("\\own(x:0in,y:0in,@)")},
    {"declared outline", "\\let(own:\\path{\\to(x:1in,y:1in)})\n" ON_PAGE("\\own(@)")},
    {"rectangle value",
     "\\let(own:\\rectangle(width:1in,height:1in,@))\n" ON_PAGE("\\own(fill:black)")},
    {"ellipse value",
     "\\let(own:\\ellipse(width:1in,height:1in,@))\n" ON_PAGE("\\own(fill:black)")},
    {"path value",
     "\\let(own:\\path(@){\\to(x:1in,y:1in)\\to(x:1in,y:0in)})\n" ON_PAGE("\\own(fill:black)")},
    {"boolean value", "\\let(own:\\union(@){" OPERANDS "})\n" ON_PAGE("\\own(fill:black)")},
    {"matched heading",
     "\\style(for:\\heading(@),italic:true)\n\\paginate(body){\\heading(level:2){x}}"},
    {"matched list", "\\style(for:\\list(@),italic:true)\n\\paginate(body){\\list{\\item{x}}}"},
    {"matched contents",
     "\\style(for:\\contents(@),italic:true)\n\\paginate(body){\\heading{x}\n\n\\contents}"},
    {"matched figure", "\\style(for:\\figure(@),numbering:\"{n}\")\n\\paginate(body){x}"},
};

/* What an option needs beside it to stand: other options, or parts of its record. */
static const struct
{
    const char *context, *property, *beside; /* The context "" is any; else one of its row's. */
} companions[] = {
    {"", "wrap-gap", "wrap:bounds"},
    {"", "wrap-side", "wrap:bounds"},
    {"", "letter-spacing.desired", "min:-5%,max:5%"},
    {"", "protrusion-amounts.characters", "left:50%"},
    {"", "protrusion-amounts.left", "characters:\".\""},
    {"", "protrusion-amounts.right", "characters:\".\""},
    {"", "tab-stops.align", "at:1in"},
    {"", "tab-stops.leader", "at:1in"},
    {"", "stops.paint", "at:50%"},
    {"", "stops.at", "paint:black"},
    {"", "drop-cap-style", "drop-cap:2"},
    {"a colour", "r", "g:0,b:0"},
    {"a colour", "g", "r:0,b:0"},
    {"a colour", "b", "r:0,g:0"},
    {"a colour", "c", "m:0%,y:0%,k:0%"},
    {"a colour", "m", "c:0%,y:0%,k:0%"},
    {"a colour", "y", "c:0%,m:0%,k:0%"},
    {"a colour", "k", "c:0%,m:0%,y:0%"},
    {"a colour", "l", "a:0,b:0"},
    {"a colour", "a", "l:50,b:0"},
    {"a colour", "spot", "fallback:(c:0%,m:60%,y:80%,k:0%)"},
    {"a colour", "fallback", "spot:\"Ink\""},
    {"to", "via.x", "y:0in"},
    {"to", "via.y", "x:0in"},
};

/* What a value names, declared when the document does not itself. */
static const struct
{
    const char *name, *declaration;
} declared[] = {
    {"s", "\\style(s,font-size:9pt,opacity:90%,wrap:none)"},
    {"t", "\\style(t,font-size:9pt)"},
    {"m", "\\style(m,font-size:9pt)"},
    {"emblem", "\\artwork(emblem){" BOX "}"},
    {"lens", "\\let(lens:\\ellipse(width:1in,height:1in))"},
    {"front", "\\document(layers:[back,front],default-layer:back)"},
};

/* The end of the argument that starts at `at`, before its `,` or its group's `)`. */
static const char *argument_end(const char *at)
{
    for (int depth = 0; *at; ++at)
    {
        if (*at == '"')
        {
            at = strchr(at + 1, '"');
        }
        else if (depth == 0 && (*at == ',' || *at == ')'))
        {
            break;
        }
        depth +=
            (*at == '(' || *at == '[' || *at == '{') - (*at == ')' || *at == ']' || *at == '}');
    }
    return at;
}

static void put_argument(char *out, size_t capacity, const char *bytes, size_t length)
{
    const size_t n = strlen(out);
    const char *comma = n && out[n - 1] != '(' ? "," : "";
    if (snprintf(out + n, capacity - n, "%s%.*s", comma, (int)length, bytes) >= (int)(capacity - n))
    {
        abort();
    }
}

/* `call` with `property: value` in its hole, in place of its own when it writes one, as the
 * command's subject when it is that; what a value to admit names is declared after it. */
static void written(const char *call, const char *context, const char *property, const char *value,
                    bool admits, char *out, size_t capacity)
{
    const char *open = strchr(call, '@');
    for (int depth = 0; depth || *open != '('; --open)
    {
        depth += (*open == ')' || *open == ']') - (*open == '(' || *open == '[');
    }
    const char *subject = litryn_command_subject((const unsigned char *)context, strlen(context));
    const size_t name = strcspn(property, ".");
    const bool first = subject && strlen(subject) == name && !memcmp(subject, property, name);
    const char *beside = NULL;
    const litryn_value_row *row = litryn_command_option(context, strlen(context), property);
    for (size_t i = 0; i < sizeof(companions) / sizeof(companions[0]); ++i)
    {
        if (!strcmp(companions[i].property, property) &&
            (!companions[i].context[0] || (row && litryn_value_row_in(row, companions[i].context))))
        {
            beside = companions[i].beside;
        }
    }
    /* A part stands in the record of what it is a part of, `shadow:(offset:(x:1mm))`, and a stop
     * after another. */
    char option[512];
    char closed[8] = "";
    int n = 0;
    const char *last = property;
    for (const char *dot; (dot = strchr(last, '.')); last = dot + 1)
    {
        const bool stop = !strncmp(last, "stops.", 6);
        const bool bare = first && last == property;
        n += snprintf(option + n, sizeof(option) - (size_t)n, "%.*s%s%s",
                      bare ? 0 : (int)(dot - last), last, bare ? "" : ":",
                      stop ? "[(at:0%,paint:white),(" : "(");
        strcat(closed, stop ? ")]" : ")");
    }
    const bool bare = first && last == property;
    n += snprintf(option + n, sizeof(option) - (size_t)n, "%s%s%s%s%s%s", beside ? beside : "",
                  beside ? "," : "", bare ? "" : last, bare ? "" : ":", value, closed);
    if (n >= (int)sizeof(option))
    {
        abort();
    }
    out[0] = '\0';
    put_argument(out, capacity, call, (size_t)(open + 1 - call));
    if (first)
    {
        put_argument(out, capacity, option, (size_t)n);
    }
    const char *at = open + 1;
    for (const char *stop; *at != ')'; at = *stop == ',' ? stop + 1 : stop)
    {
        stop = argument_end(at);
        const char *colon = memchr(at, ':', (size_t)(stop - at));
        const bool own =
            (size_t)(stop - at) > name && at[name] == ':' && !memcmp(at, property, name);
        if (*at != '@' && !own && !(first && at == open + 1 && !colon))
        {
            put_argument(out, capacity, at, (size_t)(stop - at));
        }
    }
    if (!first)
    {
        put_argument(out, capacity, option, (size_t)n);
    }
    size_t length = strlen(out);
    int rest = snprintf(out + length, capacity - length, "%s", at);
    for (size_t i = 0; i < sizeof(declared) / sizeof(declared[0]); ++i)
    {
        const char *at_name = admits ? strstr(value, declared[i].name) : NULL;
        if (at_name && (at_name == value || !isalpha((unsigned char)at_name[-1])) &&
            !isalpha((unsigned char)at_name[strlen(declared[i].name)]) && rest >= 0 &&
            (size_t)rest < capacity - length)
        {
            length += (size_t)rest;
            rest = snprintf(out + length, capacity - length, "\n%s", declared[i].declaration);
        }
    }
    if (rest < 0 || (size_t)rest >= capacity - length)
    {
        abort();
    }
}

/* Whether some call of `context` admits the option with this value. */
static bool taken(const char *context, const char *property, const char *value, bool admits,
                  bool *out)
{
    *out = false;
    for (size_t i = 0; !*out && i < sizeof(calls) / sizeof(calls[0]); ++i)
    {
        if (!strcmp(calls[i].context, context) && strchr(calls[i].call, '@'))
        {
            char source[2048];
            written(calls[i].call, context, property, value, admits, source, sizeof(source));
            CHECK(source_admitted(source, true, out));
        }
    }
    return true;
}

/* Whether a call of this context is among them. */
static bool called(const char *context, size_t length)
{
    for (size_t i = 0; i < sizeof(calls) / sizeof(calls[0]); ++i)
    {
        if (strlen(calls[i].context) == length && !memcmp(calls[i].context, context, length))
        {
            return true;
        }
    }
    return false;
}

/* Every place a row names takes the option as its first does, where the row's probe is: a call of
 * each command admits what its row admits and refuses what the row refuses, and refuses every
 * option of the matrix no row gives it. */
static bool taken_everywhere(void)
{
    size_t checks = 0;
    bool consistent = true;
    const litryn_built_in_command *command;
    for (size_t i = 0; (command = litryn_command_at(i)); ++i)
    {
        if (!called(command->name, command->length))
        {
            fprintf(stderr, "`\\%s` has no call here\n", command->name);
            consistent = false;
        }
    }
    for (size_t i = 0; i < litryn_value_matrix_count(); ++i)
    {
        const litryn_value_row *row = litryn_value_matrix_row(i);
        for (const char *at = row->context + home(row); *at;)
        {
            at += 2;
            const size_t length = strcspn(at, ",");
            bool tried = called(at, length);
            for (size_t c = 0; !tried && (command = litryn_command_at(c)); ++c)
            {
                /* A command that takes every option of that context stands for it. */
                tried = !litryn_value_row_in(row, command->name) &&
                        litryn_command_option(command->name, command->length, row->property) == row;
            }
            if (!tried)
            {
                fprintf(stderr, "%s `%s`: `%.*s` has no call here\n", row->context, row->property,
                        (int)length, at);
                consistent = false;
            }
            at += length;
        }
    }
    for (size_t k = 0; k < sizeof(calls) / sizeof(calls[0]); ++k)
    {
        const char *context = calls[k].context;
        if ((k && !strcmp(calls[k - 1].context, context)) || !strchr(calls[k].call, '@'))
        {
            continue;
        }
        for (size_t i = 0; i < litryn_value_matrix_count(); ++i)
        {
            const char *property = litryn_value_matrix_row(i)->property;
            const litryn_value_row *row = litryn_command_option(context, strlen(context), property);
            size_t before = 0;
            while (strcmp(litryn_value_matrix_row(before)->property, property))
            {
                ++before;
            }
            /* Each name once. */
            if (before < i || strchr(property, '['))
            {
                continue;
            }
            if (row && strlen(context) == home(row) && !memcmp(row->context, context, home(row)))
            {
                continue; /* Proved by its probe. */
            }
            const proof *samples = row ? proof_of(row) : &proofs[i];
            for (const sample *s = samples->accepted; s->spelling; ++s)
            {
                bool admits = false;
                CHECK(taken(context, property, s->spelling, true, &admits));
                ++checks;
                if (admits != (row != NULL))
                {
                    fprintf(stderr, "`\\%s(%s: %s)` is %s, and the matrix says %s\n", context,
                            property, s->spelling, admits ? "admitted" : "refused",
                            row ? "admitted" : "it takes no such option");
                    consistent = false;
                }
            }
            for (const char *const *refused = samples->refused; row && *refused; ++refused)
            {
                bool admits = false;
                CHECK(taken(context, property, *refused, false, &admits));
                ++checks;
                if (admits)
                {
                    fprintf(stderr, "`\\%s(%s: %s)` is admitted, and the matrix says refused\n",
                            context, property, *refused);
                    consistent = false;
                }
            }
        }
    }
    CHECK(consistent);
    printf("PASS every command takes the options its rows give it and no other (%zu checks)\n",
           checks);
    return true;
}

/* What stands beside a part that cannot stand alone in a record several options take. */
static const char *beside_part(const litryn_value_row *part)
{
    for (size_t i = 0; i < sizeof(companions) / sizeof(companions[0]); ++i)
    {
        if (companions[i].context[0] && litryn_value_row_in(part, companions[i].context) &&
            !strcmp(companions[i].property, part->property))
        {
            return companions[i].beside;
        }
    }
    return NULL;
}

/* Whether a row is that of a part `name` of the row's record, in a context of the row's. */
static bool own_part(const litryn_value_row *row, const char *name)
{
    const size_t length = strlen(row->property);
    for (size_t i = 0; i < litryn_value_matrix_count(); ++i)
    {
        const litryn_value_row *part = litryn_value_matrix_row(i);
        const char *property = part->property;
        size_t at = 0;
        size_t n = 0;
        for (const char *context; !strncmp(property, row->property, length) &&
                                  property[length] == '.' && !strcmp(property + length + 1, name) &&
                                  (context = litryn_value_name_next(row->context, &at, &n));)
        {
            char one[64];
            (void)snprintf(one, sizeof(one), "%.*s", (int)n, context);
            if (litryn_value_row_in(part, one))
            {
                return true;
            }
        }
    }
    return false;
}

/* A row's record holds the parts that are its own rows' and those it shares
 * (litryn_value_part_next), and no other that some record holds. One whose names its writer gives,
 * as a `\\let`'s, holds any. */
static bool records_hold(void)
{
    size_t checks = 0;
    size_t held = 0;
    bool consistent = true;
    for (size_t i = 0; i < litryn_value_matrix_count(); ++i)
    {
        const litryn_value_row *row = litryn_value_matrix_row(i);
        bool given = false;
        bool listed = false;
        CHECK(admitted(row, "(zz:1pt)", &given));
        CHECK(admitted(row, "(zz:[])", &listed));
        for (size_t k = 0; !given && !listed && k < litryn_value_matrix_count(); ++k)
        {
            const litryn_value_row *part = litryn_value_matrix_row(k);
            const char *dot = strrchr(part->property, '.');
            const char *name = dot ? dot + 1 : part->property;
            const bool shared = litryn_value_row_in(part, "a line") ||
                                litryn_value_row_in(part, "an edge") ||
                                litryn_value_row_in(part, "a colour");
            const bool expected = litryn_value_part(row, name, strlen(name)) != NULL;
            if (!(shared || dot) || own_part(row, name) || strchr(name, '['))
            {
                continue; /* Its own are proved by their probes. */
            }
            const char *beside = beside_part(part);
            bool any = false;
            for (const sample *s = proof_of(part)->accepted; s->spelling; ++s)
            {
                char value[256];
                bool actual = false;
                CHECK(snprintf(value, sizeof(value), "(%s%s%s:%s)", beside ? beside : "",
                               beside ? "," : "", name, s->spelling) < (int)sizeof(value));
                CHECK(admitted_anywhere(row, value, &actual));
                ++checks;
                any = any || actual;
            }
            held += any;
            if (any != expected && (!expected || shared))
            {
                fprintf(stderr, "%s `%s`: the part `%s` is %s, and the matrix says %s\n",
                        row->context, row->property, name, any ? "admitted" : "refused",
                        expected ? "admitted" : "refused");
                consistent = false;
            }
        }
    }
    CHECK(consistent);
    printf("PASS every record holds the parts its row says and no other (%zu held of %zu tried)\n",
           held, checks);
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

/* One sentence, short enough to be read beside the caret, that a table cell can hold. */
static bool line_fits(const char *name, const char *option, const char *means)
{
    const size_t length = strlen(means);
    if (length > 1 && length <= 100 && means[length - 1] == '.' && !strpbrk(means, "|\n") &&
        !strstr(means, "§"))
    {
        return true;
    }
    fprintf(stderr, "%s `%s`: no line of at most 100 bytes that ends in a stop: %s\n", name, option,
            means);
    return false;
}

/* Every command and every option says what it does, and every property a style may set is an
 * option with a row. */
static bool lines_said(void)
{
    bool consistent = true;
    size_t bytes = 0;
    size_t commands = 0;
    for (const litryn_built_in_command *c; (c = litryn_command_at(commands)); ++commands)
    {
        consistent &= line_fits(c->name, "", c->means);
        bytes += strlen(c->means);
    }
    for (size_t i = 0; i < litryn_value_matrix_count(); ++i)
    {
        const litryn_value_row *row = litryn_value_matrix_row(i);
        consistent &= line_fits(row->context, row->property, row->means);
        bytes += strlen(row->means);
    }
    size_t properties = 0;
    for (int c = LITRYN_PROPERTY_TEXT; c <= LITRYN_PROPERTY_OBJECT; ++c)
    {
        const char *name;
        for (size_t i = 0; (name = litryn_property_name((litryn_property_class)c, i)); ++i)
        {
            ++properties;
            if (!litryn_command_option("style", 5, name))
            {
                fprintf(stderr, "a style may set `%s`, and no row says what it takes\n", name);
                consistent = false;
            }
        }
    }
    CHECK(consistent);
    printf("PASS %zu commands and %zu options say what they do in one line each (%zu bytes), all "
           "%zu properties of a style among them\n",
           commands, litryn_value_matrix_count(), bytes, properties);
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
        for (const sample *s = proof_of(row)->accepted; s->spelling; ++s)
        {
            const char *spelling = s->spelling;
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
        for (size_t k = 0; k < sizeof(calls) / sizeof(calls[0]); ++k)
        {
            const char *context = calls[k].context;
            if (!strchr(row->property, '[') && (!k || strcmp(calls[k - 1].context, context)) &&
                litryn_command_option(context, strlen(context), row->property) == row)
            {
                CHECK(taken(context, row->property, "", false, &actual));
                ++checks;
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
        return supply_project() && words_complete(true) ? 0 : 1;
    }
    if (argc < 3 || (argc > 3 && !write))
    {
        fputs("usage: litryn_value_matrix_tests VALUE_MATRIX.md LANGUAGE.md [--write]\n", stderr);
        return 2;
    }
    if (!supply_project() || !documented(argv[1], write) || !options_documented(argv[2], write) ||
        !executable() || !named_values() || !called_values() || !lines_said() || !notes_fit() ||
        !words_complete(false) || !words_beside_names() || !defaults_proved() ||
        !inheritance_proved() || !taken_everywhere() || !records_hold() || !read_while_typed() ||
        !records_merge() || !diagnostics_name_expectation())
    {
        return 1;
    }
    litryn_library_bank_destroy(bank);
    puts("PASS normative value admission matrix");
    return 0;
}
