/* A book as one result (litryn_authored_reuse_book). Its files are small texts, each naming others
 * by number with `\include("N")` or `\use("N")`. What the view should say is found here by walking
 * those by hand: which root child of which file stands where. The view says that, node for node as
 * each file says it alone, before and after every edit of the edited file: the main one, an
 * included one, or a library the book only uses. */
#include "authored_check.h"
#include "authored_lower.h"
#include "authored_origin.h"
#include "authored_reads.h"
#include "authored_reuse.h"
#include "authored_update.h"
#include "syntax_internal.h"
#include "test.h"

#include <stdlib.h>
#include <string.h>

enum
{
    FILES = 5, /* The edited one is file 0. */
    PLACES = 4096
};

typedef struct text_file
{
    litryn_source *source;
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
    litryn_authored_result *result;
    litryn_authored_sidecar *sidecar; /* The edited file's. */
} text_file;

typedef struct place
{
    litryn_u32 entry;
    size_t child;
} place;

/* The book by hand. */
typedef struct expected
{
    size_t numbers[FILES]; /* Which file each source entry is. */
    litryn_authored_book_file files[FILES];
    size_t children[FILES][64]; /* A used file's \artworks. */
    size_t count;
    bool in[FILES];
    place places[PLACES];
    size_t place_count;
} expected;

static void destroy_file(text_file *f)
{
    litryn_authored_sidecar_destroy(f->sidecar);
    litryn_authored_result_destroy(f->result);
    litryn_syntax_tree_destroy(f->syntax);
    litryn_token_stream_destroy(f->tokens);
    litryn_source_destroy(f->source);
    *f = (text_file){0};
}

static bool make_file(text_file *f, size_t number, const char *text, litryn_allocator a)
{
    const litryn_source_id id = {900 + number};
    *f = (text_file){0};
    CHECK(litryn_source_create(a, text, strlen(text), &f->source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(a, &f->tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(a, &f->syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(f->tokens, f->source, 1) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(f->syntax, f->source, f->tokens, 1) == LITRYN_OK);
    CHECK(number ? litryn_authored_lower_full(a, f->source, f->syntax, id, &f->result) == LITRYN_OK
                 : litryn_authored_update_initialize(a, f->source, f->syntax, id, &f->result,
                                                     &f->sidecar, NULL) == LITRYN_OK);
    return true;
}

static size_t child_count(const litryn_authored_result *r)
{
    litryn_authored_handle content;
    litryn_authored_node_info info;
    return litryn_authored_result_root_content(r, &content) == LITRYN_OK &&
                   litryn_authored_result_node(r, content, &info) == LITRYN_OK
               ? info.child_count
               : 0;
}

static bool root_child(const litryn_authored_result *r, size_t i, litryn_authored_handle *out)
{
    litryn_authored_handle content;
    return litryn_authored_result_root_content(r, &content) == LITRYN_OK &&
           litryn_authored_result_child(r, content, i, out) == LITRYN_OK;
}

/* Where root child `i` starts, and the first bytes there. */
static bool child_text(const text_file *f, size_t i, char text[16], size_t *start)
{
    litryn_authored_handle child;
    litryn_authored_origin whole;
    memset(text, 0, 16);
    CHECK(root_child(f->result, i, &child));
    CHECK(litryn_authored_result_whole(f->result, child, &whole) == LITRYN_OK);
    *start = whole.start;
    const size_t left = litryn_source_length(f->source) - whole.start;
    return litryn_source_copy(f->source, litryn_source_revision(f->source), whole.start,
                              left < 15 ? left : 15, text) == LITRYN_OK;
}

/* File `number` as the next entry, with its root children and those of the files they name. */
static bool walk(expected *e, const text_file files[FILES], size_t number, litryn_u32 parent,
                 size_t at, bool used)
{
    const text_file *f = &files[number];
    /* Entry 0 is the edited file's; it has it from the start. */
    const litryn_u32 entry = number ? (litryn_u32)e->count++ : 0;
    e->in[number] = true;
    e->numbers[entry] = number;
    e->files[entry] = (litryn_authored_book_file){
        .authored = f->result, .source = f->source, .parent = parent, .at = at};
    size_t kept = 0;
    for (size_t i = 0; i < child_count(f->result); ++i)
    {
        char text[16];
        size_t start;
        CHECK(child_text(f, i, text, &start));
        const bool artwork = !strncmp(text, "\\artwork", 8);
        if (used && !artwork)
        {
            continue;
        }
        if (used)
        {
            CHECK(kept < 64);
            e->children[entry][kept++] = i;
        }
        CHECK(e->place_count < PLACES);
        e->places[e->place_count++] = (place){.entry = entry, .child = i};
        const bool include = !strncmp(text, "\\include(\"", 10);
        const bool use = !strncmp(text, "\\use(\"", 6);
        const size_t named = include ? (size_t)(text[10] - '0') : use ? (size_t)(text[6] - '0') : 0;
        if ((include || (use && named)) && named < FILES && !e->in[named])
        {
            CHECK(walk(e, files, named, entry, start, use));
        }
    }
    if (used)
    {
        e->files[entry].children = e->children[entry];
        e->files[entry].child_count = kept;
    }
    return true;
}

static bool expect(expected *e, const text_file files[FILES], size_t main_file)
{
    memset(e, 0, sizeof(*e));
    e->count = 1;
    CHECK(walk(e, files, main_file, LITRYN_AUTHORED_BOOK_MAIN, 0, false));
    if (!e->in[0])
    {
        e->files[0] = (litryn_authored_book_file){.authored = files[0].result,
                                                  .source = files[0].source,
                                                  .parent = LITRYN_AUTHORED_BOOK_DETACHED};
    }
    return true;
}

/* Whether two subtrees are one, the left in file `entry` of a view: what the flat comparison says,
 * and every origin in that file. */
static bool same_subtree(const litryn_authored_result *view, litryn_authored_handle left,
                         litryn_u32 entry, const litryn_authored_result *alone,
                         litryn_authored_handle right)
{
    litryn_authored_node_info a;
    litryn_authored_node_info b;
    CHECK(litryn_authored_result_node(view, left, &a) == LITRYN_OK);
    CHECK(litryn_authored_result_node(alone, right, &b) == LITRYN_OK);
    CHECK(a.kind == b.kind && a.flags == b.flags && a.child_count == b.child_count &&
          a.entry_count == b.entry_count && a.origin_count == b.origin_count &&
          a.issue_count == b.issue_count && a.reference_count == b.reference_count);
    for (size_t i = 0; i < a.origin_count; ++i)
    {
        litryn_authored_origin x;
        litryn_authored_origin y;
        CHECK(litryn_authored_result_origin(view, left, i, &x) == LITRYN_OK);
        CHECK(litryn_authored_result_origin(alone, right, i, &y) == LITRYN_OK);
        CHECK(x.source_entry == entry && x.start == y.start && x.length == y.length &&
              x.role == y.role && x.occurrence == y.occurrence);
    }
    for (size_t i = 0; i < a.issue_count; ++i)
    {
        litryn_authored_issue x;
        litryn_authored_issue y;
        CHECK(litryn_authored_result_issue(view, left, i, &x) == LITRYN_OK);
        CHECK(litryn_authored_result_issue(alone, right, i, &y) == LITRYN_OK);
        CHECK(x.domain == y.domain && x.code == y.code && x.origin.start == y.origin.start &&
              x.origin.length == y.origin.length);
    }
    for (size_t i = 0; i < a.child_count + a.entry_count; ++i)
    {
        litryn_authored_entry x = {0};
        litryn_authored_entry y = {0};
        const bool child = i < a.child_count;
        const size_t at = child ? i : i - a.child_count;
        CHECK((child ? litryn_authored_result_child(view, left, at, &x.target)
                     : litryn_authored_result_entry(view, left, at, &x)) == LITRYN_OK);
        CHECK((child ? litryn_authored_result_child(alone, right, at, &y.target)
                     : litryn_authored_result_entry(alone, right, at, &y)) == LITRYN_OK);
        CHECK(x.kind == y.kind && same_subtree(view, x.target, entry, alone, y.target));
    }
    return true;
}

static bool view_is(const litryn_authored_result *view, const expected *e,
                    const text_file files[FILES])
{
    litryn_authored_handle content;
    litryn_authored_origin whole;
    CHECK(litryn_authored_result_check(view) == LITRYN_OK);
    CHECK(litryn_authored_result_source_count(view) == e->count);
    CHECK(litryn_authored_result_file_count(view) == e->count - !e->in[0]);
    CHECK(child_count(view) == e->place_count);
    size_t main_entry = 0;
    size_t issues = 0;
    for (size_t k = 0; k < e->count; ++k)
    {
        litryn_authored_source_entry entry;
        const text_file *f = &files[k ? e->numbers[k] : 0];
        main_entry = e->files[k].parent == LITRYN_AUTHORED_BOOK_MAIN ? k : main_entry;
        CHECK(litryn_authored_result_source(view, k, &entry) == LITRYN_OK);
        CHECK(entry.length == litryn_source_length(f->source) &&
              entry.revision == litryn_source_revision(f->source));
        const litryn_authored_origin at = {.source_entry = (litryn_u32)k};
        CHECK(litryn_authored_result_origin_source(view, &at, (litryn_source_id){900},
                                                   files[0].source) == f->source);
    }
    CHECK(litryn_authored_result_main_entry(view) == main_entry);
    CHECK(litryn_authored_result_root_content(view, &content) == LITRYN_OK);
    CHECK(litryn_authored_result_whole(view, content, &whole) == LITRYN_OK);
    CHECK(whole.source_entry == main_entry && whole.start == 0 &&
          whole.length == litryn_source_length(files[e->numbers[main_entry]].source));
    for (size_t i = 0; i < e->place_count; ++i)
    {
        const place *p = &e->places[i];
        const litryn_authored_result *alone = files[e->numbers[p->entry]].result;
        litryn_authored_handle x;
        litryn_authored_handle y;
        CHECK(root_child(view, i, &x) && root_child(alone, p->child, &y));
        CHECK(same_subtree(view, x, p->entry, alone, y));
        litryn_authored_origin own;
        size_t before = 0;
        CHECK(litryn_authored_result_whole(view, x, &own) == LITRYN_OK);
        if (p->entry == 0)
        {
            /* The edited file's bytes find their children among the others'. */
            CHECK(litryn_authored_reuse_children_before(view, content, own.start, &before) ==
                  LITRYN_OK);
            size_t last = 0;
            for (size_t k = 0; k < i; ++k)
            {
                last = e->places[k].entry == 0 ? k + 1 : last;
            }
            CHECK(before == last);
        }
    }
    litryn_authored_node_info info;
    for (litryn_authored_handle h = litryn_authored_handle_null();
         litryn_authored_result_next_node(view, &h);)
    {
        CHECK(litryn_authored_result_node(view, h, &info) == LITRYN_OK);
        issues += info.issue_count;
    }
    CHECK(issues == litryn_authored_result_issue_total(view));
    return true;
}

/* The changes between two views of one book: every root child outside them is the one it was, and
 * says there what it said. */
static bool changes_are(const litryn_authored_result *was, const litryn_authored_result *now,
                        bool *stated)
{
    litryn_authored_changes changes;
    litryn_authored_handle content[2];
    CHECK(litryn_authored_changes_init(&changes, litryn_allocator_system()) == LITRYN_OK);
    CHECK(litryn_authored_result_root_content(was, &content[0]) == LITRYN_OK);
    CHECK(litryn_authored_result_root_content(now, &content[1]) == LITRYN_OK);
    CHECK(litryn_authored_reuse_changes(was, content[0], now, content[1],
                                        litryn_authored_handle_null(), &changes) == LITRYN_OK);
    *stated = changes.stated;
    size_t old_at = 0;
    size_t new_at = 0;
    for (size_t k = 0; changes.stated && k <= changes.children.length; ++k)
    {
        const bool last = k == changes.children.length;
        const litryn_authored_child_change *c =
            (const litryn_authored_child_change *)changes.children.data + k;
        const size_t end = last ? child_count(was) : c->first;
        for (; old_at < end; ++old_at, ++new_at)
        {
            litryn_authored_handle x;
            litryn_authored_handle y;
            litryn_authored_node_info a;
            litryn_authored_node_info b;
            CHECK(root_child(was, old_at, &x) && root_child(now, new_at, &y));
            CHECK(litryn_authored_handle_equal(x, y));
            CHECK(litryn_authored_result_node(was, x, &a) == LITRYN_OK &&
                  litryn_authored_result_node(now, y, &b) == LITRYN_OK);
            CHECK(a.kind == b.kind && a.flags == b.flags && a.child_count == b.child_count);
        }
        old_at += last ? 0 : c->was;
        new_at += last ? 0 : c->made;
    }
    CHECK(!changes.stated || new_at == child_count(now));
    litryn_authored_changes_destroy(&changes);
    return true;
}

static litryn_u64 mixed(litryn_u64 hash, litryn_u64 value)
{
    return (hash ^ value) * 1099511628211u;
}

/* All that the nodes of a view say, but not where they stand: of a node that holds nothing its
 * bytes too, where the edited file has it. With `read` each is asked there. */
static bool said_by(const litryn_authored_result *view, const litryn_authored_result *read,
                    const litryn_source *source, litryn_u64 *out)
{
    litryn_u64 hash = 14695981039346656037u;
    const litryn_authored_result *of = read ? read : view;
    for (litryn_authored_handle h = litryn_authored_handle_null();
         litryn_authored_result_next_node(view, &h);)
    {
        litryn_authored_node_info info;
        litryn_authored_origin whole;
        CHECK(litryn_authored_result_node(of, h, &info) == LITRYN_OK);
        CHECK(litryn_authored_result_whole(of, h, &whole) == LITRYN_OK);
        hash = mixed(mixed(mixed(hash, h.index), info.kind), whole.source_entry);
        for (size_t i = 0; i < info.child_count; ++i)
        {
            litryn_authored_handle child;
            CHECK(litryn_authored_result_child(of, h, i, &child) == LITRYN_OK);
            hash = mixed(hash, child.index);
        }
        for (size_t i = 0; i < info.entry_count; ++i)
        {
            litryn_authored_entry entry;
            CHECK(litryn_authored_result_entry(of, h, i, &entry) == LITRYN_OK);
            hash = mixed(hash, entry.target.index);
        }
        if (info.child_count + info.entry_count == 0 && whole.source_entry == 0)
        {
            char bytes[256];
            CHECK(whole.length <= sizeof(bytes));
            CHECK(litryn_authored_result_copy_origin(of, &whole, (litryn_source_id){900}, source,
                                                     bytes) == LITRYN_OK);
            for (size_t i = 0; i < whole.length; ++i)
            {
                hash = mixed(hash, (unsigned char)bytes[i]);
            }
        }
    }
    *out = hash;
    return true;
}

/* A reading that asked everything of the view before stands only where all of it says the same.
 * `placed` counts those that know what of every text changed. */
static bool reading_tells(const litryn_authored_result *read, litryn_u64 said,
                          const litryn_authored_result *now, const litryn_source *source,
                          size_t *stood, size_t *placed)
{
    litryn_authored_followed followed;
    litryn_u64 says = 0;
    CHECK(said_by(now, NULL, source, &says));
    CHECK(litryn_authored_reads_follow(read, now, source, &followed) == LITRYN_OK);
    CHECK(!followed.stands || said == says);
    *stood += followed.stands;
    *placed += followed.items;
    litryn_authored_followed_destroy(&followed);
    return true;
}

/* The book now, the edited file's result one that carries it; checked against the one by hand. */
static bool compose(text_file files[FILES], size_t main_file, expected *e,
                    litryn_authored_result **view)
{
    litryn_authored_result *own = NULL;
    litryn_authored_result *now = NULL;
    CHECK(expect(e, files, main_file));
    CHECK(litryn_authored_reuse_book(e->files, e->count, *view, &own, &now) == LITRYN_OK);
    if (own)
    {
        litryn_authored_sidecar_follow(files[0].sidecar, own);
        litryn_authored_result_destroy(files[0].result);
        files[0].result = own;
    }
    CHECK(litryn_authored_result_check(files[0].result) == LITRYN_OK);
    CHECK(!now == (e->count == 1));
    CHECK(!now || view_is(now, e, files));
    litryn_authored_result_destroy(*view);
    *view = now;
    return true;
}

static bool edit_file(text_file *f, size_t start, size_t removed, const char *text)
{
    const size_t length = strlen(text);
    const litryn_u64 revision = litryn_source_revision(f->source);
    const size_t old_length = litryn_source_length(f->source);
    const litryn_source_edit edit = {start, removed, text, length};
    const litryn_text_change change = {start, removed, length};
    const litryn_text_transition transition = {
        revision, revision + 1, old_length, old_length - removed + length, &change, 1};
    litryn_syntax_evidence *evidence = NULL;
    litryn_authored_result *result = NULL;
    litryn_authored_sidecar *sidecar = NULL;
    CHECK(litryn_source_apply(f->source, revision, &edit, 1) == LITRYN_OK);
    if (litryn_source_revision(f->source) == revision)
    {
        return true;
    }
    CHECK(litryn_token_stream_update(f->tokens, f->source, &transition) == LITRYN_OK);
    CHECK(litryn_syntax_tree_update_evidenced(f->syntax, f->source, f->tokens, &transition,
                                              &evidence) == LITRYN_OK);
    CHECK(litryn_authored_update(f->result, f->sidecar, f->source, f->syntax,
                                 (litryn_source_id){900}, &transition, evidence, &result, &sidecar,
                                 NULL) == LITRYN_OK);
    litryn_syntax_evidence_destroy(evidence);
    litryn_authored_sidecar_destroy(f->sidecar);
    litryn_authored_result_destroy(f->result);
    f->result = result;
    f->sidecar = sidecar;
    CHECK(litryn_authored_result_check(f->result) == LITRYN_OK);
    return true;
}

static const char *const TEXTS[FILES] = {
    "\\document(size: a5)\n\n\\style(note, font-size: 9pt)\n\n\\include(\"1\")\n\n"
    "\\paginate(body){One \\strong{two} three.\n\nFour \\emph{five \\strong{six}}.\n\nSeven.}\n\n"
    "\\use(\"4\")\n\n\\include(\"3\")\n\n\\let(last){end}\n",
    "\\let(a){An \\strong{inner} value}\n\n\\paginate(first){Text one.\n\nMore.}\n\n"
    "\\include(\"2\")\n\n\\include(\"0\")\n\n\\style(z, font-size: 3pt)\n",
    "\\paginate(second){Nested text.}\n\n\\document(size: a4)\n",
    "\\story(tale, through: [f]){A tale.\n\nIt \\strong{goes} on.\n\nAnd "
    "\\emph{on}.\n\nOne.\n\nTwo.\n\n"
    "Three \\strong{more}.\n\nFour.\n\nFive.\n\nSix.\n\nSeven.\n\nEight.\n\nNine.\n\nTen.\n\nIts "
    "end.}\n",
    "\\style(house, font-size: 7pt)\n\n\\artwork(mark, width: 9pt, height: 9pt)"
    "{\\rectangle(x: 0pt, y: 0pt, width: 9pt, height: 9pt)}\n\n\\let(v){w}\n\n"
    "\\artwork(sign, width: 9pt, height: 9pt)"
    "{\\ellipse(x: 0pt, y: 0pt, width: 9pt, height: 9pt)}\n"};

static bool make_files(text_file files[FILES], const char *const texts[FILES])
{
    for (size_t i = 0; i < FILES; ++i)
    {
        CHECK(make_file(&files[i], i, texts[i], litryn_allocator_system()));
    }
    return true;
}

static void destroy_files(text_file files[FILES])
{
    for (size_t i = 0; i < FILES; ++i)
    {
        destroy_file(&files[i]);
    }
}

/* Small edits anywhere, among them ones that name another file, or none, or break a brace. */
static bool edits_keep_the_book(size_t main_file, const char *const texts[FILES], const char *what,
                                bool stored)
{
    static const char *const pieces[] = {"x",
                                         " ",
                                         "\n\n",
                                         "\\strong{y}",
                                         "}",
                                         "{",
                                         "\\let(n){m}\n\n",
                                         "3",
                                         "",
                                         "",
                                         "\\include(\"2\")\n\n",
                                         "\\use(\"4\")\n\n",
                                         "0",
                                         "\\document(size: a6)\n\n",
                                         "",
                                         "."};
    text_file files[FILES];
    expected *e = malloc(sizeof(*e));
    litryn_authored_result *view = NULL;
    size_t stated = 0;
    size_t stood = 0;
    size_t placed = 0;
    size_t steps = 0;
    litryn_u32 random = 12345;
    CHECK(e != NULL && make_files(files, texts));
    CHECK(compose(files, main_file, e, &view));
    for (size_t i = 0; i < 600; ++i)
    {
        random = random * 1664525u + 1013904223u;
        const size_t length = litryn_source_length(files[0].source);
        const size_t at = (random >> 8) % (length + 1);
        const char *piece = pieces[(random >> 3) % (sizeof(pieces) / sizeof(pieces[0]))];
        const size_t removed = piece[0] ? 0 : (random >> 27) % 9;
        const size_t cut = removed > length - at ? length - at : removed;
        char taken[16] = {0};
        CHECK(litryn_source_copy(files[0].source, litryn_source_revision(files[0].source), at, cut,
                                 taken) == LITRYN_OK);
        /* What is typed is taken back, so that the texts stay near what they were. */
        for (int back = 0; back < 2; ++back)
        {
            litryn_authored_result *was = NULL;
            litryn_authored_result *read = NULL;
            litryn_u64 says = 0;
            bool said = false;
            if (view)
            {
                CHECK(litryn_authored_reuse_share(view, &was) == LITRYN_OK);
                CHECK(litryn_authored_reads_begin(view, &read) == LITRYN_OK && read);
                CHECK(said_by(view, read, files[0].source, &says));
                CHECK(litryn_authored_reads_end(read) == LITRYN_OK);
            }
            CHECK(back ? edit_file(&files[0], at, strlen(piece), taken)
                       : edit_file(&files[0], at, cut, piece));
            CHECK(compose(files, main_file, e, &view));
            if (was && view)
            {
                CHECK(changes_are(was, view, &said));
                CHECK(reading_tells(read, says, view, files[0].source, &stood, &placed));
                stated += said;
                ++steps;
            }
            litryn_authored_result_destroy(was);
            litryn_authored_result_destroy(read);
        }
    }
    /* A file of nothing is lowered again whole, and is then a result of its own. */
    CHECK(!stored || (stated * 2 > steps && placed >= stated));
    litryn_authored_result_destroy(view);
    destroy_files(files);
    free(e);
    printf("PASS %s: %zu of %zu edits state their changes among the other files', %zu to a reading "
           "of all of it, and %zu change nothing that asked\n",
           what, stated, steps, placed, stood);
    return true;
}

/* Every allocation refused in turn while a book is composed: what is given back is nothing, and the
 * edited file's result is as it was. */
static bool failures_leave_the_file(void)
{
    text_file files[FILES];
    expected *e = malloc(sizeof(*e));
    CHECK(e != NULL && make_files(files, TEXTS));
    destroy_file(&files[0]);
    bool done = false;
    for (size_t fail = 1; !done; ++fail)
    {
        test_allocator_state memory = {0};
        litryn_authored_result *own = NULL;
        litryn_authored_result *view = NULL;
        CHECK(make_file(&files[0], 0, TEXTS[0], test_allocator_make(&memory)));
        CHECK(expect(e, files, 0));
        const size_t before = memory.live_bytes;
        memory.fail_on_attempt = memory.attempts + fail;
        const litryn_result r = litryn_authored_reuse_book(e->files, e->count, NULL, &own, &view);
        memory.fail_on_attempt = 0;
        done = r == LITRYN_OK;
        CHECK(done ? own && view : r == LITRYN_ERROR_OUT_OF_MEMORY && !own && !view);
        CHECK(done || memory.live_bytes == before);
        CHECK(litryn_authored_result_check(files[0].result) == LITRYN_OK);
        litryn_authored_result_destroy(own);
        litryn_authored_result_destroy(view);
        destroy_file(&files[0]);
        CHECK(memory.live_bytes == 0 && !memory.metadata_error);
    }
    destroy_files(files);
    free(e);
    puts("PASS a book that runs out of memory leaves the edited file's result as it was");
    return true;
}

int main(void)
{
    /* The edited file alone; with nothing in it; named by no other. */
    static const char *const empty[FILES] = {"", "\\let(a){b}\n\n\\include(\"0\")\n", "", "", ""};
    static const char *const library[FILES] = {
        "\\command(c){\\lua{return 1}}\n", "\\let(a){b}\n\n\\include(\"2\")\n\n\\use(\"4\")\n",
        "\\paginate(p){Text.}\n", "", "\\artwork(m, width: 1pt, height: 1pt){}\n"};
    return edits_keep_the_book(0, TEXTS, "the main file edited", true) &&
                   edits_keep_the_book(1, TEXTS, "an included file edited", true) &&
                   edits_keep_the_book(1, empty, "an empty included file edited", false) &&
                   edits_keep_the_book(1, library, "a library edited", true) &&
                   failures_leave_the_file()
               ? EXIT_SUCCESS
               : EXIT_FAILURE;
}
