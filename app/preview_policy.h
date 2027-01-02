#ifndef LITRYN_PREVIEW_POLICY_H
#define LITRYN_PREVIEW_POLICY_H
#include "document_evaluate.h"
/* Native editor/final-output baseline and finite evaluator policy; no ambient state. */
litryn_document_request litryn_preview_policy(const litryn_source *source,
                                              const litryn_authored_result *authored);

/* The publication graph, as litryn_publishing_build_values gives it, with the values of the
 * Lua-valued calls in its options (LANGUAGE §9). The build runs no Lua; when `trusted`, each
 * call it found no value for runs once, in a fresh environment of its declaring file's helpers
 * and commands under this policy's limits, and the graph is built again, until every call it
 * reaches has one. They are read from `values` and answered there, so a caller keeps one table
 * for every graph it builds while the Lua they read is unchanged. NULL: a table of this build's
 * own. Untrusted, no Lua runs and such a call is the refusal LUA_TRUST. Every host builds a graph
 * through this or the next, so a document with no such call builds once. */
litryn_result litryn_preview_graph(litryn_allocator allocator, const litryn_source *source,
                                   litryn_source_id id, const litryn_authored_result *authored,
                                   const litryn_library_bank *libraries,
                                   const litryn_library_book *book, bool trusted,
                                   litryn_publishing_lua_values *values,
                                   litryn_publishing_report *out);
/* The graph an editor preview composes (LANGUAGE §9), at `occurrences`, drawing `pictures` (NULL:
 * none), what Lua in text made (litryn_document_semantics_pictures), its text chunks derived from
 * `from` (litryn_publishing_build_values; NULL: made whole). Trusted, litryn_preview_graph's.
 * Untrusted, nothing runs: each Lua-valued call is a stand-in of its kind and warning NEEDS_TRUST
 * at it, none of them in `values`, and a text's calls make nothing the graph lists. When that
 * graph refuses, the refusal is the one without stand-ins, LUA_TRUST at the first such call, so a
 * stand-in's fallout is never reported as the author's. Never for output: `litryn compile` asks
 * for --evaluate instead. */
litryn_result litryn_preview_graph_composing(
    litryn_allocator allocator, const litryn_source *source, litryn_source_id id,
    const litryn_authored_result *authored, const litryn_publishing_occurrences *occurrences,
    const litryn_library_bank *libraries, const litryn_library_book *book, bool trusted,
    litryn_publishing_lua_values *values, const litryn_publishing_pictures *pictures,
    const litryn_publishing_derivation *from, litryn_publishing_report *out);
#endif
