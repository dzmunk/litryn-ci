#ifndef LITRYN_LANGUAGE_PROJECT_H
#define LITRYN_LANGUAGE_PROJECT_H
#include "json.h"
#include "language_files.h"
#include "language_service.h"
#include <stdbool.h>
#include <stddef.h>

/* A document as its editor has it: a main file with the files it includes and uses, each as the
 * client has it open, else as it is on disk, and what is wrong in each of them: what
 * `litryn compile --check` finds without setting a page. No Lua of a document's is run. */
typedef struct litryn_language_project litryn_language_project;

litryn_result litryn_language_project_create(litryn_allocator, litryn_language_files *,
                                             litryn_language_file *main,
                                             litryn_language_project **out);
void litryn_language_project_destroy(litryn_language_project *);
const litryn_language_file *litryn_language_project_main(const litryn_language_project *);
/* Whether `file` is its main file, or one it includes or uses as it was last read. */
bool litryn_language_project_holds(const litryn_language_project *, const litryn_language_file *);

/* A file was edited, by `edited`, or (NULL) opened or closed: nothing to a document that does not
 * name it. */
void litryn_language_project_touch(litryn_language_project *, litryn_language_file *,
                                   const litryn_text_transition *edited);
/* Looks at each file read from the disk: one that changed there has the document read anew. */
void litryn_language_project_look(litryn_language_project *);

/* Whether it has to be read again; whether a text of it has to be evaluated since it was; and
 * whether that, or an image has to be looked at. */
bool litryn_language_project_stale(const litryn_language_project *);
bool litryn_language_project_evaluates(const litryn_language_project *);
bool litryn_language_project_waiting(const litryn_language_project *);
/* Reads what changed, and finds what can be told without evaluating a text; what the last
 * evaluation found stays where the edits since left it. A failure leaves it stale. */
litryn_result litryn_language_project_read(litryn_language_project *);
/* Evaluates one more text, or looks at one more image: *news when every text is evaluated by now or
 * an image is refused. A failure leaves that to do again. */
litryn_result litryn_language_project_go_on(litryn_language_project *, bool *news);

/* The problems of one of its files, in order, as an array of the protocol's Diagnostic. */
litryn_result litryn_language_project_tell(const litryn_language_project *,
                                           const litryn_language_file *, litryn_line_unit,
                                           litryn_json_writer *);
/* Whether a name a file of it uses is declared in none: the file may be part of another document.
 */
bool litryn_language_project_undeclared(const litryn_language_project *);
/* Test hook: how many places of problems it has looked at for what they add to a problem's text
 * (litryn_language_notes). */
size_t litryn_language_project_looked(const litryn_language_project *);
/* Test hook: how often it has read its document whole for the graph
 * (litryn_publishing_report.builds). */
size_t litryn_language_project_graphs(const litryn_language_project *);
/* Test hook: how many texts it has evaluated, and how many of them with nothing taken of what an
 * evaluation before left (litryn_language_evaluations). */
size_t litryn_language_project_evaluated(const litryn_language_project *, size_t *whole);
/* The names one of its files can write: the document's, or for a library its own; NULL before they
 * were read. */
const litryn_language_scope *litryn_language_project_names(const litryn_language_project *,
                                                           const litryn_language_file *);
/* One of its texts, at the `path` it is named by, as litryn_language_host gives it to `file`. */
litryn_language_text litryn_language_project_text(const litryn_language_project *,
                                                  const litryn_language_file *file,
                                                  const char *path);
/* What the document was read as, `*of` the text that it was read from, as litryn_language_host
 * gives it: NULL for none. */
const litryn_publishing *litryn_language_project_graph(const litryn_language_project *,
                                                       litryn_language_text *of);
/* What stands in a folder of the document's, as litryn_language_host lists it. */
litryn_result litryn_language_project_list(const litryn_language_project *, const char *folder,
                                           litryn_vector *out);
#endif
