#include "language_notes.h"
#include <stdint.h>
#include <stdlib.h>

typedef struct litryn_language_note
{
    const litryn_language_file *file;
    size_t start;
    unsigned code;
    const char *beside; /* Held. */
} note;

static int by_place(const void *left, const void *right)
{
    const note *a = left;
    const note *b = right;
    const uintptr_t of = (uintptr_t)a->file;
    const uintptr_t other = (uintptr_t)b->file;
    return of != other            ? (of > other) - (of < other)
           : a->start != b->start ? (a->start > b->start) - (a->start < b->start)
                                  : (a->code > b->code) - (a->code < b->code);
}

litryn_result litryn_language_notes_init(litryn_language_notes *n, litryn_allocator allocator)
{
    *n = (litryn_language_notes){0};
    litryn_held_names_init(&n->texts, allocator);
    return litryn_vector_init(&n->all, allocator, sizeof(note), _Alignof(note));
}

void litryn_language_notes_destroy(litryn_language_notes *n)
{
    litryn_held_names_destroy(&n->texts);
    litryn_vector_destroy(&n->all);
}

void litryn_language_notes_clear(litryn_language_notes *n)
{
    litryn_held_names_destroy(&n->texts);
    litryn_vector_clear(&n->all);
    n->ordered = 0;
}

void litryn_language_notes_settle(litryn_language_notes *n)
{
    if (n->ordered < n->all.length)
    {
        qsort(n->all.data, n->all.length, sizeof(note), by_place);
    }
    n->ordered = n->all.length;
}

const char *litryn_language_notes_find(const litryn_language_notes *n,
                                       const litryn_language_file *file, size_t start,
                                       unsigned code)
{
    const note sought = {.file = file, .start = start, .code = code};
    const note *found =
        n->ordered ? bsearch(&sought, n->all.data, n->ordered, sizeof(note), by_place) : NULL;
    return found ? found->beside : NULL;
}

litryn_result litryn_language_notes_keep(litryn_language_notes *n, const litryn_language_file *file,
                                         size_t start, unsigned code, const char *beside)
{
    note one = {.file = file, .start = start, .code = code};
    const litryn_result r = litryn_held_names_copy(&n->texts, beside, &one.beside);
    ++n->looked;
    return r == LITRYN_OK ? litryn_vector_push(&n->all, &one, sizeof(one)) : r;
}

void litryn_language_notes_follow(litryn_language_notes *n, const litryn_language_file *file,
                                  const litryn_edit_range *reread, size_t count)
{
    litryn_language_notes_settle(n);
    note *all = n->all.data;
    size_t kept = 0;
    size_t passed = 0; /* Ranges that end at the place looked at or before it, */
    size_t growth = 0; /* and what they added (modular). */
    for (size_t i = 0; i < n->all.length; ++i)
    {
        const bool its = all[i].file == file;
        for (; its && passed < count && reread[passed].end <= all[i].start; ++passed)
        {
            growth += reread[passed].length - (reread[passed].end - reread[passed].start);
        }
        if (!its || passed == count || reread[passed].start > all[i].start)
        {
            all[kept] = all[i];
            all[kept++].start += its ? growth : 0;
        }
    }
    n->all.length = kept;
    n->ordered = kept;
}
