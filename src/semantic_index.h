#ifndef LITRYN_SEMANTIC_INDEX_H
#define LITRYN_SEMANTIC_INDEX_H
#include "chunk_driver.h"
#include "counter_format.h"
#include "held_text.h"
#include "litryn/authored.h"
#include "litryn/source.h"
#include "litryn/vector.h"
#include "semantic_flow.h"

/* Semantic stage: labels, logical order and counters. The publishing graph holds one read from the
 * authored result alone, with no layout, evaluation, page number or source edit. After explicit
 * trust, evaluation may build a second one in the same shape holding what reached calls actually
 * produced. A label is an identity; an offset, occurrence or page number never stands in for one.
 *
 * An index is a persistent sequence of numbered pieces (PUBLISHING "The semantic index by chunk"):
 * what each item of a text gives it, in the order the texts are read. A piece counts its places
 * from its item, so an index made after an edit shares every piece the edit does not replace and
 * no counter it moved reaches. Its records are immutable, and stay while an index or its numbers
 * holding them do. */
#define LITRYN_SEMANTIC_MAX_DEPTH 32
/* Lists nest at most this deep; so deep they compile whole in under 192 KiB of stack (test
 * litryn.stack_list-8; docs/VALIDATION.md "Stack"). */
#define LITRYN_SEMANTIC_MAX_LIST_DEPTH 8

typedef enum litryn_semantic_kind
{
    LITRYN_SEMANTIC_HEADING,
    LITRYN_SEMANTIC_FIGURE,
    LITRYN_SEMANTIC_ITEM,
    LITRYN_SEMANTIC_CAPTION, /* number holds its figure's or table's label, "Figure N". */
    LITRYN_SEMANTIC_TABLE,   /* A table (LANGUAGE §8), counted apart: "Table {n}". */
    /* A \\footnote or \\endnote: its reference mark's label, from its own counter. */
    LITRYN_SEMANTIC_NOTE,
    LITRYN_SEMANTIC_ENDNOTES, /* Where the endnotes of its text before it are collected. */
    /* An \\equation (LANGUAGE §8, §12): counted apart, `numbering: none` by default, "({n})". */
    LITRYN_SEMANTIC_EQUATION
} litryn_semantic_kind;

/* A style's counter options, for the numbering of the elements it applies to: by name (`style:`,
 * through `base`), or by its `for:` selector. */
typedef struct litryn_semantic_style
{
    const char *id; /* Held in its index's text, as kind is. */
    size_t base;    /* Index of its base style, or SIZE_MAX. */
    /* `for:` 0 none, 1 \\heading, 2 \\figure, 3 \\list, 4 a \\table's, 5 \\footnote, 6 \\endnote,
     * 7 \\equation. */
    unsigned char command;
    unsigned level; /* `for:` level, zero for any. */
    bool numbered;  /* `for: \list(kind: numbered)`. */
    /* `for: \\figure(kind: plate)`: the kind it selects, "" for every figure (LANGUAGE §8). */
    const char *kind;
    litryn_semantic_numbering numbering;
} litryn_semantic_style;

typedef struct litryn_semantic_entry
{
    litryn_semantic_kind kind;
    litryn_authored_handle node;
    /* The item of its text it is written in, which its places count from: a start is one past the
     * distance from the item's, zero for none (litryn_semantic_origin reads one in the source).
     * Null: they are places in the source. */
    litryn_authored_handle item;
    litryn_authored_origin in_item;
    litryn_authored_origin label_in_item; /* The label Symbol's own bytes; empty without one. */
    litryn_authored_origin text_in_item;  /* First literal title/caption text; a reveal target. */
    size_t story;
    unsigned level;    /* Heading 1-6, one-based list depth of an item, a note 1 foot, 2 end. */
    bool numbered;     /* Heading/figure counter participation; an item's list is numbered. */
    bool reading;      /* False for a story the explicit reading order omits. */
    bool listed;       /* A heading \contents lists; false for `contents: false`. */
    bool non_printing; /* In a story on a non-printing layer: no reference target. */
    /* Built by a call: node is null, occurrence is its realization ordinal in this story, and
     * its place is the calling invocation, the only real source it has. */
    bool generated;
    bool pictureless; /* A figure with no visual, still numbered and addressable. */
    bool unmarked;    /* A footnote read with `numbering: none`, numbered all the same. */
    size_t occurrence;
    /* Its id, `style:` and figure `kind:` (LANGUAGE §8), NUL-ended and held as its title is, ""
     * for none (a NULL reads as ""). */
    const char *label;
    /* Its label, "1.2", "Figure 3", an item marker, as long as its format and numbers make it:
     * NUL-ended, held as its title is, "" for none. */
    const char *number;
    /* The number itself within that label, without the format's text: from its first placeholder
     * to its last, `2.1` of `Figure {1}.{n}` (LANGUAGE §8, `\ref(show: number)`). */
    size_t number_start, number_end;
    /* Its own `numbering:`, `start:` (zero: none) and `style:`, and an item's value and parent
     * item (how many entries stand before it in their piece, or among the records they are read or
     * collected with; SIZE_MAX at the top). */
    litryn_semantic_numbering numbering;
    unsigned start, value;
    size_t parent;
    const char *style;
    /* Literal body text, generated use only, as long as it is written: NUL-ended, held with the
     * entry (litryn_semantic_index_add copies it into another index's). */
    const char *title;
    /* A figure's `kind:` (LANGUAGE §8), "" for the default `figure`: each kind counts apart. */
    const char *figure_kind;
} litryn_semantic_entry;

typedef enum litryn_semantic_issue_kind
{
    LITRYN_SEMANTIC_DUPLICATE_LABEL,
    LITRYN_SEMANTIC_MISSING_TARGET,
    LITRYN_SEMANTIC_LIST_DEPTH,
    LITRYN_SEMANTIC_NON_PRINTING_TARGET, /* At the reference: its target is not output. */
    /* An \\endnote with no \\endnotes after it in its text to collect it. */
    LITRYN_SEMANTIC_ENDNOTE_UNCOLLECTED,
    /* A call in text to no command: it stands as its bytes in a problem mark (LANGUAGE "Problems
     * and their stand-ins"). */
    LITRYN_SEMANTIC_UNKNOWN_COMMAND,
    /* A `\\ref` showing its target's label or number (`show: label`, the default, or `number`)
     * to a target that has none: it stands as `?` (LANGUAGE §8 "\ref"). */
    LITRYN_SEMANTIC_UNNUMBERED_TARGET,
    /* A `\\ref(show: title)` to a target that has no title (an equation, a figure or table with
     * no caption): it stands as `?` (LANGUAGE §8 "\ref"). */
    LITRYN_SEMANTIC_UNTITLED_TARGET,
    /* A footnote with `numbering: none`, its own or its style's: an unmarked footnote is no
     * footnote. It is numbered as by default, `arabic` (LANGUAGE §8). */
    LITRYN_SEMANTIC_UNNUMBERED_FOOTNOTE,
    /* A page's number read in text (`\\ref(show: page)`, `\\page-number`, `\\page-count`) of
     * a page whose numbering gives it none: it stands as `?` (LANGUAGE §7 "Page numbering").
     * Found once page references settle (litryn_publication_compile). */
    LITRYN_SEMANTIC_UNLABELLED_PAGE,
    /* A call in text with an option or value in error that evaluation finds: the whole call
     * stands as its bytes (LANGUAGE "Problems and their stand-ins"). Its `code` names the
     * problem; this kind's own is the one for a cause no code names. */
    LITRYN_SEMANTIC_CALL_IN_ERROR,
    /* A label's option in error, its default standing in (LANGUAGE §8), its code naming which: a
     * numbering format holding a placeholder its element does not take, or a brace opening or
     * closing none, at those bytes (an element's or a list's), or a caption's own
     * `label-separator:` that is no String of at most 15 bytes free of control characters. */
    LITRYN_SEMANTIC_LABEL_OPTION
} litryn_semantic_issue_kind;

/* The problems a label's option is listed with (protocol/problems.txt): a format's fault in an
 * element's label, and in a list's, which also takes `{p}`; a caption's separator. */
#define LITRYN_SEMANTIC_FORMAT_CODE 3600u
#define LITRYN_SEMANTIC_LIST_FORMAT_CODE 3601u
#define LITRYN_SEMANTIC_SEPARATOR_CODE 3603u

typedef struct litryn_semantic_issue
{
    litryn_semantic_issue_kind kind;
    litryn_authored_origin origin;
    /* The id or name it is about, "" for none: held by whoever holds the issue (an index, or a
     * report, which holds its copies' again). */
    const char *label;
    unsigned code; /* Its problem code, where it is not 2000 + kind; else 0. */
} litryn_semantic_issue;

/* The problem code an issue is listed with (protocol/problems.txt). */
static inline unsigned litryn_semantic_issue_code(const litryn_semantic_issue *issue)
{
    /* A label two elements share is the one id namespace's problem, 3271 (protocol/problems.txt).
     */
    return issue->code                                      ? issue->code
           : issue->kind == LITRYN_SEMANTIC_DUPLICATE_LABEL ? 3271u
                                                            : 2000u + (unsigned)issue->kind;
}

/* One authored \\ref or \\link, in logical order. A url link has no label. */
typedef struct litryn_semantic_reference
{
    litryn_authored_handle item; /* As an entry's, its places too. */
    litryn_authored_origin in_item;
    litryn_authored_origin target_in_item; /* The to: Symbol or url: String value bytes. */
    size_t story;
    bool generated; /* Built by a call: both places are the calling invocation. */
    bool link, url;
    bool numbered;     /* A `\\ref` showing its target's label or number, which needs one. */
    bool titled;       /* A `\\ref` showing its target's title, which needs one. */
    const char *label; /* Its target's id, held as an entry's; "" for a url. */
} litryn_semantic_reference;

/* A \\title's or \\author's plain text, held as an entry's is. */
typedef struct litryn_semantic_byline
{
    const char *text;
    bool author;
} litryn_semantic_byline;

/* Records in the order their text is read; a mark is how many of each stand before a place. */
typedef struct litryn_semantic_records
{
    litryn_vector entries, issues, references, empty_bodies, bylines, calls;
} litryn_semantic_records;

typedef struct litryn_semantic_mark
{
    size_t entries, issues, references, empty_bodies, bylines, calls;
} litryn_semantic_mark;

/* A call to a name that is no command's of the language. What it is written with was read as text,
 * the records [its own + 1, end), which an index leaves out where the name turns out not to be one
 * of a command that makes text (litryn_semantic_names). */
typedef struct litryn_semantic_call
{
    const char *name;
    litryn_semantic_mark first, end;
} litryn_semantic_call;

/* A note written in an item: its body's records are [first, end) of its facts' `bodies`. */
typedef struct litryn_semantic_note
{
    litryn_authored_handle node;
    size_t entry; /* Its own among the item's. */
    bool footnote, nested;
    litryn_semantic_mark first, end;
} litryn_semantic_note;

/* What one item of a text gives an index, read from the item alone: nothing before it, no style,
 * no declared name and no reading order, and no place in the source but its distance from the
 * item's (litryn_semantic_entry.item). An entry's story, whether it is read and its number are the
 * index's to say. A caption is held whether or not its story is read. */
typedef struct litryn_semantic_facts
{
    litryn_allocator allocator;
    size_t holders;
    litryn_semantic_records item, bodies;
    litryn_vector notes;    /* litryn_semantic_note, a nested one after the note holding it. */
    litryn_vector collects; /* litryn_semantic_mark: after each \\endnotes among the item's. */
    litryn_held_text text;
    bool deep; /* It holds text too deep to read, which could hold a call. */
} litryn_semantic_facts;

/* An index's numbered pieces and what is wrong with them, immutable, held apart from the index by
 * whoever states later what changed since. */
typedef struct litryn_semantic_numbers litryn_semantic_numbers;

typedef struct litryn_semantic_index
{
    litryn_allocator allocator;
    const litryn_semantic_numbers *numbers; /* Held; NULL until it is built or finished. */
    const litryn_authored_result *authored; /* What its entries' items are of; borrowed. */
    /* What evaluation collects, in logical order, until it is finished. */
    litryn_semantic_records collected;
    litryn_vector stories; /* litryn_semantic_story, logical order; empty when evaluated. */
    litryn_vector styles;  /* litryn_semantic_style: styles' counter options. */
    litryn_held_text text; /* Its styles' names, its title and authors, and what is collected. */
    /* The plain text of the first \\title read, and of every \\author read joined with ", ",
     * "" for none (LANGUAGE "\\title, \\author"). */
    const char *title, *authors;
    bool calls;            /* Some story may generate entries or targets. */
    bool pictureless;      /* At least one figure without a picture. */
    size_t made, compared; /* The entries its build numbered, and those it compared. */
} litryn_semantic_index;

/* One story's Content in logical order. `calls` says a command that makes text is called in it, so
 * only evaluation can say what it finally contains; `names`, that a name no artwork has is written
 * in it beside the native commands', which may show a shared value (LANGUAGE §12). */
typedef struct litryn_semantic_story
{
    size_t story;
    litryn_authored_handle body;
    bool reading, calls, names;
    bool non_printing; /* Set in frames on non-printing layers (LANGUAGE §12): not read. */
} litryn_semantic_story;

/* Where the headings of an index were set (LANGUAGE §8, running heads): each placed heading's
 * entry in that index and the page of its first line, in the index's logical order. Built from the
 * composed text owners after layout, never from source; a heading not placed (overset, or in a
 * story set nowhere) is absent. Repeated text reads it, after the text owners it describes. */
typedef struct litryn_semantic_placement
{
    size_t entry, page;
} litryn_semantic_placement;

typedef struct litryn_semantic_placements
{
    const litryn_semantic_placement *items;
    size_t count;
} litryn_semantic_placements;

/* Page references (LANGUAGE §12): the label of the page each target with an id was set on, as
 * the last settle pass placed them, and the values a composition read. Composition repeats while
 * a value read differs from where its target was set, at most four passes; the first pass reads
 * no placements and every page reference shows LITRYN_SEMANTIC_PAGE_ASSUMED, so the result is a
 * function of the source alone, whatever an earlier publication found. */
#define LITRYN_SEMANTIC_PAGE_ASSUMED "1"
#define LITRYN_SEMANTIC_PAGE_PASSES 4u
#define LITRYN_SEMANTIC_PAGE_COUNT "#count"

typedef struct litryn_semantic_page
{
    /* What is read: a target's id; `#count` for the last page; `@<offset>:<story id>` for the
     * page a field in that text owner, that many bytes into its declaration, was set on. Held
     * whole, however long, in the names of the table or the reads holding it. */
    const char *label;
    const char *page; /* Its page's label, numbering prefix included, held as `label` is. */
    litryn_authored_origin origin; /* Of a read: the reference that read it. */
} litryn_semantic_page;

typedef struct litryn_semantic_pages
{
    /* Where targets were set, ascending by label (strcmp), each label once; NULL on the first
     * pass. */
    const litryn_semantic_page *items;
    size_t count;
    bool placed;             /* False on the first pass: every value is assumed. */
    litryn_vector *reads;    /* Out, optional: each value read, appended. */
    litryn_held_text *names; /* With reads: where each read's label is held. */
} litryn_semantic_pages;

/* The page label a reference to label reads: where it was set, else the assumption on the first
 * pass, else empty (a target never set on a page). */
const char *litryn_semantic_page_of(const litryn_semantic_pages *, const char *label);
/* The row setting label's page, found in time logarithmic in the table; NULL for none. */
const litryn_semantic_page *litryn_semantic_page_find(const litryn_semantic_pages *,
                                                      const char *label);
/* Sorts a table's `count` rows by label, keeping of rows with one label the first: its order then
 * that of litryn_semantic_pages.items. *kept is how many rows remain. */
void litryn_semantic_pages_order(litryn_semantic_page *rows, size_t count, size_t *kept);
/* That value, also recorded with the reading origin when the pages collect reads. */
litryn_result litryn_semantic_page_read(const litryn_semantic_pages *, const char *label,
                                        litryn_authored_origin origin, const char **page);
/* The key of a heading's page by its entry in the index the text read: `#e<entry>`. */
#define LITRYN_SEMANTIC_PAGE_ENTRY "#e%zu"
/* The start of a page field's key in its text owner's own text, before that owner's id. */
#define LITRYN_SEMANTIC_PAGE_FIELD "@%zu:"

/* An item's marker, its bytes appended to `out` (a vector of char): its level's bullet, or its
 * number, its level's unless `numbering` (null for none) names a style, then "{n}.", or a format; a
 * format here gives `{n}` and `{p}`, the `parent_length` bytes of `parent`, the enclosing item's
 * label, as a generated list's does (doc.list, SCRIPTING); a heading's number makes it none.
 * A label that cannot be written is none, as in source. */
litryn_result litryn_semantic_item_marker(bool ordered, unsigned level, size_t number,
                                          const litryn_semantic_numbering *numbering,
                                          const char *parent, size_t parent_length,
                                          litryn_vector *out);
litryn_result litryn_semantic_index_init(litryn_semantic_index *, litryn_allocator);
void litryn_semantic_index_destroy(litryn_semantic_index *);

/* What a construct is by its name, no native command's. */
typedef enum litryn_semantic_name
{
    /* A shared value's, shown as itself (LANGUAGE §12), or one whose calls stand as their bytes:
     * nobody's, or a command's that makes no text ("Problems and their stand-ins"). */
    LITRYN_SEMANTIC_NAME_SHOWN,
    LITRYN_SEMANTIC_NAME_DRAWN, /* An artwork's (§5). */
    LITRYN_SEMANTIC_NAME_TEXT,  /* A command's whose calls make text where they stand (§9). */
} litryn_semantic_name;

/* The names of a document and its libraries, `note` and a library's `house.note`. What a construct
 * is written with is text an index reads only where its name is one of a command that makes text.
 */
typedef struct litryn_semantic_names
{
    /* What `name` is in story `story` of the graph. NULL: every name is shown. */
    litryn_semantic_name (*read)(const void *context, size_t story, const char *name);
    /* What `read` answers by, appended to `out` (a vector of char): the same bytes, the same
     * answers for the same stories. */
    litryn_result (*all)(const void *context, litryn_vector *out);
    const void *context;
} litryn_semantic_names;

/* What an item is read from. */
typedef struct litryn_semantic_reader
{
    const litryn_source *source;
    litryn_source_id id;
    const litryn_authored_result *authored;
} litryn_semantic_reader;

/* `item`'s facts, held once, made with an allocator outliving every holder. Immutable: every index
 * of a text holding the item shares them. */
litryn_result litryn_semantic_facts_make(litryn_allocator, const litryn_semantic_reader *,
                                         litryn_authored_handle item,
                                         const litryn_semantic_facts **out);
void litryn_semantic_facts_hold(const litryn_semantic_facts *);
void litryn_semantic_facts_drop(const litryn_semantic_facts *);
/* The oracle: two readings of one item say the same. */
bool litryn_semantic_facts_equal(const litryn_semantic_facts *, const litryn_semantic_facts *);

/* The element ids the publication graph declares (LANGUAGE §12 "Names"): pages, frames,
 * stories and paginates share one namespace with headings, figures, equations and tables, so a
 * text element's id one of these names is a duplicate. `declared` may be null: none. */
typedef struct litryn_semantic_elements
{
    bool (*declared)(const void *context, const char *id);
    /* Every id `declared` answers for, NUL-ended, appended to `out` (a vector of char): the same
     * bytes, the same answers. NULL: an index with a label is diagnosed again whenever built. */
    litryn_result (*names)(const void *context, litryn_vector *out);
    const void *context;
} litryn_semantic_elements;

/* An invocation whose own node can affect a semantic reading (visit in semantic_index.c).
 * Its descendants are counted independently. A row inside a table and an item inside a
 * list are visited with their enclosing element. Keep unfamiliar forms in the reading. */
static inline bool litryn_semantic_reads_invocation(litryn_authored_core_form form)
{
    switch (form)
    {
        case LITRYN_AUTHORED_CORE_DOCUMENT:
        case LITRYN_AUTHORED_CORE_BLANKLINE:
        case LITRYN_AUTHORED_CORE_CODE:
        case LITRYN_AUTHORED_CORE_LISTING:
        case LITRYN_AUTHORED_CORE_PAGE_NUMBER:
        case LITRYN_AUTHORED_CORE_ITEM:
        case LITRYN_AUTHORED_CORE_CONTENTS:
        case LITRYN_AUTHORED_CORE_PAGE_COUNT:
        case LITRYN_AUTHORED_CORE_FIGURE_VISUAL:
        case LITRYN_AUTHORED_CORE_ROW:
        case LITRYN_AUTHORED_CORE_CELL:
        case LITRYN_AUTHORED_CORE_ANCHORED:
        case LITRYN_AUTHORED_CORE_BREAK:
        case LITRYN_AUTHORED_CORE_TODAY:
            return false;
        default:
            return true;
    }
}

/* An item of a text that gives an index something, and what. */
typedef struct litryn_semantic_part
{
    const litryn_semantic_facts *facts;
    litryn_authored_handle item;
} litryn_semantic_part;

/* What an edit did to the parts of one text, in the numbering before every edit stated with it:
 * parts [first, first + was) became `parts`. `whole`: any of them may differ; what is now is read
 * (litryn_semantic_request.parts), the other fields unused. */
typedef struct litryn_semantic_splice
{
    size_t story; /* Among the request's. */
    size_t first, was, count;
    const litryn_semantic_part *parts;
    bool whole;
} litryn_semantic_splice;

/* What a graph's index is built from. */
typedef struct litryn_semantic_request
{
    litryn_semantic_reader from;
    const litryn_semantic_story *stories; /* In the order they are read. */
    size_t count;
    litryn_semantic_names names;
    litryn_semantic_elements elements;
    /* Optional: the parts of story `story`, those of its items holding an invocation a reading
     * reads, an empty inline format or nesting it stops in, appended to `parts` with their facts
     * held for the caller. *held false for a story whose every child is to be read here. */
    litryn_result (*parts)(void *user, size_t story, litryn_vector *parts, bool *held);
    void *user;
    /* Optional: the last index's numbers, and with `spliced` what the edits since replaced, by
     * story and apart: every other part stands. */
    const litryn_semantic_numbers *last;
    bool spliced;
    const litryn_semantic_splice *splices;
    size_t splice_count;
    /* The oracle: the pieces are made from nothing too, INVALID_ARGUMENT when they differ. */
    bool verify;
} litryn_semantic_request;

/* The index of a request's stories: its counters assigned and every reference checked. A refusal
 * is recorded as an issue, never a status. Its pieces are made with the index's allocator, which
 * outlives every holder of its numbers. */
litryn_result litryn_semantic_index_build(litryn_semantic_index *, const litryn_semantic_request *);
/* Number the entries and references collected in logical order, index them and diagnose duplicate
 * labels, a label the graph's elements hold among them. Headings and figures take counters from
 * this order alone; items keep the marker they came with. A missing target is reported unless
 * deferred: while an unevaluated call could still generate it, the source alone cannot say it is
 * missing. */
litryn_result litryn_semantic_index_finish(litryn_semantic_index *, bool defer_missing,
                                           litryn_semantic_elements);
/* The \\ref or \\link at this node as one reference, at its places in the source, its target's id
 * held in `holder`'s text; present false when it has no target. */
litryn_result litryn_semantic_read_reference(litryn_semantic_index *holder, const litryn_source *,
                                             litryn_source_id, const litryn_authored_result *,
                                             litryn_authored_handle, size_t story, bool *present,
                                             litryn_semantic_reference *);
void litryn_semantic_numbers_hold(const litryn_semantic_numbers *);
void litryn_semantic_numbers_drop(const litryn_semantic_numbers *);

/* What changed in an index since one built at revision `since`, when `stated`: the nodes whose
 * entries differ in anything a reader reads of them but where they are written, or that only one
 * of the two has, and those of headings, figures and tables whose place among the entries moved,
 * which their page is told by (litryn_u32 handles, ascending); the keys of the ids that may name
 * another entry (litryn_semantic_id_key, ascending); a bit (1u << kind) for each kind whose entries
 * differ in which nodes, their order, levels or what a listing reads of them; and whether the
 * graph's pages, frames, stories and paginates may have other ids. */
typedef struct litryn_semantic_changes
{
    bool stated;
    litryn_u64 since;
    litryn_vector changed;
    litryn_vector ids; /* litryn_u64 */
    unsigned listings;
    bool elements;
} litryn_semantic_changes;

litryn_result litryn_semantic_changes_init(litryn_semantic_changes *, litryn_allocator);
void litryn_semantic_changes_destroy(litryn_semantic_changes *);
/* States what changed in `index` since the one built at revision `since` whose numbers are `last`:
 * nothing stated unless it was built from those (litryn_semantic_request.last), or when either may
 * hold generated entries. */
litryn_result litryn_semantic_changes_state(litryn_semantic_changes *,
                                            const litryn_semantic_index *index,
                                            const litryn_semantic_numbers *last, litryn_u64 since);
/* `length` bytes held in the index's text, NUL-ended, where they never move: *out them, or ""
 * for none. */
litryn_result litryn_semantic_index_hold(litryn_semantic_index *, const char *bytes, size_t length,
                                         const char **out);
/* Collects an entry, a reference or an issue of `from`'s (NULL: one at its places in the source),
 * its names held in this index's text and its places read in the source. An item's parent is given
 * as its place among those collected. */
litryn_result litryn_semantic_index_add(litryn_semantic_index *, const litryn_semantic_index *from,
                                        const litryn_semantic_entry *);
litryn_result litryn_semantic_index_add_reference(litryn_semantic_index *,
                                                  const litryn_semantic_index *from,
                                                  const litryn_semantic_reference *);
litryn_result litryn_semantic_index_add_issue(litryn_semantic_index *,
                                              const litryn_semantic_issue *);
/* Titles are built in a byte vector (no NUL), as long as their text is. */
/* Appends the literal body text of an authored node, for generated title references only. */
litryn_result litryn_semantic_title(const litryn_source *, litryn_source_id,
                                    const litryn_authored_result *, litryn_authored_handle,
                                    litryn_vector *title, litryn_authored_origin *first);
litryn_result litryn_semantic_title_append(litryn_vector *title, const char *bytes, size_t count);
/* Drops a title's closing word space: one after a figure's caption, before its picture. */
void litryn_semantic_title_trim(litryn_vector *title);
/* Appends a maths notation between the marks, whole or not at all. */
litryn_result litryn_semantic_title_append_math(litryn_vector *title, const char *notation,
                                                size_t count);
/* A bulleted list's marker at `level` (LANGUAGE "Built-in looks"): "•", "–" and "•", repeating. */
const char *litryn_semantic_list_bullet(unsigned level);
/* How many of each stand in `r`. */
litryn_semantic_mark litryn_semantic_mark_of(const litryn_semantic_records *r);
/* The numbering a generated list's item at `level` takes: the list's own (`own`, zero for none),
 * else a `for: \\list(kind: numbered)` style's, as an authored item's (LANGUAGE §8). */
litryn_semantic_numbering litryn_semantic_item_numbering(const litryn_semantic_index *,
                                                         litryn_semantic_numbering own,
                                                         unsigned level);

/* The entries in logical order, a story's one stretch: how many, entry `i` of them (NULL past the
 * last), and where one the index holds stands (SIZE_MAX for none of its), each found in time
 * logarithmic in them. */
size_t litryn_semantic_count(const litryn_semantic_index *);
const litryn_semantic_entry *litryn_semantic_at(const litryn_semantic_index *, size_t i);
size_t litryn_semantic_place(const litryn_semantic_index *, const litryn_semantic_entry *);

/* The entries from a place on, of the kinds in `kinds` (1u << kind; zero, every kind), in order:
 * the pieces holding none of them are passed over. `place` is where the entry last given stands. */
typedef struct litryn_semantic_cursor
{
    const litryn_semantic_index *index;
    unsigned kinds;
    size_t place;
    size_t next, piece, first; /* The cursor's. */
    litryn_driver_reader reader;
} litryn_semantic_cursor;

litryn_semantic_cursor litryn_semantic_from(const litryn_semantic_index *, size_t place,
                                            unsigned kinds);
const litryn_semantic_entry *litryn_semantic_next(litryn_semantic_cursor *);
/* The entries [*first, *first + *count) of story `story`; false when it has none. */
bool litryn_semantic_story_entries(const litryn_semantic_index *, size_t story, size_t *first,
                                   size_t *count);
/* The item an item stands in, and the figure or table a caption is of; NULL for none. */
const litryn_semantic_entry *litryn_semantic_owner(const litryn_semantic_index *,
                                                   const litryn_semantic_entry *);

/* The references, and the inline formats written with nothing in them (`\\emph{}`, `\\nobreak{}`,
 * `\\link(…){}`, LANGUAGE "Inline and paragraph scope"; each whole, where it is in the source), in
 * the order they are read. Start a cursor at zero. */
typedef struct litryn_semantic_records_cursor
{
    size_t piece, next;
    litryn_driver_reader reader;
} litryn_semantic_records_cursor;

const litryn_semantic_reference *litryn_semantic_next_reference(const litryn_semantic_index *,
                                                                litryn_semantic_records_cursor *);
bool litryn_semantic_next_empty(const litryn_semantic_index *, litryn_semantic_records_cursor *,
                                litryn_authored_origin *);

/* What is wrong with it: how many problems, and each, where it is in the source. */
size_t litryn_semantic_issue_count(const litryn_semantic_index *);
litryn_semantic_issue litryn_semantic_issue_at(const litryn_semantic_index *, size_t i);

/* `in_item`, a place counted from `item` (an entry's or a reference's), in the source. */
litryn_authored_origin litryn_semantic_written(const litryn_semantic_index *,
                                               litryn_authored_handle item,
                                               litryn_authored_origin in_item);

static inline litryn_authored_origin litryn_semantic_origin(const litryn_semantic_index *x,
                                                            const litryn_semantic_entry *e)
{
    return litryn_semantic_written(x, e->item, e->in_item);
}

const litryn_semantic_entry *litryn_semantic_find_generated(const litryn_semantic_index *,
                                                            size_t story, size_t occurrence);
const litryn_semantic_entry *litryn_semantic_find_node(const litryn_semantic_index *,
                                                       litryn_authored_handle);
const litryn_semantic_entry *litryn_semantic_find_label(const litryn_semantic_index *,
                                                        const char *label);

/* The key an id is found by, one of LITRYN_SEMANTIC_ID_KEYS and the LITRYN_SEMANTIC_ID_KEY_COUNT
 * from it on: what a reader names an id by that keeps no text. Two ids may share one. */
#define LITRYN_SEMANTIC_ID_KEYS (UINT64_C(3) << 60)
#define LITRYN_SEMANTIC_ID_KEY_COUNT (UINT64_C(1) << 60)
litryn_u64 litryn_semantic_id_key(const char *id);
/* What the ids of `key` name: of each, the first entry that has it (litryn_semantic_find_label),
 * in order, appended to `out` (of const litryn_semantic_entry *). */
litryn_result litryn_semantic_find_key(const litryn_semantic_index *, litryn_u64 key,
                                       litryn_vector *out);

/* Checked rename of one document-wide id: the declaration and every \\ref and \\link
 * target, as a subject or `to:`, anywhere in the authored tree, furniture included, as ascending
 * byte replacements of exactly those Symbols. Insert bytes borrow to. Refuses, with
 * nothing planned: a missing or duplicated declaration, an invalid new name, a new
 * name already declared or referenced (a dangling \\ref would silently bind). In a composed
 * book every file's are planned: `entries` (litryn_u32, optional) receives each edit's source
 * entry, the edits ascending by entry and then by offset; without it an edit in another entry
 * refuses. A declaration in another entry than 0, the caller's own file, refuses either way:
 * another file's label is renamed in that file's session (LANGUAGE §7). */
litryn_result litryn_semantic_rename_plan(const litryn_source *, litryn_source_id,
                                          const litryn_authored_result *, const char *from,
                                          const char *to, litryn_vector *edits,
                                          litryn_vector *entries);

/* The \\image or \\group a figure's body holds; a null handle when it holds none. */
litryn_result litryn_semantic_figure_visual(const litryn_authored_result *,
                                            litryn_authored_handle figure,
                                            litryn_authored_handle *);

/* Collect a command's subject and first binding of each requested name in one walk.
 * Outputs are distinct, and absent arguments leave null handles. */
typedef struct litryn_semantic_option
{
    const char *name;
    litryn_authored_handle *value;
} litryn_semantic_option;

litryn_result litryn_semantic_options_read(const litryn_source *, litryn_source_id,
                                           const litryn_authored_result *, litryn_authored_handle,
                                           size_t entries, litryn_authored_handle *subject,
                                           const litryn_semantic_option *, size_t count);
/* Read one option, including a positional subject; a null handle when absent. */
litryn_result litryn_semantic_option_value(const litryn_source *, litryn_source_id,
                                           const litryn_authored_result *, litryn_authored_handle,
                                           const char *key, litryn_authored_handle *);
/* What a \\link or \\ref's to: names, held in `holder`; "" when it has none. */
litryn_result litryn_semantic_target_label(const litryn_source *, litryn_source_id,
                                           const litryn_authored_result *, litryn_authored_handle,
                                           litryn_held_text *holder, const char **label);
/* The whole value bytes of a named option; empty when absent. */
litryn_result litryn_semantic_option_origin(const litryn_source *, litryn_source_id,
                                            const litryn_authored_result *, litryn_authored_handle,
                                            const char *key, litryn_authored_origin *);
#endif
