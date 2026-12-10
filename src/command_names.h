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
    X("underline", PRESENTATION, SOURCE, STYLE) \
    X("color", PRESENTATION, SOURCE, STYLE) \
    X("nobreak", PRESENTATION, SOURCE, STYLE) \
    X("format", PRESENTATION, SOURCE, STYLE) \
    X("block", PRESENTATION, SOURCE, BLOCK) \
    X("quote", PRESENTATION, SOURCE, BLOCK) \
    X("heading", PRESENTATION, SOURCE, HEADING) \
    X("verb", PRESENTATION, SOURCE, CODE) \
    X("verbatim", PRESENTATION, SOURCE, LISTING) \
    X("equation", CONTEXTUAL, SOURCE, EQUATION) \
    X("link", PRESENTATION, SOURCE, LINK) \
    X("ref", INLINE, SOURCE, REF) \
    X("page-number", INLINE, SOURCE, PAGE_NUMBER) \
    X("page-count", INLINE, SOURCE, PAGE_COUNT) \
    X("list", CONTEXTUAL, SOURCE, LIST) \
    X("item", CONTEXTUAL, SOURCE, ITEM) \
    X("figure", CONTEXTUAL, SOURCE, FIGURE) \
    X("table", CONTEXTUAL, SOURCE, TABLE) \
    X("row", CONTEXTUAL, SOURCE, ROW) \
    X("cell", CONTEXTUAL, SOURCE, CELL) \
    X("caption", PRESENTATION, SOURCE, CAPTION) \
    X("contents", CONTEXTUAL, SOURCE, CONTENTS) \
    X("footnote", PRESENTATION, SOURCE, NOTE) \
    X("endnote", PRESENTATION, SOURCE, NOTE) \
    X("endnotes", CONTEXTUAL, SOURCE, ENDNOTES) \
    X("newline", INLINE, SOURCE, NONE) \
    X("space", INLINE, SOURCE, NONE) \
    X("blankline", BLOCK, SOURCE, BLANKLINE) \
    X("command", CONTEXTUAL, SOURCE, NONE) \
    X("use", CONTEXTUAL, SOURCE, NONE) \
    X("include", CONTEXTUAL, SOURCE, NONE) \
    X("lua", CONTEXTUAL, SOURCE, NONE)

bool litryn_name_start(int byte, bool command);
bool litryn_name_continues(int byte, int following);
bool litryn_name_valid(const unsigned char *bytes, size_t length, bool command);
bool litryn_command_reserved(const unsigned char *bytes, size_t length);
#endif
