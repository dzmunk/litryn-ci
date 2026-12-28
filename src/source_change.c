#include "source_change.h"
#include "edit_general.h"

#define TRY(call) \
    do \
    { \
        const litryn_result tried = (call); \
        if (tried != LITRYN_OK) \
        { \
            return tried; \
        } \
    } while (0)

litryn_result litryn_source_change_init(litryn_allocator a, litryn_source_change *out)
{
    *out = (litryn_source_change){0};
    TRY(litryn_vector_init(&out->edits, a, sizeof(litryn_source_edit),
                           _Alignof(litryn_source_edit)));
    TRY(litryn_vector_init(&out->edits_at, a, sizeof(size_t), _Alignof(size_t)));
    TRY(litryn_vector_init(&out->moved, a, sizeof(litryn_form_lines), _Alignof(litryn_form_lines)));
    TRY(litryn_vector_init(&out->moved_at, a, sizeof(size_t), _Alignof(size_t)));
    TRY(litryn_vector_init(&out->bytes, a, 1, 1));
    return litryn_vector_init(&out->lines, a, 1, 1);
}

void litryn_source_change_destroy(litryn_source_change *change)
{
    litryn_vector_destroy(&change->lines);
    litryn_vector_destroy(&change->bytes);
    litryn_vector_destroy(&change->moved_at);
    litryn_vector_destroy(&change->moved);
    litryn_vector_destroy(&change->edits_at);
    litryn_vector_destroy(&change->edits);
}

litryn_result litryn_source_change_add_written(litryn_source_change *change,
                                               litryn_source_edit edit, size_t at)
{
    edit.insert = NULL; /* The bytes may move until it is finished. */
    TRY(litryn_vector_append(&change->edits, &edit, 1));
    return litryn_vector_append(&change->edits_at, &at, 1);
}

litryn_result litryn_source_change_add(litryn_source_change *change, litryn_source_edit edit)
{
    const size_t at = change->bytes.length;
    TRY(edit.insert_length ? litryn_vector_append(&change->bytes, edit.insert, edit.insert_length)
                           : LITRYN_OK);
    return litryn_source_change_add_written(change, edit, at);
}

litryn_result litryn_source_change_put(litryn_source_change *change, size_t start, size_t end,
                                       const void *text, size_t length)
{
    litryn_source_edit *const last =
        change->edits.length ? (litryn_source_edit *)change->edits.data + change->edits.length - 1
                             : NULL;
    const size_t taken = last ? last->start + last->delete_length : 0;
    start = start < taken ? taken : start;
    end = end < start ? start : end;
    if (start == end && !length)
    {
        return LITRYN_OK;
    }
    if (!last || taken < start)
    {
        return litryn_source_change_add(change, (litryn_source_edit){.start = start,
                                                                     .delete_length = end - start,
                                                                     .insert = text,
                                                                     .insert_length = length});
    }
    size_t *const at = (size_t *)change->edits_at.data + change->edits_at.length - 1;
    if (length && *at + last->insert_length != change->bytes.length)
    {
        /* Something else was written behind it: it goes on from a copy. */
        const size_t copy = change->bytes.length;
        TRY(litryn_vector_reserve(&change->bytes, copy + last->insert_length));
        TRY(last->insert_length
                ? litryn_vector_append(&change->bytes, (const char *)change->bytes.data + *at,
                                       last->insert_length)
                : LITRYN_OK);
        *at = copy;
    }
    TRY(length ? litryn_vector_append(&change->bytes, text, length) : LITRYN_OK);
    last->delete_length += end - start;
    last->insert_length += length;
    return LITRYN_OK;
}

litryn_result litryn_source_change_move(litryn_source_change *change, litryn_form_lines lines)
{
    const size_t at = change->bytes.length;
    TRY(lines.put_length ? litryn_vector_append(&change->bytes, lines.put, lines.put_length)
                         : LITRYN_OK);
    lines.put = NULL;
    TRY(litryn_vector_append(&change->moved, &lines, 1));
    return litryn_vector_append(&change->moved_at, &at, 1);
}

void litryn_source_change_order(litryn_source_change *change)
{
    litryn_source_edit *const made = change->edits.data;
    size_t *const at = change->edits_at.data;
    for (size_t i = 1; i < change->edits.length; ++i)
    {
        const litryn_source_edit edit = made[i];
        const size_t offset = at[i];
        size_t k = i;
        for (; k && made[k - 1].start > edit.start; --k)
        {
            made[k] = made[k - 1];
            at[k] = at[k - 1];
        }
        made[k] = edit;
        at[k] = offset;
    }
    size_t kept = 0;
    for (size_t i = 0; i < change->edits.length; ++i)
    {
        litryn_source_edit *const last = kept ? &made[kept - 1] : NULL;
        if (last && last->start == made[i].start && !last->delete_length &&
            (!made[i].insert_length || at[kept - 1] + last->insert_length == at[i]))
        {
            last->delete_length = made[i].delete_length;
            last->insert_length += made[i].insert_length;
            continue;
        }
        made[kept] = made[i];
        at[kept++] = at[i];
    }
    change->edits.length = change->edits_at.length = kept;
}

litryn_result litryn_source_change_finish(litryn_source_change *change, litryn_allocator a,
                                          const litryn_source *source, litryn_u64 revision,
                                          const litryn_syntax_tree *syntax,
                                          const litryn_authored_result *authored)
{
    litryn_source_edit *const made = change->edits.data;
    litryn_form_lines *const moved = change->moved.data;
    const char *const bytes = change->bytes.data;
    for (size_t i = 0; i < change->edits.length; ++i)
    {
        const size_t at = ((const size_t *)change->edits_at.data)[i];
        made[i].insert = made[i].insert_length ? bytes + at : NULL;
    }
    for (size_t i = 0; i < change->moved.length; ++i)
    {
        const size_t at = ((const size_t *)change->moved_at.data)[i];
        moved[i].put = moved[i].put_length ? bytes + at : NULL;
    }
    TRY(litryn_general_edit_lines(source, revision, syntax, &change->edits, &change->lines));
    return change->moved.length ? litryn_form_move_lines(source, revision, authored, a, moved,
                                                         change->moved.length, &change->edits)
                                : LITRYN_OK;
}
