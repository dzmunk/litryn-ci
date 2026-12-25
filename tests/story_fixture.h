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
#endif
