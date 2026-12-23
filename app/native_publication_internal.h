/* The native publication's state and the calls its files make into each other: the publication
 * (native_publication.c), its story store (native_story_store.c), the keys
 * (native_publication_keys.c, native_publication_geometry.c), the sizing of its flows
 * (native_publication_flow.c) and its output (native_publication_output.c). */
#ifndef LITRYN_NATIVE_PUBLICATION_INTERNAL_H
#define LITRYN_NATIVE_PUBLICATION_INTERNAL_H

#include "native_publication.h"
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

typedef struct publication_child
{
    litryn_native_presentation native;         /* Owned; empty while this child is retained. */
    litryn_story_result *shared;               /* Reference held on what it captured or reuses. */
    const litryn_native_presentation *current; /* What the scene reads. */
    bool retained;                             /* Bound to an earlier revision: no authority. */
    litryn_authored_origin declaration;        /* Its declaration's place in this revision. */
    litryn_i64 shift;                          /* Bytes its source moved by since then. */
    const char *id;                            /* Its story's, held in the publication's names. */
    size_t page; /* A repeated text's page (one story for each); SIZE_MAX for a source story. */
} publication_child;

struct litryn_native_publication
{
    litryn_allocator caller, allocator;
    /* Its story store's, or none: what that allocator makes may outlive the store and this
     * publication (its owner destroys a retention before its stores), so a retention holds it. */
    litryn_allocator lasting;
    size_t live, peak, cap;
    bool limited;
    /* A complete output: its buffer, with the litryn_section_piece it refers to outside it, the
     * litryn_section_unit * each holds a reference on (a page's paint) and the buffers
     * (litryn_vector) they stand in: the svg, the packet and the writer's filled ones. */
    litryn_vector children, html;
    const litryn_source_text *source; /* Its revision's, held. */
    litryn_vector pieces, piece_units, held;
    /* Sections: their header (all zero for none), their whole length and the
     * segments standing for the rest, each held (litryn_section_segment): a stretch equal to one
     * of the last publication's is that segment. */
    unsigned char sections_header[LITRYN_SECTIONS_HEADER];
    size_t sections_length;
    litryn_vector segments;
    /* The sections' packet layout while they live (litryn_native_publication_restore_units), and
     * their packet units by index (the packet's head and components first), found from the segments
     * when a released one is first asked for. */
    litryn_vector piece_layout, packet_units;
    /* The packet units litryn_native_publication_unit_bytes last gave bytes (by index among the
     * pages' units), which its next call lets go; how many pages they are, and the page after
     * them. */
    size_t window_from, window_end, window_pages, window_next;
    bool keep_retained;
    litryn_document_semantics *semantics;
    litryn_native_scene *scene;
    /* What a retained story needs to become current, but its graph and plan stores: none outlives
     * its prepare, and a store is its owner's, which may destroy it while this publication stays
     * (litryn_plan_stores_take), so the caller gives the story's store with each request. */
    litryn_native_publication_request request;
    /* One per story, in storage sized to them (DEVELOPMENT "No artificial limits"): the
     * presentation and retention of each child the scene is assembled from. */
    litryn_vector owners, retained;
    litryn_publication_retention *retention;
    litryn_publication_reuse reuse;
    bool flat_snapshot;
    bool glyph_runs;
    bool one_buffer; /* The complete output's same-build control: no pieces. */
    /* Where the text owners' headings were set (litryn_semantic_placement), built once they are
     * composed and before the repeated text whose running heads read it. */
    litryn_vector placed;
    litryn_semantic_placements placements;
    /* The names its report's issues and its children hold, for as long as it lives. */
    litryn_held_text names;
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
    /* The stop each story is asked for (PUBLISHING "Pending pages"): the request's exact_pages,
     * raised to the furthest stop of a story captured before, which its exact sources may raise. */
    size_t stop;
};

/* What capture read from its evaluated input, kept so a retained story debits exactly as cold. */
typedef struct capture_input
{
    size_t paragraphs, items, mappings, bytes;
} capture_input;

/* What a story's result was made from (litryn_native_publication_story_key): its declaration, as
 * its place in the text it was read from (held), and every other input in `words`. One whose
 * text its source has moved past, still kept at a later revision's publication than the first to
 * see that (`left`, zero for none), holds its declaration alone (litryn_story_key_settle): the
 * current text and the last publication's are all that keys hold. */
typedef struct litryn_story_key
{
    litryn_vector words;
    const litryn_source_text *text;
    size_t start, length;
    litryn_u64 left;
} litryn_story_key;

/* Story results.
 *
 * A story result is what one story's evaluation and capture produced: display, inspection and edit
 * geometry, retained between publications when every input it depends on is byte-equal. Its key
 * (native_publication_keys.c) is those inputs, compared exactly, never hashed: the story's own
 * declaration; its frames and their geometry; the semantic numbers and labels it reads; and, for
 * the whole store, every root declaration other than stories, pages and flows, plus pages,
 * resources, fonts, the hyphenation packs' generation and evaluation trust. A story that called an
 * extension is never retained, because nothing states what its result reads.
 *
 * Handles and source offsets inside a result are those of its capture, and handles do not survive
 * an authored update, so a retained result grants nothing. Paint, hit testing and the reader's
 * packet use its geometry, which holds only logical positions. Anything needing authority makes the
 * story current first (litryn_native_publication_story_current), from the current source. */
struct litryn_story_result
{
    litryn_story_store *store;
    size_t references;
    litryn_native_publication *charged; /* The publication whose budget its capture charges. */
    size_t bytes, peak;                 /* Live and highest live during capture. */
    litryn_native_presentation native;
    litryn_document_report document;
    litryn_native_report report;
    capture_input input;
    size_t start; /* Its declaration's source start at capture. */
    char *id;     /* Its story's, in id_bytes allocated bytes, once a store keeps it. */
    size_t id_bytes;
    litryn_story_key key;
    /* Its itemization's keepable paragraphs, for the story's next evaluation of the same authored
     * lineage (litryn_text_reuse). */
    litryn_text_chunk_set *chunks;
    litryn_u64 lineage;
    /* The page values its text read (litryn_semantic_page, origins at capture): it is kept for a
     * table only where each still reads the same. Its page fields' lines (page_field). */
    litryn_vector reads, fields;
    /* Its calls to no command and its problems standing in (litryn_semantic_issue, origins at
     * capture), and its problem count: listed again wherever it is retained. */
    litryn_vector unknown;
    size_t problems;
    litryn_held_text page_names; /* Their keys, and the calls' names. */
    /* While its presentation holds a layout continuation: the result whose presentation was its
     * capture's previous one, which the continuation's display reads (a reference). */
    litryn_story_result *continued_from;
};

struct litryn_story_store
{
    litryn_allocator allocator;
    size_t retained_bytes, limit;
    litryn_vector shared;
    litryn_vector pages; /* The number of stories and the pages' count and sizes. */

    litryn_vector entries; /* story_entry, one per retained story (DEVELOPMENT "No artificial
                              limits": no table). */
};

/* A story's last result, or (assumed) its last composed while page values were still the first
 * pass's assumption (LANGUAGE §12): an edit elsewhere then finds a result for each pass. */
typedef struct story_entry
{
    litryn_story_result *result; /* Its story's id is result->id; NULL while the entry is free. */
    /* A stopped result whose capture's layout continuation (litryn_native_presentation
     * .continuation) the story's captures of the same inputs past its stop continue: the result
     * itself or one before it, counted in the store's retained bytes once. `held`: made or taken
     * by the publication under way; one that is neither drops it when it ends. */
    litryn_story_result *continued;
    size_t continued_bytes; /* What it adds to the store's retained bytes, its previous's too. */
    bool assumed, held;
    bool unkeyed; /* Page inputs changed. Only use this result as a basis for a fresh capture. */
} story_entry;

void litryn_story_result_release(litryn_story_result *);
void litryn_story_store_clear(litryn_story_store *);

typedef struct anchoring
{
    const litryn_publishing *graph;
    size_t story;
    const litryn_document_result *document;
    const litryn_authored_result *authored; /* The one the document was evaluated from. */
    unsigned *after;                        /* NULL: no places are asked for. */
    litryn_native_page_marks *marks;        /* NULL: no marks are asked for. */
} anchoring;

typedef struct counts_check
{
    const litryn_publishing_view *graph;
    size_t story;
} counts_check;

/* native_publication.c */
/* The statement and view a story's evaluation may take its last one from. */
void litryn_native_publication_take_change(litryn_document_request *request,
                                           const litryn_native_publication_request *q,
                                           const litryn_story_result *last);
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
/* The pages and the number of stories, apart from the rest of the shared key. */
litryn_result litryn_native_publication_pages_key(const litryn_publishing *model,
                                                  const litryn_publishing_view *graph,
                                                  litryn_vector *key);
litryn_result litryn_native_publication_frames_key(const litryn_publishing *model,
                                                   const litryn_publishing_view *graph,
                                                   size_t first, litryn_vector *key);
/* The key every story shares. */
litryn_result litryn_native_publication_shared_key(const litryn_native_publication_request *q,
                                                   const litryn_publishing_view *graph,
                                                   litryn_vector *key);
/* One story's own inputs, in graph order; the key is the caller's to destroy, on failure too. */
litryn_result litryn_native_publication_story_key(const litryn_native_publication_request *q,
                                                  const litryn_publishing_view *graph, size_t story,
                                                  const litryn_semantic_placements *placed,
                                                  litryn_allocator allocator,
                                                  litryn_story_key *key);
bool litryn_story_key_equal(const litryn_story_key *, const litryn_story_key *);
/* A key found equal to the current one names the current text, so the one it was read from goes. */
void litryn_story_key_follow(litryn_story_key *, const litryn_story_key *current);
/* A key as the publication of `revision` leaves it: its text, once its source has moved past it
 * and an earlier revision's publication has too, gives way to a copy of its declaration alone. A
 * capture's previous one, which the next publication drops, is thus never copied. Unchanged where
 * the copy cannot be made. */
litryn_result litryn_story_key_settle(litryn_story_key *, litryn_u64 revision, litryn_allocator);
void litryn_story_key_destroy(litryn_story_key *);

/* native_publication_marks.c */
unsigned litryn_native_frame_occurrence(const litryn_publishing_view *, size_t frame,
                                        size_t sequence);
/* The layout of a sizing pass, before it is released. */
litryn_result litryn_native_publication_anchor_layout(void *user,
                                                      const litryn_text_display *display,
                                                      const litryn_text_layout_frames *inputs);
/* native_publication_counts.c */
/* Next sizing capacity for a flow still overset at its last occurrence. */
unsigned litryn_native_publication_flow_capacity(const litryn_text_layout_report *,
                                                 unsigned capacity, unsigned most);
/* Whether the story's placed lines leave its flows' counts exact. */
bool litryn_native_publication_counts_held(void *user, const litryn_text_layout_report *layout);

/* native_publication_output.c */
/* A copy of a vector's bytes. */
litryn_result litryn_native_publication_vector_copy(litryn_vector *to, const litryn_vector *from,
                                                    litryn_allocator a);
/* Releases an output's pieces, the units they hold references on (`units`, or NULL) and its held
 * buffers. */
void litryn_native_publication_pieces_release(litryn_vector *pieces, litryn_vector *units,
                                              litryn_vector *held);

#endif
