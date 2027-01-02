#include "edit_fixture.h"
#include "paragraph_key.h"
#include "paragraph_records.h"
#include "text_bytes.h"
#include "text_flow.h"
#include "typeset_fixture.h"
#include "typesetting_rows.h"

/* What a stage makes of a paragraph, or of a row of one, stays with it (paragraph_results.h): a
 * later shaping that keeps the paragraph, or the row, has the very result, and a fill makes what is
 * missing, what lacked a table that has come and what may be made of other settings, and no more.
 * The stage here is the test's own, so that every way two fills may differ can be had; the records
 * of line breaking, hyphenation and the paragraphs' setup are their own tests'. */
enum
{
    MOST = 6,    /* The paragraphs of a short text, */
    LONG = 1999, /* the bytes of its long one, which takes several rows, */
    ROWS = 12    /* and at most so many rows. */
};

/* The one typography every text here is set in, so that a later shaping may keep a part of a
 * paragraph too. */
typedef struct document
{
    fixture f;
    litryn_typography_result *typography;
    litryn_typography_fragment style;
} document;

static bool document_open(document *d)
{
    CHECK(create(&d->f, "text", 0));
    const litryn_typography_request q = request_for(&d->f);
    litryn_typography_resolution resolution;
    CHECK(litryn_typography_resolve(litryn_allocator_system(), &q, &resolution) == LITRYN_OK &&
          resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED);
    d->typography = resolution.result;
    CHECK(litryn_typography_get_fragment(d->typography, 0, &d->style) == LITRYN_OK);
    return true;
}

static void document_close(document *d)
{
    litryn_typography_destroy(d->typography);
    destroy(&d->f);
}

typedef struct story
{
    litryn_text_itemization *input;
    litryn_text_itemization_view text;
} story;

/* A text with a paragraph for each line of `lines`. */
static bool story_open(story *s, const document *d, const char *lines)
{
    litryn_text_flow_builder b = {.source = d->f.source};
    CHECK(litryn_text_flow_init(&b, litryn_allocator_system(), d->typography) == LITRYN_OK);
    for (bool more = true; more;)
    {
        const size_t length = strcspn(lines, "\n");
        CHECK(litryn_text_flow_generated(&b, &d->style, (const unsigned char *)lines, length) ==
              LITRYN_OK);
        lines += length;
        more = *lines == '\n';
        if (more)
        {
            CHECK(litryn_text_flow_boundary(&b) == LITRYN_OK);
            ++lines;
        }
    }
    CHECK(litryn_text_flow_finish(&b) == LITRYN_OK &&
          litryn_text_itemization_seal(b.result) == LITRYN_OK);
    litryn_text_flow_release(&b);
    s->input = b.result;
    CHECK(litryn_text_itemization_get(s->input, &s->text) == LITRYN_OK);
    return true;
}

static void story_close(story *s)
{
    litryn_text_itemization_destroy(s->input);
}

/* `count` paragraphs of a few words, the first one long, the eighth of every thousand with a `?`;
 * paragraph `edited` has one more. */
static bool story_lines(story *s, const document *d, size_t count, size_t edited)
{
    static char lines[1u << 17];
    size_t n = 0;
    for (size_t i = 0; i < count; ++i)
    {
        n += (size_t)snprintf(lines + n, sizeof(lines) - n, "%sletters%s %zu%s", i ? "\n" : "",
                              i % 1000 == 7 ? "?" : "", i, i == edited ? " more" : "");
        CHECK(n < sizeof(lines));
    }
    return story_open(s, d, lines);
}

static litryn_result font(void *user, const litryn_typesetting_font_request *q,
                          litryn_typesetting_font *out)
{
    (void)user;
    (void)q;
    *out = (litryn_typesetting_font){.found = true, .face = {.value = 1}};
    return LITRYN_OK;
}

/* A glyph for each byte, and a cut safe before every one. */
static litryn_result shape(void *user, const litryn_typesetting_shape_request *q,
                           litryn_typesetting_emit_fn emit, void *sink, bool *accepted)
{
    static litryn_typesetting_shaper_glyph glyphs[1u << 18];
    (void)user;
    CHECK(q->logical_length <= sizeof(glyphs) / sizeof(*glyphs));
    for (size_t i = 0; i < q->logical_length; ++i)
    {
        glyphs[i] =
            (litryn_typesetting_shaper_glyph){.glyph = 1, .x_advance = 10, .cluster_start = i};
    }
    *accepted = true;
    return emit(sink, glyphs, q->logical_length, 1, LITRYN_TYPESETTING_CONCAT_SAFETY_VALID);
}

/* Shapes a story, from an earlier shaping where given: told of the one edit between their texts, or
 * where `change` is NULL by comparing their paragraphs. */
static bool shape_story(const story *s, const litryn_typesetting_report *previous,
                        const litryn_edit_range *change, litryn_allocator allocator,
                        litryn_typesetting_report *out, litryn_typesetting_view *view)
{
    const litryn_u64 last = previous ? litryn_typesetting_generation(previous->result) + 1 : 0;
    const litryn_typesetting_request q = {.itemization = s->input,
                                          .resolve_font = font,
                                          .shape = shape,
                                          .retain = true,
                                          .previous = previous ? previous->result : NULL,
                                          .source = {.stamp = last + 1,
                                                     .from = change ? last : 0,
                                                     .ranges = change,
                                                     .count = change != NULL,
                                                     .change = fixture_change}};
    CHECK(litryn_typesetting_shape(allocator, &q, out) == LITRYN_OK && out->result &&
          out->told == (change != NULL));
    CHECK(litryn_typesetting_get(out->result, view) == LITRYN_OK);
    return true;
}

/* What the stage may answer for a paragraph otherwise than before, with nothing to tell of it. */
typedef enum answer
{
    SAME,
    RECORD_MORE,
    RECORD_OTHER,
    LACK_MORE,
    LACK_FOR_RECORDS, /* The same bytes, as a stretch it lacked a table for. */
    MARK_OTHER,       /* Of the same records, */
    KEY_OTHER,        /* and by its key alone. */
    ANSWERS
} answer;

/* How the stage reads its paragraphs' settings: not at all, by a key that says them, or by making
 * those asked again to compare; and that of its result for the paragraph before too. */
typedef enum kind
{
    UNSET,
    KEYED,
    PLAIN,
    FOLLOWING
} kind;

/* What the settings that all paragraphs share may be. */
enum
{
    SHARED_FIRST,
    SHARED_OTHER,
    SHARED_FEWER,
    SHARED_NONE,
    SHARED_WAYS
};

/* The stage: its records of a paragraph, or in a slot of the rows of each row, are the lengths of
 * the words there, twice that in other settings, and a word with a `?` lacks its table until the
 * tables have come. One without a key ends its records with how many it has made, which says
 * nothing of the text, and one that reads the paragraph before adds one to a first word of fewer
 * than six where that one's first record is odd: a change runs on from paragraph to paragraph up to
 * a longer first word. */
typedef struct words
{
    litryn_paragraph_slot slot;
    const story *s;
    litryn_typesetting_view shaped;
    kind kind;
    unsigned shared;
    bool tables;
    uint64_t other; /* A bit for each paragraph in other settings, by its number modulo 64, */
    size_t alone;   /* and one more. */
    answer answer;
    size_t answer_at;
    size_t asked, read; /* How many paragraphs' keys and bytes of text the last fill read. */
    litryn_u32 made;
    const litryn_paragraph_result *before;
    litryn_vector records, lacked;
} words;

static bool words_open(words *w, litryn_paragraph_slot slot, kind k)
{
    *w = (words){.slot = slot, .kind = k, .alone = SIZE_MAX, .answer_at = SIZE_MAX};
    CHECK(litryn_vector_init(&w->records, litryn_allocator_system(), sizeof(litryn_u32),
                             _Alignof(litryn_u32)) == LITRYN_OK);
    CHECK(litryn_vector_init(&w->lacked, litryn_allocator_system(),
                             sizeof(litryn_paragraph_stretch),
                             _Alignof(litryn_paragraph_stretch)) == LITRYN_OK);
    return true;
}

static void words_close(words *w)
{
    litryn_vector_destroy(&w->records);
    litryn_vector_destroy(&w->lacked);
}

/* The stage reads the paragraph before only of whole paragraphs. */
static kind kind_in(litryn_paragraph_slot slot, kind k)
{
    return k == FOLLOWING && slot >= LITRYN_PARAGRAPH_OWN ? PLAIN : k;
}

/* What it makes one result of: a paragraph's text, or a row's. */
typedef struct unit
{
    size_t paragraph, start, length;
} unit;

static size_t units(const litryn_typesetting_view *v, litryn_paragraph_slot slot)
{
    return slot < LITRYN_PARAGRAPH_OWN ? v->paragraph_count : v->rows->count;
}

static unit unit_at(const litryn_typesetting_view *v, litryn_paragraph_slot slot, size_t i)
{
    if (slot < LITRYN_PARAGRAPH_OWN)
    {
        const litryn_typesetting_paragraph p = litryn_typesetting_paragraph_at(v, i);
        return (unit){i, p.logical_start, p.logical_length};
    }
    const litryn_shape_row_text r = litryn_shape_row_text_at(v, i);
    return (unit){r.paragraph, r.logical_start, r.logical_length};
}

static const litryn_paragraph_result *unit_result(const litryn_typesetting_view *v,
                                                  litryn_paragraph_slot slot, size_t i)
{
    return slot < LITRYN_PARAGRAPH_OWN ? test_result_in(v, slot, i) : test_row_result(v, slot, i);
}

static answer answer_of(const words *w, size_t i)
{
    return i == w->answer_at ? w->answer : SAME;
}

static bool other_settings(const words *w, size_t i)
{
    return ((w->other >> (i % 64)) & 1) != 0 || i == w->alone;
}

/* What the key says of the settings of paragraph i; zero for a stage without. */
static litryn_u64 settings(const words *w, size_t i)
{
    const litryn_u64 key = other_settings(w, i) ? 2 : 1;
    return w->kind == KEYED ? key + (answer_of(w, i) == KEY_OTHER ? 2 : 0) : 0;
}

static litryn_u64 ask(void *user, size_t i)
{
    words *w = user;
    ++w->asked;
    return settings(w, i);
}

/* Its two marks: an odd first record, and more than two of them. */
static litryn_u32 marks_of(const words *w, answer now)
{
    const litryn_u32 odd = *(const litryn_u32 *)w->records.data % 2;
    const litryn_u32 many = w->records.length > 2 ? 2 : 0;
    return ((odd | many) ^ (now == MARK_OTHER ? 1 : 0)) << 2 * w->slot;
}

static litryn_result count_words(void *maker, size_t u, litryn_allocator allocator,
                                 litryn_paragraph_result **out)
{
    words *w = maker;
    const unit p = unit_at(&w->shaped, w->slot, u);
    const size_t i = p.paragraph;
    const answer now = answer_of(w, i);
    const unsigned char *text = text_at(&w->s->text, p.start);
    w->read += p.length;
    litryn_vector_clear(&w->records);
    litryn_vector_clear(&w->lacked);
    size_t end = 0;
    for (size_t at = 0; at < p.length; at = end + 1)
    {
        bool lacks = !at && now == LACK_MORE;
        for (end = at; end < p.length && text[end] != ' '; ++end)
        {
            lacks = lacks || (text[end] == '?' && !w->tables);
        }
        const litryn_paragraph_stretch word = {(litryn_u32)at, (litryn_u32)(end - at)};
        const litryn_u32 length = other_settings(w, i) ? 2 * word.length : word.length;
        CHECK(litryn_vector_append(&w->records, &length, 1) == LITRYN_OK);
        CHECK(!lacks || litryn_vector_append(&w->lacked, &word, 1) == LITRYN_OK);
    }
    litryn_u32 *lengths = w->records.data;
    CHECK(w->kind != FOLLOWING || !w->before == !i);
    if (w->kind == FOLLOWING && i && lengths[0] < 6)
    {
        lengths[0] += *(const litryn_u32 *)litryn_paragraph_records(w->before) % 2;
    }
    if (now == RECORD_MORE)
    {
        const litryn_u32 first = lengths[0];
        CHECK(litryn_vector_append(&w->records, &first, 1) == LITRYN_OK);
    }
    else if (now == RECORD_OTHER)
    {
        ++lengths[0];
    }
    else if (now == LACK_FOR_RECORDS)
    {
        w->records.length -= 2;
        const litryn_u32 *last = lengths + w->records.length;
        const litryn_paragraph_stretch two = {last[0], last[1]};
        CHECK(!w->lacked.length && litryn_vector_append(&w->lacked, &two, 1) == LITRYN_OK);
    }
    const litryn_u32 flags = marks_of(w, now);
    ++w->made;
    CHECK(w->kind < PLAIN || litryn_vector_append(&w->records, &w->made, 1) == LITRYN_OK);
    const litryn_result status =
        litryn_paragraph_result_make(allocator, &w->records, &w->lacked, out);
    if (status == LITRYN_OK)
    {
        (*out)->flags = flags;
    }
    return status;
}

/* Whether two results have the same records: all but the last of a stage without a key. */
static bool same_lengths(const litryn_paragraph_result *x, const litryn_paragraph_result *y)
{
    return x->count == y->count && !memcmp(litryn_paragraph_records(x), litryn_paragraph_records(y),
                                           (x->count - 1) * sizeof(litryn_u32));
}

static bool same_words(const words *w, const litryn_paragraph_result *x,
                       const litryn_paragraph_result *y)
{
    return same_lengths(x, y) &&
           (w->kind >= PLAIN ||
            ((const litryn_u32 *)litryn_paragraph_records(x))[x->count - 1] ==
                ((const litryn_u32 *)litryn_paragraph_records(y))[y->count - 1]);
}

static bool same_result(const words *w, const litryn_paragraph_result *x,
                        const litryn_paragraph_result *y)
{
    return same_words(w, x, y) && x->key == y->key && x->flags == y->flags &&
           x->lacked == y->lacked &&
           !memcmp(litryn_paragraph_lacked(x), litryn_paragraph_lacked(y),
                   x->lacked * sizeof(litryn_paragraph_stretch));
}

/* The stage on a story's shaping. */
static litryn_paragraph_result_stage stage_on(words *w, const story *s,
                                              const litryn_typesetting_report *shaped)
{
    static const litryn_u64 shared[][2] = {[SHARED_FIRST] = {5, 7},
                                           [SHARED_OTHER] = {5, 8},
                                           [SHARED_FEWER] = {5, 7},
                                           [SHARED_NONE] = {0}};
    static const size_t counts[] = {
        [SHARED_FIRST] = 2, [SHARED_OTHER] = 2, [SHARED_FEWER] = 1, [SHARED_NONE] = 0};
    w->s = s;
    CHECK(litryn_typesetting_get(shaped->result, &w->shaped) == LITRYN_OK);
    return (litryn_paragraph_result_stage){.slot = w->slot,
                                           .settings = w->kind != UNSET,
                                           .shared = shared[w->shared],
                                           .shared_count = counts[w->shared],
                                           .key = w->kind == KEYED ? ask : NULL,
                                           .user = w,
                                           .tables = w->tables,
                                           .before = w->kind == FOLLOWING ? &w->before : NULL,
                                           .make = count_words,
                                           .maker = w,
                                           .same = w->kind >= PLAIN ? same_lengths : NULL};
}

/* Its fill, what that counted, and the shaping's view then. */
static litryn_result fill(words *w, const story *s, const litryn_typesetting_report *shaped,
                          litryn_vector *changes, litryn_stage_count *work,
                          litryn_typesetting_view *view)
{
    const litryn_paragraph_result_stage stage = stage_on(w, s, shaped);
    w->asked = w->read = 0;
    *work = (litryn_stage_count){0};
    const litryn_result status =
        litryn_paragraphs_fill(shaped->result, shaped, &stage, changes, work);
    CHECK(litryn_typesetting_get(shaped->result, view) == LITRYN_OK);
    return status;
}

/* Whether the check of a fill finds in every paragraph what the stage makes of it now. */
static bool right(words *w, const story *s, const litryn_typesetting_report *shaped)
{
    const litryn_paragraph_result_stage stage = stage_on(w, s, shaped);
    bool filled = false;
    CHECK(litryn_paragraphs_filled(shaped->result, &stage, &filled) == LITRYN_OK);
    return filled;
}

/* The text's changes as its shaping tells them, for a fill to add to. */
static bool changes_open(litryn_vector *changes, const litryn_typesetting_report *shaped,
                         litryn_allocator allocator)
{
    CHECK(litryn_vector_init(changes, allocator, sizeof(litryn_edit_range),
                             _Alignof(litryn_edit_range)) == LITRYN_OK);
    CHECK(litryn_vector_append(changes, shaped->changes, shaped->change_count) == LITRYN_OK);
    return true;
}

/* How many of a shaping's kept paragraphs `changes` has among them, each other one told as the
 * shaping tells it; SIZE_MAX where one is not. */
static size_t named_in(const litryn_vector *changes, const litryn_typesetting_report *shaped,
                       size_t paragraphs)
{
    litryn_edit_walk text = litryn_edit_walk_of(shaped->changes, shaped->change_count);
    litryn_edit_walk all = litryn_edit_walk_of(changes->data, changes->length);
    size_t named = 0;
    for (size_t i = 0; i < paragraphs; ++i)
    {
        const size_t last = litryn_edit_walk_from(&text, i);
        const size_t was = litryn_edit_walk_from(&all, i);
        if (was != last && was != SIZE_MAX)
        {
            return SIZE_MAX;
        }
        named += was != last;
    }
    return named;
}

/* The marks of a shaping's paragraphs, against a look at each result. */
static bool marks_are_right(const litryn_typesetting_view *v)
{
    litryn_u32 all = 0;
    for (unsigned k = 0; k < 4u * LITRYN_PARAGRAPH_SLOTS; ++k)
    {
        const litryn_u32 marks = (k % 2 ? 3u : 1u) << k / 2; /* Each alone and with the next. */
        size_t first = SIZE_MAX;
        CHECK(litryn_paragraph_marked(v, v->paragraph_count, marks) == SIZE_MAX);
        for (size_t i = v->paragraph_count; i-- > 0;)
        {
            litryn_u32 has = 0;
            for (unsigned slot = 0; slot < LITRYN_PARAGRAPH_SLOTS; ++slot)
            {
                for (size_t u = 0; u < units(v, (litryn_paragraph_slot)slot); ++u)
                {
                    const litryn_paragraph_result *r =
                        unit_result(v, (litryn_paragraph_slot)slot, u);
                    has |= r && unit_at(v, (litryn_paragraph_slot)slot, u).paragraph == i ? r->flags
                                                                                          : 0;
                }
            }
            all |= has;
            first = has & marks ? i : first;
            CHECK(litryn_paragraph_marked(v, i, marks) == first);
        }
    }
    CHECK(litryn_paragraph_marks(v) == all);
    return true;
}

/* A short text's earlier shaping, each of its slots filled; and one made of it, told of the second
 * paragraph's settings, that nothing filled. */
typedef struct earlier
{
    litryn_typesetting_report shaped, unfilled;
    litryn_typesetting_view view;
    kind kind;
    const litryn_paragraph_result *held[LITRYN_PARAGRAPH_SLOTS][ROWS];
    uint64_t digest[LITRYN_PARAGRAPH_SLOTS];
} earlier;

static bool earlier_open(earlier *was, const story *s, size_t count, kind k)
{
    const litryn_allocator system = litryn_allocator_system();
    *was = (earlier){.kind = k};
    CHECK(shape_story(s, NULL, NULL, system, &was->shaped, &was->view) &&
          was->view.paragraph_count == count && was->view.rows->count <= ROWS);
    /* A paragraph's slots are filled before the rows' or after them. */
    const unsigned first = k == KEYED ? LITRYN_PARAGRAPH_OWN : 0;
    for (unsigned i = 0; i < LITRYN_PARAGRAPH_SLOTS; ++i)
    {
        const litryn_paragraph_slot slot =
            (litryn_paragraph_slot)((first + i) % LITRYN_PARAGRAPH_SLOTS);
        words w;
        litryn_stage_count work;
        CHECK(words_open(&w, slot, kind_in(slot, k)));
        CHECK(fill(&w, s, &was->shaped, NULL, &work, &was->view) == LITRYN_OK &&
              work.made == units(&was->view, slot) && !work.compared &&
              w.asked == (k == KEYED ? count : 0));
        words_close(&w);
    }
    for (unsigned i = 0; i < LITRYN_PARAGRAPH_SLOTS; ++i)
    {
        const litryn_paragraph_slot slot = (litryn_paragraph_slot)i;
        was->digest[i] = test_results_digest(&was->view, slot);
        for (size_t u = 0; u < units(&was->view, slot); ++u)
        {
            was->held[i][u] = unit_result(&was->view, slot, u);
        }
    }
    static const litryn_edit_range second = {1, 2, 1};
    litryn_typesetting_view view;
    CHECK(shape_story(s, &was->shaped, &second, system, &was->unfilled, &view) &&
          was->unfilled.work.kept_paragraphs == count);
    return true;
}

static void earlier_close(earlier *was)
{
    litryn_typesetting_destroy(was->unfilled.result);
    litryn_typesetting_destroy(was->shaped.result);
}

/* What a later fill finds: how its shaping came of the earlier one, told of the edit or by
 * comparing their paragraphs, or told of it by the one between them that nothing filled; how its
 * stage reads settings, and which paragraphs (a bit each) have others; and whether what they all
 * share is another, and the tables have come. */
typedef enum way
{
    TOLD,
    COMPARED,
    UNFILLED,
    WAYS
} way;

typedef struct later
{
    way how;
    kind kind;
    unsigned shared;
    bool tables;
    uint64_t other;
} later;

typedef struct edit
{
    litryn_edit_range change;
    const char *with; /* The paragraph in its place. */
} edit;

/* What a fill has to do, one result at a time from the first. */
typedef struct reference
{
    size_t made, compared, asked, named;
    bool again[MOST]; /* The paragraphs with other records than before. */
    bool other[ROWS]; /* And of each result, whether it had them, */
    const litryn_paragraph_result *held[LITRYN_PARAGRAPH_SLOTS][ROWS]; /* what it was before, */
    const litryn_paragraph_result *after[ROWS]; /* and what it is: that one, or one like this. */
    litryn_paragraph_result *own[ROWS];         /* Those it made itself. */
} reference;

static void reference_drop(reference *r)
{
    for (size_t i = 0; i < ROWS; ++i)
    {
        litryn_paragraph_result_drop(r->own[i]);
    }
}

/* What a slot holds of each paragraph or row before anything fills it: of a kept paragraph what the
 * earlier shaping has, and in a slot of the rows that of each kept row, those of a changed
 * paragraph too. */
static bool reference_held(reference *r, const earlier *was,
                           const litryn_typesetting_report *shaped,
                           const litryn_typesetting_view *now)
{
    litryn_edit_walk walk = litryn_edit_walk_of(shaped->changes, shaped->change_count);
    CHECK(now->rows->count <= ROWS);
    for (size_t i = 0; shaped->work.kept_paragraphs && i < now->paragraph_count; ++i)
    {
        const size_t last = litryn_edit_walk_from(&walk, i);
        for (unsigned k = 0; last != SIZE_MAX && k < LITRYN_PARAGRAPH_OWN; ++k)
        {
            r->held[k][i] = was->held[k][last];
        }
    }
    for (size_t row = 0; row < now->rows->count; ++row)
    {
        const litryn_shape_row *is = litryn_blocks_get(now->rows, row);
        for (size_t last = 0; last < was->view.rows->count; ++last)
        {
            const litryn_shape_row *one = litryn_blocks_get(was->view.rows, last);
            for (unsigned k = LITRYN_PARAGRAPH_OWN;
                 one->chunk == is->chunk && k < LITRYN_PARAGRAPH_SLOTS; ++k)
            {
                r->held[k][row] = was->held[k][last];
            }
        }
    }
    return true;
}

/* Whether the slots, but for `slot`, hold what `r` says; those after it in a row whose records
 * there are others now hold nothing. */
static bool reference_stands(const reference *r, const litryn_typesetting_view *now,
                             litryn_paragraph_slot slot)
{
    for (unsigned k = 0; k < LITRYN_PARAGRAPH_SLOTS; ++k)
    {
        for (size_t u = 0; k != slot && u < units(now, (litryn_paragraph_slot)k); ++u)
        {
            const bool emptied = slot >= LITRYN_PARAGRAPH_OWN && k > slot && r->other[u];
            CHECK(unit_result(now, (litryn_paragraph_slot)k, u) ==
                  (emptied ? NULL : r->held[k][u]));
        }
    }
    return true;
}

/* A fill asks the paragraphs it is told of where it knows of all the others, every one where it
 * does not, and none without any settings now and before; and one that reads the paragraph before
 * those too that follow another than they did, or one that has other records now. */
static bool reference_open(reference *r, words *w, const earlier *was, const story *s,
                           const litryn_typesetting_report *shaped, const edit *e, const later *l)
{
    (void)stage_on(w, s, shaped);
    const bool looks = was->kind != UNSET || l->kind != UNSET;
    const bool all = was->kind == UNSET || l->kind == UNSET || l->shared || l->how != TOLD;
    const bool follows = w->kind == FOLLOWING;
    const size_t behind = e->change.start + e->change.length;
    const size_t count = units(&w->shaped, w->slot);
    bool other = false; /* The paragraph before has other records. */
    *r = (reference){0};
    CHECK(reference_held(r, was, shaped, &w->shaped));
    for (size_t u = 0; u < count;)
    {
        const size_t i = unit_at(&w->shaped, w->slot, u).paragraph;
        const bool told = i - e->change.start < e->change.length;
        const bool asked = (looks && (all || told)) || (follows && (i == behind || other));
        bool compared = false;
        bool keyed = asked;
        other = false;
        for (; u < count && unit_at(&w->shaped, w->slot, u).paragraph == i; ++u)
        {
            const litryn_paragraph_result *held = r->after[u] = r->held[w->slot][u];
            const bool needed = !held || (held->lacked && l->tables);
            keyed = keyed || needed;
            compared = compared || (held && (asked || needed));
            if (needed || (asked && (l->kind >= PLAIN || held->key != settings(w, i))))
            {
                w->before = follows && i ? r->after[i - 1] : NULL;
                CHECK(count_words(w, u, litryn_allocator_system(), &r->own[u]) == LITRYN_OK);
                r->own[u]->key = settings(w, i);
                r->other[u] = !held || !same_words(w, held, r->own[u]);
                r->again[i] = r->again[i] || (held && r->other[u]);
                r->after[u] = held && same_result(w, held, r->own[u]) ? held : r->own[u];
                other = other || r->other[u];
                ++r->made;
            }
        }
        r->asked += l->kind == KEYED && keyed;
        r->compared += compared;
    }
    litryn_edit_walk walk = litryn_edit_walk_of(shaped->changes, shaped->change_count);
    for (size_t i = 0; i < w->shaped.paragraph_count; ++i)
    {
        r->named += shaped->work.kept_paragraphs && r->again[i] &&
                    litryn_edit_walk_from(&walk, i) != SIZE_MAX;
    }
    return true;
}

/* One later fill against what the paragraphs, one by one, say it has to do. */
static bool later_fill(litryn_paragraph_slot slot, const earlier *was, const story *s,
                       const edit *e, const later *l)
{
    words w;
    CHECK(words_open(&w, slot, kind_in(slot, l->kind)));
    w.shared = l->shared;
    w.tables = l->tables;
    w.other = l->other;
    litryn_typesetting_report shaped;
    litryn_typesetting_view now;
    CHECK(shape_story(s, l->how == UNFILLED ? &was->unfilled : &was->shaped,
                      l->how == COMPARED ? NULL : &e->change, litryn_allocator_system(), &shaped,
                      &now) &&
          now.paragraph_count <= MOST);
    const size_t count = units(&now, slot);
    reference r;
    CHECK(reference_open(&r, &w, was, s, &shaped, e, l));
    for (unsigned k = 0; k < LITRYN_PARAGRAPH_SLOTS; ++k)
    {
        for (size_t u = 0; u < units(&now, (litryn_paragraph_slot)k); ++u)
        {
            CHECK(unit_result(&now, (litryn_paragraph_slot)k, u) == r.held[k][u]);
        }
    }

    litryn_vector changes;
    litryn_stage_count work;
    CHECK(changes_open(&changes, &shaped, litryn_allocator_system()));
    CHECK(fill(&w, s, &shaped, &changes, &work, &now) == LITRYN_OK);
    CHECK(work.made == r.made && work.compared == r.compared && w.asked == r.asked && !work.copied);
    CHECK(named_in(&changes, &shaped, now.paragraph_count) == r.named);
    litryn_edit_walk text = litryn_edit_walk_of(shaped.changes, shaped.change_count);
    litryn_edit_walk walk = litryn_edit_walk_of(changes.data, changes.length);
    for (size_t i = 0; i < now.paragraph_count; ++i)
    {
        /* A shaping that keeps nothing has nothing to tell of. */
        CHECK((litryn_edit_walk_from(&walk, i) == SIZE_MAX) ==
              (shaped.work.kept_paragraphs &&
               (litryn_edit_walk_from(&text, i) == SIZE_MAX || r.again[i])));
    }
    for (size_t u = 0; u < count; ++u)
    {
        const litryn_paragraph_result *is = unit_result(&now, slot, u);
        CHECK(is && (is == r.held[slot][u]) == (r.after[u] == r.held[slot][u]) &&
              same_result(&w, is, r.after[u]));
    }
    CHECK(reference_stands(&r, &now, slot));
    CHECK(litryn_blocks_check(now.rows) == LITRYN_OK && marks_are_right(&now));

    /* The check finds other settings that nobody told of. So does a second fill, which knows only
     * that the shaping is the one it filled; a third finds nothing else. */
    size_t untold = 0;
    litryn_paragraph_result *cold[ROWS] = {0};
    (void)stage_on(&w, s, &shaped);
    for (size_t u = 0; u < count; ++u)
    {
        w.before = w.kind == FOLLOWING && u ? cold[u - 1] : NULL;
        CHECK(count_words(&w, u, litryn_allocator_system(), &cold[u]) == LITRYN_OK);
        cold[u]->key = settings(&w, unit_at(&now, slot, u).paragraph);
        untold += !same_result(&w, cold[u], r.after[u]);
    }
    const size_t each = l->kind >= PLAIN ? count : 0;
    CHECK(right(&w, s, &shaped) == !untold);
    CHECK(fill(&w, s, &shaped, NULL, &work, &now) == LITRYN_OK &&
          work.made == (each ? each : untold));
    CHECK(right(&w, s, &shaped) && marks_are_right(&now));
    const uint64_t filled = test_results_holding(&now, slot);
    CHECK(fill(&w, s, &shaped, NULL, &work, &now) == LITRYN_OK && work.made == each &&
          !work.copied && test_results_holding(&now, slot) == filled);
    for (size_t u = 0; u < count; ++u)
    {
        CHECK(same_result(&w, unit_result(&now, slot, u), cold[u]));
        litryn_paragraph_result_drop(cold[u]);
    }
    size_t lacking = SIZE_MAX;
    for (size_t i = now.paragraph_count; i-- > 0;)
    {
        lacking = test_lacked_in(&now, slot, i) ? i : lacking;
        CHECK(test_lacking(&now, slot, i) == lacking &&
              litryn_paragraph_lacks(&now, slot, i) == (lacking == i));
    }
    CHECK((lacking == SIZE_MAX) == l->tables);
    for (unsigned k = 0; k < LITRYN_PARAGRAPH_SLOTS; ++k)
    {
        CHECK(test_results_digest(&was->view, (litryn_paragraph_slot)k) == was->digest[k]);
    }
    reference_drop(&r);
    litryn_vector_destroy(&changes);
    litryn_typesetting_destroy(shaped.result);
    words_close(&w);
    return true;
}

static void text_add(char *text, size_t room, const char *paragraph)
{
    const size_t n = strlen(text);
    const int written = snprintf(text + n, room - n, "%s%s", n ? "\n" : "", paragraph);
    CHECK(written > 0 && (size_t)written < room - n);
}

/* Every way a later fill may differ from the one before it, each with all the others: it makes
 * exactly the paragraphs or rows that have to be, tells those kept paragraphs that have other
 * records, and leaves every other the very result it has, in this slot, in the others and in the
 * earlier shaping. */
static bool every_difference(const document *d)
{
    static char whole[LONG + 1];
    static char ended[LONG + 1];
    static char texts[2][LONG + 256];
    for (size_t i = 0; i < LONG; ++i)
    {
        whole[i] = ended[i] = i % 5 == 4 ? ' ' : 'a';
    }
    ended[LONG - 1] = 'b';
    const char *const base[] = {"one two", "three? four", whole, "five", "six? seven eight"};
    const size_t count = sizeof(base) / sizeof(*base);
    const edit edits[] = {
        {{0, 1, 1}, "one two three"}, /* The first paragraph, */
        {{2, 3, 1}, ended},           /* the end of the long one, */
        {{2, 2, 1}, "new? one"},      /* one more, */
        {{1, 2, 0}, NULL},            /* one less, */
        {{3, 4, 1}, "five"},          /* and one told of that reads the same. */
    };
    /* The kinds of the earlier fill and of the later one: a stage may come to have settings, or
     * have none any more, as hyphenation where its patterns are given or not. */
    static const kind kinds[][2] = {{UNSET, UNSET}, {UNSET, KEYED}, {KEYED, UNSET},
                                    {KEYED, KEYED}, {PLAIN, PLAIN}, {FOLLOWING, FOLLOWING}};
    size_t fills = 0;
    for (size_t k = 0; k < sizeof(edits) / sizeof(*edits); ++k)
    {
        const edit *e = &edits[k];
        texts[0][0] = texts[1][0] = 0;
        for (size_t i = 0; i < count; ++i)
        {
            text_add(texts[0], sizeof(texts[0]), base[i]);
            if (i == e->change.start && e->with)
            {
                text_add(texts[1], sizeof(texts[1]), e->with);
            }
            if (i < e->change.start || i >= e->change.end)
            {
                text_add(texts[1], sizeof(texts[1]), base[i]);
            }
        }
        story before;
        story after;
        CHECK(story_open(&before, d, texts[0]) && story_open(&after, d, texts[1]));
        for (size_t m = 0; m < sizeof(kinds) / sizeof(*kinds); ++m)
        {
            earlier was;
            CHECK(earlier_open(&was, &before, count, kinds[m][0]));
            /* Each paragraph in other settings or not. */
            const unsigned settled = kinds[m][1] == UNSET ? 1 : 1u << after.text.paragraph_count;
            for (unsigned c = 0; c < settled * 2u * SHARED_WAYS * WAYS; ++c)
            {
                const unsigned way_of = c / settled;
                const later l = {.how = (way)(way_of % WAYS),
                                 .kind = kinds[m][1],
                                 .shared = way_of / WAYS % SHARED_WAYS,
                                 .tables = way_of / WAYS / SHARED_WAYS != 0,
                                 .other = c % settled};
                const unsigned slots =
                    l.kind == FOLLOWING ? LITRYN_PARAGRAPH_OWN : LITRYN_PARAGRAPH_SLOTS;
                const unsigned slot = (c + way_of + (unsigned)k) % slots;
                CHECK(later_fill((litryn_paragraph_slot)slot, &was, &after, e, &l));
                ++fills;
            }
            earlier_close(&was);
        }
        story_close(&before);
        story_close(&after);
    }
    printf("PASS: %zu later fills make the results they have to and no other\n", fills);
    return true;
}

/* A paragraph of `count` words of four letters, the one at `edited` with one more, and an end. */
static bool story_words(story *s, const document *d, size_t count, size_t edited)
{
    static char text[1u << 18];
    size_t n = 0;
    CHECK(5 * count + sizeof("a\nend") < sizeof(text));
    for (size_t i = 0; i < count; ++i)
    {
        const size_t letters = i == edited ? 5 : 4;
        text[n] = ' ';
        n += i != 0;
        memset(text + n, 'a', letters);
        n += letters;
    }
    memcpy(text + n, "\nend", sizeof("\nend"));
    return story_open(s, d, text);
}

/* A long paragraph edited keeps the rows its shaping keeps with all that was made of them, and
 * nothing that was made of the whole paragraph. However long it is, a fill then reads the text of
 * the few rows at the edit, and one key; in other settings it reads them all. */
static bool long_paragraph(const document *d)
{
    const size_t lengths[] = {400, 4000, test_size_reduced() ? 12000 : 40000};
    for (size_t n = 0; n < sizeof(lengths) / sizeof(*lengths); ++n)
    {
        const size_t count = lengths[n];
        const size_t places[] = {0, count / 2, count - 1};
        const litryn_allocator system = litryn_allocator_system();
        story before;
        litryn_typesetting_report shaped;
        litryn_typesetting_view was;
        CHECK(story_words(&before, d, count, SIZE_MAX) &&
              shape_story(&before, NULL, NULL, system, &shaped, &was) && was.paragraph_count == 2 &&
              was.rows->count > count / 256);
        for (unsigned k = 0; k < LITRYN_PARAGRAPH_SLOTS; ++k)
        {
            words w;
            litryn_stage_count work;
            CHECK(words_open(&w, (litryn_paragraph_slot)k, KEYED) &&
                  fill(&w, &before, &shaped, NULL, &work, &was) == LITRYN_OK && w.asked == 2 &&
                  w.read == before.text.utf8_length);
            words_close(&w);
        }
        for (size_t at = 0; at < 2 * sizeof(places) / sizeof(*places); ++at)
        {
            static const litryn_edit_range change = {0, 1, 1};
            const bool settled = at % 2 != 0;
            story after;
            litryn_typesetting_report next;
            litryn_typesetting_view now;
            CHECK(story_words(&after, d, count, places[at / 2]) &&
                  shape_story(&after, &shaped, &change, system, &next, &now));
            size_t kept = 0;
            for (size_t row = 0; row < now.rows->count; ++row)
            {
                bool held = false;
                for (unsigned k = LITRYN_PARAGRAPH_OWN; k < LITRYN_PARAGRAPH_SLOTS; ++k)
                {
                    held = test_row_result(&now, (litryn_paragraph_slot)k, row) != NULL;
                }
                kept += held;
            }
            CHECK(kept + 4 >= was.rows->count && kept < now.rows->count);
            for (unsigned k = 0; k < LITRYN_PARAGRAPH_SLOTS; ++k)
            {
                const litryn_paragraph_slot slot = (litryn_paragraph_slot)k;
                words w;
                litryn_stage_count work;
                CHECK(words_open(&w, slot, KEYED));
                w.other = settled; /* The first paragraph. */
                /* Other records in a row leave none of those made after them. */
                CHECK((test_result_in(&now, slot, 0) != NULL) ==
                      (settled ? slot == LITRYN_PARAGRAPH_OWN && places[at / 2] != 0
                               : slot >= LITRYN_PARAGRAPH_OWN && places[at / 2] != 0));
                CHECK(!right(&w, &after, &next));
                CHECK(fill(&w, &after, &next, NULL, &work, &now) == LITRYN_OK && w.asked == 1);
                CHECK(settled || slot < LITRYN_PARAGRAPH_OWN
                          ? w.read == after.text.utf8_length - 3
                          : work.made == now.rows->count - kept && w.read <= 4096);
                CHECK(right(&w, &after, &next));
                words_close(&w);
            }
            litryn_typesetting_destroy(next.result);
            story_close(&after);
        }
        litryn_typesetting_destroy(shaped.result);
        story_close(&before);
    }
    puts("PASS: a long paragraph edited is a few rows' results made, however long it is");
    return true;
}

/* So many words, then those of `middle`, then as many again, and a short paragraph. */
static bool story_about(story *s, const document *d, size_t count, const char *middle)
{
    static char text[1u << 14];
    size_t n = 0;
    CHECK(10 * count + strlen(middle) + sizeof("\nend") < sizeof(text));
    for (size_t half = 0; half < 2; ++half)
    {
        for (size_t i = 0; i < count; ++i, n += 5)
        {
            memcpy(text + n, "word ", 5);
        }
        n += half ? 0 : (size_t)snprintf(text + n, sizeof(text) - n, "%s ", middle);
    }
    memcpy(text + n, "\nend", sizeof("\nend"));
    return story_open(s, d, text);
}

/* A number that becomes another of as many digits leaves what was made of its row's characters, as
 * every digit is the same to the rules that divide lines; what reads the glyphs is made again, and
 * everything is where the text is another. */
static bool another_number(const document *d)
{
    static const struct
    {
        const char *middle;
        bool keeps;
    } to[] = {{"note 8 here", true},  {"note 0 here", true},  {"note 18 here", false},
              {"note x here", false}, {"note 7 hers", false}, {"note 8 hers", false},
              {"note 7, here", false}};

    static const litryn_edit_range change = {0, 1, 1};
    const litryn_allocator system = litryn_allocator_system();
    for (size_t at = 0; at < 2 * sizeof(to) / sizeof(*to); ++at)
    {
        const size_t count = at % 2 ? 600 : 3;
        story before;
        story after;
        litryn_typesetting_report shaped;
        litryn_typesetting_report next;
        litryn_typesetting_view was;
        litryn_typesetting_view now;
        CHECK(story_about(&before, d, count, "note 7 here") &&
              shape_story(&before, NULL, NULL, system, &shaped, &was));
        for (unsigned k = 0; k < LITRYN_PARAGRAPH_SLOTS; ++k)
        {
            words w;
            litryn_stage_count work;
            CHECK(words_open(&w, (litryn_paragraph_slot)k, UNSET) &&
                  fill(&w, &before, &shaped, NULL, &work, &was) == LITRYN_OK);
            words_close(&w);
        }
        CHECK(story_about(&after, d, count, to[at / 2].middle) &&
              shape_story(&after, &shaped, &change, system, &next, &now) &&
              (count == 3) == (now.rows->count == 2));
        size_t made = 0; /* The rows made again: what a line search reads of them is empty. */
        for (size_t row = 0; row < now.rows->count; ++row)
        {
            const bool again = !test_row_result(&now, LITRYN_PARAGRAPH_TEXT, row);
            made += again;
            for (unsigned k = LITRYN_PARAGRAPH_OWN; k < LITRYN_PARAGRAPH_SET; ++k)
            {
                const litryn_paragraph_result *held =
                    test_row_result(&now, (litryn_paragraph_slot)k, row);
                CHECK(!again || (held != NULL) == to[at / 2].keeps);
                CHECK(!to[at / 2].keeps ||
                      held == test_row_result(&was, (litryn_paragraph_slot)k, row));
            }
        }
        CHECK(made && made <= 2);
        litryn_typesetting_destroy(next.result);
        litryn_typesetting_destroy(shaped.result);
        story_close(&after);
        story_close(&before);
    }
    return true;
}

/* Fills the keys of a story's paragraphs, which are then the very ones made of them now, and counts
 * the bytes of those made. */
static bool fill_keys(const litryn_typesetting_report *shaped, size_t *made,
                      litryn_typesetting_view *view)
{
    bool same = false;
    *made = 0;
    CHECK(litryn_paragraph_keys_fill(shaped->result, shaped, made, &same) == LITRYN_OK && same);
    CHECK(litryn_typesetting_get(shaped->result, view) == LITRYN_OK);
    return true;
}

/* A word more in a paragraph writes the few rows at it into the key again, and where the others
 * are, however long the paragraph is. */
static bool key_of_a_long_paragraph(const document *d)
{
    const size_t lengths[] = {400, 4000, test_size_reduced() ? 12000 : 40000};
    for (size_t n = 0; n < sizeof(lengths) / sizeof(*lengths); ++n)
    {
        const size_t count = lengths[n];
        const size_t places[] = {0, count / 2, count - 1};
        const litryn_allocator system = litryn_allocator_system();
        story before;
        litryn_typesetting_report shaped;
        litryn_typesetting_view was;
        size_t made;
        CHECK(story_words(&before, d, count, SIZE_MAX) &&
              shape_story(&before, NULL, NULL, system, &shaped, &was) &&
              fill_keys(&shaped, &made, &was) && made > before.text.utf8_length);
        for (size_t at = 0; at < sizeof(places) / sizeof(*places); ++at)
        {
            static const litryn_edit_range change = {0, 1, 1};
            story after;
            litryn_typesetting_report next;
            litryn_typesetting_view now;
            CHECK(story_words(&after, d, count, places[at]) &&
                  shape_story(&after, &shaped, &change, system, &next, &now) &&
                  fill_keys(&next, &made, &now));
            CHECK(made > 512 && made <= 8192 + now.rows->count * sizeof(litryn_paragraph_result *));
            const litryn_paragraph_result *keys[2] = {
                test_result_in(&was, LITRYN_PARAGRAPH_KEY, 0),
                test_result_in(&now, LITRYN_PARAGRAPH_KEY, 0)};
            CHECK(!litryn_paragraph_key_equal(keys[0], keys[1]) &&
                  test_result_in(&was, LITRYN_PARAGRAPH_KEY, 1) ==
                      test_result_in(&now, LITRYN_PARAGRAPH_KEY, 1));
            litryn_typesetting_destroy(next.result);
            story_close(&after);
        }
        litryn_typesetting_destroy(shaped.result);
        story_close(&before);
    }
    puts("PASS: a word more writes a few rows of its paragraph's key, however long that is");
    return true;
}

/* A long paragraph's words, with `spaces` pieces of text of a space each in the midst of them, and
 * a short paragraph. */
static bool story_spaces(story *s, const document *d, size_t spaces)
{
    static const unsigned char phrase[] = "wide waters run ";
    litryn_text_flow_builder b = {.source = d->f.source};
    CHECK(litryn_text_flow_init(&b, litryn_allocator_system(), d->typography) == LITRYN_OK);
    for (size_t half = 0; half < 2; ++half)
    {
        for (size_t i = 0; i < 200; ++i)
        {
            CHECK(litryn_text_flow_generated(&b, &d->style, phrase, sizeof(phrase) - 1) ==
                  LITRYN_OK);
        }
        for (size_t i = 0; !half && i < spaces; ++i)
        {
            CHECK(litryn_text_flow_generated(&b, &d->style, phrase + 4, 1) == LITRYN_OK);
        }
    }
    CHECK(litryn_text_flow_boundary(&b) == LITRYN_OK &&
          litryn_text_flow_generated(&b, &d->style, phrase, 4) == LITRYN_OK);
    CHECK(litryn_text_flow_finish(&b) == LITRYN_OK &&
          litryn_text_itemization_seal(b.result) == LITRYN_OK);
    litryn_text_flow_release(&b);
    s->input = b.result;
    CHECK(litryn_text_itemization_get(s->input, &s->text) == LITRYN_OK);
    return true;
}

/* A space that more pieces of the text give than before is the same space, in the same place, but
 * what a key says of it is other: its row is made again, and no more than the rows beside it. */
static bool space_of_more_suppliers(const document *d)
{
    static const litryn_edit_range change = {0, 1, 1};
    const litryn_allocator system = litryn_allocator_system();
    story before;
    litryn_typesetting_report shaped;
    litryn_typesetting_view was;
    size_t made;
    CHECK(story_spaces(&before, d, 1) && shape_story(&before, NULL, NULL, system, &shaped, &was) &&
          was.rows->count > 8 && fill_keys(&shaped, &made, &was));
    for (size_t spaces = 0; spaces < 4; ++spaces)
    {
        story after;
        litryn_typesetting_report next;
        litryn_typesetting_view now;
        CHECK(story_spaces(&after, d, spaces) &&
              after.text.utf8_length == before.text.utf8_length &&
              shape_story(&after, &shaped, &change, system, &next, &now) &&
              fill_keys(&next, &made, &now));
        CHECK(spaces == 1 ? !made : made > 512 && made <= 8192);
        litryn_typesetting_destroy(next.result);
        story_close(&after);
    }
    litryn_typesetting_destroy(shaped.result);
    story_close(&before);
    return true;
}

/* However long a text is, a paragraph edited, or put in other settings, is one result made and one
 * paragraph's settings read, and for a stage that reads the paragraph before the next one's too.
 * Tables that have come make the paragraphs that lacked one, wherever they stand. */
static bool any_length(const document *d, kind k)
{
    const size_t lengths[] = {10, 300, test_size_reduced() ? 1100 : 6000};
    for (size_t n = 0; n < sizeof(lengths) / sizeof(*lengths); ++n)
    {
        const size_t count = lengths[n];
        const size_t places[] = {0, count / 2, count - 1};
        const litryn_allocator system = litryn_allocator_system();
        words w;
        story before;
        litryn_typesetting_report shaped;
        litryn_typesetting_view was;
        litryn_stage_count work;
        CHECK(
            words_open(&w, k == FOLLOWING ? LITRYN_PARAGRAPH_SETUP : LITRYN_PARAGRAPH_HYPHENS, k) &&
            story_lines(&before, d, count, SIZE_MAX));
        CHECK(shape_story(&before, NULL, NULL, system, &shaped, &was));
        CHECK(fill(&w, &before, &shaped, NULL, &work, &was) == LITRYN_OK && work.made == count &&
              w.asked == (k == KEYED ? count : 0));
        const size_t lacking = test_lacked_count(&was, w.slot);
        CHECK(lacking == (count + 992) / 1000);
        for (size_t j = 0; j < 3 * sizeof(places) / sizeof(*places); ++j)
        {
            const size_t at = places[j / 3];
            const litryn_edit_range change = {at, at + 1, 1};
            const bool edited = j % 3 == 0;
            const bool settled = j % 3 == 1;
            const bool tables = j % 3 == 2;
            story after;
            litryn_typesetting_report next;
            litryn_typesetting_view now;
            litryn_vector changes;
            CHECK(story_lines(&after, d, count, edited ? at : SIZE_MAX));
            CHECK(shape_story(&after, &shaped, &change, system, &next, &now) &&
                  next.work.kept_paragraphs == count - edited &&
                  changes_open(&changes, &next, system));
            w.alone = settled ? at : SIZE_MAX;
            w.tables = tables;
            const size_t behind = k == FOLLOWING && at + 1 < count;
            const size_t asked = 1 + behind + (tables ? lacking : 0);
            CHECK(fill(&w, &after, &next, &changes, &work, &now) == LITRYN_OK &&
                  work.made == (k == KEYED && tables ? lacking : asked));
            CHECK(w.asked == (k == KEYED ? asked : 0) && work.compared == asked - edited &&
                  !work.copied && named_in(&changes, &next, count) == settled);
            CHECK(right(&w, &after, &next));
            litryn_vector_destroy(&changes);
            litryn_typesetting_destroy(next.result);
            story_close(&after);
            w.tables = false;
        }
        litryn_typesetting_destroy(shaped.result);
        story_close(&before);
        words_close(&w);
    }
    puts("PASS: a paragraph edited is as few results made, however long the text");
    return true;
}

/* Two shapings that have the same rows do not see each other's fills, whichever comes first, and a
 * result lives as long as the last shaping that has it. */
static bool fills_apart(const document *d)
{
    enum
    {
        LINES = 300
    };

    story s;
    CHECK(story_lines(&s, d, LINES, SIZE_MAX));
    for (unsigned c = 0; c < 2u * LITRYN_PARAGRAPH_SLOTS; ++c)
    {
        test_allocator_state a = {0};
        const litryn_allocator allocator = test_allocator_make(&a);
        const litryn_paragraph_slot slot = (litryn_paragraph_slot)(c / 2);
        const unsigned one = c % 2;
        const unsigned two = 1 - one;
        words w;
        litryn_typesetting_report shaped[2];
        litryn_typesetting_view v[2];
        litryn_stage_count work;
        CHECK(words_open(&w, slot, KEYED));
        CHECK(shape_story(&s, NULL, NULL, allocator, &shaped[0], &v[0]));
        CHECK(shape_story(&s, &shaped[0], NULL, allocator, &shaped[1], &v[1]) &&
              shaped[1].work.kept_paragraphs == LINES);
        for (size_t i = 0; i < v[0].rows->count; ++i)
        {
            CHECK(litryn_blocks_get(v[0].rows, i) == litryn_blocks_get(v[1].rows, i));
        }
        CHECK(fill(&w, &s, &shaped[one], NULL, &work, &v[one]) == LITRYN_OK && work.made == LINES);
        CHECK(!right(&w, &s, &shaped[two]) && test_records_before(&v[two], slot, 0) == 0);
        for (size_t i = 0; i < LINES; ++i)
        {
            CHECK(test_result_in(&v[one], slot, i) && !test_result_in(&v[two], slot, i));
        }
        const uint64_t first = test_results_holding(&v[one], slot);
        w.other = 5; /* The first and third of every 64. */
        CHECK(fill(&w, &s, &shaped[two], NULL, &work, &v[two]) == LITRYN_OK && work.made == LINES);
        CHECK(right(&w, &s, &shaped[two]) && test_results_holding(&v[one], slot) == first);

        /* A third made of the first has its results, but for the paragraph it fills again. */
        static const litryn_edit_range told = {LINES / 2, LINES / 2 + 1, 1};
        litryn_typesetting_report third;
        litryn_typesetting_view now;
        CHECK(shape_story(&s, &shaped[one], &told, allocator, &third, &now));
        w.other = 0;
        CHECK(right(&w, &s, &shaped[one]) && right(&w, &s, &third));
        w.alone = told.start;
        CHECK(fill(&w, &s, &third, NULL, &work, &now) == LITRYN_OK && work.made == 1);
        for (size_t i = 0; i < LINES; ++i)
        {
            CHECK((test_result_in(&now, slot, i) != test_result_in(&v[one], slot, i)) ==
                  (i == told.start));
        }
        const uint64_t last = test_results_digest(&now, slot);
        litryn_typesetting_destroy(shaped[0].result);
        litryn_typesetting_destroy(shaped[1].result);
        CHECK(right(&w, &s, &third) && test_results_digest(&now, slot) == last);
        litryn_typesetting_destroy(third.result);
        CHECK(!a.live_count && !a.metadata_error);
        words_close(&w);
    }
    story_close(&s);
    puts("PASS: shapings that share their rows are filled apart");
    return true;
}

/* A fill whose every allocation fails in turn, among results it makes in several blocks, leaves
 * both shapings, each result's holders and the changes it adds to as they were. Nor does the
 * shaping pass for filled: one made of it still has all of them to make. The check of a fill
 * changes nothing either. */
static bool failures(const document *d, kind k)
{
    static const litryn_edit_range change = {75, 76, 1};
    static const litryn_edit_range second = {1, 2, 1};
    test_allocator_state a = {0};
    const litryn_allocator allocator = test_allocator_make(&a);
    story before;
    story after;
    words w;
    litryn_typesetting_report shaped;
    litryn_typesetting_report next;
    litryn_typesetting_view was;
    litryn_typesetting_view now;
    litryn_stage_count work;
    CHECK(story_lines(&before, d, 300, SIZE_MAX) && story_lines(&after, d, 300, change.start));
    CHECK(words_open(&w, k == FOLLOWING ? LITRYN_PARAGRAPH_SETUP : LITRYN_PARAGRAPH_BREAKS, k));
    CHECK(shape_story(&before, NULL, NULL, allocator, &shaped, &was) &&
          fill(&w, &before, &shaped, NULL, &work, &was) == LITRYN_OK);
    CHECK(shape_story(&after, &shaped, &change, allocator, &next, &now));
    w.shared = SHARED_OTHER;
    w.other = 1; /* The first of every 64, five of them. */
    const size_t makes = k == KEYED ? 6 : 300;
    const size_t live[2] = {a.live_count, a.live_bytes};
    const uint64_t held[2] = {test_results_holding(&was, w.slot),
                              test_results_holding(&now, w.slot)};
    litryn_vector changes;
    size_t failed = 0;
    for (;; ++failed)
    {
        CHECK(changes_open(&changes, &next, allocator));
        a.fail_on_attempt = a.attempts + failed + 1;
        const litryn_result status = fill(&w, &after, &next, &changes, &work, &now);
        a.fail_on_attempt = 0;
        if (status == LITRYN_OK)
        {
            break;
        }
        CHECK(named_in(&changes, &next, now.paragraph_count) == 0);
        litryn_vector_destroy(&changes);
        CHECK(status == LITRYN_ERROR_OUT_OF_MEMORY && a.live_count == live[0] &&
              a.live_bytes == live[1] && !a.metadata_error);
        CHECK(test_results_holding(&was, w.slot) == held[0] &&
              test_results_holding(&now, w.slot) == held[1]);
        litryn_typesetting_report third;
        litryn_typesetting_view view;
        CHECK(shape_story(&after, &next, &second, allocator, &third, &view));
        CHECK(fill(&w, &after, &third, NULL, &work, &view) == LITRYN_OK && work.made == makes);
        litryn_typesetting_destroy(third.result);
    }
    CHECK(work.made == makes && named_in(&changes, &next, now.paragraph_count) == 5 &&
          work.compared == 299 && failed > makes);
    litryn_vector_destroy(&changes);

    const litryn_paragraph_result_stage stage = stage_on(&w, &after, &next);
    const size_t filled[2] = {a.live_count, a.live_bytes};
    const uint64_t made = test_results_holding(&now, w.slot);
    bool same = false;
    for (size_t checked = 0; !same; ++checked)
    {
        a.fail_on_attempt = a.attempts + checked + 1;
        const litryn_result status = litryn_paragraphs_filled(next.result, &stage, &same);
        a.fail_on_attempt = 0;
        same = same && status == LITRYN_OK;
        CHECK(status == (same ? LITRYN_OK : LITRYN_ERROR_OUT_OF_MEMORY) &&
              a.live_count == filled[0] && a.live_bytes == filled[1] &&
              test_results_holding(&now, w.slot) == made);
    }
    litryn_typesetting_destroy(shaped.result);
    litryn_typesetting_destroy(next.result);
    CHECK(!a.live_count && !a.metadata_error);
    words_close(&w);
    story_close(&before);
    story_close(&after);
    printf("PASS: %zu failing allocations leave a fill undone\n", failed);
    return true;
}

/* The check finds a paragraph without a result, and one whose result is not what the stage makes of
 * it now, whichever of the two and of the paragraphs it is. */
static bool wrong_results(const document *d)
{
    story s;
    CHECK(story_open(&s, d, "one two three\nfour five\nsix seven"));
    for (unsigned c = 0; c < (FOLLOWING + 1u) * LITRYN_PARAGRAPH_SLOTS; ++c)
    {
        const litryn_paragraph_slot slot = (litryn_paragraph_slot)(c % LITRYN_PARAGRAPH_SLOTS);
        words w;
        litryn_typesetting_report shaped;
        litryn_typesetting_view v;
        litryn_stage_count work;
        CHECK(words_open(&w, slot, kind_in(slot, (kind)(c / LITRYN_PARAGRAPH_SLOTS))));
        CHECK(shape_story(&s, NULL, NULL, litryn_allocator_system(), &shaped, &v));
        CHECK(!right(&w, &s, &shaped));
        CHECK(fill(&w, &s, &shaped, NULL, &work, &v) == LITRYN_OK && work.made == 3);
        const uint64_t held = test_results_holding(&v, w.slot);
        for (unsigned k = SAME; k < 3u * ANSWERS; ++k)
        {
            w.answer = (answer)(k / 3);
            w.answer_at = k % 3;
            CHECK(right(&w, &s, &shaped) ==
                  (w.answer == SAME || (w.answer == KEY_OTHER && w.kind != KEYED)));
        }
        CHECK(test_results_holding(&v, w.slot) == held);
        litryn_typesetting_destroy(shaped.result);
        words_close(&w);
    }
    story_close(&s);
    puts("PASS: the check of a fill finds every result that is another");
    return true;
}

/* A key says a paragraph's own settings, so a stage that reads the paragraph before has none; and a
 * row's result reads no paragraph before. */
static bool refused_stage(const document *d)
{
    story s;
    litryn_typesetting_report shaped;
    litryn_typesetting_view v;
    CHECK(story_open(&s, d, "one\ntwo"));
    CHECK(shape_story(&s, NULL, NULL, litryn_allocator_system(), &shaped, &v));
    for (unsigned k = 0; k < LITRYN_PARAGRAPH_SLOTS; ++k)
    {
        words w;
        CHECK(words_open(&w, (litryn_paragraph_slot)k, FOLLOWING));
        litryn_paragraph_result_stage stage = stage_on(&w, &s, &shaped);
        stage.key = k < LITRYN_PARAGRAPH_OWN ? ask : NULL;
        litryn_stage_count work = {0};
        CHECK(litryn_paragraphs_fill(shaped.result, &shaped, &stage, NULL, &work) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              !work.made && !w.asked && !test_result_in(&v, w.slot, 0));
        words_close(&w);
    }
    litryn_typesetting_destroy(shaped.result);
    story_close(&s);
    return true;
}

/* A result of nothing is one, and records too many to number or too large to allocate are refused
 * before any is read. */
static bool sizes(void)
{
    const litryn_vector none = {.element_size = 1};
    const litryn_vector many = {.length = UINT32_MAX, .element_size = 1};
    const litryn_vector large = {.length = 2, .element_size = SIZE_MAX / 2};
    const litryn_allocator system = litryn_allocator_system();
    litryn_paragraph_result *r = NULL;
    CHECK(litryn_paragraph_result_make(system, &many, &none, &r) == LITRYN_ERROR_LIMIT && !r);
    CHECK(litryn_paragraph_result_make(system, &none, &many, &r) == LITRYN_ERROR_LIMIT && !r);
    CHECK(litryn_paragraph_result_make(system, &large, &none, &r) == LITRYN_ERROR_LIMIT && !r);
    CHECK(litryn_paragraph_result_make(system, &none, &none, &r) == LITRYN_OK && r);
    CHECK(!r->count && !r->lacked && r->size == sizeof(*r) && r->references == 1);
    litryn_paragraph_result_hold(r);
    litryn_paragraph_result_drop(r);
    litryn_paragraph_result_drop(r);
    litryn_paragraph_result_hold(NULL);
    litryn_paragraph_result_drop(NULL);
    return true;
}

/* A result made of others holds each until it goes, and holds none where it cannot be made. */
static bool results_of_results(void)
{
    test_allocator_state a = {0};
    const litryn_allocator allocator = test_allocator_make(&a);
    unsigned char bytes[] = {3, 1, 2};
    const litryn_vector none = {.element_size = 1};
    const litryn_vector records = {.data = bytes, .length = sizeof(bytes), .element_size = 1};
    litryn_paragraph_result *rows[2];
    CHECK(litryn_paragraph_result_make(allocator, &records, &none, &rows[0]) == LITRYN_OK &&
          litryn_paragraph_result_make(allocator, &none, &none, &rows[1]) == LITRYN_OK);
    const litryn_vector held = {.data = rows, .length = 2, .element_size = sizeof(*rows)};
    const litryn_vector many = {.length = UINT32_MAX, .element_size = sizeof(*rows)};
    litryn_paragraph_result *r = NULL;
    CHECK(litryn_paragraph_result_make_on(allocator, &records, &many, &r) == LITRYN_ERROR_LIMIT);
    a.fail_on_attempt = a.attempts + 1;
    CHECK(litryn_paragraph_result_make_on(allocator, &records, &held, &r) ==
              LITRYN_ERROR_OUT_OF_MEMORY &&
          !r && rows[0]->references == 1 && rows[1]->references == 1);
    a.fail_on_attempt = 0;
    CHECK(litryn_paragraph_result_make_on(allocator, &records, &held, &r) == LITRYN_OK);
    CHECK(r->held == 2 && !r->lacked && litryn_paragraph_held(r)[0] == rows[0] &&
          litryn_paragraph_held(r)[1] == rows[1] && rows[0]->references == 2 &&
          rows[1]->references == 2 && r->count == sizeof(bytes) &&
          !memcmp(litryn_paragraph_records(r), bytes, sizeof(bytes)));
    litryn_paragraph_result_drop(rows[0]);
    litryn_paragraph_result_hold(r);
    litryn_paragraph_result_drop(r);
    CHECK(rows[0]->references == 1 && rows[1]->references == 2);
    litryn_paragraph_result_drop(r);
    CHECK(rows[1]->references == 1 && a.live_count == 1);
    litryn_paragraph_result_drop(rows[1]);
    CHECK(!a.live_count && !a.metadata_error);
    return true;
}

/* A stage that makes its result of a row as it reads that: how many bytes the row has. */
typedef struct row_reader
{
    const litryn_typesetting_view *text;
    size_t made;
    litryn_u32 more; /* And so many. */
} row_reader;

static litryn_result count_bytes(void *maker, size_t row, litryn_allocator allocator,
                                 const litryn_vector *held, litryn_paragraph_result **out)
{
    row_reader *r = maker;
    litryn_u32 bytes = ((const litryn_shape_row *)litryn_blocks_get(r->text->rows, row))->bytes;
    bytes += r->more;
    const litryn_vector records = {.data = &bytes, .length = 1, .element_size = sizeof(bytes)};
    ++r->made;
    return litryn_paragraph_result_make_on(allocator, &records, held, out);
}

static litryn_row_reads reads_of(row_reader *r, const char *settings)
{
    return (litryn_row_reads){.settings = (const unsigned char *)settings,
                              .settings_size = strlen(settings),
                              .make = count_bytes,
                              .maker = r};
}

/* Reads the rows [from, to) of a text under some settings and puts their results in `out`: each
 * says its row's bytes, and all hold what the settings say. *made is how many the stage made. */
static bool rows_read(const litryn_typesetting_view *text, size_t from, size_t to,
                      const char *settings, const litryn_paragraph_result **out, size_t *made)
{
    row_reader r = {.text = text};
    litryn_row_reads reads = reads_of(&r, settings);
    for (size_t row = from; row < to; ++row)
    {
        const litryn_shape_row *x = litryn_blocks_get(text->rows, row);
        CHECK(litryn_row_read(x, row, &reads, &out[row]) == LITRYN_OK);
        const litryn_paragraph_result *said = *litryn_paragraph_held(out[row]);
        litryn_u32 bytes;
        memcpy(&bytes, litryn_paragraph_records(out[row]), sizeof(bytes));
        CHECK(out[row]->count == 1 && bytes == x->bytes && out[row]->held == 1 &&
              said->count == strlen(settings) &&
              !memcmp(litryn_paragraph_records(said), settings, said->count));
    }
    litryn_paragraph_result_drop(reads.said);
    *made = r.made;
    return true;
}

/* What a stage makes of a row when it first reads it is there for every later reader of the row in
 * the same settings: of the same text, of one an edit made of it, and of one that joins two
 * paragraphs read apart. In others it is made again, once. */
static bool rows_read_once(const document *d)
{
    enum
    {
        WORDS = 1500,
        MOST_ROWS = 64
    };

    static char text[5 * (2 * WORDS + 1)];
    test_allocator_state a = {0};
    const litryn_allocator allocator = test_allocator_make(&a);
    for (size_t i = 0; i <= 2 * WORDS; ++i)
    {
        memcpy(text + 5 * i, i < 2 * WORDS ? "aaaa " : "aaaa", 5);
    }
    const size_t split = 5 * WORDS - 1;
    text[split] = text[2 * split + 1] = '\n';
    story two;
    litryn_typesetting_report shaped;
    litryn_typesetting_view apart;
    CHECK(story_open(&two, d, text) && shape_story(&two, NULL, NULL, allocator, &shaped, &apart) &&
          apart.paragraph_count == 3);
    const size_t second = litryn_shape_rows_paragraph(apart.rows, 1);
    const size_t count = litryn_shape_rows_paragraph(apart.rows, 2);
    CHECK(second > 4 && count - second > 4 && count < MOST_ROWS);
    const litryn_paragraph_result *first[MOST_ROWS];
    const litryn_paragraph_result *again[MOST_ROWS];
    size_t made;
    CHECK(rows_read(&apart, 0, second, "wide", first, &made) && made == second);
    CHECK(rows_read(&apart, second, count, "wide", first, &made) && made == count - second);
    /* Each paragraph has a record of its settings, and one for all its rows. */
    CHECK(*litryn_paragraph_held(first[0]) == *litryn_paragraph_held(first[second - 1]) &&
          *litryn_paragraph_held(first[0]) != *litryn_paragraph_held(first[second]));
    CHECK(rows_read(&apart, 0, count, "wide", again, &made) && !made &&
          !memcmp(first, again, count * sizeof(*first)));
    const litryn_shape_row *row = litryn_blocks_get(apart.rows, 1);
    /* Made again to be checked, it has to be the same, and stays. */
    for (litryn_u32 more = 0; more < 2; ++more)
    {
        row_reader r = {.text = &apart, .more = more};
        litryn_row_reads reads = reads_of(&r, "wide");
        reads.verify = true;
        const litryn_paragraph_result *held = NULL;
        CHECK(litryn_row_read(row, 1, &reads, &held) ==
                  (more ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK) &&
              r.made == 1 && held == first[1]);
        litryn_paragraph_result_drop(reads.said);
    }
    /* One that cannot be made leaves the one before. */
    const size_t live = a.live_count;
    for (size_t k = 1; k <= 2; ++k)
    {
        row_reader r = {.text = &apart};
        litryn_row_reads reads = reads_of(&r, "narrow");
        const litryn_paragraph_result *held = NULL;
        a.fail_on_attempt = a.attempts + k;
        CHECK(litryn_row_read(row, 1, &reads, &held) == LITRYN_ERROR_OUT_OF_MEMORY && !held);
        a.fail_on_attempt = 0;
        litryn_paragraph_result_drop(reads.said);
        CHECK(a.live_count == live && !a.metadata_error);
    }
    CHECK(rows_read(&apart, 1, 2, "wide", again, &made) && !made && again[1] == first[1]);
    /* The two joined, before a paragraph that stays: the rows on both sides of the join stand. */
    static const litryn_edit_range change = {0, 2, 1};
    text[split] = ' ';
    story one;
    litryn_typesetting_report next;
    litryn_typesetting_view joined;
    CHECK(story_open(&one, d, text) &&
          shape_story(&one, &shaped, &change, allocator, &next, &joined) &&
          joined.paragraph_count == 2);
    const size_t rows = litryn_shape_rows_paragraph(joined.rows, 1);
    CHECK(rows < MOST_ROWS && rows_read(&joined, 0, rows, "wide", again, &made) && made &&
          made <= 4);
    CHECK(again[0] == first[0] && again[rows - 1] == first[count - 1]);
    CHECK(rows_read(&joined, 0, rows, "narrow", again, &made) && made == rows);
    CHECK(rows_read(&joined, 0, rows, "narrow", again, &made) && !made);
    litryn_typesetting_destroy(shaped.result);
    litryn_typesetting_destroy(next.result);
    story_close(&two);
    story_close(&one);
    CHECK(!a.live_count && !a.metadata_error);
    puts("PASS: what is made of a row as it is read is made once for each text that has it");
    return true;
}

int main(void)
{
    document d;
    CHECK(document_open(&d));
    CHECK(sizes());
    CHECK(results_of_results());
    CHECK(refused_stage(&d));
    CHECK(wrong_results(&d));
    CHECK(long_paragraph(&d));
    CHECK(rows_read_once(&d));
    CHECK(another_number(&d));
    CHECK(key_of_a_long_paragraph(&d));
    CHECK(space_of_more_suppliers(&d));
    CHECK(every_difference(&d));
    CHECK(any_length(&d, KEYED) && any_length(&d, FOLLOWING));
    CHECK(fills_apart(&d));
    CHECK(failures(&d, KEYED) && failures(&d, FOLLOWING));
    document_close(&d);
    return EXIT_SUCCESS;
}
