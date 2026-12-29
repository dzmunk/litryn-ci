#ifndef LITRYN_CONTENT_CALLS_H
#define LITRYN_CONTENT_CALLS_H

#include "command_binding.h"
#include "text_sequence.h"

/* The calls a story shows, a problem standing in for itself among them (LANGUAGE "Problems and
 * their stand-ins"), numbered in the order its text first meets them. What each is, what it read,
 * where it stands in the text and what it lets be edited there are held with the occurrences made
 * with them (litryn_text_nodes), numbered from the first of each kind held there and placed from
 * where the text stands: an edit before them changes none. They are read by value, every number the
 * story's and every position the document's. */

/* A reader's place among a text's occurrences and calls, zero before its first read: reading what
 * is held with the last costs a constant, any other the index's depth. It borrows the text. */
typedef struct litryn_content_cursor
{
    litryn_text_cursor chunk;
    /* The nodes last read, of which text and where in it, and how much of each kind of what is
     * called comes before theirs. */
    const litryn_text_sequence *of;
    const litryn_text_nodes *nodes;
    litryn_text_base base;
    size_t before[LITRYN_TEXT_CALLED];
} litryn_content_cursor;

typedef struct litryn_content_call
{
    litryn_u64 identity; /* One more than its number: what it was given and what it made name it. */
    litryn_authored_handle invocation;
    litryn_authored_origin whole, name, header;
    bool library; /* A library's command, whose code is in that library's file. */
    bool problem; /* No command ran: it stands in for one. */
    litryn_command_bytes definition; /* The name of the declaration called, */
    size_t ordinal;                  /* and which of the document's that is. */
    size_t first_field, field_count;
    size_t appearances; /* So often the text shows it. */
} litryn_content_call;

/* An input as its call read it. The source a Content comes from is the text's own, not told. */
typedef struct litryn_content_field
{
    litryn_command_bytes name;
    litryn_command_type type;
    bool ordered, has_default;
    litryn_command_input input;
    litryn_command_value default_value;
    size_t call;
    size_t appearances; /* So often the text shows its Content, read-only or not. */
} litryn_content_field;

/* The placement of a call: `parent` is the placement of the call it belongs to (SIZE_MAX for none),
 * the one it stands in, or in a generated note's body, which stands apart from its mark
 * (doc.footnote, doc.endnote), the mark's. The placements [self, end) stand in it. */
typedef struct litryn_content_component
{
    size_t call, occurrence, parent, end;
} litryn_content_component;

/* A declaration that what stands in it is an input's Content, edited where that is written
 * (doc.forward); `repeated` where the text shows that Content elsewhere too, or nowhere. */
typedef struct litryn_content_forwarded
{
    size_t occurrence, component, call, field;
    litryn_authored_handle content;
    bool repeated;
} litryn_content_forwarded;

/* A problem nothing but answering a call, or laying out what stands there, finds: `kind` a
 * litryn_semantic_issue_kind and `code` its own, at `origin`, `label` what it names, "" for
 * nothing. */
typedef struct litryn_content_issue
{
    unsigned kind, code;
    litryn_authored_origin origin;
    const char *label;
} litryn_content_issue;

/* Where an occurrence stands among the calls, each SIZE_MAX for none, as in ordinary prose: its
 * nearest enclosing placement, its explicit enclosing declaration (not inferred provenance), and
 * the call its content came through. */
typedef struct litryn_content_placement
{
    size_t component, forward, reference_call;
} litryn_content_placement;

static inline litryn_content_placement litryn_content_unplaced(void)
{
    return (litryn_content_placement){SIZE_MAX, SIZE_MAX, SIZE_MAX};
}

/* Number `i` of its kind, less than litryn_text_sequence_called. */
litryn_content_call litryn_content_call_at(const litryn_text_sequence *, litryn_content_cursor *,
                                           size_t i);
/* The number of the `i`th of its calls that stand for a problem (LITRYN_TEXT_PROBLEMS), the cursor
 * brought to its nodes: only theirs are read. */
size_t litryn_content_problem_at(const litryn_text_sequence *, litryn_content_cursor *, size_t i);
litryn_content_field litryn_content_field_at(const litryn_text_sequence *, litryn_content_cursor *,
                                             size_t i);
litryn_content_component litryn_content_component_at(const litryn_text_sequence *,
                                                     litryn_content_cursor *, size_t i);
litryn_content_forwarded litryn_content_forward_at(const litryn_text_sequence *,
                                                   litryn_content_cursor *, size_t i);
litryn_content_issue litryn_content_issue_at(const litryn_text_sequence *, litryn_content_cursor *,
                                             size_t i);
/* Whether two texts show the same calls, everything they hold of each the same. */
bool litryn_content_calls_equal(const litryn_text_sequence *, const litryn_text_sequence *);

/* What nodes hold of calls, the first of their others (litryn_text_nodes.others). */
typedef struct litryn_content_called
{
    litryn_content_call *calls;
    litryn_content_component *components;
    litryn_content_forwarded *forwards;
    litryn_content_field *fields;
    litryn_content_issue *issues;
    unsigned char *bytes;
} litryn_content_called;

/* A number of a kind as nodes hold it, from the first they hold, and the story's again; SIZE_MAX
 * for none. One before that first is bound to its place: it is `bound`. */
size_t litryn_content_called_number(size_t number, size_t first, bool *bound);
size_t litryn_content_called_number_at(size_t held, size_t first);

/* What a call is made from: the generator of the value it is shown as, whose command names it, and
 * what it read, NULL for a stand-in. Borrowed until the text is cut after it is met. */
typedef struct litryn_content_call_input
{
    const litryn_content_generator *generator;
    const litryn_command_binding *inputs;
    bool problem;                      /* It stands in for one, */
    const litryn_content_issue *issue; /* found as it was answered: NULL where it was known. */
} litryn_content_call_input;

/* A call as the text being made holds it: its record and its inputs', the first of which has the
 * story's number `first_field`. NULL for one it does not hold. */
typedef struct litryn_content_tally
{
    litryn_content_call *call;
    litryn_content_field *fields;
    size_t first_field;
} litryn_content_tally;

/* The calls a realization meets, every number the story's: those since the last cut, and where
 * those it met before are held, whose appearances it still counts. */
typedef struct litryn_content_calls
{
    size_t before[LITRYN_TEXT_CALLED]; /* So many come before the last cut. */
    litryn_vector calls, components, forwards, fields, issues;
    size_t problems; /* So many of the calls stand for one. */
    size_t bytes;    /* So many they name. */
    size_t open; /* The innermost placement open, whose `end` is the one round it, or SIZE_MAX. */
    litryn_vector tallies; /* litryn_content_tally: of each call cut, from number `tallied` on. */
    size_t tallied;
} litryn_content_calls;

litryn_result litryn_content_calls_init(litryn_content_calls *, litryn_allocator);
void litryn_content_calls_destroy(litryn_content_calls *);
/* Call `number` met: the next one, made from `input`, or one met before, which appears again. */
litryn_result litryn_content_calls_meet(litryn_content_calls *, size_t number,
                                        const litryn_content_call_input *input);
/* A problem found where the text now is, borrowed as a call's input is. */
litryn_result litryn_content_calls_issue(litryn_content_calls *, const litryn_content_issue *);
/* The bytes of the document's own that the calls met and the problems found since the last cut were
 * written over, from the first to past the last; false where none was. */
bool litryn_content_calls_span(const litryn_content_calls *, size_t *start, size_t *end);
/* Until the next is met or the text is cut. */
litryn_content_tally litryn_content_calls_of(const litryn_content_calls *, size_t number);
/* Open a placement inside the innermost open one; *number its own. */
litryn_result litryn_content_calls_open(litryn_content_calls *, litryn_content_component,
                                        size_t *number);
/* Close the innermost placement, if any. */
void litryn_content_calls_close(litryn_content_calls *);
/* The innermost open; NULL for none. */
const litryn_content_component *litryn_content_calls_innermost(const litryn_content_calls *);
litryn_result litryn_content_calls_forward(litryn_content_calls *, litryn_content_forwarded,
                                           size_t *number);
/* What nodes holding those of `held` (NULL: none) and those since the cut take for them, and room
 * made for their tallies. */
litryn_result litryn_content_calls_extent(litryn_content_calls *, const litryn_text_nodes *held,
                                          size_t *bytes);
/* These written at `block`, of that extent and aligned as max_align_t, for the nodes `n`, which
 * take the place of `held` in a chunk standing at `position`, the first of them the story's
 * `occurrence`th: cut from here. */
void litryn_content_calls_cut(litryn_content_calls *, const litryn_text_nodes *held,
                              size_t position, size_t occurrence, unsigned char *block,
                              litryn_text_nodes *n, litryn_content_called *out);
/* After chunks taken by the build: `called` of each kind come before what is next. */
void litryn_content_calls_taken(litryn_content_calls *, const size_t called[LITRYN_TEXT_CALLED]);

#endif
