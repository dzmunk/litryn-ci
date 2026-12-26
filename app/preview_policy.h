#ifndef LITRYN_PREVIEW_POLICY_H
#define LITRYN_PREVIEW_POLICY_H
#include "document_evaluate.h"
/* Native editor/final-output baseline and finite evaluator policy; no ambient state. */
litryn_document_request litryn_preview_policy(const litryn_source *source,
                                              const litryn_authored_result *authored);

/* The publication graph, as litryn_publishing_build_libraries gives it, with the values of the
 * Lua-valued calls in its options (LANGUAGE §9). The build runs no Lua; when `trusted`, each
 * call it found no value for runs once, in a fresh environment of its declaring file's helpers
 * and commands under this policy's limits, and the graph is built again, until every call it
 * reaches has one. Untrusted, no Lua runs and such a call is the refusal LUA_TRUST. Every host
 * builds a graph through this, so a document with no such call builds once, as before. */
litryn_result litryn_preview_graph(litryn_allocator allocator, const litryn_source *source,
                                   litryn_source_id id, const litryn_authored_result *authored,
                                   const litryn_publishing_occurrences *occurrences,
                                   const litryn_library_bank *libraries, bool trusted,
                                   litryn_publishing_report *out);
/* The same, reading and answering the calls in the caller's `results` (NULL: a table of this
 * build's own), so a value computed for an earlier build is not run again; *ran counts the calls
 * run here. A caller keeps `results` across builds only while the Lua they read is unchanged and
 * the table has no misses: a miss names a node of the authored result it was met in. */
litryn_result litryn_preview_graph_results(litryn_allocator allocator, const litryn_source *source,
                                           litryn_source_id id,
                                           const litryn_authored_result *authored,
                                           const litryn_publishing_occurrences *occurrences,
                                           const litryn_library_bank *libraries, bool trusted,
                                           bool stand_ins, litryn_publishing_lua_values *results,
                                           const litryn_publishing_pictures *pictures, size_t *ran,
                                           litryn_publishing_report *out);
/* The graph an editor preview composes (LANGUAGE §9), drawing `pictures` (NULL: none), what
 * Lua in text made (litryn_document_semantics_pictures). Trusted, litryn_preview_graph's.
 * Untrusted, nothing runs: each Lua-valued call is a stand-in of its kind and warning NEEDS_TRUST
 * at it, and a text's calls make nothing the graph lists. When that graph refuses, the refusal is
 * the one without stand-ins, LUA_TRUST at the first such call, so a stand-in's fallout is never
 * reported as the author's. Never for output: `litryn compile` asks for --evaluate instead. */
litryn_result litryn_preview_graph_composing(litryn_allocator allocator,
                                             const litryn_source *source, litryn_source_id id,
                                             const litryn_authored_result *authored,
                                             const litryn_publishing_occurrences *occurrences,
                                             const litryn_library_bank *libraries, bool trusted,
                                             const litryn_publishing_pictures *pictures,
                                             litryn_publishing_report *out);
/* The same, its text chunks derived from `from` (litryn_publishing_build_values; NULL: made
 * whole). */
litryn_result litryn_preview_graph_deriving(
    litryn_allocator allocator, const litryn_source *source, litryn_source_id id,
    const litryn_authored_result *authored, const litryn_publishing_occurrences *occurrences,
    const litryn_library_bank *libraries, bool trusted, const litryn_publishing_pictures *pictures,
    const litryn_publishing_derivation *from, litryn_publishing_report *out);
#endif
