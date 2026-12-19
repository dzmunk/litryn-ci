#include "paragraph_key.h"
#include "paragraph_optimizer_internal.h"
#include <string.h>

/* A resumed search (PARAGRAPH_OPTIMIZATION "Resumed search"). A search's states at a candidate
 * follow from the edges ending there, and an edge reads only its line's text and shaping, the
 * patches at its two ends and the admission of its break: kept by value with what it read, a
 * paragraph's last search gives a search of it after an edit every state of the candidates whose
 * lines read nothing that changed, exactly. */
#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

typedef litryn_optimizer_builder builder;
typedef litryn_optimizer_state state;
typedef litryn_optimizer_candidate candidate;

/* A run as an edge reads it, less its length: its style is the resume key's (its spans). */
typedef struct kept_run
{
    size_t paragraph, logical_start, end, context_start, first_glyph, first_cluster;
    litryn_typesetting_face face;
    unsigned char level;
    litryn_typesetting_direction direction;
    litryn_typesetting_script script;
    litryn_u32 units_per_em, capabilities;
    bool joins_next;
} kept_run;

/* A candidate of the kept search, and the first and last bytes its edges read. */
typedef struct kept_candidate
{
    litryn_line_plan_line line;
    bool mandatory, terminal, authored;
    litryn_u32 penalty;
    size_t back, reach;
} kept_candidate;

enum
{
    KEPT_PREFIX = 1,
    KEPT_PREPARED = 2
};

struct litryn_optimizer_resume
{
    litryn_allocator allocator;
    size_t end; /* The paragraph's end byte. */
    litryn_vector context, spans;
    litryn_vector scalars, graphemes, runs, clusters, glyphs, opportunities, hyphens;
    litryn_vector candidates, marks, starts, states, flags, edges;
    /* Once selected (litryn_optimizer_resume_select): its selected lines in order, each as its
     * state's index times two plus the line's record in that state. */
    litryn_vector selected;
    litryn_u64 plan; /* See litryn_optimizer_resume_name; zero for none. */
};

void litryn_optimizer_resume_destroy(litryn_optimizer_resume *r)
{
    if (!r)
    {
        return;
    }
    litryn_vector *v[] = {&r->context, &r->spans,      &r->scalars, &r->graphemes,
                          &r->runs,    &r->clusters,   &r->glyphs,  &r->opportunities,
                          &r->hyphens, &r->candidates, &r->marks,   &r->starts,
                          &r->states,  &r->flags,      &r->edges,   &r->selected};
    for (size_t i = 0; i < sizeof(v) / sizeof(*v); ++i)
    {
        litryn_vector_destroy(v[i]);
    }
    litryn_deallocate(r->allocator, r, sizeof(*r), _Alignof(litryn_optimizer_resume));
}

litryn_result litryn_optimizer_resumption_init(litryn_optimizer_resumption *x, litryn_allocator a,
                                               size_t start_size, size_t start_alignment)
{
    TRY(litryn_vector_init(&x->context, a, 1, 1));
    TRY(litryn_vector_init(&x->spans, a, sizeof(litryn_paragraph_key_span),
                           _Alignof(litryn_paragraph_key_span)));
    TRY(litryn_vector_init(&x->marks, a, sizeof(litryn_optimizer_resume_mark),
                           _Alignof(litryn_optimizer_resume_mark)));
    TRY(litryn_vector_init(&x->edges, a, sizeof(litryn_optimizer_resume_edge),
                           _Alignof(litryn_optimizer_resume_edge)));
    TRY(litryn_vector_init(&x->taken, a, sizeof(litryn_optimizer_resume_taken),
                           _Alignof(litryn_optimizer_resume_taken)));
    return litryn_vector_init(&x->starts, a, start_size, start_alignment);
}

void litryn_optimizer_resumption_destroy(litryn_optimizer_resumption *x)
{
    litryn_vector_destroy(&x->context);
    litryn_vector_destroy(&x->spans);
    litryn_vector_destroy(&x->marks);
    litryn_vector_destroy(&x->starts);
    litryn_vector_destroy(&x->edges);
    litryn_vector_destroy(&x->taken);
}

/* The kept state this search's state i is, taken before the candidate it resumed from or where it
 * converged; SIZE_MAX for a state of its own. */
static size_t kept_state(const litryn_optimizer_resumption *x, size_t i)
{
    if (!x->from)
    {
        return SIZE_MAX;
    }
    const litryn_optimizer_resume_mark *marks = x->from->marks.data;
    if (x->candidate && i < marks[x->candidate].first_state)
    {
        return i;
    }
    const litryn_optimizer_resume_taken *t = x->taken.data;
    for (size_t k = 0; k < x->taken.length; ++k)
    {
        if (i >= t[k].state && i - t[k].state < t[k].states)
        {
            return i - t[k].state + t[k].kept_state;
        }
    }
    return SIZE_MAX;
}

bool litryn_optimizer_resumption_prefixed(const litryn_optimizer_resumption *x, size_t i)
{
    const size_t k = kept_state(x, i);
    return k != SIZE_MAX && litryn_optimizer_resume_prefixed(x->from, k);
}

const litryn_optimizer_resume_mark *litryn_optimizer_resume_marks(const litryn_optimizer_resume *r)
{
    return r->marks.data;
}

const void *litryn_optimizer_resume_starts(const litryn_optimizer_resume *r)
{
    return r->starts.data;
}

const state *litryn_optimizer_resume_states(const litryn_optimizer_resume *r)
{
    return r->states.data;
}

bool litryn_optimizer_resume_prefixed(const litryn_optimizer_resume *r, size_t i)
{
    return ((const unsigned char *)r->flags.data)[i] & KEPT_PREFIX;
}

bool litryn_optimizer_resume_prepared(const litryn_optimizer_resume *r, size_t i)
{
    return ((const unsigned char *)r->flags.data)[i] & KEPT_PREPARED;
}

size_t litryn_optimizer_resume_candidates(const litryn_optimizer_resume *r)
{
    return r->candidates.length;
}

size_t litryn_optimizer_resume_state_count(const litryn_optimizer_resume *r)
{
    return r->states.length;
}

const litryn_optimizer_resume_edge *litryn_optimizer_resume_edges(const litryn_optimizer_resume *r,
                                                                  size_t *count)
{
    *count = r->edges.length;
    return r->edges.data;
}

static litryn_result number(litryn_vector *v, litryn_u64 n)
{
    return litryn_paragraph_key_number(v, SIZE_MAX, n);
}

/* What every edge of this search reads beside its place in the paragraph: the paragraph's key
 * before its inputs (the environment, the measures and the scoring), the search's own settings,
 * then the resume key (the paragraph's fields, its items and styled ranges without places, which
 * `spans` receives). False: this search keeps nothing and resumes nothing. */
static litryn_result inputs(builder *b, size_t pi, size_t start, const state *summary, bool retire,
                            bool window, litryn_optimizer_resumption *x, bool *eligible)
{
    *eligible = false;
    const unsigned char *key = NULL;
    size_t key_length = 0;
    if (!litryn_optimizer_reuse_context(b, &key, &key_length) || b->options.retirement_oracle ||
        b->options.complete_traversal || b->first_end != SIZE_MAX || b->cap_lines ||
        b->split_lanes || b->unbroken || b->span_measure)
    {
        return LITRYN_OK;
    }
    /* An inline object's box, maths' notation and face and a tab's stops are the resume key's
     * (litryn_paragraph_resume_key), what each of their runs holds following from them and the
     * fonts; a drop cap's lines are the exact search's. */
    const litryn_typesetting_paragraph *p = &b->text.paragraphs[pi];
    for (size_t i = 0; i < p->run_count; ++i)
    {
        if (b->text.runs[p->first_run + i].drop_cap)
        {
            return LITRYN_OK;
        }
    }
    litryn_vector *v = &x->context;
    litryn_vector_clear(v);
    litryn_vector_clear(&x->spans);
    TRY(number(v, key_length));
    TRY(litryn_vector_append(v, key, key_length));
    const litryn_paragraph_optimizer_request *q = b->request;
    const litryn_linebreak_paragraph *lp = &b->breaks.paragraphs[pi];
    const litryn_u64 fields[] = {
        pi,
        start,
        p->logical_start,
        p->first_scalar,
        p->first_grapheme,
        p->first_run,
        lp->first_opportunity,
        b->hyphen_base,
        b->pass,
        retire,
        window,
        summary->score,
        summary->parts,
        summary->overflow,
        summary->automatic,
        summary->discretionaries,
        summary->lines,
        (litryn_u64)b->first_measure,
        (litryn_u64)b->body_measure,
        (litryn_u64)b->first_indent,
        (litryn_u64)b->paragraph_indent,
        q->fitting != NULL,
        q->expansion_policy != NULL,
        q->tracking_policy != NULL,
        b->options.spacing_intrinsic != NULL,
        b->options.discretionary_intrinsic != NULL,
        b->options.expansion_intrinsic != NULL,
        b->options.tracking_intrinsic != NULL,
        b->options.fitting_intrinsic != NULL,
        b->options.reconstructed_spacing_intrinsic != NULL,
        b->intrinsic != NULL,
    };
    for (size_t i = 0; i < sizeof(fields) / sizeof(*fields); ++i)
    {
        TRY(number(v, fields[i]));
    }
    TRY(litryn_paragraph_resume_key(v, &x->spans, q->linebreak, pi, q->reuse_composition_defaults,
                                    q->reuse_protrusion_tables));
    *eligible = true;
    return LITRYN_OK;
}

static size_t minimum(size_t a, size_t b)
{
    return a < b ? a : b;
}

/* The first place where the paragraph's records differ from the kept ones: every record compared
 * in turn, a differing one lowering `at` to the lesser of its two places (a run's or a range's
 * length lowering it to the lesser end), so the order of the records does not matter. */
static void scalars_differ(const litryn_optimizer_resume *r, const litryn_typesetting_view *t,
                           const litryn_typesetting_paragraph *p, size_t *at)
{
    const litryn_typesetting_scalar *was = r->scalars.data;
    const size_t n = minimum(r->scalars.length, p->scalar_count);
    for (size_t i = 0; i < n; ++i)
    {
        const litryn_typesetting_scalar *x = &was[i];
        const litryn_typesetting_scalar y_value =
            litryn_typesetting_scalar_at(t, p->first_scalar + i);
        const litryn_typesetting_scalar *y = &y_value;
        if (x->value != y->value || x->logical_start != y->logical_start ||
            x->logical_length != y->logical_length || x->item != y->item ||
            x->grapheme != y->grapheme || x->kind != y->kind || x->level != y->level ||
            memcmp(x->script.tag, y->script.tag, 4))
        {
            *at = minimum(*at, minimum(x->logical_start, y->logical_start));
        }
    }
    if (r->scalars.length != p->scalar_count)
    {
        *at = minimum(*at, n < p->scalar_count
                               ? litryn_typesetting_scalar_at(t, p->first_scalar + n).logical_start
                               : was[n].logical_start);
    }
}

static void graphemes_differ(const litryn_optimizer_resume *r, const litryn_typesetting_view *t,
                             const litryn_typesetting_paragraph *p, size_t *at)
{
    const litryn_typesetting_grapheme *was = r->graphemes.data;
    const size_t n = minimum(r->graphemes.length, p->grapheme_count);
    for (size_t i = 0; i < n; ++i)
    {
        const litryn_typesetting_grapheme *x = &was[i];
        const litryn_typesetting_grapheme y_value =
            litryn_typesetting_grapheme_at(t, p->first_grapheme + i);
        const litryn_typesetting_grapheme *y = &y_value;
        if (x->logical_start != y->logical_start || x->logical_length != y->logical_length ||
            x->first_scalar != y->first_scalar || x->scalar_count != y->scalar_count ||
            x->hard_break != y->hard_break || x->face.value != y->face.value)
        {
            *at = minimum(*at, minimum(x->logical_start, y->logical_start));
        }
    }
    if (r->graphemes.length != p->grapheme_count)
    {
        *at = minimum(*at,
                      n < p->grapheme_count
                          ? litryn_typesetting_grapheme_at(t, p->first_grapheme + n).logical_start
                          : was[n].logical_start);
    }
}

static kept_run run_of(const litryn_typesetting_run *r)
{
    return (kept_run){.paragraph = r->paragraph,
                      .logical_start = r->logical_start,
                      .end = r->logical_start + r->logical_length,
                      .context_start = r->context_start,
                      .first_glyph = r->first_glyph,
                      .first_cluster = r->first_cluster,
                      .face = r->face,
                      .level = r->level,
                      .direction = r->direction,
                      .script = r->script,
                      .units_per_em = r->units_per_em,
                      .capabilities = r->capabilities,
                      .joins_next = r->joins_next};
}

static void runs_differ(const litryn_optimizer_resume *r, const litryn_typesetting_view *t,
                        const litryn_typesetting_paragraph *p, size_t *at)
{
    const kept_run *was = r->runs.data;
    const size_t n = minimum(r->runs.length, p->run_count);
    for (size_t i = 0; i < n; ++i)
    {
        const kept_run *x = &was[i];
        const kept_run y = run_of(&t->runs[p->first_run + i]);
        if (x->paragraph != y.paragraph || x->logical_start != y.logical_start ||
            x->context_start != y.context_start || x->first_glyph != y.first_glyph ||
            x->first_cluster != y.first_cluster || x->face.value != y.face.value ||
            x->level != y.level || x->direction != y.direction ||
            memcmp(x->script.tag, y.script.tag, 4) || x->units_per_em != y.units_per_em ||
            x->capabilities != y.capabilities || x->joins_next != y.joins_next)
        {
            *at = minimum(*at, minimum(x->logical_start, y.logical_start));
        }
        else if (x->end != y.end)
        {
            *at = minimum(*at, minimum(x->end, y.end));
        }
    }
    if (r->runs.length != p->run_count)
    {
        *at = minimum(*at, n < p->run_count ? t->runs[p->first_run + n].logical_start
                                            : was[n].logical_start);
    }
}

/* The paragraph's clusters: those of its runs, which are consecutive. */
static void paragraph_clusters(const litryn_typesetting_view *t,
                               const litryn_typesetting_paragraph *p, size_t *first, size_t *count)
{
    *first = *count = 0;
    if (p->run_count)
    {
        const litryn_typesetting_run *a = &t->runs[p->first_run];
        const litryn_typesetting_run *z = &t->runs[p->first_run + p->run_count - 1];
        *first = a->first_cluster;
        *count = z->first_cluster + z->cluster_count - a->first_cluster;
    }
}

static bool same_glyphs(const litryn_optimizer_resume *r, const litryn_typesetting_cluster *x,
                        const litryn_typesetting_view *t, const litryn_typesetting_cluster *y,
                        size_t glyph_base)
{
    if (x->glyph_count != y->glyph_count || x->first_glyph != y->first_glyph ||
        x->first_glyph < glyph_base || x->first_glyph - glyph_base > r->glyphs.length ||
        x->glyph_count > r->glyphs.length - (x->first_glyph - glyph_base) ||
        (size_t)y->first_glyph + y->glyph_count > t->glyph_count)
    {
        return false;
    }
    const litryn_typesetting_glyph *was =
        (const litryn_typesetting_glyph *)r->glyphs.data + (x->first_glyph - glyph_base);
    for (size_t i = 0; i < x->glyph_count; ++i)
    {
        const litryn_typesetting_glyph now = litryn_typesetting_glyph_at(t, y->first_glyph + i);
        if (was[i].glyph != now.glyph || was[i].x_advance != now.x_advance ||
            was[i].y_advance != now.y_advance || was[i].x_offset != now.x_offset ||
            was[i].y_offset != now.y_offset || was[i].flags != now.flags ||
            was[i].cluster != now.cluster)
        {
            return false;
        }
    }
    return true;
}

static void clusters_differ(const litryn_optimizer_resume *r, const litryn_typesetting_view *t,
                            const litryn_typesetting_paragraph *p, size_t *at)
{
    size_t first = 0;
    size_t count = 0;
    paragraph_clusters(t, p, &first, &count);
    const litryn_typesetting_cluster *was = r->clusters.data;
    const size_t glyph_base = r->runs.length ? ((const kept_run *)r->runs.data)->first_glyph : 0;
    const size_t n = minimum(r->clusters.length, count);
    for (size_t i = 0; i < n; ++i)
    {
        const litryn_typesetting_cluster *x = &was[i];
        const litryn_typesetting_cluster y_value = litryn_typesetting_cluster_at(t, first + i);
        const litryn_typesetting_cluster *y = &y_value;
        if (x->run != y->run || x->logical_start != y->logical_start ||
            x->logical_length != y->logical_length || x->flags != y->flags ||
            !same_glyphs(r, x, t, y, glyph_base))
        {
            *at = minimum(*at, minimum(x->logical_start, y->logical_start));
        }
    }
    for (size_t i = n; i < r->clusters.length; ++i)
    {
        *at = minimum(*at, was[i].logical_start);
    }
    for (size_t i = n; i < count; ++i)
    {
        *at = minimum(*at, litryn_typesetting_cluster_at(t, first + i).logical_start);
    }
}

/* An opportunity's forced separator, which its admission reads: the boundary of the first
 * opportunity at or after it holding one (SIZE_MAX none), of the kept ones and of the paragraph's
 * now. */
static size_t separator(const litryn_linebreak_opportunity *all, size_t count, size_t i)
{
    const size_t from = all[i].separator_from;
    return from < count ? all[from].logical_boundary : SIZE_MAX;
}

static size_t separator_now(const litryn_linebreak_paragraph *lp, size_t i)
{
    const size_t from = litryn_linebreak_paragraph_opportunity(lp, i).separator_from;
    return from < lp->opportunity_count
               ? litryn_linebreak_paragraph_opportunity(lp, from).logical_boundary
               : SIZE_MAX;
}

static void opportunities_differ(const litryn_optimizer_resume *r,
                                 const litryn_linebreak_paragraph *lp, size_t *at)
{
    const litryn_linebreak_opportunity *was = r->opportunities.data;
    const size_t n = minimum(r->opportunities.length, lp->opportunity_count);
    for (size_t i = 0; i < n; ++i)
    {
        const litryn_linebreak_opportunity *x = &was[i];
        const litryn_linebreak_opportunity y_value = litryn_linebreak_paragraph_opportunity(lp, i);
        const litryn_linebreak_opportunity *y = &y_value;
        if (x->paragraph != y->paragraph || x->logical_boundary != y->logical_boundary ||
            x->kind != y->kind || x->safety != y->safety || x->uax_mandatory != y->uax_mandatory ||
            x->separator_start != y->separator_start ||
            x->separator_length != y->separator_length || x->hard_break != y->hard_break ||
            x->terminal != y->terminal || x->mandatory_through != y->mandatory_through ||
            separator(was, r->opportunities.length, i) != separator_now(lp, i))
        {
            *at = minimum(*at, minimum(x->logical_boundary, y->logical_boundary));
        }
    }
    for (size_t i = n; i < r->opportunities.length; ++i)
    {
        *at = minimum(*at, was[i].logical_boundary);
    }
    for (size_t i = n; i < lp->opportunity_count; ++i)
    {
        *at = minimum(*at, litryn_linebreak_paragraph_opportunity(lp, i).logical_boundary);
    }
}

/* The paragraph's automatic candidate k (below b->hyphen_count), as the discovery numbers it. */
static litryn_hyphenation_candidate hyphen(const builder *b, size_t k)
{
    size_t at = 0;
    return litryn_hyphenation_candidate_at(&b->hyphens, &at, b->hyphen_base + k);
}

/* A hyphenation point as its edges read it: where it breaks, not how far its word runs (an edge
 * reads its word's start only within its own line, litryn_optimizer_zone_start, and a state's
 * line takes its word from this search's candidate, resume_states and take_state). */
static void hyphens_differ(const litryn_optimizer_resume *r, const builder *b, size_t *at)
{
    const litryn_hyphenation_candidate *was = r->hyphens.data;
    const size_t n = minimum(r->hyphens.length, b->hyphen_count);
    for (size_t i = 0; i < n; ++i)
    {
        const litryn_hyphenation_candidate *x = &was[i];
        const litryn_hyphenation_candidate y_value = hyphen(b, i);
        const litryn_hyphenation_candidate *y = &y_value;
        if (x->paragraph != y->paragraph || x->span != y->span ||
            x->logical_boundary != y->logical_boundary)
        {
            *at = minimum(*at, minimum(x->logical_boundary, y->logical_boundary));
        }
    }
    for (size_t i = n; i < r->hyphens.length; ++i)
    {
        *at = minimum(*at, was[i].logical_boundary);
    }
    for (size_t i = n; i < b->hyphen_count; ++i)
    {
        *at = minimum(*at, hyphen(b, i).logical_boundary);
    }
}

/* Items and styled ranges, with their bytes in the two contexts. */
static void spans_differ(const litryn_optimizer_resume *r, const litryn_optimizer_resumption *x,
                         size_t *at)
{
    const litryn_paragraph_key_span *was = r->spans.data;
    const litryn_paragraph_key_span *now = x->spans.data;
    const unsigned char *was_bytes = r->context.data;
    const unsigned char *now_bytes = x->context.data;
    const size_t n = minimum(r->spans.length, x->spans.length);
    for (size_t i = 0; i < n; ++i)
    {
        const size_t length = was[i].bytes_end - was[i].bytes;
        if (was[i].start != now[i].start || length != now[i].bytes_end - now[i].bytes ||
            memcmp(was_bytes + was[i].bytes, now_bytes + now[i].bytes, length))
        {
            *at = minimum(*at, minimum(was[i].start, now[i].start));
        }
        else if (was[i].end != now[i].end)
        {
            *at = minimum(*at, minimum(was[i].end, now[i].end));
        }
    }
    for (size_t i = n; i < r->spans.length; ++i)
    {
        *at = minimum(*at, was[i].start);
    }
    for (size_t i = n; i < x->spans.length; ++i)
    {
        *at = minimum(*at, now[i].start);
    }
}

static bool same_candidate(const kept_candidate *x, const candidate *y)
{
    const litryn_line_plan_line *a = &x->line;
    const litryn_line_plan_line *c = &y->line;
    return x->mandatory == y->mandatory && x->terminal == y->terminal &&
           x->authored == y->authored && x->penalty == y->penalty && a->paragraph == c->paragraph &&
           a->logical_start == c->logical_start && a->visible_end == c->visible_end &&
           a->consumed_boundary == c->consumed_boundary && a->end == c->end &&
           a->source == c->source && a->source_index == c->source_index &&
           a->continuation == c->continuation;
}

/* Scalars a patch's shaping may read past its own text, as the context a shaper is given. */
#define RESUME_CONTEXT_SCALARS ((size_t)8)

/* The inputs after the edit (PARAGRAPH_OPTIMIZATION "Resumed search"): each kept record is
 * compared with this search's at the same distance from the paragraph's end, its bytes and indices
 * moved by the difference of the two paragraphs' ends and counts. The first that differs, going
 * back from the end, sets `last`, where the edit's inputs end, to its end; a run or range that
 * differs only where it starts, to its later start. */
typedef struct tail_shift
{
    size_t bytes, scalars, graphemes, runs, clusters, glyphs, opportunities, hyphens;
} tail_shift;

/* A kept byte where this search has it (zero if the edit removed what held it). */
static size_t moved(size_t x, size_t d)
{
    return d > SIZE_MAX / 2 && x < (size_t)0 - d ? 0 : x + d;
}

static void later(size_t *last, size_t now_end, size_t was_end, size_t d)
{
    const size_t was = moved(was_end, d);
    const size_t end = now_end > was ? now_end : was;
    *last = end > *last ? end : *last;
}

static void scalars_tail(const litryn_optimizer_resume *r, const litryn_typesetting_view *t,
                         const litryn_typesetting_paragraph *p, const tail_shift *d, size_t *last)
{
    const litryn_typesetting_scalar *was = r->scalars.data;
    const size_t a = r->scalars.length;
    const size_t z = p->scalar_count;
    const size_t n = minimum(a, z);
    const size_t item =
        n ? (size_t)litryn_typesetting_scalar_at(t, p->first_scalar + z - 1).item - was[a - 1].item
          : 0;
    for (size_t i = 1; i <= n; ++i)
    {
        const litryn_typesetting_scalar *x = &was[a - i];
        const litryn_typesetting_scalar y_value =
            litryn_typesetting_scalar_at(t, p->first_scalar + z - i);
        const litryn_typesetting_scalar *y = &y_value;
        if (x->value != y->value || y->logical_start != x->logical_start + d->bytes ||
            x->logical_length != y->logical_length || y->item != x->item + item ||
            y->grapheme != x->grapheme + d->graphemes || x->kind != y->kind ||
            x->level != y->level || memcmp(x->script.tag, y->script.tag, 4))
        {
            later(last, (size_t)y->logical_start + y->logical_length,
                  (size_t)x->logical_start + x->logical_length, d->bytes);
            return;
        }
    }
    if (a != z)
    {
        const litryn_typesetting_scalar e =
            a < z ? litryn_typesetting_scalar_at(t, p->first_scalar + z - n - 1) : was[a - n - 1];
        const size_t end = (size_t)e.logical_start + e.logical_length;
        later(last, a < z ? end : 0, a < z ? 0 : end, d->bytes);
    }
}

static void graphemes_tail(const litryn_optimizer_resume *r, const litryn_typesetting_view *t,
                           const litryn_typesetting_paragraph *p, const tail_shift *d, size_t *last)
{
    const litryn_typesetting_grapheme *was = r->graphemes.data;
    const size_t a = r->graphemes.length;
    const size_t z = p->grapheme_count;
    const size_t n = minimum(a, z);
    for (size_t i = 1; i <= n; ++i)
    {
        const litryn_typesetting_grapheme *x = &was[a - i];
        const litryn_typesetting_grapheme y_value =
            litryn_typesetting_grapheme_at(t, p->first_grapheme + z - i);
        const litryn_typesetting_grapheme *y = &y_value;
        if (y->logical_start != x->logical_start + d->bytes ||
            x->logical_length != y->logical_length ||
            y->first_scalar != x->first_scalar + d->scalars || x->scalar_count != y->scalar_count ||
            x->hard_break != y->hard_break || x->face.value != y->face.value)
        {
            later(last, (size_t)y->logical_start + y->logical_length,
                  (size_t)x->logical_start + x->logical_length, d->bytes);
            return;
        }
    }
    if (a != z)
    {
        const litryn_typesetting_grapheme e =
            a < z ? litryn_typesetting_grapheme_at(t, p->first_grapheme + z - n - 1)
                  : was[a - n - 1];
        const size_t end = (size_t)e.logical_start + e.logical_length;
        later(last, a < z ? end : 0, a < z ? 0 : end, d->bytes);
    }
}

/* A run's text starts where it does in the other search, moved: false where its start, and so
 * its first glyph and cluster and its context, lie before the edit. */
static bool same_run_start(const kept_run *x, const kept_run *y, const tail_shift *d)
{
    return y->logical_start == x->logical_start + d->bytes &&
           y->context_start == x->context_start + d->bytes &&
           y->first_glyph == x->first_glyph + d->glyphs &&
           y->first_cluster == x->first_cluster + d->clusters;
}

static void runs_tail(const litryn_optimizer_resume *r, const litryn_typesetting_view *t,
                      const litryn_typesetting_paragraph *p, const tail_shift *d, size_t *last)
{
    const kept_run *was = r->runs.data;
    const size_t a = r->runs.length;
    const size_t z = p->run_count;
    const size_t n = minimum(a, z);
    for (size_t i = 1; i <= n; ++i)
    {
        const kept_run *x = &was[a - i];
        const kept_run y = run_of(&t->runs[p->first_run + z - i]);
        const bool alike = x->paragraph == y.paragraph && y.end == x->end + d->bytes &&
                           x->face.value == y.face.value && x->level == y.level &&
                           x->direction == y.direction && !memcmp(x->script.tag, y.script.tag, 4) &&
                           x->units_per_em == y.units_per_em && x->capabilities == y.capabilities &&
                           x->joins_next == y.joins_next;
        if (!alike)
        {
            later(last, y.end, x->end, d->bytes);
            return;
        }
        if (!same_run_start(x, &y, d))
        {
            later(last, y.logical_start, x->logical_start, d->bytes);
            return;
        }
    }
    if (a != z)
    {
        const size_t end =
            a < z ? run_of(&t->runs[p->first_run + z - n - 1]).end : was[a - n - 1].end;
        later(last, a < z ? end : 0, a < z ? 0 : end, d->bytes);
    }
}

static bool same_glyphs_moved(const litryn_optimizer_resume *r, const litryn_typesetting_cluster *x,
                              const litryn_typesetting_view *t, const litryn_typesetting_cluster *y,
                              size_t glyph_base, const tail_shift *d)
{
    if (x->glyph_count != y->glyph_count || y->first_glyph != x->first_glyph + d->glyphs ||
        x->first_glyph < glyph_base || x->first_glyph - glyph_base > r->glyphs.length ||
        x->glyph_count > r->glyphs.length - (x->first_glyph - glyph_base) ||
        (size_t)y->first_glyph + y->glyph_count > t->glyph_count)
    {
        return false;
    }
    const litryn_typesetting_glyph *was =
        (const litryn_typesetting_glyph *)r->glyphs.data + (x->first_glyph - glyph_base);
    for (size_t i = 0; i < x->glyph_count; ++i)
    {
        const litryn_typesetting_glyph now = litryn_typesetting_glyph_at(t, y->first_glyph + i);
        if (was[i].glyph != now.glyph || was[i].x_advance != now.x_advance ||
            was[i].y_advance != now.y_advance || was[i].x_offset != now.x_offset ||
            was[i].y_offset != now.y_offset || was[i].flags != now.flags ||
            now.cluster != was[i].cluster + d->clusters)
        {
            return false;
        }
    }
    return true;
}

static void clusters_tail(const litryn_optimizer_resume *r, const litryn_typesetting_view *t,
                          const litryn_typesetting_paragraph *p, const tail_shift *d, size_t *last)
{
    size_t first = 0;
    size_t z = 0;
    paragraph_clusters(t, p, &first, &z);
    const litryn_typesetting_cluster *was = r->clusters.data;
    const size_t glyph_base = r->runs.length ? ((const kept_run *)r->runs.data)->first_glyph : 0;
    const size_t a = r->clusters.length;
    const size_t n = minimum(a, z);
    for (size_t i = 1; i <= n; ++i)
    {
        const litryn_typesetting_cluster *x = &was[a - i];
        const litryn_typesetting_cluster y_value = litryn_typesetting_cluster_at(t, first + z - i);
        const litryn_typesetting_cluster *y = &y_value;
        if (y->run != x->run + d->runs || y->logical_start != x->logical_start + d->bytes ||
            x->logical_length != y->logical_length || x->flags != y->flags ||
            !same_glyphs_moved(r, x, t, y, glyph_base, d))
        {
            later(last, (size_t)y->logical_start + y->logical_length,
                  (size_t)x->logical_start + x->logical_length, d->bytes);
            return;
        }
    }
    if (a != z)
    {
        const litryn_typesetting_cluster e =
            a < z ? litryn_typesetting_cluster_at(t, first + z - n - 1) : was[a - n - 1];
        const size_t end = (size_t)e.logical_start + e.logical_length;
        later(last, a < z ? end : 0, a < z ? 0 : end, d->bytes);
    }
}

static void opportunities_tail(const litryn_optimizer_resume *r,
                               const litryn_linebreak_paragraph *lp, const tail_shift *d,
                               size_t *last)
{
    const litryn_linebreak_opportunity *was = r->opportunities.data;
    const size_t a = r->opportunities.length;
    const size_t z = lp->opportunity_count;
    const size_t n = minimum(a, z);
    for (size_t i = 1; i <= n; ++i)
    {
        const litryn_linebreak_opportunity *x = &was[a - i];
        const litryn_linebreak_opportunity y_value =
            litryn_linebreak_paragraph_opportunity(lp, z - i);
        const litryn_linebreak_opportunity *y = &y_value;
        if (x->paragraph != y->paragraph || y->logical_boundary != x->logical_boundary + d->bytes ||
            x->kind != y->kind || x->safety != y->safety || x->uax_mandatory != y->uax_mandatory ||
            (x->separator_length && y->separator_start != x->separator_start + d->bytes) ||
            x->separator_length != y->separator_length || x->hard_break != y->hard_break ||
            x->terminal != y->terminal || (!x->mandatory_through != !y->mandatory_through) ||
            (x->mandatory_through &&
             y->mandatory_through != x->mandatory_through + d->opportunities) ||
            y->separator_from != x->separator_from + d->opportunities)
        {
            later(last, y->logical_boundary, x->logical_boundary, d->bytes);
            return;
        }
    }
    if (a != z)
    {
        const size_t end =
            a < z ? litryn_linebreak_paragraph_opportunity(lp, z - n - 1).logical_boundary
                  : was[a - n - 1].logical_boundary;
        later(last, a < z ? end : 0, a < z ? 0 : end, d->bytes);
    }
}

static void hyphens_tail(const litryn_optimizer_resume *r, const builder *b, const tail_shift *d,
                         size_t *last)
{
    const litryn_hyphenation_candidate *was = r->hyphens.data;
    const size_t a = r->hyphens.length;
    const size_t z = b->hyphen_count;
    const size_t n = minimum(a, z);
    const size_t span = n ? hyphen(b, z - 1).span - was[a - 1].span : 0;
    for (size_t i = 1; i <= n; ++i)
    {
        const litryn_hyphenation_candidate *x = &was[a - i];
        const litryn_hyphenation_candidate y_value = hyphen(b, z - i);
        const litryn_hyphenation_candidate *y = &y_value;
        if (x->paragraph != y->paragraph || y->span != x->span + span ||
            y->logical_boundary != x->logical_boundary + d->bytes)
        {
            later(last, y->logical_boundary, x->logical_boundary, d->bytes);
            return;
        }
    }
    if (a != z)
    {
        const litryn_hyphenation_candidate e_value = a < z ? hyphen(b, z - n - 1) : was[a - n - 1];
        const litryn_hyphenation_candidate *e = &e_value;
        later(last, a < z ? e->logical_boundary : 0, a < z ? 0 : e->logical_boundary, d->bytes);
    }
}

static void spans_tail(const litryn_optimizer_resume *r, const litryn_optimizer_resumption *x,
                       const tail_shift *d, size_t *last)
{
    const litryn_paragraph_key_span *was = r->spans.data;
    const litryn_paragraph_key_span *now = x->spans.data;
    const unsigned char *was_bytes = r->context.data;
    const unsigned char *now_bytes = x->context.data;
    const size_t a = r->spans.length;
    const size_t z = x->spans.length;
    const size_t n = minimum(a, z);
    for (size_t i = 1; i <= n; ++i)
    {
        const litryn_paragraph_key_span *u = &was[a - i];
        const litryn_paragraph_key_span *w = &now[z - i];
        const size_t length = u->bytes_end - u->bytes;
        if (w->end != u->end + d->bytes || length != w->bytes_end - w->bytes ||
            memcmp(was_bytes + u->bytes, now_bytes + w->bytes, length))
        {
            later(last, w->end, u->end, d->bytes);
            return;
        }
        if (w->start != u->start + d->bytes)
        {
            later(last, w->start, u->start, d->bytes);
            return;
        }
    }
    if (a != z)
    {
        const size_t end = a < z ? now[z - n - 1].end : was[a - n - 1].end;
        later(last, a < z ? end : 0, a < z ? 0 : end, d->bytes);
    }
}

/* A candidate as the kept one, moved. */
static bool same_candidate_moved(const kept_candidate *x, const candidate *y,
                                 const litryn_optimizer_resume_shift *d)
{
    const litryn_line_plan_line *a = &x->line;
    const litryn_line_plan_line *c = &y->line;
    const bool automatic = a->source == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION;
    return x->mandatory == y->mandatory && x->terminal == y->terminal &&
           x->authored == y->authored && x->penalty == y->penalty && a->paragraph == c->paragraph &&
           a->logical_start == c->logical_start && c->visible_end == a->visible_end + d->bytes &&
           c->consumed_boundary == a->consumed_boundary + d->bytes && a->end == c->end &&
           a->source == c->source &&
           c->source_index == a->source_index + (automatic ? d->hyphens : d->opportunities) &&
           a->continuation == c->continuation;
}

/* Where the edit's inputs end and the candidates from which every one, and every input its edges
 * read, equals the kept one moved (x->tail, x->tail_candidate). */
static void tail(builder *b, const litryn_optimizer_resume *r, size_t last,
                 litryn_optimizer_resumption *x)
{
    x->tail = SIZE_MAX;
    x->tail_candidate = SIZE_MAX;
    const candidate *cs = b->candidates.data;
    const size_t pi = cs[0].line.paragraph;
    const litryn_typesetting_paragraph *p = &b->text.paragraphs[pi];
    const litryn_linebreak_paragraph *lp = &b->breaks.paragraphs[pi];
    size_t clusters = 0;
    size_t first = 0;
    paragraph_clusters(&b->text, p, &first, &clusters);
    size_t glyphs = 0;
    if (p->run_count)
    {
        const litryn_typesetting_run *z = &b->text.runs[p->first_run + p->run_count - 1];
        glyphs = z->first_glyph + z->glyph_count - b->text.runs[p->first_run].first_glyph;
    }
    const tail_shift d = {.bytes = p->logical_start + p->logical_length - r->end,
                          .scalars = p->scalar_count - r->scalars.length,
                          .graphemes = p->grapheme_count - r->graphemes.length,
                          .runs = p->run_count - r->runs.length,
                          .clusters = clusters - r->clusters.length,
                          .glyphs = glyphs - r->glyphs.length,
                          .opportunities = lp->opportunity_count - r->opportunities.length,
                          .hyphens = b->hyphen_count - r->hyphens.length};
    size_t at = p->logical_start;
    spans_tail(r, x, &d, &at);
    scalars_tail(r, &b->text, p, &d, &at);
    graphemes_tail(r, &b->text, p, &d, &at);
    runs_tail(r, &b->text, p, &d, &at);
    clusters_tail(r, &b->text, p, &d, &at);
    opportunities_tail(r, lp, &d, &at);
    hyphens_tail(r, b, &d, &at);
    /* On from the last difference by the context a patch's shaping is given. */
    size_t s = 0;
    while (s < p->scalar_count &&
           litryn_typesetting_scalar_at(&b->text, p->first_scalar + s).logical_start < at)
    {
        ++s;
    }
    s += RESUME_CONTEXT_SCALARS;
    if (s >= p->scalar_count)
    {
        return;
    }
    x->tail = litryn_typesetting_scalar_at(&b->text, p->first_scalar + s).logical_start;
    x->shift = (litryn_optimizer_resume_shift){.bytes = d.bytes,
                                               .candidates = last + 1 - r->candidates.length,
                                               .opportunities = d.opportunities,
                                               .hyphens = d.hyphens};
    const kept_candidate *was = r->candidates.data;
    size_t k = last + 1;
    while (k > 0 && k - 1 - x->shift.candidates < r->candidates.length)
    {
        const kept_candidate *w = &was[k - 1 - x->shift.candidates];
        if (!same_candidate_moved(w, &cs[k - 1], &x->shift) || moved(w->back, d.bytes) < x->tail)
        {
            break;
        }
        --k;
    }
    x->tail_candidate = k <= last ? k : SIZE_MAX;
}

litryn_result litryn_optimizer_resume_find(builder *b, size_t last, size_t start,
                                           const state *summary, bool retire, bool window,
                                           litryn_optimizer_resumption *x)
{
    x->from = NULL;
    x->candidate = 0;
    x->keep = false;
    x->tail = x->tail_candidate = SIZE_MAX;
    const candidate *cs = b->candidates.data;
    const size_t pi = cs[0].line.paragraph;
    if (last + 1 != b->candidates.length || !litryn_optimizer_reuse_resuming(b))
    {
        return LITRYN_OK;
    }
    TRY(inputs(b, pi, start, summary, retire, window, x, &x->keep));
    const litryn_optimizer_resume *r = litryn_optimizer_reuse_resumed(b);
    if (!x->keep || !r || !r->spans.length || !x->spans.length)
    {
        return LITRYN_OK;
    }
    /* The context, up to the first span's bytes, is equal or nothing is resumed. */
    const size_t context = ((const litryn_paragraph_key_span *)x->spans.data)->bytes;
    if (((const litryn_paragraph_key_span *)r->spans.data)->bytes != context ||
        memcmp(r->context.data, x->context.data, context))
    {
        return LITRYN_OK;
    }
    const litryn_typesetting_paragraph *p = &b->text.paragraphs[pi];
    size_t at = p->logical_start + p->logical_length;
    spans_differ(r, x, &at);
    scalars_differ(r, &b->text, p, &at);
    graphemes_differ(r, &b->text, p, &at);
    runs_differ(r, &b->text, p, &at);
    clusters_differ(r, &b->text, p, &at);
    opportunities_differ(r, &b->breaks.paragraphs[pi], &at);
    hyphens_differ(r, b, &at);
    /* Back from the first difference by the context a patch's shaping is given. */
    size_t s = 0;
    while (s < p->scalar_count)
    {
        const litryn_typesetting_scalar c =
            litryn_typesetting_scalar_at(&b->text, p->first_scalar + s);
        if (c.logical_start + c.logical_length > at)
        {
            break;
        }
        ++s;
    }
    s = s > RESUME_CONTEXT_SCALARS ? s - RESUME_CONTEXT_SCALARS : 0;
    at =
        s < p->scalar_count
            ? minimum(at, litryn_typesetting_scalar_at(&b->text, p->first_scalar + s).logical_start)
            : at;
    const kept_candidate *was = r->candidates.data;
    size_t k = 0;
    while (s && k < r->candidates.length && k < last && same_candidate(&was[k], &cs[k]) &&
           was[k].reach < at)
    {
        ++k;
    }
    tail(b, r, last, x);
    if (k || x->tail_candidate != SIZE_MAX)
    {
        x->from = r;
        x->candidate = k;
    }
    return LITRYN_OK;
}

static litryn_result copy(litryn_vector *into, litryn_allocator a, size_t size, size_t align,
                          const void *data, size_t count)
{
    TRY(litryn_vector_init(into, a, size, align));
    TRY(litryn_vector_reserve_exact(into, count ? count : 1));
    return litryn_vector_append(into, data, count);
}

/* Records [first, first + count) of one kind of the shaping, with the numbers it reads them by. */
static litryn_result copy_shaped(litryn_vector *into, litryn_allocator a,
                                 const litryn_typesetting_view *t, int kind, size_t first,
                                 size_t count)
{
    static const size_t sizes[LITRYN_TYPESETTING_KINDS] = {
        sizeof(litryn_typesetting_scalar), sizeof(litryn_typesetting_grapheme),
        sizeof(litryn_typesetting_glyph), sizeof(litryn_typesetting_cluster)};
    static const size_t alignments[LITRYN_TYPESETTING_KINDS] = {
        _Alignof(litryn_typesetting_scalar), _Alignof(litryn_typesetting_grapheme),
        _Alignof(litryn_typesetting_glyph), _Alignof(litryn_typesetting_cluster)};
    TRY(litryn_vector_init(into, a, sizes[kind], alignments[kind]));
    TRY(litryn_vector_reserve_exact(into, count ? count : 1));
    for (size_t i = first; i < first + count; ++i)
    {
        union
        {
            litryn_typesetting_scalar scalar;
            litryn_typesetting_grapheme grapheme;
            litryn_typesetting_glyph glyph;
            litryn_typesetting_cluster cluster;
        } record;

        switch (kind)
        {
            case LITRYN_TYPESETTING_SCALARS:
                record.scalar = litryn_typesetting_scalar_at(t, i);
                break;
            case LITRYN_TYPESETTING_GRAPHEMES:
                record.grapheme = litryn_typesetting_grapheme_at(t, i);
                break;
            case LITRYN_TYPESETTING_GLYPHS:
                record.glyph = litryn_typesetting_glyph_at(t, i);
                break;
            default:
                record.cluster = litryn_typesetting_cluster_at(t, i);
                break;
        }
        TRY(litryn_vector_append(into, &record, 1));
    }
    return LITRYN_OK;
}

static litryn_result keep(builder *b, size_t last, litryn_optimizer_resumption *x,
                          litryn_optimizer_resume *r)
{
    const litryn_allocator a = r->allocator;
    const candidate *cs = b->candidates.data;
    const size_t pi = cs[0].line.paragraph;
    const litryn_typesetting_paragraph *p = &b->text.paragraphs[pi];
    const litryn_linebreak_paragraph *lp = &b->breaks.paragraphs[pi];
    r->end = p->logical_start + p->logical_length;
    TRY(copy(&r->context, a, 1, 1, x->context.data, x->context.length));
    TRY(copy(&r->spans, a, sizeof(litryn_paragraph_key_span), _Alignof(litryn_paragraph_key_span),
             x->spans.data, x->spans.length));
    TRY(copy_shaped(&r->scalars, a, &b->text, LITRYN_TYPESETTING_SCALARS, p->first_scalar,
                    p->scalar_count));
    TRY(copy_shaped(&r->graphemes, a, &b->text, LITRYN_TYPESETTING_GRAPHEMES, p->first_grapheme,
                    p->grapheme_count));
    TRY(litryn_vector_init(&r->runs, a, sizeof(kept_run), _Alignof(kept_run)));
    TRY(litryn_vector_reserve_exact(&r->runs, p->run_count ? p->run_count : 1));
    for (size_t i = 0; i < p->run_count; ++i)
    {
        const kept_run k = run_of(&b->text.runs[p->first_run + i]);
        TRY(litryn_vector_append(&r->runs, &k, 1));
    }
    size_t first = 0;
    size_t count = 0;
    paragraph_clusters(&b->text, p, &first, &count);
    TRY(copy_shaped(&r->clusters, a, &b->text, LITRYN_TYPESETTING_CLUSTERS, first, count));
    size_t glyph_first = 0;
    size_t glyph_count = 0;
    if (p->run_count)
    {
        const litryn_typesetting_run *z = &b->text.runs[p->first_run + p->run_count - 1];
        glyph_first = b->text.runs[p->first_run].first_glyph;
        glyph_count = z->first_glyph + z->glyph_count - glyph_first;
    }
    TRY(copy_shaped(&r->glyphs, a, &b->text, LITRYN_TYPESETTING_GLYPHS, glyph_first, glyph_count));
    TRY(copy(&r->opportunities, a, sizeof(litryn_linebreak_opportunity),
             _Alignof(litryn_linebreak_opportunity), NULL, 0));
    TRY(litryn_vector_reserve_exact(&r->opportunities, lp->opportunity_count));
    for (size_t i = 0; i < lp->opportunity_count; ++i)
    {
        const litryn_linebreak_opportunity o = litryn_linebreak_paragraph_opportunity(lp, i);
        TRY(litryn_vector_append(&r->opportunities, &o, 1)); /* Reserved: cannot fail. */
    }
    TRY(copy(&r->hyphens, a, sizeof(litryn_hyphenation_candidate),
             _Alignof(litryn_hyphenation_candidate), NULL, 0));
    TRY(litryn_vector_reserve_exact(&r->hyphens, b->hyphen_count));
    for (size_t i = 0; i < b->hyphen_count; ++i)
    {
        const litryn_hyphenation_candidate h = hyphen(b, i);
        TRY(litryn_vector_append(&r->hyphens, &h, 1)); /* Reserved: cannot fail. */
    }
    TRY(litryn_vector_init(&r->candidates, a, sizeof(kept_candidate), _Alignof(kept_candidate)));
    TRY(litryn_vector_reserve_exact(&r->candidates, last + 1));
    /* What a resumed search took from its kept one, which read the same (moved, after the edit):
     * its candidates' reach, which their patches, not prepared again, no longer show, and its
     * states' prefixes. */
    const kept_candidate *was = x->from ? x->from->candidates.data : NULL;
    const litryn_optimizer_resume_taken *taken = x->taken.data;
    size_t run = 0;
    for (size_t i = 0; i <= last; ++i)
    {
        while (run < x->taken.length && i >= taken[run].candidate + taken[run].candidates)
        {
            ++run;
        }
        kept_candidate k = {.line = cs[i].line,
                            .mandatory = cs[i].mandatory,
                            .terminal = cs[i].terminal,
                            .authored = cs[i].authored,
                            .penalty = cs[i].penalty};
        if (was && i < x->candidate)
        {
            k.back = was[i].back;
            k.reach = was[i].reach;
        }
        else if (was && run < x->taken.length && i >= taken[run].candidate)
        {
            const kept_candidate *w = &was[i - x->shift.candidates];
            k.back = w->back + x->shift.bytes;
            k.reach = w->reach + x->shift.bytes;
        }
        else
        {
            k.back = litryn_optimizer_fast_back(b, &cs[i]);
            k.reach = litryn_optimizer_fast_reach(b, &cs[i]);
        }
        TRY(litryn_vector_append(&r->candidates, &k, 1));
    }
    if (x->marks.length != last + 1)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(copy(&r->marks, a, sizeof(litryn_optimizer_resume_mark),
             _Alignof(litryn_optimizer_resume_mark), x->marks.data, x->marks.length));
    litryn_optimizer_resume_mark *marks = r->marks.data;
    for (size_t i = 0; i <= last; ++i)
    {
        marks[i].first_state = cs[i].first_state;
        marks[i].state_count = cs[i].state_count;
        marks[i].best_lines = cs[i].best_lines;
    }
    TRY(copy(&r->starts, a, x->starts.element_size, x->starts.alignment, x->starts.data,
             x->starts.length));
    TRY(copy(&r->states, a, sizeof(state), _Alignof(state), b->states.data, b->states.length));
    TRY(copy(&r->edges, a, sizeof(litryn_optimizer_resume_edge),
             _Alignof(litryn_optimizer_resume_edge), x->edges.data, x->edges.length));
    TRY(litryn_vector_init(&r->flags, a, 1, 1));
    TRY(litryn_vector_reserve_exact(&r->flags, b->states.length ? b->states.length : 1));
    state *kept = r->states.data;
    for (size_t i = 0; i < r->states.length; ++i)
    {
        const bool prefixed = kept[i].prefix || litryn_optimizer_resumption_prefixed(x, i);
        const unsigned char f =
            (unsigned char)((prefixed ? KEPT_PREFIX : 0) |
                            (kept[i].prepared || kept[i].prepare_selected ? KEPT_PREPARED : 0));
        kept[i].prefix = NULL;
        kept[i].prepared = NULL;
        kept[i].prepare_selected = false;
        TRY(litryn_vector_append(&r->flags, &f, 1));
    }
    return LITRYN_OK;
}

litryn_result litryn_optimizer_resume_keep(builder *b, size_t last, litryn_optimizer_resumption *x)
{
    if (!x->keep)
    {
        return LITRYN_OK;
    }
    const litryn_allocator a = litryn_optimizer_reuse_allocator(b);
    litryn_optimizer_resume *r = NULL;
    TRY(litryn_allocate(a, sizeof(*r), _Alignof(litryn_optimizer_resume), (void **)&r));
    memset(r, 0, sizeof(*r));
    r->allocator = a;
    const litryn_result status = keep(b, last, x, r);
    if (status != LITRYN_OK)
    {
        litryn_optimizer_resume_destroy(r);
        return status;
    }
    litryn_optimizer_reuse_keep_resume(b, r);
    x->kept = r;
    return LITRYN_OK;
}

void litryn_optimizer_resume_name(litryn_optimizer_resume *r, litryn_u64 identity)
{
    if (r)
    {
        r->plan = identity;
    }
}

litryn_result litryn_optimizer_resume_select(builder *b, litryn_optimizer_resumption *x)
{
    litryn_optimizer_resume *r = x->kept;
    if (!r)
    {
        return LITRYN_OK;
    }
    TRY(litryn_vector_init(&r->selected, r->allocator, sizeof(size_t), _Alignof(size_t)));
    const size_t *path = b->reverse.data;
    const state *states = b->states.data;
    size_t last = 0;
    for (size_t i = b->reverse.length; i > 0; --i)
    {
        const size_t n = path[i - 1];
        if (n < last || n > SIZE_MAX / 2 - 1)
        {
            /* Out of order: no line of it can be found by its state. */
            litryn_vector_clear(&r->selected);
            return LITRYN_OK;
        }
        last = n + 1;
        for (size_t k = 0; k < states[n].record_count && k < 2; ++k)
        {
            const size_t code = 2 * n + k;
            TRY(litryn_vector_append(&r->selected, &code, 1));
        }
    }
    return LITRYN_OK;
}

/* The kept selection's line from kept candidate `from` to `to` (one line of its state), or
 * SIZE_MAX: the selection runs forward in candidates, so it is found by its end. */
static size_t selected_between(const litryn_optimizer_resume *r, size_t from, size_t to)
{
    const size_t *codes = r->selected.data;
    const state *kept = r->states.data;
    size_t low = 0;
    size_t high = r->selected.length;
    while (low < high)
    {
        const size_t mid = low + (high - low) / 2;
        if (kept[codes[mid] / 2].candidate < to)
        {
            low = mid + 1;
        }
        else
        {
            high = mid;
        }
    }
    if (low == r->selected.length || codes[low] % 2)
    {
        return SIZE_MAX;
    }
    const state *k = &kept[codes[low] / 2];
    /* From the paragraph's start (`from` SIZE_MAX), the line follows the kept search's first state.
     */
    return k->candidate == to && k->record_count == 1 && k->predecessor < r->states.length &&
                   (from == SIZE_MAX ? k->predecessor == 0
                                     : k->predecessor && kept[k->predecessor].candidate == from)
               ? low
               : SIZE_MAX;
}

/* Whether this search's line `line`, set by record `record` of state n, is the kept selection's
 * line j (PARAGRAPH_OPTIMIZATION "Kept lines"): it runs between two candidates both before the one
 * the search resumed from, or both from the one past which every candidate and all its edges read
 * is the kept one's moved, and the kept selection holds the line between those two, which the
 * last generation's plan holds there, in the same place among the first and last lines and the
 * measures. The line then has the same breaks, and the text between them is the same, moved. */
static size_t kept_line(const builder *b, const litryn_optimizer_resumption *x, size_t n,
                        size_t record, size_t line, bool last)
{
    const litryn_optimizer_resume *r = x->from;
    const state *states = b->states.data;
    const state *kept = r->states.data;
    const size_t p = states[n].predecessor;
    size_t j = SIZE_MAX;
    if (record == 0 && states[n].record_count == 1 && p < b->states.length)
    {
        const size_t from = p ? states[p].candidate : SIZE_MAX;
        const size_t to = states[n].candidate;
        if (to < x->candidate)
        {
            j = selected_between(r, from, to);
        }
        else if (x->tail_candidate != SIZE_MAX && p && from != SIZE_MAX &&
                 from >= x->tail_candidate)
        {
            j = selected_between(r, from - x->shift.candidates, to - x->shift.candidates);
        }
    }
    if (j == SIZE_MAX || (line == 0) != (j == 0) || last != (j + 1 == r->selected.length) ||
        (b->request->line_measure_count && line != j))
    {
        return SIZE_MAX;
    }
    const size_t code = ((const size_t *)r->selected.data)[j];
    const litryn_line_plan_line *was = &kept[code / 2].records[code % 2].selected;
    const size_t pi = was->paragraph;
    const size_t start = b->text.paragraphs[pi].logical_start;
    litryn_line_plan_line held;
    if (!litryn_optimizer_reuse_last_line(b, pi, j, r->selected.length, r->plan, &held) ||
        held.logical_start + start != was->logical_start ||
        held.visible_end + start != was->visible_end ||
        held.consumed_boundary + start != was->consumed_boundary || held.end != was->end ||
        held.source != was->source || held.continuation != was->continuation)
    {
        return SIZE_MAX;
    }
    return j;
}

litryn_result litryn_optimizer_resume_found(builder *b, const litryn_optimizer_resumption *x)
{
    const size_t *path = b->reverse.data;
    const state *states = b->states.data;
    const bool kept = x && x->from && x->from->selected.length;
    size_t lines = b->found.length;
    for (size_t i = 0; i < b->reverse.length; ++i)
    {
        const state *s = &states[path[i]];
        lines += s->record_count < 2 ? s->record_count : 2;
    }
    for (size_t i = b->reverse.length; i > 0; --i)
    {
        const size_t n = path[i - 1];
        for (size_t k = 0; k < states[n].record_count && k < 2; ++k)
        {
            const size_t at = b->found.length;
            const size_t j = kept ? kept_line(b, x, n, k, at, at + 1 == lines) : SIZE_MAX;
            TRY(litryn_vector_append(&b->found, &j, 1));
        }
    }
    return LITRYN_OK;
}
