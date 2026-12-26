#ifndef LITRYN_EDIT_FIXTURE_H
#define LITRYN_EDIT_FIXTURE_H

#include "edit_map.h"

/* Flat edits supplied by the fixture that constructs the next input.
 * The full independent computation must agree across the retained gaps. */
static litryn_edit_range fixture_change(const void *ranges, size_t i)
{
    const litryn_edit_range *changes = ranges;
    return changes[i];
}

#endif
