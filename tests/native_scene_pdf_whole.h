/* A scene's whole PDF, its pages added as an output adds them. */
#ifndef LITRYN_TESTS_NATIVE_SCENE_PDF_WHOLE_H
#define LITRYN_TESTS_NATIVE_SCENE_PDF_WHOLE_H

#include "native_scene.h"

/* PDF/X-4 where made at a `time`. Failure leaves *out and *work as they were. */
static litryn_result scene_pdf_whole(const litryn_native_scene *scene, litryn_allocator a,
                                     const int64_t *time, litryn_text_svg_limits limits,
                                     litryn_vector *out, litryn_text_svg_work *work)
{
    litryn_native_scene_sheets sheets;
    litryn_result r = litryn_native_scene_sheets_get(scene, &sheets);
    litryn_native_scene_pdf_file *file = NULL;
    r = r == LITRYN_OK ? litryn_native_scene_pdf_begin(scene, NULL, a, time, limits, &file) : r;
    for (size_t at = 0; r == LITRYN_OK && at < sheets.count;)
    {
        const size_t count = litryn_native_scene_pages_step(sheets.count, at);
        r = litryn_native_scene_pdf_add(file, scene, count);
        at += count;
    }
    r = r == LITRYN_OK ? litryn_native_scene_pdf_end(file, out, work) : r;
    litryn_native_scene_pdf_destroy(file);
    return r;
}

#endif
