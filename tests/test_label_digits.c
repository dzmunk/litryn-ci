/* The digits of a numbered element's label, read where its text is shown (litryn_text_digits) but
 * for those its text holds itself (label_digits.h): an edit that changes numbers makes again only
 * the chunks whose text is another, and every text shows what one with its digits in it does. */
#include "document_follow.h"
#include "document_policy.h"
#include <stdint.h>
#include <stdio.h>

#define PICTURE "\\rectangle(width: 1in, height: 1in, fill: black)"

/* Labels of every kind that has them, references to them and a contents, one of the references in
 * italics, one in a paragraph with a drop cap and one in one with a first line of its own. */
static const char TEXT[] =
    "\\style(for: \\heading(level: 1), numbering: \"Chapter {n}\")\n"
    "\\style(for: \\heading(level: 2), numbering: \"{1}.{n}\")\n"
    "\\style(small, font-size: 8pt)\n"
    "\\paginate(s){\\heading(first){One}\n\nPlain words.\n\n\\heading(inner, level: 2){Inside}\n\n"
    "A note\\footnote{Its body.} and an end\\endnote{Kept.} here.\n\n"
    "\\figure(pic){" PICTURE "\\caption{A picture}}\n\n"
    "\\equation(sum, numbering: arabic){a + b}\n\n"
    "\\list(kind: numbered, start: 8){\n\\item{alpha}\n\\item(beta){beta}\n"
    "\\item{gamma}\n\\item{delta}\n}\n\n"
    "See \\ref(second), \\ref(pic), \\ref(sum) and \\ref(beta).\n\n"
    "And \\emph{in \\ref(second)}.\n\n\\block(drop-cap: 2){\\ref(second) begins.}\n\n"
    "\\block(first-line-style: small){Then \\ref(second).}\n\n\\contents\n\n\\endnotes\n\n"
    "\\heading(second){Two}\n\nMore words\\footnote{Another.}.\n\n"
    "\\heading(deep, level: 2){Deeper}\n\nOf \\ref(deep, show: number) it.\n\n"
    "\\heading(third){Three}\n\nThe end.}\n";

/* A text's digits as text, and read where it is shown. */
enum
{
    AS_TEXT,
    AS_SHOWN,
    WAYS
};

/* One after another over the same text: how many chunks each makes again. */
static const struct
{
    edit edit;
    size_t made[WAYS];
} STEPS[] = {
    {{"a letter in prose", "Plain", 5, 0, "x"}, {1, 1}},
    {{"a heading before the others", "\\heading(first)", 0, 0, "\\heading(zero){None}\n\n"},
     {17, 6}},
    {{"it taken away", "\\heading(zero){None}\n\n", 0, WHOLE, ""}, {15, 4}},
    {{"a footnote before the others", "Plainx", 6, 0, "\\footnote{New.}"}, {10, 5}},
    {{"it taken away", "\\footnote{New.}", 0, WHOLE, ""}, {8, 3}},
    {{"an endnote before the other", "Plainx", 6, 0, "\\endnote{More.}"}, {6, 5}},
    /* Of 8 to 12 now, where they were 8 to 11: one has a digit more, and another the two ones. */
    {{"an item before the others", "\\item{alpha}", 0, 0, "\\item{new}\n"}, {11, 11}},
    {{"a letter in an item", "{alpha}", 6, 0, "s"}, {2, 2}},
    {{"an equation before the other", "\\equation(sum", 0, 0,
      "\\equation(numbering: arabic){c}\n\n"},
     {3, 2}},
    {{"a figure before the other", "\\figure(pic)", 0, 0,
      "\\figure{" PICTURE "\\caption{New}}\n\n"},
     {5, 4}},
    {{"a letter in a heading", "{Two}", 4, 0, "s"}, {2, 2}},
    {{"a heading of another level", "(deep, level: 2)", 14, 1, "1"}, {6, 4}},
    {{"it of the level it was", "(deep, level: 1)", 14, 1, "2"}, {6, 4}},
    {{"the first heading taken away", "\\heading(first){One}\n\n", 0, WHOLE, ""}, {14, 4}},
    {{"items from twenty-two on", "start: 8", 7, 1, "22"}, {11, 11}},
    /* Of the numbers after these only a 27 that comes or goes is another text. */
    {{"an item before them", "\\item{new}", 0, 0, "\\item{more}\n"}, {13, 6}},
    {{"another before the third", "\\item{alphas}", 0, 0, "\\item{two}\n"}, {11, 8}},
    {{"it taken away", "\\item{two}\n", 0, WHOLE, ""}, {9, 6}},
    {{"the one before them taken away", "\\item{more}\n", 0, WHOLE, ""}, {11, 4}},
};

/* Which digits a paragraph's text holds itself, as one might that sets two ones closer, a 7 before
 * other text, and digits of several widths in italics; and where lines hang at their edges, a 9.
 * Counts what it is asked. */
static litryn_result digits_own(void *user, const litryn_label_question *q)
{
    size_t *asked = user;
    ++*asked;
    CHECK(q->typography && q->composition && q->run_count && q->item_count &&
          q->items[0].logical_start == q->start);
    size_t item = 0;
    for (size_t r = 0; r < q->run_count; ++r)
    {
        const litryn_text_digits *at = &q->runs[r].at;
        CHECK(at->start >= q->start && at->length &&
              at->start - q->start + at->length <= q->length);
        for (size_t i = 0; i < at->length; ++i)
        {
            const unsigned char c = q->bytes[at->start - q->start + i];
            CHECK(c >= '0' && c <= '9'); /* The number's own, not what stands for them. */
        }
        while (at->start - q->items[item].logical_start >= q->items[item].logical_length)
        {
            ++item;
            CHECK(item < q->item_count);
        }
        litryn_label_digits own = {.last = 1u << 7};
        own.after[1] = 1u << 1;
        own.always = q->composition->protrusion ? 1u << 9 : 0;
        if (litryn_typography_context_at(q->typography, q->items[item].context)->values->style !=
            LITRYN_TYPOGRAPHY_NORMAL_STYLE)
        {
            litryn_label_digits_hold(&own);
        }
        q->runs[r].own = own;
    }
    return LITRYN_OK;
}

static const litryn_text_itemization *text_of(const pass *p)
{
    return litryn_content_realization_items(litryn_document_realization(p->document.result));
}

/* Every byte of `open` shows what `text`, with its digits in it, has there, in whatever pieces it
 * is read; how many of its own are the 0 that stands for another digit. */
static size_t shows(const litryn_text_itemization *open, const litryn_text_itemization *text)
{
    litryn_text_itemization_view x;
    litryn_text_itemization_view y;
    CHECK(litryn_text_itemization_get(open, &x) == LITRYN_OK &&
          litryn_text_itemization_get(text, &y) == LITRYN_OK && x.utf8_length == y.utf8_length &&
          x.paragraph_count == y.paragraph_count);
    litryn_vector held;
    CHECK(litryn_vector_init(&held, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    litryn_text_cursor at = {0};
    litryn_text_cursor there = {0};
    size_t others = 0;
    for (size_t i = 0; i < x.paragraph_count; ++i)
    {
        const litryn_text_paragraph p = litryn_text_paragraph_get(&x, i);
        for (size_t length = 1; length <= p.logical_length; ++length)
        {
            /* All of it at once, and it in pieces of up to twelve bytes. */
            const size_t past = length == p.logical_length ? 1
                                : length <= 12             ? p.logical_length - length + 1
                                                           : 0;
            for (size_t from = 0; from < past; ++from)
            {
                const size_t start = p.logical_start + from;
                const unsigned char *bytes;
                CHECK(litryn_text_shown_at(&x, &at, start, length, &held, &bytes) == LITRYN_OK &&
                      bytes);
                CHECK(!memcmp(bytes, litryn_text_bytes_at(&y, &there, start, length), length));
            }
        }
        for (size_t k = 0; k < p.logical_length; ++k)
        {
            const unsigned char *own = litryn_text_bytes_at(&x, &at, p.logical_start + k, 1);
            const unsigned char *shown = litryn_text_bytes_at(&y, &there, p.logical_start + k, 1);
            CHECK(*own == *shown || (*own == '0' && *shown >= '1' && *shown <= '9'));
            others += *own != *shown;
        }
    }
    litryn_vector_destroy(&held);
    return others;
}

static bool chunks_same(const pass *a, const pass *b)
{
    return litryn_driver_sequence_equal(
               litryn_content_realization_chunks(litryn_document_realization(a->document.result)),
               litryn_content_realization_chunks(
                   litryn_document_realization(b->document.result))) &&
           litryn_text_sequence_placed_same(litryn_text_itemization_chunks(text_of(a)),
                                            litryn_text_itemization_chunks(text_of(b)));
}

/* The texts of the chunks `now` made anew, driven from `last`. */
static void made_shown(const pass *now, const pass *last)
{
    litryn_content_realized from;
    litryn_content_driven driven;
    litryn_text_itemization_view v;
    CHECK(litryn_evaluated_realized(last->preview.view, &from) == LITRYN_OK &&
          litryn_content_realization_driven(litryn_document_realization(now->document.result),
                                            from.records.chunks, &driven) &&
          litryn_text_itemization_get(text_of(now), &v) == LITRYN_OK);
    litryn_text_cursor at = {0};
    for (size_t k = 0; k < driven.made_count; ++k)
    {
        const litryn_text_place *p = litryn_text_place_at(&at, v.chunks, driven.made[k]);
        fprintf(stderr, "    %zu [%.*s]\n", driven.made[k], (int)p->chunk->byte_count,
                p->chunk->bytes);
    }
}

/* The document's request with its digits as `way` has them. */
static litryn_document_request asked(const document *d, unsigned way, size_t *questions)
{
    litryn_document_request q = document_unlimited(document_policy(d->source, d->authored, ID));
    q.document.publishing = d->graph.result;
    q.document.digits = way == AS_SHOWN ? digits_own : NULL;
    q.document.digits_user = questions;
    q.text = (litryn_text_reuse){
        .locate = locate_text, .locate_user = d->authored, .chunks = litryn_allocator_system()};
    return q;
}

/* No allocation that fails on the way from `last` to what `q` asks for leaves anything of it, or
 * another text than it makes; nor one as that text is read. */
static size_t failures_of(const litryn_document_request *q, const pass *last, const pass *whole)
{
    size_t failures = 0;
    for (bool failed = true; failed; failures += failed)
    {
        test_allocator_state memory = {.fail_on_attempt = failures + 1};
        pass now;
        const litryn_result r = pass_make(test_allocator_make(&memory), *q, last, &now);
        failed = memory.attempts > failures;
        CHECK(r == (failed ? LITRYN_ERROR_OUT_OF_MEMORY : LITRYN_OK));
        CHECK(failed || (litryn_text_itemization_equal(text_of(&now), text_of(whole)) &&
                         chunks_same(&now, whole)));
        pass_drop(&now);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    litryn_text_itemization_view v;
    CHECK(litryn_text_itemization_get(text_of(whole), &v) == LITRYN_OK);
    size_t read = 0;
    for (size_t i = 0; i < v.paragraph_count; ++i)
    {
        const litryn_text_paragraph p = litryn_text_paragraph_get(&v, i);
        test_allocator_state memory = {.fail_on_attempt = 1};
        litryn_vector held;
        litryn_text_cursor at = {0};
        const unsigned char *bytes;
        CHECK(litryn_vector_init(&held, test_allocator_make(&memory), 1, 1) == LITRYN_OK);
        const litryn_result r =
            litryn_text_shown_at(&v, &at, p.logical_start, p.logical_length, &held, &bytes);
        /* A text without such digits is read in place. */
        CHECK(r == (memory.attempts ? LITRYN_ERROR_OUT_OF_MEMORY : LITRYN_OK));
        read += memory.attempts;
        litryn_vector_destroy(&held);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    CHECK(read);
    return failures;
}

int main(void)
{
    const litryn_allocator a = litryn_allocator_system();
    const bool trace = getenv("LITRYN_TEST_TRACE") != NULL;
    document d;
    document_open(&d, TEXT);
    size_t questions = 0;
    size_t failures = 0;
    pass last[WAYS];
    for (unsigned way = 0; way < WAYS; ++way)
    {
        CHECK(pass_make(a, asked(&d, way, &questions), NULL, &last[way]) == LITRYN_OK &&
              last[way].preview.view);
    }
    CHECK(shows(text_of(&last[AS_SHOWN]), text_of(&last[AS_TEXT])));
    CHECK(!litryn_text_itemization_equal(text_of(&last[AS_SHOWN]), text_of(&last[AS_TEXT])));
    bool as_expected = true;
    for (size_t i = 0; i < sizeof(STEPS) / sizeof(*STEPS); ++i)
    {
        followed f;
        document_follow(&d, &STEPS[i].edit, &f);
        size_t made[WAYS];
        pass now[WAYS];
        for (unsigned way = 0; way < WAYS; ++way)
        {
            litryn_document_request q = asked(&d, way, &questions);
            pass whole;
            CHECK(pass_make(a, q, NULL, &whole) == LITRYN_OK && whole.preview.view);
            followed_state(&f, &q);
            const size_t so_far = questions;
            CHECK(pass_make(a, q, &last[way], &now[way]) == LITRYN_OK && now[way].preview.view);
            /* Nothing is asked for a paragraph that shows no number, or of text without such. */
            CHECK((way == AS_SHOWN && i) || questions == so_far);
            made[way] = pass_made(&now[way], &last[way]);
            CHECK(litryn_text_itemization_equal(text_of(&now[way]), text_of(&whole)) &&
                  chunks_same(&now[way], &whole));
            failures += way == AS_SHOWN && i == 1 ? failures_of(&q, &last[way], &whole) : 0;
            pass_drop(&whole);
        }
        CHECK(shows(text_of(&now[AS_SHOWN]), text_of(&now[AS_TEXT])));
        const bool expected =
            made[AS_TEXT] == STEPS[i].made[AS_TEXT] && made[AS_SHOWN] == STEPS[i].made[AS_SHOWN];
        if (!expected || trace)
        {
            fprintf(stderr, "%s: %zu chunks made, %zu with the digits as text\n",
                    STEPS[i].edit.name, made[AS_SHOWN], made[AS_TEXT]);
            for (unsigned way = 0; trace && way < WAYS; ++way)
            {
                made_shown(&now[way], &last[way]);
            }
        }
        as_expected &= expected;
        for (unsigned way = 0; way < WAYS; ++way)
        {
            pass_drop(&last[way]);
            last[way] = now[way];
        }
        followed_drop(&f);
    }
    CHECK(as_expected);
    for (unsigned way = 0; way < WAYS; ++way)
    {
        pass_drop(&last[way]);
    }
    document_close(&d);
    printf("PASS numbers that change leave the chunks that show them, in %zu edits, and show what "
           "text with digits in it does; %zu allocation failures leave nothing\n",
           sizeof(STEPS) / sizeof(*STEPS), failures);
    return EXIT_SUCCESS;
}
