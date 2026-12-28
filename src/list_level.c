#include "list_level.h"
#include "edit_general_internal.h"
#include "semantic_index.h"
#include "source_form.h"

#define TRY(call) \
    do \
    { \
        const litryn_result tried = (call); \
        if (tried != LITRYN_OK) \
        { \
            return tried; \
        } \
    } while (0)

typedef struct planner
{
    general_context c;
    litryn_general_edit *g; /* What its edits write, in its bytes. */
    litryn_source_change *out;
    bool compact;
} planner;

/* Items after one another in one list that move together. */
typedef struct run
{
    scope_path path; /* Of the first, which is its at[level - 1], */
    size_t level;
    scope last;
} run;

/* The spaces and tabs a line starts with: those of the source, and spaces after them. */
typedef struct inset
{
    span blanks;
    size_t more;
} inset;

static litryn_result inset_put(planner *p, inset in)
{
    TRY(append_source(&p->c, &p->g->bytes, in.blanks.start, in.blanks.end));
    return append(&p->g->bytes, "    ", in.more);
}

/* A line ending, and the start of the next line. */
static litryn_result line_put(planner *p, inset in)
{
    TRY(append(&p->g->bytes, p->g->ending, strlen(p->g->ending)));
    return inset_put(p, in);
}

static litryn_result text_put(planner *p, const char *text)
{
    return append(&p->g->bytes, text, strlen(text));
}

/* [start, end) replaced by what the plan wrote from its byte `from` on. */
static litryn_result put(planner *p, size_t start, size_t end, size_t from)
{
    return litryn_source_change_put(p->out, start, end, (const char *)p->g->bytes.data + from,
                                    p->g->bytes.length - from);
}

static bool starts_line(const general_context *c, size_t at)
{
    const size_t line = line_start(c, at);
    return !line || litryn_general_ending_start(c, line) < line;
}

/* Where the line that holds `at` starts, `from` for one that starts before that. */
static size_t line_begin(const general_context *c, size_t from, size_t at)
{
    unsigned char x = 0;
    while (at > from && byte_at(c, at - 1, &x) && x != '\n' && x != '\r')
    {
        --at;
    }
    return at;
}

/* The spaces and tabs that start the line on which what stands at `at`, in the innermost of the
 * first `level` scopes of `path`, goes on: that line may start outside that scope. */
static span line_of(const general_context *c, const scope_path *path, size_t level, size_t at)
{
    while (level > 1 &&
           line_begin(c, path->at[level - 1].open_end, at) == path->at[level - 1].open_end)
    {
        at = path->at[--level].start;
    }
    return litryn_general_level_indent(c, path, level, at);
}

/* Past the spaces and tabs at `at`. */
static size_t skip_spaces(const general_context *c, size_t at)
{
    unsigned char x = 0;
    while (byte_at(c, at, &x) && (x == ' ' || x == '\t'))
    {
        ++at;
    }
    return at;
}

/* Whether a comment ends right before `at`: nothing but a line ending may follow it there. */
static bool noted_before(const general_context *c, size_t at)
{
    size_t comment[2];
    return at && litryn_general_comment_at(c, at - 1, comment);
}

/* As noted_before, as the plan leaves what stands before `at`. */
static bool noted_there(const planner *p, size_t at)
{
    const litryn_source_edit *const last = p->out->edits.data;
    const size_t count = p->out->edits.length;
    const bool here = count && last[count - 1].start + last[count - 1].delete_length == at &&
                      last[count - 1].insert_length;
    return here ? litryn_general_ends_noted(p->g) : noted_before(&p->c, at);
}

/* Past the comment behind `at` on its line, `at` for none. */
static size_t noted_past(const general_context *c, size_t at)
{
    size_t comment[2];
    return litryn_general_comment_behind(c, at, comment) ? comment[1] : at;
}

/* Where the closer of `s` starts with the line it stands on, or with the spaces before it. */
static size_t closer(const general_context *c, const scope *s)
{
    const size_t line = litryn_general_closer_line(c, s);
    return line < s->close_start ? line : line_start(c, line);
}

/* [from, to) goes, but not its comments: each stays on its line, or gets one of its own where the
 * one before it would have it. */
static litryn_result taken(planner *p, size_t from, size_t to)
{
    const general_context *const c = &p->c;
    size_t comment[2];
    bool ended = noted_before(c, from);
    while (from < to && litryn_general_comment_in(c, 0, from, to, comment))
    {
        const size_t blanks = line_start(c, comment[0]);
        const size_t line = litryn_general_ending_start(c, blanks);
        const size_t at = p->g->bytes.length;
        if (line < blanks && line >= from)
        {
            TRY(put(p, from, line, at));
        }
        else if (ended)
        {
            const size_t start = line_begin(c, from, blanks);
            TRY(line_put(p, (inset){{start, skip_spaces(c, start)}, 0}));
            TRY(put(p, from, comment[0], at));
        }
        else
        {
            TRY(put(p, from, blanks, at));
        }
        from = comment[1];
        ended = true;
    }
    return put(p, from, to, p->g->bytes.length);
}

/* What moves first, at `first`, stands after `from` as its new neighbours do: on a line of its own,
 * `in` far in, blank lines before it staying there, or, not `lines`, on one line with that at
 * `beside`, as far from what is before it. */
static litryn_result gap_put(planner *p, size_t from, size_t first, bool lines, size_t beside,
                             inset in)
{
    const general_context *const c = &p->c;
    const size_t at = p->g->bytes.length;
    const size_t blanks = line_start(c, first);
    const bool own = blanks > from && starts_line(c, first);
    if (lines)
    {
        TRY(own ? inset_put(p, in) : line_put(p, in));
        return put(p, own || blanks > from ? blanks : from, first, at);
    }
    const size_t start = litryn_general_blank_start(c, first);
    if (!own || noted_before(c, start))
    {
        return LITRYN_OK;
    }
    TRY(append_source(c, &p->g->bytes, line_start(c, beside), beside));
    return put(p, start > from ? start : from, first, at);
}

/* The lines that start in [first, end), as far in as `was` or farther, go as far in as `now`. */
static litryn_result lines_put(planner *p, size_t first, size_t end, span was, inset now)
{
    const size_t at = p->g->bytes.length;
    const size_t width = was.end - was.start;
    TRY(inset_put(p, now));
    const char *const blanks = (const char *)p->g->bytes.data + at;
    const size_t length = p->g->bytes.length - at;
    size_t kept = 0;
    unsigned char x = 0;
    while (kept < width && kept < length && byte_at(&p->c, was.start + kept, &x) &&
           x == (unsigned char)blanks[kept])
    {
        ++kept;
    }
    const litryn_form_lines lines = {.from = first,
                                     .until = end,
                                     .was = was.start,
                                     .width = width,
                                     .kept = kept,
                                     .put = blanks + kept,
                                     .put_length = length - kept};
    return kept < width || kept < length ? litryn_source_change_move(p->out, lines) : LITRYN_OK;
}

/* The first of what moves with the item at `first`: the comments on the lines above it, from
 * `from` on, are its. */
static size_t led(const general_context *c, size_t from, size_t first)
{
    size_t comment[2];
    return litryn_general_comment_in(c, 0, from, first, comment) ? comment[0] : first;
}

static bool closed(const scope *s)
{
    return s->close_start < s->end;
}

/* The list `s` ends with, nothing shown after it. */
static bool ends_in_list(const general_context *c, const scope *s, scope *list)
{
    span part;
    return litryn_general_list_part(c, s, s->close_start, false, &part, list) &&
           list->kind == SCOPE_BLOCK && litryn_general_holds_items(c, list);
}

/* An item that shows nothing, a list to follow in it, is given the empty paragraph it stands for:
 * its marker would stand on the list's first line. `end` is where what it holds ends. */
static litryn_result marked(planner *p, const scope *item, size_t end, inset in)
{
    size_t markers = 0;
    if (!litryn_general_item_bare(&p->c, item->body, &markers) || markers)
    {
        return LITRYN_OK;
    }
    TRY(end > item->open_end ? line_put(p, in) : LITRYN_OK);
    return text_put(p, "\\blankline");
}

/* Before the blanks that end what `s` holds. */
static size_t held_end(const general_context *c, const scope *s)
{
    const size_t end = litryn_general_blank_start(c, s->close_start);
    return end > s->open_end ? end : s->open_end;
}

/* The options of the command `id`, empty for none. */
static span options_of(const general_context *c, size_t id)
{
    litryn_syntax_node_info info;
    for (size_t part = first_child(c, id); part != LITRYN_SYNTAX_NONE; part = next_sibling(c, part))
    {
        if (node(c, part, &info) == LITRYN_OK && info.kind == LITRYN_SYNTAX_ARGUMENTS)
        {
            return (span){info.start, info.start + info.length};
        }
    }
    return (span){0, 0};
}

/* A list opened with the kind of `list` alone. */
static litryn_result kind_opened(planner *p, const scope *list)
{
    const general_context *const c = &p->c;
    const size_t kind = litryn_general_option_value(c, list->node, "kind");
    litryn_syntax_node_info value;
    TRY(text_put(p, "\\list"));
    if (kind != LITRYN_SYNTAX_NONE && node(c, kind, &value) == LITRYN_OK)
    {
        const span options = options_of(c, list->node);
        const litryn_authored_origin written = {.start = options.start,
                                                .length = options.end - options.start};
        TRY(text_put(p, "(kind"));
        TRY(text_put(p, litryn_form_colon(
                            litryn_form_compact(c->source, c->revision, written, p->compact))));
        TRY(append_source(c, &p->g->bytes, value.start, value.start + value.length));
        TRY(text_put(p, ")"));
    }
    return text_put(p, "{");
}

/* What the plan wrote from `from` on, at `at`, or past the comment there on its line where it
 * begins with a line ending. */
static litryn_result put_behind(planner *p, size_t at, size_t from)
{
    const unsigned char *const bytes = p->g->bytes.data;
    const bool line = p->g->bytes.length > from && (bytes[from] == '\n' || bytes[from] == '\r');
    at = line ? noted_past(&p->c, at) : at;
    return put(p, at, at, from);
}

/* The items go into the one before them, to the end of the list that ends it or into one of their
 * list's kind there, on lines of its own. */
static litryn_result run_in(planner *p, const run *r)
{
    const general_context *const c = &p->c;
    const scope *const list = &r->path.at[r->level - 2];
    const size_t first = r->path.at[r->level - 1].start;
    const span was = line_of(c, &r->path, r->level - 1, first);
    const inset outer = {was, 0};
    const inset inner = {was, 2};
    inset deeper = {was, 4};
    bool lines = true;
    scope above;
    scope nested;
    span part;
    (void)litryn_general_list_part(c, list, first, false, &part, &above);
    const bool joins = ends_in_list(c, &above, &nested);
    const size_t past = noted_past(c, above.end);
    if (joins)
    {
        scope beside;
        scope_path path;
        TRY(taken(p, closer(c, &nested), past));
        if (litryn_general_list_part(c, &nested, nested.close_start, false, &part, &beside))
        {
            lines = starts_line(c, part.start);
            TRY(litryn_general_path_of(c, part.start, &path));
            deeper = (inset){line_of(c, &path, path.depth, part.start), 0};
        }
    }
    else
    {
        const size_t from = p->g->bytes.length;
        const size_t end = held_end(c, &above);
        TRY(marked(p, &above, end, inner));
        TRY(line_put(p, inner));
        TRY(kind_opened(p, list));
        TRY(put(p, end, above.end, from));
    }
    const size_t lead = led(c, past, first);
    const size_t gap = p->g->bytes.length;
    if (joins)
    {
        TRY(gap_put(p, past, lead, lines, part.start, deeper));
    }
    else
    {
        TRY(line_put(p, deeper));
        TRY(put(p, past, lead, gap));
    }
    TRY(lines_put(p, lead, r->last.end, was, deeper));
    const size_t from = p->g->bytes.length;
    if (joins)
    {
        TRY(append_source(c, &p->g->bytes, closer(c, &nested), nested.end));
        TRY(append_source(c, &p->g->bytes, closer(c, &above), above.end));
    }
    else
    {
        TRY(line_put(p, inner));
        TRY(text_put(p, "}"));
        TRY(line_put(p, outer));
        TRY(text_put(p, "}"));
    }
    return put_behind(p, r->last.end, from);
}

/* Whether the items after `owner` in its list, or it with none after it, stand on lines of their
 * own. */
static bool on_lines(const general_context *c, const scope *list, const scope *owner)
{
    scope beside;
    span part;
    return starts_line(c, owner->start) ||
           (litryn_general_list_part(c, list, owner->end, true, &part, &beside) &&
            starts_line(c, part.start));
}

/* What ends before the items that go out of the list `list` in `owner`: *past is where what stands
 * between that and them begins, SIZE_MAX where they take the place of `owner`. */
static litryn_result out_head(planner *p, const scope *list, size_t first, span to, size_t *past)
{
    const general_context *const c = &p->c;
    const scope *const owner = list - 1;
    const size_t from = p->g->bytes.length;
    scope beside;
    span part;
    if (litryn_general_list_part(c, list, first, false, &part, &beside))
    {
        TRY(append_source(c, &p->g->bytes, closer(c, list), list->end));
        TRY(append_source(c, &p->g->bytes, closer(c, owner), owner->end));
        *past = noted_past(c, part.end);
        return put_behind(p, part.end, from);
    }
    size_t end = litryn_general_blank_start(c, list->start);
    if (litryn_general_list_part(c, owner, list->start, false, &part, &beside))
    {
        size_t marker = part.start;
        size_t comment[2];
        TRY(litryn_general_past_marker(c, part.start, &marker));
        /* An empty paragraph's marker is all it holds: its braces alone say so. */
        end = marker > part.start && !litryn_general_comment_in(c, 0, marker, end, comment) &&
                      !litryn_general_list_part(c, owner, part.start, false, &part, &beside)
                  ? litryn_general_blank_start(c, part.start)
                  : end;
    }
    else if (options_of(c, owner->node).end == 0)
    {
        span indent = to;
        *past = SIZE_MAX;
        TRY(litryn_general_write_notes(c, p->g, owner - 1, owner->start, first, &indent,
                                       NOTES_ABOVE));
        return put(p, owner->start, first, from);
    }
    end = end > owner->open_end ? end : owner->open_end;
    if (noted_there(p, end) && litryn_general_closer_line(c, owner) == owner->close_start)
    {
        TRY(line_put(p, (inset){to, 0}));
        TRY(text_put(p, "}"));
    }
    else if (noted_there(p, end))
    {
        TRY(append_source(c, &p->g->bytes, closer(c, owner), owner->end));
    }
    else
    {
        TRY(litryn_general_close_scope(c, owner, NULL, end, false, &p->g->bytes));
    }
    *past = noted_past(c, list->open_end);
    return put(p, end, list->open_end, from);
}

/* Whether two calls are written with the same header. */
static bool headed_alike(const general_context *c, const scope *a, const scope *b)
{
    bool same = a->open_end - a->start == b->open_end - b->start;
    unsigned char x = 0;
    unsigned char y = 0;
    for (size_t i = 0; same && i < a->open_end - a->start; ++i)
    {
        same = byte_at(c, a->start + i, &x) && byte_at(c, b->start + i, &y) && x == y;
    }
    return same;
}

/* What follows the item `last` in `list` goes on in a list of that item's own: it opens where that
 * item closed, as `list` stands in the item it is in, or is the list that item ends with. */
static litryn_result rest_held(planner *p, const scope *list, const scope *last, span to)
{
    const general_context *const c = &p->c;
    const inset inner = {to, 2};
    scope nested;
    if (ends_in_list(c, last, &nested) && headed_alike(c, &nested, list))
    {
        return taken(p, closer(c, &nested), noted_past(c, last->end));
    }
    const size_t from = p->g->bytes.length;
    const size_t end = held_end(c, last);
    const size_t blanks = litryn_general_blank_start(c, list->start);
    const bool line =
        litryn_general_ending_start(c, line_start(c, list->start)) < line_start(c, list->start);
    TRY(marked(p, last, end, inner));
    if (blanks > list[-1].open_end && blanks < list->start && (line || !noted_before(c, end)))
    {
        TRY(append_source(c, &p->g->bytes, blanks, list->start));
    }
    else if (noted_before(c, end) || litryn_general_opener_line(c, list) > list->open_end)
    {
        TRY(line_put(p, inner));
    }
    else
    {
        TRY(text_put(p, " "));
    }
    TRY(append_source(c, &p->g->bytes, list->start, list->open_end));
    return put(p, end, last->end, from);
}

/* What stands behind `list`, at `next`, goes on in the item `last`, the last of the list: it stands
 * a paragraph apart from that item's text. */
static litryn_result text_held(planner *p, const run *r, const scope *list, size_t next,
                               const scope *beside)
{
    const general_context *const c = &p->c;
    const size_t from = p->g->bytes.length;
    const size_t start = closer(c, &r->last);
    size_t end = list->end;
    unsigned endings = 0;
    size_t blanks = end;
    span indent = line_of(c, &r->path, r->level - 2, list->start);
    scope ends;
    span part;
    TRY(marked(p, &r->last, start, (inset){indent, 0}));
    TRY(litryn_general_write_notes(c, p->g, &r->last, r->last.end, list->close_start, &indent,
                                   NOTES_BELOW));
    TRY(litryn_form_blanks(c->source, c->revision, end, 1, next, &blanks, &endings));
    const bool blocks =
        beside->kind != SCOPE_INLINE ||
        (litryn_general_list_part(c, &r->last, r->last.close_start, false, &part, &ends) &&
         ends.kind != SCOPE_INLINE);
    if (!endings && (!blocks || litryn_general_ends_noted(p->g)))
    {
        TRY(line_put(p, (inset){{0, 0}, 0}));
        end = blanks;
        TRY(blocks ? LITRYN_OK : line_put(p, (inset){{0, 0}, 0}));
        TRY(inset_put(p, (inset){indent, 0}));
    }
    else if (endings == 1 && !blocks)
    {
        TRY(line_put(p, (inset){{0, 0}, 0}));
    }
    return put(p, start, end, from);
}

/* The items go behind the one their list is in. */
static litryn_result run_out(planner *p, const run *r)
{
    const general_context *const c = &p->c;
    const scope *const first = &r->path.at[r->level - 1];
    const scope *const list = first - 1;
    const scope *const owner = list - 1;
    const span was = line_of(c, &r->path, r->level - 1, first->start);
    const span to = line_of(c, &r->path, r->level - 3, owner->start);
    size_t past = 0;
    size_t lead = first->start;
    scope beside;
    span part;
    TRY(out_head(p, list, first->start, to, &past));
    if (past != SIZE_MAX)
    {
        lead = led(c, past, first->start);
        TRY(gap_put(p, past, lead, on_lines(c, owner - 1, owner), owner->start, (inset){to, 0}));
    }
    TRY(lines_put(p, lead, r->last.end, was, (inset){to, 0}));
    if (litryn_general_list_part(c, list, r->last.end, true, &part, &beside))
    {
        return rest_held(p, list, &r->last, to);
    }
    if (litryn_general_list_part(c, owner, list->end, true, &part, &beside))
    {
        return text_held(p, r, list, litryn_general_blank_end(c, part.start), &beside);
    }
    return taken(p, closer(c, list), noted_past(c, owner->end));
}

/* How many lists deep the commands under `id` nest. */
static size_t lists_in(const general_context *c, size_t id)
{
    size_t most = 0;
    for (size_t part = first_child(c, id); part != LITRYN_SYNTAX_NONE; part = next_sibling(c, part))
    {
        litryn_syntax_node_info info;
        scope s;
        if (node(c, part, &info) != LITRYN_OK || !info.child_count)
        {
            continue;
        }
        const bool list = info.kind == LITRYN_SYNTAX_CONSTRUCT &&
                          litryn_general_scope_of(c, part, &info, &s) &&
                          litryn_general_holds_items(c, &s);
        const size_t held = lists_in(c, part) + list;
        most = held > most ? held : most;
    }
    return most;
}

/* Why the innermost item of `path` stays. */
static litryn_level_refusal item_stays(const general_context *c, const scope_path *path,
                                       size_t level, bool deeper)
{
    const scope *const item = &path->at[level - 1];
    const scope *const list = item - 1;
    scope above = {0};
    scope nested;
    span part;
    if (!closed(item) || !closed(list))
    {
        return LITRYN_LEVEL_PROBLEM;
    }
    if (!deeper)
    {
        return level < 4 || !list[-1].item || !litryn_general_holds_items(c, list - 2)
                   ? LITRYN_LEVEL_OUTERMOST
               : closed(list - 1) ? LITRYN_LEVEL_DONE
                                  : LITRYN_LEVEL_PROBLEM;
    }
    if (!litryn_general_list_part(c, list, item->start, false, &part, &above) || !above.item)
    {
        return LITRYN_LEVEL_FIRST;
    }
    if (!closed(&above) || (ends_in_list(c, &above, &nested) && !closed(&nested)))
    {
        return LITRYN_LEVEL_PROBLEM;
    }
    size_t deep = lists_in(c, item->node) + 1;
    for (size_t i = 0; i < level; ++i)
    {
        deep += litryn_general_holds_items(c, &path->at[i]);
    }
    return deep > LITRYN_SEMANTIC_MAX_LIST_DEPTH ? LITRYN_LEVEL_DEEP : LITRYN_LEVEL_DONE;
}

/* Whether `item` stands right after the run's last in their list. */
static bool goes_on(const general_context *c, const run *r, const scope *item)
{
    scope next = {0};
    span part;
    return litryn_general_list_part(c, &r->path.at[r->level - 2], r->last.end, true, &part,
                                    &next) &&
           next.item && next.start == item->start;
}

static litryn_result levels_plan(planner *p, const size_t *places, size_t count, bool deeper,
                                 litryn_level_refusal *refusal)
{
    const general_context *const c = &p->c;
    run r = {.level = 0};
    size_t covered = 0; /* The end of the last item that moves, or stays with all it holds. */
    *refusal = LITRYN_LEVEL_NO_ITEM;
    bool moves = false;
    for (size_t i = 0; i <= count; ++i)
    {
        scope_path path = {.depth = 0};
        size_t level = 0;
        litryn_level_refusal stays = LITRYN_LEVEL_DONE;
        if (i < count)
        {
            TRY(litryn_general_path_of(c, places[i], &path));
            level = litryn_general_item_level(&path);
            if (!level || path.at[level - 1].start < covered)
            {
                continue;
            }
            stays = item_stays(c, &path, level, deeper);
        }
        const scope *const item = level ? &path.at[level - 1] : NULL;
        if (item && !stays && r.level && goes_on(c, &r, item))
        {
            r.last = *item;
            covered = item->end;
            continue;
        }
        if (r.level)
        {
            TRY(deeper ? run_in(p, &r) : run_out(p, &r));
            r.level = 0;
        }
        if (!item)
        {
            break;
        }
        covered = !stays || deeper ? item->end : covered;
        if (stays > *refusal)
        {
            *refusal = stays;
        }
        if (!stays)
        {
            r = (run){.path = path, .level = level, .last = *item};
            moves = true;
        }
    }
    if (moves)
    {
        *refusal = LITRYN_LEVEL_DONE;
    }
    return LITRYN_OK;
}

litryn_result litryn_list_level(litryn_allocator allocator, const litryn_source *source,
                                litryn_u64 revision, const litryn_syntax_tree *syntax,
                                const size_t *places, size_t count, bool deeper, bool compact,
                                litryn_source_change *change, litryn_level_refusal *refusal)
{
    planner p = {.out = change, .compact = compact};
    TRY(litryn_general_context_of(source, revision, syntax, &p.c));
    p.c.allocator = allocator;
    TRY(litryn_general_create(allocator, source, revision, LITRYN_AUTHORED_EDIT_LINE_LF, &p.g));
    p.g->ending = litryn_form_line_ending(source, revision);
    const litryn_result r = levels_plan(&p, places, count, deeper, refusal);
    litryn_general_edit_destroy(p.g);
    return r;
}
