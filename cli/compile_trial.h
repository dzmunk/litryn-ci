#ifndef LITRYN_COMPILE_TRIAL_H
#define LITRYN_COMPILE_TRIAL_H

#include "json.h"
#include "publishing.h"
#include "watch.h"

/* One loose document. Keep the names of its other inputs and the opening Lua results.
 * The ordinary compile path reads the current bytes into a fresh bank for each check. */
typedef struct litryn_compile_scope
{
    litryn_held_names allowed;
    litryn_publishing_lua_values *values;
    uint32_t date;
    bool opened, evaluate, recorded;
    unsigned char declarations[32], uses[32];
} litryn_compile_scope;

typedef struct litryn_trial_compile
{
    litryn_compile_scope *scope;
    const litryn_vector *bytes;
    litryn_vector *pages;            /* Output: one digest of the page's paint per page. */
    litryn_watch *resources;         /* Optional: notice a save during the writer's review. */
    litryn_json_writer *diagnostics; /* Optional, an array as for compile --json. */
    const char *proof;               /* A private PDF path, NULL for --check. */
} litryn_trial_compile;

/* Use exactly the compile command's reading, composition, checks and output. */
bool litryn_compile_scope_open(litryn_compile_scope *, litryn_allocator, bool evaluate);
void litryn_compile_scope_close(litryn_compile_scope *);
bool litryn_compile_trial(const char *file, litryn_trial_compile *);

/* Compare the same paint the editor shows. */
struct litryn_native_scene;
litryn_result litryn_trial_paint(litryn_allocator, const struct litryn_native_scene *, size_t count,
                                 litryn_vector *pages);

enum
{
    LITRYN_REVIEW_PAGES = 6
};

typedef struct litryn_changed_range
{
    size_t first, last; /* Inclusive one-based page numbers. */
} litryn_changed_range;

typedef struct litryn_proof_page
{
    bool changed, shown;
} litryn_proof_page;

typedef struct litryn_page_selection
{
    litryn_vector ranges;    /* litryn_changed_range, for the writer's view of the PDF. */
    litryn_vector by_number; /* litryn_proof_page, one per page of this PDF. */
    size_t changed;          /* All changed pages, including those beyond this selection. */
    size_t count, numbers[LITRYN_REVIEW_PAGES];
} litryn_page_selection;

litryn_result litryn_trial_pages(litryn_page_selection *, litryn_vector *before,
                                 litryn_vector *after);

#endif
