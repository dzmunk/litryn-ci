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

static bool blank_line_step(size_t from, size_t to, bool next)
{
    return to == from || (next ? to == from + 1 : from && to == from - 1);
}

/* The next line holding a cell after `from` (before it, `next` false): a line holding none, as
 * a list item's marker line, lies between no two lines. */
static bool blank_lines_adjacent(const litryn_native_edit_cell *c, size_t n, size_t from, size_t to,
                                 bool next)
{
    const size_t lo = next ? from : to, hi = next ? to : from;
    if (hi <= lo)
        return false;
    for (size_t i = 0; i < n; ++i)
        if (c[i].line > lo && c[i].line < hi)
            return false;
    return true;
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
        b.target == a.target || !blank_cross_kinds(&c[id / 2], &c[b.id / 2]) ||
        (b.line != a.line && !blank_lines_adjacent(c, n, a.line, b.line, next)))
        return h;
    if (c[id / 2].kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER &&
        c[b.id / 2].kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER && a.logical == b.logical &&
        a.after != b.after)
    {
        litryn_native_edit_stop beyond;
        if ((!next && r < 2) || !blank_group_at_rank(c, n, id, next ? r + 2 : r - 2, &beyond) ||
            beyond.target != b.target || !blank_line_step(b.line, beyond.line, next))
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

/* A Text caret first takes the nearest placement on the adjacent group line,
 * from any Text or blank target of its group. */
static litryn_native_edit_hit blank_group_vertical(const litryn_native_edit_cell *c, size_t n,
                                                   size_t id, bool next, litryn_i64 x)
{
    litryn_native_edit_hit h = {0};
    const litryn_native_edit_stop a = blank_edge(c, id);
    litryn_u64 best = UINT64_MAX;
    bool have = false;
    for (size_t i = 0; i < 2 * n; ++i)
    {
        if (!blank_valid(c, i) || c[i / 2].navigation_group != c[id / 2].navigation_group)
            continue;
        litryn_native_edit_stop b = blank_edge(c, i);
        if (!blank_lines_adjacent(c, n, a.line, b.line, next))
            continue;
        if (b.target != a.target && !blank_cross_kinds(&c[id / 2], &c[i / 2]))
            continue;
        litryn_u64 delta =
            b.x < x ? (litryn_u64)x - (litryn_u64)b.x : (litryn_u64)b.x - (litryn_u64)x;
        if (!have || delta < best)
        {
            have = true;
            best = delta;
            h.outcome = LITRYN_NATIVE_EDIT_CARET;
            h.stop = b;
        }
        else if (delta == best && tie_first(c, n, b, h.stop))
            h.stop = b;
    }
    return h;
}

static litryn_native_edit_hit blank_oracle(const litryn_native_edit_cell *c, size_t n, size_t id,
                                           unsigned direction, litryn_i64 x)
{
    litryn_native_edit_stop a = blank_edge(c, id);
    if (direction >= 2 && c[id / 2].kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER)
    {
        litryn_native_edit_hit h = blank_group_vertical(c, n, id, direction == 3, x);
        if (h.outcome != LITRYN_NATIVE_EDIT_NONE)
            return h;
    }
    for (unsigned cross = 0; cross < 2; ++cross)
    {
        litryn_native_edit_hit h = {0};
        if (cross && c[id / 2].kind == LITRYN_NATIVE_EDIT_VACANT_GAP)
            return h;
        if (cross && direction < 2)
            return blank_cross_step(c, n, id, direction != 0);
        if (!cross && direction < 2)
        {
            if (blank_step(c, n, id, direction != 0, &h.stop))
            {
                h.outcome = LITRYN_NATIVE_EDIT_CARET;
                return h;
            }
            continue;
        }
        size_t line = SIZE_MAX;
        size_t rank_ = blank_rank(c, n, id, cross != 0);
        for (size_t i = 0; i < 2 * n; ++i)
        {
            if (!blank_valid(c, i))
                continue;
            litryn_native_edit_stop b = blank_edge(c, i);
            if (!cross && b.target == a.target &&
                ((direction == 2 && b.line < a.line && (line == SIZE_MAX || b.line > line)) ||
                 (direction == 3 && b.line > a.line && (line == SIZE_MAX || b.line < line))))
                line = b.line;
        }
        litryn_u64 best = UINT64_MAX;
        bool have = false;
        for (size_t i = 0; i < 2 * n; ++i)
        {
            if (!blank_valid(c, i))
                continue;
            litryn_native_edit_stop b = blank_edge(c, i);
            if (cross ? c[i / 2].navigation_group != c[id / 2].navigation_group
                      : b.target != a.target)
                continue;
            if (direction < 2)
            {
                size_t r = blank_rank(c, n, i, cross != 0);
                if (direction ? r != rank_ + 1 : r + 1 != rank_)
                    continue;
            }
            else if (cross ? !blank_lines_adjacent(c, n, a.line, b.line, direction == 3)
                           : b.line != line)
                continue;
            if (cross && (a.target == b.target || !blank_cross_kinds(&c[id / 2], &c[i / 2])))
                continue;
            if (cross && direction < 2 && b.line != a.line &&
                (direction ? b.line != a.line + 1 : !a.line || b.line != a.line - 1))
                continue;
            litryn_u64 delta =
                b.x < x ? (litryn_u64)x - (litryn_u64)b.x : (litryn_u64)b.x - (litryn_u64)x;
            if (direction < 2 || !have || delta < best)
            {
                have = true;
                best = delta;
                h.outcome = LITRYN_NATIVE_EDIT_CARET;
                h.stop = b;
            }
            else if (delta == best && tie_first(c, n, b, h.stop))
                h.stop = b;
        }
        if (h.outcome != LITRYN_NATIVE_EDIT_NONE)
            return h;
    }
    return (litryn_native_edit_hit){0};
}

#endif
