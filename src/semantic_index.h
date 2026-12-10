#ifndef LITRYN_SEMANTIC_INDEX_H
#define LITRYN_SEMANTIC_INDEX_H
#include "counter_format.h"
#include "litryn/authored.h"
#include "litryn/source.h"
#include "litryn/vector.h"
#include "semantic_flow.h"

/* Semantic stage: labels, logical order and counters. The publishing graph holds one recomputed
 * from the authored result, with no layout, evaluation, page number or source edit, in time and
 * storage proportional to authored nodes. After explicit trust, evaluation may build a second one
 * in the same shape holding what reached calls actually produced. A label is an identity; an
 * offset, occurrence or page number never stands in for one. */
#define LITRYN_SEMANTIC_LABEL_BYTES 64
#define LITRYN_SEMANTIC_NUMBER_BYTES 64
#define LITRYN_SEMANTIC_TITLE_BYTES 160
#define LITRYN_SEMANTIC_MAX_DEPTH 32
#define LITRYN_SEMANTIC_MAX_LIST_DEPTH 8

typedef enum litryn_semantic_kind
{
    LITRYN_SEMANTIC_HEADING,
    LITRYN_SEMANTIC_FIGURE,
    LITRYN_SEMANTIC_ITEM,
    LITRYN_SEMANTIC_CAPTION, /* number holds the generated "Figure N." or "Table N." prefix. */
    LITRYN_SEMANTIC_TABLE,   /* A table (LANGUAGE_12 §8), counted apart: "Table {n}". */
    /* A \\footnote or \\endnote: its reference mark's label, from its own counter. */
    LITRYN_SEMANTIC_NOTE,
    LITRYN_SEMANTIC_ENDNOTES, /* Where the endnotes of its text before it are collected. */
    /* An \\equation (LANGUAGE_12 §8, §12): counted apart, `numbering: none` by default, "({n})". */
    LITRYN_SEMANTIC_EQUATION
} litryn_semantic_kind;

/* A style's counter options, for the numbering of the elements it applies to: by name (`style:`,
 * through `base`), or by its `for:` selector. */
typedef struct litryn_semantic_style
{
    char id[LITRYN_SEMANTIC_LABEL_BYTES];
    size_t base; /* Index of its base style, or SIZE_MAX. */
    /* `for:` 0 none, 1 \\heading, 2 \\figure, 3 \\list, 4 a \\table's, 5 \\footnote, 6 \\endnote,
     * 7 \\equation. */
    unsigned char command;
    unsigned level; /* `for:` level, zero for any. */
    bool numbered;  /* `for: \list(kind: numbered)`. */
    /* `for: \\figure(kind: plate)`: the kind it selects, "" for every figure (LANGUAGE_12 §8). */
    char kind[LITRYN_SEMANTIC_LABEL_BYTES];
    litryn_semantic_numbering numbering;
} litryn_semantic_style;

typedef struct litryn_semantic_entry
{
    litryn_semantic_kind kind;
    litryn_authored_handle node;
    litryn_authored_origin origin;
    litryn_authored_origin label_origin; /* The label Symbol's own bytes; empty without one. */
    litryn_authored_origin text_origin;  /* First literal title/caption text; a reveal target. */
    size_t story;
    unsigned level;    /* Heading 1-6, one-based list depth of an item, a note 1 foot, 2 end. */
    bool numbered;     /* Heading/figure counter participation; an item's list is numbered. */
    bool reading;      /* False for a story the explicit reading order omits. */
    bool listed;       /* A heading \contents lists; false for `contents: false`. */
    bool non_printing; /* In a story on a non-printing layer: no reference target. */
    /* Built by a call: node is null, occurrence is its realization ordinal in this story, and
     * origin is the calling invocation, the only real source it has. */
    bool generated;
    size_t occurrence;
    char label[LITRYN_SEMANTIC_LABEL_BYTES];
    char number[LITRYN_SEMANTIC_NUMBER_BYTES]; /* Its label: "1.2", "Figure 3", an item marker. */
    /* The number itself within that label, without the format's text: from its first placeholder
     * to its last, `2.1` of `Figure {1}.{n}` (LANGUAGE_12 §8, `\ref(show: number)`). */
    unsigned char number_start, number_end;
    /* Its own `numbering:`, `start:` (zero: none) and `style:`, and an item's value and parent
     * item (an index into entries, SIZE_MAX at the top). */
    litryn_semantic_numbering numbering;
    unsigned start, value;
    size_t parent;
    char style[LITRYN_SEMANTIC_LABEL_BYTES];
    char title[LITRYN_SEMANTIC_TITLE_BYTES]; /* Literal body text, generated use only. */
    /* A figure's `kind:` (LANGUAGE_12 §8), "" for the default `figure`: each kind counts apart. */
    char figure_kind[LITRYN_SEMANTIC_LABEL_BYTES];
} litryn_semantic_entry;

typedef enum litryn_semantic_issue_kind
{
    LITRYN_SEMANTIC_DUPLICATE_LABEL,
    LITRYN_SEMANTIC_MISSING_TARGET,
    LITRYN_SEMANTIC_LIST_DEPTH,
    LITRYN_SEMANTIC_NON_PRINTING_TARGET, /* At the reference: its target is not output. */
    /* An \\endnote with no \\endnotes after it in its text to collect it. */
    LITRYN_SEMANTIC_ENDNOTE_UNCOLLECTED
} litryn_semantic_issue_kind;

typedef struct litryn_semantic_issue
{
    litryn_semantic_issue_kind kind;
    litryn_authored_origin origin;
    char label[LITRYN_SEMANTIC_LABEL_BYTES];
} litryn_semantic_issue;

/* One authored \\ref or \\link, in logical order. A url link has no label. */
typedef struct litryn_semantic_reference
{
    litryn_authored_origin origin;
    litryn_authored_origin target; /* The to: Symbol or url: String value bytes. */
    size_t story;
    bool generated; /* Built by a call: both origins are the calling invocation. */
    bool link, url;
    char label[LITRYN_SEMANTIC_LABEL_BYTES];
} litryn_semantic_reference;

typedef struct litryn_semantic_index
{
    litryn_allocator allocator;
    litryn_vector entries; /* Logical order: reading stories first, then the rest. */
    litryn_vector issues;
    litryn_vector by_node, by_label; /* Sorted size_t indices into entries. */
    litryn_vector by_occurrence;     /* Generated entries by story, then occurrence. */
    litryn_vector references;
    litryn_vector stories; /* litryn_semantic_story, logical order; empty when evaluated. */
    litryn_vector styles;  /* litryn_semantic_style: styles' counter options. */
    bool calls;            /* Some story may generate entries or targets. */
} litryn_semantic_index;

/* One story's Content in logical order. calls says it holds an invocation that could
 * reach a registered command, so only evaluation can say what it finally contains. */
typedef struct litryn_semantic_story
{
    size_t story;
    litryn_authored_handle body;
    bool reading, calls;
    bool non_printing; /* Set in frames on non-printing layers (LANGUAGE_12 §12): not read. */
} litryn_semantic_story;

/* Where the headings of an index were set (LANGUAGE_12 §8, running heads): each placed heading's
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

/* Page references (LANGUAGE_12 §12): the label of the page each target with an id was set on, as
 * the last settle pass placed them, and the values a composition read. Composition repeats while
 * a value read differs from where its target was set, at most four passes; the first pass reads
 * no placements and every page reference shows LITRYN_SEMANTIC_PAGE_ASSUMED, so the result is a
 * function of the source alone, whatever an earlier publication found. */
#define LITRYN_SEMANTIC_PAGE_ASSUMED "1"
#define LITRYN_SEMANTIC_PAGE_PASSES 4u
#define LITRYN_SEMANTIC_PAGE_KEY_BYTES 96u
#define LITRYN_SEMANTIC_PAGE_COUNT "#count"

typedef struct litryn_semantic_page
{
    /* What is read: a target's id; `#count` for the last page; `@<offset>:<story id>` for the
     * page a field in that text owner, that many bytes into its declaration, was set on. */
    char label[LITRYN_SEMANTIC_PAGE_KEY_BYTES];
    char page[LITRYN_SEMANTIC_NUMBER_BYTES]; /* Its page's label, numbering prefix included. */
    litryn_authored_origin origin;           /* Of a read: the reference that read it. */
} litryn_semantic_page;

typedef struct litryn_semantic_pages
{
    const litryn_semantic_page *items; /* Where targets were set; NULL on the first pass. */
    size_t count;
    bool placed;          /* False on the first pass: every value is assumed. */
    litryn_vector *reads; /* Out, optional: each value read, appended. */
} litryn_semantic_pages;

/* The page label a reference to label reads: where it was set, else the assumption on the first
 * pass, else empty (a target never set on a page). */
const char *litryn_semantic_page_of(const litryn_semantic_pages *, const char *label);
/* That value, also recorded with the reading origin when the pages collect reads. */
litryn_result litryn_semantic_page_read(const litryn_semantic_pages *, const char *label,
                                        litryn_authored_origin origin, const char **page);
/* The key of a heading's page by its entry in the index the text read: `#e<entry>`. */
#define LITRYN_SEMANTIC_PAGE_ENTRY "#e%zu"

/* Whether the \\footnote or \\endnote call at node is a footnote: its name, read from source. */
litryn_result litryn_semantic_note_footnote(const litryn_source *, litryn_source_id,
                                            const litryn_authored_result *, litryn_authored_handle,
                                            bool *footnote);
/* One item's generated marker: `n.` when ordered, else the bullet of its one-based list depth. */
/* An item's marker: a bullet by depth, or its number, "{n}." unless `numbering` (null for none)
 * names a style or a format; a format here gives `{n}` and `{p}`, `parent` (null for none: empty),
 * the enclosing item's label, as a generated list's does (doc.list, CONTENT_VALUES); a heading's
 * number makes it none. A label that cannot be written is none, as in source. */
litryn_result litryn_semantic_item_marker(bool ordered, size_t number, unsigned depth,
                                          const litryn_semantic_numbering *numbering,
                                          const char *parent,
                                          char out[LITRYN_SEMANTIC_NUMBER_BYTES]);
litryn_result litryn_semantic_index_init(litryn_semantic_index *, litryn_allocator);
void litryn_semantic_index_destroy(litryn_semantic_index *);

/* Walk stories in the given logical order, assign counters and check every
 * reference. A refusal is recorded as an issue, never a status. */
/* The artworks a document declares, by name (`cone`, a library's `house.cone`): a construct
 * naming one is a use of it (LANGUAGE_12 §5), no call. */
typedef struct litryn_semantic_artworks
{
    bool (*declared)(const void *context, const char *name);
    const void *context;
} litryn_semantic_artworks;

litryn_result litryn_semantic_index_build(litryn_semantic_index *, const litryn_source *,
                                          litryn_source_id, const litryn_authored_result *,
                                          const litryn_semantic_story *, size_t count,
                                          litryn_semantic_artworks);
/* Number entries and references appended in logical order, index them and diagnose duplicate
 * labels. Headings and figures take counters from this order alone; items keep the marker they
 * came with. A missing target is reported unless deferred: while an unevaluated call could still
 * generate it, the source alone cannot say it is missing. */
litryn_result litryn_semantic_index_finish(litryn_semantic_index *, bool defer_missing);
/* The \\ref or \\link at this node as one reference; present false when it has no target. */
litryn_result litryn_semantic_read_reference(const litryn_source *, litryn_source_id,
                                             const litryn_authored_result *, litryn_authored_handle,
                                             size_t story, bool *present,
                                             litryn_semantic_reference *);
/* Appends the literal body text of an authored node, for generated title references only. */
litryn_result litryn_semantic_title(const litryn_source *, litryn_source_id,
                                    const litryn_authored_result *, litryn_authored_handle,
                                    char title[LITRYN_SEMANTIC_TITLE_BYTES], size_t *length,
                                    litryn_authored_origin *first);
void litryn_semantic_title_append(char title[LITRYN_SEMANTIC_TITLE_BYTES], size_t *length,
                                  const char *bytes, size_t count);
/* A title's plain text, as the editor's outline (and bookmarks, search) read it: its maths as
 * the TeX it is written in. Returns its length. */
size_t litryn_semantic_title_plain(const char *title, char plain[LITRYN_SEMANTIC_TITLE_BYTES]);
/* Appends a maths notation between the marks, whole or not at all. */
void litryn_semantic_title_append_math(char title[LITRYN_SEMANTIC_TITLE_BYTES], size_t *length,
                                       const char *notation, size_t count);
/* The numbering a generated list's item at `level` takes: the list's own (`own`, zero for none),
 * else a `for: \\list(kind: numbered)` style's, as an authored item's (LANGUAGE_12 §8). */
litryn_semantic_numbering litryn_semantic_item_numbering(const litryn_semantic_index *,
                                                         litryn_semantic_numbering own,
                                                         unsigned level);
const litryn_semantic_entry *litryn_semantic_find_generated(const litryn_semantic_index *,
                                                            size_t story, size_t occurrence);
const litryn_semantic_entry *litryn_semantic_find_node(const litryn_semantic_index *,
                                                       litryn_authored_handle);
const litryn_semantic_entry *litryn_semantic_find_label(const litryn_semantic_index *,
                                                        const char *label);

/* Checked rename of one document-wide id: the declaration and every \\ref and \\link
 * target, as a subject or `to:`, anywhere in the authored tree, furniture included, as ascending
 * byte replacements of exactly those Symbols. Insert bytes borrow to. Refuses, with
 * nothing planned: a missing or duplicated declaration, an invalid new name, a new
 * name already declared or referenced (a dangling \\ref would silently bind). In a composed
 * book every file's are planned: `entries` (litryn_u32, optional) receives each edit's source
 * entry, the edits ascending by entry and then by offset; without it an edit in another entry
 * refuses. A declaration in another entry than 0, the caller's own file, refuses either way:
 * another file's label is renamed in that file's session (LANGUAGE_12 §7). */
litryn_result litryn_semantic_rename_plan(const litryn_source *, litryn_source_id,
                                          const litryn_authored_result *, const char *from,
                                          const char *to, litryn_vector *edits,
                                          litryn_vector *entries);

/* The \\image or \\group a figure's body holds; a null handle when it holds none. */
litryn_result litryn_semantic_figure_visual(const litryn_authored_result *,
                                            litryn_authored_handle figure,
                                            litryn_authored_handle *);

/* Checked edit of one \\figure field: the id, anchor and align on the figure, the size and alt on
 * its picture.
 * Length values are one exact positive literal (3in, 72pt, 2.5cm); alt is ordinary text, quoted
 * here and never interpreted. A set value replaces only its own bytes, a new field goes first in
 * the options. Label changes are the rename plan's business and refused here unless adding the
 * first one. bytes owns the insert for the edit's lifetime. Comment-bearing values refuse. */
typedef enum litryn_semantic_figure_field
{
    LITRYN_SEMANTIC_FIGURE_WIDTH,
    LITRYN_SEMANTIC_FIGURE_HEIGHT,
    LITRYN_SEMANTIC_FIGURE_ALT,
    LITRYN_SEMANTIC_FIGURE_ID,
    /* The figure's own `anchor` (`above`, `top`, `bottom`, `outside`, `inside`), `align` (`start`,
     * `center`, `end`) and `span` (`all` or 2 to 16), LANGUAGE_12 §5. */
    LITRYN_SEMANTIC_FIGURE_ANCHOR,
    LITRYN_SEMANTIC_FIGURE_ALIGN,
    LITRYN_SEMANTIC_FIGURE_SPAN
} litryn_semantic_figure_field;

litryn_result litryn_semantic_figure_plan(const litryn_source *, litryn_source_id,
                                          const litryn_authored_result *,
                                          const litryn_semantic_entry *figure,
                                          litryn_semantic_figure_field, const char *value,
                                          size_t length, char *bytes, size_t capacity,
                                          litryn_source_edit *);
/* The value of a named option; a null handle when absent. */
litryn_result litryn_semantic_option_value(const litryn_source *, litryn_source_id,
                                           const litryn_authored_result *, litryn_authored_handle,
                                           const char *key, litryn_authored_handle *);
/* What a \\link or \\ref's to: names; empty when it has none. */
litryn_result litryn_semantic_target_label(const litryn_source *, litryn_source_id,
                                           const litryn_authored_result *, litryn_authored_handle,
                                           char label[LITRYN_SEMANTIC_LABEL_BYTES]);
/* The whole value bytes of a named option; empty when absent. */
litryn_result litryn_semantic_option_origin(const litryn_source *, litryn_source_id,
                                            const litryn_authored_result *, litryn_authored_handle,
                                            const char *key, litryn_authored_origin *);
#endif
