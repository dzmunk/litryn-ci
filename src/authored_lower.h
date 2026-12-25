#ifndef LITRYN_AUTHORED_LOWER_H
#define LITRYN_AUTHORED_LOWER_H

#include "authored_measure.h"
#include "litryn/syntax.h"

/* Canonical lowering and bounded region lowering share source authority. */
litryn_result
litryn_authored_lower_full_measured(litryn_allocator allocator, const litryn_source *source,
                                    const litryn_syntax_tree *syntax, litryn_source_id source_id,
                                    litryn_authored_lower_measurement *out_measurement,
                                    litryn_authored_result **out_result);

/* Complete current-CST children of one owner, the Source or a Content: records [first, end). Record
 * coordinates remain revision-local and are consumed only during private update staging. The
 * result's root Content holds what full lowering gives the owner's Content over those children,
 * at any depth, when each end of the region is an edge (litryn_authored_region_edge). */
typedef struct litryn_authored_syntax_region
{
    size_t first, end, owner;
} litryn_authored_syntax_region;

/* Whether a region may start or end beside a child of this kind: one on lines of its own, so that
 * no text run and no line, which says what stands alone on it (LANGUAGE §12 "Paragraphs"), goes on
 * past the edge. */
bool litryn_authored_region_edge(litryn_syntax_kind kind);

litryn_result litryn_authored_lower_region(litryn_allocator allocator, const litryn_source *source,
                                           const litryn_syntax_tree *syntax,
                                           litryn_source_id source_id,
                                           const litryn_authored_syntax_region *region,
                                           litryn_authored_lower_measurement *measurement,
                                           litryn_authored_result **out_result);

/* One file of a composed lowering (LANGUAGE §7, Includes): its exact Source and syntax tree
 * under its own id, the entry of the file whose \\include (or `\\use`, for `artworks`) names it
 * (`parent`, or
 * LITRYN_AUTHORED_SPLICE_ROOT for the book's main file) and where that \\include starts in the
 * parent's bytes (`at`). LITRYN_AUTHORED_SPLICE_DETACHED, entry 0's only, is a session's own file
 * that no file includes (a library the book uses, read through the bank): its source entry stands
 * and nothing of it is lowered into the result. */
#define LITRYN_AUTHORED_SPLICE_ROOT UINT32_MAX
#define LITRYN_AUTHORED_SPLICE_DETACHED (UINT32_MAX - 1u)

typedef struct litryn_authored_splice
{
    const litryn_source *source;
    const litryn_syntax_tree *syntax;
    litryn_source_id id;
    litryn_u32 parent;
    size_t at;
    /* A library a file `\\use`s (LANGUAGE §7 "Project-local libraries"): only its `\\artwork`
     * declarations stand, after that `\\use` (`at`); its other declarations reach the document
     * through the library's own graph. */
    bool artworks;
} litryn_authored_splice;

/* A book's files lowered into one result: source entry k is files[k], every origin in its own
 * file's coordinates. Exactly one file is the main file (parent ROOT); every other file's root
 * children follow its parent's root child starting at `at`, depth first, so nested files stand
 * in reading order. Entry 0 is the caller's own file (the session's Source: the main file in
 * the main file's session, an included file in that file's session within its book); the
 * result borrows every other file's Source, which must outlive it unchanged. count >= 2, the
 * parents of every file but a detached entry 0 form one tree, and files with one parent are
 * given with ascending `at`. */
litryn_result litryn_authored_lower_composed(litryn_allocator allocator,
                                             const litryn_authored_splice *files, size_t count,
                                             litryn_authored_result **out_result);

#endif
