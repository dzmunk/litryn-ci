#include "note_areas.h"

#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* An area's height, held by every sequence with its chunk. */
typedef struct area_record
{
    litryn_allocator allocator;
    size_t references;
    litryn_layout_unit height;
} area_record;

static void area_hold(void *user, const void *record)
{
    (void)user;
    ++((area_record *)(uintptr_t)record)->references;
}

static void area_drop(void *user, const void *record)
{
    (void)user;
    area_record *r = (area_record *)(uintptr_t)record;
    if (!--r->references)
    {
        litryn_deallocate(r->allocator, r, sizeof(*r), _Alignof(area_record));
    }
}

static const litryn_driver_records area_records = {.hold = area_hold, .drop = area_drop};

static litryn_result append(litryn_driver_build *build, litryn_allocator allocator,
                            const litryn_note_area_fill *fills, size_t count)
{
    for (size_t i = 0; i < count; ++i)
    {
        const size_t counts[LITRYN_DRIVER_SPACES] = {[LITRYN_NOTE_AREA_LINES] = fills[i].lines,
                                                     [LITRYN_NOTE_AREA_REGIONS] =
                                                         fills[i].lines != 0};
        TRY(litryn_driver_build_chunk(build, 0, counts, NULL));
        if (!fills[i].lines)
        {
            continue;
        }
        area_record *made;
        TRY(litryn_allocate(allocator, sizeof(*made), _Alignof(area_record), (void **)&made));
        *made = (area_record){.allocator = allocator, .references = 1, .height = fills[i].height};
        const litryn_result s = litryn_driver_build_record(build, made);
        area_drop(NULL, made);
        TRY(s);
    }
    return LITRYN_OK;
}

litryn_result litryn_note_areas_build(litryn_allocator allocator,
                                      const litryn_note_area_fill *fills, size_t count,
                                      litryn_driver_sequence **out)
{
    litryn_driver_build build;
    TRY(litryn_driver_build_init_records(&build, allocator, 0, NULL, &area_records, NULL));
    litryn_result s = append(&build, allocator, fills, count);
    s = s == LITRYN_OK ? litryn_driver_build_commit(&build, out) : s;
    litryn_driver_build_destroy(&build);
    return s;
}

static bool place_at(const litryn_driver_sequence *areas, size_t region,
                     litryn_note_area_place *out)
{
    litryn_driver_chunk chunk = {0};
    if (region >= litryn_driver_sequence_count(areas) ||
        litryn_driver_sequence_chunk(areas, region, &chunk) != LITRYN_OK)
    {
        return false;
    }
    const area_record *r = chunk.record;
    *out = (litryn_note_area_place){
        .region = region,
        .ordinal = chunk.base[LITRYN_NOTE_AREA_REGIONS],
        .first = chunk.base[LITRYN_NOTE_AREA_LINES],
        .fill = {.lines = chunk.count[LITRYN_NOTE_AREA_LINES], .height = r ? r->height : 0}};
    return true;
}

bool litryn_note_area_at(const litryn_driver_sequence *areas, size_t region,
                         litryn_note_area_place *out)
{
    return place_at(areas, region, out);
}

bool litryn_note_area_holding(const litryn_driver_sequence *areas, size_t line,
                              litryn_note_area_place *out)
{
    return areas &&
           place_at(areas, litryn_driver_sequence_find(areas, LITRYN_NOTE_AREA_LINES, line), out);
}

bool litryn_note_area_nth(const litryn_driver_sequence *areas, size_t ordinal,
                          litryn_note_area_place *out)
{
    return areas &&
           place_at(areas, litryn_driver_sequence_find(areas, LITRYN_NOTE_AREA_REGIONS, ordinal),
                    out);
}

void litryn_note_areas_totals(const litryn_driver_sequence *areas, size_t *count, size_t *lines)
{
    size_t totals[LITRYN_DRIVER_SPACES] = {0};
    if (areas)
    {
        litryn_driver_sequence_totals(areas, totals);
    }
    *count = totals[LITRYN_NOTE_AREA_REGIONS];
    *lines = totals[LITRYN_NOTE_AREA_LINES];
}

bool litryn_note_areas_equal(const litryn_driver_sequence *a, const litryn_driver_sequence *b)
{
    const size_t count = litryn_driver_sequence_count(a);
    if (count != litryn_driver_sequence_count(b))
    {
        return false;
    }
    for (size_t i = 0; i < count; ++i)
    {
        litryn_note_area_place x;
        litryn_note_area_place y;
        if (!place_at(a, i, &x) || !place_at(b, i, &y) || x.fill.lines != y.fill.lines ||
            x.fill.height != y.fill.height)
        {
            return false;
        }
    }
    return true;
}

/* Whether region `region` holds what `fill` says. */
static bool holds(const litryn_driver_sequence *areas, size_t region,
                  const litryn_note_area_fill *fill)
{
    litryn_note_area_place was;
    return place_at(areas, region, &was) && was.fill.lines == fill->lines &&
           was.fill.height == fill->height;
}

typedef struct splicer
{
    litryn_allocator allocator;
    const litryn_note_area_fill *fills;
    size_t count, first, end;
} splicer;

static litryn_result splice_read(void *user, litryn_u64 name, const unsigned char **value,
                                 size_t *length, bool *known)
{
    (void)user;
    (void)name;
    *value = NULL;
    *length = 0;
    *known = false;
    return LITRYN_OK;
}

static litryn_result splice_make(void *user, litryn_driver_build *build, size_t at, size_t *end,
                                 unsigned why, const void *prefix, const size_t *bases, bool *made)
{
    const splicer *s = user;
    (void)prefix;
    (void)bases;
    *made = why == LITRYN_DRIVER_NAMED && at == s->first && *end == s->end;
    return *made ? append(build, s->allocator, s->fills, s->count) : LITRYN_OK;
}

litryn_result litryn_note_areas_splice(litryn_allocator allocator,
                                       const litryn_driver_sequence *last, size_t first, size_t end,
                                       const litryn_note_area_fill *fills, size_t count,
                                       litryn_driver_sequence **out)
{
    const size_t regions = litryn_driver_sequence_count(last);
    if (first > end || end > regions || (first == end && count))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (first == end)
    {
        litryn_driver_sequence_hold(last);
        *out = (litryn_driver_sequence *)(uintptr_t)last;
        return LITRYN_OK;
    }
    /* The regions at both ends that hold what they held stay out of the edit, but for one that
     * more regions are made beside. */
    while (count > 1 && end - first > 1 && holds(last, first, fills))
    {
        ++first;
        ++fills;
        --count;
    }
    while (count > 1 && end - first > 1 && holds(last, end - 1, fills + count - 1))
    {
        --end;
        --count;
    }
    if (count == 1 && end - first == 1 && holds(last, first, fills))
    {
        litryn_driver_sequence_hold(last);
        *out = (litryn_driver_sequence *)(uintptr_t)last;
        return LITRYN_OK;
    }
    splicer s = {
        .allocator = allocator, .fills = fills, .count = count, .first = first, .end = end};
    litryn_vector positions;
    TRY(litryn_vector_init(&positions, allocator, sizeof(size_t), _Alignof(size_t)));
    litryn_result status = litryn_vector_reserve_exact(&positions, end - first);
    for (size_t k = first; status == LITRYN_OK && k < end; ++k)
    {
        status = litryn_vector_append(&positions, &k, 1);
    }
    const litryn_driver_change change = {.positions = positions.data,
                                         .position_count = positions.length};
    const litryn_driver_stage stage = {.user = &s, .read = splice_read, .make = splice_make};
    litryn_driver_report report = {0};
    status = status == LITRYN_OK
                 ? litryn_driver_walk(allocator, last, &change, &stage, &report, out)
                 : status;
    litryn_vector_destroy(&positions);
    return status == LITRYN_OK && report.outcome != LITRYN_DRIVER_TAKEN
               ? LITRYN_ERROR_INVALID_ARGUMENT
               : status;
}
