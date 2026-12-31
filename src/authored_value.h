#ifndef LITRYN_AUTHORED_VALUE_H
#define LITRYN_AUTHORED_VALUE_H

#include "litryn/authored.h"
#include "litryn/vector.h"
#include "semantic_flow.h"

/* Whether `issue` makes what it is in no part of what holds it, and is told there, so that nothing
 * is told of the whole for want of it: an error of the syntax, something not written or not
 * finished, or a command that has no place there. */
static inline bool litryn_authored_told(const litryn_authored_issue *issue)
{
    return issue->domain == LITRYN_AUTHORED_ISSUE_SYNTAX ||
           (issue->domain == LITRYN_AUTHORED_ISSUE_LOWERING &&
            issue->code == LITRYN_AUTHORED_LOWERING_PLACE);
}

/* Whether `node` or what it holds has such an issue. Without `bodies` the text a call holds in
 * braces is not looked at. */
litryn_result litryn_authored_told_within(litryn_allocator, const litryn_authored_result *,
                                          litryn_authored_handle node, bool bodies, bool *out);

/* A node of a text whose problem lies in what it holds: it reads as written. */
static inline bool litryn_authored_container(litryn_authored_kind kind)
{
    return kind == LITRYN_AUTHORED_CONTENT || kind == LITRYN_AUTHORED_PARAGRAPH ||
           kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR;
}

/* Whether what is written makes `node` of a text, `n` that node, stand as its bytes (LANGUAGE
 * "Problems and their stand-ins"): an invalid region, a missing node, one with an issue of its own,
 * braces that open no command's body, or a construct, `call` what it is, short of a part it does
 * not close without. `call` is NULL for one whose name says first what it is. */
bool litryn_authored_stands_as_bytes(const litryn_authored_result *, litryn_authored_handle node,
                                     const litryn_authored_node_info *n,
                                     const litryn_authored_construct_info *call);

/* Whether `node` is a Text of white space alone: what stands beside a cell written as one, a call
 * on its own lines, or the one block that wraps a text. (Between the parts of a body that holds no
 * text white space is no Text: litryn_command_holds_parts.) */
litryn_result litryn_authored_blank_text(const litryn_source *source, litryn_source_id id,
                                         const litryn_authored_result *authored,
                                         litryn_authored_handle node, bool *out);

/* The call that is all a text holds beside blank text, null where there is another item or none.
 * `passed` tells of a child of `text` whether it stands as if not written. */
litryn_result
litryn_authored_only_call(const litryn_source *source, litryn_source_id id,
                          const litryn_authored_result *authored, litryn_authored_handle text,
                          bool (*passed)(const void *user, litryn_authored_handle child),
                          const void *user, litryn_authored_handle *out);

/* What a node holds: one of its children, or behind them the target of one of its entries. */
typedef struct litryn_authored_part
{
    litryn_authored_handle node; /* Null for none. */
    bool entry, body;            /* `body`: a call's text in braces. */
    litryn_authored_origin at;
} litryn_authored_part;

/* Part `i` of node `h`, `n` that node; false for one without bytes of its own. */
bool litryn_authored_part_read(const litryn_authored_result *authored, litryn_authored_handle h,
                               const litryn_authored_node_info *n, size_t i,
                               litryn_authored_part *out);
/* The first of `h`'s parts that holds every byte of `at`, and which it is: its node null and
 * SIZE_MAX for none. */
size_t litryn_authored_part_at(const litryn_authored_result *authored, litryn_authored_handle h,
                               const litryn_authored_node_info *n, litryn_authored_origin at,
                               litryn_authored_part *out);

/* Internal staging operation: append decoded String fragments, preserving the
 * caller's prefix on refusal/error. UTF-8 is strict; escaped NUL is data. Fragment
 * suppliers remain inspectable through the original String handle. No source
 * reparse, property-specific normalization or implicit Symbol conversion.
 * With a budget, each fragment charges max(source spelling bytes, decoded UTF-8
 * bytes) before append/validation; NULL keeps the unbounded authored profile.
 * source_bytes counts actual literal copies, not predecoded escape admission.
 * Decoded length is the successful vector-length delta. Budget work is retained
 * on refusal; valid/source_bytes outputs publish only on LITRYN_OK. */
litryn_result litryn_authored_decode_string(const litryn_source *source, litryn_source_id id,
                                            const litryn_authored_result *authored,
                                            litryn_authored_handle value,
                                            litryn_flow_budget *budget, litryn_vector *bytes,
                                            size_t *source_bytes, bool *valid);

/* Whether a link's target written as a String is an address, which names its scheme (`https:`,
 * `mailto:`): no id holds a colon. */
bool litryn_link_address(const unsigned char *bytes, size_t length);

/* The source bytes a String's decoded bytes [start, start + length) come from, so a problem
 * inside a value is located at its own bytes: from the fragment holding the first to the one
 * holding the last (an escape's whole spelling); the String's whole origin when they reach past
 * its decoded end or it is no plain String. */
litryn_result litryn_authored_string_span(const litryn_authored_result *authored,
                                          litryn_authored_handle value, size_t start, size_t length,
                                          litryn_authored_origin *out);

/* Whether a String's literal bytes hold a run that is no text, and where the first is: its source
 * bytes, the run maximal within its fragment, as text's stand-in for one is (LANGUAGE "Problems
 * and their stand-ins", 3380). A value holding one is a value in error at those bytes. */
litryn_result litryn_authored_string_malformed(const litryn_source *source, litryn_source_id id,
                                               const litryn_authored_result *authored,
                                               litryn_authored_handle value, bool *found,
                                               litryn_authored_origin *out);

/* A list option's value read as a list (LANGUAGE "Values"): a sequence's entries in order,
 * or one item written without brackets, which is the list of that one item; `[]` is empty. The
 * one place a list option admits its short form: each reader then admits each item as its own.
 * `bare` says the value is that one item, `value` the value as written. */
typedef struct litryn_authored_list
{
    litryn_authored_handle value;
    size_t count;
    bool bare;
} litryn_authored_list;

litryn_result litryn_authored_list_read(const litryn_authored_result *authored,
                                        litryn_authored_handle value, litryn_authored_list *out);

/* Item `index` of a list litryn_authored_list_read read: an entry's target, or the bare item. */
litryn_result litryn_authored_list_item(const litryn_authored_result *authored,
                                        const litryn_authored_list *list, size_t index,
                                        litryn_authored_handle *out);
#endif
