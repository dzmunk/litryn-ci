#include "source_history.h"

#include <string.h>

struct litryn_source_history_entry
{
    litryn_allocator allocator;
    litryn_source_edit *forward;
    litryn_source_edit *inverse;
    unsigned char *payload;
    size_t count;
    size_t inverse_count;
    size_t payload_bytes;
    size_t storage_bytes;
    size_t evict;
    unsigned command;
    litryn_u64 before;
    litryn_u64 after;
    void *attachment; /* Owned; released with the entry. */
    void (*release)(void *);
    /* A typed edit's further steps, owned until accept places them; `join`: this step replaces the
     * newest one, whose text it continues. */
    litryn_source_history_entry *next;
    bool join;
    bool set, provisional; /* litryn_source_history_set_empty. */
    /* The places just before and just after the step (litryn_source_history_places). */
    bool held[2];
    litryn_source_history_place places[2];
};

struct litryn_source_history
{
    litryn_allocator allocator;
    litryn_source_history_entry **entries;
    size_t max_steps;
    size_t max_bytes;
    litryn_source_history_info info;
    litryn_u64 next_content;
};

typedef struct equality
{
    const unsigned char *bytes;
    size_t at;
    bool same;
} equality;

static litryn_result equal_span(void *user, const unsigned char *bytes, size_t length)
{
    equality *p = user;
    if (memcmp(p->bytes + p->at, bytes, length) != 0)
    {
        p->same = false;
    }
    p->at += length;
    return LITRYN_OK;
}

litryn_result litryn_source_history_create(litryn_allocator allocator, size_t steps, size_t bytes,
                                           litryn_source_history **out)
{
    if (!out || !steps || !litryn_allocator_is_valid(allocator))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (steps > (SIZE_MAX - sizeof(litryn_source_history)) / sizeof(litryn_source_history_entry *))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const size_t fixed =
        sizeof(litryn_source_history) + steps * sizeof(litryn_source_history_entry *);
    if (fixed > bytes)
    {
        return LITRYN_ERROR_LIMIT;
    }
    void *memory = NULL;
    litryn_result r = litryn_allocate(allocator, sizeof(litryn_source_history),
                                      _Alignof(litryn_source_history), &memory);
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_source_history *h = memory;
    *h = (litryn_source_history){.allocator = allocator,
                                 .max_steps = steps,
                                 .max_bytes = bytes,
                                 .info = {.storage_bytes = fixed, .content = 1},
                                 .next_content = 2};
    memory = NULL;
    r = litryn_allocate(allocator, steps * sizeof(*h->entries),
                        _Alignof(litryn_source_history_entry *), &memory);
    if (r != LITRYN_OK)
    {
        litryn_deallocate(allocator, h, sizeof(*h), _Alignof(litryn_source_history));
        return r;
    }
    h->entries = memory;
    *out = h;
    return LITRYN_OK;
}

void litryn_source_history_discard(litryn_source_history_entry *e)
{
    while (e)
    {
        litryn_source_history_entry *next = e->next;
        if (e->attachment)
        {
            e->release(e->attachment);
        }
        litryn_deallocate(e->allocator, e->forward, e->count * 2 * sizeof(*e->forward),
                          _Alignof(litryn_source_edit));
        litryn_deallocate(e->allocator, e->payload, e->payload_bytes, 1);
        litryn_deallocate(e->allocator, e, sizeof(*e), _Alignof(litryn_source_history_entry));
        e = next;
    }
}

void litryn_source_history_destroy(litryn_source_history *h)
{
    if (!h)
    {
        return;
    }
    for (size_t i = 0; i < h->info.steps; ++i)
    {
        litryn_source_history_discard(h->entries[i]);
    }
    litryn_deallocate(h->allocator, h->entries, h->max_steps * sizeof(*h->entries),
                      _Alignof(litryn_source_history_entry *));
    litryn_deallocate(h->allocator, h, sizeof(*h), _Alignof(litryn_source_history));
}

litryn_source_history_info litryn_source_history_get(const litryn_source_history *h)
{
    litryn_source_history_info info = h ? h->info : (litryn_source_history_info){0};
    info.provisional = info.cursor != 0;
    for (size_t i = info.cursor; info.provisional && i <= info.steps; ++i)
    {
        info.provisional = h->entries[i - 1]->provisional;
    }
    return info;
}

static litryn_result validate(const litryn_source *source, litryn_u64 revision,
                              const litryn_source_edit *edits, size_t count, size_t *payload,
                              bool *same)
{
    size_t previous_end = 0;
    size_t result_length = litryn_source_length(source);
    size_t size = 0;
    bool unchanged = true;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_source_edit *e = edits + i;
        if ((!e->insert && e->insert_length) || e->start > litryn_source_length(source) ||
            e->delete_length > litryn_source_length(source) - e->start ||
            (i && (e->start <= edits[i - 1].start || e->start < previous_end)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        previous_end = e->start + e->delete_length;
        result_length -= e->delete_length;
        if (e->insert_length > SIZE_MAX - result_length || e->delete_length > SIZE_MAX - size)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        result_length += e->insert_length;
        size += e->delete_length;
        if (e->insert_length > SIZE_MAX - size)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        size += e->insert_length;
        if (e->delete_length != e->insert_length)
        {
            unchanged = false;
        }
        else if (unchanged && e->delete_length)
        {
            equality comparison = {.bytes = e->insert, .same = true};
            litryn_result r = litryn_source_visit(source, revision, e->start, e->delete_length,
                                                  equal_span, &comparison);
            if (r != LITRYN_OK)
            {
                return r;
            }
            unchanged = comparison.same;
        }
    }
    *payload = size;
    *same = unchanged;
    return LITRYN_OK;
}

/* Copies forward edits and the inverse (the removed bytes read from the Source) into a new entry
 * of `payload` bytes. */
static litryn_result entry_make(litryn_allocator allocator, const litryn_source *source,
                                litryn_u64 revision, const litryn_source_edit *edits, size_t count,
                                size_t payload, size_t storage, litryn_source_history_entry **out)
{
    void *memory = NULL;
    litryn_result r = litryn_allocate(allocator, sizeof(litryn_source_history_entry),
                                      _Alignof(litryn_source_history_entry), &memory);
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_source_history_entry *e = memory;
    *e = (litryn_source_history_entry){
        .allocator = allocator, .count = count, .payload_bytes = payload, .storage_bytes = storage};
    memory = NULL;
    r = litryn_allocate(allocator, count * 2 * sizeof(litryn_source_edit),
                        _Alignof(litryn_source_edit), &memory);
    e->forward = memory;
    if (r == LITRYN_OK)
    {
        e->inverse = e->forward + count;
        memory = NULL;
        r = litryn_allocate(allocator, payload, 1, &memory);
        e->payload = memory;
    }
    size_t written = 0;
    size_t old_at = 0;
    size_t new_at = 0;
    /* Forward insertion payload precedes all removed bytes. This lets adjacent
     * inverse inserts share one contiguous payload without additional copying. */
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        e->forward[i] = edits[i];
        e->forward[i].insert = edits[i].insert_length ? e->payload + written : NULL;
        if (edits[i].insert_length)
        {
            memcpy(e->payload + written, edits[i].insert, edits[i].insert_length);
            written += edits[i].insert_length;
        }
    }
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        const litryn_source_edit *original = edits + i;
        new_at += original->start - old_at;
        litryn_source_edit inverse = {new_at, original->insert_length,
                                      original->delete_length ? e->payload + written : NULL,
                                      original->delete_length};
        r = litryn_source_copy(source, revision, original->start, original->delete_length,
                               original->delete_length ? e->payload + written : NULL);
        written += original->delete_length;
        if (e->inverse_count && e->inverse[e->inverse_count - 1].start == inverse.start)
        {
            litryn_source_edit *previous = e->inverse + e->inverse_count - 1;
            previous->delete_length += inverse.delete_length;
            if (!previous->insert_length)
            {
                previous->insert = inverse.insert;
            }
            previous->insert_length += inverse.insert_length;
        }
        else
        {
            e->inverse[e->inverse_count++] = inverse;
        }
        old_at = original->start + original->delete_length;
        new_at += original->insert_length;
    }
    if (r != LITRYN_OK)
    {
        litryn_source_history_discard(e);
        return r;
    }
    *out = e;
    return LITRYN_OK;
}

static litryn_result checked(const litryn_source *source, litryn_u64 revision,
                             const litryn_source_edit *edits, size_t count, size_t *payload,
                             size_t *fixed, bool *same)
{
    if (!source || (!edits && count))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (revision != litryn_source_revision(source))
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    if (count > (SIZE_MAX - sizeof(litryn_source_history_entry)) / (2 * sizeof(litryn_source_edit)))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    litryn_result r = validate(source, revision, edits, count, payload, same);
    *fixed = sizeof(litryn_source_history_entry) + count * 2 * sizeof(litryn_source_edit);
    if (r == LITRYN_OK && *payload > SIZE_MAX - *fixed)
    {
        r = LITRYN_ERROR_OVERFLOW;
    }
    return r;
}

litryn_result litryn_source_history_prepare(litryn_source_history *h, const litryn_source *source,
                                            litryn_u64 revision, const litryn_source_edit *edits,
                                            size_t count, unsigned command,
                                            litryn_source_history_entry **out)
{
    return litryn_source_history_prepare_attached(h, source, revision, edits, count, command, NULL,
                                                  0, NULL, out);
}

litryn_result litryn_source_history_prepare_attached(
    litryn_source_history *h, const litryn_source *source, litryn_u64 revision,
    const litryn_source_edit *edits, size_t count, unsigned command, void *attachment,
    size_t attachment_bytes, void (*release)(void *), litryn_source_history_entry **out)
{
    if (!h || !out || (attachment && !release))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t payload = 0;
    size_t fixed = 0;
    bool same = false;
    litryn_result r = checked(source, revision, edits, count, &payload, &fixed, &same);
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (same)
    {
        /* An attachment changes other files: it is never a no-op of this one. */
        if (attachment)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        *out = NULL;
        return LITRYN_OK;
    }
    if (h->next_content == UINT64_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (attachment_bytes > SIZE_MAX - fixed - payload)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const size_t total = fixed + payload + attachment_bytes;
    size_t retained = h->info.storage_bytes;
    for (size_t i = h->info.cursor; i < h->info.steps; ++i)
    {
        retained -= h->entries[i]->storage_bytes;
    }
    size_t evict = 0;
    while (evict < h->info.cursor &&
           (h->info.cursor - evict >= h->max_steps || total > h->max_bytes - retained))
    {
        retained -= h->entries[evict++]->storage_bytes;
    }
    if (total > h->max_bytes - retained || evict > SIZE_MAX - h->info.truncated)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_source_history_entry *e = NULL;
    r = entry_make(h->allocator, source, revision, edits, count, payload, total, &e);
    if (r != LITRYN_OK)
    {
        return r;
    }
    e->evict = evict;
    e->command = command;
    e->before = h->info.content;
    e->after = h->next_content;
    e->attachment = attachment;
    e->release = release;
    *out = e;
    return LITRYN_OK;
}

/* One typed step, over `removed_length` bytes at `start` (`removed`, read from the Source when
 * NULL): `head` inserted with `tail` in place of `replaced` bytes at `at` of it. A joined step's
 * head is the newest step's insertion, its tail the typed bytes where they stand in that. Its
 * payload is laid out as entry_make's: the insertion, then the removed bytes. */
static litryn_result typed_step(litryn_allocator allocator, const litryn_source *source,
                                litryn_u64 revision, size_t start, const unsigned char *removed,
                                size_t removed_length, const unsigned char *head,
                                size_t head_length, const unsigned char *tail, size_t tail_length,
                                size_t at, size_t replaced, size_t storage,
                                litryn_source_history_entry **out)
{
    const size_t inserted = head_length - replaced + tail_length;
    const size_t payload = inserted + removed_length;
    void *memory = NULL;
    litryn_result r = litryn_allocate(allocator, sizeof(litryn_source_history_entry),
                                      _Alignof(litryn_source_history_entry), &memory);
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_source_history_entry *e = memory;
    *e = (litryn_source_history_entry){.allocator = allocator,
                                       .count = 1,
                                       .inverse_count = 1,
                                       .payload_bytes = payload,
                                       .storage_bytes = storage};
    memory = NULL;
    r = litryn_allocate(allocator, 2 * sizeof(litryn_source_edit), _Alignof(litryn_source_edit),
                        &memory);
    e->forward = memory;
    if (r == LITRYN_OK)
    {
        e->inverse = e->forward + 1;
        memory = NULL;
        r = litryn_allocate(allocator, payload, 1, &memory);
        e->payload = memory;
    }
    if (r == LITRYN_OK)
    {
        memcpy(e->payload, head, at);
        if (tail_length)
        {
            memcpy(e->payload + at, tail, tail_length);
        }
        memcpy(e->payload + at + tail_length, head + at + replaced, head_length - at - replaced);
        if (removed)
        {
            memcpy(e->payload + inserted, removed, removed_length);
        }
        else if (removed_length)
        {
            r = litryn_source_copy(source, revision, start, removed_length, e->payload + inserted);
        }
    }
    if (r != LITRYN_OK)
    {
        litryn_source_history_discard(e);
        return r;
    }
    e->forward[0] = (litryn_source_edit){start, removed_length, e->payload, inserted};
    e->inverse[0] = (litryn_source_edit){
        start, inserted, removed_length ? e->payload + inserted : NULL, removed_length};
    *out = e;
    return LITRYN_OK;
}

litryn_result litryn_source_history_prepare_typed(litryn_source_history *h,
                                                  const litryn_source *source, litryn_u64 revision,
                                                  const litryn_source_edit *edit, unsigned command,
                                                  bool join, const size_t *cuts, size_t cut_count,
                                                  litryn_source_history_entry **out)
{
    if (!h || !out || !edit || (!cuts && cut_count))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t payload = 0;
    size_t fixed = 0;
    bool same = false;
    litryn_result r = checked(source, revision, edit, 1, &payload, &fixed, &same);
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (same)
    {
        *out = NULL;
        return LITRYN_OK;
    }
    if (!edit->insert_length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < cut_count; ++i)
    {
        if (!cuts[i] || cuts[i] >= edit->insert_length || (i && cuts[i] <= cuts[i - 1]))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    const litryn_source_history_entry *top = h->info.cursor ? h->entries[h->info.cursor - 1] : NULL;
    if (join && (!top || h->info.cursor != h->info.steps || top->count != 1 || top->attachment ||
                 top->forward[0].start > edit->start ||
                 edit->start - top->forward[0].start > top->forward[0].insert_length ||
                 edit->delete_length >
                     top->forward[0].insert_length - (edit->start - top->forward[0].start)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Each step's storage is one entry, its two edits and its payload; a joined first step also
     * holds what the edit leaves of the insertion of the step it replaces, and its removed bytes.
     */
    const size_t step_fixed = sizeof(litryn_source_history_entry) + 2 * sizeof(litryn_source_edit);
    const size_t pieces = cut_count + 1;
    const size_t joined = join ? top->payload_bytes - edit->delete_length : 0;
    payload -= join ? edit->delete_length : 0;
    if (pieces > (SIZE_MAX - payload) / step_fixed ||
        joined > SIZE_MAX - payload - step_fixed * pieces)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    if (h->next_content > UINT64_MAX - pieces)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t total = step_fixed * pieces + payload + joined;
    size_t retained = h->info.storage_bytes;
    for (size_t i = h->info.cursor; i < h->info.steps; ++i)
    {
        retained -= h->entries[i]->storage_bytes;
    }
    if (join)
    {
        retained -= top->storage_bytes;
    }
    const size_t kept = h->info.cursor - (join ? 1 : 0);
    size_t evict = 0;
    while (evict < kept &&
           (h->max_steps - (kept - evict) < pieces || total > h->max_bytes - retained))
    {
        retained -= h->entries[evict++]->storage_bytes;
    }
    if (pieces > h->max_steps - (kept - evict) || total > h->max_bytes - retained ||
        evict > SIZE_MAX - h->info.truncated)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_source_history_entry *head = NULL;
    litryn_source_history_entry **link = &head;
    size_t at = 0;
    for (size_t i = 0; r == LITRYN_OK && i < pieces; ++i)
    {
        const size_t end = i < cut_count ? cuts[i] : edit->insert_length;
        const unsigned char *bytes = edit->insert;
        litryn_source_history_entry *step = NULL;
        if (i == 0 && join)
        {
            const litryn_source_edit *was = top->forward;
            r = typed_step(h->allocator, source, revision, was->start, top->inverse[0].insert,
                           was->delete_length, was->insert, was->insert_length, bytes, end,
                           edit->start - was->start, edit->delete_length, step_fixed + joined + end,
                           &step);
        }
        else
        {
            r = typed_step(h->allocator, source, revision, edit->start + at, NULL,
                           i ? 0 : edit->delete_length, bytes + at, end - at, NULL, 0, end - at, 0,
                           step_fixed + (i ? 0 : edit->delete_length) + end - at, &step);
        }
        if (r == LITRYN_OK)
        {
            step->command = command;
            step->before =
                i == 0 ? (join ? top->before : h->info.content) : h->next_content + i - 1;
            step->after = h->next_content + i;
            if (i == 0 && join)
            {
                step->held[0] = top->held[0];
                step->places[0] = top->places[0];
            }
            *link = step;
            link = &step->next;
        }
        at = end;
    }
    if (r != LITRYN_OK)
    {
        litryn_source_history_discard(head);
        return r;
    }
    head->evict = evict;
    head->join = join;
    *out = head;
    return LITRYN_OK;
}

litryn_result
litryn_source_history_prepare_deleted(litryn_source_history *h, const litryn_source *source,
                                      litryn_u64 revision, const litryn_source_edit *edit,
                                      unsigned command, litryn_source_history_entry **out)
{
    if (!h || !out || !edit)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t payload = 0;
    size_t fixed = 0;
    bool same = false;
    litryn_result r = checked(source, revision, edit, 1, &payload, &fixed, &same);
    if (r != LITRYN_OK)
    {
        return r;
    }
    const litryn_source_history_entry *top = h->info.cursor ? h->entries[h->info.cursor - 1] : NULL;
    if (same || edit->insert_length || !edit->delete_length || !top ||
        h->info.cursor != h->info.steps || top->count != 1 || top->attachment ||
        top->forward[0].insert_length || !top->forward[0].delete_length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* What the deletion takes before the place of the step's, and past it. */
    const size_t was = top->forward[0].start;
    if (edit->start > was || was - edit->start > edit->delete_length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t ahead = was - edit->start;
    const size_t before =
        top->forward[0].delete_length; /* Its removed bytes, held by its inverse. */
    if (before > SIZE_MAX - edit->delete_length)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const size_t removed = before + edit->delete_length;
    const size_t step_fixed = sizeof(litryn_source_history_entry) + 2 * sizeof(litryn_source_edit);
    if (removed > SIZE_MAX - step_fixed)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const size_t total = step_fixed + removed;
    size_t retained = h->info.storage_bytes - top->storage_bytes;
    size_t evict = 0;
    const size_t kept = h->info.cursor - 1;
    while (evict < kept && total > h->max_bytes - retained)
    {
        retained -= h->entries[evict++]->storage_bytes;
    }
    if (total > h->max_bytes - retained || evict > SIZE_MAX - h->info.truncated)
    {
        return LITRYN_ERROR_LIMIT;
    }
    void *memory = NULL;
    r = litryn_allocate(h->allocator, sizeof(litryn_source_history_entry),
                        _Alignof(litryn_source_history_entry), &memory);
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_source_history_entry *e = memory;
    *e = (litryn_source_history_entry){.allocator = h->allocator,
                                       .count = 1,
                                       .inverse_count = 1,
                                       .payload_bytes = removed,
                                       .storage_bytes = total};
    memory = NULL;
    r = litryn_allocate(h->allocator, 2 * sizeof(litryn_source_edit), _Alignof(litryn_source_edit),
                        &memory);
    e->forward = memory;
    if (r == LITRYN_OK)
    {
        e->inverse = e->forward + 1;
        memory = NULL;
        r = litryn_allocate(h->allocator, removed, 1, &memory);
        e->payload = memory;
    }
    if (r == LITRYN_OK)
    {
        /* The bytes in source order: the step's where they stood among those deleted now. */
        memcpy(e->payload + ahead, top->inverse[0].insert, before);
        r = litryn_source_copy(source, revision, edit->start, ahead, e->payload);
        r = r == LITRYN_OK ? litryn_source_copy(source, revision, was, edit->delete_length - ahead,
                                                e->payload + ahead + before)
                           : r;
    }
    if (r != LITRYN_OK)
    {
        litryn_source_history_discard(e);
        return r;
    }
    e->forward[0] = (litryn_source_edit){edit->start, removed, NULL, 0};
    e->inverse[0] = (litryn_source_edit){edit->start, 0, e->payload, removed};
    e->command = command;
    e->before = top->before;
    e->after = h->next_content;
    e->held[0] = top->held[0];
    e->places[0] = top->places[0];
    e->evict = evict;
    e->join = true;
    *out = e;
    return LITRYN_OK;
}

litryn_result litryn_source_history_entry_create(litryn_allocator allocator,
                                                 const litryn_source *source, litryn_u64 revision,
                                                 const litryn_source_edit *edits, size_t count,
                                                 litryn_source_history_entry **out)
{
    if (!out || !litryn_allocator_is_valid(allocator))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t payload = 0;
    size_t fixed = 0;
    bool same = false;
    const litryn_result r = checked(source, revision, edits, count, &payload, &fixed, &same);
    if (r != LITRYN_OK || same)
    {
        *out = NULL;
        return r;
    }
    return entry_make(allocator, source, revision, edits, count, payload, fixed + payload, out);
}

void litryn_source_history_entry_batch(const litryn_source_history_entry *e, bool redo,
                                       const litryn_source_edit **edits, size_t *count)
{
    *edits = redo ? e->forward : e->inverse;
    *count = redo ? e->count : e->inverse_count;
}

size_t litryn_source_history_entry_storage(const litryn_source_history_entry *e)
{
    return e ? e->storage_bytes : 0;
}

const void *litryn_source_history_replay_attachment(const litryn_source_history *h, bool redo)
{
    if (!h || (redo ? h->info.cursor == h->info.steps : !h->info.cursor))
    {
        return NULL;
    }
    return h->entries[redo ? h->info.cursor : h->info.cursor - 1]->attachment;
}

/* The steps from `first` on go. */
static void drop_from(litryn_source_history *h, size_t first)
{
    for (size_t i = first; i < h->info.steps; ++i)
    {
        h->info.storage_bytes -= h->entries[i]->storage_bytes;
        litryn_source_history_discard(h->entries[i]);
    }
    h->info.steps = first;
}

void litryn_source_history_accept(litryn_source_history *h, litryn_source_history_entry *e)
{
    if (!h || !e)
    {
        return;
    }
    drop_from(h, h->info.cursor);
    for (size_t i = 0; i < e->evict; ++i)
    {
        h->info.storage_bytes -= h->entries[i]->storage_bytes;
        litryn_source_history_discard(h->entries[i]);
    }
    size_t kept = h->info.cursor - e->evict;
    memmove(h->entries, h->entries + e->evict, kept * sizeof(*h->entries));
    h->info.truncated += e->evict;
    if (e->join)
    {
        /* The typed step continues the newest one: it replaces it whole. */
        --kept;
        h->info.storage_bytes -= h->entries[kept]->storage_bytes;
        litryn_source_history_discard(h->entries[kept]);
    }
    while (e)
    {
        litryn_source_history_entry *next = e->next;
        e->next = NULL;
        h->entries[kept++] = e;
        h->info.storage_bytes += e->storage_bytes;
        h->info.content = e->after;
        ++h->next_content;
        e = next;
    }
    h->info.steps = kept;
    h->info.cursor = kept;
}

litryn_result litryn_source_history_replay(const litryn_source_history *h, bool redo,
                                           const litryn_source_edit **edits, size_t *count,
                                           unsigned *command)
{
    if (!h || !edits || !count || !command ||
        (redo ? h->info.cursor == h->info.steps : !h->info.cursor))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_source_history_entry *e = h->entries[redo ? h->info.cursor : h->info.cursor - 1];
    *edits = redo ? e->forward : e->inverse;
    *count = redo ? e->count : e->inverse_count;
    *command = e->command;
    return LITRYN_OK;
}

litryn_result litryn_source_history_replay_range(const litryn_source_history *h, bool redo,
                                                 size_t *start, size_t *length)
{
    if (!h || !start || !length || (redo ? h->info.cursor == h->info.steps : !h->info.cursor))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_source_history_entry *e = h->entries[redo ? h->info.cursor : h->info.cursor - 1];
    const litryn_source_edit *batch = redo ? e->inverse : e->forward;
    const size_t count = redo ? e->inverse_count : e->count;
    *start = batch[0].start;
    *length = batch[count - 1].start + batch[count - 1].delete_length - *start;
    return LITRYN_OK;
}

void litryn_source_history_replay_accept(litryn_source_history *h, bool redo)
{
    if (!h || (redo ? h->info.cursor == h->info.steps : !h->info.cursor))
    {
        return;
    }
    if (redo)
    {
        h->info.content = h->entries[h->info.cursor++]->after;
    }
    else
    {
        h->info.content = h->entries[--h->info.cursor]->before;
    }
}

void litryn_source_history_places(litryn_source_history *h, litryn_u64 content,
                                  const litryn_source_history_place *before,
                                  const litryn_source_history_place *after, size_t inset)
{
    if (!h || !h->info.cursor || h->info.cursor != h->info.steps || h->info.content == content)
    {
        return;
    }
    size_t at = h->info.cursor - 1;
    litryn_source_history_entry *e = h->entries[at];
    e->held[1] = after != NULL;
    e->places[1] = after ? *after : (litryn_source_history_place){0};
    /* Back over the steps of one typed edit to its first. */
    while (at && !e->join && e->before != content)
    {
        litryn_source_history_entry *prior = h->entries[--at];
        const litryn_source_edit *last = &prior->forward[prior->count - 1];
        prior->held[1] = e->held[0] = true;
        prior->places[1] = e->places[0] = (litryn_source_history_place){
            last->start + last->insert_length - (inset <= last->insert_length ? inset : 0), 0,
            after ? after->tag : 0};
        e = prior;
    }
    if (!e->join)
    {
        e->held[0] = before != NULL;
        e->places[0] = before ? *before : (litryn_source_history_place){0};
    }
}

bool litryn_source_history_replay_place(const litryn_source_history *h, bool redo,
                                        litryn_source_history_place *out)
{
    if (!h || !out || (redo ? h->info.cursor == h->info.steps : !h->info.cursor))
    {
        return false;
    }
    const litryn_source_history_entry *e = h->entries[redo ? h->info.cursor : h->info.cursor - 1];
    if (e->held[redo])
    {
        *out = e->places[redo];
    }
    return e->held[redo];
}

/* The bytes [from, to) of `text` with `edit` made, added to `out`. */
static litryn_result edited_bytes(const unsigned char *text, const litryn_source_edit *edit,
                                  size_t from, size_t to, litryn_vector *out)
{
    const size_t ends[] = {edit->start, edit->start + edit->insert_length, SIZE_MAX};
    litryn_result r = LITRYN_OK;
    for (unsigned part = 0; r == LITRYN_OK && part < 3; ++part)
    {
        const size_t end = to < ends[part] ? to : ends[part];
        if (from < end)
        {
            const unsigned char *bytes =
                part == 0   ? text + from
                : part == 1 ? (const unsigned char *)edit->insert + (from - edit->start)
                            : text + (from - edit->insert_length + edit->delete_length);
            r = litryn_vector_append(out, bytes, end - from);
            from = end;
        }
    }
    return r;
}

/* `edit` of `text` gives the bytes after step `e`; it gives those before it instead, what it
 * inserts then in `bytes`, with `next` room to write it. */
static litryn_result step_taken_back(const unsigned char *text,
                                     const litryn_source_history_entry *e, litryn_source_edit *edit,
                                     litryn_vector *bytes, litryn_vector *next)
{
    /* It reaches over the bytes the step changed, and the step's inverse is made in what it
     * inserts. */
    const litryn_source_edit *const last = &e->inverse[e->inverse_count - 1];
    const size_t end = edit->start + edit->insert_length;
    const size_t to = last->start + last->delete_length;
    const size_t whole[] = {e->inverse->start < edit->start ? e->inverse->start : edit->start,
                            to > end ? to : end};
    size_t from = whole[0];
    litryn_result r = LITRYN_OK;
    litryn_vector_clear(next);
    for (size_t i = 0; r == LITRYN_OK && i < e->inverse_count; ++i)
    {
        const litryn_source_edit *const step = &e->inverse[i];
        r = edited_bytes(text, edit, from, step->start, next);
        r = r == LITRYN_OK ? litryn_vector_append(next, step->insert, step->insert_length) : r;
        from = step->start + step->delete_length;
    }
    r = r == LITRYN_OK ? edited_bytes(text, edit, from, whole[1], next) : r;
    if (r == LITRYN_OK)
    {
        const litryn_vector made = *next;
        *next = *bytes;
        *bytes = made;
        edit->delete_length += edit->start - whole[0] + (whole[1] - end);
        edit->start = whole[0];
        edit->insert = bytes->data;
        edit->insert_length = bytes->length;
    }
    return r;
}

static bool gives_same(const unsigned char *text, const litryn_source_edit *edit)
{
    return edit->delete_length == edit->insert_length &&
           (!edit->insert_length || !memcmp(text + edit->start, edit->insert, edit->insert_length));
}

void litryn_source_history_set_empty(litryn_source_history *h, const unsigned char *text,
                                     bool lasting)
{
    if (!h || !text || !h->info.cursor || h->info.cursor != h->info.steps)
    {
        return;
    }
    litryn_source_history_entry *const newest = h->entries[h->info.cursor - 1];
    newest->set = true;
    newest->provisional = !lasting;
    litryn_source_edit edit = {.start = newest->inverse->start};
    litryn_vector bytes = {0}, next = {0};
    litryn_result r = litryn_vector_init(&bytes, h->allocator, 1, 1);
    r = r == LITRYN_OK ? litryn_vector_init(&next, h->allocator, 1, 1) : r;
    bool under = true; /* No step that stands is under it so far. */
    for (size_t at = h->info.cursor; r == LITRYN_OK && at && h->entries[at - 1]->set; --at)
    {
        r = step_taken_back(text, h->entries[at - 1], &edit, &bytes, &next);
        if (r == LITRYN_OK && !(at > 1 && h->entries[at - 2]->provisional))
        {
            /* The bytes before this step stand for good. */
            if (gives_same(text, &edit))
            {
                newest->provisional = under;
                break;
            }
            under = false;
        }
    }
    litryn_vector_destroy(&next);
    litryn_vector_destroy(&bytes);
}

void litryn_source_history_settle(litryn_source_history *h)
{
    for (size_t i = 0; h && i < h->info.steps; ++i)
    {
        h->entries[i]->set = false;
        h->entries[i]->provisional = false;
    }
}

litryn_result litryn_source_history_withdraw(const litryn_source_history *h,
                                             const unsigned char *text, litryn_vector *bytes,
                                             litryn_source_history_withdrawal *out)
{
    if (!h || !text || !bytes || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t at = litryn_source_history_get(h).provisional ? h->info.cursor : 0;
    const litryn_source_history_entry *const newest = at ? h->entries[at - 1] : NULL;
    litryn_source_history_withdrawal gone = {
        .edit = {.start = newest ? newest->inverse->start : 0},
        .place = newest && newest->held[1] ? newest->places[1]
                                           : (litryn_source_history_place){.start = SIZE_MAX}};
    litryn_vector next = {0};
    litryn_result r = litryn_vector_init(&next, h->allocator, 1, 1);
    for (; r == LITRYN_OK && at && h->entries[at - 1]->provisional; --at)
    {
        r = step_taken_back(text, h->entries[at - 1], &gone.edit, bytes, &next);
        ++gone.steps;
    }
    litryn_vector_destroy(&next);
    if (r == LITRYN_OK)
    {
        gone.same = gives_same(text, &gone.edit);
        *out = gone;
    }
    return r;
}

void litryn_source_history_withdraw_accept(litryn_source_history *h, size_t steps)
{
    if (!h || !steps || steps > h->info.cursor)
    {
        return;
    }
    const size_t kept = h->info.cursor - steps;
    h->info.content = h->entries[kept]->before;
    drop_from(h, kept);
    h->info.cursor = kept;
}
