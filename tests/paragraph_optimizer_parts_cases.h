/* Paragraphs of several parts, one search's from each mandatory break to the next (PARAGRAPH_
 * OPTIMIZATION "Resumed search"), edited at random, and set otherwise between two edits. */

/* How a paragraph of parts_from is set besides its text. */
typedef struct parts_dress
{
    own_lines lines;
    litryn_paragraph_flow flow;
    int64_t width;
    uint64_t first; /* The draws its given first line is found by; 0 for none. */
    litryn_u64 identity;
} parts_dress;

static const litryn_paragraph_flow *parts_flow(void *user, const setup *s)
{
    parts_dress *d = user;
    own_lines *o = &d->lines;
    uint64_t r = d->first;
    o->shaped = &s->tv;
    o->regions[0] = (litryn_paragraph_region){.measure = d->width, .extent = 1 << 20};
    o->first_ends[0] = d->first ? own_first_end(&r, s, 0, o->cap_lines[0] != 0, false) : SIZE_MAX;
    d->flow = own_flow(o, 1, 1);
    d->identity = (litryn_u64)o->indents[0]; /* What of the flow no key names by itself. */
    d->flow.paragraph_identity = &d->identity;
    d->flow.identity_count = d->flow.identity_words = 1;
    return &d->flow;
}

/* A cap over two or three lines, a first line with an end of its own, both or neither, and an
 * indent. */
static void parts_first_lines(uint64_t *r, parts_dress *d)
{
    own_lines *o = &d->lines;
    const size_t what = draw(r, 6);
    o->cap_lines[0] = (unsigned char)(what < 2 ? 2 + draw(r, 2) : 0);
    o->cap_widths[0] = what < 2 ? 10 + (litryn_layout_unit)draw(r, (size_t)d->width / 2) : 0;
    o->cap_pitches[0] = what < 2 ? 20 : 0;
    o->cap_ends[0] = what < 2 ? 1 : 0;
    d->first = what > 0 && what < 3 ? 1 + draw(r, 1000) : 0;
    o->indents[0] = draw(r, 3) ? 0 : (litryn_layout_unit)draw(r, 20);
    o->line_indents[0] = what < 2 || draw(r, 3) ? 0 : (litryn_layout_unit)draw(r, 20);
}

typedef struct parts_text
{
    char bytes[6144];
    size_t length;
} parts_text;

#define PARTS_SEPARATOR "\xe2\x80\xa8"

static void parts_put(parts_text *t, size_t at, size_t cut, const char *add)
{
    const size_t added = strlen(add);
    CHECK(t->length - cut + added < sizeof(t->bytes) && at + cut <= t->length);
    memmove(t->bytes + at + added, t->bytes + at + cut, t->length - at - cut + 1);
    memcpy(t->bytes + at, add, added);
    t->length += added - cut;
}

/* The `nth` byte that begins a separator, or the end. */
static size_t parts_separator(const parts_text *t, size_t nth)
{
    const char *at = strstr(t->bytes, PARTS_SEPARATOR);
    while (at && nth--)
    {
        at = strstr(at + 1, PARTS_SEPARATOR);
    }
    return at ? (size_t)(at - t->bytes) : t->length;
}

/* One paragraph, edited ten times: a word typed or a few bytes deleted, a separator put in or taken
 * out, or no text at all but the measure, an indent or the first lines. Each time it has the lines
 * a search without a store sets. */
static bool parts_edited(uint64_t seed, size_t *resumed)
{
    static const char *const words[] = {"harbour", "nets", "at", "quiet", "a",    "responsibility",
                                        "gulls",   "of",   "I",  "boats", "early"};
    static const int64_t widths[] = {45, 60, 90, 140, 200};

    enum
    {
        WORDS = sizeof(words) / sizeof(*words),
        EDITS = 10
    };

    uint64_t r = (seed + 1) * UINT64_C(0x9e3779b97f4a7c15);
    parts_text t = {{0}, 0};
    const size_t parts = 1 + draw(&r, 5);
    for (size_t i = 0; i < parts; ++i)
    {
        const size_t count = draw(&r, 3) ? 15 + draw(&r, 40) : 1 + draw(&r, 6);
        for (size_t w = 0; w < count; ++w)
        {
            parts_put(&t, t.length, 0, words[draw(&r, WORDS)]);
            parts_put(&t, t.length, 0, w + 1 < count ? " " : i + 1 < parts ? PARTS_SEPARATOR : ".");
        }
    }
    parts_dress dress = {.width = widths[draw(&r, 5)]};
    parts_first_lines(&r, &dress);
    kept_twice x = {.p = {.stretch = (int64_t)draw(&r, 3) * 8, .shrink = (int64_t)draw(&r, 3) * 5},
                    .every = draw(&r, 4) ? 0 : 2 + draw(&r, 3),
                    .penalty = (litryn_u32)draw(&r, 3) * 50,
                    .flow = parts_flow,
                    .flow_user = &dress};
    CHECK(kept_twice_begin(&x));
    for (size_t e = 0; e <= EDITS; ++e)
    {
        const size_t what = e ? draw(&r, 10) : SIZE_MAX;
        const size_t at = draw(&r, t.length - 1);
        const size_t space = (size_t)(strcspn(t.bytes + at, " ") + at);
        const size_t separator = parts_separator(&t, draw(&r, 4));
        if (what < 5 && space < t.length)
        {
            const size_t next = space + 1 + strcspn(t.bytes + space + 1, " " PARTS_SEPARATOR);
            const size_t cut = what > 2 && next < t.length ? next - space : 0;
            char typed[32];
            snprintf(typed, sizeof(typed), " %s", words[draw(&r, WORDS)]);
            parts_put(&t, space, cut, what == 4 ? "" : typed);
        }
        else if (what == 5 && space < t.length)
        {
            parts_put(&t, space, 1, PARTS_SEPARATOR);
        }
        else if (what == 6 && separator < t.length)
        {
            parts_put(&t, separator, strlen(PARTS_SEPARATOR), " ");
        }
        else if (what == 7)
        {
            dress.width = widths[draw(&r, 5)];
        }
        else if (what == 8)
        {
            parts_first_lines(&r, &dress);
        }
        x.measure = dress.width;
        char where[64];
        snprintf(where, sizeof(where), "parts %llu, edit %zu, %zu", (unsigned long long)seed, e,
                 what);
        size_t ways = 0;
        bool taken;
        CHECK(composed_as_cold(&x, t.bytes, where, &ways, &taken));
        *resumed += taken;
    }
    kept_twice_end(&x);
    return true;
}

static bool parts_from(uint64_t from, uint64_t count)
{
    size_t resumed = 0;
    for (uint64_t seed = from; seed < from + count; ++seed)
    {
        CHECK(parts_edited(seed, &resumed));
    }
    printf("PASS paragraphs of parts %llu to %llu edited and set otherwise at random: %zu searches "
           "resumed\n",
           (unsigned long long)from, (unsigned long long)(from + count - 1), resumed);
    CHECK(resumed);
    return true;
}

/* Three long parts: the searches of the two that an edit leaves alone are kept with their lines, so
 * that one next to it is resumed by the edit after; and an edit at a part's start is searched to
 * where its text stands as it did, and no further, as are two parts made one by the edit. */
static bool parts_resume_beside_an_edit(void)
{
    enum
    {
        PARTS = 3,
        WORDS = 80
    };

    static const struct
    {
        size_t part, word;
    } edits[] = {{2, 30}, {1, 30}, {0, 30}, {1, 20}, {2, 1}};

    parts_text t = {{0}, 0};
    size_t starts[PARTS];
    for (size_t i = 0; i < PARTS; ++i)
    {
        starts[i] = t.length;
        for (size_t w = 0; w < WORDS; ++w)
        {
            char word[16];
            snprintf(word, sizeof(word), "w%zux%zu%s", i, w * w % 97,
                     w + 1 < WORDS   ? " "
                     : i + 1 < PARTS ? PARTS_SEPARATOR
                                     : ".");
            parts_put(&t, t.length, 0, word);
        }
    }
    kept_twice x = {.measure = 70};
    CHECK(kept_twice_begin(&x));
    size_t ways = 0;
    bool resumed;
    CHECK(composed_as_cold(&x, t.bytes, "three parts", &ways, &resumed));
    for (size_t e = 0; e < sizeof(edits) / sizeof(*edits); ++e)
    {
        size_t at = starts[edits[e].part];
        for (size_t w = 0; w < edits[e].word; ++w)
        {
            at += strcspn(t.bytes + at, " ") + 1;
        }
        parts_put(&t, at, 0, "a");
        for (size_t i = edits[e].part + 1; i < PARTS; ++i)
        {
            ++starts[i];
        }
        char where[64];
        snprintf(where, sizeof(where), "three parts, edit %zu", e);
        CHECK(composed_as_cold(&x, t.bytes, where, &ways, &resumed));
        CHECK(resumed && x.converged);
    }
    parts_put(&t, starts[2] - strlen(PARTS_SEPARATOR), strlen(PARTS_SEPARATOR), " ");
    CHECK(composed_as_cold(&x, t.bytes, "three parts, two made one", &ways, &resumed));
    CHECK(resumed && x.converged);
    kept_twice_end(&x);
    puts("PASS parts beside an edit keep their searches, and one edited at its start converges");
    return true;
}

/* A letter typed over beside a break inside a word, where the words' ends are shaped again and join
 * to the letter past the break, or past the invisible characters that follow it there: each place
 * of a paragraph in turn, before the break and after it, has the lines of a search without a
 * store. */
static bool joined_across_an_edit(void)
{
    enum
    {
        WORDS = 40
    };

    static const char *const marks[] = {"", "\xe2\x80\x8e\xe2\x80\x8e\xe2\x80\x8e"};
    size_t ways = 0;
    for (size_t place = 0; place < 4 * (size_t)WORDS; ++place)
    {
        const bool after = place & 1;
        kept_twice x = {.measure = 70, .shaping = {.joins = true, .concat = true}};
        CHECK(kept_twice_begin(&x));
        for (size_t e = 0; e < 2; ++e)
        {
            parts_text t = {{0}, 0};
            for (size_t w = 0; w < WORDS; ++w)
            {
                const bool edited = e && w == place / 4;
                const char *const mark = marks[place / 2 % 2];
                char word[48];
                snprintf(word, sizeof(word), "a%s%s\xe2\x80\x8b%s%s%s%s", w % 3 ? "" : "aa",
                         edited && !after ? "1" : "b", mark, edited && after ? "1" : "c",
                         w % 5 ? "d" : "dddd", w + 1 < WORDS ? " " : ".");
                parts_put(&t, t.length, 0, word);
            }
            char where[64];
            snprintf(where, sizeof(where), "joined %zu, edit %zu", place, e);
            CHECK(composed_as_cold(&x, t.bytes, where, &ways, &(bool){false}));
        }
        kept_twice_end(&x);
    }
    puts("PASS a letter beside a break inside a word joins its other side as it now stands");
    return true;
}

/* The last of them takes the end of a text that had another number of first lines. */
static bool parts_at_random(void)
{
    return parts_from(0, 40) && parts_from(127, 1);
}
