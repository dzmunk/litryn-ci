#include "edit_general_internal.h"

/* Where a command written round a paragraph of the source opens and closes, and what stands beside
 * it. */

/* What stands nearest a place in a body on one side of it: the first part there that shows
 * anything, none of spacing, comments and what takes no room. */
typedef struct shown_part
{
    part_walk part;
    bool edge;      /* Nothing there does: `part` is the body's own brace, or none. */
    bool parted;    /* A blank line stands between. */
    bool commented; /* A comment does. */
} shown_part;

/* That of the body `body` after the place `at`, or before it. */
static shown_part shown_beside(const general_context *c, size_t body, size_t at, bool after)
{
    shown_part s = {.part = litryn_general_part_beside(c, body, at, after)};
    for (;; litryn_general_part_next(c, &s.part))
    {
        const litryn_syntax_node_info *const info = &s.part.info;
        s.edge = s.part.id == LITRYN_SYNTAX_NONE || info->kind == LITRYN_SYNTAX_TOKEN;
        if (s.edge)
        {
            return s;
        }
        const size_t first = info->start;
        const size_t last = first + info->length;
        if (!blank_between(c, after && first < at ? at : first, !after && last > at ? at : last))
        {
            const bool comment =
                info->kind == LITRYN_SYNTAX_COMMENT || info->kind == LITRYN_SYNTAX_TRIVIA;
            if (!comment && litryn_general_call_stand(c, s.part.id, info) != CALL_BESIDE)
            {
                return s;
            }
            s.commented = s.commented || comment;
        }
        s.parted = s.parted || info->kind == LITRYN_SYNTAX_BLANK_LINE;
    }
}

bool litryn_general_shown_text(const general_context *c, size_t body, size_t at, bool after,
                               size_t *out)
{
    shown_part s = shown_beside(c, body, at, after);
    const bool found = !s.edge;
    scope in;
    while (!s.edge && litryn_general_scope_of(c, s.part.id, &s.part.info, &in) && !in.note &&
           !in.maths)
    {
        if (in.literal)
        {
            size_t text[2];
            litryn_general_payload(c, &in, &text[0], &text[1]);
            *out = text[!after];
            return true;
        }
        body = in.body;
        at = after ? in.open_end : in.close_start;
        s = shown_beside(c, body, at, after);
    }
    if (s.edge)
    {
        *out = at;
        return found;
    }
    size_t from = s.part.info.start;
    size_t to = from + s.part.info.length;
    unsigned char b;
    while (from < to && byte_at(c, after ? from : to - 1, &b) && blank(b))
    {
        from += after;
        to -= !after;
    }
    *out = after ? from : to;
    return true;
}

bool litryn_general_scope_edge(const general_context *c, const scope *s, size_t at, bool after)
{
    if (s->literal)
    {
        return after ? blank_between(c, at, s->close_start) : blank_between(c, s->open_end, at);
    }
    return shown_beside(c, s->body, at, after).edge;
}

bool litryn_general_among_lines(const general_context *c, size_t call)
{
    static const char *const ending[] = {"heading",  "block",    "title", "author",
                                         "contents", "endnotes", "break", "blankline"};
    char name[GENERAL_NAME];
    return !name_is(name, litryn_general_command_name(c, call, name), ending,
                    sizeof(ending) / sizeof(*ending));
}

/* What stands right beside the place `at` of `body`, on the side `after` it or before: past the
 * blocks that may stand among a paragraph's lines, to the text such a paragraph goes on with. */
static litryn_general_beside text_beside(const general_context *c, size_t body, size_t at,
                                         bool after)
{
    litryn_general_beside out = LITRYN_GENERAL_BESIDE_NONE;
    for (;;)
    {
        const shown_part s = shown_beside(c, body, at, after);
        if (s.edge || s.parted)
        {
            return out;
        }
        if (!litryn_general_paragraph_stop(c, s.part.id, &s.part.info))
        {
            return out ? LITRYN_GENERAL_BESIDE_WITHIN : LITRYN_GENERAL_BESIDE_TEXT;
        }
        if (litryn_general_call_stand(c, s.part.id, &s.part.info) != CALL_APART ||
            !litryn_general_among_lines(c, s.part.id))
        {
            return out;
        }
        out = LITRYN_GENERAL_BESIDE_BLOCK;
        at = after ? s.part.info.start + s.part.info.length : s.part.info.start;
    }
}

/* Whether the part of a body the walk stands at is a call named `name`. */
static bool part_named(const general_context *c, const part_walk *w, const char *name)
{
    char own[GENERAL_NAME];
    return w->id != LITRYN_SYNTAX_NONE && w->info.kind == LITRYN_SYNTAX_CONSTRUCT &&
           name_is(own, litryn_general_command_name(c, w->id, own), &name, 1);
}

/* Above the comments on the lines right before the place `at` of `body`, and above what takes no
 * room there; or, `after`, below those that no text or block stands right below. */
static size_t past_comments(const general_context *c, size_t body, size_t at, bool after)
{
    size_t past = at;
    for (part_walk w = litryn_general_part_beside(c, body, at, after); w.id != LITRYN_SYNTAX_NONE;
         litryn_general_part_next(c, &w))
    {
        size_t end = w.info.start + w.info.length;
        const bool comment =
            (w.info.kind == LITRYN_SYNTAX_COMMENT || w.info.kind == LITRYN_SYNTAX_TRIVIA) &&
            !blank_between(c, w.info.start, end);
        if (comment || (!after && litryn_general_call_stand(c, w.id, &w.info) == CALL_BESIDE))
        {
            unsigned char b = 0;
            while (after && byte_at(c, end - 1, &b) && blank(b))
            {
                --end; /* Its line's ending. */
            }
            past = after ? end : w.info.start;
        }
        else if (w.info.kind != LITRYN_SYNTAX_SOFT_NEWLINE && w.info.kind != LITRYN_SYNTAX_TRIVIA)
        {
            return !after || w.info.kind == LITRYN_SYNTAX_BLANK_LINE ||
                           w.info.kind == LITRYN_SYNTAX_TOKEN
                       ? past
                       : at;
        }
    }
    return past;
}

general_round litryn_general_round(const general_context *c, size_t body, size_t from, size_t to)
{
    for (unsigned side = 0; side < 2; ++side)
    {
        const part_walk own = litryn_general_part_beside(c, body, from, !side);
        const size_t start = own.info.start;
        const size_t end = start + own.info.length;
        if (own.id == LITRYN_SYNTAX_NONE ||
            litryn_general_call_stand(c, own.id, &own.info) != CALL_APART || start > from ||
            to > end)
        {
            continue;
        }
        const bool marker = part_named(c, &own, "blankline");
        if (marker || start < from || start < to)
        {
            return (general_round){.held = marker ? GENERAL_ROUND_MARKER : GENERAL_ROUND_BLOCK,
                                   .start = marker ? start : past_comments(c, body, start, false),
                                   .end = marker ? end : past_comments(c, body, end, true),
                                   .first = marker || start == from,
                                   .last = marker || end == to};
        }
    }
    general_round out = {.held = GENERAL_ROUND_NOTHING,
                         .start = litryn_general_paragraph_edge(c, body, from, false),
                         .end = litryn_general_paragraph_edge(c, body, to, true)};
    out.first = out.start >= from;
    out.last = out.end <= to;
    if (out.start == out.end)
    {
        return out;
    }
    out.held = GENERAL_ROUND_TEXT;
    while (text_beside(c, body, out.end, true) == LITRYN_GENERAL_BESIDE_WITHIN)
    {
        /* Past the blocks among its lines, to the text it goes on with. */
        shown_part s = shown_beside(c, body, out.end, true);
        while (litryn_general_paragraph_stop(c, s.part.id, &s.part.info))
        {
            s = shown_beside(c, body, s.part.info.start + s.part.info.length, true);
        }
        out.end = litryn_general_paragraph_edge(c, body, s.part.info.start, true);
    }
    out.start = past_comments(c, body, out.start, false);
    out.end = past_comments(c, body, out.end, true);
    return out;
}

bool litryn_general_break_beside(const general_context *c, size_t body, size_t at)
{
    const shown_part s = shown_beside(c, body, at, false);
    return s.edge || part_named(c, &s.part, "break");
}

/* The line endings a paragraph written at `at` of `in` has at least on its side `after` it or
 * before: a blank line's beside text, and beside an object after it that takes no room, which would
 * come to stand on its line; one beside any other call and a comment. None in a bare cell, which
 * holds one paragraph, nor behind an object that takes no room. */
static unsigned endings_beside(const general_context *c, const scope *in, size_t at, bool after)
{
    if (in->kind == SCOPE_ROW)
    {
        return 0;
    }
    if (text_beside(c, in->body, at, after) != LITRYN_GENERAL_BESIDE_NONE)
    {
        return 2;
    }
    for (part_walk w = litryn_general_part_beside(c, in->body, at, after);
         w.id != LITRYN_SYNTAX_NONE && w.info.kind != LITRYN_SYNTAX_BLANK_LINE;
         litryn_general_part_next(c, &w))
    {
        const size_t first = w.info.start;
        const size_t last = first + w.info.length;
        if (w.info.kind != LITRYN_SYNTAX_COMMENT && w.info.kind != LITRYN_SYNTAX_TRIVIA &&
            !blank_between(c, after && first < at ? at : first, !after && last > at ? at : last))
        {
            return litryn_general_call_stand(c, w.id, &w.info) != CALL_BESIDE ? 1 : after ? 2 : 0;
        }
    }
    return 1;
}

/* Those written: appended to `out` with the source between them and `at`, in place of what stands
 * between *edge and `at`. */
static litryn_result endings_written(const general_context *c, const scope *in, size_t at,
                                     bool after, litryn_vector *out, size_t *edge)
{
    const unsigned endings = endings_beside(c, in, at, after);
    size_t from = at;
    size_t until = at;
    litryn_vector lines = {0};
    litryn_result r = litryn_vector_init(&lines, c->allocator, 1, 1);
    r = r == LITRYN_OK && endings
            ? litryn_form_parting(c->source, c->revision, c->allocator, at, after ? 1 : -1, endings,
                                  &lines, &from, &until)
            : r;
    if (r == LITRYN_OK && lines.length)
    {
        r = after ? append_source(c, out, at, from) : LITRYN_OK;
        r = r == LITRYN_OK ? append(out, lines.data, lines.length) : r;
        r = r == LITRYN_OK && !after ? append_source(c, out, until, at) : r;
        *edge = after ? until : from;
    }
    litryn_vector_destroy(&lines);
    return r;
}

litryn_result litryn_general_stand_alone(const general_context *c, litryn_general_edit *g,
                                         const scope *in, litryn_form_spot spot, size_t past,
                                         planned_edit *e, size_t *caret)
{
    litryn_vector beside[2] = {{0}, {0}};
    litryn_result r = LITRYN_OK;
    for (size_t side = 0; r == LITRYN_OK && side < 2; ++side)
    {
        r = litryn_vector_init(&beside[side], c->allocator, 1, 1);
    }
    if (r == LITRYN_OK && e->start == e->end)
    {
        size_t lead = 0;
        e->start = e->end = spot.at;
        g->empty_body =
            in->open_end == in->close_start && !in->literal && !litryn_general_holds_parts(c, in);
        r = spot.own ? litryn_form_line(c->source, c->revision, c->allocator, e->start, e->start,
                                        false, "", 0, &beside[0], &lead)
                     : r;
        r = r == LITRYN_OK && beside[0].length > lead
                ? append(&beside[1], (const unsigned char *)beside[0].data + lead,
                         beside[0].length - lead)
                : r;
        beside[0].length = lead;
    }
    else if (r == LITRYN_OK)
    {
        /* Joining a list beside the marker has already written that side. */
        r = e->start == spot.at ? endings_written(c, in, e->start, false, &beside[0], &e->start)
                                : r;
        r = r == LITRYN_OK && e->end == past
                ? endings_written(c, in, e->end, true, &beside[1], &e->end)
                : r;
    }
    const size_t lead = beside[0].length;
    r = r == LITRYN_OK && lead ? append(&g->bytes, beside[0].data, lead) : r;
    if (r == LITRYN_OK && lead)
    {
        unsigned char *const written = (unsigned char *)g->bytes.data + e->offset;
        memmove(written + lead, written, e->length);
        memcpy(written, beside[0].data, lead);
        litryn_general_move_atoms(g, e->offset, SIZE_MAX, lead);
    }
    r = r == LITRYN_OK ? append(&g->bytes, beside[1].data, beside[1].length) : r;
    e->length += lead + beside[1].length;
    *caret += e->start + lead;
    litryn_vector_destroy(&beside[0]);
    litryn_vector_destroy(&beside[1]);
    return r;
}

litryn_result litryn_general_edit_paragraph(const litryn_source *source, litryn_u64 revision,
                                            const litryn_syntax_tree *syntax, size_t from,
                                            size_t to, litryn_general_paragraph *out)
{
    if (!source || !syntax || !out || from > to || to > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_general_paragraph){.start = SIZE_MAX, .end = SIZE_MAX};
    general_context c;
    scope_path at[2];
    litryn_result r = litryn_general_context_of(source, revision, syntax, &c);
    r = r == LITRYN_OK ? litryn_general_path_of(&c, from, &at[0]) : r;
    r = r == LITRYN_OK ? litryn_general_path_of(&c, to, &at[1]) : r;
    if (r != LITRYN_OK || at[0].overflow || at[1].overflow)
    {
        return r;
    }
    /* Each header or footer value starts a fresh path at its own braces. Two
     * different values, or a value and the page's text, share no enclosing scope. */
    size_t common = 0;
    while (common < at[0].depth && common < at[1].depth &&
           at[0].at[common].node == at[1].at[common].node)
    {
        ++common;
    }
    /* Out of what opens or closes within the paragraph, then of what holds nothing but it. */
    size_t edge[2] = {from, to};
    for (unsigned side = 0; side < 2; ++side)
    {
        for (size_t i = at[side].depth; i > common; --i)
        {
            const scope *const s = &at[side].at[i - 1];
            if (!litryn_general_scope_edge(&c, s, edge[side], side))
            {
                return LITRYN_OK;
            }
            edge[side] = side ? s->end : s->start;
        }
    }
    for (const scope *s; common; --common)
    {
        s = &at[0].at[common - 1];
        if ((s->kind != SCOPE_INLINE && s->kind != SCOPE_LITERAL) ||
            !litryn_general_scope_edge(&c, s, edge[0], false) ||
            !litryn_general_scope_edge(&c, s, edge[1], true))
        {
            break;
        }
        edge[0] = s->start;
        edge[1] = s->end;
    }
    const scope *const in = common ? &at[0].at[common - 1] : NULL;
    if (!in || in->kind == SCOPE_INLINE || in->kind == SCOPE_LITERAL || in->kind == SCOPE_VERBATIM)
    {
        return LITRYN_OK;
    }
    if (in->literal)
    {
        out->start = edge[0]; /* All the text of a literal group is one paragraph. */
        out->end = edge[1];
        return LITRYN_OK;
    }
    if (from == to)
    {
        /* What opens round the first words takes its indentation from their line. */
        litryn_form_spot spot;
        bool empty = false;
        r = litryn_general_empty_paragraph(&c, in, from, to, &spot, &empty);
        if (r != LITRYN_OK || empty)
        {
            out->start = spot.at;
            out->end = spot.at;
            return r;
        }
    }
    const part_walk own = litryn_general_part_beside(&c, in->body, edge[0], true);
    const bool block = own.id != LITRYN_SYNTAX_NONE && own.info.start == edge[0] &&
                       litryn_general_call_stand(&c, own.id, &own.info) == CALL_APART;
    if (!block)
    {
        out->start = litryn_general_paragraph_edge(&c, in->body, edge[0], false);
        out->end = litryn_general_paragraph_edge(&c, in->body, edge[1], true);
        return LITRYN_OK;
    }
    const shown_part before = shown_beside(&c, in->body, edge[0], false);
    const shown_part after = shown_beside(&c, in->body, edge[1], true);
    *out = (litryn_general_paragraph){.start = edge[0],
                                      .end = edge[1],
                                      .beside = {text_beside(&c, in->body, edge[0], false),
                                                 text_beside(&c, in->body, edge[1], true)},
                                      .alone = before.edge && after.edge && !before.commented &&
                                               !after.commented};
    return LITRYN_OK;
}

litryn_result litryn_general_edit_beside(const litryn_source *source, litryn_u64 revision,
                                         const litryn_syntax_tree *syntax, size_t at, bool after,
                                         litryn_general_beside *out)
{
    if (!source || !syntax || !out || at > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = LITRYN_GENERAL_BESIDE_NONE;
    general_context c;
    scope_path path;
    litryn_result r = litryn_general_context_of(source, revision, syntax, &c);
    r = r == LITRYN_OK ? litryn_general_path_of(&c, at, &path) : r;
    if (r == LITRYN_OK && path.depth && !path.overflow)
    {
        const scope *const in = &path.at[path.depth - 1];
        *out = !in->literal                                   ? text_beside(&c, in->body, at, after)
               : litryn_general_scope_edge(&c, in, at, after) ? LITRYN_GENERAL_BESIDE_NONE
                                                              : LITRYN_GENERAL_BESIDE_TEXT;
    }
    return r;
}

litryn_result litryn_general_edit_comments_only(const litryn_source *source, litryn_u64 revision,
                                                const litryn_syntax_tree *syntax, size_t from,
                                                size_t to, bool *out)
{
    if (!source || !syntax || !out || from > to || to > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    general_context c;
    span notes;
    const litryn_result r = litryn_general_context_of(source, revision, syntax, &c);
    *out = r == LITRYN_OK && litryn_general_notes_alone(&c, from, to, &notes);
    return r;
}

litryn_result litryn_general_edit_single(const litryn_source *source, litryn_u64 revision,
                                         const litryn_syntax_tree *syntax, size_t at, bool *out)
{
    if (!source || !syntax || !out || at > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = true;
    general_context c;
    scope_path path;
    litryn_result r = litryn_general_context_of(source, revision, syntax, &c);
    r = r == LITRYN_OK ? litryn_general_path_of(&c, at, &path) : r;
    if (r != LITRYN_OK || path.overflow || !path.depth || path.at[path.depth - 1].literal)
    {
        return r;
    }
    const scope *const in = &path.at[path.depth - 1];
    const shown_part first = shown_beside(&c, in->body, in->open_end, true);
    if (!first.edge)
    {
        const litryn_syntax_node_info *const info = &first.part.info;
        const size_t end = litryn_general_paragraph_stop(&c, first.part.id, info)
                               ? info->start + info->length
                               : litryn_general_paragraph_edge(&c, in->body, info->start, true);
        *out = shown_beside(&c, in->body, end, true).edge;
    }
    return LITRYN_OK;
}
