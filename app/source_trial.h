/* The graph other bytes than the session's would give: what an edit proposes, read before it is
 * made. Nothing of it reaches the session. */
#ifndef LITRYN_SOURCE_TRIAL_H
#define LITRYN_SOURCE_TRIAL_H

#include "library.h"
#include "live_session.h"
#include "publishing.h"

typedef struct litryn_source_trial
{
    litryn_source *source;
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
    litryn_authored_result *authored; /* NULL when the bytes hold a syntax problem. */
    litryn_library_book book;         /* Composed with the session's other files. */
    litryn_publishing_report graph;
    bool ready;                  /* The graph composes. */
    litryn_publishing_hint hint; /* Why it does not. */
} litryn_source_trial;

/* The source id a trial's bytes are read as. */
#define LITRYN_SOURCE_TRIAL_ID UINT64_C(11105)

/* Reads `bytes` as the session's own file, beside the files it holds, and builds their graph. Lua
 * runs only when the session's grant covers all these bytes reach (SCRIPTING "Trust"). */
litryn_result litryn_source_trial_create(const litryn_live_session *, litryn_allocator,
                                         const void *bytes, size_t length,
                                         litryn_source_trial *out);
/* What the graph and the text's meaning are read from. */
const litryn_authored_result *litryn_source_trial_authored(const litryn_source_trial *);
void litryn_source_trial_destroy(litryn_source_trial *);

#endif
