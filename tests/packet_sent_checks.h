#ifndef LITRYN_PACKET_SENT_CHECKS_H
#define LITRYN_PACKET_SENT_CHECKS_H
#include "native_inspection_packet.h"

/* Included by test_publication_locality.c after its sessions and edits. Which of the publication
 * packet's units an edit makes new (OUTPUT "Publication packet (version 21)"): those of the runs
 * that show something else, however many texts stand on their pages and wherever these now are. */

/* What a host has of a packet: its units, in the sections they came in, and the indexes its reader
 * made of them. */
typedef struct packet_host
{
    litryn_vector whole, units;
    litryn_native_inspection *inspection;
    litryn_native_edit *edit;
    litryn_packet_runs *runs;
} packet_host;

static void packet_host_drop(packet_host *host)
{
    litryn_vector_destroy(&host->units);
    litryn_vector_destroy(&host->whole);
    litryn_native_inspection_destroy(host->inspection);
    litryn_native_edit_destroy(host->edit);
    litryn_packet_runs_destroy(host->runs);
    *host = (packet_host){0};
}

static size_t packet_units(const packet_host *host)
{
    return host->units.length / 2;
}

/* The bytes of `count` units from `k` on. */
static const unsigned char *packet_unit(const packet_host *host, size_t k, size_t count,
                                        size_t *length)
{
    const size_t *u = host->units.data;
    *length = u[2 * (k + count - 1) + 1] - u[2 * k];
    return (const unsigned char *)host->whole.data + u[2 * k];
}

/* Where units of a packet are: its pages' own, and of each run its own unit and the one after its
 * lines'. */
typedef struct packet_places
{
    litryn_vector pages, runs;
} packet_places;

static void packet_places_drop(packet_places *at)
{
    litryn_vector_destroy(&at->pages);
    litryn_vector_destroy(&at->runs);
}

static size_t packet_field(const unsigned char *page, size_t at)
{
    return (size_t)page[at] | (size_t)page[at + 1] << 8 | (size_t)page[at + 2] << 16 |
           (size_t)page[at + 3] << 24;
}

/* What the pages' own units say of the packet's: after its box the counts of a page's lines, runs,
 * copies and their components, then 20 bytes a copy, 8 a component and 72 a run, its lines' count
 * at 8. */
static bool packet_places_of(const packet_host *host, packet_places *at)
{
    const litryn_allocator system = litryn_allocator_system();
    CHECK(litryn_vector_init(&at->pages, system, sizeof(size_t), _Alignof(size_t)) == LITRYN_OK &&
          litryn_vector_init(&at->runs, system, sizeof(size_t), _Alignof(size_t)) == LITRYN_OK);
    size_t k = 2;
    while (k < packet_units(host))
    {
        size_t length;
        const unsigned char *page = packet_unit(host, k, 1, &length);
        CHECK(length >= 80 && litryn_vector_append(&at->pages, &k, 1) == LITRYN_OK);
        const size_t runs = packet_field(page, 68);
        const size_t said = 80 + 20 * packet_field(page, 72) + 8 * packet_field(page, 76);
        CHECK(length == said + 72 * runs);
        ++k;
        for (size_t r = 0; r < runs; ++r)
        {
            const size_t end = k + 1 + packet_field(page, said + 72 * r + 8);
            CHECK(litryn_vector_append(&at->runs, &k, 1) == LITRYN_OK &&
                  litryn_vector_append(&at->runs, &end, 1) == LITRYN_OK);
            k = end;
        }
    }
    CHECK(k == packet_units(host));
    return true;
}

/* Whether `count` units of a packet are, each, those of another. */
static bool packet_units_are(const packet_host *a, size_t k, const packet_host *b, size_t j,
                             size_t count)
{
    for (size_t i = 0; i < count; ++i)
    {
        size_t length[2];
        const unsigned char *bytes[2] = {packet_unit(a, k + i, 1, &length[0]),
                                         packet_unit(b, j + i, 1, &length[1])};
        if (length[0] != length[1] || memcmp(bytes[0], bytes[1], length[0]))
            return false;
    }
    return true;
}

/* The indexes read from a packet's units; with `last`, from those of the runs that `taken` does not
 * find there. */
static litryn_result packet_read(packet_host *host, const litryn_vector *bytes,
                                 const packet_host *last, const litryn_vector *taken)
{
    static const litryn_inspection_limits limits = {SIZE_MAX, SIZE_MAX, 1000, 8000000, 1000,
                                                    SIZE_MAX, true,     true, 0};
    const litryn_packet_base base =
        last ? (litryn_packet_base){last->inspection, last->edit, last->runs}
             : (litryn_packet_base){0};
    return litryn_native_inspection_read(litryn_allocator_system(), bytes->data, bytes->length,
                                         last ? &base : NULL, last ? taken->data : NULL,
                                         last ? taken->length : 0, SIZE_MAX, limits,
                                         &host->inspection, &host->edit, &host->runs);
}

/* What of a packet the last one had nowhere: pages' own units; runs, by their units together; and
 * lines of those. */
typedef struct packet_news
{
    size_t pages, runs, lines;
} packet_news;

/* The session's packet given to its host. The host reads the pages' own units and those of the runs
 * that are new, the others taken from the last packet, and has the very records of the packet read
 * whole. */
static bool packet_received(litryn_editor_session *s, packet_host *host, packet_news *news)
{
    const litryn_allocator system = litryn_allocator_system();
    packet_host next = {0};
    litryn_live_snapshot snap;
    CHECK(litryn_editor_session_snapshot(s, &snap) == LITRYN_OK &&
          snapshot_whole(&snap, &next.whole) && kind_units(&next.whole, 2, &next.units));
    packet_places now = {{0}, {0}};
    packet_places was = {{0}, {0}};
    CHECK(packet_places_of(&next, &now) && (!host->runs || packet_places_of(host, &was)));
    litryn_vector sent;
    litryn_vector all;
    litryn_vector taken;
    CHECK(litryn_vector_init(&sent, system, 1, 1) == LITRYN_OK &&
          litryn_vector_init(&all, system, 1, 1) == LITRYN_OK &&
          litryn_vector_init(&taken, system, sizeof(size_t), _Alignof(size_t)) == LITRYN_OK);
    *news = (packet_news){0};
    const size_t *page = now.pages.data;
    const size_t *old_page = was.pages.data;
    for (size_t i = 0; i < now.pages.length; ++i)
    {
        size_t j = 0;
        while (j < was.pages.length && !packet_units_are(&next, page[i], host, old_page[j], 1))
            ++j;
        news->pages += j == was.pages.length;
    }
    const size_t *run = now.runs.data;
    const size_t *old_run = was.runs.data;
    size_t length;
    size_t from = 0; /* The first unit not yet given. */
    for (size_t i = 0; i < now.runs.length; i += 2)
    {
        const size_t count = run[i + 1] - run[i];
        size_t j = 0;
        while (j < was.runs.length && (old_run[j + 1] - old_run[j] != count ||
                                       !packet_units_are(&next, run[i], host, old_run[j], count)))
            j += 2;
        const size_t found = j < was.runs.length ? j / 2 : SIZE_MAX;
        CHECK(litryn_vector_append(&taken, &found, 1) == LITRYN_OK);
        if (found != SIZE_MAX)
        {
            const unsigned char *bytes = packet_unit(&next, from, run[i] - from, &length);
            CHECK(litryn_vector_append(&sent, bytes, run[i] > from ? length : 0) == LITRYN_OK);
            from = run[i + 1];
            continue;
        }
        ++news->runs;
        for (size_t k = run[i] + 1; k < run[i + 1]; ++k)
        {
            size_t u = 2;
            while (u < packet_units(host) && !packet_units_are(&next, k, host, u, 1))
                ++u;
            news->lines += u >= packet_units(host);
        }
    }
    const size_t count = packet_units(&next);
    const unsigned char *bytes;
    if (from < count)
    {
        bytes = packet_unit(&next, from, count - from, &length);
        CHECK(litryn_vector_append(&sent, bytes, length) == LITRYN_OK);
    }
    bytes = packet_unit(&next, 0, count, &length);
    CHECK(litryn_vector_append(&all, bytes, length) == LITRYN_OK);
    CHECK(packet_read(&next, &sent, host->runs ? host : NULL, &taken) == LITRYN_OK);
    packet_host complete = {0};
    CHECK(packet_read(&complete, &all, NULL, NULL) == LITRYN_OK);
    litryn_vector flat[2] = {{0}, {0}};
    CHECK(litryn_native_inspection_encode(system, next.inspection, next.edit, SIZE_MAX, &flat[0]) ==
              LITRYN_OK &&
          litryn_native_inspection_encode(system, complete.inspection, complete.edit, SIZE_MAX,
                                          &flat[1]) == LITRYN_OK);
    CHECK(flat[0].length == flat[1].length && !memcmp(flat[0].data, flat[1].data, flat[0].length));
    litryn_vector_destroy(&flat[0]);
    litryn_vector_destroy(&flat[1]);
    litryn_vector_destroy(&sent);
    litryn_vector_destroy(&all);
    litryn_vector_destroy(&taken);
    packet_places_drop(&now);
    packet_places_drop(&was);
    packet_host_drop(&complete);
    packet_host_drop(host);
    *host = next;
    return true;
}

/* A letter makes new the line it is on and that line's run. Every other unit is as it was, before
 * it and after it: in one text, under a header and a footer, which have lines, targets, navigation
 * groups and components on every page, and beside a list of contents, after all of which the
 * numbers of whatever the text holds go on from another place; and in a text with footnotes, whose
 * numbers follow all of its own, those at the feet of the pages before the letter too. */
static bool a_letter_sends_its_own_line(void)
{
    static char text[64 * 1024];
    static const char *const fronts[] = {
        "",
        ("\\document(header: {Page \\page-number of \\emph{the text}}, "
         "footer: {\\ref(\\heading(level: 1), show: title) \\strong{ends}})\n"),
        "\\document(header: {\\page-number})\n\\paginate(front, margin: 0.75in){\\contents}\n",
        "-- With notes\n",
    };
    static const char *const letters[][2] = {
        {"Short first.", "Short firsts."},
        {"Paragraph 60 of", "Paragraph 60 ofs"},
        {"Last of it.", "Last of its."},
    };
    for (size_t d = 0; d < sizeof(fronts) / sizeof(*fronts); ++d)
    {
        const bool notes = d + 1 == sizeof(fronts) / sizeof(*fronts);
        size_t n = (size_t)snprintf(
            text, sizeof(text), "%s\\paginate(body, margin: 0.75in){Short first.\n\n", fronts[d]);
        for (int p = 0; p < 120; ++p)
        {
            n += (size_t)snprintf(text + n, sizeof(text) - n,
                                  "%sParagraph %d of the body has enough words to wrap across "
                                  "several lines of its generated page%s, and then a few more.\n\n",
                                  p % 40 ? "" : "\\heading(level: 1){Another part}\n\n", p,
                                  notes && p % 5 == 2 ? "\\footnote{A note \\emph{on it}.}" : "");
        }
        n += (size_t)snprintf(text + n, sizeof(text) - n, "Last of it.}\n");
        CHECK(n < sizeof(text));
        session t[3];
        packet_host host = {0};
        packet_news news;
        CHECK(open_three(t, text, n, true) && packet_received(t[0].s, &host, &news));
        CHECK(news.pages >= 5 && news.runs >= news.pages);
        for (size_t e = 0; e < sizeof(letters) / sizeof(*letters); ++e)
        {
            CHECK(edit_all(t, 3, letters[e][0], letters[e][1], "a letter"));
            CHECK(packet_received(t[0].s, &host, &news));
            if (news.pages || news.runs != 1 || news.lines != 1)
                fprintf(stderr, "%s%s: a letter sent %zu pages, %zu runs and %zu lines\n",
                        fronts[d], letters[e][1], news.pages, news.runs, news.lines);
            CHECK(!news.pages && news.runs == 1 && news.lines == 1);
        }
        packet_host_drop(&host);
        CHECK(close_three(t));
    }
    puts("PASS a letter sends the packet units of its own line and run alone");
    return true;
}

/* The editor's cells of a line may change where its regions do not: a letter made a capital makes
 * the end of the line before it a sentence's. Both lines' units are new. */
static bool a_line_of_other_cells_alone_is_sent(void)
{
    static const char text[] =
        "\\document(font-family: \"Tinos\", font-size: 12pt)\n"
        "\\paginate(one, width: 2.25in, height: 4in, margin: 0.25in){Before them.\n\n"
        "Internationalization. characteristically\n\nAfter them.}\n";
    session t[3];
    packet_host host = {0};
    packet_news news;
    CHECK(open_three(t, text, strlen(text), true) && packet_received(t[0].s, &host, &news) &&
          news.lines == 4);
    CHECK(edit_all(t, 3, "characteristically", "Characteristically", "a capital"));
    CHECK(packet_received(t[0].s, &host, &news) && news.lines == 2);
    packet_host_drop(&host);
    CHECK(close_three(t));
    puts("PASS a line whose cells alone changed is sent with the line edited");
    return true;
}

/* A note written in a text adds a navigation group to it. The next text's groups go on from another
 * number, and nothing of its pages is new for that. */
static bool a_note_sends_nothing_of_the_next_text(void)
{
    static const char text[] =
        "\\paginate(one, margin: 0.75in){Before it.}\n"
        "\\paginate(two, margin: 0.75in){Another text.\n\nIts second paragraph.}\n";
    session t[3];
    packet_host host = {0};
    packet_news news;
    CHECK(open_three(t, text, strlen(text), true) && packet_received(t[0].s, &host, &news) &&
          news.pages == 2 && news.lines == 3);
    CHECK(edit_all(t, 3, "Before it.", "Before it.\\footnote{A note.}", "a note"));
    /* Its page, the line it is called on and, at the foot, its label's and its words'. */
    CHECK(packet_received(t[0].s, &host, &news) && news.pages == 1 && news.runs == 2 &&
          news.lines == 3);
    packet_host_drop(&host);
    CHECK(close_three(t));
    puts("PASS a note written in a text sends its own lines and none of the next text's");
    return true;
}

/* The packet of a document without a text of its own is read as every other: one whose texts are
 * all repeated, as an artwork's frames and a page's header are, and one with no text at all. */
static bool a_packet_of_repeated_texts_alone_is_read(void)
{
    static const char *const texts[] = {
        ("\\artwork(card){\\frame(t, x: 0in, y: 0in, width: 2in, height: 1in){Card words}}\n"
         "\\page(p, width: 6in, height: 9in){\\card(x: 1in, y: 1in)}\n"
         "\\page(q, width: 6in, height: 9in){\\card(x: 1in, y: 2in)}\n"),
        "\\page(p, width: 6in, height: 9in, header: {Card words}){}\n",
        ("\\page(p, width: 6in, height: 9in){\\rectangle(x: 1in, y: 1in, width: 1in, "
         "height: 1in, fill: black)}\n-- Card words\n"),
    };
    for (size_t d = 0; d < sizeof(texts) / sizeof(*texts); ++d)
    {
        session t[3];
        packet_host host = {0};
        packet_news news;
        CHECK(open_three(t, texts[d], strlen(texts[d]), true));
        CHECK(packet_received(t[0].s, &host, &news) && news.pages && news.runs == news.lines);
        CHECK(edit_all(t, 3, "Card words", "Card words now", "a word"));
        CHECK(packet_received(t[0].s, &host, &news));
        packet_host_drop(&host);
        CHECK(close_three(t));
    }
    puts("PASS a document of repeated texts alone has a packet its reader takes");
    return true;
}
#endif
