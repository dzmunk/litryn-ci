#include "litryn/change.h"
#include <stdbool.h>

litryn_result litryn_text_transition_validate(const litryn_text_transition *t)
{
    size_t old_end = 0;
    size_t new_end = 0;
    bool changed = false;
    if (t == NULL || t->count == 0 || t->changes == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (t->count > SIZE_MAX / sizeof(*t->changes))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    if (t->old_revision == 0 || t->old_revision == UINT64_MAX ||
        t->new_revision != t->old_revision + 1)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    for (size_t i = 0; i < t->count; ++i)
    {
        const litryn_text_change c = t->changes[i];
        size_t gap;
        if (c.old_start < old_end || c.old_start > t->old_length ||
            c.old_length > t->old_length - c.old_start ||
            (i != 0 && c.old_start <= t->changes[i - 1].old_start))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        gap = c.old_start - old_end;
        if (gap > SIZE_MAX - new_end || c.new_length > SIZE_MAX - new_end - gap)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        new_end += gap + c.new_length;
        old_end = c.old_start + c.old_length;
        changed = changed || c.old_length != 0 || c.new_length != 0;
    }
    if (t->old_length - old_end > SIZE_MAX - new_end)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    if (!changed || new_end + (t->old_length - old_end) != t->new_length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return LITRYN_OK;
}

static litryn_result map(const litryn_text_transition *t, size_t start, size_t length,
                         size_t *out_start, bool reverse)
{
    size_t old_end = 0;
    size_t new_end = 0;
    const litryn_result result = litryn_text_transition_validate(t);
    size_t total;
    if (result != LITRYN_OK)
    {
        return result;
    }
    if (out_start == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    total = reverse ? t->new_length : t->old_length;
    if (start > total || length > total - start)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < t->count; ++i)
    {
        const litryn_text_change c = t->changes[i];
        const size_t new_start = new_end + (c.old_start - old_end);
        const size_t a = reverse ? new_start : c.old_start;
        const size_t n = reverse ? c.new_length : c.old_length;
        const size_t from = reverse ? new_end : old_end;
        const size_t to = reverse ? old_end : new_end;
        if ((length == 0 && start >= a && start <= a + n) ||
            (length != 0 && start < a + n && start + length > a) ||
            (length != 0 && n == 0 && start < a && start + length > a))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (start < a || (length != 0 && start + length <= a))
        {
            *out_start = to + (start - from);
            return LITRYN_OK;
        }
        old_end = c.old_start + c.old_length;
        new_end = new_start + c.new_length;
    }
    *out_start = (reverse ? old_end : new_end) + (start - (reverse ? new_end : old_end));
    return LITRYN_OK;
}

litryn_result litryn_text_transition_map_old(const litryn_text_transition *t, size_t start,
                                             size_t length, size_t *out_start)
{
    return map(t, start, length, out_start, false);
}

litryn_result litryn_text_transition_map_new(const litryn_text_transition *t, size_t start,
                                             size_t length, size_t *out_start)
{
    return map(t, start, length, out_start, true);
}
