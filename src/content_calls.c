#include "content_calls.h"
#include <string.h>

#define TRY(expr) \
    do \
    { \
        const litryn_result s_ = (expr); \
        if (s_ != LITRYN_OK) \
            return s_; \
    } while (0)

/* None, as nodes hold a number: as far before their first as none can be. */
#define NO_NUMBER (SIZE_MAX / 2 + 1)

size_t litryn_content_called_number(size_t number, size_t first, bool *bound)
{
    if (number == SIZE_MAX)
    {
        return NO_NUMBER;
    }
    *bound |= number < first;
    return number - first; /* Modular: exact either way. */
}

size_t litryn_content_called_number_at(size_t held, size_t first)
{
    return held == NO_NUMBER ? SIZE_MAX : first + held;
}

/* An origin in the document's own bytes moved by `by`, modular; one in an included file stays. */
static void origin_move(litryn_authored_origin *o, size_t by)
{
    o->start += o->source_entry ? 0 : by;
}

static void call_move(litryn_content_call *x, size_t by)
{
    origin_move(&x->whole, by);
    origin_move(&x->name, by);
    origin_move(&x->header, by);
}

static void field_move(litryn_content_field *f, size_t by)
{
    if (f->input.has_supplier)
    {
        origin_move(&f->input.origin, by);
        origin_move(&f->input.value_origin, by);
    }
}

/* The nodes a reader in order goes on to: those of the chunk beside that of the last read, the
 * cursor brought to it; false where they do not hold number `i` of a kind. */
static bool next_holds(const litryn_text_sequence *s, litryn_content_cursor *c,
                       litryn_text_called what, size_t i)
{
    const litryn_text_cursor *at = &c->chunk;
    if (!c->nodes || c->of != s || at->at.of != s || at->at.index + 1 >= at->end ||
        litryn_text_cursor_entry(at)->nodes != c->nodes || at->at.base.called != c->base.called)
    {
        return false;
    }
    const litryn_text_nodes *next = litryn_text_cursor_entry(at)[1].nodes;
    if (!next || i - c->before[what] - c->nodes->called[what] >= next->called[what])
    {
        return false;
    }
    for (size_t k = 0; k < LITRYN_TEXT_CALLED; ++k)
    {
        c->before[k] += c->nodes->called[k];
    }
    litryn_text_cursor_step(&c->chunk);
    c->nodes = next;
    return true;
}

/* What the nodes holding number `i` of a kind hold, the cursor brought to them. */
static const litryn_content_called *holding(const litryn_text_sequence *s, litryn_content_cursor *c,
                                            litryn_text_called what, size_t i)
{
    if (!c->nodes || c->of != s || i - c->before[what] >= c->nodes->called[what])
    {
        c->nodes = next_holds(s, c, what, i)
                       ? c->nodes
                       : litryn_text_sequence_caller(s, &c->chunk, what, i, c->before);
        c->base = c->chunk.at.base;
        c->of = s;
    }
    return c->nodes->others;
}

/* What the positions of the nodes a cursor is at count from. */
static size_t position_of(const litryn_content_cursor *c)
{
    return c->base.source + c->nodes->position;
}

litryn_content_call litryn_content_call_at(const litryn_text_sequence *s, litryn_content_cursor *c,
                                           size_t i)
{
    const litryn_content_called *held = holding(s, c, LITRYN_TEXT_CALLS, i);
    litryn_content_call x = held->calls[i - c->before[LITRYN_TEXT_CALLS]];
    x.identity = (litryn_u64)i + 1;
    x.first_field += c->before[LITRYN_TEXT_FIELDS];
    call_move(&x, position_of(c));
    return x;
}

size_t litryn_content_problem_at(const litryn_text_sequence *s, litryn_content_cursor *c, size_t i)
{
    const litryn_content_called *held = holding(s, c, LITRYN_TEXT_PROBLEMS, i);
    size_t before = i - c->before[LITRYN_TEXT_PROBLEMS]; /* So many of theirs come before it. */
    size_t k = 0;
    for (; !held->calls[k].problem || before; ++k)
    {
        before -= held->calls[k].problem;
    }
    return c->before[LITRYN_TEXT_CALLS] + k;
}

static bool content_value(const litryn_command_input *input)
{
    return input->value.type == LITRYN_COMMAND_CONTENT && input->presence != LITRYN_COMMAND_ABSENT;
}

litryn_content_field litryn_content_field_at(const litryn_text_sequence *s,
                                             litryn_content_cursor *c, size_t i)
{
    const litryn_content_called *held = holding(s, c, LITRYN_TEXT_FIELDS, i);
    litryn_content_field x = held->fields[i - c->before[LITRYN_TEXT_FIELDS]];
    x.call += c->before[LITRYN_TEXT_CALLS];
    if (content_value(&x.input))
    {
        x.input.value.as.content.identity = (litryn_u64)x.call + 1;
    }
    field_move(&x, position_of(c));
    return x;
}

litryn_content_component litryn_content_component_at(const litryn_text_sequence *s,
                                                     litryn_content_cursor *c, size_t i)
{
    const litryn_content_called *held = holding(s, c, LITRYN_TEXT_COMPONENTS, i);
    const size_t first = c->before[LITRYN_TEXT_COMPONENTS];
    litryn_content_component x = held->components[i - first];
    x.call += c->before[LITRYN_TEXT_CALLS]; /* Modular: exact either way. */
    x.occurrence += c->base.occurrence;
    x.parent = litryn_content_called_number_at(x.parent, first);
    x.end += first;
    return x;
}

litryn_content_issue litryn_content_issue_at(const litryn_text_sequence *s,
                                             litryn_content_cursor *c, size_t i)
{
    const litryn_content_called *held = holding(s, c, LITRYN_TEXT_ISSUES, i);
    litryn_content_issue x = held->issues[i - c->before[LITRYN_TEXT_ISSUES]];
    origin_move(&x.origin, position_of(c));
    return x;
}

litryn_content_forwarded litryn_content_forward_at(const litryn_text_sequence *s,
                                                   litryn_content_cursor *c, size_t i)
{
    const litryn_content_called *held = holding(s, c, LITRYN_TEXT_FORWARDS, i);
    litryn_content_forwarded x = held->forwards[i - c->before[LITRYN_TEXT_FORWARDS]];
    const size_t input = x.field;
    /* Modular: exact either way. */
    x.occurrence += c->base.occurrence;
    x.component += c->before[LITRYN_TEXT_COMPONENTS];
    x.call += c->before[LITRYN_TEXT_CALLS];
    x.field += c->before[LITRYN_TEXT_FIELDS];
    if (input < c->nodes->called[LITRYN_TEXT_FIELDS])
    {
        x.repeated = held->fields[input].appearances != 1;
    }
    else
    {
        litryn_content_cursor other = {0}; /* The nodes its call was met with. */
        x.repeated = litryn_content_field_at(s, &other, x.field).appearances != 1;
    }
    return x;
}

static bool same_origin(litryn_authored_origin a, litryn_authored_origin b)
{
    return a.source_entry == b.source_entry && a.start == b.start && a.length == b.length &&
           a.role == b.role && a.occurrence == b.occurrence;
}

static bool same_bytes(litryn_command_bytes a, litryn_command_bytes b)
{
    return a.length == b.length && (!a.length || !memcmp(a.data, b.data, a.length));
}

static bool same_quantity(litryn_quantity a, litryn_quantity b)
{
    return a.kind == b.kind && (a.kind == LITRYN_QUANTITY_LENGTH
                                    ? litryn_quantity_length_same(a.as.length, b.as.length)
                                    : litryn_quantity_rational_same(a.as.scalar, b.as.scalar));
}

static bool same_value(const litryn_command_value *a, const litryn_command_value *b)
{
    if (a->type != b->type || a->rgb != b->rgb)
    {
        return false;
    }
    if (litryn_command_type_bytes(a->type))
    {
        return same_bytes(a->as.string, b->as.string);
    }
    const litryn_content_reference *x = &a->as.content;
    const litryn_content_reference *y = &b->as.content;
    return a->type == LITRYN_COMMAND_BOOLEAN ? a->as.boolean == b->as.boolean
           : a->type == LITRYN_COMMAND_CONTENT
               ? x->input_ordinal == y->input_ordinal && x->identity == y->identity &&
                     x->version == y->version &&
                     litryn_authored_handle_equal(x->content, y->content)
               : same_quantity(a->as.quantity, b->as.quantity);
}

static bool same_call(const litryn_content_call *a, const litryn_content_call *b)
{
    return a->identity == b->identity && a->library == b->library && a->problem == b->problem &&
           a->ordinal == b->ordinal && a->first_field == b->first_field &&
           a->field_count == b->field_count && a->appearances == b->appearances &&
           same_bytes(a->definition, b->definition) &&
           litryn_authored_handle_equal(a->invocation, b->invocation) &&
           same_origin(a->whole, b->whole) && same_origin(a->name, b->name) &&
           same_origin(a->header, b->header);
}

static bool same_input(const litryn_command_input *a, const litryn_command_input *b)
{
    return a->presence == b->presence && a->has_supplier == b->has_supplier &&
           a->source_ordinal == b->source_ordinal &&
           (a->presence == LITRYN_COMMAND_ABSENT || same_value(&a->value, &b->value)) &&
           (!a->has_supplier ||
            (litryn_authored_handle_equal(a->supplier, b->supplier) &&
             litryn_authored_handle_equal(a->authored_value, b->authored_value) &&
             same_origin(a->origin, b->origin) && same_origin(a->value_origin, b->value_origin)));
}

static bool same_field(const litryn_content_field *a, const litryn_content_field *b)
{
    return a->type == b->type && a->ordered == b->ordered && a->has_default == b->has_default &&
           a->call == b->call && a->appearances == b->appearances && same_bytes(a->name, b->name) &&
           same_input(&a->input, &b->input) &&
           (!a->has_default || same_value(&a->default_value, &b->default_value));
}

static bool same_component(const litryn_content_component *a, const litryn_content_component *b)
{
    return a->call == b->call && a->occurrence == b->occurrence && a->parent == b->parent &&
           a->end == b->end;
}

static bool same_forward(const litryn_content_forwarded *a, const litryn_content_forwarded *b)
{
    return a->occurrence == b->occurrence && a->component == b->component && a->call == b->call &&
           a->field == b->field && a->repeated == b->repeated &&
           litryn_authored_handle_equal(a->content, b->content);
}

static bool same_issue(const litryn_content_issue *a, const litryn_content_issue *b)
{
    return a->kind == b->kind && a->code == b->code && same_origin(a->origin, b->origin) &&
           !strcmp(a->label, b->label);
}

bool litryn_content_calls_equal(const litryn_text_sequence *a, const litryn_text_sequence *b)
{
    for (int k = 0; k < LITRYN_TEXT_CALLED; ++k)
    {
        if (litryn_text_sequence_called(a, (litryn_text_called)k) !=
            litryn_text_sequence_called(b, (litryn_text_called)k))
        {
            return false;
        }
    }
    litryn_content_cursor at = {0};
    litryn_content_cursor bt = {0};
    bool same = true;
    for (size_t i = 0; same && i < litryn_text_sequence_called(a, LITRYN_TEXT_CALLS); ++i)
    {
        const litryn_content_call x = litryn_content_call_at(a, &at, i);
        const litryn_content_call y = litryn_content_call_at(b, &bt, i);
        same = same_call(&x, &y);
    }
    for (size_t i = 0; same && i < litryn_text_sequence_called(a, LITRYN_TEXT_FIELDS); ++i)
    {
        const litryn_content_field x = litryn_content_field_at(a, &at, i);
        const litryn_content_field y = litryn_content_field_at(b, &bt, i);
        same = same_field(&x, &y);
    }
    for (size_t i = 0; same && i < litryn_text_sequence_called(a, LITRYN_TEXT_COMPONENTS); ++i)
    {
        const litryn_content_component x = litryn_content_component_at(a, &at, i);
        const litryn_content_component y = litryn_content_component_at(b, &bt, i);
        same = same_component(&x, &y);
    }
    for (size_t i = 0; same && i < litryn_text_sequence_called(a, LITRYN_TEXT_FORWARDS); ++i)
    {
        const litryn_content_forwarded x = litryn_content_forward_at(a, &at, i);
        const litryn_content_forwarded y = litryn_content_forward_at(b, &bt, i);
        same = same_forward(&x, &y);
    }
    for (size_t i = 0; same && i < litryn_text_sequence_called(a, LITRYN_TEXT_ISSUES); ++i)
    {
        const litryn_content_issue x = litryn_content_issue_at(a, &at, i);
        const litryn_content_issue y = litryn_content_issue_at(b, &bt, i);
        same = same_issue(&x, &y);
    }
    return same;
}

litryn_result litryn_content_calls_init(litryn_content_calls *c, litryn_allocator allocator)
{
    *c = (litryn_content_calls){.open = SIZE_MAX};
    TRY(litryn_vector_init(&c->calls, allocator, sizeof(litryn_content_call),
                           _Alignof(litryn_content_call)));
    TRY(litryn_vector_init(&c->components, allocator, sizeof(litryn_content_component),
                           _Alignof(litryn_content_component)));
    TRY(litryn_vector_init(&c->forwards, allocator, sizeof(litryn_content_forwarded),
                           _Alignof(litryn_content_forwarded)));
    TRY(litryn_vector_init(&c->fields, allocator, sizeof(litryn_content_field),
                           _Alignof(litryn_content_field)));
    TRY(litryn_vector_init(&c->issues, allocator, sizeof(litryn_content_issue),
                           _Alignof(litryn_content_issue)));
    return litryn_vector_init(&c->tallies, allocator, sizeof(litryn_content_tally),
                              _Alignof(litryn_content_tally));
}

void litryn_content_calls_destroy(litryn_content_calls *c)
{
    litryn_vector_destroy(&c->calls);
    litryn_vector_destroy(&c->components);
    litryn_vector_destroy(&c->forwards);
    litryn_vector_destroy(&c->fields);
    litryn_vector_destroy(&c->issues);
    litryn_vector_destroy(&c->tallies);
}

/* So many bytes named by what is met. */
static litryn_result name_bytes(litryn_content_calls *c, litryn_command_bytes b)
{
    if ((b.length && !b.data) || b.length > SIZE_MAX / 2 - c->bytes)
    {
        return b.length && !b.data ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_ERROR_OVERFLOW;
    }
    c->bytes += b.length;
    return LITRYN_OK;
}

static litryn_result name_value(litryn_content_calls *c, const litryn_command_value *v)
{
    return litryn_command_type_bytes(v->type) ? name_bytes(c, v->as.string) : LITRYN_OK;
}

/* Input k of the next call as its call read it. */
static litryn_result field_meet(litryn_content_calls *c, const litryn_command_binding *inputs,
                                size_t k)
{
    litryn_command_field from;
    litryn_content_field f = {.call = c->before[LITRYN_TEXT_CALLS] + c->calls.length};
    TRY(litryn_command_binding_input(inputs, k, &from, &f.input));
    f.name = from.name;
    f.type = from.type;
    f.ordered = from.ordered;
    f.has_default = from.has_default;
    if (f.input.presence == LITRYN_COMMAND_ABSENT)
    {
        f.input.value = (litryn_command_value){.type = from.type};
    }
    else if (content_value(&f.input))
    {
        /* Its call names it, and its source is the text's. */
        const litryn_content_reference r = f.input.value.as.content;
        f.input.value.as.content = (litryn_content_reference){
            .input_ordinal = r.input_ordinal, .version = r.version, .content = r.content};
    }
    f.default_value = from.has_default ? from.default_value : (litryn_command_value){0};
    TRY(name_bytes(c, f.name));
    TRY(name_value(c, &f.input.value));
    TRY(name_value(c, &f.default_value));
    return litryn_vector_append(&c->fields, &f, 1);
}

litryn_result litryn_content_calls_meet(litryn_content_calls *c, size_t number,
                                        const litryn_content_call_input *input)
{
    if (number != c->before[LITRYN_TEXT_CALLS] + c->calls.length)
    {
        litryn_content_call *met = litryn_content_calls_of(c, number).call;
        if (!met)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        ++met->appearances;
        return LITRYN_OK;
    }
    const litryn_content_generator *g = input ? input->generator : NULL;
    const litryn_content_command *from = g ? g->command : NULL;
    if (!from || !from->definition.name)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_content_call x = {
        .identity = (litryn_u64)number + 1,
        .invocation = from->invocation,
        .whole = from->whole,
        .name = from->name,
        .header = from->header,
        .library = g->library_call,
        .problem = input->problem,
        .definition = {.data = from->definition.name, .length = from->definition.name_length},
        .ordinal = from->definition.ordinal,
        .first_field = c->before[LITRYN_TEXT_FIELDS] + c->fields.length,
        .field_count = input->inputs ? litryn_command_binding_count(input->inputs) : 0,
        .appearances = 1};
    TRY(name_bytes(c, x.definition));
    for (size_t k = 0; k < x.field_count; ++k)
    {
        TRY(field_meet(c, input->inputs, k));
    }
    TRY(input->issue ? litryn_content_calls_issue(c, input->issue) : LITRYN_OK);
    TRY(litryn_vector_append(&c->calls, &x, 1));
    c->problems += x.problem;
    return LITRYN_OK;
}

litryn_result litryn_content_calls_issue(litryn_content_calls *c, const litryn_content_issue *issue)
{
    const size_t length = strlen(issue->label) + 1; /* Its end's too. */
    if (length > SIZE_MAX / 2 - c->bytes)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    c->bytes += length;
    return litryn_vector_append(&c->issues, issue, 1);
}

static void span_add(const litryn_authored_origin *o, size_t *start, size_t *end)
{
    if (!o->source_entry && o->length)
    {
        *start = o->start < *start ? o->start : *start;
        *end = o->start + o->length > *end ? o->start + o->length : *end;
    }
}

bool litryn_content_calls_span(const litryn_content_calls *c, size_t *start, size_t *end)
{
    const litryn_content_call *calls = c->calls.data;
    const litryn_content_issue *issues = c->issues.data;
    *start = SIZE_MAX;
    *end = 0;
    for (size_t k = 0; k < c->calls.length; ++k)
    {
        span_add(&calls[k].whole, start, end);
    }
    for (size_t k = 0; k < c->issues.length; ++k)
    {
        span_add(&issues[k].origin, start, end);
    }
    return *end != 0;
}

litryn_content_tally litryn_content_calls_of(const litryn_content_calls *c, size_t number)
{
    const size_t since = number - c->before[LITRYN_TEXT_CALLS]; /* Modular: past them all before. */
    if (since < c->calls.length)
    {
        litryn_content_call *x = (litryn_content_call *)c->calls.data + since;
        return (litryn_content_tally){.call = x,
                                      .fields = (litryn_content_field *)c->fields.data +
                                                (x->first_field - c->before[LITRYN_TEXT_FIELDS]),
                                      .first_field = x->first_field};
    }
    const size_t k = number - c->tallied;
    return k < c->tallies.length ? ((const litryn_content_tally *)c->tallies.data)[k]
                                 : (litryn_content_tally){0};
}

litryn_result litryn_content_calls_open(litryn_content_calls *c, litryn_content_component x,
                                        size_t *number)
{
    x.end = c->open;
    TRY(litryn_vector_append(&c->components, &x, 1));
    *number = c->open = c->before[LITRYN_TEXT_COMPONENTS] + c->components.length - 1;
    return LITRYN_OK;
}

static litryn_content_component *innermost(const litryn_content_calls *c)
{
    return c->open == SIZE_MAX ? NULL
                               : (litryn_content_component *)c->components.data +
                                     (c->open - c->before[LITRYN_TEXT_COMPONENTS]);
}

const litryn_content_component *litryn_content_calls_innermost(const litryn_content_calls *c)
{
    return innermost(c);
}

void litryn_content_calls_close(litryn_content_calls *c)
{
    litryn_content_component *x = innermost(c);
    if (x)
    {
        c->open = x->end;
        x->end = c->before[LITRYN_TEXT_COMPONENTS] + c->components.length;
    }
}

litryn_result litryn_content_calls_forward(litryn_content_calls *c, litryn_content_forwarded x,
                                           size_t *number)
{
    *number = c->before[LITRYN_TEXT_FORWARDS] + c->forwards.length;
    return litryn_vector_append(&c->forwards, &x, 1);
}

/* Where nodes hold those of each kind in their block, and how many. */
typedef struct called_layout
{
    size_t count[LITRYN_TEXT_CALLED], at[LITRYN_TEXT_CALLED], bytes;
} called_layout;

static bool layout_of(const litryn_content_calls *c, const litryn_text_nodes *held,
                      called_layout *out)
{
    static const size_t size[LITRYN_TEXT_CALLED] = {
        [LITRYN_TEXT_CALLS] = sizeof(litryn_content_call),
        [LITRYN_TEXT_COMPONENTS] = sizeof(litryn_content_component),
        [LITRYN_TEXT_FORWARDS] = sizeof(litryn_content_forwarded),
        [LITRYN_TEXT_FIELDS] = sizeof(litryn_content_field),
        [LITRYN_TEXT_ISSUES] = sizeof(litryn_content_issue),
        [LITRYN_TEXT_PROBLEMS] = 0, /* Only counted. */
        [LITRYN_TEXT_CALL_BYTES] = 1};
    const size_t since[LITRYN_TEXT_CALLED] = {[LITRYN_TEXT_CALLS] = c->calls.length,
                                              [LITRYN_TEXT_COMPONENTS] = c->components.length,
                                              [LITRYN_TEXT_FORWARDS] = c->forwards.length,
                                              [LITRYN_TEXT_FIELDS] = c->fields.length,
                                              [LITRYN_TEXT_ISSUES] = c->issues.length,
                                              [LITRYN_TEXT_PROBLEMS] = c->problems,
                                              [LITRYN_TEXT_CALL_BYTES] = c->bytes};
    const size_t align = _Alignof(max_align_t);
    const size_t most = SIZE_MAX / 4;
    size_t total = 0;
    for (size_t k = 0; k < LITRYN_TEXT_CALLED; ++k)
    {
        const size_t count = since[k] + (held ? held->called[k] : 0);
        if (count < since[k] || (size[k] && count > (most - total) / size[k]))
        {
            return false;
        }
        out->count[k] = count;
        out->at[k] = total;
        total = (total + count * size[k] + align - 1) / align * align;
    }
    out->bytes = total;
    return true;
}

litryn_result litryn_content_calls_extent(litryn_content_calls *c, const litryn_text_nodes *held,
                                          size_t *bytes)
{
    called_layout l;
    if (!layout_of(c, held, &l))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    *bytes = l.bytes;
    return litryn_vector_reserve(&c->tallies, c->tallies.length + l.count[LITRYN_TEXT_CALLS]);
}

/* Bytes named, written at *to, which is past them then. */
static void bytes_take(litryn_command_bytes *b, unsigned char **to)
{
    if (b->length)
    {
        memcpy(*to, b->data, b->length);
    }
    b->data = *to;
    *to += b->length;
}

static void value_take(litryn_command_value *v, unsigned char **to)
{
    if (litryn_command_type_bytes(v->type))
    {
        bytes_take(&v->as.string, to);
    }
}

/* `count` elements at `from`, of a vector or an array that may be empty. */
static void take(void *to, const void *from, size_t count, size_t size)
{
    if (count)
    {
        memcpy(to, from, count * size);
    }
}

/* The calls, inputs and problems held before, and those since the cut, whose numbers and positions
 * become those from the first held and from `position`. */
static void calls_write(const litryn_content_calls *c, const litryn_text_nodes *held,
                        size_t position, const size_t first[LITRYN_TEXT_CALLED],
                        const called_layout *l, const litryn_content_called *out)
{
    const litryn_content_called *was = held ? held->others : NULL;
    const size_t calls = held ? held->called[LITRYN_TEXT_CALLS] : 0;
    const size_t fields = held ? held->called[LITRYN_TEXT_FIELDS] : 0;
    const size_t issues = held ? held->called[LITRYN_TEXT_ISSUES] : 0;
    unsigned char *to = out->bytes;
    take(out->calls, calls ? was->calls : NULL, calls, sizeof(*out->calls));
    take(out->calls + calls, c->calls.data, c->calls.length, sizeof(*out->calls));
    take(out->fields, fields ? was->fields : NULL, fields, sizeof(*out->fields));
    take(out->fields + fields, c->fields.data, c->fields.length, sizeof(*out->fields));
    take(out->issues, issues ? was->issues : NULL, issues, sizeof(*out->issues));
    take(out->issues + issues, c->issues.data, c->issues.length, sizeof(*out->issues));
    for (size_t k = 0; k < l->count[LITRYN_TEXT_CALLS]; ++k)
    {
        litryn_content_call *x = &out->calls[k];
        call_move(x, k < calls ? held->position : 0 - position);
        x->first_field -= k < calls ? 0 : first[LITRYN_TEXT_FIELDS];
        bytes_take(&x->definition, &to);
    }
    for (size_t k = 0; k < l->count[LITRYN_TEXT_FIELDS]; ++k)
    {
        litryn_content_field *x = &out->fields[k];
        field_move(x, k < fields ? held->position : 0 - position);
        x->call -= k < fields ? 0 : first[LITRYN_TEXT_CALLS];
        bytes_take(&x->name, &to);
        value_take(&x->input.value, &to);
        value_take(&x->default_value, &to);
    }
    for (size_t k = 0; k < l->count[LITRYN_TEXT_ISSUES]; ++k)
    {
        litryn_content_issue *x = &out->issues[k];
        const size_t length = strlen(x->label) + 1;
        origin_move(&x->origin, k < issues ? held->position : 0 - position);
        x->label = memcpy(to, x->label, length);
        to += length;
    }
}

/* And so the placements and the declarations, those since the cut counted from `occurrence`. */
static void placed_write(const litryn_content_calls *c, const litryn_text_nodes *held,
                         size_t occurrence, const size_t first[LITRYN_TEXT_CALLED],
                         const called_layout *l, const litryn_content_called *out, bool *bound)
{
    const litryn_content_called *was = held ? held->others : NULL;
    const size_t components = held ? held->called[LITRYN_TEXT_COMPONENTS] : 0;
    const size_t forwards = held ? held->called[LITRYN_TEXT_FORWARDS] : 0;
    take(out->components, components ? was->components : NULL, components,
         sizeof(*out->components));
    take(out->components + components, c->components.data, c->components.length,
         sizeof(*out->components));
    take(out->forwards, forwards ? was->forwards : NULL, forwards, sizeof(*out->forwards));
    take(out->forwards + forwards, c->forwards.data, c->forwards.length, sizeof(*out->forwards));
    for (size_t k = components; k < l->count[LITRYN_TEXT_COMPONENTS]; ++k)
    {
        litryn_content_component *x = &out->components[k];
        x->call = litryn_content_called_number(x->call, first[LITRYN_TEXT_CALLS], bound);
        x->occurrence -= occurrence;
        x->parent = litryn_content_called_number(x->parent, first[LITRYN_TEXT_COMPONENTS], bound);
        x->end -= first[LITRYN_TEXT_COMPONENTS];
    }
    for (size_t k = forwards; k < l->count[LITRYN_TEXT_FORWARDS]; ++k)
    {
        litryn_content_forwarded *x = &out->forwards[k];
        x->occurrence -= occurrence;
        x->component =
            litryn_content_called_number(x->component, first[LITRYN_TEXT_COMPONENTS], bound);
        x->call = litryn_content_called_number(x->call, first[LITRYN_TEXT_CALLS], bound);
        x->field = litryn_content_called_number(x->field, first[LITRYN_TEXT_FIELDS], bound);
    }
}

/* A cut made here: nothing met since. */
static void since_cut_clear(litryn_content_calls *c)
{
    c->calls.length = c->components.length = c->forwards.length = c->fields.length =
        c->issues.length = 0;
    c->problems = c->bytes = 0;
}

void litryn_content_calls_cut(litryn_content_calls *c, const litryn_text_nodes *held,
                              size_t position, size_t occurrence, unsigned char *block,
                              litryn_text_nodes *n, litryn_content_called *out)
{
    called_layout l;
    size_t first[LITRYN_TEXT_CALLED];
    (void)layout_of(c, held, &l); /* As the extent was told. */
    for (size_t k = 0; k < LITRYN_TEXT_CALLED; ++k)
    {
        first[k] = c->before[k] - (held ? held->called[k] : 0);
    }
    *out = (litryn_content_called){.calls = (void *)(block + l.at[LITRYN_TEXT_CALLS]),
                                   .components = (void *)(block + l.at[LITRYN_TEXT_COMPONENTS]),
                                   .forwards = (void *)(block + l.at[LITRYN_TEXT_FORWARDS]),
                                   .fields = (void *)(block + l.at[LITRYN_TEXT_FIELDS]),
                                   .issues = (void *)(block + l.at[LITRYN_TEXT_ISSUES]),
                                   .bytes = block + l.at[LITRYN_TEXT_CALL_BYTES]};
    calls_write(c, held, position, first, &l, out);
    placed_write(c, held, occurrence, first, &l, out, &n->bound);
    memcpy(n->called, l.count, sizeof(n->called));
    n->position = 0;
    for (size_t k = 0; k < l.count[LITRYN_TEXT_CALLS]; ++k)
    {
        const size_t at = first[LITRYN_TEXT_CALLS] + k - c->tallied; /* Modular: past them all. */
        const litryn_content_tally t = {.call = &out->calls[k],
                                        .fields = out->fields + out->calls[k].first_field,
                                        .first_field =
                                            first[LITRYN_TEXT_FIELDS] + out->calls[k].first_field};
        if (at < c->tallies.length)
        {
            ((litryn_content_tally *)c->tallies.data)[at] = t;
        }
        else if (at == c->tallies.length)
        {
            (void)litryn_vector_append(&c->tallies, &t, 1); /* Reserved with the extent. */
        }
    }
    for (size_t k = 0; k < LITRYN_TEXT_CALLED; ++k)
    {
        c->before[k] = first[k] + l.count[k];
    }
    since_cut_clear(c);
}

void litryn_content_calls_taken(litryn_content_calls *c, const size_t called[LITRYN_TEXT_CALLED])
{
    memcpy(c->before, called, sizeof(c->before));
    since_cut_clear(c);
    c->tallies.length = 0;
    c->tallied = called[LITRYN_TEXT_CALLS];
    c->open = SIZE_MAX;
}
