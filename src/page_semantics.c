#include "native_edit_capture.h"
#include "native_edit_sources.h"
#include "page_semantic_items.h"
#include "page_semantic_runs.h"
#include <string.h>

#define TRY(x) \
    do \
    { \
        litryn_result s_ = (x); \
        if (s_ != LITRYN_OK) \
            return s_; \
    } while (0)

/* Page semantic signatures: LEB128, signed values zigzag first, exact. */
/* One line's piece of a page's items part: items [lo, hi) of its run `run`, signed with numbers
 * relative to the piece (its logical start `origin`, and the first of each kind it reads:
 * `base`, those `set` holds), at bytes [offset, offset + length) of the page's signature. The
 * page's bytes give after it the piece's origin and bases relative to the page's. `line`: its
 * line on its page. While a page is signed its numbers are the capture's; in a page chunk the
 * items are relative to their run's first, the origin to the page's logical base and the bases
 * it sets to the page's. */
typedef struct page_piece
{
    size_t offset, length, lo, hi, run, line, origin;
    size_t line_lo, line_hi; /* The items its line's own extent reads, as its move proves them. */
    litryn_page_semantic_base base;
    unsigned set;
} page_piece;

/* A page's semantic signature as a chunk: immutable once built, freed with its last reference,
 * so a later capture of the story whose page reads the same items moved and signs the same rest
 * takes it by reference. Followed by its pieces, one per line in line order, then its `length`
 * bytes: the items part, [0, items_end), then its paragraphs' kinds and gaps. `set`: the kinds
 * whose bases the items part set; `runs`: how many item ranges the page reads. */
typedef struct page_chunk
{
    litryn_allocator allocator;
    size_t references, size;
    size_t length, items_end, lines, runs;
    unsigned set;
} page_chunk;

#define PAGE_HEAD \
    ((sizeof(page_chunk) + _Alignof(page_piece) - 1) / _Alignof(page_piece) * _Alignof(page_piece))

static page_piece *chunk_pieces(const page_chunk *c)
{
    return (page_piece *)(void *)((unsigned char *)(void *)(page_chunk *)c + PAGE_HEAD);
}

static const unsigned char *chunk_bytes(const page_chunk *c)
{
    return (const unsigned char *)(chunk_pieces(c) + c->lines);
}

static void page_chunk_release(const page_chunk *c)
{
    if (c)
    {
        /* Only the count changes after a chunk is built. */
        page_chunk *m = (page_chunk *)(void *)c;
        if (!--m->references)
        {
            litryn_deallocate(m->allocator, m, m->size, _Alignof(page_chunk));
        }
    }
}

/* Per page of litryn_page_semantics.pages: its chunk (NULL: a pending page, whose signature is
 * empty), its first display line and its first run in litryn_page_semantics.runs, and
 * whether gaps stand on it. */
typedef struct page_entry
{
    const page_chunk *chunk;
    size_t first_line, run_first;
    size_t extent; /* Logical width of the run when there is just one. */
    unsigned set;  /* All bases read, including the tail. */
    bool gaps;
} page_entry;

/* A run of a page's items: [lo, hi). */
typedef struct page_run
{
    size_t lo, hi;
} page_run;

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
    const page_run *run = (const page_run *)v->runs.data + e->run_first + piece->run;
    *lo = run->lo + piece->line_lo;
    *hi = run->lo + piece->line_hi;
    return true;
}

typedef struct semantic_writer
{
    litryn_vector *bytes;
    litryn_page_semantic_base base;
    bool component, target, authority, source;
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

/* A number relative to the page's base for its kind: the first one the page reads. None is its
 * own value. */
static void sem_relative(semantic_writer *w, size_t value, bool *set, size_t *base)
{
    if (value == SIZE_MAX)
    {
        sem_put(w, 0);
        return;
    }
    if (!*set)
    {
        *set = true;
        *base = value;
    }
    sem_put(w, 1);
    sem_signed(w, (litryn_i64)(value - *base));
}

/* A target as cells read it: its kind and authority, and with sources its marker origin and gap
 * position, which only a persistent empty paragraph's, an inline object's and a gap's cell
 * take. */
static void sem_target(semantic_writer *w, const litryn_forward_targets *targets, size_t id,
                       bool sources)
{
    sem_relative(w, id, &w->target, &w->base.target);
    if (id == SIZE_MAX || id >= litryn_forward_target_count(targets))
    {
        return;
    }
    const litryn_forward_target held = litryn_forward_target_at(targets, NULL, id);
    const litryn_forward_target *t = &held;
    /* Not its extent: only word edges read that, and annotate_words reads each target whole. */
    sem_put(w, (litryn_u64)t->kind);
    sem_relative(w, t->authority, &w->authority, &w->base.authority);
    sem_put(
        w,
        t->authority < targets->authorities.length
            ? (litryn_u64)((const litryn_visual_authority *)targets->authorities.data)[t->authority]
                      .kind +
                  1
            : 0);
    if (sources)
    {
        sem_relative(w, t->gap_position, &w->source, &w->base.source);
        /* A target with no marker origin (a Text's) gives no position: an absolute zero there
         * would make every later origin on the page absolute, an edit before the page changing
         * its signature. */
        sem_relative(w, t->marker_origin.length ? t->marker_origin.start : SIZE_MAX, &w->source,
                     &w->base.source);
        sem_put(w, t->marker_origin.length);
    }
}

static void sem_forward(semantic_writer *w, const litryn_evaluated_snapshot *s, size_t forward)
{
    sem_put(w, forward == SIZE_MAX || forward >= s->forward_count
                   ? 0
                   : (litryn_u64)s->forwards[forward].state + 1);
}

/* The page's items, [lo, hi), and their mappings, relative to the page: the items part. */
static litryn_result sign_items(semantic_writer *w, const litryn_evaluated_snapshot *s,
                                const litryn_forward_targets *targets,
                                const litryn_authored_result *authored, size_t from, size_t lo,
                                size_t hi)
{
    size_t at = 0;
    size_t cursor = 0;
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
            const size_t mapped = litryn_forward_mapping_target(targets, &hint, j);
            if (mapped != SIZE_MAX && mapped < litryn_forward_target_count(targets))
            {
                const litryn_forward_target object =
                    litryn_forward_target_at(targets, &hint, mapped);
                origin =
                    object.kind == LITRYN_FORWARD_TARGET_OBJECT ? object.marker_origin : origin;
            }
            sem_relative(w, mapped != SIZE_MAX ? origin.start : SIZE_MAX, &w->source,
                         &w->base.source);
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
            sem_relative(w, m->component, &w->component, &w->base.component);
            sem_forward(w, s, m->forward);
            sem_target(w, targets, mapped, false);
        }
    }
    sem_put(w, 0);
    return w->status;
}

/* The run reads one byte beyond each end. In a matched run the
 * paragraph bases predict both item numbers. Each bound checks the
 * prediction against this snapshot before using it. */
static page_run item_range(const litryn_evaluated_snapshot *s, size_t from, size_t to, size_t first,
                           size_t last, const page_run *previous, size_t shift)
{
    size_t probes = 0;
    const size_t lo = litryn_text_item_search(&s->records, &first, LITRYN_TEXT_ITEM_ENDS_PAST,
                                              from ? from - 1 : 0,
                                              previous ? previous->lo + shift : SIZE_MAX, &probes);
    const size_t hi =
        litryn_text_item_search(&s->records, &last, LITRYN_TEXT_ITEM_STARTS_AT_OR_PAST, to + 1,
                                previous ? previous->hi + shift : SIZE_MAX, &probes);
    return (page_run){lo ? lo - 1 : 0, hi};
}

enum
{
    SET_COMPONENT = 1,
    SET_TARGET = 2,
    SET_AUTHORITY = 4,
    SET_SOURCE = 8
};

/* Whether every kind `set` holds a base for moves by a difference d found. */
static bool set_moved(unsigned set, const litryn_page_item_deltas *d)
{
    const unsigned kinds[4] = {SET_COMPONENT, SET_TARGET, SET_AUTHORITY, SET_SOURCE};
    for (size_t k = 0; k < 4; ++k)
    {
        if ((set & kinds[k]) && !d->have[k])
        {
            return false;
        }
    }
    return true;
}

static unsigned writer_set(const semantic_writer *w)
{
    return (w->component ? SET_COMPONENT : 0u) | (w->target ? SET_TARGET : 0u) |
           (w->authority ? SET_AUTHORITY : 0u) | (w->source ? SET_SOURCE : 0u);
}

/* Piece p's origin and bases after its bytes, relative to the page's (the first piece reading a
 * kind sets the page's base for it). */
static void piece_trailer(semantic_writer *w, const page_piece *p, size_t from)
{
    sem_signed(w, (litryn_i64)(p->origin - from));
    sem_relative(w, (p->set & SET_COMPONENT) ? p->base.component : SIZE_MAX, &w->component,
                 &w->base.component);
    sem_relative(w, (p->set & SET_TARGET) ? p->base.target : SIZE_MAX, &w->target, &w->base.target);
    sem_relative(w, (p->set & SET_AUTHORITY) ? p->base.authority : SIZE_MAX, &w->authority,
                 &w->base.authority);
    sem_relative(w, (p->set & SET_SOURCE) ? p->base.source : SIZE_MAX, &w->source, &w->base.source);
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
    const page_run *run = (const page_run *)v->runs.data + e->run_first + r->run;
    const litryn_page_semantic_base *b =
        (const litryn_page_semantic_base *)v->bases.data + (lo - 1);
    *out = *r;
    out->lo += run->lo;
    out->hi += run->lo;
    out->line_lo += run->lo;
    out->line_hi += run->lo;
    out->origin += b->logical;
    out->base.component += (r->set & SET_COMPONENT) ? b->component : 0;
    out->base.target += (r->set & SET_TARGET) ? b->target : 0;
    out->base.authority += (r->set & SET_AUTHORITY) ? b->authority : 0;
    out->base.source += (r->set & SET_SOURCE) ? b->source : 0;
    *bytes = chunk_bytes(c);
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
                                 .by = {m->component, m->target, m->authority, m->source}};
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

/* The last capture's piece line `line` may take: its move's (piece_moved), else the display's
 * match for it, else the line at the last taken piece's offset; it reads the same items moved
 * (same_items, *by) and moves every base it sets. In *was, with its page's bytes; false for
 * none. */
static bool piece_taken(const litryn_text_display_view *d, const litryn_evaluated_snapshot *s,
                        const litryn_forward_targets *targets,
                        const litryn_page_semantics_previous *previous, const page_piece *piece,
                        size_t line, long long *offset, bool *have_offset,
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
    const size_t candidates[2] = {d->line_matches ? d->line_matches[line] : SIZE_MAX,
                                  *have_offset && (long long)line + *offset >= 0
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
    bool ordered_pages;
    litryn_line_starts starts;
    litryn_page_extent *extents; /* Room for a page's lines' extents, */
    page_piece *pieces;          /* and pieces. */
    /* Chunks are made by `chunks`; the last capture's is taken by reference only when `share`
     * made it, which outlives every capture that may hold it. */
    litryn_allocator chunks, share;
    size_t gap; /* The page's first gap placement or later. */
    litryn_page_semantics *v;
} page_signer;

/* The page's items part, a piece per line in each run (page_piece, at its line in g->pieces): a
 * line the display took from the last display whose piece reads the same items moved takes that
 * piece's bytes, its bases moved by the differences (under verify they are signed as well and
 * must be equal); any other is signed. */
static litryn_result sign_pieces(page_signer *g, semantic_writer *w,
                                 const litryn_glyph_geometry_page *page, size_t from,
                                 const page_run *made)
{
    const litryn_page_semantics_previous *previous = g->previous;
    const litryn_page_extent *extents = g->extents;
    long long offset = 0;
    bool have_offset = false;
    litryn_page_item_walk own = {.at = 0, .last = SIZE_MAX};
    size_t run = 0;
    for (size_t l = 0; l < page->line_count; ++run)
    {
        size_t to = 0;
        size_t next = 0;
        TRY(litryn_page_run_end(&g->starts, extents, page->line_count, l, &next, &to));
        sem_put(w, next - l);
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
            litryn_page_item_deltas by = {0};
            page_piece was = {0};
            const unsigned char *was_bytes = NULL;
            const bool taken = piece_taken(g->d, g->s, g->targets, previous, &piece, line, &offset,
                                           &have_offset, &by, &was, &was_bytes);
            sem_flush(w);
            TRY(w->status);
            piece.offset = w->bytes->length;
            if (taken && !previous->verify)
            {
                TRY(litryn_vector_append(w->bytes, was_bytes + was.offset, was.length));
                piece.set = was.set;
                piece.base = was.base;
                piece.base.component += by.by[0];
                piece.base.target += by.by[1];
                piece.base.authority += by.by[2];
                piece.base.source += by.by[3];
                ++g->v->taken_pieces;
                ++g->v->work.copied;
            }
            else
            {
                semantic_writer p = {.bytes = w->bytes};
                ++g->v->work.made;
                TRY(sign_items(&p, g->s, g->targets, g->authored, piece.origin, piece.lo,
                               piece.hi));
                sem_flush(&p);
                TRY(p.status);
                piece.set = writer_set(&p);
                piece.base = p.base;
                if (taken &&
                    (piece.set != was.set || w->bytes->length - piece.offset != was.length ||
                     memcmp((const unsigned char *)w->bytes->data + piece.offset,
                            was_bytes + was.offset, was.length) ||
                     ((piece.set & SET_COMPONENT) &&
                      piece.base.component != was.base.component + by.by[0]) ||
                     ((piece.set & SET_TARGET) &&
                      piece.base.target != was.base.target + by.by[1]) ||
                     ((piece.set & SET_AUTHORITY) &&
                      piece.base.authority != was.base.authority + by.by[2]) ||
                     ((piece.set & SET_SOURCE) && piece.base.source != was.base.source + by.by[3])))
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT; /* Verify: the taken piece differs. */
                }
                g->v->taken_pieces += taken; /* Verify counts what it would take. */
            }
            piece.length = w->bytes->length - piece.offset;
            piece_trailer(w, &piece, from);
            g->pieces[piece.line] = piece;
        }
        l = next;
    }
    return w->status;
}

/* A page's chunk with one reference: bytes `head` then `tail`, its items part [0, items_end); its
 * pieces, one per line, with the capture's numbers made relative to its runs `made` and its bases
 * `base`, or with no runs given already relative. */
static litryn_result chunk_make(litryn_allocator a, const unsigned char *head, size_t head_length,
                                const unsigned char *tail, size_t tail_length, size_t items_end,
                                const page_piece *pieces, size_t lines, size_t runs, unsigned set,
                                const page_run *made, const litryn_page_semantic_base *base,
                                const page_chunk **out)
{
    if (tail_length > SIZE_MAX - head_length ||
        lines > (SIZE_MAX - PAGE_HEAD - head_length - tail_length) / sizeof(page_piece))
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t length = head_length + tail_length;
    const size_t size = PAGE_HEAD + lines * sizeof(page_piece) + length;
    page_chunk *c = NULL;
    TRY(litryn_allocate(a, size, _Alignof(page_chunk), (void **)&c));
    *c = (page_chunk){.allocator = a,
                      .references = 1,
                      .size = size,
                      .length = length,
                      .items_end = items_end,
                      .lines = lines,
                      .runs = runs,
                      .set = set};
    page_piece *p = chunk_pieces(c);
    for (size_t k = 0; k < lines; ++k)
    {
        p[k] = pieces[k];
        if (made)
        {
            const size_t first = made[p[k].run].lo;
            p[k].lo -= first;
            p[k].hi -= first;
            p[k].line_lo -= first;
            p[k].line_hi -= first;
            p[k].origin -= base->logical;
            p[k].base.logical = 0;
            p[k].base.component =
                (p[k].set & SET_COMPONENT) ? p[k].base.component - base->component : 0;
            p[k].base.target = (p[k].set & SET_TARGET) ? p[k].base.target - base->target : 0;
            p[k].base.authority =
                (p[k].set & SET_AUTHORITY) ? p[k].base.authority - base->authority : 0;
            p[k].base.source = (p[k].set & SET_SOURCE) ? p[k].base.source - base->source : 0;
        }
    }
    unsigned char *bytes = (unsigned char *)(p + lines);
    if (head_length)
    {
        memcpy(bytes, head, head_length);
    }
    if (tail_length)
    {
        memcpy(bytes + head_length, tail, tail_length);
    }
    *out = c;
    return LITRYN_OK;
}

/* An ordered display places no other page's line between this page's
 * lines. A matching line chunk keeps the extent of its one logical run.
 * Look up that run at its actual position, including both boundaries.
 * Compare marker targets at their paragraph offsets. A gap requires signing the tail. */
static void whole_page(page_signer *g, size_t p, const page_entry **was,
                       litryn_page_semantic_base *base, size_t *items)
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
    const litryn_text_display_page_lines *at = d->page_lines ? &d->page_lines[p] : NULL;
    if (!g->ordered_pages || !old || gaps || !at || !at->chunk || !previous->matches ||
        p >= previous->match_count || previous->matches[p] >= previous->semantics->pages.length ||
        !litryn_allocator_is_valid(g->share))
    {
        return;
    }
    const size_t match = previous->matches[p];
    const page_entry *pe = (const page_entry *)previous->semantics->pages.data + match;
    if (!pe->chunk || pe->chunk->runs != 1 || pe->gaps ||
        !litryn_text_display_same_page_lines(old, match, d, p) ||
        !litryn_capture_same_allocator(pe->chunk->allocator, g->share) ||
        pe->chunk->lines != litryn_text_display_page_at(d, p).line_count)
    {
        return;
    }
    const size_t low = at->paragraph - at->chunk->paragraph_below;
    const size_t high = at->paragraph + at->chunk->paragraph_above;
    const litryn_text_display_page_lines *last = &old->page_lines[match];
    const size_t former = last->paragraph - at->chunk->paragraph_below;
    const litryn_page_semantic_base *pb =
        (const litryn_page_semantic_base *)previous->semantics->bases.data + match;
    const size_t from = pb->logical + at->logical - last->logical;
    if ((!from != !pb->logical) || pe->extent >= SIZE_MAX - from)
    {
        return;
    }
    const page_run *run = (const page_run *)previous->semantics->runs.data + pe->run_first;
    const size_t shift =
        g->s->paragraphs[low].first_item - previous->view->paragraphs[former].first_item;
    const page_run now =
        item_range(g->s, from, from + pe->extent, low ? low - 1 : 0, high, run, shift);
    litryn_page_item_deltas delta = {0};
    const unsigned set = pe->set;
    if (!litryn_page_items_equal(g->s, g->targets, now.lo, now.hi, from, previous->view,
                                 previous->targets, run->lo, run->hi, pb->logical, &delta) ||
        !set_moved(pe->chunk->set, &delta) ||
        !litryn_page_markers_equal(g->s, g->targets, low, previous->view, previous->targets, former,
                                   high - low + 1, &delta, &g->v->work.compared) ||
        !set_moved(set, &delta))
    {
        return;
    }
    *base = (litryn_page_semantic_base){
        .logical = from,
        .component = (set & SET_COMPONENT) ? pb->component + delta.by[0] : 0,
        .target = (set & SET_TARGET) ? pb->target + delta.by[1] : 0,
        .authority = (set & SET_AUTHORITY) ? pb->authority + delta.by[2] : 0,
        .source = (set & SET_SOURCE) ? pb->source + delta.by[3] : 0};
    *items = now.lo - run->lo;
    *was = pe;
}

/* Page p's signature into w (its bytes, emptied), then its chunk (*out): taken by reference from
 * the last capture's page when its items are that page's moved and the rest signs the same. */
static litryn_result sign_semantics(page_signer *g, semantic_writer *w, size_t p, size_t *extent,
                                    const page_chunk **out)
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
        return chunk_make(g->chunks, w->bytes->data, w->bytes->length, NULL, 0, w->bytes->length,
                          NULL, 0, 0, 0, NULL, NULL, out);
    }
    /* Its lines' extents in logical order. A page's items are those of its runs: lines whose
     * extents no other page's line starts between (a page holding its column's footnotes holds
     * the text's lines and the notes' far after them, which every page between reads). */
    size_t match = SIZE_MAX;
    if (previous && previous->matches && p < previous->match_count)
    {
        match = previous->matches[p];
    }
    v->work.walked += page->line_count;
    for (size_t l = 0; l < page->line_count; ++l)
    {
        const litryn_glyph_geometry_line line =
            litryn_text_display_line_at(d, page->first_line + l);
        litryn_page_extent e = {line.logical_start, line.logical_start + line.logical_length, l};
        size_t at = l;
        while (at > 0 && extents[at - 1].start > e.start)
        {
            extents[at] = extents[at - 1];
            --at;
        }
        extents[at] = e;
    }
    const size_t from = extents[0].start;
    w->base.logical = from;
    sem_put(w, from ? 1u : 0u);
    const size_t run_first = v->runs.length;
    size_t run_count = 0;
    for (size_t l = 0; l < page->line_count; ++run_count)
    {
        size_t to = 0;
        size_t next = 0;
        TRY(litryn_page_run_end(&g->starts, extents, page->line_count, l, &next, &to));
        /* One byte either side: a hard break before the run's first cell, a generated
         * insertion after its last. */
        *extent = to - from;
        const page_run run = item_range(s, extents[l].start, to, 0, 0, NULL, 0);
        TRY(litryn_vector_append(&v->runs, &run, 1));
        l = next;
    }
    sem_put(w, run_count);
    const page_run *made = (const page_run *)v->runs.data + run_first;
    /* A page the display matched to one of the last capture's takes its items part from that
     * page's signature when its items are that page's moved (same_items); under verify it is
     * signed and the two compared, bytes and bases. */
    const page_chunk *was = NULL;
    const litryn_page_semantic_base *pb = NULL;
    litryn_page_item_deltas moved_by = {0};
    if (previous && match < previous->semantics->pages.length)
    {
        const page_entry *pe = (const page_entry *)previous->semantics->pages.data + match;
        pb = (const litryn_page_semantic_base *)previous->semantics->bases.data + match;
        const page_run *was_runs = (const page_run *)previous->semantics->runs.data + pe->run_first;
        bool same = pe->chunk && pe->chunk->lines == page->line_count &&
                    pe->chunk->runs == run_count && (pb->logical != 0) == (from != 0);
        v->work.compared += same ? page->line_count : 0;
        for (size_t k = 0; same && k < run_count; ++k)
        {
            same = litryn_page_items_equal(s, g->targets, made[k].lo, made[k].hi, from,
                                           previous->view, previous->targets, was_runs[k].lo,
                                           was_runs[k].hi, pb->logical, &moved_by);
        }
        if (same && set_moved(pe->chunk->set, &moved_by))
        {
            was = pe->chunk;
        }
    }
    v->taken += was != NULL;
    unsigned set = 0;
    if (was && !previous->verify)
    {
        /* Its items part is the chunk's: the rest is signed after it. */
        sem_flush(w);
        TRY(w->status);
        w->bytes->length = 0;
        set = was->set;
        w->component = (set & SET_COMPONENT) != 0;
        w->target = (set & SET_TARGET) != 0;
        w->authority = (set & SET_AUTHORITY) != 0;
        w->source = (set & SET_SOURCE) != 0;
        w->base.component = w->component ? pb->component + moved_by.by[0] : 0;
        w->base.target = w->target ? pb->target + moved_by.by[1] : 0;
        w->base.authority = w->authority ? pb->authority + moved_by.by[2] : 0;
        w->base.source = w->source ? pb->source + moved_by.by[3] : 0;
        ++v->copied;
    }
    else
    {
        /* Verify counts what the page takes: one it would take whole takes no piece. */
        const size_t pieces = v->taken_pieces;
        TRY(sign_pieces(g, w, page, from, made));
        v->taken_pieces = was ? pieces : v->taken_pieces;
        sem_flush(w);
        TRY(w->status);
        set = writer_set(w);
        /* Verify: the chunk's items part would have been these bytes and bases. */
        if (was && (set != was->set || w->bytes->length != was->items_end ||
                    memcmp(w->bytes->data, chunk_bytes(was), was->items_end) ||
                    (w->component && w->base.component != pb->component + moved_by.by[0]) ||
                    (w->target && w->base.target != pb->target + moved_by.by[1]) ||
                    (w->authority && w->base.authority != pb->authority + moved_by.by[2]) ||
                    (w->source && w->base.source != pb->source + moved_by.by[3])))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    const size_t items_end = w->bytes->length;
    for (size_t l = page->first_line; l < page->first_line + page->line_count; ++l)
    {
        const size_t par = litryn_text_display_line_paragraph(d, l);
        if (par >= s->paragraph_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_text_paragraph *pp = &s->paragraphs[par];
        sem_put(w, (litryn_u64)pp->kind * 2 + pp->transient);
        if ((pp->kind == LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY || pp->transient) &&
            pp->identity.occurrence < s->occurrence_count)
        {
            const litryn_evaluated_occurrence *o = &s->occurrences[pp->identity.occurrence];
            sem_relative(w, o->component, &w->component, &w->base.component);
            sem_forward(w, s, o->forward);
            sem_target(w, g->targets, litryn_forward_paragraph_target(g->targets, par), true);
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
        sem_put(w, 1);
        sem_signed(w, (litryn_i64)(gp->line - page->first_line));
        sem_signed(w, (litryn_i64)(gp->logical - from));
        sem_relative(w, gp->component, &w->component, &w->base.component);
        sem_target(w, g->targets, gp->target, true);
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
        return chunk_make(g->chunks, w->bytes->data, w->bytes->length, NULL, 0, items_end,
                          g->pieces, page->line_count, run_count, set, made, &w->base, out);
    }
    /* The rest signed as the last page's: that page's chunk, when this capture may hold it. */
    const unsigned char *bytes = chunk_bytes(was);
    if (litryn_allocator_is_valid(g->share) &&
        litryn_capture_same_allocator(was->allocator, g->share) &&
        w->bytes->length == was->length - was->items_end &&
        !memcmp(w->bytes->data, bytes + was->items_end, w->bytes->length))
    {
        ++((page_chunk *)(void *)was)->references;
        ++v->shared;
        *out = was;
        return LITRYN_OK;
    }
    return chunk_make(g->chunks, bytes, was->items_end, w->bytes->data, w->bytes->length,
                      was->items_end, chunk_pieces(was), was->lines, was->runs, was->set, NULL,
                      NULL, out);
}

void litryn_page_semantics_destroy(litryn_page_semantics *v)
{
    if (v)
    {
        const page_entry *pages = v->pages.data;
        for (size_t p = 0; p < v->pages.length; ++p)
        {
            page_chunk_release(pages[p].chunk);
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
        r = litryn_vector_init(&v.bases, a, sizeof(litryn_page_semantic_base),
                               _Alignof(litryn_page_semantic_base));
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
    bool ordered = previous && previous->display && d.page_lines;
    size_t end = 0;
    for (size_t p = 0; p < d.page_count; ++p)
    {
        if (ordered && d.page_lines[p].chunk)
        {
            const litryn_text_display_page_lines *at = &d.page_lines[p];
            const litryn_text_display_line_chunk *k = at->chunk;
            ordered = k->ordered_starts && k->flow_count == 1 && k->count &&
                      at->logical + k->lines[0].logical_start >= end;
            if (ordered)
            {
                end = at->logical + k->lines[k->count - 1].logical_start;
            }
        }
        most = litryn_text_display_page_at(&d, p).line_count > most
                   ? litryn_text_display_page_at(&d, p).line_count
                   : most;
    }
    page_signer g = {.d = &d,
                     .s = &s,
                     .targets = targets,
                     .gaps = gaps,
                     .authored = authored,
                     .previous = previous,
                     .ordered_pages = ordered,
                     .starts = {.allocator = a, .display = &d},
                     .chunks = litryn_allocator_is_valid(records) ? records : a,
                     .share = records,
                     .v = &v};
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
        semantic_writer w = {.bytes = &bytes};
        page_entry e = {.first_line = litryn_text_display_page_at(&d, p).first_line,
                        .run_first = v.runs.length};
        const page_entry *whole = NULL;
        litryn_page_semantic_base moved = {0};
        size_t items = 0;
        /* A pending page holds no items (PUBLISHING "Pending pages"). */
        if (litryn_text_display_page_exact(&d, p))
        {
            const size_t gap = g.gap;
            if (previous)
            {
                whole_page(&g, p, &whole, &moved, &items);
            }
            if (whole && !previous->verify)
            {
                /* Its chunk by reference, its runs moved: no line read. */
                const page_run *was_runs =
                    (const page_run *)previous->semantics->runs.data + whole->run_first;
                for (size_t k = 0; r == LITRYN_OK && k < whole->chunk->runs; ++k)
                {
                    const page_run run = {was_runs[k].lo + items, was_runs[k].hi + items};
                    r = litryn_vector_append(&v.runs, &run, 1);
                }
                ++((page_chunk *)(void *)whole->chunk)->references;
                e.chunk = whole->chunk;
                e.extent = whole->extent;
                e.set = whole->set;
                w.base = moved;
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
                r = sign_semantics(&g, &w, p, &e.extent, &e.chunk);
                e.gaps = g.gap != gap;
                e.set = writer_set(&w);
            }
            /* Verify: the page taken whole would have been the one signed. */
            if (r == LITRYN_OK && whole && previous->verify)
            {
                const page_run *was_runs =
                    (const page_run *)previous->semantics->runs.data + whole->run_first;
                const page_run *runs = (const page_run *)v.runs.data + e.run_first;
                bool same =
                    e.chunk && e.extent == whole->extent && e.set == whole->set &&
                    e.chunk->length == whole->chunk->length &&
                    e.chunk->runs == whole->chunk->runs &&
                    v.runs.length - e.run_first == whole->chunk->runs &&
                    !memcmp(chunk_bytes(e.chunk), chunk_bytes(whole->chunk), e.chunk->length) &&
                    !memcmp(&w.base, &moved, sizeof(moved));
                for (size_t k = 0; same && k < whole->chunk->runs; ++k)
                {
                    same = runs[k].lo == was_runs[k].lo + items &&
                           runs[k].hi == was_runs[k].hi + items;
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
            page_chunk_release(e.chunk);
        }
        else
        {
            r = litryn_vector_append(&v.bases, &w.base, 1);
        }
    }
    litryn_line_starts_destroy(&g.starts);
    if (g.extents)
    {
        litryn_deallocate(a, g.extents, most * sizeof(litryn_page_extent),
                          _Alignof(litryn_page_extent));
    }
    if (g.pieces)
    {
        litryn_deallocate(a, g.pieces, most * sizeof(page_piece), _Alignof(page_piece));
    }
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

const litryn_page_semantic_base *litryn_page_semantics_bases(const litryn_page_semantics *v)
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
    if (x == y)
    {
        return true;
    }
    const size_t n = x ? x->length : 0;
    return n == (y ? y->length : 0) && (!n || !memcmp(chunk_bytes(x), chunk_bytes(y), n));
}
