#ifndef LITRYN_DOCUMENT_TOOLS_H
#define LITRYN_DOCUMENT_TOOLS_H

#include "compile_trial.h"
#include "platform.h"

/* A path comes only from the user's command line. The tools work in UTF-8 byte ranges of the
 * source file, never in the text of the generated page. */
typedef struct litryn_proposal
{
    litryn_vector original, changes, candidate, proof, comparison;
    litryn_watch resources;
    bool resources_changed;
    size_t trial, revision;
    litryn_platform_status proof_status;
    litryn_page_selection pages;
    size_t shown, shown_changed;
} litryn_proposal;

typedef struct litryn_tool_document
{
    const char *path;
    litryn_allocator allocator;
    litryn_vector bytes;
    size_t revision;
    litryn_platform_status status;
    litryn_compile_scope scope;
    litryn_vector pages;
    size_t compared, serial;
    litryn_proposal pending;
} litryn_tool_document;

bool litryn_tool_open(litryn_tool_document *, const char *path, litryn_allocator, bool evaluate);
void litryn_tool_close(litryn_tool_document *);
bool litryn_tool_refresh(litryn_tool_document *);
void litryn_tool_baseline(litryn_tool_document *);
void litryn_proposal_destroy(litryn_proposal *);

/* Each operation returns true on success and otherwise says why in the same writer. */
typedef bool litryn_tool_call(litryn_tool_document *, const litryn_json *, size_t args,
                              litryn_json_writer *);
litryn_tool_call litryn_tool_lookup;
litryn_tool_call litryn_tool_outline;
litryn_tool_call litryn_tool_read;
litryn_tool_call litryn_tool_check;
/* Only a successful page call returns PNG bytes in place of text. */
litryn_tool_call litryn_tool_page;
litryn_tool_call litryn_tool_suggest;
/* suggest validates and describes the requested write. Only the transport can finish it. */
void litryn_tool_question(const litryn_tool_document *, litryn_json_writer *);
bool litryn_tool_apply(litryn_tool_document *, litryn_json_writer *);
#endif
