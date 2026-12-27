#include "native_edit_capture.h"
#include "native_edit_sources.h"
#include "page_semantic_items.h"
#include "page_semantic_runs.h"
#include "page_semantic_storage.h"
#include <string.h>

#define TRY(x) \
    do \
    { \
        litryn_result s_ = (x); \
        if (s_ != LITRYN_OK) \
            return s_; \
    } while (0)

/* Page semantic signatures: LEB128, signed values zigzag first, exact. */
/* Per page of litryn_page_semantics.pages: its chunk (NULL: a pending page, whose signature is
 * empty), its first display line and its first run in litryn_page_semantics.runs, and
 * whether gaps stand on it. */
typedef struct page_entry
{
    const page_chunk *chunk;
    size_t first_line, run_first;
    size_t extent[LITRYN_PAGE_FLOWS]; /* Logical width of each flow's run when it has just one. */
    unsigned set[LITRYN_PAGE_FLOWS];  /* All bases read of each flow, including the tail. */
    bool gaps;
} page_entry;

static const page_run *entry_runs(const litryn_page_semantics *v, const page_entry *e)
{
    return (const page_run *)v->runs.data + e->run_first;
}

/* Bounds of the items read by a captured line. Pieces are in display
 * order. A held piece is relative to its run, including after a page move. */
bool litryn_page_semantics_line_items(const litryn_page_semantics *v, size_t page, size_t line,
                                      size_t *lo, size_t *hi)
{
    if (!v || page >= v->pages.length)
    {
        return false;
    }
    const page_entry *e = (const page_entry *)v->pages.data + page;
    if (!e->chunk || line - e->first_line >= e->chunk->lines)
    {
        return false;
    }
    const page_piece *piece = &chunk_pieces(e->chunk)[line - e->first_line];
    const page_run *run = &entry_runs(v, e)[piece->run];
    *lo = run->lo + piece->line_lo;
    *hi = run->lo + piece->line_hi;
    return true;
}

/* What signed numbers are relative to: the first of each kind read, for the kinds `set` holds. */
typedef struct semantic_base
{
    litryn_page_semantic_base at;
    unsigned set;
} semantic_base;

typedef struct semantic_writer
{
    litryn_vector *bytes;
    semantic_base from[LITRYN_PAGE_FLOWS];
    unsigned flow; /* The one written. */
    litryn_result status;
    /* The last fragment read: consecutive mappings usually share it. */
    bool fragment;
    litryn_authored_handle text;
    size_t index;
    litryn_authored_text_fragment_kind kind;
    litryn_result kind_status;
    unsigned char pending[256]; /* Written in runs, not a vector append per number. */
    size_t used;
} semantic_writer;

static void sem_flush(semantic_writer *w)
{
    if (w->status == LITRYN_OK && w->used)
    {
        w->status = litryn_vector_append(w->bytes, w->pending, w->used);
    }
    w->used = 0;
}

static void sem_put(semantic_writer *w, litryn_u64 x)
{
    if (w->used > sizeof(w->pending) - 10)
    {
        sem_flush(w);
    }
    do
    {
        const unsigned char low = (unsigned char)(x & 0x7fu);
        x >>= 7;
        w->pending[w->used++] = (unsigned char)(low | (x ? 0x80u : 0u));
    } while (x);
}

static void sem_signed(semantic_writer *w, litryn_i64 x)
{
    const litryn_u64 u = (litryn_u64)x;
    sem_put(w, (u << 1) ^ (x < 0 ? UINT64_MAX : 0));
}

/* A number of a kind (SET_COMPONENT …) relative to its base: the first one the flow reads. None is
 * its own value. */
static void sem_relative(semantic_writer *w, size_t value, unsigned kind)
{
    if (value == SIZE_MAX)
    {
        sem_put(w, 0);
        return;
    }
    semantic_base *from = &w->from[w->flow];
    size_t *base = kind == SET_COMPONENT ? &from->at.component
                   : kind == SET_TARGET  ? &from->at.target
                   : kind == SET_GROUP   ? &from->at.group
                                         : &from->at.source;
    if (!(from->set & kind))
    {
        from->set |= kind;
        *base = value;
    }
    sem_put(w, 1);
    sem_signed(w, (litryn_i64)(value - *base));
}

/* A target as cells read it: its kind, group and authority, which of its ends the mapping naming it
 * holds (litryn_page_item_ends, 0 for none), and with sources its marker origin and gap position,
 * which only a persistent empty paragraph's, an inline object's and a gap's cell take. */
static void sem_target(semantic_writer *w, const litryn_forward_targets *targets, size_t id,
                       unsigned ends, bool sources)
{
    sem_relative(w, id, SET_TARGET);
    if (id == SIZE_MAX || id >= litryn_forward_target_count(targets))
    {
        return;
    }
    size_t near = 0;
    const litryn_forward_target held = litryn_forward_target_at(targets, &near, id);
    const litryn_forward_target *t = &held;
    /* Not its extent, which every edit in it changes: a cell's word edges read the text either side
     * of it, which is another once the target ends beside it (annotate_words). */
    sem_put(w, ((litryn_u64)t->kind << 2) | ends);
    sem_relative(w, litryn_forward_target_group(targets, &near, id), SET_GROUP);
    sem_put(
        w,
        t->authority < targets->authorities.length
            ? (litryn_u64)((const litryn_visual_authority *)targets->authorities.data)[t->authority]
                      .kind +
                  1
            : 0);
    if (sources)
    {
        sem_relative(w, t->gap_position, SET_SOURCE);
        /* A target with no marker origin (a Text's) gives no position: an absolute zero there
         * would make every later origin on the page absolute, an edit before the page changing
         * its signature. */
        sem_relative(w, t->marker_origin.length ? t->marker_origin.start : SIZE_MAX, SET_SOURCE);
        sem_put(w, t->marker_origin.length);
    }
}

/* A declaration, by whether what it shows is shown elsewhere too; `at` a cursor to occurrences. */
static void sem_forward(semantic_writer *w, const litryn_evaluated_snapshot *s,
                        litryn_content_cursor *at, size_t forward)
{
    sem_put(w, forward >= s->forward_count
                   ? 0u
                   : litryn_content_forward_at(s->records.chunks, at, forward).repeated + 1u);
}

/* The items [lo, hi) and their mappings, relative to where they start, `from`, and to the
 * writer's bases. */
static litryn_result sign_items(semantic_writer *w, const litryn_evaluated_snapshot *s,
                                const litryn_forward_targets *targets,
                                const litryn_authored_result *authored, size_t from, size_t lo,
                                size_t hi)
{
    litryn_text_cursor at = {0};
    litryn_evaluated_mapping_cursor cursor = {0};
    size_t hint = 0;
    for (size_t i = lo; i < hi; ++i)
    {
        const litryn_text_item item = litryn_evaluated_item_at(s, &at, i);
        const litryn_text_item *t = &item;
        sem_put(w, (litryn_u64)t->kind + 1);
        sem_put(w, (litryn_u64)t->suppression);
        sem_signed(w, (litryn_i64)(t->logical_start - from));
        sem_put(w, t->logical_length);
        sem_put(w, t->mapping_count);
        for (size_t j = t->first_mapping; j < t->first_mapping + t->mapping_count; ++j)
        {
            const litryn_evaluated_mapping mapping = litryn_evaluated_mapping_at(s, &cursor, j);
            const litryn_evaluated_mapping *m = &mapping;
            sem_put(w, (litryn_u64)m->source.owner.domain);
            sem_put(w, (litryn_u64)m->source.role);
            sem_signed(w, (litryn_i64)(m->source.logical_start - from));
            sem_put(w, m->source.logical_length);
            sem_put(w, m->source.generated_start);
            sem_put(w, m->source.generated_length);
            /* Only a target's mappings give cells their stops' source positions: an inline
             * object's (a field's generated label among them) its construct's whole origin. */
            litryn_authored_origin origin = m->source.origin;
            unsigned ends = 0;
            const size_t mapped = litryn_forward_mapping_target(targets, &hint, j);
            if (mapped != SIZE_MAX && mapped < litryn_forward_target_count(targets))
            {
                const litryn_forward_target object =
                    litryn_forward_target_at(targets, &hint, mapped);
                origin =
                    object.kind == LITRYN_FORWARD_TARGET_OBJECT ? object.marker_origin : origin;
                ends = litryn_page_item_ends(&object, m->source.logical_start,
                                             m->source.logical_length);
            }
            sem_relative(w, mapped != SIZE_MAX ? origin.start : SIZE_MAX, SET_SOURCE);
            sem_put(w, mapped != SIZE_MAX ? origin.length : 0);
            if (m->source.logical_length && m->source.owner.domain == LITRYN_FLOW_AUTHORED)
            {
                if (!w->fragment || w->text.index != m->source.text.index ||
                    w->index != m->source.fragment_index)
                {
                    litryn_authored_text_fragment f = {0};
                    w->kind_status = litryn_authored_result_text_fragment(
                        authored, m->source.text, m->source.fragment_index, &f);
                    w->kind = f.kind;
                    w->fragment = true;
                    w->text = m->source.text;
                    w->index = m->source.fragment_index;
                }
                sem_put(w, w->kind_status == LITRYN_OK ? (litryn_u64)w->kind + 1 : 0);
            }
            else
            {
                sem_put(w, 0);
            }
            sem_relative(w, m->placed.component, SET_COMPONENT);
            sem_forward(w, s, &cursor.occurrence, m->placed.forward);
            sem_target(w, targets, mapped, ends, false);
        }
    }
    sem_put(w, 0);
    return w->status;
}

/* The run reads one byte beyond each end. In a matched run the
 * paragraph bases predict both item numbers. Each bound checks the
 * prediction against this snapshot before using it. */
static page_run item_range(const litryn_evaluated_snapshot *s, unsigned flow, size_t from,
                           size_t to, const page_run *previous, size_t shift)
{
    litryn_text_cursor first = {0};
    litryn_text_cursor last = {0};
    size_t probes = 0;
    const size_t lo = litryn_text_item_search(&s->records, &first, LITRYN_TEXT_ITEM_ENDS_PAST,
                                              from ? from - 1 : 0,
                                              previous ? previous->lo + shift : SIZE_MAX, &probes);
    const size_t hi =
        litryn_text_item_search(&s->records, &last, LITRYN_TEXT_ITEM_STARTS_AT_OR_PAST, to + 1,
                                previous ? previous->hi + shift : SIZE_MAX, &probes);
    return (page_run){.lo = lo ? lo - 1 : 0, .hi = hi, .flow = flow};
}

static litryn_page_semantic_bases writer_bases(const semantic_writer *w)
{
    litryn_page_semantic_bases bases;
    for (unsigned f = 0; f < LITRYN_PAGE_FLOWS; ++f)
    {
        bases.flow[f] = w->from[f].at;
    }
    return bases;
}

/* Whether every kind `set` holds a base for moves by a difference d found. */
static bool set_moved(unsigned set, const litryn_page_item_deltas *d)
{
    const unsigned kinds[4] = {SET_COMPONENT, SET_TARGET, SET_GROUP, SET_SOURCE};
    for (size_t k = 0; k < 4; ++k)
    {
        if ((set & kinds[k]) && !d->have[k])
        {
            return false;
        }
    }
    return true;
}

/* Base `b`, of the kinds `set` holds, moved by d, its logical start given. */
static litryn_page_semantic_base base_moved(const litryn_page_semantic_base *b, unsigned set,
                                            const litryn_page_item_deltas *d, size_t logical)
{
    return (litryn_page_semantic_base){.logical = logical,
                                       .component =
                                           (set & SET_COMPONENT) ? b->component + d->by[0] : 0,
                                       .target = (set & SET_TARGET) ? b->target + d->by[1] : 0,
                                       .group = (set & SET_GROUP) ? b->group + d->by[2] : 0,
                                       .source = (set & SET_SOURCE) ? b->source + d->by[3] : 0};
}

/* Piece p's origin and bases after its bytes, relative to its flow's (the first piece reading a
 * kind sets the flow's base for it). */
static void piece_trailer(semantic_writer *w, const page_piece *p)
{
    sem_signed(w, (litryn_i64)(p->origin - w->from[w->flow].at.logical));
    sem_relative(w, (p->set & SET_COMPONENT) ? p->base.component : SIZE_MAX, SET_COMPONENT);
    sem_relative(w, (p->set & SET_TARGET) ? p->base.target : SIZE_MAX, SET_TARGET);
    sem_relative(w, (p->set & SET_GROUP) ? p->base.group : SIZE_MAX, SET_GROUP);
    sem_relative(w, (p->set & SET_SOURCE) ? p->base.source : SIZE_MAX, SET_SOURCE);
}

/* The last capture's piece of its display line `line`, its numbers made that capture's, and its
 * page's signature bytes; false for none. */
static bool previous_piece(const litryn_page_semantics *v, size_t line, page_piece *out,
                           const unsigned char **bytes)
{
    const page_entry *pages = v->pages.data;
    size_t lo = 0;
    size_t hi = v->pages.length;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (pages[mid].first_line <= line)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    const page_entry *e = lo ? &pages[lo - 1] : NULL;
    const page_chunk *c = e ? e->chunk : NULL;
    if (!c || line - e->first_line >= c->lines)
    {
        return false;
    }
    const page_piece *r = &chunk_pieces(c)[line - e->first_line];
    const page_run *run = &entry_runs(v, e)[r->run];
    const litryn_page_semantic_base *b =
        &((const litryn_page_semantic_bases *)v->bases.data)[lo - 1].flow[run->flow];
    *out = *r;
    out->lo += run->lo;
    out->hi += run->lo;
    out->line_lo += run->lo;
    out->line_hi += run->lo;
    out->origin += b->logical;
    out->base.component += (r->set & SET_COMPONENT) ? b->component : 0;
    out->base.target += (r->set & SET_TARGET) ? b->target : 0;
    out->base.group += (r->set & SET_GROUP) ? b->group : 0;
    out->base.source += (r->set & SET_SOURCE) ? b->source : 0;
    *bytes = r->block->data;
    return true;
}

/* The last capture's piece the line's move (litryn_line_move, proved over the line's own items)
 * takes, its items either side proved too, with the move's differences (*by), in *o and its
 * page's bytes; false for none. */
static bool piece_moved(const litryn_evaluated_snapshot *s, const litryn_forward_targets *targets,
                        const litryn_page_semantics_previous *previous, const page_piece *piece,
                        size_t line, size_t *ml, litryn_page_item_deltas *by, page_piece *o,
                        const unsigned char **bytes)
{
    *ml = SIZE_MAX;
    if (!previous->moves || line >= previous->move_count)
    {
        return false;
    }
    const litryn_line_move *m = &previous->moves[line];
    *ml = m->from;
    if (m->from == SIZE_MAX || !previous_piece(previous->semantics, m->from, o, bytes))
    {
        return false;
    }
    litryn_page_item_deltas t = {.have = {(m->have & 1u) != 0, (m->have & 2u) != 0,
                                          (m->have & 4u) != 0, (m->have & 8u) != 0},
                                 .by = {m->component, m->target, m->group, m->source}};
    /* The move proved the line's own items, [line_lo, line_hi), against the last line's, which
     * that line's piece recorded: of the piece only its items outside them need proving. */
    const size_t before = piece->line_lo - piece->lo; /* The piece starts at or before them. */
    const size_t after = piece->hi > piece->line_hi ? piece->hi - piece->line_hi : 0;
    if (piece->line_lo != m->lo || o->line_lo != m->was_lo || piece->lo > piece->line_lo ||
        o->lo > o->line_lo || o->line_lo - o->lo != before ||
        o->hi - o->lo != piece->hi - piece->lo ||
        o->line_hi - o->line_lo != piece->line_hi - piece->line_lo ||
        (before && !litryn_page_items_equal(s, targets, piece->lo, piece->line_lo, piece->origin,
                                            previous->view, previous->targets, o->lo, o->line_lo,
                                            o->origin, &t)) ||
        (after && !litryn_page_items_equal(s, targets, piece->line_hi, piece->hi, piece->origin,
                                           previous->view, previous->targets, o->line_hi, o->hi,
                                           o->origin, &t)) ||
        !set_moved(o->set, &t))
    {
        return false;
    }
    *by = t;
    return true;
}

/* The last capture's piece line `line` may take: its move's (piece_moved), else that of `match`,
 * the last display's line it is (page_signer.match; SIZE_MAX for none), else the line at the last
 * taken piece's offset; it reads the same items moved (same_items, *by) and moves every base it
 * sets. In *was, with its page's bytes; false for none. */
static bool piece_taken(const litryn_evaluated_snapshot *s, const litryn_forward_targets *targets,
                        const litryn_page_semantics_previous *previous, const page_piece *piece,
                        size_t line, size_t match, long long *offset, bool *have_offset,
                        litryn_page_item_deltas *by, page_piece *was, const unsigned char **bytes)
{
    if (!previous)
    {
        return false;
    }
    size_t proved = SIZE_MAX;
    if (piece_moved(s, targets, previous, piece, line, &proved, by, was, bytes))
    {
        *offset = (long long)proved - (long long)line;
        *have_offset = true;
        return true;
    }
    const size_t candidates[2] = {match, *have_offset && (long long)line + *offset >= 0
                                             ? (size_t)((long long)line + *offset)
                                             : SIZE_MAX};
    for (size_t c = 0; c < 2; ++c)
    {
        const size_t ml = candidates[c];
        page_piece o;
        const unsigned char *ob = NULL;
        if (ml == SIZE_MAX || ml == proved || (c && ml == candidates[0]) ||
            !previous_piece(previous->semantics, ml, &o, &ob))
        {
            continue;
        }
        litryn_page_item_deltas t = {0};
        if (o.hi - o.lo == piece->hi - piece->lo &&
            litryn_page_items_equal(s, targets, piece->lo, piece->hi, piece->origin, previous->view,
                                    previous->targets, o.lo, o.hi, o.origin, &t) &&
            set_moved(o.set, &t))
        {
            *by = t;
            *offset = (long long)ml - (long long)line;
            *have_offset = true;
            *was = o;
            *bytes = ob;
            return true;
        }
    }
    return false;
}

/* The items line `line` (its extent e) reads itself: its move's, which proved them, else found. */
static void line_items(const litryn_evaluated_snapshot *s,
                       const litryn_page_semantics_previous *previous, size_t line,
                       const litryn_page_extent *e, litryn_page_item_walk *walk, size_t *lo,
                       size_t *hi)
{
    if (previous && previous->moves && line < previous->move_count &&
        previous->moves[line].from != SIZE_MAX)
    {
        *lo = previous->moves[line].lo;
        *hi = previous->moves[line].hi;
        return;
    }
    litryn_page_items_range(s, walk, e->start, e->end, lo, hi);
}

/* What signing a capture's pages shares. */
typedef struct page_signer
{
    const litryn_text_display_view *d;
    const litryn_evaluated_snapshot *s;
    const litryn_forward_targets *targets;
    const litryn_native_gap_placements *gaps;
    const litryn_authored_result *authored;
    const litryn_page_semantics_previous *previous; /* NULL: none. */
    litryn_page_extent *extents;                    /* Room for a page's lines' extents, */
    page_storage storage;
    page_piece *pieces; /* and pieces. */
    /* Chunks are made by the storage allocator; the last capture's is taken by reference only when
     * `share` made it, which outlives every capture that may hold it. */
    litryn_allocator share;
    size_t gap; /* The page's first gap placement or later. */
    /* The first line of the last display's page the display matched the signed one to: each line
     * of the one is the other's at its place. SIZE_MAX for none: the lines are matched singly
     * (litryn_text_display_view.line_matches). */
    size_t matched;
    litryn_page_semantics *v;
} page_signer;

/* The last display's line that line `l` of the signed page, the display's line `line`, is. */
static size_t line_match(const page_signer *g, size_t l, size_t line)
{
    return g->matched != SIZE_MAX ? g->matched + l
           : g->d->line_matches   ? g->d->line_matches[line]
                                  : SIZE_MAX;
}

/* Equality proves that the signature can be used. Only the records
 * allocator permits retaining its storage across captures. */
static litryn_result take_piece(page_signer *g, page_piece *piece, const page_piece *old)
{
    piece->length = old->length;
    if (litryn_allocator_is_valid(g->share) &&
        litryn_capture_same_allocator(g->share, old->block->allocator))
    {
        piece->block = old->block;
        piece->offset = old->offset;
    }
    else
    {
        piece->block = NULL;
        piece->offset = g->storage.items.length;
        TRY(litryn_vector_append(&g->storage.items, old->block->data + old->offset, old->length));
        ++g->v->work.copied;
    }
    return LITRYN_OK;
}

/* A piece can reuse signed bytes only when all its items moved together.
 * Verification signs it independently and compares the bytes and bases. */
static litryn_result sign_piece(page_signer *g, semantic_writer *w, size_t line, page_piece piece,
                                long long *offset, bool *have_offset)
{
    const litryn_page_semantics_previous *previous = g->previous;
    litryn_page_item_deltas by = {0};
    page_piece was = {0};
    const unsigned char *was_bytes = NULL;
    const bool taken =
        piece_taken(g->s, g->targets, previous, &piece, line, line_match(g, piece.line, line),
                    offset, have_offset, &by, &was, &was_bytes);
    piece.offset = g->storage.items.length;
    if (taken && !previous->verify)
    {
        TRY(take_piece(g, &piece, &was));
        piece.set = was.set;
        piece.base = base_moved(&was.base, was.set, &by, 0);
        ++g->v->taken_pieces;
    }
    else
    {
        semantic_writer p = {.bytes = &g->storage.items};
        ++g->v->work.made;
        TRY(sign_items(&p, g->s, g->targets, g->authored, piece.origin, piece.lo, piece.hi));
        sem_flush(&p);
        TRY(p.status);
        piece.length = g->storage.items.length - piece.offset;
        piece.set = p.from[p.flow].set;
        piece.base = p.from[p.flow].at;
        const litryn_page_semantic_base moved = base_moved(&was.base, was.set, &by, 0);
        if (taken && (piece.set != was.set || piece.length != was.length ||
                      memcmp((const unsigned char *)g->storage.items.data + piece.offset,
                             was_bytes + was.offset, was.length) ||
                      memcmp(&piece.base, &moved, sizeof(moved))))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Verify: the taken piece differs. */
        }
        g->v->taken_pieces += taken; /* Verify counts what it would take. */
    }
    sem_put(w, piece.line);
    piece_trailer(w, &piece);
    g->pieces[piece.line] = piece;
    return w->status;
}

/* The page's items part, a piece per line in each run (page_piece, at its line in g->pieces): a
 * line the display took from the last display whose piece reads the same items moved takes that
 * piece's bytes, its bases moved by the differences (under verify they are signed as well and
 * must be equal); any other is signed. */
static litryn_result sign_pieces(page_signer *g, semantic_writer *w,
                                 const litryn_glyph_geometry_page *page, const page_run *made)
{
    const litryn_page_semantics_previous *previous = g->previous;
    const litryn_page_extent *extents = g->extents;
    long long offset = 0;
    bool have_offset = false;
    litryn_page_item_walk own = {.last = SIZE_MAX};
    size_t run = 0;
    for (size_t l = 0; l < page->line_count; ++run)
    {
        size_t to = 0;
        size_t next = 0;
        litryn_page_run_end(g->d, extents, page->line_count, l, &next, &to);
        w->flow = made[run].flow;
        sem_put(w, next - l);
        sem_put(w, w->flow);
        size_t own_lo = 0;
        size_t own_hi = 0; /* Line l's own items, then each next line's. */
        line_items(g->s, previous, page->first_line + extents[l].line, &extents[l], &own, &own_lo,
                   &own_hi);
        for (size_t k = l; k < next; ++k)
        {
            page_piece piece = {.run = run,
                                .line = extents[k].line,
                                .origin = extents[k].start,
                                .line_lo = own_lo,
                                .line_hi = own_hi};
            /* From its own first item to the next line's: the run's pieces partition its items. */
            piece.lo = k == l ? made[run].lo : own_lo;
            if (k + 1 < next)
            {
                line_items(g->s, previous, page->first_line + extents[k + 1].line, &extents[k + 1],
                           &own, &own_lo, &own_hi);
            }
            piece.hi = k + 1 < next ? own_lo : made[run].hi;
            piece.hi = piece.hi > piece.lo ? piece.hi : piece.lo;
            const size_t line = page->first_line + piece.line;
            TRY(sign_piece(g, w, line, piece, &offset, &have_offset));
        }
        l = next;
    }
    return w->status;
}

/* The run of page p's lines of flow f, `lines` of them, when it is the one the last capture's page
 * `match` had (`run`), moved: found at its actual position, both boundaries with it, its items and
 * its marker targets, at their paragraphs' places, compared. `now` its items and `base` what its
 * numbers are relative to; false when it is another. */
static bool run_moved(page_signer *g, size_t p, size_t match, unsigned f, const page_run *run,
                      litryn_page_semantic_base *base, page_run *now)
{
    const litryn_page_semantics_previous *previous = g->previous;
    const litryn_text_display_line_chunk *chunk = g->d->page_lines[p].chunk;
    const litryn_text_display_line_base *at = &g->d->page_lines[p].from[f];
    const litryn_text_display_line_base *last = &previous->display->page_lines[match].from[f];
    const page_entry *pe = (const page_entry *)previous->semantics->pages.data + match;
    const litryn_page_semantic_base *pb =
        &((const litryn_page_semantic_bases *)previous->semantics->bases.data)[match].flow[f];
    const size_t from = pb->logical + at->logical - last->logical;
    if (run->flow != f || (!from != !pb->logical) || pe->extent[f] >= SIZE_MAX - from)
    {
        return false;
    }
    const size_t low = at->paragraph + chunk->flows[f].least;
    const size_t high = at->paragraph + chunk->flows[f].greatest;
    const size_t former = last->paragraph + chunk->flows[f].least;
    const size_t shift = litryn_text_paragraph_get(&g->s->records, low).first_item -
                         litryn_text_paragraph_get(&previous->view->records, former).first_item;
    *now = item_range(g->s, f, from, from + pe->extent[f], run, shift);
    litryn_page_item_deltas delta = {0};
    if (!litryn_page_items_equal(g->s, g->targets, now->lo, now->hi, from, previous->view,
                                 previous->targets, run->lo, run->hi, pb->logical, &delta) ||
        !set_moved(pe->chunk->set[f], &delta) ||
        !litryn_page_markers_equal(g->s, g->targets, low, previous->view, previous->targets, former,
                                   high - low + 1, &delta, &g->v->work.compared) ||
        !set_moved(pe->set[f], &delta))
    {
        return false;
    }
    *base = base_moved(pb, pe->set[f], &delta, from);
    return true;
}

/* Whether page p is one of the last capture's whole, unsigned: its lines are that page's
 * (litryn_text_display_same_page_lines), those of each flow one run (no other page's line stands
 * between them), and each run that page's moved (run_moved). A gap requires signing the tail. *was
 * the page (NULL: none), *bases what its numbers are relative to, and runs[f] flow f's run. */
static void whole_page(page_signer *g, size_t p, const page_entry **was,
                       litryn_page_semantic_bases *bases, page_run runs[LITRYN_PAGE_FLOWS])
{
    const litryn_text_display_view *d = g->d;
    const litryn_page_semantics_previous *previous = g->previous;
    const litryn_text_display_view *old = previous->display;
    *was = NULL;
    const litryn_native_gap_placement *placed = g->gaps ? g->gaps->placements.data : NULL;
    const size_t gap_count = g->gaps ? g->gaps->placements.length : 0;
    bool gaps = false;
    for (size_t k = g->gap; k < gap_count && placed[k].page <= p; ++k)
    {
        gaps = gaps || placed[k].page == p;
    }
    const litryn_text_display_line_chunk *chunk = d->page_lines ? d->page_lines[p].chunk : NULL;
    if (!old || gaps || !chunk || !previous->matches || p >= previous->match_count ||
        previous->matches[p] >= previous->semantics->pages.length ||
        !litryn_allocator_is_valid(g->share))
    {
        return;
    }
    const size_t match = previous->matches[p];
    const page_entry *pe = (const page_entry *)previous->semantics->pages.data + match;
    size_t flows = 0;
    for (unsigned f = 0; f < LITRYN_PAGE_FLOWS; ++f)
    {
        flows += chunk->flows[f].count != 0;
    }
    if (!pe->chunk || pe->chunk->runs != flows || pe->gaps ||
        !litryn_text_display_same_page_lines(old, match, d, p) ||
        !litryn_capture_same_allocator(pe->chunk->allocator, g->share) ||
        pe->chunk->lines != litryn_text_display_page_at(d, p).line_count)
    {
        return;
    }
    const page_run *run = entry_runs(previous->semantics, pe);
    *bases = (litryn_page_semantic_bases){0};
    for (unsigned f = 0; f < LITRYN_PAGE_FLOWS; ++f)
    {
        if (chunk->flows[f].count && !run_moved(g, p, match, f, run++, &bases->flow[f], &runs[f]))
        {
            return;
        }
    }
    *was = pe;
}

/* Page p's signature into w (its bytes, emptied), then its chunk (*out): taken by reference from
 * the last capture's page when its items are that page's moved and the rest signs the same.
 * extent[f] is how wide flow f's run is, when it has just one. */
static litryn_result sign_semantics(page_signer *g, semantic_writer *w, size_t p,
                                    size_t extent[LITRYN_PAGE_FLOWS], const page_chunk **out)
{
    const litryn_text_display_view *d = g->d;
    const litryn_evaluated_snapshot *s = g->s;
    const litryn_page_semantics_previous *previous = g->previous;
    litryn_page_semantics *v = g->v;
    litryn_page_extent *extents = g->extents;
    const litryn_glyph_geometry_page page_page = litryn_text_display_page_at(d, p);
    const litryn_glyph_geometry_page *page = &page_page;
    sem_put(w, page->line_count);
    if (!page->line_count)
    {
        sem_flush(w);
        TRY(w->status);
        return litryn_page_chunk_make(&g->storage, w->bytes->data, w->bytes->length, NULL, 0,
                                      w->bytes->length, NULL, 0, 0,
                                      (const unsigned[LITRYN_PAGE_FLOWS]){0}, NULL, NULL, out);
    }
    /* Its lines' extents in logical order, which is the flows'. A page's items are those of its
     * runs: lines of one flow whose extents no other page's line starts between. */
    size_t match = SIZE_MAX;
    if (previous && previous->matches && p < previous->match_count)
    {
        match = previous->matches[p];
    }
    g->matched = previous && match < previous->semantics->pages.length
                     ? ((const page_entry *)previous->semantics->pages.data)[match].first_line
                     : SIZE_MAX;
    v->work.walked += page->line_count;
    for (size_t l = 0; l < page->line_count; ++l)
    {
        const litryn_glyph_geometry_line line =
            litryn_text_display_line_at(d, page->first_line + l);
        litryn_page_extent e = {line.logical_start, line.logical_start + line.logical_length, l,
                                line.flow};
        size_t at = l;
        while (at > 0 && extents[at - 1].start > e.start)
        {
            extents[at] = extents[at - 1];
            --at;
        }
        extents[at] = e;
    }
    const size_t run_first = v->runs.length;
    size_t run_count = 0;
    for (size_t l = 0; l < page->line_count; ++run_count)
    {
        size_t to = 0;
        size_t next = 0;
        litryn_page_run_end(g->d, extents, page->line_count, l, &next, &to);
        const unsigned f = extents[l].flow;
        if (!l || extents[l - 1].flow != f)
        {
            w->from[f].at.logical = extents[l].start;
            sem_put(w, extents[l].start ? 1u : 0u);
        }
        extent[f] = to - w->from[f].at.logical;
        /* One byte either side: a hard break before the run's first cell, a generated
         * insertion after its last. */
        const page_run run = item_range(s, f, extents[l].start, to, NULL, 0);
        TRY(litryn_vector_append(&v->runs, &run, 1));
        l = next;
    }
    sem_put(w, run_count);
    const page_run *made = (const page_run *)v->runs.data + run_first;
    /* A page the display matched to one of the last capture's takes its items part from that
     * page's signature when its items are that page's moved (same_items); under verify it is
     * signed and the two compared, bytes and bases. */
    const page_chunk *was = NULL;
    litryn_page_semantic_bases moved = {0};
    if (previous && match < previous->semantics->pages.length)
    {
        const page_entry *pe = (const page_entry *)previous->semantics->pages.data + match;
        const litryn_page_semantic_bases *pb =
            (const litryn_page_semantic_bases *)previous->semantics->bases.data + match;
        const page_run *was_runs = entry_runs(previous->semantics, pe);
        litryn_page_item_deltas moved_by[LITRYN_PAGE_FLOWS] = {0};
        bool same =
            pe->chunk && pe->chunk->lines == page->line_count && pe->chunk->runs == run_count;
        v->work.compared += same ? page->line_count : 0;
        for (size_t k = 0; same && k < run_count; ++k)
        {
            const unsigned f = made[k].flow;
            const size_t from = w->from[f].at.logical;
            same = was_runs[k].flow == f && !pb->flow[f].logical == !from &&
                   litryn_page_items_equal(s, g->targets, made[k].lo, made[k].hi, from,
                                           previous->view, previous->targets, was_runs[k].lo,
                                           was_runs[k].hi, pb->flow[f].logical, &moved_by[f]);
        }
        for (unsigned f = 0; same && f < LITRYN_PAGE_FLOWS; ++f)
        {
            same = set_moved(pe->chunk->set[f], &moved_by[f]);
            moved.flow[f] =
                base_moved(&pb->flow[f], pe->chunk->set[f], &moved_by[f], w->from[f].at.logical);
        }
        was = same ? pe->chunk : NULL;
    }
    v->taken += was != NULL;
    unsigned set[LITRYN_PAGE_FLOWS] = {0};
    if (was && !previous->verify)
    {
        /* Its items part is the chunk's: the rest is signed after it. */
        sem_flush(w);
        TRY(w->status);
        w->bytes->length = 0;
        for (unsigned f = 0; f < LITRYN_PAGE_FLOWS; ++f)
        {
            set[f] = was->set[f];
            w->from[f] = (semantic_base){.at = moved.flow[f], .set = set[f]};
        }
        ++v->copied;
    }
    else
    {
        /* Verify counts what the page takes: one it would take whole takes no piece. */
        const size_t pieces = v->taken_pieces;
        TRY(sign_pieces(g, w, page, made));
        v->taken_pieces = was ? pieces : v->taken_pieces;
        sem_flush(w);
        TRY(w->status);
        bool same = !was || (w->bytes->length == was->items_end &&
                             !memcmp(w->bytes->data, chunk_bytes(was), was->items_end) &&
                             litryn_page_pieces_equal(g->pieces, g->storage.items.data, was));
        for (unsigned f = 0; f < LITRYN_PAGE_FLOWS; ++f)
        {
            set[f] = w->from[f].set;
            same &= !was || (set[f] == was->set[f] &&
                             !memcmp(&w->from[f].at, &moved.flow[f], sizeof(moved.flow[f])));
        }
        /* Verify: the chunk's items part would have been these bytes and bases. */
        if (!same)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    const size_t items_end = w->bytes->length;
    for (size_t l = page->first_line; l < page->first_line + page->line_count; ++l)
    {
        w->flow = litryn_text_display_page_flow(d, p, l);
        const size_t par = litryn_text_display_line_paragraph(d, l);
        if (par >= s->paragraph_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_text_paragraph pp_at = litryn_text_paragraph_get(&s->records, par);
        const litryn_text_paragraph *pp = &pp_at;
        sem_put(w, (litryn_u64)pp->record->kind * 2 + pp->record->transient);
        if ((pp->record->kind == LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY || pp->record->transient) &&
            pp->identity.occurrence < s->occurrence_count)
        {
            litryn_content_cursor at = {0};
            const litryn_content_placement o =
                litryn_evaluated_placement_at(s, &at, pp->identity.occurrence);
            sem_relative(w, o.component, SET_COMPONENT);
            sem_forward(w, s, &at, o.forward);
            sem_target(w, g->targets, litryn_forward_paragraph_target(g->targets, par), 0, true);
        }
    }
    const litryn_native_gap_placement *placed = g->gaps ? g->gaps->placements.data : NULL;
    const size_t gap_count = g->gaps ? g->gaps->placements.length : 0;
    while (g->gap < gap_count && placed[g->gap].page < p)
    {
        ++g->gap;
    }
    for (; g->gap < gap_count && placed[g->gap].page == p; ++g->gap)
    {
        const litryn_native_gap_placement *gp = &placed[g->gap];
        w->flow = litryn_text_display_page_flow(d, p, gp->line);
        sem_put(w, 1);
        sem_signed(w, (litryn_i64)(gp->line - page->first_line));
        sem_signed(w, (litryn_i64)(gp->logical - w->from[w->flow].at.logical));
        sem_relative(w, gp->component, SET_COMPONENT);
        sem_target(w, g->targets, gp->target, 0, true);
        const litryn_i64 box[] = {gp->x, gp->left, gp->right, gp->top, gp->bottom};
        for (size_t k = 0; k < sizeof(box) / sizeof(box[0]); ++k)
        {
            sem_signed(w, box[k]);
        }
        sem_put(w, gp->singleton_right ? 1u : 0u);
    }
    sem_put(w, 0);
    sem_flush(w);
    TRY(w->status);
    if (!was || previous->verify)
    {
        const litryn_page_semantic_bases bases = writer_bases(w);
        return litryn_page_chunk_make(&g->storage, w->bytes->data, w->bytes->length, NULL, 0,
                                      items_end, g->pieces, page->line_count, run_count, set, made,
                                      &bases, out);
    }
    /* The rest signed as the last page's: that page's chunk, when this capture may hold it. */
    const unsigned char *bytes = chunk_bytes(was);
    const bool share = litryn_allocator_is_valid(g->share) &&
                       litryn_capture_same_allocator(was->allocator, g->share);
    if (share && w->bytes->length == was->length - was->items_end &&
        !memcmp(w->bytes->data, bytes + was->items_end, w->bytes->length))
    {
        ++((page_chunk *)(void *)was)->references;
        ++v->shared;
        *out = was;
        return LITRYN_OK;
    }
    const page_piece *pieces = chunk_pieces(was);
    if (!share)
    {
        for (size_t i = 0; i < was->lines; ++i)
        {
            g->pieces[i] = pieces[i];
            TRY(take_piece(g, g->pieces + i, pieces + i));
        }
        pieces = g->pieces;
    }
    return litryn_page_chunk_make(&g->storage, bytes, was->items_end, w->bytes->data,
                                  w->bytes->length, was->items_end, pieces, was->lines, was->runs,
                                  was->set, NULL, NULL, out);
}

void litryn_page_semantics_destroy(litryn_page_semantics *v)
{
    if (v)
    {
        const page_entry *pages = v->pages.data;
        for (size_t p = 0; p < v->pages.length; ++p)
        {
            litryn_page_chunk_release(pages[p].chunk);
        }
        litryn_vector_destroy(&v->pages);
        litryn_vector_destroy(&v->bases);
        litryn_vector_destroy(&v->runs);
        *v = (litryn_page_semantics){0};
    }
}

litryn_result litryn_page_semantics_create(litryn_allocator a, litryn_allocator records,
                                           const litryn_render_frame *frame,
                                           const litryn_forward_targets *targets,
                                           const litryn_native_gap_placements *gaps,
                                           const litryn_authored_result *authored,
                                           const litryn_page_semantics_previous *previous,
                                           litryn_page_semantics *out)
{
    if (!frame || !targets || !authored || !out || (gaps && gaps->frame != frame))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_text_display_view d;
    litryn_evaluated_snapshot s;
    TRY(litryn_text_display_get(litryn_render_frame_display(frame), &d));
    TRY(litryn_evaluated_get(litryn_render_frame_semantics(frame), &s));
    litryn_text_near near = {0};
    s.records.near = &near; /* Its lines read their paragraphs in order. */
    if (targets->view != litryn_render_frame_semantics(frame) ||
        targets->mapping_count != s.mapping_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (previous && (!previous->semantics || !previous->view || !previous->targets))
    {
        previous = NULL;
    }
    litryn_page_semantics v = {0};
    litryn_vector bytes = {0}; /* The page being signed. */
    litryn_result r = litryn_vector_init(&v.pages, a, sizeof(page_entry), _Alignof(page_entry));
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&v.bases, a, sizeof(litryn_page_semantic_bases),
                               _Alignof(litryn_page_semantic_bases));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&v.runs, a, sizeof(page_run), _Alignof(page_run));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&bytes, a, 1, 1);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_reserve_exact(&v.pages, d.page_count ? d.page_count : 1);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_reserve_exact(&v.bases, d.page_count ? d.page_count : 1);
    }
    /* The last capture's runs, and an eighth more, at once: an edit changes them little. */
    if (r == LITRYN_OK && previous)
    {
        const size_t runs = previous->semantics->runs.length;
        r = litryn_vector_reserve_exact(&v.runs, runs + runs / 8);
    }
    size_t most = 0;
    for (size_t p = 0; p < d.page_count; ++p)
    {
        most = litryn_text_display_page_at(&d, p).line_count > most
                   ? litryn_text_display_page_at(&d, p).line_count
                   : most;
    }
    page_signer g = {
        .d = &d,
        .s = &s,
        .targets = targets,
        .gaps = gaps,
        .authored = authored,
        .previous = previous,
        .storage = {.allocator = litryn_allocator_is_valid(records) ? records : a, .work = &v.work},
        .share = records,
        .v = &v};
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&g.storage.items, a, 1, 1);
    }
    if (r == LITRYN_OK && most)
    {
        r = most > SIZE_MAX / sizeof(page_piece)
                ? LITRYN_ERROR_LIMIT
                : litryn_allocate(a, most * sizeof(litryn_page_extent),
                                  _Alignof(litryn_page_extent), (void **)&g.extents);
    }
    if (r == LITRYN_OK && most)
    {
        r = litryn_allocate(a, most * sizeof(page_piece), _Alignof(page_piece), (void **)&g.pieces);
    }
    for (size_t p = 0; r == LITRYN_OK && p < d.page_count; ++p)
    {
        bytes.length = 0;
        g.storage.items.length = 0;
        semantic_writer w = {.bytes = &bytes};
        page_entry e = {.first_line = litryn_text_display_page_at(&d, p).first_line,
                        .run_first = v.runs.length};
        const page_entry *whole = NULL;
        litryn_page_semantic_bases bases = {0};
        litryn_page_semantic_bases moved = {0};
        page_run runs[LITRYN_PAGE_FLOWS];
        /* A pending page holds no items (PUBLISHING "Pending pages"). */
        if (litryn_text_display_page_exact(&d, p))
        {
            const size_t gap = g.gap;
            if (previous)
            {
                whole_page(&g, p, &whole, &moved, runs);
            }
            if (whole && !previous->verify)
            {
                /* Its chunk by reference, its runs moved: no line read. */
                const page_run *was_runs = entry_runs(previous->semantics, whole);
                for (size_t k = 0; r == LITRYN_OK && k < whole->chunk->runs; ++k)
                {
                    r = litryn_vector_append(&v.runs, &runs[was_runs[k].flow], 1);
                }
                ++((page_chunk *)(void *)whole->chunk)->references;
                e.chunk = whole->chunk;
                memcpy(e.extent, whole->extent, sizeof(e.extent));
                memcpy(e.set, whole->set, sizeof(e.set));
                bases = moved;
                ++v.copied;
                ++v.taken;
                ++v.shared;
                ++v.work.copied;
                const litryn_native_gap_placement *placed = gaps ? gaps->placements.data : NULL;
                while (placed && g.gap < gaps->placements.length && placed[g.gap].page <= p)
                {
                    ++g.gap;
                }
            }
            else
            {
                g.gap = gap;
                r = sign_semantics(&g, &w, p, e.extent, &e.chunk);
                e.gaps = g.gap != gap;
                bases = writer_bases(&w);
                for (unsigned f = 0; f < LITRYN_PAGE_FLOWS; ++f)
                {
                    e.set[f] = w.from[f].set;
                }
            }
            /* Verify: the page taken whole would have been the one signed. */
            if (r == LITRYN_OK && whole && previous->verify)
            {
                const page_run *signed_runs = entry_runs(&v, &e);
                bool same = e.chunk && !memcmp(e.extent, whole->extent, sizeof(e.extent)) &&
                            !memcmp(e.set, whole->set, sizeof(e.set)) &&
                            e.chunk->length == whole->chunk->length &&
                            e.chunk->runs == whole->chunk->runs &&
                            v.runs.length - e.run_first == whole->chunk->runs &&
                            litryn_page_signatures_equal(e.chunk, whole->chunk) &&
                            !memcmp(&bases, &moved, sizeof(moved));
                for (size_t k = 0; same && k < whole->chunk->runs; ++k)
                {
                    const page_run *run = &runs[signed_runs[k].flow];
                    same = signed_runs[k].lo == run->lo && signed_runs[k].hi == run->hi;
                }
                r = same ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        if (r == LITRYN_OK)
        {
            r = litryn_vector_append(&v.pages, &e, 1);
        }
        if (r != LITRYN_OK)
        {
            litryn_page_chunk_release(e.chunk);
        }
        else
        {
            r = litryn_vector_append(&v.bases, &bases, 1);
        }
    }
    if (g.extents)
    {
        litryn_deallocate(a, g.extents, most * sizeof(litryn_page_extent),
                          _Alignof(litryn_page_extent));
    }
    if (g.pieces)
    {
        litryn_deallocate(a, g.pieces, most * sizeof(page_piece), _Alignof(page_piece));
    }
    litryn_vector_destroy(&g.storage.items);
    litryn_vector_destroy(&bytes);
    if (r != LITRYN_OK)
    {
        litryn_page_semantics_destroy(&v);
        return r;
    }
    *out = v;
    return LITRYN_OK;
}

size_t litryn_page_semantics_page_count(const litryn_page_semantics *v)
{
    return v ? v->pages.length : 0;
}

const litryn_page_semantic_bases *litryn_page_semantics_bases(const litryn_page_semantics *v)
{
    return v ? v->bases.data : NULL;
}

bool litryn_page_semantics_equal(const litryn_page_semantics *a, size_t p,
                                 const litryn_page_semantics *b, size_t q)
{
    if (!a || !b || p >= a->pages.length || q >= b->pages.length)
    {
        return false;
    }
    const page_chunk *x = ((const page_entry *)a->pages.data)[p].chunk;
    const page_chunk *y = ((const page_entry *)b->pages.data)[q].chunk;
    return litryn_page_signatures_equal(x, y);
}
