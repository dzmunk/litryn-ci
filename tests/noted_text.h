#ifndef LITRYN_NOTED_TEXT_H
#define LITRYN_NOTED_TEXT_H
#include "litryn/source.h"
#include "test.h"
#include "text_flow.h"

/* A text's fragments itemized with a margin note in its line between each two. */
static bool itemize_noted(const litryn_source *source, const litryn_typography_result *typography,
                          litryn_text_itemize_report *out)
{
    litryn_text_flow_builder b = {.source = source};
    CHECK(litryn_text_flow_init(&b, litryn_allocator_system(), typography) == LITRYN_OK);
    for (size_t i = 0; i < litryn_typography_fragment_count(typography); ++i)
    {
        litryn_typography_fragment text;
        CHECK(litryn_typography_get_fragment(typography, i, &text) == LITRYN_OK);
        if (i)
        {
            const litryn_text_object note = {.margin = LITRYN_TEXT_EDGE_OUTSIDE,
                                             .notation = (const unsigned char *)""};
            CHECK(litryn_text_flow_inline_object(&b, &text, (litryn_authored_origin){0}, &note,
                                                 NULL, 0) == LITRYN_OK);
        }
        CHECK(litryn_text_flow_fragment(&b, &text) == LITRYN_OK);
    }
    CHECK(litryn_text_flow_finish(&b) == LITRYN_OK);
    CHECK(litryn_text_itemization_seal(b.result) == LITRYN_OK);
    litryn_vector_destroy(&b.log);
    *out = b.report;
    out->result = b.result;
    return true;
}
#endif
