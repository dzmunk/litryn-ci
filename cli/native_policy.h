#ifndef LITRYN_NATIVE_POLICY_H
#define LITRYN_NATIVE_POLICY_H
#include "litryn/vector.h"
#include "text_layout.h"
#include <sys/stat.h>
litryn_result litryn_native_read_file(litryn_allocator, const char *, size_t, litryn_vector *,
                                      struct stat *);
bool litryn_native_point_measure(const char *, litryn_layout_unit *);
litryn_result litryn_native_strut(void *, const litryn_line_geometry_strut_request *,
                                  litryn_line_geometry_strut *);
litryn_result litryn_native_spacing(void *, const litryn_block_layout_spacing_request *,
                                    litryn_block_layout_spacing *);
#endif
