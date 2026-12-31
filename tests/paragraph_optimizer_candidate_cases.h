/* A paragraph's candidates (paragraph_candidates.c): numbered by the rows of its shaping, and made
 * where they are read. */

/* One as its paragraph's breaks and hyphens say it, read in order. */
typedef struct candidate_told
{
    size_t boundary, segment, word_start;
    bool hyphen, mandatory, last, authored, unsafe;
} candidate_told;

enum
{
    CANDIDATE_STRETCHES = 3,
    CANDIDATE_STRETCH = 2100, /* Letters of one kind of words: more than two rows can hold. */
    CANDIDATE_BYTES = CANDIDATE_STRETCHES * (CANDIDATE_STRETCH + 32)
};

static bool candidates_tell(const litryn_typesetting_view *text, size_t pi, candidate_told *out,
                            size_t *count)
{
    const litryn_typesetting_paragraph p = litryn_typesetting_paragraph_at(text, pi);
    litryn_row_records breaks = litryn_linebreak_from(text, pi, p.logical_start);
    litryn_row_records hyphens = test_candidates_from(text, pi, p.logical_start);
    litryn_linebreak_opportunity o = {0};
    litryn_hyphenation_candidate h = {0};
    bool broken = litryn_linebreak_next(&breaks, &o);
    bool hyphened = test_candidate_next(&hyphens, &h);
    size_t segment = p.logical_start;
    for (*count = 0; broken || hyphened; ++*count)
    {
        CHECK(*count < CANDIDATE_BYTES);
        candidate_told *to = &out[*count];
        if (hyphened && (!broken || h.logical_boundary < o.logical_boundary))
        {
            *to = (candidate_told){.boundary = h.logical_boundary,
                                   .segment = segment,
                                   .word_start = h.word_start,
                                   .hyphen = true};
            hyphened = test_candidate_next(&hyphens, &h);
            continue;
        }
        const size_t end = litryn_typesetting_scalar_lower(text, o.logical_boundary);
        const bool mandatory = o.kind == LITRYN_LINEBREAK_MANDATORY;
        *to = (candidate_told){
            .boundary = o.logical_boundary,
            .segment = segment,
            .mandatory = mandatory,
            .last = mandatory && o.logical_boundary == p.logical_start + p.logical_length,
            .authored =
                end > p.first_scalar && litryn_typesetting_scalar_at(text, end - 1).value == 0xad,
            .unsafe = o.safety == LITRYN_LINEBREAK_REQUIRES_RESHAPE};
        segment = mandatory ? o.logical_boundary : segment;
        broken = litryn_linebreak_next(&breaks, &o);
    }
    return true;
}

/* Wherever a search reads a paragraph's candidates, and in whatever order, each is the one at its
 * place among the breaks and hyphens read one by one, and only the blocks it reads are made. The
 * next mandatory one, whether a hyphen lies among some and the plain ones before one are what
 * reading each would say, and neither of the last two makes any. Taken by the part before each
 * mandatory one, they are the same ones, numbered from its first. Random texts of plain words, of
 * words with hyphens, soft hyphens, forced breaks or breaks that need reshaping, each kind over
 * more than a row. */
static bool candidates_made_where_read(void)
{
    static const char *const words[][4] = {{"of", "a", "at", "so-so"},
                                           {"harbour", "responsibility", "of", "nets"},
                                           {"har\xc2\xad"
                                            "bour",
                                            "of", "a", "at"},
                                           {"of", "a\\newline()b", "at", "harbour"},
                                           {"quiet", "of", "a", "quay"}};
    static candidate_told told[CANDIDATE_BYTES];
    static char source[2 * CANDIDATE_BYTES * 2];
    size_t every = 3;
    uint64_t r = 0x9e3779b97f4a7c15u;
    size_t plain = 0;
    size_t rests = 0; /* Reads that left most blocks unmade. */
    size_t parts = 0;
    for (size_t round = 0; round < 6; ++round)
    {
        size_t n = 0;
        for (size_t k = 0; k < 2 * CANDIDATE_STRETCHES; ++k)
        {
            const size_t kind = draw(&r, sizeof(words) / sizeof(*words));
            n += (size_t)snprintf(source + n, sizeof(source) - n, "%s",
                                  k == CANDIDATE_STRETCHES ? "\n\n" : "");
            for (size_t letters = 0; letters < CANDIDATE_STRETCH;)
            {
                /* A forced break is rare enough to leave rows without one. */
                const char *word = words[kind][draw(&r, 4)];
                word = strchr(word, '(') && draw(&r, 40) ? "ab" : word;
                n += (size_t)snprintf(source + n, sizeof(source) - n, "%s ", word);
                letters += (strchr(word, '(') ? 3 : strlen(word)) + 1;
            }
        }
        CHECK(n < sizeof(source));
        setup s = {0};
        backend shaping = {.unsafe_word = 'q'};
        CHECK(prepare(&s, source, 0, &shaping, LITRYN_TYPESETTING_AUTO));
        CHECK(discover(&s, provide_letters, &every));
        CHECK(s.tv.paragraph_count == 2);
        litryn_optimizer_candidates c;
        litryn_optimizer_builder b = {.text = s.tv, .candidates = &c};
        CHECK(litryn_optimizer_candidates_init(&c, litryn_allocator_system()) == LITRYN_OK);
        for (size_t turn = 0; turn < 3; ++turn)
        {
            const size_t pi = turn % 2;
            size_t count = 0;
            CHECK(candidates_tell(&s.tv, pi, told, &count));
            c.made = 0;
            CHECK(litryn_optimizer_candidates_begin(&b, pi) == LITRYN_OK);
            litryn_optimizer_candidates_part(&b, 0, true);
            CHECK(c.count == count && c.start == told[0].segment);
            for (size_t k = 0; k < 200; ++k)
            {
                const size_t first = draw(&r, count);
                const size_t last = first + draw(&r, k % 2 ? 8 : count - first);
                const size_t end = last < count ? last : count - 1;
                size_t hyphen = first;
                while (hyphen <= end && !told[hyphen].hyphen)
                    ++hyphen;
                CHECK(litryn_optimizer_candidates_hyphened(&b, first, end) == (hyphen <= end));
                const size_t from = litryn_optimizer_candidates_plain(&b, first);
                CHECK(from <= first);
                plain += first - from;
                for (size_t i = from; from < first && i <= first; ++i)
                    CHECK(!told[i].hyphen && !told[i].authored && !told[i].unsafe &&
                          (!told[i].mandatory || told[i].last));
            }
            CHECK(!c.made);
            for (size_t k = 0; k < 40; ++k)
            {
                /* A few beside each other, forwards or backwards, as a search reads them. */
                const size_t at = draw(&r, count - 4);
                for (size_t j = 0; j < 5; ++j)
                {
                    const size_t i = at + (k % 2 ? j : 4 - j);
                    const candidate_told *t = &told[i];
                    const litryn_optimizer_candidate *of = litryn_optimizer_candidate_at(&b, i);
                    CHECK(of->line.paragraph == pi && of->line.consumed_boundary == t->boundary &&
                          of->line.logical_start == t->segment && of->word_start == t->word_start &&
                          (of->line.source == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION) == t->hyphen);
                    CHECK(of->mandatory == t->mandatory && of->last == t->last &&
                          of->authored == t->authored && of->unsafe == t->unsafe &&
                          !of->state_count);
                }
                /* Each place reads two blocks at most. */
                CHECK(c.made <= (k + 1) * 2 * LITRYN_OPTIMIZER_CANDIDATE_BLOCK);
                rests += c.made * 2 < count;
            }
            for (size_t k = 0; k < 40; ++k)
            {
                const size_t first = draw(&r, count);
                size_t next = first;
                while (!told[next].mandatory)
                    ++next;
                CHECK(litryn_optimizer_candidates_mandatory(&b, first) == next);
            }
            /* The part before each forced break numbers its own from zero. */
            for (size_t first = 0; first < count; first += c.count, ++parts)
            {
                size_t next = first;
                size_t hyphens = 0;
                for (; !told[next].mandatory; ++next)
                    hyphens += told[next].hyphen;
                litryn_optimizer_candidates_part(&b, first, false);
                CHECK(c.count == next + 1 - first && c.start == told[first].segment);
                CHECK(litryn_optimizer_candidates_hyphened(&b, 0, c.count - 1) == (hyphens != 0));
                for (size_t k = 0; k < 8; ++k)
                {
                    const size_t i = draw(&r, c.count);
                    const size_t from = litryn_optimizer_candidates_plain(&b, i);
                    CHECK(litryn_optimizer_candidate_at(&b, i)->line.consumed_boundary ==
                              told[first + i].boundary &&
                          litryn_optimizer_candidates_mandatory(&b, i) == c.count - 1 && from <= i);
                    for (size_t j = from; from < i && j < i; ++j)
                        CHECK(!told[first + j].hyphen);
                }
            }
        }
        litryn_optimizer_candidates_destroy(&c);
        cleanup(&s);
    }
    CHECK(plain && rests && parts > 12);
    printf("PASS candidates made where they are read: %zu plain ones known unread\n", plain);
    return true;
}

/* A paragraph found with its plan but placed otherwise, its lanes elsewhere in the columns, reads
 * the breaks its lines end at and no others: only the text before it, which changed, is searched,
 * however long it is. Its lines are those of composing from nothing, also verified. */
static bool a_placed_path_reads_no_other_break(void)
{
    static const unsigned char identity[] = "constant-native-height";
    static const char *const openings[] = {"a", "a\\newline()b", "a", "a\\newline()b\\newline()a"};

    enum
    {
        WORDS = 600
    };

    char text[64 + 4 * WORDS];
    litryn_paragraph_reuse *reuse[2];
    for (size_t verify = 0; verify < 2; ++verify)
    {
        CHECK(litryn_paragraph_reuse_create(litryn_allocator_system(), &reuse[verify]) ==
              LITRYN_OK);
    }
    for (size_t e = 0; e < sizeof(openings) / sizeof(*openings); ++e)
    {
        size_t n = (size_t)snprintf(text, sizeof(text), "%s\n\n", openings[e]);
        for (size_t i = 0; i < WORDS; ++i)
        {
            n += (size_t)snprintf(text + n, sizeof(text) - n, "%s%s", i ? " " : "",
                                  i % 7 == 3 ? "bab"
                                  : i % 3    ? "b"
                                             : "aa");
        }
        setup s = {0};
        backend b = {0};
        language l = {0};
        spacing p = {0};
        CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_LTR) && hyphenate(&s, &l) &&
              s.tv.paragraph_count == 2);
        const litryn_paragraph_region regions[] = {{155, 90}, {155, 130}, {155, 200}};
        const unsigned lanes[] = {0, 2};
        const litryn_layout_unit measures[] = {0, 70};
        const litryn_paragraph_flow flow = {.regions = regions,
                                            .region_count = 3,
                                            .vertical = region_height,
                                            .split_lanes = lanes,
                                            .split_measures = measures,
                                            .split_count = 2};
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, 155);
        q.flow = &flow;
        const litryn_paragraph_interactive_options o = {.spacing_intrinsic = intrinsic,
                                                        .spacing_intrinsic_user = &p,
                                                        .discretionary_intrinsic = certify_bounded,
                                                        .discretionary_intrinsic_user = &b};
        litryn_paragraph_optimizer_report cold;
        litryn_paragraph_optimizer_view expected;
        CHECK(optimize(&q, &cold, &expected) && expected.line_count > WORDS / 6);
        q.reuse_identity = identity;
        q.reuse_identity_length = sizeof(identity);
        for (size_t verify = 0; verify < 2; ++verify)
        {
            q.reuse = reuse[verify];
            q.reuse_verify = verify != 0;
            litryn_paragraph_optimizer_report r;
            litryn_paragraph_optimizer_view v;
            CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &o,
                                                               &r) == LITRYN_OK &&
                  r.result && litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK &&
                  same_placement(&v, &expected));
            CHECK(e ? r.reuse_hits == 1 && r.reuse_restacked == 1 && r.work.candidates <= 3
                    : r.work.candidates > WORDS);
            litryn_paragraph_optimizer_destroy(r.result);
        }
        litryn_paragraph_optimizer_destroy(cold.result);
        cleanup(&s);
    }
    litryn_paragraph_reuse_destroy(reuse[0]);
    litryn_paragraph_reuse_destroy(reuse[1]);
    puts("PASS a plan placed afresh reads the breaks its lines end at and no others");
    return true;
}
