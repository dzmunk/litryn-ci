/* The publication packet's pages, encoded and read (OUTPUT "Publication packet (version 20)"). */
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
    PAGE_RUN = 68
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
            unit += 1 + page_field(page, entries + k * PAGE_RUN + 8);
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

/* Which units a caller has, in one way of several: none, every one, every other one, all of every
 * other page, all pages' own and all others. */
#define HELD_WAYS 7u

static void units_held(const packet_layout *at, const size_t *end, unsigned way, size_t *held)
{
    size_t page = 0;
    for (size_t k = 0; k < at->units; ++k)
    {
        page += k == at->page[page + 1];
        const bool own = k == at->page[page];
        const bool has[HELD_WAYS] = {false, true, k % 2 == 0, k % 2 == 1, page % 2 == 0, own, !own};
        held[k] = has[way] ? end[k + 2] - end[k + 1] : SIZE_MAX;
    }
}

/* A packet without some of its units, encoded or made again: every offset, those of units left out
 * too, is the whole packet's, and so is every byte of the others; the first two units are there
 * only when it is encoded. */
static bool held_unit_checks(const litryn_native_scene_view *view, const litryn_vector *wire,
                             const litryn_vector *ends, const packet_layout *at)
{
    const litryn_allocator system = litryn_allocator_system();
    const unsigned char *whole = wire->data;
    const size_t *end = ends->data;
    size_t units[512];
    bool written[64];
    CHECK(at->units <= 512);
    litryn_packet_held held = {.units = units, .count = at->units};
    litryn_packet_report report = {.written = written};
    for (unsigned way = 0; way < HELD_WAYS; ++way)
    {
        units_held(at, end, way, units);
        for (unsigned again = 0; again < 2; ++again)
        {
            litryn_vector bytes = {0};
            litryn_vector offsets = {0};
            CHECK((again ? litryn_native_inspection_restore_units(system, view->inspection,
                                                                  view->interaction, &held,
                                                                  16000000, &bytes, &offsets)
                         : litryn_native_inspection_segments(
                               system, view->inspection, view->interaction, &held, 16000000, &bytes,
                               &offsets, &report)) == LITRYN_OK);
            CHECK(offsets.length == ends->length &&
                  !memcmp(offsets.data, end, offsets.length * sizeof(*end)));
            const unsigned char *some = bytes.data;
            size_t used = again ? 0 : end[1];
            CHECK(used <= bytes.length && (!used || !memcmp(some, whole, used)));
            for (size_t k = 0; k < at->units; ++k)
            {
                const size_t length = units[k] == SIZE_MAX ? end[k + 2] - end[k + 1] : 0;
                CHECK(length <= bytes.length - used &&
                      (!length || !memcmp(some + used, whole + end[k + 1], length)));
                used += length;
            }
            CHECK(used == bytes.length);
            for (size_t i = 0; !again && i < at->pages; ++i)
            {
                CHECK(written[i] == (units[at->page[i]] == SIZE_MAX));
            }
            litryn_vector_destroy(&bytes);
            litryn_vector_destroy(&offsets);
        }
    }
    /* Other units than the packet's refuse: too many, or one of another length. */
    litryn_vector bytes = {.data = units};
    litryn_vector offsets = {.data = units};
#define REFUSED(of, cap, result) \
    (litryn_native_inspection_restore_units(system, view->inspection, view->interaction, of, cap, \
                                            &bytes, &offsets) == (result) && \
     bytes.data == units && offsets.data == units)
    CHECK(REFUSED(NULL, wire->length - 1, LITRYN_ERROR_LIMIT));
    ++held.count;
    CHECK(REFUSED(&held, 16000000, LITRYN_ERROR_INVALID_ARGUMENT));
    --held.count;
    units_held(at, end, 1, units);
    const size_t first[3] = {at->page[0], at->run[0], at->run[0] + 1};
    for (size_t k = 0; k < 3; ++k)
    {
        ++units[first[k]];
        CHECK(REFUSED(&held, 16000000, LITRYN_ERROR_INVALID_ARGUMENT));
        --units[first[k]];
    }
#undef REFUSED
    return true;
}

/* A page's own unit that the caller says it has is in the bytes after all when it is another than
 * its own, or not at hand; the units of the page's runs and lines are left out whatever it is. */
static bool own_unit_checks(const litryn_native_scene_view *view, const litryn_vector *wire,
                            const litryn_vector *ends, const packet_layout *at)
{
    enum
    {
        THE_SAME,
        OTHERWISE,
        NOT_AT_HAND,
        GIVEN
    };

    const litryn_allocator system = litryn_allocator_system();
    const unsigned char *whole = wire->data;
    const size_t *end = ends->data;
    size_t units[512];
    litryn_packet_bytes pages[64];
    unsigned char other[4096];
    bool written[64];
    const size_t own = end[at->page[1] + 2] - end[at->page[1] + 1];
    CHECK(at->units <= 512 && at->pages >= 2 && own <= sizeof(other));
    units_held(at, end, 1, units);
    for (size_t i = 0; i < at->pages; ++i)
    {
        pages[i] = (litryn_packet_bytes){whole + end[at->page[i] + 1],
                                         end[at->page[i] + 2] - end[at->page[i] + 1]};
    }
    memcpy(other, pages[1].data, own);
    other[own - 1] ^= 1u;
    const litryn_packet_held held = {units, at->units, pages};
    litryn_packet_report report = {.written = written};
    for (unsigned given = 0; given < GIVEN; ++given)
    {
        litryn_vector bytes = {0};
        litryn_vector offsets = {0};
        pages[1].data = given == THE_SAME    ? whole + end[at->page[1] + 1]
                        : given == OTHERWISE ? other
                                             : NULL;
        CHECK(litryn_native_inspection_segments(system, view->inspection, view->interaction, &held,
                                                16000000, &bytes, &offsets, &report) == LITRYN_OK &&
              !written[0] && written[1] == (given != THE_SAME));
        CHECK(bytes.length == end[1] + (written[1] ? own : 0) &&
              !memcmp((const unsigned char *)bytes.data + end[1], whole + end[at->page[1] + 1],
                      bytes.length - end[1]));
        litryn_vector_destroy(&bytes);
        litryn_vector_destroy(&offsets);
    }
    return true;
}

/* Both encodings refuse every failed allocation, whichever units are held, and then leave their
 * outputs as they were: how many there are, zero after a fault. */
static size_t packet_allocation_sites(const litryn_native_scene_view *view,
                                      const litryn_vector *ends, const packet_layout *at)
{
    test_allocator_state memory = {0};
    size_t units[512];
    size_t sites = 0;
    CHECK(at->units <= 512);
    for (unsigned way = 0; way < 2 * HELD_WAYS; ++way)
    {
        units_held(at, ends->data, way / 2, units);
        const litryn_packet_held held = {.units = units, .count = at->units};
        const size_t before = sites;
        for (size_t i = 1;; ++i)
        {
            litryn_vector sentinel = {.data = &memory};
            litryn_vector sentinel_ends = {.data = &memory};
            memory.fail_on_attempt = memory.attempts + i;
            const litryn_allocator failing = test_allocator_make(&memory);
            const litryn_result r =
                way % 2 ? litryn_native_inspection_restore_units(failing, view->inspection,
                                                                 view->interaction, &held, 16000000,
                                                                 &sentinel, &sentinel_ends)
                        : litryn_native_inspection_segments(failing, view->inspection,
                                                            view->interaction, &held, 16000000,
                                                            &sentinel, &sentinel_ends, NULL);
            memory.fail_on_attempt = 0;
            if (r == LITRYN_OK)
            {
                litryn_vector_destroy(&sentinel);
                litryn_vector_destroy(&sentinel_ends);
                break;
            }
            CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY && sentinel.data == &memory &&
                  sentinel_ends.data == &memory && !memory.live_count);
            ++sites;
        }
        CHECK(sites > before && !memory.live_count && !memory.metadata_error);
    }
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
    CHECK(litryn_native_inspection_segments(system, view.inspection, view.interaction, NULL,
                                            16000000, &wire, &ends, NULL) == LITRYN_OK);
    const size_t *unit = ends.data;
    packet_layout at;
    CHECK(packet_layout_of(&wire, &ends, pages, &at) && shown.rows &&
          at.runs == shown.rows->run_count && at.units == pages + at.runs + shown.lines &&
          unit[ends.length - 1] == wire.length);
    for (size_t i = 0; i <= pages; ++i)
    {
        CHECK(litryn_packet_page_unit(shown.rows, i) == at.page[i]);
    }
    CHECK(litryn_native_inspection_is_segmented(wire.data, wire.length) &&
          !litryn_native_inspection_is_segmented(flat.data, flat.length));
    litryn_native_inspection *v = NULL;
    litryn_native_edit *e = NULL;
    litryn_packet_runs *k = NULL;
    CHECK(litryn_native_inspection_read(system, wire.data, wire.length, NULL, NULL, 0, 16000000,
                                        limits, &v, &e, &k) == LITRYN_OK &&
          holds_records(v, e, &flat));
    litryn_vector again = {0}, again_ends = {0};
    CHECK(litryn_native_inspection_segments(system, v, e, NULL, 16000000, &again, &again_ends,
                                            NULL) == LITRYN_OK &&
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
            for (size_t field = 12; field < PAGE_RUN - 8; field += 8)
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
    CHECK(held_unit_checks(&view, &wire, &ends, &at));
    CHECK(own_unit_checks(&view, &wire, &ends, &at));
    const size_t sites = packet_allocation_sites(&view, &ends, &at);
    CHECK(sites);
    litryn_vector small = {.data = &flat}, small_ends = {.data = &flat};
    CHECK(litryn_native_inspection_segments(system, view.inspection, view.interaction, NULL,
                                            flat.length - 1, &small, &small_ends,
                                            NULL) == LITRYN_ERROR_LIMIT &&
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
    CHECK(litryn_native_inspection_segments(system, view.inspection, view.interaction, NULL,
                                            16000000, &wire, &ends, NULL) == LITRYN_OK);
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
