/* The bytes litryn_authored_reuse_changes states for one edit of each kind, written out. Included
 * by test_authored_update.c. */

#define CHANGE_BLOCK(style, split) \
    "\\block(style: " style ", split: " split "){\nQuoted one.\n\nQuoted two.\n}"
#define CHANGE_LIST(options) \
    "\\list" options "{\n\\item{First}\n\\item{Second \\strong{bold} words}\n}"
#define CHANGE_HEAD(header) \
    "\\paginate(a, header: {" header " \\page-number}){\nAlpha one.\n\nBefore the list\n"
#define CHANGE_TAIL "Some % a remark\nwords.\n\n% between\n\nEnd.\n}"
#define CHANGE_TEXT(header) \
    CHANGE_HEAD(header) CHANGE_LIST("") "\n\n" CHANGE_BLOCK("quote", "2") "\n\n" CHANGE_TAIL

/* What a paragraph made again before some of its nodes says: `before`, up to the first byte of
 * those where its children are held as a sequence, and else `rest` with it. */
#if LITRYN_REUSE_ITEM_NODES > 1
#define CHANGE_BEFORE(before, rest) before rest
#else
#define CHANGE_BEFORE(before, rest) before
#endif

static const char change_source[] = "\\let(tone, quiet)\n" CHANGE_TEXT("Head") "\nAfter.\n";

typedef struct change_case
{
    const char *at; /* The edit stands `past` bytes into this. */
    size_t past, removed;
    const char *inserted;
    /* What differs, as it was and as it is, and the text's children that do: `was` of them 0, only
     * the document round the text does. */
    const char *from, *to;
    size_t first, was, made;
} change_case;

static const change_case change_cases[] = {
    /* A letter differs in the text it stands in alone, however deep that lies. */
    {"Alpha one", 2, 0, "x", "Alpha one.", "Alxpha one.", 0, 1, 1},
    {"Before the list", 2, 0, "x", "Before the list", "Bexfore the list", 1, 1, 1},
    {"First", 1, 0, "x", "First", "Fxirst", 2, 1, 1},
    {"bold", 1, 0, "x", "bold", "bxold", 2, 1, 1},
    {"Quoted two", 1, 0, "x", "Quoted two.\n", "Qxuoted two.\n", 3, 1, 1},
    {"% a remark", 2, 1, "b", "Some % a remark\nwords.", "Some % b remark\nwords.", 4, 1, 1},
    {"% between", 2, 1, "q", "% between", "% qetween", 5, 1, 1},
    /* A value differs with all of the call it is given to. */
    {"quote", 5, 0, "s", CHANGE_BLOCK("quote", "2"), CHANGE_BLOCK("quotes", "2"), 3, 1, 1},
    {"split: 2", 7, 1, "3", CHANGE_BLOCK("quote", "2"), CHANGE_BLOCK("quote", "3"), 3, 1, 1},
    {"Head", 1, 0, "x", CHANGE_TEXT("Head"), CHANGE_TEXT("Hxead"), 0, 0, 0},
    {"quiet", 1, 0, "x", "\\let(tone, quiet)", "\\let(tone, qxuiet)", 0, 0, 0},
    {"After", 1, 0, "x", "After.", "Axfter.", 0, 0, 0},
    /* Another command is another node in the paragraph that holds it. */
    {"strong", 0, 6, "emph", "\\strong{bold}", "\\emph{bold}", 2, 1, 1},
    {"\\list{", 5, 0, "(kind: numbered)", CHANGE_LIST(""), CHANGE_LIST("(kind: numbered)"), 2, 1,
     1},
    /* What misses a part, or its closer, is a node written wrong in others that stand as they were.
     */
    {"Second", 0, 0, "\\emph(font-weight: ){x} ", CHANGE_BEFORE("Second \\", "strong{bold} words"),
     CHANGE_BEFORE("\\emph(font-weight: ){x} Second \\", "strong{bold} words"), 2, 1, 1},
    {"Quoted one", 7, 0, "\\strong{", "\nQuoted one.\n", "\nQuoted \\strong{one.\n", 3, 1, 1},
    /* A block stands in a paragraph, whose line end is its own. */
    {"\\block(", 0, sizeof(CHANGE_BLOCK("quote", "2")) - 1, "\\list{\n\\item{One}\n}",
     CHANGE_BLOCK("quote", "2") "\n", "\\list{\n\\item{One}\n}\n", 3, 1, 1},
    /* Between two children the bytes that part them differ where they are more or fewer. */
    {"Alpha one.\n", 11, 0, "\n", "\n", "\n\n", 1, 1, 1},
    {"Alpha one.\n", 11, 0, "\nNew.\n", "", "New.\n\n", 1, 1, 2},
    {"End.\n", 5, 0, "\nMore.\n", "", "\nMore.\n", 6, 1, 2},
    {"\\item{First}\n", 0, 0, "\\item{Zero}\n", "", "\\item{Zero}\n", 2, 1, 1},
    {"\\item{First}\n", 0, 13, "", "\\item{First}\n", "", 2, 1, 1},
    {"Second", 0, 0, "}\n\\item{", "\\item{Second \\strong{bold} words}",
     "\\item{}\n\\item{Second \\strong{bold} words}", 2, 1, 1},
    /* A paragraph parted, two joined, and a body that holds one alone, which is no paragraph. */
    {"Alpha one", 5, 1, "\n\n", "Alpha one.\n", "Alpha\n\none.\n", 0, 1, 2},
    {"one.\n\nBefore", 4, 2, " ", "Alpha one.\n\nBefore the list\n", "Alpha one. Before the list\n",
     0, 2, 1},
    {"Quoted one.\n\n", 0, 13, "", "\nQuoted one.\n\nQuoted two.\n", "\nQuoted two.\n", 3, 1, 1},
};

/* Whether ranges `touched` are as `was` and `now` say, more than one parted by a bar. */
static bool touched_is(const read_result *was, const read_result *now, const litryn_vector *touched,
                       const char *was_said, const char *now_said)
{
    char said[2][4096];
    size_t length[2] = {0, 0};
    size_t moved = 0;
    for (size_t i = 0; i < touched->length; ++i)
    {
        const litryn_edit_range *t = (const litryn_edit_range *)touched->data + i;
        const unsigned char *from[2] = {was->bytes + t->start, now->bytes + t->start + moved};
        const size_t count[2] = {t->end - t->start, t->length};
        for (int s = 0; s < 2; ++s)
        {
            CHECK(length[s] + count[s] + 2 < sizeof(said[s]));
            if (i != 0)
            {
                said[s][length[s]++] = '|';
            }
            memcpy(said[s] + length[s], from[s], count[s]);
            length[s] += count[s];
        }
        moved += count[1] - count[0];
    }
    said[0][length[0]] = '\0';
    said[1][length[1]] = '\0';
    const bool same = strcmp(said[0], was_said) == 0 && strcmp(said[1], now_said) == 0;
    if (!same)
    {
        fprintf(stderr, "touched [%s] -> [%s]\nnot     [%s] -> [%s]\n", said[0], said[1], was_said,
                now_said);
    }
    return same;
}

/* Between two results, as `gone` says a text's first paragraphs, `bytes` from its start, went or
 * came: those bytes alone. */
static bool first_paragraphs(const read_result *more, const read_result *less, size_t count,
                             size_t bytes, bool gone)
{
    const read_result *was = gone ? more : less;
    const read_result *now = gone ? less : more;
    litryn_authored_handle content;
    litryn_authored_handle element;
    litryn_authored_handle text;
    litryn_authored_changes read;
    CHECK(litryn_authored_result_root_content(was->result, &content) == LITRYN_OK);
    CHECK(litryn_authored_result_child(was->result, content, 0, &element) == LITRYN_OK);
    CHECK(text_of(was->result, element, &text));
    CHECK(read_changes(was->result, text, now->result, text, text, &read) && read.stated);
    const litryn_edit_range *t = read.touched.data;
    const litryn_authored_child_change *c = read.children.data;
    CHECK(read.touched.length == 1 && t->start == strlen("\\paginate(a){") &&
          t->end - t->start == (gone ? bytes : 0) && t->length == (gone ? 0 : bytes));
    CHECK(read.children.length == 1 && c->first == 0 && c->was == (gone ? count + 1 : 1) &&
          c->made == (gone ? 1 : count + 1));
    litryn_authored_changes_destroy(&read);
    return true;
}

/* A text that begins at its brace, whose first gap is as long as each of the others: what is left
 * where its first paragraphs go stands at other places in the same storage. */
static bool a_text_begins_at_another_paragraph(void)
{
    static char source[8192];
    size_t ends[140];
    size_t n = (size_t)snprintf(source, sizeof(source), "\\paginate(a){");
    const size_t start = n;
    const size_t count = sizeof(ends) / sizeof(ends[0]);
    for (size_t i = 0; i < count; ++i)
    {
        n += (size_t)snprintf(source + n, sizeof(source) - n, "Paragraph %zu.\n\n", i);
        ends[i] = n;
    }
    n += (size_t)snprintf(source + n, sizeof(source) - n, "The last.}\n");
    for (size_t k = 1; k <= count; ++k)
    {
        fixture f;
        litryn_authored_update_measurement m;
        read_result more;
        read_result less;
        CHECK(build_fixture(&f, source, n, litryn_allocator_system()));
        CHECK(read_now(&f, f.result, &more));
        CHECK(litryn_authored_reuse_share(f.result, &more.result) == LITRYN_OK);
        CHECK(step(&f, start, ends[k - 1] - start, "", 0, LITRYN_AUTHORED_UPDATE_LOCAL, &m));
        CHECK(read_now(&f, f.result, &less));
        CHECK(first_paragraphs(&more, &less, k, ends[k - 1] - start, true) &&
              first_paragraphs(&more, &less, k, ends[k - 1] - start, false));
        litryn_authored_result_destroy(more.result);
        free(more.bytes);
        free(less.bytes);
        destroy_fixture(&f);
    }
    return true;
}

static bool one_change_states_its_bytes(void)
{
    bool same = true;
    for (size_t i = 0; i < sizeof(change_cases) / sizeof(change_cases[0]); ++i)
    {
        const change_case *e = &change_cases[i];
        fixture f;
        litryn_authored_update_measurement m;
        read_result was;
        read_result now;
        litryn_authored_handle content;
        litryn_authored_handle element;
        litryn_authored_handle text;
        litryn_authored_changes read;
        CHECK(
            build_fixture(&f, change_source, sizeof(change_source) - 1, litryn_allocator_system()));
        CHECK(read_now(&f, f.result, &was));
        CHECK(litryn_authored_reuse_share(f.result, &was.result) == LITRYN_OK);
        CHECK(step(&f, find_bytes(&f, e->at) + e->past, e->removed, e->inserted,
                   strlen(e->inserted), LITRYN_AUTHORED_UPDATE_LOCAL, &m));
        CHECK(read_now(&f, f.result, &now));
        CHECK(litryn_authored_result_root_content(was.result, &content) == LITRYN_OK);
        CHECK(litryn_authored_result_child(was.result, content, 1, &element) == LITRYN_OK);
        CHECK(text_of(was.result, element, &text));
        CHECK(read_document_changes(was.result, now.result, text, &read) && read.stated);
        same = touched_is(&was, &now, &read.touched, e->from, e->to) && same;
        litryn_authored_changes_destroy(&read);
        CHECK(read_changes(was.result, text, now.result, text, text, &read) && read.stated);
        const litryn_authored_child_change *c = read.children.data;
        CHECK(read.children.length == (e->was != 0));
        CHECK(touched_is(&was, &now, &read.touched, e->was != 0 ? e->from : "",
                         e->was != 0 ? e->to : ""));
        CHECK(e->was == 0 || (c->first == e->first && c->was == e->was && c->made == e->made));
        litryn_authored_changes_destroy(&read);
        litryn_authored_result_destroy(was.result);
        free(was.bytes);
        free(now.bytes);
        destroy_fixture(&f);
    }
    return same;
}

/* A graph asking about the first paragraph, and copying the last one's bytes, can follow a
 * change in between. The two queries still constrain the next edit, after the bytes moved. */
static bool questions_follow_their_answers(void)
{
    static const char document[] = "\\paginate(a){Alpha one.\n\nBeta two.\n\nGamma three.}\n";
    for (unsigned mode = 0; mode < 4; ++mode)
    {
        fixture f;
        CHECK(build_fixture(&f, document, sizeof(document) - 1, litryn_allocator_system()));
        litryn_authored_result *read = NULL;
        litryn_authored_handle root;
        litryn_authored_handle element;
        litryn_authored_handle body;
        litryn_authored_handle first;
        litryn_authored_node_info info;
        CHECK(litryn_authored_reads_begin(f.result, &read) == LITRYN_OK && read);
        CHECK(litryn_authored_result_root_content(read, &root) == LITRYN_OK);
        CHECK(litryn_authored_result_child(read, root, 0, &element) == LITRYN_OK);
        CHECK(text_of(read, element, &body));
        CHECK(litryn_authored_result_itself(read, body, &info) == LITRYN_OK && info.child_count);
        CHECK(litryn_authored_result_next_child(read, body, 0, &first) == LITRYN_OK);
        if (mode == 3)
        {
            CHECK(litryn_authored_result_node(read, body, &info) == LITRYN_OK &&
                  info.child_count == 3);
        }
        const bool noting = litryn_authored_reads_pause(read);
        litryn_authored_reads_resume(read, noting, body, LITRYN_ASKED_ITEMS);
        litryn_authored_origin extent;
        CHECK(litryn_authored_result_whole(read, element, &extent) == LITRYN_OK);
        litryn_authored_origin range = {.start = find_bytes(&f, "Gamma"), .length = 5};
        char bytes[5];
        CHECK(litryn_authored_result_copy_origin(read, &range, (litryn_source_id){SOURCE_ID},
                                                 f.source, bytes) == LITRYN_OK &&
              !memcmp(bytes, "Gamma", sizeof(bytes)));
        CHECK(litryn_authored_reads_end(read) == LITRYN_OK);
        litryn_authored_update_measurement measurement;
        const bool split = mode >= 2;
        const char *insert = split ? "\n\nNew " : "more ";
        CHECK(step(&f, find_bytes(&f, "Beta two") + 5, 0, insert, strlen(insert),
                   LITRYN_AUTHORED_UPDATE_LOCAL, &measurement));
        litryn_authored_followed followed;
        CHECK(litryn_authored_reads_follow(read, f.result, f.source, &followed) == LITRYN_OK &&
              followed.stated && followed.stands == (mode != 3));
        if (mode != 3)
        {
            CHECK(followed.bodies.length == 1 && followed.children.length == 1);
            const litryn_followed_body *item = followed.bodies.data;
            const litryn_authored_child_change *change = followed.children.data;
            CHECK(litryn_authored_handle_equal(item->content, body) && item->first == 0 &&
                  item->count == 1 && change->first == 1 && change->was == 1 &&
                  change->made == (split ? 2u : 1u));
            litryn_authored_origin now;
            CHECK(litryn_authored_result_whole(f.result, element, &now) == LITRYN_OK);
            CHECK(litryn_authored_followed_origin(&followed, &extent) &&
                  litryn_authored_origin_same(extent, now));
            CHECK(litryn_authored_followed_origin(&followed, &range) &&
                  range.start == find_bytes(&f, "Gamma") && range.length == 5);
            litryn_authored_result *next = NULL;
            CHECK(litryn_authored_reads_transfer(read, f.result, &followed, &next) == LITRYN_OK);
            litryn_authored_followed_destroy(&followed);
            litryn_authored_result_destroy(read);
            read = next;
            const size_t at = mode == 1 ? find_bytes(&f, "Alpha") : range.start + 1;
            const char *add = mode == 1 ? "First.\n\n" : "x";
            CHECK(step(&f, at, 0, add, strlen(add), LITRYN_AUTHORED_UPDATE_LOCAL, &measurement));
            CHECK(litryn_authored_reads_follow(read, f.result, f.source, &followed) == LITRYN_OK &&
                  followed.stated && !followed.stands);
        }
        litryn_authored_followed_destroy(&followed);
        litryn_authored_result_destroy(read);
        destroy_fixture(&f);
    }
    return true;
}

/* A graph told every paragraph of a text ends where the last ones are fewer; what changed is stated
 * all the same. */
static bool fewer_children_end_the_reading(void)
{
    enum
    {
        BEFORE = 40
    };

    static const char last[] = "Last but one.\n\nLast.";
    char document[512];
    size_t length = (size_t)snprintf(document, sizeof(document), "\\paginate(a){");
    for (size_t i = 0; i < BEFORE; ++i)
    {
        length += (size_t)snprintf(document + length, sizeof(document) - length, "Words.\n\n");
    }
    length += (size_t)snprintf(document + length, sizeof(document) - length, "%s}\n", last);
    fixture f;
    litryn_authored_result *read = NULL;
    litryn_authored_handle root, element, body, child;
    litryn_authored_update_measurement m;
    litryn_authored_followed followed;
    CHECK(build_fixture(&f, document, length, litryn_allocator_system()));
    CHECK(litryn_authored_reads_begin(f.result, &read) == LITRYN_OK && read);
    CHECK(litryn_authored_result_root_content(read, &root) == LITRYN_OK);
    CHECK(litryn_authored_result_child(read, root, 0, &element) == LITRYN_OK);
    CHECK(text_of(read, element, &body));
    CHECK(litryn_authored_result_child(read, body, BEFORE + 1, &child) == LITRYN_OK);
    const bool noting = litryn_authored_reads_pause(read);
    litryn_authored_reads_resume(read, noting, body, LITRYN_ASKED_ITEMS);
    CHECK(litryn_authored_reads_end(read) == LITRYN_OK);
    CHECK(step(&f, find_bytes(&f, last), sizeof(last) - 1, "One.", 4, LITRYN_AUTHORED_UPDATE_LOCAL,
               &m));
    CHECK(litryn_authored_reads_follow(read, f.result, f.source, &followed) == LITRYN_OK);
    CHECK(followed.stated && followed.items && !followed.stands);
    CHECK(followed.bodies.length == 1 && followed.children.length == 1);
    const litryn_authored_child_change *change = followed.children.data;
    CHECK(change->first == BEFORE && change->was == 2 && change->made == 1);
    litryn_authored_followed_destroy(&followed);
    litryn_authored_result_destroy(read);
    destroy_fixture(&f);
    return true;
}

/* A graph that asked about the two marks of a paragraph, and copied what one is called with, stands
 * while both say what they said, whatever paragraph or call holds them, and follows where they are.
 * It ends where a mark goes or is called with something else, in an edit that parts the paragraph
 * too, and the next edit finds the questions where the marks stand now. All of it holds of two
 * calls written wrong as well. */
static bool questions_stand_with_their_nodes(void)
{
    static const struct
    {
        const char *document;
        const char *marks[2];
    } texts[] = {{"\\paginate(a){Alpha \\mark(x){one} beta \\mark(y){two} gamma.\n\nEnd.}\n",
                  {"\\mark(x", "\\mark(y"}},
                 {"\\paginate(a){Alpha \\emph(x:){one} beta \\emph(y:){two} gamma.\n\nEnd.}\n",
                  {"\\emph(x", "\\emph(y"}}};

    static const struct
    {
        const char *at; /* The edit stands `past` bytes into this. */
        size_t past, removed;
        const char *inserted;
        size_t was, made; /* Items of the text. */
        bool ends;
    } edits[] = {
        {"beta ", 4, 1, "\n\n", 1, 2, false},
        {"beta\n\n", 4, 2, " ", 2, 1, false},
        {"Alpha ", 6, 0, "\n\n", 1, 2, false},
        {"gamma", 0, 5, "\\strong{gamma}", 1, 1, false},
        {"End", 1, 0, "x", 1, 1, false},
        {"two", 1, 0, "x", 1, 1, false},
        {"(y", 1, 0, "z", 1, 1, true},
        {"(y", 0, SIZE_MAX, "\n\n", 1, 2, true}, /* All of the call. */
    };

    const size_t count = sizeof(edits) / sizeof(edits[0]);
    for (size_t run = 0; run < 2 * count; ++run)
    {
        const char *document = texts[run / count].document;
        const char *const *marks = texts[run / count].marks;
        const size_t last = run % count;
        fixture f;
        litryn_authored_result *read = NULL;
        litryn_authored_handle root, element, body, mark[2];
        litryn_authored_node_info info;
        CHECK(build_fixture(&f, document, strlen(document), litryn_allocator_system()));
        for (size_t k = 0; k < 2; ++k)
        {
            CHECK(call_at(f.result, find_bytes(&f, marks[k]), &mark[k]));
        }
        CHECK(litryn_authored_reads_begin(f.result, &read) == LITRYN_OK && read);
        CHECK(litryn_authored_result_root_content(read, &root) == LITRYN_OK);
        CHECK(litryn_authored_result_child(read, root, 0, &element) == LITRYN_OK);
        CHECK(text_of(read, element, &body));
        const bool noting = litryn_authored_reads_pause(read);
        litryn_authored_reads_resume(read, noting, body, LITRYN_ASKED_ITEMS);
        CHECK(litryn_authored_result_node(read, mark[0], &info) == LITRYN_OK &&
              litryn_authored_result_node(read, mark[1], &info) == LITRYN_OK);
        char named;
        litryn_authored_origin name = {.start = find_bytes(&f, "(y") + 1, .length = 1};
        CHECK(litryn_authored_result_copy_origin(read, &name, (litryn_source_id){SOURCE_ID},
                                                 f.source, &named) == LITRYN_OK &&
              named == 'y');
        CHECK(litryn_authored_reads_end(read) == LITRYN_OK);
        /* Those before the last that it does not end, one after another. */
        for (size_t i = 0; i <= last; ++i)
        {
            if (edits[i].ends && i != last)
            {
                continue;
            }
            litryn_authored_update_measurement m;
            litryn_authored_followed followed;
            litryn_authored_origin was[2];
            for (size_t k = 0; k < 2; ++k)
            {
                CHECK(litryn_authored_result_whole(read, mark[k], &was[k]) == LITRYN_OK);
            }
            const bool call = edits[i].removed == SIZE_MAX;
            const size_t at = find_bytes(&f, call ? marks[1] : edits[i].at) + edits[i].past;
            const size_t removed = call ? find_bytes_after(&f, "}", at) + 1 - at : edits[i].removed;
            CHECK(step(&f, at, removed, edits[i].inserted, strlen(edits[i].inserted),
                       LITRYN_AUTHORED_UPDATE_LOCAL, &m));
            CHECK(litryn_authored_reads_follow(read, f.result, f.source, &followed) == LITRYN_OK &&
                  followed.stated);
            if (followed.stands == edits[i].ends)
            {
                fprintf(stderr, "document %zu, edit %zu at \"%s\": the answers %s\n", run / count,
                        i, edits[i].at, followed.stands ? "stand" : "do not");
            }
            CHECK(followed.stands != edits[i].ends);
            if (followed.stands)
            {
                /* The text's own change, then those of the calls' texts in what it changed. */
                const litryn_followed_body *outer = followed.bodies.data;
                const litryn_authored_child_change *items = followed.children.data;
                CHECK(followed.bodies.length != 0 && outer->first == 0 && outer->count == 1 &&
                      items->was == edits[i].was && items->made == edits[i].made);
                for (size_t k = 0; k < 2; ++k)
                {
                    litryn_authored_origin now;
                    CHECK(litryn_authored_result_whole(f.result, mark[k], &now) == LITRYN_OK &&
                          now.start == find_bytes(&f, marks[k]));
                    CHECK(litryn_authored_followed_origin(&followed, &was[k]) &&
                          litryn_authored_origin_same(was[k], now));
                }
                CHECK(litryn_authored_followed_origin(&followed, &name) &&
                      name.start == find_bytes(&f, "(y") + 1 && name.length == 1);
                litryn_authored_result *next = NULL;
                CHECK(litryn_authored_reads_transfer(read, f.result, &followed, &next) ==
                      LITRYN_OK);
                litryn_authored_result_destroy(read);
                read = next;
            }
            litryn_authored_followed_destroy(&followed);
        }
        litryn_authored_result_destroy(read);
        destroy_fixture(&f);
    }
    return true;
}

/* The whole of a container and the whole of its one child can coincide. A new
 * sibling then gives them different origins. An answer must not choose either. */
static bool origins_keep_their_owners(void)
{
    litryn_authored_followed followed = {.stands = true};
    litryn_edit_map_init(&followed.changes, litryn_allocator_system());
    CHECK(litryn_edit_map_state(&followed.changes, LITRYN_EDIT_SOURCE, 3, 3, 2) == LITRYN_OK);
    CHECK(litryn_edit_map_state(&followed.changes, LITRYN_EDIT_SOURCE, 8, 14, 4) == LITRYN_OK);
    litryn_edit_map_settle(&followed.changes);
    const litryn_authored_origin before = {.start = 3, .length = 4};
    const litryn_authored_origin after = {.start = 5, .length = 4};
    const litryn_authored_origin whole = {.start = 3, .length = 6};
    litryn_followed_origin rows[] = {
        {.was = before, .now = after},
        {.was = before, .now = whole},
        {.was = {.start = 9, .length = 3}, .now = {.start = 11, .length = 2}},
        {.was = {.start = 9, .length = 3, .occurrence = 1},
         .now = {.start = 12, .length = 1, .occurrence = 1}}};
    litryn_authored_origin o = before;
    CHECK(litryn_authored_followed_origin(&followed, &o) && litryn_authored_origin_same(o, after));
    o = (litryn_authored_origin){.start = 2, .length = 1};
    CHECK(litryn_authored_followed_origin(&followed, &o) && o.start == 2 && o.length == 1);
    o = (litryn_authored_origin){.start = 3};
    CHECK(!litryn_authored_followed_origin(&followed, &o));
    followed.around = (litryn_vector){.data = rows, .length = 4};
    o = before;
    CHECK(!litryn_authored_followed_origin(&followed, &o) &&
          litryn_authored_origin_same(o, before));
    o = rows[2].was;
    CHECK(litryn_authored_followed_origin(&followed, &o) &&
          litryn_authored_origin_same(o, rows[2].now));
    o = rows[3].was;
    CHECK(litryn_authored_followed_origin(&followed, &o) &&
          litryn_authored_origin_same(o, rows[3].now));
    o = (litryn_authored_origin){.start = 10, .length = 3, .source_entry = 1};
    CHECK(litryn_authored_followed_origin(&followed, &o) && o.start == 10 && o.length == 3);
    followed.around = (litryn_vector){0};
    litryn_authored_followed_destroy(&followed);
    return true;
}

static bool failed_questions_keep_the_reading(void)
{
    static const char document[] = "\\paginate(a){Alpha one.\n\nBeta two.\n\nGamma three.}\n";
    test_allocator_state *state = calloc(1, sizeof(*state));
    fixture f;
    CHECK(state && build_fixture(&f, document, sizeof(document) - 1, test_allocator_make(state)));
    litryn_authored_result *read = NULL;
    const litryn_authored_origin range = {.start = find_bytes(&f, "Gamma"), .length = 5};
    size_t failures = 0;
    for (size_t i = 1; i < 256; ++i)
    {
        const size_t before = state->live_bytes;
        state->fail_on_attempt = state->attempts + i;
        litryn_result r = litryn_authored_reads_begin(f.result, &read);
        if (r == LITRYN_OK)
        {
            CHECK(read);
            litryn_authored_handle root, element, body;
            CHECK(litryn_authored_result_root_content(read, &root) == LITRYN_OK);
            CHECK(litryn_authored_result_child(read, root, 0, &element) == LITRYN_OK);
            CHECK(text_of(read, element, &body));
            const bool noting = litryn_authored_reads_pause(read);
            litryn_authored_reads_resume(read, noting, body, LITRYN_ASKED_ITEMS);
            litryn_authored_reads_note_bytes(read, &range);
            r = litryn_authored_reads_end(read);
        }
        state->fail_on_attempt = 0;
        if (r == LITRYN_OK)
            break;
        CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY);
        litryn_authored_result_destroy(read);
        read = NULL;
        CHECK(state->live_bytes == before && !state->metadata_error);
        ++failures;
    }
    CHECK(read && failures >= 4);
    litryn_authored_update_measurement measurement;
    CHECK(step(&f, find_bytes(&f, "Beta two") + 5, 0, "\n\nNew ", 6, LITRYN_AUTHORED_UPDATE_LOCAL,
               &measurement));
    litryn_authored_result *next = NULL;
    failures = 0;
    for (size_t i = 1; i < 256; ++i)
    {
        const size_t before = state->live_bytes;
        state->fail_on_attempt = state->attempts + i;
        litryn_authored_followed followed;
        litryn_result r = litryn_authored_reads_follow(read, f.result, f.source, &followed);
        if (r == LITRYN_OK)
        {
            CHECK(followed.stated && followed.stands && followed.bodies.length == 1);
            r = litryn_authored_reads_transfer(read, f.result, &followed, &next);
        }
        state->fail_on_attempt = 0;
        litryn_authored_followed_destroy(&followed);
        if (r == LITRYN_OK)
            break;
        CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY && !next && state->live_bytes == before &&
              !state->metadata_error);
        ++failures;
    }
    CHECK(next && failures >= 5);
    litryn_authored_result_destroy(next);
    litryn_authored_result_destroy(read);
    destroy_fixture(&f);
    CHECK(state->live_count == 0 && state->live_bytes == 0 && !state->metadata_error &&
          state->allocations == state->deallocations);
    free(state);
    return true;
}
