#ifndef LITRYN_STORY_INPUTS_H
#define LITRYN_STORY_INPUTS_H
#include "authored_reuse.h"
#include "document_evaluate.h"
#include "publishing.h"
#include "semantic_index.h"
#include "source_text.h"
#include <stdbool.h>
#include <stddef.h>

/* What the evaluation of a document's text reads, compared exactly, never hashed, with what the
 * next one would: where it is the same the evaluation stands, and where it is not the next one
 * takes what the change left of it. A publication keeps its texts' evaluations so
 * (native_publication_internal.h "Story results"), and `litryn lsp` those of the document it is
 * told of (language_evaluations.h). */

/* What an evaluation read of the inputs its document holds beside those every text reads
 * (litryn_story_inputs), as bits: only where one of these changed is that text made again. */
enum
{
    /* Every \\let value, and whether something stands in for what Lua makes: its text may show a
     * value, or what a command makes, by its name. */
    LITRYN_STORY_READS_NAMED = 1u,
    /* Every file's natural size: a command of its text ran, whose Lua may name any. */
    LITRYN_STORY_READS_FILES = 2u,
    /* The whole semantic index and every id the graph declares: its text refers to something, or
     * a command of it ran, whose Lua may. Any other reads its own numbers alone. */
    LITRYN_STORY_READS_INDEX = 4u,
    /* Which calls are run, and which stand in for a limit met before them in the document's texts
     * (litryn_document_semantics_stopped): its text holds a call. */
    LITRYN_STORY_READS_STOPPED = 8u,
    /* What every declared style gives text (litryn_story_inputs.styles): its text does not tell
     * which it was made from, or a call of it stands in as its bytes, refused for what they give.
     * Any other reads those its key lists (litryn_story_key.styles). */
    LITRYN_STORY_READS_STYLES = 16u,
    /* The natural sizes of the pictures its objects show (litryn_story_inputs.drawn). */
    LITRYN_STORY_READS_DRAWN = 32u,
    LITRYN_STORY_READS_ALL = 63u,
    /* An option of a declaration as not written, which no key tells: another composition makes the
     * result again. */
    LITRYN_STORY_READS_UNTOLD = 64u
};

/* Bytes of a story, from where its declaration starts. */
typedef struct litryn_story_range
{
    size_t start, length;
} litryn_story_range;

/* What a story's evaluation is made from (litryn_story_key_make): its declaration, as its place in
 * the text it was read from (held), and every other input of its own in `words`, the first
 * `settings` of their bytes what its evaluation reads of the document outside its text but the
 * numbers and pages, and the side of the page its text stands on; in `limits` its options' calls of
 * Lua the graph has no value for as a limit was met (litryn_story_range, in order), which a call
 * before them decides; and in `reads` and `styles` what it read of the inputs its document holds
 * (LITRYN_STORY_READS_NAMED; size_t, the places of the declared styles its text was made from),
 * which its evaluation has the last word on. Who keeps more of a story than its evaluation adds to
 * `words` what that is made from. One whose text its source has moved past, still kept at a later
 * revision than the first to see that (`left`, zero for none), holds its declaration alone
 * (litryn_story_key_settle): the current text and the last one's are all that keys hold. */
typedef struct litryn_story_key
{
    litryn_vector words, limits, styles;
    size_t settings;
    size_t numbered; /* The story's own numbers, SIZE_MAX with no entries. */
    unsigned reads;
    litryn_publishing_side side; /* litryn_publishing_alignment_side. */
    bool fitted;                 /* litryn_publishing_story_fitted. */
    bool disputed;               /* Records disputed a spot ink (litryn_publishing_view). */
    const litryn_source_text *text;
    size_t start, length;
    litryn_u64 left;
} litryn_story_key;

/* The first of a story's own inputs is its declaration; then what its evaluation reads outside its
 * text but the numbers and pages: the files' sizes, the values and the Lua readings its bytes name,
 * which follow from the source, the files and the trust alone, as does what of those its document
 * holds it reads; its page's side, which follows from the pages before it; whether its frame is as
 * wide as it; and of a repeated text its use's body and strings, but neither which copy of it this
 * is nor what it asks of its page. Only `story` of the document and its graph is asked for. The key
 * is the caller's to destroy, on failure too. */
litryn_result litryn_story_key_make(litryn_allocator, const litryn_document_request *,
                                    const litryn_publishing_view *graph, size_t story,
                                    litryn_story_key *out);
bool litryn_story_key_equal(const litryn_story_key *, const litryn_story_key *);
/* A key found equal to the current one names the current text, so the one it was read from goes. */
void litryn_story_key_follow(litryn_story_key *, const litryn_story_key *current);
/* A key as revision `revision` leaves it: its text, once its source has moved past it and an
 * earlier revision has too, gives way to a copy of its declaration alone. The key of an evaluation
 * the next revision drops is thus never copied. Unchanged where the copy cannot be made. */
litryn_result litryn_story_key_settle(litryn_story_key *, litryn_u64 revision, litryn_allocator);
/* What one result of the key's text read of its document's inputs, `made`, the key says too. */
litryn_result litryn_story_key_read(litryn_story_key *, const litryn_story_key *made);
/* And what the evaluation of its text says it read of them. */
litryn_result litryn_story_key_evaluated(litryn_story_key *, const litryn_document_result *);
void litryn_story_key_destroy(litryn_story_key *);

/* What the texts of a document read beside their own keys: every one of them `shared`, of the rest
 * those whose keys say so (LITRYN_STORY_READS_NAMED, litryn_story_key.styles). */
typedef struct litryn_story_inputs
{
    litryn_allocator allocator;
    size_t references;
    /* Every root declaration but the stories, pages and flows, the libraries and what the text sets
     * out from. Nothing of what a style gives text alone, but where it is one more than text
     * follows (litryn_publishing_style.beyond_text), a library's or one the document stands in. Who
     * keeps more than evaluations adds what all of that is made from. */
    litryn_vector shared;
    litryn_vector named; /* The \\let values, and whether what Lua makes is stood in for. */
    litryn_vector files; /* Every file's natural size. */
    /* What each declared style gives text, one after another, and where each ends (size_t): the
     * options of its declaration that text alone reads, and the values those name. */
    litryn_vector styles, style_ends;
    /* What size each artwork and drawn picture has in text, which follows from the graph and the
     * sizes its automatic frames were given: the name its readers know it by, whether it has one
     * and the size, in order. */
    litryn_vector drawn;
    litryn_vector ids;  /* litryn_publishing_element_names */
    litryn_u64 stopped; /* litryn_content_stand_ins.since, of the document's semantics. */
    /* The semantic index's its texts read, held; a story's own entries are found in them. */
    const litryn_semantic_numbers *numbers;
} litryn_story_inputs;

/* Those that follow from the source, the files and the trust alone: all but `ids` and `numbers`.
 * One reference. */
litryn_result litryn_story_inputs_create(litryn_allocator, const litryn_document_request *,
                                         const litryn_publishing_view *graph,
                                         litryn_story_inputs **out);
/* And those: of the index the document reads. */
litryn_result litryn_story_inputs_index(litryn_story_inputs *,
                                        const litryn_content_document_context *);
litryn_story_inputs *litryn_story_inputs_hold(litryn_story_inputs *);
void litryn_story_inputs_release(litryn_story_inputs *); /* NULL is a no-op. */
/* Whether what every text reads beside its own key is the same in both, false with NULL; *same is
 * what only some read that is, too, as their keys say it (litryn_story_key.reads). */
bool litryn_story_inputs_same(const litryn_story_inputs *, const litryn_story_inputs *,
                              unsigned *same);
/* The same of those that follow from the source, the files, the trust and the sizes its automatic
 * frames were given, and what gives text something else in the one than in the other: the declared
 * styles and the pictures' sizes, appended to `renewed` by name
 * (litryn_content_drive_request.renewed). */
litryn_result litryn_story_inputs_settled(const litryn_story_inputs *, const litryn_story_inputs *,
                                          bool *shared, unsigned *settled, litryn_vector *renewed);

/* Whether an evaluation stands: whether it read, in the document of inputs `was`, what the one
 * with `key` in that of inputs `now` reads, the two alike but in what `same` does not name
 * (litryn_story_inputs_same). */
bool litryn_story_stands(const litryn_story_key *kept, const litryn_story_inputs *was,
                         const litryn_story_inputs *now, unsigned same,
                         const litryn_story_key *key);
/* The part of that its document's inputs decide, of a key's `reads` and `styles`. */
bool litryn_story_reads_stand(const litryn_story_key *kept, const litryn_story_inputs *was,
                              const litryn_story_inputs *now, unsigned same);

/* A story's evaluation as the next one finds it. */
typedef struct litryn_story_evaluation
{
    litryn_story_key key;
    size_t start;                       /* Its declaration's source start then. */
    const litryn_text_sequence *chunks; /* Its itemization's, held (litryn_text_reuse). */
    /* The authored result it was made from, whole (litryn_authored_reuse_share): what changed in
     * its text since is read from that and the present one, whatever edits lie between. NULL where
     * that one shares nothing with a later one. */
    litryn_authored_result *authored;
} litryn_story_evaluation;

/* What the story's next evaluation may take of the one that made `document` from `authored`. */
litryn_result litryn_story_evaluation_keep(litryn_story_evaluation *,
                                           const litryn_document_result *document,
                                           const litryn_authored_result *authored);
void litryn_story_evaluation_destroy(litryn_story_evaluation *);
/* Whether one made from `authored` may take anything of it: a node of its text is found again there
 * (litryn_authored_reuse_related). False with NULL. */
bool litryn_story_follows(const litryn_story_evaluation *, const litryn_authored_result *authored);

/* What a story's evaluation sets out from: an earlier one, of a document where what every text
 * reads was what it is now, the view made of it, the revision it stood at, which of the values, the
 * files and the calls not run are now as it was made with, and the names of the styles and the
 * pictures that are not (litryn_story_inputs_settled; NULL for none). */
typedef struct litryn_story_from
{
    const litryn_story_evaluation *evaluation; /* NULL for none. */
    const litryn_evaluated_view *view;         /* NULL: only the chunks are taken. */
    litryn_u64 revision;
    unsigned settled;
    const litryn_vector *renewed;
} litryn_story_from;

/* Sets in the request what the evaluation of its document's story takes of the earlier one, and
 * that it records its chunks for the one after it, made with `chunks`, which outlives them: the
 * earlier one's, where it follows that (litryn_story_follows); and, where that can be stated
 * (litryn_story_change), what changed since, read into `changes`, which the request borrows. `key`
 * is the story's now. */
litryn_result litryn_story_take(litryn_document_request *request,
                                const litryn_publishing_view *graph, const litryn_story_key *key,
                                const litryn_story_from *from, litryn_allocator chunks,
                                litryn_authored_changes *changes);

#endif
