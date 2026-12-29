#ifndef LITRYN_GLYPH_ORIGINS_H
#define LITRYN_GLYPH_ORIGINS_H
#include "glyph_geometry.h"

/* The composition's lines as glyph runs, read in composition order whatever the pages do with
 * them; `line` is a composition line below the composition's line count. */

/* A candidate start: the id of the run whose first line `line` is. Only a whole, upright run,
 * placed or overset as one, may use that identity. Zero names none. */
litryn_u64 litryn_glyph_run_start(const litryn_line_compose_view *, size_t line);
litryn_u64 litryn_glyph_whole_run(const litryn_line_compose_view *,
                                  const litryn_glyph_geometry_view *, size_t line, size_t *count);
/* A whole run, or an anonymous chunk up to the next whole run in the paragraph. */
litryn_u64 litryn_glyph_chunk_at(const litryn_line_compose_view *,
                                 const litryn_glyph_geometry_view *, size_t line, size_t *count);
#endif
