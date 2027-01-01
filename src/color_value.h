#ifndef LITRYN_COLOR_VALUE_H
#define LITRYN_COLOR_VALUE_H
#include "gradient.h"
#include "ink.h"
#include "litryn/authored.h"
#include "litryn/source.h"
#include "quantity.h"
#include "semantic_flow.h"
#include "stop_table.h"

/* Colour values (LANGUAGE §5 "Visual composition"): what each prints as, its ink, and the sRGB that
 * previews it (OUTPUT, Print colour). `(r:, g:, b:)` in sRGB, whole numbers 0 to 255, and its short
 * form `#` with two hexadecimal digits for each; CMYK
 * `(c:, m:, y:, k:)` and grey `(gray: 40%)`, shares from 0% to 100%; Lab `(l:, a:, b:)`, L from 0
 * to 100 and a and b from -128 to 127 (D50); a spot ink `(spot: "Name", fallback: <CMYK>)`; the
 * built-in `black` (K100), `white` and `paper` (no ink) and `registration` (every ink); a colour
 * named with `\let`; and `\tint(colour, amount: 40%)`, that share of the colour's ink: of each
 * channel of grey and CMYK, of a spot's or registration's tint (a tint of a spot stays that ink),
 * towards white in Lab (L moves to 100, a and b to 0), and of an RGB colour's ink over white in
 * sRGB. Authored shares and Lab values are whole hundredths (of a percent, of a unit); a finer one
 * refuses. A tint's result is computed exactly and rounded once, to a hundredth (halves away from
 * zero) or, for sRGB, to a whole channel (halves up); any exact amount is admitted. */
typedef enum litryn_color_outcome
{
    LITRYN_COLOR_EVALUATED,
    LITRYN_COLOR_NOT_COLOR, /* Not written as a colour at all. */
    LITRYN_COLOR_INVALID,   /* Written as one, wrongly: a channel, an amount or an unknown name. */
} litryn_color_outcome;

typedef struct litryn_color_names
{
    void *user;
    /* A name's colour; *found false when no colour has that name. */
    litryn_result (*resolve)(void *user, litryn_authored_handle symbol, litryn_u32 *rgb,
                             litryn_ink *ink, bool *found);
    /* The document's spot ink of that digest (litryn_spot_digest), NULL when it has none: each
     * name has one fallback, so a record giving it another finds none. No callback: the reader
     * knows no spot ink, and refuses one. */
    const litryn_spot_ink *(*spot)(void *user, litryn_u64 digest);
} litryn_color_names;

typedef struct litryn_color_evaluation
{
    litryn_color_outcome outcome;
    litryn_u32 rgb;            /* 0xRRGGBB, the preview. */
    litryn_ink ink;            /* What it prints as. */
    litryn_authored_handle at; /* Where an invalid colour is wrong. */
    bool literal;              /* Written out in sRGB: `#0a0ac8`, or an `(r:, g:, b:)` record. */
} litryn_color_evaluation;

/* An sRGB colour, 0xRRGGBB, as the editor and the release write one: `#0a0ac8`. */
#define LITRYN_COLOR_SPELLED 8u
void litryn_color_spell(litryn_u32 rgb, char out[LITRYN_COLOR_SPELLED]);

/* The colour `text` spells so, its digits' letters capitals or small ones; false for another text.
 */
bool litryn_color_read(const char *text, size_t length, litryn_u32 *rgb);
/* *spot: whether a value is written as a spot record, `(spot: "Name", fallback: (c:, m:, y:, k:))`
 * or `spot` alone, wrongly or not. */
litryn_result litryn_spot_written(const litryn_source *source, litryn_source_id id,
                                  const litryn_authored_result *authored,
                                  litryn_authored_handle value, bool *spot);
/* A spot record, `(spot: "Name", fallback: (c:, m:, y:, k:))`, read as the ink it describes: its
 * name and its fallback, which must be a CMYK colour (a record or a name). LITRYN_COLOR_NOT_COLOR
 * for any other value; LITRYN_COLOR_INVALID at what is wrong: a name empty, longer than
 * LITRYN_INK_NAME_BYTES - 1 bytes, holding NUL, or one PDF reserves (`All`, `None`), or a
 * fallback missing or not CMYK. The publishing graph collects the document's inks with it. */
litryn_result litryn_spot_evaluate(litryn_allocator allocator, const litryn_source *source,
                                   litryn_source_id id, const litryn_authored_result *authored,
                                   litryn_authored_handle value, const litryn_color_names *colors,
                                   const litryn_quantity_names *numbers, litryn_flow_budget *budget,
                                   litryn_spot_ink *ink, litryn_color_evaluation *out);

typedef struct litryn_gradient_names
{
    void *user;
    /* A name's gradient, its stops held in `stops`; *found false when no gradient has that
     * name. */
    litryn_result (*resolve)(void *user, litryn_authored_handle symbol, litryn_stop_table *stops,
                             litryn_gradient *out, bool *found);
} litryn_gradient_names;

/* A gradient value, or LITRYN_COLOR_NOT_COLOR (`out->outcome`) when it is written as no gradient;
 * colours and numbers in it read their names. Its stops, a named gradient's too, are held in
 * `stops`, `out->rgb` and `out->ink` the first's. */
litryn_result litryn_gradient_evaluate(litryn_allocator allocator, const litryn_source *source,
                                       litryn_source_id id, const litryn_authored_result *authored,
                                       litryn_authored_handle value,
                                       const litryn_gradient_names *gradients,
                                       const litryn_color_names *colors,
                                       const litryn_quantity_names *numbers,
                                       litryn_flow_budget *budget, litryn_stop_table *stops,
                                       litryn_gradient *gradient, litryn_color_evaluation *out);

/* Whether `name` is a built-in colour that is a word, which every paint takes and no `\\let`
 * names (LANGUAGE §3 "Names"); its preview and ink. */
bool litryn_color_builtin(const char *name, litryn_u32 *rgb, litryn_ink *ink);

/* Whether `name`, which nothing the reader can name declares, is a colour: a word above, or one
 * the release itself declares (red, green, blue, cyan, magenta, yellow, gray). */
bool litryn_color_release(const char *name, litryn_u32 *rgb, litryn_ink *ink);

/* How many of the built-in colours are words, and how many there are. litryn_color_release_at is
 * a name's place among them, the words first, or SIZE_MAX. */
#define LITRYN_COLOR_WORDS 4u
#define LITRYN_COLOR_NAMES 11u
size_t litryn_color_release_at(const char *name);
/* The name of the i-th the release declares, which are no words; NULL past the last. */
const char *litryn_color_release_name(size_t i);

litryn_result litryn_color_evaluate(litryn_allocator allocator, const litryn_source *source,
                                    litryn_source_id id, const litryn_authored_result *authored,
                                    litryn_authored_handle value, const litryn_color_names *colors,
                                    const litryn_quantity_names *numbers,
                                    litryn_flow_budget *budget, litryn_color_evaluation *out);

/* Line values (LANGUAGE §5, §12): every line-like option takes a paint, or a line record of
 * the parts it accepts, merging by part with the option's default, or a `\let` line's name. The
 * parts, in this order, and the bits that say which are written or accepted: */
enum
{
    LITRYN_LINE_PAINT = 1u,
    LITRYN_LINE_WIDTH = 2u,
    LITRYN_LINE_DASH = 4u,
    LITRYN_LINE_CAP = 8u,
    LITRYN_LINE_JOIN = 16u,
    LITRYN_LINE_ALIGN = 32u,
    LITRYN_LINE_START = 64u,
    LITRYN_LINE_END = 128u,
    LITRYN_LINE_OFFSET = 256u,
    LITRYN_LINE_SKIP = 512u,
    /* No part: a width or an offset with an em of the size of the text it is drawn on, which only
     * that text's own lines and its stroke accept. */
    LITRYN_LINE_EM = 1024u
};

#define LITRYN_LINE_PARTS 10u

typedef enum litryn_line_cap
{
    LITRYN_LINE_CAP_BUTT,
    LITRYN_LINE_CAP_ROUND,
    LITRYN_LINE_CAP_SQUARE
} litryn_line_cap;

typedef enum litryn_line_join
{
    LITRYN_LINE_JOIN_MITER,
    LITRYN_LINE_JOIN_ROUND,
    LITRYN_LINE_JOIN_BEVEL
} litryn_line_join;

typedef enum litryn_line_align
{
    LITRYN_LINE_ALIGN_CENTER,
    LITRYN_LINE_ALIGN_INSIDE,
    LITRYN_LINE_ALIGN_OUTSIDE
} litryn_line_align;

/* An arrowhead at a line's or an open path's start or end. */
typedef enum litryn_line_head
{
    LITRYN_LINE_HEAD_NONE,
    LITRYN_LINE_HEAD_ARROW,
    LITRYN_LINE_HEAD_TRIANGLE,
    LITRYN_LINE_HEAD_CIRCLE,
    LITRYN_LINE_HEAD_BAR
} litryn_line_head;

/* The parts a line value writes (`written`); the others are the option's default. `painted`, `rgb`
 * and `ink` are the paint, which a record's reader leaves to the caller (a paint has its own
 * reader): false for `none`; a gradient paint (LANGUAGE §5) is `gradient` (count zero for
 * none), `rgb` and `ink` its first stop. `width` is positive, `offset` signed, both absolute but
 * with LITRYN_LINE_EM;
 * `dash` names `dash_count` positive lengths in its reader's table (litryn_stop_table), or none,
 * handle zero, written as `[]` (solid). `skip`
 * (a text line's: an underline or overline cut round the ink it crosses) is written true or false.
 */
typedef struct litryn_line_value
{
    unsigned written;
    bool painted;
    litryn_u32 rgb;
    litryn_ink ink;
    litryn_quantity_length width, offset;
    unsigned char cap, join, align, start, end;
    bool skip;
    size_t dash_count, dash;
    litryn_gradient gradient;
} litryn_line_value;

typedef struct litryn_line_names
{
    void *user;
    /* A name's line, its dash and gradient held in `stops`; *found false when no line has that
     * name. */
    litryn_result (*resolve)(void *user, litryn_authored_handle symbol, litryn_stop_table *stops,
                             litryn_line_value *out, bool *found);
    /* A name's list, `dash: pattern` or a record's field, `dash: kit.dash` (LANGUAGE §12): its
     * written sequence in the same authored result; *found false when no such list is there.
     * NULL leaves a named dash invalid. */
    litryn_result (*list)(void *user, litryn_authored_handle symbol, litryn_authored_handle *out,
                          bool *found);
    /* A name `list` does not find that is a library's list, `dash: house.beat`: its lengths read
     * in the library's own bytes and names (litryn_line_dash_read) into line->dash, held in
     * `stops`, *valid as a written dash's. NULL leaves it invalid. */
    litryn_result (*library_dash)(void *user, litryn_authored_handle symbol,
                                  litryn_stop_table *stops, litryn_line_value *line, bool *valid);
    /* A name standing for the word of part `part` (LITRYN_LINE_CAP, _JOIN, _ALIGN, _START or
     * _END), an artwork's choice input (LANGUAGE §3): the word it holds here, into `word`;
     * *found false when the name is no such input, and it is read as a word. NULL reads words
     * only. */
    litryn_result (*word)(void *user, litryn_authored_handle symbol, unsigned part, char word[64],
                          bool *found);
} litryn_line_names;

typedef enum litryn_line_outcome
{
    LITRYN_LINE_EVALUATED,    /* A line record, or a line's name. */
    LITRYN_LINE_NOT_LINE,     /* Neither: a paint, perhaps, which its own reader decides. */
    LITRYN_LINE_UNKNOWN_PART, /* `at` is a binding whose name is no part of a line. */
    LITRYN_LINE_REFUSED_PART, /* `at` is a part the option does not accept. */
    LITRYN_LINE_INVALID_PART, /* `at` is a part's value, which is wrong for it. */
    LITRYN_LINE_REPEATED_PART /* `at` is a part written twice. */
} litryn_line_outcome;

typedef struct litryn_line_evaluation
{
    litryn_line_outcome outcome;
    litryn_authored_handle at;
    bool named; /* The value is a line's name, which stands for the whole line. */
    /* A record's parts as written, in part order: each binding and its value, null where none. */
    litryn_authored_handle bindings[LITRYN_LINE_PARTS], values[LITRYN_LINE_PARTS];
} litryn_line_evaluation;

/* The name of part `index` (0 to LITRYN_LINE_PARTS - 1) as written. */
const char *litryn_line_part_name(size_t index);

/* `over`'s written parts laid on `under` (LANGUAGE "Records and lines": a line merges by part with
 * the one it overrides); a part `over` does not write keeps `under`'s. */
void litryn_line_over(litryn_line_value *under, const litryn_line_value *over);

/* A written dash, `[3pt, 2pt]` at `sequence` of `authored`: positive lengths, any number of
 * them, read with `numbers` and held in `stops` (line->dash); *valid false otherwise. */
litryn_result litryn_line_dash_read(litryn_allocator allocator, const litryn_source *source,
                                    litryn_source_id id, const litryn_authored_result *authored,
                                    litryn_authored_handle sequence,
                                    const litryn_quantity_names *numbers,
                                    litryn_flow_budget *budget, litryn_stop_table *stops,
                                    litryn_line_value *line, bool *valid);
/* Whether `value` is a line record, whose first part names a part of a line, or a name `lines`
 * knows; anything else is LITRYN_LINE_NOT_LINE. A record's parts must be among `accepted`. Its
 * paint is not read: its value is `out->values[0]`, and `line->painted` stays false. Its dash,
 * a named line's too, is held in `stops`. */
litryn_result litryn_line_evaluate(litryn_allocator allocator, const litryn_source *source,
                                   litryn_source_id id, const litryn_authored_result *authored,
                                   litryn_authored_handle value, unsigned accepted,
                                   const litryn_line_names *lines,
                                   const litryn_quantity_names *numbers, litryn_flow_budget *budget,
                                   litryn_stop_table *stops, litryn_line_value *line,
                                   litryn_line_evaluation *out);
#endif
