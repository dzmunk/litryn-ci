/* What is wrong with a document, in a list (app/document_problems.h). */
#include "authored_update.h"
#include "command_fixture.h"
#include "document_problems.h"
#include "preview_policy.h"
#include "problems_told.h"
#include "publication_compile.h"
#include "syntax_evidence.h"
#include <stdio.h>

/* A text, its graph, and the stories by which each text of it is evaluated once. */
typedef struct built
{
    fixture f;
    litryn_publishing_report graph;
    litryn_vector texts;
} built;

/* What Lua would give is a stand-in. */
static built build(const char *text)
{
    built b;
    litryn_publishing_lua_values *values = NULL;
    CHECK(create(&b.f, text, 0));
    CHECK(litryn_publishing_lua_values_create(litryn_allocator_system(), &values) == LITRYN_OK);
    litryn_publishing_lua_values_stand_in(values);
    CHECK(litryn_publishing_build_values(litryn_allocator_system(), b.f.source, source_id,
                                         b.f.authored, NULL, NULL, NULL, values, NULL, NULL,
                                         &b.graph) == LITRYN_OK);
    litryn_publishing_lua_values_destroy(values);
    CHECK(b.graph.result);
    CHECK(litryn_vector_init(&b.texts, litryn_allocator_system(), sizeof(size_t),
                             _Alignof(size_t)) == LITRYN_OK);
    CHECK(litryn_document_texts(b.graph.result, &b.texts) == LITRYN_OK);
    return b;
}

static void leave(built *b)
{
    litryn_vector_destroy(&b->texts);
    litryn_publishing_report_destroy(&b->graph);
    destroy(&b->f);
}

/* Text that many pages or uses show is evaluated by the first copy alone, and what no page shows
 * not at all. */
static void each_text_once(void)
{
    static const char source[] =
        "\\artwork(card, inputs: (w: 3in)){\\frame(box, width: w, height: 1in){Card}}\n"
        "\\artwork(spare){\\frame(none, width: 1in, height: 1in){Spare}}\n"
        "\\page(p){\\card(w: 2in)\\card(y: 1in)\\card(y: 2in)}\n"
        "\\page(q){\\card()\\frame(own, width: 1in, height: 1in){Own}}\n"
        "\\paginate(body, header: {Head}){Body}\n";
    static const char *const wanted[] = {"Card", "Own", "Head", "Body"};
    built b = build(source);
    litryn_publishing_view view;
    CHECK(litryn_publishing_get(b.graph.result, &view) == LITRYN_OK);
    CHECK(view.story_count > sizeof(wanted) / sizeof(wanted[0]));
    CHECK(b.texts.length == sizeof(wanted) / sizeof(wanted[0]));
    const size_t *stories = b.texts.data;
    for (size_t i = 0; i < b.texts.length; ++i)
    {
        const size_t length = strlen(wanted[i]);
        size_t held = 0;
        for (size_t k = 0; k < b.texts.length; ++k)
        {
            const litryn_publishing_story_view story =
                litryn_publishing_story_at(b.graph.result, stories[k]);
            const litryn_authored_origin body = story.definition->text;
            const bool holds =
                body.length == length + 2 && !memcmp(source + body.start + 1, wanted[i], length);
            held += holds;
            CHECK(!holds || i ||
                  stories[k] == litryn_publishing_story_named(b.graph.result, "@p/card:1/box", 13));
        }
        CHECK(held == 1);
    }
    for (size_t at = 1;; ++at)
    {
        test_allocator_state state = {.fail_on_attempt = at};
        litryn_vector texts;
        CHECK(litryn_vector_init(&texts, test_allocator_make(&state), sizeof(size_t),
                                 _Alignof(size_t)) == LITRYN_OK);
        const litryn_result result = litryn_document_texts(b.graph.result, &texts);
        const size_t length = texts.length;
        litryn_vector_destroy(&texts);
        CHECK(!state.live_count && !state.metadata_error);
        if (result == LITRYN_OK)
        {
            CHECK(at > 1 && length == b.texts.length);
            break;
        }
        CHECK(result == LITRYN_ERROR_OUT_OF_MEMORY);
    }
    leave(&b);
    puts("PASS each text of a document is evaluated once, whatever shows it");
}

static litryn_vector problems(void)
{
    litryn_vector out;
    CHECK(litryn_problems_init(&out, litryn_allocator_system()) == LITRYN_OK);
    return out;
}

/* What `document` tells of bytes that are no text, with attempt `fail` at an allocation refused, 0
 * for none. */
static litryn_result no_text(const litryn_document_result *document, size_t fail,
                             litryn_vector *out)
{
    test_allocator_state state = {.fail_on_attempt = fail};
    const litryn_result r = litryn_document_no_text(test_allocator_make(&state), document,
                                                    litryn_publication_projection_limits(), out);
    CHECK(!state.live_count && !state.metadata_error);
    CHECK(r == LITRYN_OK || (fail && r == LITRYN_ERROR_OUT_OF_MEMORY));
    return r;
}

/* Bytes that are no text are told where they are written, a run of them as one. */
static void bytes_that_are_no_text(void)
{
    static const char source[] =
        "\\paginate(body, header: {\\heading{One\x01}}){A\x02\x03\xff"
        "b \xc3\xa9.\n\n\\list(kind: numbered){\\item{\x04}\\item{Two}}}\n";
    static const char *const wanted[] = {"\x01", "\x02\x03\xff", "\x04"};
    built b = build(source);
    litryn_vector found = problems();
    for (size_t i = 0; i < b.texts.length; ++i)
    {
        const litryn_document_request policy = litryn_preview_policy(b.f.source, b.f.authored);
        const litryn_content_document_context document = {.source = b.f.source,
                                                          .authored = b.f.authored,
                                                          .source_id = source_id,
                                                          .publishing = b.graph.result,
                                                          .story =
                                                              ((const size_t *)b.texts.data)[i]};
        litryn_document_report report;
        const size_t before = found.length;
        CHECK(litryn_document_text_problems(litryn_allocator_system(), &policy, &document, &report,
                                            &found) == LITRYN_OK);
        CHECK(report.outcome == LITRYN_DOCUMENT_EVALUATED && found.length == before);
        CHECK(no_text(report.result, 0, &found) == LITRYN_OK);
        litryn_vector again = problems();
        for (size_t at = 1; no_text(report.result, at, &again) != LITRYN_OK; ++at)
        {
            litryn_vector_clear(&again);
        }
        CHECK(again.length == found.length - before);
        litryn_vector_destroy(&again);
        litryn_document_evaluation_release(&report);
    }
    CHECK(litryn_problems_settle(&found) == LITRYN_OK &&
          found.length == sizeof(wanted) / sizeof(wanted[0]));
    const litryn_document_problem *all = found.data;
    for (size_t i = 0; i < found.length; ++i)
    {
        CHECK(all[i].code ==
              LITRYN_PUBLISHING_HINT_PROBLEM_BASE + LITRYN_PUBLISHING_HINT_MALFORMED_TEXT);
        CHECK(all[i].origin.start == (size_t)(strstr(source, wanted[i]) - source) &&
              all[i].origin.length == strlen(wanted[i]));
    }
    litryn_vector_destroy(&found);
    leave(&b);
    puts("PASS bytes that are no text are told where they are written");
}

/* A problem of `code` at `length` bytes from `at` on. */
static litryn_document_problem told_at(unsigned code, litryn_problem_finder finder, size_t at,
                                       size_t length)
{
    return (litryn_document_problem){.code = code,
                                     .finder = finder,
                                     .origin = {.start = at, .length = length},
                                     .at = at,
                                     .length = length,
                                     .label = ""};
}

static void tell(litryn_vector *list, litryn_document_problem problem)
{
    CHECK(litryn_vector_push(list, &problem, sizeof(problem)) == LITRYN_OK);
}

/* A list is told in the order of its places, the warnings last, and what several find once, by the
 * first of those who do; what is nowhere, each. */
static void told_once_in_order(void)
{
    enum
    {
        PLACES = 97,
        FINDERS = 3
    };

    static const litryn_problem_finder finders[FINDERS] = {
        LITRYN_PROBLEM_MEANT, LITRYN_PROBLEM_WRITTEN, LITRYN_PROBLEM_LEFT_OUT};
    litryn_vector list = problems();
    tell(&list, told_at(4002, LITRYN_PROBLEM_WARNED, 7, 2));
    tell(&list, told_at(4002, LITRYN_PROBLEM_WARNED, 3, 2));
    tell(&list, told_at(3002, LITRYN_PROBLEM_LEFT_OUT, SIZE_MAX, 0));
    tell(&list, told_at(3002, LITRYN_PROBLEM_LEFT_OUT, SIZE_MAX, 0));
    /* An endnote in a footnote, where it may not stand, and then that no \endnotes sets it. */
    tell(&list, told_at(2004, LITRYN_PROBLEM_MEANT, PLACES, 1));
    tell(&list, told_at(3321, LITRYN_PROBLEM_LEFT_OUT, PLACES, 1));
    /* Every place by every finder, no two of a place one behind the other. */
    for (size_t i = 0; i < FINDERS * PLACES; ++i)
    {
        tell(&list, told_at(3011, finders[i % FINDERS], i * 31 % PLACES, i % FINDERS));
        tell(&list, told_at(3010, finders[i % FINDERS], i * 31 % PLACES, i % FINDERS));
    }
    for (int again = 0; again < 2; ++again)
    {
        CHECK(litryn_problems_settle(&list) == LITRYN_OK);
        CHECK(list.length == 2 * PLACES + 6);
        const litryn_document_problem *all = list.data;
        for (size_t i = 0; i < (size_t)2 * PLACES; ++i)
        {
            CHECK(all[i].at == i / 2 && all[i].code == 3010 + i % 2 &&
                  all[i].finder == LITRYN_PROBLEM_WRITTEN);
        }
        all += (size_t)2 * PLACES;
        CHECK(all[0].code == 3321 && all[1].code == 2004 && all[0].at == all[1].at);
        CHECK(all[2].at == SIZE_MAX && all[3].at == SIZE_MAX && all[4].at == 3 && all[5].at == 7);
    }
    litryn_vector_destroy(&list);
    puts("PASS a problem several find is told once, all in the order of their places");
}

/* A place moved by edits is what they left of its bytes: `gone` where they left none. */
typedef struct moved_place
{
    size_t at, length;
    litryn_text_change changes[2];
    size_t count, now, left;
    bool gone;
} moved_place;

static void moved_with_edits(void)
{
    static const moved_place cases[] = {
        {10, 4, {{0}}, 0, 10, 4, false},
        {10, 4, {{2, 1, 3}}, 1, 12, 4, false},             /* Before it. */
        {10, 4, {{20, 1, 3}}, 1, 10, 4, false},            /* Behind it. */
        {10, 4, {{10, 0, 3}}, 1, 13, 4, false},            /* Written at its start, */
        {10, 4, {{14, 0, 3}}, 1, 10, 4, false},            /* and at its end: no part of it. */
        {10, 4, {{12, 0, 3}}, 1, 10, 7, false},            /* Inside it. */
        {10, 4, {{8, 2, 0}}, 1, 8, 4, false},              /* What stood before it taken away, */
        {10, 4, {{14, 2, 0}}, 1, 10, 4, false},            /* and what stood behind it. */
        {10, 4, {{8, 4, 1}}, 1, 9, 2, false},              /* Its first bytes gone, */
        {10, 4, {{12, 4, 1}}, 1, 10, 2, false},            /* and its last. */
        {10, 4, {{10, 4, 1}}, 1, 0, 0, true},              /* All of them. */
        {10, 4, {{8, 9, 0}}, 1, 0, 0, true},               /* All, with those round it. */
        {10, 4, {{8, 3, 0}, {13, 3, 1}}, 2, 8, 2, false},  /* Both ends. */
        {10, 4, {{8, 4, 0}, {12, 4, 9}}, 2, 0, 0, true},   /* One end and then the other. */
        {10, 4, {{2, 0, 1}, {4, 2, 0}}, 2, 9, 4, false},   /* Two before it. */
        {10, 4, {{2, 0, 1}, {11, 1, 3}}, 2, 11, 6, false}, /* One before it, one inside. */
        {10, 0, {{10, 0, 3}}, 1, 13, 0, false},            /* A place of no bytes: written at it, */
        {10, 0, {{6, 4, 1}}, 1, 7, 0, false},              /* what stood before it gone, */
        {10, 0, {{10, 4, 1}}, 1, 10, 0, false},            /* what stood behind it gone, */
        {10, 0, {{9, 2, 1}}, 1, 0, 0, true},               /* and what it stood between. */
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        const moved_place *c = &cases[i];
        litryn_vector list = problems();
        /* One before all edits, twice: a warning's place begins again behind the errors'. */
        tell(&list, told_at(3010, LITRYN_PROBLEM_LEFT_OUT, 1, 1));
        tell(&list, told_at(3010, LITRYN_PROBLEM_LEFT_OUT, c->at, c->length));
        tell(&list, told_at(4002, LITRYN_PROBLEM_WARNED, 1, 1));
        tell(&list, told_at(4002, LITRYN_PROBLEM_WARNED, c->at, c->length));
        /* In a file the text includes, it stays where it is there. */
        litryn_document_problem included = told_at(4002, LITRYN_PROBLEM_WARNED, c->at, c->length);
        included.origin = (litryn_authored_origin){.source_entry = 1, .start = 5, .length = 6};
        tell(&list, included);
        litryn_problems_move(&list, c->changes, c->count);
        const litryn_document_problem *all = list.data;
        const size_t each = c->gone ? 1 : 2;
        CHECK(list.length == (c->gone ? 2 : 5));
        CHECK(all[0].at == 1 && all[each].at == 1);
        for (size_t k = 1; !c->gone && k < 4; k += 2)
        {
            if (all[k].at != c->now || all[k].length != c->left)
            {
                fprintf(stderr, "case %zu: %zu+%zu\n", i, all[k].at, all[k].length);
            }
            CHECK(all[k].at == c->now && all[k].length == c->left);
            CHECK(all[k].origin.start == c->now && all[k].origin.length == c->left);
        }
        CHECK(c->gone || (all[4].at == c->now && all[4].length == c->left &&
                          all[4].origin.start == 5 && all[4].origin.length == 6));
        litryn_vector_destroy(&list);
    }
    puts("PASS a problem's place moves with edits, and goes with its last byte");
}

/* What the syntax and the lowering of `authored` locate, each node asked in turn: a problem lies in
 * the bytes of the node that tells it. */
static litryn_vector each_node_asked(const litryn_authored_result *authored)
{
    litryn_vector list = problems();
    for (litryn_authored_handle h = litryn_authored_handle_null();
         litryn_authored_result_next_node(authored, &h);)
    {
        const bool file = litryn_authored_handle_equal(h, litryn_authored_result_root(authored));
        litryn_authored_node_info info;
        litryn_authored_origin own = {0};
        CHECK(litryn_authored_result_node(authored, h, &info) == LITRYN_OK);
        for (size_t i = 0; i < info.issue_count; ++i)
        {
            litryn_authored_issue issue;
            CHECK(litryn_authored_result_issue(authored, h, i, &issue) == LITRYN_OK);
            const bool syntax = issue.domain == LITRYN_AUTHORED_ISSUE_SYNTAX;
            if (!issue.has_origin || (!syntax && issue.domain != LITRYN_AUTHORED_ISSUE_LOWERING))
            {
                continue;
            }
            CHECK(file || (litryn_authored_result_whole(authored, h, &own) == LITRYN_OK &&
                           own.start <= issue.origin.start &&
                           issue.origin.start + issue.origin.length <= own.start + own.length));
            tell(&list, told_at(syntax ? issue.code
                                       : LITRYN_PUBLISHING_HINT_PROBLEM_BASE +
                                             (unsigned)litryn_publishing_lowering_hint(issue.code),
                                file ? LITRYN_PROBLEM_OF_FILE : LITRYN_PROBLEM_WRITTEN,
                                issue.origin.start, issue.origin.length));
        }
    }
    return list;
}

/* Whether two lists hold the same problems, however they stand. */
static bool same_problems(const litryn_vector *a, const litryn_vector *b)
{
    const litryn_document_problem *x = a->data;
    const litryn_document_problem *y = b->data;
    bool same = a->length == b->length;
    for (size_t i = 0; same && i < a->length; ++i)
    {
        size_t held[2] = {0};
        for (size_t k = 0; k < a->length; ++k)
        {
            held[0] += x[k].code == x[i].code && x[k].finder == x[i].finder && x[k].at == x[i].at &&
                       x[k].length == x[i].length && x[k].origin.start == x[i].origin.start;
            held[1] += y[k].code == x[i].code && y[k].finder == x[i].finder && y[k].at == x[i].at &&
                       y[k].length == x[i].length && y[k].origin.start == x[i].origin.start;
        }
        same = held[0] == held[1];
    }
    return same;
}

/* A list read from nothing or followed stands in the order of the text. */
static bool in_order(const litryn_vector *list)
{
    const litryn_document_problem *all = list->data;
    size_t i = 1;
    while (i < list->length && all[i - 1].at <= all[i].at)
    {
        ++i;
    }
    return i >= list->length;
}

/* A text under edit, and the problems written in it, followed from edit to edit. */
typedef struct followed
{
    fixture f;
    litryn_authored_sidecar *sidecar;
    litryn_vector list;
    size_t steps, held; /* Edits followed, and the most problems there were. */
} followed;

static void follow_open(followed *t, const char *text)
{
    CHECK(create(&t->f, text, 0));
    litryn_authored_result_destroy(t->f.authored);
    CHECK(litryn_authored_update_initialize(litryn_allocator_system(), t->f.source, t->f.syntax,
                                            source_id, &t->f.authored, &t->sidecar,
                                            NULL) == LITRYN_OK);
    t->list = problems();
    CHECK(litryn_problems_written(t->f.authored, &t->list) == LITRYN_OK && in_order(&t->list));
}

static void follow_close(followed *t)
{
    litryn_vector_destroy(&t->list);
    litryn_authored_sidecar_destroy(t->sidecar);
    destroy(&t->f);
}

static void follow_edit(followed *t, const litryn_source_edit *edits, size_t count)
{
    const litryn_u64 revision = litryn_source_revision(t->f.source);
    litryn_text_change changed[2];
    litryn_text_transition transition = {.old_revision = revision,
                                         .new_revision = revision + 1,
                                         .old_length = litryn_source_length(t->f.source),
                                         .changes = changed,
                                         .count = count};
    transition.new_length = transition.old_length;
    for (size_t i = 0; i < count; ++i)
    {
        changed[i] =
            (litryn_text_change){edits[i].start, edits[i].delete_length, edits[i].insert_length};
        transition.new_length += edits[i].insert_length - edits[i].delete_length;
    }
    litryn_syntax_evidence *evidence = NULL;
    litryn_authored_result *now = NULL;
    litryn_authored_sidecar *sidecar = NULL;
    CHECK(litryn_source_apply(t->f.source, revision, edits, count) == LITRYN_OK);
    if (litryn_source_revision(t->f.source) == revision)
    {
        return; /* It writes what stands there. */
    }
    CHECK(litryn_token_stream_update(t->f.tokens, t->f.source, &transition) == LITRYN_OK);
    CHECK(litryn_syntax_tree_update_evidenced(t->f.syntax, t->f.source, t->f.tokens, &transition,
                                              &evidence) == LITRYN_OK);
    CHECK(litryn_authored_update(t->f.authored, t->sidecar, t->f.source, t->f.syntax, source_id,
                                 &transition, evidence, &now, &sidecar, NULL) == LITRYN_OK);
    litryn_syntax_evidence_destroy(evidence);

    litryn_authored_handle was_content, content;
    litryn_authored_changes changes;
    CHECK(litryn_authored_result_root_content(t->f.authored, &was_content) == LITRYN_OK &&
          litryn_authored_result_root_content(now, &content) == LITRYN_OK);
    CHECK(litryn_authored_changes_init(&changes, litryn_allocator_system()) == LITRYN_OK);
    CHECK(litryn_authored_reuse_changes(t->f.authored, was_content, now, content,
                                        litryn_authored_handle_null(), &changes) == LITRYN_OK);
    litryn_vector anew = problems();
    CHECK(litryn_problems_written(now, &anew) == LITRYN_OK);
    if (changes.stated)
    {
        CHECK(litryn_problems_follow(&t->list, now, changes.touched.data, changes.touched.length) ==
              LITRYN_OK);
        ++t->steps;
    }
    else
    {
        litryn_vector_clear(&t->list);
        CHECK(litryn_problems_written(now, &t->list) == LITRYN_OK);
    }
    litryn_authored_changes_destroy(&changes);
    litryn_vector asked = each_node_asked(now);
    CHECK(same_problems(&anew, &asked) && in_order(&anew));
    CHECK(same_problems(&t->list, &asked) && in_order(&t->list));
    t->held = t->list.length > t->held ? t->list.length : t->held;
    litryn_vector_destroy(&asked);
    litryn_vector_destroy(&anew);
    litryn_authored_sidecar_destroy(t->sidecar);
    litryn_authored_result_destroy(t->f.authored);
    t->f.authored = now;
    t->sidecar = sidecar;
}

/* The problems written in a text, followed over random edits that make mistakes and mend them, are
 * those of the text read from nothing, and those its nodes tell when each is asked. */
static void followed_as_read_anew(void)
{
    static const char text[] =
        "\\style(a, leading: )\n\\paginate(s){\nOne \\strong(:){two}.\n\n\\block(b, c, c: 1){Three "
        "\\caption{four}\n\n\\list{\n\\item{five \\strong(:){six}}\n\\item{seven\n\nEight "
        "\\color(1 2){nine}}\n}\n}\n\nTen\\footnote{\\strong(:){eleven}\n\ntwelve}.\n\nThirteen "
        "\\emph(){fourteen}.\n}\n}\nfifteen\n\\paginate(t){Sixteen \\strong(:){seventeen}.}\n";
    static const char *const written[] = {"x",
                                          "\n\n",
                                          "}",
                                          "{",
                                          "\\strong{",
                                          "\\strong(:){y}",
                                          "\\caption{z}",
                                          "(",
                                          ")",
                                          ",",
                                          "\\block{",
                                          "\\item{w}\n",
                                          "[[",
                                          "\\",
                                          "\"",
                                          ""};
    litryn_u32 random = UINT32_C(0x1d872b41);
#define DRAW(bound) \
    ((size_t)((random = random * UINT32_C(1664525) + UINT32_C(1013904223)) >> 8) % (bound))
    const size_t texts = test_size_reduced() ? 4 : 30;
    size_t steps = 0;
    size_t most = 0;
    for (size_t k = 0; k < texts; ++k)
    {
        followed t = {0};
        follow_open(&t, text);
        CHECK(t.list.length > 8);
        for (size_t i = 0; i < 40; ++i)
        {
            const size_t length = litryn_source_length(t.f.source);
            const size_t count = 1 + (DRAW(3) == 0);
            litryn_source_edit edits[2] = {0};
            litryn_source_edit back[2] = {0};
            char removed[2][8];
            size_t from = 0;
            size_t moved = 0; /* Modular. */
            bool nothing = false;
            for (size_t e = 0; e < count; ++e)
            {
                const size_t end = e + 1 == count ? length : length / 2;
                const size_t start = from + DRAW(end - from + 1);
                const size_t taken = DRAW(3) ? 0 : DRAW((end - start < 6 ? end - start : 6) + 1);
                const char *insert = written[DRAW(sizeof(written) / sizeof(written[0]))];
                CHECK(litryn_source_copy(t.f.source, litryn_source_revision(t.f.source), start,
                                         taken, removed[e]) == LITRYN_OK);
                edits[e] = (litryn_source_edit){start, taken, insert, strlen(insert)};
                back[e] = (litryn_source_edit){start + moved, strlen(insert), removed[e], taken};
                moved += strlen(insert) - taken;
                from = start + taken + 1;
                nothing |= !taken && !*insert;
            }
            if (!nothing)
            {
                follow_edit(&t, edits, count);
                if (DRAW(4))
                {
                    follow_edit(&t, back, count);
                }
            }
        }
        steps += t.steps;
        most = t.held > most ? t.held : most;
        follow_close(&t);
    }
#undef DRAW
    CHECK(steps > texts * 40 && most > 12);
    printf("PASS problems followed over %zu edits are those of the text read from nothing, at most "
           "%zu at once\n",
           steps, most);
}

/* What a host holds of a list, as EDITOR_APP "Problems" says that it keeps it. */
typedef struct problem_host
{
    litryn_told_problem held[64];
    size_t count;
} problem_host;

/* Where a place goes when [from, to) of the text it is in is replaced: false for one that is cut.
 */
static bool host_moves(litryn_u64 *at, litryn_u64 end, const litryn_told_span *replaced)
{
    if (end > replaced->from)
    {
        if (*at < replaced->to)
        {
            return false;
        }
        *at += replaced->from + replaced->inserted;
        *at -= replaced->to;
    }
    return true;
}

static void host_reads(problem_host *host, const litryn_problems_told *told,
                       const litryn_told_span *bytes, const litryn_told_span *text)
{
    litryn_told_problem moved[64];
    size_t count = 0;
    for (size_t i = 0; i < host->count; ++i)
    {
        litryn_told_problem p = host->held[i];
        const litryn_u64 units = p.to - p.from;
        if (host_moves(&p.at, p.at + p.length, bytes) && host_moves(&p.from, p.to, text))
        {
            p.to = p.from + units;
            moved[count++] = p;
        }
    }
    const litryn_told_change *const changes = told->changes.data;
    const litryn_told_problem *const next = told->next.data;
    size_t read = 0;
    size_t added = 0;
    host->count = 0;
    for (size_t i = 0; i < told->changes.length; ++i)
    {
        CHECK(changes[i].kept + changes[i].removed <= count - read && (!i || changes[i].kept) &&
              (changes[i].removed || changes[i].added));
        CHECK(host->count + changes[i].kept + changes[i].added <= 64);
        memcpy(host->held + host->count, moved + read, changes[i].kept * sizeof(*moved));
        host->count += changes[i].kept;
        read += changes[i].kept + changes[i].removed;
        for (size_t n = 0; n < changes[i].added; ++n, ++host->count, ++added)
        {
            host->held[host->count] = next[host->count];
        }
    }
    CHECK(added == told->added);
    memcpy(host->held + host->count, moved + read, (count - read) * sizeof(*moved));
    host->count += count - read;
}

/* What a host is told that is told all of `list`. */
static size_t told_whole(const litryn_vector *list, const litryn_source_projection *shown,
                         litryn_told_problem *out)
{
    const litryn_document_problem *const all = list->data;
    for (size_t i = 0; i < list->length; ++i)
    {
        size_t from;
        size_t to;
        CHECK(litryn_source_projection_shows(shown, litryn_source_projection_get(shown).revision,
                                             all[i].at, all[i].length, &from, &to) == LITRYN_OK);
        out[i] = (litryn_told_problem){.code = all[i].code,
                                       .at = all[i].at,
                                       .length = all[i].length,
                                       .from = from,
                                       .to = to,
                                       .page = all[i].marked ? all[i].page : UINT64_MAX,
                                       .frame = UINT64_MAX,
                                       .box = {all[i].box[0]}};
    }
    return list->length;
}

/* A host that is told what changed holds after each reply what one holds that is told all, in a
 * source of any bytes: where an edit makes one character of what stood beside it, or none, and
 * after replies that had no memory to tell it. */
static void told_what_changed(void)
{
    /* Characters of each length, line ends, and bytes that are none, alone and as begun ones. */
    static const char *const signs[] = {
        "a",    " ",    "\n",   "\r\n",     "\r",   "\xc3\xa9", "\xe2\x82\xac", "\xf0\x9f\x98\x80",
        "\xff", "\x80", "\xc3", "\xe2\x82", "\xf0", "\xa9"};
    litryn_u32 random = UINT32_C(0x51c06e2f);
#define DRAW(bound) \
    ((size_t)((random = random * UINT32_C(1664525) + UINT32_C(1013904223)) >> 8) % (bound))
    const size_t texts = test_size_reduced() ? 40 : 1500;
    size_t kept = 0;
    size_t lost = 0;
    for (size_t k = 0; k < texts; ++k)
    {
        test_allocator_state state = {0};
        litryn_problems_told told;
        CHECK(litryn_problems_told_init(&told, test_allocator_make(&state)) == LITRYN_OK);
        litryn_vector list = problems();
        problem_host host = {0};
        char text[2][1024];
        size_t length = 0;
        litryn_source_projection *shown = NULL;
        CHECK(litryn_source_projection_create(litryn_allocator_system(), "", 0, 1, SIZE_MAX,
                                              LITRYN_PROJECTION_COPY, &shown) == LITRYN_OK);
        for (size_t round = 0; round < 24; ++round)
        {
            /* An edit, */
            const char *const was = text[round % 2];
            char *const now = text[(round + 1) % 2];
            const size_t from = DRAW(length + 1);
            const size_t taken = DRAW(3) ? 0 : DRAW((length - from < 9 ? length - from : 9) + 1);
            size_t end = from;
            memcpy(now, was, from);
            for (size_t n = round ? DRAW(4) : 60; n; --n)
            {
                const char *const sign = signs[DRAW(sizeof(signs) / sizeof(signs[0]))];
                memcpy(now + end, sign, strlen(sign));
                end += strlen(sign);
            }
            memcpy(now + end, was + from + taken, length - from - taken);
            const size_t left = end + length - from - taken;
            litryn_source_projection *next = NULL;
            litryn_source_projection_patch patch;
            CHECK(litryn_source_projection_create(litryn_allocator_system(), now, left, round + 2,
                                                  SIZE_MAX, LITRYN_PROJECTION_COPY,
                                                  &next) == LITRYN_OK);
            CHECK(litryn_source_projection_difference(shown, was, next, now, &patch) == LITRYN_OK);
            litryn_source_projection_destroy(shown);
            shown = next;
            length = left;
            /* and what is wrong then: one goes, one is marked elsewhere, others come. */
            const litryn_text_change change = {from, taken, end - from};
            litryn_problems_move(&list, &change, 1);
            litryn_document_problem *const all = list.data;
            if (list.length && !DRAW(3))
            {
                const size_t gone = DRAW(list.length);
                all[gone] = all[list.length - 1];
                --list.length;
            }
            if (list.length && !DRAW(3))
            {
                litryn_document_problem *const one = &all[DRAW(list.length)];
                one->marked = DRAW(3) != 0;
                one->page = one->marked ? DRAW(2) : 0;
                one->frame = SIZE_MAX;
                one->box[0] = one->marked ? 7 : 0;
            }
            for (size_t n = round ? DRAW(3) : 20; n && list.length < 40; --n)
            {
                const size_t at = DRAW(length + 1);
                const size_t most = length - at < 5 ? length - at : 5;
                const size_t bytes = DRAW(most + 1);
                const unsigned code = (unsigned[]){3001, 3002, 3003, 4002}[DRAW(4)];
                tell(&list, told_at(code, LITRYN_PROBLEM_LEFT_OUT, at, bytes));
            }
            CHECK(litryn_problems_settle(&list) == LITRYN_OK);
            /* The reply: now and then there is no memory for it, or was none for the list. */
            const litryn_told_span bytes = {from, from + taken, end - from};
            const litryn_told_span units = {patch.from, patch.to, patch.inserted};
            const bool fails = !DRAW(4);
            litryn_problems_told_move(&told, &bytes, &units);
            state.fail_on_attempt = fails ? state.attempts + 1 + DRAW(2) : 0;
            const litryn_result r = litryn_problems_told_change(
                &told, 1, round + 1, fails && DRAW(2) ? NULL : &list, shown, &bytes);
            state.fail_on_attempt = 0;
            CHECK(r == LITRYN_OK || (fails && r == LITRYN_ERROR_OUT_OF_MEMORY && !told.added &&
                                     !told.changes.length));
            host_reads(&host, &told, &bytes, &units);
            CHECK(host.count == litryn_problems_told_count(&told));
            kept += host.count - told.added;
            litryn_problems_told_read(&told);
            CHECK(host.count == told.held.length &&
                  (!host.count ||
                   !memcmp(host.held, told.held.data, host.count * sizeof(*host.held))));
            litryn_told_problem whole[64];
            if (r != LITRYN_OK)
            {
                ++lost;
                continue;
            }
            CHECK(host.count == told_whole(&list, shown, whole) &&
                  !memcmp(host.held, whole, host.count * sizeof(*whole)));
            /* The same list told again tells nothing, the source as it was. */
            const litryn_told_span none = {length, length, 0};
            CHECK(litryn_problems_told_change(&told, 1, round + 1, &list, shown, &none) ==
                      LITRYN_OK &&
                  !told.changes.length && !told.added);
        }
        litryn_source_projection_destroy(shown);
        litryn_vector_destroy(&list);
        litryn_problems_told_destroy(&told);
        CHECK(!state.live_count && !state.metadata_error);
    }
#undef DRAW
    CHECK(kept > texts * 24 && lost > texts);
    printf("PASS a host told what changed holds what one told all does, %zu kept, %zu replies "
           "lost\n",
           kept, lost);
}

static size_t told(const litryn_vector *list, unsigned code)
{
    const litryn_document_problem *all = list->data;
    size_t count = 0;
    for (size_t i = 0; i < list->length; ++i)
    {
        count += all[i].code == code;
    }
    return count;
}

/* Of a document whose Lua has not run, that a value waits for it is not told, nor that nothing has
 * a label its Lua may make; of one without Lua the label is missing all the same. */
static void what_lua_would_tell(void)
{
    static const char *const sources[] = {
        "\\paginate(t){\\ref(nowhere) \\nosuch{x}}\n",
        "\\command(wide, inputs: (count: 2), subject: count, returns: length){count * mm}\n"
        "\\page(p, width: 6in, height: 6in){\\frame(f, x: 0in, y: 0in, width: \\wide(3), "
        "height: 1in){A}}\n\\paginate(t){\\ref(nowhere) \\nosuch{x}}\n"};
    const unsigned missing = 2000 + LITRYN_SEMANTIC_MISSING_TARGET;
    const unsigned waits = LITRYN_PUBLISHING_WARNING_BASE + LITRYN_PUBLISHING_WARNING_NEEDS_TRUST;
    for (size_t lua = 0; lua < 2; ++lua)
    {
        built b = build(sources[lua]);
        litryn_vector list = problems();
        CHECK(litryn_document_problems(b.graph.result, b.f.authored, &list) == LITRYN_OK);
        CHECK(told(&list, missing) == 1 && told(&list, waits) == lua);
        const size_t others = list.length - 1 - lua;
        litryn_problems_untrusted(&list, b.graph.result);
        CHECK(told(&list, missing) == !lua && !told(&list, waits) && list.length == others + !lua);
        litryn_vector_destroy(&list);
        leave(&b);
    }
    puts("PASS what only a document's Lua would tell is not told where it has not run");
}

int main(void)
{
    each_text_once();
    bytes_that_are_no_text();
    told_once_in_order();
    moved_with_edits();
    followed_as_read_anew();
    told_what_changed();
    what_lua_would_tell();
    return 0;
}
