#include "authored_edit.h"
#include "authored_edit_context.h"
#include "parser_cursor.h"
#include "source_cursor.h"
#include "syntax_internal.h"
#include <string.h>

/* One spelling for the writer and the checks at either end of its insert. */
static const char written_space[] = "\\space" LITRYN_EDIT_NAME_END;
static const char written_newline[] = "\\newline" LITRYN_EDIT_NAME_END;
static const char *const written_atoms[] = {written_newline, "\\blankline" LITRYN_EDIT_NAME_END,
                                            written_space, "\\tab" LITRYN_EDIT_NAME_END};

size_t litryn_edit_written_atom(const unsigned char *bytes, size_t length)
{
    for (size_t a = 0; a < sizeof(written_atoms) / sizeof(*written_atoms); ++a)
    {
        const size_t n = strlen(written_atoms[a]);
        if (length >= n && !memcmp(bytes, written_atoms[a], n))
        {
            return n - (sizeof(LITRYN_EDIT_NAME_END) - 1);
        }
    }
    return 0;
}

/* Before the spelling is finalized each atom ends with `()`. A join must also recognise
 * the bare spelling. An escaped backslash is text in either case. */
static bool ends_written_atom(const unsigned char *bytes, size_t length)
{
    const size_t end = sizeof(LITRYN_EDIT_NAME_END) - 1;
    const bool bare = length && bytes[length - 1] != ')';
    for (size_t a = 0; a < sizeof(written_atoms) / sizeof(written_atoms[0]); ++a)
    {
        const size_t n = strlen(written_atoms[a]) - (bare ? end : 0);
        if (length >= n && memcmp(bytes + length - n, written_atoms[a], n) == 0)
        {
            size_t slashes = 0;
            while (slashes < length - n && bytes[length - n - slashes - 1] == '\\')
            {
                ++slashes;
            }
            return slashes % 2 == 0;
        }
    }
    return false;
}

/* Prose gives ASCII punctuation meaning only as a backslash or a Content brace, and directly in a
 * \\row's body a `|` too (`pipe`: it ends a cell, LANGUAGE §8). Hyphens are written as typed: a
 * pair opens a comment only at a line's start, which the batch checks find in the prospective
 * source (litryn_source_comment_changes) and the text planner shields as `\\--`. Every other
 * literal byte keeps its readable spelling. */
static size_t literal_width(unsigned char byte, bool pipe)
{
    return byte == '\\' || byte == '{' || byte == '}' || (pipe && byte == '|') ? 2 : 1;
}

static bool horizontal_scalar(litryn_u32 scalar)
{
    return scalar == ' ' || scalar == '\t';
}

/* Borrowed prospective bytes; deleted intervals are never examined as retained
 * syntax. Copies support the shared header scanner's two-byte lookahead. */
typedef struct command_stream
{
    litryn_source_cursor source;
    const litryn_source_edit *edits;
    size_t count, edit, inserted;
    litryn_authored_edit_measurement *work;
} command_stream;

static int command_next(command_stream *stream)
{
    while (stream->edit < stream->count &&
           stream->source.position == stream->edits[stream->edit].start)
    {
        const litryn_source_edit *edit = &stream->edits[stream->edit];
        if (stream->inserted < edit->insert_length)
        {
            return ((const unsigned char *)edit->insert)[stream->inserted++];
        }
        litryn_source_cursor_advance(&stream->source, edit->delete_length);
        ++stream->edit;
        stream->inserted = 0;
    }
    const unsigned char *bytes;
    size_t length;
    if (!litryn_source_cursor_span(&stream->source, &bytes, &length))
    {
        return -1;
    }
    const int byte = bytes[0];
    litryn_source_cursor_advance(&stream->source, 1);
    return byte;
}

static int command_peek(void *state, size_t ahead)
{
    command_stream copy = *(command_stream *)state;
    int byte;
    do
    {
        byte = command_next(&copy);
    } while (ahead-- != 0 && byte >= 0);
    return byte;
}

/* Whether a body or a literal group stands ahead, which a command's name or options take: only a
 * brace attaches across spaces, tabs and one physical line ending. A command that has its body
 * takes no more (LANGUAGE "12. Rules"). Read the prospective bytes across edits as the parser will
 * see them. */
static bool command_input_ahead(const command_stream *stream, size_t *retained)
{
    command_stream ahead = *stream;
    int byte = command_next(&ahead);
    if (byte != '[')
    {
        bool newline = false;
        while (byte == ' ' || byte == '\t' || (!newline && (byte == '\r' || byte == '\n')))
        {
            const bool cr = byte == '\r';
            newline = newline || cr || byte == '\n';
            byte = command_next(&ahead);
            ++stream->work->context_bytes_inspected;
            if (cr && byte == '\n')
            {
                byte = command_next(&ahead);
                ++stream->work->context_bytes_inspected;
            }
        }
        if (retained && byte == '{' && !ahead.inserted)
        {
            *retained = ahead.source.position - 1;
        }
        return byte == '{';
    }
    int next = command_next(&ahead);
    ++stream->work->context_bytes_inspected;
    while (next == '=')
    {
        next = command_next(&ahead);
        ++stream->work->context_bytes_inspected;
    }
    return next == '[';
}

/* The complete command ending exactly at `position`, read up from the leaf of the byte before it;
 * none in a comment. */
static litryn_result atom_ending(const litryn_syntax_tree *syntax, size_t position,
                                 litryn_authored_edit_measurement *work, size_t *atom)
{
    *atom = LITRYN_SYNTAX_NONE;
    size_t leaf;
    const litryn_result status = litryn_edit_leaf_at(syntax, position - 1, &leaf, work);
    if (status != LITRYN_OK)
    {
        return status;
    }
    for (size_t entry = leaf; entry != LITRYN_SYNTAX_NONE;
         entry = litryn_syntax_parent_entry(syntax, entry))
    {
        const litryn_syntax_record *record = litryn_syntax_record_at(syntax, entry);
        ++work->syntax_records_inspected;
        if (record->as.node.kind == LITRYN_SYNTAX_COMMENT ||
            record->as.node.kind == LITRYN_SYNTAX_PARAGRAPH)
        {
            break;
        }
        if (record->as.node.kind == LITRYN_SYNTAX_SPACE ||
            record->as.node.kind == LITRYN_SYNTAX_NEWLINE ||
            record->as.node.kind == LITRYN_SYNTAX_CONSTRUCT ||
            record->as.node.kind == LITRYN_SYNTAX_STRONG ||
            record->as.node.kind == LITRYN_SYNTAX_EMPHASIS ||
            record->as.node.kind == LITRYN_SYNTAX_STRIKE ||
            record->as.node.kind == LITRYN_SYNTAX_UNDERLINE ||
            record->as.node.kind == LITRYN_SYNTAX_SUPERSCRIPT ||
            record->as.node.kind == LITRYN_SYNTAX_SUBSCRIPT ||
            record->as.node.kind == LITRYN_SYNTAX_LUA)
        {
            if (record->as.node.flags == 0 &&
                litryn_edit_record_start(syntax, entry) + record->as.node.length == position)
            {
                *atom = entry;
            }
            break;
        }
    }
    return LITRYN_OK;
}

/* Whether a command whose last byte this is ends there whatever follows: a body does, with `}` or
 * as a literal group with `]`, and takes no second one. */
static bool body_ended(unsigned char last)
{
    return last == '}' || last == ']';
}

/* Whether a retained command without a body ends at `position`, no earlier edit, which `floor`
 * ends, reaching into it. */
static litryn_result bodiless_before(const litryn_source *source, const litryn_syntax_tree *syntax,
                                     size_t floor, size_t position, bool *out,
                                     litryn_authored_edit_measurement *work)
{
    *out = false;
    if (position <= floor)
    {
        return LITRYN_OK;
    }
    size_t atom;
    unsigned char last = 0;
    litryn_result status = atom_ending(syntax, position, work, &atom);
    status = status == LITRYN_OK ? litryn_edit_source_byte(source, litryn_source_revision(source),
                                                           position - 1, &last, work)
                                 : status;
    *out = status == LITRYN_OK && atom != LITRYN_SYNTAX_NONE && !body_ended(last) &&
           litryn_edit_record_start(syntax, atom) >= floor;
    return status;
}

/* Whether the brace at `at` opens the body of a prose script. Its marker stands right before it,
 * so a marker written there only takes the place of that one. */
static bool script_body(const litryn_syntax_tree *syntax, size_t at)
{
    litryn_syntax_node_info part;
    for (size_t id = litryn_syntax_tree_root(syntax);
         at && id != LITRYN_SYNTAX_NONE && litryn_syntax_tree_node(syntax, id, &part) == LITRYN_OK;
         id = litryn_syntax_child_reaching(syntax, id, at + 1))
    {
        if ((part.kind == LITRYN_SYNTAX_SUPERSCRIPT || part.kind == LITRYN_SYNTAX_SUBSCRIPT) &&
            part.start == at - 1)
        {
            return true;
        }
    }
    return false;
}

/* Where what edit `index` stands after ends, blanks passed that a body attaches across. */
static litryn_result blanks_before(const litryn_source *source, const litryn_source_edit *edits,
                                   size_t index, size_t *position,
                                   litryn_authored_edit_measurement *work)
{
    const size_t floor = index ? edits[index - 1].start + edits[index - 1].delete_length : 0;
    unsigned char byte = ' ';
    while (*position > floor)
    {
        const litryn_result status = litryn_edit_source_byte(source, litryn_source_revision(source),
                                                             *position - 1, &byte, work);
        if (status != LITRYN_OK || (byte != ' ' && byte != '\t' && byte != '\r' && byte != '\n'))
        {
            return status;
        }
        --*position;
    }
    return LITRYN_OK;
}

litryn_result litryn_edit_body_join(const litryn_source *source, const litryn_syntax_tree *syntax,
                                    const litryn_source_edit *edits, size_t count, size_t index,
                                    bool *takes, size_t *retained,
                                    litryn_authored_edit_measurement *work)
{
    const litryn_source_edit *edit = &edits[index];
    const unsigned char *text = edit->insert;
    const size_t n = edit->insert_length;
    const bool script = n && (text[n - 1] == '^' || text[n - 1] == '_');
    const bool written = script || ends_written_atom(text, n);
    command_stream after = {
        .edits = edits, .count = count, .edit = index, .inserted = written ? n : 0, .work = work};
    *takes = false;
    *retained = SIZE_MAX;
    litryn_result status = litryn_source_cursor_seek(source, edit->start, &after.source);
    if (status != LITRYN_OK || !command_input_ahead(&after, retained))
    {
        return status;
    }
    if (written)
    {
        *takes = (!script || command_peek(&after, 0) == '{') &&
                 !(script && *retained != SIZE_MAX && script_body(syntax, *retained));
        return LITRYN_OK;
    }
    size_t position = edit->start;
    bool found = false;
    status = blanks_before(source, edits, index, &position, work);
    status =
        status == LITRYN_OK
            ? bodiless_before(source, syntax,
                              index ? edits[index - 1].start + edits[index - 1].delete_length : 0,
                              position, &found, work)
            : status;
    if (status != LITRYN_OK || !found)
    {
        return status;
    }
    after.inserted = 0;
    status = litryn_source_cursor_seek(source, position, &after.source);
    *takes = status == LITRYN_OK && command_peek(&after, 0) != '[' &&
             command_input_ahead(&after, retained);
    return status;
}

litryn_result litryn_edit_literal_join(const litryn_source *source,
                                       const litryn_syntax_tree *syntax,
                                       const litryn_source_edit *edits, size_t count, size_t index,
                                       size_t *at, litryn_authored_edit_measurement *work)
{
    const size_t floor = index ? edits[index - 1].start + edits[index - 1].delete_length : 0;
    const litryn_u64 revision = litryn_source_revision(source);
    size_t position = edits[index].start;
    unsigned char byte = '=';
    *at = SIZE_MAX;
    if (edits[index].insert_length)
    {
        const unsigned char *const text = edits[index].insert;
        if (text[0] != '[' && text[0] != '=')
        {
            return LITRYN_OK; /* Neither starts an opener nor completes one. */
        }
    }
    /* What an opener the edit completes has before it. */
    while (byte == '=' && position > floor)
    {
        const litryn_result status =
            litryn_edit_source_byte(source, revision, position - 1, &byte, work);
        if (status != LITRYN_OK)
        {
            return status;
        }
        position -= byte == '=' || byte == '[';
    }
    position = byte == '[' ? position : edits[index].start;
    bool found;
    litryn_result status = bodiless_before(source, syntax, floor, position, &found, work);
    if (status != LITRYN_OK || !found)
    {
        return status;
    }
    command_stream stream = {.edits = edits, .count = count, .edit = index, .work = work};
    status = litryn_source_cursor_seek(source, position, &stream.source);
    if (status == LITRYN_OK && command_peek(&stream, 0) == '[' &&
        command_input_ahead(&stream, NULL))
    {
        *at = position;
    }
    return status;
}

/* A byte no rule of the grammar reads in text: of a letter, a digit or a character past ASCII,
 * horizontal space or NUL. */
static bool neutral_byte(unsigned char byte)
{
    return byte >= 0x80 || (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') ||
           (byte >= '0' && byte <= '9') || byte == ' ' || byte == '\t' || byte == 0;
}

static bool raw_anchor(unsigned char byte)
{
    return neutral_byte(byte) && !horizontal_scalar(byte);
}

bool litryn_edit_stays_in_prose(const litryn_source *source, const litryn_syntax_tree *syntax,
                                const litryn_source_edit *edit)
{
    const size_t at = edit->start;
    unsigned char side[3];
    if (at < 2 || edit->delete_length || !edit->insert_length ||
        litryn_source_copy(source, syntax->source_revision, at - 2, 3, side) != LITRYN_OK)
    {
        return false;
    }
    const unsigned char *text = edit->insert;
    for (size_t i = 0; i < edit->insert_length; ++i)
    {
        /* No escape, brace or cell divider, even in a row. A possible comment or line break
         * needs the surrounding source. */
        const unsigned char byte = text[i];
        if (literal_width(byte, true) != 1 || byte == '-' || byte == '\r' || byte == '\n')
        {
            return false;
        }
    }

    /* At the start of a body or line, the old text and the insertion must both begin with
     * an ordinary character. No name or indentation can extend into the inserted text. */
    const bool first = side[1] == '{' || side[1] == '\r' || side[1] == '\n';
    size_t leaf;
    litryn_authored_edit_measurement work = {0};
    if (litryn_edit_leaf_at(syntax, first ? at : at - 1, &leaf, &work) != LITRYN_OK)
    {
        return false;
    }
    const litryn_syntax_record *r = litryn_syntax_record_at(syntax, leaf);
    if (r->as.node.kind != LITRYN_SYNTAX_RAW_CONTENT)
    {
        return false;
    }
    if (first)
    {
        return raw_anchor(side[2]) && raw_anchor(text[0]);
    }

    /* Else the raw leaf extends to the insertion. Keep an ordinary character inside the
     * leaf before any final punctuation. An old hyphen can still affect a line comment. */
    const size_t length = at - litryn_edit_record_start(syntax, leaf);
    if (!raw_anchor(side[1]) && (length < 2 || side[1] == '-' || !raw_anchor(side[0])))
    {
        return false;
    }
    return length < r->as.node.length ? neutral_byte(side[2])
                                      : side[2] == '}' || side[2] == '\n' || side[2] == '\r';
}

bool litryn_edit_break_at(const void *text, size_t length, size_t at)
{
    const size_t width = sizeof(LITRYN_EDIT_PARAGRAPH_BREAK) - 1;
    return at <= length && length - at >= width &&
           memcmp((const char *)text + at, LITRYN_EDIT_PARAGRAPH_BREAK, width) == 0;
}

/* Whether a line or a paragraph of the text ends at `at`, or where `before` just before it. */
static bool break_beside(const unsigned char *bytes, size_t length, size_t at, bool before)
{
    const size_t width = before ? sizeof(LITRYN_EDIT_PARAGRAPH_BREAK) - 1 : 0;
    return (at >= before && at - before < length && bytes[at - before] == '\n') ||
           (at >= width && litryn_edit_break_at(bytes, length, at - width));
}

bool litryn_authored_edit_encode_typed(unsigned char *destination, size_t *at, const void *text,
                                       size_t length, bool left_horizontal, bool right_horizontal,
                                       bool pipe)
{
    const unsigned char *const bytes = text;
    size_t i = 0;
    while (i < length)
    {
        if (bytes[i] == '\n')
        {
            const size_t width = sizeof(written_newline) - 1;
            if (width > SIZE_MAX - *at)
            {
                return false;
            }
            if (destination)
            {
                memcpy(destination + *at, written_newline, width);
            }
            *at += width;
            ++i;
        }
        else if (horizontal_scalar(bytes[i]))
        {
            const size_t start = i;
            while (i < length && horizontal_scalar(bytes[i]))
            {
                ++i;
            }
            const bool explicit_first =
                (start == 0 && left_horizontal) || (i == length && right_horizontal) ||
                break_beside(bytes, length, start, true) || break_beside(bytes, length, i, false);
            for (size_t j = start; j < i; ++j)
            {
                const bool explicit_unit = explicit_first || j != start;
                const size_t width = explicit_unit ? sizeof(written_space) - 1 : 1;
                if (width > SIZE_MAX - *at)
                {
                    return false;
                }
                if (destination != NULL)
                {
                    if (explicit_unit)
                    {
                        memcpy(destination + *at, written_space, width);
                    }
                    else
                    {
                        destination[*at] = ' ';
                    }
                }
                *at += width;
            }
        }
        else
        {
            const size_t width = literal_width(bytes[i], pipe);
            const bool escaped = width == 2;
            if (width > SIZE_MAX - *at)
            {
                return false;
            }
            if (destination != NULL)
            {
                if (escaped)
                {
                    destination[*at] = '\\';
                }
                destination[*at + width - 1] = bytes[i];
            }
            *at += width;
            ++i;
        }
    }
    return true;
}

static bool ascii_letter(int byte)
{
    return (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z');
}

bool litryn_edit_name_needs_end(int next, int after)
{
    return ascii_letter(next) || (next >= '0' && next <= '9') || next == '(' || next == '{' ||
           next == '[' || next == '-' || (next == '.' && ascii_letter(after));
}

/* The original source of a batch checked for line-prefix comments. */
typedef struct comment_source
{
    const litryn_source *source;
    litryn_u64 revision;
    size_t length;
} comment_source;

/* A document comment opens only at a line prefix (FRONTEND). An edit must not
 * change whether retained text beside it, or text it inserts, opens one: joining
 * a line onto a comment line, deleting the text before a mid-line --, or
 * inserting a line ending before it would silently change visible content.
 * Reads are bounded by adjacent horizontal whitespace plus three bytes. */
static litryn_result old_byte(const comment_source *basis, size_t at, int *out)
{
    unsigned char byte = 0;
    *out = -1;
    if (at >= basis->length)
    {
        return LITRYN_OK;
    }
    const litryn_result status = litryn_source_copy(basis->source, basis->revision, at, 1, &byte);
    *out = byte;
    return status;
}

/* Whether old[line start, at) is only horizontal whitespace (or the BOM), optionally
 * counting and skipping a final run of at most three hyphens in [floor, at). `floor` is where the
 * edit before ends, SIZE_MAX for none. */
static litryn_result old_prefix(const comment_source *basis, size_t at, size_t floor,
                                size_t *hyphens, int *out)
{
    if (hyphens)
    {
        *hyphens = 0;
    }
    for (size_t i = at; i != 0; --i)
    {
        int byte;
        if (floor != SIZE_MAX && i <= floor)
        {
            *out = -1; /* Another edit's replacement owns this line position. */
            return LITRYN_OK;
        }
        const litryn_result status = old_byte(basis, i - 1, &byte);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (hyphens && byte == '-' && *hyphens < 3 && at - i == *hyphens)
        {
            ++*hyphens;
            continue;
        }
        if (byte != ' ' && byte != '\t')
        {
            unsigned char bom[3] = {0};
            *out = byte == '\n' || byte == '\r';
            if (!*out && i == 3 &&
                litryn_source_copy(basis->source, basis->revision, 0, 3, bom) == LITRYN_OK &&
                bom[0] == 0xef && bom[1] == 0xbb && bom[2] == 0xbf)
            {
                *out = 1;
            }
            return LITRYN_OK;
        }
    }
    *out = floor == 0 ? -1 : 1;
    return LITRYN_OK;
}

/* The bytes the edits make, from past `within` bytes of what `edit` inserts, or, not `inside` one,
 * from the source's `at`. */
typedef struct made_bytes
{
    const comment_source *basis;
    const litryn_source_edit *edits;
    size_t count, edit, within, at;
    bool inside;
} made_bytes;

/* The byte there; negative at the end. */
static litryn_result made_byte(made_bytes m, int *out)
{
    for (; m.edit < m.count; ++m.edit)
    {
        const litryn_source_edit e = m.edits[m.edit];
        if (!m.inside && m.at != e.start)
        {
            break;
        }
        if (m.within < e.insert_length)
        {
            *out = ((const unsigned char *)e.insert)[m.within];
            return LITRYN_OK;
        }
        m.at = e.start + e.delete_length;
        m.within = 0;
        m.inside = false;
    }
    return old_byte(m.basis, m.at, out);
}

/* Who is told of the changes, until it wants no more. */
typedef struct comment_teller
{
    litryn_comment_change_fn *told;
    void *user;
    bool ended;
} comment_teller;

static void tell(comment_teller *t, litryn_comment_change change)
{
    t->ended = t->ended || !t->told(t->user, &change);
}

/* Tells where the source's `--` at `at`, before what `made` starts with, opens a comment where it
 * did not, or no longer where it did. `prefix`: only blanks stand before it on its line then. */
static litryn_result pair_changes(size_t at, bool prefix, made_bytes made, comment_teller *t)
{
    int stood;
    int before;
    int after;
    litryn_result status = old_prefix(made.basis, at, SIZE_MAX, NULL, &stood);
    status = status == LITRYN_OK ? old_byte(made.basis, at + 2, &before) : status;
    status = status == LITRYN_OK ? made_byte(made, &after) : status;
    if (status == LITRYN_OK)
    {
        const bool opens = prefix && litryn_parser_comment_before(after);
        if (opens != (stood != 0 && litryn_parser_comment_before(before)))
        {
            tell(t, (litryn_comment_change){made.edit, SIZE_MAX, at, opens});
        }
    }
    return status;
}

static litryn_result comment_changes(const comment_source *basis, const litryn_source_edit *edits,
                                     size_t count, comment_teller *t)
{
    bool prefix = true; /* Only blanks stand before on the line, as the edits make it. */
    bool dash = false;  /* Its first text is a hyphen, the last byte before: `pair`. */
    litryn_comment_change pair = {.opens = true};
    size_t floor = SIZE_MAX;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_source_edit e = edits[i];
        made_bytes made = {basis, edits, count, .edit = i, .at = e.start};
        if (!i || e.start > floor)
        {
            size_t hyphens;
            int leads;
            litryn_result status = old_prefix(basis, e.start, floor, &hyphens, &leads);
            prefix = status == LITRYN_OK && leads >= 0 ? leads != 0 : prefix;
            dash = prefix && hyphens == 1;
            pair = dash ? (litryn_comment_change){i, SIZE_MAX, e.start - 1, true} : pair;
            status = status == LITRYN_OK && hyphens == 2
                         ? pair_changes(e.start - 2, prefix, made, t)
                         : status;
            if (status != LITRYN_OK || t->ended)
            {
                return status;
            }
            prefix = prefix && !hyphens;
        }
        made.inside = true;
        for (size_t j = 0; j < e.insert_length; ++j)
        {
            const unsigned char c = ((const unsigned char *)e.insert)[j];
            if (c == '-' && dash)
            {
                int after;
                made.within = j + 1;
                const litryn_result status = made_byte(made, &after);
                if (status == LITRYN_OK && litryn_parser_comment_before(after))
                {
                    tell(t, pair);
                }
                if (status != LITRYN_OK || t->ended)
                {
                    return status;
                }
            }
            dash = prefix && c == '-';
            pair = dash ? (litryn_comment_change){i, j, SIZE_MAX, true} : pair;
            prefix = c == '\r' || c == '\n' || (prefix && (c == ' ' || c == '\t'));
        }
        /* The source goes on after the edit, up to the next one. */
        const size_t end = e.start + e.delete_length;
        const size_t limit = i + 1 < count ? edits[i + 1].start : basis->length;
        size_t at = end;
        int c = -1;
        litryn_result status = at < limit ? old_byte(basis, at, &c) : LITRYN_OK;
        made = (made_bytes){basis, edits, count, .edit = i + 1, .at = at + 1};
        if (status == LITRYN_OK && dash && c == '-')
        {
            int after;
            status = made_byte(made, &after);
            if (status == LITRYN_OK && litryn_parser_comment_before(after))
            {
                tell(t, pair);
            }
        }
        while (status == LITRYN_OK && (c == ' ' || c == '\t'))
        {
            c = -1;
            status = ++at < limit ? old_byte(basis, at, &c) : LITRYN_OK;
        }
        /* Two hyphens that end where the next edit starts are read there. */
        if (status == LITRYN_OK && !t->ended && c == '-' && at + 1 < limit &&
            (at + 2 < limit || i + 1 == count))
        {
            status = old_byte(basis, at + 1, &c);
            made.at = at + 2;
            status = status == LITRYN_OK && c == '-' ? pair_changes(at, prefix, made, t) : status;
        }
        if (status != LITRYN_OK || t->ended)
        {
            return status;
        }
        floor = end;
    }
    return LITRYN_OK;
}

litryn_result litryn_source_comment_changes(const litryn_source *source, litryn_u64 revision,
                                            const litryn_source_edit *edits, size_t count,
                                            litryn_comment_change_fn *told, void *user)
{
    if (source == NULL || told == NULL || (count != 0 && edits == NULL))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (litryn_source_revision(source) != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    const comment_source basis = {
        .source = source, .revision = revision, .length = litryn_source_length(source)};
    for (size_t i = 0; i < count; ++i)
    {
        if (edits[i].start > basis.length ||
            edits[i].delete_length > basis.length - edits[i].start ||
            (edits[i].insert == NULL && edits[i].insert_length != 0) ||
            (i != 0 && edits[i].start < edits[i - 1].start + edits[i - 1].delete_length))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    comment_teller t = {told, user, false};
    return comment_changes(&basis, edits, count, &t);
}

static bool one_changes(void *user, const litryn_comment_change *change)
{
    (void)change;
    *(bool *)user = true;
    return false;
}

litryn_result litryn_source_comment_prefix_hazard(const litryn_source *source, litryn_u64 revision,
                                                  const litryn_source_edit *edits, size_t count,
                                                  bool *out)
{
    if (out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    bool changed = false;
    const litryn_result r =
        litryn_source_comment_changes(source, revision, edits, count, one_changes, &changed);
    if (r == LITRYN_OK)
    {
        *out = changed;
    }
    return r;
}
