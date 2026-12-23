#include "content_occurrences.h"
#include "test.h"

#include <stdlib.h>

/* Occurrences of a model text: a scope of two enclosing every item, then groups, each what one of
 * the text's items made, its chunks before the cut that ends it. Every read is compared with the
 * flat records the model lays out. */
enum
{
    SCOPE = 2,
    GROUPS = 700,
    MEMBERS = 5,
    ROUNDS = 40
};

/* A group: its own numbers from its first occurrence, context and item. */
typedef struct group
{
    size_t count, contexts, children, chunks, split; /* Cut again after `split` of its own. */
    unsigned kind;                                   /* What its members are; the text's node. */
    litryn_u32 node;
} group;

typedef struct model
{
    group at[2 * GROUPS];
    size_t count;
} model;

static unsigned long long random_state = 6364136223846793005ull;

static size_t below(size_t n)
{
    random_state ^= random_state << 13;
    random_state ^= random_state >> 7;
    random_state ^= random_state << 17;
    return (size_t)(random_state % n);
}

static group group_new(void)
{
    group g = {.count = below(MEMBERS + 1),
               .contexts = below(3),
               .chunks = 1 + (below(5) == 0),
               .kind = below(4) == 0 ? (unsigned)below(4) + 1 : 0,
               .node = (litryn_u32)below(100000)};
    g.children = g.count != 0;
    g.split = g.count > 2 && below(4) == 0 ? 2 : g.count;
    return g;
}

/* Member k of a group standing at `from`: the first the scope's child, others each under the first
 * or the one before it. */
static litryn_content_occurrence member(const group *g, size_t k, litryn_text_base from)
{
    litryn_content_occurrence o = {
        .owner = {.domain = LITRYN_FLOW_AUTHORED, .occurrence = from.occurrence + k},
        .parent = k ? from.occurrence + (k % 2 ? k - 1 : 0) : 1,
        .edge = k ? k : from.child,
        .call = SIZE_MAX,
        .reference_call = SIZE_MAX,
        .authored = {.index = g->node + (litryn_u32)k},
        .context = k && g->contexts ? from.context : 0};
    if (g->kind && k + 1 == g->count)
    {
        o.owner.domain = g->kind == 1 ? LITRYN_FLOW_AUTHORED : LITRYN_FLOW_GENERATED;
        o.invocation = g->kind == 1;
        o.call = g->kind == 1 ? 3 : SIZE_MAX;
        o.forward = g->kind == 2;
        o.has_reference = g->kind == 2;
        o.reference_call = g->kind == 2 ? 1 : SIZE_MAX;
        o.reference.identity = g->kind == 2 ? 77 : 0;
        o.command = g->kind == 3 ? 5 : 0;
        o.note_mark = g->kind == 4 ? 1 + (k ? from.occurrence : 0) : 0;
    }
    return o;
}

static litryn_text_base past(litryn_text_base at, const group *g)
{
    return (litryn_text_base){.occurrence = at.occurrence + g->count,
                              .context = at.context + g->contexts,
                              .child = at.child + g->children};
}

static const litryn_text_base scope_end = {.occurrence = SCOPE, .context = 1};

static litryn_content_occurrence scope_member(size_t k)
{
    return (litryn_content_occurrence){.owner = {.domain = LITRYN_FLOW_AUTHORED, .occurrence = k},
                                       .parent = k ? 0 : SIZE_MAX,
                                       .call = SIZE_MAX,
                                       .reference_call = SIZE_MAX,
                                       .authored = {.index = 9 + (litryn_u32)k}};
}

typedef struct making
{
    litryn_text_build build;
    litryn_content_occurrences made;
    litryn_allocator lasting;
    litryn_text_base at;
} making;

static litryn_result begin(making *m, litryn_allocator a)
{
    *m = (making){.lasting = a, .at = scope_end};
    litryn_result r = litryn_content_occurrences_init(&m->made, a);
    for (size_t k = 0; r == LITRYN_OK && k < SCOPE; ++k)
    {
        const litryn_content_occurrence o = scope_member(k);
        r = litryn_content_occurrences_add(&m->made, &o);
    }
    return r == LITRYN_OK ? litryn_content_occurrences_cut(&m->made, &m->build, a, 1, 0) : r;
}

static void end(making *m)
{
    litryn_content_occurrences_destroy(&m->made);
    litryn_text_build_destroy(&m->build);
}

static litryn_text_chunk_reach no_reach[1];
static litryn_text_chunk blank = {.references = 1, .reaches = no_reach};

static litryn_result add(making *m, const group *g)
{
    for (size_t k = 0; k < g->count; ++k)
    {
        if (k == g->split)
        {
            const litryn_result r = litryn_content_occurrences_cut(
                &m->made, &m->build, m->lasting, m->at.context, m->at.child + g->children);
            if (r != LITRYN_OK)
            {
                return r;
            }
        }
        const litryn_content_occurrence o = member(g, k, m->at);
        litryn_result r = litryn_content_occurrences_add(&m->made, &o);
        for (size_t c = 0; r == LITRYN_OK && k + 1 == g->split && c < g->chunks; ++c)
        {
            r = litryn_text_build_add(&m->build, m->lasting, &(litryn_text_made){.chunk = &blank});
        }
        if (r != LITRYN_OK)
        {
            return r;
        }
        CHECK(litryn_content_occurrence_same(
            litryn_content_occurrences_get(&m->made, m->at.occurrence + k), &o));
    }
    litryn_result r = LITRYN_OK;
    for (size_t c = 0; r == LITRYN_OK && !g->count && c < g->chunks; ++c)
    {
        r = litryn_text_build_add(&m->build, m->lasting, &(litryn_text_made){.chunk = &blank});
    }
    m->at = past(m->at, g);
    return r == LITRYN_OK ? litryn_content_occurrences_cut(&m->made, &m->build, m->lasting,
                                                           m->at.context, m->at.child)
                          : r;
}

static litryn_result build_whole(making *m, litryn_allocator a, const model *text)
{
    litryn_result r = begin(m, a);
    for (size_t i = 0; r == LITRYN_OK && i < text->count; ++i)
    {
        r = add(m, &text->at[i]);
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

/* The text with groups [start, start + length) of `now` in place of [start, stop) of `was`, the
 * others taken from its sequence. */
static litryn_result build_edited(making *m, litryn_allocator a, const litryn_text_sequence *last,
                                  const model *was, const model *now, size_t start, size_t stop,
                                  size_t length, bool *refused)
{
    const litryn_edit_index source = {0};
    size_t restated = 0;
    *refused = false;
    *m = (making){.lasting = a, .at = scope_end};
    litryn_result r = litryn_content_occurrences_init(&m->made, a);
    r = r == LITRYN_OK ? litryn_text_build_take(&m->build, a, last, 0, chunks_before(was, start),
                                                &source, &restated, refused)
                       : r;
    r = r == LITRYN_OK ? litryn_content_occurrences_taken(&m->made, &m->build) : r;
    m->at = litryn_text_build_next(&m->build);
    for (size_t i = start; r == LITRYN_OK && i < start + length; ++i)
    {
        r = add(m, &now->at[i]);
    }
    r = r == LITRYN_OK && !*refused
            ? litryn_text_build_take(&m->build, a, last, chunks_before(was, stop),
                                     chunks_before(was, was->count), &source, &restated, refused)
            : r;
    r = r == LITRYN_OK ? litryn_content_occurrences_taken(&m->made, &m->build) : r;
    return r == LITRYN_OK && !*refused ? litryn_text_build_finish(&m->build) : r;
}

static bool agrees(const litryn_text_sequence *s, const model *text)
{
    litryn_text_cursor in_order = {0};
    litryn_text_cursor any = {0};
    litryn_text_base at = scope_end;
    for (size_t k = 0; k < SCOPE; ++k)
    {
        const litryn_content_occurrence x = scope_member(k);
        const litryn_content_occurrence got = litryn_content_occurrence_at(s, &in_order, k);
        CHECK(litryn_content_occurrence_same(&x, &got));
    }
    for (size_t i = 0; i < text->count; ++i)
    {
        for (size_t k = 0; k < text->at[i].count; ++k)
        {
            const litryn_content_occurrence x = member(&text->at[i], k, at);
            const size_t n = at.occurrence + k;
            const litryn_content_occurrence got = litryn_content_occurrence_at(s, &in_order, n);
            const litryn_content_occurrence_node node =
                litryn_content_occurrence_node_at(s, &any, n);
            CHECK(litryn_content_occurrence_same(&x, &got) && node.parent == x.parent &&
                  node.call == x.call && node.domain == x.owner.domain &&
                  litryn_authored_handle_equal(node.authored, x.authored));
            const litryn_content_occurrence above =
                litryn_content_occurrence_at(s, &(litryn_text_cursor){0}, x.parent);
            CHECK(litryn_content_occurrence_parent(s, &any, x.parent) == above.parent);
        }
        at = past(at, &text->at[i]);
    }
    const litryn_text_base last = litryn_text_sequence_end(s);
    CHECK(last.occurrence == at.occurrence && last.context == at.context && last.child == at.child);
    const litryn_content_occurrence none = litryn_content_occurrence_at(s, &any, at.occurrence);
    CHECK(none.parent == SIZE_MAX && !litryn_authored_handle_is_valid(none.authored));
    return true;
}

static bool random_edits(void)
{
    static model was;
    static model now;
    was.count = 0;
    while (was.count < GROUPS)
    {
        was.at[was.count++] = group_new();
    }
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    making last;
    CHECK(build_whole(&last, a, &was) == LITRYN_OK && agrees(last.build.made, &was));
    for (size_t round = 0; round < ROUNDS; ++round)
    {
        const size_t start = round % 5 == 0 ? 0 : below(was.count);
        const size_t most = was.count - start < 6 ? was.count - start : 6;
        const size_t stop = round % 7 == 0 ? was.count : start + below(most + 1);
        const size_t length = round % 7 == 0 ? 400 : below(5);
        now.count = 0;
        for (size_t i = 0; i < start; ++i)
        {
            now.at[now.count++] = was.at[i];
        }
        for (size_t i = 0; i < length; ++i)
        {
            now.at[now.count++] = group_new();
        }
        for (size_t i = stop; i < was.count; ++i)
        {
            now.at[now.count++] = was.at[i];
        }
        const size_t live = state.live_count;
        const size_t attempts = state.attempts;
        making warm;
        bool refused = false;
        CHECK(build_edited(&warm, a, last.build.made, &was, &now, start, stop, length, &refused) ==
                  LITRYN_OK &&
              !refused && agrees(warm.build.made, &now));
        making cold;
        CHECK(build_whole(&cold, litryn_allocator_system(), &now) == LITRYN_OK &&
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
    puts("PASS a text's occurrences taken past edits are those made from the text alone, at every "
         "allocation refused");
    return true;
}

/* An occurrence of a parent cut off before it is refused, and one naming another item's mark holds
 * only while nothing before it moved. */
static bool refusals(void)
{
    const litryn_allocator a = litryn_allocator_system();
    static model was;
    static model now;
    was = (model){.count = 3};
    for (size_t i = 0; i < 3; ++i)
    {
        was.at[i] = (group){.count = 2, .children = 1, .chunks = 1, .split = 2};
    }
    making last;
    CHECK(begin(&last, a) == LITRYN_OK && add(&last, &was.at[0]) == LITRYN_OK &&
          add(&last, &was.at[1]) == LITRYN_OK);
    litryn_content_occurrence o = member(&was.at[2], 0, last.at);
    o.note_mark = 1 + SCOPE;
    CHECK(litryn_content_occurrences_add(&last.made, &o) == LITRYN_OK &&
          litryn_text_build_add(&last.build, a, &(litryn_text_made){.chunk = &blank}) ==
              LITRYN_OK &&
          litryn_content_occurrences_cut(&last.made, &last.build, a, 1, 3) == LITRYN_OK &&
          litryn_text_build_finish(&last.build) == LITRYN_OK);
    CHECK(litryn_content_occurrence_at(last.build.made, &(litryn_text_cursor){0}, SCOPE + 4)
              .note_mark == 1 + SCOPE);
    now = was;
    for (size_t more = 0; more < 2; ++more)
    {
        now.at[1].count = 2 + more;
        now.at[1].split = 2 + more;
        making warm;
        bool refused = false;
        CHECK(build_edited(&warm, a, last.build.made, &was, &now, 1, 2, 1, &refused) == LITRYN_OK &&
              refused == (more != 0));
        end(&warm);
    }
    end(&last);
    CHECK(begin(&last, a) == LITRYN_OK && add(&last, &was.at[0]) == LITRYN_OK &&
          add(&last, &was.at[1]) == LITRYN_OK);
    o = member(&was.at[2], 0, last.at);
    o.parent = SCOPE;
    CHECK(litryn_content_occurrences_add(&last.made, &o) == LITRYN_OK &&
          litryn_content_occurrences_cut(&last.made, &last.build, a, 1, 3) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
    end(&last);
    puts("PASS an occurrence bound to another item's is refused once that moved, and one under an "
         "item cut off always");
    return true;
}

int main(void)
{
    return refusals() && random_edits() ? EXIT_SUCCESS : EXIT_FAILURE;
}
