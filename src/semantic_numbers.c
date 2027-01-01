/* The numbered semantic index (PUBLISHING "The semantic index by chunk"): a driver sequence of
 * pieces, each what one stretch of a text gives (litryn_semantic_facts), numbered. A piece reads
 * its part's facts, the styles' numbering and what is round it, nothing else, and every index of
 * the document that has it shares it. A story's pieces stand in the order it is read: its parts',
 * each \\endnotes followed by the bodies it collects, then its footnotes' bodies, then its end. An
 * edit makes again the pieces of the parts it replaced; those behind them are only passed, to
 * state whose labels (src/semantic_labels.c) it moved. */
#include "semantic_numbers.h"
#include <stdlib.h>
#include <string.h>

#define TRY(expr) \
    do \
    { \
        const litryn_result status_ = (expr); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* The `i`th key a piece is found by for what it counts (TALLY_KEYS); false past the last. */
static bool counted_key(const piece *p, size_t i, litryn_u64 *key)
{
    for (size_t k = 0; k < p->tally_count; ++k)
    {
        const tally *t = p->tallies + k;
        const litryn_u64 first = tally_key(t->what);
        if (!i--)
        {
            *key = first;
            return true;
        }
        if (t->started && !i--)
        {
            *key = started_key(t->what);
            return true;
        }
        unsigned bit = 1;
        for (unsigned more = t->many - 1; more; more >>= 1, ++bit)
        {
            if (more & 1u && !i--)
            {
                *key = first + bit;
                return true;
            }
        }
    }
    return false;
}

/* Each entry's own key, then each one's label's, where any has one: an entry without gives its own
 * again; then those of what it counts. */
static bool piece_key(void *user, const void *record, size_t i, litryn_u64 *key)
{
    (void)user;
    const piece *p = record;
    const bool labels = (p->flags & HAS_LABEL) != 0;
    const bool label = labels && i >= p->entry_count;
    const size_t own = labels ? 2 * p->entry_count : p->entry_count;
    if (i >= own)
    {
        return counted_key(p, i - own, key);
    }
    const litryn_semantic_entry *e = p->entries + (label ? i - p->entry_count : i);
    *key = label && named(e->label) ? label_key(e->label)
           : e->generated           ? made_key(e->made.call)
                                    : node_key(e->node);
    return true;
}

static const litryn_driver_records piece_records = {.hold = litryn_semantic_piece_hold,
                                                    .drop = litryn_semantic_piece_drop,
                                                    .key = piece_key};

static bool mark_any(litryn_semantic_mark from, litryn_semantic_mark to)
{
    return memcmp(&from, &to, sizeof(from)) != 0;
}

/* The piece of note `n` of part `f`, whose number there is `at`. A note broken off in one part goes
 * on in the next that has text of its item, and so do the parts between them. */
static source note_source(const litryn_semantic_facts *f, const litryn_semantic_note *n, size_t at,
                          size_t story)
{
    const litryn_semantic_stretch *of = &f->of;
    const bool in_note = of->unit.at.note || of->within.note;
    /* A part as it shows may hold a note twice, or one written nowhere. */
    const litryn_u64 name = (litryn_u64)litryn_semantic_named(of).index + 1;
    const litryn_u64 which = f->written ? ID_NOTE(at) | name
                             : n->begun ? name
                                        : (litryn_u64)n->node.index + 1;
    return (source){.facts = f,
                    .identity = ID_BODY | which,
                    .story = story,
                    .from = n->first,
                    .to = n->end,
                    .body = true,
                    .resumes = n->begun && litryn_authored_handle_is_valid(of->after),
                    .breaks = in_note && at + 1 == f->note_count &&
                              litryn_authored_handle_is_valid(of->inner)};
}

/* The pieces part `f` of story `story` is entered as: its own appended to w->order, split after
 * each \\endnotes in it, and those of its notes' bodies that hold something to w->ends and w->feet,
 * where they wait. An \\endnotes takes the ones waiting in w->ends. */
static litryn_result part_sources(work *w, const litryn_semantic_facts *f, size_t story)
{
    const litryn_semantic_note *notes = f->notes;
    const litryn_semantic_names *names = &w->request->names;
    const litryn_semantic_story *of = &w->request->stories[story];
    const bool own = !f->of.unit.at.note; /* Its own text is not all in a note. */
    litryn_semantic_mark from = {0};
    size_t waiting = 0;
    for (size_t k = 0; k <= f->collect_count; ++k)
    {
        const bool collector = k < f->collect_count;
        source s = {.facts = f,
                    .identity = ID_PART(k) | ((litryn_u64)litryn_semantic_named(&f->of).index + 1),
                    .story = story,
                    .from = from,
                    .to = collector ? f->collects[k] : f->item,
                    .split = k > 0,
                    .collector = collector,
                    .resumes = k > 0 || (own && litryn_authored_handle_is_valid(f->of.after)),
                    .breaks = collector || (own && litryn_authored_handle_is_valid(f->of.inner))};
        for (; waiting < f->note_count && notes[waiting].part <= k; ++waiting)
        {
            const litryn_semantic_note *n = notes + waiting;
            const source body = note_source(f, n, waiting, story);
            if ((n->footnote && of->repeated) || litryn_semantic_unread(names, of->story, f, n) ||
                (!mark_any(n->first, n->end) && !body.resumes && !body.breaks))
            {
                continue; /* Not text, or nothing to enter. */
            }
            if (waiting >= NOTES_MOST)
            {
                return LITRYN_ERROR_OVERFLOW;
            }
            TRY(litryn_vector_append(n->footnote ? &w->feet : &w->ends, &body, 1));
            ++*(n->footnote ? &s.feet : &s.ends);
        }
        TRY(litryn_vector_append(&w->order, &s, 1));
        if (collector && w->ends.length)
        {
            TRY(litryn_vector_append(&w->order, w->ends.data, w->ends.length));
            w->ends.length = 0;
        }
        from = s.to;
    }
    return LITRYN_OK;
}

static source story_end(size_t story)
{
    return (source){.identity = ID_END | ((litryn_u64)story + 1), .story = story};
}

/* Every child of a story's text read whole, for a text without chunks: `parts` holds the facts. */
static litryn_result read_story(const litryn_semantic_request *q, litryn_allocator a, size_t story,
                                litryn_vector *parts)
{
    const litryn_authored_result *authored = q->from.authored;
    const litryn_authored_handle body = q->stories[story].body;
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(authored, body, &info));
    TRY(litryn_vector_reserve(parts, info.child_count));
    litryn_semantic_unit unit = {.at = litryn_semantic_own_standing()};
    for (size_t i = 0; i < info.child_count; ++i)
    {
        TRY(litryn_authored_result_child(authored, body, i, &unit.item));
        TRY(litryn_semantic_facts_make(a, &q->from, &unit, false, parts));
    }
    return LITRYN_OK;
}

static litryn_result parts_init(litryn_vector *parts, litryn_allocator a)
{
    return litryn_vector_init(parts, a, sizeof(const litryn_semantic_facts *),
                              _Alignof(const litryn_semantic_facts *));
}

static void parts_drop(litryn_vector *parts)
{
    litryn_semantic_facts_drop_all(parts);
    litryn_vector_destroy(parts);
}

/* Story `story`'s parts, each held: those the request has, or read here. */
static litryn_result story_parts(const litryn_semantic_request *q, litryn_allocator a, size_t story,
                                 litryn_vector *parts)
{
    TRY(parts_init(parts, a));
    bool held = false;
    litryn_result r = q->parts ? q->parts(q->user, story, parts, &held) : LITRYN_OK;
    r = r == LITRYN_OK && !held ? read_story(q, a, story, parts) : r;
    if (r != LITRYN_OK)
    {
        parts_drop(parts);
    }
    return r;
}

/* Every piece's source, in order, into w->order; `kept` holds the facts they name. */
static litryn_result whole_order(work *w, litryn_vector *kept)
{
    const litryn_semantic_request *q = w->request;
    w->order.length = 0;
    for (size_t s = 0; s < q->count; ++s)
    {
        w->ends.length = w->feet.length = 0;
        litryn_vector parts;
        TRY(story_parts(q, w->allocator, s, &parts));
        const litryn_semantic_facts *const *p = parts.data;
        litryn_result r = LITRYN_OK;
        for (size_t i = 0; r == LITRYN_OK && i < parts.length; ++i)
        {
            r = part_sources(w, p[i], s);
        }
        r = r == LITRYN_OK && w->feet.length
                ? litryn_vector_append(&w->order, w->feet.data, w->feet.length)
                : r;
        const source end = story_end(s);
        r = r == LITRYN_OK ? litryn_vector_append(&w->order, &end, 1) : r;
        r = r == LITRYN_OK && parts.length ? litryn_vector_append(kept, parts.data, parts.length)
                                           : r;
        if (r != LITRYN_OK)
        {
            parts_drop(&parts);
            return r;
        }
        litryn_vector_destroy(&parts); /* `kept` has their holds. */
    }
    return LITRYN_OK;
}

/* A build of pieces round whose first is nothing. */
static litryn_result build_begin(work *w, litryn_driver_build *b)
{
    w->now.round = NULL;
    return litryn_driver_build_init_records(b, w->allocator, sizeof(w->now), &w->now,
                                            &piece_records, NULL);
}

/* Every piece made from nothing by `*r` (NULL: made here from the index's styles). */
static litryn_result whole_pieces(work *w, const litryn_semantic_index *x, rules **r,
                                  litryn_driver_sequence **out)
{
    litryn_vector kept;
    TRY(parts_init(&kept, w->allocator));
    w->last = NULL;
    litryn_result s = whole_order(w, &kept);
    rules *made = NULL;
    s = s == LITRYN_OK && !*r ? litryn_semantic_rules_make(w->allocator, &x->styles, &made) : s;
    rules *const by = made ? made : *r;
    s = s == LITRYN_OK && !by ? LITRYN_ERROR_OUT_OF_MEMORY : s;
    w->rules = by;
    litryn_driver_build b = {0};
    const bool begun = s == LITRYN_OK;
    s = s == LITRYN_OK ? build_begin(w, &b) : s;
    const source *all = w->order.data;
    for (size_t i = 0; s == LITRYN_OK && i < w->order.length; ++i)
    {
        s = litryn_semantic_piece_make(w, all + i, &b);
    }
    s = s == LITRYN_OK ? litryn_driver_build_commit(&b, out) : s;
    if (begun)
    {
        litryn_driver_build_destroy(&b);
    }
    parts_drop(&kept);
    if (s != LITRYN_OK)
    {
        litryn_semantic_rules_drop(made);
        return s;
    }
    *r = by;
    return LITRYN_OK;
}

/* Pieces [first, first + was) of the last index give way to w->order's sources [from, to). `feet`:
 * those are bodies of a story's footnotes, which stand behind all else that is put before `first`,
 * whichever splice put it there. */
typedef struct replacement
{
    size_t first, was, from, to, turn;
    bool feet;
} replacement;

static int by_place(const void *a, const void *b)
{
    const replacement *x = a;
    const replacement *y = b;
    return x->first != y->first ? (x->first > y->first) - (x->first < y->first)
           : x->feet != y->feet ? x->feet - y->feet
                                : (x->turn > y->turn) - (x->turn < y->turn);
}

static litryn_result replaced(litryn_vector *all, bool feet, size_t first, size_t was, size_t from,
                              size_t to)
{
    if (!was && from == to)
    {
        return LITRYN_OK;
    }
    const replacement r = {first, was, from, to, all->length, feet};
    return litryn_vector_append(all, &r, 1);
}

bool litryn_semantic_story_pieces(const litryn_driver_sequence *pieces, size_t s, size_t *first,
                                  size_t *end)
{
    *first = s ? litryn_driver_sequence_named(pieces, story_end(s - 1).identity) : SIZE_MAX;
    *end = litryn_driver_sequence_named(pieces, story_end(s).identity);
    *first = *first == SIZE_MAX ? 0 : *first + 1;
    return *end != SIZE_MAX && *first <= *end;
}

/* What the splices replace in the last index's pieces `was`. The ones among the endnotes that
 * \\endnotes number `collector` takes wait in `ends`: a later splice may make that one again. */
typedef struct splicing
{
    const litryn_driver_sequence *was;
    litryn_driver_reader reader;
    litryn_vector all, ends; /* replacement */
    size_t collector;
} splicing;

static litryn_result splicing_init(splicing *p, litryn_allocator a,
                                   const litryn_driver_sequence *was)
{
    *p = (splicing){.was = was};
    TRY(litryn_vector_init(&p->all, a, sizeof(replacement), _Alignof(replacement)));
    return litryn_vector_init(&p->ends, a, sizeof(replacement), _Alignof(replacement));
}

static void splicing_destroy(splicing *p)
{
    litryn_vector_destroy(&p->all);
    litryn_vector_destroy(&p->ends);
}

/* No later splice makes that \\endnotes again: what waits in `ends` is replaced as it is. */
static litryn_result ends_stand(splicing *p)
{
    const replacement *r = p->ends.data;
    for (size_t i = 0; i < p->ends.length; ++i)
    {
        TRY(replaced(&p->all, false, r[i].first, r[i].was, r[i].from, r[i].to));
    }
    p->ends.length = 0;
    return LITRYN_OK;
}

/* How many endnotes wait for the next \\endnotes where the last index has counted `at`: all since
 * the one before, or since its story began, at `story`. */
static size_t ends_waiting(const litryn_driver_sequence *was, const size_t *story, const size_t *at)
{
    bases collected;
    if (at[COUNT_COLLECTORS] == story[COUNT_COLLECTORS])
    {
        return at[COUNT_ENDS] - story[COUNT_ENDS];
    }
    const size_t previous =
        litryn_driver_sequence_find(was, COUNT_COLLECTORS, at[COUNT_COLLECTORS] - 1);
    (void)litryn_driver_sequence_bases(was, previous + 1, collected);
    return at[COUNT_ENDS] - collected[COUNT_ENDS];
}

/* The endnotes that wait where the last index has counted `at`, the first `count` that the next
 * \\endnotes there takes, as the splices before this one leave them: into w->ends. */
static litryn_result ends_kept(work *w, splicing *p, const size_t *at, size_t count)
{
    const size_t first =
        litryn_driver_sequence_find(p->was, COUNT_COLLECTORS, at[COUNT_COLLECTORS]) + 1;
    const replacement *r = p->ends.data;
    const replacement *const end = p->ends.length ? r + p->ends.length : r;
    for (size_t i = 0; i <= count; ++i)
    {
        for (; r != end && r->first == first + i; i += r->was, ++r)
        {
            for (size_t k = r->from; k < r->to; ++k)
            {
                const source again = ((const source *)w->order.data)[k];
                TRY(litryn_vector_append(&w->ends, &again, 1));
            }
        }
        const piece *stands = i < count ? piece_at(p->was, &p->reader, first + i) : NULL;
        TRY(stands ? litryn_vector_append(&w->ends, &stands->from, 1) : LITRYN_OK);
    }
    p->ends.length = 0;
    return LITRYN_OK;
}

/* What splice `e` replaces in the last index, and the sources in its place. *stated false when an
 * \\endnotes comes or goes, which moves what others collect. */
static litryn_result splice_sources(work *w, const litryn_semantic_splice *e, splicing *p,
                                    bool *stated)
{
    const litryn_driver_sequence *was = p->was;
    size_t first;
    size_t end;
    if (!litryn_semantic_story_pieces(was, e->story, &first, &end))
    {
        *stated = false;
        return LITRYN_OK;
    }
    bases story;
    bases last;
    (void)litryn_driver_sequence_bases(was, first, story);
    (void)litryn_driver_sequence_bases(was, end, last);
    const size_t items = last[COUNT_ITEMS] - story[COUNT_ITEMS];
    const size_t feet = end - (last[COUNT_FEET] - story[COUNT_FEET]);
    const size_t gone = e->whole ? items : e->was;
    if (e->first > items || gone > items - e->first)
    {
        *stated = false;
        return LITRYN_OK;
    }
    const size_t item = story[COUNT_ITEMS] + e->first;
    const size_t from =
        e->first < items ? litryn_driver_sequence_find(was, COUNT_ITEMS, item) : feet;
    const size_t to =
        e->first + gone < items ? litryn_driver_sequence_find(was, COUNT_ITEMS, item + gone) : feet;
    bases before;
    bases after;
    (void)litryn_driver_sequence_bases(was, from, before);
    (void)litryn_driver_sequence_bases(was, to, after);
    const size_t collected = after[COUNT_COLLECTORS] - before[COUNT_COLLECTORS];
    size_t collects = 0;
    for (size_t i = 0; i < e->count; ++i)
    {
        collects += e->parts[i]->collect_count;
    }
    if (!collected != !collects)
    {
        *stated = false;
        return LITRYN_OK;
    }
    TRY(p->collector == before[COUNT_COLLECTORS] ? LITRYN_OK : ends_stand(p));
    /* An \\endnotes made again takes what waits before it. */
    const size_t waiting = ends_waiting(was, story, before);
    w->ends.length = w->feet.length = 0;
    TRY(collected ? ends_kept(w, p, before, waiting) : LITRYN_OK);
    size_t placed = w->order.length;
    for (size_t i = 0; i < e->count; ++i)
    {
        TRY(part_sources(w, e->parts[i], e->story));
    }
    TRY(replaced(&p->all, false, from, to - from, placed, w->order.length));
    /* The bodies its footnotes had among the story's, and theirs now. */
    placed = w->order.length;
    TRY(w->feet.length ? litryn_vector_append(&w->order, w->feet.data, w->feet.length) : LITRYN_OK);
    TRY(replaced(&p->all, true, feet + before[COUNT_FEET] - story[COUNT_FEET],
                 after[COUNT_FEET] - before[COUNT_FEET], placed, w->order.length));
    /* Its endnotes' among those the next \\endnotes takes, all since the one before. */
    if (after[COUNT_COLLECTORS] == last[COUNT_COLLECTORS])
    {
        return LITRYN_OK; /* None does. */
    }
    const size_t ahead = collected ? 0 : waiting;
    placed = w->order.length;
    TRY(w->ends.length ? litryn_vector_append(&w->order, w->ends.data, w->ends.length) : LITRYN_OK);
    p->collector = after[COUNT_COLLECTORS];
    return replaced(&p->ends, false,
                    litryn_driver_sequence_find(was, COUNT_COLLECTORS, after[COUNT_COLLECTORS]) +
                        1 + ahead,
                    ends_waiting(was, story, after) - ahead, placed, w->order.length);
}

/* A walk of the last index's pieces: `all`, in order, are what the edit replaced, and `ranges`
 * where it made pieces again, for comparing. */
typedef struct pieces_walk
{
    work *w;
    const litryn_driver_sequence *was;
    litryn_driver_reader reader;
    const replacement *all;
    size_t count, next, covered;
    litryn_vector ranges;
} pieces_walk;

/* Pieces [first, end) of the last index became `made`. */
typedef struct remade
{
    size_t first, end, made;
} remade;

static litryn_result pieces_make(void *user, litryn_driver_build *b, size_t at, size_t *end,
                                 unsigned why, const void *prefix, const size_t *before, bool *made)
{
    (void)why;
    (void)before;
    pieces_walk *k = user;
    work *w = k->w;
    const source *sources = w->order.data;
    remade range = {.first = at, .end = *end};
    *made = false;
    memcpy(&w->now, prefix, sizeof(w->now));
    for (size_t i = at; i < *end; ++i)
    {
        for (; k->next < k->count && k->all[k->next].first <= i; ++k->next)
        {
            const replacement *r = k->all + k->next;
            for (size_t n = r->from; n < r->to; ++n, ++range.made)
            {
                TRY(litryn_semantic_piece_make(w, sources + n, b));
            }
            k->covered = r->first + r->was > k->covered ? r->first + r->was : k->covered;
        }
        if (i < k->covered)
        {
            continue;
        }
        const piece *p = piece_at(k->was, &k->reader, i);
        if (!p)
        {
            return LITRYN_OK;
        }
        TRY(litryn_semantic_piece_make(w, &p->from, b));
        ++range.made;
    }
    *made = true;
    return litryn_vector_append(&k->ranges, &range, 1);
}

static litryn_result pieces_read(void *user, litryn_u64 name, const unsigned char **value,
                                 size_t *length, bool *known)
{
    (void)user;
    (void)name;
    *value = NULL;
    *length = 0;
    *known = false; /* A piece reads no name. */
    return LITRYN_OK;
}

/* What tells the labels of two indexes' entries one after another, to compare them. */
typedef struct label_reader
{
    const litryn_semantic_numbers *of;
    litryn_semantic_near near;
    litryn_driver_reader reader;
    litryn_vector text; /* char */
} label_reader;

static litryn_result label_reader_init(label_reader *r, const litryn_semantic_numbers *of,
                                       litryn_allocator a)
{
    *r = (label_reader){.of = of};
    return litryn_vector_init(&r->text, a, 1, 1);
}

/* The label of entry `at`, NUL-ended after those before it, `*from` where it begins; the number in
 * it told apart, as whoever shows that alone reads it. */
static litryn_result label_read(label_reader *r, placed_entry at, size_t *from)
{
    litryn_semantic_span number;
    bool any = false;
    *from = r->text.length;
    TRY(litryn_semantic_label_at(r->of, &r->near, at, &r->text, &number, &any));
    TRY(litryn_vector_append(&r->text, "", 1));
    return litryn_vector_append(&r->text, (const char *)&number, sizeof(number));
}

static bool label_same(const label_reader *a, size_t at, const label_reader *b, size_t other)
{
    const char *x = (const char *)a->text.data + at;
    const char *y = (const char *)b->text.data + other;
    const size_t length = strlen(x);
    return length == strlen(y) && !memcmp(x, y, length + 1 + sizeof(litryn_semantic_span));
}

/* Whether the same is round piece `i` of the one and piece `j` of the other. */
static bool round_same(label_reader *a, size_t i, label_reader *b, size_t j)
{
    return litryn_semantic_enclosure_same(round_at(a->of->pieces, &a->reader, i),
                                          round_at(b->of->pieces, &b->reader, j));
}

static bool origin_same(litryn_authored_origin a, litryn_authored_origin b)
{
    return a.role == b.role && a.source_entry == b.source_entry && a.start == b.start &&
           a.length == b.length && a.occurrence == b.occurrence;
}

/* Whether what readers read of two entries is the same but their labels: all but where they are
 * written, and which of its piece's records an item's parent is. */
static bool reading_same(const litryn_semantic_entry *a, const litryn_semantic_entry *b)
{
    return a->kind == b->kind && a->story == b->story && a->level == b->level &&
           a->numbered == b->numbered && a->reading == b->reading && a->listed == b->listed &&
           a->non_printing == b->non_printing && a->pictureless == b->pictureless &&
           a->start == b->start && a->unmarked == b->unmarked &&
           litryn_semantic_same_numbering(&a->numbering, &b->numbering) &&
           same_name(a->label, b->label) && same_name(a->style, b->style) &&
           same_name(a->title, b->title) && same_name(a->figure_kind, b->figure_kind);
}

/* Whether two entries take the same label where the same is counted before their pieces. */
static bool counted_same(const litryn_semantic_entry *a, const litryn_semantic_entry *b)
{
    return a->kind == b->kind && a->level == b->level && a->numbered == b->numbered &&
           a->value == b->value && a->set == b->set &&
           litryn_semantic_same_numbering(&a->numbering, &b->numbering) &&
           same_name(a->figure_kind, b->figure_kind);
}

static bool reference_same(const litryn_semantic_reference *a, const litryn_semantic_reference *b)
{
    return a->story == b->story && a->generated == b->generated && a->link == b->link &&
           a->url == b->url && a->numbered == b->numbered && a->titled == b->titled &&
           same_name(a->label, b->label);
}

static bool issue_same(const litryn_semantic_issue *a, const litryn_semantic_issue *b)
{
    return a->kind == b->kind && a->code == b->code && same_name(a->label, b->label);
}

/* Whether the items of two pieces are counted with one list: an edit may read its body anew and
 * leave them. */
static bool list_same(const piece *a, const piece *b)
{
    return !a->list == !b->list && (!a->list || a->list->of.inner.index == b->list->of.inner.index);
}

/* Two pieces of the same records, each at the same place in its item. */
static bool piece_same(const piece *a, const piece *b)
{
    bool same = a->from.identity == b->from.identity && a->from.story == b->from.story &&
                a->from.feet == b->from.feet && a->from.ends == b->from.ends &&
                a->from.collector == b->from.collector && a->from.resumes == b->from.resumes &&
                a->from.breaks == b->from.breaks && a->flags == b->flags &&
                a->entry_count == b->entry_count && a->issue_count == b->issue_count &&
                a->reference_count == b->reference_count && a->empty_count == b->empty_count &&
                a->byline_count == b->byline_count && list_same(a, b) &&
                !mark_any(a->from.from, b->from.from) && !mark_any(a->from.to, b->from.to);
    for (size_t i = 0; same && i < a->entry_count; ++i)
    {
        const litryn_semantic_entry *e = a->entries + i;
        const litryn_semantic_entry *o = b->entries + i;
        same = e->node.index == o->node.index && e->item.index == o->item.index &&
               e->generated == o->generated && litryn_semantic_same_made(e->made, o->made) &&
               e->parent == o->parent && e->owner == o->owner &&
               origin_same(e->in_item, o->in_item) &&
               origin_same(e->label_in_item, o->label_in_item) &&
               origin_same(e->text_in_item, o->text_in_item) && counted_same(e, o) &&
               reading_same(e, o);
    }
    for (size_t i = 0; same && i < a->issue_count; ++i)
    {
        same = issue_same(a->issues + i, b->issues + i) &&
               origin_same(a->issues[i].origin, b->issues[i].origin);
    }
    for (size_t i = 0; same && i < a->reference_count; ++i)
    {
        same = reference_same(a->references + i, b->references + i) &&
               origin_same(a->references[i].in_item, b->references[i].in_item) &&
               origin_same(a->references[i].target_in_item, b->references[i].target_in_item);
    }
    for (size_t i = 0; same && i < a->empty_count; ++i)
    {
        same = origin_same(a->empty_bodies[i], b->empty_bodies[i]);
    }
    for (size_t i = 0; same && i < a->byline_count; ++i)
    {
        same = a->bylines[i].author == b->bylines[i].author &&
               same_name(a->bylines[i].text, b->bylines[i].text);
    }
    /* What its calls drew, and those not run to their end, are its facts' own. */
    return same && (!(a->flags & (HAS_DRAWING | HAS_STOPPED)) || a->from.facts == b->from.facts ||
                    litryn_semantic_facts_equal(a->from.facts, b->from.facts));
}

/* Two indexes' pieces, what is round each and what its entries' labels are told to be. */
static litryn_result pieces_same(const litryn_semantic_numbers *a, const litryn_semantic_numbers *b,
                                 litryn_allocator allocator, bool *same)
{
    label_reader x = {0};
    label_reader y = {0};
    TRY(label_reader_init(&x, a, allocator));
    TRY(label_reader_init(&y, b, allocator));
    litryn_result r = LITRYN_OK;
    const size_t count = litryn_driver_sequence_count(a->pieces);
    *same = count == litryn_driver_sequence_count(b->pieces);
    for (size_t i = 0; r == LITRYN_OK && *same && i < count; ++i)
    {
        const piece *p = piece_at(a->pieces, &x.reader, i);
        const piece *q = piece_at(b->pieces, &y.reader, i);
        *same = round_same(&x, i, &y, i) && piece_same(p, q);
        x.text.length = y.text.length = 0;
        for (size_t k = 0; r == LITRYN_OK && *same && k < p->entry_count; ++k)
        {
            size_t at = 0;
            size_t other = 0;
            r = label_read(&x, (placed_entry){i, k, p}, &at);
            r = r == LITRYN_OK ? label_read(&y, (placed_entry){i, k, q}, &other) : r;
            *same = r == LITRYN_OK && label_same(&x, at, &y, other);
        }
    }
    litryn_vector_destroy(&x.text);
    litryn_vector_destroy(&y.text);
    return r;
}

static bool findings_same(const diagnosis *a, const diagnosis *b)
{
    const finding *x = a->findings.data;
    const finding *y = b->findings.data;
    bool same = a->findings.length == b->findings.length;
    for (size_t i = 0; same && i < a->findings.length; ++i)
    {
        same = x[i].identity == y[i].identity && x[i].at == y[i].at && x[i].of == y[i].of &&
               issue_same(&x[i].issue, &y[i].issue);
    }
    return same;
}

bool litryn_semantic_index_equal(const litryn_semantic_index *a, const litryn_semantic_index *b)
{
    bool same = false;
    return pieces_same(a->numbers, b->numbers, a->allocator, &same) == LITRYN_OK && same &&
           findings_same(a->numbers->found, b->numbers->found) && a->calls == b->calls &&
           a->pictureless == b->pictureless && same_name(a->title, b->title) &&
           same_name(a->authors, b->authors);
}

static void piece_shape(void *user, const litryn_driver_chunk *chunk, litryn_u64 *shape)
{
    (void)user;
    *shape = chunk->identity;
}

/* A piece made again as it was stands for the one held, whose facts it then keeps: what says the
 * same is known by them (litryn_semantic_numbers_differ). Not so of one with a call or with text
 * too deep to read: what those hold may differ where their facts do not. */
static litryn_result piece_equal(void *user, const litryn_driver_chunk *made,
                                 const litryn_driver_chunk *candidate, bool *equal)
{
    (void)user;
    const piece *a = made->record;
    const piece *b = candidate->record;
    const litryn_semantic_facts *f = a->from.facts;
    *equal = piece_same(a, b) && a->round == b->round &&
             (f == b->from.facts || (f && b->from.facts && !f->deep && !f->all.calls &&
                                     litryn_semantic_facts_equal(f, b->from.facts)));
    return LITRYN_OK;
}

/* Whether the last pieces' calls were read by the names there are now. */
static bool names_stand(const work *w, const litryn_semantic_numbers *last)
{
    return w->names.length == last->names.length &&
           (!w->names.length || !memcmp(w->names.data, last->names.data, w->names.length));
}

static bool stories_stand(const litryn_semantic_request *q, const litryn_semantic_numbers *last)
{
    const story_row *rows = last->stories.data;
    bool same = last->stories.length == q->count;
    for (size_t s = 0; same && s < q->count; ++s)
    {
        same = rows[s].story == q->stories[s].story && rows[s].reading == q->stories[s].reading &&
               rows[s].non_printing == q->stories[s].non_printing &&
               rows[s].repeated == q->stories[s].repeated &&
               litryn_authored_handle_equal(rows[s].body, q->stories[s].body);
    }
    return same;
}

/* The last index's pieces with those the request's splices replaced made again, and each what is
 * round it reaches: *out, and in `ranges` where. NULL when they do not follow from it. */
static litryn_result derived_pieces(work *w, const litryn_semantic_index *x,
                                    litryn_driver_sequence **out, litryn_vector *ranges)
{
    const litryn_semantic_request *q = w->request;
    const litryn_semantic_numbers *last = q->last;
    *out = NULL;
    if (!last || !q->spliced || !stories_stand(q, last) ||
        !litryn_semantic_rules_stand(last->rules, &x->styles) || !names_stand(w, last))
    {
        return LITRYN_OK;
    }
    splicing p;
    litryn_vector positions;
    litryn_vector kept;
    TRY(splicing_init(&p, w->allocator, last->pieces));
    TRY(litryn_vector_init(&positions, w->allocator, sizeof(size_t), _Alignof(size_t)));
    TRY(parts_init(&kept, w->allocator));
    litryn_result r = LITRYN_OK;
    w->rules = last->rules;
    w->last = last->pieces;
    bool stated = true;
    w->order.length = 0;
    for (size_t i = 0; r == LITRYN_OK && stated && i < q->splice_count; ++i)
    {
        litryn_semantic_splice e = q->splices[i];
        const size_t had = kept.length;
        if (e.whole)
        {
            litryn_vector parts;
            r = story_parts(q, w->allocator, e.story, &parts);
            if (r != LITRYN_OK)
            {
                break;
            }
            r = parts.length ? litryn_vector_append(&kept, parts.data, parts.length) : LITRYN_OK;
            if (r != LITRYN_OK)
            {
                parts_drop(&parts);
                break;
            }
            litryn_vector_destroy(&parts); /* `kept` has their holds. */
            e.first = 0;
            e.count = kept.length - had;
            e.parts = e.count ? (const litryn_semantic_facts *const *)kept.data + had : NULL;
        }
        r = splice_sources(w, &e, &p, &stated);
    }
    r = r == LITRYN_OK ? ends_stand(&p) : r;
    if (p.all.length > 1)
    {
        qsort(p.all.data, p.all.length, sizeof(replacement), by_place);
    }
    /* Each replaced piece, or for pieces only added the one after them. */
    const replacement *each = p.all.data;
    size_t from = 0;
    for (size_t i = 0; r == LITRYN_OK && stated && i < p.all.length; ++i)
    {
        const size_t end = each[i].first + (each[i].was ? each[i].was : 1);
        for (size_t at = each[i].first > from ? each[i].first : from; r == LITRYN_OK && at < end;
             ++at)
        {
            r = litryn_vector_append(&positions, &at, 1);
        }
        from = end > from ? end : from;
    }
    pieces_walk walk = {.w = w, .was = last->pieces, .all = p.all.data, .count = p.all.length};
    r = r == LITRYN_OK
            ? litryn_vector_init(&walk.ranges, w->allocator, sizeof(remade), _Alignof(remade))
            : r;
    if (r == LITRYN_OK && stated)
    {
        const litryn_driver_stage stage = {.user = &walk,
                                           .read = pieces_read,
                                           .make = pieces_make,
                                           .shape = piece_shape,
                                           .equal = piece_equal};
        const litryn_driver_change change = {.positions = positions.data,
                                             .position_count = positions.length};
        litryn_driver_report report = {0};
        r = litryn_driver_walk(w->allocator, last->pieces, &change, &stage, &report, out);
        w->compared = litryn_stage_sum(w->compared, report.equal_calls);
        if (r == LITRYN_OK && *out && !report.held && walk.ranges.length)
        {
            r = litryn_vector_append(ranges, walk.ranges.data, walk.ranges.length);
        }
        if (r != LITRYN_OK && *out)
        {
            litryn_driver_sequence_drop(*out);
            *out = NULL;
        }
    }
    litryn_vector_destroy(&walk.ranges);
    parts_drop(&kept);
    litryn_vector_destroy(&positions);
    splicing_destroy(&p);
    return r;
}

/* An entry of one of two indexes being compared, its place among those of the other, SIZE_MAX where
 * they have none of its name, and where its label is told (label_reader), SIZE_MAX where the two
 * have the same. */
typedef struct compared
{
    const litryn_semantic_entry *entry;
    size_t other, label;
} compared;

static bool compared_before(const void *context, size_t a, size_t b)
{
    const compared *c = context;
    return entry_before(c[a].entry, c[b].entry) || (a < b && !entry_before(c[b].entry, c[a].entry));
}

/* The entries of pieces [first, end) of `r`'s, their labels told by it unless they `stand`, and in
 * `order` their places here by what names them. */
static litryn_result compared_entries(label_reader *r, size_t first, size_t end, bool stand,
                                      litryn_vector *out, litryn_vector *order)
{
    out->length = order->length = r->text.length = 0;
    for (size_t i = first; i < end; ++i)
    {
        const piece *p = piece_at(r->of->pieces, &r->reader, i);
        for (size_t k = 0; k < p->entry_count; ++k)
        {
            compared c = {p->entries + k, SIZE_MAX, SIZE_MAX};
            TRY(stand ? LITRYN_OK : label_read(r, (placed_entry){i, k, p}, &c.label));
            TRY(litryn_vector_append(order, &out->length, 1));
            TRY(litryn_vector_append(out, &c, 1));
        }
    }
    litryn_semantic_sort_places(order->data, order->length, out->data, compared_before);
    return LITRYN_OK;
}

/* A count that has come to something else where the pieces stand: what in the last numbers and in
 * these, and of a level's headings how the last one there writes its number. */
typedef struct moved
{
    litryn_u64 what;
    unsigned was, now;
    unsigned char was_style, now_style;
} moved;

/* Numbers being compared with the last ones, from which they were made: what tells the labels of
 * both, the entries of a range made again, the counts that are `moved` after it, and whether what
 * is wrong with either is found the same (`faces`). */
typedef struct comparing
{
    litryn_semantic_numbers *n;
    const litryn_semantic_numbers *last;
    label_reader old, now;
    litryn_vector was, is;             /* compared */
    litryn_vector was_order, is_order; /* size_t */
    litryn_vector counts;              /* litryn_u64: those a range may have moved. */
    litryn_vector moved;
    size_t compared;
    bool faces;
} comparing;

static litryn_result comparing_init(comparing *c, litryn_semantic_numbers *n,
                                    const litryn_semantic_numbers *last, litryn_allocator a)
{
    *c = (comparing){.n = n, .last = last, .faces = true};
    TRY(label_reader_init(&c->old, last, a));
    TRY(label_reader_init(&c->now, n, a));
    TRY(litryn_vector_init(&c->was, a, sizeof(compared), _Alignof(compared)));
    TRY(litryn_vector_init(&c->is, a, sizeof(compared), _Alignof(compared)));
    TRY(litryn_vector_init(&c->was_order, a, sizeof(size_t), _Alignof(size_t)));
    TRY(litryn_vector_init(&c->is_order, a, sizeof(size_t), _Alignof(size_t)));
    TRY(litryn_vector_init(&c->counts, a, sizeof(litryn_u64), _Alignof(litryn_u64)));
    return litryn_vector_init(&c->moved, a, sizeof(moved), _Alignof(moved));
}

static void comparing_destroy(comparing *c)
{
    litryn_vector *all[] = {&c->old.text,  &c->now.text, &c->was,    &c->is,
                            &c->was_order, &c->is_order, &c->counts, &c->moved};
    for (size_t i = 0; i < sizeof(all) / sizeof(*all); ++i)
    {
        litryn_vector_destroy(all[i]);
    }
}

/* Whether the entries read the same and have the same label. */
static bool read_same(const comparing *c, const compared *a, const compared *b)
{
    return reading_same(a->entry, b->entry) &&
           (a->label == SIZE_MAX || label_same(&c->old, a->label, &c->now, b->label));
}

/* Whether both have a label or neither. */
static bool labelled_same(const comparing *c, const compared *a, const compared *b)
{
    return a->label == SIZE_MAX || !((const char *)c->old.text.data)[a->label] ==
                                       !((const char *)c->now.text.data)[b->label];
}

/* What a listing of its kind reads of two entries is the same. */
static bool listing_same(const comparing *c, const compared *was, const compared *is)
{
    const litryn_semantic_entry *a = was->entry;
    const litryn_semantic_entry *b = is->entry;
    return !entry_before(a, b) && !entry_before(b, a) && a->level == b->level &&
           a->reading == b->reading && a->listed == b->listed && a->numbered == b->numbered &&
           labelled_same(c, was, is) && !named(a->title) == !named(b->title) &&
           same_name(a->figure_kind, b->figure_kind);
}

/* The kinds whose entries differ, in their order, in what a listing reads. */
static unsigned listings_changed(const comparing *c)
{
    const litryn_vector *was = &c->was;
    const litryn_vector *now = &c->is;
    const compared *a = was->data;
    const compared *b = now->data;
    unsigned changed = 0;
    for (unsigned kind = 0; kind <= LITRYN_SEMANTIC_EQUATION; ++kind)
    {
        size_t i = 0;
        size_t j = 0;
        for (;; ++i, ++j)
        {
            while (i < was->length && a[i].entry->kind != kind)
            {
                ++i;
            }
            while (j < now->length && b[j].entry->kind != kind)
            {
                ++j;
            }
            if (i == was->length || j == now->length || !listing_same(c, a + i, b + j))
            {
                break;
            }
        }
        changed |= i < was->length || j < now->length ? 1u << kind : 0;
    }
    return changed;
}

/* Whether what is wrong with pieces is found the same but for which entries have a label: their
 * entries' ids and what they have, their references and their own problems, wherever each stands.
 */
static bool face_same(const piece *a, const piece *b)
{
    bool same = a->from.identity == b->from.identity && a->entry_count == b->entry_count &&
                a->issue_count == b->issue_count && a->reference_count == b->reference_count;
    for (size_t i = 0; same && i < a->entry_count; ++i)
    {
        const litryn_semantic_entry *e = a->entries + i;
        const litryn_semantic_entry *o = b->entries + i;
        same = e->kind == o->kind && e->level == o->level && e->unmarked == o->unmarked &&
               e->non_printing == o->non_printing && !named(e->title) == !named(o->title) &&
               same_name(e->label, o->label);
    }
    for (size_t i = 0; same && i < a->issue_count; ++i)
    {
        same = issue_same(a->issues + i, b->issues + i);
    }
    for (size_t i = 0; same && i < a->reference_count; ++i)
    {
        same = reference_same(a->references + i, b->references + i);
    }
    return same;
}

static int by_key(const void *a, const void *b)
{
    const litryn_u64 x = *(const litryn_u64 *)a;
    const litryn_u64 y = *(const litryn_u64 *)b;
    return (x > y) - (x < y);
}

/* Keys (litryn_u64) made ascending, each once. */
static void keys_settle(litryn_vector *of)
{
    litryn_u64 *keys = of->data;
    size_t kept = of->length != 0;
    size_t rising = 1; /* As they mostly come. */
    while (rising < of->length && keys[rising - 1] <= keys[rising])
    {
        ++rising;
    }
    if (rising < of->length)
    {
        qsort(keys, of->length, sizeof(*keys), by_key);
    }
    for (size_t i = 1; i < of->length; ++i)
    {
        if (keys[i] != keys[kept - 1])
        {
            keys[kept++] = keys[i];
        }
    }
    of->length = kept;
}

/* An entry's element, stated as changed; nothing for one without a number. */
static litryn_result state_element(litryn_semantic_numbers *n, const litryn_semantic_entry *e)
{
    const litryn_u64 element = litryn_semantic_element(e->node, e->made);
    return element ? litryn_vector_append(&n->changed, &element, 1) : LITRYN_OK;
}

/* An entry's id, stated as one that may name another entry; nothing for one without. */
static litryn_result state_id(litryn_semantic_numbers *n, const litryn_semantic_entry *e)
{
    const litryn_u64 key = e && named(e->label) ? label_key(e->label) : 0;
    return key ? litryn_vector_append(&n->ids, &key, 1) : LITRYN_OK;
}

/* Whether the entries that both have stand in another order in one than in the other. An id names
 * the first of those written with it, so entries only moved along together keep what theirs name.
 */
static bool order_changed(const litryn_vector *was)
{
    const compared *a = was->data;
    size_t past = 0; /* The place among the others after the last one met. */
    for (size_t i = 0; i < was->length; ++i)
    {
        if (a[i].other != SIZE_MAX)
        {
            if (a[i].other < past)
            {
                return true;
            }
            past = a[i].other + 1;
        }
    }
    return false;
}

/* The next \\title or \\author line of pieces [*at, end), which *at and *k move past; NULL for
 * none. */
static const litryn_semantic_byline *next_byline(const litryn_driver_sequence *pieces,
                                                 litryn_driver_reader *reader, size_t end,
                                                 size_t *at, size_t *k)
{
    *at = *at < end && !*k ? litryn_driver_sequence_find_flagged(pieces, *at, HAS_BYLINE) : *at;
    if (*at >= end)
    {
        return NULL;
    }
    const piece *p = piece_at(pieces, reader, *at);
    const litryn_semantic_byline *line = p->bylines + (*k)++;
    if (*k == p->byline_count)
    {
        *k = 0;
        ++*at;
    }
    return line;
}

/* Whether the \\title and the \\author lines of pieces [i, end) of `a` read as those of [j, stop)
 * of `b`. */
static bool bylines_same(const litryn_driver_sequence *a, size_t i, size_t end,
                         const litryn_driver_sequence *b, size_t j, size_t stop)
{
    litryn_driver_reader old = {0};
    litryn_driver_reader now = {0};
    size_t k = 0;
    size_t m = 0;
    for (;;)
    {
        const litryn_semantic_byline *x = next_byline(a, &old, end, &i, &k);
        const litryn_semantic_byline *y = next_byline(b, &now, stop, &j, &m);
        if (!x || !y)
        {
            return x == y;
        }
        if (x->author != y->author || !same_name(x->text, y->text))
        {
            return false;
        }
    }
}

/* Whether two entries have one name. */
static bool one_name(const litryn_semantic_entry *a, const litryn_semantic_entry *b)
{
    return !entry_before(a, b) && !entry_before(b, a);
}

/* The entries of story `story` differ from the last's. */
static void story_differs(litryn_semantic_numbers *n, size_t story)
{
    const size_t s = story_place(n, story);
    if (s != SIZE_MAX)
    {
        ((story_row *)n->stories.data)[s].alike = n->id;
    }
}

/* Notes which stories' entries differ in a range made again. */
static void stories_compared(comparing *c)
{
    const compared *a = c->was.data;
    const compared *b = c->is.data;
    size_t story = SIZE_MAX; /* The last one noted. */
    for (size_t i = 0; i < c->was.length || i < c->is.length; ++i)
    {
        const compared *x = i < c->was.length ? a + i : NULL;
        const compared *y = i < c->is.length ? b + i : NULL;
        if (x && y && one_name(x->entry, y->entry) && read_same(c, x, y))
        {
            continue;
        }
        c->n->alike = c->n->id;
        const compared *of[2] = {x, y};
        for (size_t k = 0; k < 2; ++k)
        {
            if (of[k] && of[k]->entry->story != story)
            {
                story = of[k]->entry->story;
                story_differs(c->n, story);
            }
        }
    }
}

/* Pieces [first, end) of the last index and [at, at + made) of this one, which stand in their
 * place. */
typedef struct range_compared
{
    size_t first, end, at, made;
} range_compared;

/* Whether what the range's pieces count is what those they replaced did, each its own, and nothing
 * before them has moved: then every label in it and after it stands. */
static bool counts_stand(comparing *c, const range_compared *r)
{
    bool same = !c->moved.length && r->made == r->end - r->first;
    for (size_t i = 0; same && i < r->made; ++i)
    {
        const piece *p = piece_at(c->last->pieces, &c->old.reader, r->first + i);
        const piece *q = piece_at(c->n->pieces, &c->now.reader, r->at + i);
        same = p->entry_count == q->entry_count &&
               round_same(&c->old, r->first + i, &c->now, r->at + i);
        for (size_t k = 0; same && k < p->entry_count; ++k)
        {
            same = counted_same(p->entries + k, q->entries + k);
        }
    }
    return same;
}

/* What a piece of a range counts, and what its headings begin again, may have moved past it. */
static litryn_result counts_of(comparing *c, const piece *p)
{
    const size_t kinds = c->n->rules->kinds.length;
    for (size_t k = 0; k < p->tally_count; ++k)
    {
        const litryn_u64 what = p->tallies[k].what;
        TRY(litryn_vector_append(&c->counts, &what, 1));
        const unsigned level = counted_of(what) == COUNTED_HEADINGS ? (litryn_u32)what : 0;
        for (size_t other = 0; level && other < 10 + kinds; ++other)
        {
            const litryn_u64 again =
                other < 6    ? counted_what(COUNTED_HEADINGS, (litryn_u32)other + 1)
                : other == 6 ? counted_what(COUNTED_TABLES, 0)
                : other == 7 ? counted_what(COUNTED_EQUATIONS, 0)
                : other < 10 ? counted_what(COUNTED_NOTES, (litryn_u32)other - 8)
                             : counted_what(COUNTED_FIGURES, (litryn_u32)other - 10);
            TRY(litryn_semantic_restarts(c->n->rules, again, level)
                    ? litryn_vector_append(&c->counts, &again, 1)
                    : LITRYN_OK);
        }
    }
    return LITRYN_OK;
}

/* Which counts have moved where the range ends: of those that had where it began and those its
 * pieces, the old and the new, count or begin again. */
static litryn_result counts_moved(comparing *c, const range_compared *r)
{
    c->counts.length = 0;
    const moved *had = c->moved.data;
    for (size_t k = 0; k < c->moved.length; ++k)
    {
        TRY(litryn_vector_append(&c->counts, &had[k].what, 1));
    }
    c->moved.length = 0;
    const size_t next = r->at + r->made;
    if (next == litryn_driver_sequence_count(c->n->pieces))
    {
        return LITRYN_OK; /* Nothing stands after it. */
    }
    for (size_t i = r->first; i < r->end; ++i)
    {
        TRY(counts_of(c, piece_at(c->last->pieces, &c->old.reader, i)));
    }
    for (size_t i = r->at; i < next; ++i)
    {
        TRY(counts_of(c, piece_at(c->n->pieces, &c->now.reader, i)));
    }
    keys_settle(&c->counts);
    const litryn_u64 *what = c->counts.data;
    for (size_t k = 0; k < c->counts.length; ++k)
    {
        moved m = {.what = what[k]};
        m.was = litryn_semantic_counted(c->last, &c->old.near, r->end, m.what, &m.was_style);
        m.now = litryn_semantic_counted(c->n, &c->now.near, next, m.what, &m.now_style);
        TRY(m.was != m.now || m.was_style != m.now_style ? litryn_vector_append(&c->moved, &m, 1)
                                                         : LITRYN_OK);
    }
    return LITRYN_OK;
}

static bool accept_any(void *user, size_t i, const void *record)
{
    (void)user;
    (void)i;
    (void)record;
    return true;
}

/* The first piece from `from` on that is found by `key`; the count of pieces for none. */
static size_t keyed_from(const litryn_driver_sequence *pieces, litryn_u64 key, size_t from)
{
    const size_t i = litryn_driver_sequence_lookup(pieces, key, from, accept_any, NULL);
    return i == SIZE_MAX || i < from ? litryn_driver_sequence_count(pieces) : i;
}

/* The pieces from `from` on whose labels a moved count can reach end before this one: with the
 * first that begins it again, with its list, or where a text begins that starts afresh. */
static size_t moved_end(const comparing *c, const moved *m, size_t from)
{
    const litryn_driver_sequence *pieces = c->n->pieces;
    const size_t count = litryn_driver_sequence_count(pieces);
    if (counted_of(m->what) == COUNTED_ITEMS)
    {
        /* The text round a list is taken up behind its body, or a note's is. */
        const litryn_u64 body = (litryn_u64)(litryn_u32)m->what + 1;
        size_t end = litryn_driver_sequence_named(pieces, ID_PART(0) | body);
        end = end == SIZE_MAX ? litryn_driver_sequence_named(pieces, ID_BODY | body) : end;
        return end == SIZE_MAX ? count : end;
    }
    size_t end = m->was == m->now ? from : keyed_from(pieces, started_key(m->what), from);
    for (litryn_u32 level = 1; m->was != m->now && level <= 6; ++level)
    {
        if (litryn_semantic_restarts(c->n->rules, m->what, level))
        {
            const size_t at =
                keyed_from(pieces, tally_key(counted_what(COUNTED_HEADINGS, level)), from);
            end = at < end ? at : end;
        }
    }
    if (m->was_style != m->now_style)
    {
        const size_t at = keyed_from(pieces, tally_key(m->what), from);
        end = at > end ? at : end;
    }
    const story_row *rows = c->n->stories.data;
    litryn_driver_reader reader = {0};
    size_t story = piece_at(pieces, &reader, from)->from.story + 1;
    while (story < c->n->stories.length && !rows[story].repeated)
    {
        ++story;
    }
    size_t first = count;
    size_t last = 0;
    if (story < c->n->stories.length)
    {
        (void)litryn_semantic_story_pieces(pieces, story, &first, &last);
    }
    end = end < count ? end + 1 : count;
    return end < first ? end : first;
}

/* Whether entry `at`, which stands, has a label now and had none, or had one: letters have no zero,
 * so a label that shows it comes and goes. */
static litryn_result label_turns(comparing *c, placed_entry at, bool *turns)
{
    const litryn_semantic_entry *e = at.of->entries + at.k;
    const litryn_u64 element = litryn_semantic_element(e->node, e->made);
    placed_entry before = at;
    litryn_semantic_span number;
    bool was = false;
    bool now = false;
    TRY(litryn_semantic_label_at(c->n, &c->now.near, at, NULL, &number, &now));
    *turns = !litryn_semantic_find_placed(c->last, &c->old.near, element, &before);
    TRY(*turns ? LITRYN_OK
               : litryn_semantic_label_at(c->last, &c->old.near, before, NULL, &number, &was));
    *turns = *turns || was != now;
    return LITRYN_OK;
}

/* States each element of pieces [from, end), which stand, whose label is told from a moved count:
 * no piece is made again for it, only passed. */
static litryn_result state_moved(comparing *c, size_t from, size_t end)
{
    static const litryn_semantic_kind kinds[] = {[COUNTED_HEADINGS] = LITRYN_SEMANTIC_HEADING,
                                                 [COUNTED_FIGURES] = LITRYN_SEMANTIC_FIGURE,
                                                 [COUNTED_TABLES] = LITRYN_SEMANTIC_TABLE,
                                                 [COUNTED_EQUATIONS] = LITRYN_SEMANTIC_EQUATION,
                                                 [COUNTED_NOTES] = LITRYN_SEMANTIC_NOTE,
                                                 [COUNTED_ITEMS] = LITRYN_SEMANTIC_ITEM};
    const litryn_driver_sequence *pieces = c->n->pieces;
    const moved *all = c->moved.data;
    size_t story = SIZE_MAX; /* The last one noted. */
    for (size_t k = 0; from < end && k < c->moved.length; ++k)
    {
        const moved *m = all + k;
        const count_kind kind = counted_of(m->what);
        const bool zero =
            (!m->was || !m->now) && (kind == COUNTED_HEADINGS || kind == COUNTED_ITEMS);
        const litryn_u64 any = HAS(kinds[kind]) | (kind == COUNTED_HEADINGS ? HAS_OTHERS : 0);
        size_t stop = moved_end(c, m, from);
        stop = stop < end ? stop : end;
        for (size_t i = from; i < stop; ++i)
        {
            const piece *p = piece_at(pieces, &c->now.reader, i);
            if (!(p->flags & any))
            {
                i = litryn_driver_sequence_find_flagged(pieces, i, any) - 1;
                continue;
            }
            for (size_t j = 0; j < p->entry_count; ++j)
            {
                const litryn_semantic_entry *e = p->entries + j;
                if (!litryn_semantic_told_from(c->n, &c->now.reader, (placed_entry){i, j, p},
                                               m->what, m->was == m->now))
                {
                    continue;
                }
                TRY(state_element(c->n, e));
                ++c->compared;
                bool turns = false;
                TRY(zero ? label_turns(c, (placed_entry){i, j, p}, &turns) : LITRYN_OK);
                c->faces = c->faces && !turns;
                c->n->listings |= turns && litryn_semantic_kind_listed(e->kind) ? 1u << e->kind : 0;
                if (e->story != story)
                {
                    story = e->story;
                    story_differs(c->n, story);
                }
                c->n->alike = c->n->id;
            }
        }
    }
    return LITRYN_OK;
}

/* States what changed in a range made again: each element whose entry readers read otherwise, the
 * ids given, taken or moved among the entries sharing them, and the listings that differ. */
static litryn_result state_range(comparing *c, const range_compared *r)
{
    litryn_semantic_numbers *n = c->n;
    const bool stand = counts_stand(c, r);
    c->faces = c->faces && r->made == r->end - r->first;
    for (size_t i = 0; c->faces && i < r->made; ++i)
    {
        c->faces = face_same(piece_at(c->last->pieces, &c->old.reader, r->first + i),
                             piece_at(n->pieces, &c->now.reader, r->at + i));
    }
    TRY(compared_entries(&c->old, r->first, r->end, stand, &c->was, &c->was_order));
    TRY(compared_entries(&c->now, r->at, r->at + r->made, stand, &c->is, &c->is_order));
    compared *a = c->was.data;
    const compared *b = c->is.data;
    const size_t *p = c->was_order.data;
    const size_t *q = c->is_order.data;
    c->compared += c->is.length;
    for (size_t i = 0; c->faces && i < c->is.length; ++i)
    {
        c->faces = labelled_same(c, a + i, b + i); /* As many, each its own. */
    }
    for (size_t i = 0, j = 0; i < c->was.length || j < c->is.length;)
    {
        const bool had = i < c->was.length;
        const bool has = j < c->is.length;
        const bool only_old = had && (!has || entry_before(a[p[i]].entry, b[q[j]].entry));
        const bool both = had && has && !only_old && !entry_before(b[q[j]].entry, a[p[i]].entry);
        if (!both || !read_same(c, a + p[i], b + q[j]))
        {
            TRY(state_element(n, only_old ? a[p[i]].entry : b[q[j]].entry));
        }
        if (!both || !same_name(a[p[i]].entry->label, b[q[j]].entry->label))
        {
            TRY(both || only_old ? state_id(n, a[p[i]].entry) : LITRYN_OK);
            TRY(only_old ? LITRYN_OK : state_id(n, b[q[j]].entry));
        }
        if (both)
        {
            a[p[i]].other = q[j];
        }
        i += both || only_old;
        j += both || !only_old;
    }
    const bool reordered = order_changed(&c->was);
    for (size_t j = 0; reordered && j < c->is.length; ++j)
    {
        TRY(state_id(n, b[j].entry));
    }
    n->listings |= listings_changed(c);
    stories_compared(c);
    if (!bylines_same(c->last->pieces, r->first, r->end, n->pieces, r->at, r->at + r->made))
    {
        n->alike = n->id;
    }
    return stand ? LITRYN_OK : counts_moved(c, r);
}

/* States in `n` what changed since `last` where `ranges` made pieces again, and past them where
 * what they count is told of others.
 * *faces: whether what is wrong with either is found the same. */
static litryn_result state_changes(work *w, litryn_semantic_numbers *n,
                                   const litryn_semantic_numbers *last, const litryn_vector *ranges,
                                   bool *faces)
{
    comparing c;
    litryn_result r = comparing_init(&c, n, last, w->allocator);
    const remade *each = ranges->data;
    size_t shift = 0; /* Of the pieces after a range, modulo SIZE_MAX + 1. */
    for (size_t k = 0; r == LITRYN_OK && k < ranges->length; ++k)
    {
        const range_compared range = {each[k].first, each[k].end, each[k].first + shift,
                                      each[k].made};
        r = state_range(&c, &range);
        shift += each[k].made - (each[k].end - each[k].first);
        const size_t next = k + 1 < ranges->length ? each[k + 1].first + shift
                                                   : litryn_driver_sequence_count(n->pieces);
        r = r == LITRYN_OK ? state_moved(&c, range.at + range.made, next) : r;
    }
    w->compared = litryn_stage_sum(w->compared, c.compared);
    *faces = c.faces;
    comparing_destroy(&c);
    keys_settle(&n->changed);
    keys_settle(&n->ids);
    return r;
}

void litryn_semantic_numbers_hold(const litryn_semantic_numbers *n)
{
    if (n)
    {
        ++((litryn_semantic_numbers *)n)->holders;
    }
}

void litryn_semantic_numbers_drop(const litryn_semantic_numbers *held)
{
    litryn_semantic_numbers *n = (litryn_semantic_numbers *)held;
    if (!n || --n->holders)
    {
        return;
    }
    const litryn_allocator a = n->allocator;
    if (n->line && !--n->line->holders)
    {
        litryn_deallocate(a, n->line, sizeof(lineage), _Alignof(lineage));
    }
    litryn_driver_sequence_drop(n->pieces);
    litryn_semantic_rules_drop(n->rules);
    litryn_semantic_diagnosis_drop(n->found);
    litryn_vector_destroy(&n->stories);
    litryn_vector_destroy(&n->names);
    litryn_vector_destroy(&n->changed);
    litryn_vector_destroy(&n->ids);
    litryn_deallocate(a, n, sizeof(*n), _Alignof(litryn_semantic_numbers));
}

/* Numbers with nothing in them yet, of `line` when given, held once. */
static litryn_result numbers_make(litryn_allocator a, lineage *line, litryn_semantic_numbers **out)
{
    void *memory = NULL;
    TRY(litryn_allocate(a, sizeof(litryn_semantic_numbers), _Alignof(litryn_semantic_numbers),
                        &memory));
    litryn_semantic_numbers *n = memory;
    *n = (litryn_semantic_numbers){.allocator = a, .holders = 1};
    litryn_result r = litryn_vector_init(&n->stories, a, sizeof(story_row), _Alignof(story_row));
    r = r == LITRYN_OK ? litryn_vector_init(&n->names, a, 1, 1) : r;
    r = r == LITRYN_OK
            ? litryn_vector_init(&n->changed, a, sizeof(litryn_u64), _Alignof(litryn_u64))
            : r;
    r = r == LITRYN_OK ? litryn_vector_init(&n->ids, a, sizeof(litryn_u64), _Alignof(litryn_u64))
                       : r;
    if (r == LITRYN_OK && line)
    {
        n->line = line;
        ++line->holders;
    }
    else if (r == LITRYN_OK)
    {
        memory = NULL;
        r = litryn_allocate(a, sizeof(lineage), _Alignof(lineage), &memory);
        if (r == LITRYN_OK)
        {
            n->line = memory;
            *n->line = (lineage){.holders = 1};
        }
    }
    if (r != LITRYN_OK)
    {
        litryn_semantic_numbers_drop(n);
        return r;
    }
    n->id = ++n->line->next;
    *out = n;
    return LITRYN_OK;
}

/* The first \\title read is the document's, and the authors are joined with ", " (LANGUAGE
 * "\\title, \\author"). */
static litryn_result add_byline(litryn_semantic_index *x, const litryn_semantic_byline *line)
{
    const char **now = line->author ? &x->authors : &x->title;
    if (!(*now)[0])
    {
        return litryn_held_text_copy(&x->text, line->text, now);
    }
    if (!line->author)
    {
        return LITRYN_OK;
    }
    const size_t had = strlen(*now);
    const size_t more = strlen(line->text);
    char *joined = NULL;
    TRY(more > SIZE_MAX - 2 - had ? LITRYN_ERROR_OVERFLOW : LITRYN_OK);
    TRY(litryn_held_text_make(&x->text, had + 2 + more, &joined));
    memcpy(joined, *now, had);
    memcpy(joined + had, ", ", 2);
    memcpy(joined + had + 2, line->text, more);
    *now = joined;
    return LITRYN_OK;
}

/* What the index says of itself, from its pieces' flags and those with a title or an author. */
static litryn_result summarize(litryn_semantic_index *x, const litryn_semantic_request *q)
{
    const litryn_driver_sequence *pieces = x->numbers->pieces;
    const size_t count = litryn_driver_sequence_count(pieces);
    const litryn_u64 flags = litryn_driver_sequence_flags(pieces);
    x->pictureless = (flags & HAS_PICTURELESS) != 0;
    x->calls = (flags & HAS_OPEN) != 0;
    x->title = x->authors = "";
    litryn_driver_reader reader = {0};
    for (size_t i = litryn_driver_sequence_find_flagged(pieces, 0, HAS_BYLINE); i < count;
         i = litryn_driver_sequence_find_flagged(pieces, i + 1, HAS_BYLINE))
    {
        const piece *p = piece_at(pieces, &reader, i);
        for (size_t k = 0; k < p->byline_count; ++k)
        {
            TRY(add_byline(x, p->bylines + k));
        }
    }
    x->stories.length = 0;
    for (size_t s = 0; s < q->count; ++s)
    {
        litryn_semantic_story story = q->stories[s];
        size_t first = 0;
        size_t end = 0;
        const bool any = litryn_semantic_story_pieces(pieces, s, &first, &end);
        story.entries = any && (flags & HAS_ENTRIES) &&
                        litryn_driver_sequence_find_flagged(pieces, first, HAS_ENTRIES) < end;
        story.calls = any && (flags & HAS_OPEN) &&
                      litryn_driver_sequence_find_flagged(pieces, first, HAS_OPEN) < end;
        story.names = any && (flags & HAS_NAME) &&
                      litryn_driver_sequence_find_flagged(pieces, first, HAS_NAME) < end;
        story.refers =
            any && (flags & (HAS_REFER | HAS_OPEN)) &&
            litryn_driver_sequence_find_flagged(pieces, first, HAS_REFER | HAS_OPEN) < end;
        TRY(litryn_vector_append(&x->stories, &story, 1));
    }
    return LITRYN_OK;
}

/* What the pieces of `n` were read by: the stories and the names. Until an entry is found to
 * differ from the last numbers', each story reads as it did there. */
static litryn_result state_read(const work *w, litryn_semantic_numbers *n)
{
    const litryn_semantic_request *q = w->request;
    const story_row *rows = q->last ? q->last->stories.data : NULL;
    n->alike = q->last ? q->last->alike : n->id;
    for (size_t s = 0; s < q->count; ++s)
    {
        const size_t at = story_place(q->last, q->stories[s].story);
        const story_row row = {.story = q->stories[s].story,
                               .body = q->stories[s].body,
                               .reading = q->stories[s].reading,
                               .non_printing = q->stories[s].non_printing,
                               .repeated = q->stories[s].repeated,
                               .alike = at == SIZE_MAX ? n->id : rows[at].alike};
        TRY(litryn_vector_append(&n->stories, &row, 1));
    }
    return w->names.length ? litryn_vector_append(&n->names, w->names.data, w->names.length)
                           : LITRYN_OK;
}

/* The numbers whose pieces are `*pieces`, taken, each range of `ranges` (none stated: every one)
 * made since the last. */
static litryn_result numbers_state(work *w, litryn_semantic_index *x, rules *by,
                                   litryn_driver_sequence **pieces, litryn_vector *ranges)
{
    const litryn_semantic_request *q = w->request;
    litryn_semantic_numbers *n = NULL;
    TRY(numbers_make(x->allocator, q->last ? q->last->line : NULL, &n));
    x->numbers = n;
    n->pieces = *pieces;
    *pieces = NULL;
    n->rules = by;
    ++by->holders;
    TRY(state_read(w, n));
    bool faces = false;
    if (q->last)
    {
        n->base = q->last->id;
        const remade every = {0, litryn_driver_sequence_count(q->last->pieces),
                              litryn_driver_sequence_count(n->pieces)};
        TRY(ranges->length ? LITRYN_OK : litryn_vector_append(ranges, &every, 1));
        TRY(state_changes(w, n, q->last, ranges, &faces));
    }
    TRY(summarize(x, q));
    return litryn_semantic_diagnose(x, n, q->last ? q->last->found : NULL, faces, x->calls,
                                    q->elements);
}

/* The last numbers again, or a like set where only the graph's elements changed. */
static litryn_result numbers_again(const work *w, litryn_semantic_index *x)
{
    const litryn_semantic_request *q = w->request;
    x->numbers = q->last;
    litryn_semantic_numbers_hold(q->last);
    TRY(summarize(x, q));
    litryn_semantic_numbers found = {.allocator = x->allocator, .pieces = q->last->pieces};
    TRY(litryn_semantic_diagnose(x, &found, q->last->found, true, x->calls, q->elements));
    if (found.found == q->last->found)
    {
        litryn_semantic_diagnosis_drop(found.found);
        return LITRYN_OK;
    }
    litryn_semantic_numbers *n = NULL;
    litryn_result r = numbers_make(x->allocator, q->last->line, &n);
    if (r != LITRYN_OK)
    {
        litryn_semantic_diagnosis_drop(found.found);
        return r;
    }
    /* Its entries are the last's: what changed since any other set stands with them. */
    n->id = q->last->id;
    n->base = q->last->base;
    n->listings = q->last->listings;
    n->found = found.found;
    n->pieces = q->last->pieces;
    litryn_driver_sequence_hold(n->pieces);
    n->rules = q->last->rules;
    ++n->rules->holders;
    litryn_semantic_numbers_drop(x->numbers);
    x->numbers = n;
    TRY(q->last->changed.length
            ? litryn_vector_append(&n->changed, q->last->changed.data, q->last->changed.length)
            : LITRYN_OK);
    TRY(q->last->ids.length ? litryn_vector_append(&n->ids, q->last->ids.data, q->last->ids.length)
                            : LITRYN_OK);
    return state_read(w, n);
}

/* The number of the first whose entries of story `story` read the same (story_row), 0 where it does
 * not read it. */
static litryn_u64 story_alike(const litryn_semantic_numbers *n, size_t story)
{
    const size_t s = story_place(n, story);
    return s == SIZE_MAX ? 0 : ((const story_row *)n->stories.data)[s].alike;
}

bool litryn_semantic_numbers_read_same(const litryn_semantic_numbers *a,
                                       const litryn_semantic_numbers *b, size_t story)
{
    const bool all = story == SIZE_MAX;
    if (a == b || !a || !b)
    {
        return a == b;
    }
    if (a->line == b->line)
    {
        return all ? a->alike == b->alike : story_alike(a, story) == story_alike(b, story);
    }
    const litryn_semantic_index of[2] = {{.numbers = a}, {.numbers = b}};
    size_t from[2] = {0, 0};
    size_t count[2] = {litryn_semantic_count(&of[0]), litryn_semantic_count(&of[1])};
    for (size_t s = 0; !all && s < 2; ++s)
    {
        (void)litryn_semantic_story_entries(&of[s], story, &from[s], &count[s]);
    }
    label_reader told[2];
    litryn_result r = label_reader_init(&told[0], a, a->allocator);
    r = label_reader_init(&told[1], b, a->allocator) == LITRYN_OK ? r
                                                                  : LITRYN_ERROR_INVALID_ARGUMENT;
    bool same = r == LITRYN_OK && count[0] == count[1] &&
                (!all || bylines_same(a->pieces, 0, litryn_driver_sequence_count(a->pieces),
                                      b->pieces, 0, litryn_driver_sequence_count(b->pieces)));
    litryn_semantic_cursor at = litryn_semantic_from(&of[0], from[0], 0);
    litryn_semantic_cursor there = litryn_semantic_from(&of[1], from[1], 0);
    for (size_t i = 0; same && i < count[0]; ++i)
    {
        const litryn_semantic_entry *e = litryn_semantic_next(&at);
        const litryn_semantic_entry *o = litryn_semantic_next(&there);
        const litryn_semantic_cursor *each[2] = {&at, &there};
        size_t label[2] = {0, 0};
        same = one_name(e, o) && reading_same(e, o);
        for (size_t s = 0; same && s < 2; ++s)
        {
            const placed_entry stands = {
                each[s]->piece, each[s]->place - each[s]->first,
                piece_at(told[s].of->pieces, &told[s].reader, each[s]->piece)};
            told[s].text.length = 0;
            same = label_read(&told[s], stands, &label[s]) == LITRYN_OK;
        }
        same = same && label_same(&told[0], label[0], &told[1], label[1]);
    }
    litryn_vector_destroy(&told[0].text);
    litryn_vector_destroy(&told[1].text);
    return same;
}

/* Whether every entry is found where it stands, by its node and by its place. */
static bool found_all(const litryn_semantic_index *x)
{
    litryn_semantic_cursor at = litryn_semantic_from(x, 0, 0);
    size_t place = 0;
    for (const litryn_semantic_entry *e; (e = litryn_semantic_next(&at)) != NULL; ++place)
    {
        if (at.place != place || litryn_semantic_at(x, place) != e ||
            litryn_semantic_place(x, e) != place ||
            (e->generated ? litryn_semantic_find_generated(x, e->made)
                          : litryn_semantic_find_node(x, e->node)) != e ||
            (e->label[0] && !litryn_semantic_find_label(x, e->label)))
        {
            return false;
        }
    }
    return place == litryn_semantic_count(x);
}

/* The oracle: the pieces and problems made from nothing are the index's, and its entries are
 * found. */
static litryn_result verify(work *w, const litryn_semantic_index *x)
{
    const litryn_semantic_request *q = w->request;
    litryn_driver_sequence *cold = NULL;
    rules *by = x->numbers->rules;
    TRY(whole_pieces(w, x, &by, &cold));
    litryn_semantic_numbers alone = {
        .allocator = x->allocator, .rules = by, .pieces = cold, .stories = x->numbers->stories};
    litryn_semantic_index whole = *x;
    whole.numbers = &alone;
    bool same = false;
    litryn_result r = pieces_same(&alone, x->numbers, x->allocator, &same);
    same = same && found_all(x);
    r = r == LITRYN_OK && same
            ? litryn_semantic_diagnose(&whole, &alone, NULL, false, x->calls, q->elements)
            : r;
    same = same && r == LITRYN_OK && findings_same(alone.found, x->numbers->found);
    litryn_semantic_diagnosis_drop(alone.found);
    litryn_driver_sequence_drop(cold);
    return r != LITRYN_OK ? r : same ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

litryn_result litryn_semantic_index_build(litryn_semantic_index *x,
                                          const litryn_semantic_request *q)
{
    if (!x || x->numbers || !q || !q->from.source || !q->from.authored || (q->count && !q->stories))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    x->authored = q->from.authored;
    work w;
    litryn_vector ranges;
    TRY(litryn_vector_init(&ranges, x->allocator, sizeof(remade), _Alignof(remade)));
    litryn_result r = litryn_semantic_work_init(&w, x->allocator);
    w.request = q;
    litryn_driver_sequence *pieces = NULL;
    r = r == LITRYN_OK && q->names.all ? q->names.all(q->names.context, &w.names) : r;
    r = r == LITRYN_OK ? derived_pieces(&w, x, &pieces, &ranges) : r;
    if (r == LITRYN_OK && pieces && pieces == q->last->pieces)
    {
        litryn_driver_sequence_drop(pieces);
        pieces = NULL;
        r = numbers_again(&w, x);
    }
    else if (r == LITRYN_OK)
    {
        rules *by = pieces ? q->last->rules : NULL;
        const bool made = !by;
        r = made ? whole_pieces(&w, x, &by, &pieces) : LITRYN_OK;
        r = r == LITRYN_OK ? numbers_state(&w, x, by, &pieces, &ranges) : r;
        if (made)
        {
            litryn_semantic_rules_drop(by);
        }
    }
    if (pieces)
    {
        litryn_driver_sequence_drop(pieces);
    }
    x->made = w.made;
    x->compared = w.compared;
    if (r == LITRYN_OK && q->verify)
    {
        r = verify(&w, x);
    }
    litryn_semantic_work_destroy(&w);
    litryn_vector_destroy(&ranges);
    return r;
}
