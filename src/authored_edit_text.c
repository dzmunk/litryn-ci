#include "authored_edit_text.h"
#include "authored_edit.h"
#include "authored_edit_context.h"
#include "authored_edit_private.h"
#include "authored_plan_build.h"
#include "parser_cursor.h"
#include "parser_restart.h"
#include "source_cursor.h"
#include "syntax_internal.h"
#include "utf8.h"
#include <string.h>

/* The explicit space the planners write where a space would otherwise merge or be lost. */
#define SPACE_ATOM "\\space" LITRYN_EDIT_NAME_END

/* The atoms whose name end the planners drop where nothing would continue the name: the ones they
 * write. */
static const char *const written_atoms[] = {
    "\\newline" LITRYN_EDIT_NAME_END, "\\blankline" LITRYN_EDIT_NAME_END,
    "\\space" LITRYN_EDIT_NAME_END, "\\tab" LITRYN_EDIT_NAME_END};

/* Before the spelling is finalized each atom ends with `()`. A join must also recognise
 * the bare spelling. An escaped backslash is text in either case. */
static bool ends_written_atom(const unsigned char *bytes, size_t length, bool finalized)
{
    const size_t end = sizeof(LITRYN_EDIT_NAME_END) - 1;
    const bool bare = finalized && length && bytes[length - 1] != ')';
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

bool litryn_edit_replacement_valid(const void *data, size_t length, bool *out_horizontal)
{
    const unsigned char *bytes = data;
    if (litryn_utf8_text_length(bytes, length) != length || (length && memchr(bytes, '\r', length)))
    {
        return false;
    }
    size_t horizontal = 0;
    while (horizontal < length && horizontal_scalar(bytes[horizontal]))
    {
        ++horizontal;
    }
    *out_horizontal = horizontal == length;
    return true;
}

/* Where the step of a Text's bytes starting at `at` ends: past one character of text, or past a
 * maximal run that is no text, which is one atom, as the page's U+FFFD standing for it is
 * (LANGUAGE "Problems and their stand-ins"). */
static size_t text_step(const unsigned char *bytes, size_t length, size_t at)
{
    const size_t text = litryn_utf8_text_at(bytes + at, length - at);
    return at + (text ? text : litryn_utf8_no_text_at(bytes + at, length - at));
}

static bool fragment_boundary(const litryn_edit_text_context *context, size_t position)
{
    for (size_t i = 0; i < context->fragment_count; ++i)
    {
        const litryn_authored_origin origin = context->fragments[i].origin;
        const size_t end = origin.start + origin.length;
        if (position == origin.start || position == end)
        {
            return true;
        }
        if (position > origin.start && position < end &&
            context->fragments[i].kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES)
        {
            /* Between two steps of its bytes: never inside a character or a run of no text. */
            const unsigned char *bytes = context->bytes + (origin.start - context->start);
            size_t at = 0;
            while (at < position - origin.start)
            {
                at = text_step(bytes, origin.length, at);
            }
            return at == position - origin.start;
        }
    }
    return false;
}

static bool selection_valid(const litryn_edit_text_context *context,
                            litryn_authored_edit_selection selection)
{
    size_t end;
    if (!litryn_edit_add_size(selection.start, selection.length, &end) ||
        selection.start < context->start || end > context->end ||
        !fragment_boundary(context, selection.start) || !fragment_boundary(context, end))
    {
        return false;
    }
    if (selection.length == 0)
    {
        if (selection.start_affinity != selection.end_affinity ||
            (selection.start == context->start &&
             selection.start_affinity != LITRYN_AUTHORED_EDIT_BEFORE_NEXT) ||
            (selection.start == context->end &&
             selection.start_affinity != LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS))
        {
            return false;
        }
    }
    else if (selection.start_affinity != LITRYN_AUTHORED_EDIT_BEFORE_NEXT ||
             selection.end_affinity != LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS)
    {
        return false;
    }
    return true;
}

/* Borrowed prospective bytes; deleted intervals are never examined as retained
 * syntax. Copies support the shared header scanner's two-byte lookahead. */
typedef struct command_stream
{
    litryn_source_cursor source;
    const litryn_authored_plan_edit *edits;
    size_t count, edit, inserted;
    litryn_authored_edit_measurement *work;
} command_stream;

static int command_next(command_stream *stream)
{
    while (stream->edit < stream->count &&
           stream->source.position == stream->edits[stream->edit].start)
    {
        const litryn_authored_plan_edit *edit = &stream->edits[stream->edit];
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
static bool command_input_ahead(const command_stream *stream)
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
                                     const litryn_authored_plan_edit *edits, size_t index,
                                     size_t position, litryn_authored_edit_measurement *work,
                                     bool *found)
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

litryn_result litryn_edit_command_join(const litryn_source *source,
                                       const litryn_syntax_tree *syntax,
                                       const litryn_authored_plan_edit *edits, size_t count,
                                       size_t index, bool *terminate, bool *dot,
                                       litryn_authored_edit_measurement *work,
                                       litryn_authored_edit_capability *capability)
{
    *terminate = false;
    *dot = false;
    /* Generated text ending in a command's name can take what stands past the right join, a brace
     * even after an intervening gap. Inspect the complete batch directly after that payload. */
    const litryn_authored_plan_edit *edit = &edits[index];
    if (ends_written_atom(edit->insert, edit->insert_length, true))
    {
        command_stream after = {.edits = edits,
                                .count = count,
                                .edit = index,
                                .inserted = edit->insert_length,
                                .work = work};
        litryn_result status = litryn_source_cursor_seek(source, edit->start, &after.source);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (command_input_ahead(&after))
        {
            *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
            return LITRYN_OK;
        }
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
        if (!body_ended(byte) && command_input_ahead(&stream))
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
                                       const litryn_authored_plan_edit *edits, size_t count,
                                       size_t index, size_t *at,
                                       litryn_authored_edit_measurement *work)
{
    const size_t floor = index ? edits[index - 1].start + edits[index - 1].delete_length : 0;
    const litryn_u64 revision = litryn_source_revision(source);
    size_t position = edits[index].start;
    unsigned char byte = '=';
    *at = SIZE_MAX;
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
    if (status == LITRYN_OK && command_peek(&stream, 0) == '[' && command_input_ahead(&stream))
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
    const litryn_authored_plan_edit *edits;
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
        const size_t child = litryn_parser_content_child(syntax, entry);
        const size_t parent = litryn_syntax_parent_entry(syntax, entry);
        const bool within = parent != LITRYN_SYNTAX_NONE &&
                            kind_at(syntax, parent) == LITRYN_SYNTAX_CONTENT &&
                            kind_at(syntax, entry) != LITRYN_SYNTAX_TOKEN;
        *out = child != LITRYN_SYNTAX_NONE ? litryn_syntax_checkpoint_at(syntax, child)
               : within                    ? &text
                                           : NULL;
        entry = parent;
    }
    return status;
}

litryn_result litryn_edit_pipe(const litryn_syntax_tree *syntax, size_t position, const void *text,
                               size_t length, bool *pipe, litryn_authored_edit_measurement *work)
{
    const litryn_syntax_checkpoint *state = NULL;
    const litryn_result status = length != 0 && memchr(text, '|', length) != NULL
                                     ? state_at(syntax, position, &state, work)
                                     : LITRYN_OK;
    *pipe = state != NULL && state->row;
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
                                         const litryn_authored_plan_edit *edits, size_t count,
                                         size_t index, bool *found, bool *shieldable,
                                         size_t *before, size_t *after,
                                         litryn_authored_edit_measurement *work)
{
    *found = false;
    *shieldable = true;
    *before = *after = 0;
    const litryn_authored_plan_edit *edit = &edits[index];
    command_stream stream = {.edits = edits, .count = count, .edit = index, .work = work};
    litryn_result status = litryn_source_cursor_seek(source, edit->start, &stream.source);
    if (status != LITRYN_OK)
    {
        return status;
    }
    reverse_stream back = {
        .source = source, .edits = edits, .edit = index, .position = edit->start, .work = work};
    /* Code only when the text on both sides is: a brace of a body belongs to its command. */
    bool code = true;
    bool side = true;
    if (edit->start != 0)
    {
        status = code_at(syntax, edit->start - 1, &code, work);
    }
    if (status == LITRYN_OK && code && edit->start < syntax->source_length)
    {
        status = code_at(syntax, edit->start, &side, work);
        code = side;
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
                                             const litryn_authored_plan_edit *edits, size_t count,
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
                                       const litryn_authored_plan_edit *edits, size_t count,
                                       size_t index, bool *shield, size_t *before,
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
    status = litryn_edit_comment_opener(source, syntax, edits, count, index, &found, &shieldable,
                                        &hyphens, &after, work);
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

/* Whether [start, end) of the source holds none of a comment. */
static litryn_result comment_free(const litryn_syntax_tree *syntax, size_t start, size_t end,
                                  bool *none, litryn_authored_edit_measurement *work)
{
    *none = true;
    while (*none && start < end)
    {
        size_t leaf;
        const litryn_result status = litryn_edit_leaf_at(syntax, start, &leaf, work);
        if (status != LITRYN_OK)
        {
            return status;
        }
        const litryn_syntax_record *const record = litryn_syntax_record_at(syntax, leaf);
        *none = record->as.node.kind != LITRYN_SYNTAX_COMMENT;
        start = litryn_edit_record_start(syntax, leaf) + record->as.node.length;
    }
    return LITRYN_OK;
}

litryn_result litryn_authored_plan_keeps_comments(const litryn_authored_text_edit_plan *plan,
                                                  const litryn_source *source,
                                                  const litryn_syntax_tree *syntax,
                                                  litryn_authored_edit_selection selection,
                                                  bool *kept)
{
    if (!plan || !source || !syntax || !kept)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *kept = true;
    litryn_authored_edit_measurement work = {0};
    const size_t selected = selection.start + selection.length;
    const size_t count = litryn_authored_text_edit_plan_edit_count(plan);
    for (size_t i = 0; i < count; ++i)
    {
        litryn_source_edit edit;
        litryn_result status = litryn_authored_text_edit_plan_edit(plan, i, &edit);
        const size_t end = status == LITRYN_OK ? edit.start + edit.delete_length : 0;
        status = status == LITRYN_OK
                     ? comment_free(syntax, edit.start,
                                    end < selection.start ? end : selection.start, kept, &work)
                     : status;
        status = status == LITRYN_OK && *kept
                     ? comment_free(syntax, edit.start > selected ? edit.start : selected, end,
                                    kept, &work)
                     : status;
        if (status != LITRYN_OK || !*kept)
        {
            return status;
        }
        size_t leaf;
        if (!edit.start || edit.start > syntax->source_length ||
            litryn_edit_leaf_at(syntax, edit.start - 1, &leaf, &work) != LITRYN_OK)
        {
            continue;
        }
        const litryn_syntax_record *record = litryn_syntax_record_at(syntax, leaf);
        if (record->as.node.kind != LITRYN_SYNTAX_COMMENT ||
            litryn_edit_record_start(syntax, leaf) + record->as.node.length != edit.start)
        {
            continue;
        }
        unsigned char next = '\n';
        if (edit.insert_length)
        {
            next = *(const unsigned char *)edit.insert;
        }
        else if (edit.start + edit.delete_length < litryn_source_length(source))
        {
            status = litryn_edit_source_byte(source, litryn_source_revision(source),
                                             edit.start + edit.delete_length, &next, &work);
            if (status != LITRYN_OK)
            {
                return status;
            }
        }
        if (next != '\r' && next != '\n')
        {
            *kept = false;
            return LITRYN_OK;
        }
    }
    return LITRYN_OK;
}

static litryn_result command_batch_check(const litryn_source *source,
                                         const litryn_syntax_tree *syntax,
                                         const litryn_authored_plan_edit *edits, size_t count,
                                         litryn_authored_edit_measurement *work,
                                         litryn_authored_edit_capability *capability)
{
    for (size_t i = 0; i < count; ++i)
    {
        bool terminate;
        bool dot;
        litryn_result status = litryn_edit_command_join(source, syntax, edits, count, i, &terminate,
                                                        &dot, work, capability);
        bool shield = false;
        if (status == LITRYN_OK && *capability == LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            status = litryn_edit_comment_join(source, syntax, edits, count, i, &shield, NULL, work,
                                              capability);
        }
        if (terminate || shield)
        {
            *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
        }
        if (status != LITRYN_OK || *capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            return status;
        }
    }
    return LITRYN_OK;
}

static litryn_result join_delimiter_check(const litryn_source *source,
                                          const litryn_authored_plan_edit *edits, size_t count,
                                          litryn_authored_edit_measurement *work,
                                          litryn_authored_edit_capability *capability)
{
    litryn_result status = LITRYN_OK;
    /* The actual retained source neighbors, not old raw paragraph indentation.
     * Complete wrappers/escaped atoms stay intact. Unproved literal delimiter
     * attachment refuses rather than changing the source grammar. */
    for (size_t i = 0; i < count; ++i)
    {
        unsigned char before = 0;
        unsigned char after = 0;
        const size_t a = edits[i].start;
        const size_t b = a + edits[i].delete_length;
        if (a != 0)
        {
            status = litryn_source_copy(source, litryn_source_revision(source), a - 1, 1, &before);
        }
        if (status == LITRYN_OK && b < litryn_source_length(source))
        {
            status = litryn_source_copy(source, litryn_source_revision(source), b, 1, &after);
        }
        work->source_bytes_copied += (size_t)(a != 0) + (size_t)(b < litryn_source_length(source));
        work->context_bytes_inspected +=
            (size_t)(a != 0) + (size_t)(b < litryn_source_length(source));
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (edits[i].insert_length != 0)
        {
            if (after == '{')
            {
                *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
                return LITRYN_OK;
            }
            continue;
        }
        if ((before == '}' || before == '^' || before == '_') && after == '{')
        {
            *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
            return status;
        }
    }
    return LITRYN_OK;
}

static litryn_result join_inline_check(const litryn_source *source,
                                       const litryn_syntax_tree *syntax,
                                       const litryn_authored_plan_edit *edits, size_t count,
                                       litryn_authored_edit_measurement *work,
                                       litryn_authored_edit_capability *capability)
{
    litryn_result status = command_batch_check(source, syntax, edits, count, work, capability);
    if (status != LITRYN_OK || *capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        return status;
    }
    return join_delimiter_check(source, edits, count, work, capability);
}

/* Encoders borrow input and caller-owned destination. A NULL destination counts
 * required bytes before the caller allocates; false reports size overflow.
 * They retain neither buffer. Only finalized plans may own emitted payload. */
static bool litryn_edit_append_escaped(unsigned char *destination, size_t *at,
                                       const unsigned char *bytes, size_t length)
{
    for (size_t i = 0; i < length; ++i)
    {
        if (literal_width(bytes[i], false) == 2)
        {
            destination[(*at)++] = '\\';
        }
        destination[(*at)++] = bytes[i];
    }
    return true;
}

/* Only source already proved to be prose participates. This byte predicate is
 * used inside the validated Text, never to discover ownership or Paragraphs. */
static bool ordinary_byte(unsigned char byte)
{
    return horizontal_scalar(byte) || byte == '\r' || byte == '\n';
}

/* Explicit spaces and escapes are distinct neighbors. */
static bool litryn_edit_ordinary_whitespace_at(const litryn_edit_text_context *context,
                                               size_t position, bool before, size_t *out_end,
                                               litryn_authored_edit_measurement *measurement)
{
    if (before)
    {
        if (position <= context->start)
        {
            return false;
        }
        --position;
    }
    for (size_t i = 0; i < context->fragment_count; ++i)
    {
        const litryn_authored_text_fragment f = context->fragments[i];
        const size_t end = f.origin.start + f.origin.length;
        if (position < f.origin.start || position >= end)
        {
            continue;
        }
        if (f.kind == LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE ||
            f.kind == LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE)
        {
            if (out_end != NULL)
            {
                *out_end = end;
                while (*out_end < context->end &&
                       ordinary_byte(context->bytes[*out_end - context->start]))
                {
                    ++*out_end;
                    ++measurement->context_bytes_inspected;
                }
            }
            return true;
        }
        if (f.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES &&
            context->bytes[position - context->start] == ' ')
        {
            if (out_end != NULL)
            {
                *out_end = position + 1;
                while (*out_end < context->end &&
                       ordinary_byte(context->bytes[*out_end - context->start]))
                {
                    ++*out_end;
                    ++measurement->context_bytes_inspected;
                }
            }
            return true;
        }
        return false;
    }
    return false;
}

/* Repeated intentions beside an intentional atom retain the one-command-per-unit
 * spelling, without consulting input history or treating it as collapsible. */
static bool intentional_boundary_at(const litryn_edit_text_context *context, size_t position,
                                    bool before, litryn_authored_edit_measurement *measurement)
{
    for (size_t i = 0; i < context->fragment_count; ++i)
    {
        const litryn_authored_text_fragment fragment = context->fragments[i];
        ++measurement->text_fragments_inspected;
        if ((fragment.kind == LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE ||
             fragment.kind == LITRYN_AUTHORED_TEXT_HARD_BREAK) &&
            position == fragment.origin.start + (before ? fragment.origin.length : 0))
        {
            return true;
        }
    }
    return false;
}

/* What a command is to the text beside it on its line. */
typedef enum beside_kind
{
    BESIDE_THING,  /* A thing of its own, which may show nothing there. */
    BESIDE_FORMAT, /* Some of that text, formatted: it goes on through the body. */
    BESIDE_WORD,   /* It shows as a word does, with no space at its ends. */
    BESIDE_BREAK   /* The paragraph before it ends there, and one starts after it. */
} beside_kind;

/* The same of the construct at `entry`, or of the one a standalone construct holds. */
static beside_kind beside_construct(const litryn_authored_text_edit_request *request, size_t entry,
                                    litryn_authored_edit_measurement *measurement)
{
    static const struct
    {
        const char *name;
        beside_kind kind;
    } named[] = {
        {"format", BESIDE_FORMAT},    {"color", BESIDE_FORMAT},    {"link", BESIDE_FORMAT},
        {"nobreak", BESIDE_FORMAT},   {"verb", BESIDE_WORD},       {"ref", BESIDE_WORD},
        {"page-number", BESIDE_WORD}, {"page-count", BESIDE_WORD}, {"today", BESIDE_WORD},
        {"footnote", BESIDE_WORD},    {"endnote", BESIDE_WORD},    {"heading", BESIDE_BREAK},
        {"block", BESIDE_BREAK},      {"contents", BESIDE_BREAK},  {"endnotes", BESIDE_BREAK}};

    const litryn_syntax_tree *syntax = request->syntax;
    const litryn_syntax_record *record = litryn_syntax_record_at(syntax, entry);
    for (size_t i = entry + 1 + record->as.node.metadata; i < entry + record->as.node.entries;)
    {
        const litryn_syntax_record *child = litryn_syntax_record_at(syntax, i);
        ++measurement->syntax_records_inspected;
        if (child->type != LITRYN_SYNTAX_RECORD_NODE)
        {
            ++i;
            continue;
        }
        if (child->as.node.kind == LITRYN_SYNTAX_CONSTRUCT)
        {
            return beside_construct(request, i, measurement);
        }
        if (child->as.node.kind == LITRYN_SYNTAX_QUALIFIED_NAME)
        {
            unsigned char spelled[sizeof("page-number") - 1];
            const size_t length = child->as.node.length;
            if (length > sizeof(spelled) ||
                litryn_source_copy(request->source, request->expected_revision,
                                   litryn_edit_record_start(syntax, i), length,
                                   spelled) != LITRYN_OK)
            {
                return BESIDE_THING;
            }
            measurement->source_bytes_copied += length;
            for (size_t n = 0; n < sizeof(named) / sizeof(*named); ++n)
            {
                if (strlen(named[n].name) == length && !memcmp(spelled, named[n].name, length))
                {
                    return named[n].kind;
                }
            }
            return BESIDE_THING;
        }
        i += child->as.node.entries;
    }
    return BESIDE_THING;
}

static bool wrapper_kind(litryn_syntax_kind kind)
{
    return kind == LITRYN_SYNTAX_STRONG || kind == LITRYN_SYNTAX_EMPHASIS ||
           kind == LITRYN_SYNTAX_STRIKE || kind == LITRYN_SYNTAX_UNDERLINE ||
           kind == LITRYN_SYNTAX_SUPERSCRIPT || kind == LITRYN_SYNTAX_SUBSCRIPT;
}

/* Whether a tab or a fixed-width space (an explicit space other than U+0020) ends (`before`)
 * or starts at `position` in the Text: ordinary spaces beside one merge into it (LANGUAGE §8),
 * so a run there shows nothing of its own. */
static bool merging_space_at(const litryn_edit_text_context *context, size_t position, bool before,
                             litryn_authored_edit_measurement *measurement)
{
    for (size_t i = 0; i < context->fragment_count; ++i)
    {
        const litryn_authored_text_fragment f = context->fragments[i];
        ++measurement->text_fragments_inspected;
        if (f.kind == LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE && f.value != ' ' &&
            (before ? f.origin.start + f.origin.length == position : f.origin.start == position))
        {
            return true;
        }
    }
    return false;
}

/* Past the comment lines beside ordinary whitespace ending (`before`) or starting at `position`
 * in the Text: the position where the text they stand between resumes, the whitespace after
 * (or before) the last of them skipped too; `position` itself where no comment line stands
 * there. A comment line's line endings read as one space (EDITING "Comment lines in text"), so an
 * edge or a neighbour is looked for beyond them. */
static litryn_result beyond_comment_lines(const litryn_authored_text_edit_request *request,
                                          const litryn_edit_text_context *context, size_t position,
                                          bool before, size_t *out,
                                          litryn_authored_edit_measurement *measurement)
{
    size_t at = position;
    *out = position;
    for (bool crossed = false;;)
    {
        size_t end = 0, start = at;
        litryn_result status = LITRYN_OK;
        if (!before && at < context->end)
        {
            status = litryn_edit_comment_opening(request->syntax, at, &end, measurement);
        }
        else if (before && at > context->start)
        {
            size_t leaf;
            status = litryn_edit_leaf_at(request->syntax, at - 1, &leaf, measurement);
            if (status == LITRYN_OK &&
                litryn_syntax_record_at(request->syntax, leaf)->as.node.kind ==
                    LITRYN_SYNTAX_COMMENT)
            {
                start = litryn_edit_record_start(request->syntax, leaf);
                status =
                    start >= context->start
                        ? litryn_edit_comment_opening(request->syntax, start, &end, measurement)
                        : LITRYN_OK;
                end = end == at ? end : 0;
            }
        }
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (end == 0 || end == SIZE_MAX)
        {
            *out = crossed ? at : position;
            return LITRYN_OK;
        }
        crossed = true;
        at = before ? start : end;
        while (before
                   ? at > context->start && ordinary_byte(context->bytes[at - 1 - context->start])
                   : at < context->end && ordinary_byte(context->bytes[at - context->start]))
        {
            at += before ? (size_t)-1 : 1;
            ++measurement->context_bytes_inspected;
        }
    }
}

/* Source planning has broader admission than visual profiles. At a direct
 * Text edge, inspect only its canonical Paragraph's semantic neighbors.
 * Formatting is transparent; Content siblings and opaque owners are barriers.
 * This establishes whether a raw payload space would collapse or disappear,
 * without parsing source spelling or scanning other Paragraphs. */
static litryn_result horizontal_or_paragraph_edge(const litryn_authored_text_edit_request *request,
                                                  const litryn_edit_text_context *context,
                                                  size_t position, bool before, bool *out,
                                                  bool *out_edge, bool *out_explicit_space,
                                                  bool *out_opaque,
                                                  litryn_authored_edit_measurement *measurement)
{
    const litryn_syntax_tree *syntax = request->syntax;
    const litryn_syntax_record *paragraph =
        litryn_syntax_record_at(syntax, context->paragraph_entry);
    const size_t limit = context->paragraph_entry + paragraph->as.node.entries;
    bool found = false, raw = false, soft = false, explicit_space = false, opaque = false;
    size_t candidate = 0;
    size_t held_end = SIZE_MAX; /* The end of the innermost command whose text it is in. */
    for (size_t entry = context->paragraph_entry + 1; entry < limit;)
    {
        const litryn_syntax_record *record = litryn_syntax_record_at(syntax, entry);
        ++measurement->syntax_records_inspected;
        if (record->type != LITRYN_SYNTAX_RECORD_NODE)
        {
            ++entry;
            continue;
        }
        const litryn_syntax_kind kind = record->as.node.kind;
        const size_t start = litryn_edit_record_start(syntax, entry);
        const size_t end = start + record->as.node.length;
        if (before && start >= position)
        {
            break;
        }
        if (!before && start >= held_end)
        {
            break; /* Past its closing brace: the text's edge. */
        }
        if (!before && end <= position)
        {
            entry += record->as.node.entries;
            continue;
        }
        const bool construct =
            kind == LITRYN_SYNTAX_CONSTRUCT || kind == LITRYN_SYNTAX_STANDALONE_CONSTRUCT;
        const beside_kind beside =
            construct ? beside_construct(request, entry, measurement) : BESIDE_THING;
        bool transparent =
            kind == LITRYN_SYNTAX_PARAGRAPH || wrapper_kind(kind) || beside == BESIDE_FORMAT;
        if (kind == LITRYN_SYNTAX_CONTENT)
        {
            const size_t owner = litryn_syntax_parent_entry(syntax, entry);
            const litryn_syntax_record *parent = litryn_syntax_record_at(syntax, owner);
            ++measurement->syntax_records_inspected;
            transparent = parent != NULL && parent->type == LITRYN_SYNTAX_RECORD_NODE &&
                          (wrapper_kind(parent->as.node.kind) ||
                           (parent->as.node.kind == LITRYN_SYNTAX_CONSTRUCT &&
                            beside_construct(request, owner, measurement) == BESIDE_FORMAT));
        }
        /* A \\block holding the position is a container: its edges are the paragraph's. So is a
         * row or an item standing on its own lines in a table's or list's body (LANGUAGE §8). */
        if (!transparent && (construct || kind == LITRYN_SYNTAX_CONTENT) && start < position &&
            end > position)
        {
            transparent = true;
            /* Any command but a format bounds the text in it: what stands before or after it on
             * its line (layout spaces, the next cell) is no neighbour of that text. */
            if (kind == LITRYN_SYNTAX_CONSTRUCT)
            {
                held_end = end;
                if (before)
                {
                    found = raw = soft = explicit_space = opaque = false;
                }
            }
        }
        if (transparent)
        {
            ++entry;
            continue;
        }
        /* A blank line in a native scope's flow, or a row's `|`, parts its paragraphs (as
         * lowering's presentation separator does): an edge. So does a heading, a \\block,
         * \\contents or \\endnotes on either side: one ends the paragraph before it and starts a
         * new one after it (LANGUAGE §12 "Paragraphs"). */
        bool separator = kind == LITRYN_SYNTAX_CELL_SEPARATOR || beside == BESIDE_BREAK;
        if (kind == LITRYN_SYNTAX_BLANK_LINE)
        {
            const size_t owner = litryn_syntax_parent_entry(syntax, entry);
            const litryn_syntax_record *parent = litryn_syntax_record_at(syntax, owner);
            bool limited = false;
            ++measurement->syntax_records_inspected;
            separator = parent != NULL && parent->type == LITRYN_SYNTAX_RECORD_NODE &&
                        (wrapper_kind(parent->as.node.kind) ||
                         (parent->as.node.kind == LITRYN_SYNTAX_CONTENT &&
                          litryn_edit_presentation_content(request, owner, measurement, SIZE_MAX,
                                                           &limited)));
        }
        if (separator)
        {
            found = raw = soft = explicit_space = opaque = false;
            if (!before)
            {
                break;
            }
            entry += record->as.node.entries;
            continue;
        }
        if (kind != LITRYN_SYNTAX_TOKEN && kind != LITRYN_SYNTAX_TRIVIA &&
            kind != LITRYN_SYNTAX_NAME && kind != LITRYN_SYNTAX_QUALIFIED_NAME &&
            kind != LITRYN_SYNTAX_ARGUMENTS && record->as.node.length != 0)
        {
            found = true;
            raw = kind == LITRYN_SYNTAX_RAW_CONTENT;
            explicit_space = kind == LITRYN_SYNTAX_SPACE;
            soft = kind == LITRYN_SYNTAX_SOFT_NEWLINE || kind == LITRYN_SYNTAX_NEWLINE;
            opaque = !raw && !soft && !explicit_space && kind != LITRYN_SYNTAX_PROSE_ESCAPE &&
                     kind != LITRYN_SYNTAX_MATH && beside != BESIDE_WORD;
            candidate = before ? (end < position ? end : position) - 1
                               : (start > position ? start : position);
            if (!before)
            {
                break;
            }
        }
        entry += record->as.node.entries;
    }
    if (out_opaque != NULL)
    {
        *out_opaque = opaque;
    }
    if (out_edge != NULL)
    {
        *out_edge = !found;
    }
    if (out_explicit_space != NULL)
    {
        *out_explicit_space = explicit_space;
    }
    if (!found)
    {
        *out = true;
        return LITRYN_OK;
    }
    *out = soft;
    if (raw)
    {
        unsigned char byte;
        litryn_result status =
            litryn_source_copy(request->source, request->expected_revision, candidate, 1, &byte);
        ++measurement->source_bytes_copied;
        ++measurement->context_bytes_inspected;
        if (status != LITRYN_OK)
        {
            return status;
        }
        *out = horizontal_scalar(byte);
    }
    return LITRYN_OK;
}

/* An edge sequence of intentional spaces keeps one canonical command per
 * requested unit, including successive input events at its content-side edge. */
static bool edge_space_sequence(const litryn_edit_text_context *context, size_t position,
                                bool before, litryn_authored_edit_measurement *measurement)
{
    const size_t start = before ? context->start : position;
    const size_t end = before ? position : context->end;
    for (size_t i = 0; i < context->fragment_count; ++i)
    {
        const litryn_authored_text_fragment f = context->fragments[i];
        const size_t f_end = f.origin.start + f.origin.length;
        if (f_end <= start || f.origin.start >= end)
        {
            continue;
        }
        ++measurement->text_fragments_inspected;
        if (f.kind == LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE ||
            f.kind == LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE ||
            f.kind == LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE)
        {
            continue;
        }
        if (f.kind != LITRYN_AUTHORED_TEXT_LITERAL_BYTES)
        {
            return false;
        }
        const size_t first = f.origin.start > start ? f.origin.start : start;
        const size_t last = f_end < end ? f_end : end;
        for (size_t p = first; p < last; ++p)
        {
            ++measurement->context_bytes_inspected;
            if (!horizontal_scalar(context->bytes[p - context->start]))
            {
                return false;
            }
        }
    }
    return true;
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

/* The same two-pass encoder sizes and emits literal intentions. One raw space
 * starts an isolated payload run; additional units, and runs touching retained
 * ordinary separators, use the canonical explicit spelling. Only syntax-bearing
 * punctuation is escaped (see literal_width), so a sizing pass needs no context.
 * Retained source is never passed through this encoder. */
bool litryn_edit_encode_literal(unsigned char *destination, size_t *at, const unsigned char *bytes,
                                size_t length, bool left_horizontal, bool right_horizontal,
                                bool pipe)
{
    static const unsigned char space[] = "\\space" LITRYN_EDIT_NAME_END;
    static const unsigned char newline[] = "\\newline" LITRYN_EDIT_NAME_END;
    size_t i = 0;
    while (i < length)
    {
        if (bytes[i] == '\n')
        {
            const size_t width = sizeof(newline) - 1;
            if (width > SIZE_MAX - *at)
            {
                return false;
            }
            if (destination)
            {
                memcpy(destination + *at, newline, width);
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
                const size_t width = explicit_unit ? sizeof(space) - 1 : 1;
                if (width > SIZE_MAX - *at)
                {
                    return false;
                }
                if (destination != NULL)
                {
                    if (explicit_unit)
                    {
                        memcpy(destination + *at, space, width);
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

bool litryn_authored_edit_encode_typed(unsigned char *destination, size_t *at, const void *text,
                                       size_t length, bool left, bool right, bool pipe)
{
    return litryn_edit_encode_literal(destination, at, text, length, left, right, pipe);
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

void litryn_edit_end_atoms(unsigned char *bytes, size_t *length, int next, int after, size_t *mark)
{
    const size_t cut = sizeof(LITRYN_EDIT_NAME_END) - 1;
    for (size_t i = 0; i < *length;)
    {
        if (bytes[i] != '\\')
        {
            ++i;
            continue;
        }
        size_t width = 0;
        for (size_t a = 0; a < sizeof(written_atoms) / sizeof(written_atoms[0]) && width == 0; ++a)
        {
            const size_t n = strlen(written_atoms[a]);
            width = *length - i >= n && memcmp(bytes + i, written_atoms[a], n) == 0 ? n : 0;
        }
        if (width == 0)
        {
            /* An escape, or another written command whose rest holds no backslash. */
            i += 2;
            continue;
        }
        const size_t end = i + width;
        const int first = end < *length ? bytes[end] : next;
        const int second = end + 1 < *length ? bytes[end + 1] : end + 1 == *length ? next : after;
        if (litryn_edit_name_needs_end(first, second))
        {
            i = end;
            continue;
        }
        memmove(bytes + end - cut, bytes + end, *length - end);
        *length -= cut;
        if (mark != NULL && *mark > end - cut)
        {
            *mark = *mark >= end ? *mark - cut : end - cut;
        }
        i = end - cut;
    }
}

litryn_result litryn_edit_end_atoms_at(const litryn_source *source, litryn_u64 revision,
                                       size_t source_length, size_t position, unsigned char *bytes,
                                       size_t *length, size_t *mark,
                                       litryn_authored_edit_measurement *measurement)
{
    if (litryn_source_revision(source) != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    /* The source is read only for an atom at the end of the bytes. */
    const bool last = ends_written_atom(bytes, *length, false);
    /* The byte after the next only behind a dot, which it decides. */
    int next[2] = {-1, -1};
    for (size_t i = 0; last && i < 2 && (i == 0 || next[0] == '.') && position + i < source_length;
         ++i)
    {
        /* Read through a cursor, as the joins read what follows an edit: inspected, not copied. */
        litryn_source_cursor cursor;
        const unsigned char *span = NULL;
        size_t spanned = 0;
        const litryn_result status = litryn_source_cursor_seek(source, position + i, &cursor);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (!litryn_source_cursor_span(&cursor, &span, &spanned) || spanned == 0)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        ++measurement->context_bytes_inspected;
        next[i] = span[0];
    }
    litryn_edit_end_atoms(bytes, length, next[0], next[1], mark);
    return LITRYN_OK;
}

/* The byte at `at` of the document the edits make, counted from edits[i]'s insert start (`bytes`
 * holding it): -1 past its end. */
static litryn_result planned_byte(const litryn_source *source, litryn_u64 revision,
                                  size_t source_length, const litryn_authored_plan_edit *edits,
                                  size_t count, size_t i, const unsigned char *bytes, size_t at,
                                  int *out, litryn_authored_edit_measurement *measurement)
{
    *out = -1;
    if (at < edits[i].insert_length)
    {
        *out = bytes[at];
        return LITRYN_OK;
    }
    at -= edits[i].insert_length;
    size_t position = edits[i].start + edits[i].delete_length;
    for (size_t j = i + 1;;)
    {
        if (j < count && edits[j].start == position)
        {
            if (at < edits[j].insert_length)
            {
                *out = edits[j].insert[at];
                return LITRYN_OK;
            }
            at -= edits[j].insert_length;
            position += edits[j].delete_length;
            ++j;
            continue;
        }
        const size_t gap = j < count ? edits[j].start - position : source_length - position;
        if (at < gap)
        {
            unsigned char byte;
            const litryn_result status =
                litryn_edit_source_byte(source, revision, position + at, &byte, measurement);
            *out = status == LITRYN_OK ? byte : -1;
            return status;
        }
        if (j >= count)
        {
            return LITRYN_OK;
        }
        at -= gap;
        position += gap;
    }
}

/* litryn_edit_end_atoms for the bytes [from, *to) of `bytes`, the writable insert of edits[i]
 * (`count` edits of the source the revision and length name, ascending and disjoint), before what
 * the document holds after them once every edit applies: later edits' inserts, which must already
 * be final, and the source between them. The insert's later bytes move down with its length;
 * *to and *mark (a position in `bytes`, or NULL) move with them. */
static litryn_result end_planned_atoms(const litryn_source *source, litryn_u64 revision,
                                       size_t source_length, litryn_authored_plan_edit *edits,
                                       size_t count, size_t i, unsigned char *bytes, size_t from,
                                       size_t *to, size_t *mark,
                                       litryn_authored_edit_measurement *measurement)
{
    int next;
    int after = -1;
    litryn_result status = planned_byte(source, revision, source_length, edits, count, i, bytes,
                                        *to, &next, measurement);
    if (status == LITRYN_OK && next == '.')
    {
        status = planned_byte(source, revision, source_length, edits, count, i, bytes, *to + 1,
                              &after, measurement);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    size_t length = *to - from;
    size_t moved = mark != NULL && *mark >= from ? *mark - from : SIZE_MAX;
    litryn_edit_end_atoms(bytes + from, &length, next, after, moved != SIZE_MAX ? &moved : NULL);
    const size_t cut = *to - from - length;
    if (cut != 0)
    {
        memmove(bytes + from + length, bytes + *to, edits[i].insert_length - *to);
        edits[i].insert_length -= cut;
        *to -= cut;
        if (moved != SIZE_MAX)
        {
            *mark = from + moved;
        }
    }
    return LITRYN_OK;
}

/* Only buffers produced by the literal encoder/retained-source shielding enter
 * here. A literal backslash is escaped, so this exact suffix preceded by an even
 * backslash run can only be an emitted command, never command-looking user text. Check the
 * finalized bytes, including a retained suffix, before any plan/no-op/proof is published. */
static litryn_result validate_generated_command_boundary(
    const litryn_source *source, const litryn_syntax_tree *syntax, size_t owner_entry,
    size_t edit_end, const unsigned char *insert, size_t insert_length,
    litryn_authored_edit_measurement *measurement, litryn_authored_edit_capability *capability)
{
    static const char *const commands[] = {"\\space" LITRYN_EDIT_NAME_END,
                                           "\\newline" LITRYN_EDIT_NAME_END};
    size_t suffix_end = insert_length;
    while (suffix_end != 0)
    {
        ++measurement->generated_boundary_bytes_inspected;
        if (!horizontal_scalar(insert[suffix_end - 1]))
        {
            break;
        }
        --suffix_end;
    }
    bool generated = false;
    for (size_t c = 0; c < sizeof(commands) / sizeof(commands[0]); ++c)
    {
        const size_t length = strlen(commands[c]);
        if (suffix_end >= length)
        {
            measurement->generated_boundary_bytes_inspected += length;
            if (memcmp(insert + suffix_end - length, commands[c], length) == 0)
            {
                size_t slashes = 0;
                while (slashes < suffix_end - length &&
                       insert[suffix_end - length - slashes - 1] == '\\')
                {
                    ++slashes;
                }
                measurement->generated_boundary_bytes_inspected += slashes;
                generated = generated || slashes % 2 == 0;
            }
        }
    }
    if (!generated)
    {
        return LITRYN_OK;
    }
    const litryn_syntax_record *owner = litryn_syntax_record_at(syntax, owner_entry);
    size_t owner_end;
    ++measurement->syntax_records_inspected;
    if (owner == NULL || owner->type != LITRYN_SYNTAX_RECORD_NODE ||
        !litryn_edit_add_size(litryn_edit_record_start(syntax, owner_entry), owner->as.node.length,
                              &owner_end) ||
        edit_end < litryn_edit_record_start(syntax, owner_entry) || edit_end > owner_end)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (edit_end == owner_end)
    {
        return LITRYN_OK;
    }
    litryn_parser_cursor cursor;
    litryn_result status =
        litryn_parser_cursor_init(source, litryn_syntax_tree_source_revision(syntax), &cursor);
    if (status != LITRYN_OK)
    {
        return status;
    }
    status = litryn_parser_cursor_seek(&cursor, edit_end);
    if (status != LITRYN_OK)
    {
        return status;
    }
    cursor.length = owner_end;
    measurement->generated_boundary_bytes_inspected += cursor.position - edit_end + 1;
    measurement->context_bytes_inspected += cursor.position - edit_end + 1;
    if (litryn_parser_peek(&cursor, 0) == '[')
    {
        /* Bare prose brackets are ordinary text, but a generated command would attach them. */
        size_t ahead = 1;
        while (litryn_parser_peek(&cursor, ahead) == '=')
        {
            ++ahead;
        }
        measurement->generated_boundary_bytes_inspected += ahead;
        measurement->context_bytes_inspected += ahead;
        if (litryn_parser_peek(&cursor, ahead) == '[')
        {
            *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
        }
        return LITRYN_OK;
    }
    if (litryn_parser_peek(&cursor, 0) != '{')
    {
        return LITRYN_OK;
    }
    const size_t position = cursor.position;
    size_t leaf;
    status = litryn_edit_leaf_at(syntax, position, &leaf, measurement);
    if (status != LITRYN_OK)
    {
        return status;
    }
    const size_t parent = litryn_syntax_parent_entry(syntax, leaf);
    const litryn_syntax_record *content = litryn_syntax_record_at(syntax, parent);
    ++measurement->syntax_records_inspected;
    if (content != NULL && content->type == LITRYN_SYNTAX_RECORD_NODE &&
        content->as.node.kind == LITRYN_SYNTAX_CONTENT &&
        litryn_edit_record_start(syntax, parent) == position)
    {
        *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
    }
    return LITRYN_OK;
}

static bool space_atom(const litryn_edit_text_context *context, litryn_authored_text_fragment atom,
                       litryn_authored_edit_measurement *measurement)
{
    /* `\\space`, ended by its name end or not. */
    const size_t bare = sizeof("\\space") - 1;
    if (atom.kind != LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE ||
        (atom.origin.length != bare && atom.origin.length != sizeof(SPACE_ATOM) - 1))
    {
        return false;
    }
    measurement->context_bytes_inspected += atom.origin.length;
    return memcmp(context->bytes + atom.origin.start - context->start, SPACE_ATOM,
                  atom.origin.length) == 0;
}

/* The run of canonical `\\space` that ends at `position`, where a word is typed: how many there
 * are, their bytes in *width. The first of them becomes the ordinary space before the word, as the
 * encoder writes one, so there are none after a break or another separator, beside which that
 * would show nothing; *leads, the Text starts with them. Context acquisition has proved each
 * fragment's complete CST origin and same Text ownership. */
static size_t continuation_space(const litryn_edit_text_context *context, size_t position,
                                 size_t *width, bool *leads,
                                 litryn_authored_edit_measurement *measurement)
{
    *width = 0;
    *leads = false;
    size_t low = 0;
    size_t high = context->fragment_count;
    while (low < high)
    {
        const size_t mid = low + (high - low) / 2;
        const litryn_authored_origin origin = context->fragments[mid].origin;
        ++measurement->text_fragments_inspected;
        if (origin.start + origin.length < position)
        {
            low = mid + 1;
        }
        else
        {
            high = mid;
        }
    }
    size_t first = low < context->fragment_count ? low + 1 : 0;
    size_t start = position;
    for (; first; --first)
    {
        const litryn_authored_text_fragment atom = context->fragments[first - 1];
        ++measurement->text_fragments_inspected;
        if (atom.origin.start + atom.origin.length != start ||
            !space_atom(context, atom, measurement))
        {
            break;
        }
        start = atom.origin.start;
    }
    if (start == position)
    {
        return 0;
    }
    *leads = start == context->start;
    if (!*leads)
    {
        ++measurement->context_bytes_inspected;
        if (!first || context->fragments[first - 1].kind != LITRYN_AUTHORED_TEXT_LITERAL_BYTES ||
            ordinary_byte(context->bytes[start - context->start - 1]))
        {
            return 0;
        }
    }
    *width = position - start;
    return low + 1 - first;
}

static litryn_result
plan_text(litryn_allocator allocator, const litryn_authored_text_edit_request *request,
          const litryn_authored_content_scope *scope, bool replacement_horizontal,
          litryn_authored_edit_measurement measurement, litryn_authored_text_edit_plan **out_plan,
          litryn_authored_edit_disposition *out_disposition,
          litryn_authored_edit_capability *out_capability,
          litryn_authored_edit_measurement *out_measurement)
{
    litryn_edit_text_context context = {0};
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    const size_t caret = request->selection.start;
    size_t edit_start = caret;
    size_t edit_end = caret;
    size_t replacement_encoded = 0;
    size_t candidate_capacity = 0;
    size_t prefix_length;
    size_t suffix_length;
    size_t at = 0;
    size_t caret_prefix;
    unsigned char *candidate = NULL;
    const unsigned char *replacement = request->replacement;
    const bool replacement_breaks = memchr(replacement, '\n', request->replacement_length) != NULL;
    bool left_horizontal = false, right_horizontal = false;
    bool shield_horizontal = false, shield_left = false, simplify_space = false;
    size_t merged_after = 0;
    size_t simplify_atoms = 0, simplify_width = 0;
    bool terminate_name = false;
    litryn_result status = litryn_edit_find_scoped_text_context(request, allocator, scope, &context,
                                                                &measurement, &capability);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    if (!selection_valid(&context, request->selection))
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
        goto done;
    }
    /* A visible ordinary supplier can continue in another formatting Text.
     * Text at that shared source side would expose its hidden neighbor. This Text-only route cannot
     * coordinate that owner's spelling. */
    const bool at_start =
        caret == context.start &&
        litryn_edit_ordinary_whitespace_at(&context, context.start, false, NULL, &measurement);
    const bool at_end =
        caret == context.end &&
        litryn_edit_ordinary_whitespace_at(&context, context.end, true, NULL, &measurement);
    for (size_t side = 0; side < 2; ++side)
    {
        if (!(side == 0 ? at_start : at_end))
        {
            continue;
        }
        bool ordinary, edge;
        status =
            horizontal_or_paragraph_edge(request, &context, side == 0 ? context.start : context.end,
                                         side == 0, &ordinary, &edge, NULL, NULL, &measurement);
        if (status != LITRYN_OK)
        {
            goto done;
        }
        if (ordinary && !edge)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
            goto done;
        }
    }
    /* A terminal pasted break needs a stop in this source owner. At a
     * formatting boundary the following owner's glyph cannot supply that proof.
     * A leading break must not suppress another owner's ordinary separator. */
    if (replacement_breaks)
    {
        for (size_t side = 0; side < 2; ++side)
        {
            const bool before = side == 0;
            if (!(before ? caret == context.start && replacement[0] == '\n'
                         : caret == context.end &&
                               replacement[request->replacement_length - 1] == '\n'))
            {
                continue;
            }
            bool ordinary, edge;
            status = horizontal_or_paragraph_edge(request, &context,
                                                  before ? context.start : context.end, before,
                                                  &ordinary, &edge, NULL, NULL, &measurement);
            if (status != LITRYN_OK)
            {
                goto done;
            }
            /* An opaque Style neighbor is not evidence that its visible edge
             * contains no ordinary space. This owner cannot re-spell it. */
            if (!edge)
            {
                capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
                goto done;
            }
        }
    }
    left_horizontal = litryn_edit_ordinary_whitespace_at(&context, caret, true, NULL, &measurement);
    right_horizontal =
        litryn_edit_ordinary_whitespace_at(&context, caret, false, NULL, &measurement);
    /* A pasted break must not suppress a previously visible retained separator.
     * Only the exact local ordinary supplier can be re-spelled here; one past the
     * formats round the text is the general edit's. */
    if (replacement_breaks &&
        ((replacement[0] == '\n' && left_horizontal) ||
         (replacement[request->replacement_length - 1] == '\n' && right_horizontal)))
    {
        if (replacement[0] == '\n' && left_horizontal)
        {
            size_t start = caret;
            while (start > context.start && ordinary_byte(context.bytes[start - context.start - 1]))
            {
                --start;
                ++measurement.context_bytes_inspected;
            }
            /* Beside comment lines the neighbour is the text before them. */
            size_t probe = start;
            status = beyond_comment_lines(request, &context, start, true, &probe, &measurement);
            bool ordinary = false, edge = false, opaque = false;
            if (status == LITRYN_OK)
            {
                status = horizontal_or_paragraph_edge(request, &context, probe, true, &ordinary,
                                                      &edge, NULL, &opaque, &measurement);
            }
            if (status != LITRYN_OK)
            {
                goto done;
            }
            if ((ordinary || opaque) && !edge)
            {
                capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
                goto done;
            }
            /* A run merged into a tab or a fixed-width space before it shows nothing: the break
             * goes at the caret, the run kept. */
            if (!edge && !merging_space_at(&context, start, true, &measurement))
            {
                shield_left = true;
                edit_start = start;
            }
        }
        if (replacement[request->replacement_length - 1] == '\n' && right_horizontal)
        {
            size_t end = caret;
            (void)litryn_edit_ordinary_whitespace_at(&context, caret, false, &end, &measurement);
            /* Beside comment lines the neighbour is the text after them; the explicit space
             * stands for the one their line endings read as (keep_comment_lines writes it on
             * the text's line). */
            size_t probe = end;
            status = beyond_comment_lines(request, &context, end, false, &probe, &measurement);
            bool ordinary = false, edge = false, opaque = false;
            if (status == LITRYN_OK)
            {
                status = horizontal_or_paragraph_edge(request, &context, probe, false, &ordinary,
                                                      &edge, NULL, &opaque, &measurement);
            }
            if (status != LITRYN_OK)
            {
                goto done;
            }
            if ((ordinary || opaque) && !edge)
            {
                capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
                goto done;
            }
            if (!edge && !merging_space_at(&context, end, false, &measurement))
            {
                shield_horizontal = true;
                edit_end = end;
            }
            else if (!edge)
            {
                /* The run kept after the break shows nothing: the caret stands past it, at the
                 * space it merged into. */
                merged_after = end - caret;
            }
        }
    }
    bool encode_left = left_horizontal, encode_right = right_horizontal;
    const bool leads = horizontal_scalar(replacement[0]);
    const bool trails = horizontal_scalar(replacement[request->replacement_length - 1]);
    if (leads && !encode_left && !(replacement_horizontal && encode_right))
    {
        encode_left = intentional_boundary_at(&context, caret, true, &measurement);
    }
    if (trails && !encode_right && !(replacement_horizontal && encode_left))
    {
        encode_right = intentional_boundary_at(&context, caret, false, &measurement);
    }
    if (leads && !encode_left && !(replacement_horizontal && encode_right) &&
        edge_space_sequence(&context, caret, true, &measurement))
    {
        status = horizontal_or_paragraph_edge(request, &context, context.start, true, &encode_left,
                                              NULL, NULL, NULL, &measurement);
    }
    if (status == LITRYN_OK && trails && !encode_right &&
        !(replacement_horizontal && encode_left) &&
        edge_space_sequence(&context, caret, false, &measurement))
    {
        status = horizontal_or_paragraph_edge(request, &context, context.end, false, &encode_right,
                                              NULL, NULL, NULL, &measurement);
    }
    if (status != LITRYN_OK)
    {
        goto done;
    }
    bool pipe = false;
    status = litryn_edit_pipe(request->syntax, caret, replacement, request->replacement_length,
                              &pipe, &measurement);
    if (status != LITRYN_OK)
    {
        goto done;
    }
    if (!litryn_edit_encode_literal(NULL, &replacement_encoded, replacement,
                                    request->replacement_length, encode_left, encode_right, pipe))
    {
        status = LITRYN_ERROR_OVERFLOW;
        goto done;
    }
    /* A typed line break is no word continuation: `\\space` before it stays, as a raw space
     * there would be hidden at the line's end. */
    if (!leads && replacement[0] != '\n' && replacement[0] != '\r' && edit_start == caret)
    {
        bool first; /* The run begins the Text. */
        simplify_atoms = continuation_space(&context, caret, &simplify_width, &first, &measurement);
        if (simplify_atoms && first)
        {
            /* Before it other words of the paragraph must stand. */
            bool ordinary, explicit_space, opaque;
            status = horizontal_or_paragraph_edge(request, &context, context.start, true, &ordinary,
                                                  NULL, &explicit_space, &opaque, &measurement);
            if (status != LITRYN_OK)
            {
                goto done;
            }
            simplify_atoms = ordinary || explicit_space || opaque ? 0 : simplify_atoms;
        }
        /* Only these already-validated atoms bypass the literal retained-prefix
         * encoder. All other footprint extensions keep their existing checks. */
        simplify_space = simplify_atoms != 0;
        edit_start -= simplify_space ? simplify_width : 0;
    }
    prefix_length = caret - edit_start;
    suffix_length = edit_end - caret;
    const size_t suffix_encoded = shield_horizontal ? 8 : suffix_length;
    const size_t prefix_encoded = simplify_space ? 1 + 8 * (simplify_atoms - 1)
                                  : shield_left  ? 8
                                                 : prefix_length;
    if (prefix_encoded > SIZE_MAX / 2 || (!shield_horizontal && suffix_encoded > SIZE_MAX / 2) ||
        !litryn_edit_add_size(2 * prefix_encoded, replacement_encoded, &candidate_capacity) ||
        !litryn_edit_add_size(candidate_capacity,
                              shield_horizontal ? suffix_encoded : 2 * suffix_encoded,
                              &candidate_capacity))
    {
        status = LITRYN_ERROR_OVERFLOW;
        goto done;
    }
    /* Three for a terminated command name and the dot it is written before, one for a respelled
     * `\\--` and three for a comment opener's shield (a backslash and the two retained hyphens it
     * moves before). */
    if (!litryn_edit_add_size(candidate_capacity, 7, &candidate_capacity))
    {
        status = LITRYN_ERROR_OVERFLOW;
        goto done;
    }
    if (candidate_capacity == 0)
    {
        candidate_capacity = 1;
    }
    status = litryn_edit_allocate_counted(allocator, candidate_capacity, 1, (void **)&candidate,
                                          &measurement);
    if (status != LITRYN_OK)
    {
        goto done;
    }
    if (simplify_space)
    {
        candidate[at++] = ' ';
        for (size_t i = 1; i < simplify_atoms; ++i)
        {
            memcpy(candidate + at, SPACE_ATOM, sizeof(SPACE_ATOM) - 1);
            at += sizeof(SPACE_ATOM) - 1;
        }
    }
    else if (shield_left)
    {
        memcpy(candidate, SPACE_ATOM, sizeof(SPACE_ATOM) - 1);
        at = 8;
    }
    else
    {
        litryn_edit_append_escaped(candidate, &at, context.bytes + edit_start - context.start,
                                   prefix_length);
    }
    (void)litryn_edit_encode_literal(candidate, &at, replacement, request->replacement_length,
                                     encode_left, encode_right, pipe);
    caret_prefix = at;
    if (shield_horizontal)
    {
        memcpy(candidate + at, SPACE_ATOM, sizeof(SPACE_ATOM) - 1);
        at += sizeof(SPACE_ATOM) - 1;
    }
    else
    {
        litryn_edit_append_escaped(candidate, &at, context.bytes + caret - context.start,
                                   suffix_length);
    }
    /* A space or line break written ends its name by itself before what follows it, `()` only
     * where that would continue or attach to it. */
    status = litryn_edit_end_atoms_at(request->source, request->expected_revision,
                                      request->expected_length, edit_end, candidate, &at,
                                      &caret_prefix, &measurement);
    if (status != LITRYN_OK)
    {
        goto done;
    }
    litryn_authored_plan_edit proposed = {edit_start, edit_end - edit_start, candidate, at};
    bool before_dot;
    status = litryn_edit_command_join(request->source, request->syntax, &proposed, 1, 0,
                                      &terminate_name, &before_dot, &measurement, &capability);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    if (terminate_name)
    {
        /* The name end, and the dot it goes before, which the edit then takes in. */
        const size_t end = sizeof(LITRYN_EDIT_NAME_END) - 1 + before_dot;
        memmove(candidate + end, candidate, at);
        memcpy(candidate, LITRYN_EDIT_NAME_END ".", end);
        at += end;
        caret_prefix += end;
        edit_start -= before_dot;
    }
    proposed.insert_length = at;
    /* An edit just after the `\\-` of a `\\--` that leaves no hyphen after it respells that pair's
     * first hyphen as a plain one; one after a discretionary hyphen that puts a hyphen there
     * refuses, having no spelling of a soft hyphen followed by a hyphen in text. */
    bool escape_changes;
    status = litryn_edit_escape_join(request->source, request->syntax, &proposed, 1, 0,
                                     &escape_changes, &measurement);
    if (status != LITRYN_OK)
    {
        goto done;
    }
    if (escape_changes)
    {
        unsigned char next = 0;
        if (edit_start < request->expected_length)
        {
            status = litryn_edit_source_byte(request->source, request->expected_revision,
                                             edit_start, &next, &measurement);
        }
        if (status != LITRYN_OK || next != '-')
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
            goto done;
        }
        memmove(candidate + 1, candidate, at);
        candidate[0] = '-';
        ++at;
        ++caret_prefix;
        edit_start -= 2;
        proposed = (litryn_authored_plan_edit){edit_start, edit_end - edit_start, candidate, at};
        /* A bare command's name before it would go on in it. */
        bool ends = false;
        status = litryn_edit_command_join(request->source, request->syntax, &proposed, 1, 0, &ends,
                                          &before_dot, &measurement, &capability);
        if (status == LITRYN_OK && ends)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
        }
        if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            goto done;
        }
    }
    /* A comment opener the edit leaves at a line's start becomes `\\--`: a backslash before it,
     * taking in the retained hyphens of the opener that precede the edit. */
    bool opener;
    bool shieldable;
    size_t before;
    size_t ahead;
    status = litryn_edit_comment_opener(request->source, request->syntax, &proposed, 1, 0, &opener,
                                        &shieldable, &before, &ahead, &measurement);
    if (status != LITRYN_OK)
    {
        goto done;
    }
    if (opener && !shieldable)
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
        goto done;
    }
    if (opener && before != 0)
    {
        memmove(candidate + 1 + before, candidate, at);
        candidate[0] = '\\';
        memset(candidate + 1, '-', before);
        at += 1 + before;
        caret_prefix += 1 + before;
        edit_start -= before;
    }
    else if (opener && ahead <= at)
    {
        memmove(candidate + ahead + 1, candidate + ahead, at - ahead);
        candidate[ahead] = '\\';
        caret_prefix += ahead < caret_prefix;
        ++at;
    }
    else if (opener)
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
        goto done;
    }
    proposed = (litryn_authored_plan_edit){edit_start, edit_end - edit_start, candidate, at};
    if (opener || escape_changes)
    {
        /* The respelled or shielded edit is checked again whole. */
        bool comment_shield = false;
        status = litryn_edit_comment_join(request->source, request->syntax, &proposed, 1, 0,
                                          &comment_shield, NULL, &measurement, &capability);
        if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            goto done;
        }
        if (comment_shield)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
            goto done;
        }
    }
    measurement.replacement_bytes_inspected = request->replacement_length;
    status = validate_generated_command_boundary(request->source, request->syntax,
                                                 context.paragraph_entry, edit_end, candidate, at,
                                                 &measurement, &capability);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    size_t post;
    if (!litryn_edit_add_size(edit_start, caret_prefix + merged_after, &post))
    {
        status = LITRYN_ERROR_OVERFLOW;
        goto done;
    }
    const litryn_authored_edit_affinity affinity =
        replacement_breaks && replacement[request->replacement_length - 1] == '\n' &&
                caret != context.end
            ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT
            : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
    if (edit_start < context.start || edit_end > context.end)
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
        goto done;
    }
    const litryn_authored_plan_edit edit = {edit_start, edit_end - edit_start, candidate, at};
    /* Text ending in a `^` or `_` would make a prose script of a `{` after it. */
    if (edit_end < request->expected_length &&
        (candidate[at - 1] == '^' || candidate[at - 1] == '_'))
    {
        unsigned char group = 0;
        status =
            litryn_source_copy(request->source, request->expected_revision, edit_end, 1, &group);
        ++measurement.source_bytes_copied;
        if (status == LITRYN_OK && group == '{')
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
        }
        if (status != LITRYN_OK || group == '{')
        {
            goto done;
        }
    }
    status = litryn_authored_plan_batch(
        allocator,
        (litryn_authored_plan_basis){request->source, request->source_id,
                                     request->expected_revision, request->expected_length},
        &edit, 1, edit_start, edit_end, post, 0, affinity, affinity, LITRYN_AUTHORED_SELECTION_TEXT,
        LITRYN_AUTHORED_SELECTION_TEXT, measurement, out_plan, out_disposition, out_capability,
        out_measurement);
done:
    if (candidate != NULL)
    {
        litryn_deallocate(allocator, candidate, candidate_capacity, 1);
    }
    litryn_edit_destroy_text_context(allocator, &context);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        return litryn_edit_unsupported(capability, measurement, out_plan, out_disposition,
                                       out_capability, out_measurement);
    }
    return LITRYN_OK;
}

void litryn_edit_single_line_ending_bytes(litryn_authored_edit_line_ending ending,
                                          const unsigned char **bytes, size_t *length)
{
    static const unsigned char lf[] = "\n";
    static const unsigned char crlf[] = "\r\n";
    static const unsigned char cr[] = "\r";
    if (ending == LITRYN_AUTHORED_EDIT_LINE_CRLF)
    {
        *bytes = crlf;
        *length = sizeof(crlf) - 1;
    }
    else if (ending == LITRYN_AUTHORED_EDIT_LINE_CR)
    {
        *bytes = cr;
        *length = sizeof(cr) - 1;
    }
    else
    {
        *bytes = lf;
        *length = sizeof(lf) - 1;
    }
}

litryn_result litryn_edit_validate_text_request(const litryn_authored_text_edit_request *request)
{
    litryn_result status;
    if (request->source == NULL || request->syntax == NULL || request->result == NULL ||
        !litryn_source_id_is_valid(request->source_id) ||
        (request->replacement == NULL && request->replacement_length != 0) ||
        request->line_ending < LITRYN_AUTHORED_EDIT_LINE_LF ||
        request->line_ending > LITRYN_AUTHORED_EDIT_LINE_CR ||
        request->target_kind < LITRYN_AUTHORED_EDIT_TEXT ||
        request->target_kind > LITRYN_AUTHORED_EDIT_PARAGRAPH_START ||
        request->selection.start_affinity < LITRYN_AUTHORED_EDIT_BEFORE_NEXT ||
        request->selection.start_affinity > LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS ||
        request->selection.end_affinity < LITRYN_AUTHORED_EDIT_BEFORE_NEXT ||
        request->selection.end_affinity > LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (litryn_source_revision(request->source) != request->expected_revision ||
        litryn_syntax_tree_source_revision(request->syntax) != request->expected_revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    if (litryn_source_length(request->source) != request->expected_length ||
        litryn_syntax_tree_source_length(request->syntax) != request->expected_length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    status = litryn_authored_result_validate_source(request->result, 0, request->source_id,
                                                    request->source);
    if (status != LITRYN_OK)
    {
        return status;
    }
    return LITRYN_OK;
}

litryn_result litryn_authored_content_text_query(litryn_allocator allocator,
                                                 const litryn_authored_text_edit_request *request,
                                                 litryn_authored_content_scope scope,
                                                 litryn_authored_edit_selection *out_selection,
                                                 litryn_authored_edit_capability *out_capability,
                                                 litryn_authored_edit_measurement *out_measurement)
{
    if (!litryn_allocator_is_valid(allocator) || request == NULL || out_selection == NULL ||
        out_capability == NULL || request->target_kind != LITRYN_AUTHORED_EDIT_TEXT ||
        !scope.records || !scope.bytes)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (request->expected_length > scope.bytes)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_result status = litryn_edit_validate_text_request(request);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_edit_text_context context = {0};
    litryn_authored_edit_measurement work = {0};
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    status = litryn_edit_find_scoped_text_context(request, allocator, &scope, &context, &work,
                                                  &capability);
    if (status == LITRYN_OK)
    {
        if (capability == LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            *out_selection = (litryn_authored_edit_selection){
                .start = context.start,
                .length = context.end - context.start,
                .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                .end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS};
        }
        *out_capability = capability;
        if (out_measurement != NULL)
        {
            *out_measurement = work;
        }
    }
    litryn_edit_destroy_text_context(allocator, &context);
    return status;
}

litryn_result litryn_authored_content_text_plan_create(
    litryn_allocator allocator, const litryn_authored_text_edit_request *request,
    litryn_authored_content_scope scope, litryn_authored_text_edit_plan **out_plan,
    litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement)
{
    if (!litryn_allocator_is_valid(allocator) || request == NULL || out_plan == NULL ||
        out_disposition == NULL || out_capability == NULL ||
        request->target_kind != LITRYN_AUTHORED_EDIT_TEXT || request->selection.length ||
        !request->replacement_length || !scope.records || !scope.bytes)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (request->expected_length > scope.bytes)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const litryn_result status = litryn_edit_validate_text_request(request);
    if (status != LITRYN_OK)
    {
        return status;
    }
    bool horizontal;
    if (request->replacement_length > scope.bytes ||
        !litryn_edit_replacement_valid(request->replacement, request->replacement_length,
                                       &horizontal))
    {
        return litryn_edit_unsupported(LITRYN_AUTHORED_EDIT_UNSUPPORTED_REPLACEMENT,
                                       (litryn_authored_edit_measurement){0}, out_plan,
                                       out_disposition, out_capability, out_measurement);
    }
    return plan_text(allocator, request, &scope, horizontal, (litryn_authored_edit_measurement){0},
                     out_plan, out_disposition, out_capability, out_measurement);
}

/* Whether `node` is an inline object (LANGUAGE §5): a complete anchored visual whose `anchor`
 * does not set it on lines of its own, as lowering and the windowed profile read it, a margin note
 * or a construct its publication realized as one (a note in its line, a figure's or a group's, an
 * artwork's use), or inline maths (§12). */
static litryn_result inline_object(const litryn_authored_text_edit_request *r,
                                   litryn_authored_handle node, bool *out,
                                   litryn_authored_edit_measurement *work)
{
    *out = false;
    litryn_authored_node_info info;
    litryn_authored_construct_info construct;
    litryn_result status = litryn_authored_result_node(r->result, node, &info);
    ++work->authored_records_inspected;
    if (status == LITRYN_OK && info.kind == LITRYN_AUTHORED_MATH && !info.flags &&
        !info.issue_count)
    {
        *out = true; /* Inline maths (LANGUAGE §12): one object of its line. */
        return LITRYN_OK;
    }
    if (status != LITRYN_OK || info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION || info.flags ||
        info.issue_count)
    {
        return status;
    }
    status = litryn_authored_result_construct(r->result, node, &construct);
    ++work->authored_records_inspected;
    if (status == LITRYN_OK && construct.complete &&
        (litryn_authored_core_note(construct.core_form) ||
         construct.core_form == LITRYN_AUTHORED_CORE_REF ||
         construct.core_form == LITRYN_AUTHORED_CORE_PAGE_NUMBER ||
         construct.core_form == LITRYN_AUTHORED_CORE_PAGE_COUNT ||
         construct.core_form == LITRYN_AUTHORED_CORE_TODAY))
    {
        /* A field in text (a note's mark, a \\ref, a page number or count, a date): its generated
         * label
         * is one object of its line. */
        *out = true;
        return LITRYN_OK;
    }
    if (status == LITRYN_OK && construct.complete &&
        construct.core_form == LITRYN_AUTHORED_CORE_FIGURE)
    {
        /* A captionless figure in a page margin written in its line, which the publication
         * realized as an object of that line; any other figure stands on lines of its own. */
        *out = litryn_authored_realized_object(r->realized, node);
        return LITRYN_OK;
    }
    if (status != LITRYN_OK || !construct.complete ||
        (construct.core_form != LITRYN_AUTHORED_CORE_ANCHORED &&
         (construct.core_form != LITRYN_AUTHORED_CORE_NONE ||
          !litryn_authored_realized_object(r->realized, node))))
    {
        return status;
    }
    litryn_edit_anchor place;
    status = litryn_edit_anchor_placement(r, node, info.entry_count, &place, work);
    /* A margin note or a free object written in its line (`outside`, `inside` or `free` after
     * text in its paragraph) is one the publication realized as an object of its line. */
    *out = status == LITRYN_OK && (place == LITRYN_EDIT_IN_LINE ||
                                   ((place == LITRYN_EDIT_MARGIN || place == LITRYN_EDIT_FREE) &&
                                    litryn_authored_realized_object(r->realized, node)));
    return status;
}

litryn_result litryn_authored_anchored_type_plan(litryn_allocator allocator,
                                                 const litryn_authored_text_edit_request *r,
                                                 litryn_authored_content_scope scope,
                                                 litryn_authored_text_edit_plan **out_plan,
                                                 litryn_authored_edit_disposition *out_disposition,
                                                 litryn_authored_edit_capability *out_capability,
                                                 litryn_authored_edit_measurement *out_measurement)
{
    if (!litryn_allocator_is_valid(allocator) || !r || !out_plan || !out_disposition ||
        !out_capability || r->selection.length || !r->replacement_length || !r->replacement)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result status = litryn_authored_edit_validate_state(
        r->source, r->syntax, r->result, r->source_id, r->expected_revision, r->expected_length);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (!scope.records || !scope.bytes || r->expected_length > scope.bytes ||
        r->selection.start > r->expected_length)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_authored_edit_measurement work = {0};
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    /* The object itself, whole in this Source, the caret at one of its ends. */
    bool object = false;
    litryn_authored_origin whole = {0};
    status = inline_object(r, r->target, &object, &work);
    if (status == LITRYN_OK && object)
    {
        status = litryn_edit_node_whole(r->result, r->target, &whole);
        ++work.authored_records_inspected;
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    const size_t at = r->selection.start;
    const bool after = at == whole.start + whole.length;
    bool horizontal = false;
    if (!object || whole.source_entry || (at != whole.start && !after))
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
    }
    else if (!litryn_edit_replacement_valid(r->replacement, r->replacement_length, &horizontal))
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
    }
    if (capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        return litryn_edit_unsupported(capability, work, out_plan, out_disposition, out_capability,
                                       out_measurement);
    }
    /* Encoded as typing writes it: a space beside the object is an ordinary one, a space on the
     * other side (perhaps the paragraph's edge, which layout suppresses) explicit; `\\|` in a
     * row's body. */
    const unsigned char *typed = r->replacement;
    unsigned char local[256];
    unsigned char *encoded = local;
    size_t capacity = 0;
    size_t used = 0;
    bool pipe = false;
    status = litryn_edit_pipe(r->syntax, at, typed, r->replacement_length, &pipe, &work);
    if (status == LITRYN_OK &&
        !litryn_edit_encode_literal(NULL, &capacity, typed, r->replacement_length, !after, after,
                                    pipe))
    {
        status = LITRYN_ERROR_OVERFLOW;
    }
    if (status == LITRYN_OK && capacity > sizeof(local))
    {
        status = litryn_edit_allocate_counted(allocator, capacity, 1, (void **)&encoded, &work);
        if (status != LITRYN_OK)
        {
            encoded = local;
        }
    }
    size_t start = at; /* One byte earlier where the edit takes in a dot after a name. */
    if (status == LITRYN_OK)
    {
        (void)litryn_edit_encode_literal(encoded, &used, typed, r->replacement_length, !after,
                                         after, pipe);
        work.replacement_bytes_inspected = r->replacement_length;
        /* Text that would continue the construct's name after it (`\\page-number` and `X`)
         * follows an empty option list, `()`, which ends the name (LANGUAGE §12 "Tokens"). */
        bool terminate = false;
        bool dot = false;
        litryn_authored_plan_edit edit = {
            .start = at, .delete_length = 0, .insert = encoded, .insert_length = used};
        size_t typed_end = used;
        status = end_planned_atoms(r->source, r->expected_revision, r->expected_length, &edit, 1, 0,
                                   encoded, 0, &typed_end, NULL, &work);
        used = edit.insert_length;
        status = status == LITRYN_OK
                     ? litryn_edit_command_join(r->source, r->syntax, &edit, 1, 0, &terminate, &dot,
                                                &work, &capability)
                     : status;
        if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE && terminate)
        {
            /* The name end, and the dot it goes before, which the edit then takes in. */
            unsigned char *grown = NULL;
            const size_t end = sizeof(LITRYN_EDIT_NAME_END) - 1 + dot;
            status = litryn_edit_allocate_counted(allocator, used + end, 1, (void **)&grown, &work);
            if (status == LITRYN_OK)
            {
                memcpy(grown, LITRYN_EDIT_NAME_END ".", end);
                memcpy(grown + end, encoded, used);
                if (encoded != local)
                {
                    litryn_deallocate(allocator, encoded, capacity, 1);
                }
                encoded = grown;
                capacity = used += end;
                edit.insert = encoded;
                edit.insert_length = used;
                edit.start -= dot;
                edit.delete_length = dot;
                start = edit.start;
            }
        }
        /* Nothing the typed text spells may join the source beside it: a body or literal
         * opener after the construct, or a comment opened at a line's start. The name's end was
         * checked above. */
        if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE && !terminate)
        {
            status = join_inline_check(r->source, r->syntax, &edit, 1, &work, &capability);
        }
        else if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            bool shield = false;
            status = litryn_edit_comment_join(r->source, r->syntax, &edit, 1, 0, &shield, NULL,
                                              &work, &capability);
            if (status == LITRYN_OK && shield)
            {
                capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
            }
        }
    }
    if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE &&
        (work.authored_records_inspected > scope.records ||
         work.context_bytes_inspected > scope.bytes))
    {
        status = LITRYN_ERROR_LIMIT;
    }
    if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        /* The caret after the typed text, in the Text it now is. */
        status = litryn_authored_plan_single(
            allocator,
            (litryn_authored_plan_basis){r->source, r->source_id, r->expected_revision,
                                         r->expected_length},
            start, at, encoded, used, used, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, work, out_plan,
            out_disposition, out_capability, out_measurement);
    }
    else if (status == LITRYN_OK)
    {
        status = litryn_edit_unsupported(capability, work, out_plan, out_disposition,
                                         out_capability, out_measurement);
    }
    if (encoded != local)
    {
        litryn_deallocate(allocator, encoded, capacity, 1);
    }
    return status;
}
