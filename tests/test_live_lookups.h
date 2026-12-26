#ifndef LITRYN_TEST_LIVE_LOOKUPS_H
#define LITRYN_TEST_LIVE_LOOKUPS_H

#include <stdbool.h>
#include <stddef.h>

#include "live_session.h"
#include "native_presentation.h"

/* Whether the ends found of each paragraph of the story `owner` shows are those a reading of all
 * its stops gives; `asked` counts the paragraphs. */
bool test_paragraph_ends_agree(const litryn_live_session *s,
                               const litryn_native_presentation *owner, size_t *asked);

#endif
