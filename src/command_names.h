#ifndef LITRYN_COMMAND_NAMES_H
#define LITRYN_COMMAND_NAMES_H
#include <stdbool.h>
#include <stddef.h>

/* Fixed source catalog: spelling, flow, compact syntax, authored core role.
 * Lua registration never changes this catalog or delimiter recognition. */
#define LITRYN_COMMAND_CATALOG(X) \
    X("document", BLOCK, SOURCE, DOCUMENT) \
    X("strong", PRESENTATION, STRONG, NONE) \
    X("emph", PRESENTATION, EMPHASIS, NONE) \
    X("strike", PRESENTATION, STRIKE, NONE) \
    X("underline", PRESENTATION, UNDERLINE, NONE) \
    X("color", PRESENTATION, SOURCE, STYLE) \
    X("nobreak", PRESENTATION, SOURCE, STYLE) \
    X("format", PRESENTATION, SOURCE, STYLE) \
    X("block", PRESENTATION, SOURCE, BLOCK) \
    X("align", PRESENTATION, SOURCE, BLOCK) \
    X("quote", PRESENTATION, SOURCE, BLOCK) \
    X("title", PRESENTATION, SOURCE, BLOCK) \
    X("author", PRESENTATION, SOURCE, BLOCK) \
    X("heading", PRESENTATION, SOURCE, HEADING) \
    X("verb", PRESENTATION, SOURCE, CODE) \
    X("verbatim", PRESENTATION, SOURCE, LISTING) \
    X("equation", CONTEXTUAL, SOURCE, EQUATION) \
    X("link", PRESENTATION, SOURCE, LINK) \
    X("ref", INLINE, SOURCE, REF) \
    X("page-number", INLINE, SOURCE, PAGE_NUMBER) \
    X("page-count", INLINE, SOURCE, PAGE_COUNT) \
    X("today", INLINE, SOURCE, TODAY) \
    X("list", CONTEXTUAL, SOURCE, LIST) \
    X("item", CONTEXTUAL, SOURCE, ITEM) \
    X("figure", CONTEXTUAL, SOURCE, FIGURE) \
    X("table", CONTEXTUAL, SOURCE, TABLE) \
    X("row", CONTEXTUAL, SOURCE, ROW) \
    X("cell", CONTEXTUAL, SOURCE, CELL) \
    X("caption", PRESENTATION, SOURCE, CAPTION) \
    X("contents", CONTEXTUAL, SOURCE, CONTENTS) \
    X("footnote", PRESENTATION, SOURCE, FOOTNOTE) \
    X("endnote", PRESENTATION, SOURCE, ENDNOTE) \
    X("endnotes", CONTEXTUAL, SOURCE, ENDNOTES) \
    X("newline", INLINE, SOURCE, NONE) \
    X("space", INLINE, SOURCE, NONE) \
    X("tab", INLINE, SOURCE, NONE) \
    X("blankline", BLOCK, SOURCE, BLANKLINE) \
    X("break", BLOCK, SOURCE, BREAK) \
    X("command", CONTEXTUAL, SOURCE, NONE) \
    X("use", CONTEXTUAL, SOURCE, NONE) \
    X("include", CONTEXTUAL, SOURCE, NONE) \
    X("lua", CONTEXTUAL, SOURCE, NONE)

/* What commands are by where they may stand, one bit each (LANGUAGE §12 "Bodies"). */
typedef enum litryn_stands
{
    LITRYN_STANDS_NOWHERE = 0,           /* A value alone. */
    LITRYN_STANDS_DECLARATION = 1u << 0, /* At the root alone. */
    LITRYN_STANDS_PAGE = 1u << 1,        /* At the root, in a spread and in a paginate's text. */
    LITRYN_STANDS_SPREAD = 1u << 2,
    LITRYN_STANDS_FRAME = 1u << 3,     /* Drawn on a page, never in text. */
    LITRYN_STANDS_PICTURE = 1u << 4,   /* Drawn on a page and in text, */
    LITRYN_STANDS_SHAPE = 1u << 5,     /* and in a shape made of others, or as an outline. */
    LITRYN_STANDS_BLOCK = 1u << 6,     /* Among a text's paragraphs. */
    LITRYN_STANDS_BLANKLINE = 1u << 7, /* So too, and in a row's bare cell, */
    LITRYN_STANDS_BREAK = 1u << 8,     /* but in no header or footer, */
    LITRYN_STANDS_LIST = 1u << 9,      /* in no text given to an artwork, */
    LITRYN_STANDS_TABLE = 1u << 10,    /* in no cell. */
    LITRYN_STANDS_EQUATION = 1u << 11, /* Among paragraphs and within a line, but no heading's. */
    LITRYN_STANDS_INLINE = 1u << 12,   /* In any text. */
    LITRYN_STANDS_ENDNOTE = 1u << 13,  /* So too, but in no note's and none given to an artwork, */
    LITRYN_STANDS_FOOTNOTE = 1u << 14, /* nor in an artwork's, a header's or a footer's. */
    LITRYN_STANDS_BODY = 1u << 15,     /* In an artwork's text. */
    LITRYN_STANDS_ITEM = 1u << 16,
    LITRYN_STANDS_ROW = 1u << 17,
    LITRYN_STANDS_CELL = 1u << 18,
    LITRYN_STANDS_CAPTION = 1u << 19,
    LITRYN_STANDS_SEGMENT = 1u << 20,
    LITRYN_STANDS_COLOUR = 1u << 21,   /* As the value of an option that a colour's name gives, */
    LITRYN_STANDS_GRADIENT = 1u << 22, /* or a gradient's; */
    LITRYN_STANDS_CHOICE = 1u << 23,   /* and of an input. */
    LITRYN_STANDS_OUTLINE = 1u << 24   /* As a shape, but not in text: a declared outline's name. */
} litryn_stands;

/* What a body holds: the commands that may stand in it. */
typedef enum litryn_holds
{
    LITRYN_HOLDS_NOTHING = 0, /* None, or none that is read as Litryn text. */
    LITRYN_HOLDS_ROOT = LITRYN_STANDS_DECLARATION | LITRYN_STANDS_PAGE | LITRYN_STANDS_SPREAD,
    LITRYN_HOLDS_OBJECTS = LITRYN_STANDS_FRAME | LITRYN_STANDS_PICTURE | LITRYN_STANDS_SHAPE |
        LITRYN_STANDS_OUTLINE,
    LITRYN_HOLDS_PAGES = LITRYN_HOLDS_OBJECTS | LITRYN_STANDS_PAGE,
    LITRYN_HOLDS_TITLE = LITRYN_STANDS_INLINE | LITRYN_STANDS_ENDNOTE | LITRYN_STANDS_FOOTNOTE |
        LITRYN_STANDS_BODY | LITRYN_STANDS_PICTURE | LITRYN_STANDS_SHAPE, /* A caption's too. */
    LITRYN_HOLDS_LINES = LITRYN_HOLDS_TITLE | LITRYN_STANDS_EQUATION,
    LITRYN_HOLDS_CELLS = LITRYN_HOLDS_LINES | LITRYN_STANDS_BLANKLINE | LITRYN_STANDS_CELL,
    LITRYN_HOLDS_CELL = LITRYN_HOLDS_LINES | LITRYN_STANDS_BLOCK | LITRYN_STANDS_BLANKLINE |
        LITRYN_STANDS_BREAK | LITRYN_STANDS_LIST,
    LITRYN_HOLDS_BLOCKS = LITRYN_HOLDS_CELL | LITRYN_STANDS_TABLE,
    LITRYN_HOLDS_FLOW = LITRYN_HOLDS_BLOCKS | LITRYN_STANDS_PAGE | LITRYN_STANDS_SPREAD,
    LITRYN_HOLDS_MARGIN = LITRYN_HOLDS_BLOCKS &
        ~(unsigned)(LITRYN_STANDS_BREAK | LITRYN_STANDS_FOOTNOTE), /* A header's, a footer's. */
    LITRYN_HOLDS_NOTE = LITRYN_HOLDS_BLOCKS &
        ~(unsigned)(LITRYN_STANDS_ENDNOTE | LITRYN_STANDS_FOOTNOTE),
    LITRYN_HOLDS_USE = LITRYN_HOLDS_NOTE & ~(unsigned)LITRYN_STANDS_LIST, /* An artwork's use. */
    LITRYN_HOLDS_ITEMS = LITRYN_STANDS_ITEM,
    LITRYN_HOLDS_ROWS = LITRYN_STANDS_ROW | LITRYN_STANDS_CAPTION,
    LITRYN_HOLDS_FIGURE = LITRYN_STANDS_PICTURE | LITRYN_STANDS_SHAPE | LITRYN_STANDS_CAPTION,
    LITRYN_HOLDS_SEGMENTS = LITRYN_STANDS_SEGMENT,
    LITRYN_HOLDS_SHAPES = LITRYN_STANDS_SHAPE | LITRYN_STANDS_OUTLINE
} litryn_holds;

/* Room for the name of any of them, its NUL with it. */
#define LITRYN_COMMAND_NAME_BYTES 24

/* A built-in command, whose name no declaration may take (LANGUAGE §3 "Names"). */
typedef struct litryn_built_in_command
{
    char name[LITRYN_COMMAND_NAME_BYTES];
    unsigned char length; /* The name's. */
    /* Its subject's one name (LANGUAGE §2): the value written first without its name, or named
     * anywhere by this name; "" for a command that has no subject. */
    const char *subject;
    litryn_stands stands; /* What it is, */
    litryn_holds holds;   /* and what its body holds. */
    /* What it does, in one sentence of at most 100 bytes for a person who reads it beside the caret
     * (LANGUAGE §3 lists them). */
    const char *means;
    const char *example; /* A call in its usual context. */
} litryn_built_in_command;

/* Every built-in command, in the order LANGUAGE §3 lists them: the i-th, NULL past the last; and
 * the one spelled `bytes`, NULL for none. */
const litryn_built_in_command *litryn_command_at(size_t i);
const litryn_built_in_command *litryn_command_find(const unsigned char *bytes, size_t length);
/* The one that `bytes`, a call as it is written, call by the name after its backslash: NULL for
 * another's, a library's `\\house.dot` among them. The first LITRYN_COMMAND_CALL_BYTES tell it. */
const litryn_built_in_command *litryn_command_called(const unsigned char *bytes, size_t length);
#define LITRYN_COMMAND_CALL_BYTES (LITRYN_COMMAND_NAME_BYTES + 2)
/* Its subject's name ("" when it has none), or NULL when no built-in command is spelled so. */
const char *litryn_command_subject(const unsigned char *bytes, size_t length);
/* Whether it is `\block`, or `\align`, the short form of a \block that sets the alignment alone
 * (LANGUAGE §8): `\align(center){…}` is `\block(align: center){…}` to every reader. */
bool litryn_command_is_block(const char *name, size_t length);
/* Whether its body holds parts, never text: objects, items, rows, a picture and its caption,
 * segments or outlines. Between the parts white space and comments say nothing, and `--` opens a
 * comment wherever it stands on its line, as at the root and among options (LANGUAGE §2). */
bool litryn_command_holds_parts(const unsigned char *bytes, size_t length);

/* A place in a file: the kinds of command that may stand there, and those that any text there may
 * hold, however deep, for what encloses it. */
typedef struct litryn_command_place
{
    unsigned stands, text;
} litryn_command_place;

/* At a file's root; and in a body holding `body` that is written at `at`, that of an `\artwork`
 * where `artwork`. */
litryn_command_place litryn_command_root(void);
litryn_command_place litryn_command_within(litryn_command_place at, unsigned body, bool artwork);

bool litryn_name_start(int byte, bool command);
bool litryn_name_continues(int byte, int following);
bool litryn_name_valid(const unsigned char *bytes, size_t length, bool command);

/* Names set aside for planned built-in commands (LANGUAGE §9). */
#define LITRYN_PLANNED_COMMANDS(NAME) \
    NAME("index") NAME("cite") NAME("bibliography") NAME("glossary")
/* The one reserved list (LANGUAGE §12 "Names"): whether `bytes` spells a built-in command
 * (litryn_command_at) or a planned one, which no \\command, \\artwork, outline or input
 * written as a command may be named. */
bool litryn_command_reserved(const unsigned char *bytes, size_t length);
#endif
