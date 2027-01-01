#include "command_names.h"
#include <string.h>

bool litryn_name_start(int c, bool command)
{
    (void)command;
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

/* A name is letters, digits and hyphens; a hyphen continues it only before a letter or digit
 * (LANGUAGE §12, "Tokens"). */
bool litryn_name_continues(int byte, int following)
{
    const bool word = litryn_name_start(byte, false) || (byte >= '0' && byte <= '9');
    return word || (byte == '-' && (litryn_name_start(following, false) ||
                                    (following >= '0' && following <= '9')));
}

bool litryn_name_valid(const unsigned char *bytes, size_t length, bool command)
{
    if (length == 0 || bytes == NULL || !litryn_name_start(bytes[0], command))
    {
        return false;
    }
    for (size_t i = 1; i < length; ++i)
    {
        if (!litryn_name_continues(bytes[i], i + 1 < length ? bytes[i + 1] : -1))
        {
            return false;
        }
    }
    return true;
}

bool litryn_command_reserved(const unsigned char *bytes, size_t length)
{
#define MATCH(name) \
    if (length == sizeof(name) - 1 && bytes != NULL && memcmp(bytes, name, length) == 0) \
        return true;
    LITRYN_PLANNED_COMMANDS(MATCH)
#undef MATCH
    return litryn_command_subject(bytes, length) != NULL;
}

/* A command: its name, its subject's, what it is, what its body holds, and what it does. */
#define C(name, subject, stands, holds, means) \
    {name, sizeof(name) - 1, subject, LITRYN_STANDS_##stands, LITRYN_HOLDS_##holds, means}
static const litryn_built_in_command built_in[] = {
    C("document", "", DECLARATION, NOTHING,
      "Settings of the whole document: its pages, text defaults, layers and title."),
    C("let", "", DECLARATION, NOTHING,
      "Gives names to values, such as colours, lengths and lines, to use anywhere."),
    C("style", "name", DECLARATION, NOTHING,
      "A named set of options that text and objects can share."),
    C("font", "family", DECLARATION, NOTHING, "Makes a font file of the project usable by name."),
    C("use", "library", DECLARATION, NOTHING,
      "Takes in a library of styles, values, commands and artworks."),
    C("artwork", "name", DECLARATION, OBJECTS,
      "A drawing declared once and placed wherever its name is written."),
    C("body", "", BODY, NOTHING, "The text given to the artwork that is being placed."),
    C("choice", "values", CHOICE, NOTHING,
      "An artwork's or command's input that takes one of a few values."),
    C("command", "name", DECLARATION, NOTHING,
      "Declares a command of your own: a value worked out from inputs, or Lua."),
    C("lua", "", DECLARATION, NOTHING, "Lua functions that the document's own commands share."),
    C("paginate", "id", DECLARATION, FLOW, "Running text that makes as many pages as it needs."),
    C("page", "id", PAGE, OBJECTS,
      "One page designed by hand, holding frames, pictures and shapes."),
    C("spread", "", SPREAD, PAGES, "Two or more pages shown together, with objects across them."),
    C("story", "id", DECLARATION, BLOCKS,
      "Text that runs through the frames you name, in their order."),
    C("include", "file", DECLARATION, NOTHING,
      "Takes in another file of the document, such as a chapter."),
    C("frame", "id", FRAME, BLOCKS, "A box that holds text: its own, or part of a story's."),
    C("image", "file", PICTURE, NOTHING, "A picture from a file: PNG, JPEG, TIFF, PDF or SVG."),
    C("rectangle", "id", SHAPE, NOTHING, "Draws a rectangle, or describes one as an outline."),
    C("ellipse", "id", SHAPE, NOTHING, "Draws an ellipse, or describes one as an outline."),
    C("line", "", PICTURE, BLOCKS,
      "Draws a line, straight or with right angles, and its label beside it."),
    C("path", "id", SHAPE, SEGMENTS, "Draws any outline from straight and curved pieces."),
    C("group", "id", PICTURE, OBJECTS,
      "Arranges, scales, turns, clips or blends the objects in it as one."),
    C("union", "id", SHAPE, SHAPES, "Joins outlines into one."),
    C("intersect", "id", SHAPE, SHAPES, "Keeps only where all the outlines overlap."),
    C("subtract", "id", SHAPE, SHAPES, "Cuts the later outlines out of the first."),
    C("move", "", SEGMENT, NOTHING, "Starts a part of the path at a point."),
    C("to", "", SEGMENT, NOTHING, "Goes on to a point, straight, or curved through `via`."),
    C("close", "", SEGMENT, NOTHING, "Goes back to where this part of the path started."),
    C("linear-gradient", "stops", GRADIENT, NOTHING,
      "A paint that changes from colour to colour along a line."),
    C("radial-gradient", "stops", GRADIENT, NOTHING,
      "A paint that changes from colour to colour outwards from the middle."),
    C("tint", "color", COLOUR, NOTHING, "A lighter share of a colour."),
    C("heading", "id", BLOCK, TITLE, "A heading, which contents and references can pick up."),
    C("emph", "", INLINE, LINES, "Emphasis: italic unless a style says otherwise."),
    C("strong", "", INLINE, LINES, "Importance: bold unless a style says otherwise."),
    C("strike", "", INLINE, LINES, "Draws a line through the text."),
    C("underline", "", INLINE, LINES, "Draws a line under the text."),
    C("color", "color", INLINE, LINES, "Colours the text."),
    C("format", "style", INLINE, LINES, "Sets text options for words within a paragraph."),
    C("block", "style", BLOCK, FLOW,
      "Sets options for whole paragraphs, and can draw a box round them."),
    C("align", "align", BLOCK, FLOW, "Sets how the lines of whole paragraphs align."),
    C("quote", "", BLOCK, BLOCKS, "A quotation set apart as its own paragraphs."),
    C("title", "", BLOCK, BLOCKS, "The document's title, written where it is printed."),
    C("author", "", BLOCK, BLOCKS, "An author of the document, written where the name is printed."),
    C("list", "", LIST, ITEMS, "A bulleted or numbered list of items."),
    C("item", "id", ITEM, BLOCKS, "One item of a list."),
    C("link", "target", INLINE, LINES,
      "Text that leads to an address or to a place in the document."),
    C("ref", "target", INLINE, NOTHING,
      "Writes the number, title or page of another place in the document."),
    C("verb", "", INLINE, NOTHING, "Text within a line shown exactly as written."),
    C("verbatim", "", BLOCK, NOTHING, "Lines shown exactly as written, such as a program."),
    C("equation", "id", EQUATION, NOTHING, "Maths on lines of its own."),
    C("figure", "id", BLOCK, FIGURE,
      "A numbered picture with a caption, which moves with its text."),
    C("caption", "", CAPTION, TITLE, "The text that describes a figure or a table."),
    C("table", "id", TABLE, ROWS, "A table of rows and cells."),
    C("row", "", ROW, CELLS, "One row of a table, its cells separated by upright bars."),
    C("cell", "", CELL, CELL, "One cell of a table that needs options of its own."),
    C("contents", "of", BLOCK, NOTHING,
      "A table of contents, or a list of figures or tables, made for you."),
    C("space", "kind", INLINE, NOTHING, "A space of a chosen width, such as `thin`."),
    C("newline", "", INLINE, NOTHING, "Starts a new line in the same paragraph."),
    C("tab", "", INLINE, NOTHING, "Goes to the next tab stop."),
    C("blankline", "", BLANKLINE, NOTHING, "An empty paragraph."),
    C("break", "kind", BREAK, NOTHING, "Starts the next paragraph in a new column, frame or page."),
    C("nobreak", "", INLINE, LINES, "Keeps words on one line."),
    C("footnote", "id", FOOTNOTE, NOTE, "A note at the foot of the column."),
    C("endnote", "id", ENDNOTE, NOTE, "A note collected where `\\endnotes` stands."),
    C("endnotes", "", BLOCK, NOTHING, "Where the endnotes written before it are printed."),
    C("page-number", "", INLINE, NOTHING, "The number of the page it stands on."),
    C("page-count", "", INLINE, NOTHING, "The number of the last page."),
    C("today", "", INLINE, NOTHING,
      "The document's date, or the day it is set, in the language of the text."),
};
#undef C

const litryn_built_in_command *litryn_command_find(const unsigned char *bytes, size_t length)
{
    for (size_t i = 0; bytes && i < sizeof(built_in) / sizeof(*built_in); ++i)
    {
        if (built_in[i].length == length && !memcmp(built_in[i].name, bytes, length))
        {
            return &built_in[i];
        }
    }
    return NULL;
}

const litryn_built_in_command *litryn_command_at(size_t i)
{
    return i < sizeof(built_in) / sizeof(*built_in) ? &built_in[i] : NULL;
}

const litryn_built_in_command *litryn_command_called(const unsigned char *bytes, size_t length)
{
    size_t end = 1;
    while (end < length &&
           litryn_name_continues(bytes[end], end + 1 < length ? bytes[end + 1] : -1))
    {
        ++end;
    }
    const bool of_library =
        end + 1 < length && bytes[end] == '.' && litryn_name_start(bytes[end + 1], false);
    return length && bytes[0] == '\\' && !of_library ? litryn_command_find(bytes + 1, end - 1)
                                                     : NULL;
}

const char *litryn_command_subject(const unsigned char *bytes, size_t length)
{
    const litryn_built_in_command *command = litryn_command_find(bytes, length);
    return command ? command->subject : NULL;
}

bool litryn_command_is_block(const char *name, size_t length)
{
    return length == 5 && (!memcmp(name, "block", 5) || !memcmp(name, "align", 5));
}

bool litryn_command_holds_parts(const unsigned char *bytes, size_t length)
{
    const litryn_built_in_command *command = litryn_command_find(bytes, length);
    return command && command->holds != LITRYN_HOLDS_NOTHING &&
           !((unsigned)command->holds & LITRYN_STANDS_INLINE);
}

litryn_command_place litryn_command_root(void)
{
    return (litryn_command_place){LITRYN_HOLDS_ROOT,
                                  LITRYN_HOLDS_FLOW & ~(unsigned)LITRYN_STANDS_BODY};
}

litryn_command_place litryn_command_within(litryn_command_place at, unsigned body, bool artwork)
{
    if (body & LITRYN_STANDS_FRAME)
    {
        /* The text of the objects begins anew, an artwork's in every object of it. */
        const unsigned without =
            artwork || (at.text & LITRYN_STANDS_BODY) ? LITRYN_STANDS_FOOTNOTE : LITRYN_STANDS_BODY;
        return (litryn_command_place){body, LITRYN_HOLDS_FLOW & ~without};
    }
    /* What a body of paragraphs does not hold, nothing in it does, however deep. Words within a
     * line hold no more than the text they stand in, but a note among them what any note does. */
    const bool paragraphs = (body & LITRYN_STANDS_BLOCK) != 0;
    const bool words = !paragraphs && (body & at.stands & LITRYN_STANDS_INLINE);
    return (litryn_command_place){
        body & ((words ? at.stands : at.text) | ~(unsigned)LITRYN_HOLDS_FLOW),
        paragraphs ? at.text & body : at.text};
}
