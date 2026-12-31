/* The pages of the publication packet, each made of the units the pages before it had
 * (page_packet.h). */
#include "page_packet.h"
#include <string.h>

#define TRY(x) \
    do \
    { \
        const litryn_result status_ = (x); \
        if (status_ != LITRYN_OK) \
        { \
            return status_; \
        } \
    } while (0)
#define REQUIRE(test) \
    do \
    { \
        if (!(test)) \
        { \
            return LITRYN_ERROR_INVALID_ARGUMENT; \
        } \
    } while (0)

/* The kind of an entry that stands for a unit of the packet. */
#define PACKET_ENTRY 2u

/* A page's lines are found by the numbers their records have, so many of these together: those of
 * one chunk follow one another. */
#define LINES_A_KEY 64u

/* A run that has a word, its bytes in the page's name, and the entry of its unit, which those of
 * its lines follow. */
typedef struct packet_run
{
    size_t word, length, entry;
} packet_run;

/* A line that has a name, and the entry of its unit. */
typedef struct packet_line
{
    litryn_u64 name[2];
    size_t entry;
} packet_line;

/* The packet's page. */
typedef struct packet_page
{
    litryn_page_part part;
    size_t bytes;
    packet_run *runs;
    packet_line *lines;
    size_t run_count, line_count;
    size_t made; /* How many of its units no page before had, until its packet has counted them. */
} packet_page;

/* A page's pages before it: where the last run or line found stands. */
typedef struct packet_place
{
    const packet_page *page;
    size_t at;
} packet_place;

/* The pages being made, one after another. */
typedef struct making
{
    const litryn_page_packet_request *request;
    litryn_packet_writing packet;
    /* Of the page being made: its entries, those of units it makes without one yet, whose bytes
     * follow one another; its runs, its lines and what it is found by. */
    litryn_vector entries, runs, lines, keys;
    size_t made, length;
    litryn_vector bytes; /* Under verify, those units'. */
} making;

static litryn_u64 word_key(const unsigned char *word, size_t length)
{
    return litryn_section_bytes_hash(length, word, length);
}

static litryn_u64 line_key(const litryn_u64 name[2])
{
    return litryn_section_hash_mix(0, (name[0] ? name[0] : name[1]) / LINES_A_KEY);
}

static void page_release(litryn_page_part *part)
{
    packet_page *p = (packet_page *)part;
    litryn_deallocate(part->allocator, p, p->bytes, _Alignof(packet_page));
}

static litryn_result page_create(litryn_allocator a, const making *m, packet_page **out)
{
    size_t bytes = sizeof(packet_page);
    const size_t runs = bytes;
    bytes += m->runs.length * sizeof(packet_run);
    const size_t lines = bytes;
    bytes += m->lines.length * sizeof(packet_line);
    const size_t keys = bytes;
    bytes += m->keys.length * sizeof(litryn_u64);
    unsigned char *base = NULL;
    TRY(litryn_allocate(a, bytes, _Alignof(packet_page), (void **)&base));
    packet_page *p = (packet_page *)(void *)base;
    *p = (packet_page){.part = {.allocator = a,
                                .references = 1,
                                .release = page_release,
                                .keys = (const litryn_u64 *)(const void *)(base + keys),
                                .key_count = m->keys.length},
                       .bytes = bytes,
                       .runs = (packet_run *)(void *)(base + runs),
                       .lines = (packet_line *)(void *)(base + lines),
                       .run_count = m->runs.length,
                       .line_count = m->lines.length,
                       .made = m->made};
    if (p->run_count)
    {
        memcpy(p->runs, m->runs.data, p->run_count * sizeof(*p->runs));
    }
    if (p->line_count)
    {
        memcpy(p->lines, m->lines.data, p->line_count * sizeof(*p->lines));
    }
    if (p->part.key_count)
    {
        memcpy(base + keys, m->keys.data, p->part.key_count * sizeof(litryn_u64));
    }
    *out = p;
    return LITRYN_OK;
}

/* A run of a word or a line of a name, one of the two, on the pages before. */
typedef struct packet_search
{
    const litryn_packet_run *run;
    const litryn_packet_line *line;
    packet_place found;
} packet_search;

/* Whether the page has it, looked for from place `from` on. */
static bool search_page(packet_search *s, const packet_page *p, size_t from)
{
    const size_t count = s->run ? p->run_count : p->line_count;
    for (size_t n = 0; n < count; ++n)
    {
        const size_t k = from < count - n ? from + n : from + n - count;
        const bool is =
            s->run ? p->runs[k].length == s->run->word_length &&
                         !memcmp(p->part.name + p->runs[k].word, s->run->word, s->run->word_length)
                   : p->lines[k].name[0] == s->line->name[0] &&
                         p->lines[k].name[1] == s->line->name[1];
        if (is)
        {
            s->found = (packet_place){p, k};
            return true;
        }
    }
    return false;
}

static bool search_accept(void *user, size_t page, const void *record)
{
    (void)page;
    return search_page(user, record, 0);
}

/* The entry it has on a page before, the page's segment in *of, or SIZE_MAX: on those where the
 * last ones were found, else wherever the last packets have it. */
static size_t search(const litryn_page_packet_request *r, packet_place last[2], packet_search *s,
                     const litryn_section_segment **of)
{
    bool found = false;
    for (size_t k = 0; !found && k < 2; ++k)
    {
        found = last[k].page && search_page(s, last[k].page, last[k].at);
        if (found)
        {
            last[k].at = s->found.at + 1;
        }
    }
    const litryn_page_packet *const packets[] = {r->last, r->earlier};
    const litryn_u64 key =
        s->run ? word_key(s->run->word, s->run->word_length) : line_key(s->line->name);
    for (size_t k = 0; !found && k < 2; ++k)
    {
        found = packets[k] && litryn_driver_sequence_lookup(packets[k]->pages.sequence, key, 0,
                                                            search_accept, s) != SIZE_MAX;
        if (found)
        {
            last[1] = (packet_place){s->found.page, s->found.at + 1};
        }
    }
    if (!found)
    {
        return SIZE_MAX;
    }
    const packet_page *p = s->found.page;
    *of = p->part.segment;
    return s->run ? p->runs[s->found.at].entry : p->lines[s->found.at].entry;
}

/* The page's next unit, `length` bytes: what entry `at` of segment `of` stands for, or with no
 * segment one the page makes. */
static litryn_result unit_put(making *m, size_t page, size_t length,
                              const litryn_section_segment *of, size_t at)
{
    const unsigned char *bytes = NULL;
    if (m->request->verify && length)
    {
        size_t made;
        TRY(litryn_packet_writer_unit(m->request->writer, page, m->entries.length, &bytes, &made));
        REQUIRE(made == length);
    }
    litryn_section_entry e = {.length = length, .kind = PACKET_ENTRY};
    if (of && length)
    {
        e = of->entries[at];
        REQUIRE(e.unit && e.length == length);
        const unsigned char *held = litryn_section_entry_bytes(of, at);
        REQUIRE(!bytes || (held && !memcmp(held, bytes, length)));
    }
    else if (length)
    {
        e.offset = m->length;
        m->length += length;
        ++m->made;
        TRY(bytes ? litryn_vector_append(&m->bytes, bytes, length) : LITRYN_OK);
    }
    return litryn_vector_push(&m->entries, &e, sizeof(e));
}

static litryn_result key_put(making *m, litryn_u64 key)
{
    const litryn_u64 *keys = m->keys.data;
    size_t of = m->keys.length;
    while (of && keys[of - 1] != key)
    {
        --of;
    }
    return of ? LITRYN_OK : litryn_vector_push(&m->keys, &key, sizeof(key));
}

/* A line of the page, whose unit is the next. */
static litryn_result line_put(making *m, const litryn_packet_line *line)
{
    if (!line->named || !line->length)
    {
        return LITRYN_OK;
    }
    const packet_line has = {{line->name[0], line->name[1]}, m->entries.length};
    TRY(litryn_vector_push(&m->lines, &has, sizeof(has)));
    return key_put(m, line_key(line->name));
}

/* The page's units, each found on a page before or the page's own: those of a run of a word, and
 * its lines', together. `near` is what stood in the page's place. */
static litryn_result units_put(making *m, size_t page, const packet_page *near,
                               const litryn_packet_page *shown)
{
    const litryn_page_packet_request *r = m->request;
    const size_t name = page ? m->packet.name_ends[page - 1] : 0;
    const bool own = near && near->part.name &&
                     near->part.segment->entries[0].length == shown->own_length &&
                     !memcmp(near->part.name, shown->own, shown->own_length);
    TRY(unit_put(m, page, shown->own_length, own ? near->part.segment : NULL, 0));
    packet_place runs[2] = {{near, 0}, {NULL, 0}};
    packet_place lines[2] = {{near, 0}, {NULL, 0}};
    for (size_t k = 0; k < shown->run_count; ++k)
    {
        const litryn_packet_run *run = &shown->runs[k];
        const litryn_section_segment *whole = NULL;
        size_t at = 0;
        if (run->word_length)
        {
            const packet_run has = {(size_t)(run->word - m->packet.names) - name, run->word_length,
                                    m->entries.length};
            TRY(litryn_vector_push(&m->runs, &has, sizeof(has)));
            TRY(key_put(m, word_key(run->word, run->word_length)));
            packet_search s = {.run = run};
            at = search(r, runs, &s, &whole);
            REQUIRE(!whole || run->count < whole->count - at);
        }
        TRY(unit_put(m, page, run->length, whole, at));
        for (size_t i = 0; i < run->count; ++i)
        {
            const litryn_packet_line *line = &shown->lines[run->first + i];
            const litryn_section_segment *of = whole;
            size_t entry = whole ? at + 1 + i : 0;
            TRY(line_put(m, line));
            if (!whole && line->named && line->length)
            {
                packet_search s = {.line = line};
                entry = search(r, lines, &s, &of);
            }
            TRY(unit_put(m, page, line->length, of, entry));
        }
    }
    return LITRYN_OK;
}

static litryn_result page_make(making *m, size_t page, const packet_page *near,
                               litryn_page_part **out)
{
    const litryn_page_packet_request *r = m->request;
    litryn_packet_page shown;
    TRY(litryn_packet_writer_page(r->writer, page, &shown));
    if (r->counted)
    {
        r->counted->walked += shown.line_count;
    }
    litryn_vector *const lists[] = {&m->entries, &m->runs, &m->lines, &m->keys, &m->bytes};
    for (size_t k = 0; k < sizeof(lists) / sizeof(*lists); ++k)
    {
        litryn_vector_clear(lists[k]);
    }
    m->made = m->length = 0;
    TRY(units_put(m, page, near, &shown));
    packet_page *p = NULL;
    litryn_section_unit *unit = NULL;
    TRY(m->length ? litryn_section_unit_create(r->store, r->verify ? m->bytes.data : NULL,
                                               m->length, &unit)
                  : LITRYN_OK);
    litryn_section_entry *entries = m->entries.data;
    for (size_t k = 0; k < m->entries.length; ++k)
    {
        entries[k].unit = entries[k].unit || !entries[k].length ? entries[k].unit : unit;
    }
    litryn_result s = page_create(r->store, m, &p);
    s = s == LITRYN_OK ? litryn_section_segment_create(r->store, entries, m->entries.length, NULL,
                                                       0, &p->part.segment)
                       : s;
    litryn_section_unit_drop(unit);
    if (s != LITRYN_OK)
    {
        litryn_page_part_drop(p ? &p->part : NULL);
        return s;
    }
    *out = &p->part;
    return LITRYN_OK;
}

static litryn_result pages_make(void *user, const size_t *pages, litryn_page_part *const *near,
                                size_t count, litryn_page_part **out)
{
    for (size_t k = 0; k < count; ++k)
    {
        TRY(page_make(user, pages[k], (const packet_page *)near[k], &out[k]));
    }
    return LITRYN_OK;
}

static bool page_same(const litryn_page_part *a, const litryn_page_part *b)
{
    return litryn_section_segment_same(a->segment, b->segment);
}

/* The packet's first two units: the second, its texts, is the last one's where they are as they
 * were. */
static litryn_result head_make(const litryn_page_packet_request *r, const litryn_packet_writing *w,
                               litryn_section_segment **out)
{
    const unsigned char *texts = w->head + LITRYN_NATIVE_PACKET_HEAD;
    const litryn_section_segment *was = r->last ? r->last->head : NULL;
    litryn_section_unit *unit = was ? was->entries[1].unit : NULL;
    if (unit && unit->length == w->texts && !memcmp(unit->bytes, texts, w->texts))
    {
        litryn_section_unit_hold(unit);
    }
    else
    {
        unit = NULL;
        TRY(w->texts ? litryn_section_unit_create(r->store, texts, w->texts, &unit) : LITRYN_OK);
    }
    const litryn_section_entry entries[] = {
        {.length = LITRYN_NATIVE_PACKET_HEAD, .kind = PACKET_ENTRY},
        {.unit = unit, .length = w->texts, .kind = PACKET_ENTRY}};
    const litryn_result s = litryn_section_segment_create(r->store, entries, 2, w->head,
                                                          LITRYN_NATIVE_PACKET_HEAD, out);
    litryn_section_unit_drop(unit);
    return s;
}

/* All of it in order, and what of it is new. */
static litryn_result segments_list(litryn_page_packet *k, const litryn_packet_writing *w,
                                   litryn_page_packet_work *taken, litryn_stage_count *counted)
{
    TRY(litryn_vector_reserve_exact(&k->segments, 1 + w->pages));
    TRY(litryn_vector_push(&k->segments, &k->head, sizeof(litryn_section_segment *)));
    k->length = k->head->length;
    litryn_driver_reader reader = {0};
    for (size_t page = 0; page < w->pages; ++page)
    {
        packet_page *p = (packet_page *)litryn_pages_part(&k->pages, &reader, page);
        REQUIRE(p);
        TRY(litryn_vector_push(&k->segments, &p->part.segment, sizeof(litryn_section_segment *)));
        k->length += p->part.segment->length;
        taken->pages += !p->made;
        taken->units += p->part.segment->count - p->made;
        if (counted)
        {
            counted->encoded += p->made;
        }
        p->made = 0;
    }
    REQUIRE(k->length == w->length);
    return LITRYN_OK;
}

static litryn_result packet_make(making *m, litryn_page_packet_work *taken, litryn_page_packet *k)
{
    const litryn_page_packet_request *r = m->request;
    const litryn_allocator a = r->scratch;
    TRY(litryn_vector_init(&k->segments, r->store, sizeof(litryn_section_segment *),
                           _Alignof(litryn_section_segment *)));
#define VECTOR(vector, T) TRY(litryn_vector_init(vector, a, sizeof(T), _Alignof(T)))
    VECTOR(&m->entries, litryn_section_entry);
    VECTOR(&m->runs, packet_run);
    VECTOR(&m->lines, packet_line);
    VECTOR(&m->keys, litryn_u64);
    VECTOR(&m->bytes, unsigned char);
#undef VECTOR
    litryn_vector changes = {0};
    TRY(litryn_vector_init(&changes, a, sizeof(litryn_edit_range), _Alignof(litryn_edit_range)));
    const litryn_pages_request pages = {.scratch = a,
                                        .store = r->store,
                                        .count = m->packet.pages,
                                        .names = m->packet.names,
                                        .ends = m->packet.name_ends,
                                        .last = r->last ? &r->last->pages : NULL,
                                        .earlier = r->earlier ? &r->earlier->pages : NULL,
                                        .make = pages_make,
                                        .same = page_same,
                                        .user = m,
                                        .verify = r->verify};
    size_t made;
    const litryn_result s = litryn_pages_build(&pages, &changes, &made, &k->pages);
    litryn_vector_destroy(&changes);
    TRY(s);
    TRY(head_make(r, &m->packet, &k->head));
    return segments_list(k, &m->packet, taken, r->counted);
}

litryn_result litryn_page_packet_make(const litryn_page_packet_request *r,
                                      litryn_page_packet_work *taken, litryn_page_packet **out)
{
    REQUIRE(r && r->writer && taken && out);
    *taken = (litryn_page_packet_work){0};
    litryn_page_packet *k = NULL;
    TRY(litryn_allocate(r->store, sizeof(*k), _Alignof(litryn_page_packet), (void **)&k));
    *k = (litryn_page_packet){.allocator = r->store, .references = 1};
    making m = {.request = r, .packet = litryn_packet_writer_get(r->writer)};
    const litryn_result s = packet_make(&m, taken, k);
    litryn_vector_destroy(&m.bytes);
    litryn_vector_destroy(&m.keys);
    litryn_vector_destroy(&m.lines);
    litryn_vector_destroy(&m.runs);
    litryn_vector_destroy(&m.entries);
    if (s != LITRYN_OK)
    {
        litryn_page_packet_drop(k);
        return s;
    }
    *out = k;
    return LITRYN_OK;
}

litryn_page_packet *litryn_page_packet_hold(litryn_page_packet *k)
{
    ++k->references;
    return k;
}

void litryn_page_packet_drop(litryn_page_packet *k)
{
    if (k && !--k->references)
    {
        litryn_section_segment_drop(k->head);
        litryn_vector_destroy(&k->segments);
        litryn_driver_sequence_drop(k->pages.sequence);
        litryn_deallocate(k->allocator, k, sizeof(*k), _Alignof(litryn_page_packet));
    }
}

size_t litryn_page_packet_page(const litryn_page_packet *k, const litryn_section_segment *s,
                               size_t from)
{
    /* After the head's. */
    litryn_section_segment *const *list = (litryn_section_segment *const *)k->segments.data + 1;
    const size_t pages = k->segments.length - 1;
    for (size_t n = 0; n < pages; ++n)
    {
        const size_t page = from < pages - n ? from + n : from + n - pages;
        if (list[page] == s)
        {
            return page;
        }
    }
    return SIZE_MAX;
}
