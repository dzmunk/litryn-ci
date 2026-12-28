#ifndef LITRYN_PACKET_NAME_CHECKS_H
#define LITRYN_PACKET_NAME_CHECKS_H
#include "native_inspection_packet.h"

/* Included by test_publication_locality.c after its sessions and edits. What tells the units of a
 * publication packet (native_inspection_packet.h): pages of one name, runs of one word and lines of
 * the same names have the same units, in any two publications of a session. */

enum
{
    TOLD_PAGE,
    TOLD_RUN,
    TOLD_LINE,
    TOLD
};

/* One that is told: where its name is among the packet's bytes, and all its units after it, each
 * with its length before it. */
typedef struct packet_told
{
    unsigned kind;
    size_t name, name_length, units, units_length;
} packet_told;

typedef struct packet_names
{
    litryn_vector told, bytes;
    size_t all[TOLD]; /* Of each kind, told or not. */
} packet_names;

static void packet_names_drop(packet_names *n)
{
    litryn_vector_destroy(&n->told);
    litryn_vector_destroy(&n->bytes);
    *n = (packet_names){0};
}

/* The page's `count` units from `unit` on, told by this name; by none, when it is empty. */
static bool packet_told_add(packet_names *n, litryn_packet_writer *w, unsigned kind, size_t page,
                            size_t unit, size_t count, const void *name, size_t name_length)
{
    ++n->all[kind];
    if (!name_length)
    {
        return true;
    }
    packet_told told = {.kind = kind, .name = n->bytes.length, .name_length = name_length};
    CHECK(litryn_vector_append(&n->bytes, name, name_length) == LITRYN_OK);
    told.units = n->bytes.length;
    for (size_t k = unit; k < unit + count; ++k)
    {
        const unsigned char *bytes = NULL;
        size_t length = 0;
        CHECK(litryn_packet_writer_unit(w, page, k, &bytes, &length) == LITRYN_OK &&
              litryn_vector_append(&n->bytes, &length, sizeof(length)) == LITRYN_OK &&
              litryn_vector_append(&n->bytes, bytes, length) == LITRYN_OK);
    }
    told.units_length = n->bytes.length - told.units;
    CHECK(litryn_vector_append(&n->told, &told, 1) == LITRYN_OK);
    return true;
}

/* The names in the session's packet, with their units. */
static bool packet_names_read(litryn_editor_session *s, packet_names *out)
{
    const litryn_allocator system = litryn_allocator_system();
    litryn_live_snapshot snap;
    litryn_packet_writer *w = NULL;
    CHECK(litryn_editor_session_snapshot(s, &snap) == LITRYN_OK &&
          litryn_packet_writer_open(system, snap.inspection, snap.interaction, SIZE_MAX, NULL,
                                    &w) == LITRYN_OK);
    *out = (packet_names){0};
    CHECK(litryn_vector_init(&out->told, system, sizeof(packet_told), _Alignof(packet_told)) ==
              LITRYN_OK &&
          litryn_vector_init(&out->bytes, system, 1, 1) == LITRYN_OK);
    const litryn_packet_writing packet = litryn_packet_writer_get(w);
    size_t from = 0;
    for (size_t page = 0; page < packet.pages; from = packet.name_ends[page++])
    {
        litryn_packet_page shown;
        CHECK(litryn_packet_writer_page(w, page, &shown) == LITRYN_OK);
        CHECK(packet_told_add(out, w, TOLD_PAGE, page, 0, 1 + shown.run_count + shown.line_count,
                              packet.names + from, packet.name_ends[page] - from));
        size_t unit = 1;
        for (size_t k = 0; k < shown.run_count; ++k)
        {
            const litryn_packet_run *run = &shown.runs[k];
            CHECK(packet_told_add(out, w, TOLD_RUN, page, unit, 1 + run->count, run->word,
                                  run->word_length));
            ++unit;
            for (size_t i = run->first; i < run->first + run->count; ++i, ++unit)
            {
                const litryn_packet_line *line = &shown.lines[i];
                CHECK(packet_told_add(out, w, TOLD_LINE, page, unit, 1, line->name,
                                      line->named ? sizeof(line->name) : 0));
            }
        }
    }
    litryn_packet_writer_close(w);
    return true;
}

/* How many of each kind of `now` are told by a name that `last` has too, whose units are then the
 * same. */
static bool packet_names_agree(const packet_names *last, const packet_names *now, size_t same[TOLD])
{
    const packet_told *a = last->told.data;
    const packet_told *b = now->told.data;
    const unsigned char *was = last->bytes.data;
    const unsigned char *is = now->bytes.data;
    memset(same, 0, TOLD * sizeof(*same));
    for (size_t j = 0; j < now->told.length; ++j)
    {
        bool found = false;
        for (size_t i = 0; i < last->told.length; ++i)
        {
            if (a[i].kind != b[j].kind || a[i].name_length != b[j].name_length ||
                memcmp(was + a[i].name, is + b[j].name, b[j].name_length))
            {
                continue;
            }
            CHECK(a[i].units_length == b[j].units_length &&
                  !memcmp(was + a[i].units, is + b[j].units, b[j].units_length));
            found = true;
        }
        same[b[j].kind] += found;
    }
    return true;
}

/* Through edits of a document with a header, marks, a list, footnotes and a table, names tell only
 * what is the same; and they tell all that an edit leaves: after a letter every page, run and line
 * but its own, those before it with their footnotes too, and after a page put in before them the
 * lines that now stand on other pages. */
static bool names_tell_units(void)
{
    size_t n = (size_t)snprintf(source, CAP,
                                "\\document(header:{Page \\page-number of the body})\n"
                                "\\paginate(body,margin:0.75in){");
    for (size_t p = 0; p < 100; ++p)
    {
        n += (size_t)snprintf(
            source + n, CAP - n,
            p % 12 == 3    ? "Paragraph %02zu has \\strong{a few strong words} and "
                             "after them words enough for another line.\n\n"
            : p % 12 == 7  ? "\\list(kind: numbered){\\item{Paragraph %02zu is the "
                             "first of a list} \\item{and this its second}}\n\n"
            : p % 12 == 10 ? "Paragraph %02zu has a note\\footnote{Of its own.} and after it "
                             "words enough for another line of the page.\n\n"
            : p == 30      ? "\\table{\\row{Paragraph %02zu | of a table}\n"
                             "\\row{in | two rows}}\n\n"
                           : "Paragraph %02zu of the body has enough words to "
                             "wrap across several lines of its page, and then it "
                             "has a few more words than that.\n\n",
            p);
    }
    n += (size_t)snprintf(source + n, CAP - n, "}\n");
    session t[1];
    CHECK(open_sessions(t, 1, source, n, true));
    packet_names last;
    CHECK(packet_names_read(t[0].s, &last));
    CHECK(last.all[TOLD_PAGE] > 3 && last.all[TOLD_RUN] > last.all[TOLD_PAGE]);
    char added[4096] = "";
    for (size_t p = 0; p < 14; ++p)
    {
        strcat(added, "Another paragraph put in before it, of so many words that all of them "
                      "together take a page of the document and more.\n\n");
    }

    const struct
    {
        const char *at, *text;
        size_t taken;
        size_t left[TOLD]; /* How many of each kind may be new. */
    } edits[] = {
        /* The page typed on, its runs of the text and of footnotes, the line, and the next one
         * should a word go over. */
        {"aragraph 24", "x", 0, {1, 2, 2}},
        {"Paragraph 25", "", 1, {1, 2, 2}},
        /* The rest of the page moves down, and lines go over. */
        {"ragraph 26", "\n\n", 0, {SIZE_MAX, SIZE_MAX, 4}},
        {"Paragraph 01", added, 0, {SIZE_MAX, SIZE_MAX, 40}},
        {"Another paragraph put in", "", sizeof(added), {SIZE_MAX, SIZE_MAX, 4}},
    };

    for (size_t e = 0; e < sizeof(edits) / sizeof(edits[0]); ++e)
    {
        const size_t at = offset_of(t[0].s, edits[e].at);
        CHECK(at != SIZE_MAX);
        const size_t taken = edits[e].taken > 1 ? strlen(added) : edits[e].taken;
        CHECK(session_edit(&t[0], at, at + taken, edits[e].text));
        packet_names now;
        size_t same[TOLD];
        CHECK(packet_names_read(t[0].s, &now) && packet_names_agree(&last, &now, same));
        printf("  edit %zu: of %zu pages, %zu runs and %zu lines %zu, %zu and %zu told as before\n",
               e, now.all[TOLD_PAGE], now.all[TOLD_RUN], now.all[TOLD_LINE], same[TOLD_PAGE],
               same[TOLD_RUN], same[TOLD_LINE]);
        for (size_t k = 0; k < TOLD; ++k)
        {
            CHECK(now.all[k] - same[k] <= edits[e].left[k]);
        }
        packet_names_drop(&last);
        last = now;
    }
    packet_names_drop(&last);
    CHECK(close_sessions(t, 1));
    puts("PASS the names in a packet tell only units that are the same, and all an edit leaves");
    return true;
}

/* A unit read alone is made from its own page's records, however long the document: reading one of
 * the first page's takes as many allocations and as much memory at two lengths. */
static bool a_unit_is_read_from_its_page(void)
{
    static const size_t lengths[2] = {150, 600};
    size_t taken[2][2] = {{0}};
    size_t pages[2] = {0};
    for (size_t d = 0; d < 2; ++d)
    {
        size_t n = (size_t)snprintf(source, CAP, "\\paginate(body){");
        for (size_t p = 0; p < lengths[d]; ++p)
        {
            n += (size_t)snprintf(source + n, CAP - n,
                                  "Paragraph %03zu of the body has enough words to wrap across "
                                  "several lines of its generated page, and then a few more.\n\n",
                                  p);
        }
        n += (size_t)snprintf(source + n, CAP - n, "}\n");
        session t;
        CHECK(session_open(&t, source, n, true, 0));
        litryn_live_snapshot snap;
        CHECK(litryn_editor_session_snapshot(t.s, &snap) == LITRYN_OK);
        test_allocator_state memory = {0};
        litryn_packet_writer *w = NULL;
        CHECK(litryn_packet_writer_open(test_allocator_make(&memory), snap.inspection,
                                        snap.interaction, SIZE_MAX, NULL, &w) == LITRYN_OK);
        pages[d] = litryn_packet_writer_get(w).pages;
        const size_t before[2] = {memory.attempts, memory.live_bytes};
        const unsigned char *bytes = NULL;
        size_t length = 0;
        CHECK(litryn_packet_writer_unit(w, 0, 2, &bytes, &length) == LITRYN_OK && length);
        taken[d][0] = memory.attempts - before[0];
        taken[d][1] = memory.live_bytes - before[1];
        litryn_packet_writer_close(w);
        CHECK(!memory.live_count && !memory.metadata_error);
        session_close(&t);
    }
    CHECK(pages[1] > 3 * pages[0] && taken[0][0] && taken[0][0] == taken[1][0] &&
          taken[0][1] == taken[1][1]);
    printf("PASS a unit read alone takes %zu bytes in %zu and in %zu pages\n", taken[0][1],
           pages[0], pages[1]);
    return true;
}
#endif
