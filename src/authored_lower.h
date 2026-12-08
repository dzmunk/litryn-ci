#ifndef LITRYN_AUTHORED_LOWER_H
#define LITRYN_AUTHORED_LOWER_H

#include "authored_measure.h"

/* Canonical lowering and bounded region lowering share source authority. */
litryn_result
litryn_authored_lower_full_measured(litryn_allocator allocator, const litryn_source *source,
                                    const litryn_syntax_tree *syntax, litryn_source_id source_id,
                                    litryn_authored_lower_measurement *out_measurement,
                                    litryn_authored_result **out_result);

typedef enum litryn_authored_region_site
{
    LITRYN_AUTHORED_REGION_SOURCE_ROOT = 0,
    LITRYN_AUTHORED_REGION_CONTENT
} litryn_authored_region_site;

/* Complete current-CST children of one SOURCE/CONTENT owner. Record coordinates
 * remain revision-local and are consumed only during private update staging. */
typedef struct litryn_authored_syntax_region
{
    size_t first, end, owner;
    litryn_authored_region_site site;
} litryn_authored_syntax_region;

litryn_result litryn_authored_lower_region(litryn_allocator allocator, const litryn_source *source,
                                           const litryn_syntax_tree *syntax,
                                           litryn_source_id source_id,
                                           const litryn_authored_syntax_region *region,
                                           litryn_authored_lower_measurement *measurement,
                                           litryn_authored_result **out_result);

/* One file of a composed lowering (LANGUAGE_12 §7, Includes): its exact Source and syntax tree
 * under its own id, the entry of the file whose \\include names it (`parent`, or
 * LITRYN_AUTHORED_SPLICE_ROOT for the book's main file) and where that \\include starts in the
 * parent's bytes (`at`). */
#define LITRYN_AUTHORED_SPLICE_ROOT UINT32_MAX

typedef struct litryn_authored_splice
{
    const litryn_source *source;
    const litryn_syntax_tree *syntax;
    litryn_source_id id;
    litryn_u32 parent;
    size_t at;
} litryn_authored_splice;

/* A book's files lowered into one result: source entry k is files[k], every origin in its own
 * file's coordinates. Exactly one file is the main file (parent ROOT); every other file's root
 * children follow its parent's root child starting at `at`, depth first, so nested files stand
 * in reading order. Entry 0 is the caller's own file (the session's Source: the main file in
 * the main file's session, an included file in that file's session within its book); the
 * result borrows every other file's Source, which must outlive it unchanged. count >= 2, the
 * parents form one tree, and files with one parent are given with ascending `at`. */
litryn_result litryn_authored_lower_composed(litryn_allocator allocator,
                                             const litryn_authored_splice *files, size_t count,
                                             litryn_authored_result **out_result);

#endif
