/* What selected text shows of what a change asks, and what each command round it gives it, read
 * from the text the publication evaluated (edit_format.h): a named style, a `for:` style, a
 * built-in look and what a command was declared to make count as they show. */
#include "live_session_text_formats.h"
#include "text_seam.h"
#include "value_matrix.h"

#include <string.h>

#define TRY(call) \
    do \
    { \
        const litryn_result tried = (call); \
        if (tried != LITRYN_OK) \
        { \
            return tried; \
        } \
    } while (0)

#define NONE LITRYN_FORMAT_NONE

typedef litryn_live_text_place text_place;

static litryn_format_scope *scope_at(const litryn_format_text *t, size_t k)
{
    return (litryn_format_scope *)t->scopes.data + k;
}

static litryn_format_piece *piece_at(const litryn_format_text *t, size_t i)
{
    return (litryn_format_piece *)t->pieces.data + i;
}

/* The evaluated text's mappings ------------------------------------------------------------ */

litryn_live_text_walk litryn_live_text_walk_start(const litryn_evaluated_snapshot *view,
                                                  size_t from, size_t until, bool back)
{
    litryn_live_text_walk w = {.view = view, .from = from, .until = until, .back = back};
    size_t probes = 0;
    w.item = litryn_text_item_search(&view->records, &w.items,
                                     back ? LITRYN_TEXT_ITEM_STARTS_AT_OR_PAST
                                          : LITRYN_TEXT_ITEM_ENDS_PAST,
                                     back ? until : from, SIZE_MAX, &probes);
    return w;
}

/* The next word or space of the mapping read last, false where nothing is left of that. */
static bool part_next(litryn_live_text_walk *w)
{
    if (w->left[0] >= w->left[1])
    {
        return false;
    }
    w->part = litryn_text_mapping_word(&w->view->records, &w->mappings, w->whole,
                                       w->back ? w->left[1] - 1 : w->left[0]);
    const size_t start = w->part.logical_start;
    const size_t end = start + w->part.logical_length;
    w->left[w->back] = w->back ? start : end;
    return start < w->until && end > w->from;
}

bool litryn_live_text_walk_any(litryn_live_text_walk *w, litryn_text_mapping *out)
{
    while (true)
    {
        while (true)
        {
            if (part_next(w))
            {
                *out = w->part;
                return true;
            }
            if (w->next >= w->end)
            {
                break;
            }
            w->mapping = w->back ? --w->end : w->next++;
            w->whole = litryn_text_mapping_at(&w->view->records, &w->mappings, w->mapping);
            const size_t start = w->whole.logical_start;
            const size_t end = start + w->whole.logical_length;
            w->left[0] = !w->back && w->from > start ? w->from : start;
            w->left[1] = w->back && w->until < end ? w->until : end;
        }
        if (w->back ? !w->item : w->item >= w->view->item_count)
        {
            return false;
        }
        const litryn_text_item item =
            litryn_evaluated_item_at(w->view, &w->items, w->back ? --w->item : w->item++);
        if (w->back ? item.logical_start + item.logical_length <= w->from
                    : item.logical_start >= w->until)
        {
            return false;
        }
        w->next = item.first_mapping;
        w->end = item.first_mapping + item.mapping_count;
    }
}

litryn_text_item litryn_live_text_walk_item(litryn_live_text_walk *w)
{
    litryn_text_item item =
        litryn_evaluated_item_at(w->view, &w->items, w->back ? w->item : w->item - 1);
    if (item.kind == LITRYN_TEXT_ITEM_TEXT)
    {
        item.kind = w->part.role == LITRYN_TEXT_ITEM_ORDINARY_SPACE ? w->part.role : item.kind;
        item.logical_start = w->part.logical_start;
        item.logical_length = w->part.logical_length;
    }
    return item;
}

litryn_text_mapping litryn_live_text_item_mapping(const litryn_evaluated_snapshot *view,
                                                  litryn_text_cursor *at,
                                                  const litryn_text_item *item, size_t k)
{
    const litryn_text_mapping m =
        litryn_text_mapping_at(&view->records, at, item->first_mapping + k);
    return m.logical_length > item->logical_length
               ? litryn_text_mapping_word(&view->records, at, m, item->logical_start)
               : m;
}

bool litryn_live_text_walk_next(litryn_live_text_walk *w, litryn_text_mapping *out)
{
    bool any;
    do
    {
        any = litryn_live_text_walk_any(w, out);
    } while (any && (!out->origin.length || out->origin.source_entry));
    return any;
}

static litryn_live_text_walk mappings_of(const text_place *p, bool back)
{
    return litryn_live_text_walk_start(&p->view, p->logical_start, p->logical_end, back);
}

litryn_result litryn_live_text_end(const text_place *p, size_t at, bool last, bool *out)
{
    litryn_live_text_walk walk = mappings_of(p, last);
    litryn_text_mapping m;
    *out = true;
    while (litryn_live_text_walk_next(&walk, &m))
    {
        const size_t end = m.origin.start + m.origin.length;
        if (last ? at <= m.origin.start || at > end : at < m.origin.start || at >= end)
        {
            continue;
        }
        const bool inside = at > m.origin.start && at < end;
        litryn_text_cursor c = {0};
        const unsigned char *const shown =
            litryn_text_bytes_at(&p->view.records, &c, m.logical_start, m.logical_length);
        if (inside && m.logical_length != m.origin.length)
        {
            *out = shown && m.logical_length == 1 && *shown == ' '; /* Spaces shown as one. */
            return LITRYN_OK;
        }
        const size_t logical = at == end ? m.logical_start + m.logical_length
                                         : m.logical_start + (at - m.origin.start);
        const size_t paragraph =
            litryn_text_paragraph_holding(&p->view.records, m.logical_start, false);
        if (paragraph == SIZE_MAX)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_text_paragraph of = litryn_text_paragraph_get(&p->view.records, paragraph);
        const size_t before = logical - of.logical_start;
        const size_t after = of.logical_start + of.logical_length - logical;
        const unsigned char *const text =
            litryn_text_bytes_at(&p->view.records, &c, of.logical_start, of.logical_length);
        size_t joined;
        return !text ? LITRYN_ERROR_INVALID_ARGUMENT
                     : litryn_text_seam(text, before, NULL, 0, text + before, after, out, &joined);
    }
    return LITRYN_OK;
}

/* What text shows --------------------------------------------------------------------------- */

/* Whether text shows what a change asks, read from its contexts. */
typedef struct shown_reader
{
    litryn_live_session *s;
    const text_place *place;
    litryn_format_text *text;
    const litryn_format_change *change;
    litryn_presentation_property property;
    litryn_typography_property field;
    litryn_quantity_length size; /* The size asked for, where `sized`; */
    bool sized;
    unsigned weight; /* and the weight, zero for none. */
    litryn_typography_cursor contexts;
    bool *read; /* The commands whose facts are read. */
    bool graphed;
    litryn_publishing_report graph; /* The document's styles, read when they are needed. */
} shown_reader;

static bool asked(const shown_reader *r, const char *value)
{
    return r->change->length == strlen(value) &&
           !memcmp(r->change->value, value, r->change->length);
}

/* A length written as a number and its unit; false for another value. */
static litryn_result length_written(const unsigned char *bytes, size_t length,
                                    litryn_quantity_length *out, bool *is)
{
    size_t digits = 0;
    while (digits < length && ((bytes[digits] >= '0' && bytes[digits] <= '9') ||
                               bytes[digits] == '.' || (!digits && bytes[digits] == '-')))
    {
        ++digits;
    }
    litryn_quantity_outcome outcome;
    litryn_quantity q;
    *is = false;
    if (!digits || digits == length)
    {
        return LITRYN_OK;
    }
    const litryn_result r =
        litryn_quantity_decimal(bytes, digits, bytes + digits, length - digits, &outcome, &q);
    if (r == LITRYN_ERROR_INVALID_ARGUMENT)
    {
        return LITRYN_OK;
    }
    *is =
        r == LITRYN_OK && outcome == LITRYN_QUANTITY_EVALUATED && q.kind == LITRYN_QUANTITY_LENGTH;
    *out = *is ? q.as.length : *out;
    return r;
}

/* A whole number of at most four digits, zero for another value. */
static unsigned number_written(const unsigned char *bytes, size_t length)
{
    unsigned n = 0;
    for (size_t i = 0; i < length; ++i)
    {
        if (length > 4 || bytes[i] < '0' || bytes[i] > '9')
        {
            return 0;
        }
        n = n * 10 + (bytes[i] - '0');
    }
    return n;
}

/* Whether a `font-family` value, a string or a list of them, names the families `held`, a list as
 * typography keeps it. */
static bool families_same(const unsigned char *value, size_t length, const unsigned char *held,
                          size_t held_length)
{
    size_t at = 0;
    for (size_t i = 0; i < length; ++i)
    {
        if (value[i] != '"')
        {
            continue;
        }
        if (at && (at >= held_length || held[at++] != LITRYN_FONT_FAMILY_SEPARATOR))
        {
            return false;
        }
        for (++i; i < length && value[i] != '"'; ++i)
        {
            if (value[i] == '\\' || at >= held_length || held[at++] != value[i])
            {
                return false;
            }
        }
    }
    return at && at == held_length;
}

/* Whether a language tag, quoted or not, is `held`, lower-cased. */
static bool language_same(const unsigned char *value, size_t length, const unsigned char *held,
                          size_t held_length)
{
    const bool quoted = length > 1 && value[0] == '"' && value[length - 1] == '"';
    value += quoted;
    length -= quoted ? 2 : 0;
    bool same = length == held_length;
    for (size_t i = 0; same && i < length; ++i)
    {
        const unsigned char c = value[i];
        same = (c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c) == held[i];
    }
    return same;
}

/* Whether the bytes `origin` of the source are the value asked for. */
static litryn_result origin_asked(const shown_reader *r, litryn_authored_origin origin, bool *out)
{
    *out = false;
    if (origin.source_entry || origin.length != r->change->length || !origin.length)
    {
        return LITRYN_OK;
    }
    bool same = true;
    for (size_t i = 0; same && i < origin.length; ++i)
    {
        unsigned char byte;
        TRY(litryn_source_copy(r->s->source, r->s->state.revision, origin.start + i, 1, &byte));
        same = byte == r->change->value[i];
    }
    *out = same;
    return LITRYN_OK;
}

static const litryn_typography_context *context_at(shown_reader *r, size_t at)
{
    return litryn_typography_context_in(r->place->view.contexts, &r->contexts, at);
}

bool litryn_live_text_encloses(const litryn_typography_store *store,
                               const litryn_typography_cursor *cursor, size_t at)
{
    return cursor->of != store || at < cursor->enclosing;
}

/* The command context `c` was made for; null for a generated one. */
static litryn_authored_handle owner_of(const litryn_typography_context *c)
{
    return c->identity.domain == LITRYN_FLOW_AUTHORED ? c->owner : litryn_authored_handle_null();
}

const litryn_typography_provenance *litryn_live_text_record(const litryn_typography_context *c,
                                                            litryn_typography_property field)
{
    const litryn_typography_provenance *const line = &c->properties[field];
    const litryn_typography_provenance *const mark =
        &c->properties[LITRYN_TYPOGRAPHY_TEXT_DECORATION];
    return field == LITRYN_TYPOGRAPHY_STRIKE_LINE && mark->route == LITRYN_TYPOGRAPHY_LOCAL ? mark
                                                                                            : line;
}

static litryn_authored_kind mark_node(litryn_format_kind mark)
{
    return mark == LITRYN_FORMAT_STRONG     ? LITRYN_AUTHORED_STRONG
           : mark == LITRYN_FORMAT_EMPHASIS ? LITRYN_AUTHORED_EMPHASIS
                                            : LITRYN_AUTHORED_STRIKE;
}

/* Whether the property comes, in context `at`, from the mark asked for itself, whose `for:` style
 * says what it is there. */
static litryn_result by_mark(shown_reader *r, size_t at, bool *out)
{
    *out = false;
    for (const litryn_typography_context *c = context_at(r, at); c; c = context_at(r, at))
    {
        const litryn_typography_provenance *const p = litryn_live_text_record(c, r->field);
        const litryn_authored_handle owner = owner_of(c);
        if (p->route == LITRYN_TYPOGRAPHY_LOCAL)
        {
            litryn_authored_node_info info;
            if (p->contribution != LITRYN_TYPOGRAPHY_NAMED_CONTRIBUTION ||
                !litryn_authored_handle_is_valid(owner))
            {
                return LITRYN_OK;
            }
            TRY(litryn_authored_result_node(document_authored(r->s), owner, &info));
            *out = info.kind == mark_node(r->change->mark);
            return LITRYN_OK;
        }
        const size_t parent = litryn_typography_parent(r->place->view.contexts, c, at);
        if (parent >= at)
        {
            return LITRYN_OK;
        }
        at = parent;
    }
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

/* Where the source has a record's value now, its length zero where none has: a context an edit left
 * keeps the origins it was made with, and every node its handle. */
static litryn_result record_origin(const litryn_live_session *s,
                                   const litryn_typography_provenance *p,
                                   litryn_authored_origin *out)
{
    *out = (litryn_authored_origin){0};
    return p->has_origin ? litryn_edit_node_whole(document_authored(s), p->value, out) : LITRYN_OK;
}

/* Whether the value a context's record is of is the one asked for, as it is written, or as the
 * property is where no one writes it. */
static litryn_result value_asked(const shown_reader *r, const litryn_typography_context *c,
                                 bool *out)
{
    const litryn_typography_provenance *const p = litryn_live_text_record(c, r->field);
    if (p->contribution != LITRYN_TYPOGRAPHY_BASELINE_CONTRIBUTION)
    {
        litryn_authored_origin origin;
        TRY(record_origin(r->s, p, &origin));
        return origin_asked(r, origin, out);
    }
    const litryn_value_row *const row = litryn_value_matrix_find("text", r->change->property);
    *out = r->property == LITRYN_PRESENTATION_COLOR
               ? asked(r, "black")
               : row && row->default_value.kind == LITRYN_VALUE_DEFAULT_WRITTEN &&
                     asked(r, row->default_value.text);
    return LITRYN_OK;
}

/* Whether text in context `at` shows what is asked. */
static litryn_result shows(shown_reader *r, size_t at, litryn_format_answer *out)
{
    const litryn_format_change *const change = r->change;
    const litryn_typography_context *const c = context_at(r, at);
    if (!c)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = LITRYN_FORMAT_UNKNOWN;
    if (!change->length)
    {
        return LITRYN_OK;
    }
    const litryn_typography_values *const v = c->values;
    const unsigned weight = litryn_typography_weight_number(v->weight);
    const litryn_u32 line =
        r->property == LITRYN_PRESENTATION_UNDERLINE  ? LITRYN_TYPOGRAPHY_UNDERLINE
        : r->property == LITRYN_PRESENTATION_OVERLINE ? LITRYN_TYPOGRAPHY_OVERLINE
        : r->property == LITRYN_PRESENTATION_STRIKE   ? LITRYN_TYPOGRAPHY_STRIKE
                                                      : 0;
    const bool italic = v->style == LITRYN_TYPOGRAPHY_ITALIC;
    const bool lined = (v->decoration & line) != 0;
    bool is = false;
    if (change->mark != LITRYN_FORMAT_FORMAT)
    {
        TRY(by_mark(r, at, &is));
        is = is || (change->mark == LITRYN_FORMAT_STRONG     ? weight >= LITRYN_TYPOGRAPHY_BOLD
                    : change->mark == LITRYN_FORMAT_EMPHASIS ? italic
                                                             : lined);
        is = is == change->on;
    }
    else if (r->property == LITRYN_PRESENTATION_FAMILY)
    {
        is = families_same(change->value, change->length,
                           litryn_evaluated_text(&r->place->view, v->font_family),
                           v->font_family.length);
    }
    else if (r->property == LITRYN_PRESENTATION_LANGUAGE)
    {
        is = language_same(change->value, change->length,
                           litryn_evaluated_text(&r->place->view, v->language), v->language.length);
    }
    else if (r->sized && !r->size.em.numerator)
    {
        is = !v->font_size.em.numerator &&
             litryn_quantity_rational_same(v->font_size.absolute, r->size.absolute);
    }
    else if (r->weight)
    {
        is = weight == r->weight;
    }
    else if ((line || r->property == LITRYN_PRESENTATION_EMPHASIS) &&
             (asked(r, "true") || asked(r, "false")))
    {
        is = (line ? lined : italic) == asked(r, "true");
    }
    else
    {
        TRY(value_asked(r, c, &is));
    }
    *out = is ? LITRYN_FORMAT_YES : LITRYN_FORMAT_NO;
    return LITRYN_OK;
}

/* What each command gives ------------------------------------------------------------------- */

/* Whether the value of a context's record is a part of what stands round it: a size in em, an
 * italic that is turned over, the families and features code's look adds its own to; or of no
 * written value, which cannot be told. */
static litryn_result record_moves(const shown_reader *r, const litryn_typography_provenance *p,
                                  bool *out)
{
    *out = false;
    if (r->field == LITRYN_TYPOGRAPHY_FONT_STYLE)
    {
        unsigned char value[6];
        litryn_authored_origin origin;
        TRY(record_origin(r->s, p, &origin));
        *out = origin.length == sizeof(value) && !origin.source_entry;
        TRY(*out ? litryn_source_copy(r->s->source, r->s->state.revision, origin.start,
                                      sizeof(value), value)
                 : LITRYN_OK);
        *out = *out && !memcmp(value, "toggle", sizeof(value));
    }
    else if (r->field == LITRYN_TYPOGRAPHY_FONT_SIZE)
    {
        litryn_quantity_evaluation e = {.outcome = LITRYN_QUANTITY_INVALID_VALUE};
        TRY(p->has_origin ? litryn_quantity_evaluate(r->s->allocator, r->s->source,
                                                     r->place->view.identity.source_id,
                                                     document_authored(r->s), p->value, NULL, &e)
                          : LITRYN_OK);
        *out = e.outcome != LITRYN_QUANTITY_EVALUATED || e.value.kind != LITRYN_QUANTITY_LENGTH ||
               e.value.as.length.em.numerator;
    }
    else if (r->field == LITRYN_TYPOGRAPHY_FONT_FAMILY || r->field == LITRYN_TYPOGRAPHY_FEATURES)
    {
        *out = !p->has_origin;
    }
    return LITRYN_OK;
}

/* Whether a mark's context gives its text a property beside the one the mark is. */
static bool gives_more(litryn_format_kind mark, const litryn_typography_context *c)
{
    const litryn_typography_property own =
        mark == LITRYN_FORMAT_STRONG      ? LITRYN_TYPOGRAPHY_FONT_WEIGHT
        : mark == LITRYN_FORMAT_EMPHASIS  ? LITRYN_TYPOGRAPHY_FONT_STYLE
        : mark == LITRYN_FORMAT_UNDERLINE ? LITRYN_TYPOGRAPHY_UNDERLINE_LINE
                                          : LITRYN_TYPOGRAPHY_STRIKE_LINE;
    for (size_t p = 0; p < LITRYN_TYPOGRAPHY_PROPERTY_COUNT; ++p)
    {
        if (c->properties[p].route == LITRYN_TYPOGRAPHY_LOCAL && p != (size_t)own &&
            p != LITRYN_TYPOGRAPHY_TEXT_DECORATION)
        {
            return true;
        }
    }
    return false;
}

/* Whether a record's value, at `origin`, is an option written on the command. */
static bool written_on(const litryn_format_scope *scope, litryn_authored_origin origin)
{
    return origin.length && !origin.source_entry && scope->kind != LITRYN_FORMAT_CALL &&
           origin.start >= scope->start && origin.start < scope->open_end;
}

/* Whether it is one written on a command round it, as an item has its list's. */
static bool written_round(const litryn_format_text *t, const litryn_format_scope *scope,
                          litryn_authored_origin origin)
{
    size_t k = scope->parent;
    while (k != NONE && !written_on(scope_at(t, k), origin))
    {
        k = scope_at(t, k)->parent;
    }
    return k != NONE;
}

static bool sets_code(const litryn_format_scope *scope)
{
    return scope->kind == LITRYN_FORMAT_CODE || scope->kind == LITRYN_FORMAT_LISTING;
}

/* What the contexts from `at` to `reach`, a command's own, say of it, in its facts. */
static litryn_result fact_read(shown_reader *r, litryn_format_scope *scope, size_t at, size_t reach)
{
    litryn_format_fact *const fact = &scope->fact;
    bool told = false;
    while (true)
    {
        const litryn_typography_context *const c = context_at(r, at);
        const litryn_typography_provenance *const p = litryn_live_text_record(c, r->field);
        const bool local = p->route == LITRYN_TYPOGRAPHY_LOCAL;
        litryn_authored_origin origin;
        TRY(record_origin(r->s, p, &origin));
        told = told || local;
        if (litryn_format_mark_of(scope->kind).opening)
        {
            fact->keeps = fact->keeps || gives_more(scope->kind, c);
        }
        else if (local && written_on(scope, origin))
        {
            TRY(record_moves(r, p, &fact->relative));
        }
        else if (local && !fact->gives && !written_round(r->text, scope, origin))
        {
            fact->gives = true;
            TRY(shows(r, at, &fact->given));
            TRY(record_moves(r, p, &fact->moves));
        }
        if (at == reach)
        {
            break;
        }
        at = litryn_typography_parent(r->place->view.contexts, c, at);
    }
    if (!told && r->property == LITRYN_PRESENTATION_FAMILY && sets_code(scope))
    {
        /* Its look adds nothing to families its own already leads. */
        fact->gives = fact->moves = true;
        fact->given = fact->inside;
    }
    return LITRYN_OK;
}

/* The contexts made for a command written in [start, end), from *at outwards: the outermost of them
 * is *reach, SIZE_MAX for none, and *at the one round them. One made for what holds the command
 * ends the search; `all`, a document's own command's are all before that one. */
static litryn_result contexts_made(shown_reader *r, litryn_authored_handle node, size_t start,
                                   size_t end, bool all, size_t *at, size_t *reach)
{
    size_t round = *at;
    *reach = SIZE_MAX;
    for (size_t x = *at, parent;; x = parent)
    {
        const litryn_typography_context *const c = context_at(r, x);
        if (!c || litryn_live_text_encloses(r->place->view.contexts, &r->contexts, x))
        {
            break;
        }
        const litryn_authored_handle owner = owner_of(c);
        const bool own = litryn_authored_handle_equal(owner, node);
        if (!own && litryn_authored_handle_is_valid(owner))
        {
            litryn_authored_origin whole;
            TRY(litryn_edit_node_whole(document_authored(r->s), owner, &whole));
            if (!whole.source_entry && whole.start <= start && whole.start + whole.length >= end)
            {
                break;
            }
        }
        parent = litryn_typography_parent(r->place->view.contexts, c, x);
        *reach = own || all ? x : *reach;
        round = own || all ? parent : round;
        if (parent >= x)
        {
            break;
        }
    }
    *at = round;
    return LITRYN_OK;
}

/* The facts of command `k`, whose text stands in context *at, which becomes the context round the
 * command. */
static litryn_result scope_read(shown_reader *r, size_t k, size_t *at)
{
    litryn_format_scope *const scope = scope_at(r->text, k);
    const size_t text = *at;
    size_t reach;
    TRY(shows(r, text, &scope->fact.inside));
    r->read[k] = true;
    TRY(contexts_made(r, scope->node, scope->start, scope->end, scope->kind == LITRYN_FORMAT_CALL,
                      at, &reach));
    return reach == SIZE_MAX ? LITRYN_OK : fact_read(r, scope, text, reach);
}

/* A command that names its text's style, or is of a kind styles and built-in looks are for, and the
 * properties its look sets (LANGUAGE "Built-in looks"). */
typedef struct command_look
{
    const char *name;
    bool size, weight, code;
} command_look;

static const command_look looks[] = {{"heading", true, true, false},
                                     {"title", true, false, false},
                                     {"verb", true, false, true},
                                     {"verbatim", true, false, true}};

/* The nearest style of the chain of `row` that sets the property, or NULL. */
static const litryn_publishing_style *chain_sets(const litryn_publishing_view *view, size_t row,
                                                 litryn_presentation_property property)
{
    for (; row < view->style_count; row = view->styles[row].base)
    {
        const litryn_publishing_style *const s = &view->styles[row];
        bool sets = !s->library && ((s->property_specified >> property) & 1);
        for (size_t i = 0; s->library && i < s->library->typed_count; ++i)
        {
            sets = sets || s->library->typed[i].kind == property;
        }
        if (sets)
        {
            return s;
        }
    }
    return NULL;
}

/* Whether a value of these bytes is the one asked for, *moves where it is a part of what stands
 * round it. */
static litryn_result bytes_asked(const shown_reader *r, const unsigned char *value, size_t length,
                                 litryn_format_answer *out, bool *moves)
{
    const unsigned weight =
        r->property == LITRYN_PRESENTATION_STRONG ? number_written(value, length) : 0;
    bool same = length == r->change->length && !memcmp(value, r->change->value, length);
    *moves = length == 6 && !memcmp(value, "toggle", 6);
    if (weight)
    {
        same = r->change->mark == LITRYN_FORMAT_STRONG
                   ? (weight >= LITRYN_TYPOGRAPHY_BOLD) == r->change->on
                   : weight == r->weight;
    }
    else if (r->property == LITRYN_PRESENTATION_SIZE)
    {
        litryn_quantity_length size;
        bool sized;
        TRY(length_written(value, length, &size, &sized));
        *moves = !sized || size.em.numerator;
        same = same || (!*moves && r->sized && !r->size.em.numerator &&
                        litryn_quantity_rational_same(size.absolute, r->size.absolute));
    }
    *out = *moves ? LITRYN_FORMAT_UNKNOWN : same ? LITRYN_FORMAT_YES : LITRYN_FORMAT_NO;
    return LITRYN_OK;
}

/* The same of a value as the source has it at `origin`. */
static litryn_result written_asked(const shown_reader *r, litryn_authored_origin origin,
                                   litryn_format_answer *out, bool *moves)
{
    unsigned char value[32];
    bool same;
    if (!origin.source_entry && origin.length <= sizeof(value))
    {
        TRY(litryn_source_copy(r->s->source, r->s->state.revision, origin.start, origin.length,
                               value));
        return bytes_asked(r, value, origin.length, out, moves);
    }
    TRY(origin_asked(r, origin, &same));
    *moves = r->property == LITRYN_PRESENTATION_SIZE;
    *out = *moves || origin.source_entry ? LITRYN_FORMAT_UNKNOWN
           : same                        ? LITRYN_FORMAT_YES
                                         : LITRYN_FORMAT_NO;
    return LITRYN_OK;
}

/* What a command that writes the property itself gives beneath that option, which hides it from the
 * evaluated text: what its style, a `for:` style or its built-in look sets. */
static litryn_result beneath(shown_reader *r, size_t k)
{
    litryn_format_scope *const scope = scope_at(r->text, k);
    const litryn_format_text_request *const in = &r->text->request;
    const unsigned char *style;
    size_t length;
    TRY(litryn_format_scope_style(r->text, k, &style, &length));
    if (!length && (scope->kind == LITRYN_FORMAT_FORMAT || scope->kind == LITRYN_FORMAT_BLOCK ||
                    scope->kind == LITRYN_FORMAT_COLOR))
    {
        return LITRYN_OK; /* No style, and no `for:` names it. */
    }
    char name[16] = {0};
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(in->authored, scope->node, &info));
    for (size_t i = 0; i < info.origin_count; ++i)
    {
        litryn_authored_origin at;
        TRY(litryn_authored_result_origin(in->authored, scope->node, i, &at));
        if (at.role == LITRYN_AUTHORED_ORIGIN_NAME && !at.source_entry && at.length < sizeof(name))
        {
            TRY(litryn_source_copy(in->source, in->revision, at.start, at.length, name));
        }
    }
    if (!r->graphed)
    {
        TRY(litryn_live_publishing(r->s, &r->graph));
        r->graphed = true;
    }
    litryn_publishing_view view;
    if (r->graph.outcome != LITRYN_PUBLISHING_READY)
    {
        return LITRYN_OK;
    }
    TRY(litryn_publishing_get(r->graph.result, &view));
    litryn_format_fact *const fact = &scope->fact;
    for (size_t i = 0; i < view.style_count; ++i)
    {
        const litryn_publishing_style *const s = &view.styles[i];
        const bool named = length && strlen(s->id) == length && !memcmp(s->id, style, length);
        const bool kind =
            s->for_command[0] && (!strcmp(s->for_command, name) ||
                                  (!strcmp(name, "item") && !strcmp(s->for_command, "list")));
        const litryn_publishing_style *const sets =
            named || kind ? chain_sets(&view, i, r->property) : NULL;
        if (!sets)
        {
            continue;
        }
        fact->gives = true;
        fact->given = LITRYN_FORMAT_UNKNOWN; /* Which of several styles for its kind is nearest. */
        fact->moves = false;
        if (named)
        {
            return sets->library ? LITRYN_OK
                                 : written_asked(r, sets->property_values[r->property],
                                                 &fact->given, &fact->moves);
        }
    }
    for (size_t i = 0; !fact->gives && i < sizeof(looks) / sizeof(*looks); ++i)
    {
        const bool of = !strcmp(looks[i].name, name);
        const bool bold = of && looks[i].weight && r->property == LITRYN_PRESENTATION_STRONG;
        const bool code = of && looks[i].code &&
                          (r->property == LITRYN_PRESENTATION_FAMILY ||
                           r->property == LITRYN_PRESENTATION_FEATURES);
        fact->moves = code || (of && looks[i].size && r->property == LITRYN_PRESENTATION_SIZE);
        fact->gives = fact->moves || bold;
        if (bold)
        {
            const bool asks = r->change->mark == LITRYN_FORMAT_STRONG
                                  ? r->change->on
                                  : r->weight == LITRYN_TYPOGRAPHY_BOLD;
            fact->given = asks ? LITRYN_FORMAT_YES : LITRYN_FORMAT_NO;
        }
    }
    return LITRYN_OK;
}

/* The facts ---------------------------------------------------------------------------------- */

/* The first selected piece that ends past `at`, or the end of them. */
static size_t piece_past(const litryn_format_text *t, size_t at)
{
    size_t low = t->first;
    size_t high = t->last;
    while (low < high)
    {
        const size_t mid = low + (high - low) / 2;
        const bool before = piece_at(t, mid)->end <= at;
        low = before ? mid + 1 : low;
        high = before ? high : mid;
    }
    return low;
}

/* The evaluated text read piece by piece: the piece read last, and the command whose own words are
 * being read, LITRYN_FORMAT_NONE for none. */
typedef struct piece_reader
{
    size_t last, writer;
    litryn_forward_cursor target; /* Where the last one was found. */
} piece_reader;

/* Whether a selected piece is a command that writes words of its own, which no target holds. */
static litryn_result writes_words(const shown_reader *r, size_t i, bool *out)
{
    const litryn_format_piece *const p = piece_at(r->text, i);
    litryn_authored_construct_info construct;
    *out = p->kind == LITRYN_FORMAT_LISTED;
    if (*out || !litryn_authored_handle_is_valid(p->node) || p->kind != LITRYN_FORMAT_WORDS)
    {
        return LITRYN_OK;
    }
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(document_authored(r->s), p->node, &info));
    if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        TRY(litryn_authored_result_construct(document_authored(r->s), p->node, &construct));
        *out = construct.core_form == LITRYN_AUTHORED_CORE_NONE;
    }
    return LITRYN_OK;
}

/* The selected pieces [ends[0], ends[1]) a mapping's text is of: the command whose field, label or
 * mark it is; the next command that writes words of its own; else those its bytes are in. */
static litryn_result pieces_of(const shown_reader *r, piece_reader *read, size_t mapping,
                               litryn_authored_origin origin, size_t ends[2])
{
    const litryn_format_text *const t = r->text;
    const litryn_forward_targets *const targets = &r->place->owner->edits;
    const size_t id = litryn_forward_mapping_target(targets, &read->target, mapping);
    ends[0] = ends[1] = t->last;
    if (id != SIZE_MAX)
    {
        const litryn_forward_target of = litryn_forward_target_at(targets, &read->target, id);
        read->writer = NONE;
        if (of.kind != LITRYN_FORWARD_TARGET_TEXT)
        {
            TRY(litryn_edit_node_whole(document_authored(r->s), of.owner, &origin));
            ends[0] = origin.source_entry ? t->last : piece_past(t, origin.start);
            ends[1] = ends[0] + (ends[0] < t->last && litryn_authored_handle_equal(
                                                          piece_at(t, ends[0])->node, of.owner));
            return LITRYN_OK;
        }
    }
    else if (read->writer == NONE)
    {
        size_t next = read->last == NONE ? t->first : read->last + 1;
        bool writes = false;
        while (next < t->last && !piece_at(t, next)->chosen)
        {
            ++next;
        }
        TRY(next < t->last ? writes_words(r, next, &writes) : LITRYN_OK);
        read->writer = writes ? next : NONE;
    }
    if (read->writer != NONE)
    {
        ends[0] = read->writer;
        ends[1] = read->writer + 1;
    }
    else if (origin.length && !origin.source_entry)
    {
        ends[0] = ends[1] = piece_past(t, origin.start);
        while (ends[1] < t->last && piece_at(t, ends[1])->start < origin.start + origin.length)
        {
            ++ends[1];
        }
    }
    return LITRYN_OK;
}

/* The selected pieces' answers and the facts of the commands round them, from the contexts their
 * text was evaluated in. */
static litryn_result contexts_read(shown_reader *r)
{
    litryn_format_text *const t = r->text;
    litryn_live_text_walk walk = mappings_of(r->place, false);
    piece_reader read = {.last = NONE, .writer = NONE};
    litryn_text_mapping m;
    size_t context = SIZE_MAX;
    litryn_format_answer shown = LITRYN_FORMAT_UNKNOWN;
    while (litryn_live_text_walk_any(&walk, &m))
    {
        size_t ends[2];
        TRY(pieces_of(r, &read, walk.mapping, m.origin, ends));
        for (size_t i = ends[0]; i < ends[1]; ++i)
        {
            litryn_format_piece *const p = piece_at(t, i);
            if (!p->chosen)
            {
                continue;
            }
            read.last = i;
            TRY(context == m.context ? LITRYN_OK : shows(r, m.context, &shown));
            context = m.context;
            /* What a command shows twice shows it where both do. */
            p->shown = p->shown == LITRYN_FORMAT_NO ? p->shown : shown;
            size_t at = m.context;
            size_t k = p->scope;
            size_t own;
            if (litryn_authored_handle_is_valid(p->node))
            {
                TRY(contexts_made(r, p->node, p->start, p->end, false, &at, &own));
            }
            for (; k != NONE && !r->read[k]; k = scope_at(t, k)->parent)
            {
                TRY(scope_read(r, k, &at));
            }
            if (k == NONE && t->base == LITRYN_FORMAT_UNKNOWN)
            {
                TRY(shows(r, at, &t->base));
            }
        }
    }
    return LITRYN_OK;
}

/* Whether text a command gives a part of what stands round it, which shows `round`, shows what is
 * asked. Told of code's families: its own, then those round it, or those alone where its own
 * already leads them. */
static litryn_format_answer moved_shows(const shown_reader *r, const litryn_format_scope *scope,
                                        litryn_format_answer round)
{
    const char *const code = r->s->policy.document.baseline.code_family;
    if (r->property != LITRYN_PRESENTATION_FAMILY || !sets_code(scope) || !code)
    {
        return LITRYN_FORMAT_UNKNOWN;
    }
    const size_t length = strlen(code);
    const unsigned char *const value = r->change->value;
    const unsigned char *const quote =
        r->change->length ? memchr(value, '"', r->change->length) : NULL;
    const size_t left = quote ? r->change->length - (size_t)(quote + 1 - value) : 0;
    const bool leads =
        left > length && !memcmp(quote + 1, code, length) && quote[length + 1] == '"';
    return !leads                       ? LITRYN_FORMAT_NO
           : round == LITRYN_FORMAT_YES ? LITRYN_FORMAT_YES
                                        : LITRYN_FORMAT_UNKNOWN;
}

/* What the evaluated text does not say: of a command none of whose text it shows, of a list's own
 * options, which are in its items' contexts, and of a piece that is none of its text. */
static litryn_result rest_read(shown_reader *r)
{
    litryn_format_text *const t = r->text;
    for (size_t k = 0; k < t->scopes.length; ++k)
    {
        litryn_format_scope *const s = scope_at(t, k);
        if (s->first == NONE || s->last <= t->first || s->first >= t->last)
        {
            continue;
        }
        const unsigned char *value;
        size_t length;
        bool own;
        TRY(litryn_format_scope_writes(t, k, r->change->property, &own, &value, &length));
        const char *const fixed = own && !value ? litryn_format_mark_of(s->kind).value : NULL;
        const litryn_format_answer round =
            s->parent == NONE ? t->base : scope_at(t, s->parent)->fact.inside;
        litryn_format_answer said = LITRYN_FORMAT_NO;
        bool moves = false;
        if (fixed && s->kind == LITRYN_FORMAT_EMPHASIS)
        {
            /* It turns the slant of what stands round it. */
            said = round == LITRYN_FORMAT_YES  ? LITRYN_FORMAT_NO
                   : round == LITRYN_FORMAT_NO ? LITRYN_FORMAT_YES
                                               : LITRYN_FORMAT_UNKNOWN;
        }
        else if (fixed)
        {
            said = asked(r, fixed) ? LITRYN_FORMAT_YES : LITRYN_FORMAT_NO;
        }
        else if (own && r->change->length)
        {
            TRY(bytes_asked(r, value, length, &said, &moves));
        }
        if (r->change->length && !s->fact.gives && (value || (!own && !r->read[k])))
        {
            TRY(beneath(r, k));
        }
        if (!r->read[k] || (own && s->kind == LITRYN_FORMAT_PART))
        {
            s->fact.inside = own             ? said
                             : s->fact.moves ? moved_shows(r, s, round)
                             : s->fact.gives ? s->fact.given
                                             : round;
        }
    }
    for (size_t i = t->first; i < t->last; ++i)
    {
        litryn_format_piece *const p = piece_at(t, i);
        if (p->chosen && p->shown == LITRYN_FORMAT_UNKNOWN)
        {
            p->shown = p->scope == NONE ? t->base : scope_at(t, p->scope)->fact.inside;
        }
    }
    return LITRYN_OK;
}

static void facts_clear(litryn_format_text *t)
{
    t->base = LITRYN_FORMAT_UNKNOWN;
    for (size_t k = 0; k < t->scopes.length; ++k)
    {
        scope_at(t, k)->fact = (litryn_format_fact){0};
    }
    for (size_t i = 0; i < t->pieces.length; ++i)
    {
        piece_at(t, i)->shown = LITRYN_FORMAT_UNKNOWN;
    }
}

/* What is asked, *shown false for a named style or a script, which shows by its command alone. */
static litryn_result reader_start(shown_reader *r, bool *shown)
{
    const litryn_format_change *const change = r->change;
    r->property = litryn_presentation_property_name((const unsigned char *)change->property,
                                                    strlen(change->property));
    r->field = litryn_typography_typography_property(r->property);
    *shown = r->field != LITRYN_TYPOGRAPHY_PROPERTY_COUNT;
    if (*shown && r->property == LITRYN_PRESENTATION_SIZE)
    {
        TRY(length_written(change->value, change->length, &r->size, &r->sized));
    }
    r->weight = *shown && r->property == LITRYN_PRESENTATION_STRONG
                    ? number_written(change->value, change->length)
                    : 0;
    return LITRYN_OK;
}

static void reader_end(shown_reader *r)
{
    if (r->graphed)
    {
        litryn_publishing_report_destroy(&r->graph);
    }
}

litryn_result litryn_live_text_shown(litryn_live_session *s, const text_place *place,
                                     litryn_format_text *t, const litryn_format_change *change)
{
    shown_reader r = {.s = s, .place = place, .text = t, .change = change};
    bool shown;
    facts_clear(t);
    TRY(reader_start(&r, &shown));
    if (!shown)
    {
        return LITRYN_OK;
    }
    const size_t count = t->scopes.length + 1;
    TRY(litryn_allocate(s->allocator, count, 1, (void **)&r.read));
    memset(r.read, 0, count);
    litryn_result result = contexts_read(&r);
    result = result == LITRYN_OK ? rest_read(&r) : result;
    litryn_deallocate(s->allocator, r.read, count, 1);
    reader_end(&r);
    return result;
}

litryn_result litryn_live_text_contexts(litryn_live_session *s, const text_place *place,
                                        litryn_format_text *t, size_t context, size_t *inside,
                                        size_t *round)
{
    shown_reader r = {.s = s, .place = place, .text = t};
    for (size_t k = 0; k < t->scopes.length; ++k)
    {
        inside[k] = SIZE_MAX;
    }
    for (size_t k = litryn_format_scope_holding(t, place->start); k != NONE;
         k = scope_at(t, k)->parent)
    {
        const litryn_format_scope *const scope = scope_at(t, k);
        size_t reach;
        inside[k] = context;
        TRY(contexts_made(&r, scope->node, scope->start, scope->end,
                          scope->kind == LITRYN_FORMAT_CALL, &context, &reach));
    }
    *round = context;
    return LITRYN_OK;
}

/* The facts of the commands round the caret in `r->text`, `context` the one the caret stands in,
 * and what text outside them shows. */
static litryn_result caret_read(shown_reader *r, size_t context)
{
    litryn_format_text *const t = r->text;
    for (size_t k = litryn_format_scope_holding(t, r->place->start); k != NONE;
         k = scope_at(t, k)->parent)
    {
        TRY(scope_read(r, k, &context));
    }
    return shows(r, context, &t->base);
}

litryn_result litryn_live_text_typed(litryn_live_session *s, const text_place *place,
                                     litryn_format_text *held, size_t context,
                                     litryn_format_text *t, const size_t *from,
                                     const litryn_format_change *change)
{
    shown_reader r = {.s = s, .place = place, .text = held, .change = change};
    bool shown;
    facts_clear(held);
    facts_clear(t);
    TRY(reader_start(&r, &shown));
    if (!shown)
    {
        return LITRYN_OK;
    }
    const size_t held_count = held->scopes.length;
    const size_t count = held_count + t->scopes.length + 1;
    bool *read;
    TRY(litryn_allocate(s->allocator, count, 1, (void **)&read));
    memset(read, 0, count);
    r.read = read;
    litryn_result result = caret_read(&r, context);
    r.text = t;
    r.read = read + held_count;
    t->base = held->base;
    for (size_t k = 0; result == LITRYN_OK && k < t->scopes.length; ++k)
    {
        if (from[k] != NONE && read[from[k]])
        {
            /* What it gives is as it was; what its text shows, only where the same stands round
             * it. */
            const size_t parent = scope_at(t, k)->parent;
            const size_t held_parent = scope_at(held, from[k])->parent;
            r.read[k] = parent == NONE ? held_parent == NONE
                                       : r.read[parent] && from[parent] == held_parent;
            scope_at(t, k)->fact = scope_at(held, from[k])->fact;
        }
    }
    result = result == LITRYN_OK ? rest_read(&r) : result;
    litryn_deallocate(s->allocator, read, count, 1);
    reader_end(&r);
    return result;
}
