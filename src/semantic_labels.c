/* The labels of the numbered semantic index: told, where one is asked for, from what the pieces
 * before its entry count and from its place in its own. */
#include "semantic_numbers.h"
#include <limits.h>
#include <string.h>

#define TRY(expr) \
    do \
    { \
        const litryn_result status_ = (expr); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* A counter holds 4294967295 at most, and numbers nothing past it. */
static unsigned count_sum(litryn_u64 a, litryn_u64 b)
{
    return a + b > UINT_MAX ? UINT_MAX : (unsigned)(a + b);
}

/* Whether an entry is a heading its level counts. */
static bool heads(const litryn_semantic_entry *e)
{
    return e->kind == LITRYN_SEMANTIC_HEADING && e->numbered && e->value;
}

/* Where what stands before piece `i` begins to count for it: a repeated text starts afresh. */
static size_t begins(const litryn_semantic_numbers *n, litryn_driver_reader *reader, size_t i)
{
    const piece *p = piece_at(n->pieces, reader, i);
    const story_row *rows = n->stories.data;
    size_t first = 0;
    size_t end = 0;
    return p && rows[p->from.story].repeated &&
                   litryn_semantic_story_pieces(n->pieces, p->from.story, &first, &end)
               ? first
               : 0;
}

/* How the last heading of level `level` of piece `p` writes its number, `before` where it has
 * none. */
static unsigned char style_past(const piece *p, unsigned level, unsigned char before)
{
    for (size_t k = p->entry_count; k-- > 0;)
    {
        if (heads(p->entries + k) && p->entries[k].level == level)
        {
            return p->entries[k].numbering.style;
        }
    }
    return before;
}

/* What has been counted of `what` before piece `i` (litryn_semantic_counted), told from the whole
 * index: from the last piece before it that begins the count again, how many each since counts. */
static unsigned count_whole(const litryn_semantic_numbers *n, litryn_driver_reader *reader,
                            size_t i, litryn_u64 what, unsigned char *style)
{
    const litryn_driver_sequence *pieces = n->pieces;
    /* A list has a count of its own, which begins with it and nowhere again. */
    const bool listed = counted_of(what) == COUNTED_ITEMS;
    size_t from = listed ? 0 : begins(n, reader, i);
    size_t last = SIZE_MAX;
    *style = 0;
    if (counted_of(what) == COUNTED_HEADINGS &&
        litryn_driver_sequence_keyed(pieces, tally_key(what), from, i, &last))
    {
        *style = style_past(piece_at(pieces, reader, last), (litryn_u32)what, 0);
    }
    size_t again = SIZE_MAX;
    if (!listed)
    {
        (void)litryn_driver_sequence_keyed(pieces, started_key(what), from, i, &again);
    }
    for (litryn_u32 level = 1; !listed && level <= 6; ++level)
    {
        if (litryn_semantic_restarts(n->rules, what, level) &&
            litryn_driver_sequence_keyed(pieces, tally_key(counted_what(COUNTED_HEADINGS, level)),
                                         from, i, &last))
        {
            again = again == SIZE_MAX || last > again ? last : again;
        }
    }
    litryn_u64 count = 0;
    if (again != SIZE_MAX)
    {
        const tally *t = tally_in(piece_at(pieces, reader, again), what);
        count = t ? t->value : 0;
        from = again + 1;
    }
    litryn_u64 key = tally_key(what);
    do
    {
        const unsigned bit = (unsigned)(key - tally_key(what));
        const litryn_u64 many = litryn_driver_sequence_keyed(pieces, key, from, i, NULL);
        count += many << (bit ? bit - 1 : 0);
        ++key;
    } while (litryn_driver_sequence_key_from(pieces, key, &key) &&
             key < tally_key(what) + TALLY_KEY_COUNT);
    return count_sum(count, 0);
}

/* What piece `i` adds to a count, or with *again true what the count is past it, begun again there.
 */
static unsigned piece_adds(const litryn_semantic_numbers *n, const piece *p, litryn_u64 what,
                           bool *again)
{
    const story_row *rows = n->stories.data;
    const size_t next = p->from.story + 1;
    const tally *t = tally_in(p, what);
    *again = t ? t->set : !p->from.facts && next < n->stories.length && rows[next].repeated;
    for (size_t k = 0; !t && p->flags & HAS(LITRYN_SEMANTIC_HEADING) && k < p->tally_count; ++k)
    {
        const litryn_u64 other = p->tallies[k].what;
        *again = *again || (counted_of(other) == COUNTED_HEADINGS &&
                            litryn_semantic_restarts(n->rules, what, (litryn_u32)other));
    }
    return t ? t->value : 0;
}

/* What `near` holds of a count taken from before one piece to before piece `i`, one of the few
 * beside it: false where that cannot be told from what stands between. */
static bool count_moves(const litryn_semantic_numbers *n, litryn_semantic_near *near, size_t slot,
                        size_t i)
{
    const litryn_u64 what = near->counted[slot].what;
    const unsigned level = counted_of(what) == COUNTED_HEADINGS ? (litryn_u32)what : 0;
    unsigned value = near->counted[slot].value;
    size_t at = near->counted[slot].piece;
    while (at != i)
    {
        const bool back = at > i;
        const piece *p = piece_at(n->pieces, &near->reader, back ? at - 1 : at);
        bool again = false;
        const unsigned adds = piece_adds(n, p, what, &again);
        if (back && (again || value == UINT_MAX || (level && adds)))
        {
            return false;
        }
        value = back ? value - adds : again ? adds : count_sum(value, adds);
        near->counted[slot].style = !p->from.facts && again ? 0
                                    : level && !back
                                        ? style_past(p, level, near->counted[slot].style)
                                        : near->counted[slot].style;
        at = back ? at - 1 : at + 1;
    }
    near->counted[slot].piece = i;
    near->counted[slot].value = value;
    return true;
}

/* Where `near` keeps a count: each level's and each kind of note's in a place of its own. */
static size_t slot_of(litryn_u64 what)
{
    const size_t which = (litryn_u32)what;
    switch (counted_of(what))
    {
        case COUNTED_HEADINGS:
            return which % 7;
        case COUNTED_FIGURES:
            return 7 + which % 3;
        case COUNTED_TABLES:
            return 10;
        case COUNTED_EQUATIONS:
            return 11;
        case COUNTED_NOTES:
            return 12 + which % 2;
        case COUNTED_ITEMS:
            break;
    }
    return 14 + which % 2;
}

unsigned litryn_semantic_counted(const litryn_semantic_numbers *n, litryn_semantic_near *near,
                                 size_t i, litryn_u64 what, unsigned char *style)
{
    const size_t beside = 8; /* Passing so many pieces costs less than asking the index. */
    const size_t slot = slot_of(what);
    const size_t at = near->counted[slot].piece;
    if (near->counted[slot].what != what || (at > i ? at - i : i - at) > beside ||
        !count_moves(n, near, slot, i))
    {
        near->counted[slot].what = what;
        near->counted[slot].piece = i;
        near->counted[slot].value =
            count_whole(n, &near->reader, i, what, &near->counted[slot].style);
    }
    *style = near->counted[slot].style;
    return near->counted[slot].value;
}

/* Whether a format holds placeholder `{what}`. */
static bool holds(const litryn_semantic_numbering *n, char what)
{
    for (size_t at = 0; at < n->length;)
    {
        char is = 0;
        unsigned char style = 0;
        const size_t taken = litryn_counter_placeholder(n->format, n->length, at, &is, &style);
        if (taken && is == what)
        {
            return true;
        }
        at += taken ? taken : 1;
    }
    return false;
}

/* Whether an entry's label has the number of the last heading of level `level`; and whether it has
 * the label of the item it stands in. */
static bool reads_level(const litryn_semantic_entry *e, unsigned level)
{
    return e->numbered &&
           (e->numbering.length ? holds(&e->numbering, (char)('0' + level))
                                : e->kind == LITRYN_SEMANTIC_HEADING && level <= e->level);
}

static bool reads_parent(const litryn_semantic_entry *e)
{
    return e->kind == LITRYN_SEMANTIC_ITEM && e->numbered && holds(&e->numbering, 'p');
}

bool litryn_semantic_reads_others(const litryn_semantic_entry *e)
{
    const bool heading = e->kind == LITRYN_SEMANTIC_HEADING;
    for (unsigned level = 1; level <= 6; ++level)
    {
        if (reads_level(e, level) && !(heading && level == e->level))
        {
            return true;
        }
    }
    return reads_parent(e);
}

/* What is round the item an entry is of, if it is one of a list that is another part's. */
static const enclosure *round_of(const litryn_semantic_numbers *n, litryn_driver_reader *reader,
                                 placed_entry at)
{
    const enclosure *round = round_at(n->pieces, reader, at.piece);
    return at.of->from.resumes ? round->outer : round;
}

/* What an entry is counted among from before its piece on; false for one whose number is said in
 * its piece, or that has none. */
static bool counted_among(const litryn_semantic_numbers *n, litryn_driver_reader *reader,
                          placed_entry at, litryn_u64 *what)
{
    const litryn_semantic_entry *e = at.of->entries + at.k;
    *what = 0;
    if (e->set || !e->value || !e->numbered)
    {
        return false;
    }
    switch (e->kind)
    {
        case LITRYN_SEMANTIC_HEADING:
            *what = counted_what(COUNTED_HEADINGS, e->level);
            break;
        case LITRYN_SEMANTIC_FIGURE:
            *what =
                counted_what(COUNTED_FIGURES,
                             (litryn_u32)litryn_semantic_rules_figure(n->rules, e->figure_kind));
            break;
        case LITRYN_SEMANTIC_TABLE:
            *what = counted_what(COUNTED_TABLES, 0);
            break;
        case LITRYN_SEMANTIC_EQUATION:
            *what = counted_what(COUNTED_EQUATIONS, 0);
            break;
        case LITRYN_SEMANTIC_NOTE:
            *what = counted_what(COUNTED_NOTES, e->level - 1);
            break;
        case LITRYN_SEMANTIC_ITEM:
            *what = counted_what(COUNTED_ITEMS, round_of(n, reader, at)->list->of.inner.index);
            break;
        case LITRYN_SEMANTIC_CAPTION:
        case LITRYN_SEMANTIC_ENDNOTES:
            break;
    }
    return *what != 0;
}

/* The last heading of a level in an entry's piece, up to that entry: false for none. *again:
 * whether another began that level again since. */
static bool heading_in(const litryn_semantic_numbers *n, placed_entry at, unsigned level,
                       placed_entry *head, bool *again)
{
    *again = false;
    *head = at;
    size_t k = at.of->flags & HAS(LITRYN_SEMANTIC_HEADING) ? at.k + 1 : 0;
    while (k-- > 0)
    {
        const litryn_semantic_entry *e = at.of->entries + k;
        if (heads(e) && e->level == level)
        {
            head->k = k;
            return true;
        }
        *again =
            *again || (heads(e) && litryn_semantic_restarts(
                                       n->rules, counted_what(COUNTED_HEADINGS, level), e->level));
    }
    return false;
}

/* Where the item an item stands in is; false for none. */
static bool parent_of(const litryn_semantic_numbers *n, placed_entry at, placed_entry *out)
{
    const litryn_semantic_entry *e = at.of->entries + at.k;
    if (e->parent != SIZE_MAX)
    {
        *out = (placed_entry){at.piece, e->parent, at.of};
        return true;
    }
    return e->owner && litryn_semantic_find_placed(n, NULL, e->owner, out);
}

bool litryn_semantic_told_from(const litryn_semantic_numbers *n, litryn_driver_reader *reader,
                               placed_entry at, litryn_u64 what, bool style)
{
    litryn_u64 among = 0;
    if (!style && counted_among(n, reader, at, &among) && among == what)
    {
        return true;
    }
    const litryn_semantic_entry *e = at.of->entries + at.k;
    const unsigned level = counted_of(what) == COUNTED_HEADINGS ? (litryn_u32)what : 0;
    placed_entry other;
    bool again = false;
    if (level && reads_level(e, level))
    {
        const bool in = heading_in(n, at, level, &other, &again);
        if (!again && (!in || (!style && counted_among(n, reader, other, &among))))
        {
            return true;
        }
    }
    return reads_parent(e) && parent_of(n, at, &other) &&
           litryn_semantic_told_from(n, reader, other, what, style);
}

/* A label being told: the numbers it is of, and what it is put in (litryn_semantic_label_at). */
typedef struct telling
{
    const litryn_semantic_numbers *n;
    litryn_semantic_near *near;
    litryn_vector *out;
    bool any;
} telling;

static litryn_result tell_bytes(telling *t, const char *bytes, size_t length)
{
    t->any = t->any || length;
    return t->out && length ? litryn_vector_append(t->out, bytes, length) : LITRYN_OK;
}

/* A counter's text: as many bytes as its style spells the value with. *made false when the style
 * has no text for it (zero letters). */
static litryn_result tell_counter(telling *t, unsigned style, unsigned value, bool *made)
{
    if (!t->out)
    {
        /* Which value it is says how much text, never whether there is any. */
        char first[16];
        *made = litryn_counter_text(style, value != 0, first, sizeof(first));
        t->any = t->any || (*made && first[0]);
        return LITRYN_OK;
    }
    const size_t capacity = litryn_counter_capacity(style, value);
    if (t->out->length > SIZE_MAX - capacity)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    TRY(litryn_vector_reserve(t->out, t->out->length + capacity));
    char *at = (char *)t->out->data + t->out->length;
    *made = litryn_counter_text(style, value, at, capacity);
    const size_t length = *made ? strlen(at) : 0;
    t->out->length += length;
    t->any = t->any || length;
    return LITRYN_OK;
}

/* The number of a counted entry. */
static unsigned entry_number(const telling *t, placed_entry at)
{
    const litryn_semantic_entry *e = at.of->entries + at.k;
    litryn_u64 what = 0;
    if (!counted_among(t->n, &t->near->reader, at, &what))
    {
        return e->value;
    }
    unsigned char style = 0;
    const unsigned before = litryn_semantic_counted(t->n, t->near, at.piece, what, &style);
    if (e->kind != LITRYN_SEMANTIC_ITEM)
    {
        return count_sum(before, e->value);
    }
    /* The first is `start:`, of which there is none before. */
    const enclosure *round = round_of(t->n, &t->near->reader, at);
    return count_sum((litryn_u64)round->list->of.list.start + before, e->value - 1);
}

/* The number of the last heading of a level as an entry's label shows it: its own where it is one,
 * else that of the last before it, zero for none since a higher one; *style how that is written. */
static unsigned level_number(const telling *t, placed_entry at, unsigned level,
                             unsigned char *style)
{
    placed_entry head;
    bool again = false;
    unsigned number = 0;
    if (heading_in(t->n, at, level, &head, &again))
    {
        *style = head.of->entries[head.k].numbering.style;
        number = again ? 0 : entry_number(t, head);
    }
    else
    {
        number = litryn_semantic_counted(t->n, t->near, at.piece,
                                         counted_what(COUNTED_HEADINGS, level), style);
    }
    return again ? 0 : number;
}

static litryn_result tell_level(telling *t, placed_entry at, unsigned level, bool *made)
{
    unsigned char style = 0;
    const unsigned value = level_number(t, at, level, &style);
    return tell_counter(t, style ? style : LITRYN_COUNTER_ARABIC, value, made);
}

/* A heading's default label: the numbers of its level and those above it, joined by dots, from the
 * first level with a number ("{1}.{2}.{n}"). Nothing when a number has no text. */
static litryn_result tell_heading(telling *t, placed_entry at)
{
    const size_t start = t->out ? t->out->length : 0;
    const bool any = t->any;
    bool started = false;
    for (unsigned level = 1; level <= at.of->entries[at.k].level; ++level)
    {
        unsigned char style = 0;
        if (!started && !level_number(t, at, level, &style))
        {
            continue;
        }
        bool made = true;
        TRY(started ? tell_bytes(t, ".", 1) : LITRYN_OK);
        TRY(tell_level(t, at, level, &made));
        if (!made)
        {
            t->any = any;
            if (t->out)
            {
                t->out->length = start;
            }
            return LITRYN_OK;
        }
        started = true;
    }
    return LITRYN_OK;
}

static litryn_result tell(telling *t, placed_entry at, litryn_semantic_span *number);

/* A label from a format, `{n}` its own number, `{k}` a heading's and `{p}` that of the item it
 * stands in. Where its number stands in it: from its first placeholder to the end of its last. A
 * counter with no text for its value leaves out as it was. */
static litryn_result tell_format(telling *t, placed_entry at, const char *format, size_t length,
                                 litryn_semantic_span *number)
{
    const litryn_semantic_entry *e = at.of->entries + at.k;
    const size_t start = t->out ? t->out->length : 0;
    const bool any = t->any;
    bool set = false;
    for (size_t i = 0; i < length;)
    {
        char what = 0;
        unsigned char style = 0;
        const size_t taken = litryn_counter_placeholder(format, length, i, &what, &style);
        const size_t before = t->out ? t->out->length : 0;
        if (!taken || what == '{' || what == '}' || what == 't')
        {
            /* Text, a literal brace, or `{tab}`'s tab, which the label's text sets at its
             * element's next tab stop (LANGUAGE §8). */
            TRY(tell_bytes(t, !taken ? format + i : what == 't' ? "\t" : &what, 1));
            i += taken ? taken : 1;
            continue;
        }
        i += taken;
        bool made = true;
        if (what == 'p')
        {
            placed_entry parent;
            litryn_semantic_span own;
            TRY(parent_of(t->n, at, &parent) ? tell(t, parent, &own) : LITRYN_OK);
        }
        else if (what == 'n')
        {
            TRY(tell_counter(t, e->numbering.length ? style : e->numbering.style,
                             entry_number(t, at), &made));
        }
        else if (what >= '1' && what <= '6')
        {
            TRY(tell_level(t, at, (unsigned)(what - '0'), &made));
        }
        else
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (!made)
        {
            t->any = any;
            *number = (litryn_semantic_span){0};
            if (t->out)
            {
                t->out->length = start;
            }
            return LITRYN_OK;
        }
        number->start = set ? number->start : before - start;
        number->end = (t->out ? t->out->length : 0) - start;
        set = true;
    }
    return LITRYN_OK;
}

/* An entry's label (LANGUAGE §8). An item's reads those of the items round it, at most
 * LITRYN_SEMANTIC_MAX_LIST_DEPTH deep. */
static litryn_result tell(telling *t, placed_entry at, litryn_semantic_span *number)
{
    const litryn_semantic_entry *e = at.of->entries + at.k;
    const bool item = e->kind == LITRYN_SEMANTIC_ITEM;
    *number = (litryn_semantic_span){0};
    if (item && !e->numbered)
    {
        const char *bullet = litryn_semantic_list_bullet(e->level);
        return tell_bytes(t, bullet, strlen(bullet));
    }
    /* One in a text nothing counts in has no number; a numbered item always has. */
    if (!e->numbered || (!item && !e->value) || e->numbering.style == LITRYN_COUNTER_NONE)
    {
        return LITRYN_OK;
    }
    if (e->numbering.length)
    {
        return tell_format(t, at, e->numbering.format, e->numbering.length, number);
    }
    if (e->kind == LITRYN_SEMANTIC_HEADING)
    {
        const size_t start = t->out ? t->out->length : 0;
        TRY(tell_heading(t, at));
        /* The default label is numbers and dots only: all of it is the number. */
        number->end = (t->out ? t->out->length : 0) - start;
        return LITRYN_OK;
    }
    const char *format = "{n}";
    if (e->kind == LITRYN_SEMANTIC_FIGURE)
    {
        const size_t kind = litryn_semantic_rules_figure(t->n->rules, e->figure_kind);
        format = ((const figure_rule *)t->n->rules->kinds.data)[kind].fallback;
    }
    format = item                                  ? "{n}."
             : e->kind == LITRYN_SEMANTIC_TABLE    ? "Table {n}"
             : e->kind == LITRYN_SEMANTIC_EQUATION ? "({n})"
                                                   : format;
    return tell_format(t, at, format, strlen(format), number);
}

litryn_result litryn_semantic_label_at(const litryn_semantic_numbers *n, litryn_semantic_near *near,
                                       placed_entry at, litryn_vector *out,
                                       litryn_semantic_span *number, bool *any)
{
    telling t = {.n = n, .near = near, .out = out};
    const size_t had = out ? out->length : 0;
    const litryn_result r = tell(&t, at, number);
    *any = t.any;
    if (r != LITRYN_OK && out)
    {
        out->length = had;
    }
    return r;
}

litryn_result litryn_semantic_label(const litryn_semantic_index *x, litryn_semantic_near *near,
                                    const litryn_semantic_entry *e, litryn_vector *out,
                                    litryn_semantic_span *number)
{
    litryn_semantic_near own = {0};
    litryn_semantic_span unasked;
    placed_entry at;
    bool any = false;
    near = near ? near : &own;
    number = number ? number : &unasked;
    TRY(litryn_semantic_placed(x->numbers, near, e, &at) ? LITRYN_OK
                                                         : LITRYN_ERROR_INVALID_ARGUMENT);
    return litryn_semantic_label_at(x->numbers, near, at, out, number, &any);
}

bool litryn_semantic_labelled(const litryn_semantic_index *x, const litryn_semantic_entry *e)
{
    litryn_semantic_near near = {0};
    litryn_semantic_span number;
    placed_entry at;
    bool any = false;
    return litryn_semantic_placed(x->numbers, &near, e, &at) &&
           litryn_semantic_label_at(x->numbers, &near, at, NULL, &number, &any) == LITRYN_OK && any;
}

litryn_result litryn_semantic_numbers_label(const litryn_semantic_numbers *n, litryn_u64 element,
                                            litryn_vector *out)
{
    litryn_semantic_near near = {0};
    litryn_semantic_span number;
    placed_entry at;
    bool any = false;
    return litryn_semantic_find_placed(n, &near, element, &at)
               ? litryn_semantic_label_at(n, &near, at, out, &number, &any)
               : LITRYN_OK;
}
