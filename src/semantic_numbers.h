#ifndef LITRYN_SEMANTIC_NUMBERS_H
#define LITRYN_SEMANTIC_NUMBERS_H
/* The numbered semantic index's records, private to the files that make, number, diagnose and read
 * them (PUBLISHING "The semantic index by chunk"). */
#include "chunk_driver.h"
#include "semantic_index.h"
#include <stdint.h>
#include <string.h>

/* What a piece counts: its entries; one, as the first piece of its part; and the notes' bodies its
 * part leaves to be entered at the text's end or at the next \\endnotes, which counts itself. */
enum
{
    COUNT_ENTRIES,
    COUNT_ITEMS,
    COUNT_FEET,
    COUNT_ENDS,
    COUNT_COLLECTORS
};

/* A piece's flags: a bit for each kind of entry it has, then these. */
#define HAS(kind) (UINT64_C(1) << (kind))
#define HAS_ENTRIES ((HAS(LITRYN_SEMANTIC_EQUATION) << 1) - 1)
#define HAS_LABEL (UINT64_C(1) << 16)
#define HAS_REFERENCE (UINT64_C(1) << 17)
#define HAS_ISSUE (UINT64_C(1) << 18)
#define HAS_EMPTY (UINT64_C(1) << 19)
#define HAS_BYLINE (UINT64_C(1) << 20)
#define HAS_OPEN (UINT64_C(1) << 21) /* A call only evaluation can read, or text too deep to. */
#define HAS_PICTURELESS (UINT64_C(1) << 22)
#define HAS_UNMARKED (UINT64_C(1) << 23)
#define HAS_NAME (UINT64_C(1) << 24)    /* A name no artwork has, or text too deep to read. */
#define HAS_DRAWING (UINT64_C(1) << 25) /* On a part's first piece: a picture a call made. */
#define HAS_REFER (UINT64_C(1) << 26)   /* There too: a possible read of the rest of the index. */
#define HAS_STOPPED (UINT64_C(1) << 27) /* There too: a call not run to its end. */

/* A piece's identity: its part's name (litryn_semantic_named), further on past an \\endnotes; the
 * note whose body it is, of one a call shows its part and which of its notes; the story it ends. */
#define ID_PART(k) ((litryn_u64)(k) << 40)
#define ID_NOTE(k) (((litryn_u64)(k) + 1) << 33)
#define NOTES_MOST ((size_t)1 << 28)
#define ID_BODY (UINT64_C(1) << 62)
#define ID_END (UINT64_C(1) << 63)

/* An item open where a text's reading is broken off, and its label. */
typedef struct open_item
{
    litryn_u64 element;
    const char *label;
} open_item;

/* What is round a place where the reading of an item is broken off, at a body whose children are
 * parts of their own or at an \\endnotes: what those between need of it, and what takes the item up
 * again after them. Immutable; the piece that breaks off holds it. Where the last index's piece of
 * that name made one that says the same it is that one: what is handed on is compared as bytes. */
typedef struct enclosure
{
    litryn_allocator allocator;
    size_t holders, bytes;
    const struct enclosure *outer; /* What is round the item itself, held; NULL: nothing. */
    unsigned next;                 /* The value of the next item of the list there. */
    size_t count;
    const open_item *items;            /* The items open in it, innermost first. */
    const litryn_semantic_facts *list; /* Held: whose list's items the children are; or NULL. */
} enclosure;

/* What is handed from one piece to the next: how far each counter has come, each heading level's
 * style, for `{k}` (zero: arabic), what is round the next piece, and the value of the next item of
 * the list there. `kinds` holds each figure kind's (rules.kinds). Compared as bytes: no field
 * leaves a gap. */
typedef struct counters
{
    unsigned headings[6];
    unsigned tables, equations, notes[2];
    unsigned char styles[8];
    const enclosure *round;
    unsigned next;
    unsigned kinds[];
} counters;

/* A figure kind: its name ("" the default), its label when no numbering gives one ("Figure {n}",
 * or any other kind's name capitalised) and where it restarts. */
typedef struct figure_rule
{
    const char *kind, *fallback;
    unsigned reset;
} figure_rule;

/* How a document's elements are numbered: its styles' counter options, where each counter restarts
 * by them, and the figure kinds it counts. */
typedef struct rules
{
    litryn_allocator allocator;
    size_t holders;
    litryn_held_text text;
    litryn_vector styles; /* litryn_semantic_style. */
    litryn_vector kinds;  /* figure_rule. */
    unsigned table_reset, equation_reset, note_reset[2];
    unsigned char heading_reset[6];
} rules;

/* What a piece is made of: the records [from, to) of a part's facts, its own or of one of its
 * notes' bodies (`body`). NULL facts: a story's end. */
typedef struct source
{
    const litryn_semantic_facts *facts;
    litryn_u64 identity;
    size_t story; /* Among the index's stories. */
    litryn_semantic_mark from, to;
    bool body, collector;
    bool split;           /* It is not the first of its part's own. */
    bool resumes, breaks; /* It goes on with an item broken off, and is broken off itself. */
    size_t feet, ends;
} source;

struct litryn_semantic_piece
{
    litryn_allocator allocator;
    size_t holders, bytes;
    source from;            /* Its facts held. */
    const enclosure *round; /* Held: what is round where it breaks off; NULL where it does not. */
    litryn_u64 flags;
    const litryn_semantic_entry *entries;
    const size_t *by_node;
    const litryn_semantic_issue *issues;
    const litryn_semantic_reference *references;
    const litryn_authored_origin *empty_bodies;
    const litryn_semantic_byline *bylines;
    size_t entry_count, issue_count, reference_count, empty_count, byline_count;
};
typedef struct litryn_semantic_piece piece;

typedef enum finding_of
{
    OF_ISSUE,
    OF_ENTRY,
    OF_REFERENCE
} finding_of;

/* A problem of the whole index: one a piece holds, or what is wrong with an entry or a reference
 * of one, found by the piece's identity and its number there. */
typedef struct finding
{
    litryn_semantic_issue issue; /* Its origin is read from the record. */
    litryn_u64 identity;
    size_t at;
    finding_of of;
} finding;

typedef struct diagnosis
{
    litryn_allocator allocator;
    size_t holders;
    litryn_held_text text;
    litryn_vector findings;
    litryn_vector names; /* The ids of the graph's elements it read. */
    bool deferred, named;
} diagnosis;

/* Every index numbered from another draws its number from one count. */
typedef struct lineage
{
    size_t holders;
    litryn_u64 next;
} lineage;

/* A story of an index, and the number (litryn_semantic_numbers.id) of the first of those its
 * entries have read the same since, each made from the one before. */
typedef struct story_row
{
    size_t story;
    litryn_authored_handle body;
    bool reading, non_printing, repeated;
    litryn_u64 alike;
} story_row;

struct litryn_semantic_numbers
{
    litryn_allocator allocator;
    size_t holders;
    lineage *line;
    litryn_u64 id, base; /* Its entries' number, and that of those `changed` counts from. */
    litryn_u64 alike;    /* As a row's: for every entry, the title and the authors. */
    rules *rules;
    litryn_vector stories; /* story_row. */
    litryn_vector names;   /* What its calls were read by (litryn_semantic_names.all). */
    const litryn_driver_sequence *pieces;
    diagnosis *found;
    litryn_vector changed, ids; /* litryn_u64, ascending (litryn_semantic_changes). */
    unsigned listings;
};

/* A build's working storage: the piece being made, then the order of the pieces. */
typedef struct work
{
    litryn_allocator allocator;
    const litryn_semantic_request *request;
    litryn_vector names; /* What its calls are read by. */
    const rules *rules;
    /* The piece's records, places among the entries of what it reads, and its numbers: each
     * entry's place in `text` (SIZE_MAX: the marker it came with), NUL-ended there. */
    litryn_vector entries, issues, references, empty_bodies, bylines, places, numbers, text;
    litryn_vector parent; /* An item's parent's label, while its own is made. */
    bool open, named;
    bool unknown_kind; /* A figure's kind the rules have none for: they are made anew. */
    counters *now;
    size_t handed;         /* The bytes of `now`. */
    const enclosure *list; /* What is round the piece's item: its list is that of its own items. */
    unsigned next;         /* The value of the next of those. */
    const litryn_driver_sequence *last; /* The last index's pieces; or NULL. */
    litryn_vector order, ends, feet;    /* source. */
    size_t made, compared;
} work;

typedef size_t bases[LITRYN_DRIVER_SPACES];

static inline bool named(const char *name)
{
    return name && name[0];
}

static inline bool same_name(const char *a, const char *b)
{
    return !strcmp(a ? a : "", b ? b : "");
}

/* The order a piece's entries are found in (piece.by_node): by their nodes, and after them what
 * calls made, by its name. */
static inline bool name_before(litryn_authored_handle a, const litryn_semantic_made *x,
                               litryn_authored_handle b, const litryn_semantic_made *y)
{
    if (a.index != b.index || a.index != LITRYN_AUTHORED_INDEX_NONE)
    {
        return a.index < b.index;
    }
    return x->call.index != y->call.index ? x->call.index < y->call.index
           : x->mark != y->mark           ? x->mark < y->mark
                                          : x->place < y->place;
}

static inline bool entry_before(const litryn_semantic_entry *a, const litryn_semantic_entry *b)
{
    return name_before(a->node, &a->made, b->node, &b->made);
}

/* A key an entry is found by: its node, the call that made it, or its label's hash. */
static inline litryn_u64 node_key(litryn_authored_handle node)
{
    return UINT64_C(1) << 60 | node.index;
}

static inline litryn_u64 made_key(litryn_authored_handle call)
{
    return UINT64_C(2) << 60 | call.index;
}

static inline litryn_u64 label_key(const char *label)
{
    litryn_u64 h = UINT64_C(14695981039346656037);
    for (const unsigned char *c = (const unsigned char *)label; *c; ++c)
    {
        h = (h ^ *c) * UINT64_C(1099511628211);
    }
    return UINT64_C(3) << 60 | (h & (UINT64_MAX >> 4));
}

static inline const piece *piece_at(const litryn_driver_sequence *s, litryn_driver_reader *reader,
                                    size_t i)
{
    return litryn_driver_record_at(s, reader, i);
}

/* The place of the graph's story `story` among the index's, SIZE_MAX for none; the two are mostly
 * one, tried first. */
static inline size_t story_place(const litryn_semantic_numbers *n, size_t story)
{
    const story_row *rows = n ? n->stories.data : NULL;
    const size_t count = rows ? n->stories.length : 0;
    if (story < count && rows[story].story == story)
    {
        return story;
    }
    size_t s = 0;
    for (; s < count && rows[s].story != story; ++s)
    {
    }
    return s < count ? s : SIZE_MAX;
}

bool litryn_semantic_same_numbering(const litryn_semantic_numbering *a,
                                    const litryn_semantic_numbering *b);
/* In-place heapsort: comparisons stay bounded for adversarial label lists. */
void litryn_semantic_sort_places(size_t *items, size_t count, const void *context,
                                 bool (*before)(const void *context, size_t a, size_t b));
litryn_result litryn_semantic_rules_make(litryn_allocator a, const litryn_vector *styles,
                                         rules **out);
void litryn_semantic_rules_drop(rules *r);
litryn_result litryn_semantic_rules_kind(rules *r, const char *kind);
/* The figure kind's place in the rules' `kinds`, SIZE_MAX for one they have none for. */
size_t litryn_semantic_rules_figure(const rules *r, const char *kind);
/* Whether the rules are those these styles give. */
bool litryn_semantic_rules_stand(const rules *r, const litryn_vector *styles);
litryn_result litryn_semantic_work_init(work *w, litryn_allocator a);
void litryn_semantic_work_destroy(work *w);
/* Counters at nothing, for the figure kinds of `r`. */
litryn_result litryn_semantic_work_rules(work *w, const rules *r);
void litryn_semantic_work_handed(work *w, const void *prefix);

/* Whether a piece is the first of its part's own: each part has one. */
static inline bool part_begins(const source *s)
{
    return s->facts && !s->body && !s->split;
}

/* What item a piece's records are placed in. */
static inline litryn_authored_handle litryn_semantic_source_item(const source *s)
{
    return s->facts ? s->facts->of.unit.item : litryn_authored_handle_null();
}

/* Whether two enclosures say the same, those round them with them. */
bool litryn_semantic_enclosure_same(const enclosure *a, const enclosure *b);

/* Whether note `n` of `f`, read in story `story` of the graph, is written in a call that makes no
 * text. */
bool litryn_semantic_unread(const litryn_semantic_names *names, size_t story,
                            const litryn_semantic_facts *f, const litryn_semantic_note *n);
litryn_result litryn_semantic_piece_make(work *w, const source *s, litryn_driver_build *b);
void litryn_semantic_piece_hold(void *user, const void *record);
void litryn_semantic_piece_drop(void *user, const void *record);
/* Where story `s`'s pieces begin and which is its end. */
bool litryn_semantic_story_pieces(const litryn_driver_sequence *pieces, size_t s, size_t *first,
                                  size_t *end);
/* The index's problems: `last`'s where nothing they are found from changed (`faces`), else found
 * from its pieces with a label, a reference or a problem of their own. */
litryn_result litryn_semantic_diagnose(litryn_semantic_index *x, litryn_semantic_numbers *n,
                                       const diagnosis *last, bool faces, bool deferred,
                                       litryn_semantic_elements elements);
void litryn_semantic_diagnosis_drop(diagnosis *d);

#endif
