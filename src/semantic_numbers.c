/* The numbered semantic index (PUBLISHING "The semantic index by chunk"): a driver sequence of
 * pieces, each what one stretch of a text gives (litryn_semantic_facts), numbered. A piece reads
 * its part's facts, the styles' numbering, the counters handed into it and what is round it,
 * nothing else, and every index of the document that has it shares it. A story's pieces stand in
 * the order it is read: its parts', each \\endnotes followed by the bodies it collects, then its
 * footnotes' bodies, then its end. An edit makes again the pieces of the parts it replaced and
 * those a counter it moved reaches. */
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

/* Each entry's own key, then each one's label's; an entry without a label gives its own again. */
static bool piece_key(void *user, const void *record, size_t i, litryn_u64 *key)
{
    (void)user;
    const piece *p = record;
    const bool label = i >= p->entry_count;
    if (label && (!(p->flags & HAS_LABEL) || i - p->entry_count >= p->entry_count))
    {
        return false;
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

/* The figure kinds these sources count, in the order they first stand. */
static litryn_result order_kinds(const work *w, rules *r)
{
    const source *all = w->order.data;
    for (size_t i = 0; i < w->order.length; ++i)
    {
        const litryn_semantic_entry *e = all[i].facts ? all[i].facts->entries : NULL;
        for (size_t k = all[i].from.entries; e && k < all[i].to.entries; ++k)
        {
            TRY(e[k].kind == LITRYN_SEMANTIC_FIGURE
                    ? litryn_semantic_rules_kind(r, e[k].figure_kind)
                    : LITRYN_OK);
        }
    }
    return LITRYN_OK;
}

/* A build handed no count yet: the work's counters, just made (work_rules). */
static litryn_result build_begin(const work *w, litryn_driver_build *b)
{
    return litryn_driver_build_init_records(b, w->allocator, w->handed, w->now, &piece_records,
                                            NULL);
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
    s = s == LITRYN_OK && made ? order_kinds(w, made) : s;
    rules *const by = made ? made : *r;
    s = s == LITRYN_OK && !by ? LITRYN_ERROR_OUT_OF_MEMORY : s;
    s = s == LITRYN_OK ? litryn_semantic_work_rules(w, by) : s;
    litryn_driver_build b = {0};
    const bool begun = s == LITRYN_OK;
    s = s == LITRYN_OK ? build_begin(w, &b) : s;
    const source *all = w->order.data;
    for (size_t i = 0; s == LITRYN_OK && i < w->order.length; ++i)
    {
        s = litryn_semantic_piece_make(w, all + i, &b);
    }
    if (s == LITRYN_OK && w->unknown_kind)
    {
        s = LITRYN_ERROR_INVALID_ARGUMENT; /* Given rules short of a kind the text counts. */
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

/* Pieces [first, first + was) of the last index give way to w->order's sources [from, to). */
typedef struct replacement
{
    size_t first, was, from, to, turn;
} replacement;

static int by_place(const void *a, const void *b)
{
    const replacement *x = a;
    const replacement *y = b;
    return x->first != y->first ? (x->first > y->first) - (x->first < y->first)
                                : (x->turn > y->turn) - (x->turn < y->turn);
}

static litryn_result replaced(litryn_vector *all, size_t first, size_t was, size_t from, size_t to)
{
    if (!was && from == to)
    {
        return LITRYN_OK;
    }
    const replacement r = {first, was, from, to, all->length};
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
        TRY(replaced(&p->all, r[i].first, r[i].was, r[i].from, r[i].to));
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
    TRY(replaced(&p->all, from, to - from, placed, w->order.length));
    /* The bodies its footnotes had among the story's, and theirs now. */
    placed = w->order.length;
    TRY(w->feet.length ? litryn_vector_append(&w->order, w->feet.data, w->feet.length) : LITRYN_OK);
    TRY(replaced(&p->all, feet + before[COUNT_FEET] - story[COUNT_FEET],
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
    return replaced(&p->ends,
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
    litryn_semantic_work_handed(w, prefix);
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
    if (w->unknown_kind)
    {
        return LITRYN_OK;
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

static bool origin_same(litryn_authored_origin a, litryn_authored_origin b)
{
    return a.role == b.role && a.source_entry == b.source_entry && a.start == b.start &&
           a.length == b.length && a.occurrence == b.occurrence;
}

/* Whether what readers read of two entries is the same: all but where they are written, and which
 * of its piece's records an item's parent is, whose own number its number shows. */
static bool reading_same(const litryn_semantic_entry *a, const litryn_semantic_entry *b)
{
    return a->kind == b->kind && a->story == b->story && a->level == b->level &&
           a->numbered == b->numbered && a->reading == b->reading && a->listed == b->listed &&
           a->non_printing == b->non_printing && a->pictureless == b->pictureless &&
           a->number_start == b->number_start && a->number_end == b->number_end &&
           a->start == b->start && a->unmarked == b->unmarked && a->value == b->value &&
           litryn_semantic_same_numbering(&a->numbering, &b->numbering) &&
           same_name(a->label, b->label) && same_name(a->number, b->number) &&
           same_name(a->style, b->style) && same_name(a->title, b->title) &&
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

/* Two pieces of the same records, each at the same place in its item. */
static bool piece_same(const piece *a, const piece *b)
{
    bool same = a->from.identity == b->from.identity && a->from.story == b->from.story &&
                a->from.feet == b->from.feet && a->from.ends == b->from.ends &&
                a->from.collector == b->from.collector && a->from.resumes == b->from.resumes &&
                a->from.breaks == b->from.breaks && a->flags == b->flags &&
                a->entry_count == b->entry_count && a->issue_count == b->issue_count &&
                a->reference_count == b->reference_count && a->empty_count == b->empty_count &&
                a->byline_count == b->byline_count && !mark_any(a->from.from, b->from.from) &&
                !mark_any(a->from.to, b->from.to);
    for (size_t i = 0; same && i < a->entry_count; ++i)
    {
        const litryn_semantic_entry *e = a->entries + i;
        const litryn_semantic_entry *o = b->entries + i;
        same = e->node.index == o->node.index && e->item.index == o->item.index &&
               e->generated == o->generated && litryn_semantic_same_made(e->made, o->made) &&
               e->parent == o->parent && e->owner == o->owner &&
               origin_same(e->in_item, o->in_item) &&
               origin_same(e->label_in_item, o->label_in_item) &&
               origin_same(e->text_in_item, o->text_in_item) && reading_same(e, o);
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

/* Whether each figure kind that `r` counts has its count of `a` in `b`, counted by `s`. Numbers
 * that go on over edits keep the kinds as they met them, those no figure has any more too: a kind
 * `s` has none for counts nothing. */
static bool kinds_same(const counters *a, const rules *r, const counters *b, const rules *s)
{
    const figure_rule *kinds = r->kinds.data;
    bool same = true;
    for (size_t k = 0; same && k < r->kinds.length; ++k)
    {
        const size_t other = litryn_semantic_rules_figure(s, kinds[k].kind);
        same = a->kinds[k] == (other == SIZE_MAX ? 0 : b->kinds[other]);
    }
    return same;
}

/* Whether what is handed into two pieces, counted by `r` and by `s`, says the same: also what is
 * round them. */
static bool handed_same(const counters *a, const rules *r, const counters *b, const rules *s)
{
    return !memcmp(a, b, offsetof(counters, round)) &&
           litryn_semantic_enclosure_same(a->round, b->round) && a->next == b->next &&
           kinds_same(a, r, b, s) && kinds_same(b, s, a, r);
}

/* Two indexes' pieces, counted by `r` and by `s`. */
static bool pieces_same(const litryn_driver_sequence *a, const rules *r,
                        const litryn_driver_sequence *b, const rules *s)
{
    litryn_driver_reader x = {0};
    litryn_driver_reader y = {0};
    const size_t count = litryn_driver_sequence_count(a);
    bool same = count == litryn_driver_sequence_count(b);
    for (size_t i = 0; same && i <= count; ++i)
    {
        same = handed_same(litryn_driver_handed_at(a, &x, i), r, litryn_driver_handed_at(b, &y, i),
                           s) &&
               (i == count || piece_same(piece_at(a, &x, i), piece_at(b, &y, i)));
    }
    return same;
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
    return pieces_same(a->numbers->pieces, a->numbers->rules, b->numbers->pieces,
                       b->numbers->rules) &&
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

/* The last index's pieces with those the request's splices replaced made again, and each a counter
 * they moved reaches: *out, and in `ranges` where. NULL when they do not follow from it. */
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
    litryn_result r = litryn_semantic_work_rules(w, last->rules);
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
        w->unknown_kind = false; /* Then nothing was made: every piece is made again. */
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

/* An entry of one of two indexes being compared, and its place among those of the other, SIZE_MAX
 * where they have none of its name. */
typedef struct compared
{
    const litryn_semantic_entry *entry;
    size_t other;
} compared;

static bool compared_before(const void *context, size_t a, size_t b)
{
    const compared *c = context;
    return entry_before(c[a].entry, c[b].entry) || (a < b && !entry_before(c[b].entry, c[a].entry));
}

/* The entries of pieces [first, end), and in `order` their places here by what names them. */
static litryn_result compared_entries(const litryn_driver_sequence *pieces, size_t first,
                                      size_t end, litryn_vector *out, litryn_vector *order)
{
    litryn_driver_reader reader = {0};
    out->length = order->length = 0;
    for (size_t i = first; i < end; ++i)
    {
        const piece *p = piece_at(pieces, &reader, i);
        for (size_t k = 0; k < p->entry_count; ++k)
        {
            const compared c = {p->entries + k, SIZE_MAX};
            TRY(litryn_vector_append(order, &out->length, 1));
            TRY(litryn_vector_append(out, &c, 1));
        }
    }
    litryn_semantic_sort_places(order->data, order->length, out->data, compared_before);
    return LITRYN_OK;
}

/* What a listing of its kind reads of two entries is the same. */
static bool listing_same(const litryn_semantic_entry *a, const litryn_semantic_entry *b)
{
    return !entry_before(a, b) && !entry_before(b, a) && a->level == b->level &&
           a->reading == b->reading && a->listed == b->listed && a->numbered == b->numbered &&
           !named(a->number) == !named(b->number) && !named(a->title) == !named(b->title) &&
           same_name(a->figure_kind, b->figure_kind);
}

/* The kinds whose entries differ, in their order, in what a listing reads. */
static unsigned listings_changed(const litryn_vector *was, const litryn_vector *now)
{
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
            if (i == was->length || j == now->length || !listing_same(a[i].entry, b[j].entry))
            {
                break;
            }
        }
        changed |= i < was->length || j < now->length ? 1u << kind : 0;
    }
    return changed;
}

/* Whether what is wrong with pieces is found the same: their entries' labels and what they have,
 * their references and their own problems, wherever each stands. */
static bool face_same(const piece *a, const piece *b)
{
    bool same = a->from.identity == b->from.identity && a->entry_count == b->entry_count &&
                a->issue_count == b->issue_count && a->reference_count == b->reference_count;
    for (size_t i = 0; same && i < a->entry_count; ++i)
    {
        const litryn_semantic_entry *e = a->entries + i;
        const litryn_semantic_entry *o = b->entries + i;
        same = e->kind == o->kind && e->level == o->level && e->unmarked == o->unmarked &&
               e->non_printing == o->non_printing && !named(e->number) == !named(o->number) &&
               !named(e->title) == !named(o->title) && same_name(e->label, o->label);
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
    if (of->length > 1)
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

/* Whether readers read the same of two entries, and by the same name. */
static bool entry_same(const litryn_semantic_entry *a, const litryn_semantic_entry *b)
{
    return a == b || (!entry_before(a, b) && !entry_before(b, a) && reading_same(a, b));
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

/* Notes in `n` which stories' entries differ in a range made again, entries `was` before and `now`
 * after, each in its order. */
static void stories_compared(litryn_semantic_numbers *n, const litryn_vector *was,
                             const litryn_vector *now)
{
    const compared *a = was->data;
    const compared *b = now->data;
    size_t story = SIZE_MAX; /* The last one noted. */
    for (size_t i = 0; i < was->length || i < now->length; ++i)
    {
        const litryn_semantic_entry *e = i < was->length ? a[i].entry : NULL;
        const litryn_semantic_entry *o = i < now->length ? b[i].entry : NULL;
        if (e && o && entry_same(e, o))
        {
            continue;
        }
        n->alike = n->id;
        const litryn_semantic_entry *of[2] = {e, o};
        for (size_t k = 0; k < 2; ++k)
        {
            if (of[k] && of[k]->story != story)
            {
                story = of[k]->story;
                story_differs(n, story);
            }
        }
    }
}

/* States in `n` what changed since `last` where `ranges` made pieces again: each element whose
 * entry readers read otherwise, the ids given, taken or moved among the entries sharing them, and
 * the listings that differ.
 * *faces: whether what is wrong with either is found the same. */
static litryn_result state_changes(work *w, litryn_semantic_numbers *n,
                                   const litryn_semantic_numbers *last, const litryn_vector *ranges,
                                   bool *faces)
{
    litryn_vector lists[4];
    size_t begun = 0;
    litryn_result r = LITRYN_OK;
    for (; r == LITRYN_OK && begun < 4; ++begun)
    {
        r = begun < 2
                ? litryn_vector_init(&lists[begun], w->allocator, sizeof(compared),
                                     _Alignof(compared))
                : litryn_vector_init(&lists[begun], w->allocator, sizeof(size_t), _Alignof(size_t));
    }
    const remade *each = ranges->data;
    litryn_driver_reader old = {0};
    litryn_driver_reader now = {0};
    size_t shift = 0; /* Of the pieces after a range, modulo SIZE_MAX + 1. */
    *faces = true;
    for (size_t k = 0; r == LITRYN_OK && k < ranges->length; ++k)
    {
        const size_t first = each[k].first + shift;
        const size_t end = first + each[k].made;
        *faces = *faces && each[k].made == each[k].end - each[k].first;
        for (size_t i = 0; *faces && i < each[k].made; ++i)
        {
            *faces = face_same(piece_at(last->pieces, &old, each[k].first + i),
                               piece_at(n->pieces, &now, first + i));
        }
        r = compared_entries(last->pieces, each[k].first, each[k].end, &lists[0], &lists[2]);
        r = r == LITRYN_OK ? compared_entries(n->pieces, first, end, &lists[1], &lists[3]) : r;
        compared *a = lists[0].data;
        const compared *b = lists[1].data;
        const size_t *p = lists[2].data;
        const size_t *q = lists[3].data;
        w->compared = litryn_stage_sum(w->compared, lists[1].length);
        for (size_t i = 0, j = 0; r == LITRYN_OK && (i < lists[0].length || j < lists[1].length);)
        {
            const litryn_semantic_entry *e = i < lists[0].length ? a[p[i]].entry : NULL;
            const litryn_semantic_entry *o = j < lists[1].length ? b[q[j]].entry : NULL;
            const bool only_old = e && (!o || entry_before(e, o));
            const bool both = e && o && !only_old && !entry_before(o, e);
            if (!both || !reading_same(e, o))
            {
                r = state_element(n, only_old ? e : o);
            }
            if (!both || !same_name(e->label, o->label))
            {
                r = r == LITRYN_OK && (both || only_old) ? state_id(n, e) : r;
                r = r == LITRYN_OK && (both || !only_old) ? state_id(n, o) : r;
            }
            if (both)
            {
                a[p[i]].other = q[j];
            }
            i += both || only_old;
            j += both || !only_old;
        }
        const bool reordered = r == LITRYN_OK && order_changed(&lists[0]);
        for (size_t j = 0; reordered && r == LITRYN_OK && j < lists[1].length; ++j)
        {
            r = state_id(n, b[j].entry);
        }
        n->listings |= r == LITRYN_OK ? listings_changed(&lists[0], &lists[1]) : 0;
        if (r == LITRYN_OK)
        {
            stories_compared(n, &lists[0], &lists[1]);
        }
        if (!bylines_same(last->pieces, each[k].first, each[k].end, n->pieces, first, end))
        {
            n->alike = n->id;
        }
        shift += each[k].made - (each[k].end - each[k].first);
    }
    for (size_t i = 0; i < begun; ++i)
    {
        litryn_vector_destroy(&lists[i]);
    }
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
    bool same = count[0] == count[1] &&
                (!all || bylines_same(a->pieces, 0, litryn_driver_sequence_count(a->pieces),
                                      b->pieces, 0, litryn_driver_sequence_count(b->pieces)));
    litryn_semantic_cursor at = litryn_semantic_from(&of[0], from[0], 0);
    litryn_semantic_cursor there = litryn_semantic_from(&of[1], from[1], 0);
    for (size_t i = 0; same && i < count[0]; ++i)
    {
        same = entry_same(litryn_semantic_next(&at), litryn_semantic_next(&there));
    }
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
    bool same = pieces_same(cold, by, x->numbers->pieces, x->numbers->rules) && found_all(x);
    litryn_semantic_numbers alone = {
        .allocator = x->allocator, .pieces = cold, .stories = x->numbers->stories};
    litryn_semantic_index whole = *x;
    whole.numbers = &alone;
    litryn_result r =
        same ? litryn_semantic_diagnose(&whole, &alone, NULL, false, x->calls, q->elements)
             : LITRYN_OK;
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
