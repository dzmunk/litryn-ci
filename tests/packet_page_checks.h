/* The publication packet's pages, encoded and read (OUTPUT "Publication packet (version 21)"). */
#ifndef LITRYN_PACKET_PAGE_CHECKS_H
#define LITRYN_PACKET_PAGE_CHECKS_H

/* A page's own unit: its box, then how many lines, runs, copies and components of copies it has,
 * and what it says of these copies and runs. */
enum
{
    PAGE_LINES = 64,
    PAGE_RUNS = 68,
    PAGE_COPIES = 72,
    PAGE_COMPONENTS = 76,
    PAGE_ENTRIES = 80,
    PAGE_COPY = 20,
    PAGE_COMPONENT = 8,
    PAGE_RUN = 72,
    RUN_LINES = 8, /* In a run's entry: how many it has, whose they are, and its numbers. */
    RUN_FLOW = 12,
    RUN_NUMBERS = 16
};

static size_t page_field(const unsigned char *page, size_t at)
{
    return (size_t)page[at] | (size_t)page[at + 1] << 8 | (size_t)page[at + 2] << 16 |
           (size_t)page[at + 3] << 24;
}

/* Where a packet's units are, as its pages' own say, counted after its first two: each page's own,
 * and each run's, which its lines' follow; and each page's first run. One more of each: the end. */
typedef struct packet_layout
{
    size_t pages, runs, units;
    size_t page[65], run[257], first_run[65];
} packet_layout;

static bool packet_layout_of(const litryn_vector *wire, const litryn_vector *ends, size_t pages,
                             packet_layout *out)
{
    const size_t *end = ends->data;
    *out = (packet_layout){.pages = pages, .units = ends->length - 2};
    size_t unit = 0;
    if (pages > 64)
    {
        return false;
    }
    for (size_t i = 0; i < pages; ++i)
    {
        if (unit >= out->units || end[unit + 2] - end[unit + 1] < PAGE_ENTRIES)
        {
            return false;
        }
        const unsigned char *page = (const unsigned char *)wire->data + end[unit + 1];
        const size_t runs = page_field(page, PAGE_RUNS);
        const size_t entries = PAGE_ENTRIES + page_field(page, PAGE_COPIES) * PAGE_COPY +
                               page_field(page, PAGE_COMPONENTS) * PAGE_COMPONENT;
        if (entries + runs * PAGE_RUN != end[unit + 2] - end[unit + 1] || out->runs + runs > 256)
        {
            return false;
        }
        out->page[i] = unit++;
        out->first_run[i] = out->runs;
        for (size_t k = 0; k < runs; ++k)
        {
            out->run[out->runs++] = unit;
            unit += 1 + page_field(page, entries + k * PAGE_RUN + RUN_LINES);
        }
    }
    out->page[pages] = unit;
    out->first_run[pages] = out->runs;
    return unit == out->units;
}

/* Where run `run`'s units end: at the next one's, or at the next page's own. */
static size_t packet_run_end(const packet_layout *at, size_t run)
{
    size_t page = 0;
    while (at->first_run[page + 1] <= run)
    {
        ++page;
    }
    return run + 1 < at->first_run[page + 1] ? at->run[run + 1] : at->page[page + 1];
}

/* How many bytes the units of a run and its lines are. */
static size_t packet_run_bytes(const packet_layout *at, const size_t *end, size_t run)
{
    return end[packet_run_end(at, run) + 1] - end[at->run[run] + 1];
}

/* Whether both indexes hold the publication of this flat packet, which is the packet of no other.
 */
static bool holds_records(const litryn_native_inspection *v, const litryn_native_edit *e,
                          const litryn_vector *flat)
{
    litryn_vector out = {0};
    CHECK(litryn_native_inspection_encode(litryn_allocator_system(), v, e, 16000000, &out) ==
          LITRYN_OK);
    const bool same = out.length == flat->length && !memcmp(out.data, flat->data, flat->length);
    litryn_vector_destroy(&out);
    return same;
}

/* The page unit `unit` belongs to. */
static size_t packet_unit_page(const packet_layout *at, size_t unit)
{
    size_t page = 0;
    while (at->page[page + 1] <= unit)
    {
        ++page;
    }
    return page;
}

/* The writer gives the packet's head and any unit of its pages, in whatever order these are asked
 * for: the very bytes the whole packet has there, and a page's runs and lines as long as the page
 * says them. What the packet does not have refuses. Its records have no numbers of a session, so no
 * page has a name. */
static bool written_unit_checks(const litryn_native_scene_view *view, const litryn_vector *wire,
                                const litryn_vector *ends, const packet_layout *at)
{
    const unsigned char *whole = wire->data;
    const size_t *end = ends->data;
    litryn_packet_writer *w = NULL;
    CHECK(litryn_packet_writer_open(litryn_allocator_system(), view->inspection, view->interaction,
                                    16000000, NULL, &w) == LITRYN_OK);
    const litryn_packet_writing packet = litryn_packet_writer_get(w);
    CHECK(packet.length == wire->length && packet.pages == at->pages &&
          end[0] == LITRYN_NATIVE_PACKET_HEAD && end[1] == end[0] + packet.texts &&
          !memcmp(packet.head, whole, end[1]) && !packet.name_ends[at->pages - 1]);
    const unsigned char *bytes = NULL;
    size_t length = 0;
    size_t page = 0;
    size_t unit = 0;
    for (size_t pass = 0; pass < 3; ++pass)
    {
        for (size_t i = 0; i < at->units; ++i)
        {
            /* In order, backwards, and from page to page. */
            unit = pass == 0 ? i : pass == 1 ? at->units - 1 - i : i * 37 % at->units;
            page = packet_unit_page(at, unit);
            CHECK(litryn_packet_writer_unit(w, page, unit - at->page[page], &bytes, &length) ==
                      LITRYN_OK &&
                  length == end[unit + 2] - end[unit + 1] &&
                  (!length || !memcmp(bytes, whole + end[unit + 1], length)));
        }
    }
    litryn_packet_page shown;
    for (page = at->pages; page-- > 0;)
    {
        const size_t first = at->first_run[page];
        unit = at->page[page];
        CHECK(litryn_packet_writer_page(w, page, &shown) == LITRYN_OK &&
              shown.run_count == at->first_run[page + 1] - first &&
              1 + shown.run_count + shown.line_count == at->page[page + 1] - unit &&
              shown.own_length == end[unit + 2] - end[unit + 1] &&
              !memcmp(shown.own, whole + end[unit + 1], shown.own_length));
        size_t line = 0;
        for (size_t k = 0; k < shown.run_count; ++k)
        {
            const litryn_packet_run *run = &shown.runs[k];
            unit = at->run[first + k];
            CHECK(run->first == line && run->count == packet_run_end(at, first + k) - unit - 1 &&
                  run->length == end[unit + 2] - end[unit + 1] && !run->word_length);
            for (; line < run->first + run->count; ++line)
            {
                ++unit;
                CHECK(shown.lines[line].length == end[unit + 2] - end[unit + 1]);
            }
        }
        CHECK(line == shown.line_count &&
              litryn_packet_writer_unit(w, page, 1 + shown.run_count + line, &bytes, &length) ==
                  LITRYN_ERROR_INVALID_ARGUMENT);
    }
    CHECK(litryn_packet_writer_page(w, at->pages, &shown) == LITRYN_ERROR_INVALID_ARGUMENT &&
          litryn_packet_writer_unit(w, at->pages, 0, &bytes, &length) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_packet_writer_close(w);
    return true;
}

/* Each allocation refused in turn: the packet whole leaves its outputs as they were, and a writer
 * that could not read a page gives its units when they are asked for again. How many allocations
 * there are; zero after a fault. */
static size_t packet_allocation_sites(const litryn_native_scene_view *view,
                                      const litryn_vector *wire, const litryn_vector *ends,
                                      const packet_layout *at)
{
    test_allocator_state memory = {0};
    const litryn_allocator a = test_allocator_make(&memory);
    const size_t *end = ends->data;
    size_t sites = 0;
    for (size_t fail = 1;; ++fail, ++sites)
    {
        litryn_vector out = {.data = &memory};
        litryn_vector out_ends = {.data = &memory};
        memory.fail_on_attempt = memory.attempts + fail;
        const litryn_result r = litryn_native_inspection_segments(
            a, view->inspection, view->interaction, 16000000, &out, &out_ends);
        memory.fail_on_attempt = 0;
        if (r == LITRYN_OK)
        {
            CHECK(out.length == wire->length && !memcmp(out.data, wire->data, out.length) &&
                  out_ends.length == ends->length &&
                  !memcmp(out_ends.data, end, ends->length * sizeof(*end)));
            litryn_vector_destroy(&out);
            litryn_vector_destroy(&out_ends);
            break;
        }
        CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY && out.data == &memory && out_ends.data == &memory &&
              !memory.live_count);
    }
    for (size_t page = 0; page < at->pages; ++page)
    {
        const size_t unit = at->page[page + 1] - 1; /* Its last line's. */
        const size_t before = sites;
        bool refused = true;
        for (size_t fail = 1; refused; ++fail)
        {
            litryn_packet_writer *w = NULL;
            CHECK(litryn_packet_writer_open(a, view->inspection, view->interaction, 16000000, NULL,
                                            &w) == LITRYN_OK);
            const unsigned char *bytes = NULL;
            size_t length = 0;
            memory.fail_on_attempt = memory.attempts + fail;
            const litryn_result r =
                litryn_packet_writer_unit(w, page, unit - at->page[page], &bytes, &length);
            memory.fail_on_attempt = 0;
            refused = r != LITRYN_OK;
            sites += refused;
            CHECK(!refused || r == LITRYN_ERROR_OUT_OF_MEMORY);
            CHECK(litryn_packet_writer_unit(w, page, unit - at->page[page], &bytes, &length) ==
                      LITRYN_OK &&
                  length == end[unit + 2] - end[unit + 1] &&
                  !memcmp(bytes, (const unsigned char *)wire->data + end[unit + 1], length));
            litryn_packet_writer_close(w);
            CHECK(!memory.live_count);
        }
        CHECK(sites > before);
    }
    CHECK(!memory.metadata_error);
    return sites;
}

/* The packet of a publication of several texts and pages, read whole, holds the publication's very
 * records, and encodes as the very same packet again. Bytes that are no packet's refuse, or are
 * read as records that pass every check. */
static bool packet_segment_checks(const litryn_native_scene *scene)
{
    static const litryn_inspection_limits limits = {SIZE_MAX, SIZE_MAX, 1000, 8000000, 1000,
                                                    SIZE_MAX, true,     true, 0};
    litryn_native_scene_view view;
    litryn_inspection_view shown;
    litryn_inspection_work work;
    CHECK(litryn_native_scene_get(scene, &view) == LITRYN_OK &&
          litryn_native_inspection_get(view.inspection, &shown, &work) == LITRYN_OK);
    const litryn_allocator system = litryn_allocator_system();
    const size_t pages = shown.pages;
    litryn_vector flat = {0}, wire = {0}, ends = {0};
    CHECK(litryn_native_inspection_encode(system, view.inspection, view.interaction, 16000000,
                                          &flat) == LITRYN_OK);
    CHECK(pages >= 2);
    CHECK(litryn_native_inspection_segments(system, view.inspection, view.interaction, 16000000,
                                            &wire, &ends) == LITRYN_OK);
    const size_t *unit = ends.data;
    packet_layout at;
    CHECK(packet_layout_of(&wire, &ends, pages, &at) && shown.rows &&
          at.runs == shown.rows->run_count && at.units == pages + at.runs + shown.lines &&
          unit[ends.length - 1] == wire.length);
    CHECK(litryn_native_inspection_is_segmented(wire.data, wire.length) &&
          !litryn_native_inspection_is_segmented(flat.data, flat.length));
    litryn_native_inspection *v = NULL;
    litryn_native_edit *e = NULL;
    litryn_packet_runs *k = NULL;
    CHECK(litryn_native_inspection_read(system, wire.data, wire.length, NULL, NULL, 0, 16000000,
                                        limits, &v, &e, &k) == LITRYN_OK &&
          holds_records(v, e, &flat));
    litryn_vector again = {0}, again_ends = {0};
    CHECK(litryn_native_inspection_segments(system, v, e, 16000000, &again, &again_ends) ==
              LITRYN_OK &&
          again.length == wire.length && !memcmp(again.data, wire.data, wire.length) &&
          again_ends.length == ends.length &&
          !memcmp(again_ends.data, ends.data, ends.length * sizeof(size_t)));
    litryn_vector_destroy(&again);
    litryn_vector_destroy(&again_ends);
    litryn_native_inspection_destroy(v);
    litryn_native_edit_destroy(e);
    litryn_packet_runs_destroy(k);
    v = (litryn_native_inspection *)&flat;
    e = (litryn_native_edit *)&flat;
    k = (litryn_packet_runs *)&flat;
#define REFUSED(length) \
    (litryn_native_inspection_read(system, wire.data, length, NULL, NULL, 0, 16000000, limits, &v, \
                                   &e, &k) != LITRYN_OK && \
     (void *)v == &flat && (void *)e == &flat && (void *)k == &flat)
    /* A run's numbers are its text's last ones and a difference: one that leads out of the
     * publication refuses, whichever way it wraps. */
    for (size_t i = 0; i < pages; ++i)
    {
        /* Their entries are the last of the page's own unit. */
        const size_t count = at.first_run[i + 1] - at.first_run[i];
        unsigned char *run = (unsigned char *)wire.data + unit[at.page[i] + 2] - count * PAGE_RUN;
        for (size_t n = 0; n < count; ++n, run += PAGE_RUN)
        {
            for (size_t field = RUN_NUMBERS; field < PAGE_RUN - 8; field += 8)
            {
                unsigned char saved[8];
                memcpy(saved, run + field, 8);
                for (unsigned trial = 0; trial < 3; ++trial)
                {
                    static const unsigned char last[3] = {0x80, 0x7f, 0x40};
                    memset(run + field, trial == 1 ? 0xff : 0, 7);
                    run[field + 7] = last[trial];
                    CHECK(REFUSED(wire.length));
                }
                memcpy(run + field, saved, 8);
            }
        }
    }
    CHECK(at.runs > pages);
    CHECK(written_unit_checks(&view, &wire, &ends, &at));
    const size_t sites = packet_allocation_sites(&view, &wire, &ends, &at);
    CHECK(sites);
    litryn_vector small = {.data = &flat}, small_ends = {.data = &flat};
    CHECK(litryn_native_inspection_segments(system, view.inspection, view.interaction,
                                            flat.length - 1, &small,
                                            &small_ends) == LITRYN_ERROR_LIMIT &&
          small.data == &flat && small_ends.data == &flat);
    for (size_t n = 0; n < wire.length; n += 1 + n / 8)
    {
        CHECK(REFUSED(n));
    }
    unsigned char *bytes = wire.data;
    size_t refused = 0, accepted = 0;
    for (size_t b = 8; b < wire.length; b += 1 + b / 32)
    {
        const unsigned char saved = bytes[b];
        bytes[b] = (unsigned char)(saved ^ 0xa5u);
        if (litryn_native_inspection_read(system, wire.data, wire.length, NULL, NULL, 0, 16000000,
                                          limits, &v, &e, &k) == LITRYN_OK)
        {
            litryn_native_inspection_destroy(v);
            litryn_native_edit_destroy(e);
            litryn_packet_runs_destroy(k);
            v = (litryn_native_inspection *)&flat;
            e = (litryn_native_edit *)&flat;
            k = (litryn_packet_runs *)&flat;
            ++accepted;
        }
        else
        {
            CHECK((void *)v == &flat && (void *)e == &flat && (void *)k == &flat);
            ++refused;
        }
        bytes[b] = saved;
    }
#undef REFUSED
    CHECK(refused > 0 && accepted > 0);
    printf("packet pages: %zu units of %zu runs read as they were written, %zu allocation sites, "
           "%zu/%zu mutations refused\n",
           ends.length, at.runs, sites, refused, refused + accepted);
    litryn_vector_destroy(&flat);
    litryn_vector_destroy(&wire);
    litryn_vector_destroy(&ends);
    return true;
}

/* The packet without the units of the runs taken from another publication, as a reader is given it:
 * its length. */
static size_t packet_left_out(const litryn_vector *wire, const litryn_vector *ends,
                              const packet_layout *at, const size_t *taken, unsigned char *part)
{
    const unsigned char *whole = wire->data;
    const size_t *end = ends->data;
    size_t length = 0;
    size_t from = 0;
    for (size_t run = 0; run <= at->runs; ++run)
    {
        if (run < at->runs && taken[run] == SIZE_MAX)
        {
            continue;
        }
        const size_t to = run < at->runs ? end[at->run[run] + 1] : wire->length;
        memcpy(part + length, whole + from, to - from);
        length += to - from;
        from = run < at->runs ? end[packet_run_end(at, run) + 1] : to;
    }
    return length;
}

/* A publication packet read with any of its runs taken from the publication read before holds
 * exactly the records of the complete packet, and so does one read from that in turn. Runs the base
 * does not have, and short bytes, refuse and leave every output, as does a failed allocation. */
static bool taken_run_checks(const litryn_native_scene *scene)
{
    litryn_native_scene_view view;
    CHECK(litryn_native_scene_get(scene, &view) == LITRYN_OK);
    const litryn_allocator system = litryn_allocator_system();
    const litryn_inspection_limits lim = {SIZE_MAX, SIZE_MAX, 1000, 8000000, 1000,
                                          SIZE_MAX, true,     true, 0};
    litryn_vector flat = {0}, wire = {0}, ends = {0};
    CHECK(litryn_native_inspection_encode(system, view.inspection, view.interaction, 16000000,
                                          &flat) == LITRYN_OK);
    CHECK(litryn_native_inspection_segments(system, view.inspection, view.interaction, 16000000,
                                            &wire, &ends) == LITRYN_OK);
    const size_t *end = ends.data;
    litryn_inspection_view iv;
    litryn_inspection_work iw;
    CHECK(litryn_native_inspection_get(view.inspection, &iv, &iw) == LITRYN_OK);
    packet_layout at;
    CHECK(packet_layout_of(&wire, &ends, iv.pages, &at) && at.runs >= 2);
    const size_t runs = at.runs;
    size_t taken[257];
    litryn_native_inspection *held = NULL;
    litryn_native_edit *held_edit = NULL;
    litryn_packet_runs *held_runs = NULL;
    CHECK(litryn_native_inspection_read(system, wire.data, wire.length, NULL, NULL, 0, 16000000,
                                        lim, &held, &held_edit, &held_runs) == LITRYN_OK &&
          holds_records(held, held_edit, &flat));
    const litryn_packet_base base = {held, held_edit, held_runs};
    litryn_native_inspection *v = NULL;
    litryn_native_edit *e = NULL;
    litryn_packet_runs *k = NULL;
    unsigned char *part = NULL;
    size_t length = 0;
    CHECK(litryn_allocate(system, wire.length, 1, (void **)&part) == LITRYN_OK);
    /* Of each eight runs that follow one another, those of the mask's bits. */
#define TAKE(mask) \
    do \
    { \
        for (size_t m_i = 0; m_i < runs; ++m_i) \
        { \
            taken[m_i] = ((mask) >> (m_i % 8) & 1u) ? m_i : SIZE_MAX; \
        } \
        length = packet_left_out(&wire, &ends, &at, taken, part); \
    } while (0)
    size_t loads = 0;
    for (unsigned mask = 0; mask < 256; mask += mask < 9 || mask > 249 ? 1u : 6u)
    {
        TAKE(mask);
        CHECK(litryn_native_inspection_read(system, part, length, &base, taken, runs, 16000000, lim,
                                            &v, &e, &k) == LITRYN_OK &&
              holds_records(v, e, &flat));
        /* Prepared, it answers every move, word move and point as the complete one does: its
         * deferred indexes are built from chunks taken from the base. */
        if (mask % 5 == 1 || mask == 255)
        {
            CHECK(litryn_native_edit_prepare(held_edit, true, true) == LITRYN_OK &&
                  litryn_native_edit_prepare(e, true, true) == LITRYN_OK &&
                  prepared_answers(held_edit, e, view.identity) == 0);
        }
        const litryn_packet_base next = {v, e, k};
        litryn_native_inspection *v2 = NULL;
        litryn_native_edit *e2 = NULL;
        litryn_packet_runs *k2 = NULL;
        TAKE(~mask);
        CHECK(litryn_native_inspection_read(system, part, length, &next, taken, runs, 16000000, lim,
                                            &v2, &e2, &k2) == LITRYN_OK &&
              holds_records(v2, e2, &flat));
        litryn_native_inspection_destroy(v);
        litryn_native_edit_destroy(e);
        litryn_packet_runs_destroy(k);
        /* What was taken is shared: the base may go first. */
        CHECK(holds_records(v2, e2, &flat));
        litryn_native_inspection_destroy(v2);
        litryn_native_edit_destroy(e2);
        litryn_packet_runs_destroy(k2);
        ++loads;
    }
    /* Asked for the indexes a user's action reads, it has them as if prepared. */
    litryn_inspection_limits eager = lim;
    eager.deferred = eager.without_hits = false;
    TAKE(2u);
    CHECK(litryn_native_inspection_read(system, part, length, &base, taken, runs, 16000000, eager,
                                        &v, &e, &k) == LITRYN_OK &&
          holds_records(v, e, &flat) && prepared_answers(held_edit, e, view.identity) == 0);
    litryn_native_inspection_destroy(v);
    litryn_native_edit_destroy(e);
    litryn_packet_runs_destroy(k);
    v = (litryn_native_inspection *)&flat;
    e = (litryn_native_edit *)&flat;
    k = (litryn_packet_runs *)&flat;
#define REFUSED(from, given, count, size) \
    (litryn_native_inspection_read(system, part, size, from, given, count, 16000000, lim, &v, &e, \
                                   &k) != LITRYN_OK && \
     (void *)v == &flat && (void *)e == &flat && (void *)k == &flat)
    /* The first run of this text starts on the second page. Its first
     * logical place is counted from zero. SIZE_MAX is never a place,
     * whether this run's own units are read or kept from the base. */
    CHECK(iv.pages >= 2 && at.first_run[2] > at.first_run[1]);
    const size_t count = at.first_run[2] - at.first_run[1];
    unsigned char *place =
        (unsigned char *)wire.data + end[at.page[1] + 2] - count * PAGE_RUN + PAGE_RUN - 8;
    unsigned char saved[8];
    memcpy(saved, place, 8);
    memset(place, 0xff, 8);
    TAKE(0u);
    CHECK(REFUSED(NULL, NULL, 0, length));
    TAKE(255u);
    CHECK(REFUSED(&base, taken, runs, length));
    memcpy(place, saved, 8);
    TAKE(1u);
    CHECK(REFUSED(NULL, taken, runs, length) && REFUSED(NULL, NULL, 0, length) &&
          REFUSED(&base, NULL, 0, length) && REFUSED(&base, taken, runs - 1, length) &&
          REFUSED(&base, taken, runs + 1, length) && REFUSED(&base, taken, runs, length - 1));
    taken[0] = runs; /* No such run. */
    CHECK(REFUSED(&base, taken, runs, length));
    /* Another run than the one whose units these are: other counts than the packet's. */
    size_t others = 0;
    for (size_t j = 1; j < runs; ++j)
    {
        taken[0] = j;
        if (packet_run_bytes(&at, end, j) != packet_run_bytes(&at, end, 0))
        {
            CHECK(REFUSED(&base, taken, runs, length));
            ++others;
        }
    }
    CHECK(others);
    TAKE(0u);
    for (size_t cut = end[1]; cut < length; cut += (length - end[1]) / 7 + 1)
    {
        CHECK(REFUSED(&base, taken, runs, cut));
    }
#undef REFUSED
    /* Every allocation refused in turn, every other run taken. */
    size_t sites = 0;
    TAKE(0x55u);
    for (size_t fail = 1;; ++fail)
    {
        test_allocator_state m = {.fail_on_attempt = fail};
        const litryn_result r = litryn_native_inspection_read(
            test_allocator_make(&m), part, length, &base, taken, runs, 16000000, lim, &v, &e, &k);
        if (r == LITRYN_OK)
        {
            litryn_native_inspection_destroy(v);
            litryn_native_edit_destroy(e);
            litryn_packet_runs_destroy(k);
            CHECK(!m.live_count && !m.metadata_error);
            break;
        }
        CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY && (void *)v == &flat && (void *)e == &flat &&
              (void *)k == &flat && !m.live_count && !m.metadata_error);
        ++sites;
    }
#undef TAKE
    litryn_deallocate(system, part, wire.length, 1);
    litryn_native_inspection_destroy(held);
    litryn_native_edit_destroy(held_edit);
    litryn_packet_runs_destroy(held_runs);
    litryn_vector_destroy(&flat);
    litryn_vector_destroy(&wire);
    litryn_vector_destroy(&ends);
    printf("taken runs: %zu loads and one more from each hold the complete packet's records, %zu "
           "allocation sites\n",
           loads, sites);
    return true;
}
#endif
