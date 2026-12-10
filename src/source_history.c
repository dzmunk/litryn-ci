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
    /* The selection the step left, in the bytes after it, and the caller's tag for it
     * (litryn_source_history_select). */
    bool selected;
    size_t selection_start, selection_length;
    unsigned selection_tag;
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
    return h ? h->info : (litryn_source_history_info){0};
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

/* One typed step: at `start`, `removed` (read from the Source when NULL) replaced by `head` then
 * `tail`. Its payload is laid out as entry_make's: the insertion, then the removed bytes. */
/* A step inserting `head` with `tail` at byte `at` of it (a joined step: the newest step's
 * insertion with the typed bytes where they stand in it) over `removed_length` bytes at `start`. */
static litryn_result typed_step(litryn_allocator allocator, const litryn_source *source,
                                litryn_u64 revision, size_t start, const unsigned char *removed,
                                size_t removed_length, const unsigned char *head,
                                size_t head_length, const unsigned char *tail, size_t tail_length,
                                size_t at, size_t storage, litryn_source_history_entry **out)
{
    const size_t inserted = head_length + tail_length;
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
        memcpy(e->payload + at + tail_length, head + at, head_length - at);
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
                 edit->delete_length || top->forward[0].start > edit->start ||
                 edit->start - top->forward[0].start > top->forward[0].insert_length))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Each step's storage is one entry, its two edits and its payload; a joined first step also
     * holds the step it replaces's insertion and removed bytes. */
    const size_t step_fixed = sizeof(litryn_source_history_entry) + 2 * sizeof(litryn_source_edit);
    const size_t pieces = cut_count + 1;
    const size_t joined =
        join ? top->payload_bytes : 0; /* That step's insertion and removed bytes. */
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
                           edit->start - was->start, step_fixed + joined + end, &step);
        }
        else
        {
            r = typed_step(h->allocator, source, revision, edit->start + at, NULL,
                           i ? 0 : edit->delete_length, bytes + at, end - at, NULL, 0, end - at,
                           step_fixed + (i ? 0 : edit->delete_length) + end - at, &step);
        }
        if (r == LITRYN_OK)
        {
            step->command = command;
            step->before =
                i == 0 ? (join ? top->before : h->info.content) : h->next_content + i - 1;
            step->after = h->next_content + i;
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
    const size_t was = top->forward[0].start;
    const bool backward = was >= edit->delete_length && edit->start == was - edit->delete_length;
    if (!backward && edit->start != was)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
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
        /* The bytes in source order: Backspace's before the step's, Delete's after them. */
        memcpy(e->payload + (backward ? edit->delete_length : 0), top->inverse[0].insert, before);
        r = litryn_source_copy(source, revision, edit->start, edit->delete_length,
                               e->payload + (backward ? 0 : before));
    }
    if (r != LITRYN_OK)
    {
        litryn_source_history_discard(e);
        return r;
    }
    const size_t start = backward ? edit->start : was;
    e->forward[0] = (litryn_source_edit){start, removed, NULL, 0};
    e->inverse[0] = (litryn_source_edit){start, 0, e->payload, removed};
    e->command = command;
    e->before = top->before;
    e->after = h->next_content;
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

void litryn_source_history_accept(litryn_source_history *h, litryn_source_history_entry *e)
{
    if (!h || !e)
    {
        return;
    }
    for (size_t i = h->info.cursor; i < h->info.steps; ++i)
    {
        h->info.storage_bytes -= h->entries[i]->storage_bytes;
        litryn_source_history_discard(h->entries[i]);
    }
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

void litryn_source_history_select(litryn_source_history *h, litryn_u64 before, size_t start,
                                  size_t length, unsigned tag)
{
    if (!h || !h->info.cursor || h->info.cursor != h->info.steps || h->info.content == before)
    {
        return;
    }
    litryn_source_history_entry *e = h->entries[h->info.cursor - 1];
    e->selected = true;
    e->selection_start = start;
    e->selection_length = length;
    e->selection_tag = tag;
}

/* `at`, a place in the bytes after the step, in the bytes before it: past each text the step wrote
 * before it by the difference, and inside one at that text's start (`start`) or end. */
static size_t place_before(const litryn_source_history_entry *e, size_t at, bool start)
{
    size_t moved = at;
    for (size_t i = 0; i < e->inverse_count; ++i)
    {
        const litryn_source_edit *x = &e->inverse[i];
        if (at >= x->start + x->delete_length && !(start && !x->delete_length && at == x->start))
        {
            moved = moved - x->delete_length + x->insert_length;
        }
        else if (at > x->start)
        {
            moved = moved - (at - x->start) + (start ? 0 : x->insert_length);
        }
    }
    return moved;
}

bool litryn_source_history_replay_selection(const litryn_source_history *h, bool redo,
                                            size_t *start, size_t *length, unsigned *tag)
{
    if (!h || !start || !length || !tag ||
        (redo ? h->info.cursor == h->info.steps : !h->info.cursor))
    {
        return false;
    }
    const litryn_source_history_entry *e = h->entries[redo ? h->info.cursor : h->info.cursor - 1];
    if (!e->selected)
    {
        return false;
    }
    *tag = e->selection_tag;
    if (redo)
    {
        *start = e->selection_start;
        *length = e->selection_length;
        return true;
    }
    *start = place_before(e, e->selection_start, true);
    const size_t end = place_before(e, e->selection_start + e->selection_length, false);
    *length = end > *start ? end - *start : 0;
    return true;
}
