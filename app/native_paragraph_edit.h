#ifndef LITRYN_NATIVE_PARAGRAPH_EDIT_H
#define LITRYN_NATIVE_PARAGRAPH_EDIT_H

#include "native_presentation.h"

/* An edit this capture takes as one paragraph's (PUBLISHING "The paragraph-local edit"):
 * the proof's two parts, and what the stages after layout take from the story's last capture by
 * it. Every record past the paragraph is the last capture's moved by one difference per kind. */
typedef struct litryn_native_paragraph_edit
{
    litryn_paragraph_edit_outcome outcome;
    /* Asked whatever the story holds: whether only the records of paragraphs each replaced by one
     * changed, every other the last one's moved (outcome stays CONTENT in a story that is not
     * plain, RECORDS for more than one), so that the hold may ask their lines alone to stand:
     * `held`, ascending, allocated as `chunks` is. */
    bool ask_alone, alone;
    size_t *held;
    size_t held_count;
    /* The story's realization was driven and every value its chunks read is the last one's
     * (litryn_content_realization_reads_kept): its headings, labels and links, and the generated
     * text reading them, are then the last capture's but for the range, so a story holding them is
     * asked as a plain one is. */
    bool reads_kept;
    /* Its input paragraphs: [paragraph, paragraph + was_count) of the last capture became
     * [paragraph, paragraph + count) of this one; every later one moved by the difference. */
    size_t paragraph, count, was_count;
    size_t first_line, line_count; /* Its display lines, the same in both. */
    litryn_i64 source, logical;    /* New less old, for every position past it. */
    /* Where the source moved from, in the last source, zero when every later paragraph's did
     * (`uniform`): one before it (an earlier mark's footnote body) stands where it stood. */
    litryn_u64 source_from;
    bool uniform;
    /* Per chunk of the new view (paragraph_count + 1): the last view's chunk writing the same
     * bytes, which is its own index before the paragraphs and moved by their difference after
     * them, SIZE_MAX for theirs. */
    size_t *chunks;
    size_t chunk_count;
} litryn_native_paragraph_edit;

/* The proof's first part, from the evaluated views alone: every paragraph's records the last ones
 * moved but those of one range of plain paragraphs, which replaced a range of plain paragraphs,
 * in a plain story whose contexts and occurrences outside the range are the last ones moved. */
/* The story's semantic lists are read by the counts their chunks carry, two compared in
 * `semantics`, never walked. */
litryn_result litryn_native_edit_records(litryn_allocator a, const litryn_native_presentation *was,
                                         const litryn_evaluated_view *now,
                                         const litryn_evaluated_run *range, bool verify,
                                         litryn_native_paragraph_edit *edit,
                                         litryn_stage_count *semantics);

/* The proof's second part, once the paragraphs are laid out: as many lines as before, each with
 * the same page, frame and extents, every other line where it stood (its paragraph's index moved
 * past the range), and every page holding none of them taken from the last display, or pending
 * (holding no records) with each line's signature the last one's. Placement is a function of
 * those alone. The range's lines are looked for on the pages whose paragraphs reach it; under
 * `verify` also over every line, which must find the same. */
litryn_result litryn_native_edit_lines(const litryn_native_presentation *was,
                                       const litryn_text_display *display, bool verify,
                                       litryn_native_paragraph_edit *edit);
#endif
