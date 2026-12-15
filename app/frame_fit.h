#ifndef LITRYN_FRAME_FIT_H
#define LITRYN_FRAME_FIT_H

#include "live_session.h"

/* Explicit snapshot actions on a finite story thread. Each composes proposed source
 * in memory through the canonical compile route and yields plain source edits; the
 * result carries no constraint and nothing reruns it. Measurement never reads a
 * browser metric or a retained publication. Which dimension may change: Fit writes
 * only the `height` of the thread's last frame; Extend adds pages and frames and the
 * one next link, and never changes an existing frame's box. */

typedef enum litryn_frame_fit_action
{
    LITRYN_FRAME_FIT_HEIGHT,
    LITRYN_FRAME_FIT_EXTEND
} litryn_frame_fit_action;

/* Wire values (fit_result low byte); the editor words each one. */
typedef enum litryn_frame_fit_outcome
{
    LITRYN_FRAME_FIT_READY,
    LITRYN_FRAME_FIT_UNCHANGED,    /* Already exact, or Extend found no overset. */
    LITRYN_FRAME_FIT_NO_FRAME,     /* Not a source frame in this graph. */
    LITRYN_FRAME_FIT_GENERATED,    /* Extend cannot copy a generated page. */
    LITRYN_FRAME_FIT_NO_TEXT,      /* The last frame would receive no lines at any height. */
    LITRYN_FRAME_FIT_NO_ROOM,      /* Overset at the tallest height its page allows. */
    LITRYN_FRAME_FIT_PAGE_BOUND,   /* Still overset after the 16-page bound. */
    LITRYN_FRAME_FIT_PAGE_CEILING, /* Still overset at the most pages a page number counts. */
    LITRYN_FRAME_FIT_COMPOSITION,  /* A proposal did not compose. */
    LITRYN_FRAME_FIT_UNAUTHORIZED, /* Measuring needs evaluation the session has not granted. */
    LITRYN_FRAME_FIT_SOURCE,       /* A value the plan must replace holds a comment. */
    LITRYN_FRAME_FIT_WORK,         /* The probe bound was reached. */
    LITRYN_FRAME_FIT_STALE         /* The measured inputs changed before commitment. */
} litryn_frame_fit_outcome;

/* Most compositions one action may run. Fit needs two plus a binary search over
 * hundredths of an inch; Extend one baseline, one at the bound and five to narrow. */
#define LITRYN_FRAME_FIT_PROBES 24u
/* Fit's grid: the smallest height step, one hundredth of an inch, rounded up. */
#define LITRYN_FRAME_FIT_GRID 100u

/* Exact inputs the plan was measured against. Fonts, policy and resources are
 * immutable for the session lifetime; the exact source holds composition settings. */
typedef struct litryn_frame_fit_binding
{
    litryn_u64 revision;
    size_t resource_count;
    bool authorized;
} litryn_frame_fit_binding;

typedef struct litryn_frame_fit_plan
{
    litryn_frame_fit_outcome outcome;
    litryn_frame_fit_binding binding;
    litryn_vector edits, bytes; /* Edits borrow bytes; empty unless READY. */
    litryn_vector measured;     /* Exact source bytes the search composed from. */
    litryn_u64 height_hundredths;
    unsigned added, probes;
} litryn_frame_fit_plan;

typedef struct litryn_frame_fit_request
{
    litryn_live_session *live;
    const litryn_publishing *graph; /* Current minimum graph of the live source. */
    const unsigned char *bytes;     /* Exact current source bytes. */
    size_t length;
    litryn_u64 revision;
    litryn_frame_fit_action action;
    const char *frame;
    bool compact;
    bool authorized;
    litryn_allocator allocator;
} litryn_frame_fit_request;

/* Runs the bounded search and leaves *out with its outcome. Semantic refusal is a
 * successful return with no edits; other results are operational failures. */
litryn_result litryn_frame_fit_measure(const litryn_frame_fit_request *,
                                       litryn_frame_fit_plan *out);
void litryn_frame_fit_plan_destroy(litryn_frame_fit_plan *);

#endif
