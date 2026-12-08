#ifndef LITRYN_PROJECT_READER_H
#define LITRYN_PROJECT_READER_H
#include "library.h"

/* Bounded reader of the `.litryn-project` transport for a host with no JavaScript. It admits
 * exactly what apps/editor/host/project.mjs writes: canonical JSON with fixed fields, closed
 * entry paths and canonical base64, checked by exact spelling rather than re-serialization,
 * so anything noncanonical refuses. No filesystem access, evaluation or layout. */
/* No size or entry ceiling (DEVELOPMENT "No artificial limits"); the four faces are the format's.
 */
#define LITRYN_PROJECT_BYTES SIZE_MAX
#define LITRYN_PROJECT_FONT_FACES 4u

typedef enum litryn_project_outcome
{
    LITRYN_PROJECT_READ,
    LITRYN_PROJECT_MALFORMED, /* Not this format: a wrong container, field or spelling. */
    LITRYN_PROJECT_IDENTITY,  /* A listed entry is absent or its bytes differ from its pin. */
    LITRYN_PROJECT_LIMIT
} litryn_project_outcome;

typedef struct litryn_project_entry
{
    char path[96];
    unsigned char digest[32];
    unsigned char *bytes;
    size_t length, capacity;
} litryn_project_entry;

typedef struct litryn_project_library
{
    char path[LITRYN_PUBLISHING_PATH_BYTES]; /* The path a \use names. */
    const litryn_project_entry *entry;
} litryn_project_library;

/* A release face the project carries (LANGUAGE "Font catalogue"): its path under the release, as
 * the catalogue names it (`DIRECTORY/FILE`; the maths face's `stix-two-math/…`), its family and
 * that family's version. Whether it is this release's face is the host's question. */
typedef struct litryn_project_release
{
    char path[LITRYN_PUBLISHING_PATH_BYTES];
    char family[65], version[65];
    const litryn_project_entry *entry;
} litryn_project_release;

typedef struct litryn_project
{
    litryn_allocator allocator;
    litryn_project_entry *entries;
    size_t entry_count, entry_capacity;
    const litryn_project_entry *source, *profile;
    const litryn_project_entry *fonts[LITRYN_PROJECT_FONT_FACES]; /* Regular, Bold, Italic, Both. */
    litryn_project_library *libraries; /* At most one per entry, owned. */
    size_t library_count;
    litryn_project_library *assets; /* The paths declarations name; at most one per entry, owned. */
    size_t asset_count;
    litryn_project_release *catalogue; /* At most one per entry, owned. */
    size_t catalogue_count;
} litryn_project;

typedef struct litryn_project_report
{
    litryn_project_outcome outcome;
    const char *message; /* Static; NULL when READ. */
    char subject[96];    /* The entry concerned, when one is. */
} litryn_project_report;

/* A semantic refusal returns OK with the report saying why; failure and refusal leave *out empty,
 * with nothing to destroy. Bytes stay borrowed only during the call. */
litryn_result litryn_project_read(litryn_allocator, const void *bytes, size_t length,
                                  litryn_project *out, litryn_project_report *report);
void litryn_project_destroy(litryn_project *);
#endif
