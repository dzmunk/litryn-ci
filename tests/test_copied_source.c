/* Copied source (EDITING "Copied source"): what a copy of a range carries, and where a paste of
 * such source goes. Ranges are marked `<<` and `>>`; the caret after a paste `<>`. */
#include "edit_general.h"
#include "litryn/syntax.h"
#include "test.h"
#include <stdlib.h>
#include <string.h>

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define STORY(x) "\\story(a){" x "}"

typedef struct document
{
    char text[4096];
    size_t length, start, end;
    litryn_source *source;
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
} document;

static bool open_document(document *d, const char *marked)
{
    *d = (document){0};
    for (const char *p = marked; *p; ++p)
    {
        if (p[0] == '<' && p[1] == '<')
        {
            d->start = d->length;
            ++p;
        }
        else if (p[0] == '>' && p[1] == '>')
        {
            d->end = d->length;
            ++p;
        }
        else
        {
            CHECK(d->length < sizeof(d->text));
            d->text[d->length++] = *p;
        }
    }
    const litryn_allocator system = litryn_allocator_system();
    CHECK(litryn_source_create(system, d->text, d->length, &d->source) == LITRYN_OK);
    const litryn_u64 revision = litryn_source_revision(d->source);
    CHECK(litryn_token_stream_create(system, &d->tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(system, &d->syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(d->tokens, d->source, revision) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(d->syntax, d->source, d->tokens, revision) == LITRYN_OK);
    return true;
}

static void close_document(document *d)
{
    litryn_syntax_tree_destroy(d->syntax);
    litryn_token_stream_destroy(d->tokens);
    litryn_source_destroy(d->source);
}

typedef struct copied
{
    const char *source;
    const char *expected; /* NULL: the plain text alone is copied. */
} copied;

static const copied copies[] = {
#include "copied_source_copies.h"
};

static bool copy_of(litryn_allocator allocator, const document *d, litryn_vector *out,
                    litryn_result *result)
{
    CHECK(litryn_vector_init(out, allocator, 1, 1) == LITRYN_OK);
    *result = litryn_general_edit_copy(allocator, d->source, litryn_source_revision(d->source),
                                       d->syntax, d->start, d->end, out);
    return true;
}

static bool copies_stand_alone(bool show)
{
    bool ok = true;
    for (size_t i = 0; i < COUNT(copies); ++i)
    {
        document d;
        litryn_vector out;
        litryn_result r = LITRYN_OK;
        CHECK(open_document(&d, copies[i].source));
        CHECK(copy_of(litryn_allocator_system(), &d, &out, &r) && r == LITRYN_OK);
        const char *expected = copies[i].expected ? copies[i].expected : "";
        if (show || out.length != strlen(expected) ||
            (out.length && memcmp(out.data, expected, out.length) != 0))
        {
            ok = show;
            fprintf(stderr, "copy %zu: %s\n  got      [%.*s]\n  expected [%s]\n", i,
                    copies[i].source, (int)out.length, out.length ? (const char *)out.data : "",
                    expected);
        }
        litryn_vector_destroy(&out);
        close_document(&d);
    }
    return ok;
}

typedef struct pasted
{
    const char *source;
    const char *fragment;
    const char *expected; /* NULL: the place cannot take it. */
} pasted;

static const pasted pastes[] = {
#include "copied_source_pastes.h"
};

/* The same where the caller knows the place takes text of one paragraph alone. */
static const pasted one_pastes[] = {
    {STORY("One<<>>two"), "a \\strong{x}", STORY("Onea \\strong{x<>}two")},
    {STORY("One<<>>two"), "a \\strong{x}\n\nb", NULL},
    {STORY("<<One>>"), "\\heading{a \\strong{x}}", STORY("a \\strong{x<>}")},
    {STORY("One<<>>two"), "\\equation{x}", NULL},
};

/* The same between two blocks, where a paragraph of its own stands. */
static const pasted between_pastes[] = {
    {STORY("<<>>\\table(columns: 1){\\row{a}}"), "a \\strong{x}",
     STORY("a \\strong{x<>}\n\n\\table(columns: 1){\\row{a}}")},
    {STORY("\\equation{x}<<>>\n\n\\equation{y}"), "\\heading{a}",
     STORY("\\equation{x}\n\n\\heading{a<>}\n\n\\equation{y}")},
    {STORY("\\equation{x}\n<<>>\n\\equation{y}"), "a\n\n\\equation{z}",
     STORY("\\equation{x}\n\na\n\n\\equation{z}\n\n<>\\blankline\n\n\\equation{y}")},
    {STORY("\\equation{x}\n\n<<>>"), "a\n\nb", STORY("\\equation{x}\n\na\n\nb<>")},
};

/* The source after `plan`, with `<>` where its caret stands. */
static bool applied(const document *d, const litryn_general_edit *plan, char *out, size_t room)
{
    size_t n = 0;
    size_t at = 0;
    const litryn_source_edit *edits;
    size_t count;
    CHECK(litryn_general_edit_batch(plan, d->source, &edits, &count) == LITRYN_OK);
    for (size_t i = 0; i <= count; ++i)
    {
        const bool last = i == count;
        const size_t to = last ? d->length : edits[i].start;
        const size_t inserted = last ? 0 : edits[i].insert_length;
        CHECK(to >= at && n + to - at + inserted + 3 < room);
        memcpy(out + n, d->text + at, to - at);
        n += to - at;
        if (inserted)
        {
            memcpy(out + n, edits[i].insert, inserted);
        }
        n += inserted;
        at = last ? to : edits[i].start + edits[i].delete_length;
    }
    const litryn_authored_edit_post_selection post = litryn_general_edit_post(plan);
    CHECK(post.start <= n);
    memmove(out + post.start + 2, out + post.start, n - post.start);
    memcpy(out + post.start, "<>", 2);
    out[n + 2] = 0;
    return true;
}

static litryn_result plan_paste(litryn_allocator allocator, const document *d, const pasted *p,
                                litryn_general_paste_place place, litryn_general_edit **plan)
{
    litryn_fragment *f = NULL;
    *plan = NULL;
    litryn_result r = litryn_fragment_read(allocator, p->fragment, strlen(p->fragment), &f);
    if (r == LITRYN_OK && f)
    {
        bool lines = false;
        r = litryn_general_edit_paste_plan(allocator, d->source, litryn_source_revision(d->source),
                                           d->syntax, d->start, d->end, f, place,
                                           strstr(d->text, "\r\n") ? LITRYN_AUTHORED_EDIT_LINE_CRLF
                                                                   : LITRYN_AUTHORED_EDIT_LINE_LF,
                                           &lines, plan);
    }
    litryn_fragment_destroy(f);
    return r;
}

static bool pastes_land(const pasted *table, size_t count, litryn_general_paste_place place,
                        bool show)
{
    bool ok = true;
    for (size_t i = 0; i < count; ++i)
    {
        document d;
        char got[8192] = "";
        litryn_general_edit *plan = NULL;
        CHECK(open_document(&d, table[i].source));
        CHECK(plan_paste(litryn_allocator_system(), &d, &table[i], place, &plan) == LITRYN_OK);
        if (plan)
        {
            CHECK(applied(&d, plan, got, sizeof(got)));
        }
        const char *expected = table[i].expected ? table[i].expected : "";
        if (show || strcmp(got, expected) != 0)
        {
            ok = show;
            fprintf(stderr, "paste %zu: %s\n  of       [%s]\n  got      [%s]\n  expected [%s]\n", i,
                    table[i].source, table[i].fragment, got, expected);
        }
        litryn_general_edit_destroy(plan);
        close_document(&d);
    }
    return ok;
}

/* Every allocation of a copy and of a paste may fail: nothing is planned, nothing kept. */
static bool failures_leave_nothing(void)
{
    static const char source[] =
        STORY("One \\strong{t<<wo} \\verb{a_b}\n\n\\list{\\item{Three}\n\\item{Fo>>ur}} -- note\n");
    document d;
    CHECK(open_document(&d, source));
    size_t attempts = 0;
    for (size_t fail = 0; fail <= attempts; ++fail)
    {
        test_allocator_state state = {.fail_on_attempt = fail};
        const litryn_allocator allocator = test_allocator_make(&state);
        litryn_vector out;
        litryn_result r = LITRYN_OK;
        CHECK(copy_of(allocator, &d, &out, &r));
        CHECK(r == (fail ? LITRYN_ERROR_OUT_OF_MEMORY : LITRYN_OK));
        attempts = fail ? attempts : state.attempts;
        litryn_vector_destroy(&out);
        CHECK(!state.live_count && state.allocations == state.deallocations);
    }
    CHECK(attempts);
    attempts = 0;
    static const pasted paste = {"", "a \\strong{b}\n\n\\heading{C}\n\nd", ""};
    for (size_t fail = 0; fail <= attempts; ++fail)
    {
        test_allocator_state state = {.fail_on_attempt = fail};
        litryn_general_edit *plan = NULL;
        const litryn_result r =
            plan_paste(test_allocator_make(&state), &d, &paste, LITRYN_GENERAL_PASTE_TEXT, &plan);
        CHECK(fail ? r == LITRYN_ERROR_OUT_OF_MEMORY && !plan : r == LITRYN_OK && plan);
        attempts = fail ? attempts : state.attempts;
        litryn_general_edit_destroy(plan);
        CHECK(!state.live_count && state.allocations == state.deallocations);
    }
    close_document(&d);
    return true;
}

typedef struct unread
{
    const char *bytes;
    size_t length;
} unread;

#define U(s) {s, sizeof(s) - 1}

/* What does not stand alone as text is no fragment. */
static bool damaged_source_is_no_fragment(void)
{
    static const unread cases[] = {
        U("a\0b"),
        U("a\xff"),
        U("\xc3"),
        U("\\strong{a"),
        U("a}"),
        U("a} b{"),
        U("\\strong(a{"),
        U("{a"),
        U("\xed\xa0\x80"),
        U("}\\page(x){"),
        U("\\verb{a"),
        U("\\lua{"),
        U("\xf4\x90\x80\x80"),
    };
    for (size_t i = 0; i < COUNT(cases); ++i)
    {
        litryn_fragment *f = NULL;
        CHECK(litryn_fragment_read(litryn_allocator_system(), cases[i].bytes, cases[i].length,
                                   &f) == LITRYN_OK);
        if (f)
        {
            fprintf(stderr, "unread %zu is read\n", i);
        }
        CHECK(!f);
    }
    return true;
}

/* What a fragment names: each name's kind, the name and, for an id, what goes with it. */
typedef struct naming
{
    const char *bytes;
    const char *names;
} naming;

static const naming namings[] = {
#include "copied_source_names.h"
};

static bool fragments_name(bool show)
{
    static const char kinds[] = "CDLITAF";
    bool ok = true;
    for (size_t i = 0; i < COUNT(namings); ++i)
    {
        litryn_fragment *f = NULL;
        CHECK(litryn_fragment_read(litryn_allocator_system(), namings[i].bytes,
                                   strlen(namings[i].bytes), &f) == LITRYN_OK);
        CHECK(f);
        size_t count = 0;
        size_t length = 0;
        const unsigned char *bytes = litryn_fragment_bytes(f, &length);
        const litryn_fragment_name *names = litryn_fragment_names(f, &count);
        char got[1024] = "";
        size_t n = 0;
        for (size_t k = 0; k < count; ++k)
        {
            CHECK(names[k].start + names[k].length <= length && n + 200 < sizeof(got));
            const int wrote = snprintf(
                got + n, sizeof(got) - n, "%s%c %.*s", n ? ";" : "", kinds[names[k].kind],
                (int)(names[k].length < 40 ? names[k].length : 40), bytes + names[k].start);
            CHECK(wrote > 0);
            n += (size_t)wrote;
            if (names[k].kind == LITRYN_FRAGMENT_ID)
            {
                n += (size_t)snprintf(got + n, sizeof(got) - n, "[%.*s]",
                                      (int)(names[k].option_end - names[k].option_start),
                                      bytes + names[k].option_start);
            }
        }
        if (show || strcmp(got, namings[i].names) != 0)
        {
            ok = show;
            fprintf(stderr, "names %zu: %s\n  got      [%s]\n  expected [%s]\n", i,
                    namings[i].bytes, got, namings[i].names);
        }
        litryn_fragment_destroy(f);
    }
    return ok;
}

int main(int argc, char **argv)
{
    const bool show = argc == 2 && strcmp(argv[1], "--show") == 0;
    const bool parts[] = {
        copies_stand_alone(show),
        pastes_land(pastes, COUNT(pastes), LITRYN_GENERAL_PASTE_TEXT, show),
        pastes_land(one_pastes, COUNT(one_pastes), LITRYN_GENERAL_PASTE_ONE_PARAGRAPH, show),
        pastes_land(between_pastes, COUNT(between_pastes), LITRYN_GENERAL_PASTE_BETWEEN, show),
        fragments_name(show),
        damaged_source_is_no_fragment(),
        failures_leave_nothing()};
    for (size_t i = 0; i < COUNT(parts); ++i)
    {
        if (!parts[i])
        {
            return EXIT_FAILURE;
        }
    }
    puts("copied source: copies, pastes, names, damaged source and failures passed");
    return EXIT_SUCCESS;
}
