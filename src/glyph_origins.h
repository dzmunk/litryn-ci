#ifndef LITRYN_GLYPH_ORIGINS_H
#define LITRYN_GLYPH_ORIGINS_H
#include "glyph_geometry.h"

/* A candidate start in page order. Only a whole, consecutive, upright run may
 * use that identity. Zero names none. */
litryn_u64 litryn_glyph_run_start(const litryn_line_compose_view *,
                                  const litryn_glyph_geometry_view *, size_t line);
litryn_u64 litryn_glyph_whole_run(const litryn_line_compose_view *,
                                  const litryn_glyph_geometry_view *, size_t line, size_t *count);
/* A whole run, or an anonymous chunk up to the next whole run in the paragraph. */
litryn_u64 litryn_glyph_chunk_at(const litryn_line_compose_view *,
                                 const litryn_glyph_geometry_view *, size_t line, size_t *count);
#endif
