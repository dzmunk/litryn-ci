#include "command_fixture.h"
#include "content_occurrences.h"

#include <stdlib.h>

/* Occurrences of a model text and the calls it shows: a scope of two enclosing every item, then the
 * items' in the order of the text, each in as many levels of it as it says, with the chunks made
 * after some, which name some of what is open there, and the cuts after some of those. Every read
 * is compared with the flat records the model lays out. */
enum
{
    SCOPE = 2,
    STEPS = 2400,
    DEEPEST = 6,
    ROUNDS = 40,
    INPUTS = 5 /* No call of the model reads more. */
};

/* What a step is where it can be: else, in a call, what that made; outside one, a text's node. */
typedef enum what
{
    PLAIN,
    CALL,
    CALLED_AGAIN, /* A call met since the last cut; a new one where none was. */
    MADE,         /* By the call it stands in: what it was given for its body itself, */
    GIVEN,
    DECLARED,  /* a declaration of that, */
    NOTE,      /* or a note's mark, */
    NOTE_BODY, /* and the body of the last one since the cut, wherever it stands. */
    WHATS
} what;

typedef struct step
{
    unsigned level, contexts, chunks;
    bool cut;       /* After its chunks, */
    unsigned more;  /* so many more left open than what the next one stands in. */
    unsigned names; /* What its chunks name (names_after), and which one it is of its kind. */
    what kind;
    litryn_u32 node;
    unsigned length; /* It is written in so many bytes, */
    size_t moved;    /* moved by so many since it was made. */
} step;

typedef struct model
{
    step at[2 * STEPS];
    size_t count;
} model;

/* What calls read: nothing, their body, or that and four defaults. */
static litryn_command_binding *bound[3];

static bool inputs_bind(void)
{
    static const unsigned char nul[] = {'a', 0, 'b'};
    const litryn_command_field fields[INPUTS] = {
        {.name = bytes("body"), .type = LITRYN_COMMAND_CONTENT, .ordered = true},
        {.name = bytes("empty"),
         .type = LITRYN_COMMAND_STRING,
         .has_default = true,
         .default_value = {.type = LITRYN_COMMAND_STRING}},
        {.name = bytes("exact"),
         .type = LITRYN_COMMAND_SCALAR,
         .has_default = true,
         .default_value = {.type = LITRYN_COMMAND_SCALAR,
                           .as.quantity = {.kind = LITRYN_QUANTITY_SCALAR,
                                           .as.scalar = {UINT64_MAX, 7, false}}}},
        {.name = bytes("flag"),
         .type = LITRYN_COMMAND_BOOLEAN,
         .has_default = true,
         .default_value = {.type = LITRYN_COMMAND_BOOLEAN, .as.boolean = true}},
        {.name = bytes("text"),
         .type = LITRYN_COMMAND_STRING,
         .has_default = true,
         .default_value = {.type = LITRYN_COMMAND_STRING, .as.string = {nul, sizeof(nul)}}}};
    fixture f;
    CHECK(create(&f, "Read \\x{a body}.", 0));
    for (size_t k = 1; k < 3; ++k)
    {
        litryn_command_signature *signature = NULL;
        litryn_command_outcome outcome;
        CHECK(litryn_command_signature_create(litryn_allocator_system(), fields,
                                              k == 1 ? 1 : INPUTS, &outcome,
                                              &signature) == LITRYN_OK &&
              outcome == LITRYN_COMMAND_BOUND);
        const litryn_command_bind_request request = binding_request(&f, "x", signature);
        litryn_command_report report;
        CHECK(litryn_command_bind(litryn_allocator_system(), &request, &report) == LITRYN_OK &&
              report.outcome == LITRYN_COMMAND_BOUND);
        bound[k] = report.result;
        litryn_command_signature_destroy(signature);
    }
    destroy(&f);
    return true;
}

static unsigned long long random_state = 6364136223846793005ull;

static size_t below(size_t n)
{
    random_state ^= random_state << 13;
    random_state ^= random_state >> 7;
    random_state ^= random_state << 17;
    return (size_t)(random_state % n);
}

/* What stands open at a level, among the calls. */
typedef struct placing
{
    size_t call, component, forward;
    size_t own; /* The placement opened there, SIZE_MAX for none. */
} placing;

static const placing nowhere = {SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX};

/* The calls a model shows, laid out flat. */
typedef struct flat
{
    litryn_content_call calls[2 * STEPS];
    litryn_content_field fields[2 * STEPS * INPUTS];
    litryn_content_component components[2 * STEPS];
    litryn_content_forwarded forwards[2 * STEPS];
} flat;

/* What is open where the next one is made, by level, and what was made before it. */
typedef struct laying
{
    litryn_text_base at; /* Its position too. */
    unsigned level;      /* The last one's. */
    litryn_text_level open[DEEPEST + 1];
    placing in[DEEPEST + 1];
    size_t calls, fields, components, forwards;
    size_t first_call; /* So many were met before the last cut. */
    placing note;      /* The last mark's since it, `own` its occurrence, or SIZE_MAX. */
    flat *all;
} laying;

static laying laid_scope(flat *all)
{
    laying l = {.at = {.occurrence = SCOPE, .context = 1},
                .open = {{.occurrence = SCOPE - 1, .context = 0}},
                .note = nowhere,
                .all = all};
    for (size_t level = 0; level <= DEEPEST; ++level)
    {
        l.in[level] = nowhere;
    }
    return l;
}

/* In how many of the levels open none is in a call: a cut leaves no more open. */
static unsigned outside(const laying *l)
{
    unsigned level = l->level;
    while (level && l->in[level].component != SIZE_MAX)
    {
        --level;
    }
    return level;
}

static litryn_authored_origin written(size_t start, size_t length)
{
    return (litryn_authored_origin){.start = start, .length = length};
}

static const litryn_content_definition definitions[] = {
    {.name = (const unsigned char *)"x", .name_length = 1},
    {.name = (const unsigned char *)"longer", .name_length = 6, .ordinal = 1}};

static size_t input_count(const litryn_content_call *x)
{
    return x->field_count;
}

/* The call a step is, written where it stands, or in an included file. */
static litryn_content_call call_of(const laying *l, const step *s)
{
    const unsigned n = s->names;
    const litryn_command_binding *inputs = bound[n % 3];
    const size_t at = l->at.source;
    const litryn_authored_origin whole =
        n % 11 ? written(at, s->length)
               : (litryn_authored_origin){.source_entry = 1, .start = s->node, .length = 4};
    return (litryn_content_call){.identity = (litryn_u64)l->calls + 1,
                                 .invocation = {.index = s->node},
                                 .whole = whole,
                                 .name = written(at + 1, 1),
                                 .header = written(at, 2),
                                 .library = n % 5 == 0,
                                 .problem = n % 2 == 0,
                                 .definition = {.data = definitions[n % 7 == 0].name,
                                                .length = definitions[n % 7 == 0].name_length},
                                 .ordinal = n % 7 == 0,
                                 .first_field = l->fields,
                                 .field_count = inputs ? litryn_command_binding_count(inputs) : 0,
                                 .appearances = 1};
}

/* Input `k` of a call as it reads it, moved by so many bytes since. */
static litryn_content_field field_of(const step *s, size_t call, size_t k)
{
    litryn_command_field from;
    litryn_content_field f = {.call = call};
    if (litryn_command_binding_input(bound[s->names % 3], k, &from, &f.input) != LITRYN_OK)
    {
        return f;
    }
    f.name = from.name;
    f.type = from.type;
    f.ordered = from.ordered;
    f.has_default = from.has_default;
    f.default_value = from.default_value;
    if (from.type == LITRYN_COMMAND_CONTENT)
    {
        const litryn_content_reference r = f.input.value.as.content;
        f.input.value.as.content = (litryn_content_reference){.input_ordinal = r.input_ordinal,
                                                              .identity = (litryn_u64)call + 1,
                                                              .version = r.version,
                                                              .content = r.content};
        f.input.origin.start += s->moved;
        f.input.value_origin.start += s->moved;
    }
    return f;
}

/* The placements open at `level` and deeper end. */
static void close_from(laying *l, unsigned level)
{
    for (unsigned k = level; k <= DEEPEST; ++k)
    {
        if (l->in[k].own != SIZE_MAX)
        {
            l->all->components[l->in[k].own].end = l->components;
        }
        l->in[k] = nowhere;
    }
}

/* What a step is there. */
static what kind_there(const laying *l, const step *s)
{
    const size_t call = l->in[s->level - 1].call;
    const bool again = s->kind == CALLED_AGAIN && l->calls > l->first_call;
    if (s->kind == CALL || s->kind == CALLED_AGAIN)
    {
        return again ? CALLED_AGAIN : CALL;
    }
    if (s->kind == NOTE_BODY && l->note.own != SIZE_MAX)
    {
        return NOTE_BODY;
    }
    if (call == SIZE_MAX || s->kind == PLAIN || s->kind == NOTE_BODY)
    {
        return PLAIN;
    }
    return (s->kind == GIVEN || s->kind == DECLARED) && !input_count(&l->all->calls[call])
               ? MADE
               : s->kind;
}

/* A call shown, a new one with what it read. */
static void lay_call(laying *l, const step *s, bool again, litryn_content_occurrence *o,
                     placing *in)
{
    size_t number = l->calls;
    if (again)
    {
        number = l->first_call + s->names % (l->calls - l->first_call);
        ++l->all->calls[number].appearances;
    }
    else
    {
        litryn_content_call *x = &l->all->calls[l->calls];
        *x = call_of(l, s);
        ++l->calls;
        for (size_t k = 0; k < x->field_count; ++k)
        {
            l->all->fields[l->fields++] = field_of(s, number, k);
        }
    }
    l->all->components[l->components] = (litryn_content_component){
        .call = number, .occurrence = l->at.occurrence, .parent = in->component};
    *in = (placing){
        .call = number, .component = l->components, .forward = SIZE_MAX, .own = l->components};
    ++l->components;
    o->authored = l->all->calls[number].invocation;
    o->invocation = true;
}

/* What stands for the body of the call it is in. */
static void lay_input(laying *l, bool declared, litryn_content_occurrence *o, placing *in)
{
    const size_t field = l->all->calls[in->call].first_field;
    const litryn_content_reference given = l->all->fields[field].input.value.as.content;
    o->has_reference = true;
    o->reference = given;
    o->reference.input_ordinal = 0;
    o->placed.reference_call = in->call;
    o->authored = declared ? litryn_authored_handle_null() : given.content;
    o->forward = declared;
    l->all->fields[field].appearances += !declared;
    if (declared)
    {
        o->owner.domain = LITRYN_FLOW_GENERATED;
        l->all->forwards[l->forwards] = (litryn_content_forwarded){.occurrence = l->at.occurrence,
                                                                   .component = in->component,
                                                                   .call = in->call,
                                                                   .field = field,
                                                                   .content = given.content};
        in->forward = l->forwards++;
    }
}

static litryn_content_occurrence lay(laying *l, const step *s, what *is)
{
    const litryn_text_level around = l->open[s->level - 1];
    const what kind = kind_there(l, s);
    placing in = l->in[s->level - 1];
    in.own = SIZE_MAX;
    litryn_content_occurrence o = {
        .owner = {.domain = LITRYN_FLOW_AUTHORED, .occurrence = l->at.occurrence},
        .parent = around.occurrence,
        .level = s->level,
        .placed = litryn_content_unplaced(),
        .made = litryn_semantic_unmade(),
        .authored = {.index = s->node},
        .context = s->contexts ? l->at.context + s->contexts - 1 : around.context};
    close_from(l, s->level);
    if (kind == CALL || kind == CALLED_AGAIN)
    {
        lay_call(l, s, kind == CALLED_AGAIN, &o, &in);
    }
    else if (kind == GIVEN || kind == DECLARED)
    {
        lay_input(l, kind == DECLARED, &o, &in);
    }
    else if (kind != PLAIN)
    {
        o.owner.domain = LITRYN_FLOW_GENERATED;
        o.owner.construction = s->names;
        o.authored = litryn_authored_handle_null();
    }
    if (kind == NOTE)
    {
        l->note = in;
        l->note.own = l->at.occurrence;
    }
    if (kind == NOTE_BODY)
    {
        in.call = l->note.call;
        in.component = l->note.component;
    }
    if (o.owner.domain == LITRYN_FLOW_GENERATED)
    {
        o.made = (litryn_semantic_made){{s->names}, kind == NOTE_BODY, s->node};
    }
    o.call = in.call;
    o.placed.component = in.component;
    o.placed.forward = in.forward;
    l->in[s->level] = in;
    l->open[s->level] = (litryn_text_level){.occurrence = l->at.occurrence, .context = o.context};
    l->level = s->level;
    ++l->at.occurrence;
    l->at.context += s->contexts;
    l->at.source += s->length;
    if (is)
    {
        *is = kind;
    }
    return o;
}

/* Whether a cut may stand after the step last laid, the text going on with `next` (NULL: not). */
static bool may_cut(const laying *l, const step *next)
{
    return !next || next->level - 1 <= outside(l);
}

/* And its passing it: nothing met before is met again. */
static void lay_cut(laying *l)
{
    l->first_call = l->calls;
    l->note = nowhere;
}

/* After the step last laid, a cut or not. */
static void lay_on(laying *l, const step *s, const step *next)
{
    if (s->cut && may_cut(l, next))
    {
        lay_cut(l);
    }
}

static const step *step_at(const model *text, size_t i)
{
    return i < text->count ? &text->at[i] : NULL;
}

/* A model's steps before the `count`th laid out. */
static laying laid(const model *text, size_t count, flat *all)
{
    laying l = laid_scope(all);
    for (size_t i = 0; i < count; ++i)
    {
        (void)lay(&l, &text->at[i], NULL);
        lay_on(&l, &text->at[i], step_at(text, i + 1));
    }
    return l;
}

static void add_step(model *text, unsigned level)
{
    text->at[text->count++] = (step){.level = level,
                                     .contexts = (unsigned)below(3),
                                     .chunks = below(3) ? 0 : 1 + (below(5) == 0),
                                     .more = (unsigned)below(3),
                                     .names = (unsigned)below(1000),
                                     .kind = (what)below(WHATS),
                                     .node = (litryn_u32)below(100000),
                                     .length = 4 + (unsigned)below(9)};
    step *s = &text->at[text->count - 1];
    s->cut = s->chunks && below(3);
}

static void end_in_cut(model *text)
{
    step *s = &text->at[text->count - 1];
    s->chunks = s->chunks ? s->chunks : 1;
    s->cut = true;
}

/* The one open at `level` before step `i`; NULL for none. */
static const step *opener(const model *text, size_t i, unsigned level)
{
    while (i && text->at[i - 1].level > level)
    {
        --i;
    }
    return i && text->at[i - 1].level == level ? &text->at[i - 1] : NULL;
}

/* So many more, then what the steps of `was` from `next` stand in, none of it in a call: at each
 * level one with a context of its own where the one there had one, for they name contexts by the
 * levels having them. A cut stands before the first of them and after the last. */
static void add_steps(model *text, size_t count, const model *was, size_t next)
{
    static flat all;
    const size_t before = text->count;
    laying l = laid(text, text->count, &all);
    for (size_t k = 0; k < count; ++k)
    {
        const unsigned open = k ? l.level : outside(&l);
        add_step(text, 1 + (unsigned)below(open < DEEPEST ? open + 1 : DEEPEST));
        (void)lay(&l, &text->at[text->count - 1], NULL);
    }
    const unsigned within = was && next < was->count ? was->at[next].level - 1 : 0;
    for (unsigned level = 1; level <= within; ++level)
    {
        const unsigned contexts = opener(was, next, level)->contexts;
        const step *now = opener(text, text->count, level);
        if (!now || !now->contexts != !contexts || l.in[level].component != SIZE_MAX)
        {
            add_step(text, level);
            step *s = &text->at[text->count - 1];
            s->contexts = contexts;
            s->kind = PLAIN;
            (void)lay(&l, s, NULL);
        }
    }
    if (text->count > before)
    {
        end_in_cut(text);
    }
    /* No cut stands inside a call. */
    l = laid(text, before, &all);
    for (size_t i = before; i < text->count; ++i)
    {
        (void)lay(&l, &text->at[i], NULL);
        const step *then = i + 1 < text->count ? &text->at[i + 1] : was ? step_at(was, next) : NULL;
        text->at[i].cut &= may_cut(&l, then);
        lay_on(&l, &text->at[i], then);
    }
}

static litryn_content_occurrence scope_member(size_t k)
{
    return (litryn_content_occurrence){.owner = {.domain = LITRYN_FLOW_AUTHORED, .occurrence = k},
                                       .parent = k ? 0 : SIZE_MAX,
                                       .call = SIZE_MAX,
                                       .placed = litryn_content_unplaced(),
                                       .made = litryn_semantic_unmade(),
                                       .authored = {.index = 9 + (litryn_u32)k}};
}

typedef struct making
{
    litryn_text_build build;
    litryn_content_occurrences made;
    litryn_allocator lasting;
    laying laid;
} making;

/* What a build being made is laid out in. */
static flat making_calls;

static litryn_result begin(making *m, litryn_allocator a)
{
    *m = (making){.lasting = a, .laid = laid_scope(&making_calls)};
    litryn_result r = litryn_content_occurrences_init(&m->made, a);
    for (size_t k = 0; r == LITRYN_OK && k < SCOPE; ++k)
    {
        const litryn_content_occurrence o = scope_member(k);
        r = litryn_content_occurrences_add(&m->made, &o, SIZE_MAX);
    }
    return r == LITRYN_OK ? litryn_content_occurrences_cut(&m->made, &m->build, a, 1, 0) : r;
}

static void end(making *m)
{
    litryn_content_occurrences_destroy(&m->made);
    litryn_text_build_destroy(&m->build);
}

/* In how many levels a cut after `s`, the step last laid, leaves what follows, `next` first (NULL:
 * the text's end). */
static size_t left_open(const laying *l, const step *s, const step *next)
{
    const size_t least = next ? next->level - 1 : 0;
    const size_t most = outside(l);
    const size_t open = least + (s->more < s->level - least ? s->more : s->level - least);
    return open < most ? open : most;
}

/* Whether an occurrence's command found something as it was opened, and what: every third's does.
 */
static bool finds(const litryn_content_occurrence *o, litryn_content_found *out)
{
    const litryn_u32 node =
        litryn_authored_handle_is_valid(o->authored) ? o->authored.index : o->made.place;
    *out = (litryn_content_found){.object = {.resource = "", .notation = (const unsigned char *)""},
                                  .place = node & 15u,
                                  .span = node % 7u,
                                  .above = node % 2u != 0};
    return node % 3u == 0;
}

static void stands_open(const making *m, size_t depth)
{
    for (size_t level = 1; level <= depth; ++level)
    {
        const litryn_content_occurrence *o = litryn_content_occurrences_level(&m->made, level);
        CHECK(o && o->owner.occurrence == m->laid.open[level].occurrence &&
              o->context == m->laid.open[level].context && o->level == level &&
              o == litryn_content_occurrences_get(&m->made, o->owner.occurrence));
        litryn_content_found own;
        const bool found = finds(o, &own);
        const litryn_content_occurrence *of = NULL;
        const litryn_content_found *told = litryn_content_occurrences_found(&m->made, level, &of);
        CHECK(found == (told != NULL));
        CHECK(!told || (of == o && told->place == own.place && told->span == own.span &&
                        told->above == own.above));
    }
    CHECK(litryn_content_occurrences_level(&m->made, 0)->owner.occurrence == 0 &&
          !litryn_content_occurrences_level(&m->made, depth + 1));
}

/* Where `s`, the last laid, is written. */
static size_t step_start(const laying *l, const step *s)
{
    return l->at.source - s->length;
}

/* Chunk `c` after `s`, the last laid, stands on one of its bytes, or shows what is written
 * nowhere. */
static size_t chunk_position(const laying *l, const step *s, size_t c)
{
    return (s->names + c) % 5 == 0 ? SIZE_MAX : step_start(l, s) + c;
}

/* Its supplier, its paragraph the same, the occurrence one open there and the context another
 * one's. */
static litryn_text_supplier names_after(const laying *l, const step *s, size_t c)
{
    const size_t at = chunk_position(l, s, c);
    return (litryn_text_supplier){
        .owner = {.domain = at == SIZE_MAX ? LITRYN_FLOW_GENERATED : LITRYN_FLOW_AUTHORED,
                  .occurrence = l->open[(s->names + c) % (s->level + 1)].occurrence},
        .context = l->open[(s->names / 8 + c) % (s->level + 1)].context,
        .origin_base = at == SIZE_MAX ? 0 : at};
}

static litryn_text_chunk_reach reaches[2] = {
    {.start = INT64_MAX, .empty_start = INT64_MAX, .end = INT64_MIN, .mapped = true},
    {.start = 0, .empty_start = INT64_MAX, .end = 1, .mapped = true}};
static litryn_text_chunk blanks[2] = {
    {.references = 1, .supplier_count = 1, .reaches = &reaches[0]},
    {.references = 1, .supplier_count = 1, .reaches = &reaches[1]}};

static litryn_result add_chunk(making *m, const step *s, size_t c)
{
    static const litryn_text_paragraph_record plain = {.paragraph_defaults =
                                                           &litryn_typography_no_paragraph};
    const litryn_text_supplier names = names_after(&m->laid, s, c);
    const litryn_text_paragraph p = {
        .record = &plain, .identity = names.owner, .context = names.context};
    return litryn_text_build_add(
        &m->build, m->lasting,
        &(litryn_text_made){.chunk = &blanks[names.owner.domain == LITRYN_FLOW_AUTHORED],
                            .suppliers = &names,
                            .paragraph = &p});
}

/* Chunk `at` names what it was made with, and its levels are the model's. */
static void names_stand(const litryn_text_place *at, const laying *l, const step *s, size_t c)
{
    const litryn_text_supplier x = names_after(l, s, c);
    const litryn_text_supplier got = litryn_text_place_supplier(at, 0);
    const size_t own = chunk_position(l, s, c);
    CHECK(at->base.source == (own == SIZE_MAX ? step_start(l, s) : own));
    const litryn_text_paragraph p = litryn_text_place_paragraph(at);
    CHECK(litryn_flow_owner_same(x.owner, got.owner) && x.context == got.context &&
          x.origin_base == got.origin_base && litryn_flow_owner_same(x.owner, p.identity) &&
          x.context == p.context);
    litryn_vector levels;
    CHECK(litryn_vector_init(&levels, litryn_allocator_system(), sizeof(litryn_text_level),
                             _Alignof(litryn_text_level)) == LITRYN_OK &&
          litryn_text_place_levels(at, &levels) == LITRYN_OK);
    const litryn_text_level *open = levels.data;
    bool occurrence = x.owner.occurrence < SCOPE || x.owner.occurrence >= at->base.occurrence;
    bool context = x.context < 1 || x.context >= at->base.context;
    for (size_t k = 0; k < levels.length; ++k)
    {
        CHECK(open[k].occurrence == l->open[k + 1].occurrence &&
              open[k].context == l->open[k + 1].context);
        occurrence |= open[k].occurrence == x.owner.occurrence;
        context |= open[k].context == x.context;
    }
    CHECK(occurrence && context);
    litryn_vector_destroy(&levels);
}

/* The call a step is, given to the maker as the value it is shown as says it. */
static litryn_result meet(making *m, const step *s, size_t number)
{
    const litryn_content_call *x = &m->laid.all->calls[number];
    const litryn_content_command command = {.invocation = x->invocation,
                                            .whole = x->whole,
                                            .name = x->name,
                                            .header = x->header,
                                            .definition = definitions[x->ordinal]};
    const litryn_content_generator generator = {
        .command = &command, .lua = !x->problem, .library_call = x->library};
    return litryn_content_calls_meet(
        &m->made.calls, number,
        &(litryn_content_call_input){.generator = &generator,
                                     .inputs = x->field_count ? bound[s->names % 3] : NULL,
                                     .problem = x->problem});
}

static litryn_result add(making *m, const step *s, const step *next)
{
    what is;
    const litryn_content_occurrence o = lay(&m->laid, s, &is);
    litryn_content_occurrence given = o;
    given.placed = litryn_content_unplaced();
    given.placed.reference_call = o.placed.reference_call;
    litryn_result r = is == CALL || is == CALLED_AGAIN ? meet(m, s, o.call) : LITRYN_OK;
    r = r == LITRYN_OK ? litryn_content_occurrences_add(
                             &m->made, &given, is == NOTE_BODY ? m->laid.note.own : SIZE_MAX)
                       : r;
    r = r == LITRYN_OK && is == NOTE ? litryn_content_occurrences_mark(&m->made) : r;
    litryn_content_found own;
    r = r == LITRYN_OK && finds(&o, &own) ? litryn_content_occurrences_find(&m->made, &own) : r;
    CHECK(r != LITRYN_OK || litryn_content_occurrence_same(
                                litryn_content_occurrences_get(&m->made, o.owner.occurrence), &o));
    litryn_text_build_written(&m->build, step_start(&m->laid, s));
    for (size_t c = 0; r == LITRYN_OK && c < s->chunks; ++c)
    {
        r = add_chunk(m, s, c);
    }
    if (r == LITRYN_OK && s->cut)
    {
        const size_t depth = left_open(&m->laid, s, next);
        r = litryn_content_occurrences_cut(&m->made, &m->build, m->lasting, m->laid.at.context,
                                           depth);
        if (r == LITRYN_OK)
        {
            stands_open(m, depth);
        }
    }
    lay_on(&m->laid, s, next);
    return r;
}

static litryn_result build_whole(making *m, litryn_allocator a, const model *text)
{
    litryn_result r = begin(m, a);
    for (size_t i = 0; r == LITRYN_OK && i < text->count; ++i)
    {
        r = add(m, &text->at[i], step_at(text, i + 1));
    }
    return r == LITRYN_OK ? litryn_text_build_finish(&m->build) : r;
}

static size_t chunks_before(const model *text, size_t i)
{
    size_t chunks = 0;
    for (size_t k = 0; k < i; ++k)
    {
        chunks += text->at[k].chunks;
    }
    return chunks;
}

/* Where step `i` is written. */
static size_t position(const model *text, size_t i)
{
    size_t at = 0;
    for (size_t k = 0; k < i; ++k)
    {
        at += text->at[k].length;
    }
    return at;
}

/* The text with steps [start, start + length) of `now` in place of [start, stop) of `was`, each of
 * them after a cut, the others taken from its sequence. */
static litryn_result build_edited(making *m, litryn_allocator a, const litryn_text_sequence *last,
                                  const model *was, const model *now, size_t start, size_t stop,
                                  size_t length, bool *refused)
{
    const litryn_edit_range edit = {.start = position(was, start),
                                    .end = position(was, stop),
                                    .length = position(now, start + length) - position(now, start)};
    size_t moved[2];
    size_t kept = 0;
    size_t restated = 0;
    litryn_edit_index source;
    CHECK(litryn_edit_index_build(&edit, edit.start < edit.end || edit.length,
                                  position(was, was->count), position(now, now->count), moved,
                                  &source, &kept) == LITRYN_OK);
    *refused = false;
    *m = (making){.lasting = a, .laid = laid(now, start, &making_calls)};
    litryn_result r = litryn_content_occurrences_init(&m->made, a);
    r = r == LITRYN_OK ? litryn_text_build_take(&m->build, a, last, 0, chunks_before(was, start),
                                                &source, &restated, NULL, refused)
                       : r;
    const size_t depth = start ? left_open(&m->laid, &now->at[start - 1], step_at(now, start)) : 0;
    r = r == LITRYN_OK ? litryn_content_occurrences_taken(&m->made, &m->build, depth) : r;
    if (r == LITRYN_OK)
    {
        stands_open(m, depth);
    }
    for (size_t i = start; r == LITRYN_OK && i < start + length; ++i)
    {
        r = add(m, &now->at[i], step_at(now, i + 1));
    }
    r = r == LITRYN_OK && !*refused
            ? litryn_text_build_take(&m->build, a, last, chunks_before(was, stop),
                                     chunks_before(was, was->count), &source, &restated, NULL,
                                     refused)
            : r;
    r = r == LITRYN_OK && !*refused ? litryn_content_occurrences_taken(&m->made, &m->build, 0) : r;
    return r == LITRYN_OK && !*refused ? litryn_text_build_finish(&m->build) : r;
}

static bool same_origin(litryn_authored_origin a, litryn_authored_origin b)
{
    return a.source_entry == b.source_entry && a.start == b.start && a.length == b.length;
}

static bool same_bytes(litryn_command_bytes a, litryn_command_bytes b)
{
    return a.length == b.length && (!a.length || !memcmp(a.data, b.data, a.length));
}

static bool same_call(const litryn_content_call *a, const litryn_content_call *b)
{
    return a->identity == b->identity &&
           litryn_authored_handle_equal(a->invocation, b->invocation) &&
           same_origin(a->whole, b->whole) && same_origin(a->name, b->name) &&
           same_origin(a->header, b->header) && a->library == b->library &&
           a->problem == b->problem && same_bytes(a->definition, b->definition) &&
           a->ordinal == b->ordinal && a->first_field == b->first_field &&
           a->field_count == b->field_count && a->appearances == b->appearances;
}

static bool same_value(const litryn_command_value *a, const litryn_command_value *b)
{
    const litryn_content_reference *x = &a->as.content;
    const litryn_content_reference *y = &b->as.content;
    const litryn_quantity_rational p = a->as.quantity.as.scalar;
    const litryn_quantity_rational q = b->as.quantity.as.scalar;
    return a->type == b->type &&
           (a->type == LITRYN_COMMAND_CONTENT
                ? x->input_ordinal == y->input_ordinal && x->identity == y->identity &&
                      x->version == y->version && x->source_length == y->source_length &&
                      litryn_authored_handle_equal(x->content, y->content)
            : a->type == LITRYN_COMMAND_STRING ? same_bytes(a->as.string, b->as.string)
            : a->type == LITRYN_COMMAND_BOOLEAN
                ? a->as.boolean == b->as.boolean
                : p.numerator == q.numerator && p.denominator == q.denominator);
}

static bool same_field(const litryn_content_field *a, const litryn_content_field *b)
{
    return same_bytes(a->name, b->name) && a->type == b->type && a->ordered == b->ordered &&
           a->has_default == b->has_default && a->call == b->call &&
           a->appearances == b->appearances && a->input.presence == b->input.presence &&
           same_value(&a->input.value, &b->input.value) &&
           a->input.has_supplier == b->input.has_supplier &&
           (!a->input.has_supplier ||
            (litryn_authored_handle_equal(a->input.supplier, b->input.supplier) &&
             litryn_authored_handle_equal(a->input.authored_value, b->input.authored_value) &&
             same_origin(a->input.origin, b->input.origin) &&
             same_origin(a->input.value_origin, b->input.value_origin))) &&
           (!a->has_default || same_value(&a->default_value, &b->default_value));
}

/* Every call of the text with what it read, every placement and declaration, read in order and at
 * any place, against those laid out. */
static bool calls_agree(const litryn_text_sequence *s, const laying *l)
{
    const flat *all = l->all;
    litryn_content_cursor in_order = {0};
    litryn_content_cursor any = {0};
    CHECK(litryn_text_sequence_called(s, LITRYN_TEXT_CALLS) == l->calls &&
          litryn_text_sequence_called(s, LITRYN_TEXT_FIELDS) == l->fields &&
          litryn_text_sequence_called(s, LITRYN_TEXT_COMPONENTS) == l->components &&
          litryn_text_sequence_called(s, LITRYN_TEXT_FORWARDS) == l->forwards);
    for (size_t i = 0; i < l->calls; ++i)
    {
        const size_t k = below(l->calls);
        const litryn_content_call x = litryn_content_call_at(s, &in_order, i);
        const litryn_content_call y = litryn_content_call_at(s, &any, k);
        CHECK(same_call(&x, &all->calls[i]) && same_call(&y, &all->calls[k]));
    }
    for (size_t i = 0; i < l->fields; ++i)
    {
        const size_t k = below(l->fields);
        const litryn_content_field x = litryn_content_field_at(s, &in_order, i);
        const litryn_content_field y = litryn_content_field_at(s, &any, k);
        CHECK(same_field(&x, &all->fields[i]) && same_field(&y, &all->fields[k]));
    }
    for (size_t i = 0; i < l->components; ++i)
    {
        const litryn_content_component x = litryn_content_component_at(s, &in_order, i);
        const litryn_content_component *y = &all->components[i];
        CHECK(x.call == y->call && x.occurrence == y->occurrence && x.parent == y->parent &&
              x.end == y->end);
    }
    for (size_t i = 0; i < l->forwards; ++i)
    {
        const litryn_content_forwarded x = litryn_content_forward_at(s, &in_order, i);
        const litryn_content_forwarded *y = &all->forwards[i];
        CHECK(x.call == y->call && x.occurrence == y->occurrence && x.component == y->component &&
              x.field == y->field && litryn_authored_handle_equal(x.content, y->content) &&
              x.repeated == (all->fields[y->field].appearances != 1));
    }
    return true;
}

static bool agrees(const litryn_text_sequence *s, const model *text)
{
    static flat all;
    litryn_content_cursor in_order = {0};
    litryn_content_cursor placed = {0};
    litryn_text_cursor any = {0};
    for (size_t k = 0; k < SCOPE; ++k)
    {
        const litryn_content_occurrence x = scope_member(k);
        const litryn_content_occurrence got = litryn_content_occurrence_at(s, &in_order, k);
        CHECK(litryn_content_occurrence_same(&x, &got));
    }
    laying l = laid_scope(&all);
    litryn_text_cursor chunk = {0};
    size_t chunks = 0;
    for (size_t i = 0; i < text->count; ++i)
    {
        const litryn_content_occurrence x = lay(&l, &text->at[i], NULL);
        const size_t n = x.owner.occurrence;
        const litryn_content_occurrence got = litryn_content_occurrence_at(s, &in_order, n);
        const litryn_content_occurrence_node node = litryn_content_occurrence_node_at(s, &any, n);
        const litryn_content_placement at = litryn_content_placement_at(s, &placed, n);
        CHECK(litryn_content_occurrence_same(&x, &got) && node.parent == x.parent &&
              node.called == (x.call != SIZE_MAX) && node.level == x.level &&
              node.domain == x.owner.domain &&
              litryn_authored_handle_equal(node.authored, x.authored));
        CHECK(at.component == x.placed.component && at.forward == x.placed.forward &&
              at.reference_call == x.placed.reference_call);
        const litryn_content_occurrence above =
            litryn_content_occurrence_at(s, &(litryn_content_cursor){0}, x.parent);
        CHECK(litryn_content_occurrence_parent(s, &any, x.parent) == above.parent);
        for (size_t c = 0; c < text->at[i].chunks; ++c)
        {
            names_stand(litryn_text_place_at(&chunk, s, chunks++), &l, &text->at[i], c);
        }
        lay_on(&l, &text->at[i], step_at(text, i + 1));
    }
    close_from(&l, 1);
    CHECK(litryn_text_sequence_count(s) == chunks && calls_agree(s, &l));
    const litryn_text_base last = litryn_text_sequence_end(s);
    CHECK(last.occurrence == l.at.occurrence && last.context == l.at.context);
    const litryn_content_occurrence none =
        litryn_content_occurrence_at(s, &in_order, l.at.occurrence);
    CHECK(none.parent == SIZE_MAX && !litryn_authored_handle_is_valid(none.authored));
    return true;
}

/* The model as if it were made now: what its calls read stands where it was bound. Whether that is
 * elsewhere than in what an edit left of it. */
static bool made_now(model *text)
{
    bool elsewhere = false;
    for (size_t i = 0; i < text->count; ++i)
    {
        const size_t moved = text->at[i].moved;
        text->at[i].moved = 0;
        elsewhere |= moved && text->at[i].kind == CALL && bound[text->at[i].names % 3];
    }
    return elsewhere;
}

static void keep_steps(model *now, const model *was, size_t start, size_t stop)
{
    const size_t room = sizeof(now->at) / sizeof(*now->at);
    const size_t moved = position(now, now->count) - position(was, start); /* Modular. */
    for (size_t i = start; i < stop && now->count < room; ++i)
    {
        now->at[now->count] = was->at[i];
        now->at[now->count++].moved += moved;
    }
}

/* A place of the text after a cut, at or after `from`. */
static size_t cut_from(const model *text, size_t from)
{
    while (from && from < text->count && !text->at[from - 1].cut)
    {
        ++from;
    }
    return from;
}

/* A large text edited again and again, each time taken past the edit and made from nothing: the two
 * hold the same and are as large. Its size and its rounds are what it takes to find that a chunk
 * before a cut depends on what comes after it. They found a cut that closed the levels ending there
 * before it wrote down what the levels had found: a text made anew kept less than one taken past an
 * edit, which no smaller test here and no document of the random edits showed. */
static bool random_edits(void)
{
    static model was;
    static model now;
    was.count = 0;
    add_steps(&was, STEPS, NULL, 0);
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    making last;
    CHECK(build_whole(&last, a, &was) == LITRYN_OK && agrees(last.build.made, &was));
    for (size_t round = 0; round < ROUNDS; ++round)
    {
        const size_t start = round % 5 == 0 ? 0 : cut_from(&was, below(was.count));
        const size_t stop = round % 7 == 0
                                ? was.count
                                : cut_from(&was, start + below(20) % (was.count - start + 1));
        now.count = 0;
        keep_steps(&now, &was, 0, start);
        add_steps(&now, round % 7 == 0 ? STEPS / 2 : below(12), &was, stop);
        const size_t length = now.count - start;
        keep_steps(&now, &was, stop, was.count);
        const size_t live = state.live_count;
        const size_t attempts = state.attempts;
        making warm;
        bool refused = false;
        CHECK(build_edited(&warm, a, last.build.made, &was, &now, start, stop, length, &refused) ==
                  LITRYN_OK &&
              !refused && agrees(warm.build.made, &now));
        static model fresh;
        fresh = now;
        const bool elsewhere = made_now(&fresh);
        making cold;
        CHECK(build_whole(&cold, litryn_allocator_system(), &fresh) == LITRYN_OK &&
              agrees(cold.build.made, &fresh) &&
              litryn_text_sequence_equal(cold.build.made, warm.build.made) &&
              litryn_content_calls_equal(warm.build.made, warm.build.made) &&
              (elsewhere || litryn_content_calls_equal(cold.build.made, warm.build.made)) &&
              litryn_text_sequence_bytes(cold.build.made) ==
                  litryn_text_sequence_bytes(warm.build.made));
        end(&cold);
        const size_t taken = state.attempts - attempts;
        end(&warm);
        CHECK(state.live_count == live);
        for (size_t fail = 1; round < 8 && fail <= taken; ++fail)
        {
            state.fail_on_attempt = state.attempts + fail;
            CHECK(build_edited(&warm, a, last.build.made, &was, &now, start, stop, length,
                               &refused) == LITRYN_ERROR_OUT_OF_MEMORY);
            end(&warm);
            CHECK(state.live_count == live);
        }
        state.fail_on_attempt = 0;
        CHECK(agrees(last.build.made, &was) &&
              build_edited(&warm, a, last.build.made, &was, &now, start, stop, length, &refused) ==
                  LITRYN_OK);
        end(&last);
        last = warm;
        was = now;
    }
    end(&last);
    CHECK(state.live_count == 0 && !state.metadata_error);
    puts("PASS a text's occurrences taken past edits are those made from the text alone, at any "
         "level of it and at every allocation refused");
    return true;
}

/* One naming a call that stood before a cut holds only while nothing before it moved; a note's body
 * names its mark by what made it, wherever both stand. */
static bool bound_refused(bool call)
{
    const litryn_allocator a = litryn_allocator_system();
    static model was;
    static model now;
    was.count = 0;
    for (size_t i = 0; i < 3; ++i)
    {
        const what kind = !call || i == 1 ? PLAIN : i ? CALLED_AGAIN : CALL;
        was.at[was.count++] = (step){.level = 1, .kind = kind, .length = 4};
        was.at[was.count++] = (step){.level = 2, .chunks = 1, .cut = true, .length = 4};
    }
    making last;
    CHECK(begin(&last, a) == LITRYN_OK);
    for (size_t i = 0; i < was.count; ++i)
    {
        if (call && i == 4)
        {
            last.laid.first_call = 0; /* The model's own meet none again after a cut. */
        }
        if (call || i % 4)
        {
            CHECK(add(&last, &was.at[i], step_at(&was, i + 1)) == LITRYN_OK);
            continue;
        }
        litryn_content_occurrence o = lay(&last.laid, &was.at[i], NULL);
        o.owner.domain = LITRYN_FLOW_GENERATED;
        o.made = (litryn_semantic_made){{7}, i ? 1 : 0, i ? 0 : 1};
        CHECK(litryn_content_occurrences_add(&last.made, &o, i ? SCOPE : SIZE_MAX) == LITRYN_OK &&
              (i || litryn_content_occurrences_mark(&last.made) == LITRYN_OK));
    }
    litryn_content_cursor at = {0};
    CHECK(litryn_text_build_finish(&last.build) == LITRYN_OK);
    CHECK(call ? litryn_content_call_at(last.build.made, &at, 0).appearances == 2 &&
                     litryn_content_component_at(last.build.made, &at, 1).call == 0
               : litryn_content_occurrence_at(last.build.made, &at, SCOPE + 4).made.mark == 1);
    for (size_t more = 0; more < 2; ++more)
    {
        now.count = 0;
        for (size_t i = 0; i < was.count; ++i)
        {
            now.at[now.count++] = was.at[i];
            if (more && i == 2)
            {
                now.at[now.count++] = (step){.level = 2, .length = 4};
            }
        }
        making warm;
        bool refused = false;
        CHECK(build_edited(&warm, a, last.build.made, &was, &now, 2, 4, 2 + more, &refused) ==
                  LITRYN_OK &&
              refused == (call && more));
        end(&warm);
    }
    end(&last);
    return true;
}

/* One under an item cut off before it, or deeper than what is open, is refused. */
static bool unopened_refused(void)
{
    const litryn_allocator a = litryn_allocator_system();
    const step item = {.level = 1, .length = 4};
    const step inside = {.level = 2, .chunks = 1, .cut = true, .length = 4};
    litryn_content_calls calls;
    CHECK(litryn_content_calls_init(&calls, a) == LITRYN_OK);
    litryn_content_calls_close(&calls);
    CHECK(!litryn_content_calls_innermost(&calls) && !calls.components.length);
    litryn_content_calls_destroy(&calls);
    CHECK(litryn_content_calls_equal(NULL, NULL));
    for (size_t wrong = 0; wrong < 3; ++wrong)
    {
        making m;
        CHECK(begin(&m, a) == LITRYN_OK && add(&m, &item, &inside) == LITRYN_OK &&
              add(&m, &inside, &item) == LITRYN_OK);
        litryn_content_occurrence o = lay(&m.laid, &item, NULL);
        o.level += wrong != 1;
        o.parent = wrong ? SCOPE : o.parent;
        const litryn_result added = litryn_content_occurrences_add(&m.made, &o, SIZE_MAX);
        CHECK(added == (wrong ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK) &&
              (wrong || litryn_content_occurrences_cut(&m.made, &m.build, a, 1, 0) ==
                            LITRYN_ERROR_INVALID_ARGUMENT));
        end(&m);
    }
    making m;
    CHECK(begin(&m, a) == LITRYN_OK && add(&m, &item, &inside) == LITRYN_OK);
    const litryn_content_occurrence o = lay(&m.laid, &inside, NULL);
    CHECK(litryn_content_occurrences_add(&m.made, &o, SIZE_MAX) == LITRYN_OK &&
          add_chunk(&m, &inside, 0) == LITRYN_OK &&
          litryn_content_occurrences_cut(&m.made, &m.build, a, 1, 3) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
    end(&m);
    return true;
}

/* Nothing is taken for a call's that is not what it was met as, or was given. */
static bool uncalled_refused(void)
{
    enum
    {
        WRONG = 11
    };

    const step called = {.level = 1, .kind = CALL, .names = 1, .length = 4};
    const step given = {.level = 2, .kind = GIVEN, .length = 4};
    const step declared = {.level = 2, .kind = DECLARED, .length = 4};
    for (size_t wrong = 0; wrong <= WRONG; ++wrong)
    {
        making m;
        CHECK(begin(&m, litryn_allocator_system()) == LITRYN_OK);
        CHECK(litryn_content_calls_meet(&m.made.calls, 0, NULL) == LITRYN_ERROR_INVALID_ARGUMENT &&
              meet(&m, &called, 1) == LITRYN_ERROR_INVALID_ARGUMENT);
        litryn_content_occurrence x = lay(&m.laid, &called, NULL);
        x.placed = litryn_content_unplaced();
        CHECK(litryn_content_occurrences_add(&m.made, &x, SIZE_MAX) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              meet(&m, &called, 0) == LITRYN_OK);
        litryn_content_occurrence other = x;
        ++other.authored.index;
        CHECK(litryn_content_occurrences_add(&m.made, &other, SIZE_MAX) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              litryn_content_occurrences_add(&m.made, &x, SIZE_MAX) == LITRYN_OK);
        litryn_content_occurrence o = lay(&m.laid, wrong < 6 ? &given : &declared, NULL);
        const size_t through = o.placed.reference_call;
        o.placed = litryn_content_unplaced();
        o.placed.reference_call = through + (wrong == 1);
        o.reference.identity += wrong == 2;
        o.reference.version += wrong == 3;
        o.reference.content.index += wrong == 4;
        o.reference.input_ordinal += wrong == 5;
        o.owner.domain = wrong == 7 ? LITRYN_FLOW_AUTHORED : o.owner.domain;
        o.call = wrong == 8 ? 1 : wrong == 9 ? SIZE_MAX : o.call;
        o.invocation = wrong == 10;
        CHECK(litryn_content_occurrences_add(&m.made, &o, wrong == 11 ? SCOPE : SIZE_MAX) ==
              (wrong % 6 ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK));
        end(&m);
    }
    return true;
}

static bool refusals(void)
{
    CHECK(bound_refused(false) && bound_refused(true) && unopened_refused() && uncalled_refused());
    puts("PASS an occurrence bound to another item's mark or call is refused once that moved, and "
         "one not in what is open, or that is not its call's, always");
    return true;
}

int main(void)
{
    const bool passed = inputs_bind() && refusals() && random_edits();
    for (size_t k = 1; k < 3; ++k)
    {
        litryn_command_binding_destroy(bound[k]);
    }
    return passed ? EXIT_SUCCESS : EXIT_FAILURE;
}
