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

/* Every built-in command and its subject's one name (LANGUAGE §2): the value written first
 * without its name, or named anywhere by this name; "" for a command that has no subject. Its
 * names are the built-in names no declaration may take (§3 "Names"). */
#define LITRYN_BUILT_IN_COMMANDS(X) \
    X("document", "") \
    X("let", "") \
    X("style", "name") \
    X("font", "family") \
    X("use", "library") \
    X("artwork", "name") \
    X("body", "") \
    X("choice", "values") \
    X("command", "name") \
    X("lua", "") \
    X("paginate", "id") \
    X("page", "id") \
    X("spread", "") \
    X("story", "id") \
    X("include", "file") \
    X("frame", "id") \
    X("image", "file") \
    X("rectangle", "") \
    X("ellipse", "") \
    X("line", "") \
    X("path", "") \
    X("group", "") \
    X("union", "") \
    X("intersect", "") \
    X("subtract", "") \
    X("move", "") \
    X("to", "") \
    X("close", "") \
    X("linear-gradient", "stops") \
    X("radial-gradient", "stops") \
    X("tint", "color") \
    X("heading", "id") \
    X("emph", "") \
    X("strong", "") \
    X("strike", "") \
    X("underline", "") \
    X("color", "color") \
    X("format", "style") \
    X("block", "style") \
    X("quote", "") \
    X("title", "") \
    X("author", "") \
    X("list", "") \
    X("item", "id") \
    X("link", "target") \
    X("ref", "target") \
    X("verb", "") \
    X("verbatim", "") \
    X("equation", "id") \
    X("figure", "id") \
    X("caption", "") \
    X("table", "id") \
    X("row", "") \
    X("cell", "") \
    X("contents", "of") \
    X("space", "kind") \
    X("newline", "") \
    X("tab", "") \
    X("blankline", "") \
    X("break", "kind") \
    X("nobreak", "") \
    X("footnote", "id") \
    X("endnote", "id") \
    X("endnotes", "") \
    X("page-number", "") \
    X("page-count", "") \
    X("today", "")

/* The commands whose body holds parts, never text: objects, items, rows, a picture and its caption,
 * segments or outlines. Between the parts white space and comments say nothing, and `--` opens a
 * comment wherever it stands on its line, as at the root and among options (LANGUAGE §2). */
#define LITRYN_COMMANDS_OF_PARTS(NAME) \
    NAME("page") \
    NAME("spread") \
    NAME("group") \
    NAME("artwork") \
    NAME("list") \
    NAME("table") \
    NAME("figure") \
    NAME("path") \
    NAME("union") \
    NAME("intersect") \
    NAME("subtract")
bool litryn_command_holds_parts(const unsigned char *bytes, size_t length);

/* The subject's name of the built-in command spelled `bytes` ("" when it has none), or NULL when
 * no built-in command is spelled so. */
const char *litryn_command_subject(const unsigned char *bytes, size_t length);
bool litryn_name_start(int byte, bool command);
bool litryn_name_continues(int byte, int following);
bool litryn_name_valid(const unsigned char *bytes, size_t length, bool command);
/* Names set aside for planned built-in commands (LANGUAGE §9). */
#define LITRYN_PLANNED_COMMANDS(NAME) \
    NAME("index") NAME("cite") NAME("bibliography") NAME("glossary")
/* The one reserved list (LANGUAGE §12 "Names"): whether `bytes` spells a built-in command
 * (LITRYN_BUILT_IN_COMMANDS) or a planned one, which no \\command, \\artwork, outline or input
 * written as a command may be named. */
bool litryn_command_reserved(const unsigned char *bytes, size_t length);
#endif
