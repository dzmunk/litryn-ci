/* The commands on the list item, heading, list, table, figure or note round the caret or the
 * selection, on the page and in Source: a level in or out (EDITING "Levels") and a style of its own
 * (EDITING "An element's own style"). What they write, what they leave selected, one Undo and one
 * Redo, and what is refused by name. */
#include "live_session_internal.h"
#include "publication_compile.h"
#include "test_editor_session.h"
#include "test_marked_commands.h"
#include "test_session_families.h"

typedef enum given_place
{
    ANYWHERE,
    ON_PAGE,
    IN_SOURCE
} given_place;

typedef struct level_row
{
    bool deeper;
    const char *before;
    const char *after;                /* NULL: refused, */
    litryn_live_edit_refusal refusal; /* for this. */
    litryn_live_level_of of;
    given_place given;
    const char *head; /* What opens the text; NULL: a paginate's braces. */
} level_row;

#define IN true
#define OUT false

static bool levels_stand(const level_row *rows, size_t count, const char *what)
{
    size_t made = 0;
    size_t refused = 0;
    size_t failed = 0;
    for (size_t i = 0; i < 2 * count; ++i)
    {
        const level_row *const row = &rows[i / 2];
        const bool page = i % 2;
        if (row->given && row->given != (page ? ON_PAGE : IN_SOURCE))
        {
            continue;
        }
        const marked_command command = {.given = {.kind = LITRYN_EDITOR_PARAGRAPH_LEVEL,
                                                  .format_visual = page,
                                                  .level_of = row->of,
                                                  .deeper = row->deeper},
                                        .head = row->head ? row->head : "\\paginate(text){",
                                        .before = row->before,
                                        .after = row->after,
                                        .refusal = row->refusal};
        if (!marked_command_holds(&command))
        {
            fprintf(stderr, "one level %s\n", row->deeper ? "in" : "out");
            ++failed;
        }
        *(row->after ? &made : &refused) += 1;
    }
    printf("%s %s: %zu made, %zu refused by name, %zu wrong\n", failed ? "FAIL" : "PASS", what,
           made, refused, failed);
    return !failed;
}

#define DEEP(text) \
    "\\list{\\item{1\\list{\\item{2\\list{\\item{3\\list{\\item{4\\list{\\item{5\\list{\\item{6" \
    "\\list{\\item{7\\list{\\item{8}" text "}}}}}}}}}}}}}}}"

static bool items_go_in_and_out(void)
{
    static const level_row rows[] = {
        /* Under the item above, in a list of the same kind, and out again. */
        {.deeper = IN,
         .before = "\\list{⏎  \\item{One}⏎  \\item{T‹›wo}⏎}",
         .after = "\\list{⏎  \\item{One⏎    \\list{⏎      \\item{T‹›wo}⏎    }⏎  }⏎}"},
        {.deeper = OUT,
         .before = "\\list{⏎  \\item{One⏎    \\list{⏎      \\item{T‹›wo}⏎    }⏎  }⏎}",
         .after = "\\list{⏎  \\item{One}⏎  \\item{T‹›wo}⏎}"},
        {.deeper = IN,
         .before = "\\list(kind: numbered, start: 4){⏎  \\item{One}⏎  \\item{Two‹›}⏎}",
         .after = "\\list(kind: numbered, start: 4){⏎  \\item{One⏎    \\list(kind: numbered){⏎"
                  "      \\item{Two‹›}⏎    }⏎  }⏎}"},
        /* All that is selected, together; the first of a list has no item above it. */
        {.deeper = IN,
         .before = "\\list{⏎  \\item{One}⏎  \\item{T‹wo}⏎  \\item{Thr›ee}⏎  \\item{Four}⏎}",
         .after =
             "\\list{⏎  \\item{One⏎    \\list{⏎      \\item{T‹wo}⏎      \\item{Thr›ee}⏎    }⏎  }⏎"
             "  \\item{Four}⏎}"},
        {.deeper = IN,
         .before = "\\list{⏎  \\item{‹One}⏎  \\item{Two}⏎  \\item{Three›}⏎}",
         .after = "\\list{⏎  \\item{‹One⏎    \\list{⏎      \\item{Two}⏎      \\item{Three›}⏎    }⏎ "
                  " }⏎}"},
        {.deeper = OUT,
         .before = "\\list{⏎  \\item{O‹ne⏎    \\list{⏎      \\item{Two}⏎      \\item{Th›ree}⏎"
                   "      \\item{Four}⏎    }⏎  }⏎}",
         .after =
             "\\list{⏎  \\item{O‹ne}⏎  \\item{Two}⏎  \\item{Th›ree⏎    \\list{⏎      \\item{Four}⏎"
             "    }⏎  }⏎}"},
        /* From a text into a list, and past its end. */
        {.deeper = IN,
         .before = "Be‹fore.¶\\list{⏎  \\item{One}⏎  \\item{T›wo}⏎}",
         .after = "Be‹fore.¶\\list{⏎  \\item{One⏎    \\list{⏎      \\item{T›wo}⏎    }⏎  }⏎}"},
        {.deeper = IN,
         .before = "\\list{⏎  \\item{One}⏎  \\item{T‹wo}⏎}¶Aft›er.",
         .after = "\\list{⏎  \\item{One⏎    \\list{⏎      \\item{T‹wo}⏎    }⏎  }⏎}¶Aft›er."},
        /* With all the item holds, from any of its paragraphs. */
        {.deeper = IN,
         .before = "\\list{⏎  \\item{One}⏎  \\item{Two¶    mo‹›re}⏎}",
         .after = "\\list{⏎  \\item{One⏎    \\list{⏎      \\item{Two¶        mo‹›re}⏎    }⏎  }⏎}"},
        {.deeper = IN,
         .before = "\\list{⏎  \\item{One}⏎  \\item{\\heading{T‹›wo}}⏎}",
         .after = "\\list{⏎  \\item{One⏎    \\list{⏎      \\item{\\heading{T‹›wo}}⏎    }⏎  }⏎}"},
        /* An item with nothing in it, and one that keeps its marker for the text that follows. */
        {.deeper = IN,
         .before = "\\list{⏎  \\item{One}⏎  \\item{‹›}⏎}",
         .after = "\\list{⏎  \\item{One⏎    \\list{⏎      \\item{‹›}⏎    }⏎  }⏎}"},
        {.deeper = OUT,
         .before = "\\list{⏎  \\item{One⏎    \\list{⏎      \\item{‹›}⏎    }⏎  }⏎}",
         .after = "\\list{⏎  \\item{One}⏎  \\item{‹›}⏎}"},
        {.deeper = OUT,
         .before = "\\list{⏎  \\item{One⏎    \\list{⏎      \\item{‹›}⏎    }⏎    after⏎  }⏎}",
         .after = "\\list{⏎  \\item{One}⏎  \\item{‹›\\blankline¶    after⏎  }⏎}"},
        {.deeper = IN,
         .before = "\\list{⏎  \\item{One}⏎  \\item{‹›\\blankline¶    after}⏎}",
         .after = "\\list{⏎  \\item{One⏎    \\list{⏎      \\item{‹›\\blankline¶        after}⏎    "
                  "}⏎  }⏎}"},
        /* The text behind the list it leaves stays behind it on the page. */
        {.deeper = OUT,
         .before = "\\list{⏎  \\item{One⏎    \\list{⏎      \\item{A}⏎      \\item{B‹›}⏎    }⏎    "
                   "after⏎  }⏎}",
         .after = "\\list{⏎  \\item{One⏎    \\list{⏎      \\item{A}⏎    }⏎  }⏎  \\item{B‹›¶    "
                  "after⏎  }⏎}"},
        /* In a cell, a quote and a note. */
        {.deeper = IN,
         .before = "\\table{\\row{\\cell{\\list{\\item{One}\\item{T‹›wo}}} | b}}",
         .after =
             "\\table{\\row{\\cell{\\list{\\item{One⏎  \\list{⏎    \\item{T‹›wo}⏎  }⏎}}} | b}}"},
        {.deeper = IN,
         .before = "\\quote{⏎  \\list{⏎    \\item{One}⏎    \\item{T‹›wo}⏎  }⏎}",
         .after = "\\quote{⏎  \\list{⏎    \\item{One⏎      \\list{⏎        \\item{T‹›wo}⏎      }⏎  "
                  "  }⏎  }⏎"
                  "}"},
        {.deeper = IN,
         .before = "Text\\footnote{\\list{\\item{One}\\item{T‹›wo}}} more.",
         .after = "Text\\footnote{\\list{\\item{One⏎  \\list{⏎    \\item{T‹›wo}⏎  }⏎}}} more."},
        /* Literal text above it is written in braces, what stood in it as it was. */
        {.deeper = IN,
         .before = "\\list{⏎  \\item[[On\\e]]⏎  \\item[[T‹›w{o]]⏎}",
         .after = "\\list{⏎  \\item{On\\\\e⏎    \\list{⏎      \\item[[T‹›w{o]]⏎    }⏎  }⏎}"},
        /* Comments, and what is wrong elsewhere. */
        {.deeper = IN,
         .before = "\\list{⏎  \\item{One} -- the first⏎  -- of two⏎  \\item{T‹›wo} -- two⏎}",
         .after = "\\list{⏎  \\item{One⏎    \\list{ -- the first⏎      -- of two⏎      "
                  "\\item{T‹›wo} -- two⏎    }⏎  }⏎}"},
        {.deeper = IN,
         .before = "One \\nosuch{word}.¶\\list{⏎  \\item{One}⏎  \\item{T‹›wo}⏎}¶\\strong{open",
         .after = "One \\nosuch{word}.¶\\list{⏎  \\item{One⏎    \\list{⏎      \\item{T‹›wo}⏎    }⏎ "
                  " }⏎}¶\\strong{open"},
        /* The first, the outermost and the eighth. */
        {.deeper = IN,
         .before = "\\list{⏎  \\item{O‹›ne}⏎  \\item{Two}⏎}",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_LEVEL_FIRST},
        {.deeper = OUT,
         .before = "\\list{⏎  \\item{One}⏎  \\item{T‹›wo}⏎}",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_LEVEL_OUTERMOST},
        {.deeper = OUT,
         .before = "\\list{⏎  \\item{\\quote{\\list{\\item{T‹›wo}}}}⏎}",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_LEVEL_OUTERMOST},
        {.deeper = IN,
         .before = DEEP("\\item{T‹›wo}"),
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_LEVEL_DEEP},
        /* No item. */
        {.deeper = IN, .before = "Pl‹›ain", .refusal = LITRYN_LIVE_EDIT_REFUSAL_LEVEL_NONE},
        {.deeper = OUT, .before = "Pl‹›ain", .refusal = LITRYN_LIVE_EDIT_REFUSAL_LEVEL_NONE},
        {.deeper = IN, .before = "‹›", .refusal = LITRYN_LIVE_EDIT_REFUSAL_LEVEL_NONE},
        {.deeper = IN,
         .before = "\\list{⏎  \\item{One}⏎  \\item{Two\\footnote{no‹›te}}⏎}",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_LEVEL_NONE},
        /* Among the lines of a list and of an item, which show no text. */
        {.deeper = IN,
         .before = "\\list{⏎  \\item{One}⏎ ‹› \\item{Two}⏎}",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_LEVEL_NONE,
         .given = IN_SOURCE},
        {.deeper = IN,
         .before = "\\list{⏎  \\item{One}⏎  \\item{⏎ ‹›   Two⏎  }⏎}",
         .after =
             "\\list{⏎  \\item{One⏎    \\list{⏎      \\item{⏎ ‹›       Two⏎      }⏎    }⏎  }⏎}",
         .given = IN_SOURCE},
        /* In Source: a caret in a command's header, and whole lines. */
        {.deeper = IN,
         .before = "\\list{⏎  \\item{One}⏎  \\it‹›em{Two}⏎}",
         .after = "\\list{⏎  \\item{One⏎    \\list{⏎      \\it‹›em{Two}⏎    }⏎  }⏎}",
         .given = IN_SOURCE},
        {.deeper = IN,
         .before = "\\list{⏎  \\item{One}⏎‹  \\item{Two}⏎  \\item{Three}⏎›}",
         .after =
             "\\list{⏎  \\item{One⏎    \\list{⏎      ‹\\item{Two}⏎      \\item{Three}⏎    }⏎  }⏎›}",
         .given = IN_SOURCE},
        {.deeper = IN,
         .before = "\\li‹›st{⏎  \\item{One}⏎  \\item{Two}⏎}",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_LEVEL_NONE,
         .given = IN_SOURCE},
    };
    return levels_stand(rows, COUNT(rows), "items go in and out");
}

static bool headings_go_down_and_up(void)
{
    static const level_row rows[] = {
        {.deeper = IN, .before = "\\heading{O‹›ne}", .after = "\\heading(level: 2){O‹›ne}"},
        {.deeper = IN,
         .before = "\\heading{O‹›ne}",
         .after = "\\heading(level: 2){O‹›ne}",
         .of = LITRYN_LIVE_LEVEL_HEADING},
        {.deeper = OUT, .before = "\\heading(level: 2){O‹›ne}", .after = "\\heading{O‹›ne}"},
        {.deeper = OUT,
         .before = "\\heading(first, level: 3, style: big){O‹›ne}",
         .after = "\\heading(first, level: 2, style: big){O‹›ne}",
         .head = "\\style(big, font-size: 20pt)\n\\paginate(text){"},
        {.deeper = IN, .before = "\\heading(level:3){O‹›ne}", .after = "\\heading(level:4){O‹›ne}"},
        {.deeper = IN,
         .before = "\\heading(level: 2 -- two⏎){O‹›ne}",
         .after = "\\heading(level: 3 -- two⏎){O‹›ne}"},
        {.deeper = IN, .before = "\\heading[[O‹›\\ne]]", .after = "\\heading(level: 2)[[O‹›\\ne]]"},
        /* Each of those selected, whatever stands between them; the last has no level below. */
        {.deeper = IN,
         .before = "\\heading{O‹ne}¶Text.¶\\heading(level: 2){T›wo}",
         .after = "\\heading(level: 2){O‹ne}¶Text.¶\\heading(level: 3){T›wo}"},
        {.deeper = IN,
         .before = "\\heading(level: 6){O‹ne}¶Text.¶\\heading(level: 2){T›wo}",
         .after = "\\heading(level: 6){O‹ne}¶Text.¶\\heading(level: 3){T›wo}"},
        /* In a block, a quote, a cell and a frame. */
        {.deeper = IN,
         .before = "\\block{\\heading(level: 2){O‹›ne}}",
         .after = "\\block{\\heading(level: 3){O‹›ne}}"},
        {.deeper = IN,
         .before = "\\block{\\heading(level: 2){‹One›}}¶Text.",
         .after = "\\block{\\heading(level: 3){‹One›}}¶Text."},
        {.deeper = IN,
         .before = "\\quote{\\heading(level: 2){‹One›}¶Text.}",
         .after = "\\quote{\\heading(level: 3){‹One›}¶Text.}"},
        {.deeper = IN,
         .before = "\\table{\\row{\\cell{\\heading(level: 2){‹One›}} | b}}",
         .after = "\\table{\\row{\\cell{\\heading(level: 3){‹One›}} | b}}"},
        {.deeper = IN,
         .before = "\\heading(level: 2){‹One›}}",
         .after = "\\heading(level: 3){‹One›}}",
         .head = "\\page{\\frame(width: 10cm, height: 10cm){"},
        /* With a list's items between them. */
        {.deeper = IN,
         .before = "\\heading{O‹ne}¶\\list{⏎  \\item{A}⏎  \\item{B}⏎}¶\\heading(level: 2){T›wo}",
         .after =
             "\\heading(level: 2){O‹ne}¶\\list{⏎  \\item{A⏎    \\list{⏎      \\item{B}⏎    }⏎  }⏎}¶"
             "\\heading(level: 3){T›wo}"},
        {.deeper = IN,
         .before = "\\heading{O‹ne}¶\\list{⏎  \\item{A}⏎  \\item{B}⏎}¶\\heading(level: 2){T›wo}",
         .after = "\\heading(level: 2){O‹ne}¶\\list{⏎  \\item{A}⏎  \\item{B}⏎}¶\\heading(level: "
                  "3){T›wo}",
         .of = LITRYN_LIVE_LEVEL_HEADING},
        /* One in an item, which the command for headings alone changes. */
        {.deeper = IN,
         .before = "\\list{⏎  \\item{One}⏎  \\item{\\heading{T‹›wo}}⏎}",
         .after = "\\list{⏎  \\item{One}⏎  \\item{\\heading(level: 2){T‹›wo}}⏎}",
         .of = LITRYN_LIVE_LEVEL_HEADING},
        /* One with nothing typed in it. */
        {.deeper = IN, .before = "\\heading{‹›}¶Text.", .after = "\\heading(level: 2){‹›}¶Text."},
        {.deeper = OUT, .before = "\\heading(level: 2){‹›}¶Text.", .after = "\\heading{‹›}¶Text."},
        {.deeper = OUT,
         .before = "\\heading{‹›}¶Text.",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_HEADING_TOP},
        {.deeper = OUT,
         .before = "\\heading{O‹›ne}",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_HEADING_TOP},
        {.deeper = IN,
         .before = "\\heading(level: 6){O‹›ne}",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_HEADING_BOTTOM},
        {.deeper = IN,
         .before = "Pl‹›ain",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_HEADING_NONE,
         .of = LITRYN_LIVE_LEVEL_HEADING},
        {.deeper = IN,
         .before = "\\list{⏎  \\item{One}⏎  \\item{T‹›wo}⏎}",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_HEADING_NONE,
         .of = LITRYN_LIVE_LEVEL_HEADING},
        /* In Source: a caret in a heading's header, and whole lines. */
        {.deeper = IN,
         .before = "\\head‹›ing{One}",
         .after = "\\head‹›ing(level: 2){One}",
         .given = IN_SOURCE},
        {.deeper = IN,
         .before = "\\heading(lev‹›el: 2){One}",
         .after = "\\heading(lev‹›el: 3){One}",
         .given = IN_SOURCE},
        {.deeper = IN,
         .before = "‹\\heading{One}¶Text.¶\\heading{Two}⏎›",
         .after = "‹\\heading(level: 2){One}¶Text.¶\\heading(level: 2){Two}⏎›",
         .given = IN_SOURCE},
    };
    return levels_stand(rows, COUNT(rows), "headings go down and up");
}

typedef struct style_row
{
    const char *style; /* Empty: none of its own. */
    const char *head;
    const char *before;
    const char *after;                /* NULL: refused, */
    litryn_live_edit_refusal refusal; /* for this, */
    unsigned problem;                 /* or the problem it would be. */
    given_place given;
} style_row;

#define STYLES \
    "\\style(quiet, color: gray)\n\\style(big, font-size: 20pt)\n\\style(boxed, fill: gray)\n" \
    "\\style(chart, numbering: arabic)\n\\paginate(text){"

static bool elements_take_styles(void)
{
    static const style_row rows[] = {
        /* A heading: put in, changed, taken away. */
        {.style = "quiet", .before = "\\heading{O‹›ne}", .after = "\\heading(style: quiet){O‹›ne}"},
        {.style = "quiet",
         .before = "\\heading(level: 2){O‹›ne}",
         .after = "\\heading(level: 2, style: quiet){O‹›ne}"},
        {.style = "quiet",
         .before = "\\heading(style: big, level: 2){‹One›}",
         .after = "\\heading(style: quiet, level: 2){‹One›}"},
        {.style = "",
         .before = "\\heading(level: 2, style: big){O‹›ne}",
         .after = "\\heading(level: 2){O‹›ne}"},
        {.style = "", .before = "\\heading(style: big){O‹›ne}", .after = "\\heading{O‹›ne}"},
        {.style = "", .before = "\\heading{O‹›ne}", .after = "\\heading{O‹›ne}"},
        {.style = "quiet",
         .before = "\\heading(level: 2 -- two⏎){O‹›ne}",
         .after = "\\heading(level: 2, style: quiet -- two⏎){O‹›ne}"},
        {.style = "quiet",
         .before = "\\heading[[O‹›ne]]",
         .after = "\\heading(style: quiet)[[O‹›ne]]"},
        {.style = "quiet",
         .before = "\\heading{‹›}¶Text.",
         .after = "\\heading(style: quiet){‹›}¶Text."},
        /* A list, of one of its items or of several; the innermost around both ends. */
        {.style = "quiet",
         .before = "\\list(kind: numbered){⏎  \\item{One}⏎  \\item{T‹›wo}⏎}",
         .after = "\\list(kind: numbered, style: quiet){⏎  \\item{One}⏎  \\item{T‹›wo}⏎}"},
        {.style = "quiet",
         .before = "\\list{⏎  \\item{O‹ne}⏎  \\item{Tw›o}⏎}",
         .after = "\\list(style: quiet){⏎  \\item{O‹ne}⏎  \\item{Tw›o}⏎}"},
        {.style = "quiet",
         .before = "\\list{⏎  \\item{One⏎    \\list{⏎      \\item{T‹›wo}⏎    }⏎  }⏎}",
         .after = "\\list{⏎  \\item{One⏎    \\list(style: quiet){⏎      \\item{T‹›wo}⏎    }⏎  }⏎}"},
        {.style = "quiet",
         .before = "\\list{⏎  \\item{O‹ne⏎    \\list{⏎      \\item{T›wo}⏎    }⏎  }⏎}",
         .after = "\\list(style: quiet){⏎  \\item{O‹ne⏎    \\list{⏎      \\item{T›wo}⏎    }⏎  }⏎}"},
        {.style = "quiet",
         .before = "\\list{⏎  \\item{One}⏎  \\item{\\heading{T‹›wo}}⏎}",
         .after = "\\list{⏎  \\item{One}⏎  \\item{\\heading(style: quiet){T‹›wo}}⏎}"},
        {.style = "quiet",
         .before = "\\list{⏎  \\item{One}⏎  \\item{\\quote{T‹›wo}}⏎}",
         .after = "\\list(style: quiet){⏎  \\item{One}⏎  \\item{\\quote{T‹›wo}}⏎}"},
        {.style = "quiet",
         .before = "\\list{⏎  \\item{One}⏎  \\item[[T‹›wo]]⏎}",
         .after = "\\list(style: quiet){⏎  \\item{One}⏎  \\item[[T‹›wo]]⏎}"},
        /* A table, a note, a figure, an equation. A figure takes numbering, a heading a fill. */
        {.style = "quiet",
         .before = "\\table{\\row{a‹›|b}}",
         .after = "\\table(style: quiet){\\row{a‹›|b}}"},
        {.style = "quiet",
         .before = "\\table{\\row{\\cell{\\list{\\item{O‹›ne}}}|b}}",
         .after = "\\table{\\row{\\cell{\\list(style: quiet){\\item{O‹›ne}}}|b}}"},
        {.style = "quiet",
         .before = "Text\\footnote{no‹›te} more.",
         .after = "Text\\footnote(style: quiet){no‹›te} more."},
        {.style = "chart",
         .before = "\\figure(quay){\\caption{Wo‹›rds}}",
         .after = "\\figure(quay, style: chart){\\caption{Wo‹›rds}}"},
        {.style = "boxed", .before = "\\heading{O‹›ne}", .after = "\\heading(style: boxed){O‹›ne}"},
        /* In Source: on a header, and in maths. */
        {.style = "quiet",
         .before = "\\li‹›st(kind: numbered){⏎  \\item{One}⏎}",
         .after = "\\li‹›st(kind: numbered, style: quiet){⏎  \\item{One}⏎}",
         .given = IN_SOURCE},
        {.style = "quiet",
         .before = "\\heading(lev‹›el: 2){One}",
         .after = "\\heading(lev‹›el: 2, style: quiet){One}",
         .given = IN_SOURCE},
        {.style = "quiet",
         .before = "\\list{⏎  \\it‹›em{One}⏎}",
         .after = "\\list(style: quiet){⏎  \\it‹›em{One}⏎}",
         .given = IN_SOURCE},
        {.style = "chart",
         .before = "\\figure(qu‹›ay){\\caption{Words}}",
         .after = "\\figure(qu‹›ay, style: chart){\\caption{Words}}",
         .given = IN_SOURCE},
        {.style = "quiet",
         .before = "\\equation{x ‹›+ y}",
         .after = "\\equation(style: quiet){x ‹›+ y}",
         .given = IN_SOURCE},
        /* Follow header and footer text through its option and page key. */
        {.style = "quiet",
         .head = "\\style(quiet, color: gray)\n\\paginate(text, header: {",
         .before = "\\heading{O‹›ne}}){Two.",
         .after = "\\heading(style: quiet){O‹›ne}}){Two."},
        {.style = "quiet",
         .head = "\\style(quiet, color: gray)\n\\paginate(text, footer: (first: {",
         .before = "\\list{\\item{O‹›ne}}})){Two.",
         .after = "\\list(style: quiet){\\item{O‹›ne}}})){Two."},
        /* Nothing that has one. */
        {.style = "quiet", .before = "Pl‹›ain", .refusal = LITRYN_LIVE_EDIT_REFUSAL_ELEMENT_NONE},
        {.style = "quiet",
         .before = "\\quote{Pl‹›ain}",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_ELEMENT_NONE},
        {.style = "quiet",
         .before = "\\heading{O‹ne}¶Te›xt.",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_ELEMENT_NONE},
        {.style = "quiet", .before = "‹›", .refusal = LITRYN_LIVE_EDIT_REFUSAL_ELEMENT_NONE},
        /* A style that sets nothing it takes. */
        {.style = "quiet", .before = "\\figure(quay){\\caption{Wo‹›rds}}", .problem = 3280},
    };
    size_t made = 0;
    size_t refused = 0;
    size_t failed = 0;
    for (size_t i = 0; i < 2 * COUNT(rows); ++i)
    {
        const style_row *const row = &rows[i / 2];
        const bool page = i % 2;
        if (row->given && row->given != (page ? ON_PAGE : IN_SOURCE))
        {
            continue;
        }
        const marked_command command = {.given = {.kind = LITRYN_EDITOR_ELEMENT_STYLE,
                                                  .format_visual = page,
                                                  .text = row->style,
                                                  .length = strlen(row->style)},
                                        .head = row->head ? row->head : STYLES,
                                        .before = row->before,
                                        .after = row->after,
                                        .refusal = row->refusal,
                                        .problem = row->problem};
        if (!marked_command_holds(&command))
        {
            fprintf(stderr, "style \"%s\"\n", row->style);
            ++failed;
        }
        *(row->after ? &made : &refused) += 1;
    }
    printf("%s elements take a style: %zu made, %zu refused by name, %zu wrong\n",
           failed ? "FAIL" : "PASS", made, refused, failed);
    return !failed;
}

/* The Tab key's: outside an item it does nothing, says nothing and names no place, a heading's text
 * among it. */
static bool tab_finds_no_item(void)
{
    static const char *const texts[] = {"Pl‹›ain", "‹›", "\\heading{O‹›ne}", "O‹ne¶Tw›o"};
    for (size_t i = 0; i < 2 * COUNT(texts); ++i)
    {
        document d;
        marked_text text;
        litryn_editor_receipt receipt;
        CHECK(marked_read(texts[i / 2], strlen(texts[i / 2]), &text) &&
              document_open_after(&d, "\\paginate(text){", &text));
        CHECK(command_given(&d,
                            (litryn_editor_command){.kind = LITRYN_EDITOR_PARAGRAPH_LEVEL,
                                                    .format_visual = i % 2,
                                                    .level_of = LITRYN_LIVE_LEVEL_ITEM,
                                                    .deeper = true},
                            &receipt));
        CHECK(receipt.status == LITRYN_OK && !receipt.update.committed);
        CHECK(!receipt.has_selection && !receipt.edit_refusal);
        CHECK(holds_text(&d, &text, true));
        CHECK(document_close(&d));
    }
    puts("PASS outside an item Tab does its other work");
    return true;
}

/* With no memory for one of its steps a command leaves everything as it was. */
static bool levels_whole_or_not(void)
{
    static const struct
    {
        bool deeper;
        const char *before, *at, *after, *to;
    } rows[] = {
        {IN, "\\paginate(s){\\list{\n  \\item{One}\n  \\item{Two}\n}}\n", "wo}",
         "\\paginate(s){\\list{\n  \\item{One\n    \\list{\n      \\item{Two}\n    }\n  }\n}}\n",
         "wo}"},
        {OUT, "\\paginate(s){\\list{\\item{One \\list{\\item{Two}}}}}\n", "wo}",
         "\\paginate(s){\\list{\\item{One}\\item{Two}}}\n", "wo}"},
        {IN, "\\paginate(s){\\list{\n  \\item{One}\n  \\item{}\n}}\n", "}\n}}",
         "\\paginate(s){\\list{\n  \\item{One\n    \\list{\n      \\item{}\n    }\n  }\n}}\n",
         "}\n    }"},
        {IN, "\\paginate(s){\\heading{One}}\n", "ne}", "\\paginate(s){\\heading(level: 2){One}}\n",
         "ne}"},
    };

    size_t failures = 0;
    for (size_t i = 0; i < COUNT(rows); ++i)
    {
        CHECK(marked_command_whole_or_not(rows[i].before,
                                          (litryn_editor_command){
                                              .kind = LITRYN_EDITOR_PARAGRAPH_LEVEL,
                                              .deeper = rows[i].deeper,
                                          },
                                          rows[i].at, rows[i].after, rows[i].to, &failures));
    }
    CHECK(marked_command_whole_or_not(
        STYLES "\\list{\\item{Two}}}\n",
        (litryn_editor_command){.kind = LITRYN_EDITOR_ELEMENT_STYLE, .text = "quiet", .length = 5},
        "wo}", STYLES "\\list(style: quiet){\\item{Two}}}\n", "wo}", &failures));
    printf("PASS a level or style command writes all it has to or nothing: %zu failures injected\n",
           failures);
    return true;
}

int main(void)
{
    test_allocator_state fonts = {0};
    if (!session_fonts(&fonts))
    {
        return 1;
    }
    litryn_font_resource *const faces = session_families_open(session_usual_families, 2);
    CHECK(faces);
    const bool parts[] = {items_go_in_and_out(), headings_go_down_and_up(), elements_take_styles(),
                          tab_finds_no_item(), levels_whole_or_not()};
    bool passed = true;
    for (size_t i = 0; i < COUNT(parts); ++i)
    {
        passed = passed && parts[i];
    }
    session_families_close(faces);
    litryn_font_opentype_destroy(session_native.fonts);
    return passed && !fonts.live_count ? 0 : 1;
}
