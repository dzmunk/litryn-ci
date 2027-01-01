#include "compatibility.h"
#include "release_hyphenation.h"
#include <string.h>

static litryn_compatibility_state compare(const char *current, const char *stated)
{
    return !stated                    ? LITRYN_COMPATIBILITY_UNSTATED
           : !current                 ? LITRYN_COMPATIBILITY_UNKNOWN
           : !strcmp(current, stated) ? LITRYN_COMPATIBILITY_MATCH
                                      : LITRYN_COMPATIBILITY_MISMATCH;
}

static bool differs(litryn_compatibility_state state)
{
    return state == LITRYN_COMPATIBILITY_UNSTATED || state == LITRYN_COMPATIBILITY_MISMATCH;
}

litryn_compatibility_report litryn_compatibility_check(const litryn_compatibility_identity *current,
                                                       const litryn_compatibility_identity *stated,
                                                       unsigned language_minimum,
                                                       bool require_exact_proof)
{
    litryn_compatibility_report report = {
        .language_supported = !stated->language || (stated->language >= language_minimum &&
                                                    stated->language <= current->language),
        .layout = compare(current->layout, stated->layout),
        .resources = compare(current->resources, stated->resources),
        .build = compare(current->build, stated->build),
    };
    report.refused = !report.language_supported ||
                     (require_exact_proof && (differs(report.layout) || differs(report.resources) ||
                                              differs(report.build)));
    return report;
}

/* The releases this build carries, oldest first. Each entry is data: the default family's and
 * maths face's bytes by digest (dependencies/fonts/tinos and dependencies/fonts/stix-two-math
 * manifests), its hyphenation files' (dependencies/hyphenation), and the compiled-in providers'
 * pinned versions (dependencies/harfbuzz, libunibreak and utf8proc); `litryn.compile_refusals`
 * compares each with its manifest. */
static const litryn_release releases[] = {
    {.name = "2026.1",
     .family =
         {{"Tinos-Regular.ttf", "60a0e8ef0c04dd5dd69ffe91025fa2ae5836cbd35600a82ba031977557e2cb61"},
          {"Tinos-Bold.ttf", "393269dbab8899f938db19783eca5eac92eb431f7ae0ab45b8349ca895f1a06b"},
          {"Tinos-Italic.ttf", "5942266ed398b155d7dc23e36833e7ec6be988f2439bdbeb8ef1bede808eaa91"},
          {"Tinos-BoldItalic.ttf",
           "a5de79f0fe863ea0954757acb3d47b3ccd0a930ce3dd5b97230cd3866790a06e"}},
     .math = {"STIXTwoMath-Regular.otf",
              "f2076b9f1676438439dd41e23676f5ab99056e83d6b8f8c27841591ef2ccfa72"},
     .hyphenation = "hyph-utf8 CTAN-2026.02.21",
     .shaping = "HarfBuzz 14.5.0",
     .line_breaking = "libunibreak UAX #14 revision 57",
     .unicode = "Unicode 18.0.0",
     .hyphenation_files = release_hyphenation,
     .hyphenation_file_count = sizeof(release_hyphenation) / sizeof(*release_hyphenation)},
};

const litryn_release *litryn_release_current(void)
{
    return &releases[sizeof(releases) / sizeof(releases[0]) - 1];
}

const char *litryn_release_hyphenation(const litryn_release *release, const char *name)
{
    for (size_t i = 0; i < release->hyphenation_file_count; ++i)
    {
        if (!strcmp(release->hyphenation_files[i].name, name))
        {
            return release->hyphenation_files[i].sha256;
        }
    }
    return "";
}

const litryn_release *litryn_release_named(const char *name)
{
    for (size_t i = 0; name && i < sizeof(releases) / sizeof(releases[0]); ++i)
    {
        if (!strcmp(releases[i].name, name))
        {
            return &releases[i];
        }
    }
    return NULL;
}
