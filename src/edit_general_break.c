#include "edit_general_internal.h"

#include "litryn/source.h"
#include "litryn/vector.h"
#include "source_form.h"

#include <stdlib.h>
#include <string.h>

/* The header of a heading's second half after Enter splits it (EDITING "Enter in a heading or a
 * list item"): its `level` and `style` and no id, as ids are unique. */
static litryn_result heading_header(const general_context *c, size_t id, litryn_vector *out)
{
    litryn_result r = append(out, "\\heading", 8);
    bool any = false;
    for (size_t child = first_child(c, id); r == LITRYN_OK && child != LITRYN_SYNTAX_NONE;
         child = next_sibling(c, child))
    {
        litryn_syntax_node_info info;
        r = node(c, child, &info);
        if (r != LITRYN_OK || info.kind != LITRYN_SYNTAX_ARGUMENTS)
        {
            continue;
        }
        for (size_t arg = first_child(c, child); r == LITRYN_OK && arg != LITRYN_SYNTAX_NONE;
             arg = next_sibling(c, arg))
        {
            litryn_syntax_node_info binding;
            litryn_syntax_node_info label;
            const size_t name = first_child(c, arg);
            char word[GENERAL_NAME];
            if (node(c, arg, &binding) != LITRYN_OK || binding.kind != LITRYN_SYNTAX_BINDING ||
                name == LITRYN_SYNTAX_NONE || node(c, name, &label) != LITRYN_OK ||
                label.length > GENERAL_NAME ||
                litryn_source_copy(c->source, c->revision, label.start, label.length, word) !=
                    LITRYN_OK ||
                !((label.length == 5 && !memcmp(word, "level", 5)) ||
                  (label.length == 5 && !memcmp(word, "style", 5))))
            {
                continue;
            }
            r = append(out, any ? ", " : "(", any ? 2 : 1);
            r = r == LITRYN_OK
                    ? append_source(c, out, binding.start, binding.start + binding.length)
                    : r;
            any = true;
        }
    }
    r = r == LITRYN_OK && any ? append(out, ")", 1) : r;
    return r == LITRYN_OK ? append(out, "{", 1) : r;
}

/* Whether a line ends at `at`, past its spaces. */
static bool line_ends(const general_context *c, size_t at)
{
    unsigned char x = 0;
    while (byte_at(c, at, &x) && (x == ' ' || x == '\t'))
    {
        ++at;
    }
    return x == '\n' || x == '\r';
}

/* Whether `s` is code in a line that has none of its text, blanks among it, on one side of the
 * place `at` in it. */
static bool code_past(const general_context *c, const scope *s, bool after, size_t at)
{
    size_t from = 0;
    size_t to = 0;
    if (s->kind != SCOPE_LITERAL)
    {
        return false;
    }
    litryn_general_payload(c, s, &from, &to);
    return after ? at >= to : at <= from;
}

/* Moves the cut `at` on one side of an Enter out of the inline commands and the code it leaves no
 * text in there, which stay whole on the other side or go: how many scopes are still round it,
 * `least` or more. */
static size_t cut_past(const general_context *c, const scope_path *p, size_t least, bool after,
                       size_t *at)
{
    size_t depth = p->depth;
    for (; depth > least &&
           ((p->at[depth - 1].kind == SCOPE_INLINE && !p->at[depth - 1].note &&
             *at == (after ? p->at[depth - 1].close_start : p->at[depth - 1].open_end)) ||
            code_past(c, &p->at[depth - 1], after, *at));
         --depth)
    {
        *at = after ? p->at[depth - 1].end : p->at[depth - 1].start;
    }
    return depth;
}

/* Whether the scopes of `path` from `level` in hold nothing but blanks before `at`, or, `after`,
 * past it. */
static bool blank_past(const general_context *c, const scope_path *path, size_t level, size_t at,
                       bool after)
{
    size_t i = path->depth;
    for (; i > level; --i)
    {
        const scope *const s = &path->at[i - 1];
        if (!(after ? blank_between(c, at, s->close_start) : blank_between(c, s->open_end, at)))
        {
            break;
        }
        at = after ? s->end : s->start;
    }
    return i == level;
}

/* What the break leaves of the paragraph on one side of it. */
typedef enum half_kind
{
    HALF_TEXT,   /* Its text, and the scopes round it. */
    HALF_MARKER, /* Nothing that shows: an empty paragraph is written. */
    HALF_EMPTY,  /* Nothing, in a scope that stays, its body empty. */
    HALF_NOTES   /* Nothing, in a scope the comments beside it stay in, or, before the break, an
                    item, which ends with the paragraph before. */
} half_kind;

typedef struct break_half
{
    half_kind kind;
    bool bare;  /* Nothing of its paragraph shows there. */
    bool held;  /* Something stands there that shows nothing: a space, a line break, a format. */
    bool stays; /* A space, a line break or an object that takes no room does. */
    size_t at, depth; /* Where what it keeps ends, or begins, so many scopes deep. */
} break_half;

static bool marker_at(const general_context *c, size_t id, const litryn_syntax_node_info *info)
{
    static const char *const marker[] = {"blankline"};
    char name[GENERAL_NAME];
    return info->kind == LITRYN_SYNTAX_CONSTRUCT &&
           name_is(name, litryn_general_command_name(c, id, name), marker, 1);
}

/* Whether [from, to) of the part `id` of a paragraph shows nothing at the paragraph's edge: blanks,
 * a comment, a call that takes no room there or an inline command holding no more. In a heading, a
 * caption or an item, `unit`, no `\\space` or line break does either: text of these alone makes
 * none. */
static bool part_bare(const general_context *c, size_t id, const litryn_syntax_node_info *info,
                      size_t from, size_t to, bool unit)
{
    static const char *const plain[] = {"space"};
    char name[GENERAL_NAME];
    scope held;
    switch (info->kind)
    {
        case LITRYN_SYNTAX_TRIVIA:
        case LITRYN_SYNTAX_SOFT_NEWLINE:
        case LITRYN_SYNTAX_COMMENT:
            return true;
        case LITRYN_SYNTAX_NEWLINE:
            return unit;
        case LITRYN_SYNTAX_SPACE:
            return unit && info->length < sizeof("\\space" LITRYN_EDIT_NAME_END) &&
                   name_is(name, litryn_general_command_name(c, id, name), plain, 1);
        case LITRYN_SYNTAX_RAW_CONTENT:
            return blank_between(c, from, to);
        default:
            break;
    }
    if (litryn_general_call_stand(c, id, info) == CALL_BESIDE)
    {
        return true;
    }
    bool bare =
        litryn_general_scope_of(c, id, info, &held) && held.kind == SCOPE_INLINE && !held.literal;
    for (size_t child = bare ? first_child(c, held.body) : LITRYN_SYNTAX_NONE;
         bare && child != LITRYN_SYNTAX_NONE; child = next_sibling(c, child))
    {
        litryn_syntax_node_info part;
        bare = node(c, child, &part) == LITRYN_OK &&
               (part.kind == LITRYN_SYNTAX_TOKEN ||
                part_bare(c, child, &part, part.start, part.start + part.length, unit));
    }
    return bare;
}

/* What stands from the place h->at of `path` to its paragraph's edge, after it or before it:
 * whether nothing of that shows (h->bare). Then the place is the edge: out of the inline commands
 * round it and past what stands there, but for blanks and comments, and calls that take no room
 * before it. */
static void half_read(const general_context *c, const scope_path *path, bool after, break_half *h)
{
    size_t place = h->at;
    size_t own = h->depth;
    while (own > 1 &&
           (path->at[own - 1].kind == SCOPE_INLINE || path->at[own - 1].kind == SCOPE_LITERAL))
    {
        --own;
    }
    const bool unit =
        path->at[own - 1].single || path->at[own - 1].caption || path->at[own - 1].item;
    for (size_t depth = h->depth; depth > 0; --depth)
    {
        const scope *const s = &path->at[depth - 1];
        bool closes = true;
        if (s->literal)
        {
            size_t from = 0;
            size_t to = 0;
            litryn_general_payload(c, s, &from, &to);
            const bool code = s->kind != SCOPE_LITERAL;
            if (after ? (code ? !blank_between(c, place, to) : place < to)
                      : (code ? !blank_between(c, from, place) : place > from))
            {
                return;
            }
        }
        else
        {
            size_t edge = place;
            bool passes = true;
            part_walk w = litryn_general_part_beside(c, s->body, place, after);
            for (; w.id != LITRYN_SYNTAX_NONE; litryn_general_part_next(c, &w))
            {
                const litryn_syntax_node_info info = w.info;
                if (litryn_general_paragraph_stop(c, w.id, &info))
                {
                    closes = info.kind == LITRYN_SYNTAX_TOKEN || info.kind == LITRYN_SYNTAX_MISSING;
                    break;
                }
                const size_t end = info.start + info.length;
                if (!part_bare(c, w.id, &info, after && info.start < place ? place : info.start,
                               !after && end > place ? place : end, unit))
                {
                    return;
                }
                const bool blank_part =
                    info.kind == LITRYN_SYNTAX_TRIVIA || info.kind == LITRYN_SYNTAX_SOFT_NEWLINE ||
                    info.kind == LITRYN_SYNTAX_COMMENT || info.kind == LITRYN_SYNTAX_RAW_CONTENT;
                const bool no_room = litryn_general_call_stand(c, w.id, &info) == CALL_BESIDE;
                scope held;
                h->held = h->held || !(blank_part || no_room);
                h->stays = h->stays ||
                           !(blank_part || (litryn_general_scope_of(c, w.id, &info, &held) &&
                                            blank_between(c, held.open_end, held.close_start)));
                passes = passes && (after || !no_room);
                edge = blank_part || !passes ? edge : after ? end : info.start;
            }
            place = edge;
        }
        if ((s->kind != SCOPE_INLINE && s->kind != SCOPE_LITERAL) || !closes)
        {
            h->bare = true;
            h->at = place;
            h->depth = depth;
            return;
        }
        h->held = true;
        place = after ? s->end : s->start;
    }
}

/* What the text of a bare half ends at in the scopes of `path`, `after` its place or before. */
static part_walk half_stop(const general_context *c, const scope_path *path, const break_half *h,
                           bool after)
{
    part_walk w = litryn_general_part_beside(c, path->at[h->depth - 1].body, h->at, after);
    while (w.id != LITRYN_SYNTAX_NONE && !litryn_general_paragraph_stop(c, w.id, &w.info))
    {
        litryn_general_part_next(c, &w);
    }
    return w;
}

bool litryn_general_empties_paragraph(const general_context *c, const scope_path *pa,
                                      const scope_path *pb, size_t a, size_t b)
{
    /* What stays before `a` and after `b`, and what goes from there. */
    break_half h[4] = {{.at = a, .depth = pa->depth},
                       {.at = b, .depth = pb->depth},
                       {.at = a, .depth = pa->depth},
                       {.at = b, .depth = pb->depth}};
    if (!pa->depth || !pb->depth)
    {
        return false;
    }
    half_read(c, pa, false, &h[0]);
    half_read(c, pb, true, &h[1]);
    half_read(c, pa, true, &h[2]);
    half_read(c, pb, false, &h[3]);
    bool starts = !c->from_before;
    bool ends = true;
    if (h[2].bare)
    {
        const part_walk w = half_stop(c, pa, &h[2], true);
        starts = starts && (w.id == LITRYN_SYNTAX_NONE || w.info.kind != LITRYN_SYNTAX_BLANK_LINE);
    }
    if (h[3].bare)
    {
        const part_walk w = half_stop(c, pb, &h[3], false);
        ends = w.id != LITRYN_SYNTAX_NONE && w.info.kind != LITRYN_SYNTAX_BLANK_LINE &&
               w.info.start >= a;
    }
    const size_t line = line_start(c, b);
    if (h[1].bare && line > a && litryn_general_ending_start(c, line) < line)
    {
        const part_walk w = half_stop(c, pb, &h[1], true);
        ends = ends && (w.id == LITRYN_SYNTAX_NONE || w.info.kind != LITRYN_SYNTAX_CONSTRUCT ||
                        !blank_between(c, b, w.info.start));
    }
    const scope *const holder = &pa->at[(h[0].bare ? h[0].depth : pa->depth) - 1];
    return starts && ends && h[0].bare && h[1].bare && !h[0].held && !h[1].held &&
           !holder->single && !holder->caption;
}

/* Past the call starting at `at` that takes no room in its line or, with `into`, the opening of an
 * inline command whose text starts there; `at` where neither does. */
static size_t past_unshown(const general_context *c, size_t at, bool into)
{
    litryn_syntax_node_info info;
    for (size_t id = child_reaching(c, 0, at + 1);
         id != LITRYN_SYNTAX_NONE && node(c, id, &info) == LITRYN_OK && info.start <= at;
         id = child_reaching(c, id, at + 1))
    {
        scope s;
        if (info.start == at && litryn_general_call_stand(c, id, &info) == CALL_BESIDE)
        {
            return at + info.length;
        }
        if (info.start == at && into && litryn_general_scope_of(c, id, &info, &s) &&
            s.kind == SCOPE_INLINE && !blank_between(c, s.open_end, s.close_start))
        {
            return s.open_end;
        }
    }
    return at;
}

/* The first object in [at, to) that takes no room in its line, `to` where there is none; it ends at
 * *past. */
static size_t object_from(const general_context *c, size_t at, size_t to, size_t *past)
{
    size_t comment[2];
    *past = to;
    while (at < to)
    {
        const bool noted = litryn_general_comment_at(c, at, comment);
        const size_t end = noted ? comment[1] : past_unshown(c, at, false);
        if (!noted && end > at)
        {
            *past = end;
            return at;
        }
        at = noted ? end : at + 1;
    }
    return to;
}

/* The objects in `in` that take no room in their lines, one after another. */
static litryn_result objects_kept(const general_context *c, span in, litryn_vector *out)
{
    litryn_result r = LITRYN_OK;
    size_t past = in.end;
    for (size_t at = object_from(c, in.start, in.end, &past); r == LITRYN_OK && at < in.end;
         at = object_from(c, past, in.end, &past))
    {
        r = append_source(c, out, at, past);
    }
    return r;
}

/* Before the blanks that end at `at`, but for those that end a comment. */
static size_t noted_text(const general_context *c, size_t at)
{
    const size_t end = litryn_general_blank_start(c, at);
    size_t comment[2] = {end, end};
    return end && litryn_general_comment_at(c, end - 1, comment) ? comment[1] : end;
}

/* What is left of a half that shows nothing: the scopes from `level` in that hold nothing more
 * there go with its text, but for a caption, an item of a list that keeps others or stands below
 * its item's text and, with `stays`, a paragraph's own block. */
static void half_left(const general_context *c, const scope_path *path, size_t level, bool after,
                      bool stays, break_half *h)
{
    size_t at = h->at;
    size_t depth = h->depth;
    for (; depth > level; --depth)
    {
        const scope *const s = &path->at[depth - 1];
        if (!(after ? blank_between(c, at, s->close_start) : blank_between(c, s->open_end, at)))
        {
            break;
        }
        const scope *const list = s->item && depth - 1 > level ? &path->at[depth - 2] : NULL;
        const bool below = list && !after && depth > 2 && list[-1].item &&
                           !blank_between(c, list[-1].open_end, list->start);
        if ((stays && (s->flow || s->item)) || (s->caption && !after) ||
            (s->item && (!list || below ||
                         !(after ? blank_between(c, s->end, list->close_start)
                                 : blank_between(c, list->open_end, s->start)))))
        {
            h->kind = HALF_EMPTY;
            h->at = after ? s->close_start : s->open_end;
            h->depth = depth;
            return;
        }
        at = after ? s->end : s->start;
    }
    const scope *const s = &path->at[depth - 1];
    const bool notes = depth > level &&
                       (after ? litryn_general_noted_end(c, at, s->close_start) == s->close_start
                        : s->item ? !litryn_general_free_within(c, s->open_end, at) ||
                                        !blank_between(c, s->open_end, before_free(c, at))
                                  : litryn_general_noted_start(c, at, s->open_end) == s->open_end);
    h->kind = notes ? HALF_NOTES : HALF_MARKER;
    h->at = notes && !after ? noted_text(c, at) : at;
    h->depth = depth;
}

/* A line ending of the document's, `count` of them. */
static litryn_result lines(const paragraph_break *k, size_t count)
{
    litryn_result r = LITRYN_OK;
    for (; r == LITRYN_OK && count; --count)
    {
        r = append(&k->g->bytes, k->g->ending, strlen(k->g->ending));
    }
    return r;
}

/* A blank line, and the spaces the next one starts with. */
static litryn_result parted(const paragraph_break *k, span indent)
{
    const litryn_result r = lines(k, 2);
    return r == LITRYN_OK ? append_source(k->c, &k->g->bytes, indent.start, indent.end) : r;
}

/* Whether something stands on the line of `at` beside it, in the body of `s`. */
static bool on_line(const general_context *c, const scope *s, size_t at, bool after)
{
    unsigned char x = '\n';
    while (after ? at < s->close_start : at > s->open_end)
    {
        if (!byte_at(c, after ? at : at - 1, &x) || (x != ' ' && x != '\t'))
        {
            break;
        }
        at = after ? at + 1 : at - 1;
        x = '\n';
    }
    return x != '\n' && x != '\r';
}

/* Whether `id` is a block a paragraph may hold among its lines. */
static bool within_paragraph(const general_context *c, size_t id,
                             const litryn_syntax_node_info *info)
{
    return litryn_general_call_stand(c, id, info) == CALL_APART &&
           litryn_general_among_lines(c, id);
}

/* The line endings missing between what is written at `at` in the body of `s`, an empty paragraph's
 * marker or `words`, and what stands `after` it there, or before it: a blank line parts text from
 * it, and `words` from the blocks a paragraph goes on past, one line ending anything else. Words go
 * on with the text past the comments and the objects that take no room beside them, unless a blank
 * line stands there. *line whether some stand right beside it. */
static size_t line_missing(const general_context *c, const scope *s, size_t at, bool after,
                           bool words, bool *line)
{
    const size_t edge = after ? s->close_start : s->open_end;
    size_t beside = 0;
    size_t needs = 0;
    bool parted = false;
    for (bool past = false;; past = true)
    {
        size_t stands = 0;
        unsigned char last = 0;
        for (unsigned char x = 0; at != edge && byte_at(c, after ? at : at - 1, &x) && blank(x);
             last = x)
        {
            const bool pair = after ? last == '\r' && x == '\n' : last == '\n' && x == '\r';
            stands += (x == '\n' || x == '\r') && !pair;
            at = after ? at + 1 : at - 1;
        }
        beside = past ? beside : stands;
        parted = parted || stands > 1;
        const part_walk w = at != edge ? litryn_general_part_beside(c, s->body, at, after)
                                       : (part_walk){.id = LITRYN_SYNTAX_NONE};
        if (w.id == LITRYN_SYNTAX_NONE)
        {
            break;
        }
        /* A comment on a line of its own stands with the line's blanks. */
        const bool noted =
            w.info.kind == LITRYN_SYNTAX_COMMENT || w.info.kind == LITRYN_SYNTAX_TRIVIA;
        const bool object = litryn_general_call_stand(c, w.id, &w.info) == CALL_BESIDE;
        if (words && (noted || object))
        {
            needs = past ? needs : noted;
            at = after ? w.info.start + w.info.length : w.info.start;
            continue;
        }
        const bool text = !noted && (!litryn_general_paragraph_stop(c, w.id, &w.info) ||
                                     (words && within_paragraph(c, w.id, &w.info)));
        /* What takes no room before it is of the empty paragraph. */
        needs = object && !after ? 0 : text && !parted ? 2 : past ? needs : 1;
        break;
    }
    *line = beside != 0;
    return beside < needs ? needs - beside : 0;
}

/* Those before what is written at *at, which moves to its line's start where the spaces of that are
 * written again after them; on the line of what stands there, `indent`. */
static litryn_result line_before(const paragraph_break *k, const scope *s, bool words, span indent,
                                 size_t *at)
{
    bool line = false;
    const size_t missing = line_missing(k->c, s, *at, false, words, &line);
    if (!missing)
    {
        return LITRYN_OK;
    }
    const size_t start = line || words ? line_start(k->c, *at) : *at;
    const litryn_result r = lines(k, missing);
    indent = line ? (span){start, *at} : indent;
    *at = start;
    return r == LITRYN_OK ? append_source(k->c, &k->g->bytes, indent.start, indent.end) : r;
}

/* Those after it, what goes on on its line at `indent`, past the spaces there, *at. The closer of
 * a body written on lines keeps its own. */
static litryn_result line_after(const paragraph_break *k, const scope *s, bool words, span indent,
                                size_t *at)
{
    const general_context *const c = k->c;
    bool line = false;
    size_t missing = line_missing(c, s, *at, true, words, &line);
    const size_t closer = line_start(c, s->close_start);
    unsigned char x = 0;
    if (closer > s->open_end && closer <= *at && byte_at(c, closer - 1, &x) &&
        (x == '\n' || x == '\r'))
    {
        missing = 1;
        indent = (span){closer, *at};
    }
    else if (missing && !line)
    {
        while (byte_at(c, *at, &x) && (x == ' ' || x == '\t'))
        {
            ++*at;
        }
    }
    const litryn_result r = lines(k, missing);
    return r == LITRYN_OK && missing && !line
               ? append_source(c, &k->g->bytes, indent.start, indent.end)
               : r;
}

/* What parts `item` from the one before it, or a line ending where nothing does. */
static litryn_result item_gap(const paragraph_break *k, const scope *list, const scope *item)
{
    size_t gap = item->start;
    for (unsigned char x = 0; gap > list->open_end && byte_at(k->c, gap - 1, &x) && blank(x);)
    {
        --gap;
    }
    return gap < item->start ? append_source(k->c, &k->g->bytes, gap, item->start) : lines(k, 1);
}

/* Nothing of the paragraph in `unit`, a heading, a caption or an item, shows on one side of the
 * break: it stays as it is written, without the selection, and an empty paragraph, or an empty
 * item, stands beside it at `place`, `after` it or before it. */
static litryn_result break_beside(paragraph_break *k, const scope *unit, size_t place, bool after,
                                  const break_half h[2])
{
    const general_context *const c = k->c;
    litryn_vector *const bytes = &k->g->bytes;
    const scope *const holder = &k->paths[0]->at[k->level - 1];
    planned_edit cut = {h[0].at, h[1].at, bytes->length, 0};
    litryn_result r = LITRYN_OK;
    if (cut.start < cut.end && h[0].bare && h[1].bare)
    {
        size_t comment[2];
        const size_t text = litryn_general_blank_start(c, cut.start);
        const bool noted = text > unit->open_end && litryn_general_comment_at(c, text - 1, comment);
        cut.start = text <= unit->open_end ? unit->open_end
                    : noted                ? line_end(c, comment[1])
                                           : text;
        /* What stays goes on with the line after, where the comment's own has ended. */
        cut.end = cut.start == unit->open_end && blank_between(c, cut.end, unit->close_start)
                      ? unit->close_start
                  : noted && line_ends(c, cut.end) ? line_end(c, cut.end)
                                                   : cut.end;
    }
    size_t inner = k->common; /* The scopes round both ends stay open. */
    inner = h[0].depth < inner ? h[0].depth : inner;
    inner = h[1].depth < inner ? h[1].depth : inner;
    for (size_t i = h[0].depth; r == LITRYN_OK && i > inner; --i)
    {
        r = litryn_general_close_scope(c, &k->paths[0]->at[i - 1],
                                       i == k->paths[0]->depth ? k->spelled[0] : NULL, cut.start,
                                       false, bytes);
    }
    /* An item left with objects alone holds an empty paragraph too, which takes the caret. */
    r = r == LITRYN_OK && unit->item && h[0].bare && h[1].bare && !h[0].held && !h[1].held &&
                (h[0].stays || h[1].stays)
            ? litryn_general_atom(k->g, "\\blankline")
            : r;
    for (size_t i = inner; r == LITRYN_OK && i < h[1].depth; ++i)
    {
        r = litryn_general_open_scope(c, &k->paths[1]->at[i],
                                      i + 1 == k->paths[1]->depth ? k->spelled[1] : NULL, true,
                                      bytes);
    }
    cut.length = bytes->length - cut.offset;
    const size_t grown = cut.length - (cut.end - cut.start); /* Modulo. */
    planned_edit beside = {place, place, bytes->length, 0};
    span indent = litryn_general_level_indent(c, k->paths[0], k->level, h[0].at);
    size_t made = 0;
    for (int part = 0; r == LITRYN_OK && part < 3; ++part)
    {
        const int what = after ? part : 2 - part;
        if (what == 0)
        {
            r = after ? litryn_general_write_notes(c, k->g, holder, cut.start, cut.end, &indent,
                                                   NOTES_BELOW)
                      : r;
        }
        else if (what == 1)
        {
            r = after ? r
                      : litryn_general_write_notes(c, k->g, holder, cut.start, cut.end, &indent,
                                                   NOTES_BELOW);
            r = r != LITRYN_OK ? r : unit->item ? item_gap(k, holder, unit) : parted(k, indent);
        }
        else
        {
            r = r == LITRYN_OK && !after && !unit->item
                    ? line_before(k, holder, false, indent, &beside.start)
                    : r;
            made = bytes->length - beside.offset;
            r = r != LITRYN_OK ? r
                : unit->item   ? append_source(c, bytes, unit->start, unit->open_end)
                               : litryn_general_atom(k->g, "\\blankline");
            made = unit->item ? bytes->length - beside.offset : made;
            r = r == LITRYN_OK && unit->item ? append(bytes, "}", 1) : r;
            r = r == LITRYN_OK && after && !unit->item
                    ? line_after(k, holder, false, indent, &beside.end)
                    : r;
        }
    }
    beside.length = bytes->length - beside.offset;
    if (!after)
    {
        k->edits[k->count++] = beside;
    }
    if (cut.start < cut.end || cut.length)
    {
        k->edits[k->count++] = cut;
    }
    if (after)
    {
        k->edits[k->count++] = beside;
        k->caret = place + grown + made;
        k->kind = unit->item ? LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START
                             : LITRYN_AUTHORED_EDIT_POST_BLANKLINE;
    }
    else
    {
        k->caret = cut.start + beside.length + cut.length;
    }
    return r;
}

/* Whether the body `id` of an item shows nothing but one empty paragraph's marker at most, counted
 * in *markers. */
static bool item_bare(const general_context *c, size_t id, size_t *markers)
{
    bool bare = true;
    for (size_t part = first_child(c, id); bare && part != LITRYN_SYNTAX_NONE;
         part = next_sibling(c, part))
    {
        litryn_syntax_node_info info;
        if (node(c, part, &info) != LITRYN_OK)
        {
            return false;
        }
        if (info.kind == LITRYN_SYNTAX_PARAGRAPH || info.kind == LITRYN_SYNTAX_STANDALONE_CONSTRUCT)
        {
            bare = item_bare(c, part, markers);
        }
        else if (marker_at(c, part, &info))
        {
            bare = ++*markers < 2;
        }
        else
        {
            bare = info.kind == LITRYN_SYNTAX_TOKEN || info.kind == LITRYN_SYNTAX_BLANK_LINE ||
                   part_bare(c, part, &info, info.start, info.start + info.length, false);
        }
    }
    return bare;
}

/* What the body of `item`, or of the list that is all of, which shows nothing, leaves in its place,
 * each on a line of its own: its comments and the objects standing free in it, and an empty
 * paragraph, where its own stands or after them. *marker is where that is in the plan's bytes,
 * *kept whether anything else is, *noted whether a comment ends it. */
static litryn_result item_left(const paragraph_break *k, const scope *item, span indent,
                               size_t *marker, bool *kept, bool *noted)
{
    const general_context *const c = k->c;
    litryn_vector *const bytes = &k->g->bytes;
    litryn_result r = LITRYN_OK;
    bool line = false;
    *kept = *noted = false;
    *marker = SIZE_MAX;
    for (size_t at = item->open_end; r == LITRYN_OK && at <= item->close_start;)
    {
        size_t held[2] = {at, at};
        size_t past = at;
        r = litryn_general_past_marker(c, at, &past);
        const bool own = *marker == SIZE_MAX && (past > at || at == item->close_start);
        const bool comment = !own && litryn_general_comment_at(c, at, held);
        held[1] = own || comment ? held[1] : past_unshown(c, at, false);
        if (r != LITRYN_OK || (held[1] <= at && !own))
        {
            ++at;
            continue;
        }
        r = line ? lines(k, 1) : r;
        r = r == LITRYN_OK && line ? append_source(c, bytes, indent.start, indent.end) : r;
        const size_t start = bytes->length;
        r = r != LITRYN_OK ? r
            : own          ? litryn_general_atom(k->g, "\\blankline")
                           : append_source(c, bytes, held[0], held[1]);
        *marker = own ? start : *marker;
        if (!own)
        {
            litryn_general_notes_held(k->g, start);
        }
        *kept = *kept || !own;
        *noted = comment;
        line = true;
        at = own ? past + (past == at) : held[1];
    }
    return r;
}

/* Whether a part of that kind is blank, or a comment, which stands with its line's blanks in one.
 */
static bool shows_nothing(litryn_syntax_kind kind)
{
    return kind == LITRYN_SYNTAX_TRIVIA || kind == LITRYN_SYNTAX_SOFT_NEWLINE ||
           kind == LITRYN_SYNTAX_BLANK_LINE || kind == LITRYN_SYNTAX_COMMENT;
}

/* What the body of `list` holds beside the place `at` in it, after it or before it, but for blanks
 * and comments: its extent, false for nothing. *item, with a scope for it, whether that is an item.
 */
static bool list_part(const general_context *c, const scope *list, size_t at, bool after, span *out,
                      scope *item)
{
    part_walk w = litryn_general_part_beside(c, list->body, at, after);
    while (w.id != LITRYN_SYNTAX_NONE && shows_nothing(w.info.kind))
    {
        litryn_general_part_next(c, &w);
    }
    if (w.id == LITRYN_SYNTAX_NONE || w.info.kind == LITRYN_SYNTAX_TOKEN ||
        w.info.kind == LITRYN_SYNTAX_MISSING)
    {
        return false;
    }
    *out = (span){w.info.start, w.info.start + w.info.length};
    *item = litryn_general_scope_of(c, w.id, &w.info, item) ? *item : (scope){0};
    return true;
}

/* Whether an item of `list` stands on that side of the place `at`. */
static bool item_beside(const general_context *c, const scope *list, size_t at, bool after)
{
    scope item = {0};
    span part;
    while (!item.item && list_part(c, list, at, after, &part, &item))
    {
        at = after ? part.end : part.start;
    }
    return item.item;
}

/* A `\\block` opened with the item `s`'s own options, its style first, a `\\block`'s subject:
 * nothing where it has none but its id, its marker's and its start indent, its list's step, which
 * are the item's. */
static litryn_result open_block(const general_context *c, const scope *s, litryn_vector *out)
{
    static const char *const style[] = {"style"};
    static const char *const others[] = {"style", "id", "marker", "marker-gap", "start-indent"};
    size_t list = first_child(c, s->node);
    litryn_syntax_node_info info;
    while (list != LITRYN_SYNTAX_NONE &&
           (node(c, list, &info) != LITRYN_OK || info.kind != LITRYN_SYNTAX_ARGUMENTS))
    {
        list = next_sibling(c, list);
    }
    litryn_result r = LITRYN_OK;
    bool any = false;
    for (int pass = 0; list != LITRYN_SYNTAX_NONE && pass < 2; ++pass)
    {
        for (size_t option = first_child(c, list); r == LITRYN_OK && option != LITRYN_SYNTAX_NONE;
             option = next_sibling(c, option))
        {
            char word[GENERAL_NAME];
            litryn_syntax_node_info name;
            if (node(c, option, &info) != LITRYN_OK || info.kind != LITRYN_SYNTAX_BINDING ||
                node(c, first_child(c, option), &name) != LITRYN_OK)
            {
                continue;
            }
            const size_t length = name.length <= GENERAL_NAME ? name.length : 0;
            r = litryn_source_copy(c->source, c->revision, name.start, length, word);
            const bool other = !name_is(word, length, others, sizeof(others) / sizeof(*others));
            if (r != LITRYN_OK || !(pass ? other : name_is(word, length, style, 1)))
            {
                continue;
            }
            r = pass ? LITRYN_OK : node(c, last_child(c, option), &info);
            r = r == LITRYN_OK ? append(out, any ? ", " : "\\block(", any ? 2 : 7) : r;
            r = r == LITRYN_OK ? append_source(c, out, info.start, info.start + info.length) : r;
            any = true;
        }
    }
    return r == LITRYN_OK && any ? append(out, "){", 2) : r;
}

/* The planned edit *e from its start to `end`, of what the plan wrote last; the next begins at
 * `next`. */
static litryn_result edit_ends(const paragraph_break *k, planned_edit *e, size_t end, size_t next,
                               litryn_vector *edits)
{
    e->end = end;
    e->length = k->g->bytes.length - e->offset;
    const litryn_result r =
        e->start < e->end || e->length ? litryn_vector_push(edits, e, sizeof(*e)) : LITRYN_OK;
    *e = (planned_edit){next, next, k->g->bytes.length, 0};
    return r;
}

/* Whether nothing but blanks stands before `at` on its line. */
static bool starts_line(const general_context *c, size_t at)
{
    const size_t line = line_start(c, at);
    unsigned char x = '\n';
    return !line || (byte_at(c, line - 1, &x) && (x == '\n' || x == '\r'));
}

/* Takes back the indentation that stands before what the edit *e writes next, which brings its own.
 */
static void unindented(const paragraph_break *k, planned_edit *e)
{
    const char *const bytes = k->g->bytes.data;
    size_t *const length = &k->g->bytes.length;
    while (*length > e->offset && (bytes[*length - 1] == ' ' || bytes[*length - 1] == '\t'))
    {
        --*length;
    }
    if (*length == e->offset && starts_line(k->c, e->start))
    {
        e->start = line_start(k->c, e->start);
    }
}

/* Whether [at, end) would begin with a comment at the start of a line, as text elsewhere does not.
 */
static bool opens_comment(const general_context *c, size_t at, size_t end)
{
    unsigned char x[3] = {0, 0, ' '};
    size_t comment[2];
    return at + 2 <= end && byte_at(c, at, &x[0]) && byte_at(c, at + 1, &x[1]) && x[0] == '-' &&
           x[1] == '-' && (at + 2 == end || (byte_at(c, at + 2, &x[2]) && blank(x[2]))) &&
           !litryn_general_comment_at(c, at, comment);
}

/* What stands in `list` from *past up to `to`, no item of it, stays there in the body that holds
 * the list, the comments before each on lines of their own. *past ends the last, *any for one. */
static litryn_result others_stay(paragraph_break *k, const scope *list, size_t to, span indent,
                                 size_t *past, planned_edit *e, litryn_vector *edits, bool *any)
{
    const general_context *const c = k->c;
    litryn_result r = LITRYN_OK;
    scope unused;
    span part;
    size_t held[2];
    *any = false;
    while (r == LITRYN_OK && list_part(c, list, *past, true, &part, &unused) && part.start < to)
    {
        const bool apart = *any && !litryn_general_comment_in(c, 0, *past, part.start, held);
        r = *any && !apart ? lines(k, 1) : r;
        r = r == LITRYN_OK && *any && !apart
                ? append_source(c, &k->g->bytes, indent.start, indent.end)
                : r;
        r = r == LITRYN_OK ? litryn_general_write_notes(c, k->g, list - 1, *past, part.start,
                                                        &indent, NOTES_ABOVE)
                           : r;
        r = r == LITRYN_OK ? edit_ends(k, e, apart ? e->start : part.start, part.end, edits) : r;
        *past = part.end;
        *any = true;
    }
    return r;
}

/* The items of `list` from `first` to `last` leave it: what each holds is of the body that holds
 * the list, in a `\\block` of the item's own options, and one that shows nothing an empty paragraph
 * past the comments and the objects standing free it holds. The list closes before them and opens
 * again after them, as it is written, where other items stand on that side. A comment on the line
 * an item ends on goes below its text, one on that of the list's opener with the list that goes on
 * after them, any other above the item it stands before; what else stands in what leaves stays
 * there as it is. The caret `at`, in the first of them, stays at what it stood beside. */
static litryn_result items_leave(paragraph_break *k, const scope *list, const scope *first,
                                 const scope *last, size_t at, litryn_vector *edits)
{
    const general_context *const c = k->c;
    litryn_vector *const bytes = &k->g->bytes;
    const scope *const holder = list - 1;
    const size_t level = (size_t)(list - k->paths[0]->at);
    const size_t atoms = k->g->atoms.length;
    const size_t made = edits->length;
    span indent = litryn_general_level_indent(c, k->paths[0], level, first->start);
    scope item = *first;
    scope unused;
    span beside;
    size_t comment[2];
    size_t held[2];
    const bool before = item_beside(c, list, first->start, false);
    const bool after = item_beside(c, list, last->end, true);
    const size_t opened = before && list_part(c, list, first->start, false, &beside, &unused)
                              ? beside.end
                              : list->open_end;
    const bool behind = litryn_general_comment_behind(c, opened, comment);
    size_t past = behind && (before || after) ? comment[1] : opened; /* What stays ends there. */
    planned_edit e = {before ? past : list->start, 0, bytes->length, 0};
    const size_t head = list_part(c, list, past, true, &beside, &unused) ? beside.start : past;
    const bool noted =
        litryn_general_comment_in(c, 0, past, head, held) ||
        (head == item.start &&
         litryn_general_comment_at(c, litryn_general_blank_end(c, item.open_end), held));
    litryn_result r = LITRYN_OK;
    if (before)
    {
        size_t closer = behind ? litryn_general_closer_line(c, list)
                               : litryn_general_closer_from(c, list, past, false);
        r = behind && closer == list->close_start ? lines(k, 1) : r;
        closer = behind ? closer : line_start(c, closer);
        r = r == LITRYN_OK ? append_source(c, bytes, closer, list->end) : r;
        r = r == LITRYN_OK ? parted(k, indent) : r;
    }
    else
    {
        r = line_before(k, holder, true, indent, &e.start);
        if (r == LITRYN_OK && noted && bytes->length == e.offset && !starts_line(c, e.start))
        {
            r = lines(k, 1);
            r = r == LITRYN_OK ? append_source(c, bytes, indent.start, indent.end) : r;
        }
    }
    bool shield = false;      /* The caret goes before the backslash of the first one's hyphens. */
    size_t marker = SIZE_MAX; /* The first one's empty paragraph, and its end where it is all. */
    size_t alone = SIZE_MAX;
    bool others = false; /* What is no item stands before the item, or below the last. */
    for (bool one = true; r == LITRYN_OK && item.item; one = false)
    {
        size_t markers = 0;
        r = others_stay(k, list, item.start, indent, &past, &e, edits, &others);
        r = r == LITRYN_OK && others ? parted(k, indent) : r;
        r = r == LITRYN_OK ? litryn_general_write_notes(c, k->g, holder, past, item.start, &indent,
                                                        NOTES_ABOVE)
                           : r;
        const size_t text = bytes->length;
        r = r == LITRYN_OK ? open_block(c, &item, bytes) : r;
        if (r == LITRYN_OK && bytes->length > text)
        {
            r = edit_ends(k, &e, item.open_end, item.end, edits);
        }
        else if (r == LITRYN_OK && item_bare(c, item.body, &markers))
        {
            size_t stands = 0;
            bool more = false;
            bool ended = false;
            r = item_left(k, &item, indent, &stands, &more, &ended);
            marker = one ? stands : marker;
            alone = one && !more && !others && text == e.offset ? bytes->length : alone;
        }
        else if (r == LITRYN_OK)
        {
            const size_t words = litryn_general_blank_end(c, item.open_end);
            const size_t end = noted_text(c, item.close_start);
            const bool hyphens = opens_comment(c, words, end);
            /* The spaces before them on the opener's line are the text's; an indentation goes, but
             * that of a comment they begin with, which stands as far in as they do. */
            const bool led = litryn_general_comment_at(c, words, held);
            const size_t line = line_start(c, words);
            const size_t from = line == item.open_end ? item.open_end : led ? line : words;
            shield = shield || (one && hyphens && at <= words);
            if (led)
            {
                unindented(k, &e);
            }
            r = hyphens ? append_source(c, bytes, from, words) : r;
            r = r == LITRYN_OK && hyphens ? append(bytes, "\\", 1) : r;
            r = r == LITRYN_OK ? edit_ends(k, &e, hyphens ? words : from, end, edits) : r;
        }
        past = litryn_general_comment_behind(c, item.end, comment) ? comment[1] : item.end;
        r = r == LITRYN_OK
                ? litryn_general_write_notes(c, k->g, holder, item.end, past, &indent, NOTES_BELOW)
                : r;
        if (item.start == last->start)
        {
            break;
        }
        for (size_t next = item.end; list_part(c, list, next, true, &beside, &item) && !item.item;
             next = beside.end)
        {
        }
        r = r == LITRYN_OK ? parted(k, indent) : r;
    }
    if (r == LITRYN_OK && !after && list_part(c, list, past, true, &beside, &unused))
    {
        alone = SIZE_MAX;
        r = parted(k, indent);
        r = r == LITRYN_OK
                ? others_stay(k, list, list->close_start, indent, &past, &e, edits, &others)
                : r;
    }
    const size_t stop =
        litryn_general_blank_end(c, past); /* What the list goes on with, or closes with. */
    if (r == LITRYN_OK && after)
    {
        const size_t line = line_start(c, stop);
        const bool headed = litryn_general_comment_behind(c, list->open_end, comment);
        size_t end = stop;
        r = parted(k, indent);
        r = r == LITRYN_OK ? append_source(c, bytes, list->start, list->open_end) : r;
        if (r == LITRYN_OK && headed && !before)
        {
            const size_t start = bytes->length;
            r = append_source(c, bytes, list->open_end, comment[1]);
            litryn_general_notes_held(k->g, start);
        }
        const bool lined = litryn_general_opener_line(c, list) > list->open_end ||
                           litryn_general_comment_at(c, stop, comment);
        if ((headed || lined) && line > past && starts_line(c, stop))
        {
            /* Its line stays as it is written, with the line ending before it. */
            unsigned char x[2] = {0, 0};
            (void)(byte_at(c, line - 1, &x[1]) && line - 1 > past && byte_at(c, line - 2, &x[0]));
            end = line - (x[0] == '\r' && x[1] == '\n' ? 2 : 1);
        }
        else if (r == LITRYN_OK)
        {
            r = headed ? lines(k, 1)
                       : append_source(c, bytes, list->open_end,
                                       litryn_general_blank_end(c, list->open_end));
        }
        r = r == LITRYN_OK ? edit_ends(k, &e, end, end, edits) : r;
    }
    else if (r == LITRYN_OK)
    {
        r = litryn_general_write_notes(c, k->g, holder, past, list->close_start, &indent,
                                       NOTES_BELOW);
        const size_t written = bytes->length;
        const bool ended = written > e.offset
                               ? litryn_general_ends_noted(k->g)
                               : e.start && litryn_general_comment_at(c, e.start - 1, comment);
        size_t end = list->end;
        if (alone == written && !before && (level == 1 || holder->line) &&
            blank_between(c, holder->open_end, list->start) &&
            blank_between(c, list->end, holder->close_start))
        {
            /* The list was all its body held: that is one empty line of its own. */
            bytes->length = e.offset;
            k->g->atoms.length = atoms;
            marker = SIZE_MAX;
            at = holder->open_end;
            e.start = k->undone ? list->start : at;
            end = k->undone ? list->end : holder->close_start;
        }
        else
        {
            unsigned char next = '\n';
            r = r == LITRYN_OK ? line_after(k, holder, true, indent, &end) : r;
            r = r == LITRYN_OK && ended && bytes->length == written && byte_at(c, end, &next) &&
                        next != '\n' && next != '\r'
                    ? lines(k, 1)
                    : r;
            r = r == LITRYN_OK && bytes->length > written && opens_comment(c, end, SIZE_MAX)
                    ? append(bytes, "\\", 1)
                    : r;
        }
        r = r == LITRYN_OK ? edit_ends(k, &e, end, end, edits) : r;
    }
    if (r != LITRYN_OK || edits->length == made)
    {
        return r;
    }
    size_t body = at;
    r = litryn_general_past_marker(c, at, &body);
    /* The edit its words begin after, or its empty paragraph is in. */
    const planned_edit *own = (const planned_edit *)edits->data + made;
    const planned_edit *const end = (const planned_edit *)edits->data + edits->length;
    k->caret = 0;
    for (; own + 1 < end && (marker != SIZE_MAX ? own[1].offset <= marker : own[1].start < at);
         ++own)
    {
        k->caret += own->length - (own->end - own->start);
    }
    if (marker != SIZE_MAX)
    {
        k->caret += own->start + (marker - own->offset);
        k->kind = LITRYN_AUTHORED_EDIT_POST_BLANKLINE;
        return r;
    }
    k->caret += at < own->start ? at
                : at < own->end ? own->start + own->length
                                : at + own->length - (own->end - own->start) - shield;
    k->kind = body > at ? LITRYN_AUTHORED_EDIT_POST_BLANKLINE
              : blank_between(c, first->open_end, first->close_start)
                  ? LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START
                  : LITRYN_AUTHORED_EDIT_POST_TEXT;
    return r;
}

/* Enter in an item that shows nothing: its list ends there, which is the whole plan. */
static litryn_result break_list(paragraph_break *k, const scope *list, const scope *item, size_t at)
{
    litryn_vector edits = {0};
    litryn_result r =
        litryn_vector_init(&edits, k->c->allocator, sizeof(planned_edit), _Alignof(planned_edit));
    r = r == LITRYN_OK ? items_leave(k, list, item, item, at, &edits) : r;
    r = r == LITRYN_OK
            ? litryn_general_commit(k->c, edits.data, edits.length, k->caret,
                                    LITRYN_AUTHORED_EDIT_BEFORE_NEXT, k->kind, k->g, k->planned)
            : r;
    litryn_vector_destroy(&edits);
    return r;
}

/* Where the words of a paragraph that begins at `at` stand: past the blanks, the comments, the
 * objects that take no room and the openings of inline commands before them. */
static size_t words_start(const general_context *c, size_t at)
{
    for (;;)
    {
        size_t comment[2];
        const size_t text = litryn_general_blank_end(c, at);
        at = litryn_general_comment_at(c, text, comment) ? comment[1] : past_unshown(c, text, true);
        if (at == text)
        {
            return text;
        }
    }
}

/* Whether the body of `s` holds items, not paragraphs. */
static bool holds_items(const general_context *c, const scope *s)
{
    static const char *const list[] = {"list"};
    char name[GENERAL_NAME];
    return name_is(name, litryn_general_command_name(c, s->node, name), list, 1);
}

/* The two halves, each as `h` says: the first's scopes closed, the comments held, what parts them,
 * the second's scopes opened again. The objects that take no room beside what goes stay: those
 * after it end the first half's text, the others and those of a half with no text are the
 * second's. `typed` bytes stand at the first's end, of an edit that leaves the two apart. */
static litryn_result break_between(paragraph_break *k, const scope *unit, size_t a, size_t b,
                                   break_half h[2], size_t typed)
{
    const general_context *const c = k->c;
    litryn_vector *const bytes = &k->g->bytes;
    const scope_path *const pa = k->paths[0];
    const scope_path *const pb = k->paths[1];
    const size_t level = k->level;
    const scope *const holder = &pa->at[level - 1];
    /* The scopes the second half opens again start below a caption, whose rest is a paragraph
     * after its figure. */
    const size_t opened = unit && unit->caption ? level + 2 : level;
    /* An empty paragraph stands outside the inline commands round it, one of a list as an item. */
    size_t stands = h[1].depth;
    while (stands > opened && pb->at[stands - 1].kind == SCOPE_INLINE)
    {
        --stands;
    }
    const bool vacant = h[1].kind == HALF_MARKER && holds_items(c, &pb->at[stands - 1]);
    const bool item = !(unit && unit->caption) && level < pa->depth && pa->at[level].item &&
                      h[0].depth > level &&
                      (level < h[1].depth ? level < pb->depth && pb->at[level].item : vacant);
    span indent = litryn_general_level_indent(c, pa, level, a == b ? h[1].at : a);
    /* Of the line it goes on with, what stands before it there. */
    indent.end = a == b && indent.start <= h[1].at && h[1].at < indent.end ? h[1].at : indent.end;
    size_t comment[2];
    unsigned char next = 0;
    planned_edit e = {h[0].at, h[1].at, bytes->length - typed, 0};
    litryn_result r = LITRYN_OK;
    size_t text = h[0].depth; /* The first half's body, out of the inline commands. */
    while (text > level &&
           (pa->at[text - 1].kind == SCOPE_INLINE || pa->at[text - 1].kind == SCOPE_LITERAL))
    {
        --text;
    }
    const span before = {e.start, a < e.end ? a : e.end};
    const span after = {b > e.start ? b : e.start, e.end};
    size_t past = 0;
    const bool stay = h[0].kind == HALF_TEXT && pa->at[text - 1].kind != SCOPE_VERBATIM;
    const bool objects = object_from(c, before.start, before.end, &past) < before.end ||
                         object_from(c, after.start, after.end, &past) < after.end;
    if (objects && !stay && (h[1].kind == HALF_EMPTY || h[1].kind == HALF_NOTES))
    {
        h[1].kind = HALF_MARKER;
    }
    if (h[0].kind == HALF_MARKER)
    {
        r = line_before(k, &pa->at[h[0].depth - 1], false, indent, &e.start);
        r = r == LITRYN_OK ? litryn_general_atom(k->g, "\\blankline") : r;
    }
    else if (e.start && litryn_general_comment_at(c, e.start - 1, comment) &&
             (h[0].kind == HALF_NOTES
                  ? litryn_general_closer_from(c, &pa->at[h[0].depth - 1], e.start, true) ==
                        pa->at[h[0].depth - 1].close_start
                  : objects && stay))
    {
        r = lines(k, 1); /* The comment's own. */
    }
    r = r == LITRYN_OK && k->spaced ? append(bytes, " ", 1) : r;
    const bool next_to = h[0].kind == HALF_TEXT && !typed;
    for (size_t i = h[0].depth; r == LITRYN_OK && i > text; --i)
    {
        r = litryn_general_close_scope(c, &pa->at[i - 1], i == pa->depth ? k->spelled[0] : NULL,
                                       h[0].at, next_to && i == h[0].depth, bytes);
    }
    r = r == LITRYN_OK && stay ? objects_kept(c, after, bytes) : r;
    /* What the selection held of comments stays in the blocks that close and those that open again,
     * the others stand between. A caption's figure closes with those behind it. */
    const scope *const caption = unit && unit->caption ? unit : NULL;
    const size_t reopens = opened > k->common ? opened : k->common;
    const size_t blocks =
        reopens < h[1].depth && pb->at[reopens].kind == SCOPE_BLOCK ? pb->at[reopens].start : e.end;
    size_t from = e.start;
    r = r == LITRYN_OK ? litryn_general_close_blocks(c, k->g, pa, text, caption ? level + 1 : level,
                                                     h[0].at, next_to && text == h[0].depth,
                                                     h[0].kind == HALF_EMPTY, &from, e.end)
                       : r;
    span noted = indent;
    if (r == LITRYN_OK && caption)
    {
        const scope *const figure = caption - 1;
        span held = litryn_general_level_indent(c, pa, level + 1, h[0].at);
        r = litryn_general_write_notes(c, k->g, figure, caption->end, figure->close_start, &held,
                                       NOTES_BEHIND);
        r = r == LITRYN_OK ? litryn_general_close_noted(c, k->g, figure, indent, h[0].at, false)
                           : r;
        from = figure->end;
    }
    r = r == LITRYN_OK ? litryn_general_write_notes(c, k->g, holder, from, blocks, &noted,
                                                    from != e.start ? NOTES_BEHIND : NOTES_BELOW)
                       : r;
    /* The line ending before a comment that a paragraph's rest starts with is the break's second.
     */
    const bool ended = !item && h[1].kind == HALF_TEXT && h[1].depth == level &&
                       line_ends(c, e.end) &&
                       litryn_general_comment_at(c, litryn_general_blank_end(c, e.end), comment);
    while (ended && byte_at(c, e.end, &next) && (next == ' ' || next == '\t'))
    {
        ++e.end;
    }
    r = r != LITRYN_OK ? r
        : item         ? item_gap(k, holder, &pa->at[level])
                       : lines(k, ended      ? 1
                                  : k->lined ? 3
                                             : 2);
    r = r == LITRYN_OK && !item && !ended ? append_source(c, bytes, indent.start, indent.end) : r;
    /* A heading begins with its words: the objects that would come before them stand before it. */
    const bool heading = opened < h[1].depth && pb->at[opened].single && h[1].kind == HALF_TEXT;
    for (size_t object = e.end; r == LITRYN_OK && heading; e.end = past)
    {
        object = litryn_general_blank_end(c, e.end);
        past = past_unshown(c, object, false);
        if (past == object)
        {
            break;
        }
        r = append_source(c, bytes, object, past);
        r = r == LITRYN_OK ? lines(k, 1) : r;
        r = r == LITRYN_OK ? append_source(c, bytes, indent.start, indent.end) : r;
    }
    size_t rest = 0;
    for (size_t i = opened; r == LITRYN_OK; ++i)
    {
        if (i == stands && h[1].kind == HALF_MARKER)
        {
            rest = bytes->length - e.offset + (vacant ? strlen("\\item{") : 0);
            r = vacant ? append(bytes, "\\item{", strlen("\\item{"))
                       : litryn_general_atom(k->g, "\\blankline");
            r = r == LITRYN_OK && vacant && objects && !stay
                    ? litryn_general_atom(k->g, "\\blankline")
                    : r;
            r = r == LITRYN_OK ? objects_kept(c, before, bytes) : r;
            r = r == LITRYN_OK && !stay ? objects_kept(c, after, bytes) : r;
            r = r == LITRYN_OK && vacant ? append(bytes, "}", 1) : r;
            k->kind = typed                           ? k->kind
                      : vacant && !(objects && !stay) ? LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START
                                                      : LITRYN_AUTHORED_EDIT_POST_BLANKLINE;
            if (r == LITRYN_OK && stands < h[1].depth)
            {
                r = lines(k, 2);
                r = r == LITRYN_OK ? append_source(c, bytes, indent.start, indent.end) : r;
            }
            else if (r == LITRYN_OK && !vacant && !k->marker)
            {
                r = line_after(k, &pb->at[stands - 1], false, indent, &e.end);
            }
        }
        if (r != LITRYN_OK || i >= h[1].depth)
        {
            break;
        }
        const scope *const s = &pb->at[i];
        /* Its text needs no line of its own where it has none, or has one. */
        const bool none =
            i + 1 == h[1].depth &&
            (h[1].kind == HALF_EMPTY || h[1].kind == HALF_NOTES ||
             (h[1].kind == HALF_TEXT && s->kind == SCOPE_BLOCK && line_ends(c, h[1].at)));
        if (i < k->common && s->single)
        {
            r = heading_header(c, s->node, bytes);
            r = r == LITRYN_OK && !none
                    ? append_source(c, bytes, s->open_end, litryn_general_opener_line(c, s))
                    : r;
        }
        else
        {
            bool held = false;
            r = i >= reopens && s->kind == SCOPE_BLOCK
                    ? litryn_general_open_noted(c, k->g, s,
                                                i + 1 < h[1].depth &&
                                                        pb->at[i + 1].kind == SCOPE_BLOCK
                                                    ? pb->at[i + 1].start
                                                    : e.end,
                                                litryn_general_level_indent(c, pb, i + 1, b), &held)
                    : r;
            r = r != LITRYN_OK || held ? r
                : i + 1 == pb->depth && k->spelled[1]
                    ? litryn_general_open_scope(c, s, k->spelled[1], true, bytes)
                : none ? litryn_general_open_scope(c, s, NULL, false, bytes)
                       : litryn_general_reopen_scope(c, s, b, bytes);
        }
    }
    if (h[1].kind != HALF_MARKER)
    {
        r = r == LITRYN_OK ? objects_kept(c, before, bytes) : r;
        rest = bytes->length - e.offset;
    }
    if (h[1].kind == HALF_NOTES)
    {
        /* On an empty line below comments the caret is that line's. */
        span below;
        litryn_general_notes_alone(c, h[1].at, pb->at[h[1].depth - 1].close_start, &below);
        rest += below.start < below.end ? below.end - h[1].at : 0;
        k->kind = LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START;
    }
    else if (h[1].kind != HALF_MARKER && !typed && pb->at[h[1].depth - 1].kind != SCOPE_LITERAL &&
             pb->at[h[1].depth - 1].kind != SCOPE_VERBATIM)
    {
        /* Before the words, for Source too, which is told where the caret stands. */
        const span gone = k->ending_past;
        rest += words_start(c, e.end) - e.end;
        rest -= gone.start < gone.end ? gone.end - (e.end > gone.start ? e.end : gone.start) : 0;
    }
    e.length = bytes->length - e.offset;
    k->edits[k->count++] = e;
    k->caret = e.start + rest;
    if (r == LITRYN_OK && unit && unit->caption)
    {
        /* The closers of the caption and of its figure where they stood. */
        const planned_edit closers = {litryn_general_closer_line(c, unit), unit[-1].end,
                                      bytes->length, 0};
        k->edits[k->count++] = closers;
    }
    return r;
}

/* The caret *at in text, moved out of the inline commands, `level` scopes deep or more, that leave
 * only blanks on a side of it, and the code that leaves nothing there: they stay whole on the
 * other. *depth is how deep it stands. */
static void caret_past(const general_context *c, const scope_path *path, size_t level, size_t *at,
                       size_t *depth)
{
    for (int side = 0; side < 2; ++side)
    {
        const size_t from = *at;
        for (const scope *s = &path->at[*depth - 1];
             *depth > level && ((s->kind == SCOPE_INLINE && !s->literal &&
                                 (side ? blank_between(c, s->open_end, *at)
                                       : blank_between(c, *at, s->close_start))) ||
                                code_past(c, s, !side, *at));
             --s)
        {
            *at = side ? s->start : s->end;
            --*depth;
        }
        if (*at != from)
        {
            return;
        }
    }
}

/* A caret beside a line ending of its text, which is a space there and stays one for a join: the
 * break stands after it, before the indentation of the line it begins. Where scopes part, a space
 * ends the first half in its place, but by a comment, whose line it ends or begins. Beside one the
 * text's paragraph parts in its place. One after objects that take no room, where the second half
 * would begin with them and it would show nothing, moves before them; before a heading's rest,
 * which those objects do not begin, so do spaces. */
static void line_parted(paragraph_break *k, const scope_path *path, break_half h[2])
{
    const general_context *const c = k->c;
    const size_t from = litryn_general_blank_start(c, h[0].at);
    const size_t to = litryn_general_blank_end(c, h[0].at);
    size_t comment[2];
    bool line = false;
    for (size_t at = from; at < to && !line; ++at)
    {
        line = line_ends(c, at);
    }
    const bool noted = (from && litryn_general_comment_at(c, from - 1, comment)) ||
                       litryn_general_comment_at(c, to, comment);
    const bool parts = h[0].depth > k->level;
    if (path->at[h[0].depth - 1].literal)
    {
        return;
    }
    if (line && !(parts && noted))
    {
        k->spaced = parts;
        h[0].at = parts || noted ? from : line_start(c, to);
        h[1].at = parts || noted ? to : h[0].at;
    }
    else if (!line)
    {
        size_t past = h[0].at;
        for (size_t next = past_unshown(c, past, false); next > past;
             next = past_unshown(c, past, false))
        {
            past = next;
        }
        const size_t text = litryn_general_blank_end(c, past);
        const bool heading = parts && path->at[k->level].single && past < text;
        if (past > h[0].at && (line_ends(c, past) || heading) &&
            !litryn_general_comment_at(c, text, comment))
        {
            k->spaced = parts;
            k->lined = !parts;
            k->ending_past = (span){past, text};
        }
    }
}

/* Enter in a text that holds nothing, objects standing free aside: two empty paragraphs go where
 * its first words would, at `at`, the caret in the second. */
static litryn_result break_vacant(paragraph_break *k, size_t at)
{
    static const char marker[] = "\\blankline" LITRYN_EDIT_NAME_END;
    const general_context *const c = k->c;
    char *indent = NULL;
    size_t width = 0;
    bool blank_line = false;
    litryn_vector both = {0};
    litryn_result r = litryn_vector_init(&both, c->allocator, 1, 1);
    r = r == LITRYN_OK ? litryn_form_line_indent(c->source, c->revision, c->allocator, at, &indent,
                                                 &width, &blank_line)
                       : r;
    r = r == LITRYN_OK ? append(&both, marker, sizeof(marker) - 1) : r;
    r = r == LITRYN_OK ? append(&both, k->g->ending, strlen(k->g->ending)) : r;
    r = r == LITRYN_OK ? append(&both, k->g->ending, strlen(k->g->ending)) : r;
    r = r == LITRYN_OK && width ? append(&both, indent, width) : r;
    litryn_form_indent_release(c->allocator, indent, width);
    const size_t second = both.length;
    r = r == LITRYN_OK ? append(&both, marker, sizeof(marker) - 1) : r;
    planned_edit e = {at, at, k->g->bytes.length, 0};
    size_t lead = 0;
    r = r == LITRYN_OK ? litryn_form_line(c->source, c->revision, c->allocator, at, at, false,
                                          both.data, both.length, &k->g->bytes, &lead)
                       : r;
    r = r == LITRYN_OK ? litryn_general_written(k->g, lead, lead + both.length) : r;
    litryn_vector_destroy(&both);
    e.length = k->g->bytes.length - e.offset;
    k->edits[k->count++] = e;
    k->caret = at + lead - e.offset + second;
    k->kind = LITRYN_AUTHORED_EDIT_POST_BLANKLINE;
    return r;
}

/* Whether a call that is no part of a text ends at the place `at` of the body `id`, or, `after`,
 * starts there: displayed maths, whose line takes a caret at both its edges. */
static bool call_beside(const general_context *c, size_t id, size_t at, bool after)
{
    const part_walk w = litryn_general_part_beside(c, id, at, after);
    return w.id != LITRYN_SYNTAX_NONE && w.info.kind == LITRYN_SYNTAX_CONSTRUCT &&
           litryn_general_paragraph_stop(c, w.id, &w.info) && !marker_at(c, w.id, &w.info) &&
           (after ? w.info.start : w.info.start + w.info.length) == at;
}

litryn_result litryn_general_plan_break(paragraph_break *k, size_t a, size_t b, size_t a_blocks,
                                        size_t b_blocks)
{
    const general_context *const c = k->c;
    const scope_path *const pa = k->paths[0];
    const scope_path *const pb = k->paths[1];
    const bool marker = k->marker;
    const bool caret = a == b || marker;
    const scope *const in = &pa->at[pa->depth - 1];
    litryn_result r = LITRYN_OK;
    const size_t first = before_free(c, a);
    if (a == b && !in->literal && !in->single && !in->title && !in->caption && !in->item &&
        blank_between(c, a, in->close_start) &&
        (blank_between(c, in->open_end, first) ||
         (first < a && litryn_general_noted_end(c, in->open_end, first) == first)))
    {
        bool own = false;
        r = litryn_general_vacant_line(c, in, a, true, &a, &own);
        if (r != LITRYN_OK || own)
        {
            return r == LITRYN_OK ? break_vacant(k, a) : r;
        }
        b = a;
    }
    break_half h[2] = {{.at = marker ? b : a, .depth = pa->depth, .bare = marker, .held = marker},
                       {.at = b, .depth = pb->depth, .bare = marker}};
    if (!marker)
    {
        half_read(c, pa, false, &h[0]);
        half_read(c, pb, true, &h[1]);
    }
    if (a == b && h[1].bare && !in->literal)
    {
        /* At displayed maths' edge the caret is of its line: at the end of that, or its start. */
        size_t text = a;
        for (unsigned char x = 0; byte_at(c, text, &x) && (x == ' ' || x == '\t');)
        {
            ++text;
        }
        const bool ends = h[0].bare && call_beside(c, in->body, a, false);
        const bool starts = !ends && (h[0].bare || !on_line(c, in, a, false)) &&
                            call_beside(c, in->body, text, true);
        a = b = starts ? text : a;
        h[0] = starts ? (break_half){.at = a, .depth = pa->depth} : h[0];
        h[0].bare = starts || (h[0].bare && !ends);
        h[1].bare = !starts;
    }
    k->level = k->common;
    size_t markers = 0;
    if (caret && h[0].bare && h[1].bare && h[1].depth > 2 && pa->at[h[1].depth - 1].item &&
        item_bare(c, pa->at[h[1].depth - 1].body, &markers))
    {
        return break_list(k, &pa->at[h[1].depth - 2], &pa->at[h[1].depth - 1], a);
    }
    /* The heading, the caption or the item the break parts: one that holds both ends in its own
     * text, or whose text goes whole. A heading's rest stays in the item it stands in. A title or
     * an author is left at an end of its text. */
    const bool own =
        (a_blocks == k->common && b_blocks == k->common) ||
        (blank_past(c, pa, k->common - 1, a, false) && blank_past(c, pb, k->common - 1, b, true));
    const scope *unit = NULL;
    for (const scope *s = &pa->at[k->level - 1]; !marker && k->level > 1; --s)
    {
        const bool left =
            s->title && ((h[1].bare && blank_between(c, h[1].at, s->close_start)) ||
                         (h[0].bare && !h[1].bare && blank_between(c, s->open_end, h[0].at)));
        if (s->kind != SCOPE_INLINE && s->kind != SCOPE_LITERAL && !s->single && !left &&
            !(s->item && own && !unit))
        {
            break;
        }
        unit = s->single || s->item || left ? s : unit;
        --k->level;
    }
    const scope *const caption =
        k->level > 2 && pa->at[k->level - 1].caption ? &pa->at[k->level - 1] : NULL;
    span notes;
    if (caption)
    {
        const scope *const figure = caption - 1;
        size_t past = 0;
        if ((figure->kind != SCOPE_BLOCK && figure->kind != SCOPE_TABLE) ||
            !litryn_general_notes_alone(c, caption->end, figure->close_start, &notes) ||
            (h[0].bare && !h[1].bare && words_start(c, caption->open_end) >= a &&
             object_from(c, caption->open_end, a, &past) == a))
        {
            return LITRYN_OK; /* No paragraph stands between a caption and its picture. */
        }
        if (h[0].bare && !h[1].bare)
        {
            h[0] = (break_half){.at = a, .depth = pa->depth}; /* What shows nothing stays in it. */
        }
        unit = caption;
        k->level -= 2;
    }
    /* A half that shows nothing leaves its heading, its caption or its item whole on the other. */
    const size_t inner = unit ? (size_t)(unit - pa->at) + 1 : 0;
    const bool after =
        unit && h[1].bare && h[1].depth == inner &&
        (!unit->item || litryn_general_notes_alone(c, h[1].at, unit->close_start, &notes));
    if (after || (unit && h[0].bare && h[0].depth == inner && !h[1].bare &&
                  (!unit->item || litryn_general_notes_alone(c, unit->open_end, h[0].at, &notes))))
    {
        /* Of what shows nothing beside the selection a space, a line break or an object stays. */
        const bool alone = !caret && ((h[0].bare && h[0].stays) || (h[1].bare && h[1].stays));
        /* The inline commands round both ends stay with it but for those it loses all text of. */
        size_t ends[2] = {a, b};
        const size_t left[2] = {cut_past(c, pa, inner, false, &ends[0]),
                                cut_past(c, pb, inner, true, &ends[1])};
        const size_t gone = left[0] > left[1] ? left[0] : left[1];
        const size_t least = !alone ? inner : gone < k->common ? gone : k->common;
        size_t place = after ? unit->end : unit->start;
        place = after && unit->caption ? unit[-1].end : place;
        k->level = after ? k->level : inner - 1;
        if (caret)
        {
            h[0].at = h[1].at = after ? h[1].at : a; /* Nothing is parted. */
            h[0].depth = h[1].depth = inner;
        }
        for (size_t i = 0; i < 2 && !caret; ++i)
        {
            if (alone || !h[i].bare)
            {
                h[i].at = i ? b : a;
                h[i].depth = cut_past(c, k->paths[i], least, i != 0, &h[i].at);
            }
        }
        return break_beside(k, unit, place, after, h);
    }
    /* A caret at its paragraph's end parts what follows from it there, one at the start what stands
     * before. */
    if (caret && h[1].bare)
    {
        const bool vacant = h[0].bare && !h[0].held && !h[1].held;
        h[0] = (break_half){
            .kind = vacant ? HALF_MARKER : HALF_TEXT, .at = h[1].at, .depth = h[1].depth};
        half_left(c, pb, k->level, true, false, &h[1]);
    }
    else if (caret && h[0].bare)
    {
        h[1].at = h[0].at;
        h[1].depth = h[0].depth;
        half_left(c, pa, k->level, false, false, &h[0]);
        h[1].depth =
            h[1].depth == pa->depth ? cut_past(c, pa, k->level, true, &h[1].at) : h[1].depth;
    }
    else if (caret)
    {
        caret_past(c, pa, k->level, &h[0].at, &h[0].depth);
        h[1].at = h[0].at;
        h[1].depth = h[0].depth;
        line_parted(k, pa, h);
    }
    else
    {
        for (size_t i = 0; i < 2; ++i)
        {
            if (h[i].bare)
            {
                half_left(c, k->paths[i], k->level, i != 0, false, &h[i]);
            }
            else
            {
                h[i].depth = cut_past(c, k->paths[i], k->level, i != 0, &h[i].at);
            }
        }
    }
    if (h[0].kind == HALF_TEXT)
    {
        /* Text with nothing more on the line after a comment's ends with that comment. */
        size_t comment[2];
        const size_t noted = noted_text(c, h[0].at);
        if (noted && noted < h[0].at && litryn_general_comment_at(c, noted - 1, comment))
        {
            h[0].kind = h[0].depth > k->level ? HALF_NOTES : HALF_TEXT;
            h[0].at = noted;
        }
    }
    const bool starts = caret && h[0].bare && !h[1].bare;
    k->ending_past = caption ? (span){0, 0} : k->ending_past;
    k->lined = k->lined && !caption;
    r = break_between(k, unit, a, b, h, 0);
    if (r == LITRYN_OK && k->ending_past.start < k->ending_past.end)
    {
        const size_t from = k->edits[k->count - 1].end;
        k->edits[k->count++] =
            (planned_edit){from > k->ending_past.start ? from : k->ending_past.start,
                           k->ending_past.end, k->g->bytes.length, 0};
    }
    if (starts && k->count && a >= k->edits[0].end)
    {
        k->caret = a + k->edits[0].length - (k->edits[0].end - k->edits[0].start);
    }
    return r;
}

litryn_result litryn_general_plan_apart(paragraph_break *k, size_t a, size_t b,
                                        const unsigned char *text, size_t length)
{
    const general_context *const c = k->c;
    const scope_path *const pa = k->paths[0];
    litryn_vector *const bytes = &k->g->bytes;
    break_half h[2] = {{.at = a, .depth = pa->depth}, {.at = b, .depth = k->paths[1]->depth}};
    k->level = k->common;
    half_read(c, k->paths[1], true, &h[1]);
    /* Where a block starts a line no paragraph ends, nor between the items of a list. */
    const scope *const s = &k->paths[1]->at[k->paths[1]->depth - 1];
    const part_walk block = litryn_general_part_beside(c, s->body, b, true);
    if (h[1].bare && !holds_items(c, s) &&
        !(block.id != LITRYN_SYNTAX_NONE && block.info.start == b && !on_line(c, s, b, false) &&
          litryn_general_paragraph_stop(c, block.id, &block.info)))
    {
        half_left(c, k->paths[1], k->level, true, true, &h[1]);
    }
    const size_t from = bytes->length;
    litryn_result r = LITRYN_OK;
    if (length)
    {
        r = pa->at[pa->depth - 1].literal
                ? append(bytes, text, length)
                : litryn_general_append_typed(k->g, text, length, c->hides && c->hides[0], true,
                                              pa->at[pa->depth - 1].kind == SCOPE_ROW);
    }
    const size_t typed = bytes->length - from;
    r = r == LITRYN_OK ? break_between(k, NULL, a, b, h, typed) : r;
    k->caret = a + typed;
    k->affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
    k->kind = LITRYN_AUTHORED_EDIT_POST_TEXT;
    return r;
}

/* How many of the scopes of `path` the item is in that its place stands in, with the item itself:
 * 0 for none. */
static size_t item_level(const scope_path *path)
{
    size_t level = path->overflow ? 0 : path->depth;
    while (level && !path->at[level - 1].item)
    {
        --level;
    }
    return level > 2 ? level : 0;
}

/* Whether nothing shows before the place `at` of `path` in its item: it starts the item's words,
 * out of the inline commands and the paragraph's own blocks round them. An empty paragraph before
 * more that the item holds is a paragraph of its own. */
static bool starts_item(const general_context *c, const scope_path *path, size_t at)
{
    for (size_t i = path->depth; i > 0; --i)
    {
        const scope *const s = &path->at[i - 1];
        const size_t words = words_start(c, s->open_end);
        size_t past = words;
        size_t markers = 0;
        if (litryn_general_past_marker(c, words, &past) != LITRYN_OK || past < at ||
            (past > words && !item_bare(c, s->body, &markers)))
        {
            return false;
        }
        if (s->item)
        {
            return true;
        }
        if (s->kind != SCOPE_INLINE && s->kind != SCOPE_LITERAL && s->kind != SCOPE_VERBATIM &&
            !s->flow)
        {
            return false;
        }
        at = s->start;
    }
    return false;
}

/* A list that items leave, the first and the last of them each at a place in it. */
typedef struct left_list
{
    size_t node, first, last;
} left_list;

/* items_leave for the items of one list, planned with others: the caret is that of the first. */
static litryn_result list_leaves(paragraph_break *k, const left_list *left, litryn_vector *edits)
{
    scope_path path;
    scope_path end;
    litryn_result r = litryn_general_path_of(k->c, left->first, &path);
    r = r == LITRYN_OK ? litryn_general_path_of(k->c, left->last, &end) : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    const size_t level = item_level(&path);
    k->paths[0] = &path;
    return items_leave(k, &path.at[level - 2], &path.at[level - 1], &end.at[item_level(&end) - 1],
                       left->first, edits);
}

static int by_place(const void *a, const void *b)
{
    const planned_edit *const x = a;
    const planned_edit *const y = b;
    return x->start != y->start ? (x->start > y->start) - (x->start < y->start)
                                : (x->end > y->end) - (x->end < y->end);
}

litryn_result litryn_general_edit_leave_plan(litryn_allocator allocator,
                                             const litryn_source *source, litryn_u64 revision,
                                             const litryn_syntax_tree *syntax, const size_t *places,
                                             size_t count, bool starts,
                                             litryn_authored_edit_line_ending ending,
                                             litryn_general_edit **out)
{
    if (!out || !source || !syntax || !places || !count || ending > LITRYN_AUTHORED_EDIT_LINE_CR ||
        places[count - 1] > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = NULL;
    if (litryn_source_revision(source) != revision ||
        litryn_syntax_tree_source_revision(syntax) != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    litryn_general_edit *g = NULL;
    litryn_vector edits = {0};
    litryn_result r = litryn_general_create(allocator, source, revision, ending, &g);
    r = r == LITRYN_OK
            ? litryn_vector_init(&edits, allocator, sizeof(planned_edit), _Alignof(planned_edit))
            : r;
    const general_context c = {.allocator = allocator,
                               .source = source,
                               .revision = revision,
                               .syntax = syntax,
                               .length = litryn_source_length(source)};
    paragraph_break k = {.c = &c, .g = g, .undone = !starts};
    /* The lists round a place, each after the one it is in. */
    left_list open[GENERAL_DEPTH];
    size_t depth = 0;
    bool planned = true;
    for (size_t i = 0; r == LITRYN_OK && planned && i <= count; ++i)
    {
        scope_path path = {.depth = 0};
        r = i < count ? litryn_general_path_of(&c, places[i], &path) : r;
        const size_t level = r == LITRYN_OK ? item_level(&path) : 0;
        const size_t list = level ? path.at[level - 2].node : LITRYN_SYNTAX_NONE;
        planned = i == count || (level && (!starts || starts_item(&c, &path, places[i])));
        for (bool within = false; r == LITRYN_OK && planned && depth && !within; depth -= !within)
        {
            for (size_t s = 0; s < path.depth && !within; ++s)
            {
                within = path.at[s].node == open[depth - 1].node;
            }
            r = within ? r : list_leaves(&k, &open[depth - 1], &edits);
        }
        if (i < count && planned && depth && open[depth - 1].node == list)
        {
            open[depth - 1].last = places[i];
        }
        else if (i < count && planned)
        {
            open[depth++] = (left_list){list, places[i], places[i]};
        }
    }
    if (r == LITRYN_OK && planned)
    {
        qsort(edits.data, edits.length, sizeof(planned_edit), by_place);
        r = litryn_general_commit(&c, edits.data, edits.length, k.caret,
                                  LITRYN_AUTHORED_EDIT_BEFORE_NEXT, k.kind, g, &planned);
    }
    litryn_vector_destroy(&edits);
    if (r != LITRYN_OK || !planned)
    {
        litryn_general_edit_destroy(g);
        return r;
    }
    *out = g;
    return LITRYN_OK;
}
