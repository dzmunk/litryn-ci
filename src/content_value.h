#ifndef LITRYN_CONTENT_VALUE_H
#define LITRYN_CONTENT_VALUE_H

#include "presentation_value.h"
#include "quantity.h"

typedef struct litryn_content_builder litryn_content_builder;
typedef struct litryn_content_value litryn_content_value;

/* Owner identity is valid only during that builder/value lifetime. No persistence
 * or validity after destruction/address reuse is implied. */
typedef struct litryn_content_handle
{
    const void *owner;
    size_t index;
} litryn_content_handle;

typedef enum litryn_content_kind
{
    LITRYN_CONTENT_TEXT,
    LITRYN_CONTENT_SEQUENCE,
    LITRYN_CONTENT_STRONG,
    LITRYN_CONTENT_EMPHASIS,
    LITRYN_CONTENT_STRIKE,
    LITRYN_CONTENT_STYLE,
    LITRYN_CONTENT_AUTHORED,
    LITRYN_CONTENT_FORWARD,
    LITRYN_CONTENT_HEADING,
    LITRYN_CONTENT_LIST,
    LITRYN_CONTENT_ITEM,
    LITRYN_CONTENT_LINK,
    LITRYN_CONTENT_REF,
    LITRYN_CONTENT_FIGURE,
    LITRYN_CONTENT_CAPTION,
    LITRYN_CONTENT_TABLE,
    LITRYN_CONTENT_ROW,
    LITRYN_CONTENT_CELL,
    LITRYN_CONTENT_NOBREAK,  /* \\nobreak{…}: its one child stays on one line. */
    LITRYN_CONTENT_VERB,     /* \\verb[[…]]: one text child, set in the `verb` style. */
    LITRYN_CONTENT_VERBATIM, /* \\verbatim[[…]]: one text child, a literal paragraph scope. */
    LITRYN_CONTENT_SPACE,    /* \\space or \\space(kind): no children, `kind` optional. */
    LITRYN_CONTENT_NEWLINE,  /* \\newline: no children, no settings. */
    /* Maths (LANGUAGE §12): one text child, its notation, which parses as source's does.
     * MATH is inline, `\\( … \\)`; EQUATION is `\\equation`, with `id`, `style`, `numbering`
     * and `start`. */
    LITRYN_CONTENT_MATH,
    LITRYN_CONTENT_EQUATION,
    LITRYN_CONTENT_QUOTE,      /* \\quote(style){…}: one child, its blocks. */
    LITRYN_CONTENT_TAB,        /* \\tab: no children, no settings. */
    LITRYN_CONTENT_PAGE_COUNT, /* \\page-count: no children, no settings. */
    /* \\contents(of, depth, page-numbers, style): no children; `of` is `heading` (the default),
     * `table` or `figure`, and `kind` a figure's kind, as `\\contents(\\figure(kind: plate))`. */
    LITRYN_CONTENT_CONTENTS,
    /* \\footnote and \\endnote(style, numbering, start, mark-style){…}: one child, the body;
     * \\endnotes: no children, no settings. */
    LITRYN_CONTENT_FOOTNOTE,
    LITRYN_CONTENT_ENDNOTE,
    LITRYN_CONTENT_ENDNOTES,
    /* A visual a doc constructor built (doc.figure's picture, or an object in text, LANGUAGE
     * §9): one text child, its canonical source spelling, read by the source readers; it stands
     * among a figure's children or in text, never among a list's items, a table's rows or a
     * row's cells. */
    LITRYN_CONTENT_VISUAL,
    /* \\page-number in a text owner's own text (doc.page_number): no children, no settings; the
     * page of the line it is set on, settled as a page reference is. */
    LITRYN_CONTENT_PAGE_NUMBER,
    /* \\today(format) (doc.today): no children, `format` optional, a String. */
    LITRYN_CONTENT_TODAY
} litryn_content_kind;

typedef enum litryn_content_outcome
{
    LITRYN_CONTENT_BUILT,
    LITRYN_CONTENT_INVALID_INPUT,
    LITRYN_CONTENT_UNSUPPORTED_PROPERTY,
    LITRYN_CONTENT_INVALID_TEXT,
    LITRYN_CONTENT_STORAGE_LIMIT,
    LITRYN_CONTENT_NODE_LIMIT,
    LITRYN_CONTENT_EDGE_LIMIT,
    LITRYN_CONTENT_TEXT_LIMIT,
    LITRYN_CONTENT_DEPTH_LIMIT,
    LITRYN_CONTENT_TABLE_LIMIT
} litryn_content_outcome;

typedef struct litryn_content_limits
{
    size_t storage_bytes; /* Peak native capacity including old/new growth and finalization. */
    size_t nodes;
    size_t edges;
    size_t text_bytes; /* Cumulative admitted generated/property bytes, before validation. */
    size_t depth;
} litryn_content_limits;

typedef struct litryn_content_work
{
    size_t allocations;
    size_t peak_bytes;
    size_t live_bytes;
    size_t nodes;
    size_t edges;
    size_t text_bytes;      /* Admitted validation bytes, including semantic refusals. */
    size_t validated_bytes; /* Actual bytes passed through the strict UTF-8 decoder. */
    size_t copied_bytes;    /* Construction copies; finalization copies reported separately. */
    size_t result_bytes;    /* Exact published graph allocation, excluding caller dependencies. */
    size_t depth;
    size_t references;
    size_t forwards; /* Explicit declarations; also charged as nodes and edges. */
    size_t finalized_nodes;
    size_t finalized_edges;
    size_t finalized_bytes;
} litryn_content_work;

/* One declared command of the call's source, by its ordinal among the declarations. */
typedef struct litryn_content_definition
{
    const unsigned char *name;
    size_t name_length, ordinal;
} litryn_content_definition;

typedef struct litryn_content_command
{
    litryn_u64 identity;
    litryn_authored_handle invocation;
    litryn_authored_origin whole, name, header;
    size_t selected; /* The called declaration. */
    const litryn_content_definition *definitions;
    size_t definition_count;
} litryn_content_command;

/* One compact owned copy; no schema/VM/snapshot pointers. Used by graph and
 * detached realization. Release with the returned size and max_align_t. */
litryn_result litryn_content_command_copy(litryn_allocator allocator,
                                          const litryn_content_command *command, size_t cap,
                                          litryn_content_command **out, size_t *out_bytes);

typedef struct litryn_content_generator
{
    const litryn_content_command *command; /* Result-owned; NULL for ordinary construction. */
    litryn_u64 command_identity;
    litryn_authored_handle command_invocation;
    size_t command_definition; /* Copied even in refusal diagnostics. */
    bool setup_fragment;       /* Constructed before registry sealing; command operation only. */
    bool lua; /* False: caller's native construction identity; no invented source. */
    litryn_u64 identity;
    litryn_source_id source_id;
    litryn_u64 revision;
    size_t source_length;
    /* Set when this source is a library's setup: the invocation, and so every direct
     * Content input, belongs to this other source. */
    bool library_call;
    litryn_source_id call_source_id;
    litryn_u64 call_revision;
    size_t call_source_length;
    litryn_authored_handle site;
    litryn_authored_origin whole;
    litryn_authored_origin payload;
} litryn_content_generator;

typedef struct litryn_content_reference
{
    size_t input_ordinal;
    litryn_u64 identity;
    litryn_u64 version;
    litryn_source_id source_id;
    litryn_u64 revision;
    size_t source_length;
    litryn_authored_handle content;
} litryn_content_reference;

typedef struct litryn_content_binding
{
    const litryn_source *source;
    const litryn_authored_result *authored;
    litryn_content_reference reference;
} litryn_content_binding;

/* `italic`'s three values (LANGUAGE §6): `toggle` is the style the text would have without
 * the setting, flipped. */
typedef enum litryn_content_italic
{
    LITRYN_CONTENT_UPRIGHT,
    LITRYN_CONTENT_ITALIC,
    LITRYN_CONTENT_ITALIC_TOGGLE
} litryn_content_italic;

typedef struct litryn_content_property
{
    litryn_presentation_property kind;

    /* Active member selected by kind; String bytes borrowed only during append,
     * result query bytes borrowed until value destruction. */
    union
    {
        struct
        {
            const unsigned char *data;
            size_t length;
        } text;

        /* Canonical Length; em remains unresolved. `tracking` too, the character transforms'
         * Length, Ratio or Angle, and `font-width`'s Ratio. */
        litryn_quantity size;
        litryn_u32 color; /* COLOR_SET | 0xRRGGBB. */
        bool boolean;
        /* `caps`, `figures`, `figure-spacing`, `kerning`: the word's litryn_presentation_choice
         * index; `stylistic-sets`: bit k for set k + 1; `font-weight` (STRONG): the weight, a
         * whole number from 1 to 1000; `italic` (EMPHASIS): a litryn_content_italic. */
        unsigned choice;
    } as;

    /* A COLOR given by name, `doc.color{color = 'rust'}`: the name in `as.text`, resolved at
     * realization as a paint's name is (a built-in or the document's `\\let` colour, with its
     * ink); a TEXT_STROKE's name (`stroke`). False for every other kind. */
    bool named;

    /* `text-stroke` alone (Lua's `text_stroke`, LANGUAGE §5), resolved at realization as
     * source's: `none` when it writes no part and is not `named`; a name alone (`named`, in
     * `as.text`), a colour's or a `\\let` line's; or a line record of the parts `written` says,
     * its paint an sRGB colour, `color` (COLOR_SET | 0xRRGGBB), or a colour's name (`named`, in
     * `as.text`), its width positive and absolute, its join 0 to 2 for miter, round and bevel. */
    struct
    {
        unsigned written; /* LITRYN_CONTENT_STROKE_* */
        litryn_u32 color;
        litryn_quantity_length width;
        unsigned char join;
    } stroke;
} litryn_content_property;

enum
{
    LITRYN_CONTENT_STROKE_PAINT = 1u,
    LITRYN_CONTENT_STROKE_WIDTH = 2u,
    LITRYN_CONTENT_STROKE_JOIN = 4u
};

/* One typed value of a native semantic construct, spelled and typed as in source: a name is a
 * Symbol, free text a String. Text is borrowed during construction and owned by the value after. */
/* A key is an option's name with its record or list path (`stroke.top.width`, `column-widths.300`),
 * the longest of which fits. */
#define LITRYN_CONTENT_SETTING_KEY_BYTES 48

typedef enum litryn_content_setting_kind
{
    LITRYN_CONTENT_SETTING_SYMBOL,
    LITRYN_CONTENT_SETTING_STRING,
    LITRYN_CONTENT_SETTING_BOOLEAN,
    LITRYN_CONTENT_SETTING_QUANTITY,
    /* A table column's `fr` share (`doc.fr(n)`): a positive scalar in `quantity`, no quantity
     * itself, so it joins no arithmetic (LANGUAGE §1, LANGUAGE §9). */
    LITRYN_CONTENT_SETTING_FR,
    /* A table's paint written as an `(r:, g:, b:)` record: 0xRRGGBB in `color`. */
    LITRYN_CONTENT_SETTING_COLOR
} litryn_content_setting_kind;

/* On a VERB or VERBATIM a document holds in place of what it could not set (LANGUAGE "Problems and
 * their stand-ins"): its bytes exactly, but no code, so set as the text around it is. */
#define LITRYN_CONTENT_STAND_IN \
    {.kind = LITRYN_CONTENT_SETTING_BOOLEAN, .key = "stand-in", .boolean = true}

typedef struct litryn_content_setting
{
    litryn_content_setting_kind kind;
    char key[LITRYN_CONTENT_SETTING_KEY_BYTES];
    const unsigned char *text;
    size_t text_length;
    bool boolean;
    litryn_u32 color;
    litryn_quantity quantity;
} litryn_content_setting;

typedef struct litryn_content_node
{
    litryn_content_kind kind;
    unsigned heading_level;          /* HEADING only, 1–6. */
    const unsigned char *style_name; /* STYLE only; borrowed from the value owner. */
    size_t style_name_length;
    bool paragraph_style;
    size_t identity; /* Construction ordinal, retained through compaction. */
    size_t child_count;
    size_t property_count;
    size_t setting_count;
    size_t depth;
    litryn_content_generator generator;
    litryn_content_reference reference; /* AUTHORED/FORWARD: no retained source. */
} litryn_content_node;

/* Invalid C descriptors/handles are operational errors. Semantic refusals write
 * only outcome; all handle/value outputs remain untouched. Failure may retain
 * staging capacity/work but never publishes a partially appended node. */
litryn_result litryn_content_builder_create(litryn_allocator allocator,
                                            litryn_content_limits limits,
                                            litryn_content_generator generator,
                                            litryn_content_builder **out);
/* Attach one copied operation descriptor before callback construction. Existing
 * staged nodes retain setup-fragment identity; no published value is mutated. */
litryn_result litryn_content_builder_command(litryn_content_builder *builder,
                                             const litryn_content_command *command);
void litryn_content_builder_destroy(litryn_content_builder *builder);
litryn_result litryn_content_builder_work(const litryn_content_builder *builder,
                                          litryn_content_work *out);
bool litryn_content_builder_has(const litryn_content_builder *builder,
                                litryn_content_handle handle);
litryn_result litryn_content_text(litryn_content_builder *builder, const unsigned char *bytes,
                                  size_t length, litryn_content_outcome *outcome,
                                  litryn_content_handle *out);
litryn_result litryn_content_sequence(litryn_content_builder *builder,
                                      const litryn_content_handle *children, size_t count,
                                      litryn_content_outcome *outcome, litryn_content_handle *out);
/* Native semantic vocabulary with the forms and types source has: HEADING (level, label, numbered),
 * LIST of ITEM children (ordered, start), ITEM, LINK (url or to), REF (to, show), FIGURE (resource
 * or artwork, width, height, alt, label, numbered) with at most one CAPTION child, CAPTION, TABLE
 * (LANGUAGE §8) of ROW children and at most one CAPTION first or last, ROW of cells (each a CELL
 * or the inline Content of a bare cell), CELL of one body. A table's, row's or cell's record and
 * list options are flat dotted keys (`stroke.top.width`, `corner.top-left`, `column-widths.2`). An
 * unknown or mistyped setting refuses here; a name's target resolves during realization. */
litryn_result litryn_content_native(litryn_content_builder *, litryn_content_kind,
                                    const litryn_content_handle *children, size_t child_count,
                                    const litryn_content_setting *settings, size_t setting_count,
                                    litryn_content_outcome *, litryn_content_handle *);
litryn_result litryn_content_setting_at(const litryn_content_value *, litryn_content_handle,
                                        size_t ordinal, litryn_content_setting *);
/* The setting of this key; false, with *out untouched, when absent. */
bool litryn_content_setting_find(const litryn_content_value *, litryn_content_handle,
                                 const char *key, litryn_content_setting *out);
/* A declared style reference on typed Content. No source lookup or execution;
 * realization resolves it against the explicitly supplied publishing graph. */
litryn_result litryn_content_named_style(litryn_content_builder *, const unsigned char *, size_t,
                                         bool paragraph, litryn_content_handle body,
                                         litryn_content_outcome *, litryn_content_handle *);
/* A paragraph scope: an optional declared style and local composition settings, whose keys are
 * `composition.<field>` or `composition.<record>.<field>`; realization validates them against the
 * same schema as a source composition record. */
litryn_result litryn_content_block(litryn_content_builder *, const unsigned char *name, size_t,
                                   const litryn_content_setting *composition, size_t count,
                                   litryn_content_handle body, litryn_content_outcome *,
                                   litryn_content_handle *);

/* Whether `q` is a value the character transform `kind` takes (LANGUAGE §6), one rule for
 * source, a library's styles and Lua: `baseline-shift` a Length whose absolute part is from -1000pt
 * to 1000pt and whose em part from -100em to 100em; `horizontal-scale` and `vertical-scale` a Ratio
 * from 1% to 1000%; `slant` an Angle from -85deg to 85deg; `font-width` as
 * litryn_content_font_width. False for any other kind. */
bool litryn_content_transform_valid(litryn_presentation_property kind, litryn_quantity q);
/* `font-width` (LANGUAGE §6): a Ratio from 1% to 1000% in whole thousandths, as thousandths. */
bool litryn_content_font_width(litryn_quantity q, unsigned *thousandths);

litryn_result litryn_content_presentation(litryn_content_builder *builder, litryn_content_kind kind,
                                          litryn_content_handle body,
                                          const litryn_content_property *properties, size_t count,
                                          litryn_content_outcome *outcome,
                                          litryn_content_handle *out);
/* Checks only Content/source metadata, never its descendants; one source only. */
litryn_result litryn_content_check_binding(const litryn_content_binding *binding);
/* Internal normalization of a checked mutable array, ascending input ordinal.
 * Iterative O(N log N), one fixed binding of stack scratch, no allocation.
 * Callers own count/storage admission, duplicate validation and publication. */
void litryn_content_sort_bindings(litryn_content_binding *items, size_t count);
litryn_result litryn_content_authored(litryn_content_builder *builder,
                                      const litryn_content_binding *binding,
                                      litryn_content_outcome *outcome, litryn_content_handle *out);
/* Native binder adapter import: the caller attests this is a supplied field.
 * The builder checks its complete reference and actual invocation association.
 * Lua uses the command-binding adapter, never caller-authored descriptors. */
litryn_result litryn_content_input(litryn_content_builder *builder,
                                   const litryn_content_binding *body,
                                   litryn_authored_handle invocation,
                                   litryn_content_outcome *outcome, litryn_content_handle *out);
/* One direct current-command input, never a sequence/presentation/forward value.
 * Transparent output with an explicit immutable forwarding declaration. */
litryn_result litryn_content_forward(litryn_content_builder *builder, litryn_content_handle input,
                                     litryn_content_outcome *outcome, litryn_content_handle *out);
/* Linear unique-node compaction, no occurrence expansion or C recursion. Builder
 * remains usable; result owns all bytes and metadata, no builder/snapshot pointer. */
litryn_result litryn_content_finish(litryn_content_builder *builder, litryn_content_handle root,
                                    litryn_content_outcome *outcome, litryn_content_value **out);
void litryn_content_destroy(litryn_content_value *value);
litryn_content_handle litryn_content_root(const litryn_content_value *value);
litryn_result litryn_content_inspect(const litryn_content_value *value,
                                     litryn_content_handle handle, litryn_content_node *out);
/* An ordered edge ordinal/path identifies an occurrence, even for shared targets. */
litryn_result litryn_content_child(const litryn_content_value *value, litryn_content_handle handle,
                                   size_t ordinal, litryn_content_handle *out);
litryn_result litryn_content_bytes(const litryn_content_value *value, litryn_content_handle handle,
                                   const unsigned char **out, size_t *length);
litryn_result litryn_content_property_at(const litryn_content_value *value,
                                         litryn_content_handle handle, size_t ordinal,
                                         litryn_content_property *out);
#endif
