#ifndef LITRYN_STORY_FIXTURE_H
#define LITRYN_STORY_FIXTURE_H
/* Native tests over story-owned text: the wrapper, graph route and direct authority. */
#include "hyphenation_packs.h"
#include "native_presentation.h"
#include "story_document.h"
#include "story_source.h"

/* Direct text authority over one story of the graph. */
static litryn_live_native_policy story_policy(litryn_font_opentype *fonts,
                                              const litryn_publishing *graph, size_t story)
{
    return (litryn_live_native_policy){.fonts = fonts,
                                       .hyphenation = TEST_HYPHENATION,
                                       .publishing = graph,
                                       .story = story,
                                       .direct_story = true};
}

/* The policy as its story's capture takes it: with where the story stands, in `stand`, the
 * caller's to destroy. */
static inline litryn_result story_placed(const litryn_live_native_policy *given,
                                         litryn_text_stand *stand, litryn_live_native_policy *out)
{
    *stand = (litryn_text_stand){0};
    *out = *given;
    out->stand = given->publishing ? stand : NULL;
    return given->publishing ? litryn_text_stand_make(litryn_allocator_system(), given->publishing,
                                                      given->story, stand)
                             : LITRYN_OK;
}

static inline litryn_result
story_capture(litryn_allocator allocator, const litryn_document_result *document,
              const litryn_source *source, const litryn_syntax_tree *syntax,
              const litryn_authored_result *authored, litryn_u64 publication,
              const litryn_live_native_policy *given, litryn_evaluated_limits projection,
              litryn_native_presentation *out, litryn_native_report *report)
{
    litryn_text_stand stand;
    litryn_live_native_policy policy;
    litryn_result r = story_placed(given, &stand, &policy);
    r = r == LITRYN_OK
            ? litryn_native_presentation_capture(allocator, document, source, syntax, authored,
                                                 publication, &policy, projection, out, report)
            : r;
    litryn_text_stand_destroy(litryn_allocator_system(), &stand);
    return r;
}

static inline litryn_result
story_present(litryn_allocator allocator, const litryn_document_result *document,
              const litryn_source *source, const litryn_syntax_tree *syntax,
              const litryn_authored_result *authored, litryn_u64 publication,
              const litryn_live_native_policy *given, litryn_evaluated_limits projection,
              size_t html_bytes, const litryn_authored_edit_post_selection *post,
              litryn_native_presentation *out, litryn_native_report *report)
{
    litryn_text_stand stand;
    litryn_live_native_policy policy;
    litryn_result r = story_placed(given, &stand, &policy);
    r = r == LITRYN_OK
            ? litryn_native_presentation_create(allocator, document, source, syntax, authored,
                                                publication, &policy, projection, html_bytes, post,
                                                out, report)
            : r;
    litryn_text_stand_destroy(litryn_allocator_system(), &stand);
    return r;
}
#endif
