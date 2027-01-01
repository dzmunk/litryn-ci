/* What is wrong with a numbered semantic index: the problems its pieces hold, labels shared,
 * endnotes nothing collects and references to nothing, found again only when what they are read
 * from changed. */
#include "semantic_numbers.h"
#include <stdlib.h>
#include <string.h>

#define TRY(expr) \
    do \
    { \
        const litryn_result status_ = (expr); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

void litryn_semantic_diagnosis_drop(diagnosis *d)
{
    if (d && !--d->holders)
    {
        const litryn_allocator a = d->allocator;
        litryn_vector_destroy(&d->findings);
        litryn_vector_destroy(&d->names);
        litryn_held_text_destroy(&d->text);
        litryn_deallocate(a, d, sizeof(*d), _Alignof(diagnosis));
    }
}

static litryn_result find_problem(diagnosis *d, litryn_semantic_issue issue, litryn_u64 identity,
                                  size_t at, finding_of of)
{
    finding f = {.issue = issue, .identity = identity, .at = at, .of = of};
    TRY(litryn_held_text_copy(&d->text, issue.label, &f.issue.label));
    return litryn_vector_append(&d->findings, &f, 1);
}

/* An entry with a label, by its piece and number there. */
typedef struct labelled
{
    const litryn_semantic_entry *entry;
    litryn_u64 identity;
    size_t at;
} labelled;

static bool label_before(const void *context, size_t a, size_t b)
{
    const labelled *all = context;
    const int compare = strcmp(all[a].entry->label, all[b].entry->label);
    return compare ? compare < 0 : a < b;
}

/* Every label two elements share, or that names one of the graph's, at each but its first. */
static litryn_result shared_labels(const litryn_driver_sequence *pieces, diagnosis *d,
                                   litryn_semantic_elements elements)
{
    litryn_driver_reader reader = {0};
    const size_t count = litryn_driver_sequence_count(pieces);
    litryn_vector all;
    litryn_vector order;
    TRY(litryn_vector_init(&all, d->allocator, sizeof(labelled), _Alignof(labelled)));
    TRY(litryn_vector_init(&order, d->allocator, sizeof(size_t), _Alignof(size_t)));
    litryn_result r = LITRYN_OK;
    for (size_t i = litryn_driver_sequence_find_flagged(pieces, 0, HAS_LABEL);
         r == LITRYN_OK && i < count;
         i = litryn_driver_sequence_find_flagged(pieces, i + 1, HAS_LABEL))
    {
        const piece *p = piece_at(pieces, &reader, i);
        for (size_t k = 0; r == LITRYN_OK && k < p->entry_count; ++k)
        {
            const labelled l = {p->entries + k, p->from.identity, k};
            if (named(l.entry->label))
            {
                r = litryn_vector_append(&order, &all.length, 1);
                r = r == LITRYN_OK ? litryn_vector_append(&all, &l, 1) : r;
            }
        }
    }
    if (r == LITRYN_OK && order.length)
    {
        litryn_semantic_sort_places(order.data, order.length, all.data, label_before);
    }
    const labelled *l = all.data;
    const size_t *o = order.data;
    for (size_t i = 0; r == LITRYN_OK && i < order.length; ++i)
    {
        const char *label = l[o[i]].entry->label;
        if ((i && !strcmp(l[o[i - 1]].entry->label, label)) ||
            (elements.declared && elements.declared(elements.context, label)))
        {
            r = find_problem(
                d, (litryn_semantic_issue){.kind = LITRYN_SEMANTIC_DUPLICATE_LABEL, .label = label},
                l[o[i]].identity, l[o[i]].at, OF_ENTRY);
        }
    }
    litryn_vector_destroy(&order);
    litryn_vector_destroy(&all);
    return r;
}

/* The first endnote no \\endnotes after it in its text collects, of each text. */
static litryn_result uncollected_endnotes(const litryn_semantic_numbers *n, diagnosis *d)
{
    const litryn_u64 either = HAS(LITRYN_SEMANTIC_NOTE) | HAS(LITRYN_SEMANTIC_ENDNOTES);
    litryn_driver_reader reader = {0};
    for (size_t s = 0; s < n->stories.length; ++s)
    {
        size_t first;
        size_t end;
        if (!litryn_semantic_story_pieces(n->pieces, s, &first, &end))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        bases before;
        bases last;
        (void)litryn_driver_sequence_bases(n->pieces, first, before);
        (void)litryn_driver_sequence_bases(n->pieces, end, last);
        /* What stands before the last \\endnotes is collected. */
        first = last[COUNT_COLLECTORS] > before[COUNT_COLLECTORS]
                    ? litryn_driver_sequence_find(n->pieces, COUNT_COLLECTORS,
                                                  last[COUNT_COLLECTORS] - 1)
                    : first;
        const piece *held = NULL;
        size_t at = 0;
        for (size_t i = litryn_driver_sequence_find_flagged(n->pieces, first, either); i < end;
             i = litryn_driver_sequence_find_flagged(n->pieces, i + 1, either))
        {
            const piece *p = piece_at(n->pieces, &reader, i);
            for (size_t k = 0; k < p->entry_count; ++k)
            {
                const litryn_semantic_entry *e = p->entries + k;
                if (e->kind == LITRYN_SEMANTIC_ENDNOTES)
                {
                    held = NULL;
                }
                else if (!held && e->kind == LITRYN_SEMANTIC_NOTE && e->level == 2)
                {
                    held = p;
                    at = k;
                }
            }
        }
        if (held)
        {
            TRY(find_problem(d,
                             (litryn_semantic_issue){.kind = LITRYN_SEMANTIC_ENDNOTE_UNCOLLECTED},
                             held->from.identity, at, OF_ENTRY));
        }
    }
    return LITRYN_OK;
}

/* What is wrong with a reference, LITRYN_SEMANTIC_LABEL_OPTION for nothing. */
static litryn_semantic_issue_kind reference_problem(const litryn_semantic_index *x,
                                                    const litryn_semantic_reference *ref,
                                                    litryn_semantic_elements elements)
{
    const litryn_semantic_entry *target =
        ref->url ? NULL : litryn_semantic_find_label(x, ref->label);
    if (!target)
    {
        /* A `\\ref` or `\\link` may name a page, frame, story or paginate too: a reference reads
         * its page, and a link leads there (LANGUAGE §12). */
        return ref->url || (elements.declared && elements.declared(elements.context, ref->label))
                   ? LITRYN_SEMANTIC_LABEL_OPTION
                   : LITRYN_SEMANTIC_MISSING_TARGET;
    }
    /* Not output, so nothing to lead to or number from (LANGUAGE §12); or it asks for a number its
     * target does not have (LANGUAGE §8 "\ref"), never its title in a number's place, never
     * nothing; or for a title it does not: an equation, a figure or table with no caption. */
    return target->non_printing ? LITRYN_SEMANTIC_NON_PRINTING_TARGET
           : ref->numbered && !litryn_semantic_labelled(x, target)
               ? LITRYN_SEMANTIC_UNNUMBERED_TARGET
           : ref->titled && !named(target->title) ? LITRYN_SEMANTIC_UNTITLED_TARGET
                                                  : LITRYN_SEMANTIC_LABEL_OPTION;
}

/* Everything wrong with the index: what its pieces hold, then what only the whole tells. */
static litryn_result diagnose_all(const litryn_semantic_index *x, diagnosis *d,
                                  litryn_semantic_elements elements)
{
    const litryn_semantic_numbers *n = x->numbers;
    const size_t count = litryn_driver_sequence_count(n->pieces);
    litryn_driver_reader reader = {0};
    for (size_t i = litryn_driver_sequence_find_flagged(n->pieces, 0, HAS_ISSUE); i < count;
         i = litryn_driver_sequence_find_flagged(n->pieces, i + 1, HAS_ISSUE))
    {
        const piece *p = piece_at(n->pieces, &reader, i);
        for (size_t k = 0; k < p->issue_count; ++k)
        {
            TRY(find_problem(d, p->issues[k], p->from.identity, k, OF_ISSUE));
        }
    }
    TRY(uncollected_endnotes(n, d));
    for (size_t i = d->deferred ? count
                                : litryn_driver_sequence_find_flagged(n->pieces, 0, HAS_UNMARKED);
         i < count; i = litryn_driver_sequence_find_flagged(n->pieces, i + 1, HAS_UNMARKED))
    {
        const piece *p = piece_at(n->pieces, &reader, i);
        for (size_t k = 0; k < p->entry_count; ++k)
        {
            if (p->entries[k].unmarked)
            {
                TRY(find_problem(
                    d, (litryn_semantic_issue){.kind = LITRYN_SEMANTIC_UNNUMBERED_FOOTNOTE},
                    p->from.identity, k, OF_ENTRY));
            }
        }
    }
    TRY(shared_labels(n->pieces, d, elements));
    for (size_t i = d->deferred ? count
                                : litryn_driver_sequence_find_flagged(n->pieces, 0, HAS_REFERENCE);
         i < count; i = litryn_driver_sequence_find_flagged(n->pieces, i + 1, HAS_REFERENCE))
    {
        const piece *p = piece_at(n->pieces, &reader, i);
        for (size_t k = 0; k < p->reference_count; ++k)
        {
            const litryn_semantic_issue_kind kind =
                reference_problem(x, p->references + k, elements);
            if (kind != LITRYN_SEMANTIC_LABEL_OPTION)
            {
                TRY(find_problem(
                    d, (litryn_semantic_issue){.kind = kind, .label = p->references[k].label},
                    p->from.identity, k, OF_REFERENCE));
            }
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_semantic_diagnose(litryn_semantic_index *x, litryn_semantic_numbers *n,
                                       const diagnosis *last, bool faces, bool deferred,
                                       litryn_semantic_elements elements)
{
    const bool reads_names =
        (litryn_driver_sequence_flags(n->pieces) & (HAS_LABEL | HAS_REFERENCE)) != 0;
    litryn_vector names;
    TRY(litryn_vector_init(&names, n->allocator, 1, 1));
    litryn_result r =
        reads_names && elements.names ? elements.names(elements.context, &names) : LITRYN_OK;
    const bool stands = last && faces && last->deferred == deferred && last->named == reads_names &&
                        (!reads_names || elements.names) && last->names.length == names.length &&
                        (!names.length || !memcmp(last->names.data, names.data, names.length));
    if (r != LITRYN_OK || stands)
    {
        litryn_vector_destroy(&names);
        if (r == LITRYN_OK)
        {
            n->found = (diagnosis *)last;
            ++n->found->holders;
        }
        return r;
    }
    void *memory = NULL;
    r = litryn_allocate(n->allocator, sizeof(diagnosis), _Alignof(diagnosis), &memory);
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&names);
        return r;
    }
    diagnosis *d = memory;
    *d = (diagnosis){.allocator = n->allocator,
                     .holders = 1,
                     .names = names,
                     .deferred = deferred,
                     .named = reads_names};
    litryn_held_text_init(&d->text, n->allocator);
    r = litryn_vector_init(&d->findings, n->allocator, sizeof(finding), _Alignof(finding));
    r = r == LITRYN_OK ? diagnose_all(x, d, elements) : r;
    if (r != LITRYN_OK)
    {
        litryn_semantic_diagnosis_drop(d);
        return r;
    }
    n->found = d;
    return LITRYN_OK;
}
