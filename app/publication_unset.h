#ifndef LITRYN_PUBLICATION_UNSET_H
#define LITRYN_PUBLICATION_UNSET_H

#include "content_realize.h"
#include "litryn/authored.h"
#include "litryn/result.h"
#include "litryn/vector.h"
#include "native_presentation.h"

/* What stands in for text that layout failed at (LANGUAGE "Problems and their stand-ins"), as one
 * compile finds it: each composition that fails adds to it, and the next one sets the text with it.
 * It is a function of the source: every compile begins with none. */
typedef struct litryn_publication_unset
{
    litryn_vector calls; /* litryn_content_stand_in, by node. */
    litryn_vector blank; /* litryn_text_blank, apart and in order of place. */
    bool no_maths;
    litryn_content_unset unset;
    unsigned rounds;
} litryn_publication_unset;

litryn_result litryn_publication_unset_init(litryn_publication_unset *, litryn_allocator);
void litryn_publication_unset_destroy(litryn_publication_unset *);
/* More of what stands in, for a layout that failed at the paragraphs `failed` names: first the
 * calls written in them, each as its bytes; then all of their text as U+FFFD; then the call in text
 * around them as its bytes, and so on outwards. Where layout names its reason, that is the problem
 * told and the place it was found at comes before the paragraphs; where no face sets maths, each
 * formula of the document stands as U+FFFD at once. *more is false where nothing is
 * left to stand in. */
litryn_result litryn_publication_unset_add(litryn_publication_unset *,
                                           const litryn_authored_result *,
                                           const litryn_native_report *failed, bool *more);

#endif
