/* The native publication's state and the calls its files make into each other: the publication
 * (native_publication.c), its story store (native_story_store.c), the keys
 * (native_publication_keys.c, native_publication_geometry.c), the sizing of its flows
 * (native_publication_flow.c) and its output (native_publication_output.c). */
#ifndef LITRYN_NATIVE_PUBLICATION_INTERNAL_H
#define LITRYN_NATIVE_PUBLICATION_INTERNAL_H

#include "authored_reuse.h"
#include "driver_rows.h"
#include "native_publication.h"
#include "page_answers.h"
#include "page_packet.h"
#include "page_paint.h"
#include "source_text.h"
#define TRY(x) \
    do \
    { \
        litryn_result r_ = (x); \
        if (r_ != LITRYN_OK) \
        { \
            return r_; \
        } \
    } while (0)
typedef struct litryn_story_result litryn_story_result;
typedef struct litryn_story_state litryn_story_state;
typedef struct litryn_copies litryn_copies;

typedef struct publication_child
{
    litryn_native_presentation *native; /* Its own, NULL while it shows a result's. */
    /* A text owner's: a reference held on what it captured or reuses. A copy's is held by the
     * publication's copies. */
    litryn_story_result *shared;
    litryn_paragraph_reuse *plans; /* A reference on a retained one's (its entry's). */
    /* What the scene reads; NULL for a copy not made yet (litryn_copies). */
    const litryn_native_presentation *current;
    bool retained; /* Bound to an earlier revision: no authority. */
    size_t first;  /* The first of the publication's stories that shows it: a copy's may be one
                    * before it. */
    litryn_authored_origin declaration; /* Its declaration's place in this revision. */
    size_t written;                     /* The same story for all its copies in this publication. */
    litryn_text_moved moved;            /* From its place in the revision it was captured in. */
    const char *id;                     /* Its story's, held in the publication's names. */
    size_t page; /* A repeated text's page (one story for each); SIZE_MAX for a source story. */
} publication_child;

struct litryn_native_publication
{
    litryn_allocator caller, allocator;
    size_t live, peak, cap;
    bool limited;
    /* A complete output: its buffer, with the litryn_section_piece it refers to outside it, the
     * buffers (litryn_vector) they stand in, the packet and the writer's filled ones, and its
     * pages. */
    litryn_vector children, html;
    const litryn_source_text *source; /* Its revision's, held. */
    litryn_authored_origin setup;     /* Its document's (litryn_evaluated_setup). */
    litryn_vector pieces, held;
    litryn_page_body *body;
    /* Sections: their header (all zero for none), their whole length and the
     * segments standing for the rest, each held (litryn_section_segment): a stretch equal to one
     * of the last publication's is that segment. */
    unsigned char sections_header[LITRYN_SECTIONS_HEADER];
    size_t sections_length;
    litryn_vector segments;
    /* The packet they refer to, what makes its units' bytes from this publication's records, and
     * the page last read (litryn_native_publication_entry_bytes). NULL for sections that hold every
     * byte. */
    litryn_page_packet *packet;
    litryn_packet_writer *writer;
    size_t packet_page;
    litryn_document_semantics *semantics;
    litryn_native_scene *scene;
    /* What a retained story needs to become current, but its graph, which is the caller's. */
    litryn_native_publication_request request;
    litryn_native_digits digits; /* That request's, where the caller's had some. */
    /* One per story, in storage sized to them (DEVELOPMENT "No artificial limits"): where it stands
     * and the presentation the scene reads of it, which outlive the scene
     * (litryn_native_scene_text). */
    litryn_vector texts;
    litryn_publication_retention *retention;
    litryn_publication_reuse reuse;
    bool glyph_runs;
    bool one_buffer; /* The complete output's same-build control: no pieces. */
    /* The names its issues and its children hold, for as long as it lives. */
    litryn_held_text names;
    /* What is wrong with its texts besides what the shown ones tell
     * (litryn_native_publication_issues): the options of declarations a text read as not written
     * (litryn_semantic_issue), and the repeated texts of which no page shows the result that tells
     * it (publication_child: `current` and `moved` alone). */
    litryn_vector left_out, unshown;
    /* Page references (LANGUAGE §12): the table this publication composed with, owned so a
     * story recomposed later reads the same values, and every value its stories read (each with
     * its reference's origin in this revision), which the compile compares with where the targets
     * were set. story_reads is one story's evaluation's scratch. */
    litryn_vector page_table, page_reads, story_reads;
    litryn_semantic_pages pages;
    /* Each page field in a text owner's own text (page_field), with the line it was set on. */
    litryn_vector fields;
    /* The keys its table, its reads and its fields hold. */
    litryn_held_text page_names;
    /* Which results its pages show of the texts artworks repeat on them; NULL without any. */
    litryn_copies *copies;
    /* While it is produced, with a story store: what its composition leaves there. */
    litryn_story_state *left;
};

/* Where the publication's story `story` stands in it, from the start of its production on. */
static inline const litryn_text_stand *story_stand(const litryn_native_publication *p, size_t story)
{
    return &((const litryn_native_scene_text *)p->texts.data)[story].stand;
}

/* What capture read from its evaluated input, kept so a retained story debits exactly as cold. */
typedef struct capture_input
{
    size_t paragraphs, items, mappings, bytes;
} capture_input;

/* What a result read of the inputs its composition holds beside those every result reads
 * (litryn_story_inputs), as bits: only where one of these changed is that result made again. */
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
    LITRYN_STORY_READS_ALL = 31u,
    /* An option of a declaration as not written, which no key tells: another composition makes the
     * result again. */
    LITRYN_STORY_READS_UNTOLD = 32u
};

/* Bytes of a story, from where its declaration starts. */
typedef struct litryn_story_range
{
    size_t start, length;
} litryn_story_range;

/* What a story's result was made from (litryn_native_publication_story_key): its declaration, as
 * its place in the text it was read from (held), and every other input of its own in `words`, the
 * first `settings` of their bytes what its evaluation reads of the document outside its text but
 * the numbers and pages (litryn_native_publication_settings_key), and the side of the page its text
 * stands on; in `limits` its options' calls of Lua the graph has no value for as a limit was met
 * (litryn_story_range, in order), which a call before them decides; and in `reads` and `styles`
 * what it read of the inputs its composition holds (LITRYN_STORY_READS_NAMED; size_t, the places of
 * the declared styles its text was made from), which its evaluation has the last word on. One whose
 * text its source has moved past, still kept at a later revision's publication
 * than the first to see that (`left`, zero for none), holds its declaration alone
 * (litryn_story_key_settle): the current text and the last publication's are all that keys hold. */
typedef struct litryn_story_key
{
    litryn_vector words, limits, styles;
    size_t settings;
    size_t numbered; /* The story's own numbers, SIZE_MAX with no entries. */
    unsigned reads;
    litryn_publishing_side side; /* litryn_publishing_alignment_side; in `words` too. */
    bool disputed;               /* Records disputed a spot ink (litryn_publishing_view). */
    const litryn_source_text *text;
    size_t start, length;
    litryn_u64 left;
} litryn_story_key;

/* What a story's capture sets out from: a result, the revision it stood at, which of the values,
 * the files and the calls not run are now as it was made with (LITRYN_STORY_READS_NAMED,
 * LITRYN_STORY_READS_FILES, LITRYN_STORY_READS_STOPPED), and the declared styles that now give text
 * something else (size_t, their places, ascending; NULL for none). `result` is NULL for nothing. */
typedef struct litryn_story_last
{
    struct litryn_story_result *result;
    litryn_u64 revision;
    unsigned settled;
    const litryn_vector *styles;
} litryn_story_last;

/* Story results.
 *
 * A story result is what one story's evaluation and capture produced: display, inspection and edit
 * geometry, retained between publications when every input it depends on is byte-equal. Its key
 * (native_publication_keys.c) is those inputs, compared exactly, never hashed: the story's own
 * declaration; the values it names; its frames and their geometry; and, held and compared once for
 * its whole composition (litryn_story_inputs), every root declaration other than stories, pages and
 * flows, plus pages, resources, fonts and the hyphenation packs' generation, and of what only some
 * results read, that which its key says it did: a command's Lua may read any of it.
 *
 * Handles and source offsets inside a result are those of its capture, and handles do not survive
 * an authored update, so a retained result grants nothing. Paint, hit testing and the reader's
 * packet use its geometry, which holds only logical positions. Anything needing authority makes the
 * story current first (litryn_native_publication_story_current), from the current source.
 *
 * A compile composes the publication once or more: again for each pass over its page references,
 * and again beside the objects whose wraps reach another text. What each of those compositions left
 * (litryn_story_state) is one value, never changed once the composition ended, and the same
 * composition of the next compile sets out from it: it then reads what that one read but for the
 * edit, where the composition before it read other pages. Only a compile whose publication is kept
 * replaces them (litryn_story_store_commit), so one that fails leaves nothing to put back. */
struct litryn_story_result
{
    litryn_allocator allocator; /* Its store's, which it may outlive. */
    size_t references;
    size_t continuing; /* The entries that hold it as the one their story's captures continue. */
    litryn_native_publication *charged; /* The publication whose budget its capture charges. */
    size_t bytes, peak;                 /* Live and highest live during capture. */
    litryn_native_presentation native;
    litryn_document_report document;
    litryn_native_report report;
    capture_input input;
    size_t start; /* Its declaration's source start at capture. */
    litryn_story_key key;
    /* Its itemization's chunks, held, for the story's next evaluation of the same authored lineage
     * (litryn_text_reuse). */
    const litryn_text_sequence *chunks;
    litryn_u64 lineage;
    /* The authored result it was made from, whole (litryn_authored_reuse_share): what changed in
     * its text since is read from that and the present one, whatever edits lie between. NULL where
     * that one shares nothing with a later one. */
    litryn_authored_result *authored;
    /* The page values its text read (litryn_semantic_page, origins at capture): it is kept for a
     * table only where each still reads the same. Its page fields' lines (page_field). */
    litryn_vector reads, fields;
    litryn_held_text page_names; /* Their keys. */
    /* What a repeated text asked of the page it was captured for: it stands on every page that
     * answers alike. The last composition of copies (litryn_copies) that counted what it took, and
     * the last a page of which shows it, the first of them its story `first` there. */
    litryn_page_asked asked;
    litryn_u64 counted, listed;
    size_t first;
    /* While its presentation holds a layout continuation: what its capture set out from, whose
     * presentation the continuation's display reads (its result a reference, its styles held in
     * `continued_styles`). */
    litryn_story_last continued_from;
    litryn_vector continued_styles;
};

/* What a composition left of one story. */
typedef struct litryn_story_entry
{
    const char *id; /* Held in its set's names. */
    /* NULL where nothing of it may be retained: it called an extension, read an option of a
     * declaration as not written, or the state's bound has no room. */
    litryn_story_result *result;
    /* While `result` is stopped (PUBLISHING "Pending pages"): the result, itself or one before it,
     * whose capture's layout the story's captures of the same inputs past its stop continue. */
    litryn_story_result *continued;
    /* What its layout left, which later ones branch and none changes. */
    litryn_paragraph_reuse *plans;
} litryn_story_entry;

/* Entries found by their stories' ids, as many as the stories (DEVELOPMENT "No artificial
 * limits"). */
typedef struct litryn_story_set
{
    litryn_held_text names;
    litryn_vector entries; /* litryn_story_entry, in the order they were added. */
    litryn_vector slots;   /* size_t, a power of two of them: 1 + an entry's place, by its id. */
} litryn_story_set;

/* What the results of a composition read beside their own keys: every one of them `shared`, of the
 * rest those whose keys say so (LITRYN_STORY_READS_NAMED, litryn_story_key.styles). */
typedef struct litryn_story_inputs
{
    litryn_allocator allocator;
    size_t references;
    litryn_vector shared; /* litryn_native_publication_shared_key */
    litryn_vector named;  /* litryn_native_publication_named_key */
    litryn_vector files;  /* litryn_native_publication_files_key */
    /* What each declared style gives text, one after another, and where each ends (size_t):
     * litryn_native_publication_shared_key. */
    litryn_vector styles, style_ends;
    litryn_vector ids;  /* litryn_publishing_element_names */
    litryn_u64 stopped; /* litryn_content_stand_ins.since, of the document's semantics. */
    /* The semantic index's its texts read, held; a story's own entries are found in them. */
    const litryn_semantic_numbers *numbers;
} litryn_story_inputs;

struct litryn_story_state
{
    litryn_allocator allocator;
    size_t references;
    litryn_u64 revision;
    const litryn_font_opentype *fonts;
    litryn_story_inputs *inputs; /* NULL where it holds plans alone. */
    litryn_story_set stories;    /* The text owners. */
    litryn_copies *copies;       /* And what the texts artworks repeat show; NULL for none. */
    size_t bytes, limit;         /* Of its results, once each. */
};

/* A compile's compositions, by the pass over its pages and then the one over its wraps. */
#define LITRYN_STORY_COMPOSITIONS \
    ((size_t)LITRYN_SEMANTIC_PAGE_PASSES * LITRYN_PUBLISHING_WRAP_PASSES)

struct litryn_story_store
{
    litryn_allocator allocator;
    size_t limit;
    litryn_u64 serials; /* The number of the last repeated text and composition of copies. */
    /* Holds no plans: every store of a layout's plans is branched from it or from one that was, so
     * that a paragraph's number names it among all of them (litryn_paragraph_reuse_branch). */
    litryn_paragraph_reuse *root;
    /* What each composition of the last kept compile left, `shown` the one its publication shows,
     * its last; SIZE_MAX before any. */
    litryn_story_state *records[LITRYN_STORY_COMPOSITIONS];
    size_t shown;
    /* The compile under way: what each of its compositions left, and the last one to end whether it
     * was kept or not (a rejected count's); its present composition. */
    litryn_story_state *pending[LITRYN_STORY_COMPOSITIONS];
    litryn_story_state *latest;
    size_t label;
    /* What the present composition sets out from, one of the records or, with none, of the pending,
     * or NULL: its plans, whose keys hold all they read, and its results where it is `taken`. */
    litryn_story_state *basis;
    /* Whose results may be taken from (a reference), or NULL: what was made with the inputs every
     * story shares as they are now, the basis or else the compile's last composition. `settled`:
     * which of the values, the files and the calls not run are as those results were made with, and
     * `restyled`, the styles that are not (litryn_story_last). */
    litryn_story_state *taken;
    unsigned settled;
    litryn_vector restyled;
    /* Each story's plans as this compile's last layout of it left them, sizing or not, whether it
     * was kept or not: what the next one searches first where its basis has no plan. */
    litryn_story_set lent;
};

void litryn_story_result_release(litryn_story_result *);
/* Whether what every story of two compositions reads beside its own key is the same, false with
 * NULL or where one holds plans alone; *same is what only some read that is, too, as their keys say
 * it (litryn_story_key.reads). */
bool litryn_story_state_same(const litryn_story_state *, const litryn_story_state *,
                             unsigned *same);
/* Whether the story result `kept` of the composition that left `was` read what composing it
 * with `key` in the one leaving `now` reads, the two alike but in what `same` does not name
 * (litryn_story_state_same). */
bool litryn_story_result_stands(const litryn_story_result *kept, const litryn_story_state *was,
                                const litryn_story_state *now, unsigned same,
                                const litryn_story_key *key);
/* The part of that its composition's inputs decide, of a key's `reads` and `styles`. */
bool litryn_story_reads_stand(const litryn_story_key *kept, const litryn_story_state *was,
                              const litryn_story_state *now, unsigned same);
void litryn_story_state_release(litryn_story_state *);
/* The state holds the copies, whose results take `bytes`, where its bound has room for them. */
void litryn_story_state_keep_copies(litryn_story_state *, const litryn_copies *, size_t bytes);
/* The entry of the story `id`, tried first as the state's entry `near`, its place while the stories
 * keep their order; NULL for none. */
const litryn_story_entry *litryn_story_state_find(const litryn_story_state *, const char *id,
                                                  size_t near);
litryn_result litryn_story_state_add(litryn_story_state *, const char *id, litryn_story_entry **);
/* The entry holds `result`, and `continued` for it (NULL for none), a reference each; neither where
 * the state's bound has no room for both. */
void litryn_story_state_keep(litryn_story_state *, litryn_story_entry *,
                             litryn_story_result *result, litryn_story_result *continued);
/* Ends a result's layout continuation, which no later capture goes on from. */
void litryn_story_continuation_end(litryn_story_result *);
/* Finds whose results may be taken from (the store's `taken`), before a sizing pass's first story.
 */
litryn_result litryn_story_store_settle(const litryn_native_publication_request *q,
                                        const litryn_publishing_view *graph,
                                        litryn_allocator allocator);
/* The state the request's composition leaves, with room for its stories; the same asked for it. */
litryn_result litryn_story_store_open(const litryn_native_publication_request *q,
                                      const litryn_publishing_view *graph,
                                      litryn_story_state **out);
/* The composition ended with the state, whose reference the store takes. */
void litryn_story_store_close(litryn_story_store *, litryn_story_state *);
/* A new store for a layout of the story: the plans it has in the basis, beside those the compile's
 * last layout of it left; from these where they are most of its text anew. */
litryn_result litryn_story_store_plans(const litryn_story_store *, const char *id, size_t near,
                                       const litryn_font_opentype *fonts,
                                       litryn_paragraph_reuse **out);
/* The layout left them, whether it ended well or not: the store takes the reference (NULL: none).
 */
litryn_result litryn_story_store_lend(litryn_story_store *, const char *id, size_t near,
                                      litryn_paragraph_reuse *);

/* Copies of repeated texts (PUBLISHING "Copies of repeated texts").
 *
 * A text an artwork repeats on pages has a copy on each. A result of it stands on every page that
 * answers alike what the text asked of the first (litryn_page_asked), and which result each page
 * shows is a sequence of pages (chunk_driver.h): each names its texts and holds their results, and
 * says nothing of which page it is, so that a page added or gone moves those after it as they are.
 * A composition makes its sequence from the last one's and composes a copy only where no result
 * stands; a copy of a page no one wants exact yet (PUBLISHING "Pending pages") has none, and that
 * page is pending. */

/* A repeated text of a graph: one for each of its instance rows, those made from the same at one
 * place together. */
typedef struct litryn_repeated_text
{
    /* What its results are made from but the page each is for, and what they read of the rest. */
    litryn_story_key key;
    litryn_u64 hash;   /* Of the key. */
    litryn_u64 serial; /* Its number: texts of two compositions made from the same have one. */
    size_t written;    /* Which story in this graph. */
    litryn_story_result *first; /* The first composed of it, a reference: what it asks of a page; */
    size_t page;                /* its page, SIZE_MAX if an earlier composition made it. */
} litryn_repeated_text;

struct litryn_copies
{
    litryn_allocator allocator; /* It outlives every holder. */
    size_t references;
    litryn_vector texts; /* litryn_repeated_text */
    litryn_vector rows;  /* size_t: the text of each instance row of the graph. */
    litryn_rows pages;   /* What each page shows of them. */
};

typedef struct litryn_copies_request
{
    litryn_allocator allocator, scratch;
    const litryn_native_publication_request *publication;
    const litryn_publishing_view *graph;
    const litryn_native_scene_text *texts; /* Where each of the graph's stories stands. */
    const litryn_semantic_pages *pages;    /* What page references read now. */
    litryn_page_answers *answers;
    /* What earlier compositions left, whose shared inputs are this one's, and of what only some
     * results read that which is (litryn_story_state_same); the first there is is the one these
     * are made from, the others are only searched. `left`: those compositions, and `now`, this. */
    const litryn_copies *from[3];
    const litryn_story_state *left[3], *now;
    unsigned same[3];
    litryn_u64 *serials;
    /* Composes story `story`, a copy, for its page: *out a reference to its result. */
    litryn_result (*make)(void *user, size_t story, litryn_story_result **out);
    void *user;
} litryn_copies_request;

litryn_result litryn_copies_compose(const litryn_copies_request *, litryn_copies **out);
litryn_copies *litryn_copies_hold(const litryn_copies *);
void litryn_copies_release(litryn_copies *);
/* Its texts' keys let go of texts their source has moved past (litryn_story_key_settle). */
void litryn_copies_settle(litryn_copies *, litryn_u64 revision);

/* Reads what each copy shows, in the graph's order: NULL for one not made yet. False past the
 * last. */
typedef struct litryn_copies_cursor
{
    litryn_driver_cursor page;
    size_t copy;
} litryn_copies_cursor;

litryn_result litryn_copies_begin(const litryn_copies *, litryn_copies_cursor *);
bool litryn_copies_next(litryn_copies_cursor *, litryn_story_result **out);

/* What a story is asked of its flow once its lines stand (litryn_native_publication_flow_placed).
 */
typedef struct flow_placed
{
    const litryn_publishing_view *graph;
    size_t story;
    const litryn_document_result *document;
    const litryn_authored_result *authored; /* The one the document was evaluated from. */
    unsigned *after;                        /* NULL: no places are asked for. */
    litryn_native_page_marks *marks;        /* NULL: no marks are asked for. */
    /* What the graph was built at, where the layout goes on only if its flow shows the same; NULL
     * for a sizing pass, which wants no more than this of it. */
    const litryn_publishing_occurrences *held;
} flow_placed;

/* native_publication.c */
/* Whether every page value a kept story read is what the table now gives. */
bool litryn_native_publication_reads_hold(const litryn_semantic_pages *table,
                                          const litryn_vector *reads);
/* The view of `from` that story `story` may take its text from, and what changed since, read
 * into `changes`, which the request borrows (litryn_story_change). `key` is the story's now,
 * its settings at least. */
litryn_result litryn_native_publication_take_change(litryn_document_request *request,
                                                    const litryn_native_publication_request *q,
                                                    const litryn_publishing_view *graph,
                                                    size_t story, const litryn_story_key *key,
                                                    const litryn_story_last *from,
                                                    litryn_authored_changes *changes);
/* The oracle for kept paragraphs and a taken realization. */
litryn_result litryn_native_publication_verify_kept(litryn_allocator a,
                                                    const litryn_document_request *request,
                                                    const litryn_document_report *document);
/* A Text's locator token in the authored result the evaluation reads (litryn_text_locate_fn). */
bool litryn_native_publication_locate_text(void *user, litryn_authored_handle text,
                                           litryn_u64 *token);
/* `work` gains the search counters of one composition's `layout`. */
void litryn_native_publication_search_work_take(litryn_native_search_work *work,
                                                const litryn_text_layout_report *layout);

/* The inputs a retained story result depends on, compared exactly. */
/* The pages and frames text `story` stands on, as it numbers them, and its own objects that stand
 * where the graph says. */
litryn_result litryn_native_publication_frames_key(const litryn_publishing *model,
                                                   const litryn_publishing_view *graph,
                                                   size_t story, const litryn_text_stand *stand,
                                                   litryn_vector *key);
/* The key every story shares, and beside it, appended to `styles` for each of the graph's styles in
 * turn, what it gives the text made from it: the options of its declaration that text alone reads,
 * and the values those name; `ends` (size_t), where each one's ends. Nothing for one that is in the
 * shared key whole: a library's, one more than text follows (litryn_publishing_style.beyond_text)
 * and those the whole document stands in. */
litryn_result litryn_native_publication_shared_key(const litryn_native_publication_request *q,
                                                   const litryn_publishing_view *graph,
                                                   litryn_vector *key, litryn_vector *styles,
                                                   litryn_vector *ends);
/* What the results read by whose keys LITRYN_STORY_READS_NAMED is, and LITRYN_STORY_READS_FILES. */
litryn_result litryn_native_publication_named_key(const litryn_native_publication_request *q,
                                                  const litryn_publishing_view *graph,
                                                  litryn_vector *key);
litryn_result litryn_native_publication_files_key(const litryn_publishing_view *graph,
                                                  litryn_vector *key);
/* The first of a story's own inputs: its declaration, and what its evaluation reads outside its
 * text but the numbers and pages: the files' sizes, the values and the Lua readings its bytes name,
 * which follow from the source, the files and the trust alone, as does what of those its
 * composition holds it reads; and its page's side, which follows from the pages before it. The key
 * is the caller's to destroy, on failure too. */
litryn_result litryn_native_publication_settings_key(const litryn_native_publication_request *q,
                                                     const litryn_publishing_view *graph,
                                                     size_t story, litryn_allocator allocator,
                                                     litryn_story_key *out);
/* All of one story's own inputs, in graph order; the key is the caller's to destroy, on failure
 * too. */
litryn_result litryn_native_publication_story_key(const litryn_native_publication_request *q,
                                                  const litryn_publishing_view *graph, size_t story,
                                                  const litryn_text_stand *stand,
                                                  litryn_allocator allocator,
                                                  litryn_story_key *out);
bool litryn_story_key_equal(const litryn_story_key *, const litryn_story_key *);
/* A key found equal to the current one names the current text, so the one it was read from goes. */
void litryn_story_key_follow(litryn_story_key *, const litryn_story_key *current);
/* A key as the publication of `revision` leaves it: its text, once its source has moved past it
 * and an earlier revision's publication has too, gives way to a copy of its declaration alone. A
 * capture's previous one, which the next publication drops, is thus never copied. Unchanged where
 * the copy cannot be made. */
litryn_result litryn_story_key_settle(litryn_story_key *, litryn_u64 revision, litryn_allocator);
/* What one result of the key's text read of its composition's inputs, `made`, the key says too. */
litryn_result litryn_story_key_read(litryn_story_key *, const litryn_story_key *made);
void litryn_story_key_destroy(litryn_story_key *);

/* native_publication_marks.c */
/* Occurrence of flow `sequence` that is frame `frame` of its text, zero for none. */
unsigned litryn_native_frame_occurrence(const litryn_publishing_view *, litryn_text_frame frame,
                                        size_t sequence);
/* A flow_placed's answers, from where its story's lines stand (litryn_live_native_policy.placed).
 */
litryn_result litryn_native_publication_flow_placed(void *user,
                                                    const litryn_text_layout_report *layout,
                                                    const litryn_text_layout_placed *placement,
                                                    struct litryn_native_layout_inputs *inputs,
                                                    bool *go_on);
/* native_publication_counts.c */
/* The next sizing capacity, `most` at most, for a flow still overset in `capacity` occurrences, of
 * which it used `used`. */
unsigned litryn_native_publication_flow_capacity(const litryn_text_layout_report *, unsigned used,
                                                 unsigned capacity, unsigned most);
/* Whether pages past the last of flow `sequence` may leave room for a line of its story that stands
 * over an object now (litryn_text_layout_report.covered_frame): fewer than two follow it, one of
 * each side. */
bool litryn_native_publication_count_open(const litryn_publishing_view *graph, size_t sequence,
                                          const litryn_text_layout_report *layout);
/* Whether the placed lines of its story leave flow `sequence`'s count exact. */
bool litryn_native_publication_count_held(const litryn_publishing_view *graph, size_t sequence,
                                          const litryn_text_layout_report *layout);

#endif
