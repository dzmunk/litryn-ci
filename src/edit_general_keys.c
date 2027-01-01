#include "edit_general_internal.h"

#include "litryn/source.h"
#include "litryn/vector.h"

/* Backspace and Delete at the edge of a text: what the key reaches there (EDITING "Joins"), and an
 * empty paragraph going alone, the texts round it staying apart (EDITING "Empty paragraphs and
 * blocks"). */

/* What the body of a scope holds besides what goes. */
typedef struct body_rest
{
    bool shows; /* Text, an empty paragraph, an object: whatever has a place in its lines. */
    bool notes; /* A margin note, which stands beside a line. */
    bool free;  /* Anything that takes no room, a margin note too. */
} body_rest;

/* What stands on one side of what goes. */
typedef struct beside
{
    size_t edge;   /* Where the blanks right there end. */
    size_t lines;  /* The line endings among them. */
    size_t beyond; /* The most that stand together past a comment or what takes no room there. */
    bool brace;    /* The body ends at the edge. */
    bool noted;    /* A comment stands right past the blanks. */
    bool held;     /* More of the text does, past all these. */
    bool apart;    /* What one line ending parts from text, as a heading, a list or an object. */
} beside;

/* Past the empty paragraph's marker or the `\\break`, *breaks, that starts at `at`; `at` itself
 * where neither does. */
static size_t marker_past(const general_context *c, size_t at, bool *breaks)
{
    static const char *const names[] = {"break"};
    char name[GENERAL_NAME];
    litryn_syntax_node_info info;
    *breaks = false;
    for (size_t id = child_reaching(c, 0, at + 1);
         id != LITRYN_SYNTAX_NONE && node(c, id, &info) == LITRYN_OK && info.start <= at;
         id = child_reaching(c, id, at + 1))
    {
        if (info.start == at && info.kind == LITRYN_SYNTAX_CONSTRUCT)
        {
            *breaks = name_is(name, litryn_general_command_name(c, id, name), names, 1);
            return *breaks || litryn_general_is_marker(c, id, &info) ? at + info.length : at;
        }
    }
    return at;
}

/* What the body of `s` holds besides `t`, the nearest first and no further than what shows. */
static body_rest rest_of(const general_context *c, const scope *s, span t)
{
    body_rest out = {0};
    const bool unit = s->single || s->caption || s->item;
    for (int after = 1; after >= 0 && !out.shows; --after)
    {
        for (part_walk w = litryn_general_part_beside(c, s->body, after ? t.end : t.start, after);
             w.id != LITRYN_SYNTAX_NONE && !out.shows; litryn_general_part_next(c, &w))
        {
            const size_t end = w.info.start + w.info.length;
            const size_t from = after && w.info.start < t.end ? t.end : w.info.start;
            const size_t to = !after && end > t.start ? t.start : end;
            if (from >= to || w.info.kind == LITRYN_SYNTAX_TOKEN ||
                w.info.kind == LITRYN_SYNTAX_MISSING || w.info.kind == LITRYN_SYNTAX_BLANK_LINE)
            {
                continue;
            }
            if (litryn_general_call_stand(c, w.id, &w.info) == CALL_BESIDE)
            {
                out.notes = out.notes || !litryn_general_stands_free(c, w.id, &w.info);
                out.free = true;
            }
            else
            {
                out.shows = !litryn_general_part_bare(c, w.id, &w.info, from, to, unit);
            }
        }
    }
    return out;
}

/* What the text of the body `level` scopes of `path` deep holds besides `t`, that round the formats
 * `t` stands in too. */
static body_rest rest_round(const general_context *c, const scope_path *path, size_t level, span t)
{
    body_rest out = rest_of(c, &path->at[level - 1], t);
    for (; !out.shows && level > 1 && path->at[level - 1].kind == SCOPE_INLINE; --level)
    {
        const scope *const format = &path->at[level - 1];
        const body_rest more = rest_of(c, format - 1, (span){format->start, format->end});
        out = (body_rest){.shows = more.shows, .notes = out.notes || more.notes};
    }
    return out;
}

/* What goes for the empty paragraph at `at`, *t: its marker, or the `\\break` there, with the
 * formats that hold it alone; the heading, `\\block`, quote or item that shows no more, or the call
 * of a command that does not, with the blocks round it that do not either, and an item's list.
 * *level is how many scopes stay round it, *free whether anything that takes no room stands in it.
 * false where none stands there. */
static bool empty_at(const general_context *c, const scope_path *path,
                     const litryn_general_empty *e, span *t, size_t *level, bool *free)
{
    bool breaks = false;
    *free = false;
    *t = (span){e->at, e->end > e->at ? e->end : marker_past(c, e->at, &breaks)};
    size_t k = path->depth;
    for (bool item = false; !breaks && k; --k)
    {
        const scope *const s = &path->at[k - 1];
        const bool format = s->kind == SCOPE_INLINE && !s->literal;
        if (!(format ? t->start < t->end : s->flow || s->item || item || s->start >= e->call))
        {
            break;
        }
        const body_rest rest =
            rest_of(c, s, t->start < t->end ? *t : (span){s->open_end, s->open_end});
        if (rest.shows)
        {
            break;
        }
        item = s->item;
        *free = *free || rest.free;
        *t = (span){s->start, s->end};
    }
    *level = k;
    return k && t->start < t->end;
}

/* Whether the call [start, end) is all of the paragraph it stands in, with the formats round it. */
static bool paragraph_alone(const general_context *c, size_t start, size_t end)
{
    scope_path path;
    bool alone = litryn_general_path_of(c, start, &path) == LITRYN_OK && !path.overflow;
    for (size_t k = path.depth; alone && k; --k)
    {
        const scope *const in = &path.at[k - 1];
        alone = litryn_general_paragraph_edge(c, in->body, start, false) == start &&
                litryn_general_paragraph_edge(c, in->body, end, true) == end;
        if (in->kind != SCOPE_INLINE)
        {
            break;
        }
        start = in->start;
        end = in->end;
    }
    return alone;
}

/* What a key reaches at the part `w` of a body, which shows something and is no empty paragraph,
 * its side at the key at `place`; `parted`, in another paragraph than the key's. */
static litryn_result part_reached(const general_context *c, const part_walk *w, size_t place,
                                  bool parted, litryn_general_reach *out)
{
    const size_t start = w->info.start;
    const size_t end = start + w->info.length;
    scope s;
    if (litryn_general_scope_of(c, w->id, &w->info, &s) && s.kind != SCOPE_LITERAL && s.literal &&
        !s.maths && !blank_between(c, s.open_end, s.close_start))
    {
        size_t text[2]; /* All of its literal text is one paragraph. */
        litryn_general_payload(c, &s, &text[0], &text[1]);
        place = w->after ? text[0] : text[1];
        parted = true;
    }
    else if ((w->info.kind == LITRYN_SYNTAX_RAW_CONTENT ||
              w->info.kind == LITRYN_SYNTAX_LITERAL_PAYLOAD) &&
             !parted)
    {
        return LITRYN_OK; /* The page has a place between its letters. */
    }
    else if (w->info.kind == LITRYN_SYNTAX_CONSTRUCT && !litryn_general_inline_call(c, w->id))
    {
        const bool alone = litryn_general_call_stand(c, w->id, &w->info) == CALL_APART ||
                           paragraph_alone(c, start, end);
        bool prose = false;
        const litryn_result r =
            alone || !parted ? litryn_general_holds_prose(c, w->id, &prose) : LITRYN_OK;
        if (r != LITRYN_OK || prose)
        {
            return r;
        }
        if (alone)
        {
            *out = (litryn_general_reach){LITRYN_GENERAL_REACH_APART, start, end};
            return LITRYN_OK;
        }
    }
    *out = parted ? (litryn_general_reach){LITRYN_GENERAL_REACH_PARAGRAPH, place, place}
                  : (litryn_general_reach){LITRYN_GENERAL_REACH_CALL, start, end};
    return LITRYN_OK;
}

/* litryn_general_edit_reach's answer for the place `at`, `depth` scopes of `path` deep. */
static litryn_result reach_of(const general_context *c, const scope_path *path, size_t depth,
                              size_t at, bool after, litryn_general_reach *out)
{
    static const char *const figures[] = {"figure"};
    *out = (litryn_general_reach){LITRYN_GENERAL_REACH_NONE, at, at};
    size_t text = depth;
    while (text && path->at[text - 1].kind == SCOPE_INLINE)
    {
        --text;
    }
    /* A heading holds words and the objects among them, but no figure. */
    bool words = after && text && path->at[text - 1].single;
    bool figure = false;
    bool parted = false;      /* A paragraph ends between. */
    bool within = false;      /* In a scope beside those round the text. */
    size_t trails = SIZE_MAX; /* The end of what takes no room behind the text before. */
    scope in = depth ? path->at[depth - 1] : (scope){0};
    if (depth && in.kind == SCOPE_VERBATIM && !in.maths)
    {
        /* The page has a place at every other of its letters. */
        at = after ? in.close_start : in.open_end;
    }
    for (bool item = false; depth;)
    {
        bool enters = false;
        for (part_walk w = litryn_general_part_beside(c, in.body, at, after);
             w.id != LITRYN_SYNTAX_NONE && !enters; litryn_general_part_next(c, &w))
        {
            const size_t end = w.info.start + w.info.length;
            const size_t from = after && w.info.start < at ? at : w.info.start;
            const size_t to = !after && end > at ? at : end;
            if (w.info.kind == LITRYN_SYNTAX_BLANK_LINE)
            {
                parted = true;
                trails = SIZE_MAX;
                continue;
            }
            if (w.info.kind == LITRYN_SYNTAX_TOKEN || w.info.kind == LITRYN_SYNTAX_MISSING)
            {
                continue;
            }
            if (w.info.kind == LITRYN_SYNTAX_CELL_SEPARATOR)
            {
                return LITRYN_OK;
            }
            char name[GENERAL_NAME];
            const bool prose = w.info.kind == LITRYN_SYNTAX_LITERAL_PAYLOAD &&
                               in.kind != SCOPE_LITERAL && in.kind != SCOPE_VERBATIM;
            if (prose ? blank_between(c, from, to)
                      : litryn_general_part_bare(c, w.id, &w.info, from, to, false))
            {
                if (litryn_general_call_stand(c, w.id, &w.info) == CALL_BESIDE)
                {
                    figure = figure ||
                             name_is(name, litryn_general_command_name(c, w.id, name), figures, 1);
                    trails = after || trails != SIZE_MAX ? trails : to;
                }
                continue;
            }
            scope s = {0};
            bool breaks;
            const bool scoped = litryn_general_scope_of(c, w.id, &w.info, &s);
            const bool block = scoped && (s.flow || s.item);
            const span none = {s.open_end, s.open_end};
            const body_rest rest =
                block && !s.literal ? rest_of(c, &s, none) : (body_rest){.shows = true};
            const bool empty =
                block && (s.literal ? blank_between(c, s.open_end, s.close_start) : !rest.shows);
            if (empty || marker_past(c, w.info.start, &breaks) != w.info.start)
            {
                const size_t place = empty ? s.open_end : w.info.start;
                *out = (litryn_general_reach){LITRYN_GENERAL_REACH_EMPTY, place, place};
                return LITRYN_OK;
            }
            const bool list = scoped && litryn_general_is_list(c, &s);
            enters = scoped && !s.literal && (block || list || s.kind == SCOPE_INLINE);
            if (!enters)
            {
                const size_t place = after ? from : trails != SIZE_MAX ? trails : to;
                return figure && words ? LITRYN_OK : part_reached(c, &w, place, parted, out);
            }
            in = s;
            within = true;
            parted = parted || block || list;
            trails = block || list ? SIZE_MAX : trails;
            words = words || (!after && s.single);
        }
        if (enters)
        {
            at = after ? in.open_end : in.close_start;
            continue;
        }
        const bool inside = in.kind == SCOPE_INLINE || in.kind == SCOPE_LITERAL;
        const bool listing = in.kind == SCOPE_VERBATIM && !in.maths;
        if (within || !(inside || listing || in.flow || in.item || item))
        {
            break;
        }
        parted = parted || !inside;
        trails = inside ? trails : SIZE_MAX;
        item = in.item;
        at = after ? in.end : in.start;
        --depth;
        in = depth ? path->at[depth - 1] : in;
    }
    return LITRYN_OK;
}

litryn_result litryn_general_edit_reach(const litryn_source *source, litryn_u64 revision,
                                        const litryn_syntax_tree *syntax, size_t at, bool after,
                                        litryn_general_reach *out)
{
    if (!source || !syntax || !out || at > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_general_reach){LITRYN_GENERAL_REACH_NONE, at, at};
    general_context c;
    scope_path path;
    litryn_result r = litryn_general_context_of(source, revision, syntax, &c);
    r = r == LITRYN_OK ? litryn_general_path_of(&c, at, &path) : r;
    return r == LITRYN_OK && !path.overflow ? reach_of(&c, &path, path.depth, at, after, out) : r;
}

litryn_result litryn_general_edit_one_call(const litryn_source *source, litryn_u64 revision,
                                           const litryn_syntax_tree *syntax, size_t from, size_t to,
                                           bool *out)
{
    if (!source || !syntax || !out || from >= to || to > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = false;
    general_context c;
    litryn_syntax_node_info info;
    litryn_result r = litryn_general_context_of(source, revision, syntax, &c);
    for (size_t id = r == LITRYN_OK ? child_reaching(&c, 0, from + 1) : LITRYN_SYNTAX_NONE;
         id != LITRYN_SYNTAX_NONE && node(&c, id, &info) == LITRYN_OK && info.start <= from;
         id = child_reaching(&c, id, from + 1))
    {
        if (info.kind == LITRYN_SYNTAX_CONSTRUCT && info.start == from)
        {
            bool prose = false;
            r = info.length == to - from ? litryn_general_holds_prose(&c, id, &prose) : r;
            *out = r == LITRYN_OK && info.length == to - from && !prose;
            break;
        }
    }
    return r;
}

/* What stands beside the place `at`, after it or before it, in the body `level` scopes of `path`
 * deep and, past the formats that end there, round it. What takes no room is of the text after it,
 * whose place on the page is that of what goes. */
static beside beside_of(const general_context *c, const scope_path *path, size_t level, size_t at,
                        bool after)
{
    beside out = {.edge = at};
    for (bool first = true; level; first = false)
    {
        const scope *const in = &path->at[level - 1];
        const size_t edge = after ? in->close_start : in->open_end;
        const size_t lines = litryn_general_lines_past(c, edge, after, &at);
        out.edge = first ? at : out.edge;
        out.lines = first ? lines : out.lines;
        out.beyond = !first && lines > out.beyond ? lines : out.beyond;
        size_t comment[2];
        out.brace = first ? at == edge : out.brace;
        if (at == edge)
        {
            if (in->kind != SCOPE_INLINE)
            {
                break;
            }
            at = after ? in->end : in->start;
            --level;
            continue;
        }
        if (litryn_general_comment_at(c, after ? at : at - 1, comment))
        {
            out.noted = out.noted || first;
            at = after ? comment[1] : comment[0];
            continue;
        }
        const part_walk w = litryn_general_part_beside(c, in->body, at, after);
        const call_stand stand =
            w.id != LITRYN_SYNTAX_NONE ? litryn_general_call_stand(c, w.id, &w.info) : CALL_IN_LINE;
        if (after || stand != CALL_BESIDE)
        {
            out.held = true;
            out.apart = stand == CALL_APART && !litryn_general_is_marker(c, w.id, &w.info);
            break;
        }
        at = after ? w.info.start + w.info.length : w.info.start;
    }
    return out;
}

/* Whether the line of `at` starts with the spaces before it, in the body opening at `open`. */
static bool begins_line(const general_context *c, size_t open, size_t at)
{
    unsigned char x = 0;
    at = line_start(c, at);
    return at > open && byte_at(c, at - 1, &x) && (x == '\n' || x == '\r');
}

/* The cut that takes `t`, which leaves nothing in its place, with the line endings on one side of
 * it, the other side's staying as they are written where they set what stands there apart, `need`
 * of them: those beside the body's brace, else of the side with fewer, else of the shorter; where a
 * blank line is needed those of the side with more, a line ending past it being a space written as
 * one. Its line goes whole. With too few on either side all go, and *missing are written. */
static span cut_alone(const general_context *c, const scope *in, span t, const beside side[2],
                      size_t need, size_t *missing)
{
    const beside *const before = &side[0];
    const beside *const after = &side[1];
    *missing = 0;
    if (before->brace && after->brace)
    {
        return (span){before->edge, after->edge}; /* The braces stand together. */
    }
    /* The spaces that end the line of the text before it are that text's. */
    const size_t start = before->lines ? spaces_end(c, before->edge, t.start) : before->edge;
    const bool right = after->brace != before->brace ? after->brace
                       : after->lines == before->lines
                           ? after->edge - t.end <= t.start - before->edge
                           : (need == 2) == (after->lines > before->lines);
    if (after->lines >= need && (right || before->lines < need))
    {
        span cut = {start, t.end};
        /* The line of a block or an object ends after it: the same line ending after what goes
         * stays for it no more than its own does. */
        const size_t ending = line_end(c, cut.start) - cut.start;
        unsigned char own[2] = {0};
        unsigned char next[2] = {0};
        if (before->apart && !before->noted && ending && ending <= sizeof(own) &&
            litryn_source_copy(c->source, c->revision, cut.start, ending, own) == LITRYN_OK &&
            cut.end + ending <= c->length &&
            litryn_source_copy(c->source, c->revision, cut.end, ending, next) == LITRYN_OK &&
            (own[0] == '\n' || own[0] == '\r') && !memcmp(own, next, ending))
        {
            cut = (span){cut.start + ending, cut.end + ending};
        }
        return cut;
    }
    if (before->lines >= need)
    {
        const bool lines =
            begins_line(c, in->open_end, t.start) && begins_line(c, in->open_end, after->edge);
        return (span){lines ? line_start(c, t.start) : t.start,
                      lines ? line_start(c, after->edge) : after->edge};
    }
    *missing = need;
    return (span){start, begins_line(c, in->open_end, after->edge) ? line_start(c, after->edge)
                                                                   : after->edge};
}

/* The cut that takes `t` between two lists of one header, which are one then (EDITING "An item
 * leaves its list"), *missing the line ending to write between their items. false elsewhere. */
static bool lists_meet(const general_context *c, const scope *in, span t, span *cut,
                       size_t *missing)
{
    scope list[2];
    if (!litryn_general_list_beside(c, in->body, t.start, false, &list[0]) ||
        !litryn_general_list_beside(c, in->body, t.end, true, &list[1]) ||
        !litryn_general_header_same(c, &list[0], &list[1]))
    {
        return false;
    }
    *cut = (span){litryn_general_blank_start(c, list[0].close_start), list[1].open_end};
    size_t at = cut->end;
    *missing = !litryn_general_lines_past(c, list[1].close_start, true, &at);
    return true;
}

/* The plan of `t`, `level` scopes of `path` deep, going, in the body that holds no other place to
 * type where `!shows`; `among` for a call that a paragraph's text may go on past. */
static litryn_result plan_empty(const general_context *c, litryn_general_edit *g,
                                const scope_path *path, size_t level, span t, bool shows,
                                bool among, bool *planned)
{
    const scope *const in = &path->at[level - 1];
    const beside side[2] = {beside_of(c, path, level, t.start, false),
                            beside_of(c, path, level, t.end, true)};
    const bool list = level < path->depth && path->at[level].item;
    const bool between = side[0].held && side[1].held && !list;
    /* The text round a call among a paragraph's lines goes on; else a blank line parts it. */
    among = among && side[0].lines < 2 && side[1].lines < 2;
    size_t need = !between                         ? 0
                  : side[0].apart || side[1].apart ? 1
                  : among                          ? side[0].lines || side[1].lines
                                                   : 2;
    /* Set apart already, what takes no room before it going with the text after it; but a block
     * keeps its lines. */
    need = side[1].beyond >= need ? 0 : side[0].beyond >= need ? side[1].apart : need;
    const span indent = litryn_general_level_indent(c, path, level, t.start);
    /* The comments and what takes no room in it stay in its place, on lines of their own. */
    size_t comment[2];
    size_t marker = SIZE_MAX;
    bool kept = false;
    bool noted = false;
    const bool line = begins_line(c, in->open_end, t.start) ||
                      !litryn_general_comment_in(c, 0, t.start, t.end, comment);
    litryn_result r = LITRYN_OK;
    if (level < path->depth)
    {
        r = litryn_general_lines(c, g, line ? 0 : 1, indent);
        r = r == LITRYN_OK ? litryn_general_parts_left(c, g, &path->at[level], false, indent,
                                                       &marker, &kept, &noted)
                           : r;
        g->bytes.length = kept ? g->bytes.length : 0;
    }
    size_t missing = 0;
    span cut = {line ? t.start : line_start(c, t.start), t.end};
    const size_t left = g->bytes.length;
    if (kept)
    {
        missing = side[0].lines >= need || side[1].lines >= need ? 0 : need - side[1].lines;
        missing = !missing && noted && !side[1].lines ? 1 : missing;
        cut.end = missing && !side[1].lines ? side[1].edge : cut.end;
    }
    else if (!lists_meet(c, in, t, &cut, &missing))
    {
        const bool notes = side[0].noted || side[1].noted;
        cut = cut_alone(c, in, t, side, !need && notes ? 1 : need, &missing);
    }
    const bool parts =
        side[1].held && !(kept && side[1].lines) && !begins_line(c, in->open_end, side[1].edge);
    r = r == LITRYN_OK ? litryn_general_lines(c, g, missing, parts ? indent : (span){0}) : r;
    /* The line left in a body that holds comments and objects standing free alone is the one below
     * the last comment, or behind the last object. */
    const size_t last = litryn_general_blank_start(c, in->close_start);
    size_t caret = cut.start;
    if (!shows && last > t.end)
    {
        const size_t place =
            litryn_general_comment_at(c, last - 1, comment) ? line_end(c, comment[1]) : last;
        caret = place - (cut.end - cut.start) + g->bytes.length;
    }
    else if (!shows && (kept ? noted : side[0].noted && cut.start == side[0].edge))
    {
        caret = cut.start + g->bytes.length + (missing ? 0 : line_end(c, cut.end) - cut.end);
    }
    else if (!shows)
    {
        caret = kept ? cut.start + left : side[0].noted ? cut.start : side[0].edge;
    }
    const planned_edit edit = {.start = cut.start, .end = cut.end, .length = g->bytes.length};
    return r == LITRYN_OK
               ? litryn_general_commit(c, &edit, 1, caret, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                       shows ? LITRYN_AUTHORED_EDIT_POST_TEXT
                                             : LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START,
                                       g, planned)
               : r;
}

/* Whether the empty item `path` ends with is the last of its list and a paragraph of the body that
 * holds the list comes after it, whose first place is *text, before the spaces past its line's
 * indentation. */
static litryn_result behind_list(const general_context *c, const scope_path *path, size_t *text,
                                 bool *behind)
{
    const size_t list = path->depth - 1;
    litryn_general_reach reach;
    scope_path there;
    *behind = false;
    litryn_result r = reach_of(c, path, path->depth, path->at[list].close_start, true, &reach);
    if (r == LITRYN_OK && reach.kind == LITRYN_GENERAL_REACH_PARAGRAPH &&
        reach.start >= path->at[list - 1].end)
    {
        r = litryn_general_path_of(c, reach.start, &there);
        *behind = r == LITRYN_OK && !there.overflow &&
                  paragraph_scopes(&there, there.depth) == list - 1 &&
                  there.at[list - 2].node == path->at[list - 2].node;
        bool own;
        *text = litryn_general_set_in(c, path, list - 1, true, path->at[list].end,
                                      line_start(c, reach.start), reach.start, &own);
    }
    return r;
}

/* What a key that comes to the empty paragraph `t`, `level` scopes of `path` deep, going `backward`
 * or not from it, `own`, or from the text beside, joins to that text, [joins[0], joins[1]): an
 * empty paragraph that begins an item after another, which holds more, is that item's start; the
 * paragraph behind a list goes into its last item by Backspace, an empty one too; of an item that
 * holds what takes no room, `free`, all goes to the text beside, as a list holds items alone. Both
 * the same for one that goes alone. */
static litryn_result empty_joins(const general_context *c, const scope_path *path, size_t level,
                                 span t, bool own, bool backward, bool free, size_t joins[2])
{
    joins[0] = joins[1] = t.start;
    bool before = own == backward;
    const bool item = free && level < path->depth && path->at[level].item;
    const scope *const in = &path->at[level - 1];
    const scope *const last = &path->at[path->depth - 1];
    size_t place = 0;
    bool behind = false;
    litryn_result r = backward && !own && level < path->depth && last->item && path->depth > 2
                          ? behind_list(c, path, &place, &behind)
                          : LITRYN_OK;
    if (r == LITRYN_OK && behind)
    {
        joins[0] = last->open_end;
        joins[1] = place;
        return LITRYN_OK;
    }
    if (r != LITRYN_OK || (!item && !(before && in->item && level > 1)))
    {
        return r;
    }
    litryn_general_reach text = {.kind = LITRYN_GENERAL_REACH_NONE};
    for (int turn = 0;
         r == LITRYN_OK && text.kind != LITRYN_GENERAL_REACH_PARAGRAPH && turn < 1 + item; ++turn)
    {
        before = turn ? !before : before;
        r = reach_of(c, path, level, before ? t.start : t.end, !before, &text);
    }
    if (r == LITRYN_OK && text.kind == LITRYN_GENERAL_REACH_PARAGRAPH &&
        (item || (text.start < in->start && text.start > path->at[level - 2].open_end)))
    {
        joins[0] = before ? text.start : item ? last->open_end : t.start;
        joins[1] = !before ? text.start : item ? last->close_start : t.end;
    }
    return r;
}

/* litryn_general_edit_free_within's calls below `id`. */
static litryn_result free_within(const general_context *c, size_t id, size_t from, size_t to,
                                 bool pages, litryn_vector *out)
{
    static const char *const sheet[] = {"page", "spread"};
    char name[GENERAL_NAME];
    litryn_result r = LITRYN_OK;
    for (size_t part = child_reaching(c, id, from); r == LITRYN_OK && part != LITRYN_SYNTAX_NONE;
         part = next_sibling(c, part))
    {
        litryn_syntax_node_info info;
        scope s;
        r = node(c, part, &info);
        if (r != LITRYN_OK || info.start >= to)
        {
            break;
        }
        const size_t end = info.start + info.length;
        const bool whole = from <= info.start && end <= to;
        if (whole && litryn_general_call_stand(c, part, &info) == CALL_BESIDE)
        {
            const litryn_authored_origin call = {.start = info.start, .length = info.length};
            const bool counts =
                pages || !name_is(name, litryn_general_command_name(c, part, name), sheet, 2);
            r = counts ? litryn_vector_append(out, &call, 1) : r;
        }
        else if (end > from && info.kind != LITRYN_SYNTAX_TOKEN &&
                 (!whole || info.kind != LITRYN_SYNTAX_CONSTRUCT ||
                  (litryn_general_scope_of(c, part, &info, &s) && s.kind == SCOPE_INLINE)))
        {
            r = free_within(c, part, from, to, pages, out);
        }
    }
    return r;
}

litryn_result litryn_general_edit_free_within(const litryn_source *source, litryn_u64 revision,
                                              const litryn_syntax_tree *syntax, size_t from,
                                              size_t to, bool pages, litryn_vector *out)
{
    if (!source || !syntax || !out || from > to || to > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    general_context c;
    const litryn_result r = litryn_general_context_of(source, revision, syntax, &c);
    return r == LITRYN_OK ? free_within(&c, litryn_syntax_tree_root(syntax), from, to, pages, out)
                          : r;
}

litryn_result litryn_general_edit_empty_plan(litryn_allocator allocator,
                                             const litryn_source *source, litryn_u64 revision,
                                             const litryn_syntax_tree *syntax,
                                             const litryn_general_empty *empty,
                                             litryn_authored_edit_line_ending ending,
                                             size_t joins[2], litryn_general_edit **out)
{
    if (!source || !syntax || !empty || !joins || !out || ending > LITRYN_AUTHORED_EDIT_LINE_CR ||
        empty->at > empty->end || empty->end > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t at = empty->at;
    *out = NULL;
    joins[0] = joins[1] = at;
    general_context c;
    scope_path path;
    span t;
    size_t level;
    bool free;
    litryn_result r = litryn_general_context_of(source, revision, syntax, &c);
    c.allocator = allocator;
    r = r == LITRYN_OK ? litryn_general_path_of(&c, at, &path) : r;
    if (r != LITRYN_OK || path.overflow || !empty_at(&c, &path, empty, &t, &level, &free))
    {
        return r;
    }
    const bool call = empty->end > at;
    r = call ? LITRYN_OK
             : empty_joins(&c, &path, level, t, empty->own, empty->backward, free, joins);
    if (r != LITRYN_OK || joins[0] < joins[1])
    {
        return r;
    }
    const scope *const in = &path.at[level - 1];
    const body_rest rest = rest_round(&c, &path, level, t);
    /* A bare cell holds one paragraph; and the one line of a cell, a caption, a note or a command's
     * text stays, as does that beside a margin note. */
    if (in->kind == SCOPE_ROW || (!rest.shows && (rest.notes || !(level == 1 || empty->bare))))
    {
        return LITRYN_OK;
    }
    litryn_general_edit *g = NULL;
    bool planned = false;
    const part_walk held = litryn_general_part_beside(&c, path.at[path.depth - 1].body, at, true);
    const bool among = call && level == path.depth && held.id != LITRYN_SYNTAX_NONE &&
                       litryn_general_among_lines(&c, held.id);
    r = litryn_general_create(allocator, source, revision, ending, &g);
    r = r == LITRYN_OK ? plan_empty(&c, g, &path, level, t, rest.shows, among, &planned) : r;
    if (r != LITRYN_OK || !planned)
    {
        litryn_general_edit_destroy(g);
        return r;
    }
    *out = g;
    return LITRYN_OK;
}
