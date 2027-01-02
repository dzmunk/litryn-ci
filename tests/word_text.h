#ifndef LITRYN_TEST_WORD_TEXT_H
#define LITRYN_TEST_WORD_TEXT_H
#include "edit_fixture.h"
#include "test.h"
#include "text_bytes.h"
#include "text_flow.h"
#include "typesetting.h"

#include <string.h>

/* A text of words drawn from a list, and random edits of it, in the styles of one document, as an
 * edited document's are. A word is written as it reads, but that a line feed is a hard break, 1 to
 * 7 choose the style of what follows them in it, and `|` alone ends a paragraph. */
enum
{
    WORD_TEXT_MOST = 2400,
    WORD_TEXT_JOINED = 128 /* A word that follows the one before with no space between. */
};

typedef struct word_text
{
    const char *const *words; /* The last one the paragraphs' end, drawn once in 400 words. */
    size_t kinds;             /* At most WORD_TEXT_JOINED. */
    unsigned seed;
    size_t count;
    unsigned char word[WORD_TEXT_MOST];
    /* Its fragments are the styles, the first one that of words that choose none. */
    const litryn_source *source;
    const litryn_typography_result *typography;
    litryn_text_itemization *input, *last; /* The text, and that before its last edit. */
    litryn_text_itemization_view text;
    /* What the text's shaping is told: the paragraphs the edit made others, by `change`. */
    litryn_edit_source edited;
    litryn_edit_range change;
} word_text;

static inline unsigned word_text_some(word_text *t, size_t n)
{
    t->seed = t->seed * 1664525u + 1013904223u;
    return (unsigned)((t->seed >> 8) % n);
}

static inline unsigned char word_text_word(word_text *t)
{
    const size_t word = word_text_some(t, 400) ? word_text_some(t, t->kinds - 1) : t->kinds - 1;
    return (unsigned char)(word | (word_text_some(t, 7) ? 0 : WORD_TEXT_JOINED));
}

static inline bool word_text_ends(const word_text *t, size_t i)
{
    return (t->word[i] & ~WORD_TEXT_JOINED) == (int)t->kinds - 1;
}

/* The text of the words as they are now. */
static inline bool word_text_itemize(word_text *t)
{
    litryn_text_flow_builder b = {.source = t->source};
    CHECK(litryn_text_flow_init(&b, litryn_allocator_system(), t->typography) == LITRYN_OK);
    for (size_t i = 0; i < t->count; ++i)
    {
        const char *at = t->words[t->word[i] & ~WORD_TEXT_JOINED];
        litryn_typography_fragment style;
        if (word_text_ends(t, i))
        {
            CHECK(litryn_text_flow_boundary(&b) == LITRYN_OK);
            continue;
        }
        CHECK(litryn_typography_get_fragment(t->typography, 0, &style) == LITRYN_OK);
        CHECK(!i || word_text_ends(t, i - 1) || (t->word[i] & WORD_TEXT_JOINED) ||
              litryn_text_flow_generated(&b, &style, (const unsigned char *)" ", 1) == LITRYN_OK);
        while (*at)
        {
            const size_t length = strcspn(at, "\n\1\2\3\4\5\6\7");
            if (length)
            {
                CHECK(litryn_text_flow_generated(&b, &style, (const unsigned char *)at, length) ==
                      LITRYN_OK);
                at += length;
            }
            else if (*at == '\n')
            {
                CHECK(litryn_text_flow_generated_space(&b, &style, '\n', NULL, 0) == LITRYN_OK);
                ++at;
            }
            else
            {
                CHECK(litryn_typography_get_fragment(t->typography, (size_t)*at++, &style) ==
                      LITRYN_OK);
            }
        }
    }
    CHECK(litryn_text_flow_finish(&b) == LITRYN_OK &&
          litryn_text_itemization_seal(b.result) == LITRYN_OK);
    litryn_vector_destroy(&b.log);
    t->input = b.result;
    return litryn_text_itemization_get(t->input, &t->text) == LITRYN_OK;
}

/* The first text, of `count` words; the caller's source, typography, words and seed stand. */
static inline bool word_text_begin(word_text *t, size_t count)
{
    t->count = count;
    t->last = NULL;
    t->edited = (litryn_edit_source){.stamp = 1};
    for (size_t i = 0; i < count; ++i)
    {
        t->word[i] = word_text_word(t);
    }
    return word_text_itemize(t);
}

static inline void word_text_end(word_text *t)
{
    litryn_text_itemization_destroy(t->input);
    litryn_text_itemization_destroy(t->last);
}

/* Whether paragraph i of one text and j of another read the same, and so have the same words. */
static inline bool word_text_same(const litryn_text_itemization_view *v, size_t i,
                                  const litryn_text_itemization_view *w, size_t j)
{
    const litryn_text_paragraph p = litryn_text_paragraph_get(v, i);
    const litryn_text_paragraph q = litryn_text_paragraph_get(w, j);
    return p.logical_length == q.logical_length &&
           !memcmp(text_at(v, p.logical_start), text_at(w, q.logical_start), p.logical_length);
}

/* A word or a few give way to others, or to none. */
static inline bool word_text_edit(word_text *t)
{
    const size_t at = word_text_some(t, t->count);
    const size_t rest = t->count - at;
    size_t gone = word_text_some(t, 3);
    gone = gone < rest ? gone : 0;
    const size_t come = t->count + 3 < WORD_TEXT_MOST ? word_text_some(t, 4) : 0;
    memmove(t->word + at + come, t->word + at + gone, rest - gone);
    t->count = t->count - gone + come;
    for (size_t i = 0; i < come; ++i)
    {
        t->word[at + i] = word_text_word(t);
    }

    const litryn_text_itemization_view was = t->text;
    litryn_text_itemization_destroy(t->last);
    t->last = t->input;
    CHECK(word_text_itemize(t));
    size_t start = 0;
    size_t end = was.paragraph_count;
    size_t now_end = t->text.paragraph_count;
    while (start < end && start < now_end && word_text_same(&was, start, &t->text, start))
    {
        ++start;
    }
    while (end > start && now_end > start && word_text_same(&was, end - 1, &t->text, now_end - 1))
    {
        --end;
        --now_end;
    }
    t->change = (litryn_edit_range){start, end, now_end - start};
    t->edited = (litryn_edit_source){.stamp = t->edited.stamp + 1,
                                     .from = t->edited.stamp,
                                     .ranges = &t->change,
                                     .count = 1,
                                     .change = fixture_change};
    return true;
}
#endif
