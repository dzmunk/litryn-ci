#ifndef LITRYN_TEST_NATIVE_MOVE_ORACLE_H
#define LITRYN_TEST_NATIVE_MOVE_ORACLE_H

/* Independent descriptor oracle: exhaustive rank and distance scans, without
 * reading either retained navigation index. Every target has one explicit group. */
static bool blank_valid(const litryn_native_edit_cell *c, size_t stop)
{
    return !c[stop / 2].suppressed && (c[stop / 2].kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER ||
                                       (stop % 2 != 0) == c[stop / 2].singleton_right);
}

static litryn_native_edit_stop blank_edge(const litryn_native_edit_cell *cells_, size_t id)
{
    const litryn_native_edit_cell *c = &cells_[id / 2];
    bool after = c->kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER && ((id % 2 != 0) != c->rtl);
    return (litryn_native_edit_stop){.target = c->target,
                                     .page = c->page,
                                     .line = c->line,
                                     .cluster = c->cluster,
                                     .logical = c->start + (after ? c->length : 0),
                                     .id = id,
                                     .x = id % 2 ? c->right : c->left,
                                     .top = c->top,
                                     .bottom = c->bottom,
                                     .after = after};
}

static size_t blank_rank(const litryn_native_edit_cell *c, size_t n, size_t id, bool group)
{
    litryn_native_edit_stop a = blank_edge(c, id);
    size_t result = 0;
    for (size_t i = 0; i < 2 * n; ++i)
    {
        if (!blank_valid(c, i))
            continue;
        litryn_native_edit_stop b = blank_edge(c, i);
        bool member =
            group ? c[i / 2].navigation_group == c[id / 2].navigation_group : b.target == a.target;
        size_t ar = group ? id / 2 : a.cluster;
        size_t br = group ? i / 2 : b.cluster;
        if (member && (b.line < a.line ||
                       (b.line == a.line &&
                        (b.x < a.x || (b.x == a.x && (br < ar || (br == ar && i % 2 < id % 2)))))))
            ++result;
    }
    return result;
}

/* Movement treats the two affinities of one logical boundary as one caret
 * position; a co-located pair is represented by its logical-end placement. */
static bool oracle_same_boundary(litryn_native_edit_stop a, litryn_native_edit_stop b)
{
    return a.target == b.target && a.logical == b.logical && a.after != b.after;
}

static bool oracle_co_located(litryn_native_edit_stop a, litryn_native_edit_stop b)
{
    return oracle_same_boundary(a, b) && a.line == b.line && a.x == b.x;
}

static bool blank_at_rank(const litryn_native_edit_cell *c, size_t n, size_t id, size_t rank,
                          litryn_native_edit_stop *out)
{
    const size_t target = blank_edge(c, id).target;
    for (size_t i = 0; i < 2 * n; ++i)
    {
        if (blank_valid(c, i) && blank_edge(c, i).target == target &&
            blank_rank(c, n, i, false) == rank)
        {
            *out = blank_edge(c, i);
            return true;
        }
    }
    return false;
}

/* One horizontal step within the current target, by exhaustive rank scans. */
static bool blank_step(const litryn_native_edit_cell *c, size_t n, size_t id, bool next,
                       litryn_native_edit_stop *out)
{
    const litryn_native_edit_stop a = blank_edge(c, id);
    size_t r = blank_rank(c, n, id, false);
    litryn_native_edit_stop b;
    if ((!next && r == 0) || !blank_at_rank(c, n, id, next ? r + 1 : r - 1, &b))
        return false;
    if (oracle_same_boundary(a, b))
    {
        r = next ? r + 1 : r - 1;
        if ((!next && r == 0) || !blank_at_rank(c, n, id, next ? r + 1 : r - 1, &b))
            return false;
    }
    const size_t br = blank_rank(c, n, b.id, false);
    litryn_native_edit_stop p;
    if (!b.after && (next || br != 0) && blank_at_rank(c, n, id, next ? br + 1 : br - 1, &p) &&
        oracle_co_located(b, p))
        b = p;
    /* Right onto a soft line end stands at the next line's start (downstream). */
    else if (next && b.after && blank_at_rank(c, n, id, br + 1, &p) && oracle_same_boundary(b, p) &&
             p.line != b.line)
        b = p;
    *out = b;
    return true;
}

static bool blank_group_at_rank(const litryn_native_edit_cell *c, size_t n, size_t id, size_t rank,
                                litryn_native_edit_stop *out)
{
    for (size_t i = 0; i < 2 * n; ++i)
    {
        if (blank_valid(c, i) && c[i / 2].navigation_group == c[id / 2].navigation_group &&
            blank_rank(c, n, i, true) == rank)
        {
            *out = blank_edge(c, i);
            return true;
        }
    }
    return false;
}

static bool blank_cross_kinds(const litryn_native_edit_cell *a, const litryn_native_edit_cell *b)
{
    return a->kind != LITRYN_NATIVE_EDIT_VACANT_GAP && b->kind != LITRYN_NATIVE_EDIT_VACANT_GAP &&
           (a->kind == LITRYN_NATIVE_EDIT_BLANK_PARAGRAPH ||
            b->kind == LITRYN_NATIVE_EDIT_BLANK_PARAGRAPH ||
            (a->kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER &&
             b->kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER));
}

/* Cross-target horizontal step in group order; a neighboring Text edge at the
 * current group boundary is skipped to that Text's next placement. */
static litryn_native_edit_hit blank_cross_step(const litryn_native_edit_cell *c, size_t n,
                                               size_t id, bool next)
{
    litryn_native_edit_hit h = {0};
    const litryn_native_edit_stop a = blank_edge(c, id);
    const size_t r = blank_rank(c, n, id, true);
    litryn_native_edit_stop b;
    if ((!next && r == 0) || !blank_group_at_rank(c, n, id, next ? r + 1 : r - 1, &b) ||
        b.target == a.target || !blank_cross_kinds(&c[id / 2], &c[b.id / 2]))
        return h;
    if (c[id / 2].kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER &&
        c[b.id / 2].kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER && a.logical == b.logical &&
        a.after != b.after)
    {
        litryn_native_edit_stop beyond;
        if ((!next && r < 2) || !blank_group_at_rank(c, n, id, next ? r + 2 : r - 2, &beyond) ||
            beyond.target != b.target)
            return h;
        b = beyond;
    }
    h.outcome = LITRYN_NATIVE_EDIT_CARET;
    h.stop = b;
    return h;
}

/* Whether a stop is the line's end after the space a soft wrap hangs there: the right side of a
 * left-to-right text cell of no width that ends its line after another cell. */
static bool hung_end(const litryn_native_edit_cell *c, size_t n, litryn_native_edit_stop s)
{
    const size_t i = s.id / 2;
    return s.after && c[i].kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER && !c[i].suppressed &&
           !c[i].rtl && !c[i].bent && c[i].left == c[i].right && i && c[i - 1].line == s.line &&
           (i + 1 == n || c[i + 1].line != s.line);
}

/* Of two places of one line equally near a vertical step's column: the left one; at one x the
 * line's hung end, then the first in the text, its side after the letter before it. */
static bool tie_first(const litryn_native_edit_cell *c, size_t n, litryn_native_edit_stop a,
                      litryn_native_edit_stop b)
{
    if (a.line != b.line || a.x != b.x)
        return a.line == b.line && a.x < b.x;
    if (hung_end(c, n, a) || hung_end(c, n, b))
        return !hung_end(c, n, b);
    return a.logical < b.logical || (a.logical == b.logical && a.after && !b.after);
}

/* Whose places a vertical step may take: its own target's, its group's others', or both. */
typedef enum blank_reach
{
    BLANK_OWN,
    BLANK_OTHERS,
    BLANK_BOTH
} blank_reach;

/* The place nearest to the column on the nearest line before the stop's, or after it, that its
 * group, or with BLANK_OWN its target, has a place on. */
static litryn_native_edit_hit blank_vertical(const litryn_native_edit_cell *c, size_t n, size_t id,
                                             bool next, litryn_i64 x, blank_reach reach)
{
    litryn_native_edit_hit h = {0};
    const litryn_native_edit_stop a = blank_edge(c, id);
    size_t line = SIZE_MAX;
    litryn_u64 best = UINT64_MAX;
    for (unsigned pass = 0; pass < 2; ++pass)
        for (size_t i = 0; i < 2 * n; ++i)
        {
            if (!blank_valid(c, i))
                continue;
            const litryn_native_edit_stop b = blank_edge(c, i);
            const bool own = b.target == a.target;
            if (reach == BLANK_OWN ? !own : c[i / 2].navigation_group != c[id / 2].navigation_group)
                continue;
            if (!pass)
            {
                if (next ? b.line > a.line && b.line < line
                         : b.line < a.line && (line == SIZE_MAX || b.line > line))
                    line = b.line;
                continue;
            }
            if (b.line != line ||
                (own ? reach == BLANK_OTHERS : !blank_cross_kinds(&c[id / 2], &c[i / 2])))
                continue;
            const litryn_u64 delta =
                b.x < x ? (litryn_u64)x - (litryn_u64)b.x : (litryn_u64)b.x - (litryn_u64)x;
            if (h.outcome == LITRYN_NATIVE_EDIT_NONE || delta < best)
            {
                best = delta;
                h.outcome = LITRYN_NATIVE_EDIT_CARET;
                h.stop = b;
            }
            else if (delta == best && tie_first(c, n, b, h.stop))
                h.stop = b;
        }
    return h;
}

/* Right onto a line's end stands where the group's next line begins, if the text goes on there in
 * another Text at the same logical place. */
static litryn_native_edit_stop blank_downstream(const litryn_native_edit_cell *c, size_t n,
                                                litryn_native_edit_stop at)
{
    litryn_native_edit_stop next;
    return at.after && c[at.id / 2].kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER &&
                   blank_group_at_rank(c, n, at.id, blank_rank(c, n, at.id, true) + 1, &next) &&
                   c[next.id / 2].kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER && !next.after &&
                   next.line != at.line && next.logical == at.logical
               ? next
               : at;
}

static litryn_native_edit_hit blank_oracle(const litryn_native_edit_cell *c, size_t n, size_t id,
                                           unsigned direction, litryn_i64 x)
{
    const bool next = direction % 2 != 0;
    const bool gap = c[id / 2].kind == LITRYN_NATIVE_EDIT_VACANT_GAP;
    litryn_native_edit_hit h = {0};
    if (direction < 2)
    {
        if (blank_step(c, n, id, next, &h.stop))
            h.outcome = LITRYN_NATIVE_EDIT_CARET;
        else if (!gap)
            h = blank_cross_step(c, n, id, next);
        if (next && h.outcome == LITRYN_NATIVE_EDIT_CARET)
            h.stop = blank_downstream(c, n, h.stop);
        return h;
    }
    /* A Text's caret first takes its group's next line, its own places there too. */
    if (c[id / 2].kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER)
        h = blank_vertical(c, n, id, next, x, BLANK_BOTH);
    if (h.outcome == LITRYN_NATIVE_EDIT_NONE)
        h = blank_vertical(c, n, id, next, x, BLANK_OWN);
    if (h.outcome == LITRYN_NATIVE_EDIT_NONE && !gap)
        h = blank_vertical(c, n, id, next, x, BLANK_OTHERS);
    return h;
}

#endif
