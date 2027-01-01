#ifndef LITRYN_SEMANTIC_INDEX_H
#define LITRYN_SEMANTIC_INDEX_H
#include "chunk_driver.h"
#include "counter_format.h"
#include "held_text.h"
#include "litryn/authored.h"
#include "litryn/source.h"
#include "litryn/vector.h"
#include "semantic_flow.h"
#include <stdint.h>

/* Semantic stage: labels, logical order and counters. The publishing graph holds one read from the
 * authored result alone, with no layout, evaluation, page number or source edit. After explicit
 * trust, evaluation may build a second one of the same items, those that call a command as they
 * show (litryn_document_semantics). A label is an identity; an offset, occurrence or page number
 * never stands in for one.
 *
 * An index is a persistent sequence of numbered pieces (PUBLISHING "The semantic index by chunk"):
 * what each item of a text gives it, in the order the texts are read. A piece counts its places
 * from its item and its numbers from what stands before it, so an index made after an edit shares
 * every piece the edit does not replace. Its records are immutable, and stay while an index or its
 * numbers holding them do. */
#define LITRYN_SEMANTIC_MAX_DEPTH 32

/* How deep the children of a node of `kind` stand, itself `depth` deep. A paragraph adds nothing: a
 * list alone holds its items as deep as one with words beside it. */
static inline unsigned litryn_semantic_child_depth(litryn_authored_kind kind, unsigned depth)
{
    return depth + (kind != LITRYN_AUTHORED_PARAGRAPH);
}

/* Lists nest at most this deep; so deep they compile whole in under 192 KiB of stack (test
 * litryn.stack_list-8; docs/VALIDATION.md "Stack"). */
#define LITRYN_SEMANTIC_MAX_LIST_DEPTH 8

typedef enum litryn_semantic_kind
{
    LITRYN_SEMANTIC_HEADING,
    LITRYN_SEMANTIC_FIGURE,
    LITRYN_SEMANTIC_ITEM,
    /* It has no number: it shows the one of what it is of (litryn_semantic_owner). */
    LITRYN_SEMANTIC_CAPTION,
    LITRYN_SEMANTIC_TABLE, /* A table (LANGUAGE §8), counted apart: "Table {n}". */
    /* A \\footnote or \\endnote: its reference mark's label, from its own counter. */
    LITRYN_SEMANTIC_NOTE,
    LITRYN_SEMANTIC_ENDNOTES, /* Where the endnotes of its text before it are collected. */
    /* An \\equation (LANGUAGE §8, §12): counted apart, `numbering: none` by default, "({n})". */
    LITRYN_SEMANTIC_EQUATION
} litryn_semantic_kind;

/* The kinds (1u << kind) a \\contents lists, whose elements so are found without an id. */
#define LITRYN_SEMANTIC_LISTED \
    (1u << LITRYN_SEMANTIC_HEADING | 1u << LITRYN_SEMANTIC_FIGURE | 1u << LITRYN_SEMANTIC_TABLE)

static inline bool litryn_semantic_kind_listed(litryn_semantic_kind kind)
{
    return LITRYN_SEMANTIC_LISTED >> kind & 1u;
}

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

/* What a call made, named so that nothing before the call changes it: by the call, of those it was
 * made in the one written in the text itself, and by its place among all that this one puts in the
 * text. A note's body is put elsewhere: what stands in it is placed there, `mark` its mark's place
 * among the call's. */
typedef struct litryn_semantic_made
{
    litryn_authored_handle call; /* Null for what no call made. */
    litryn_u32 mark, place;
} litryn_semantic_made;

static inline litryn_semantic_made litryn_semantic_unmade(void)
{
    return (litryn_semantic_made){.call = {LITRYN_AUTHORED_INDEX_NONE}};
}

/* A note a call made, by the name of its body, which stands first in what is put elsewhere: its
 * mark, which has its entry. */
static inline litryn_semantic_made litryn_semantic_made_note(litryn_semantic_made body)
{
    return (litryn_semantic_made){.call = body.call, .place = body.mark};
}

static inline bool litryn_semantic_same_made(litryn_semantic_made a, litryn_semantic_made b)
{
    return a.call.index == b.call.index && a.mark == b.mark && a.place == b.place;
}

/* An element as one number, below 1 << LITRYN_SEMANTIC_ELEMENT_BITS: its node, or with none what a
 * call made where it stands, by its place there. Zero for nothing, and for what has no such number:
 * what stands in a note's body a call made, or past the first 2^24 - 1 places. Numbers ascend by
 * place, a node's own before every place, and then by node. */
#define LITRYN_SEMANTIC_ELEMENT_BITS 57u

static inline litryn_u64 litryn_semantic_element(litryn_authored_handle node,
                                                 litryn_semantic_made made)
{
    const bool written = node.index != LITRYN_AUTHORED_INDEX_NONE;
    const bool called = made.call.index != LITRYN_AUTHORED_INDEX_NONE && !made.mark && made.place &&
                        made.place < (litryn_u32)1 << 24;
    return written  ? (litryn_u64)node.index + 1
           : called ? (litryn_u64)made.place << 33 | ((litryn_u64)made.call.index + 1)
                    : 0;
}

/* The node of an element, or the call that made it, *place then its place, else zero. */
static inline litryn_authored_handle litryn_semantic_element_node(litryn_u64 element,
                                                                  litryn_u32 *place)
{
    *place = (litryn_u32)(element >> 33);
    return (litryn_authored_handle){(litryn_u32)(element & ((UINT64_C(1) << 33) - 1)) - 1};
}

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
    bool reading;      /* In the document's reading order. */
    bool listed;       /* A heading \contents lists; false for `contents: false`. */
    bool non_printing; /* In a story on a non-printing layer: no reference target. */
    /* Built by a call: node is null, `made` names it, and its place is the calling invocation, the
     * only real source it has. */
    bool generated;
    bool pictureless; /* A figure with no visual, still numbered and addressable. */
    bool unmarked;    /* A footnote read with `numbering: none`, numbered all the same. */
    bool awaits;      /* An item, in facts: its list is another part's, to be asked by the index. */
    litryn_semantic_made made;
    /* Its id, `style:` and figure `kind:` (LANGUAGE §8), NUL-ended and held as its title is, ""
     * for none (a NULL reads as ""). */
    const char *label;
    /* Its own `numbering:` in facts, and in an index the one that applies; its `start:` (zero:
     * none) and `style:`. */
    litryn_semantic_numbering numbering;
    unsigned start;
    /* Its number (litryn_semantic_label), zero for none: where `set`, itself; else how far it is
     * past what stands before its piece, for only the index can tell that. */
    unsigned value;
    bool set;
    /* What an item or an \\endnotes stands in, an item, and what a caption is of, a figure or a
     * table (litryn_semantic_owner): how many entries stand before it in their piece, or among the
     * records they are read with; SIZE_MAX where it is none of those, `owner` then its element
     * (litryn_semantic_element), zero for none. */
    size_t parent;
    litryn_u64 owner;
    const char *style;
    /* Literal body text, generated use only, as long as it is written: NUL-ended, held with the
     * entry. */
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
    litryn_authored_handle node; /* Null when a call built it. */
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
    litryn_authored_handle node;
    bool author;
} litryn_semantic_byline;

/* An issue, and an inline format written with nothing in it, as an item's records hold them. */
typedef struct litryn_semantic_found
{
    litryn_semantic_issue issue;
    litryn_authored_handle node;
} litryn_semantic_found;

typedef struct litryn_semantic_empty
{
    litryn_authored_origin in_item;
    litryn_authored_handle node;
} litryn_semantic_empty;

/* A picture a call made, which the graph draws: its spelling, held as an entry's title is, the
 * call's place in the item, and whether it stands in text, not as a figure's. */
typedef struct litryn_semantic_drawing
{
    const unsigned char *spelling;
    size_t length;
    litryn_authored_origin in_item;
    bool in_text;
} litryn_semantic_drawing;

/* A call whose Lua was not run to its end (SCRIPTING "Limits of one call"): of a command's calls,
 * in the order the texts are read, the first to meet a limit of one call, or one after it, which
 * was not run at all. */
typedef struct litryn_semantic_stopped
{
    litryn_authored_handle call;
    /* The command's name, a library's behind the library's and a dot, held as an entry's title is;
     * so are the words of the limit it met, NULL for one not run. */
    const char *command, *words;
} litryn_semantic_stopped;

/* How many of an item's records of each kind stand before a place in it. */
typedef struct litryn_semantic_mark
{
    litryn_u32 entries, issues, references, empty_bodies, bylines, calls;
} litryn_semantic_mark;

/* A call to a name that is no command's of the language. What it is written with was read as text,
 * the records [its own + 1, end), which an index leaves out where the name turns out not to be one
 * of a command that makes text (litryn_semantic_names). */
typedef struct litryn_semantic_call
{
    const char *name;
    litryn_semantic_mark first, end;
} litryn_semantic_call;

/* A note of an item: its body's records are those from `first` up to `end`. */
typedef struct litryn_semantic_note
{
    litryn_authored_handle node; /* Null when a call built it. */
    litryn_u32 part;             /* How many \\endnotes of the item's stand before it. */
    litryn_u32 entry;            /* Its own, unless it is `begun`. */
    bool footnote;
    bool begun; /* It began before what these records are of, which goes on with its body. */
    litryn_semantic_mark first, end;
} litryn_semantic_note;

/* A list as its items take it: whether they are numbered, the first one's value, and its own
 * `numbering:` and `style:`. */
typedef struct litryn_semantic_list
{
    bool numbered;
    unsigned start;
    litryn_semantic_numbering numbering;
    const char *style;
} litryn_semantic_list;

/* How the children of a body stand in their text, for whoever reads them apart from it. */
typedef struct litryn_semantic_standing
{
    unsigned depth; /* How deep they are in the text, 1 for its own. */
    unsigned lists; /* How many lists are round them, */
    bool listed;    /* the innermost of which has them for its own. */
    bool note;      /* They are in a note's body, */
    bool footnote;  /* a footnote's. */
    bool unread;    /* What holds them is no text an index reads: a picture, an anchored object. */
    bool bytes; /* It stands as its bytes: they count as they are written, no call in them run. */
    litryn_authored_handle item;    /* The innermost item round them, null for none. */
    litryn_authored_handle figure;  /* The innermost figure or table. */
    litryn_authored_handle picture; /* That figure's picture. */
} litryn_semantic_standing;

/* An item of a text, or a child of a body in one, and how it stands. */
typedef struct litryn_semantic_unit
{
    litryn_authored_handle item;
    litryn_semantic_standing at;
} litryn_semantic_unit;

/* What of a text one part of it is. An item whose bodies hold little is one part. A body with more
 * in it than an edit reads again for nothing (litryn_authored_reuse_sequence) is read by its
 * children instead, each a unit of its own, and what holds it in stretches round it: up to its
 * first such body, from there to the next, and after the last. */
typedef struct litryn_semantic_stretch
{
    litryn_semantic_unit unit;
    litryn_authored_handle after;    /* The body it begins behind; null: at the item's start. */
    litryn_authored_handle inner;    /* The body it ends at; null: at the item's end. */
    litryn_semantic_standing within; /* How that one's children stand, */
    litryn_semantic_list list;       /* and what they take of a list whose they are. */
    litryn_authored_handle item;     /* The innermost item round it: of one in a note, its mark. */
} litryn_semantic_stretch;

/* What names a stretch among its text's: no two have one name. */
static inline litryn_authored_handle litryn_semantic_named(const litryn_semantic_stretch *s)
{
    return litryn_authored_handle_is_valid(s->after) ? s->after : s->unit.item;
}

/* What one stretch of a text gives an index, read from its item alone: nothing before it, no
 * style, no declared name and no reading order, and no place in the source but its distance from
 * the item's (litryn_semantic_entry.item). An entry's story, whether it is read and its number are
 * the index's to say, and what the items of a list have of it where that is another part's. A
 * caption is held whether or not its story is read. Read as it is written, or stated as it shows
 * (semantic_showing.h). Immutable, one piece of memory with every name in it. */
typedef struct litryn_semantic_facts
{
    litryn_allocator allocator;
    size_t holders, bytes;
    litryn_semantic_stretch of;
    /* The records of each kind in the order their text is read, each but a call of the node it
     * names: the item's own up to `item`, then its notes' bodies' up to `all`. Of a unit in a
     * note's body all are of that note, `begun`. */
    const litryn_semantic_entry *entries;
    const litryn_semantic_found *issues;
    const litryn_semantic_reference *references;
    const litryn_semantic_empty *empty_bodies;
    const litryn_semantic_byline *bylines;
    const litryn_semantic_call *calls;
    const litryn_semantic_note *notes;    /* In the order they are read; one `begun` is first. */
    const litryn_semantic_mark *collects; /* After each \\endnotes among the item's own. */
    /* As it shows: the pictures calls made, and the calls not run to their end. */
    const litryn_semantic_drawing *drawn;
    const litryn_semantic_stopped *stopped;
    litryn_semantic_mark item, all;
    litryn_u32 note_count, collect_count, drawn_count, stopped_count;
    const struct litryn_semantic_facts *written; /* As it shows: as it is written, held. */
    bool deep;   /* It holds text too deep to read, which could hold a call. */
    bool refers; /* It reads the index beyond this story (a running head reads a page answer). */
} litryn_semantic_facts;

/* An item's facts being gathered: the lists they will have, whose names are held here, and whether
 * those are its notes' bodies' by now. */
typedef struct litryn_semantic_gathering
{
    litryn_allocator allocator;
    litryn_vector entries, issues, references, empty_bodies, bylines, calls;
    litryn_vector notes, collects, drawn, stopped;
    litryn_held_text text;
    litryn_semantic_mark item; /* Where the item's own records ended, in its notes' bodies. */
    bool bodies, deep, refers;
    litryn_semantic_stretch of; /* As the facts'. */
} litryn_semantic_gathering;

/* An index's numbered pieces and what is wrong with them, immutable, held apart from the index by
 * whoever states later what changed since. */
typedef struct litryn_semantic_numbers litryn_semantic_numbers;

typedef struct litryn_semantic_index
{
    litryn_allocator allocator;
    const litryn_semantic_numbers *numbers; /* Held; NULL until it is built. */
    const litryn_authored_result *authored; /* What its entries' items are of; borrowed. */
    litryn_vector stories;                  /* litryn_semantic_story, logical order. */
    litryn_vector styles;                   /* litryn_semantic_style: styles' counter options. */
    litryn_held_text text;                  /* Its styles' names, its title and authors. */
    /* The plain text of the first \\title read, and of every \\author read joined with ", ",
     * "" for none (LANGUAGE "\\title, \\author"). */
    const char *title, *authors;
    bool calls;            /* Some story may generate entries or targets. */
    bool pictureless;      /* At least one figure without a picture. */
    size_t made, compared; /* The entries its build numbered, and those it compared. */
} litryn_semantic_index;

/* One story's Content in logical order. `calls` says a command that makes text is called in it, so
 * only evaluation can say what it finally contains; `names`, that a name no artwork has is written
 * in it beside the native commands', which may show a shared value (LANGUAGE §12); `refers`, that
 * it may read the index beyond its own numbers through a \\ref, \\link, \\contents or
 * a call that can make one. A running head reads a page answer. */
typedef struct litryn_semantic_story
{
    size_t story; /* For a repeated text: its definition, never a page copy. */
    litryn_authored_handle body;
    bool reading, calls, names, refers;
    bool entries; /* At least one numbered piece has entries in this text. */
    /* A repeated text follows the document's stories. It is not read. It starts
     * its own counters and all copies use these entries. */
    bool repeated;
    bool non_printing; /* Set in frames on non-printing layers (LANGUAGE §12): not read. */
} litryn_semantic_story;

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
/* The key of the page a heading, figure or table was set on, `#e` and what names the entry in the
 * index the text read: the node it is written as, or of one a call made its litryn_semantic_made.
 * Where it stands among the entries is no part of it: they come and go before it. */
#define LITRYN_SEMANTIC_PAGE_ENTRY "#e%u"
#define LITRYN_SEMANTIC_PAGE_ENTRY_MADE "#e%u+%u+%u"
#define LITRYN_SEMANTIC_PAGE_ENTRY_BYTES sizeof("#e4294967295+4294967295+4294967295")
void litryn_semantic_page_entry(const litryn_semantic_entry *,
                                char key[LITRYN_SEMANTIC_PAGE_ENTRY_BYTES]);
/* The start of a page field's key in its text owner's own text, before that owner's id: how far
 * into the owner's declaration it is written, or of one a call made, the call is, and then its mark
 * and its place (litryn_semantic_made). */
#define LITRYN_SEMANTIC_PAGE_FIELD "@%zu:"
#define LITRYN_SEMANTIC_PAGE_FIELD_MADE "@%zu+%u+%u:"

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

/* The facts of a unit's stretches, in order, each held once, appended to `out` (of const
 * litryn_semantic_facts *) whether or not it fails: of all of it, or with `opens` one more than the
 * bodies in it that are read by their children. The allocator outlives every holder; every index of
 * a text holding the item shares them. */
litryn_result litryn_semantic_facts_make(litryn_allocator, const litryn_semantic_reader *,
                                         const litryn_semantic_unit *unit, bool opens,
                                         litryn_vector *out);
void litryn_semantic_facts_drop_all(litryn_vector *facts);
/* How the children of a text's own body stand in it. */
litryn_semantic_standing litryn_semantic_own_standing(void);
/* Whether the children of two bodies stand alike. */
bool litryn_semantic_same_standing(const litryn_semantic_standing *,
                                   const litryn_semantic_standing *);
/* `e`, a list item, takes what the next item of `list` has of it, `*next` its value, which moves on
 * to the one after. No reader is shown the value of an item whose list is not numbered: it is zero,
 * and none is counted. */
void litryn_semantic_list_item(const litryn_semantic_list *list, unsigned *next,
                               litryn_semantic_entry *e);
litryn_result litryn_semantic_gathering_init(litryn_semantic_gathering *, litryn_allocator);
void litryn_semantic_gathering_destroy(litryn_semantic_gathering *);
/* How many records of each kind are gathered; OVERFLOW past what a mark counts. */
litryn_result litryn_semantic_gathered(const litryn_semantic_gathering *,
                                       litryn_semantic_mark *out);
/* A note, whose mark is entry `entry`, SIZE_MAX for one `begun`: where its body's records stand is
 * still to be told. */
litryn_result litryn_semantic_gather_note(litryn_semantic_gathering *, litryn_authored_handle node,
                                          size_t entry, bool footnote);
/* An \\endnotes of the item's own, just gathered: the endnotes before it are collected here. */
litryn_result litryn_semantic_gather_collector(litryn_semantic_gathering *);
/* What is gathered from here on is of the item's notes' bodies. */
litryn_result litryn_semantic_gather_bodies(litryn_semantic_gathering *);
/* The records of `bodies`, gathered apart from `own` for its notes, whose places count from there,
 * become those of its notes' bodies; `bodies` has none then. */
litryn_result litryn_semantic_gathering_join(litryn_semantic_gathering *own,
                                             litryn_semantic_gathering *bodies);
/* What is gathered as facts, held once: of the stretch as it shows, `written` its facts as it is
 * written, or NULL as it is written. */
litryn_result litryn_semantic_gathering_seal(const litryn_semantic_gathering *,
                                             const litryn_semantic_facts *written,
                                             const litryn_semantic_facts **out);
/* None of its records any more, the names they had still held. */
void litryn_semantic_gathering_clear(litryn_semantic_gathering *);
void litryn_semantic_facts_hold(const litryn_semantic_facts *);
void litryn_semantic_facts_drop(const litryn_semantic_facts *);
/* Whether what two lists give their items is the same. */
bool litryn_semantic_same_list(const litryn_semantic_list *, const litryn_semantic_list *);
/* The oracle: two readings of one stretch say the same. */
bool litryn_semantic_facts_equal(const litryn_semantic_facts *, const litryn_semantic_facts *);
/* Whether what a part shows, read as written in story `story` of the graph, is evaluation's to
 * say: it calls a command that makes text, or holds text too deep to read, and what holds it does
 * not stand as its bytes. */
bool litryn_semantic_facts_open(const litryn_semantic_facts *, const litryn_semantic_names *,
                                size_t story);

/* `o`, a place in the source, as one in the item written at `item` (litryn_semantic_entry.item). */
static inline litryn_authored_origin litryn_semantic_in_item(litryn_authored_origin o,
                                                             litryn_authored_origin item)
{
    o.start = o.start || o.length ? o.start - item.start + 1 : 0;
    return o;
}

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
 * Its descendants are counted independently. Keep unfamiliar forms in the reading. */
static inline bool litryn_semantic_reads_invocation(litryn_authored_core_form form)
{
    switch (form)
    {
        case LITRYN_AUTHORED_CORE_DOCUMENT:
        case LITRYN_AUTHORED_CORE_BLANKLINE:
        case LITRYN_AUTHORED_CORE_CODE:
        case LITRYN_AUTHORED_CORE_LISTING:
        case LITRYN_AUTHORED_CORE_PAGE_NUMBER:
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

/* What an edit did to the parts of one text, the stretches of it that give an index something, in
 * the numbering before every edit stated with it: parts [first, first + was) became `parts`.
 * `whole`: any of them may differ; what is now is read (litryn_semantic_request.parts), the other
 * fields unused. */
typedef struct litryn_semantic_splice
{
    size_t story; /* Among the request's. */
    size_t first, was, count;
    const litryn_semantic_facts *const *parts;
    bool whole;
} litryn_semantic_splice;

/* What an index is built from. */
typedef struct litryn_semantic_request
{
    litryn_semantic_reader from;
    const litryn_semantic_story *stories; /* In the order they are read. */
    size_t count;
    litryn_semantic_names names;
    litryn_semantic_elements elements;
    /* Optional: the facts of the parts of story `story`, in the order they are written, those
     * stretches of it that hold an invocation a reading reads, an empty inline format or nesting it
     * stops in, or begin or end at a body, appended to `parts`, held for the caller, whether or not
     * it fails. *held false for a story whose every child is to be read here. */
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
/* Which story of an index, whose numbers these are, has the text of `body`, most often the one at
 * `place`; SIZE_MAX for none. */
size_t litryn_semantic_numbers_story(const litryn_semantic_numbers *, size_t place,
                                     litryn_authored_handle body);
/* Of the parts that story is entered as those from `first` up to `end`, or to their last, their
 * facts appended to `parts`, held for the caller, whether or not it fails. */
litryn_result litryn_semantic_numbers_parts(const litryn_semantic_numbers *, size_t story,
                                            size_t first, size_t end, litryn_vector *parts);
/* The oracle: two indexes of one authored result list the same, piece by piece. */
bool litryn_semantic_index_equal(const litryn_semantic_index *, const litryn_semantic_index *);
void litryn_semantic_numbers_hold(const litryn_semantic_numbers *);
void litryn_semantic_numbers_drop(const litryn_semantic_numbers *);

/* Parts [first, first + was) of a story of one index, in whose place another has [at, at + made).
 */
typedef struct litryn_semantic_difference
{
    size_t first, was, at, made;
} litryn_semantic_difference;

/* What differs between the parts of story `story` of the index numbered `last` and of story
 * `now_story` of the one numbered `now`, in order and apart, appended to `out`: every part whose
 * facts are not those the other has. It costs what differs where the one index was made from the
 * other through any number of edits. */
litryn_result litryn_semantic_numbers_differ(const litryn_semantic_numbers *last, size_t story,
                                             const litryn_semantic_numbers *now, size_t now_story,
                                             litryn_vector *out);
/* The label of the entry an element has among them (litryn_semantic_element), appended to `out` (a
 * vector of char): nothing for none. */
litryn_result litryn_semantic_numbers_label(const litryn_semantic_numbers *, litryn_u64 element,
                                            litryn_vector *out);
/* Whether a text reads the same of two indexes, whose numbers these are: of the entries of the
 * graph's story `story`, or with SIZE_MAX of every entry and of the title and the authors, each
 * entry the same by name (litryn_semantic_element) and in order. Told at once where one was made
 * from the other through any number of edits, false then also where what an edit changed was put
 * back by a later one. */
bool litryn_semantic_numbers_read_same(const litryn_semantic_numbers *,
                                       const litryn_semantic_numbers *, size_t story);

/* What changed in an index since one built at revision `since`, when `stated`: the elements whose
 * entries may differ in anything a reader reads of them but where they are written, their labels
 * too, or that only one of the two has (litryn_semantic_element, ascending, none for one without a
 * number); the keys of the ids that may name another entry (litryn_semantic_id_key, ascending); a
 * bit (1u << kind) for each kind whose entries differ in which elements, their order, levels or
 * what a listing reads of them; and whether the graph's pages, frames, stories and paginates may
 * have other ids. */
typedef struct litryn_semantic_changes
{
    bool stated;
    litryn_u64 since;
    litryn_vector changed, ids; /* litryn_u64 */
    unsigned listings;
    bool elements;
} litryn_semantic_changes;

litryn_result litryn_semantic_changes_init(litryn_semantic_changes *, litryn_allocator);
void litryn_semantic_changes_destroy(litryn_semantic_changes *);
/* States what changed in `index` since the one built at revision `since` whose numbers are `last`:
 * nothing stated unless it was built from those (litryn_semantic_request.last), or when either
 * leaves what a call makes to evaluation. */
litryn_result litryn_semantic_changes_state(litryn_semantic_changes *,
                                            const litryn_semantic_index *index,
                                            const litryn_semantic_numbers *last, litryn_u64 since);
/* `length` bytes held in the index's text, NUL-ended, where they never move: *out them, or ""
 * for none. */
litryn_result litryn_semantic_index_hold(litryn_semantic_index *, const char *bytes, size_t length,
                                         const char **out);
/* Titles are built in a byte vector (no NUL), as long as their text is. */
/* Appends the literal body text of an authored node, for generated title references only. */
litryn_result litryn_semantic_title(const litryn_source *, litryn_source_id,
                                    const litryn_authored_result *, litryn_authored_handle,
                                    litryn_vector *title, litryn_authored_origin *first);
/* Appends text as it shows: a run that is no text one U+FFFD, a character that ends a line a word
 * space. */
litryn_result litryn_semantic_title_append(litryn_vector *title, const char *bytes, size_t count);
/* White space in a title: `scalar` itself where it is a `\\space(kind)`'s, a fixed-width one; for
 * any other, a tab or a line end, a word space, unless the title is empty or ends in one. */
litryn_result litryn_semantic_title_space(litryn_vector *title, litryn_u32 scalar);
/* Drops a title's closing word space: one after a figure's caption, before its picture. */
void litryn_semantic_title_trim(litryn_vector *title);
/* Appends a maths notation between the marks, whole, or not at all when it is not text. */
litryn_result litryn_semantic_title_append_math(litryn_vector *title, const char *notation,
                                                size_t count);
/* A bulleted list's marker at `level` (LANGUAGE "Built-in looks"): "•", "–" and "•", repeating. */
const char *litryn_semantic_list_bullet(unsigned level);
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
/* What the index says of the graph's story `story`; NULL where it does not read it. */
const litryn_semantic_story *litryn_semantic_story_of(const litryn_semantic_index *, size_t story);
/* The entries [*first, *first + *count) of story `story`; false when it has none. */
bool litryn_semantic_story_entries(const litryn_semantic_index *, size_t story, size_t *first,
                                   size_t *count);
/* The item an item or an \\endnotes stands in, and the figure or table a caption is of, whose
 * number it shows; NULL for none. */
const litryn_semantic_entry *litryn_semantic_owner(const litryn_semantic_index *,
                                                   const litryn_semantic_entry *);

/* Where an index was last asked for a label, for whoever asks for one after another: what stands
 * near it is found from there, not from the start. Begin at zero; it is of one index's numbers. */
typedef struct litryn_semantic_near
{
    size_t piece;
    litryn_driver_reader reader;

    struct
    {
        litryn_u64 what; /* What is counted, zero for nothing yet; */
        size_t piece;    /* and how far it has come before this piece. */
        unsigned value;
        unsigned char style; /* A heading level's: how the last one there writes its number. */
    } counted[16];
} litryn_semantic_near;

/* Where in a label its number stands, without the format's text: from its first placeholder to the
 * end of its last, `2.1` of `Figure {1}.{n}` (LANGUAGE §8, `\ref(show: number)`). */
typedef struct litryn_semantic_span
{
    size_t start, end;
} litryn_semantic_span;

/* The label of an entry of the index, "1.2", "Figure 3", an item's marker, as long as its format
 * and its numbers make it, appended to `out` (a vector of char): nothing where it has none. No
 * entry holds it: it is told from what is counted before the entry, in time logarithmic in the
 * index, or beside `near` in the time of what stands between. *number (NULL: not asked), where its
 * number stands in what was appended. */
litryn_result litryn_semantic_label(const litryn_semantic_index *, litryn_semantic_near *near,
                                    const litryn_semantic_entry *, litryn_vector *out,
                                    litryn_semantic_span *number);
/* Whether that is anything. */
bool litryn_semantic_labelled(const litryn_semantic_index *, const litryn_semantic_entry *);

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
/* The pictures calls made, in the order of their items, `call` where the call that made it is in
 * the source; NULL past the last. */
const litryn_semantic_drawing *litryn_semantic_next_drawing(const litryn_semantic_index *,
                                                            litryn_semantic_records_cursor *,
                                                            litryn_authored_origin *call);
/* The calls not run to their end, in the order they were reached, `item` how many of the index's
 * items stand before the one each is in; NULL past the last. */
const litryn_semantic_stopped *litryn_semantic_next_stopped(const litryn_semantic_index *,
                                                            litryn_semantic_records_cursor *,
                                                            size_t *item);
/* How many of its items stand before part `part` of story `story`
 * (litryn_semantic_numbers_parts). */
size_t litryn_semantic_items_before(const litryn_semantic_index *, size_t story, size_t part);

/* What is wrong with it: how many problems, and each, where it is in the source. One read after
 * another is found beside it; start a cursor at zero. */
size_t litryn_semantic_issue_count(const litryn_semantic_index *);
litryn_semantic_issue litryn_semantic_issue_at(const litryn_semantic_index *,
                                               litryn_semantic_records_cursor *, size_t i);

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
                                                            litryn_semantic_made);
const litryn_semantic_entry *litryn_semantic_find_node(const litryn_semantic_index *,
                                                       litryn_authored_handle);
/* Either's, by its number (litryn_semantic_element). */
const litryn_semantic_entry *litryn_semantic_find_element(const litryn_semantic_index *,
                                                          litryn_u64 element);
/* The same, looked for beside the last one found with `near` first. */
const litryn_semantic_entry *litryn_semantic_find_near(const litryn_semantic_index *,
                                                       litryn_semantic_near *near,
                                                       litryn_u64 element);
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

/* A Symbol of the authored tree that names an element: the id of one of the text's, a \\heading or
 * a \\figure say, which `declares` it, or the target of a \\ref or \\link. */
typedef struct litryn_semantic_mention
{
    litryn_authored_origin at;
    bool declares;
} litryn_semantic_mention;

/* Each that is spelled `name`, wherever it stands, furniture included, appended to `out` in the
 * order of the tree; *taken whether one is spelled `other`. */
litryn_result litryn_semantic_mentions(const litryn_source *, litryn_source_id,
                                       const litryn_authored_result *, const char *name,
                                       const char *other, litryn_vector *out, bool *taken);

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

/* The call whose `alt` says what `visual`, a picture in text or in a figure, shows: its own, or
 * where it is a \\group writing none, that of the \\image it holds, when that writes one. */
litryn_result litryn_semantic_described(const litryn_source *, litryn_source_id,
                                        const litryn_authored_result *,
                                        litryn_authored_handle visual, litryn_authored_handle *);

/* Collect a command's subject and first binding of each requested name in one walk.
 * Outputs are distinct, and arguments that are absent, or whose value is, leave null handles. */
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
