#include "authored_edit_text.h"
#include "authored_edit.h"
#include "authored_edit_context.h"
#include "parser_cursor.h"
#include "parser_restart.h"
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
 * source (litryn_edit_comment_opener) and the text planner shields as `\\--`. Every other literal
 * byte keeps its readable spelling. */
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

/* The complete command ending exactly at `position`, whose last byte says what ended it
 * (name_ended), or a comment holding the byte before it, read up from that byte's leaf. */
static litryn_result atom_ending(const litryn_syntax_tree *syntax, size_t position,
                                 litryn_authored_edit_measurement *work, size_t *atom,
                                 size_t *comment)
{
    *atom = LITRYN_SYNTAX_NONE;
    *comment = LITRYN_SYNTAX_NONE;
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
        if (record->as.node.kind == LITRYN_SYNTAX_COMMENT)
        {
            *comment = entry;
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
        if (record->as.node.kind == LITRYN_SYNTAX_PARAGRAPH)
        {
            break;
        }
    }
    return LITRYN_OK;
}

static bool ascii_letter(int byte)
{
    return (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z');
}

/* Whether a command whose last byte this is ends there whatever follows: a body does, with `}` or
 * as a literal group with `]`, and takes no second one. */
static bool body_ended(unsigned char last)
{
    return last == '}' || last == ']';
}

/* Whether its name does, by a body or the options' `)`: any other last byte is the name's own,
 * which a letter after it would continue. */
static bool name_ended(unsigned char last)
{
    return last == ')' || body_ended(last);
}

/* Whether a bare name ends at `position - 1`, before the retained dot there: a letter written at
 * `position` would make the name, the dot and the letter one qualified name (`\\tab.x`). The
 * caller read the dot; the name must be retained too, no earlier edit reaching it. */
static litryn_result name_before_dot(const litryn_source *source, const litryn_syntax_tree *syntax,
                                     const litryn_source_edit *edits, size_t index, size_t position,
                                     litryn_authored_edit_measurement *work, bool *found)
{
    *found = false;
    if (position < 3 ||
        (index != 0 && edits[index - 1].start + edits[index - 1].delete_length >= position - 1))
    {
        return LITRYN_OK;
    }
    unsigned char last = 0;
    litryn_source_cursor cursor;
    litryn_result status = litryn_source_cursor_seek(source, position - 2, &cursor);
    const unsigned char *bytes = NULL;
    size_t length = 0;
    if (status == LITRYN_OK && litryn_source_cursor_span(&cursor, &bytes, &length))
    {
        last = bytes[0];
        ++work->context_bytes_inspected;
    }
    if (status != LITRYN_OK || last == 0 || name_ended(last))
    {
        return status;
    }
    size_t atom;
    size_t comment;
    status = atom_ending(syntax, position - 1, work, &atom, &comment);
    if (status == LITRYN_OK && atom != LITRYN_SYNTAX_NONE)
    {
        const size_t atom_start = litryn_edit_record_start(syntax, atom);
        *found =
            index == 0 || edits[index - 1].start + edits[index - 1].delete_length <= atom_start;
    }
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

litryn_result litryn_edit_body_join(const litryn_source *source, const litryn_syntax_tree *syntax,
                                    const litryn_source_edit *edits, size_t count, size_t index,
                                    bool *takes, size_t *retained,
                                    litryn_authored_edit_measurement *work)
{
    const litryn_source_edit *edit = &edits[index];
    const unsigned char *text = edit->insert;
    const size_t n = edit->insert_length;
    const bool script = n && (text[n - 1] == '^' || text[n - 1] == '_');
    *takes = false;
    *retained = SIZE_MAX;
    if (!script && !ends_written_atom(text, n))
    {
        return LITRYN_OK;
    }
    command_stream after = {
        .edits = edits, .count = count, .edit = index, .inserted = n, .work = work};
    const litryn_result status = litryn_source_cursor_seek(source, edit->start, &after.source);
    *takes = status == LITRYN_OK && (!script || command_peek(&after, 0) == '{') &&
             command_input_ahead(&after, retained) &&
             !(script && *retained != SIZE_MAX && script_body(syntax, *retained));
    return status;
}

litryn_result litryn_edit_command_join(const litryn_source *source,
                                       const litryn_syntax_tree *syntax,
                                       const litryn_source_edit *edits, size_t count, size_t index,
                                       bool *terminate, bool *dot,
                                       litryn_authored_edit_measurement *work,
                                       litryn_authored_edit_capability *capability)
{
    *terminate = false;
    *dot = false;
    bool takes;
    size_t group;
    const litryn_result checked =
        litryn_edit_body_join(source, syntax, edits, count, index, &takes, &group, work);
    if (checked != LITRYN_OK || takes)
    {
        if (takes)
        {
            *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
        }
        return checked;
    }
    /* An escaped payload or enclosing closer cannot extend the retained call. */
    command_stream tail = {.edits = edits, .count = count, .edit = index, .work = work};
    litryn_result initial = litryn_source_cursor_seek(source, edits[index].start, &tail.source);
    if (initial != LITRYN_OK)
    {
        return initial;
    }
    const int first = command_peek(&tail, 0);
    if (first == '\\' || first == '}' || first == ')' || first < 0)
    {
        return LITRYN_OK;
    }
    size_t position = edits[index].start;
    size_t previous = index;
    const unsigned char *left_bytes = NULL;
    size_t left_start = 0;
    size_t left_length = 0;
    /* Find the retained predecessor, skipping only whitespace and CST-owned
     * comments. A surviving delimiter/payload ends this backward search. */
    while (position != 0)
    {
        if (previous != 0 &&
            edits[previous - 1].start + edits[previous - 1].delete_length >= position)
        {
            /* Earlier seams were already checked against this entire batch.
             * Their prospective lookahead owns any header crossing this gap;
             * do not rescan it once per removed whitespace wrapper. */
            return LITRYN_OK;
        }
        litryn_result status;
        if (position <= left_start || position - left_start > left_length)
        {
            litryn_source_cursor left;
            status = litryn_source_cursor_seek(source, position - 1, &left);
            if (status != LITRYN_OK)
            {
                return status;
            }
            /* Borrow one complete source piece for backward trivia traversal;
             * do not seek again for every byte of a long formatting gap. */
            left_start = left.position - left.piece_offset;
            status = litryn_source_cursor_seek(source, left_start, &left);
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (!litryn_source_cursor_span(&left, &left_bytes, &left_length))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        const unsigned char byte = left_bytes[position - left_start - 1];
        ++work->context_bytes_inspected;
        if (byte == '.' && position == edits[index].start && ascii_letter(first))
        {
            status = name_before_dot(source, syntax, edits, index, position, work, dot);
            *terminate = *dot;
            if (status != LITRYN_OK || *dot)
            {
                return status;
            }
        }
        /* A retained partial literal opener can be completed by this edit. */
        if (byte == ' ' || byte == '\t' || byte == '\r' || byte == '\n' || byte == '[' ||
            byte == '=')
        {
            --position;
            continue;
        }
        size_t atom;
        size_t comment;
        status = atom_ending(syntax, position, work, &atom, &comment);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (comment != LITRYN_SYNTAX_NONE)
        {
            position = litryn_edit_record_start(syntax, comment);
            continue;
        }
        if (atom == LITRYN_SYNTAX_NONE)
        {
            return LITRYN_OK;
        }
        const size_t atom_start = litryn_edit_record_start(syntax, atom);
        if (previous != 0 &&
            edits[previous - 1].start + edits[previous - 1].delete_length > atom_start)
        {
            return LITRYN_OK; /* The purported predecessor is itself replaced. */
        }
        command_stream stream = {.edits = edits, .count = count, .edit = previous, .work = work};
        status = litryn_source_cursor_seek(source, position, &stream.source);
        if (status != LITRYN_OK)
        {
            return status;
        }
        const bool bare = !name_ended(byte);
        /* The one rule of every name the editor ends (litryn_edit_name_needs_end). */
        const int next = command_peek(&stream, 0);
        const bool extends_name =
            bare && litryn_edit_name_needs_end(next, next == '.' ? command_peek(&stream, 1) : -1);
        if (!body_ended(byte) && command_input_ahead(&stream, NULL))
        {
            *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
        }
        else if (extends_name)
        {
            /* Inserting at a later gap would absorb previously visible trivia.
             * Only the exact surviving atom end is a proved shielding seam. */
            if (position != edits[index].start)
            {
                *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
            }
            else
            {
                *terminate = true;
            }
        }
        return LITRYN_OK;
    }
    return LITRYN_OK;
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
    if (position <= floor)
    {
        return LITRYN_OK;
    }
    size_t atom;
    size_t comment;
    litryn_result status = atom_ending(syntax, position, work, &atom, &comment);
    status = status == LITRYN_OK
                 ? litryn_edit_source_byte(source, revision, position - 1, &byte, work)
                 : status;
    if (status != LITRYN_OK || atom == LITRYN_SYNTAX_NONE || body_ended(byte) ||
        litryn_edit_record_start(syntax, atom) < floor)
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

static bool blank(int byte)
{
    return byte == ' ' || byte == '\t';
}

/* The prospective bytes before an edit, read backwards: earlier adjacent payloads, then retained
 * source. A byte-order mark at the start of the source is the start of input. */
typedef struct reverse_stream
{
    const litryn_source *source;
    const litryn_source_edit *edits;
    size_t edit, position, inserted;
    bool in_payload;
    litryn_authored_edit_measurement *work;
} reverse_stream;

static int reverse_next(reverse_stream *r)
{
    for (;;)
    {
        if (r->in_payload)
        {
            if (r->inserted != 0)
            {
                ++r->work->context_bytes_inspected;
                return ((const unsigned char *)r->edits[r->edit].insert)[--r->inserted];
            }
            r->position = r->edits[r->edit].start;
            r->in_payload = false;
            continue;
        }
        if (r->edit != 0 &&
            r->edits[r->edit - 1].start + r->edits[r->edit - 1].delete_length == r->position)
        {
            --r->edit;
            r->in_payload = true;
            r->inserted = r->edits[r->edit].insert_length;
            continue;
        }
        unsigned char bytes[3];
        if (r->position == 0 || (r->position == 3 &&
                                 litryn_source_copy(r->source, litryn_source_revision(r->source), 0,
                                                    3, bytes) == LITRYN_OK &&
                                 bytes[0] == 0xef && bytes[1] == 0xbb && bytes[2] == 0xbf))
        {
            return -1;
        }
        if (litryn_edit_source_byte(r->source, litryn_source_revision(r->source), r->position - 1,
                                    bytes, r->work) != LITRYN_OK)
        {
            return -2;
        }
        --r->position;
        return bytes[0];
    }
}

/* Whether the line whose prospective bytes run from `stream` (just after a line's start, or
 * after `hyphens` retained hyphens that follow only blanks there) begins with a comment's opener;
 * *ahead is its offset from the stream's start. */
static bool line_opens(command_stream stream, size_t hyphens, size_t *ahead)
{
    int a = '-';
    int b = '-';
    size_t skipped = 0;
    if (hyphens == 0)
    {
        a = command_next(&stream);
        while (blank(a))
        {
            ++skipped;
            a = command_next(&stream);
        }
    }
    if (hyphens < 2)
    {
        b = command_next(&stream);
    }
    const int after = command_next(&stream);
    stream.work->context_bytes_inspected += 3;
    *ahead = skipped;
    return a == '-' && b == '-' && litryn_parser_comment_before(after);
}

static litryn_syntax_kind kind_at(const litryn_syntax_tree *syntax, size_t entry)
{
    return litryn_syntax_record_at(syntax, entry)->as.node.kind;
}

static bool raw_anchor(unsigned char byte)
{
    return litryn_parser_neutral_byte(byte) && !horizontal_scalar(byte);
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
    return length < r->as.node.length ? litryn_parser_neutral_byte(side[2])
                                      : side[2] == '}' || side[2] == '\n' || side[2] == '\r';
}

/* How the text holding `position` is read, as the restart point of its content child says, or, in
 * a body of one paragraph, which is read whole and has none, as text; NULL in a source without
 * text. A body's braces are read as what holds its command. */
static litryn_result state_at(const litryn_syntax_tree *syntax, size_t position,
                              const litryn_syntax_checkpoint **out,
                              litryn_authored_edit_measurement *work)
{
    static const litryn_syntax_checkpoint text = {0};
    *out = NULL;
    if (syntax->source_length == 0)
    {
        return LITRYN_OK;
    }
    size_t entry;
    litryn_result status = litryn_edit_leaf_at(
        syntax, position < syntax->source_length ? position : syntax->source_length - 1, &entry,
        work);
    while (status == LITRYN_OK && *out == NULL && entry != LITRYN_SYNTAX_NONE)
    {
        ++work->syntax_records_inspected;
        const size_t parent = litryn_syntax_parent_entry(syntax, entry);
        *out = litryn_parser_content_checkpoint(syntax, parent, &entry, false);
        if (!*out && parent != LITRYN_SYNTAX_NONE &&
            kind_at(syntax, parent) == LITRYN_SYNTAX_CONTENT &&
            kind_at(syntax, entry) != LITRYN_SYNTAX_TOKEN)
        {
            *out = &text;
        }
        entry = parent;
    }
    return status;
}

/* Whether that text is code, where `--` opens a comment anywhere: the root, and a code-body
 * owner's body. */
static litryn_result code_at(const litryn_syntax_tree *syntax, size_t position, bool *code,
                             litryn_authored_edit_measurement *work)
{
    const litryn_syntax_checkpoint *state = NULL;
    const litryn_result status = state_at(syntax, position, &state, work);
    *code = state == NULL || state->code;
    return status;
}

litryn_result litryn_edit_comment_opener(const litryn_source *source,
                                         const litryn_syntax_tree *syntax,
                                         const litryn_source_edit *edits, size_t count,
                                         size_t index, bool empty_body, bool *found,
                                         bool *shieldable, size_t *before, size_t *after,
                                         litryn_authored_edit_measurement *work)
{
    *found = false;
    *shieldable = true;
    *before = *after = 0;
    const litryn_source_edit *edit = &edits[index];
    if (edit->insert_length)
    {
        /* No new hyphen pair in code, no line break, and no blank after two hyphens
         * already on the line. */
        const unsigned char *const text = edit->insert;
        if (!litryn_parser_comment_before(text[0]) && !memchr(text, '-', edit->insert_length) &&
            !memchr(text, '\r', edit->insert_length) && !memchr(text, '\n', edit->insert_length))
        {
            return LITRYN_OK;
        }
    }
    command_stream stream = {.edits = edits, .count = count, .edit = index, .work = work};
    litryn_result status = litryn_source_cursor_seek(source, edit->start, &stream.source);
    if (status != LITRYN_OK)
    {
        return status;
    }
    reverse_stream back = {
        .source = source, .edits = edits, .edit = index, .position = edit->start, .work = work};
    /* Code only when the text on both sides is: a brace of a body belongs to its command. */
    bool code = !empty_body;
    if (code && edit->start != 0)
    {
        status = code_at(syntax, edit->start - 1, &code, work);
    }
    if (status == LITRYN_OK && code && edit->start < syntax->source_length)
    {
        status = code_at(syntax, edit->start, &code, work);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (code)
    {
        /* Code: any hyphen pair the edit makes, inside its payload or across either edge. Text
         * written there has no spelling of every run of hyphens, so the edit refuses. */
        command_stream ahead = stream;
        int previous = reverse_next(&back);
        for (size_t i = 0; i <= edit->insert_length && previous != -2; ++i)
        {
            const int byte = command_next(&ahead);
            work->context_bytes_inspected += i == edit->insert_length; /* The retained next. */
            if (previous == '-' && byte == '-')
            {
                *found = true;
                *shieldable = false;
                return LITRYN_OK;
            }
            previous = byte;
        }
        return previous == -2 ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK;
    }
    /* Text: the line holding the edit's start, with up to two hyphens just before it, then only
     * blanks back to a line end or the start of input. */
    size_t hyphens = 0;
    int byte = reverse_next(&back);
    while (byte == '-' && hyphens < 2)
    {
        ++hyphens;
        byte = reverse_next(&back);
    }
    if (hyphens != 0 && byte == '-')
    {
        byte = 'x'; /* Three hyphens: the line's first two are followed by a third. */
    }
    while (blank(byte))
    {
        byte = reverse_next(&back);
    }
    if (byte == -2)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if ((byte < 0 || byte == '\n' || byte == '\r') && line_opens(stream, hyphens, after))
    {
        *found = true;
        *before = hyphens;
        return LITRYN_OK;
    }
    /* Lines beginning inside the payload. */
    for (size_t i = 0; i < edit->insert_length; ++i)
    {
        const unsigned char c = ((const unsigned char *)edit->insert)[i];
        ++work->context_bytes_inspected;
        if (c != '\n' && c != '\r')
        {
            continue;
        }
        command_stream line = stream;
        line.inserted = i + 1;
        size_t ahead;
        if (line_opens(line, 0, &ahead))
        {
            *found = true;
            *after = i + 1 + ahead;
            return LITRYN_OK;
        }
    }
    return LITRYN_OK;
}

/* A discretionary hyphen `\\-` before an edit means a hyphen when a hyphen follows it (`\\--`):
 * an edit at its end that changes whether one follows would change its meaning. */
static litryn_result litryn_edit_escape_join(const litryn_source *source,
                                             const litryn_syntax_tree *syntax,
                                             const litryn_source_edit *edits, size_t count,
                                             size_t index, bool *changes,
                                             litryn_authored_edit_measurement *work)
{
    *changes = false;
    const size_t at = edits[index].start;
    if (at < 2 || (index != 0 && edits[index - 1].start + edits[index - 1].delete_length == at))
    {
        return LITRYN_OK;
    }
    unsigned char pair[2];
    litryn_result status =
        litryn_edit_source_byte(source, litryn_source_revision(source), at - 1, &pair[1], work);
    if (status != LITRYN_OK || pair[1] != '-')
    {
        return status;
    }
    status = litryn_edit_source_byte(source, litryn_source_revision(source), at - 2, pair, work);
    if (status != LITRYN_OK || pair[0] != '\\')
    {
        return status;
    }
    size_t leaf;
    status = litryn_edit_leaf_at(syntax, at - 2, &leaf, work);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (litryn_syntax_record_at(syntax, leaf)->as.node.kind != LITRYN_SYNTAX_PROSE_ESCAPE ||
        litryn_edit_record_start(syntax, leaf) != at - 2)
    {
        return LITRYN_OK;
    }
    unsigned char old = 0;
    if (at < litryn_source_length(source))
    {
        status = litryn_edit_source_byte(source, litryn_source_revision(source), at, &old, work);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    command_stream stream = {.edits = edits, .count = count, .edit = index, .work = work};
    status = litryn_source_cursor_seek(source, at, &stream.source);
    if (status != LITRYN_OK)
    {
        return status;
    }
    *changes = (old == '-') != (command_next(&stream) == '-');
    return LITRYN_OK;
}

/* Compound planners shield a comment opener only where one backslash in place of a deletion
 * makes it `\\--`; any other opener, or a changed `\\-`, refuses. */
litryn_result litryn_edit_comment_join(const litryn_source *source,
                                       const litryn_syntax_tree *syntax,
                                       const litryn_source_edit *edits, size_t count, size_t index,
                                       bool *shield, size_t *before,
                                       litryn_authored_edit_measurement *work,
                                       litryn_authored_edit_capability *capability)
{
    *shield = false;
    bool changes;
    litryn_result status =
        litryn_edit_escape_join(source, syntax, edits, count, index, &changes, work);
    if (status != LITRYN_OK || changes)
    {
        *capability = changes ? LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY : *capability;
        return status;
    }
    bool found;
    bool shieldable;
    size_t hyphens;
    size_t after;
    status = litryn_edit_comment_opener(source, syntax, edits, count, index, false, &found,
                                        &shieldable, &hyphens, &after, work);
    if (status != LITRYN_OK || !found)
    {
        return status;
    }
    if (before)
    {
        *before = hyphens;
    }
    if (!shieldable || edits[index].insert_length != 0 || (!before && hyphens) || after != 0)
    {
        *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
        return LITRYN_OK;
    }
    *shield = true;
    return LITRYN_OK;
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

static bool ascii_alnum(int byte)
{
    return (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') ||
           (byte >= '0' && byte <= '9');
}

bool litryn_edit_name_needs_end(int next, int after)
{
    return ascii_alnum(next) || next == '(' || next == '{' || next == '[' || next == '-' ||
           (next == '.' && ascii_letter(after));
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
 * counting and skipping a final run of at most three hyphens in [floor, at). */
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
        if (i <= floor)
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
    *out = 1;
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

/* Whether the source's `--` at `at`, before what `made` starts with, opens a comment where it did
 * not, or no longer where it did. `prefix`: only blanks stand before it on its line then. */
static litryn_result pair_changes(size_t at, bool prefix, made_bytes made, bool *out)
{
    int stood;
    int before;
    int after;
    litryn_result status = old_prefix(made.basis, at, 0, NULL, &stood);
    status = status == LITRYN_OK ? old_byte(made.basis, at + 2, &before) : status;
    status = status == LITRYN_OK ? made_byte(made, &after) : status;
    *out = status == LITRYN_OK && (stood != 0 && litryn_parser_comment_before(before)) !=
                                      (prefix && litryn_parser_comment_before(after));
    return status;
}

static litryn_result comment_prefix_hazard(const comment_source *basis,
                                           const litryn_source_edit *edits, size_t count, bool *out)
{
    *out = false;
    bool prefix = true; /* Only blanks stand before on the line, as the edits make it. */
    bool dash = false;  /* Its first text is a hyphen, the last byte before. */
    size_t floor = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_source_edit e = edits[i];
        made_bytes made = {basis, edits, count, .edit = i, .at = e.start};
        if (e.start > floor || !i)
        {
            size_t hyphens;
            int leads;
            litryn_result status = old_prefix(basis, e.start, floor, &hyphens, &leads);
            if (status != LITRYN_OK)
            {
                return status;
            }
            prefix = leads >= 0 ? leads != 0 : prefix;
            dash = prefix && hyphens == 1;
            if (hyphens == 2)
            {
                status = pair_changes(e.start - 2, prefix, made, out);
                if (status != LITRYN_OK || *out)
                {
                    return status;
                }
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
                *out = status == LITRYN_OK && litryn_parser_comment_before(after);
                if (status != LITRYN_OK || *out)
                {
                    return status;
                }
            }
            dash = prefix && c == '-';
            prefix = c == '\r' || c == '\n' || (prefix && (c == ' ' || c == '\t'));
        }
        /* The source goes on after the edit, up to the next one. */
        const size_t end = e.start + e.delete_length;
        const size_t limit = i + 1 < count ? edits[i + 1].start : basis->length;
        size_t at = end;
        int c = ' ';
        litryn_result status = LITRYN_OK;
        while (status == LITRYN_OK && at < limit && !dash && (c == ' ' || c == '\t'))
        {
            status = old_byte(basis, at, &c);
            at += c == ' ' || c == '\t';
        }
        int next = -1;
        made = (made_bytes){basis, edits, count, .edit = i + 1};
        if (status == LITRYN_OK && dash && at < limit)
        {
            status = old_byte(basis, at, &next);
            made.at = at + 1;
            status = status == LITRYN_OK && next == '-' ? made_byte(made, &c) : status;
            *out = status == LITRYN_OK && next == '-' && litryn_parser_comment_before(c);
        }
        else if (status == LITRYN_OK && c == '-' && at + 1 < limit)
        {
            status = old_byte(basis, at + 1, &next);
            made.at = at + 2;
            status =
                status == LITRYN_OK && next == '-' ? pair_changes(at, prefix, made, out) : status;
        }
        if (status != LITRYN_OK || *out)
        {
            return status;
        }
        floor = end;
    }
    return LITRYN_OK;
}

litryn_result litryn_source_comment_prefix_hazard(const litryn_source *source, litryn_u64 revision,
                                                  const litryn_source_edit *edits, size_t count,
                                                  bool *out)
{
    if (source == NULL || out == NULL || (count != 0 && edits == NULL))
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
    return comment_prefix_hazard(&basis, edits, count, out);
}
