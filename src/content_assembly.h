#ifndef LITRYN_CONTENT_ASSEMBLY_H
#define LITRYN_CONTENT_ASSEMBLY_H

#include "command_binding.h"
#include "content_realize.h"

/* VM-independent, operation-local assembly. Source and supplied values remain
 * borrowed and immutable until realization finishes. No executable callback is
 * stored. next() suspends at an actual reached invocation; supply() resumes with
 * its completed value. A completed assembly is a frozen occurrence/event forest. */
typedef struct litryn_content_assembly litryn_content_assembly;

/* Where one walk may stop and another go on: before an event (litryn_assembly_event.place). */
typedef enum litryn_assembly_place
{
    LITRYN_ASSEMBLY_NOWHERE,
    LITRYN_ASSEMBLY_CHILD, /* Before a child, the gap before it read. */
    LITRYN_ASSEMBLY_GAP,   /* Before a gap whose line holds something already. */
    LITRYN_ASSEMBLY_LINE,  /* Before a gap whose line holds nothing: its first end separates. */
    LITRYN_ASSEMBLY_NOTE,  /* Before a body asks for the next note it collects. */
    LITRYN_ASSEMBLY_ENTRY  /* Before the next entry a \\contents lists. */
} litryn_assembly_place;

/* An open body: the text's own Content, or a node entered inside it; `collected`: a note, entered
 * by the body before it, which collects it. */
typedef struct litryn_assembly_level
{
    litryn_authored_handle node;
    size_t occurrence;
    bool collected;
} litryn_assembly_level;

/* A part of a text to walk by itself: a child of its own Content or of a body in it, or what of one
 * stands behind a body in it (`after`) and before another (`upto`), neither of them nor what they
 * hold; null: from its start, to its end. Where one of the two is in a note, its mark is where that
 * stands in the child: the part has what is before or behind the mark, and that much of the note.
 */
typedef struct litryn_assembly_part
{
    litryn_authored_handle node, after, upto;
} litryn_assembly_part;

typedef struct litryn_assembly_request
{
    litryn_content_document_context document;
    litryn_u64 revision, identity;
    size_t source_length, calls;
    litryn_content_realize_limits limits;
    /* Of a walk that goes on inside a text (litryn_content_assembly_step): the bodies open there,
     * the text's own first, each with its occurrence and in a child of the one before it, and the
     * place, one of the events' of the innermost, before which it goes on, numbering occurrences
     * from `occurrence`. None: from the text's start. */
    const litryn_assembly_level *open;
    size_t open_count;
    litryn_assembly_place place;
    size_t at, occurrence;
    /* Of a walk of a part of a text by itself, then of the body of each note met in it or in such a
     * body, in the order they were met, whatever would collect it. Here document.story is a
     * written story, before placement. NULL: the text's walk. */
    const litryn_assembly_part *alone;
} litryn_assembly_request;

typedef enum litryn_assembly_outcome
{
    LITRYN_ASSEMBLY_READY,
    LITRYN_ASSEMBLY_NEEDS_CALL,
    LITRYN_ASSEMBLY_COMPLETE,
    LITRYN_ASSEMBLY_MULTIPLE_SETUP,
    LITRYN_ASSEMBLY_UNSUPPORTED,
    LITRYN_ASSEMBLY_CYCLE,
    LITRYN_ASSEMBLY_LIMIT
} litryn_assembly_outcome;

typedef struct litryn_assembly_work
{
    litryn_flow_budget flow;
    size_t root_children, authored, native, references, calls, reused_calls;
    size_t gap_bytes, preamble_bytes, occurrences, depth, allocations, peak_bytes;
} litryn_assembly_work;

typedef struct litryn_assembly_report
{
    litryn_assembly_outcome outcome;
    litryn_authored_handle setup, second_setup, subject;
    litryn_authored_origin setup_origin, second_setup_origin;
    /* Of the subject: its call, the occurrence it stands in, and that one's node, null in what a
     * call made. */
    size_t call, parent;
    litryn_authored_handle within;
    /* Of the call asked for: a problem in text (LANGUAGE "Problems and their stand-ins"), whose
     * stand-in answers it and nothing in which is read. */
    bool problem;
    litryn_flow_limit limit;
    litryn_assembly_work work;
} litryn_assembly_report;

typedef struct litryn_assembly_call
{
    litryn_authored_handle invocation;
    litryn_authored_origin whole;
    size_t parent_call; /* First demand ancestry; SIZE_MAX at document flow. */
    /* As its answer gave them, `issue` with `found`. */
    const litryn_content_value *value;
    const litryn_command_binding *inputs;
    bool problem, found;
    litryn_content_issue issue;
    size_t first_binding, binding_count;
} litryn_assembly_call;

/* What an asked call is answered with, borrowed as long as the assembly and what is realized from
 * it: a value whose generator's command says which call it is, its identity one more than the
 * call's index; what the call read, NULL for a stand-in, and each Content of that where it is
 * written, copied here, as the issue is but for its label. */
typedef struct litryn_assembly_answer
{
    const litryn_content_value *value;
    const litryn_command_binding *inputs;
    bool problem;                      /* A stand-in for a problem. */
    const litryn_content_issue *issue; /* That problem where answering found it, else NULL. */
    const litryn_content_binding *bindings;
    size_t binding_count;
} litryn_assembly_answer;

typedef enum litryn_assembly_event_kind
{
    LITRYN_ASSEMBLY_ENTER,
    LITRYN_ASSEMBLY_SPACE,
    LITRYN_ASSEMBLY_SEPARATOR,
    LITRYN_ASSEMBLY_HEADING_END,
    /* The body `parent` collects notes: before the body of each, and once past the last. The
     * text's outermost Content collects its footnotes after its last child, an \\endnotes the
     * endnotes met since the one before it (litryn_assembly_event.endnotes). */
    LITRYN_ASSEMBLY_NOTES,
    /* The \\contents `parent` was entered: its entries, no nodes of the text, are each made here
     * by the walk's reader, which knows them. */
    LITRYN_ASSEMBLY_ENTRIES
} litryn_assembly_event_kind;

typedef struct litryn_assembly_event
{
    litryn_assembly_event_kind kind;
    bool authored, invocation, has_reference;
    /* A note's second ENTER, where \\endnotes collects it or after its text: its body, after its
     * number. A generated note's names its first ENTER's occurrence, its mark, in `mark`. */
    bool collected;
    bool again;    /* ENTER: it holds what the part walked by itself begins behind, before it. */
    bool endnotes; /* NOTES: an \\endnotes', not the text's footnotes. */
    /* What it stands at: a byte of the text's own body. The first event of a gap has the gap's
     * start, a child's ENTER its own, the text's the start of its body, a NOTES the end of what
     * collects it, an ENTRIES the end of its \\contents; those in a note's body, where that is
     * collected, stand before what collects it. NOWHERE: no place of its own, or in what is
     * written elsewhere or shown there by a call. */
    litryn_assembly_place place;
    size_t at;
    size_t mark;
    /* ENTER: what names it where it stands in what a call made, the call itself the first. */
    litryn_semantic_made made;
    size_t reference_call; /* Namespace introducing the carried reference. */
    litryn_authored_handle node;
    litryn_content_handle native;
    litryn_content_reference reference;
    size_t value, call, occurrence, parent, edge, depth;
    litryn_authored_origin origin; /* SPACE/SEPARATOR: actual structural trivia. */
} litryn_assembly_event;

litryn_result litryn_content_assembly_create(litryn_allocator allocator,
                                             const litryn_assembly_request *request,
                                             litryn_content_assembly **out);
/* What of the document's `stand_ins` is of a node, NULL for none. */
const litryn_content_stand_in *
litryn_content_stand_in_of(const litryn_content_document_context *document,
                           litryn_authored_handle node);
/* Whether a node met in a document's text (a litryn_content_document_context) is a problem that
 * stands as its bytes, a call to no command of the document's graph among them: what typography
 * asks (litryn_typography_request.is_problem). */
litryn_result litryn_content_is_problem(const void *document, litryn_allocator allocator,
                                        litryn_authored_handle node, bool *out);
/* Whether a node met in a document's text is a call the walk asks evaluation for that is no problem
 * as it is written: a command's, or one to no command. */
litryn_result litryn_content_is_call(const litryn_content_document_context *document,
                                     litryn_allocator allocator, litryn_authored_handle node,
                                     bool *out);
/* Whether a text leaves out a child of its: the call of a page written in it, or a paragraph
 * holding only one, which makes no event. */
litryn_result litryn_content_assembly_skips(const litryn_content_document_context *document,
                                            litryn_authored_handle node, bool *out);
litryn_result litryn_content_assembly_next(litryn_content_assembly *assembly,
                                           litryn_assembly_report *out);
/* The call the report asks for, answered. An answer that is another call's, or says of it what the
 * document does not, is INVALID_ARGUMENT, the call still asked for. */
litryn_result litryn_content_assembly_supply(litryn_content_assembly *,
                                             const litryn_assembly_answer *);
void litryn_content_assembly_destroy(litryn_content_assembly *assembly);
/* Inspection never advances traversal. Invalid queries preserve outputs. */
litryn_result litryn_content_assembly_report(const litryn_content_assembly *assembly,
                                             litryn_assembly_report *out);
litryn_result litryn_content_assembly_request(const litryn_content_assembly *assembly,
                                              litryn_assembly_request *out);
/* The walk read as it goes, in place of litryn_content_assembly_next and _event: its next event,
 * kept no longer, and *more false past its last. A call to supply or a refusal leaves *more false
 * and the report's outcome saying so. */
litryn_result litryn_content_assembly_step(litryn_content_assembly *assembly,
                                           litryn_assembly_event *out, bool *more);
/* A walk that goes on inside a text does not know the notes before it: after each NOTES event it is
 * told the next, an authored note's node, or null where none is left. */
litryn_result litryn_content_assembly_note(litryn_content_assembly *assembly,
                                           litryn_authored_handle node);
size_t litryn_content_assembly_event_count(const litryn_content_assembly *assembly);
litryn_result litryn_content_assembly_event(const litryn_content_assembly *assembly, size_t index,
                                            litryn_assembly_event *out);
litryn_result litryn_content_assembly_call(const litryn_content_assembly *assembly, size_t index,
                                           litryn_assembly_call *out);

#endif
