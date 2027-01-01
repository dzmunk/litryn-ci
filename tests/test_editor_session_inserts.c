/* What the Insert commands put into a text at the caret or the selection, on the page and in Source
 * (EDITING "Blocks at the caret"): what they write, where they leave the caret, one Undo and one
 * Redo, and what is refused by name. */
#include "live_session_internal.h"
#include "publication_compile.h"
#include "test_editor_session.h"
#include "test_marked_commands.h"
#if LITRYN_NATIVE_RASTER
#include "test_png_fixture.h"
#endif
#include "test_session_families.h"

typedef struct insert_row
{
    litryn_live_insert_place place;
    const char *what;
    const char *before;
    const char *after;                /* NULL: refused, */
    litryn_live_edit_refusal refusal; /* for this, */
    unsigned problem;                 /* and the problem it would be there. */
    const char *head;                 /* What opens the text; NULL: a paginate's braces. */
    const char *typed; /* What an `x` typed on the page then leaves, the marks at the caret it had
                        * there: behind an object on lines of its own that is past them. */

    enum
    {
        ANYWHERE,
        ON_PAGE,
        IN_SOURCE
    } given;
} insert_row;

#define CONTENTS "\\contents(depth: 3)"
#define TABLE(first) "\\table(header-rows: 1){⏎  \\row{" first " | Heading}⏎  \\row{Text | Text}⏎}"
#define PAGE "\\break(page)"
#define BOXED "\\command(boxed, takes: blocks"
#define SECOND_PAGE "\\page{\n  \\rectangle(width: 1cm, height: 1cm)\n}\n\\page{\n"
#define SIDE "  \\frame(side, width: 10cm, height: 10cm)"

static bool inserts_stand(const insert_row *rows, size_t count, const char *what)
{
    size_t made = 0;
    size_t refused = 0;
    size_t failed = 0;
    for (size_t i = 0; i < 2 * count; ++i)
    {
        const insert_row *const row = &rows[i / 2];
        const bool page = i % 2;
        marked_text source;
        if (row->given && row->given != (page ? ON_PAGE : IN_SOURCE))
        {
            continue;
        }
        char marked[1024];
        CHECK(snprintf(marked, sizeof(marked), "‹›%s", row->what) < (int)sizeof(marked) &&
              marked_read(marked, strlen(marked), &source));
        const marked_command command = {.given = {.kind = LITRYN_EDITOR_INSERT,
                                                  .format_visual = page,
                                                  .insert_place = row->place,
                                                  .text = source.bytes,
                                                  .length = source.length},
                                        .head = row->head ? row->head : "\\paginate(text){",
                                        .before = row->before,
                                        .after = row->after,
                                        .refusal = row->refusal,
                                        .problem = row->problem,
                                        .typed = row->typed};
        if (!marked_command_holds(&command))
        {
            fprintf(stderr, "of %s\n", row->what);
            ++failed;
        }
        *(row->after ? &made : &refused) += 1;
    }
    printf("%s %s: %zu made, %zu refused by name, %zu wrong\n", failed ? "FAIL" : "PASS", what,
           made, refused, failed);
    return !failed;
}

/* References use the exact call from the index. The ordinary post-selection
 * and history checks run on the page and in Source for every row. */
static bool name_and_refer(void)
{
    static const struct
    {
        const char *name;
        const char *call;
        litryn_live_reference_show show;
        const char *before;
        const char *after;
        litryn_live_edit_refusal refusal;
        const char *typed;
    } rows[] = {
        {.name = "steps",
         .before = "See‹›.¶\\heading(steps, numbering: arabic){Steps}",
         .after = "See\\ref(steps)‹›.¶\\heading(steps, numbering: arabic){Steps}"},
        {.name = "text",
         .show = LITRYN_LIVE_REFERENCE_PAGE,
         .before = "See page‹›.",
         .after = "See page\\ref(text, show: page)‹›."},
        {.name = "field-data",
         .call = "\\heading[=[Field data]=]",
         .show = LITRYN_LIVE_REFERENCE_TITLE,
         .before = "\\heading(field-data){Earlier}¶\\heading[=[Field data]=]¶One. One‹›.",
         .after = "\\heading(field-data){Earlier}¶\\heading(field-data-2)[=[Field data]=]¶One. "
                  "One\\ref(field-data-2, show: title)‹›.",
         .typed = "\\heading(field-data){Earlier}¶\\heading(field-data-2)[=[Field data]=]¶One. "
                  "One\\ref(field-data-2, show: title)‹›x."},
        {.name = "methods",
         .call = "\\heading(level: 2){Méthods}",
         .show = LITRYN_LIVE_REFERENCE_TITLE,
         .before = "Café‹›.¶\\heading(level: 2){Méthods}",
         .after = "Café\\ref(methods, show: title)‹›.¶\\heading(methods, level: 2){Méthods}"},
        {.name = "steps",
         .call = "\\heading(numbering: arabic, level: 1){Steps}",
         .show = LITRYN_LIVE_REFERENCE_LABEL_TITLE,
         .before = "\\heading(numbering: arabic, level: 1){Steps}¶See ‹›more.",
         .after = "\\heading(steps, numbering: arabic, level: 1){Steps}¶See \\ref(steps, show: "
                  "label-title)‹›more."},
        {.name = "reports",
         .call = "\\heading(level: 2, -- keep me\n numbering: arabic){Reports}",
         .show = LITRYN_LIVE_REFERENCE_TITLE,
         .before = "\\heading(level: 2, -- keep me⏎ numbering: arabic){Reports}¶Read‹›.",
         .after = "\\heading(reports, level: 2, -- keep me⏎ numbering: arabic){Reports}¶Read"
                  "\\ref(reports, show: title)‹›."},
        {.name = "part",
         .call = "\\heading{Part}",
         .before = "\\heading{Part}¶A \\strong{B‹›C} D.",
         .after = "\\heading(part){Part}¶A \\strong{B\\ref(part)‹›C} D."},
        {.name = "none",
         .call = "\\heading{None}",
         .show = LITRYN_LIVE_REFERENCE_PAGE,
         .before = "\\heading{None}¶See‹›.",
         .after = "\\heading(none-2){None}¶See\\ref(none-2, show: page)‹›."},
        {.name = "text",
         .call = "\\heading{Text}",
         .show = LITRYN_LIVE_REFERENCE_TITLE,
         .before = "\\heading{Text}¶\\ref(text-2) and \\link(text-3){another}. See‹›.",
         .after = "\\heading(text-4){Text}¶\\ref(text-2) and \\link(text-3){another}. "
                  "See\\ref(text-4, show: title)‹›."},
        {.name = "equation-1",
         .call = "\\equation{x}",
         .show = LITRYN_LIVE_REFERENCE_PAGE,
         .before = "See‹›.¶\\equation{x}",
         .after = "See\\ref(equation-1, show: page)‹›.¶\\equation(equation-1){x}"},
        {.name = "fig",
         .call = "\\figure{\\caption{Words}}",
         .show = LITRYN_LIVE_REFERENCE_NUMBER,
         .before = "See‹›.¶\\figure{\\caption{Words}}",
         .after = "See\\ref(fig, show: number)‹›.¶\\figure(fig){\\caption{Words}}"},
        {.name = "table",
         .call = "\\table{\\row{A | B}}",
         .show = LITRYN_LIVE_REFERENCE_PAGE,
         .before = "See‹›.¶\\table{\\row{A | B}}",
         .after = "See\\ref(table, show: page)‹›.¶\\table(table){\\row{A | B}}"},
        {.name = "steps",
         .call = "\\heading{Steps}",
         .before = "Se‹e›.¶\\heading{Steps}",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_REFERENCE_CARET},
        {.name = "steps",
         .call = "\\heading{Steps}",
         .before = "\\heading{Ste‹›ps}¶See.",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_REFERENCE_OUTSIDE},
        {.name = "steps",
         .before = "\\heading(steps){Ste‹›ps}¶See.",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_REFERENCE_OUTSIDE},
        {.name = "steps",
         .call = "\\heading{Steps",
         .before = "See‹›.¶\\heading{Steps}",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_REFERENCE_TARGET},
        {.name = "steps",
         .call = "\\heading(written){Steps}",
         .before = "See‹›.¶\\heading(written){Steps}",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_REFERENCE_TARGET},
        {.name = "steps",
         .call = "\\quote{Steps}",
         .before = "See‹›.¶\\quote{Steps}",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_REFERENCE_TARGET},
        {.name = "not an id",
         .call = "\\heading{Steps}",
         .before = "See‹›.¶\\heading{Steps}",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_REFERENCE_TARGET},
        /* Headings in repeated text never enter the outline. The next
         * written text's heading is a target, even with the same title. */
        {.name = "repeated",
         .call = "\\heading{Repeated}",
         .before = "See‹›.}⏎\\paginate(other, margin: 2in, header: {\\heading{Repeated}}){Body.",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_REFERENCE_TARGET},
        {.name = "chapter",
         .call = "\\heading{Chapter}",
         .before = "See‹›.}⏎\\paginate(other, margin: 2in, header: {\\heading[[Chapter]]}){"
                   "\\heading{Chapter}",
         .after = "See\\ref(chapter)‹›.}⏎\\paginate(other, margin: 2in, "
                  "header: {\\heading[[Chapter]]}){\\heading(chapter){Chapter}"},
        {.name = "missing",
         .before = "See‹›.¶\\heading(steps){Steps}",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_REFERENCE_TARGET},
        {.name = "steps",
         .before = "\\heading(steps){One}¶See‹›.¶\\heading(steps){Two}",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_REFERENCE_TARGET},
    };

    size_t failures = 0;
    for (size_t i = 0; i < COUNT(rows); ++i)
    {
        for (size_t page = 0; page < 2; ++page)
        {
            const marked_command command = {.given = {.kind = LITRYN_EDITOR_REFERENCE,
                                                      .format_visual = page != 0,
                                                      .reference.show = rows[i].show,
                                                      .text = rows[i].name,
                                                      .length = strlen(rows[i].name)},
                                            .entry = rows[i].call,
                                            .head = "\\paginate(text){",
                                            .before = rows[i].before,
                                            .after = rows[i].after,
                                            .typed = rows[i].typed,
                                            .refusal = rows[i].refusal};
            failures += !marked_command_holds(&command);
        }
    }
    printf("%s %zu references on the page and in Source, %zu wrong\n", failures ? "FAIL" : "PASS",
           COUNT(rows), failures);
    return failures == 0;
}

/* Code on the page takes the words shown. In Source it takes the actual
 * spelling, including every space, escape and line ending. */
static bool code_in_the_text(void)
{
    static const insert_row rows[] = {
        {.place = LITRYN_LIVE_INSERT_CODE,
         .what = "x",
         .given = IN_SOURCE,
         .before = "One \\verb{a‹›bc} two.",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_INSERT_PLACE},
        {.place = LITRYN_LIVE_INSERT_CODE,
         .what = "x",
         .given = IN_SOURCE,
         .before = "One⏎-- a ‹›comment⏎two.",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_INSERT_PLACE},
        {.place = LITRYN_LIVE_INSERT_CODE,
         .what = "",
         .given = IN_SOURCE,
         .before = "One⏎‹-- a comment›⏎two.",
         .after = "One⏎\\verb{-- a comment‹›}⏎two."},
        {.place = LITRYN_LIVE_INSERT_CODE,
         .what = "",
         .given = IN_SOURCE,
         .before = "One⏎‹-- a› comment⏎two.",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_INSERT_PLACE},
        {.place = LITRYN_LIVE_INSERT_CODE,
         .what = "",
         .given = IN_SOURCE,
         .before = "One \\color(‹red›){text} two.",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_INSERT_PLACE},
        {.place = LITRYN_LIVE_INSERT_CODE,
         .what = "",
         .given = IN_SOURCE,
         .before = "One ‹\\{› two.",
         .after = "One \\verb[[\\{‹›]] two."},
        {.place = LITRYN_LIVE_INSERT_CODE,
         .what = "",
         .given = IN_SOURCE,
         .before = "One \\‹{› two.",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_INSERT_PLACE},
        {.place = LITRYN_LIVE_INSERT_CODE,
         .what = "",
         .given = IN_SOURCE,
         .before = "One \\verb{a‹b›c} two.",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_INSERT_PLACE},
        {.place = LITRYN_LIVE_INSERT_CODE,
         .what = "",
         .given = IN_SOURCE,
         .before = "One \\verb[[a‹b›c]] two.",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_INSERT_PLACE},
        {.place = LITRYN_LIVE_INSERT_CODE,
         .what = "",
         .given = IN_SOURCE,
         .before = "One¶\\verbatim{⏎a‹b›c⏎}¶two.",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_INSERT_PLACE},
        {.place = LITRYN_LIVE_INSERT_CODE,
         .what = "",
         .given = IN_SOURCE,
         .before = "One¶\\verbatim{⏎‹abc⏎def›⏎}¶two.",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_INSERT_PLACE},
        {.place = LITRYN_LIVE_INSERT_CODE,
         .what = "",
         .given = IN_SOURCE,
         .before = "One⏎-- a ‹hidden› comment⏎two.",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_INSERT_PLACE},
        {.place = LITRYN_LIVE_INSERT_CODE,
         .what = "",
         .given = IN_SOURCE,
         .before = "One ‹\\strong{text›} two.",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_INSERT_PLACE},
        {.place = LITRYN_LIVE_INSERT_CODE,
         .what = "",
         .given = IN_SOURCE,
         .before = "One \\strong{‹text}› two.",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_INSERT_PLACE},
        {.place = LITRYN_LIVE_INSERT_CODE,
         .what = "",
         .given = IN_SOURCE,
         .before = "One \\str‹ong›{text} two.",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_INSERT_PLACE},
        {.place = LITRYN_LIVE_INSERT_CODE,
         .what = "",
         .given = IN_SOURCE,
         .before = "One \\heading[[a‹b›c]] two.",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_INSERT_PLACE},
        {.place = LITRYN_LIVE_INSERT_CODE,
         .what = "",
         .given = IN_SOURCE,
         .before = "One \\(1+‹2›\\) two.",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_INSERT_PLACE},
        {.place = LITRYN_LIVE_INSERT_CODE,
         .what = "",
         .given = IN_SOURCE,
         .before = "One ‹\\strong{text}› two.",
         .after = "One \\verb{\\strong{text}‹›} two."},
        {.place = LITRYN_LIVE_INSERT_CODE,
         .what = "",
         .given = IN_SOURCE,
         .before = "One \\strong{‹text›} two.",
         .after = "One \\strong{\\verb{text‹›}} two."},
        {.place = LITRYN_LIVE_INSERT_CODE,
         .what = "",
         .given = IN_SOURCE,
         .before = "One ‹\\verb{a}› two.",
         .after = "One \\verb{\\verb{a}‹›} two."},
        {.place = LITRYN_LIVE_INSERT_CODE,
         .what = "",
         .before = "Run ‹tool --help› now.",
         .after = "Run \\verb{tool --help‹›} now."},
        {.place = LITRYN_LIVE_INSERT_CODE,
         .what = "",
         .given = ON_PAGE,
         .before = "Run ‹café \\strong{bold}  now›.",
         .after = "Run \\verb{café bold now‹›}."},
        {.place = LITRYN_LIVE_INSERT_CODE,
         .what = "",
         .given = IN_SOURCE,
         .before = "Run ‹café \\strong{bold}  now›.",
         .after = "Run \\verb{café \\strong{bold}  now‹›}."},
        {.place = LITRYN_LIVE_INSERT_CODE,
         .what = "",
         .given = ON_PAGE,
         .before = "One ‹a\\}b› two.",
         .after = "One \\verb[[a}b‹›]] two."},
        {.place = LITRYN_LIVE_INSERT_CODE,
         .what = "",
         .given = IN_SOURCE,
         .before = "One ‹a\\}b› two.",
         .after = "One \\verb[[a\\}b‹›]] two."},
        {.place = LITRYN_LIVE_INSERT_CODE,
         .what = "  {a]  ",
         .before = "One ‹›two.",
         .after = "One \\verb[[  {a]  ‹›]]two."},
        {.place = LITRYN_LIVE_INSERT_CODE,
         .what = "{a]",
         .before = "One ‹›two.",
         .after = "One \\verb[=[{a]‹›]=]two."},
        {.place = LITRYN_LIVE_INSERT_CODE,
         .what = "a]=]]]{",
         .before = "One ‹›two.",
         .after = "One \\verb[==[a]=]]]{‹›]==]two."},
        {.place = LITRYN_LIVE_INSERT_CODE,
         .what = "",
         .before = "One ‹a]]b› two.",
         .after = "One \\verb{a]]b‹›} two."},
        {.place = LITRYN_LIVE_INSERT_CODE,
         .what = "",
         .given = IN_SOURCE,
         .before = "Intro⏎‹  if x:¶    y]]⏎›Outro",
         .after = "Intro⏎\\verbatim{⏎  if x:¶    y]]‹›⏎}⏎Outro"},
        {.place = LITRYN_LIVE_INSERT_CODE,
         .what = "",
         .given = IN_SOURCE,
         .before = "\r\n‹a\r\nb\r\n›c",
         .after = "\r\n\\verbatim{\r\na\r\nb‹›\r\n}\r\nc"},
        {.place = LITRYN_LIVE_INSERT_CODE,
         .what = "",
         .given = IN_SOURCE,
         .before = "⏎‹a\r\nb\rc⏎d›⏎e",
         .after = "⏎\\verbatim{⏎a\r\nb\rc⏎d‹›⏎}⏎e"},
        {.place = LITRYN_LIVE_INSERT_CODE,
         .what = "",
         .given = IN_SOURCE,
         .before = "⏎‹x\\}⏎y]]⏎›z",
         .after = "⏎\\verbatim[=[⏎x\\}⏎y]]‹›⏎]=]⏎z"},
        {.place = LITRYN_LIVE_INSERT_CODE,
         .what = "",
         .given = ON_PAGE,
         .before = "Lead.¶‹One.¶Two.›¶End.",
         .after = "Lead.¶\\verbatim{⏎One.⏎Two.‹›⏎}¶End."},
        {.place = LITRYN_LIVE_INSERT_CODE,
         .what = "",
         .before = "a‹b¶c›d",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_CODE_LINES},
        {.place = LITRYN_LIVE_INSERT_CODE,
         .what = "",
         .given = IN_SOURCE,
         .before = "⏎‹ab⏎c›d",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_CODE_LINES},
        {.place = LITRYN_LIVE_INSERT_CODE,
         .what = "",
         .given = ON_PAGE,
         .before = "One ‹a\\rectangle(width: 4mm, height: 2mm)b› two.",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_CODE_TEXT},
        {.place = LITRYN_LIVE_INSERT_CODE,
         .what = "",
         .given = ON_PAGE,
         .before = "One ‹a\\(x\\)b› two.",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_CODE_TEXT},
        {.place = LITRYN_LIVE_INSERT_CODE,
         .what = "",
         .given = ON_PAGE,
         .before = "One ‹a\\footnote{Kept.}b› two.",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_CODE_TEXT},
        {.place = LITRYN_LIVE_INSERT_CODE,
         .what = "extra",
         .before = "One ‹word› two.",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_CODE_TEXT},
        {.place = LITRYN_LIVE_INSERT_CODE,
         .what = "",
         .before = "One ‹›two.",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_CODE_TEXT},
    };
    return inserts_stand(rows, COUNT(rows), "code in a line or on whole lines");
}

/* Where nothing is written yet, and where a paragraph is. */
static bool blocks_after_the_paragraph(void)
{
    static const insert_row rows[] = {
        {.place = LITRYN_LIVE_INSERT_BLOCK,
         .what = CONTENTS,
         .before = "‹›",
         .after = "⏎" CONTENTS "¶‹›\\blankline"},
        {.place = LITRYN_LIVE_INSERT_BLOCK,
         .what = TABLE("Heading"),
         .before = "‹›",
         .after = "⏎" TABLE("‹Heading›") "¶\\blankline"},
        {.place = LITRYN_LIVE_INSERT_BLOCK,
         .what = "\\equation{x^2}",
         .before = "‹›",
         .after = "⏎\\equation{x^2}‹›",
         .typed = "⏎\\equation{x^2}x‹›"},
        {.place = LITRYN_LIVE_INSERT_BLOCK,
         .what = "\\figure{⏎  \\caption{Caption}⏎}",
         .before = "‹›",
         .after = "⏎\\figure{⏎  \\caption{‹Caption›}⏎}¶\\blankline"},
        {.place = LITRYN_LIVE_INSERT_BLOCK,
         .what = CONTENTS,
         .before = "⏎O‹›ne.¶Two.",
         .after = "⏎One.¶" CONTENTS "¶‹›Two."},
        {.place = LITRYN_LIVE_INSERT_BLOCK,
         .what = CONTENTS,
         .before = "⏎On‹e.¶Tw›o.¶Three.",
         .after = "⏎One.¶Two.¶" CONTENTS "¶‹›Three."},
        {.place = LITRYN_LIVE_INSERT_BLOCK,
         .what = TABLE("Heading"),
         .before = "⏎One.¶‹›\\blankline¶Two.",
         .after = "⏎One.¶" TABLE("‹Heading›") "¶Two."},
        {.place = LITRYN_LIVE_INSERT_BLOCK,
         .what = TABLE("Heading"),
         .before = "⏎\\list{⏎  \\item{One‹›}⏎  \\item{Two}⏎}",
         .after = "⏎\\list{⏎  \\item{One¶    \\table(header-rows: 1){⏎      \\row{‹Heading› | "
                  "Heading}⏎      \\row{Text | Text}⏎    }¶    \\blankline⏎  }⏎  \\item{Two}⏎}"},
        {.place = LITRYN_LIVE_INSERT_BLOCK,
         .what = CONTENTS,
         .before = "⏎\\heading[[On‹›e]]¶Two.",
         .after = "⏎\\heading[[One]]¶" CONTENTS "¶‹›Two."},
        {.place = LITRYN_LIVE_INSERT_BLOCK, /* Beside what the document has a problem with. */
         .what = CONTENTS,
         .before = "⏎\\nosuch{A}¶On‹›e.⏎-- Kept.¶\\nosuch{B",
         .after = "⏎\\nosuch{A}¶One.⏎-- Kept.¶" CONTENTS "¶\\nosuch{‹›B",
         .given = IN_SOURCE},
        {.place = LITRYN_LIVE_INSERT_BLOCK,
         .what = CONTENTS,
         .before = "⏎\\verbatim{⏎  a‹› b⏎}¶Two.",
         .after = "⏎\\verbatim{⏎  a b⏎}¶" CONTENTS "¶‹›Two."},
        {.place = LITRYN_LIVE_INSERT_BLOCK,
         .what = CONTENTS,
         .before = "⏎One.¶-- Abo‹›ut it.¶Two.",
         .after = "⏎One.¶-- About it.¶" CONTENTS "¶‹›Two.",
         .given = IN_SOURCE},
        {.place = LITRYN_LIVE_INSERT_BLOCK,
         .what = "\\verbatim{⏎a⏎  b⏎}",
         .before = "⏎\\list{⏎  \\item{One‹›}⏎}",
         .after = "⏎\\list{⏎  \\item{One¶    \\verbatim{⏎a⏎  b‹›⏎    }⏎  }⏎}"},
    };
    return inserts_stand(rows, COUNT(rows), "blocks after the paragraph");
}

/* What the innermost body may not hold goes further out, never out of the text. */
static bool blocks_where_they_may_stand(void)
{
    static const insert_row rows[] = {
        {.place = LITRYN_LIVE_INSERT_BLOCK,
         .what = CONTENTS,
         .before = "⏎\\table{⏎  \\row{\\cell{A‹›} | B}⏎}¶Two.",
         .after = "⏎\\table{⏎  \\row{\\cell{A¶    " CONTENTS "¶    ‹›\\blankline⏎  } | "
                  "B}⏎}¶Two."},
        {.place = LITRYN_LIVE_INSERT_BLOCK,
         .what = TABLE("Heading"),
         .before = "⏎\\table{⏎  \\row{\\cell{A‹›} | B}⏎}¶Two.",
         .after = "⏎\\table{⏎  \\row{\\cell{A} | B}⏎}¶" TABLE("‹Heading›") "¶Two."},
        {.place = LITRYN_LIVE_INSERT_BLOCK,
         .what = TABLE("Heading"),
         .before = "⏎\\table{⏎  \\row{A | B‹›}⏎}",
         .after = "⏎\\table{⏎  \\row{A | B}⏎}¶" TABLE("‹Heading›") "¶\\blankline"},
        {.place = LITRYN_LIVE_INSERT_BLOCK,
         .what = TABLE("Heading"),
         .before = "⏎One\\footnote{No‹›te.} more.¶Two.",
         .after = "⏎One\\footnote{Note.} more.¶" TABLE("‹Heading›") "¶Two."},
        {.place = LITRYN_LIVE_INSERT_BLOCK,
         .what = "\\equation{x}",
         .before = "⏎One\\footnote{No‹›te.} more.¶Two.",
         .after = "⏎One\\footnote{Note.¶  \\equation{x}‹›⏎} more.¶Two.",
         .typed = "⏎One\\footnote{Note.¶  \\equation{x}x‹›⏎} more.¶Two."},
        {.place = LITRYN_LIVE_INSERT_BLOCK,
         .what = CONTENTS,
         .head = "\\command(marking, takes: inline){return doc.forward(body)}\n\\paginate(text){",
         .before = "⏎One \\marking{t‹›wo} three.¶Four.",
         .after = "⏎One \\marking{two} three.¶" CONTENTS "¶‹›Four."},
        {.place = LITRYN_LIVE_INSERT_BLOCK,
         .what = CONTENTS,
         .head = BOXED ", returns: blocks){return doc.forward(body)}\n\\paginate(text){",
         .before = "⏎\\boxed{O‹›ne.}¶Two.",
         .after = "⏎\\boxed{One.¶  " CONTENTS "¶  ‹›\\blankline⏎}¶Two."},
        {.place = LITRYN_LIVE_INSERT_BLOCK, /* What it returns stands in its line. */
         .what = CONTENTS,
         .head = BOXED "){return doc.forward(body)}\n\\paginate(text){",
         .before = "⏎\\boxed{O‹›ne.}¶Two.",
         .after = "⏎\\boxed{One.}¶" CONTENTS "¶‹›Two."},
        {.place = LITRYN_LIVE_INSERT_BLOCK,
         .what = CONTENTS,
         .head = SECOND_PAGE,
         .before = "  \\frame(side, width: 10cm, height: 10cm){On‹›e.}",
         .after = "  \\frame(side, width: 10cm, height: 10cm){One.¶    " CONTENTS
                  "¶    ‹›\\blankline⏎  }"},
        {.place = LITRYN_LIVE_INSERT_BLOCK, /* In a page whose braces nothing closes. */
         .what = CONTENTS,
         .head = SECOND_PAGE "  \\frame(side, width: 10cm, height: 10cm){",
         .before = "On‹›e.",
         .after = "One.¶    " CONTENTS "¶    ‹›\\blankline"},
        {.place = LITRYN_LIVE_INSERT_BLOCK,
         .what = "\\equation{x} \\nosuch{y}",
         .before = "⏎On‹›e.",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_INSERT_PLACE},
        {.place = LITRYN_LIVE_INSERT_BLOCK,
         .what = "\\equation{x",
         .before = "⏎On‹›e.",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_INSERT_SOURCE},
    };
    return inserts_stand(rows, COUNT(rows), "blocks where they may stand");
}

/* A title, and what goes into the line. */
static bool titles_and_lines(void)
{
    static const insert_row rows[] = {
        {.place = LITRYN_LIVE_INSERT_FIRST,
         .what = "\\title{}",
         .before = "‹›",
         .after = "⏎\\title{‹›}"},
        {.place = LITRYN_LIVE_INSERT_FIRST,
         .what = "\\title{}",
         .before = "⏎One.¶Tw‹›o.",
         .after = "⏎\\title{‹›}¶One.¶Two."},
        {.place = LITRYN_LIVE_INSERT_BEHIND,
         .what = "\\footnote{}",
         .before = "⏎One‹› two.",
         .after = "⏎One\\footnote{‹›} two."},
        {.place = LITRYN_LIVE_INSERT_BEHIND,
         .what = "\\footnote{}",
         .before = "⏎‹One› two.",
         .after = "⏎One\\footnote{‹›} two."},
        {.place = LITRYN_LIVE_INSERT_BEHIND,
         .what = "\\footnote{}",
         .before = "⏎One\\footnote{Te‹›xt} two.",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_INSERT_PLACE},
        {.place = LITRYN_LIVE_INSERT_LINE,
         .what = "\\(x^2\\)",
         .before = "⏎One‹› two.",
         .after = "⏎One\\(x^2\\)‹› two."},
        {.place = LITRYN_LIVE_INSERT_LINE,
         .what = "\\(x^2\\)",
         .before = "⏎One ‹x2› two.",
         .after = "⏎One \\(x^2\\)‹› two."},
        {.place = LITRYN_LIVE_INSERT_LINE,
         .what = "\\tab",
         .before = "⏎One‹›two.",
         .after = "⏎One\\tab()‹›two."},
        {.place = LITRYN_LIVE_INSERT_LINE, .what = "\\tab", .before = "‹›", .after = "⏎\\tab‹›"},
        {.place = LITRYN_LIVE_INSERT_LINE,
         .what = "\\-",
         .before = "⏎One‹›two.",
         .after = "⏎One\\-‹›two."},
        {.place = LITRYN_LIVE_INSERT_LINE,
         .what = "\\tab",
         .before = "⏎On‹e.¶Tw›o.",
         .after = "⏎On\\tab()‹›o."},
        {.place = LITRYN_LIVE_INSERT_LINE,
         .what = "\\tab",
         .before = "⏎\\verbatim{⏎  a‹› b⏎}",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_INSERT_PLACE},
        {.place = LITRYN_LIVE_INSERT_LINE, /* The word breaks at its hyphen. */
         .what = "\\-",
         .before = "⏎One‹›-two.",
         .after = "⏎One‹›-two."},
        {.place = LITRYN_LIVE_INSERT_LINE,
         .what = "One\\-two",
         .before = "⏎‹›x",
         .after = "⏎One\\-two‹›x"},
        {.place = LITRYN_LIVE_INSERT_LINE,
         .what = "\\rectangle(width: 3mm, height: 3mm, fill: black)",
         .before = "⏎One‹› two.",
         .after = "⏎One\\rectangle(width: 3mm, height: 3mm, fill: black)‹› two."},
        {.place = LITRYN_LIVE_INSERT_LINE, /* Turned a quarter a cell has no footnote. */
         .what = "\\footnote{}",
         .before = "⏎\\table{⏎  \\row{\\cell(rotation: 90deg){One‹›} | Two}⏎}",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_INSERT_PLACE,
         .problem = 3155},
        {.place = LITRYN_LIVE_INSERT_LINE,
         .what = "\\footnote{}",
         .before = "⏎\\table{⏎  \\row{\\cell(rotation: 180deg){One‹›} | Two}⏎}",
         .after = "⏎\\table{⏎  \\row{\\cell(rotation: 180deg){One\\footnote{‹›}} | Two}⏎}"},
        {.place = LITRYN_LIVE_INSERT_LINE,
         .what = "\\page-number",
         .head = "\\paginate(text, header: {",
         .before = "Page‹›, one}){⏎One.",
         .after = "Page\\page-number‹›, one}){⏎One."},
        {.place = LITRYN_LIVE_INSERT_LINE, /* A repeated text holds no footnote. */
         .what = "\\footnote{}",
         .head = "\\paginate(text, header: {",
         .before = "He‹›ad}){⏎One.",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_INSERT_PLACE,
         .problem = 3321},
        {.place = LITRYN_LIVE_INSERT_BLOCK, /* Blocks stay in their own margin text. */
         .what = CONTENTS,
         .head = "\\paginate(text, header: {",
         .before = "He‹›ad}){⏎One.",
         .after = "Head¶  " CONTENTS "¶  ‹›\\blankline⏎}){⏎One."},
        {.place = LITRYN_LIVE_INSERT_BLOCK,
         .what = CONTENTS,
         .head = "\\paginate(text, footer: {",
         .before = "Fo‹›ot}){⏎One.",
         .after = "Foot¶  " CONTENTS "¶  ‹›\\blankline⏎}){⏎One."},
        {.place = LITRYN_LIVE_INSERT_LINE, /* A comment takes nothing. */
         .what = "\\(x\\)",
         .before = "⏎One.⏎-- Abo‹›ut it.¶Two.",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_INSERT_PLACE,
         .given = IN_SOURCE},
    };
    return inserts_stand(rows, COUNT(rows), "titles, and what goes into the line");
}

/* An endnote is set by an `\\endnotes` after it in its text: where none stands there, one goes at
 * that text's end with it. */
static bool endnotes_are_set(void)
{
    static const char note[] = "\\endnote{}";
    static const insert_row rows[] = {
        {.place = LITRYN_LIVE_INSERT_BEHIND,
         .what = note,
         .before = "‹›",
         .after = "⏎\\endnote{‹›}¶\\endnotes"},
        {.place = LITRYN_LIVE_INSERT_BEHIND,
         .what = note,
         .before = "⏎O‹ne› two.¶Three.",
         .after = "⏎One\\endnote{‹›} two.¶Three.¶\\endnotes"},
        {.place = LITRYN_LIVE_INSERT_BEHIND,
         .what = note,
         .before = "⏎One‹›.¶\\endnotes¶Two.",
         .after = "⏎One\\endnote{‹›}.¶\\endnotes¶Two."},
        {.place = LITRYN_LIVE_INSERT_BEHIND,
         .what = note,
         .before = "⏎One\\endnote{A}.¶\\endnotes¶Two‹›.",
         .after = "⏎One\\endnote{A}.¶\\endnotes¶Two\\endnote{‹›}.¶\\endnotes"},
        {.place = LITRYN_LIVE_INSERT_BEHIND,
         .what = note,
         .before = "⏎\\list{⏎  \\item{One‹›}⏎}⏎",
         .after = "⏎\\list{⏎  \\item{One\\endnote{‹›}}⏎}¶\\endnotes⏎"},
        {.place = LITRYN_LIVE_INSERT_BEHIND,
         .what = note,
         .before = "⏎One‹›.¶-- Kept.",
         .after = "⏎One\\endnote{‹›}.¶-- Kept.¶\\endnotes"},
        {.place = LITRYN_LIVE_INSERT_BEHIND, /* Another text's sets its own. */
         .what = note,
         .head = "\\story(other){\nOther.\n\n\\endnotes\n}\n\\paginate(text){",
         .before = "⏎One‹›.",
         .after = "⏎One\\endnote{‹›}.¶\\endnotes"},
        {.place = LITRYN_LIVE_INSERT_BEHIND,
         .what = note,
         .head = SECOND_PAGE SIDE,
         .before = "{One‹›.}",
         .after = "{One\\endnote{‹›}.¶    \\endnotes⏎  }"},
        {.place = LITRYN_LIVE_INSERT_BEHIND, /* In literal text, which is opened for it. */
         .what = note,
         .head = SECOND_PAGE SIDE,
         .before = "[[One‹›.]]",
         .after = "{One\\endnote{‹›}.¶    \\endnotes⏎  }"},
        {.place = LITRYN_LIVE_INSERT_BEHIND, /* A note holds none, */
         .what = note,
         .before = "⏎One\\footnote{No‹›te.} two.",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_INSERT_PLACE,
         .problem = 3321},
        {.place = LITRYN_LIVE_INSERT_BEHIND, /* It needs a collection in its own text. */
         .what = note,
         .head = "\\paginate(text, header: {",
         .before = "He‹›ad}){⏎One.",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_INSERT_PLACE,
         .problem = 2004},
    };
    return inserts_stand(rows, COUNT(rows), "endnotes are set at the end of their text");
}

static bool breaks_part_the_text(void)
{
    static const insert_row rows[] = {
        {.place = LITRYN_LIVE_INSERT_BREAK,
         .what = PAGE,
         .before = "‹›",
         .after = "⏎\\blankline¶" PAGE "¶‹›\\blankline"},
        {.place = LITRYN_LIVE_INSERT_BREAK,
         .what = PAGE,
         .before = "⏎\\blankline¶" PAGE "¶‹›\\blankline",
         .after = "⏎\\blankline¶" PAGE "¶\\blankline¶" PAGE "¶‹›\\blankline"},
        {.place = LITRYN_LIVE_INSERT_BREAK,
         .what = PAGE,
         .before = "⏎One.‹›¶Two.",
         .after = "⏎One.¶" PAGE "¶‹›Two."},
        {.place = LITRYN_LIVE_INSERT_BREAK,
         .what = PAGE,
         .before = "⏎One.‹›",
         .after = "⏎One.¶" PAGE "¶‹›\\blankline"},
        {.place = LITRYN_LIVE_INSERT_BREAK,
         .what = PAGE,
         .before = "⏎One \\strong{two ‹›three}.",
         .after = "⏎One \\strong{two}¶" PAGE "¶\\strong{‹›three}."},
        {.place = LITRYN_LIVE_INSERT_BREAK,
         .what = PAGE,
         .before = "⏎One ‹two› three.",
         .after = "⏎One¶" PAGE "¶‹›three."},
        {.place = LITRYN_LIVE_INSERT_BREAK,
         .what = PAGE,
         .before = "⏎\\heading(place, level: 2){One ‹›two}",
         .after = "⏎\\heading(place, level: 2){One}¶" PAGE "¶\\heading(level: 2){‹›two}"},
        {.place = LITRYN_LIVE_INSERT_BREAK,
         .what = PAGE,
         .before = "⏎One.¶‹›\\blankline¶Two.",
         .after = "⏎One.¶\\blankline¶" PAGE "¶‹›Two."},
        {.place = LITRYN_LIVE_INSERT_BREAK,
         .what = PAGE,
         .before = "⏎One\\footnote{No‹›te.} two.",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_INSERT_PLACE,
         .problem = 3090},
        {.place = LITRYN_LIVE_INSERT_BREAK,
         .what = PAGE,
         .before = "⏎\\table{⏎  \\row{A‹› | B}⏎}",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_INSERT_PLACE},
    };
    return inserts_stand(rows, COUNT(rows), "breaks part the text");
}

/* A heading, a list or a quote asked at Source's caret on a line with nothing on it, where no
 * paragraph is yet: an empty one goes there as a block does, or is refused where it may not stand,
 * put nowhere else. */
static bool kinds_on_an_empty_line(void)
{
    static const struct
    {
        litryn_live_paragraph_kind kind;
        unsigned level;
        const char *before;
        const char *after; /* NULL: refused, */
        unsigned problem;  /* the problem it would be there. */
        const char *head;
    } rows[] = {
        {.kind = LITRYN_LIVE_KIND_HEADING,
         .level = 2,
         .before = "⏎Lead.¶‹›⏎Body.",
         .after = "⏎Lead.¶\\heading(level: 2){‹›}¶Body."},
        {.kind = LITRYN_LIVE_KIND_HEADING,
         .level = 1,
         .before = "⏎One.⏎‹›⏎Two.",
         .after = "⏎One.¶\\heading{‹›}¶Two."},
        {.kind = LITRYN_LIVE_KIND_LIST,
         .before = "⏎One.¶‹›¶Two.",
         .after = "⏎One.¶\\list{⏎  \\item{‹›}⏎}¶Two."},
        {.kind = LITRYN_LIVE_KIND_NUMBERED,
         .before = "⏎One.⏎‹›",
         .after = "⏎One.¶\\list(kind: numbered){⏎  \\item{‹›}⏎}"},
        {.kind = LITRYN_LIVE_KIND_QUOTE,
         .before = "⏎One.⏎  ‹› ⏎Two.",
         .after = "⏎One.¶\\quote{‹›}¶Two."},
        {.kind = LITRYN_LIVE_KIND_LIST,
         .before = "⏎\\list{⏎  \\item{One.¶    ‹›⏎  }⏎}",
         .after = "⏎\\list{⏎  \\item{One.¶    \\list{⏎      \\item{‹›}⏎    }⏎  }⏎}"},
        {.kind = LITRYN_LIVE_KIND_QUOTE,
         .before = "  \\frame(x: 1cm, y: 1cm, width: 5cm, height: 5cm){⏎    One.⏎    ‹›⏎  }",
         .after = "  \\frame(x: 1cm, y: 1cm, width: 5cm, height: 5cm){⏎    One.¶    "
                  "\\quote{‹›}⏎  }",
         .head = SECOND_PAGE},
        {.kind = LITRYN_LIVE_KIND_LIST,
         .before = "⏎\\table{⏎  \\row{\\cell(rotation: 90deg){One.¶    ‹›⏎  } | Two.}⏎}",
         .problem = 3155},
    };

    size_t failed = 0;
    for (size_t i = 0; i < COUNT(rows); ++i)
    {
        const marked_command command = {.given = {.kind = LITRYN_EDITOR_PARAGRAPH_KIND,
                                                  .paragraph_kind = rows[i].kind,
                                                  .level = rows[i].level},
                                        .head = rows[i].head ? rows[i].head : "\\paginate(text){",
                                        .before = rows[i].before,
                                        .after = rows[i].after,
                                        .problem = rows[i].problem};
        failed += !marked_command_holds(&command);
    }
    printf("%s kinds on an empty line: %zu, %zu wrong\n", failed ? "FAIL" : "PASS", COUNT(rows),
           failed);
    return !failed;
}

/* With no memory for one of its steps nothing of it is made: a table for a cell, which goes behind
 * the cell's own table; a list on an empty line; an endnote and what sets it. */
static bool insert_whole_or_not(void)
{
    static const char before[] = "\\paginate(text){\n\\table{\n  \\row{\\cell{A} | B}\n}\n}\n";
    static const char after[] = "\\paginate(text){\n\\table{\n  \\row{\\cell{A} | B}\n}\n\n"
                                "\\table{\n  \\row{ | }\n}\n\n\\blankline\n}\n";
    static const char table[] = "\\table{\n  \\row{ | }\n}";
    size_t failures = 0;
    CHECK(marked_command_whole_or_not(
        before,
        (litryn_editor_command){.sequence = 1,
                                .kind = LITRYN_EDITOR_INSERT,
                                .insert_place = LITRYN_LIVE_INSERT_BLOCK,
                                .text = table,
                                .length = strlen(table)},
        "} | B", after, "| }", &failures));
    CHECK(marked_command_whole_or_not("\\paginate(text){\nOne.\n\n\nTwo.\n}\n",
                                      (litryn_editor_command){
                                          .sequence = 1,
                                          .kind = LITRYN_EDITOR_PARAGRAPH_KIND,
                                          .paragraph_kind = LITRYN_LIVE_KIND_LIST,
                                      },
                                      "\nTwo.",
                                      "\\paginate(text){\nOne.\n\n\\list{\n  \\item{}\n}\n\n"
                                      "Two.\n}\n",
                                      "}\n}\n\nTwo.", &failures));
    CHECK(marked_command_whole_or_not(
        "\\paginate(text){\nOne two.\n}\n",
        (litryn_editor_command){.sequence = 1,
                                .kind = LITRYN_EDITOR_INSERT,
                                .insert_place = LITRYN_LIVE_INSERT_BEHIND,
                                .text = "\\endnote{}",
                                .length = sizeof("\\endnote{}") - 1},
        " two", "\\paginate(text){\nOne\\endnote{} two.\n\n\\endnotes\n}\n", "} two", &failures));
    CHECK(marked_command_whole_or_not(
        "\\paginate(text){\nOne two.\n}\n",
        (litryn_editor_command){
            .kind = LITRYN_EDITOR_INSERT, .insert_place = LITRYN_LIVE_INSERT_CODE, .to = 3},
        "two.", "\\paginate(text){\nOne \\verb{two}.\n}\n", "}.", &failures));
    CHECK(marked_command_whole_or_not(
        "\\paginate(text){\nOne two.\n}\n",
        (litryn_editor_command){.kind = LITRYN_EDITOR_INSERT,
                                .insert_place = LITRYN_LIVE_INSERT_CODE,
                                .text = "{a]",
                                .length = 3},
        "two.", "\\paginate(text){\nOne \\verb[=[{a]]=]two.\n}\n", "]=]two.", &failures));
    CHECK(marked_command_whole_or_not(
        "\\paginate(text){\\heading{Text}\n\nSee.\n}\n",
        (litryn_editor_command){.kind = LITRYN_EDITOR_REFERENCE,
                                .reference = {.from = sizeof("\\paginate(text){") - 1,
                                              .to = sizeof("\\paginate(text){\\heading{Text}") - 1,
                                              .show = LITRYN_LIVE_REFERENCE_TITLE},
                                .text = "text",
                                .length = 4},
        ".\n}", "\\paginate(text){\\heading(text-2){Text}\n\nSee\\ref(text-2, show: title).\n}\n",
        ".\n}", &failures));
    printf("PASS an insert whole or not at all: %zu failures\n", failures);
    return true;
}

#if LITRYN_NATIVE_RASTER
#define IMAGE_PATH "images/27f45f710ae1d156a4710b694c25f2774f8475b8817d9d690afe2716a81ab019.png"
#define IMAGE_CALL "\\image(\"" IMAGE_PATH "\")"
#define IMAGE_GROUP "\\group(width: 3in, height: 2in, fit: contain, alt: \"\"){" IMAGE_CALL "}"

/* Replay uses the original image, file bytes, selection and place. A refused file leaves the
 * publication current, so the exact same target still admits the chosen picture. */
static bool image_answer(litryn_editor_command c)
{
    static document d;
    static marked_text before;
    static const char words[] = "One‹›two.";
    CHECK(marked_read(words, sizeof(words) - 1, &before) &&
          document_open_after(&d, "\\paginate(text){", &before) && ready(d.session));
    const litryn_u64 files = litryn_editor_session_files_generation(d.session);
    c.format_visual = true;
    CHECK(page_target(&d, &c.target));
    c.revision = litryn_editor_session_state(d.session).revision;
    c.sequence = ++d.sequence;
    litryn_editor_receipt receipt;
    litryn_editor_command other = c;
    other.text = "a word";
    other.length = 6;
    CHECK(litryn_editor_session_execute(d.session, &other, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_ERROR_INVALID_ARGUMENT && receipt.refusal_problem &&
          !receipt.update.committed && !litryn_editor_session_resource_count(d.session) &&
          litryn_editor_session_files_generation(d.session) == files &&
          holds_text(&d, &before, true));
    c.sequence = ++d.sequence;
    CHECK(litryn_editor_session_execute(d.session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed && receipt.has_selection &&
          litryn_editor_session_files_generation(d.session) == files + 1);
    const size_t at = receipt.selection_from;
    CHECK(litryn_editor_session_execute(d.session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.replayed && receipt.has_selection &&
          receipt.selection_from == at && receipt.selection_to == at);
    other = c;
    other.insert_place = LITRYN_LIVE_INSERT_BLOCK;
    CHECK(litryn_editor_session_execute(d.session, &other, &receipt) ==
          LITRYN_ERROR_REVISION_MISMATCH);
    other = c;
    ++other.target.focus;
    CHECK(litryn_editor_session_execute(d.session, &other, &receipt) ==
          LITRYN_ERROR_REVISION_MISMATCH);
    other = c;
    unsigned char changed[sizeof(test_png_bytes)];
    memcpy(changed, test_png_bytes, sizeof(changed));
    changed[sizeof(changed) - 1] ^= 1;
    other.text = changed;
    CHECK(litryn_editor_session_execute(d.session, &other, &receipt) ==
          LITRYN_ERROR_REVISION_MISMATCH);
    c.sequence = ++d.sequence;
    CHECK(litryn_editor_session_execute(d.session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_ERROR_REVISION_MISMATCH && !receipt.update.committed &&
          litryn_editor_session_resource_count(d.session) == 1 &&
          litryn_editor_session_files_generation(d.session) == files + 1 &&
          litryn_editor_session_history(d.session).steps == 1);
    return document_close(&d);
}

/* The file and the call make one change. The cold reading opens the same file from scratch.
 * At a caret the image goes into that line, a figure after the paragraph, caption selected. */
static bool insert_image_file(void)
{
    static const litryn_live_file file = {IMAGE_PATH, sizeof(IMAGE_PATH) - 1, test_png_bytes,
                                          sizeof(test_png_bytes)};
    static const insert_row rows[] = {
        {.before = "‹›", .after = "⏎" IMAGE_CALL "‹›", .typed = "⏎" IMAGE_CALL "x‹›"},
        {.before = "One‹›two.",
         .after = "One" IMAGE_CALL "‹›two.",
         .typed = "One" IMAGE_CALL "‹›xtwo."},
        {.before = "One ‹whole› word.", .after = "One " IMAGE_CALL "‹› word."},
        /* A page caret fills the marked paragraph. A Source caret inserts just
         * at that byte, keeping the marker it stands before. */
        {.before = "One.¶‹›\\blankline¶Two.",
         .after = "One.¶" IMAGE_CALL "‹›¶Two.",
         .typed = "One.¶" IMAGE_CALL "x‹›¶Two.",
         .given = ON_PAGE},
        {.before = "One.¶‹›\\blankline¶Two.",
         .after = "One.¶" IMAGE_CALL "‹›\\blankline¶Two.",
         .given = IN_SOURCE},
        {.before = "\\list{\\item{A‹›B}}", .after = "\\list{\\item{A" IMAGE_CALL "‹›B}}"},
        {.before = "\\table{\\row{A | B‹›C}}", .after = "\\table{\\row{A | B" IMAGE_CALL "‹›C}}"},
        {.head = SECOND_PAGE, .before = SIDE "{A‹›B}", .after = SIDE "{A" IMAGE_CALL "‹›B}"},
        {.place = LITRYN_LIVE_INSERT_BLOCK,
         .before = "‹›",
         .after = "⏎\\figure{⏎  " IMAGE_GROUP "⏎  \\caption{‹Caption›}⏎}¶\\blankline"},
        {.before = "\\verbatim{⏎  a‹› b⏎}", .refusal = LITRYN_LIVE_EDIT_REFUSAL_INSERT_PLACE},
    };
    litryn_publishing_image image = {.id = "", .page_id = ""};
    memcpy(image.digest, test_png_digest, sizeof(image.digest));
    const litryn_editor_command insert = {.kind = LITRYN_EDITOR_IMAGE,
                                          .image = &image,
                                          .image_operation = LITRYN_PUBLISHING_IMAGE_INSERT,
                                          .text = test_png_bytes,
                                          .length = sizeof(test_png_bytes)};
    size_t wrong = 0;
    for (size_t i = 0; i < 2 * COUNT(rows); ++i)
    {
        const insert_row *row = &rows[i / 2];
        if (row->given && row->given != (i % 2 ? ON_PAGE : IN_SOURCE))
        {
            continue;
        }
        marked_command command = {.given = insert,
                                  .file = &file,
                                  .head = row->head ? row->head : "\\paginate(text){",
                                  .before = row->before,
                                  .after = row->after,
                                  .typed = row->typed,
                                  .refusal = row->refusal};
        command.given.format_visual = i % 2 != 0;
        command.given.insert_place = row->place;
        wrong += !marked_command_holds(&command);
    }
    CHECK(image_answer(insert));
    size_t failures = 0;
    CHECK(marked_command_whole_or_not("\\paginate(text){One two.}\n", insert, "two.",
                                      "\\paginate(text){One " IMAGE_CALL "two.}\n", "two.",
                                      &failures));
    CHECK(!wrong);
    printf("PASS Image and Figure, file and text together (%zu allocation refusals)\n", failures);
    return true;
}
#endif

int main(void)
{
    test_allocator_state fonts = {0};
    if (!session_fonts(&fonts))
    {
        return 1;
    }
    litryn_vector stix = {0};
    CHECK(read_fixture(LITRYN_TEST_ROOT "/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf",
                       &stix));
    litryn_font_resource *const faces = session_families_open(session_usual_families, 2);
    CHECK(faces);
    session_native.math_font = (litryn_font_resource){.bytes = stix.data, .length = stix.length};
    const bool parts[] = {
        blocks_after_the_paragraph(), blocks_where_they_may_stand(),
        titles_and_lines(),           endnotes_are_set(),
        breaks_part_the_text(),       kinds_on_an_empty_line(),
        code_in_the_text(),           name_and_refer(),
        insert_whole_or_not(),
#if LITRYN_NATIVE_RASTER
        insert_image_file(),
#endif
    };
    bool passed = true;
    for (size_t i = 0; i < COUNT(parts); ++i)
    {
        passed = passed && parts[i];
    }
    session_families_close(faces);
    litryn_vector_destroy(&stix);
    litryn_font_opentype_destroy(session_native.fonts);
    return passed && !fonts.live_count ? 0 : 1;
}
