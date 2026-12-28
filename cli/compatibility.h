#ifndef LITRYN_COMPATIBILITY_H
#define LITRYN_COMPATIBILITY_H
#include <stdbool.h>
#include <stddef.h>

/* Four separate identities (PUBLISHING_SDK "Project and profile fields"). Source acceptance needs
 * only the language; exact proof reproduction needs all four. A build difference never refuses
 * ordinary source, and nothing migrates. */
typedef struct litryn_compatibility_identity
{
    unsigned language;  /* Source-language version; zero when the caller states none. */
    const char *layout; /* Layout semantics and defaults profile; NULL when unstated. */
    /* Hex digest of the fonts, images and hyphenation data used and of the providers; NULL while a
     * running engine has not composed, so has not asked for all of them. */
    const char *resources;
    const char *build; /* Hex digest of exact first-party inputs and compiler. */
} litryn_compatibility_identity;

typedef enum litryn_compatibility_state
{
    LITRYN_COMPATIBILITY_UNSTATED,
    LITRYN_COMPATIBILITY_MATCH,
    LITRYN_COMPATIBILITY_MISMATCH,
    LITRYN_COMPATIBILITY_UNKNOWN /* Stated, and not known yet of the running engine. */
} litryn_compatibility_state;

typedef struct litryn_compatibility_report
{
    bool language_supported;
    litryn_compatibility_state layout, resources, build;
    bool refused; /* Exact proof was required and an identity differs or is unstated. */
} litryn_compatibility_report;

/* Pure comparison against the running engine's language window and identities. An
 * unsupported language always refuses; other differences refuse only when exact proof
 * reproduction was requested. */
litryn_compatibility_report litryn_compatibility_check(const litryn_compatibility_identity *current,
                                                       const litryn_compatibility_identity *stated,
                                                       unsigned language_minimum,
                                                       bool require_exact_proof);

/* A Litryn release (LANGUAGE §7, P10): the bundled data that decides pages besides the source,
 * chosen as a tool setting like a compiler, never in the document. A build carries the data of
 * the releases it lists; the default family's four faces, the maths face and the hyphenation data
 * are files read at run time, so a release pins their bytes, while its shaping and line-breaking
 * data are compiled in and named here. Its font catalogue (font_catalogue.h) pins each face's
 * bytes and records each family's version; a host reads only those bytes. */
typedef struct litryn_release_file
{
    const char *name;   /* File name, as --font-dir, --math-font and --hyphenation give it. */
    const char *sha256; /* Lowercase hex digest: a face's of its bytes, a hyphenation file's the one
                         * it ends with, of all before. */
} litryn_release_file;

typedef struct litryn_release
{
    const char *name;              /* "2026.1": a year and its release in that year. */
    litryn_release_file family[4]; /* Default family: Regular, Bold, Italic, BoldItalic. */
    litryn_release_file math;      /* The maths face. */
    const char *hyphenation, *shaping, *line_breaking, *unicode;
    const litryn_release_file *hyphenation_files; /* In the order of their names. */
    size_t hyphenation_file_count;
} litryn_release;

/* The release this build composes with when none is chosen: its newest. */
const litryn_release *litryn_release_current(void);
/* The release of this name, or NULL when this build carries no such release's data. */
const litryn_release *litryn_release_named(const char *name);
/* The digest a release pins its hyphenation file of this name to; "" when it has none. */
const char *litryn_release_hyphenation(const litryn_release *, const char *name);
#endif
