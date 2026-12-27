/* The text properties of selected text, as their fields show them (EDITOR_APP "Values of selected
 * text"): which ones its words differ in, and what gives them one they have alike, read from the
 * text the publication evaluated; the same of text typed at a caret, with the formats chosen for
 * it; and what the paragraphs a selection reaches resolve to. */
#include "live_session_text_formats.h"
#include "live_session_typed_formats.h"
#include "source_length.h"
#include "source_trial.h"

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

/* What text and paragraphs resolve to ------------------------------------------------------ */

#define FIELD(name) (1u << LITRYN_LIVE_RESOLVED_##name)

static litryn_result text_resolve(const litryn_evaluated_snapshot *view,
                                  const litryn_typography_context *c, litryn_live_resolved *out)
{
    const litryn_typography_values *const v = c ? c->values : NULL;
    const unsigned char *const families = v ? litryn_evaluated_text(view, v->font_family) : NULL;
    if (!families)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_live_resolved){.has = FIELD(LEADING) -
                                         1u, /* A paragraph's fields are from its leading on. */
                                  .font_family = families,
                                  .font_family_length = v->font_family.length,
                                  .weight = litryn_typography_weight_number(v->weight),
                                  .tracking = v->tracking,
                                  .lengths = {[LITRYN_LIVE_RESOLVED_SIZE] = v->font_size,
                                              [LITRYN_LIVE_RESOLVED_SHIFT] = v->baseline_shift}};
    return LITRYN_OK;
}

/* A paragraph's space before and after: where nothing writes one, layout's own, a heading's by its
 * level and the last of a title block's by its look. */
static void paragraph_spaces(const litryn_evaluated_snapshot *view, size_t paragraph,
                             const litryn_publishing_paragraph *p, litryn_quantity_length *before,
                             litryn_quantity_length *after)
{
    const litryn_text_paragraph stands = litryn_text_paragraph_get(&view->records, paragraph);
    const size_t next = paragraph + 1 < view->paragraph_count
                            ? litryn_text_paragraph_get(&view->records, paragraph + 1).context
                            : 0;
    litryn_quantity_length *const out[2] = {before, after};
    for (size_t i = 0; i < 2; ++i)
    {
        const litryn_publishing_paragraph_field field =
            i ? LITRYN_PUBLISHING_SPACE_AFTER : LITRYN_PUBLISHING_SPACE_BEFORE;
        *out[i] = p->lengths[field];
        if (!((p->specified >> field) & 1))
        {
            (void)litryn_publishing_paragraph_default(field, stands.record->heading_level, out[i]);
        }
    }
    (void)litryn_typography_title_space(view->contexts, stands.context, next, after);
}

/* A paragraph's start and end indents as the values that give it the place it has where they are
 * written: in its own scope, else in a new \\block in the one it stands in, `context`; what they
 * are added to there (LANGUAGE "Indents") is no part of them. */
static litryn_result paragraph_indents(litryn_live_session *s, const native_selection *proof,
                                       size_t paragraph, size_t context,
                                       const litryn_typography_context *c,
                                       litryn_live_resolved *out)
{
    const litryn_typography_store *const contexts = proof->view.contexts;
    const litryn_publishing_paragraph *const p = c->paragraph_defaults;
    const litryn_quantity_length ends[2] = {p->start_indent, p->end_indent};
    const unsigned fields[2] = {LITRYN_LIVE_RESOLVED_START_INDENT, LITRYN_LIVE_RESOLVED_END_INDENT};
    litryn_live_own_scope own = {0};
    /* An item's and a quote's own are added to more than a \\block's in it. */
    TRY(c->indents == LITRYN_TYPOGRAPHY_INDENTS_ADDED
            ? litryn_live_own_scope_get(s, proof, paragraph, &own)
            : LITRYN_OK);
    litryn_quantity_outcome outcome;
    litryn_quantity_length from[2];
    TRY(litryn_typography_indents_from(
        contexts, own.own ? LITRYN_TYPOGRAPHY_INDENTS_ADDED : LITRYN_TYPOGRAPHY_INDENTS_SET,
        own.own ? litryn_typography_parent(contexts, c, context) : context, &outcome, from));
    for (size_t e = 0; e < 2; ++e)
    {
        litryn_quantity own_value = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = ends[e]};
        const litryn_quantity added = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = from[e]};
        if (outcome == LITRYN_QUANTITY_EVALUATED && added.as.length.absolute.numerator)
        {
            TRY(litryn_quantity_binary(own_value, added, LITRYN_AUTHORED_OPERATOR_SUBTRACT,
                                       &outcome, &own_value));
        }
        out->lengths[fields[e]] = own_value.as.length;
        out->has &= outcome == LITRYN_QUANTITY_EVALUATED ? ~0u : ~(1u << fields[e]);
    }
    return LITRYN_OK;
}

static litryn_result paragraph_resolve(litryn_live_session *s, const native_selection *proof,
                                       size_t paragraph, size_t context,
                                       const litryn_typography_context *c,
                                       litryn_live_resolved *out)
{
    const litryn_publishing_paragraph *const p = c ? c->paragraph_defaults : NULL;
    if (!p)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(text_resolve(&proof->view, c, out));
    out->has = FIELD(FIELDS) - 1u;
    if (!((p->specified >> LITRYN_PUBLISHING_LEADING) & 1))
    {
        out->has &= ~FIELD(LEADING); /* It follows the face. */
    }
    out->lengths[LITRYN_LIVE_RESOLVED_LEADING] = p->lengths[LITRYN_PUBLISHING_LEADING];
    paragraph_spaces(&proof->view, paragraph, p, &out->lengths[LITRYN_LIVE_RESOLVED_SPACE_BEFORE],
                     &out->lengths[LITRYN_LIVE_RESOLVED_SPACE_AFTER]);
    out->lengths[LITRYN_LIVE_RESOLVED_FIRST_INDENT] = p->first_indent;
    return paragraph_indents(s, proof, paragraph, context, c, out);
}

/* Whether two lengths are the same, one nothing wrote (all zero) as one written 0pt. */
static bool lengths_same(litryn_quantity_length a, litryn_quantity_length b)
{
    const bool absolute = a.absolute.numerator || b.absolute.numerator;
    const bool em = a.em.numerator || b.em.numerator;
    return (!absolute || litryn_quantity_rational_same(a.absolute, b.absolute)) &&
           (!em || litryn_quantity_rational_same(a.em, b.em));
}

/* The fields two paragraphs resolve to alike. */
static unsigned resolved_alike(const litryn_live_resolved *a, const litryn_live_resolved *b)
{
    const bool family = a->font_family_length == b->font_family_length &&
                        !memcmp(a->font_family, b->font_family, a->font_family_length);
    unsigned alike =
        (family ? FIELD(FAMILY) : 0) | (a->weight == b->weight ? FIELD(WEIGHT) : 0) |
        (litryn_quantity_rational_same(a->tracking, b->tracking) ? FIELD(TRACKING) : 0);
    for (unsigned f = LITRYN_LIVE_RESOLVED_SIZE; f < LITRYN_LIVE_RESOLVED_FIELDS; ++f)
    {
        alike |= lengths_same(a->lengths[f], b->lengths[f]) ? 1u << f : 0;
    }
    return alike & ~(a->has ^ b->has);
}

/* The context a paragraph's plain text stands in: its scope's, or the story's. The paragraph's own
 * record has its first text's, which a command may give more. */
static size_t paragraph_context(const litryn_evaluated_snapshot *view, size_t paragraph)
{
    size_t at = litryn_text_paragraph_get(&view->records, paragraph).context;
    litryn_typography_cursor contexts = {0};
    const litryn_typography_context *c =
        litryn_typography_context_in(view->contexts, &contexts, at);
    const size_t scope = c ? litryn_typography_scope(view->contexts, c, at) : 0;
    while (!scope && c && !litryn_live_text_encloses(view->contexts, &contexts, at))
    {
        const size_t parent = litryn_typography_parent(view->contexts, c, at);
        c = parent < at ? litryn_typography_context_in(view->contexts, &contexts, parent) : NULL;
        at = c ? parent : at;
    }
    return scope ? scope : at;
}

litryn_result litryn_live_paragraph_resolve(litryn_live_session *s, litryn_live_edit_target id,
                                            litryn_live_paragraph_values *out)
{
    if (!out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_live_paragraph_values){0};
    native_selection proof;
    TRY(litryn_live_selection_get(s, id, &proof));
    litryn_live_paragraphs_taken taken;
    TRY(litryn_live_paragraphs_taken_get(&proof, &taken));
    const litryn_typography_context *c = NULL;
    size_t before = SIZE_MAX;
    for (size_t i = taken.first; i <= taken.last; i = litryn_live_paragraphs_taken_next(&taken, i))
    {
        const size_t context = paragraph_context(&proof.view, i);
        ++out->paragraphs;
        if (context == before && c && !c->title_after)
        {
            continue; /* Paragraphs in one scope resolve alike, but for the last of a title. */
        }
        litryn_live_resolved next;
        c = context < proof.view.context_count ? litryn_evaluated_context(&proof.view, context)
                                               : NULL;
        before = context;
        TRY(paragraph_resolve(s, &proof, i, context, c, &next));
        out->shared = i == taken.first ? next : out->shared;
        const unsigned alike = resolved_alike(&out->shared, &next);
        out->differ |= (out->shared.has | next.has) & ~alike;
        out->shared.has &= ~out->differ;
    }
    const litryn_publishing_paragraph *const p = c->paragraph_defaults;
    out->box_painted = taken.first == taken.last && p->box && p->box->paint.paints;
    return LITRYN_OK;
}

/* What gives text its values --------------------------------------------------------------- */

/* The selected words that stand in one context, by where the first of them stands. */
typedef struct words_of
{
    size_t context, at;
} words_of;

/* What gives text a property: the context it is made for, and what a litryn_live_text_value says
 * of it. */
typedef struct value_supplier
{
    size_t context;
    bool nearer, own;
    litryn_authored_origin written;
    const char *fixed;
} value_supplier;

typedef struct values_reader
{
    litryn_allocator allocator;
    const litryn_evaluated_snapshot *view;
    const litryn_authored_result *authored; /* What it was evaluated from. */
    litryn_typography_cursor contexts;
    size_t paragraph;    /* The context the words' one paragraph is set in, SIZE_MAX for several. */
    bool notes;          /* The words are a note's; else no note's are among them. */
    litryn_vector words; /* words_of, each context once: */
    size_t counted;      /* after so many, blanks between pieces of code. */
} values_reader;

static const litryn_typography_context *context_at(values_reader *r, size_t at)
{
    return litryn_typography_context_in(r->view->contexts, &r->contexts, at);
}

/* Words being read. The blanks of a paragraph wait until it is: where its other words are all
 * code, they do not count for what each \\verb sets itself, as they do not in a change of that
 * (run_codes in src/edit_format.c). */
typedef struct words_reading
{
    bool *seen;           /* By context: whether it is among the words. */
    litryn_vector blanks; /* words_of */
    size_t from, end;     /* The paragraph's from there on, and where in the text it ends. */
    bool code, other;     /* What else was read of it. */
    bool aside;           /* It is a note's, and the words are not. */
} words_reading;

static litryn_result words_put(values_reader *r, words_reading *in, words_of words)
{
    if (in->seen[words.context])
    {
        return LITRYN_OK;
    }
    in->seen[words.context] = true;
    return litryn_vector_append(&r->words, &words, 1);
}

static litryn_result paragraph_end(values_reader *r, words_reading *in)
{
    for (size_t i = in->from; (in->other || !in->code) && i < in->blanks.length; ++i)
    {
        TRY(words_put(r, in, ((const words_of *)in->blanks.data)[i]));
    }
    in->from = in->blanks.length;
    in->code = in->other = false;
    return LITRYN_OK;
}

/* Whether text outside code is a space, a tab or one of a fixed width, or an object *maths. */
static litryn_result mapping_kind(const values_reader *r, const litryn_text_mapping *m, bool *blank,
                                  bool *maths)
{
    litryn_authored_node_info info;
    litryn_authored_text_fragment f;
    *blank =
        m->role == LITRYN_TEXT_ITEM_ORDINARY_SPACE || m->role == LITRYN_TEXT_ITEM_EXPLICIT_SPACE;
    if (*blank || m->owner.domain != LITRYN_FLOW_AUTHORED)
    {
        return LITRYN_OK;
    }
    TRY(litryn_authored_result_node(r->authored, m->text, &info));
    *maths = info.kind == LITRYN_AUTHORED_MATH;
    if (info.kind == LITRYN_AUTHORED_TEXT)
    {
        TRY(litryn_authored_result_text_fragment(r->authored, m->text, m->fragment_index, &f));
        *blank = f.kind == LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE;
    }
    return LITRYN_OK;
}

static litryn_result words_add(values_reader *r, words_reading *in, const litryn_text_mapping *m)
{
    const words_of words = {.context = m->context, .at = m->origin.start};
    const bool object =
        m->role == LITRYN_TEXT_ITEM_HARD_BREAK || m->role == LITRYN_TEXT_ITEM_OBJECT;
    const bool code = context_at(r, m->context)->literal == LITRYN_TYPOGRAPHY_LITERAL_CODE;
    bool blank = false;
    bool maths = false;
    if (m->logical_start >= in->end)
    {
        TRY(paragraph_end(r, in));
        litryn_text_cursor placed = {0};
        const size_t index =
            litryn_text_paragraph_holding(&r->view->records, m->logical_start, false);
        const litryn_text_paragraph p = litryn_text_paragraph_at(&r->view->records, &placed, index);
        in->end = p.logical_start + p.logical_length;
        in->aside = !r->notes && litryn_live_paragraph_noted(r->view, &placed, &r->contexts, index);
    }
    if (in->aside)
    {
        return LITRYN_OK;
    }
    /* Where it holds other words, or code, what it is makes no difference. */
    TRY(code || in->other ? LITRYN_OK : mapping_kind(r, m, &blank, &maths));
    in->code = in->code || (code && !object);
    in->other = in->other || maths || !(code || blank || object);
    return object  ? LITRYN_OK
           : blank ? litryn_vector_append(&in->blanks, &words, 1)
                   : words_put(r, in, words);
}

/* The evaluated words [from, until). */
static litryn_result words_read(values_reader *r, size_t from, size_t until)
{
    const size_t count = r->view->context_count;
    words_reading in = {0};
    TRY(litryn_vector_init(&in.blanks, r->allocator, sizeof(words_of), _Alignof(words_of)));
    TRY(litryn_allocate(r->allocator, count + 1, 1, (void **)&in.seen));
    memset(in.seen, 0, count + 1);
    litryn_live_text_walk walk = litryn_live_text_walk_start(r->view, from, until, false);
    litryn_text_mapping m;
    litryn_result result = LITRYN_OK;
    while (result == LITRYN_OK && litryn_live_text_walk_next(&walk, &m))
    {
        result = m.context < count ? words_add(r, &in, &m) : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    result = result == LITRYN_OK ? paragraph_end(r, &in) : result;
    r->counted = r->words.length;
    for (size_t i = 0; result == LITRYN_OK && i < in.blanks.length; ++i)
    {
        result = words_put(r, &in, ((const words_of *)in.blanks.data)[i]);
    }
    litryn_vector_destroy(&in.blanks);
    litryn_deallocate(r->allocator, in.seen, count + 1, 1);
    return result;
}

/* Whether the text of context `x` is no code, or a \\verb's that sets the property itself. */
static bool code_sets(values_reader *r, size_t x, litryn_typography_property field)
{
    const litryn_typography_context *c = context_at(r, x);
    bool sets = c->literal != LITRYN_TYPOGRAPHY_LITERAL_CODE;
    while (!sets && c->literal == LITRYN_TYPOGRAPHY_LITERAL_CODE)
    {
        sets = litryn_live_text_record(c, field)->route == LITRYN_TYPOGRAPHY_LOCAL;
        x = litryn_typography_parent(r->view->contexts, c, x);
        c = context_at(r, x);
    }
    return sets;
}

/* How many of the words count for a property: all, or, where each \\verb among them sets it
 * itself, those before the blanks between these. */
static size_t words_count(values_reader *r, litryn_presentation_property property)
{
    const words_of *const words = r->words.data;
    const litryn_typography_property field = litryn_typography_typography_property(property);
    bool own = r->counted < r->words.length;
    for (size_t i = 0; own && i < r->counted; ++i)
    {
        /* Its families may lead those round it, which it then sets no others over. */
        own = property == LITRYN_PRESENTATION_FAMILY || code_sets(r, words[i].context, field);
    }
    return own ? r->counted : r->words.length;
}

/* The value a mark gives itself, NULL for another contribution. */
static const char *mark_value(const litryn_typography_provenance *p,
                              const litryn_typography_values *v)
{
    switch (p->contribution)
    {
        case LITRYN_TYPOGRAPHY_STRONG_CONTRIBUTION:
            return "700";
        case LITRYN_TYPOGRAPHY_EMPHASIS_CONTRIBUTION:
            return v->style == LITRYN_TYPOGRAPHY_ITALIC ? "true" : "false";
        case LITRYN_TYPOGRAPHY_STRIKE_CONTRIBUTION:
        case LITRYN_TYPOGRAPHY_UNDERLINE_CONTRIBUTION:
            return "true";
        default:
            return NULL;
    }
}

/* Whether a command written round the words at `at` gives them what stands in context `x`: it has
 * the value at `value` itself, or, with none, is a mark. */
static litryn_result written_round(values_reader *r, size_t x, size_t at,
                                   const litryn_authored_origin *value, bool *out)
{
    *out = false;
    while (!value->source_entry)
    {
        const litryn_typography_context *const c = context_at(r, x);
        if (!c || litryn_live_text_encloses(r->view->contexts, &r->contexts, x))
        {
            break;
        }
        if (c->identity.domain == LITRYN_FLOW_AUTHORED)
        {
            litryn_authored_origin whole;
            TRY(litryn_edit_node_whole(r->authored, c->owner, &whole));
            const size_t end = whole.start + whole.length;
            *out = !whole.source_entry && whole.start <= at && at < end &&
                   (!value->length || (whole.start <= value->start && value->start < end));
        }
        const size_t parent = litryn_typography_parent(r->view->contexts, c, x);
        if (*out || !value->length || parent >= x)
        {
            break;
        }
        x = parent;
    }
    return LITRYN_OK;
}

/* Whether context `x` is one the words' paragraph is set in, or for several the whole text. */
static bool paragraph_in(values_reader *r, size_t x)
{
    const litryn_typography_store *const store = r->view->contexts;
    if (litryn_live_text_encloses(store, &r->contexts, x))
    {
        return true;
    }
    size_t at = r->paragraph;
    while (at != SIZE_MAX && at > x)
    {
        const litryn_typography_context *const c = context_at(r, at);
        const size_t parent = c ? litryn_typography_parent(store, c, at) : SIZE_MAX;
        at = parent < at ? parent : SIZE_MAX;
    }
    return at == x;
}

static litryn_result supplier_get(values_reader *r, words_of words,
                                  litryn_typography_property field, value_supplier *out)
{
    const litryn_typography_store *const store = r->view->contexts;
    size_t x = words.context;
    const litryn_typography_context *c = context_at(r, x);
    const litryn_typography_provenance *p = c ? litryn_live_text_record(c, field) : NULL;
    while (c && p->route == LITRYN_TYPOGRAPHY_INHERITED)
    {
        const size_t parent = litryn_typography_parent(store, c, x);
        c = parent < x ? context_at(r, parent) : NULL;
        p = c ? litryn_live_text_record(c, field) : NULL;
        x = parent;
    }
    if (!c)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (value_supplier){.context = x};
    if (p->route != LITRYN_TYPOGRAPHY_LOCAL ||
        p->contribution == LITRYN_TYPOGRAPHY_DOCUMENT_CONTRIBUTION || paragraph_in(r, x))
    {
        return LITRYN_OK;
    }
    out->nearer = true;
    out->fixed = mark_value(p, c->values);
    TRY(out->fixed || !p->has_origin
            ? LITRYN_OK
            : litryn_edit_node_whole(r->authored, p->value, &out->written));
    return out->fixed || out->written.length
               ? written_round(r, x, words.at, &out->written, &out->own)
               : LITRYN_OK;
}

/* What gives the first `count` words a property they have alike. */
static litryn_result value_read(values_reader *r, litryn_presentation_property property,
                                size_t count, litryn_live_text_value *out)
{
    const words_of *const words = r->words.data;
    const litryn_typography_property field = litryn_typography_typography_property(property);
    value_supplier told;
    size_t from = SIZE_MAX; /* What those read take it over from, nothing nearer giving it. */
    TRY(supplier_get(r, words[0], field, &told));
    *out = (litryn_live_text_value){.nearer = told.nearer, .own = told.own};
    for (size_t i = 1; i < count; ++i)
    {
        value_supplier next;
        const litryn_typography_context *const c = context_at(r, words[i].context);
        const bool inherits =
            c && litryn_live_text_record(c, field)->route == LITRYN_TYPOGRAPHY_INHERITED;
        const size_t parent =
            inherits ? litryn_typography_parent(r->view->contexts, c, words[i].context) : SIZE_MAX;
        if (inherits && parent == from)
        {
            continue; /* As the items of one list do. */
        }
        TRY(supplier_get(r, words[i], field, &next));
        from = next.nearer ? SIZE_MAX : parent;
        if (next.context != told.context)
        {
            out->several = true;
            out->nearer = out->nearer || next.nearer;
            out->own = out->own && next.own;
            told = told.fixed || told.written.length ? told : next;
        }
    }
    out->written = told.written;
    out->fixed = told.fixed;
    return LITRYN_OK;
}

/* The text properties a field shows what words resolve to of. */
static const struct
{
    litryn_presentation_property property;
    unsigned field;
} resolved_properties[] = {{LITRYN_PRESENTATION_FAMILY, FIELD(FAMILY)},
                           {LITRYN_PRESENTATION_STRONG, FIELD(WEIGHT)},
                           {LITRYN_PRESENTATION_TRACKING, FIELD(TRACKING)},
                           {LITRYN_PRESENTATION_SIZE, FIELD(SIZE)},
                           {LITRYN_PRESENTATION_BASELINE_SHIFT, FIELD(SHIFT)}};

static litryn_result values_read(values_reader *r, litryn_live_text_values *out)
{
    if (!r->words.length)
    {
        return LITRYN_OK;
    }
    const words_of *const words = r->words.data;
    const litryn_typography_context *c = context_at(r, words[0].context);
    TRY(text_resolve(r->view, c, &out->resolved));
    const litryn_typography_values *const first = c->values;
    const litryn_typography_values *last = first;
    size_t counts[LITRYN_PRESENTATION_PROPERTY_COUNT];
    for (size_t p = 0; p < LITRYN_PRESENTATION_PROPERTY_COUNT; ++p)
    {
        counts[p] = words_count(r, (litryn_presentation_property)p);
    }
    for (size_t i = 1; i < r->words.length; ++i)
    {
        c = context_at(r, words[i].context);
        if (!c)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        for (size_t p = 0; c->values != last && p < LITRYN_PRESENTATION_PROPERTY_COUNT; ++p)
        {
            out->of[p].mixed =
                out->of[p].mixed ||
                (i < counts[p] &&
                 !litryn_typography_value_same(
                     r->view->contexts, first, c->values,
                     litryn_typography_typography_property((litryn_presentation_property)p)));
        }
        last = c->values;
    }
    for (size_t p = 0; p < LITRYN_PRESENTATION_PROPERTY_COUNT; ++p)
    {
        TRY(out->of[p].mixed
                ? LITRYN_OK
                : value_read(r, (litryn_presentation_property)p, counts[p], &out->of[p]));
    }
    for (size_t i = 0; i < sizeof(resolved_properties) / sizeof(*resolved_properties); ++i)
    {
        out->resolved.has &=
            out->of[resolved_properties[i].property].mixed ? ~resolved_properties[i].field : ~0u;
    }
    out->known = true;
    return LITRYN_OK;
}

/* Text typed at a caret ------------------------------------------------------------------- */

/* The marks a text property is, a set of `1u << litryn_authored_wrapper_kind`. */
static unsigned marks_of(litryn_presentation_property property)
{
    switch (property)
    {
        case LITRYN_PRESENTATION_STRONG:
            return 1u << LITRYN_AUTHORED_WRAPPER_STRONG;
        case LITRYN_PRESENTATION_EMPHASIS:
            return 1u << LITRYN_AUTHORED_WRAPPER_EMPHASIS;
        case LITRYN_PRESENTATION_STRIKE:
            return 1u << LITRYN_AUTHORED_WRAPPER_STRIKE;
        case LITRYN_PRESENTATION_UNDERLINE:
            return 1u << LITRYN_AUTHORED_WRAPPER_UNDERLINE;
        default:
            return 0;
    }
}

/* Superscript and subscript, one of which text is at most. */
#define SCRIPTS \
    (1u << LITRYN_AUTHORED_WRAPPER_SUPERSCRIPT | 1u << LITRYN_AUTHORED_WRAPPER_SUBSCRIPT)

static unsigned marks_shown(const litryn_typography_values *values)
{
    unsigned marks = 0;
    for (unsigned k = 0; k <= LITRYN_AUTHORED_WRAPPER_UNDERLINE; ++k)
    {
        marks |= litryn_live_mark_shown(values, (litryn_authored_wrapper_kind)k) ? 1u << k : 0;
    }
    return marks;
}

/* What the text of context `at` shows, typed at the source's byte `place`. */
static litryn_result caret_values(values_reader *r, size_t at, size_t place,
                                  litryn_live_text_values *out)
{
    const words_of words = {.context = at, .at = place};
    litryn_vector_clear(&r->words);
    TRY(litryn_vector_append(&r->words, &words, 1));
    r->counted = 1;
    TRY(values_read(r, out));
    out->caret = true;
    out->marks = marks_shown(context_at(r, at)->values);
    return LITRYN_OK;
}

/* The commands round a typed letter from the first that is new or changed on, as one text of the
 * document's: they give the letter what they would round it in the source, by what a command takes
 * of the text it stands in (block_opening). */
typedef struct chosen_text
{
    litryn_spelling bytes;
    size_t start;       /* Where they start in it. */
    size_t from, until; /* They stand there in the trial's text: the rounds they are. */
    size_t context;     /* The context they stand in. */
} chosen_text;

/* A block whose text is as that of context `c` in all a command in it takes over changed: the size
 * a relative one is of, the slant \\emph turns, and the families and features code adds its own
 * to. */
static litryn_result block_opening(const litryn_evaluated_snapshot *view,
                                   const litryn_typography_context *c, litryn_spelling *out)
{
    const litryn_typography_values *const v = c->values;
    const unsigned char *const features = litryn_typography_text_in(view->contexts, v->features);
    char size[64];
    TRY(litryn_form_length(size, sizeof(size), v->font_size, LITRYN_PUBLISHING_UNIT_DERIVED,
                           LITRYN_PUBLISHING_UNIT_DERIVED));
    TRY(litryn_spelling_add(out, "\\block(font-size: "));
    TRY(litryn_spelling_add(out, size));
    TRY(litryn_spelling_add(out, v->style == LITRYN_TYPOGRAPHY_ITALIC ? ", italic: true"
                                                                      : ", italic: false"));
    TRY(litryn_spelling_add(out, ", font-family: "));
    TRY(litryn_publishing_property_spelling(
        (litryn_publishing_property_change){
            .field = LITRYN_PRESENTATION_FAMILY,
            .text = litryn_typography_text_in(view->contexts, v->font_family),
            .length = v->font_family.length},
        out));
    for (size_t at = 0; at < v->features.length; at += LITRYN_PRESENTATION_FEATURE_BYTES)
    {
        /* A sign and the tag, a tag turned on written without its sign. */
        const size_t sign = features[at] == '+' ? 1 : 0;
        TRY(litryn_spelling_add(out, at ? "\", \"" : ", features: [\""));
        TRY(litryn_spelling_append(out, features + at + sign,
                                   LITRYN_PRESENTATION_FEATURE_BYTES - sign));
    }
    return litryn_spelling_add(out, v->features.length ? "\"]){" : "){");
}

static litryn_result chosen_text_make(const litryn_live_typed_trial *t,
                                      const litryn_evaluated_snapshot *view, chosen_text *out)
{
    const litryn_live_typed_round *const rounds = t->rounds.data;
    out->until = t->rounds.length;
    out->from = 0;
    while (out->from < out->until && rounds[out->from].context != SIZE_MAX)
    {
        ++out->from;
    }
    /* An item, a row or a cell that is changed stands in its list or table. */
    const bool changed = out->from < out->until;
    while (changed && out->from && rounds[out->from - 1].part)
    {
        --out->from;
    }
    out->context = out->from ? rounds[out->from - 1].context : t->context;
    const litryn_typography_context *const c = litryn_evaluated_context(view, out->context);
    if (!changed || !c || !c->values)
    {
        return c && c->values ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(block_opening(view, c, &out->bytes));
    out->start = out->bytes.length;
    const litryn_live_typed_round *const first = &rounds[out->from];
    TRY(litryn_spelling_append(&out->bytes, (const unsigned char *)t->text.data + first->start,
                               first->end - first->start));
    return litryn_spelling_add(&out->bytes, "}");
}

/* The context the letter at `at` of a trial's source stands in, and in *paragraph the one its
 * paragraph is set in; SIZE_MAX where no text shows it. */
static size_t letter_context(const litryn_evaluated_snapshot *view, size_t at, size_t *paragraph)
{
    litryn_live_text_walk walk = litryn_live_text_walk_start(view, 0, view->text_length, false);
    *paragraph = SIZE_MAX;
    for (litryn_text_mapping m; litryn_live_text_walk_next(&walk, &m);)
    {
        if (m.role == LITRYN_TEXT_ITEM_TEXT && m.origin.start <= at &&
            at < m.origin.start + m.origin.length)
        {
            const size_t of = litryn_text_paragraph_holding(&view->records, m.logical_start, false);
            *paragraph = of < view->paragraph_count ? paragraph_context(view, of) : SIZE_MAX;
            return m.context;
        }
    }
    return SIZE_MAX;
}

/* A value of a trial's source as the reading keeps it. */
static litryn_result value_keep(const litryn_trial_shown *shown, const values_reader *r,
                                const litryn_authored_origin *written, litryn_live_text_values *out,
                                litryn_live_text_value *value)
{
    char *kept;
    if (!written->length)
    {
        return LITRYN_OK;
    }
    TRY(litryn_held_text_make(&out->text, written->length, &kept));
    TRY(litryn_authored_result_copy_origin(r->authored, written,
                                           (litryn_source_id){LITRYN_SOURCE_TRIAL_ID},
                                           shown->trial.source, kept));
    value->chosen = kept;
    value->chosen_length = written->length;
    return LITRYN_OK;
}

/* What text resolves to for one field, taken over where a chosen format gives it. */
static litryn_result resolved_take(const litryn_live_resolved *from, unsigned field,
                                   litryn_live_text_values *out)
{
    litryn_live_resolved *const to = &out->resolved;
    for (unsigned f = LITRYN_LIVE_RESOLVED_SIZE; f < LITRYN_LIVE_RESOLVED_FIELDS; ++f)
    {
        to->lengths[f] = field & (1u << f) ? from->lengths[f] : to->lengths[f];
    }
    to->weight = field & FIELD(WEIGHT) ? from->weight : to->weight;
    to->tracking = field & FIELD(TRACKING) ? from->tracking : to->tracking;
    if (field & FIELD(FAMILY))
    {
        const char *kept;
        TRY(litryn_held_text_hold(&out->text, from->font_family, from->font_family_length, &kept));
        to->font_family = (const unsigned char *)kept;
        to->font_family_length = from->font_family_length;
    }
    return LITRYN_OK;
}

/* What the chosen commands give the letter at `at` of the trial's source, whose first stands at
 * `first` there, over what the text round them has. */
static litryn_result chosen_values(litryn_live_session *s, const litryn_trial_shown *shown,
                                   size_t first, size_t at, litryn_live_text_values *out,
                                   bool *told)
{
    litryn_evaluated_snapshot view;
    TRY(litryn_evaluated_get(shown->shown.view, &view));
    size_t paragraph;
    const words_of letter = {.context = letter_context(&view, at, &paragraph), .at = at};
    values_reader r = {.allocator = s->allocator,
                       .view = &view,
                       .authored = litryn_source_trial_authored(&shown->trial),
                       .paragraph = paragraph};
    const litryn_typography_context *c =
        letter.context == SIZE_MAX ? NULL : context_at(&r, letter.context);
    *told = c != NULL;
    if (!c)
    {
        return LITRYN_OK;
    }
    litryn_live_resolved resolved;
    TRY(text_resolve(&view, c, &resolved));
    const unsigned marks = marks_shown(c->values);
    unsigned given_marks = marks & SCRIPTS ? SCRIPTS : 0; /* Of a script no context is told. */
    for (unsigned p = 0; p < LITRYN_PRESENTATION_PROPERTY_COUNT; ++p)
    {
        const litryn_presentation_property property = (litryn_presentation_property)p;
        value_supplier given;
        TRY(supplier_get(&r, letter, litryn_typography_typography_property(property), &given));
        c = context_at(&r, given.context);
        litryn_authored_origin whole = {0};
        TRY(c->identity.domain == LITRYN_FLOW_AUTHORED
                ? litryn_edit_node_whole(r.authored, c->owner, &whole)
                : LITRYN_OK);
        if (whole.source_entry || whole.start < first)
        {
            continue;
        }
        given_marks |= marks_of(property);
        out->of[p] = (litryn_live_text_value){
            .nearer = given.nearer, .own = given.own, .fixed = given.fixed};
        TRY(value_keep(shown, &r, &given.written, out, &out->of[p]));
        for (size_t i = 0; i < sizeof(resolved_properties) / sizeof(*resolved_properties); ++i)
        {
            TRY(resolved_properties[i].property == property
                    ? resolved_take(&resolved, resolved_properties[i].field, out)
                    : LITRYN_OK);
        }
    }
    out->marks = (out->marks & ~given_marks) | (marks & given_marks);
    return LITRYN_OK;
}

/* The formats chosen as they were chosen, over what the text at the caret has, where they cannot
 * be read as a text. */
static litryn_result chosen_named(litryn_live_session *s, litryn_live_text_values *out)
{
    for (size_t c = 0; c < s->typing_count; ++c)
    {
        const litryn_live_typing_format *const f = &s->typing[c];
        size_t p = 0;
        for (const char *name;
             f->property && (name = litryn_property_name(LITRYN_PROPERTY_TEXT, p)); ++p)
        {
            if (strcmp(name, f->property) != 0)
            {
                continue;
            }
            out->of[p] = (litryn_live_text_value){
                .nearer = f->length != 0, .own = f->length != 0, .chosen_length = f->length};
            TRY(f->length
                    ? litryn_held_text_hold(&out->text, f->value, f->length, &out->of[p].chosen)
                    : LITRYN_OK);
            for (size_t i = 0; i < sizeof(resolved_properties) / sizeof(*resolved_properties); ++i)
            {
                out->resolved.has &= (size_t)resolved_properties[i].property == p
                                         ? ~resolved_properties[i].field
                                         : ~0u;
            }
        }
        const unsigned bit = f->property ? 0 : 1u << f->mark;
        out->marks &= ~(bit & SCRIPTS ? SCRIPTS : bit);
        out->marks |= f->on ? bit : 0;
    }
    return LITRYN_OK;
}

/* The first problem found in the opening of a chosen command: its code, or why it is refused. */
static bool problem_met(const litryn_live_typed_trial *t, const chosen_text *text,
                        const litryn_vector *problems, bool read, litryn_live_text_values *out)
{
    const litryn_trial_problem *const met = problems->data;
    const litryn_live_typed_round *const rounds = t->rounds.data;
    for (size_t i = 0; i < problems->length; ++i)
    {
        bool in = !read;
        for (size_t k = text->from; !in && k < text->until; ++k)
        {
            const size_t start = text->start + (rounds[k].start - rounds[text->from].start);
            in = start <= met[i].start &&
                 met[i].start < start + (rounds[k].open_end - rounds[k].start);
        }
        if (in)
        {
            out->problem = met[i].code;
            out->refused = met[i].code ? 0 : LITRYN_AUTHORED_EDIT_UNSUPPORTED_REPLACEMENT;
            return true;
        }
    }
    return false;
}

/* What text typed at the caret shows with the formats chosen for it, or with those a deletion just
 * took away there: the letter is typed and not written, and the commands round it that the source
 * has not are evaluated alone. */
static litryn_result typed_values(litryn_live_session *s, litryn_live_edit_target id,
                                  const native_selection *caret, values_reader *here,
                                  litryn_live_text_values *out)
{
    litryn_live_typed_trial t;
    chosen_text text = {0};
    litryn_vector problems = {0};
    litryn_trial_shown shown = {0};
    litryn_result r = litryn_live_typed_try(s, id, &t);
    out->refused = r != LITRYN_OK || (!t.planned && !s->typing_count) ? 0
                   : t.planned ? (unsigned)t.refused
                               : LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
    const bool goes_on = r == LITRYN_OK && t.planned && !out->refused;
    r = goes_on ? litryn_held_text_hold(&out->text, t.changes.data, t.changes.length, &out->changes)
                : r;
    out->formats = goes_on ? t.changes.length : 0;
    litryn_spelling_init(&text.bytes, s->allocator);
    r = r == LITRYN_OK ? litryn_vector_init(&problems, s->allocator, sizeof(litryn_trial_problem),
                                            _Alignof(litryn_trial_problem))
                       : r;
    r = r == LITRYN_OK && goes_on ? chosen_text_make(&t, here->view, &text) : r;
    r = r == LITRYN_OK && goes_on ? caret_values(here, text.context, caret->source.start, out) : r;
    if (r == LITRYN_OK && text.bytes.length)
    {
        const litryn_live_typed_round *const rounds = t.rounds.data;
        bool told = false;
        r = litryn_source_trial_show(s, text.bytes.bytes, text.bytes.length, &problems, &shown);
        const size_t first = shown.at + text.start;
        const bool met = r == LITRYN_OK && shown.trial.ready &&
                         problem_met(&t, &text, &problems, shown.shown.view != NULL, out);
        r = r == LITRYN_OK && !met && shown.shown.view
                ? chosen_values(s, &shown, first, first + (t.at - rounds[text.from].start), out,
                                &told)
                : r;
        r = r == LITRYN_OK && !met && !told ? chosen_named(s, out) : r;
        out->known = out->known && !met;
    }
    litryn_trial_shown_destroy(&shown);
    litryn_vector_destroy(&problems);
    litryn_spelling_destroy(&text.bytes);
    litryn_live_typed_trial_destroy(&t);
    return r;
}

litryn_result litryn_live_text_values_get(litryn_live_session *s, litryn_live_edit_target id,
                                          litryn_live_text_values *out)
{
    if (!s || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_live_text_values){0};
    litryn_held_text_init(&out->text, s->allocator);
    native_selection proof;
    TRY(litryn_live_selection_get(s, id, &proof));
    litryn_live_paragraphs_taken taken;
    const bool caret = id.anchor == id.focus;
    const bool chosen = caret && (s->typing_count || litryn_live_kept_applies(s, &proof));
    if (litryn_live_paragraphs_taken_get(&proof, &taken) != LITRYN_OK ||
        (!caret && !proof.logical_length))
    {
        return LITRYN_OK;
    }
    out->empty =
        caret && !litryn_text_paragraph_get(&proof.view.records, taken.first).logical_length;
    values_reader r = {.allocator = s->allocator,
                       .view = &proof.view,
                       .authored = document_authored(s),
                       .paragraph = taken.first == taken.last
                                        ? paragraph_context(&proof.view, taken.first)
                                        : SIZE_MAX,
                       .notes = taken.notes};
    TRY(litryn_vector_init(&r.words, s->allocator, sizeof(words_of), _Alignof(words_of)));
    size_t context = 0;
    litryn_result result = LITRYN_OK;
    if (chosen)
    {
        result = typed_values(s, id, &proof, &r, out);
    }
    else if (caret)
    {
        result = litryn_live_caret_context(&proof, &context);
        result = result == LITRYN_OK ? caret_values(&r, context, proof.source.start, out) : result;
    }
    else
    {
        result = words_read(&r, proof.logical, proof.logical + proof.logical_length);
        result = result == LITRYN_OK ? values_read(&r, out) : result;
    }
    litryn_vector_destroy(&r.words);
    return result;
}

void litryn_live_text_values_destroy(litryn_live_text_values *v)
{
    litryn_held_text_destroy(&v->text);
}
