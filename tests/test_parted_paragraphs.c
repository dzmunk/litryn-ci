/* A paragraph with many children is realized in several chunks (content_realize.c, part_before): an
 * edit in it makes only those round it again, however many it has, and shaping signs no other. The
 * text and its shaping are those composed whole. */
#include "document_follow.h"
#include "document_policy.h"
#include "typesetting.h"
#include "utf8.h"
#include <stdint.h>
#include <stdio.h>

#ifndef LITRYN_TEST_TYPESETTING
#define LITRYN_TEST_TYPESETTING 0
#endif

enum
{
    FEW = 100,
    MANY = 16 * FEW,
    PLACES = 20, /* Where it is edited, all over the paragraph. */
    TEXT_CAPACITY = 1 << 18
};

/* What stands round the long paragraph, and what that may hold. */
typedef struct around
{
    const char *before, *after;

    enum
    {
        PARAGRAPHS,
        CELL, /* One: two stand as bytes (LANGUAGE "Problems and their stand-ins"). */
        LINE  /* One, a caption's, which no blank line parts. */
    } holds;

    bool last; /* The text ends with it. */
} around;

static const around AROUND[] = {
    {"", "", PARAGRAPHS, false},
    {"", "", PARAGRAPHS, true},
    {"\\list{\\item{", "}\n\\item{Another.}}", PARAGRAPHS, false},
    {"", " \\list{\\item{One in it.}\n\\item{Two.}} It goes on after them.", PARAGRAPHS, false},
    {"\\table{\\row{One | Two}\n\\row{Before it | ", "}\n\\row{Three | Four}}", CELL, false},
    {"\\table(header-rows: 1, footer-rows: 1){\\row{One | Two}\n\\row{\\cell(fill: gray){",
     "} | \\cell{After it}}\n\\row{Three | Four}}", PARAGRAPHS, false},
    {"\\figure{\\rectangle(width: 1in, height: 1in)\\caption{", "}}", LINE, false},
    {"\\figure(anchor: top, x: 1in){\\caption{", "}\\rectangle(width: 1in, height: 1in)}", LINE,
     false},
    {"One\\footnote{A first.} and two\\footnote{", "} and three\\footnote{A last.} on.", PARAGRAPHS,
     false},
    {"One\\endnote{A first.} and two\\endnote{",
     "} and three\\endnote{A last.} on.\n\n\\endnotes\n\nAnd on.", PARAGRAPHS, false},
};

/* A text whose second paragraph, or one `in` it, has `marks` marked words, each of the others
 * naming its place. */
static char *marked_text(const around *in, size_t marks)
{
    static const char *const kinds[] = {"\\strong", "\\emph", "\\underline", "\\strike"};
    char *text = malloc(TEXT_CAPACITY);
    CHECK(text);
    size_t n =
        (size_t)snprintf(text, TEXT_CAPACITY, "\\paginate(s){Before it.\n\n%sStart", in->before);
    for (size_t i = 0; i < marks; ++i)
    {
        n += (size_t)snprintf(text + n, TEXT_CAPACITY - n, " %s{m%zu,} w%zu,", kinds[i % 4], i, i);
        CHECK(n < TEXT_CAPACITY);
    }
    n += (size_t)snprintf(text + n, TEXT_CAPACITY - n, " end.%s%s}\n", in->after,
                          in->last ? "" : "\n\nAfter it.");
    CHECK(n < TEXT_CAPACITY);
    return text;
}

static const litryn_text_itemization *text_of(const pass *p)
{
    return litryn_content_realization_items(litryn_document_realization(p->document.result));
}

static const litryn_driver_sequence *chunks_of(const pass *p)
{
    return litryn_content_realization_chunks(litryn_document_realization(p->document.result));
}

static litryn_document_request asked(const document *d)
{
    litryn_document_request q = document_unlimited(document_policy(d->source, d->authored, ID));
    q.document.publishing = d->graph.result;
    q.text = (litryn_text_reuse){
        .locate = locate_text, .locate_user = d->authored, .chunks = litryn_allocator_system()};
    return q;
}

/* A pass and its text shaped (NULL without a shaper), under a number no other text has. */
typedef struct composed
{
    pass pass;
    litryn_typesetting_result *shaping;
    litryn_u64 stamp;
} composed;

/* What an edit had made again: the items of the chunks made, and the bytes of their signatures
 * (litryn_typesetting_work.signed_bytes). */
typedef struct made_again
{
    size_t items, signed_bytes;
} made_again;

#if LITRYN_TEST_TYPESETTING
static litryn_result one_font(void *user, const litryn_typesetting_font_request *q,
                              litryn_typesetting_font *out)
{
    (void)user;
    (void)q;
    *out = (litryn_typesetting_font){.found = true, .face = {.value = 1}};
    return LITRYN_OK;
}

/* A glyph for each character. */
static litryn_result letters(void *user, const litryn_typesetting_shape_request *q,
                             litryn_typesetting_emit_fn emit, void *sink, bool *accepted)
{
    (void)user;
    static litryn_typesetting_shaper_glyph glyphs[TEXT_CAPACITY];
    size_t count = 0;
    size_t start = 0;
    litryn_utf8_decoder decoder = {.valid = true};
    CHECK(q->logical_length <= TEXT_CAPACITY);
    for (size_t i = 0; i < q->logical_length; ++i)
    {
        if (litryn_utf8_decode_byte(&decoder, litryn_typesetting_shape_text(q)[i]))
        {
            glyphs[count++] =
                (litryn_typesetting_shaper_glyph){.glyph = litryn_utf8_decoded_scalar(&decoder),
                                                  .cluster_start = start,
                                                  .x_advance = 500};
            start = i + 1;
        }
    }
    *accepted = true;
    return emit(sink, glyphs, count, 1000, 0);
}

static litryn_edit_range paragraphs_changed(const void *runs, size_t i)
{
    const litryn_evaluated_run *const r = (const litryn_evaluated_run *)runs + i;
    return (litryn_edit_range){
        .start = r->was_first, .end = r->was_first + r->was_count, .length = r->count};
}

/* Shapes the text of `c`, from the shaping of `last`, whose paragraphs the view tells apart from
 * its own, or whole; the bytes it signed. */
static size_t shaped(composed *c, const composed *last)
{
    c->stamp = last ? last->stamp + 1 : 1;
    litryn_typesetting_request q = {.itemization = text_of(&c->pass),
                                    .resolve_font = one_font,
                                    .shape = letters,
                                    .retain = true,
                                    .previous = last ? last->shaping : NULL,
                                    .source = {.stamp = c->stamp}};
    litryn_evaluated_taken taken;
    litryn_vector runs;
    CHECK(litryn_vector_init(&runs, litryn_allocator_system(), sizeof(litryn_evaluated_run),
                             _Alignof(litryn_evaluated_run)) == LITRYN_OK);
    bool ranged = false;
    if (last)
    {
        const litryn_evaluated_view *const views[] = {c->pass.preview.view,
                                                      last->pass.preview.view};
        CHECK(litryn_evaluated_taken_from(views[0], views[1], &taken) &&
              litryn_evaluated_chunk_runs(&taken, litryn_text_sequence_count(taken.now) - 1, &runs,
                                          &ranged) == LITRYN_OK);
    }
    if (ranged)
    {
        CHECK(litryn_evaluated_paragraph_runs(&taken, &runs) == LITRYN_OK);
        q.source = (litryn_edit_source){.stamp = c->stamp,
                                        .from = last->stamp,
                                        .ranges = runs.data,
                                        .count = runs.length,
                                        .change = paragraphs_changed,
                                        .records = &taken,
                                        .previous = litryn_evaluated_previous_paragraph};
    }
    litryn_typesetting_report r;
    CHECK(litryn_typesetting_shape(litryn_allocator_system(), &q, &r) == LITRYN_OK &&
          r.outcome == LITRYN_TYPESETTING_SHAPED);
    litryn_vector_destroy(&runs);
    c->shaping = r.result;
    return r.work.signed_bytes;
}
#else
static size_t shaped(composed *c, const composed *last)
{
    (void)last;
    c->shaping = NULL;
    return 0;
}
#endif

static void composed_drop(composed *c)
{
#if LITRYN_TEST_TYPESETTING
    litryn_typesetting_destroy(c->shaping);
#endif
    pass_drop(&c->pass);
}

/* The document composed whole. */
static void compose(const document *d, composed *out)
{
    CHECK(pass_make(litryn_allocator_system(), asked(d), NULL, &out->pass) == LITRYN_OK &&
          out->pass.preview.view);
    (void)shaped(out, NULL);
}

/* Whether `c` is the document composed whole, each chunk of its text written where it is there. */
static bool equals_whole(const document *d, const composed *c)
{
    composed whole;
    compose(d, &whole);
    bool same =
        litryn_text_itemization_equal(text_of(&c->pass), text_of(&whole.pass)) &&
        litryn_text_sequence_placed_same(litryn_text_itemization_chunks(text_of(&c->pass)),
                                         litryn_text_itemization_chunks(text_of(&whole.pass))) &&
        litryn_driver_sequence_equal(chunks_of(&c->pass), chunks_of(&whole.pass));
#if LITRYN_TEST_TYPESETTING
    same = same && litryn_typesetting_equal(c->shaping, whole.shaping);
#endif
    composed_drop(&whole);
    return same;
}

/* The items of the chunks `now` made, driven from `last`. */
static size_t items_made(const pass *now, const pass *last)
{
    litryn_content_realized from;
    litryn_content_driven driven;
    litryn_text_itemization_view v;
    CHECK(pass_made(now, last) != SIZE_MAX &&
          litryn_evaluated_realized(last->preview.view, &from) == LITRYN_OK &&
          litryn_content_realization_driven(litryn_document_realization(now->document.result),
                                            from.records.chunks, &driven) &&
          litryn_text_itemization_get(text_of(now), &v) == LITRYN_OK);
    litryn_text_cursor at = {0};
    size_t items = 0;
    for (size_t k = 0; k < driven.made_count; ++k)
    {
        items += litryn_text_place_at(&at, v.chunks, driven.made[k])->chunk->item_count;
    }
    return items;
}

/* What an edit is held to. */
enum
{
    COMPARED = 1, /* The text is the one composed whole. */
    FAILING = 2   /* No allocation that fails on the way leaves anything. */
};

/* An edit of the document `last` is of, which then is the text's after it, made from it and held to
 * `checks`; what it had made. */
static made_again edited(document *d, const edit *e, composed *last, unsigned checks)
{
    followed f;
    document_follow(d, e, &f);
    litryn_document_request q = asked(d);
    followed_state(&f, &q);
    bool failing = (checks & FAILING) != 0;
    for (size_t at = 1; failing; ++at)
    {
        test_allocator_state memory = {.fail_on_attempt = at};
        pass now;
        const litryn_result r = pass_make(test_allocator_make(&memory), q, &last->pass, &now);
        failing = memory.attempts >= at;
        CHECK(r == (failing ? LITRYN_ERROR_OUT_OF_MEMORY : LITRYN_OK));
        pass_drop(&now);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    composed now;
    CHECK(pass_make(litryn_allocator_system(), q, &last->pass, &now.pass) == LITRYN_OK &&
          now.pass.preview.view);
    const made_again made = {items_made(&now.pass, &last->pass), shaped(&now, last)};
    const bool same = !(checks & COMPARED) || equals_whole(d, &now);
    if (!same)
    {
        fprintf(stderr, "%s at [%s]: another text than composed whole\n", e->name, e->find);
    }
    CHECK(same);
    composed_drop(last);
    *last = now;
    followed_drop(&f);
    return made;
}

/* At places all over the paragraph a letter typed and taken back, or, with `parts`, the paragraph
 * parted and joined again: what they had made, together. Of a long one the text of every fifth
 * place is compared. */
static made_again made_of(const around *in, size_t marks, bool parts)
{
    char *text = marked_text(in, marks);
    document d;
    document_open(&d, text);
    composed last;
    compose(&d, &last);
    litryn_text_itemization_view v;
    CHECK(litryn_text_itemization_get(text_of(&last.pass), &v) == LITRYN_OK &&
          litryn_text_sequence_count(v.chunks) > v.paragraph_count);
    made_again all = {0};
    for (size_t k = 0; k < 2 * PLACES; ++k)
    {
        char place[32];
        const bool back = k % 2 != 0;
        const char kind = k / 2 % 2 && !parts ? 'm' : 'w';
        (void)snprintf(place, sizeof(place), "%s%c%s%zu,", back && parts ? "\n\n" : "", kind,
                       back && !parts ? "x" : "", k / 2 * (marks / PLACES));
        const edit there[2][2] = {
            {{"a letter typed", place, 1, 0, "x"}, {"it taken back", place, 1, 1, ""}},
            {{"the paragraph's end put there", place, 0, 0, "\n\n"},
             {"the two joined", place, 0, 2, ""}}};
        const unsigned checks = marks == FEW || k % 10 < 2 ? COMPARED : 0;
        const made_again one = edited(&d, &there[parts][back], &last, checks);
        all.items += one.items;
        all.signed_bytes += one.signed_bytes;
    }
    composed_drop(&last);
    document_close(&d);
    free(text);
    return all;
}

/* Every kind of edit, all over the paragraph: beside a mark, of one, and of the paragraph's own
 * ends. */
static void every_edit(const around *in)
{
    char *text = marked_text(in, FEW);
    document d;
    document_open(&d, text);
    composed last;
    compose(&d, &last);
    size_t edits = 0;
    for (size_t k = 3; k + 3 < FEW; k += 3)
    {
        static const char *const kinds[] = {"\\strong", "\\emph", "\\underline", "\\strike"};
        const char *const kind = kinds[k % 4];
        char word[32];
        char mark[48];
        char bare[32];
        char before[48];
        (void)snprintf(word, sizeof(word), "w%zu,", k);
        (void)snprintf(mark, sizeof(mark), "%s{m%zu,}", kind, k);
        (void)snprintf(bare, sizeof(bare), "m%zu,", k);
        (void)snprintf(before, sizeof(before), " %s{m%zu,}", kind, k);
        const edit there[] = {
            {"the space before a mark erased", before, 0, 1, ""},
            {"it typed again", mark, 0, 0, " "},
            {"a space typed beside it", mark, 0, 0, " "},
            {"it erased", mark, 0, 0, ""},
            {"a mark taken off its words", mark, 0, WHOLE, bare},
            {"the words marked again", bare, 0, WHOLE, mark},
            {"a mark taken away", before, 0, WHOLE, ""},
            {"it put back", word, 0, 0, mark},
            {"the paragraph's end put there", word, 0, 0, "\n\n"},
            {"the two joined", word, 0, 0, ""},
        };
        const size_t kinds_of = sizeof(there) / sizeof(*there) - (in->holds == LINE ? 2 : 0);
        for (size_t i = 0; i < kinds_of; ++i)
        {
            edit e = there[i];
            char joined[64];
            if (i == 7)
            {
                (void)snprintf(joined, sizeof(joined), "%s ", mark);
                e.text = joined;
            }
            if (i == 9)
            {
                (void)snprintf(joined, sizeof(joined), "\n\n%s", word);
                e.find = joined;
                e.removed = 2;
            }
            if (i == 3)
            {
                (void)snprintf(joined, sizeof(joined), "  %s", mark);
                e.find = joined;
                e.removed = 1;
            }
            (void)edited(&d, &e, &last,
                         k == FEW / 2 + 1 && i % 4 == 0 ? COMPARED | FAILING : COMPARED);
            ++edits;
        }
    }
    (void)edited(&d, &(edit){"a word before the first", "Start", 0, 0, "The "}, &last, COMPARED);
    (void)edited(&d, &(edit){"one after the last", " end.", 5, 0, " So."}, &last, COMPARED);
    (void)edited(&d, &(edit){"it joined with the one before", "Before it.\n\n", 10, 2, " "}, &last,
                 COMPARED);
    composed_drop(&last);
    document_close(&d);
    free(text);
    printf("PASS %zu edits in a paragraph of several chunks make the text composed whole\n",
           edits + 3);
}

/* Paragraphs written into a \\block behind some of `marks` marked words, one after another, and
 * taken out again: a paragraph of a block is parted where the text composed whole parts it, however
 * many others the block holds, few or more than one paragraph is parted for. */
static void beside_others(size_t marks)
{
    enum
    {
        OTHERS = 6
    };

    static char words[OTHERS][TEXT_CAPACITY / 16];
    for (size_t k = 0; k < OTHERS; ++k)
    {
        size_t n = (size_t)snprintf(words[k], sizeof(words[k]), "\n\nParagraph %zu", k);
        for (size_t i = 0; i < marks; ++i)
        {
            n += (size_t)snprintf(words[k] + n, sizeof(words[k]) - n, " \\strong{m%zu,} w%zu,", i,
                                  i);
            CHECK(n < sizeof(words[k]));
        }
    }
    char *text = malloc(TEXT_CAPACITY);
    CHECK(text);
    const size_t n =
        (size_t)snprintf(text, TEXT_CAPACITY,
                         "\\paginate(s){Before it.\n\n\\block(align: start){Its first.%s"
                         "}\n\nAfter it.}\n",
                         words[0]);
    CHECK(n < TEXT_CAPACITY);
    document d;
    document_open(&d, text);
    composed last;
    compose(&d, &last);
    for (size_t k = 1; k < OTHERS; ++k)
    {
        (void)edited(&d, &(edit){"a paragraph added to a block", "}\n\nAfter", 0, 0, words[k]},
                     &last, COMPARED);
    }
    for (size_t k = OTHERS; k-- > 1;)
    {
        (void)edited(&d,
                     &(edit){"a paragraph taken from a block", words[k], 0, strlen(words[k]), ""},
                     &last, COMPARED);
    }
    composed_drop(&last);
    document_close(&d);
    free(text);
}

int main(void)
{
    for (size_t marks = 5; marks <= 40; marks += 5)
    {
        beside_others(marks);
    }
    puts("PASS a block's paragraphs are parted as composed whole, whatever else it holds");
    for (size_t i = 0; i < sizeof(AROUND) / sizeof(*AROUND); ++i)
    {
        for (int parts = 0; parts < 1 + (AROUND[i].holds == PARAGRAPHS); ++parts)
        {
            const made_again few = made_of(&AROUND[i], FEW, parts != 0);
            const made_again many = made_of(&AROUND[i], MANY, parts != 0);
            printf("%s in a paragraph of %d and of %d marked words: %zu and %zu items made, %zu "
                   "and %zu bytes signed\n",
                   parts ? "ends" : "letters", FEW, MANY, few.items, many.items, few.signed_bytes,
                   many.signed_bytes);
            CHECK(many.items < 2 * few.items && many.signed_bytes <= 2 * few.signed_bytes);
        }
        every_edit(&AROUND[i]);
    }
    puts("PASS a letter and an end put in a long paragraph make and sign as much of it again as in "
         "one 16 times shorter");
    return 0;
}
