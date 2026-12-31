/* What planned edits make of a source and all that is read from it (src/planned_revision.h): a plan
 * leaves the revision as it was, whether it is made, refused or fails, and the commit that takes it
 * stands where the commit that reads the edits itself does. A revision entered and gone on from
 * reads as its source does at each step, and is left as it was. */
#include "authored_check.h"
#include "authored_edit.h"
#include "authored_lower.h"
#include "edit_map.h"
#include "planned_revision.h"
#include "source_edits.h"
#include "source_internal.h"
#include "syntax_internal.h"
#include "test.h"
#include "test_syntax_check.h"
#include "token_store.h"

#define SOURCE_ID UINT64_C(817)

typedef struct document
{
    litryn_source *source;
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
    litryn_authored_result *authored;
    litryn_authored_sidecar *sidecar;
} document;

static litryn_revision revision_of(const document *d)
{
    return (litryn_revision){.source = d->source,
                             .id = {SOURCE_ID},
                             .tokens = d->tokens,
                             .syntax = d->syntax,
                             .authored = d->authored,
                             .sidecar = d->sidecar};
}

static void close_document(document *d)
{
    litryn_authored_sidecar_destroy(d->sidecar);
    litryn_authored_result_destroy(d->authored);
    litryn_syntax_tree_destroy(d->syntax);
    litryn_token_stream_destroy(d->tokens);
    litryn_source_destroy(d->source);
    *d = (document){0};
}

static void open_document(document *d, litryn_allocator allocator, const char *bytes, size_t length)
{
    *d = (document){0};
    CHECK(litryn_source_create(allocator, bytes, length, &d->source) == LITRYN_OK &&
          litryn_token_stream_create(allocator, &d->tokens) == LITRYN_OK &&
          litryn_syntax_tree_create(allocator, &d->syntax) == LITRYN_OK &&
          litryn_token_stream_lex(d->tokens, d->source, 1) == LITRYN_OK &&
          litryn_syntax_tree_parse(d->syntax, d->source, d->tokens, 1) == LITRYN_OK &&
          litryn_authored_update_initialize(allocator, d->source, d->syntax,
                                            (litryn_source_id){SOURCE_ID}, &d->authored,
                                            &d->sidecar, NULL) == LITRYN_OK);
}

/* The syntax that reading the source whole gives, at its revision: the document's tokens and its
 * syntax are those. */
static litryn_syntax_tree *syntax_whole(const document *d)
{
    const litryn_allocator a = litryn_allocator_system();
    const litryn_u64 revision = litryn_source_revision(d->source);
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *syntax = NULL;
    CHECK(litryn_token_stream_create(a, &tokens) == LITRYN_OK &&
          litryn_syntax_tree_create(a, &syntax) == LITRYN_OK &&
          litryn_token_stream_lex(tokens, d->source, revision) == LITRYN_OK &&
          litryn_syntax_tree_parse(syntax, d->source, tokens, revision) == LITRYN_OK);
    CHECK(litryn_token_stream_count(d->tokens) == litryn_token_stream_count(tokens));
    CHECK(litryn_blocks_check(&d->tokens->tokens) == LITRYN_OK &&
          litryn_blocks_check(&d->syntax->records) == LITRYN_OK &&
          litryn_blocks_check(&d->syntax->ledger) == LITRYN_OK);
    CHECK(test_syntax_equal(d->syntax, syntax));
    litryn_token_stream_destroy(tokens);
    return syntax;
}

/* All that is read from the source is what reading it whole gives, at its revision. */
static void whole(const document *d)
{
    const litryn_allocator a = litryn_allocator_system();
    litryn_syntax_tree *const syntax = syntax_whole(d);
    litryn_authored_result *authored = NULL;
    bool equal = false;
    size_t problems = 0;
    CHECK(litryn_authored_lower_full(a, d->source, syntax, (litryn_source_id){SOURCE_ID},
                                     &authored) == LITRYN_OK);
    CHECK(litryn_authored_result_check(d->authored) == LITRYN_OK &&
          litryn_authored_result_equal(d->authored, authored, &equal) == LITRYN_OK && equal);
    CHECK(litryn_source_problems(a, d->source, (litryn_source_id){SOURCE_ID}, &problems) ==
              LITRYN_OK &&
          problems == litryn_revision_problems(d->syntax, d->authored));
    litryn_authored_result_destroy(authored);
    litryn_syntax_tree_destroy(syntax);
}

/* A revision's identities and its source, to be found again after a plan. */
typedef struct standing
{
    document held;
    litryn_u64 revision;
    litryn_source_node_id root;
    size_t length, tokens, problems;
} standing;

static standing standing_of(const document *d)
{
    return (standing){*d,
                      litryn_source_revision(d->source),
                      d->source->root,
                      litryn_source_length(d->source),
                      litryn_token_stream_count(d->tokens),
                      litryn_revision_problems(d->syntax, d->authored)};
}

static bool stands(const document *d, const standing *s)
{
    return !memcmp(d, &s->held, sizeof(*d)) && litryn_source_revision(d->source) == s->revision &&
           d->source->root == s->root && litryn_source_length(d->source) == s->length &&
           litryn_token_stream_count(d->tokens) == s->tokens &&
           litryn_revision_problems(d->syntax, d->authored) == s->problems;
}

/* A node of a syntax that has bytes, `round` a number made of the kinds of those it is in and of
 * their names, which stand before it in them. */
typedef struct seen
{
    size_t start, length, kind, round;
} seen;

static size_t name_seen(const document *d, const litryn_syntax_node_info *name)
{
    unsigned char bytes[64];
    const size_t length = name->length < sizeof(bytes) ? name->length : sizeof(bytes);
    size_t seen_so = 1;
    CHECK(litryn_source_copy(d->source, litryn_source_revision(d->source), name->start, length,
                             bytes) == LITRYN_OK);
    for (size_t i = 0; i < length; ++i)
    {
        seen_so = seen_so * 257 + bytes[i];
    }
    return seen_so;
}

static void see(const document *d, size_t id, size_t round, litryn_vector *out)
{
    const litryn_syntax_tree *syntax = d->syntax;
    litryn_syntax_node_info info;
    CHECK(litryn_syntax_tree_node(syntax, id, &info) == LITRYN_OK);
    const seen one = {info.start, info.length, (size_t)info.kind, round};
    CHECK(!info.length || litryn_vector_push(out, &one, sizeof(one)) == LITRYN_OK);
    round = round * 131 + (size_t)info.kind + 1;
    size_t child = LITRYN_SYNTAX_NONE;
    CHECK(litryn_syntax_tree_first_child(syntax, id, &child) == LITRYN_OK);
    while (child != LITRYN_SYNTAX_NONE)
    {
        see(d, child, round, out);
        CHECK(litryn_syntax_tree_node(syntax, child, &info) == LITRYN_OK);
        round = info.kind == LITRYN_SYNTAX_NAME || info.kind == LITRYN_SYNTAX_QUALIFIED_NAME
                    ? round * 131 + name_seen(d, &info)
                    : round;
        CHECK(litryn_syntax_tree_next_sibling(syntax, child, &child) == LITRYN_OK);
    }
}

static litryn_vector seen_of(const document *d)
{
    litryn_vector all;
    CHECK(litryn_vector_init(&all, litryn_allocator_system(), sizeof(seen), _Alignof(seen)) ==
          LITRYN_OK);
    see(d, litryn_syntax_tree_root(d->syntax), 0, &all);
    return all;
}

/* Each change lies in what was read again, and a node that begins outside that is the one it was,
 * in the nodes it was in, of the names they had: longer or shorter by what was read again in it. */
static void check_reread(const litryn_text_transition *t, const litryn_vector *before,
                         const document *d, const litryn_vector *reread)
{
    const litryn_edit_range *ranges = reread->data;
    litryn_vector after = seen_of(d);
    const seen *was = before->data;
    const seen *now = after.data;
    size_t growth = 0;
    for (size_t k = 0; k < reread->length; ++k)
    {
        CHECK(ranges[k].start <= ranges[k].end && (!k || ranges[k - 1].end <= ranges[k].start));
        growth += ranges[k].length - (ranges[k].end - ranges[k].start);
    }
    CHECK(growth == t->new_length - t->old_length);
    for (size_t i = 0; i < t->count; ++i)
    {
        bool in = false;
        for (size_t k = 0; k < reread->length; ++k)
        {
            in = in || (ranges[k].start <= t->changes[i].old_start &&
                        t->changes[i].old_start + t->changes[i].old_length <= ranges[k].end);
        }
        CHECK(in);
    }
    for (size_t i = 0; i < before->length; ++i)
    {
        seen sought = was[i];
        bool again = false;
        for (size_t k = 0; k < reread->length; ++k)
        {
            const size_t more = ranges[k].length - (ranges[k].end - ranges[k].start);
            again = again || (ranges[k].start <= was[i].start && was[i].start < ranges[k].end);
            sought.start += ranges[k].end <= was[i].start ? more : 0;
            sought.length +=
                ranges[k].start > was[i].start && ranges[k].end <= was[i].start + was[i].length
                    ? more
                    : 0;
        }
        bool found = again;
        for (size_t j = 0; !found && j < after.length; ++j)
        {
            found = !memcmp(&now[j], &sought, sizeof(sought));
        }
        CHECK(found);
    }
    litryn_vector_destroy(&after);
}

/* The edits commit in `d`, read as they are or taken from `plan`. */
static litryn_authored_update_measurement commit(document *d, const litryn_source_edit *edits,
                                                 size_t count, litryn_planned_revision *plan)
{
    enum
    {
        MOST = 4
    };

    litryn_text_change changes[MOST];
    CHECK(count <= MOST);
    for (size_t i = 0; i < count; ++i)
    {
        changes[i] =
            (litryn_text_change){edits[i].start, edits[i].delete_length, edits[i].insert_length};
    }
    const litryn_u64 revision = litryn_source_revision(d->source);
    const size_t length = litryn_source_length(d->source);
    litryn_vector before = plan ? (litryn_vector){0} : seen_of(d);
    CHECK(litryn_source_apply(d->source, revision, edits, count) == LITRYN_OK);
    const litryn_text_transition t = {revision, litryn_source_revision(d->source),
                                      length,   litryn_source_length(d->source),
                                      changes,  count};
    const litryn_revision now = revision_of(d);
    litryn_authored_result *authored = NULL;
    litryn_authored_sidecar *sidecar = NULL;
    litryn_authored_update_measurement work;
    if (plan)
    {
        litryn_planned_revision_take(plan, &now, &authored, &sidecar, &work);
        CHECK(!litryn_planned_revision_is(plan, litryn_source_revision(d->source), edits, count));
    }
    else
    {
        litryn_vector reread;
        CHECK(litryn_vector_init(&reread, litryn_allocator_system(), sizeof(litryn_edit_range),
                                 _Alignof(litryn_edit_range)) == LITRYN_OK);
        CHECK(litryn_revision_update(&now, &t, &authored, &sidecar, &work, &reread) == LITRYN_OK);
        check_reread(&t, &before, d, &reread);
        litryn_vector_destroy(&before);
        litryn_vector_destroy(&reread);
    }
    litryn_planned_revision_destroy(plan);
    litryn_authored_sidecar_destroy(d->sidecar);
    litryn_authored_result_destroy(d->authored);
    d->authored = authored;
    d->sidecar = sidecar;
    return work;
}

static size_t draw(litryn_u32 *random, size_t bound)
{
    *random = *random * UINT32_C(1664525) + UINT32_C(1013904223);
    return (size_t)(*random >> 8) % bound;
}

static const char text[] =
    "\\paginate(a){\nOne.\n\n\\block(style: quote){Two\n\n\\list{\n\\item{three}\n"
    "\\item{four\n\nfive\n\n\\list{\n\\item{six \\strong{seven}}\n\\item{eight}\n}\n}\n"
    "\\item{nine}\n}\n\nten\\footnote{eleven\n\ntwelve}}\n\n\\table{\\row{a | b}\n"
    "\\row{\\cell{c\n\nd} | e}}\n\nThirteen.\n}\n\nAfter.\n";

static const char *const insertions[] = {"x",
                                         "\n\n",
                                         "\n",
                                         " ",
                                         "\\strong{y}",
                                         "\\item{new}\n",
                                         "}",
                                         "{",
                                         "\\block{",
                                         "[[",
                                         "\\list{\\item{z}}",
                                         "% c\n",
                                         "\\footnote{n}",
                                         "|",
                                         "\\document\n",
                                         "",
                                         "\\heading{\\heading{h}}",
                                         ""};

/* One to three edits of `d`, apart, and the bytes they take away. */
static size_t draw_edits(const document *d, litryn_u32 *random, litryn_source_edit edits[3],
                         litryn_source_edit back[3], char removed[3][8])
{
    const size_t length = litryn_source_length(d->source);
    size_t count = draw(random, 3) == 0 ? 2 : 1;
    count += draw(random, 9) == 0;
    size_t from = 0;
    size_t moved = 0; /* Modular. */
    for (size_t i = 0; i < count; ++i)
    {
        const size_t end = length * (i + 1) / count;
        const size_t start = from + draw(random, end - from + 1);
        const size_t most = end - start < 6 ? end - start : 6;
        const size_t taken = draw(random, 4) != 0 ? 0 : draw(random, most + 1);
        const char *insert = insertions[draw(random, sizeof(insertions) / sizeof(insertions[0]))];
        CHECK(litryn_source_copy(d->source, litryn_source_revision(d->source), start, taken,
                                 removed[i]) == LITRYN_OK);
        edits[i] = (litryn_source_edit){start, taken, insert, strlen(insert)};
        back[i] = (litryn_source_edit){start + moved, strlen(insert), removed[i], taken};
        moved += strlen(insert) - taken;
        from = start + taken + (start + taken < end);
    }
    return count;
}

/* Replacing the next paragraph can put new text in an unfinished command,
 * even when a separate edit moves the whole command. Both reads must notice. */
static void arguments_at_a_moved_edit(void)
{
    static const char bytes[] = "\\paginate(main){Hi.\n\n\\heading(\n\n\\blankline\n\nAfter.}";
    const size_t first = (size_t)(strstr(bytes, "Hi.") - bytes);
    const size_t next = (size_t)(strstr(bytes, "\\blankline") - bytes);
    const size_t rest = (size_t)(strstr(bytes, "After.") - bytes);
    const litryn_allocator a = litryn_allocator_system();
    document d;
    open_document(&d, a, bytes, sizeof(bytes) - 1);
    const standing before = standing_of(&d);
    const litryn_revision now = revision_of(&d);
    for (size_t i = 0; i < 4; ++i)
    {
        const bool taken = i < 2;
        const size_t at = taken ? next : rest;
        const litryn_source_edit edits[] = {{first, 2, i % 2 ? "H" : "Hello", i % 2 ? 1 : 5},
                                            {at, sizeof(bytes) - 2 - at, "New", 3}};
        litryn_planned_revision *plan = NULL;
        litryn_edit_problems full = {0};
        CHECK(litryn_planned_revision_make(a, &now, edits, 2, &plan) == LITRYN_OK &&
              stands(&d, &before));
        const litryn_edit_problems read = litryn_planned_revision_problems(plan);
        CHECK(litryn_planned_problems(a, &now, edits, 2, &full) == LITRYN_OK &&
              stands(&d, &before) && full.before == before.problems && full.before == full.after &&
              read.before == full.before && read.after == full.after);
        CHECK(full.extends_arguments == taken && read.extends_arguments == taken);
        litryn_planned_revision_destroy(plan);
    }
    close_document(&d);
}

/* Random edits planned, some let go and some planned twice, and committed by the plan in one
 * document and as they are in another. */
static void plans_are_what_commits(void)
{
    static test_allocator_state state;
    const size_t steps = test_size_reduced() ? 60 : 600;
    litryn_u32 random = UINT32_C(0x2b7e1516);
    size_t taken = 0;
    size_t worse = 0;
    size_t unchanged = 0;
    document d;
    document plain;
    open_document(&d, test_allocator_make(&state), text, sizeof(text) - 1);
    open_document(&plain, litryn_allocator_system(), text, sizeof(text) - 1);
    for (size_t step = 0; step < steps; ++step)
    {
        litryn_source_edit edits[3];
        litryn_source_edit back[3];
        char removed[3][8];
        const size_t count = draw_edits(&d, &random, edits, back, removed);
        const standing before = standing_of(&d);
        const litryn_revision now = revision_of(&d);
        litryn_planned_revision *plan = NULL;
        litryn_edit_problems full = {0};
        const size_t live = state.live_bytes;
        CHECK(litryn_planned_revision_make(test_allocator_make(&state), &now, edits, count,
                                           &plan) == LITRYN_OK &&
              stands(&d, &before));
        const litryn_edit_problems read = litryn_planned_revision_problems(plan);
        CHECK(litryn_planned_problems(litryn_allocator_system(), &now, edits, count, &full) ==
                  LITRYN_OK &&
              stands(&d, &before) && full.before == before.problems && full.before == read.before &&
              full.after == read.after && full.extends_arguments == read.extends_arguments);
        worse += full.after > full.before;
        const bool moves = litryn_planned_revision_is(plan, before.revision, edits, count);
        CHECK(!litryn_planned_revision_is(plan, before.revision + 1, edits, count) &&
              !litryn_planned_revision_is(plan, before.revision, edits, count - 1) &&
              !litryn_planned_revision_is(NULL, before.revision, edits, count));
        if (edits[0].insert_length)
        {
            char other[32];
            litryn_source_edit changed[3];
            memcpy(other, edits[0].insert, edits[0].insert_length);
            memcpy(changed, edits, sizeof(edits));
            changed[0].insert = other;
            CHECK(litryn_planned_revision_is(plan, before.revision, changed, count) == moves);
            other[edits[0].insert_length - 1] = '#';
            CHECK(!litryn_planned_revision_is(plan, before.revision, changed, count));
        }
        if (!moves || draw(&random, 3) == 0)
        {
            /* Let go: the revision goes on as if it had not been planned. */
            litryn_planned_revision_destroy(plan);
            plan = NULL;
            CHECK(stands(&d, &before) && state.live_bytes == live);
            unchanged += !moves;
            if (!moves)
            {
                whole(&d);
                continue;
            }
            if (draw(&random, 2) == 0)
            {
                CHECK(litryn_planned_revision_make(test_allocator_make(&state), &now, edits, count,
                                                   &plan) == LITRYN_OK);
            }
        }
        taken += plan != NULL;
        litryn_authored_update_measurement by_plan = commit(&d, edits, count, plan);
        litryn_authored_update_measurement by_edit = commit(&plain, edits, count, NULL);
        CHECK(by_plan.reason == by_edit.reason && by_plan.body_spliced == by_edit.body_spliced &&
              by_plan.body_span_count == by_edit.body_span_count &&
              (!by_edit.body_span_count ||
               !memcmp(by_plan.body_spans, by_edit.body_spans,
                       by_edit.body_span_count * sizeof(by_edit.body_spans[0]))) &&
              litryn_source_revision(d.source) == litryn_source_revision(plain.source));
        whole(&d);
        if (step % 2 || full.after)
        {
            const litryn_revision then = revision_of(&d);
            plan = NULL;
            CHECK(litryn_planned_revision_make(test_allocator_make(&state), &then, back, count,
                                               &plan) == LITRYN_OK);
            commit(&d, back, count, plan);
            commit(&plain, back, count, NULL);
            whole(&d);
        }
    }
    CHECK(taken > steps / 3 && worse > steps / 10 && unchanged > 0);
    close_document(&plain);
    close_document(&d);
    CHECK(state.live_count == 0 && state.live_bytes == 0 && !state.metadata_error);
}

/* Each allocation of a plan failing in turn: nothing made, the revision as it was. */
static void failures_leave_the_revision(void)
{
    static const struct
    {
        const char *at;
        size_t past, taken;
        const char *insert;
    } edits[] = {{"One", 2, 0, "x"},           {"Two", 3, 0, "\n\n"},    {"three}\n", 5, 9, " "},
                 {"seven", 0, 5, "\\emph{s}"}, {"Thirteen.", 4, 0, "}"}, {"{a | b", 1, 3, ""}};

    static test_allocator_state state;
    document d;
    size_t failures = 0;
    open_document(&d, test_allocator_make(&state), text, sizeof(text) - 1);
    for (size_t i = 0; i < sizeof(edits) / sizeof(edits[0]); ++i)
    {
        const litryn_source_edit edit = {(size_t)(strstr(text, edits[i].at) - text) + edits[i].past,
                                         edits[i].taken, edits[i].insert, strlen(edits[i].insert)};
        const litryn_revision now = revision_of(&d);
        const standing before = standing_of(&d);
        litryn_result r = LITRYN_ERROR_OUT_OF_MEMORY;
        for (size_t ordinal = 1; r != LITRYN_OK; ++ordinal)
        {
            litryn_planned_revision *plan = NULL;
            const size_t live = state.live_bytes;
            state.fail_on_attempt = state.attempts + ordinal;
            r = litryn_planned_revision_make(test_allocator_make(&state), &now, &edit, 1, &plan);
            state.fail_on_attempt = 0;
            failures += r != LITRYN_OK;
            CHECK((r == LITRYN_OK) == (plan != NULL) &&
                  (r == LITRYN_OK || r == LITRYN_ERROR_OUT_OF_MEMORY) && ordinal < 8192);
            CHECK(stands(&d, &before));
            if (ordinal % 16 == 1 || r == LITRYN_OK)
            {
                whole(&d);
            }
            litryn_planned_revision_destroy(plan);
            CHECK(state.live_bytes == live);
        }
    }
    CHECK(failures > 100);
    close_document(&d);
    CHECK(state.live_count == 0 && state.live_bytes == 0 && !state.metadata_error);
}

/* The document's source, in memory that is the caller's. */
static char *bytes_of(const litryn_source *source, size_t *length)
{
    *length = litryn_source_length(source);
    char *const bytes = malloc(*length + 1);
    CHECK(bytes && litryn_source_copy(source, litryn_source_revision(source), 0, *length, bytes) ==
                       LITRYN_OK);
    return bytes;
}

/* A revision entered by random edits and gone on from by others, each made where the last ones
 * leave the source: it reads as its source at every step, one edit stands for them all, and left
 * it is as it was, wherever a step's allocation failed. */
static void steps_are_taken_back(void)
{
    static test_allocator_state state;
    const size_t walks = test_size_reduced() ? 60 : 300;
    litryn_u32 random = UINT32_C(0x3c6ef372);
    size_t failures = 0;
    size_t steps = 0;
    document d;
    open_document(&d, test_allocator_make(&state), text, sizeof(text) - 1);
    for (size_t walk = 0; walk < walks; ++walk)
    {
        litryn_source_edit edits[3];
        litryn_source_edit back[3];
        char removed[3][8];
        const standing before = standing_of(&d);
        litryn_revision now = revision_of(&d);
        const size_t live = state.live_bytes;
        const bool lowered = draw(&random, 2) != 0;
        const size_t fails = draw(&random, 3) == 0 ? draw(&random, 40) + 1 : 0;
        litryn_planned_revision *plan = NULL;
        size_t length = 0;
        char *const bytes = bytes_of(d.source, &length);
        size_t count = draw_edits(&d, &random, edits, back, removed);
        litryn_source_edit all = {.start = edits[0].start};
        if (!lowered)
        {
            now.authored = NULL;
            now.sidecar = NULL;
        }
        CHECK(litryn_planned_revision_enter(test_allocator_make(&state), &now, edits, count,
                                            &plan) == LITRYN_OK);
        CHECK(!lowered == !litryn_planned_revision_authored(plan) ||
              litryn_source_revision(d.source) == before.revision);
        litryn_edits_span(edits, count, &all);
        litryn_syntax_tree_destroy(syntax_whole(&d));
        litryn_result r = LITRYN_OK;
        for (size_t left = draw(&random, 6); r == LITRYN_OK && left; --left)
        {
            count = draw_edits(&d, &random, edits, back, removed);
            state.fail_on_attempt = left == 1 && fails ? state.attempts + fails : 0;
            r = litryn_planned_revision_go_on(plan, &now, edits, count);
            state.fail_on_attempt = 0;
            CHECK(r == LITRYN_OK || (r == LITRYN_ERROR_OUT_OF_MEMORY && fails));
            failures += r != LITRYN_OK;
            if (r == LITRYN_OK)
            {
                ++steps;
                litryn_edits_span(edits, count, &all);
                litryn_syntax_tree_destroy(syntax_whole(&d));
            }
        }
        size_t made = 0;
        char *const now_bytes = bytes_of(d.source, &made);
        litryn_planned_revision_leave(plan, &now);
        litryn_planned_revision_destroy(plan);
        CHECK(stands(&d, &before) && state.live_bytes == live);
        whole(&d);
        if (r == LITRYN_OK)
        {
            CHECK(all.start + all.delete_length <= length &&
                  made == length - all.delete_length + all.insert_length &&
                  !memcmp(now_bytes, bytes, all.start) &&
                  !memcmp(now_bytes + all.start + all.insert_length,
                          bytes + all.start + all.delete_length,
                          length - all.start - all.delete_length));
        }
        free(now_bytes);
        free(bytes);
        /* The source grows now and then, so that what is added finds room or has to make it. */
        bool same = true;
        count = draw_edits(&d, &random, edits, back, removed);
        CHECK(litryn_edits_same(d.source, litryn_source_revision(d.source), edits, count, &same) ==
              LITRYN_OK);
        if (!same)
        {
            commit(&d, edits, count, NULL);
            commit(&d, back, count, NULL);
        }
    }
    CHECK(steps > walks && failures > walks / 10);
    close_document(&d);
    CHECK(state.live_count == 0 && state.live_bytes == 0 && !state.metadata_error);
}

/* A plan reads what the edit changes, however long the text is. */
/* Every locally admitted trial expands exactly one raw leaf. Read the resulting source
 * independently and compare every node, including at the edges of lines and commands. */
static void raw_trials(void)
{
    static const char source[] = "\\paginate(body){\n"
                                 "First. \\strong{Plain!} \\space()X\n"
                                 "-- comment\n"
                                 "Y \\{hello\\} ^{up} - Z.\n\n"
                                 "\\table{\\row{One | Two}}\n"
                                 "End.}";
    static const char *const pieces[] = {"Word",    " more", "x ",  "é", "?",  "^", "_",
                                         "[[",      "]",     "(n)", "=", ".",  "-", "-- ",
                                         "\\space", "{",     "}",   "|", "\r", "\n"};
    test_allocator_state state = {0};
    const litryn_allocator allocator = test_allocator_make(&state);
    document old;
    open_document(&old, allocator, source, sizeof(source) - 1);
    CHECK(!litryn_revision_problems(old.syntax, old.authored));
    const size_t count = litryn_syntax_tree_node_count(old.syntax);
    size_t accepted = 0;
    for (size_t at = 0; at < sizeof(source); ++at)
    {
        for (size_t i = 0; i < sizeof(pieces) / sizeof(*pieces); ++i)
        {
            const size_t n = strlen(pieces[i]);
            const litryn_source_edit edit = {at, 0, pieces[i], n};
            if (!litryn_edit_stays_in_prose(old.source, old.syntax, &edit))
            {
                continue;
            }
            char bytes[sizeof(source) + 32];
            CHECK(n <= sizeof(bytes) - sizeof(source));
            memcpy(bytes, source, at);
            memcpy(bytes + at, pieces[i], n);
            memcpy(bytes + at + n, source + at, sizeof(source) - at);
            document next;
            open_document(&next, allocator, bytes, sizeof(source) - 1 + n);
            CHECK(!litryn_revision_problems(next.syntax, next.authored) &&
                  litryn_syntax_tree_node_count(next.syntax) == count);
            size_t changed = 0;
            for (size_t k = 0; k < count; ++k)
            {
                litryn_syntax_node_info before;
                litryn_syntax_node_info after;
                CHECK(litryn_syntax_tree_node(old.syntax, k, &before) == LITRYN_OK &&
                      litryn_syntax_tree_node(next.syntax, k, &after) == LITRYN_OK &&
                      before.kind == after.kind && before.child_count == after.child_count &&
                      before.flags == after.flags);
                if (before.length != after.length)
                {
                    CHECK(before.start <= at && at <= before.start + before.length &&
                          after.start == before.start && after.length == before.length + n);
                    if (before.slice_count)
                    {
                        CHECK(before.kind == LITRYN_SYNTAX_RAW_CONTENT);
                        ++changed;
                    }
                }
                else if (before.slice_count)
                {
                    CHECK(after.start == before.start + (before.start >= at ? n : 0));
                }
            }
            CHECK(changed == 1);
            ++accepted;
            close_document(&next);
        }
    }
    close_document(&old);
    CHECK(accepted && !state.live_count && !state.metadata_error);
}

/* One approved spelling per input. Undo may expose only a cut which is still
 * prose in the original receiver, including across a new paragraph. */
static void undo_in_prose(void)
{
    static const char source[] = "\\paginate(body){\\quote{leftRIGHT}}";
    static const char insert[] = "Blue\\strong{red}Bé.\n\nEnd";
    test_allocator_state state = {0};
    const litryn_allocator allocator = test_allocator_make(&state);
    document d;
    open_document(&d, allocator, source, strlen(source));
    const litryn_revision now = revision_of(&d);
    litryn_source_edit edit = {sizeof(source) - sizeof("RIGHT}}"), 0, insert, sizeof(insert) - 1};
    litryn_planned_revision *plan = NULL;
    CHECK(litryn_planned_revision_make(allocator, &now, &edit, 1, &plan) == LITRYN_OK);
    const size_t after_word = sizeof("Blue") - 1;
    const size_t after_style = sizeof("Blue\\strong{red}") - 1;
    const size_t ends[] = {after_word, after_style + sizeof("Bé.") - 1, sizeof(insert) - 2};
    CHECK(litryn_planned_revision_text_ends(plan, ends, 3));
    CHECK(!litryn_planned_revision_text_ends(plan, NULL, 3) &&
          !litryn_planned_revision_text_ends(plan, ends, 0) &&
          !litryn_planned_revision_text_ends(NULL, ends, 3));
    const size_t bad[] = {0,           after_word + 3,  after_style - 2,
                          after_style, after_style + 2, sizeof(insert) - 1,
                          SIZE_MAX};
    for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); ++i)
    {
        CHECK(!litryn_planned_revision_text_ends(plan, bad + i, 1));
    }
    const size_t reverse[] = {ends[1], ends[0]}, twice[] = {ends[0], ends[0]};
    CHECK(!litryn_planned_revision_text_ends(plan, reverse, 2) &&
          !litryn_planned_revision_text_ends(plan, twice, 2));
    litryn_planned_revision_destroy(plan);
    edit.delete_length = 1;
    CHECK(litryn_planned_revision_make(allocator, &now, &edit, 1, &plan) == LITRYN_OK);
    CHECK(!litryn_planned_revision_text_ends(plan, ends, 3));
    litryn_planned_revision_destroy(plan);
    close_document(&d);
    CHECK(!state.live_count && !state.metadata_error);
}

static void a_plan_costs_its_edit(void)
{
    enum
    {
        PARAGRAPHS = 200,
        LONGER = 20
    };

    static const char one[] = "A paragraph of some words, \\emph{one} among them.\n\n";
    size_t attempts[2][3];
    size_t nodes[2][3];
    for (size_t size = 0; size < 2; ++size)
    {
        const size_t count = size ? PARAGRAPHS * LONGER : PARAGRAPHS;
        const size_t length = count * (sizeof(one) - 1);
        static const char open[] = "\\paginate(a){\n";
        char *bytes = malloc(sizeof(open) + length + 1);
        CHECK(bytes);
        memcpy(bytes, open, sizeof(open) - 1);
        for (size_t i = 0; i < count; ++i)
        {
            memcpy(bytes + sizeof(open) - 1 + i * (sizeof(one) - 1), one, sizeof(one) - 1);
        }
        bytes[sizeof(open) - 1 + length] = '}';
        static test_allocator_state state;
        document d;
        open_document(&d, test_allocator_make(&state), bytes, sizeof(open) + length);
        free(bytes);
        for (size_t i = 0; i < 3; ++i)
        {
            const size_t at = sizeof(open) - 1 + (count - 1) * i / 2 * (sizeof(one) - 1) + 12;
            const litryn_source_edit edit = {at, 0, "\n\n", 2};
            const litryn_revision now = revision_of(&d);
            litryn_planned_revision *plan = NULL;
            attempts[size][i] = state.attempts;
            CHECK(litryn_planned_revision_make(test_allocator_make(&state), &now, &edit, 1,
                                               &plan) == LITRYN_OK);
            attempts[size][i] = state.attempts - attempts[size][i];
            nodes[size][i] = commit(&d, &edit, 1, plan).lowering.syntax_nodes;
            CHECK(nodes[size][i] && nodes[size][i] < 200);
        }
        whole(&d);
        close_document(&d);
        CHECK(state.live_count == 0 && !state.metadata_error);
    }
    for (size_t i = 0; i < 3; ++i)
    {
        /* The trees are deeper by the length's logarithm, and each place one of them is put
         * together at makes a few paths of it again. */
        CHECK(attempts[1][i] <= attempts[0][i] + 90 && nodes[1][i] <= nodes[0][i] + 8);
    }
}

int main(void)
{
    arguments_at_a_moved_edit();
    puts("PASS text taken by unfinished arguments after earlier edits move the command");
    plans_are_what_commits();
    puts("PASS a plan leaves the revision as it was, and its commit is the ordinary commit's");
    failures_leave_the_revision();
    puts("PASS each allocation of a plan failing in turn leaves the revision as it was");
    steps_are_taken_back();
    puts("PASS a revision gone on from reads as its source at each step, and is left as it was");
    raw_trials();
    puts("PASS locally admitted insertions extend a single raw leaf in a fresh parse");
    undo_in_prose();
    puts("PASS Undo cuts end in prose in the original receiver");
    a_plan_costs_its_edit();
    puts("PASS a plan costs its edit at any length");
    return EXIT_SUCCESS;
}
