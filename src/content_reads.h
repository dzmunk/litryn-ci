#ifndef LITRYN_CONTENT_READS_H
#define LITRYN_CONTENT_READS_H
#include "label_digits.h"
#include "publishing.h"
#include "typography_build.h"

/* What a chunk's generated text reads, by name (litryn_content_realization_chunks): what is read of
 * an element, above its number (litryn_semantic_element), whether it is written or a call made it.
 * LITRYN_READ_NUMBER is its own number (a heading's, an item's or a note's mark); what a reference
 * shows of it (litryn_typography_reference_shown) is one more than the show; a contents reads each
 * entry it lists (LITRYN_READ_ENTRY: its level, number and title), the page its heading was set on
 * (LITRYN_READ_ENTRY_PAGE) and which entries it lists (LITRYN_READ_LISTING, named by what it lists
 * in place of an element, litryn_listed_what). A \\let value shown as text (LITRYN_READ_VALUE) is
 * named by one more than its place among the graph's (litryn_typography_value_shown) in place of an
 * element. A \\page-number in the story's own text reads the page it was set on
 * (LITRYN_READ_FIELD_PAGE); the document's title and date are one name each (LITRYN_READ_TITLE,
 * LITRYN_READ_DATE), of no element. A style of the document's whose values what a run holds was
 * made from is named by one more than its place among the graph's in place of an element, in its
 * first chunk: one read for what is made or stands open there (LITRYN_READ_STYLE), and in the
 * text's first chunk one the whole text stands in (LITRYN_READ_TEXT_STYLE); and in place of a
 * style's, zero names them all, read for a call that stands in as its bytes, which may be refused
 * for what any of them gives. Its value is nothing, and another where the document states that it,
 * or of them all one, changed (litryn_content_drive_request.styles). A written figure's object
 * stands for all the figure's bytes, its caption's among them, and reads how far they go
 * (LITRYN_READ_EXTENT): its value is nothing too, as bytes touched there make what reads it again.
 * Above them all, an id is named by its key (litryn_semantic_id_key): what it names, which every
 * reference to it reads, and LITRYN_READ_ID_PAGE above that the page it was set on, the page count
 * being an id's (LITRYN_SEMANTIC_PAGE_COUNT). What a text with a label reads with it, its element's
 * number, what a reference shows or a contents' entry, is named LITRYN_READ_LABEL above that, and
 * each such read has a value of its own (litryn_driver_stage.apart): which of the label's digits
 * its text holds itself (litryn_label_digits), then what is read, those digits marked and every
 * other a 0 (litryn_label_digits_mark). So it stands while the number changes in the others
 * alone. */
enum
{
    LITRYN_READ_NUMBER = 0,
    LITRYN_READ_ENTRY = 6,
    LITRYN_READ_ENTRY_PAGE = 7,
    LITRYN_READ_LISTING = 8,
    LITRYN_READ_VALUE = 9,
    LITRYN_READ_FIELD_PAGE = 10,
    LITRYN_READ_TITLE = 11,
    LITRYN_READ_DATE = 12,
    LITRYN_READ_STYLE = 13,
    LITRYN_READ_TEXT_STYLE = 14,
    LITRYN_READ_EXTENT = 15,
    LITRYN_READ_LABEL = 16
};

#define LITRYN_READ_ID_PAGE LITRYN_SEMANTIC_ID_KEY_COUNT
#define LITRYN_READ_ID_PAGES (LITRYN_SEMANTIC_ID_KEYS + LITRYN_READ_ID_PAGE)

_Static_assert((litryn_u64)(LITRYN_READ_LABEL + LITRYN_READ_ENTRY + 1)
                       << LITRYN_SEMANTIC_ELEMENT_BITS <=
                   LITRYN_SEMANTIC_ID_KEYS,
               "no name is an id's key");

static inline litryn_u64 litryn_read_name(litryn_u64 element, unsigned what)
{
    return (litryn_u64)what << LITRYN_SEMANTIC_ELEMENT_BITS | element;
}

static inline unsigned litryn_read_what(litryn_u64 name)
{
    return (unsigned)(name >> LITRYN_SEMANTIC_ELEMENT_BITS);
}

/* Whether a name's is a contents entry's, with a label or not. */
static inline bool litryn_reads_entry(litryn_u64 name)
{
    return litryn_read_what(name) == LITRYN_READ_ENTRY ||
           litryn_read_what(name) == LITRYN_READ_LABEL + LITRYN_READ_ENTRY;
}

/* Whether what a name's text reads has a label. */
static inline bool litryn_reads_label(litryn_u64 name)
{
    return name < LITRYN_SEMANTIC_ID_KEYS && litryn_read_what(name) >= LITRYN_READ_LABEL;
}

static inline litryn_u64 litryn_read_element(litryn_u64 name)
{
    return name & ((UINT64_C(1) << LITRYN_SEMANTIC_ELEMENT_BITS) - 1);
}

/* Whether name `name` reads a page, which its chunk's read names the reader of. */
static inline bool litryn_reads_page(litryn_u64 name)
{
    return name >= LITRYN_SEMANTIC_ID_KEYS ? name >= LITRYN_READ_ID_PAGES
                                           : litryn_read_what(name) == LITRYN_READ_ENTRY_PAGE ||
                                                 litryn_read_what(name) == LITRYN_READ_FIELD_PAGE;
}

/* What a contents of a shape lists, as LITRYN_READ_LISTING names it: litryn_typography_contents_of
 * and the deepest level, headings' alone. */
static inline unsigned litryn_listed_what(const litryn_typography_shape *f)
{
    return f->contents_depth << 2 | f->contents_of;
}

static inline unsigned litryn_listed_of(unsigned what)
{
    return what & 3u;
}

static inline litryn_semantic_kind litryn_listed_kind(unsigned what)
{
    return litryn_listed_of(what) == LITRYN_TYPOGRAPHY_CONTENTS_TABLES    ? LITRYN_SEMANTIC_TABLE
           : litryn_listed_of(what) == LITRYN_TYPOGRAPHY_CONTENTS_FIGURES ? LITRYN_SEMANTIC_FIGURE
                                                                          : LITRYN_SEMANTIC_HEADING;
}

/* Whether listing `what` has `e`, an entry of its kind: one read, listed and with something of it
 * to list. A heading with no text has no entry, numbered or not. */
bool litryn_listing_has(unsigned what, const litryn_semantic_entry *e);

/* What two values of one listing (LITRYN_READ_LISTING) differ in: where the entries of each begin,
 * and at last its length, and how many entries both begin with and how many both end with. */
typedef struct litryn_listings
{
    const unsigned char *was, *now;
    litryn_vector was_at, now_at;
    size_t leading, trailing;
} litryn_listings;

/* Listing `what`'s values `was` and `now` told apart, which *l borrows: destroyed whatever this
 * returns. */
litryn_result litryn_listings_compare(litryn_allocator, unsigned what, const unsigned char *was,
                                      size_t was_length, const unsigned char *now,
                                      size_t now_length, litryn_listings *l);
void litryn_listings_destroy(litryn_listings *);
/* The element of the entry that begins at byte `at` of a listing's value. */
litryn_u64 litryn_listed_element(const unsigned char *value, size_t at);

/* What the values names read are read from. A page is read from `pages` as the table sets it. */
typedef struct litryn_readings
{
    const litryn_publishing *graph;
    const litryn_semantic_index *index;
    const litryn_semantic_pages *pages;
    const litryn_authored_result *authored;
    size_t story;
    litryn_u32 date;      /* The composition's (litryn_typography_date). */
    const size_t *styles; /* Those that changed (litryn_content_drive_request.styles). */
    size_t style_count;
} litryn_readings;

/* The element whose label the generated text or marker of `s`, `element`'s, has: its own, the one a
 * caption is of or the one a reference shows; zero for none. */
litryn_u64 litryn_read_labelled(litryn_u64 element, const litryn_typography_shape *s);
/* The names of what the generated text or marker of `s`, `element`'s, read: at most two, 0 for
 * none. A \\let value's name read the value; a number or mark the entry of the element that has it;
 * a reference what its id names, and of that what it shows, a page by the id. `label`: it has one
 * (LITRYN_READ_LABEL). False for a text it cannot name what gives: what is read of an element with
 * no number (litryn_semantic_element). */
bool litryn_read_names(litryn_u64 element, const litryn_typography_shape *s, bool label,
                       litryn_u64 names[2]);
/* The value name `name` reads now (litryn_read_name), appended to `out`, with the digits a label's
 * text holds itself in `own`, for a name of one (LITRYN_READ_LABEL): *known false when the index
 * has no entry for it, or the graph no value. */
litryn_result litryn_read_value(const litryn_readings *from, litryn_u64 name,
                                const litryn_label_digits *own, litryn_vector *out, bool *known);
/* The key of the page the field `node`, or with none what `made` names, was set on
 * (litryn_typography_field_key), appended to `out`: refused as an invalid argument when the text
 * holds no such node. */
litryn_result litryn_read_field_key(const litryn_readings *from, litryn_authored_handle node,
                                    litryn_semantic_made made, litryn_vector *out);
/* The same, of the field whose number is `element`. */
litryn_result litryn_read_element_key(const litryn_readings *from, litryn_u64 element,
                                      litryn_vector *out);
/* The place of the first style at or past `from` that a chunk reads as `what`; SIZE_MAX for none.
 */
size_t litryn_read_style_from(const litryn_driver_sequence *chunks, size_t from, unsigned what);
#endif
