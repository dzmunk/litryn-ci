#include "value_matrix.h"
#include <stddef.h>
#include <string.h>

/* Of a row, what the product reads; the rest is its proof (tests/test_value_matrix.c). The kinds it
 * accepts follow each other, each an S, so they stand in no parentheses. */
/* NOLINTBEGIN(bugprone-macro-parentheses) */
#define S(kind, spelling) | 1u << LITRYN_VALUE_##kind
#define ROW(context, property, means, expected, inherits, omitted, default_text, basis, stage, \
            probe, accepted, refused, words, names) \
    {context, property, means,       expected, \
     words,   names,    0u accepted, {LITRYN_VALUE_DEFAULT_##omitted, default_text}},
/* NOLINTEND(bugprone-macro-parentheses) */
static const litryn_value_row rows[] = {
#include "value_matrix_rows.h"
};
#undef ROW
#undef S

/* Where a command takes every option of a context that is not one command's own: where it stands in
 * a body or at the root, or, and no other options there, where a call of it is an option's value.
 */
enum
{
    STANDING = 1,
    VALUE = 2
};

static const struct
{
    const char *context;
    const char *commands;
    unsigned where;
} shared[] = {
    {"text",
     "format, link, verb, verbatim, block, style, heading, quote, title, author, list, item, "
     "caption, cell, document",
     STANDING},
    {"named text",
     "format, link, verb, verbatim, block, style, heading, quote, title, author, list, item, "
     "caption, cell, document",
     STANDING},
    {"paragraph",
     "block, style, heading, quote, title, author, list, item, caption, cell, document", STANDING},
    {"composition",
     "block, style, heading, quote, title, author, list, item, caption, cell, document", STANDING},
    /* What never inherits is no option of the document, the root of inheritance. */
    {"paragraph's own", "block, style, heading, quote, title, author, list, item, caption, cell",
     STANDING},
    /* A paragraph's box, only on what draws its own. */
    {"paragraph box", "block, style, heading, quote, title, author, list, item, caption", STANDING},
    {"object style", "style", STANDING},
    {"figure picture", "group", STANDING},
    /* An outline. */
    {"rectangle value", "rectangle", STANDING | VALUE},
    {"ellipse value", "ellipse", STANDING | VALUE},
    {"path value", "path", STANDING | VALUE},
    {"boolean value", "union, intersect, subtract", STANDING | VALUE},
    /* What tells those that are meant from the others: `for: \\heading(level: 2)`. */
    {"matched heading", "heading", VALUE},
    {"matched list", "list", VALUE},
    {"matched contents", "contents", VALUE},
    {"matched figure", "figure", VALUE},
};

/* What the record of an option's value holds that others' hold too, each part with a row under a
 * name for what they make: a line, an edge. A part of one option alone has a row of its own
 * (`shadow.blur`), and what may be a colour has a colour's parts besides. The first entry that fits
 * an option is its. */
#define STROKE "paint, width, dash, cap, join, position"
#define EDGES "top, right, bottom, left"

static const struct
{
    const char *context; /* One of the option's, or "" for any. */
    const char *properties, *parts;
} records[] = {
    {"", "underline, overline", "paint, width, dash, offset, skip"},
    {"", "strike", "paint, width, dash, offset"},
    {"", "text-stroke", "width, join"},
    {"line", "stroke", "paint, width, dash, cap, join, start, end"},
    {"path", "stroke", STROKE ", start, end"},
    {"", "stroke, stroke.top, stroke.right, stroke.bottom, stroke.left, row-rule", STROKE},
    {"table", "column-rule", STROKE},
    {"", "column-rule", "paint, width, dash, cap"},
    {"", "margin, bleed, slug, wrap-gap", EDGES ", inside, outside"},
    {"", "inset, cell-inset", EDGES},
    {"", "fallback", "c, m, y, k"},
    /* A record that is given a name, for whatever it may be written for. */
    {"value", "value", STROKE ", start, end, offset, skip, " EDGES ", inside, outside"},
};

size_t litryn_value_matrix_count(void)
{
    return sizeof(rows) / sizeof(rows[0]);
}

const char *litryn_value_name_next(const char *list, size_t *at, size_t *length)
{
    const char *name = list + *at;
    if (!*name)
    {
        return NULL;
    }
    *length = strcspn(name, ",");
    *at += *length + (name[*length] ? 2u : 0u);
    return name;
}

/* Whether the names in `list` hold bytes[0, length). */
static bool names(const char *list, const char *bytes, size_t length)
{
    for (const char *name = list; name && *name; name = strchr(name, ','), name += name ? 2 : 0)
    {
        size_t same = 0;
        while (same < length && name[same] && name[same] == bytes[same])
        {
            ++same;
        }
        if (same == length && (!name[same] || name[same] == ','))
        {
            return true;
        }
    }
    return false;
}

bool litryn_value_row_in(const litryn_value_row *row, const char *context)
{
    return names(row->context, context, strlen(context));
}

_Static_assert(sizeof(shared) / sizeof(shared[0]) < 32, "a bit for each in an unsigned");

/* The contexts of which the command bytes[0, length) takes every option, a bit each. */
static unsigned shared_by(const char *command, size_t length)
{
    unsigned all = 0;
    for (size_t i = 0; i < sizeof(shared) / sizeof(shared[0]); ++i)
    {
        const bool takes =
            (shared[i].where & STANDING) && names(shared[i].commands, command, length);
        all |= takes ? 1u << i : 0;
    }
    return all;
}

/* Whether the row is one of a context in `shares`. */
static bool shares_row(unsigned shares, const litryn_value_row *row)
{
    for (size_t i = 0; shares >> i; ++i)
    {
        if ((shares >> i & 1u) && litryn_value_row_in(row, shared[i].context))
        {
            return true;
        }
    }
    return false;
}

const char *litryn_value_call_context(const litryn_built_in_command *command)
{
    const unsigned made = LITRYN_STANDS_COLOUR | LITRYN_STANDS_GRADIENT | LITRYN_STANDS_CHOICE |
                          LITRYN_STANDS_PICTURE;
    for (size_t i = 0; i < sizeof(shared) / sizeof(shared[0]); ++i)
    {
        if ((shared[i].where & VALUE) && names(shared[i].commands, command->name, command->length))
        {
            return shared[i].context;
        }
    }
    return command->stands & made ? command->name : "";
}

/* Whether the row's option is called bytes[0, length). Most differ from it in their first byte. */
static bool called(const litryn_value_row *row, const char *bytes, size_t length)
{
    return length && row->property[0] == bytes[0] && strlen(row->property) == length &&
           !memcmp(row->property, bytes, length);
}

/* The row of the part bytes[0, length) that several options' records hold. */
static const litryn_value_row *part_named(const char *bytes, size_t length)
{
    static const char *const made[] = {"a line", LITRYN_VALUE_EDGE, LITRYN_VALUE_COLOUR};
    for (size_t i = 0; i < litryn_value_matrix_count() * 3u; ++i)
    {
        const litryn_value_row *row = &rows[i / 3u];
        if (called(row, bytes, length) && litryn_value_row_in(row, made[i % 3u]))
        {
            return row;
        }
    }
    return NULL;
}

/* The parts of a line or of edges in the record of the row's value. */
static const char *parts_of(const litryn_value_row *row)
{
    const bool record = row->kinds >> LITRYN_VALUE_RECORD & 1u;
    for (size_t i = 0; record && i < sizeof(records) / sizeof(records[0]); ++i)
    {
        if (names(records[i].properties, row->property, strlen(row->property)) &&
            (!records[i].context[0] || litryn_value_row_in(row, records[i].context)))
        {
            return records[i].parts;
        }
    }
    return "";
}

const litryn_value_row *litryn_value_part_next(const litryn_value_row *row, size_t *at)
{
    /* What stands in for a special ink is of the four others alone. */
    const bool record = row->kinds & (1u << LITRYN_VALUE_RECORD | 1u << LITRYN_VALUE_LIST);
    const bool colour = record && litryn_value_row_names(row, "colour") &&
                        !litryn_value_row_in(row, LITRYN_VALUE_COLOUR);
    const char *parts = parts_of(row);
    const size_t end = strlen(parts);
    const bool past = *at >= end;
    if (past)
    {
        parts = colour ? "r, g, b, c, m, y, k, gray, l, a, spot, fallback" : "";
    }
    size_t in = past ? *at - end : *at;
    size_t length = 0;
    const char *part = litryn_value_name_next(parts, &in, &length);
    *at = past ? end + in : in;
    return part ? part_named(part, length) : NULL;
}

const litryn_value_row *litryn_value_part(const litryn_value_row *row, const char *part,
                                          size_t length)
{
    size_t at = 0;
    const litryn_value_row *found;
    do
    {
        found = litryn_value_part_next(row, &at);
    } while (found && !called(found, part, length));
    return found;
}

/* The row of an option of `size` bytes, or of a part of one's record: its own row, else that of
 * what it is a part of, the last dot before it. */
static const litryn_value_row *option_named(const litryn_command_options *of, const char *property,
                                            size_t size)
{
    const litryn_value_row *found = NULL;
    for (size_t i = 0; i < litryn_value_matrix_count(); ++i)
    {
        if (!called(&rows[i], property, size))
        {
            continue;
        }
        if (names(rows[i].context, of->command, of->length))
        {
            return &rows[i];
        }
        found = !found && shares_row(of->shares, &rows[i]) ? &rows[i] : found;
    }
    size_t part = size;
    while (part && property[part - 1] != '.')
    {
        --part;
    }
    const litryn_value_row *whole = !found && part ? option_named(of, property, part - 1) : NULL;
    return whole ? litryn_value_part(whole, property + part, size - part) : found;
}

const litryn_value_row *litryn_command_option(const char *command, size_t length,
                                              const char *property)
{
    const litryn_command_options of = litryn_command_options_of(command, length);
    return option_named(&of, property, strlen(property));
}

litryn_command_options litryn_command_options_of(const char *command, size_t length)
{
    return (litryn_command_options){
        .command = command, .length = length, .shares = shared_by(command, length)};
}

const litryn_value_row *litryn_command_options_next(litryn_command_options *o)
{
    const size_t count = litryn_value_matrix_count();
    while (o->at < 2 * count)
    {
        const bool own = o->at < count;
        const litryn_value_row *row = &rows[o->at++ % count];
        if (own ? names(row->context, o->command, o->length)
                : shares_row(o->shares, row) &&
                      option_named(o, row->property, strlen(row->property)) == row)
        {
            return row;
        }
    }
    return NULL;
}

const litryn_value_row *litryn_value_matrix_row(size_t index)
{
    return index < litryn_value_matrix_count() ? &rows[index] : NULL;
}

const litryn_value_row *litryn_value_matrix_find(const char *context, const char *property)
{
    const size_t length = strlen(property);
    for (size_t i = 0; i < litryn_value_matrix_count(); ++i)
    {
        if (called(&rows[i], property, length) && litryn_value_row_in(&rows[i], context))
        {
            return &rows[i];
        }
    }
    return NULL;
}

bool litryn_value_matrix_has(const char *property)
{
    const size_t length = strlen(property);
    size_t i = 0;
    while (i < litryn_value_matrix_count() && !called(&rows[i], property, length))
    {
        ++i;
    }
    return i < litryn_value_matrix_count();
}

bool litryn_value_row_names(const litryn_value_row *row, const char *thing)
{
    return names(row->names, thing, strlen(thing));
}

bool litryn_value_row_calls(const litryn_value_row *row, const litryn_built_in_command *command)
{
    const unsigned stands = command->stands;
    if ((stands == LITRYN_STANDS_COLOUR && litryn_value_row_names(row, "colour")) ||
        (stands == LITRYN_STANDS_GRADIENT && litryn_value_row_names(row, "gradient")) ||
        (stands == LITRYN_STANDS_SHAPE && litryn_value_row_names(row, "outline")))
    {
        return true;
    }
    size_t at = 0;
    size_t length = 0;
    for (const char *name; (name = litryn_value_name_next(row->names, &at, &length));)
    {
        if (name[0] == '\\' && length == command->length + 1u &&
            !memcmp(name + 1, command->name, command->length))
        {
            return true;
        }
    }
    return false;
}

bool litryn_value_row_word(const litryn_value_row *row, const char *word)
{
    return !strcmp(row->words, "*") || names(row->words, word, strlen(word));
}

bool litryn_value_word(const char *word, size_t length)
{
    /* The type names of `inputs:` and the literals, beside the options' words. */
    static const char *const words[] = {"length",   "percentage", "angle",  "number", "integer",
                                        "string",   "boolean",    "symbol", "color",  "paint",
                                        "geometry", "list",       "none",   "true",   "false"};
    for (size_t i = 0; i < sizeof(words) / sizeof(words[0]); ++i)
    {
        if (strlen(words[i]) == length && !memcmp(words[i], word, length))
        {
            return true;
        }
    }
    for (size_t i = 0; i < litryn_value_matrix_count(); ++i)
    {
        if (strcmp(rows[i].words, "*") && names(rows[i].words, word, length))
        {
            return true;
        }
    }
    return false;
}

/* Whether the option reads the name of a value of `kind`. What a `\\let` gives a name is none. */
static bool reads(const litryn_value_row *row, litryn_value_kind kind)
{
    if (!(row->kinds >> kind & 1u) || litryn_value_row_in(row, "value"))
    {
        return false;
    }
    switch (kind)
    {
        case LITRYN_VALUE_BOOLEAN: /* An input alone is one. */
            return true;
        case LITRYN_VALUE_INTEGER:
        case LITRYN_VALUE_FRACTION:
        case LITRYN_VALUE_LENGTH:
        case LITRYN_VALUE_EM:
        case LITRYN_VALUE_RATIO:
        case LITRYN_VALUE_ANGLE:
            return litryn_value_row_names(row, "number");
        case LITRYN_VALUE_COLOR:
            return litryn_value_row_names(row, "colour");
        case LITRYN_VALUE_RECORD:
            return litryn_value_row_names(row, "colour") ||
                   litryn_value_row_names(row, "gradient") || litryn_value_row_names(row, "line") ||
                   litryn_value_row_names(row, "record");
        case LITRYN_VALUE_GEOMETRY:
            return litryn_value_row_names(row, "outline");
        default:
            return false;
    }
}

static size_t kinds_admitted(const litryn_value_row *row)
{
    size_t count = 0;
    for (unsigned kinds = row->kinds; kinds; kinds &= kinds - 1)
    {
        ++count;
    }
    return count;
}

const litryn_value_row *litryn_value_word_of_kind(litryn_value_kind kind, const char *word)
{
    const litryn_value_row *found = NULL;
    for (size_t i = 0; kind < LITRYN_VALUE_KIND_COUNT && i < litryn_value_matrix_count(); ++i)
    {
        const litryn_value_row *row = &rows[i];
        if (strcmp(row->words, "*") && litryn_value_row_word(row, word) && reads(row, kind) &&
            (!found || kinds_admitted(row) < kinds_admitted(found)))
        {
            found = row;
        }
    }
    return found;
}
