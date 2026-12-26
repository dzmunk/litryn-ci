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
    /* Another command is another node, and so is what is made with it. */
    {"strong", 0, 6, "emph", "Second \\strong{bold} words", "Second \\emph{bold} words", 2, 1, 1},
    {"\\list{", 5, 0, "(kind: numbered)", CHANGE_LIST(""), CHANGE_LIST("(kind: numbered)"), 2, 1,
     1},
    /* What misses a part, or its closer, is a node written wrong in others that stand as they were.
     */
    {"Second", 0, 0, "\\emph(font-weight: ){x} ", "Second \\strong{bold} words",
     "\\emph(font-weight: ){x} Second \\strong{bold} words", 2, 1, 1},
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
