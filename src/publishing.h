#ifndef LITRYN_PUBLISHING_H
#define LITRYN_PUBLISHING_H
#include "affine.h"
#include "authored_origin.h"
#include "color_value.h"
#include "image_colour.h"
#include "jpeg.h"
#include "litryn/vector.h"
#include "path_geometry.h"
#include "png_header.h"
#include "presentation_value.h"
#include "quantity.h"
#include "semantic_index.h"
#include "source_length.h"
#include "stage_work.h"
#include "stop_table.h"
#include "tab_table.h"
#include "tiff.h"
#include <limits.h>

/* Generation planners take an explicit compact flag: false prints readable new
 * declarations, true prints compact options. This never reformats retained source,
 * Content or field replacements. The caller captures the choice per transaction.
 * One that writes lengths takes how they were given too (source_length.h): exact, dragged or by a
 * key. Each goes in the unit its call uses, on that unit's step unless exact. */

/* Private source-derived declarations. No evaluation, layout or independent mutation.
 * Borrowed source/authored inputs must stay alive and unchanged during build. */
#define LITRYN_PUBLISHING_VERSION UINT32_C(1)
/* Page numbers and flow occurrences are 32-bit: a representation width, not a page ceiling
 * (DEVELOPMENT "No artificial limits"). */
#define LITRYN_PUBLISHING_PAGE_NUMBERS UINT32_MAX
/* The ordered page tree: every group and leaf in one document, and its bodies. Groups nest at
 * most 15 deep, and so deep compile whole in under 160 KiB of stack (test litryn.stack_group-15;
 * docs/VALIDATION.md "Stack"). */
#define LITRYN_PUBLISHING_GROUP_DEPTH 16
/* Outlines (geometry values), and what one boolean may spend. A `\path` holds at most
 * LITRYN_PUBLISHING_SHAPE_SEGMENTS segments too, each point within plus or minus 4096in of its
 * origin, LITRYN_PATH_GRID_RANGE. */
#define LITRYN_PUBLISHING_SHAPE_DEPTH 8
#define LITRYN_PUBLISHING_SHAPE_SEGMENTS 4096
#define LITRYN_PUBLISHING_SHAPE_WORK UINT64_C(32000000)

typedef struct litryn_publishing litryn_publishing;

typedef enum litryn_publishing_outcome
{
    LITRYN_PUBLISHING_READY,
    LITRYN_PUBLISHING_STRUCTURE,
    LITRYN_PUBLISHING_UNSUPPORTED,
    LITRYN_PUBLISHING_DUPLICATE,
    LITRYN_PUBLISHING_REFERENCE,
    LITRYN_PUBLISHING_CYCLE,
    LITRYN_PUBLISHING_GEOMETRY,
    LITRYN_PUBLISHING_DEPENDENCY, /* A \use cannot resolve; see the report's dependency. */
    /* A call of Lua not run, as one before it of its command met a limit (LUA_LIMIT), which is told
     * there. */
    LITRYN_PUBLISHING_UNRUN
} litryn_publishing_outcome;

/* Owned by library.h; declared here so a graph can hold resolved dependencies. */
typedef struct litryn_library_module litryn_library_module;
typedef struct litryn_library_bank litryn_library_bank;
typedef struct litryn_library_style litryn_library_style;
typedef struct litryn_library_book litryn_library_book;

typedef enum litryn_publishing_dependency_kind
{
    LITRYN_PUBLISHING_DEPENDENCY_NONE,
    LITRYN_PUBLISHING_DEPENDENCY_PATH,    /* The path is not a bounded relative project path. */
    LITRYN_PUBLISHING_DEPENDENCY_MISSING, /* No bytes were supplied for the path. */
    LITRYN_PUBLISHING_DEPENDENCY_PIN,     /* The bytes differ from the \use sha256. */
    LITRYN_PUBLISHING_DEPENDENCY_LIBRARY  /* The library's own bytes are refused. */
} litryn_publishing_dependency_kind;

/* A refused \use or \include. LIBRARY and INCLUDED locate a problem in that file's own bytes,
 * never in the document's. Its texts are its owner's, whole however long: a report's held by the
 * report, a graph's missing files by the graph; a record copied into another owner holds them
 * again there (litryn_publishing_dependency_hold). */
typedef struct litryn_publishing_dependency
{
    litryn_publishing_dependency_kind kind;
    bool asset;       /* A file an \\image or \\font locates, not a library. */
    bool include;     /* A file an \\include names: a `.litryn` module as a library is. */
    const char *path; /* The file's project path; "" or NULL for none. */
    size_t start, length, line, column; /* One-based line and column; LIBRARY. */
    const char *message;                /* Static; LIBRARY. */
    const char *chain;                  /* A cycle's files, "a > b > a"; "" or NULL else. */
} litryn_publishing_dependency;

/* `from`'s texts held again in `text`, into *out; a failure leaves *out as it was. */
litryn_result litryn_publishing_dependency_hold(litryn_held_text *text,
                                                const litryn_publishing_dependency *from,
                                                litryn_publishing_dependency *out);

/* A located problem of the document, its declarations or its files. It travels as problem
 * LITRYN_PUBLISHING_HINT_PROBLEM_BASE + hint, whose text is the problem catalogue's
 * (protocol/problems.txt). */
typedef enum litryn_publishing_hint
{
    LITRYN_PUBLISHING_HINT_NONE,
    LITRYN_PUBLISHING_HINT_LIBRARY_PATH,
    LITRYN_PUBLISHING_HINT_FILE_MISSING, /* No file at the path a declaration names. */
    LITRYN_PUBLISHING_HINT_FILE_PIN,     /* Bytes at the path differ from the sha256 given. */
    LITRYN_PUBLISHING_HINT_LIBRARY_REFUSED,
    LITRYN_PUBLISHING_HINT_ROOT_TEXT,
    LITRYN_PUBLISHING_HINT_ROOT_CONTENT,
    LITRYN_PUBLISHING_HINT_ROOT_CALL,
    LITRYN_PUBLISHING_HINT_ROOT_SETUP,
    LITRYN_PUBLISHING_HINT_TREE_CHILD = 10, /* Something a page tree body cannot hold. */
    LITRYN_PUBLISHING_HINT_GROUP_DEPTH,     /* Groups nested past the bound. */
    LITRYN_PUBLISHING_HINT_ARTWORK_TEXT,    /* A frame in an artwork. */
    LITRYN_PUBLISHING_HINT_PICTURE_SCALE,   /* A placed picture with both width and height. */
    LITRYN_PUBLISHING_HINT_GRAPHIC_FORM,    /* A drawn shape missing its geometry. */
    LITRYN_PUBLISHING_HINT_SHAPE_FORM,      /* A geometry value that describes no outline. */
    LITRYN_PUBLISHING_HINT_GEOMETRY_PAINT,  /* A paint or placement option in a geometry value. */
    LITRYN_PUBLISHING_HINT_SHAPE_LIMIT,     /* A boolean past its bounds. */
    LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION,  /* An option this command does not have. */
    LITRYN_PUBLISHING_HINT_NESTED_TEXT,    /* An artwork with text placed inside another artwork. */
    LITRYN_PUBLISHING_HINT_IMAGE_FILE,     /* An image naming no file. */
    LITRYN_PUBLISHING_HINT_IMAGE_PATH,     /* An image's file leaves the project, or is not a
                                            * PNG or JPEG. */
    LITRYN_PUBLISHING_HINT_FONT_FORM = 24, /* A \\font's family or face that cannot be used. */
    LITRYN_PUBLISHING_HINT_FONT_PATH,      /* A path that leaves the project or is no font file. */
    LITRYN_PUBLISHING_HINT_FONT_REFUSED = 28, /* The file there is not a usable static font. */
    LITRYN_PUBLISHING_HINT_VALUE_UNKNOWN,     /* A name in arithmetic no \\let declares. */
    LITRYN_PUBLISHING_HINT_VALUE_CYCLE,       /* A value that reaches itself. */
    LITRYN_PUBLISHING_HINT_VALUE_FORM,        /* A \\let value that is not a quantity expression. */
    LITRYN_PUBLISHING_HINT_VALUE_TYPE,        /* Named arithmetic over kinds with no result. */
    LITRYN_PUBLISHING_HINT_VALUE_OVERFLOW,    /* A length or number past the greatest (3033). */
    LITRYN_PUBLISHING_HINT_VALUE_CONTEXT,   /* An em or percent value with nothing to measure it. */
    LITRYN_PUBLISHING_HINT_VALUE_KIND,      /* A value of a kind or range this option refuses. */
    LITRYN_PUBLISHING_HINT_COMMAND_UNKNOWN, /* A call, in text or a value, to no command. */
    LITRYN_PUBLISHING_HINT_COMMAND_KIND,    /* A call in a value to a command with a Lua body. */
    LITRYN_PUBLISHING_HINT_COMMAND_CALL,    /* A value function's call its signature refuses. */
    LITRYN_PUBLISHING_HINT_NESTED_LUA = 40, /* A \\lua island anywhere but the file root. */
    LITRYN_PUBLISHING_HINT_STYLE_NAME,      /* A \\style with neither a name nor `for:`. */
    LITRYN_PUBLISHING_HINT_SELECTOR_TARGET, /* `for:` names a command it cannot select yet. */
    LITRYN_PUBLISHING_HINT_SELECTOR_OPTION, /* A `for:` option that identifies no element. */
    LITRYN_PUBLISHING_HINT_SELECTOR_VALUE,  /* A `for:` level outside 1-6. */
    LITRYN_PUBLISHING_HINT_DECORATION_KEY,  /* A decorations key the owner cannot have. */
    LITRYN_PUBLISHING_HINT_STORY_THROUGH,   /* A \story naming no frames it runs through. */
    LITRYN_PUBLISHING_HINT_FRAME_OWNER,     /* A frame in no story's through:, or in two. */
    LITRYN_PUBLISHING_HINT_ARTWORK_NAME,    /* An artwork named like a built-in command. */
    LITRYN_PUBLISHING_HINT_INPUT_FORM,      /* An input's type, or a use's value of another. */
    LITRYN_PUBLISHING_HINT_DECORATION_FIRST, /* `first:` in a designed page's decorations. */
    LITRYN_PUBLISHING_HINT_SIZE = 51,    /* An unknown paper size, or one beside width/height. */
    LITRYN_PUBLISHING_HINT_INSETS,       /* A margin that is no length or edge record. */
    LITRYN_PUBLISHING_HINT_AREA,         /* An area: no box, beside geometry, or on no box. */
    LITRYN_PUBLISHING_HINT_LAYERS,       /* A layer undeclared, nested or out of order. */
    LITRYN_PUBLISHING_HINT_SPREAD,       /* A spread of fewer than two pages, or misplaced. */
    LITRYN_PUBLISHING_HINT_NUMBERING,    /* A page numbering no style or page format. */
    LITRYN_PUBLISHING_HINT_COUNTER,      /* A style's numbering no style or format. */
    LITRYN_PUBLISHING_HINT_FIGURE_STYLE, /* A `for: \figure` style setting text or paragraph. */
    LITRYN_PUBLISHING_HINT_COLOR,        /* No colour, or a colour's part out of range. */
    LITRYN_PUBLISHING_HINT_COLOR_NUMBER, /* A colour value read as a number. */
    LITRYN_PUBLISHING_HINT_GRADIENT,     /* A gradient written wrongly, or as a colour. */
    LITRYN_PUBLISHING_HINT_GROUP_BOX,    /* A group's box, fit, content-align or bounds misused. */
    LITRYN_PUBLISHING_HINT_GROUP_FIT,    /* Content a group cannot fit: no exact bounds. */
    LITRYN_PUBLISHING_HINT_IMAGE_HEADER, /* An image's file whose PNG or JPEG header does not
                                          * read. */
    LITRYN_PUBLISHING_HINT_NON_PRINTING_THREAD, /* A story in printing and non-printing frames. */
    LITRYN_PUBLISHING_HINT_PATH_FORM,           /* A path body or segment that draws no outline. */
    LITRYN_PUBLISHING_HINT_LINE_PART,  /* A line's part unknown, repeated, refused or ill-formed. */
    LITRYN_PUBLISHING_HINT_LINE_ALIGN, /* A stroke aligned inside or outside an open outline. */
    LITRYN_PUBLISHING_HINT_LINE_HEAD,  /* An arrowhead on a closed outline's end. */
    LITRYN_PUBLISHING_HINT_CORNER,     /* A corner written wrongly: no length or corner record. */
    LITRYN_PUBLISHING_HINT_EDGE,       /* An edge record mixed, repeated or misnamed. */
    LITRYN_PUBLISHING_HINT_BOX_WIDTH,  /* A box-width that is no column, text or length. */
    LITRYN_PUBLISHING_HINT_OVERPRINT,  /* An overprint that is no none, fill, stroke or both. */
    LITRYN_PUBLISHING_HINT_PROFILE_PATH,      /* A cmyk-profile leaving the project, or no .icc. */
    LITRYN_PUBLISHING_HINT_PROFILE_FORM = 76, /* The file there is no CMYK ICC profile. */
    LITRYN_PUBLISHING_HINT_PAGE_SETTLE,       /* A page reference unsettled after four passes. */
    LITRYN_PUBLISHING_HINT_TAB_STOPS,         /* Tab stops not increasing lengths, or too many. */
    LITRYN_PUBLISHING_HINT_DROP_CAP,          /* A drop cap's lines or letters out of range. */
    LITRYN_PUBLISHING_HINT_INDENT,            /* An indent no absolute length, or a negative one. */
    LITRYN_PUBLISHING_HINT_SPLIT,             /* Lanes out of range, or a gutter no length. */
    LITRYN_PUBLISHING_HINT_SPLIT_COLUMNS,     /* Lanes in columns of unequal or too little width. */
    LITRYN_PUBLISHING_HINT_SPLIT_PARAGRAPH,   /* Lanes with a drop cap, or in a table. */
    LITRYN_PUBLISHING_HINT_SPAN,              /* A span neither all nor 2 or more. */
    LITRYN_PUBLISHING_HINT_SPAN_COLUMNS,      /* A span in a thread of unlike frames. */
    LITRYN_PUBLISHING_HINT_SPAN_PARAGRAPH,    /* A span split, with a drop cap, in a list. */
    LITRYN_PUBLISHING_HINT_FIRST_LINE_STYLE,  /* A first line's style with no text it can set. */
    LITRYN_PUBLISHING_HINT_BASELINE_GRID, /* A grid no positive length, an alignment no Boolean. */
    LITRYN_PUBLISHING_HINT_TABLE_ROWS,    /* Header and footer rows leaving no column room. */
    LITRYN_PUBLISHING_HINT_FOOTNOTE_FLOW, /* A footnote where its area cannot be set. */
    LITRYN_PUBLISHING_HINT_COLUMN_ROOM,   /* Text no column has room for as it is kept. */
    LITRYN_PUBLISHING_HINT_IMAGE_CODING,  /* A JPEG coded in a process the profile refuses. */
    /* An embedded colour profile PDF cannot carry for the image's samples (image_colour.h). */
    LITRYN_PUBLISHING_HINT_IMAGE_PROFILE,
    LITRYN_PUBLISHING_HINT_BLEND = 95, /* A blend that is no blend mode's name. */
    /* An object at a column's top or bottom beside what its placement does not take yet. */
    LITRYN_PUBLISHING_HINT_ANCHOR_FLOW,
    /* A placed PDF page refused (pdf.h's litryn_pdf_refusal, in its order), and `pdf-page:` or
     * `pdf-box:` written wrongly or on a file that is no PDF. */
    LITRYN_PUBLISHING_HINT_PDF_STRUCTURE,
    LITRYN_PUBLISHING_HINT_PDF_ENCRYPTED,
    LITRYN_PUBLISHING_HINT_PDF_FILTER,
    LITRYN_PUBLISHING_HINT_PDF_ANNOTATIONS,
    LITRYN_PUBLISHING_HINT_PDF_OPTIONAL_CONTENT,
    LITRYN_PUBLISHING_HINT_PDF_FONT,
    LITRYN_PUBLISHING_HINT_PDF_PAGE,
    LITRYN_PUBLISHING_HINT_PDF_BOUND,
    LITRYN_PUBLISHING_HINT_PDF_UNSUPPORTED,
    LITRYN_PUBLISHING_HINT_PDF_OPTION,
    LITRYN_PUBLISHING_HINT_MARGIN_NOTE, /* A margin note leaving its page. */
    /* A placed SVG refused (svg.h's litryn_svg_refusal, in its order). */
    LITRYN_PUBLISHING_HINT_SVG_STRUCTURE,
    LITRYN_PUBLISHING_HINT_SVG_SCRIPT,
    LITRYN_PUBLISHING_HINT_SVG_REFERENCE,
    LITRYN_PUBLISHING_HINT_SVG_EMBED,
    LITRYN_PUBLISHING_HINT_SVG_EFFECT,
    LITRYN_PUBLISHING_HINT_SVG_STYLE,
    LITRYN_PUBLISHING_HINT_SVG_ANIMATION,
    LITRYN_PUBLISHING_HINT_SVG_TEXT,
    LITRYN_PUBLISHING_HINT_SVG_UNSUPPORTED,
    LITRYN_PUBLISHING_HINT_SVG_SIZE,
    LITRYN_PUBLISHING_HINT_SVG_BOUND,
    LITRYN_PUBLISHING_HINT_WRAP_FORM,    /* A wrap option written wrongly, or without `wrap`. */
    LITRYN_PUBLISHING_HINT_WRAP_OBJECT,  /* A wrap on an object of no page's or artwork's tree. */
    LITRYN_PUBLISHING_HINT_WRAP_KIND,    /* A wrap geometry. */
    LITRYN_PUBLISHING_HINT_WRAP_FLOW,    /* Text beside a wrap with what it does not take yet. */
    LITRYN_PUBLISHING_HINT_INCLUDE_FORM, /* An \\include that is not one file at the root. */
    LITRYN_PUBLISHING_HINT_INCLUDE_REPEATED,  /* A file a second \\include names again. */
    LITRYN_PUBLISHING_HINT_INCLUDED_DOCUMENT, /* \\document in an included file. */
    LITRYN_PUBLISHING_HINT_INCLUDE_CYCLE,     /* An \\include naming a file that includes it. */
    /* 3127 is free: Lua in an included file is admitted (one grant covers the book). */
    LITRYN_PUBLISHING_HINT_EFFECT_FORM = 128, /* A shadow or glow not a paint or record of parts. */
    LITRYN_PUBLISHING_HINT_EFFECT_PAINT,      /* An effect's paint neither RGB nor grey. */
    LITRYN_PUBLISHING_HINT_EFFECT_BLUR,       /* A blur below 0, or a feather not positive. */
    LITRYN_PUBLISHING_HINT_EFFECT_CONTENT,    /* Content an effect's raster does not cover yet. */
    LITRYN_PUBLISHING_HINT_EFFECT_PLACE, /* A shadowed group's place with no map to the page. */
    LITRYN_PUBLISHING_HINT_EFFECT_SIZE,  /* An effect past its pixels, or its page's. */
    LITRYN_PUBLISHING_HINT_FRAME_SHAPE,  /* `shape:` written wrongly, or with a box option. */
    LITRYN_PUBLISHING_HINT_FRAME_ALONG,  /* `along:` or a path option written wrongly. */
    /* Maths (LANGUAGE §12, math_parse.h), each at its bytes inside the notation: a name maths
     * does not have (3150), a malformed argument, brace, \\left, \\right or \\end (3151), & or
     * \\\\ outside an equation's top level and a matrix (3152), and a character the maths face has
     * no glyph for, or no maths face (3153); at the maths, a `math-font` naming no declared face
     * or one with no MATH table, set in the release's (3154). */
    LITRYN_PUBLISHING_HINT_MATH_NAME = 150,
    LITRYN_PUBLISHING_HINT_MATH_FORM,
    LITRYN_PUBLISHING_HINT_MATH_ALIGN,
    LITRYN_PUBLISHING_HINT_MATH_FACE,
    LITRYN_PUBLISHING_HINT_MATH_FONT,
    /* A turned table cell with what it cannot turn yet (3155). */
    LITRYN_PUBLISHING_HINT_CELL_TURN,
    /* Books: past LITRYN_LIBRARY_INCLUDE_DEPTH (3156); an included file's session whose
     * book's main file no longer reaches it (3157). */
    LITRYN_PUBLISHING_HINT_INCLUDE_LIMIT,
    LITRYN_PUBLISHING_HINT_BOOK_DETACHED,
    /* `wrap: outline` where W3 does not follow an outline yet: an image, a line, a use, a
     * decoration, under a clip or a mask, inside an artwork (3158). */
    LITRYN_PUBLISHING_HINT_WRAP_OUTLINE,
    /* A wrap reaching into the footnotes at its column's foot (3159). */
    LITRYN_PUBLISHING_HINT_WRAP_NOTES,
    /* An object at a column's top or bottom moving lines beside a wrap (3160). */
    LITRYN_PUBLISHING_HINT_WRAP_ANCHOR,
    /* Beside a wrap: a list (3161), a drop cap (3162), a first line's style (3163), columns that
     * balance (3164). */
    LITRYN_PUBLISHING_HINT_WRAP_LIST,
    LITRYN_PUBLISHING_HINT_WRAP_CAP,
    LITRYN_PUBLISHING_HINT_WRAP_FIRST_LINE,
    LITRYN_PUBLISHING_HINT_WRAP_BALANCE,
    /* A frame's `vertical-align` (3165) written wrongly, or other than top where its text cannot
     * move: in a shaped frame, beside a wrap, on the baseline grid, with an object at a column's
     * top or bottom or a spanning paragraph; justify also with a table, lanes or a drop cap. */
    LITRYN_PUBLISHING_HINT_FRAME_ALIGN,
    /* A frame's `first-baseline` (3166) written wrongly, with a shape, beside a wrap or with an
     * object at a column's top or bottom. */
    LITRYN_PUBLISHING_HINT_FRAME_BASELINE,
    /* A style setting an identifying or element-only option (LANGUAGE §6) (3167). */
    LITRYN_PUBLISHING_HINT_STYLE_OPTION_CLASS,
    /* A declaration named like another: `\\let`, `\\style`, `\\artwork`, `\\command` and `\\use`
     * share one namespace (LANGUAGE §12 "Names") (3168). */
    LITRYN_PUBLISHING_HINT_DECLARATION_NAME,
    /* Two `for:` styles of one specificity, neither built on the other, setting one property on
     * one element or object (LANGUAGE §6 "Matching") (3169). */
    LITRYN_PUBLISHING_HINT_STYLES_CONFLICT,
    /* An object's `style:` naming no declared style (3170). */
    LITRYN_PUBLISHING_HINT_STYLE_UNKNOWN,
    /* `reset-at:` neither `\\heading(level: 1 to 6)` nor `none`, or `page` (3171). */
    LITRYN_PUBLISHING_HINT_RESET_AT,
    /* A `marker:` that is no string of 1 to 15 bytes, or a `marker-gap:` no length of zero or
     * more (3172). */
    LITRYN_PUBLISHING_HINT_MARKER,
    /* `name.field` naming no field of a declared record, or reading one that is no record (3173).
     */
    LITRYN_PUBLISHING_HINT_VALUE_FIELD,
    /* A group's `arrange:` none of row, column and grid; `columns:` or `rows:` no whole number
     * from 1 to 65535, both given, or without grid; `gap:` without arrange (3185). */
    LITRYN_PUBLISHING_HINT_GROUP_ARRANGE = 185,
    /* `clip: outline` on a group whose children have no outline with an area (only lines, or
     * nothing), or one that holds a use of an artwork or text, whose outline the graph does not
     * know, or a group with its own clip; or an outline beyond the shape limits (3186). */
    LITRYN_PUBLISHING_HINT_CLIP_OUTLINE,
    /* A library's spot ink named like an earlier library's, with another fallback (3195,
     * LANGUAGE §5: each spot name has one fallback; the document's own colours, read after, are
     * COLOR). */
    LITRYN_PUBLISHING_HINT_LIBRARY_SPOT = 195,
    /* A use, or a decoration, that does not give an input its artwork requires (a type name,
     * `tone: color`: LANGUAGE §12 "Inputs") (3196). */
    LITRYN_PUBLISHING_HINT_INPUT_REQUIRED = 196,
    /* A call in an option to a command whose value comes from Lua (LANGUAGE §9), with an
     * argument that is not literal data or a name of a value reading no such call, or holds em or
     * percent, or to a command taking Content, a colour, a paint, an outline or a list (3197). */
    LITRYN_PUBLISHING_HINT_LUA_ARGUMENT = 197,
    /* Such a call where no Lua runs: the document is not trusted (3198). */
    LITRYN_PUBLISHING_HINT_LUA_TRUST,
    /* Such a call whose Lua stopped with an error before giving its value (3199). */
    LITRYN_PUBLISHING_HINT_LUA_FAILED,
    /* Such a call in a library's own value, which no document's trust covers (3200). */
    LITRYN_PUBLISHING_HINT_LUA_LIBRARY,
    /* Maths whose groups, scripts or arguments nest past LITRYN_MATH_DEPTH, at the one that
     * opens past it (3202). */
    LITRYN_PUBLISHING_HINT_MATH_DEPTH = 202,
    /* Maths with a part that cannot break wider or taller than LITRYN_MATH_EXTENT, drawn as far
     * as that (3203). */
    LITRYN_PUBLISHING_HINT_MATH_EXTENT,
    /* `break-before: left` or `right` in a document with no binding, where pages have no sides
     * (LANGUAGE §4 rule 7) (3175). */
    LITRYN_PUBLISHING_HINT_SIDE_BREAK = 175,
    /* Auto-size (`grow`, LANGUAGE §5) (3176): `grow` with
     * `shape`, `along` or `area`, with both sizes written, or another word than `down` or `up`; an
     * omitted `height` on a frame that is not its route's last; and what auto-size does not do
     * yet: an omitted `width`, `columns` above 1 and `column-balance`. Located at the option, or
     * at the frame. */
    LITRYN_PUBLISHING_HINT_FRAME_GROW = 176,
    /* Image files (3215 to 3224): bytes ending before the picture does (3215), damaged
     * data (3216), more memory than decoding could get (3217); a PNG whose gAMA or cHRM make no
     * colours (3218), animated (3219) or with cICP (3220); a TIFF's own (3221 to 3223). Each is
     * located at the image naming the file, from its header in the graph or from its decoding
     * (litryn_publication_image_hint). */
    LITRYN_PUBLISHING_HINT_IMAGE_TRUNCATED = 215,
    LITRYN_PUBLISHING_HINT_IMAGE_DAMAGED,
    LITRYN_PUBLISHING_HINT_IMAGE_MEMORY,
    LITRYN_PUBLISHING_HINT_PNG_COLORIMETRY,
    LITRYN_PUBLISHING_HINT_PNG_ANIMATION,
    LITRYN_PUBLISHING_HINT_PNG_HDR,
    /* A TIFF holding JPEG data (3221), in another compression this does not read (3222), or in a
     * form it does not read (3223): tiff.h's refusals. */
    LITRYN_PUBLISHING_HINT_TIFF_JPEG = 221,
    LITRYN_PUBLISHING_HINT_TIFF_COMPRESSION,
    LITRYN_PUBLISHING_HINT_TIFF_FORM,
    /* PDF/X-4 export (problems 3225 to 3233; OUTPUT "PDF/X-4"), a tool setting's
     * refusals, never the graph's (litryn_native_output_check): no `\document(cmyk-profile:)`
     * (3225) or no `title:` (3227), at the `\document`, unlocated without one; a profile that is
     * not an output profile, class `prtr` of an ICC version X-4 takes (3226, at the option); a
     * title, author, description or keyword holding a character XML cannot carry, a control
     * character a string writes as an escape (3228, at that field's value); a placed PDF page
     * using DeviceRGB that no CIE-based DefaultRGB characterises (3229), holding what X-4
     * forbids, /Interpolate true, a transfer function or an ICC profile of a version after 4.4
     * (3230), or content the check does not read (3231); a page past PDF's 14,400 units on a side,
     * bleed and slug included (3232, at its \page or \paginate); an image's own ICC profile of a
     * version after 4.4 (3233); the image ones each at the image naming it. ICC 4.3 and 4.4 are
     * warned of (4020), not refused. */
    LITRYN_PUBLISHING_HINT_PDFX_PROFILE = 225,
    LITRYN_PUBLISHING_HINT_PDFX_OUTPUT_PROFILE,
    LITRYN_PUBLISHING_HINT_PDFX_TITLE,
    LITRYN_PUBLISHING_HINT_PDFX_IDENTITY,
    LITRYN_PUBLISHING_HINT_PDFX_PLACED_RGB,
    LITRYN_PUBLISHING_HINT_PDFX_PLACED_FORBIDDEN,
    LITRYN_PUBLISHING_HINT_PDFX_PLACED_UNREAD,
    LITRYN_PUBLISHING_HINT_PDFX_PAGE_SIZE = 232,
    LITRYN_PUBLISHING_HINT_PDFX_IMAGE_PROFILE,
    /* `\\document(hyphenate-exceptions:)` (LANGUAGE §6) that is no record of languages, each
     * a list of words with single hyphens between letters (3260, at the value). */
    LITRYN_PUBLISHING_HINT_HYPHENATE_EXCEPTIONS = 260,
    /* A hyphenation word rule (`hyphenate-min-word`, `-before`, `-after`, `-limit`,
     * `-capitalized`, `-zone`) outside its range (3261, at the value). */
    LITRYN_PUBLISHING_HINT_HYPHENATE_RULE,
    /* A declared font's file has colour or bitmap glyphs (COLR, CPAL paint, SVG, sbix, CBDT or
     * EBDT), which are not set (LANGUAGE "Fonts"; 3250); a variable face's `weight:` or `width:`
     * outside the range of its axis (3251), each at its \font; a `weight:` that is not a whole
     * number from 100 to 900 (LANGUAGE "Fonts"; 3252), at its value. */
    LITRYN_PUBLISHING_HINT_FONT_COLOUR = 250,
    LITRYN_PUBLISHING_HINT_FONT_AXIS,
    LITRYN_PUBLISHING_HINT_FONT_WEIGHT = 252,
    /* A `returns: visual` command's Lua gave no visual (LANGUAGE §9; 3270), at its call. */
    LITRYN_PUBLISHING_HINT_LUA_VISUAL = 270,
    /* A page, frame, story or paginate named like an element of another kind (LANGUAGE §12
     * "Names": one element-id namespace; 3271), at the later declaration. */
    LITRYN_PUBLISHING_HINT_ELEMENT_ID = 271,
    /* A `\\let` name or an artwork input's that is a word of an option reading a value of its
     * kind (a colour named `black`, a number `all`; LANGUAGE §12 "Names"; 3272), at its
     * declaration. */
    LITRYN_PUBLISHING_HINT_WORD_NAME = 272,
    /* An artwork holding text, used in text, stood elsewhere once the text its frames hold was
     * composed in that copy (LANGUAGE §3; 3273), at the use: its text moves the line it
     * stands in. */
    LITRYN_PUBLISHING_HINT_TEXT_PLACE = 273,
    /* A Lua-valued call answered a list or a record written out where a value is declared or an
     * input given (LANGUAGE §9 "Results"; 3274), at the call: Lua gives one by name. */
    LITRYN_PUBLISHING_HINT_LUA_WRITTEN = 274,
    /* A style that applies nothing on the element naming it (LANGUAGE §6; 3280): every
     * property it sets, through its `base:` chain, is one the element lacks; at the style's name
     * in the call, or at a `for:` style's selector. */
    LITRYN_PUBLISHING_HINT_STYLE_APPLIES_NOTHING = 280,
    /* Text's options and values refused as they are set (document_evaluate.c, from
     * litryn_typography_outcome), each at the option or value: one given twice (3300), something
     * where it cannot stand (3301), a first line starting before its start edge (3302), an
     * anchor that places nothing (3303), a page position in text (3304), an object at a column's
     * edge written in a footnote or a cell (3305), a margin figure's caption (3306), an equation
     * in a heading, caption or prose script (3307), a wrap on an object in its line (3308), a text
     * stroke in a gradient's colour (3309), a picture with no exact size (3310), a feature
     * another property sets (3312), a visual Lua drew differently a second time (3313), a value
     * written first without a name (3314), and content refused for no cause above (3315). A cause a
     * declaration shares has the declaration's code. What lowering finds
     * (litryn_publishing_lowering_hint): two documents configured (3317), an object anchored off
     * its line not alone on its lines (3320), a built-in command where it has no place (3321), a
     * blank line in a row (3322), and a command in a form it does not take (3324). */
    LITRYN_PUBLISHING_HINT_OPTION_TWICE = 300,
    LITRYN_PUBLISHING_HINT_MISPLACED,
    LITRYN_PUBLISHING_HINT_INDENT_EDGE,
    LITRYN_PUBLISHING_HINT_ANCHOR_PLACE,
    LITRYN_PUBLISHING_HINT_ANCHOR_POSITION,
    LITRYN_PUBLISHING_HINT_ANCHOR_SITE,
    LITRYN_PUBLISHING_HINT_MARGIN_CAPTION,
    LITRYN_PUBLISHING_HINT_MATH_SITE,
    LITRYN_PUBLISHING_HINT_TEXT_WRAP,
    LITRYN_PUBLISHING_HINT_GRADIENT_STROKE,
    LITRYN_PUBLISHING_HINT_PICTURE_SIZE,
    LITRYN_PUBLISHING_HINT_FEATURES = 312,
    LITRYN_PUBLISHING_HINT_LUA_VISUAL_CHANGED,
    LITRYN_PUBLISHING_HINT_POSITIONAL,
    LITRYN_PUBLISHING_HINT_CONTENT,
    LITRYN_PUBLISHING_HINT_DOCUMENT_TWICE = 317,
    LITRYN_PUBLISHING_HINT_ANCHORED_SITE = 320,
    LITRYN_PUBLISHING_HINT_COMMAND_PLACE,
    LITRYN_PUBLISHING_HINT_ROW_BLANK_LINE,
    LITRYN_PUBLISHING_HINT_FORM = 324,
    LITRYN_PUBLISHING_HINT_PAINT_NAME,    /* A paint by name that names no paint. */
    LITRYN_PUBLISHING_HINT_PAPER_COMMENT, /* A comment in the width: or height: a paper replaces. */
    /* A call's subject written twice (LANGUAGE §2; 3330): by its name beside one written first
     * without it, or named twice; at the second. */
    LITRYN_PUBLISHING_HINT_SUBJECT_TWICE = 330,
    /* A number written with no unit where a length belongs (LANGUAGE §12 "Values"; 3331), and
     * a unit no quantity has (3332): at the value. */
    LITRYN_PUBLISHING_HINT_LENGTH_UNIT = 331,
    LITRYN_PUBLISHING_HINT_UNIT_UNKNOWN = 332,
    /* A decoration naming no declared artwork (3333): at the name. */
    LITRYN_PUBLISHING_HINT_ARTWORK_UNKNOWN = 333,
    /* A numbered equation set at the end of its measure, where its number stands (LANGUAGE §8
     * "Numbered elements"; 3345): at its `align:` value. */
    LITRYN_PUBLISHING_HINT_EQUATION_END = 345,
    /* `numbering:` or `start:` on a bulleted list (LANGUAGE "Lists"; 3349): at the option. */
    LITRYN_PUBLISHING_HINT_LIST_COUNTER = 349,
    /* `marker:` on a numbered list (LANGUAGE "Lists"; 3350): at the option. */
    LITRYN_PUBLISHING_HINT_LIST_MARKER = 350,
    /* A wrap on a \\figure or a \\table, whose caption or rows are text set in its column
     * (LANGUAGE "Text wrap"; 3351): at the wrap option. */
    LITRYN_PUBLISHING_HINT_FIGURE_WRAP = 351,
    /* An object with a wrap written last in its text, which has no line after it to stand by
     * (LANGUAGE "Text wrap"; 3352): at the object, which takes its own line and stands in it as
     * with no wrap (collect_figures). */
    LITRYN_PUBLISHING_HINT_WRAP_LAST = 352,
    /* A face whose licence lets no output carry its outlines (litryn_font_embedding RESTRICTED),
     * drawn in a publication being written as PDF or SVG: the output is refused at its \\font, a
     * library's face at its \\use (litryn_native_output_check, 3360). */
    LITRYN_PUBLISHING_HINT_FONT_EMBEDDING = 360,
    /* A \font's `index:` naming no face its file holds: not a whole number from 0, or past a
     * collection's last face, or not 0 for a single face's file (3361, at the value). */
    LITRYN_PUBLISHING_HINT_FONT_INDEX = 361,
    /* A `\\choice` listing both words and values, declared names or values written in place
     * (LANGUAGE §12 "Inputs"; 3365), at the `\\choice`. */
    LITRYN_PUBLISHING_HINT_CHOICE_MIX = 365,
    /* A `footnote-rule:` that is not `none`, a colour or a record of `paint` (a colour), `width`
     * (a positive absolute length), `length` (one, or `column`) and `gap` (an absolute length of
     * zero or more), or a `footnote-space:` that is no absolute length of zero or more (LANGUAGE
     * "Notes"; 3366), at the value or the part. */
    LITRYN_PUBLISHING_HINT_FOOTNOTE_AREA = 366,
    /* A box written on a footnote, by its styles or its own options (LANGUAGE "Notes"; 3367): a
     * note's area takes its rule from its text owner's `footnote-rule:`; at the box option. */
    LITRYN_PUBLISHING_HINT_NOTE_BOX = 367,
    /* `text-style:`, `footnote-rule:` or `footnote-space:` on a frame a story runs through
     * (LANGUAGE §4; 3368), at the option: they are its story's. */
    LITRYN_PUBLISHING_HINT_THREADED_TEXT_OPTION = 368,
    /* Options that leave an object no box: empty, out of reach or flattened. */
    LITRYN_PUBLISHING_HINT_OBJECT_BOX = 369,
    /* Bytes that are not text (LANGUAGE "Problems and their stand-ins"; 3380), at the run's first
     * byte: in text each run stands as one U+FFFD; in a value its option is left out. */
    LITRYN_PUBLISHING_HINT_MALFORMED_TEXT = 380,
    /* Declarations that reach themselves (3400-3402): a style's `base:` chain, at the `base:`
     * closing it; an artwork using itself through its uses; an outline built from itself. */
    LITRYN_PUBLISHING_HINT_STYLE_CYCLE = 400,
    LITRYN_PUBLISHING_HINT_ARTWORK_CYCLE,
    LITRYN_PUBLISHING_HINT_SHAPE_CYCLE,
    /* An id naming nothing of its kind (3404-3406): an outline (a frame's shape, a use, clip or
     * mask), a story, a frame. */
    LITRYN_PUBLISHING_HINT_SHAPE_UNKNOWN = 404,
    LITRYN_PUBLISHING_HINT_STORY_UNKNOWN,
    LITRYN_PUBLISHING_HINT_FRAME_UNKNOWN,
    /* A frame a story's list names again, or another story's (3407). */
    LITRYN_PUBLISHING_HINT_FRAME_THREAD,
    LITRYN_PUBLISHING_HINT_USE_TWICE = 409, /* One library or path used under two names (3409). */
    LITRYN_PUBLISHING_HINT_ORDER_TWICE,     /* A story listed twice in `reading-order:` (3410). */
    LITRYN_PUBLISHING_HINT_NAME_FORM,       /* A name that must be one plain word (3411). */
    LITRYN_PUBLISHING_HINT_OPTION_REQUIRED, /* A call lacking an option its form needs (3412). */
    LITRYN_PUBLISHING_HINT_BODY_OPTION,     /* `body` written as a declaration's option (3413). */
    LITRYN_PUBLISHING_HINT_PIN_FORM, /* A `sha256:` that is not 64 lowercase hex digits (3414). */
    LITRYN_PUBLISHING_HINT_TRANSFORM_TWICE, /* `matrix:` beside the named transforms (3415). */
    LITRYN_PUBLISHING_HINT_FIELD_REQUIRED,  /* A record value lacking a field it needs (3416). */
    /* What is not implemented where a final rule's neighbour is: a table in a footnote, its
     * cells set as the note's plain paragraphs (3418; a break or span there is 3090); an object
     * at its column's top or bottom written in a table's cell, standing at its anchor line (3419;
     * one in a footnote is 3305). */
    LITRYN_PUBLISHING_HINT_FOOTNOTE_TABLE = 418,
    LITRYN_PUBLISHING_HINT_ANCHOR_CELL,
    /* A \\command that cannot be declared as written (LANGUAGE §9; 3420), at what it names: an
     * input named like a Lua keyword, `body`, `doc` or a unit, an input named twice, more than
     * 128 inputs or a name no command may take (a built-in's or a reserved one); one another
     * \\command has is 3168. */
    LITRYN_PUBLISHING_HINT_COMMAND_DECLARATION,
    /* Text asking for a family, a face or a character the document's fonts have not, set in what
     * stands in for it (LANGUAGE "Selection"; 3421). */
    LITRYN_PUBLISHING_HINT_MISSING_FONT,
    /* A table row whose cells, spans counted with the cells spanning into it, make another number
     * of columns than its table's rows (LANGUAGE §8 "Tables"; 3423), at the row. */
    LITRYN_PUBLISHING_HINT_ROW_COLUMNS = 423,
    /* A group's `matrix:` that is not a list of six values (LANGUAGE §5 "\\group"; 3424). */
    LITRYN_PUBLISHING_HINT_MATRIX_FORM,
    /* A \\command declaration not of its form (LANGUAGE §9; 3430), refused before any Lua runs at
     * the part in error: an option it does not take, a value: with Lua, Lua or a value: missing. */
    LITRYN_PUBLISHING_HINT_COMMAND_FORM = 430,
    /* A `header:` or `footer:` that is not text in braces, `none` or a record of them by page
     * (LANGUAGE §7 "Headers and footers"; 3431), at the value or the record's key. */
    LITRYN_PUBLISHING_HINT_MARGIN_TEXT,
    /* An edge alignment that needs the page side before composition (LANGUAGE
     * "Inside and outside"; 3432): at the value, which is left out. */
    LITRYN_PUBLISHING_HINT_ALIGN_SPINE,
    /* A `date:` that is not a year, month and day as "YYYY-MM-DD" naming a real day (LANGUAGE
     * "\\today"; 3433), at the value. */
    LITRYN_PUBLISHING_HINT_DATE_FORM,
    /* Alternative text for a page image must be one String free of zero bytes (3434). */
    LITRYN_PUBLISHING_HINT_IMAGE_ALT,
    /* A call whose Lua met a limit of one call (SCRIPTING "Limits of one call"; 3435), at the first
     * such call of its command: those after it are not run. */
    LITRYN_PUBLISHING_HINT_LUA_LIMIT,
    /* A `\\to` that says how it curves in two ways, or wrongly (LANGUAGE §5; 3436), and an arc
     * whose radius does not reach from its one end to the other (3437), each at the option. */
    LITRYN_PUBLISHING_HINT_PATH_CURVE,
    LITRYN_PUBLISHING_HINT_PATH_RADIUS,
    /* A line's end that names no object standing with it (3438), and a line whose start is said
     * twice, or whose ends are one place (3439). */
    LITRYN_PUBLISHING_HINT_LINE_OBJECT,
    LITRYN_PUBLISHING_HINT_LINE_ENDS,
    /* `align` or `span` on an object in text whose anchor sets it beside the text or in its line
     * (3440), at the value, which is left out. */
    LITRYN_PUBLISHING_HINT_ALIGN_ANCHOR,
    /* A table written wider than the room it has (3441), at its first text, its columns narrowed
     * in proportion to fit. */
    LITRYN_PUBLISHING_HINT_TABLE_WIDTH,
    /* Text that layout failed at for a cause no other problem names, standing as its bytes or as
     * U+FFFD (3443, litryn_content_unset). */
    LITRYN_PUBLISHING_HINT_UNSET = 443,
    /* The document's `\\lua` of helpers, which did not run to its end (3444). */
    LITRYN_PUBLISHING_HINT_LUA_HELPERS,
    /* A numbering format holding a placeholder its element does not take, or a brace opening or
     * closing none, located at those bytes, its default label standing in (LANGUAGE §8): in an
     * element's label (3600, LITRYN_SEMANTIC_FORMAT_CODE), a list's (3601) or a page's (3602). */
    LITRYN_PUBLISHING_HINT_NUMBERING_FORMAT = 600,
    LITRYN_PUBLISHING_HINT_LIST_FORMAT,
    LITRYN_PUBLISHING_HINT_PAGE_FORMAT,
    /* A style's `label-separator:` that is no String of at most LITRYN_COUNTER_SEPARATOR_MAX
     * bytes free of control characters (3603), its captions' default standing in. */
    LITRYN_PUBLISHING_HINT_LABEL_SEPARATOR,
    /* `\\break(left)` or `\\break(right)` in a document with no binding, where pages have no
     * sides (LANGUAGE "\\break") (3700). */
    LITRYN_PUBLISHING_HINT_BREAK_SIDE = 700,
    /* A paginate's or the document's margin, paper, columns or gutter that leaves the text no room
     * on its pages (3701): left out, as if not written. */
    LITRYN_PUBLISHING_HINT_PAGE_ROOM,
    /* A page's `x` or `y` where it stands in no free spread (3702), left out. */
    LITRYN_PUBLISHING_HINT_PAGE_PLACE,
} litryn_publishing_hint;

#define LITRYN_PUBLISHING_HINT_PROBLEM_BASE 3000u

/* The id of the document's style, the `\\document` call's own properties (LANGUAGE §6), which
 * no source spells. */
#define LITRYN_PUBLISHING_DOCUMENT_STYLE "#document"

/* Whether `name` is one of `\\document`'s own options (page defaults, layers, metadata, `style`):
 * every other option it takes is a property of the document's style (LANGUAGE §6), one that
 * inherits. */
bool litryn_publishing_document_option(const char *name);
/* Whether `name` is a property that what an element holds inherits from it (LANGUAGE "The
 * inheritance rule"): a text or a composition property, or a paragraph's outside
 * LITRYN_PUBLISHING_PARAGRAPH_OWN. */
bool litryn_publishing_property_inherits(const char *name);

/* Whether `id` names a page, frame, story, paginate or another object of a page that the graph
 * `graph` (a litryn_publishing) declares outside artworks: the element ids text elements share
 * (LANGUAGE §12 "Names"). */
bool litryn_publishing_element_declared(const void *graph, const char *id);
/* Every such id, NUL-ended, appended to `out` (a vector of char). */
litryn_result litryn_publishing_element_names(const void *graph, litryn_vector *out);

/* The \\command `name` calls, its declaration's entry, and in *use the graph's use of the library
 * whose it is, SIZE_MAX for the document's own (LANGUAGE §7, §9): `note` is the document's,
 * `house.note` that of the library it uses as `house`, and `note` in a library's artwork
 * (`library`, litryn_publishing_library_at; NULL elsewhere) that library's. False: nothing falls
 * through. */
struct litryn_command_manifest_entry;
bool litryn_publishing_command_named(const litryn_publishing *, const char *library,
                                     const char *name, struct litryn_command_manifest_entry *entry,
                                     size_t *use);
/* What a name written in story `story` of the graph `graph` (a litryn_publishing) is there, a
 * command that makes text being one whose Lua returns text or blocks, none until that Lua is
 * trusted (litryn_publishing_outside), and all that answer turns on (litryn_semantic_names). */
litryn_semantic_name litryn_publishing_name_read(const void *graph, size_t story, const char *name);
litryn_result litryn_publishing_names_all(const void *graph, litryn_vector *out);
/* Whether the document, or a library it uses, declares a command that makes text. */
bool litryn_publishing_makes_text(const litryn_publishing *);

/* Which element of that namespace an id names, and its row: a page's in the order of the pages,
 * where another object's is the page it stands on, a frame's in frames, a story's in stories (a
 * paginate's is its own text's story there). What `\\ref(id, show: page)` reads (LANGUAGE §12). */
typedef enum litryn_publishing_element
{
    LITRYN_PUBLISHING_ELEMENT_NONE,
    LITRYN_PUBLISHING_ELEMENT_PAGE,
    LITRYN_PUBLISHING_ELEMENT_FRAME,
    LITRYN_PUBLISHING_ELEMENT_STORY,
    LITRYN_PUBLISHING_ELEMENT_OBJECT
} litryn_publishing_element;

litryn_publishing_element litryn_publishing_element_find(const litryn_publishing *, const char *id,
                                                         size_t *row);
/* Those ids one after another, and what each names: each call the next, from `*at` 0; NULL after
 * the last. */
const char *litryn_publishing_element_next(const litryn_publishing *, size_t *at,
                                           litryn_publishing_element *kind);

/* Warnings (LANGUAGE §12, "Errors and warnings"): what a ready graph holds that is likely a
 * mistake. A warning never blocks output; each is located where it stands, and travels as problem
 * LITRYN_PUBLISHING_WARNING_BASE + kind. */
typedef enum litryn_publishing_warning_kind
{
    LITRYN_PUBLISHING_WARNING_SHAPE_PAINT =
        1,                                  /* A drawn shape whose fill and stroke are both none. */
    LITRYN_PUBLISHING_WARNING_UNUSED_STYLE, /* A style no name and no `for:` applies. */
    LITRYN_PUBLISHING_WARNING_FRAME_BLEED,  /* A page's frame reaching past its bleed. */
    LITRYN_PUBLISHING_WARNING_EMPTY_FRAME,  /* A frame whose story holds no text. */
    /* An object, or one of a decoration's, on a printing layer that stands wholly past the bleed
     * and slug of a page it is on (4005), so none of it prints there. */
    LITRYN_PUBLISHING_WARNING_OFF_PAGE,
    /* An auto-size frame on its page that its text grew past the page's bleed (4006). */
    LITRYN_PUBLISHING_WARNING_FRAME_GROWN = 6,
    /* A PNG or JPEG placed so that it prints at fewer than LITRYN_PUBLISHING_LOW_PPI pixels per
     * inch along an axis, through every map above it: found in the composed scene, not the graph,
     * located at the first \image naming its file. */
    LITRYN_PUBLISHING_WARNING_LOW_RESOLUTION = 15,
    /* Untrusted (LANGUAGE §9): this option's value comes from Lua, which has not run; the
     * page shows a stand-in of its kind (litryn_publishing_lua_values_stand_in). */
    LITRYN_PUBLISHING_WARNING_NEEDS_TRUST = 10,
    /* A property of the document's own style that no use of the style applies (LANGUAGE §6,
     * §12 warnings; 4047): every element naming it, itself or through a style built on it, and
     * every element its `for:` names lacks the property. Once, at the property as written. */
    LITRYN_PUBLISHING_WARNING_STYLE_PROPERTY = 47,
    /* PDF/X-4 export only (OUTPUT "PDF/X-4", litryn_native_output_check): an ICC profile of
     * version 4.3 or 4.4, newer than the 4.2 X-4 is read as citing, which is written all the same
     * (the maintainer's decision): the output intent, at the `cmyk-profile:` option; an image's own
     * profile, or one a placed PDF page reaches, at the \image naming it. */
    LITRYN_PUBLISHING_WARNING_PDFX_ICC_VERSION = 20,
    /* A paragraph that sets lines beyond its tolerance (PARAGRAPH_OPTIMIZATION "Tolerance
     * passes"): justified past twice the stretch its spacing, glyph scaling and letter spacing
     * give, or ragged leaving more than twice its rag zone empty. Found in composition, not the
     * graph (4040), at the text of its first such line. */
    LITRYN_PUBLISHING_WARNING_TOLERANCE = 40,
    /* Text in a paragraph that hyphenates, in a language with no hyphenation patterns, which is
     * set unhyphenated (LANGUAGE §6, "Hyphenation"). Found in composition (4041), at each run. */
    LITRYN_PUBLISHING_WARNING_NO_PATTERNS = 41,
    /* Text in a paragraph that hyphenates, in a language whose patterns the release holds but the
     * host could not supply (unfetched offline, unreadable or damaged), which is set unhyphenated
     * until a retry supplies them (TEXT_COMPOSITION "Packs on first use"). Found in composition
     * (4042), at each run. */
    LITRYN_PUBLISHING_WARNING_PATTERNS_UNAVAILABLE = 42,
    /* A paragraph with a line that holds a word, formula or picture wider than the space it has:
     * it runs past its column, or into the object it stands beside (LANGUAGE "Text wrap"). Found
     * in composition (4043), at the text of its first such line. */
    LITRYN_PUBLISHING_WARNING_OVERFULL = 43,
    /* A project written carrying a font file whose licence (OS/2 fsType) permits embedding for
     * preview and print only (LITRYN_FONT_EMBEDDING_PREVIEW): passing the project on passes the
     * font on. Found by the editor host as it writes a project (4065), at the file. */
    LITRYN_PUBLISHING_WARNING_FONT_PREVIEW = 65,
    /* Text in a script whose words a dictionary finds (Thai, Lao, Khmer, Myanmar) whose word list
     * the host could not supply (absent from the release, unfetched offline, unreadable or
     * damaged), which breaks only where UAX #14 does until a retry supplies it (TYPESETTING
     * "Dictionary line breaking"). Found in composition (4066), at the first run of each script. */
    LITRYN_PUBLISHING_WARNING_UNDIVIDED = 66,
    /* Han text whose language names no region, set in the release fallback's Simplified Chinese
     * face by the stated default (LANGUAGE "Selection"). Found in composition (4067), at each run.
     */
    LITRYN_PUBLISHING_WARNING_REGION_DEFAULT = 67,
    /* An object written in text whose wrap moves the text that places it (LANGUAGE "Text wrap"),
     * its place not settled after LITRYN_PUBLISHING_WRAP_PASSES compositions: the last is kept.
     * Found in composition (4061), at the first object whose place moved. */
    LITRYN_PUBLISHING_WARNING_WRAP_UNSETTLED = 61,
    /* The browser app's release is gone from its host (a file of it answers 404 or 410): the page
     * keeps its document and asks for a save, then a reload (EDITOR_APP "Serving the browser
     * app"). The app's own; composition never reports it (4068). */
    LITRYN_PUBLISHING_WARNING_RELEASE_GONE = 68,
    /* A paragraph whose closing fit still changed its page side on the
     * fourth pass. The last composition stands (4069). */
    LITRYN_PUBLISHING_WARNING_ALIGNMENT_UNSETTLED = 69,
    /* An inline format written with nothing in it: `\\emph{}`, `\\strong{}`, `\\strike{}`,
     * `\\underline{}`, `\\color(…){}`, `\\format(…){}`, `\\nobreak{}` or `\\link(…){}` (LANGUAGE
     * "Inline and paragraph scope"), which formats nothing: at the whole command, whose removal
     * is its fix (4600). */
    LITRYN_PUBLISHING_WARNING_EMPTY_BODY = 600,
    /* A figure with no picture, at the figure or the call that made it (4601). */
    LITRYN_PUBLISHING_WARNING_NO_PICTURE = 601,
} litryn_publishing_warning_kind;

/* The effective resolution below which a placed picture is warned of. */
#define LITRYN_PUBLISHING_LOW_PPI 150u

#define LITRYN_PUBLISHING_WARNING_BASE 4000u

typedef struct litryn_publishing_warning
{
    litryn_publishing_warning_kind kind;
    litryn_authored_origin origin;
} litryn_publishing_warning;

/* A problem the graph stands in for by leaving out what it is in (LANGUAGE "Problems and their
 * stand-ins"): an option, whose default then holds; a declaration, whose name is then unknown to
 * its users; or an object of a page tree, which is then not drawn. The rest is built as if what
 * was left out were not written. */
typedef struct litryn_publishing_problem
{
    litryn_publishing_outcome outcome; /* What a build refused for it. */
    /* What the problem is, code 3000 + hint; none for one syntax names, which lists it. */
    litryn_publishing_hint hint;
    const struct litryn_value_row *option; /* Whose word a refused name is (WORD_NAME), or NULL. */
    /* What it is about: the files of a cycle, or where a library is wrong and what is; the graph's
     * own, or NULL for nothing. */
    const char *about;
    litryn_authored_origin origin;   /* Where it is: the bytes its refusal names. */
    litryn_authored_origin left_out; /* The whole of what was left out, holding `origin`. */
    /* Of a picture that call's Lua made (litryn_publishing_pictures), which a graph read without
     * them has not met. */
    bool made;
    /* Where the page marks it when no text stands in its place (LANGUAGE "Problems and their
     * stand-ins"): `marked`, on the declared page whose tree owner is `mark_owner` (a left-out
     * object, as the graph knows it) or on page `mark_page` (once composition has ordered the
     * pages), its box `mark` (left, top, right, bottom, layout units; a point when left equals
     * right) in the paper coordinates of graph frame `mark_frame`, or of the page for SIZE_MAX. */
    bool marked;
    size_t mark_owner, mark_page, mark_frame;
    litryn_i64 mark[4];
    /* The number of what is told once in the document, at the first text that has it
     * (litryn_text_layout_stand_in.once); zero for a problem told for itself. */
    litryn_u64 once;
} litryn_publishing_problem;

/* Whether whoever lists the graph's problems tells this one: not one syntax names, nor a call not
 * run after its command met a limit. */
static inline bool litryn_publishing_problem_told(const litryn_publishing_problem *problem)
{
    return problem->hint != LITRYN_PUBLISHING_HINT_NONE &&
           problem->outcome != LITRYN_PUBLISHING_UNRUN;
}

/* Whether the graph left node `h` of `authored` out, itself or with what holds it: every reader of
 * the graph's own result with it passes over the node as if it were not written. No node of
 * another result is, a spelling's that Lua made among them, whatever its handle. */
bool litryn_publishing_omits(const litryn_publishing *, const litryn_authored_result *authored,
                             litryn_authored_handle h);
/* `base` to be read with more left out (litryn_publishing_hide). Everything else is `base`'s,
 * borrowed: `base` outlives it, and litryn_publishing_destroy frees only what is its own. */
litryn_result litryn_publishing_borrow(litryn_allocator, const litryn_publishing *base,
                                       litryn_publishing **out);
/* Node `node` left out of one so borrowed, with all it holds: an option outside text that
 * evaluation found in error and stands in for (LANGUAGE "Problems and their stand-ins"). *part:
 * some of it was left out already. */
litryn_result litryn_publishing_hide(litryn_publishing *, litryn_authored_handle node, bool *part);
/* The innermost option of a declaration holding `at` that the graph does not leave out yet, or null
 * when none does or a call in text holds `at` (litryn_publishing_call_in_text stands in there). */
litryn_result litryn_publishing_option_at(const litryn_publishing *,
                                          const litryn_authored_result *authored,
                                          litryn_authored_origin at, litryn_authored_handle *out);
/* The innermost call reached through a body (a text's, a header's or another option's text, or a
 * page tree's) holding `at`, or null: what stands in for an option or value of it in error that
 * evaluation finds. */
litryn_result litryn_publishing_call_in_text(const litryn_authored_result *authored,
                                             litryn_authored_origin at,
                                             litryn_authored_handle *out);
/* The innermost such call holding `call`, or null: what stands in when `call`'s bytes cannot
 * stand where it is written (a figure's picture). */
litryn_result litryn_publishing_call_around(const litryn_authored_result *authored,
                                            litryn_authored_handle call,
                                            litryn_authored_handle *out);

/* A warning's text from the problem catalogue, as litryn compile and the editor give it; NULL for
 * an unknown kind. */
const char *litryn_publishing_warning_message(litryn_publishing_warning_kind kind);
/* A `span: all` (LANGUAGE §4): every column of its frame, however many. */
#define LITRYN_PUBLISHING_SPAN_ALL UINT_MAX
/* The most columns, lanes or spanned columns a count holds (LANGUAGE §12 "Limits"): an unsigned
 * width, below LITRYN_PUBLISHING_SPAN_ALL. Each column must still be wide enough for its text. */
#define LITRYN_PUBLISHING_COLUMNS_MAX (UINT_MAX - 1u)

/* A hint's text from the problem catalogue, or NULL for NONE. */
const char *litryn_publishing_hint_message(litryn_publishing_hint);
/* The problem a lowering issue (litryn_authored_lowering_issue_code) is: an option given twice
 * or written first without its name has the code it has elsewhere. */
litryn_publishing_hint litryn_publishing_lowering_hint(litryn_u32 code);
/* The first lowering issue down the path of nodes holding issues from `h`: where it is and that
 * problem, both as they were when the path ends without one. */
litryn_result litryn_publishing_lowering_issue(const litryn_authored_result *,
                                               litryn_authored_handle h, litryn_authored_origin *at,
                                               litryn_publishing_hint *hint);

/* `corner:` (LANGUAGE §5, §12) on a rectangle, drawn or as a value, and on a frame: one
 * length for every corner, or a record of `top-left`, `top-right`, `bottom-right` and
 * `bottom-left` merging by part with the default, zero (square). Radii are absolute, zero or
 * more, in that order; each is limited where it is drawn to half the box's shorter side. `form`
 * is 0 when not written (the radii are then not read), 1 one length, 2 a record. */
typedef struct litryn_publishing_corner
{
    unsigned char form;
    unsigned char written; /* Bit k: corner k is written, every one by one length. */
    litryn_quantity_length radius[4];
} litryn_publishing_corner;

/* A box's stroke written by edge (LANGUAGE §5, §12): `(top:, right:, bottom:, left:)`, each
 * edge a line merged by part with the default line (1pt, solid, butt caps, mitred joins,
 * centred); an edge not written is not stroked. Edges are numbered clockwise from the top, as
 * the bits of `written` are. Each edge's `line` holds its paint (`painted` and `rgb`, false for
 * `none`) and its width, written or 1pt; the origins are a stroke's (litryn_publishing_graphic):
 * `value` the edge's line as written, `binding` the whole `top: ...`, and a record's parts. */
typedef struct litryn_publishing_stroke_edge
{
    litryn_line_value line;
    litryn_authored_origin value, binding;
    litryn_authored_origin bindings[LITRYN_LINE_PARTS], parts[LITRYN_LINE_PARTS];
    bool named;        /* The edge is a line's name. */
    size_t paint_name; /* Its paint written as a bare name, as litryn_publishing_graphic's. */
} litryn_publishing_stroke_edge;

typedef struct litryn_publishing_stroke_edges
{
    unsigned char written; /* Bit k: edge k (top, right, bottom, left) is written. */
    litryn_publishing_stroke_edge edge[4];
} litryn_publishing_stroke_edges;

/* A box's or shape's stroke as one layer of its merge (LANGUAGE "Records and lines"): one line for
 * the whole box (`edged` false: `line.line`, its parts' origins in `line`) or edges. */
typedef struct litryn_publishing_stroke_layer
{
    bool edged;
    litryn_publishing_stroke_edge line;
    litryn_publishing_stroke_edges edges;
} litryn_publishing_stroke_layer;

/* Leaves out of a style's line the parts its object doesn't take, `accepted` being those it does
 * (LANGUAGE §6): arrowheads are a line's and a path's, `position` anything's but a line's. */
void litryn_publishing_line_takes(litryn_line_value *line, unsigned accepted);

/* `over` laid on `under`, as a record merges by name with the one it overrides: a short form is
 * written out first, so a line for the whole box is that line on every edge when either is
 * edges; an edge or line `over` writes merges by part with `under`'s, and one it leaves out keeps
 * `under`'s. */
void litryn_publishing_stroke_over(litryn_publishing_stroke_layer *under,
                                   const litryn_publishing_stroke_layer *over);

typedef enum litryn_publishing_shape_kind
{
    LITRYN_PUBLISHING_SHAPE_RECTANGLE,
    LITRYN_PUBLISHING_SHAPE_ELLIPSE,
    LITRYN_PUBLISHING_SHAPE_PATH,
    LITRYN_PUBLISHING_SHAPE_COMBINE,
    LITRYN_PUBLISHING_SHAPE_USE /* An operand naming a declared outline, `\\lens(x:, y:)`. */
} litryn_publishing_shape_kind;

/* An outline (LANGUAGE §5): a geometry call written where a value is expected, which paints
 * nothing by itself. A `\\let` names one (`id`, at `id_origin`); a clip's call, a drawn boolean's
 * own outline and an operand of a boolean body have none. Each is in its own coordinates offset
 * by its x and y (zero unless written): a rectangle's or ellipse's box, a path's segments
 * (materialized with the offset added exactly), a boolean's result or a named outline's.
 * Non-zero fill. A boolean keeps its operands: its segments are derived on every build. Segments
 * index the view's path table. */
typedef struct litryn_publishing_shape
{
    const char *id;     /* Held in its graph's names, as every name of a record: "" unless a
                         * \\let names it. */
    const char *use_id; /* The outline a USE operand names. */
    litryn_publishing_shape_kind kind;
    litryn_path_combine_kind combine;
    size_t use;                    /* The outline a USE operand names, once resolved. */
    size_t parent;                 /* The COMBINE this is an operand of, or SIZE_MAX. */
    size_t written, written_count; /* A path's segments, as its body gives them. */
    size_t segments, segment_count;
    /* x, y, and a rectangle's or ellipse's width and height; a USE's or a boolean's x and y. */
    litryn_quantity_length lengths[4];
    litryn_publishing_corner corner; /* A rectangle's; none written for every other row. */
    /* use_origin: a USE operand's name, written as its command. */
    litryn_authored_origin whole, declaration, origins[4], id_origin, use_origin;
    /* A library's outline (`house.lens`): its segments are the library's resolved geometry,
     * copied, and its origins the \use's; no byte of the document declares it. */
    bool imported;
} litryn_publishing_shape;

/* Which pages a decoration paints on: a mask of six page classes, a paginate's first page or any
 * other, each with no side, a left side or a right side (bit (first ? 0 : 3) + side). */
typedef unsigned litryn_publishing_pages_on;
#define LITRYN_PUBLISHING_PAGES_ALL 0x3fu
#define LITRYN_PUBLISHING_PAGES_FIRST 0x07u
#define LITRYN_PUBLISHING_PAGES_REST 0x38u
#define LITRYN_PUBLISHING_PAGES_LEFT 0x12u
#define LITRYN_PUBLISHING_PAGES_RIGHT 0x24u

/* A page's side, with a binding (LANGUAGE §7); none without one. */
typedef enum litryn_publishing_side
{
    LITRYN_PUBLISHING_SIDE_NONE,
    LITRYN_PUBLISHING_SIDE_LEFT,
    LITRYN_PUBLISHING_SIDE_RIGHT
} litryn_publishing_side;

enum
{
    LITRYN_PUBLISHING_EDGE_COUNT = 6
};

/* One `margin:` record's edges, as written: top, right, bottom, left, inside, outside, with a bit
 * for each edge it names. inside and outside map to left or right by the page's side. */
typedef struct litryn_publishing_edges
{
    unsigned set;
    litryn_quantity_length v[LITRYN_PUBLISHING_EDGE_COUNT];
} litryn_publishing_edges;

/* An edge's name in such a record, and the edge a name is: LITRYN_PUBLISHING_EDGE_COUNT, none. */
const char *litryn_publishing_edge_name(unsigned edge);
unsigned litryn_publishing_edge_named(const char *name);

/* An object's text wrap (LANGUAGE §5, §12 "Wrap"): `kind` none, its box (`bounds`), the whole
 * width beside it (`jump`), the rest of the column (`jump-column`) or its outline (`outline`);
 * `gap` its `wrap-gap` as written (inside and outside resolved by the page's side); `side` which
 * side the text takes. W1 wraps a rectangle, ellipse or image written directly in a page's body. */
typedef enum litryn_publishing_wrap_kind
{
    LITRYN_PUBLISHING_WRAP_NONE,
    LITRYN_PUBLISHING_WRAP_BOUNDS,
    LITRYN_PUBLISHING_WRAP_JUMP,
    LITRYN_PUBLISHING_WRAP_JUMP_COLUMN,
    LITRYN_PUBLISHING_WRAP_OUTLINE /* Its drawn outline across each line's band. */
} litryn_publishing_wrap_kind;

typedef enum litryn_publishing_wrap_side
{
    LITRYN_PUBLISHING_WRAP_BOTH, /* Unwritten too: the box blocks only itself. */
    LITRYN_PUBLISHING_WRAP_LARGEST,
    LITRYN_PUBLISHING_WRAP_LEFT,
    LITRYN_PUBLISHING_WRAP_RIGHT,
    LITRYN_PUBLISHING_WRAP_TOWARDS_SPINE,
    LITRYN_PUBLISHING_WRAP_AWAY_FROM_SPINE,
    LITRYN_PUBLISHING_WRAP_SIDE_COUNT
} litryn_publishing_wrap_side;

/* The side a `wrap-side:` word names, LITRYN_PUBLISHING_WRAP_SIDE_COUNT for no such word. */
unsigned litryn_publishing_wrap_side_named(const char *word);

/* litryn_publishing_wrap's `styled`: the options the object's styles give it (LANGUAGE §6), under
 * its own where it writes them, so what an option is without being written has to be written. */
enum
{
    LITRYN_PUBLISHING_STYLED_WRAP = 1u,
    LITRYN_PUBLISHING_STYLED_WRAP_GAP = 2u,
    LITRYN_PUBLISHING_STYLED_WRAP_SIDE = 4u
};

typedef struct litryn_publishing_wrap
{
    unsigned char kind, side, styled;
    litryn_publishing_edges gap;
    /* `wrap:`'s value and binding, `wrap-gap:`'s and `wrap-side:`'s, as written; empty without. */
    litryn_authored_origin value, binding, gap_value, gap_binding, side_value, side_binding;
} litryn_publishing_wrap;

/* Kinds of wrap a reader can encounter. A present kind still needs the
 * column's exact placement. An absent kind has no records anywhere. */
typedef struct litryn_publishing_wrap_sources
{
    bool blocks;
    bool outlines;
} litryn_publishing_wrap_sources;

/* Whether two owners, origins, edges or wraps are the same, field by field: a record's padding is
 * never written, so its bytes may differ where every field is equal. */
static inline bool litryn_flow_owner_same(litryn_flow_owner a, litryn_flow_owner b)
{
    return a.domain == b.domain && a.occurrence == b.occurrence && a.construction == b.construction;
}

static inline bool litryn_publishing_edges_same(const litryn_publishing_edges *a,
                                                const litryn_publishing_edges *b)
{
    bool same = a->set == b->set;
    for (size_t i = 0; same && i < sizeof(a->v) / sizeof(*a->v); ++i)
    {
        same = litryn_quantity_length_same(a->v[i], b->v[i]);
    }
    return same;
}

static inline bool litryn_publishing_wrap_same(const litryn_publishing_wrap *a,
                                               const litryn_publishing_wrap *b)
{
    return a->kind == b->kind && a->side == b->side && a->styled == b->styled &&
           litryn_publishing_edges_same(&a->gap, &b->gap) &&
           litryn_authored_origin_same(a->value, b->value) &&
           litryn_authored_origin_same(a->binding, b->binding) &&
           litryn_authored_origin_same(a->gap_value, b->gap_value) &&
           litryn_authored_origin_same(a->gap_binding, b->gap_binding) &&
           litryn_authored_origin_same(a->side_value, b->side_value) &&
           litryn_authored_origin_same(a->side_binding, b->side_binding);
}

/* Page numbering (LANGUAGE §7, the counter options of §8): a style, or a format with text
 * only before the number, which is exactly a PDF page label. */
/* In the order of litryn_counter_style, whose text a page's number takes. */
typedef enum litryn_publishing_numbering_style
{
    LITRYN_PUBLISHING_NUMBERING_UNSET, /* Inherited: the paginate's, the document's, arabic. */
    LITRYN_PUBLISHING_NUMBERING_ARABIC,
    LITRYN_PUBLISHING_NUMBERING_ROMAN,
    LITRYN_PUBLISHING_NUMBERING_UPPER_ROMAN,
    LITRYN_PUBLISHING_NUMBERING_ALPHA,
    LITRYN_PUBLISHING_NUMBERING_UPPER_ALPHA,
    LITRYN_PUBLISHING_NUMBERING_SYMBOLS,
    LITRYN_PUBLISHING_NUMBERING_NONE, /* The page counts and shows no number. */
} litryn_publishing_numbering_style;

/* The largest `start:`, a page number's width. */
#define LITRYN_PUBLISHING_START_MAX UINT_MAX

typedef struct litryn_publishing_numbering
{
    unsigned char style; /* litryn_publishing_numbering_style. */
    bool format;         /* Written as a format string. */
    unsigned start;      /* `start:`, the count's value here; zero without one. */
    /* A format's text before the number, its `prefix_length` bytes held whole, however long, in
     * the graph's names; none (NULL or "") without a format. */
    const char *prefix;
    size_t prefix_length;
    litryn_authored_origin origin, start_origin; /* The written values, empty when absent. */
    litryn_authored_origin bindings[2]; /* The whole `numbering:` and `start:`, for removal. */
} litryn_publishing_numbering;

#define LITRYN_PUBLISHING_PAGE_OPENED 1u
#define LITRYN_PUBLISHING_PAGE_BLANK 2u

/* A paginate's occurrence a break decides, found by composition (litryn_publishing_page.opening):
 * flow `sequence`, its occurrence (one-based), and LITRYN_PUBLISHING_PAGE_OPENED or _BLANK. */
typedef struct litryn_publishing_page_mark
{
    unsigned sequence, occurrence, kind;
} litryn_publishing_page_mark;

/* Where layout set a use of an artwork holding a text frame written in text (LANGUAGE §3, §5),
 * found by composition: each painted copy of its object (a table's repeated row paints one more)
 * shows the artwork's text, which the graph then composes as that use's repeated text on that
 * page (litryn_publishing_instance.in_text). `placement` is the use (a `used` owner's), `page` the
 * page its line stands on (SIZE_MAX: its frame's, whichever that is), `frame` that line's frame,
 * after whose text its text paints, and `matrix` maps the artwork's coordinates to those of that
 * frame's parent, where the frame's own scope (if any) has closed: the object's place in its line,
 * turned with a turned cell. */
typedef struct litryn_publishing_text_place
{
    size_t placement, page, frame;
    litryn_affine matrix;
} litryn_publishing_text_place;

/* Whether two lists of `count` places are the same, field by field. */
bool litryn_publishing_text_places_equal(const litryn_publishing_text_place *a,
                                         const litryn_publishing_text_place *b, size_t count);

/* A place in the first frame for each use of an artwork holding text that is written in text,
 * before composition finds where they stand: their text is measured there. Appended to the caller's
 * vector of them. */
litryn_result litryn_publishing_text_places_assumed(const litryn_publishing *,
                                                    litryn_vector *places);

/* Where composition stood an object written in text whose text wrap (LANGUAGE "Text wrap") reaches
 * another text's column: its box (left, top, right, bottom) in the own coordinates of the frame it
 * stands in, the `link`th (from zero) of story `story`'s frames, on that frame's page, and its wrap
 * (kind, side and gap; `value` where it is written). The next composition stands it there: the text
 * of every frame on that page whose columns the box meets goes around it, its own too, as around a
 * page object's (litryn_publishing_wraps). `frame` and `page` are that frame's row and its page,
 * which a graph keeping the place finds: SIZE_MAX in a graph with too few pages to have it, or
 * where the page's side is another than `side`, and its own text then places it. */
typedef struct litryn_publishing_anchor_wrap
{
    size_t story, link, frame, page;
    int64_t box[4];
    litryn_publishing_wrap wrap;
    /* Its paragraph in its text and the byte it is written at there, from the paragraph's start;
     * the column of its frame it stands in and that page's side. */
    size_t paragraph, at, column;
    unsigned char side;
    /* How its text placed it, which that text's next composition keeps (litryn_paragraph_object):
     * the pile it stands in and how far that reaches with it, and the first paragraph of its keep
     * group with the region that was moved on to for it (zero: none). */
    unsigned pile;
    int64_t reach;
    size_t group, floor;
} litryn_publishing_anchor_wrap;

/* At most this many compositions settle the places of objects in text with a wrap: past them
 * the last is kept, with LITRYN_PUBLISHING_WARNING_WRAP_UNSETTLED at the first that moved. */
#define LITRYN_PUBLISHING_WRAP_PASSES 4u

/* A `header:` or `footer:` as written on one owner (LANGUAGE "Headers and footers"), for an editor:
 * by slot, the value itself when it is no record, then its keys `first`, `left`, `right` and
 * `rest`. Each slot's kind is a litryn_publishing_margin_kind; a text's origin is between its
 * braces. */
typedef enum litryn_publishing_margin_kind
{
    LITRYN_PUBLISHING_MARGIN_UNSET,
    LITRYN_PUBLISHING_MARGIN_NONE,
    LITRYN_PUBLISHING_MARGIN_TEXT,
    LITRYN_PUBLISHING_MARGIN_OTHER
} litryn_publishing_margin_kind;

#define LITRYN_PUBLISHING_MARGIN_SLOTS 5u

typedef struct litryn_publishing_margin_written
{
    litryn_authored_origin value; /* The whole value; empty when none is written. */
    unsigned char kinds[LITRYN_PUBLISHING_MARGIN_SLOTS];
    litryn_authored_origin texts[LITRYN_PUBLISHING_MARGIN_SLOTS];
    /* Each text's bytes, held in the graph; "" for another slot. A text holding a NUL is OTHER. */
    const char *spelled[LITRYN_PUBLISHING_MARGIN_SLOTS];
} litryn_publishing_margin_written;

/* One resolved sheet per written page or spread blank. All generated
 * occurrences of a flow on a given side share that side's sheet. */
typedef struct litryn_publishing_paper
{
    litryn_quantity_length width, height;
    /* Q31.32 inches. A consumer that only needs the trim need not realize the
     * surrounding media. Each status governs its own rounded values. */
    litryn_result trim_status, extent_status;
    int64_t trim_width, trim_height, bleed_units[4], media_units[4];
    /* Beyond its trim, top, right, bottom, left (LANGUAGE §7): its bleed (its own `bleed:`,
     * else its paginate's, else the document's, by edge, inside and outside by its side) and
     * the document's slug, both measured from the trim. */
    litryn_quantity_length bleed[4], slug[4];
    litryn_publishing_edges bleed_edges; /* Its own `bleed:` as written. */
    /* Its margins, top, right, bottom, left: its own `margin:`, else its paginate's for a page
     * written in one, else the language default (LANGUAGE §4 rule 6). */
    litryn_quantity_length margins[4];
    litryn_publishing_edges margin_edges; /* Its own `margin:` as written. */
    bool sided; /* In a bound document its bleed, slug and margins come with its side. */
} litryn_publishing_paper;

/* Each page definition is also a sample in physical order. Consecutive
 * samples with the same first page form one cycle, starting on either
 * side. Only the leading sample carries the bindings for the cycle. */
typedef struct litryn_publishing_page_binding
{
    size_t first_layer, layer_count;
    size_t first_instance, instance_count; /* The rows of the texts repeated on it. */
    size_t first_copy;                     /* On its first page. */
    size_t body_layer;
} litryn_publishing_page_binding;

/* Pages on which the same nodes stand, but for their side: `copies` texts are repeated on each
 * cycle of the sides. */
typedef struct litryn_publishing_layer_run
{
    size_t first, count, copies;
    litryn_publishing_page_binding binding[2];
} litryn_publishing_layer_run;

typedef struct litryn_publishing_page_run
{
    size_t first, count, period;
    unsigned occurrence;
    const struct litryn_publishing_page_text *text;
    litryn_publishing_layer_run layers;
    size_t further, further_count;
} litryn_publishing_page_run;

/* Pages in resolved page order. A generated page is occurrence N (1-based) of
 * flow `sequence`; its derived ID is @flow/N and it has no source record. */
typedef struct litryn_publishing_page
{
    const char *own_id; /* Written pages and spread blanks. */
    const litryn_publishing_paper *paper;
    /* Occurrences take the current flow's origin. Only other rows store one here. */
    litryn_authored_origin own_origin, declaration;
    litryn_authored_origin body_origin;        /* Its body, empty without braces. */
    litryn_authored_origin decorations_origin; /* Its `decorations:` value, empty without one. */
    litryn_authored_origin margin_text_origins[2];      /* Its `header:` and `footer:` likewise. */
    litryn_publishing_margin_written margin_written[2]; /* And as an editor shows them. */
    size_t sequence; /* SIZE_MAX for a declared page; otherwise flow index. */
    size_t owner;    /* The tree owner of a declared page, or of the page's flow. */
    /* A page written inside a paginate's text (LANGUAGE §4 rule 3): 1 + that flow's index,
     * else zero. It follows the occurrence on which its call, `declaration`, begins. */
    size_t inserted;
    unsigned char side; /* litryn_publishing_side, from its place in page order. */
    /* What a break made of it (LANGUAGE §4 rules 3 and 7, §7): LITRYN_PUBLISHING_PAGE_OPENED,
     * a paginate's page a `break-before:` page break opens, which takes `first:` decorations (a
     * `\\break` alone opens an ordinary page); or
     * LITRYN_PUBLISHING_PAGE_BLANK, the blank page a side break inserts (one of its paginate's
     * occurrences) or one inserted so that a root spread starts on a left page (no sequence, id
     * `@blankN`, the spread's first page's paper): it carries nothing, decorations included, and
     * nothing is written on it. Zero otherwise. Never source and never history. */
    unsigned char opening;
    /* The spread call a page starts, at the root or in a paginate's text (LANGUAGE §7), empty
     * otherwise. */
    litryn_authored_origin spread;
    /* A page of a spread: where its top-left stands from the spread's (the top-left of the box
     * around its pages), and its edges, bit k for top, right, bottom and left, that meet another
     * of its pages, where it has no bleed (§7: bleed only on the spread's outer edges). */
    bool in_spread;
    litryn_quantity_length spread_at[2];
    unsigned char spine;
    /* Such a page without decorations of its own paints its flow's (§4 rule 6: nearest wins):
     * that flow's tree owner, else SIZE_MAX. */
    size_t decorated;
    litryn_authored_handle call; /* Such a page's call, which its text skips; null otherwise. */
    litryn_publishing_numbering numbering; /* Its own `numbering:` and `start:`. */
    /* Its place in the count and its label: the numbering of its own, else its paginate's,
     * else the document's; the count goes on across producers until a `start:`. `label` is
     * NUL-terminated, held whole in the page range however long, and begins with the format's
     * `label_prefix` bytes of prefix. */
    unsigned char label_style;
    size_t label_prefix;
    litryn_publishing_page_run run; /* Read positions through page_at. */
} litryn_publishing_page;

/* The flow a page is of: the one that makes it, or in whose text it is written; SIZE_MAX for any
 * other designed page. */
static inline size_t litryn_publishing_page_flow(const litryn_publishing_page *p)
{
    return p->sequence != SIZE_MAX ? p->sequence : p->inserted ? p->inserted - 1 : SIZE_MAX;
}

/* Current position in physical page order. A definition can serve every
 * occurrence of one side in a range. Numbering and instance bases are local. */
typedef struct litryn_publishing_page_view
{
    const litryn_publishing_page *definition;
    const char *id, *label;
    unsigned number, occurrence;
    size_t first_layer, layer_count;
    /* The texts artworks repeat on it: their rows, and the first copy, which the others follow. */
    size_t first_instance, instance_count, first_copy;
    size_t body_layer; /* One plus the layer row for the flow's body. */
} litryn_publishing_page_view;

/* The same page's paper, side and source definition without binding its
 * numbering and layers. */
const litryn_publishing_page *litryn_publishing_page_definition_at(const litryn_publishing *,
                                                                   size_t index);
litryn_publishing_page_view litryn_publishing_page_at(const litryn_publishing *, size_t index);

typedef enum litryn_publishing_sequence_field
{
    LITRYN_PUBLISHING_SEQUENCE_WIDTH,
    LITRYN_PUBLISHING_SEQUENCE_HEIGHT,
    LITRYN_PUBLISHING_MARGIN_TOP,
    LITRYN_PUBLISHING_MARGIN_RIGHT,
    LITRYN_PUBLISHING_MARGIN_BOTTOM,
    LITRYN_PUBLISHING_MARGIN_LEFT,
    LITRYN_PUBLISHING_SEQUENCE_GUTTER,
    LITRYN_PUBLISHING_SEQUENCE_LENGTHS
} litryn_publishing_sequence_field;

/* One \paginate declaration, named `sequence` here because litryn_publishing_flow_*
 * is the pagination flow: paper, margins, columns and decorations for its own text.
 * It sits at its declaration position in page order and expands to `occurrences`
 * generated pages. */
typedef struct litryn_publishing_sequence
{
    const char *id;
    const char *story_id;
    litryn_quantity_length lengths[LITRYN_PUBLISHING_SEQUENCE_LENGTHS];
    /* Its generated pages' bleed, top, right, bottom, left, as on a right page (or with no
     * binding), and its own `bleed:` as written (LANGUAGE §7: Insets, merged by edge). */
    litryn_quantity_length bleed[4];
    litryn_publishing_edges bleed_edges;
    litryn_authored_origin bleed_origins[4]; /* Each edge's value in its own `bleed:`. */
    litryn_authored_handle decorations;      /* Its own `decorations:`, null without one. */
    litryn_authored_handle margin_texts[2];  /* Its own `header:` and `footer:` likewise. */
    litryn_publishing_margin_written margin_written[2]; /* As an editor shows them. */
    bool bleed_record;                                  /* Its `bleed:` is a record. */
    litryn_authored_origin bleed_origin;                /* Its `bleed:` value; empty without one. */
    /* Its margins on a left page (`lengths` holds them on a right page, or with no binding), and
     * its own `margin:` as written. */
    litryn_quantity_length margins_left[4];
    litryn_publishing_edges margin_edges;
    unsigned columns;
    bool column_balance; /* `column-balance: true` (LANGUAGE §5): its last page's columns. */
    /* `column-rule:` (LANGUAGE §5), a line in each gutter of each page's text area: one more
     * than its row in the view's frame_paints (a line's stroke), zero for none. */
    size_t rule_box;
    /* A margin edge's origin is its entry's value in a `margin:` record; empty when `margin:` is
     * one length (`margin_origin`, record false) or absent. */
    litryn_authored_origin whole, declaration, origins[LITRYN_PUBLISHING_SEQUENCE_LENGTHS],
        columns_origin, story_origin, decorations_origin, margin_origin, size_origin, size_binding,
        balance_origin, balance_binding;
    bool margin_record;
    unsigned text_layer; /* `layer:`: its text's document layer, else the default. */
    litryn_publishing_numbering numbering; /* Its pages' numbering; `start:` at its first page. */
    size_t position;                       /* Declared pages before it, in declaration order. */
    size_t story;                          /* The story this flow continues. */
    unsigned minimum;               /* One when the continuing story has no explicit frame. */
    unsigned occurrences;           /* Resolved count in this graph. */
    size_t first_page, first_frame; /* SIZE_MAX without occurrences. */
    size_t owner;                   /* The tree owner of the flow's ordered body. */
    /* Each range advances by one page per occurrence with the same break kind.
     * The first starts at first_page. Each following one has a boundary. */
    size_t first_boundary, boundary_count;
    unsigned char first_opening;
    /* Its part of the graph's insertions in source order, independent of placement. */
    size_t first_insertion, insertion_count;
} litryn_publishing_sequence;

typedef enum litryn_publishing_paragraph_field
{
    LITRYN_PUBLISHING_LEADING,
    LITRYN_PUBLISHING_SPACE_BEFORE,
    LITRYN_PUBLISHING_SPACE_AFTER,
    LITRYN_PUBLISHING_PARAGRAPH_LENGTHS,
    LITRYN_PUBLISHING_BREAK_BEFORE = LITRYN_PUBLISHING_PARAGRAPH_LENGTHS,
    LITRYN_PUBLISHING_KEEP_WITH_NEXT,
    LITRYN_PUBLISHING_ORPHANS,
    LITRYN_PUBLISHING_WIDOWS,
    LITRYN_PUBLISHING_START_INDENT,
    LITRYN_PUBLISHING_TAB_SIZE,
    LITRYN_PUBLISHING_TAB_STOPS,
    LITRYN_PUBLISHING_DROP_CAP,
    LITRYN_PUBLISHING_DROP_CAP_LETTERS,
    LITRYN_PUBLISHING_DROP_CAP_STYLE,
    LITRYN_PUBLISHING_FIRST_INDENT,
    LITRYN_PUBLISHING_END_INDENT,
    LITRYN_PUBLISHING_SPLIT,
    LITRYN_PUBLISHING_SPLIT_GUTTER,
    LITRYN_PUBLISHING_SPAN,
    LITRYN_PUBLISHING_FIRST_LINE_STYLE,
    LITRYN_PUBLISHING_BASELINE_GRID_ALIGN,
    LITRYN_PUBLISHING_MARKER,     /* A bulleted list item's marker (LANGUAGE §6 "Lists"). */
    LITRYN_PUBLISHING_MARKER_GAP, /* From a list item's marker to its text. */
    /* Hyphenation's word rules (LANGUAGE §6 "Hyphenation"), CSS's hyphenate-limit-chars,
     * -lines and -zone: see litryn_publishing_paragraph. */
    LITRYN_PUBLISHING_HYPHENATE_MIN_WORD,
    LITRYN_PUBLISHING_HYPHENATE_MIN_BEFORE,
    LITRYN_PUBLISHING_HYPHENATE_MIN_AFTER,
    LITRYN_PUBLISHING_HYPHENATE_LIMIT,
    LITRYN_PUBLISHING_HYPHENATE_CAPITALIZED,
    LITRYN_PUBLISHING_HYPHENATE_ZONE,
    LITRYN_PUBLISHING_KEEP_TOGETHER, /* Its lines in one column (LANGUAGE §6). */
    /* Whether the paragraph after its element takes its first indent (LANGUAGE §4). */
    LITRYN_PUBLISHING_INDENT_NEXT,
    LITRYN_PUBLISHING_BALANCE_LINES,    /* Its lines as even as its fewest lines allow. */
    LITRYN_PUBLISHING_HYPHENATE_ACROSS, /* An automatic hyphen ending a column or a page. */
    LITRYN_PUBLISHING_PARAGRAPH_FIELDS
} litryn_publishing_paragraph_field;

/* The paragraph properties of the element they are set on alone, by field: with the paragraph box,
 * which is no field, those that never inherit (LANGUAGE "The inheritance rule"). */
#define LITRYN_PUBLISHING_PARAGRAPH_OWN \
    ((1u << LITRYN_PUBLISHING_FIRST_LINE_STYLE) | (1u << LITRYN_PUBLISHING_MARKER) | \
     (1u << LITRYN_PUBLISHING_INDENT_NEXT))

/* Exact story paragraph defaults. A clear bit retains the native default.
 * Leading is a positive minimum line extent, never a font-metric clip. */
typedef struct litryn_publishing_paragraph
{
    litryn_quantity_length lengths[LITRYN_PUBLISHING_PARAGRAPH_LENGTHS];
    unsigned specified;
    /* 0 none, 1 column, 2 frame, 3 page, 4 left page, 5 right page, in thread order. */
    unsigned break_before;
    /* `keep-with-next: <lines>` (LANGUAGE §6): its last line stands in one region with the
     * next paragraph's first keep_with_next lines (all of them when it has fewer), any count; zero
     * keeps nothing. */
    unsigned keep_with_next;
    /* `keep-together` (LANGUAGE §6): its lines stand in one column, frame or page; one longer
     * than its column starts at a column's top and breaks there (InDesign's Keep Lines Together:
     * All Lines). */
    bool keep_together;
    /* `indent-next` (LANGUAGE §4): false where the paragraph directly after its element takes
     * no first indent of its own scope's inheriting. Its element's own: it never inherits, and
     * unset it is false for a heading, true for anything else. */
    bool indent_next;
    /* `balance-lines` (LANGUAGE §6): a ragged paragraph's lines, at the fewest it can have, as even
     * as they can be, its last line too (InDesign's Balance Ragged Lines, CSS text-wrap: balance).
     */
    bool balance_lines;
    /* `hyphenate-across` (LANGUAGE §6): 0 `true`, an automatic hyphen may end any line; 1 `false`,
     * none ends a column, frame or page; 2 `spread`, none ends the last page before a page turn.
     */
    unsigned char hyphenate_across;
    unsigned orphans, widows; /* 0/1 unrestricted; at most 8 physical lines per split segment. */
    litryn_quantity_length start_indent; /* Nonnegative; narrows the measure at the start edge. */
    /* Its first line's indent (LANGUAGE §4), signed, added to the start indent of that line
     * alone (negative: a hanging indent, never past the start edge); its end indent, nonnegative,
     * narrowing every line at the end edge. Absolute lengths. */
    litryn_quantity_length first_indent, end_indent;
    /* Tabs (LANGUAGE §4): its explicit stops, increasing from the line's content start, a list by
     * handle in the table of the record's owner, its graph (litryn_publishing_tab_lists) or
     * typography's store (litryn_typography_tab_lists); then every tab_size (zero: four spaces of
     * the tab's own font), an absolute length. */
    litryn_quantity_length tab_size;
    size_t tab_stops;
    /* Its drop cap (LANGUAGE §4): its first drop_cap_letters (1 to 8, default 1) grapheme
     * clusters set drop_cap lines deep (1 to 10; zero: none), in the style named drop_cap_style
     * (NULL for none; held in the names of the record's owner, its graph or typography's store,
     * so equal names are one pointer). cap_from_scope is typography's: how far past its block
     * scope's context the one that style gives the cap stands (litryn_typography_cap_context), zero
     * without one. Not a style field: it never inherits. */
    unsigned drop_cap, drop_cap_letters;
    const char *drop_cap_style;
    size_t cap_from_scope;
    /* Its lanes (`split`, LANGUAGE §4): split (2 or more; zero: none) lanes side by side in its
     * column, split_gutter apart, a nonnegative length or em (1 em of its own font size when
     * omitted). */
    unsigned split;
    /* The columns it spans (`span`, LANGUAGE §4): 2 or more, LITRYN_PUBLISHING_SPAN_ALL every
     * one of its frame's; zero: none. */
    unsigned span;
    litryn_quantity_length split_gutter;
    /* Its first line's style (LANGUAGE §4): the style named first_line_style (NULL for none)
     * sets the text of the paragraph's first line, as composition breaks it.
     * first_line_from_scope is typography's: how far past its block scope's context the one that
     * style gives the scope's text stands (each inline context inside the scope has its own,
     * litryn_typography_context.first_line), zero without one. Not a style field: it never
     * inherits. */
    const char *first_line_style;
    size_t first_line_from_scope;
    /* A list item's `marker:` (LANGUAGE §6), UTF-8 and NUL-terminated, for a bulleted list's
     * items only; it never inherits. `marker-gap:` a length of zero or more, absolute or in `em`
     * of the item's font size, from the marker's end to its item's text (0.5em unless set). */
    char marker[16];
    litryn_quantity_length marker_gap;
    /* Hyphenation's word rules (LANGUAGE §6), each where the paragraph hyphenates
     * automatically: a word of at least hyphenate_min_word letters (1 to 32) breaks, with at
     * least hyphenate_min_before letters before its hyphen and hyphenate_min_after after it (1 to
     * 16; the patterns' own minima unless set: en-us 2 and 3, da 2 and 2); at most hyphenate_limit
     * consecutive lines end in an automatic hyphen (0 to 16, zero for any); a word starting with
     * a capital breaks unless hyphenate_capitalized is false; and a line ends at an automatic
     * hyphen only where breaking before its word instead would leave more than hyphenate_zone
     * of its measure unfilled (a length of zero or more, an em of the paragraph's own font size,
     * which layout resolves; zero for none). Unset fields are zero;
     * hyphenate_capitals_whole is `hyphenate-capitalized: false`. */
    unsigned hyphenate_min_word, hyphenate_min_before, hyphenate_min_after, hyphenate_limit;
    litryn_quantity_length hyphenate_zone;
    /* Its paragraph box (LANGUAGE §6), resolved by typography for its block scope, the innermost
     * enclosing scope's that has one, or NULL. Paragraphs of equal boxes hold one record, which
     * the block they share holds (litryn_typography_paragraph_hold). Not a style field: it never
     * inherits. */
    const struct litryn_paragraph_box *box;
    bool hyphenate_capitals_whole;
    /* Its lines stand on the document's baseline grid (`baseline-grid-align`, LANGUAGE §4). */
    bool baseline_grid_align;
} litryn_publishing_paragraph;

/* A first line that hangs (a negative `first-indent`; LANGUAGE §4) against the start indent it
 * hangs into: past the start edge, or, where one of them is in em and the other is not, `by_size`:
 * past it if `sum` at the paragraph's font size is below zero. */
typedef struct litryn_publishing_hang
{
    bool past, by_size;
    litryn_quantity_length sum;
} litryn_publishing_hang;

litryn_result litryn_publishing_first_hangs(const litryn_publishing_paragraph *,
                                            litryn_publishing_hang *out);

/* Whether an element of `core` takes `indent-next` (LANGUAGE §4): a heading, \\block, \\quote,
 * \\list, \\figure, \\table, \\equation, \\verbatim or \\contents. */
static inline bool litryn_publishing_indent_next_element(litryn_authored_core_form core)
{
    return core == LITRYN_AUTHORED_CORE_HEADING || core == LITRYN_AUTHORED_CORE_BLOCK ||
           core == LITRYN_AUTHORED_CORE_LIST || core == LITRYN_AUTHORED_CORE_FIGURE ||
           core == LITRYN_AUTHORED_CORE_TABLE || core == LITRYN_AUTHORED_CORE_EQUATION ||
           core == LITRYN_AUTHORED_CORE_LISTING || core == LITRYN_AUTHORED_CORE_CONTENTS;
}

/* A paragraph length nothing writes (no element, style or document), as layout gives it
 * (VALUE_MATRIX "paragraph"): leading 1.2em of the paragraph's own font size; space before 0pt, a
 * heading's 12pt; space after 6pt. False for a field without such a length; the one function
 * layout and the editor's presets read. */
bool litryn_publishing_paragraph_default(litryn_publishing_paragraph_field field,
                                         unsigned heading_level, litryn_quantity_length *out);

/* Copies each hyphenation word rule (LANGUAGE §6) whose bit `fields` holds from `from`. */
static inline void litryn_publishing_paragraph_hyphenation(litryn_publishing_paragraph *into,
                                                           const litryn_publishing_paragraph *from,
                                                           unsigned fields)
{
    if (fields & (1u << LITRYN_PUBLISHING_HYPHENATE_MIN_WORD))
    {
        into->hyphenate_min_word = from->hyphenate_min_word;
    }
    if (fields & (1u << LITRYN_PUBLISHING_HYPHENATE_MIN_BEFORE))
    {
        into->hyphenate_min_before = from->hyphenate_min_before;
    }
    if (fields & (1u << LITRYN_PUBLISHING_HYPHENATE_MIN_AFTER))
    {
        into->hyphenate_min_after = from->hyphenate_min_after;
    }
    if (fields & (1u << LITRYN_PUBLISHING_HYPHENATE_LIMIT))
    {
        into->hyphenate_limit = from->hyphenate_limit;
    }
    if (fields & (1u << LITRYN_PUBLISHING_HYPHENATE_CAPITALIZED))
    {
        into->hyphenate_capitals_whole = from->hyphenate_capitals_whole;
    }
    if (fields & (1u << LITRYN_PUBLISHING_HYPHENATE_ZONE))
    {
        into->hyphenate_zone = from->hyphenate_zone;
    }
    if (fields & (1u << LITRYN_PUBLISHING_HYPHENATE_ACROSS))
    {
        into->hyphenate_across = from->hyphenate_across;
    }
}

/* A paragraph's `tab-size` and `tab-stops` as each of its tabs carries them (LANGUAGE §4): its
 * size an exact absolute length, its stops' handle; nothing unless specified. */
static inline litryn_tab_held litryn_publishing_tab_stops(const litryn_publishing_paragraph *p)
{
    litryn_tab_held out = {0};
    if (p->specified & (1u << LITRYN_PUBLISHING_TAB_SIZE))
    {
        out.size_numerator = p->tab_size.absolute.numerator;
        out.size_denominator = p->tab_size.absolute.denominator;
    }
    if (p->specified & (1u << LITRYN_PUBLISHING_TAB_STOPS))
    {
        out.list = p->tab_stops;
    }
    return out;
}

/* The paragraph box's properties (LANGUAGE §6), in the registry's order
 * (litryn_property_name(LITRYN_PROPERTY_BOX, k)). */
typedef enum litryn_publishing_box_property
{
    LITRYN_PUBLISHING_BOX_FILL,
    LITRYN_PUBLISHING_BOX_STROKE,
    LITRYN_PUBLISHING_BOX_CORNER,
    LITRYN_PUBLISHING_BOX_INSET,
    LITRYN_PUBLISHING_BOX_WIDTH,
    LITRYN_PUBLISHING_BOX_PROPERTIES
} litryn_publishing_box_property;

/* The parts of a footnote area's look (LANGUAGE "Notes") one level writes: its owner's or
 * \\document's `footnote-rule:` (`none`, or a record of the rule's `paint`, `width`, `length` and
 * `gap`) and `footnote-space:`. */
enum
{
    LITRYN_PUBLISHING_NOTE_RULE = 1u << 0, /* `footnote-rule:` written; `unruled` for `none`. */
    LITRYN_PUBLISHING_NOTE_PAINT = 1u << 1,
    LITRYN_PUBLISHING_NOTE_WIDTH = 1u << 2,
    LITRYN_PUBLISHING_NOTE_LENGTH = 1u << 3,
    LITRYN_PUBLISHING_NOTE_GAP = 1u << 4,
    LITRYN_PUBLISHING_NOTE_SPACE = 1u << 5
};

/* A footnote area's look: the rule over each column's notes, `gap` above the first, `length`
 * long (the column's measure with `column`), and the `space` between the text and the area. A
 * text's is its owner's over the document's over the defaults (a black 0.5pt rule 30mm long, 4pt
 * above the notes, 8pt below the text), every part set; one level's holds what it wrote (`set`).
 * The lengths are absolute. */
typedef struct litryn_publishing_note_area
{
    unsigned set;
    bool unruled, column;
    litryn_u32 rgb;
    litryn_ink ink;
    litryn_quantity_length width, length, gap, space;
} litryn_publishing_note_area;

/* Whether repeated text is a page's header or footer (LANGUAGE "Headers and footers"). */
typedef enum litryn_publishing_margin_text
{
    LITRYN_PUBLISHING_NO_MARGIN_TEXT,
    LITRYN_PUBLISHING_HEADER_TEXT,
    LITRYN_PUBLISHING_FOOTER_TEXT
} litryn_publishing_margin_text;

/* A thread's column measures. Counts include repeated occurrences. Comparison
 * uses exact widths and gutters, narrowest the placed measure in layout units.
 * An unplaced story has no regions and no minimum. */
typedef struct litryn_publishing_thread_columns
{
    size_t regions;
    size_t first_baseline; /* First frame with a written baseline, else SIZE_MAX. */
    unsigned minimum;
    int64_t narrowest;
    bool balanced;
    bool shaped;          /* At least one shaped or path frame. */
    bool unequal;         /* A split needs equal widths. */
    bool uneven_span;     /* A span also needs equal column counts and gutters. */
    litryn_result status; /* A refused geometry remains local to queries. */
} litryn_publishing_thread_columns;

/* Defaults supplied by a text owner, before the document's styles for that
 * kind of text. The owner's shape and page are not inputs to typography. */
typedef struct litryn_publishing_story_look
{
    const char *target;
    unsigned char size[2];
    unsigned char tab_stops;
    bool centered;
} litryn_publishing_story_look;

typedef struct litryn_publishing_story
{
    const char *id; /* The written text's name. Each placement has its own id. */
    litryn_authored_handle body;
    size_t sequence; /* Its \paginate's pages; SIZE_MAX for a \story. */
    /* A \story's `through: [frame, ...]`: the list value, and its handle while collecting. */
    litryn_authored_origin through;
    litryn_authored_handle route;
    bool paginated; /* The text of a \paginate, declared by it: never set in frames. */
    /* A frame's own text, `\frame(f, …){text}`: the id is `@f`, its one frame is f, and
     * it has no declaration of its own to take options, a list or more frames. */
    bool own;
    litryn_authored_origin whole, declaration;
    bool outside_reading_order; /* Includes unplaced text and non-printing layers. */
    bool repeated;              /* One set of counters for this text, shared by every copy. */
    size_t first_frame;         /* SIZE_MAX for an unplaced story, never discarded. */
    litryn_publishing_thread_columns
        own_columns;                       /* A single thread. Copies measure their own frame. */
    litryn_authored_handle composition;    /* Its own composition record, or null. */
    litryn_publishing_paragraph paragraph; /* The document style's, resolved nearest first. */
    /* The style its text starts in, its owner's `text-style:` (LANGUAGE §4, §6): `text_style`,
     * "" without one, its value `text_style_node` (null without one) and that value's spelling
     * and binding in the owner's argument list `owner_options`, which the editor's story style
     * control rewrites as the option `style_option` (a line's label has its line's `label-style`).
     * Its composition is a \block wrapping all of its text: `text_block` is that block, empty
     * without one, `text_options` and `text_body` its argument list and body, `wrapper_style` its
     * subject ("" without one), and its call (`text_wrapper`, null without one) holds the
     * composition the story's composition control writes among its options. */
    litryn_authored_origin text, text_block, text_options, text_body, owner_options,
        text_style_value, text_style_binding; /* `text` is the owner's own body, braces included. */
    const char *text_style, *style_option;
    const litryn_publishing_story_look *look; /* NULL without owner defaults. */
    const char *wrapper_style;
    litryn_authored_handle text_style_node;
    litryn_authored_handle text_wrapper;
    litryn_publishing_note_area notes; /* Its footnote area's look, resolved. */
} litryn_publishing_story;

/* Source-owned named presentation. Properties use the existing Style vocabulary;
 * the nearest declaration overrides its base, then local Style arguments win. */
typedef struct litryn_publishing_style
{
    const char *id, *base_id;
    size_t base;
    litryn_authored_origin name_origin; /* The direct name, empty for an unnamed style. */
    /* Other written symbols spelling this name, including possible matches outside a style
     * slot. Known only for a complete, static, single-source scan of a named style. */
    size_t name_references;
    bool references_known;
    litryn_authored_origin base_origin; /* `base:`'s value; empty in a library's style. */
    /* `for:` (LANGUAGE §6): the elements this style styles by default, `for_command` empty
     * without one, with the identifying options its selector names (level 0 and kind "" mean
     * unnamed); specificity is their count. A style with no name of its own has the id `#N`. */
    char for_command[16];
    const char *for_kind;
    unsigned for_level, specificity;
    litryn_semantic_numbering numbering;     /* `numbering:`, for the elements it applies to. */
    litryn_authored_origin numbering_origin; /* Its value as written; empty without one. */
    litryn_authored_origin reset_at_origin;  /* `reset-at:` as written; empty without one. */
    /* The whole bindings (`name: value`) of `numbering:`, `reset-at:`, `mark-style:`,
     * `label-style:` and `label-separator:`, for their removal; empty for one not written. */
    litryn_authored_origin counter_bindings[5];
    /* `mark-style:` (LANGUAGE §8): the style of a note's reference mark, "" without one. */
    const char *mark_style;
    litryn_authored_origin mark_style_origin;
    /* `label-style:` (LANGUAGE §8): the style of a numbered element's label, "" without one. */
    const char *label_style;
    litryn_authored_origin label_style_origin;
    /* `label-separator:` (LANGUAGE §8): the text between a caption's label and its text, held in
     * the graph's names; NULL without one, "" when it is written empty. */
    const char *label_separator;
    litryn_authored_origin label_separator_origin;
    litryn_authored_origin for_origin;
    /* A style a \use brought in, with the qualified id `house.body`. Its handles are null and
     * its origins are that \use: its values live in the library, and no planner edits it. */
    const litryn_library_style *library;
    /* Its declaration's call, whose own options an object style reads (LANGUAGE §6); null for
     * a library's. */
    litryn_authored_handle call;
    litryn_authored_handle properties;
    litryn_authored_handle composition;    /* Optional existing composition-schema overrides. */
    litryn_publishing_paragraph paragraph; /* Only this declaration's values. */
    litryn_authored_origin whole, declaration;
    /* Source-only mutation locations; detached reads never dereference authored handles. */
    litryn_authored_origin paragraph_record;
    litryn_authored_origin paragraph_values[LITRYN_PUBLISHING_PARAGRAPH_FIELDS],
        paragraph_bindings[LITRYN_PUBLISHING_PARAGRAPH_FIELDS];
    litryn_authored_origin property_record;
    litryn_authored_origin property_values[LITRYN_PRESENTATION_PROPERTY_COUNT];
    litryn_authored_origin property_bindings[LITRYN_PRESENTATION_PROPERTY_COUNT];
    /* A library's declaration keeps its specified bits too, never its source locations. */
    unsigned property_specified, property_strings;
    /* Its paragraph box (LANGUAGE §6): bit k of `box_specified` when property k is written,
     * with its binding and its value. Typography reads the values from the style's own options;
     * they never inherit. */
    litryn_authored_origin box_bindings[LITRYN_PUBLISHING_BOX_PROPERTIES],
        box_values[LITRYN_PUBLISHING_BOX_PROPERTIES];
    unsigned box_specified;
    /* Not only the text made from it follows it: a frame, a picture, a group, a drawn shape or an
     * artwork's use looked for an option of its own in it, which its place, its size or its paint
     * then follows, or an option naming it or a style built on it is left out, as one is where
     * they give nothing its element takes. */
    bool beyond_text;
    /* Its box's fill, stroke and corner as read where declared: one more than its row in the
     * view's frame_paints, zero without them. */
    size_t paint_box;
    /* A library's style: its other object properties as read where the library declares them,
     * one more than its row in the view's style_objects; zero without any, and for every style of
     * a document's own, whose objects read their style's options as written. */
    size_t object;
} litryn_publishing_style;

typedef enum litryn_publishing_frame_field
{
    LITRYN_PUBLISHING_X,
    LITRYN_PUBLISHING_Y,
    LITRYN_PUBLISHING_WIDTH,
    LITRYN_PUBLISHING_HEIGHT,
    LITRYN_PUBLISHING_INSET_TOP, /* The space inside its edges, in a box's order. */
    LITRYN_PUBLISHING_INSET_RIGHT,
    LITRYN_PUBLISHING_INSET_BOTTOM,
    LITRYN_PUBLISHING_INSET_LEFT,
    LITRYN_PUBLISHING_GUTTER
} litryn_publishing_frame_field;

enum
{
    LITRYN_PUBLISHING_FRAME_LENGTHS = LITRYN_PUBLISHING_GUTTER + 1
};

/* Which of its owner's pages a decoration paints on. */

/* `grow:` of an auto-size frame (LANGUAGE §5): which edge stays where `y` puts it. */
typedef enum litryn_publishing_grow
{
    LITRYN_PUBLISHING_GROW_NONE,
    LITRYN_PUBLISHING_GROW_DOWN, /* `y` is its top edge (the default). */
    LITRYN_PUBLISHING_GROW_UP    /* `y` is its bottom edge. */
} litryn_publishing_grow;

/* Auto-size (LANGUAGE §5): the sizes a rectangular frame omits, derived from its text and never
 * written to source. Each has an ordinal among the graph's, in source order
 * (litryn_publishing_occurrences.grown), and is its text's measured extent there once measured.
 * - Its `height`, of a frame that holds its own text or is its route's last: grow is
 *   litryn_publishing_grow, NONE with the height written, and with `up` its y (its top) is derived
 *   too; until grow_measured a provisional box its text cannot fill, which only sizing composes.
 *   written_y is `y` as written, the bottom edge with `up`; grow_value and grow_binding are
 *   `grow:`'s value and whole binding as written, else empty.
 * - Its `width`, of a frame that holds its own text (`wide`): its text's widest line, until
 *   width_measured the room there is for one.
 * A line's label has the size its text is set in too (`spaced`), text_size layout units at the
 * ordinal `size`, zero until measured: what it keeps off its line follows from it. */
typedef struct litryn_publishing_frame_fit
{
    unsigned char grow;
    bool grow_measured, wide, width_measured, spaced;
    size_t grown, widened, size;
    int64_t text_size;
    litryn_quantity_length written_y;
    litryn_authored_origin grow_value, grow_binding;
} litryn_publishing_frame_fit;

/* Whether a size it omits is provisional: its box is not where the frame stands. */
static inline bool litryn_publishing_fit_provisional(const litryn_publishing_frame_fit *f)
{
    return (f->grow && !f->grow_measured) || (f->wide && !f->width_measured);
}

/* An auto-size frame's provisional text area before its text is measured: its text composes as
 * in a column with no foot. Sizing doubles it while the text fills it and is still overset, up
 * to LITRYN_PUBLISHING_GROW_MOST. */
#define LITRYN_PUBLISHING_GROW_PROVISIONAL (INT64_C(64) << 32)
#define LITRYN_PUBLISHING_GROW_MOST (INT64_C(65536) << 32)

/* `area:` on a leaf (LANGUAGE §5): which box of its page gives its geometry. */
typedef enum litryn_publishing_area
{
    LITRYN_PUBLISHING_AREA_NONE,
    LITRYN_PUBLISHING_AREA_PAGE,
    LITRYN_PUBLISHING_AREA_BLEED,
    LITRYN_PUBLISHING_AREA_MARGINS,
    /* As wide as the margins leave, in the top margin from the trim down and in the bottom one
     * down to the trim, two thirds of it: a third of the margin stands between it and the text. */
    LITRYN_PUBLISHING_AREA_HEADER,
    LITRYN_PUBLISHING_AREA_FOOTER
} litryn_publishing_area;

/* Text on a path (LANGUAGE §5). `path-align`: the line of the text
 * that stands on the path, its anchor line: the baseline, the line's ascender line (its largest
 * face ascender at size above the baseline: the text hangs from the path), its descender line (the
 * text stands above it) or midway between them, truncated toward zero. */
typedef enum litryn_publishing_path_align
{
    LITRYN_PUBLISHING_PATH_BASELINE,
    LITRYN_PUBLISHING_PATH_CENTER,
    LITRYN_PUBLISHING_PATH_ASCENDER,
    LITRYN_PUBLISHING_PATH_DESCENDER
} litryn_publishing_path_align;

/* `path-effect`: how each cluster stands at its place, t the unit direction of the path there
 * (reversed on path-side: bottom), n = (-ty, tx) and s the sign of tx (1 at tx = 0), as the images
 * of its inline and block axes (litryn_glyph_turn): rainbow (t, n); skew (t, (0, s)), its
 * verticals vertical; ribbon ((s, 0), n), its horizontals horizontal; stair ((1, 0), (0, 1)),
 * upright; gravity a turn whose block axis is the unit vector g from the place to the middle of
 * the flattened path's extent (litryn_publishing_path.centre; litryn_path_unit), negated where g .
 * n, by truncated products, is negative, and its inline axis (gy, -gx): rainbow where the place is
 * the centre. */
typedef enum litryn_publishing_path_effect
{
    LITRYN_PUBLISHING_PATH_RAINBOW,
    LITRYN_PUBLISHING_PATH_SKEW,
    LITRYN_PUBLISHING_PATH_RIBBON,
    LITRYN_PUBLISHING_PATH_STAIR,
    LITRYN_PUBLISHING_PATH_GRAVITY
} litryn_publishing_path_effect;

/* `vertical-align` (LANGUAGE §5): where a frame's composed text stands in its box. CENTER and
 * BOTTOM move all of a frame's placed lines down by the least room its columns holding lines
 * leave, half of it rounded down or all of it; JUSTIFY spreads each column's room between its
 * lines' steps (litryn_publishing_flow_build). */
typedef enum litryn_publishing_vertical_align
{
    LITRYN_PUBLISHING_ALIGN_TOP,
    LITRYN_PUBLISHING_ALIGN_CENTER,
    LITRYN_PUBLISHING_ALIGN_BOTTOM,
    LITRYN_PUBLISHING_ALIGN_JUSTIFY
} litryn_publishing_vertical_align;

/* `first-baseline` (LANGUAGE §5): how far below a column's top its first line's baseline
 * stands. ASCENT is the line's own height above its baseline (its strut's or its faces' ascent,
 * the larger); CAP_HEIGHT and X_HEIGHT its paragraph's starting face's OS/2 cap height and
 * x-height at its size (0.7 em and 0.5 em without them); LEADING its paragraph's leading; LENGTH
 * the length written. Text layout's litryn_paragraph_flow.first_kinds take these values. */
typedef enum litryn_publishing_first_baseline
{
    LITRYN_PUBLISHING_BASELINE_ASCENT,
    LITRYN_PUBLISHING_BASELINE_CAP_HEIGHT,
    LITRYN_PUBLISHING_BASELINE_X_HEIGHT,
    LITRYN_PUBLISHING_BASELINE_LEADING,
    LITRYN_PUBLISHING_BASELINE_LENGTH
} litryn_publishing_first_baseline;

/* A frame definition contains geometry and source fields. Its own placement
 * fields describe written and artwork frames only. A body definition samples
 * one physical side. Read placement and paint through litryn_publishing_frame_at. */
typedef struct litryn_publishing_frame
{
    const char *own_id;
    const char *own_page_id;
    const char *story_id; /* The text written in it; "" for a frame that a story's list names. */
    size_t own_page, story, own_next;
    size_t instance;         /* Zero for a source frame; else one plus the repeated text's row. */
    size_t column_set;       /* Index of the graph's exact width and rounded edges. */
    size_t sequence;         /* Flow of a generated body frame or of a retained page. */
    unsigned own_occurrence; /* One-based retained/generated occurrence, zero otherwise. */
    unsigned columns;
    unsigned char area; /* litryn_publishing_area: its geometry is that box, not authored. */
    bool area_sided;    /* Which comes with its page's side. */
    bool generated;     /* Derived flow body frame: no source record. */
    /* `column-balance: true` (LANGUAGE §5): when it holds its text's last line, with nothing
     * overset, its columns are set to the least extent holding them. A generated frame takes its
     * paginate's. */
    bool column_balance;
    bool wrap_ignore; /* `wrap-ignore: true`: no wrap reaches its text (LANGUAGE §5). */
    litryn_authored_origin wrap_ignore_value, wrap_ignore_binding;
    /* `vertical-align` (LANGUAGE §5):
     * litryn_publishing_vertical_align, top when omitted, with its value and its whole binding
     * as written (else empty). Pagination moves the frame's placed lines; composition is
     * unchanged. */
    unsigned char vertical_align;
    litryn_authored_origin align_value, align_binding;
    /* `first-baseline` (LANGUAGE §5): litryn_publishing_first_baseline, ascent when omitted,
     * the length for LENGTH, its value and its whole binding as written (else empty). */
    unsigned char first_baseline;
    litryn_quantity_length first_baseline_length;
    litryn_authored_origin baseline_value, baseline_binding;
    litryn_publishing_frame_fit fit;
    unsigned own_paint; /* Position in its page's flattened tree; derived, never authored. */
    bool shaped;
    bool own_non_printing; /* On a non-printing document layer: its text lays out, never output. */
    size_t node;           /* Its tree node; SIZE_MAX for a generated frame. */
    /* Its own paint (LANGUAGE §5): one more than its row in the view's frame_paints, which a
     * copy of it shares; zero when it paints nothing of its own. */
    size_t paint_box;
    /* `column-rule:` (LANGUAGE §5): a line down the middle of each gutter between its
     * columns, from its inset box's top to its bottom, painted after its own paint and before
     * its text; one more than its row in frame_paints (a line's stroke), zero for none. A
     * generated frame takes its paginate's. */
    size_t own_rule_box;
    litryn_authored_origin rule_value; /* `column-rule:`'s value as written, else empty. */
    litryn_quantity_length lengths[LITRYN_PUBLISHING_FRAME_LENGTHS];
    litryn_authored_origin origins[LITRYN_PUBLISHING_FRAME_LENGTHS];
    litryn_authored_origin inset_value; /* Its own `inset:`, whole; none where a style's. */
    /* `shape:` (LANGUAGE §5), when `shaped`: its outline row; shape_id names a
     * declared one. x and y place the outline's own origin; width and height are its bounds' size
     * and shape_box those bounds from the origin (left, top, right, bottom), set when it resolves:
     * its box is the bounds where they stand. */
    size_t shape;
    const char *shape_id;
    int64_t shape_box[4]; /* Q31.32 inches. */
    litryn_authored_origin shape_origin, shape_binding;
    litryn_authored_origin size_bindings[2]; /* `width:` and `height:` as written, else empty. */
    /* `along:` (LANGUAGE §5), with `shaped`: its geometry in
     * `shape` and shape_origin, its box its bounds. Its text takes one line, along_end -
     * along_start wide, set along the path from along_start (path-side: top) or back from
     * along_end (bottom: path_bottom), distances along it, along_length its whole length, Q31.32
     * inches, set when it resolves. path_set says path-start and path-end are written, in
     * path_lengths, at path_origins. path_align is `path-align` (litryn_publishing_path_align),
     * path_effect `path-effect` (litryn_publishing_path_effect). */
    bool along, path_bottom;
    unsigned char path_align, path_effect;
    bool path_set[2];
    bool path_written; /* Some path option is written. */
    /* `path-side`, `path-align`, `path-effect`, `path-start` and `path-end` as written (each its
     * whole `name: value`), else empty. */
    litryn_authored_origin path_bindings[5];
    litryn_quantity_length path_lengths[2];
    litryn_authored_origin path_origins[2];
    int64_t along_start, along_end, along_length;
    /* Generated body frames take the current flow's origin. Other frames
     * store their own. `listed` is the frame's entry in its story's
     * `through:` list, empty when unlisted. */
    litryn_authored_origin own_origin, declaration, listed, columns_origin, balance_origin,
        balance_binding;
    litryn_authored_origin style_value; /* Its own `style:` as written, else empty. */
} litryn_publishing_frame;

/* One frame in the resolved thread. Read placement and paint from this
 * occurrence. The definition holds the source and geometry shared by all
 * uses of a side, or the individual written or artwork frame. */
typedef struct litryn_publishing_frame_view
{
    const litryn_publishing_frame *definition;
    const char *id; /* A copy's is what follows its page's in its story's id. */
    size_t page, story, next, rule_box;
    unsigned occurrence, paint;
    bool non_printing;
} litryn_publishing_frame_view;

/* Graph-owned definition, NULL out of range. */
litryn_publishing_frame_view litryn_publishing_frame_at(const litryn_publishing *, size_t index);

/* Resolve a location against the sequences of the same graph. This is
 * diagnostic provenance. Editing still requires an authored owner. */
static inline litryn_authored_origin
litryn_publishing_page_origin(const litryn_publishing_page *page,
                              const litryn_publishing_sequence *flows)
{
    return page->sequence == SIZE_MAX ? page->own_origin : flows[page->sequence].whole;
}

static inline litryn_authored_origin
litryn_publishing_frame_origin(const litryn_publishing_frame *frame,
                               const litryn_publishing_sequence *flows)
{
    return frame->generated ? flows[frame->sequence].whole : frame->own_origin;
}

typedef enum litryn_publishing_graphic_kind
{
    LITRYN_PUBLISHING_RECTANGLE,
    LITRYN_PUBLISHING_LINE,
    LITRYN_PUBLISHING_ELLIPSE,
    LITRYN_PUBLISHING_PATH
} litryn_publishing_graphic_kind;

/* What a drawn shape paints (LANGUAGE §5): a shape given neither a fill that paints nor a stroke
 * draws a 1pt black outline, a line's stroke is black unless written, and a shape whose fill and
 * stroke are both none paints nothing. */
enum
{
    LITRYN_PUBLISHING_FILLED = 1u,
    LITRYN_PUBLISHING_STROKED = 2u
};

/* The width of a stroke written without one (LANGUAGE §5): 1pt, 1/72 inch. */
#define LITRYN_PUBLISHING_STROKE_WIDTH_DENOMINATOR 72u

/* A drawn shape's or a frame paint's rare parts (LANGUAGE §5), which most graphics do not
 * write: each out of its litryn_publishing_graphic, a row of the graph's own (the view's
 * `gradients`, `line_parts` and `corner_parts`), the graphic holding one more than its row and
 * zero for the neutral part, all zero, which every graphic writing none shares. Where there is no
 * graph (typography's paragraph boxes and object-style paints, an edit's request) they are held
 * beside the graphic, as litryn_publishing_parts. */

/* Its gradients, count zero for none: `fill` its fill's, `rgb` its first stop, or a line's
 * stroke's; `stroke` a shape's or a frame's stroke's, `stroke_rgb` its first stop, spanning the
 * stroke's painted box, the outline's bounds grown by half its drawn width. */
typedef struct litryn_publishing_gradients
{
    litryn_gradient fill, stroke;
} litryn_publishing_gradients;

/* Its stroke's line (LANGUAGE §5) beyond its paint and width, which `rgb` or `stroke_rgb` and
 * lengths[4] hold: dash, cap, join, align and arrowheads, the default where not written. Then a
 * `stroke:` record's parts as written, in part order: each part's binding and its value; empty
 * where not written, and when the stroke is a paint or a line's name (`named`, which with the
 * graphic's `edges` says the edges' record is named with \\let). */
typedef struct litryn_publishing_line_part
{
    litryn_line_value line;
    litryn_authored_origin bindings[LITRYN_LINE_PARTS], parts[LITRYN_LINE_PARTS];
    bool named;
} litryn_publishing_line_part;

/* A line's end as `from:` and `to:` write it with a name (LANGUAGE §5 "Lines between objects"):
 * the object, empty for an end the line itself places, and `point`, zero for where the line meets
 * the object's edge on its way to its middle, else one more than that place of its box in
 * `content-align`'s order (top-left, top, ... bottom-right). */
typedef struct litryn_publishing_line_end
{
    const char *object;
    unsigned char point;
    litryn_authored_origin value; /* As written, empty with no object. */
} litryn_publishing_line_end;

/* Where a line's label stands (LANGUAGE "Labels on lines"): `at`, a length from the line's start,
 * or that `share` of the line, in the middle of its longest piece where neither is `written`; and
 * on which side of it, zero for the line's own choice, else a litryn_publishing_label_side. */
typedef enum litryn_publishing_label_side
{
    LITRYN_PUBLISHING_LABEL_TOP = 1,
    LITRYN_PUBLISHING_LABEL_BOTTOM,
    LITRYN_PUBLISHING_LABEL_LEFT,
    LITRYN_PUBLISHING_LABEL_RIGHT,
    LITRYN_PUBLISHING_LABEL_CENTER /* On the line, which stops on both sides of it. */
} litryn_publishing_label_side;

typedef struct litryn_publishing_label_place
{
    bool written, shared;
    litryn_quantity_length at;
    litryn_quantity_rational share;
    unsigned char side;
} litryn_publishing_label_place;

/* A line whose own lengths don't say how it goes: tied to an object at either end, its start
 * first, or with right angles (LANGUAGE "Lines with right angles"); and a line with a label, the
 * text frame after it among its tree's nodes. Its graphic's lengths, its segments where it turns or
 * stops for its label, and its label's place are found once everything else has its own
 * (litryn_publish_line_ends). */
typedef struct litryn_publishing_line_ends
{
    size_t graphic; /* As it was read, before pages repeat it. */
    litryn_publishing_line_end end[2];
    bool elbow;                             /* `route: elbow`: level and upright pieces only, */
    bool turned;                            /* the first turn `turn_at` from its start, */
    bool routed;                            /* (its styles give it a route) */
    litryn_quantity_length turn_at, corner; /* each turn rounded, zero for sharp ones. */
    bool labelled;
    litryn_publishing_label_place label;
} litryn_publishing_line_ends;

/* A rectangle's `corner:`, the whole value written (`value`, empty when not), and a record's
 * corners as written, top-left, top-right, bottom-right, bottom-left: each one's binding and its
 * value, empty where not written (and for a record named with \\let). */
typedef struct litryn_publishing_corner_part
{
    litryn_publishing_corner corner;
    litryn_authored_origin value, bindings[4], parts[4];
} litryn_publishing_corner_part;

/* A graphic's parts held beside it, where it has no graph's rows. */
typedef struct litryn_publishing_parts
{
    litryn_publishing_gradients gradients;
    litryn_publishing_line_part line;
    litryn_publishing_corner_part corner;
} litryn_publishing_parts;

/* A graphic's parts as one reads them: its rows, or the neutral parts, or those held beside it
 * (litryn_publishing_graphic_parts, litryn_publishing_parts_read). Never NULL. */
typedef struct litryn_publishing_part_view
{
    const litryn_publishing_gradients *gradients;
    const litryn_publishing_line_part *line;
    const litryn_publishing_corner_part *corner;
} litryn_publishing_part_view;

/* A drawn shape, in its parent's coordinates, not text-body relative: `\rectangle` and
 * `\ellipse` (the ellipse inscribed in that box) with x, y and a positive width and height,
 * `\line` from x, y by `to`, its end in its own coordinates (lengths 2 and 3, never both zero),
 * or between the objects its `ends` name,
 * `\path` drawing its own segments with their origin at x, y (lengths 2 and 3 zero), or an
 * outline drawn with its origin at x, y (kind RECTANGLE with `shape` set): a declared one written
 * as a command, `\lens(x:, y:, fill:)`, or a boolean, `\union(fill:){...}`. Coordinates may be
 * negative. `id` is empty for a shape that has none, and in an edit request the shape's key, its
 * id or `#N`, node N of the graph, or empty to create one. Shapes and source/derived text frames
 * share the 512-object ceiling. */
typedef struct litryn_publishing_graphic
{
    const char *id, *page_id;
    size_t page, sequence; /* sequence: flow of a retained occurrence. */
    unsigned occurrence;
    size_t node; /* Its tree node. */
    litryn_publishing_graphic_kind kind;
    unsigned char area;   /* litryn_publishing_area: its geometry is that box, not authored. */
    bool area_sided;      /* Which comes with its page's side. */
    unsigned char paints; /* LITRYN_PUBLISHING_FILLED and LITRYN_PUBLISHING_STROKED. */
    /* x, y; a box's width and height or a line's end; the stroke's width (1pt unless written). */
    litryn_quantity_length lengths[5];
    unsigned rgb[3];            /* The fill; a line's stroke. */
    bool rgb_written;           /* color_value writes `rgb` out, so another can take its place. */
    unsigned stroke_rgb[3];     /* A rectangle's or ellipse's stroke. */
    litryn_ink ink, stroke_ink; /* What rgb and stroke_rgb print as (LANGUAGE §5). */
    /* `overprint:` (LANGUAGE §5): LITRYN_PUBLISHING_FILLED for `fill` and
     * LITRYN_PUBLISHING_STROKED for `stroke`, both for `both`: which paints print over what is
     * under them rather than knocking it out; a line's stroke, and arrowheads, are its stroke. */
    unsigned char overprint;
    litryn_authored_origin overprint_value, overprint_binding; /* Empty when not written. */
    unsigned paint; /* Position in its page's flattened tree; derived, never authored. */
    /* Its text wrap (LANGUAGE §5): one more than its row in the view's `wraps`
     * (litryn_publishing_shape_wrap reads it); zero for none written. */
    size_t wrap;
    size_t shape; /* Its outline, or SIZE_MAX for a rectangle, ellipse, line or path. */
    /* A path's outline in the view's path table, materialized relative to x, y: subpaths that
     * each start with MOVE, any of them open; and a line's with a turn; empty for every other. */
    size_t segments, segment_count;
    /* origins: each length's value (a line's end's x and y; the stroke's `width:` part, if
     * written); name: a declared outline's name written as the command, which its rename
     * rewrites. */
    litryn_authored_origin whole, declaration, origins[5], name;
    /* The whole paint `rgb` holds, however written (`fill:`, or a line's `stroke:` paint), and the
     * whole `stroke:` value, a paint or a line record; empty when not written. */
    litryn_authored_origin color_value, stroke_value;
    /* Its rare parts (litryn_publishing_parts): one more than its row in the view's
     * `gradients`, `line_parts` and `corner_parts`, zero for the neutral part. */
    size_t gradients, line_part, corner_part;
    /* How it goes, of a line tied to objects or with right angles: one more than its row in the
     * view's `line_ends`, else zero. */
    size_t ends;
    /* Its fill and its stroke's paint when written as a bare name, for the editor's choices:
     * 0 not a name, 1 to LITRYN_COLOR_NAMES a built-in colour (litryn_color_release_at), then
     * shared value k. */
    size_t fill_name, stroke_name;
    /* A rectangle's or a frame's stroke written by edge: one more than its row in the view's
     * box_edges, which a copy shares; zero when the stroke is one line or not written. Then
     * `stroke_value` is the whole edge record, STROKED says some edge paints, and `line`,
     * `stroke_rgb` and lengths[4] are the default line's, never painted. */
    size_t edges;
    /* What a frame or a drawn shape takes from its object style (LANGUAGE §6), whose origins
     * are empty here: LITRYN_PUBLISHING_STYLED_FILL, _STROKE and _CORNER; and one more than
     * this paint's row as written there, in the publication's own styled paints, from which an
     * editor writes the object's own option (litryn_publishing_box_edit); zero for none. Where the
     * shape writes its own fill over a style's, LITRYN_PUBLISHING_COVERED_FILL marks
     * that removing it would bring the style's fill back. */
    unsigned char styled_options;
    /* Each part it takes from its object style, one bit each (LITRYN_PUBLISHING_STYLED_PART_*),
     * for an editor to show it as the style's: the parts its own options leave to the style. */
    unsigned short styled_parts;
    size_t styled;
} litryn_publishing_graphic;

enum
{
    LITRYN_PUBLISHING_STYLED_FILL = 1u,
    LITRYN_PUBLISHING_STYLED_STROKE = 2u,
    LITRYN_PUBLISHING_STYLED_CORNER = 4u,
    LITRYN_PUBLISHING_STYLED = 7u, /* The three. */
    LITRYN_PUBLISHING_COVERED_FILL = 8u
};

/* litryn_publishing_graphic's styled_parts: its fill; its stroke's paint and width written as one
 * line; edge k's paint (top, right, bottom, left) and its width; corner k's radius (top-left,
 * top-right, bottom-right, bottom-left). */
enum
{
    LITRYN_PUBLISHING_STYLED_PART_FILL = 1u,
    LITRYN_PUBLISHING_STYLED_PART_PAINT = 2u,
    LITRYN_PUBLISHING_STYLED_PART_WIDTH = 4u,
    LITRYN_PUBLISHING_STYLED_PART_EDGE_PAINT = 8u,   /* << k */
    LITRYN_PUBLISHING_STYLED_PART_EDGE_WIDTH = 128u, /* << k */
    LITRYN_PUBLISHING_STYLED_PART_CORNER = 2048u     /* << k */
};

/* How a group fits its children into its box (LANGUAGE §5). */
typedef enum litryn_publishing_image_fit
{
    LITRYN_PUBLISHING_FIT_NONE, /* Nothing is scaled. */
    LITRYN_PUBLISHING_FIT_CONTAIN,
    LITRYN_PUBLISHING_FIT_COVER,
    LITRYN_PUBLISHING_FIT_STRETCH /* Each axis scaled on its own. */
} litryn_publishing_image_fit;

enum
{
    LITRYN_PUBLISHING_IMAGE_WIDTH_SET = 1u,
    LITRYN_PUBLISHING_IMAGE_HEIGHT_SET = 2u
};

/* What an image's file is, told by its bytes. */
typedef enum litryn_publishing_file_format
{
    LITRYN_PUBLISHING_PNG,
    LITRYN_PUBLISHING_JPEG,
    LITRYN_PUBLISHING_PDF,
    LITRYN_PUBLISHING_SVG,
    LITRYN_PUBLISHING_TIFF
} litryn_publishing_file_format;

/* Placed art at its natural size, its file's pixels at their stored resolution, or scaled by at
 * most one of `width` and `height`, the other following the natural aspect. `lengths` hold what
 * is written (an instance override may replace a written one); the placed size is
 * litryn_publishing_image_size of the row and its file's resource row. Fitting, alignment and
 * clipping are its group's. A file's identity is the SHA-256 of its exact bytes, not a filename or
 * pixel hash. */
typedef struct litryn_publishing_image
{
    /* Its id, empty where it has none; in an edit request its key, the id or `#N`, node N of the
     * graph, or empty to create one. page_id, page and sequence as a graphic's. */
    const char *id, *page_id;
    size_t page, sequence;
    unsigned occurrence;
    size_t node;
    size_t resource; /* Its file's resource row. */
    unsigned char digest[32];
    litryn_quantity_length lengths[4]; /* x, y, and the width or height written. */
    unsigned specified;                /* LITRYN_PUBLISHING_IMAGE_*_SET: at most one. */
    unsigned paint;                    /* Position in its page's flattened tree. */
    size_t local;                      /* A copy's local override, or SIZE_MAX. */
    bool pinned;                       /* Its `sha256:` states the digest. */
    litryn_publishing_wrap wrap;       /* Its text wrap (LANGUAGE §5). */
    /* An edit request acquiring bytes: what they are, for the path they are given
     * (litryn_publishing_resource_path). */
    litryn_publishing_file_format format;
    /* `file` is the subject's String; `pin` and `pin_binding` its `sha256:`, or empty. */
    litryn_authored_origin whole, declaration, origins[4], bindings[4], file, pin, pin_binding;
    /* A page image's own alternative text, an offset in strings. An empty value marks
     * decoration. alt_binding distinguishes it from an unlabelled picture. */
    size_t alt;
    litryn_authored_origin alt_value, alt_binding;
} litryn_publishing_image;

typedef enum litryn_publishing_graphic_operation
{
    LITRYN_PUBLISHING_GRAPHIC_CREATE,
    LITRYN_PUBLISHING_GRAPHIC_UPDATE
} litryn_publishing_graphic_operation;

typedef struct litryn_publishing_graphic_plan
{
    litryn_source_edit edits[12];
    size_t count;
} litryn_publishing_graphic_plan;

/* One checked source transaction. UPDATE changes only different scalar values,
 * never serializes existing records; the kind is fixed. An existing drawn shape is its `#N`
 * (node N of this graph); CREATE takes an empty id and writes `\\rectangle` or `\\ellipse`
 * unpainted, drawn with its default outline, or a `\\line` with its black stroke at lengths[4]
 * when that is not 1pt, its `rgb` zero: a nonzero one refuses. A line's
 * lengths 2 and 3 are its `to:`, relative to x and y; its width, written nowhere, is added to its
 * stroke.
 * Drawn shapes never grant text authority.
 * Source/id/revision, references and combined object quota checked before output;
 * comments inside a replaced value refuse. Equal values are a no-op. Caller
 * insertion storage/output stay unchanged on failure; journal commits separately. */
litryn_result litryn_publishing_graphic_edit(const litryn_publishing *, const litryn_source *,
                                             litryn_source_id, litryn_u64 revision,
                                             litryn_publishing_graphic_operation,
                                             const litryn_publishing_graphic *request, char *bytes,
                                             size_t capacity, litryn_publishing_graphic_plan *,
                                             bool compact, litryn_form_given);

struct litryn_form_spot;

/* A drawn shape written into text at a spot (source_form.h), free beside its anchor line (`anchor:
 * free`, LANGUAGE "Anchored objects"): `\\rectangle` or `\\ellipse` unpainted, drawn with its
 * default outline, or a `\\line` with its black stroke at lengths[4], positive, written when not
 * 1pt, on one line; a nonzero `rgb` refuses. lengths[0] and [1] are the `x` and `y` of its top left
 * from its anchor line's column's left edge and top, of either sign, to the nearest ruler step
 * when drawn, else the nearest point. [2] and [3] are its width and height, positive, or a
 * line's run from the corner of that box it starts at, of either sign, not both zero, written as
 * given. A line running right of and below its start is written alone, its run its `to:`; any
 * other, which alone would have no size of its own (LANGUAGE "Anchored objects", 3310), is held in
 * a `\\group(anchor: free, x:, y:, width:, height:)` sized to it. A straight side holds half the
 * stroke each way, to whole steps when drawn. Its line is `{\\line(stroke:, x:, y:, to: (x:, y:))}`
 * from where it starts in the group, as edits/line_group.ts writes one. *start is the byte its call
 * starts at once the plan's edit is made. The request's id and page are not read. Source and
 * revision checked before output; caller storage unchanged on failure; journal commits separately.
 */
litryn_result litryn_publishing_free_graphic(const litryn_publishing *, const litryn_source *,
                                             litryn_source_id, litryn_u64 revision,
                                             const litryn_publishing_graphic *request,
                                             const struct litryn_form_spot *, char *bytes,
                                             size_t capacity, litryn_publishing_graphic_plan *,
                                             litryn_form_given, size_t *start);

/* A free object's grip (EDITOR_APP "Objects in text"). Zero moves the box.
 * Bits 0-1 hold the horizontal side, bits 2-3 the vertical (0 neither, 1
 * near, 2 far). Bit 4 fixes the center, bit 5 keeps the proportions or line
 * direction. A picture or use always keeps its proportions. The box holds
 * x, y, width, height in absolute lengths. A move reads only x and y.
 * On failure no value changes. */
typedef enum litryn_publishing_free_kind
{
    LITRYN_PUBLISHING_FREE_BOX,
    LITRYN_PUBLISHING_FREE_SCALE,
    LITRYN_PUBLISHING_FREE_LINE
} litryn_publishing_free_kind;

litryn_result litryn_publishing_free_drag(size_t grip, litryn_publishing_free_kind,
                                          const litryn_quantity_length delta[2],
                                          litryn_quantity_length box[4]);

/* The drawn rectangle, ellipse or line spelled at source byte `at`, standing free in text (`anchor:
 * free`), moved by `delta` or resized from `grip` (its width and height, which stay
 * positive, or a line's `to:`, whose ends stay apart): only those values are written. Its
 * `x` and `y` are typography's, not its drawing's: a move displaces `place`, their values, whose
 * value origins are `place_origins` (empty where unwritten: a new field is written).
 * INVALID_ARGUMENT where no such shape is spelled there or an origin lies outside it. Source and
 * revision checked before output; caller storage unchanged on failure; journal commits separately.
 */
litryn_result litryn_publishing_free_graphic_move(
    const litryn_publishing *, const litryn_source *, litryn_source_id, litryn_u64 revision,
    size_t at, const litryn_authored_origin place_origins[2], const litryn_quantity_length place[2],
    const litryn_quantity_length delta[2], size_t grip, char *bytes, size_t capacity,
    litryn_publishing_graphic_plan *, litryn_form_given);

/* One part of a drawn shape's stroke (LANGUAGE §5), `#N` as for litryn_publishing_graphic_edit:
 * `part` is its index among the line's parts, 1 width to 7 end (LITRYN_LINE_PARTS order), and
 * `value` its word: a width in points, `1.5` written `1.5pt`; a dash `solid`, `dashed`
 * (`[3pt, 2pt]`) or `dotted` (`[1pt, 1pt]`); a cap, join, alignment or arrowhead by name. The
 * part merges into the written `stroke:`: replaced where written, added to a record, a bare paint
 * becoming the record's paint, a line with none gaining `stroke: (part: value)`; a value that is
 * the default (1, solid, butt, miter, center, none) removes the part, a record left with only its
 * paint becomes that paint, and a line's record left empty is removed. A part the shape does not
 * take, a stroke that paints nothing on a shape other than a line, an alignment or arrowhead its
 * outline cannot draw and a comment in what changes are invalid; a line's name, or a part reading
 * a shared value, is the relationship's. Equal values are a no-op. */
litryn_result litryn_publishing_graphic_line(const litryn_publishing *, const litryn_source *,
                                             litryn_source_id, litryn_u64 revision,
                                             const char *graphic, unsigned part, const char *value,
                                             char *bytes, size_t capacity,
                                             litryn_publishing_graphic_plan *, bool compact);

/* The unit a person typed a length in, which the editor writes it in when exact; DERIVED for a
 * length the editor derives itself (written in points, else inches). */
typedef enum litryn_publishing_unit
{
    LITRYN_PUBLISHING_UNIT_DERIVED,
    LITRYN_PUBLISHING_UNIT_IN,
    LITRYN_PUBLISHING_UNIT_MM,
    LITRYN_PUBLISHING_UNIT_CM,
    LITRYN_PUBLISHING_UNIT_PT,
    LITRYN_PUBLISHING_UNIT_PC,
    LITRYN_PUBLISHING_UNIT_COUNT
} litryn_publishing_unit;

/* Whether `name` names a paint (LANGUAGE §5): `none`, a built-in colour, or a colour or gradient
 * declared with \\let. A refused paint by name that is none of these is
 * LITRYN_PUBLISHING_HINT_PAINT_NAME. */
bool litryn_publishing_paint_named(const litryn_publishing *, const char *name);

/* A paragraph's own box option (LANGUAGE §6) as it writes it: option 0 its fill, a paint by
 * name or `none`; 1 its corner and 2 its inset, in points or `0` (written `0pt`); 3 its
 * box-width, `column`, `text` or points. Each is written as typed, standing over what a style
 * gives; an empty value removes the paragraph's own option. *name is the option's; the spelling is
 * appended to `spelling`, nothing when it removes the option. */
#define LITRYN_PUBLISHING_BOX_OPTIONS 4u
litryn_result litryn_publishing_box_spelling(const litryn_publishing *, unsigned option,
                                             const char *value, const char **name,
                                             litryn_spelling *spelling);

/* A box's own paint and corners (LANGUAGE §5), one part at a time: `box` is a source frame's
 * id, a rectangle's `#N` for its corner and edges, or a rectangle's or an ellipse's `#N` for its
 * stroke's paint (field 1); with `field` 16 + f, `box` names a style (none of a
 * library's) and option f is its paragraph box's (LANGUAGE §6), the fields below plus 12, its
 * inset as one length in points, and 13, its box-width: `column`, `text` or a positive length in
 * points. `field` 0 is a frame's `fill:` and 1 its stroke's paint, each a colour declared with
 * \\let (or a gradient) or a built-in colour by name, or `none`; the paint merges into a written
 * stroke as the shape inspector's parts do (replaced, or added first in a record without one). 2
 * is a frame's stroke width in points, as litryn_publishing_graphic_line's part 1. 3 is
 * `corner:`, one radius in points written as a width is; a corner reading a shared value is the
 * relationship's. 4 + k is edge k's paint (top, right, bottom, left; a colour or `none`) and
 * 8 + k its width in points, on a frame or a rectangle (LANGUAGE §12): an edge record's edge
 * changes as a stroke does, and an edge not written is added; a stroke that is one line becomes
 * the record of its four edges, each that line as written and the chosen one changed; with no
 * stroke written, the stroke is the record of that edge. 33 + k is corner k's radius (37 + k a
 * style's). `none` and `0` are written as values (`0pt`), standing over what a style gives;
 * where the box takes a value from its object style, only the part changed is written, merging
 * by name with the style's (LANGUAGE "Records and lines"). An empty value takes the box's own part
 * away, its record with its last part, and refuses where the box does not write that part. A
 * stroke by edge refuses fields 1 and 2; corners and edges go together (an edge's line runs along
 * a rounded corner's arc). A comment in what changes refuses; an unchanged value is no edit. A
 * shape without a fill draws the default line where no stroke is written (LANGUAGE §5): its edges
 * are written from that line as `black`. */
litryn_result litryn_publishing_box_edit(const litryn_publishing *, const litryn_source *,
                                         litryn_source_id, litryn_u64 revision, const char *box,
                                         unsigned field, const char *value, char *bytes,
                                         size_t capacity, litryn_publishing_graphic_plan *,
                                         bool compact);

/* A paragraph's own box stroke (LANGUAGE §6): `scope` is the \\block, heading, item or caption
 * holding the paragraph, with an options list, and `style` the style it takes, or NULL. `field` is
 * litryn_publishing_box_edit's 1, 2 or 4 to 11 (the stroke's paint and width, an edge's paint and
 * width), its value as there, empty taking the scope's own part away. The stroke written on the
 * scope changes as a frame's does; over one
 * its style draws and the scope does not, the scope writes only the part changed, which merges by
 * name with the style's (LANGUAGE "Records and lines"). A library's style refuses, as does a
 * comment in what changes; an unchanged value is no edit. */
litryn_result litryn_publishing_scope_box_edit(const litryn_publishing *, const litryn_source *,
                                               litryn_source_id, litryn_u64 revision,
                                               litryn_authored_handle scope, const char *style,
                                               unsigned field, const char *value, char *bytes,
                                               size_t capacity, litryn_publishing_graphic_plan *,
                                               bool compact);

/* What the image tools ask. CREATE and UPDATE are litryn_publishing_image_edit's; FIT_ONCE, CROP
 * and FIT edit the image's group and are the tree actions of the same names. */
typedef enum litryn_publishing_image_operation
{
    LITRYN_PUBLISHING_IMAGE_CREATE,
    LITRYN_PUBLISHING_IMAGE_UPDATE,
    LITRYN_PUBLISHING_IMAGE_FIT_ONCE,
    LITRYN_PUBLISHING_IMAGE_CROP,
    LITRYN_PUBLISHING_IMAGE_FIT,
    LITRYN_PUBLISHING_IMAGE_INSERT /* At a text selection, by the live session. */
} litryn_publishing_image_operation;

/* The project path the editor gives an image it acquires: stable for its bytes, `.png`, `.jpg`,
 * `.pdf`, `.svg` or `.tif` by its format, `images/` and all 64 hexadecimal digits before it. Room
 * for it, NUL included, is LITRYN_PUBLISHING_RESOURCE_PATH_SIZE: the size of that one spelling,
 * no bound on any other path. */
#define LITRYN_PUBLISHING_RESOURCE_PATH_SIZE 76
void litryn_publishing_resource_path(const unsigned char digest[32],
                                     litryn_publishing_file_format format, char *out, size_t size);

/* The path this document already gives the requested bytes, borrowed from the graph, or
 * a new file's path, returned in acquired (empty when the path is already known). */
const char *litryn_publishing_image_path(const litryn_publishing *, const litryn_publishing_image *,
                                         char acquired[LITRYN_PUBLISHING_RESOURCE_PATH_SIZE]);

typedef struct litryn_publishing_image_plan
{
    litryn_source_edit edits[14]; /* Placement values, file and pin, or a relocation. */
    size_t count;
    /* The path to supply with the requested bytes. Empty when reusing an authored file. */
    char acquired[LITRYN_PUBLISHING_RESOURCE_PATH_SIZE];
} litryn_publishing_image_plan;

/* Where the image tools act on an image. `parent` is the group holding it as its only child, or
 * SIZE_MAX; its box and fit are what Fit once and FIT read. `group` is that group when its own
 * transform is at most a translation and its clip none or `bounds`: a crop or fit edits it;
 * otherwise SIZE_MAX, and they wrap the image in a new group. Crop space is `group`'s own
 * coordinates, where its box is (0, 0, width, height), or else the image's parent's. `window` is
 * the group's box there (the image's rectangle when it has none, or when it is wrapped) and
 * `placed` the image's rectangle there, through the group's fit, exactly. */
typedef struct litryn_publishing_image_frame
{
    size_t parent, group;
    litryn_quantity_length window[4], placed[4];
} litryn_publishing_image_frame;

litryn_result litryn_publishing_image_frame_get(const litryn_publishing *, size_t image,
                                                litryn_publishing_image_frame *);

/* Exact source-only image record mutation, CREATE or UPDATE, with the same byte/output atomicity
 * and revision/ID/quota rules as graphic_edit. UPDATE preserves identity, unrelated fields and
 * trivia; equal semantics are a no-op. The request's x, y, and at most one of width and height
 * (neither: the natural size) are the whole placement. No resource acquisition or evaluation
 * occurs here. The committing owner must resolve the requested digest. Missing resources never
 * grant permission to synthesize or silently omit paint. */
litryn_result litryn_publishing_image_edit(const litryn_publishing *, const litryn_source *,
                                           litryn_source_id, litryn_u64 revision,
                                           litryn_publishing_image_operation,
                                           const litryn_publishing_image *request, char *bytes,
                                           size_t capacity, litryn_publishing_image_plan *,
                                           bool compact, litryn_form_given);

/* A picture placed into text at a spot, free beside its anchor line as
 * litryn_publishing_free_graphic writes a shape, through the same one insertion:
 * `\\image("file", anchor: free, x: …, y: …)` and the width or height the request specifies (at
 * most one; neither, its natural size), on one line. Its file is the one a CREATE of
 * litryn_publishing_image_edit names for those bytes, the plan's `acquired` holding the path the
 * editor gives them when the document names none. lengths[0] and [1] are its `x` and `y`, and
 * *start its place, as a shape's there. The request's id and page are not read. Source and revision
 * checked before output; caller storage unchanged on failure; journal commits separately. */
litryn_result litryn_publishing_free_image(const litryn_publishing *, const litryn_source *,
                                           litryn_source_id, litryn_u64 revision,
                                           const litryn_publishing_image *request,
                                           const struct litryn_form_spot *, char *bytes,
                                           size_t capacity, litryn_publishing_image_plan *,
                                           litryn_form_given, size_t *start);

/* Placement of repeated text. A copy's geometry and overrides give no editing authority. */

/* An artwork frame's `shape:` or `along:` (LANGUAGE §5), each field as the frame's of
 * the same name (litryn_publishing_frame), resolved once for the artwork or the instance drawing
 * it with a use's inputs, and given to each of its frames' repeated text. */
typedef struct litryn_publishing_outline_fields
{
    bool shaped, along, path_bottom, path_written;
    size_t shape;
    const char *shape_id;
    int64_t shape_box[4];
    litryn_authored_origin shape_origin, shape_binding;
    unsigned char path_align, path_effect;
    litryn_authored_origin path_bindings[5];
    bool path_set[2];
    litryn_quantity_length path_lengths[2];
    litryn_authored_origin path_origins[2];
    int64_t along_start, along_end, along_length;
} litryn_publishing_outline_fields;

typedef struct litryn_publishing_furniture
{
    const char *id;
    size_t story;                      /* The written text, even when no page shows it. */
    litryn_quantity_length lengths[4]; /* x, y, width, height; one column. */
    litryn_authored_origin values[4];  /* x/y/width/height local values for checked overrides. */
    litryn_quantity_length insets[4];  /* Its `inset:`, in a box's order from the top. */
    litryn_authored_origin inset_values[4], inset_value; /* As a frame's: its edges, and whole. */
    size_t node;               /* Its text node in the artwork: its groups wrap it. */
    unsigned char area;        /* litryn_publishing_area: each decoration's page gives its box. */
    unsigned char margin_text; /* A litryn_publishing_margin_text: a header's or footer's. */
    unsigned char vertical_align; /* Its `vertical-align:`, as a frame's, with its value. */
    litryn_authored_origin align_value;
    size_t paint_box; /* Its own paint, as a frame's. */
    /* Its shape or path, when outline.shaped: its width and height are then its bounds' size. */
    litryn_publishing_outline_fields outline;
    litryn_publishing_frame_fit fit; /* The sizes it omits, as a frame's. */
} litryn_publishing_furniture;

/* A text that an artwork repeats, by a use or a decoration, on pages alike: one row stands for its
 * copies on all of them. The placement owns its frame and id suffix. The
 * story is the same definition on every page, even across uses with different inputs. */
typedef struct litryn_publishing_instance
{
    size_t page, item;
    const char *suffix; /* Local to the page, including a use's ordinal. */
    size_t placement;   /* The artwork use or decoration it repeats text for. */
    litryn_publishing_furniture resolved;
    litryn_publishing_thread_columns columns; /* This placement's measure. */
    /* A use written in text (litryn_publishing_text_place): `host` is the frame its line stands
     * in, after whose text this text paints, and `matrix` maps the artwork's coordinates to the
     * host's parent's. Its frame has no node and no wrap reaches it. */
    bool in_text;
    size_t host;
    litryn_affine matrix;
} litryn_publishing_instance;

/* The copies of repeated texts on pages alike, `count` from number `copy` on, page by page from
 * page `page`: each `period` pages hold one of each of the `instances` rows from `instance` on. */
typedef struct litryn_publishing_copy_run
{
    size_t copy, count;
    size_t page, period;
    size_t instance, instances;
} litryn_publishing_copy_run;

/* Arrays borrow the model until destroy; body handles additionally require the
 * ORIGINAL authored snapshot. Detached getters never read Source. Mutation plans
 * require the original live Source, while all inputs are serialized by its owner. */
/* One value a \\let binding declares: a name, the exact value its expression resolved to, and where
 * it is spelled. A library's arrive qualified and resolved, with origins at the \\use. Em and
 * percent travel unresolved: the field that reads the value is their basis. */
typedef enum litryn_publishing_value_kind
{
    LITRYN_PUBLISHING_VALUE_QUANTITY,
    LITRYN_PUBLISHING_VALUE_COLOR,
    LITRYN_PUBLISHING_VALUE_GRADIENT,
    LITRYN_PUBLISHING_VALUE_OUTLINE,
    LITRYN_PUBLISHING_VALUE_LINE,
    LITRYN_PUBLISHING_VALUE_STRING,
    LITRYN_PUBLISHING_VALUE_RECORD,
    LITRYN_PUBLISHING_VALUE_LIST
} litryn_publishing_value_kind;

typedef struct litryn_publishing_value
{
    const char *id;
    litryn_quantity value;
    bool contextual;
    /* What it is (LANGUAGE §5, §12): a quantity, `value`; a colour, `rgb` its sRGB 0xRRGGBB;
     * a gradient, `gradient`; an outline, its row `shape`; a line, `line`, a record whose
     * first part is a line's, its paint resolved and its parts as written; a string, `string`
     * decoded; or any other record or a list, as written, its fields also among the view's
     * `fields` as `name.field`. */
    litryn_publishing_value_kind kind;
    size_t shape;
    litryn_line_value line;
    litryn_u32 rgb;
    litryn_ink ink; /* A colour's print value; its spot ink is one of the view's spots. */
    char spot_name[LITRYN_INK_NAME_BYTES]; /* A spot colour's ink's name; empty for others. */
    litryn_gradient gradient;
    litryn_authored_handle expression; /* Null for a library's. */
    litryn_authored_origin spelled;    /* Its expression's bytes; empty for a library's. */
    char text[128]; /* Those bytes for an editing control; empty when they do not fit. */
    size_t string;  /* A string value's decoded UTF-8, at this offset in the view's `strings`. */
    /* A record's field (the view's `fields`): the record among the values, whose read it is. */
    size_t record;
    litryn_authored_origin whole, declaration;
    unsigned state; /* During collection: unvisited, visiting or resolved. */
    bool fielded;   /* During collection: a record whose fields are among the values. */
    bool lua;       /* Resolving it read a Lua-valued call (LANGUAGE §9). */
} litryn_publishing_value;

/* One name read as a value, at its own bytes: the dependency graph's edges, in authored order. A
 * Symbol that merely shares a value's name counts too, which can only recompute more. */
typedef struct litryn_publishing_value_use
{
    size_t value;
    litryn_authored_origin origin;
} litryn_publishing_value_use;

/* A Lua-valued call of a number, length, percentage or angle read after the graph, in Content or a
 * style (LANGUAGE §9 "Results"): the graph runs it with the rest and keeps its value, by the
 * call's bytes, for the names typography and evaluation read; `contextual` when the value takes
 * its context's em or basis. */
typedef struct litryn_publishing_lua_reading
{
    litryn_authored_origin call;
    litryn_quantity value;
    bool contextual;
} litryn_publishing_lua_reading;

/* What a graph was made from besides its source: the bytes of the project's files, told apart by
 * their bank's generation (litryn_library_bank_generation, zero without a bank), and whether it
 * declares Lua that something stands in for until it is trusted (LANGUAGE §9 "Trust"). In two
 * graphs made from the same, what the same root declarations give is the same: a value, an
 * option's reading, a picture's natural size, what a text's calls list. */
typedef struct litryn_publishing_outside
{
    litryn_u64 files;
    bool lua_stands_in;
} litryn_publishing_outside;

/* A field whose expression reads a value: a relationship no planner overwrites quietly. `value`
 * is what the whole expression resolved to, which is what Use fixed value writes. */
typedef struct litryn_publishing_value_binding
{
    litryn_authored_origin origin; /* The field's whole expression. */
    litryn_quantity value;
    size_t first_value; /* The first value it reads; SIZE_MAX when it reads only calls. */
    char field[32];     /* The field's own name, as written beside the expression; or empty. */
    const char *owner;  /* The object holding it; or empty. */
} litryn_publishing_value_binding;

/* One file the document's images name, `\\image("images/river.png")`, a JPEG or a PDF's page,
 * once however many name it: `path` locates the bytes and `digest` is what the path held at this
 * build. `pinned` when an image naming it gives `sha256:`, which every other bytes at the path
 * refuse. A PDF has one row for each page and box its images show. A figure's picture names its
 * row by path (a PDF's first page and crop box). */
typedef struct litryn_publishing_resource
{
    const char *path; /* Held by the graph, whole. */
    bool pinned;
    unsigned char digest[32];
    /* Its pixels as shown, and pixels per inch on each axis, exactly: a PNG's pHYs in metres times
     * 0.0254; a JPEG's JFIF density, else its EXIF resolution, else its XMP resolution, per inch,
     * or per centimetre times 2.54; 72 where none is stated. An orientation of 5 to 8 swaps the
     * axes of both. `natural` is pixels / ppi, in inches. A PDF has no pixels: 72 per inch, and
     * `natural` its page's box as shown, in points over 72. */
    uint32_t pixels[2];
    litryn_quantity_rational ppi[2];
    litryn_quantity_length natural[2];
    /* A PDF's page (from 1; 0 for a PNG or JPEG) and box (pdf.h's litryn_pdf_box: crop, art,
     * trim, bleed, media), from the image's `pdf-page:` and `pdf-box:`. */
    unsigned pdf_page, pdf_box;
    /* A PNG whose samples can be transparent: an alpha channel or a tRNS chunk. */
    bool transparent;
    /* Its alpha outline when transparent, as its host supplied it to the bank (litryn_library_
     * bank_supply_outline): the view's outline_spans from here, two per row of `pixels[1]` as
     * shown, the first column whose alpha is not zero and one past the last, both zero for a
     * clear row; `wrap: outline` reads it, never pixels. SIZE_MAX when none was supplied. */
    size_t outline_first;
} litryn_publishing_resource;

/* A PNG's or JPEG's size from its header, or a PDF's page `out->pdf_page` (1 when 0) with its box
 * `out->pdf_box`: `pixels`, `ppi` and `natural` of a resource row. Bytes whose header does not
 * read, that the JPEG profile or the PDF reader refuses, are INVALID_ARGUMENT, a size no quantity
 * holds LIMIT; *out's other fields are unchanged. A PDF is read through `allocator`. */
/* The problem a JPEG's or PNG's refusal is (jpeg.h, png_header.h), NONE for ADMITTED: a JPEG's
 * MALFORMED is the header's (3064) where the header refused it, else damaged data (3216). The graph
 * maps its header readers' refusals so, and a decoder's refusals map the same way, so a file
 * refused while decoding is reported with the problem the graph would give. */
litryn_publishing_hint litryn_publishing_jpeg_hint(litryn_jpeg_refusal why, bool header);
litryn_publishing_hint litryn_publishing_png_hint(litryn_png_refusal why);
/* A TIFF's refusal (tiff.h) likewise: MALFORMED the header's (3064), TRUNCATED 3215, DAMAGED
 * 3216, LIMIT 3217, and its compressions and forms their own. */
litryn_publishing_hint litryn_publishing_tiff_hint(litryn_tiff_refusal why);
litryn_publishing_hint litryn_publishing_colour_hint(litryn_image_colour_refusal why);
litryn_result litryn_publishing_resource_read(litryn_allocator allocator,
                                              const unsigned char *bytes, size_t length,
                                              litryn_publishing_resource *out);

/* An image's placed width and height, exactly: its file's natural size, or the written length
 * with the other in the natural aspect. Both written is INVALID_ARGUMENT; a size a quantity
 * cannot hold is LIMIT. */
litryn_result litryn_publishing_image_size(const litryn_publishing_image *,
                                           const litryn_publishing_resource *file,
                                           litryn_quantity_length out[2]);

/* What a font file's licence lets output carry of a face (LANGUAGE "Fonts", "Embedding"): its
 * OpenType OS/2 fsType, the least restrictive of the permissions it sets (litryn_font_file_
 * embedding in library.h). Litryn's PDF and SVG carry each drawn glyph's outline, a subset. */
typedef enum litryn_font_embedding
{
    LITRYN_FONT_EMBEDDING_INSTALLABLE, /* fsType 0, or a file with no OS/2 table. */
    LITRYN_FONT_EMBEDDING_EDITABLE,    /* Bit 3: editable embedding. */
    LITRYN_FONT_EMBEDDING_PREVIEW,     /* Bit 2: preview and print. */
    /* Bit 1 alone (restricted licence), bit 8 (no subsetting) or bit 9 (bitmaps only): no output
     * may carry the face's outlines. */
    LITRYN_FONT_EMBEDDING_RESTRICTED
} litryn_font_embedding;

/* One \\font: a face of a family, located and optionally pinned like an image's file. Regular is
 * the face a family states first; a document declaring any uses declared faces alone. */
typedef struct litryn_publishing_font
{
    const char *family; /* Held by the graph, whole: `family_length` bytes, then NUL. */
    size_t family_length;
    /* `weight:` (1 to 1000) and `width:` (thousandths of the normal width) as written, each zero
     * where unwritten: then a static face's is 400 and 100%, and a variable face covers its axis's
     * range (LANGUAGE §6, font_opentype.h). */
    unsigned weight, width, italic;
    const char *path; /* Held by the graph, whole. */
    /* `index:`, the face of a collection the file holds (zero for a single face's file). */
    litryn_u32 index;
    bool pinned;
    unsigned char digest[32];
    /* Its file's, once the graph has located the file (installable before). */
    litryn_font_embedding embedding;
    litryn_authored_origin whole, declaration;
    /* The problem of a file that cannot be used (missing, differing from its pin, no usable
     * font): the row stands with its digest zero, and no text is set in its face (LANGUAGE
     * "Problems and their stand-ins"). NONE otherwise. */
    litryn_publishing_hint stand_in;
} litryn_publishing_font;

/* A family where a `font-family` names it: the string that spells it, and its bytes in that value
 * (litryn_publishing_view.families). */
typedef struct litryn_publishing_family_name
{
    litryn_authored_handle node;
    size_t value, at, length;
} litryn_publishing_family_name;

/* What a document asks its host for by what its nodes hold (litryn_publishing_view.holds):
 * maths, or an equation; Lua, an island or a `\\command`'s, which may make some; and code, a
 * `\\verb` or a `\\verbatim` with a body, or Lua whose text has `verb`, as `doc.verb` does. */
#define LITRYN_PUBLISHING_HOLDS_MATHS 1u
#define LITRYN_PUBLISHING_HOLDS_LUA 2u
#define LITRYN_PUBLISHING_HOLDS_CODE 4u

/* The declared face a placed SVG's run of text is set in (LANGUAGE §12 "Fonts": SVG text uses
 * declared fonts): the first family of its `font-family` list (`families`, `length` bytes as
 * written) that `fonts` declares, compared as CSS compares family names (ASCII case-insensitively;
 * a quoted name as quoted, an unquoted one its words one space apart; an unquoted generic family
 * names none), and of that family the face of the run's weight (400 regular, 700 bold) and style.
 * No other family is tried once one is declared, and no other weight or style stands in: *out is
 * the font's row, SIZE_MAX for none. */
void litryn_publishing_svg_face(const litryn_publishing_font *fonts, size_t count,
                                const char *families, size_t length, unsigned weight, bool italic,
                                size_t *out);
/* Whether `fonts` set every run of text a drawing read with its items holds (svg.h): each one's
 * face found (litryn_publishing_svg_face). A placed SVG with a run they do not set is refused at
 * its image (3115), and its placement before it commits. */
struct litryn_svg_drawing;
bool litryn_publishing_svg_text_set(const litryn_publishing_font *fonts, size_t count,
                                    const struct litryn_svg_drawing *drawing);

/* The ordered page tree. One source representation, containment and sibling order:
 * the bodies of \page(...){...} and \artwork(...){...}, with nested \group{...}. These rows
 * are derived from it once per build, never authored. Nodes are in source pre-order, so a node's
 * subtree is exactly [index, end) and a group is contiguous by construction. */
typedef enum litryn_publishing_node_kind
{
    LITRYN_PUBLISHING_NODE_GROUP,
    LITRYN_PUBLISHING_NODE_FRAME,
    LITRYN_PUBLISHING_NODE_GRAPHIC,
    LITRYN_PUBLISHING_NODE_IMAGE,
    LITRYN_PUBLISHING_NODE_INSTANCE, /* One placed use of an artwork, `\\name(...)`. */
    LITRYN_PUBLISHING_NODE_TEXT      /* A \\frame with its own text in an artwork. */
} litryn_publishing_node_kind;

/* A group's shadow or glow (LANGUAGE §5): its paint (sRGB, from RGB or grey), offset (a
 * glow's is zero), blur and opacity, each exact and materialized once, merged by part over the
 * defaults. `binding` is the option's whole `shadow: …`, `value` its value, `parts` each part's
 * whole binding as written in a record (paint, offset, blur, opacity; empty where the default
 * stands or the value is a paint alone). */
typedef struct litryn_publishing_shade
{
    /* `hard`: blur 0, drawn as vector, the content's outlines filled with the paint. */
    bool present, record, hard;
    unsigned rgb[3];
    /* The paint's ink, which hard copies paint (rgb previews it); `device` when it is no RGB or
     * grey (nor the built-in black, white or paper) or a gradient, painted through a mask of the
     * pixels; `paint_at` where the paint is written. A blurred shade's gradient (count zero for
     * none) spans its pixels' box in page space; ink and rgb are then its first stop's. */
    litryn_ink ink;
    bool device;
    litryn_gradient gradient;
    litryn_authored_origin paint_at;
    litryn_quantity_length offset[2], blur;
    litryn_quantity_rational opacity;
    int64_t offset_units[2], blur_units, opacity_fixed;
    litryn_authored_origin binding, value, parts[4];
} litryn_publishing_shade;

/* The shades a group carries, in paint order. */
enum
{
    LITRYN_PUBLISHING_SHADOW,
    LITRYN_PUBLISHING_GLOW,
    LITRYN_PUBLISHING_SHADES
};

/* What a visual object does beyond its own content, on a group or a leaf alike. All at their
 * defaults it is neutral: the identity map with no paint scope. A row's authored values; the matrix
 * is derived from them. */
typedef struct litryn_publishing_effect
{
    bool has_translate, has_rotate, has_scale, has_origin, has_matrix, has_skew;
    litryn_quantity_length translate[2], origin[2];
    litryn_quantity_rational rotate, scale[2];
    /* `skew:` (LANGUAGE §5): x's and y's Angles in degrees, counter-clockwise, each below 90 in
     * magnitude; one Angle is x's alone, as InDesign's shear angle. */
    litryn_quantity_rational skew[2];
    litryn_authored_origin skew_binding;
    /* `matrix:`, instead of the named operations: a b c d as Scalars, e f as Lengths. */
    litryn_quantity_rational linear[4];
    litryn_quantity_length offset[2];
    litryn_affine matrix; /* parent = matrix * local. */
    size_t clip;          /* An outline row, or SIZE_MAX; clip_id names a declared one. */
    const char *clip_id;
    size_t mask; /* An \\artwork owner row, or SIZE_MAX. */
    const char *mask_id;
    bool has_opacity;
    bool mask_inline; /* `mask:` holds its artwork; mask_id stays empty. */
    litryn_authored_handle mask_body;
    litryn_quantity_rational opacity;
    int64_t opacity_fixed; /* Q31.32 in [0, 1]. */
    /* `blend:` (LANGUAGE §5), last in processing order: how the finished, transformed group
     * composites into what is beneath it. A litryn_publishing_blend; NORMAL is source-over. */
    unsigned blend;
    /* `shadow:` and `glow:` (LANGUAGE §5), after the transform, before opacity and blend:
     * each drawn from the group's coverage inside `shade_bounds` (left, top, right, bottom, Q31.32
     * in its parent's coordinates, which are the page's moved by a translation), every outline it
     * paints within them; `shade_bounds` is all zero when it paints nothing.
     * `shade_paint_bounds`: it holds what the graph cannot bound (a frame's text, whose glyphs'
     * reach is known once it is set; a use of an artwork; a group with effects of its own), whose
     * ink paint adds to those bounds where it draws it. */
    litryn_publishing_shade shade[LITRYN_PUBLISHING_SHADES];
    int64_t shade_bounds[4];
    bool shade_paint_bounds;
    /* `shade_device`: in an artwork (each use an occurrence), a flow's page, or under a parent
     * whose map is more than a translation: paint draws each occurrence's effects in page space
     * (its device space) from what it paints there, with no bounds from the graph. */
    bool shade_device;
    /* `feather:` (LANGUAGE §5), a positive length: the group drawn through a soft mask made
     * from the same coverage (litryn_effect_render_feather), materialized once; `feather_binding`
     * its whole `feather: …`. */
    bool has_feather;
    litryn_quantity_length feather;
    int64_t feather_units;
    litryn_authored_origin feather_binding;
    /* A group's box (LANGUAGE §5): (0, 0, width, height) in its own coordinates, before its
     * transform. `fit` scales its children's bounds into it, placed by `content_align`, a position
     * 0 to 8 row by row from top-left (4 the centre). `clip_bounds`: `clip` is the box's own
     * rectangle row. `clip_outline`: `clip` is a path row holding the union of its children's
     * outlines in those coordinates, made once their maps are known. */
    litryn_quantity_length box[2];
    bool has_box, clip_bounds, clip_outline;
    /* `area:` (LANGUAGE §5), a litryn_publishing_area: the box and the place are that box of
     * its page, not authored; in an artwork, of the pages it decorates (one box for all), known
     * once those are (`area_waits`). */
    unsigned char area;
    bool area_waits;
    litryn_authored_origin area_origin;
    litryn_publishing_image_fit fit;
    unsigned content_align;
    /* Derived from the children's bounds: children = fit_matrix * child, exactly
     * T(fit_offset) * S(fit_scale), materialized once; identity without `fit`. */
    litryn_quantity_rational fit_scale[2];
    litryn_quantity_length fit_offset[2];
    litryn_affine fit_matrix;
    /* `arrange:` (LANGUAGE §5), first in processing order: a litryn_publishing_arrange. Its
     * children stand in cells from (0, 0) in its coordinates, `gap` apart, each by content_align;
     * a grid is `arrange_count` columns wide, or that many rows high with `arrange_rows`.
     * `arranged`: this node is such a group's child, moved by `arrange_shift` in its parent's
     * coordinates whatever its own x and y: matrix = T(arrange_shift) * its own map. */
    unsigned arrange;
    unsigned arrange_count;
    bool arrange_rows, arranged;
    litryn_quantity_length gap, arrange_shift[2];
    litryn_authored_origin arrange_binding, columns_binding, rows_binding, gap_binding;
    litryn_authored_origin translate_origins[2], x_binding, y_binding, rotate_binding,
        scale_binding, origin_binding, matrix_binding, clip_origin, clip_binding, mask_origin,
        mask_binding, opacity_binding, width_binding, height_binding, fit_binding,
        content_align_binding, blend_binding;
} litryn_publishing_effect;

/* A library style's object properties besides its fill, stroke and corner (LANGUAGE §6, §9),
 * read where the library declares them, in its own names, as each object reads its own option:
 * bit k of `set` when litryn_publishing_object_part k is written. A frame's `inset` (the
 * edges it names) and `gutter`, its `columns`, a drawn
 * shape's `overprint` (LITRYN_PUBLISHING_FILLED and STROKED), a group's opacity, blend, shadow,
 * glow and feather as `effect` holds them, the wrap options as `wrap` holds them, and a line's
 * route. Merged into a
 * document handle-free: every origin empty, its inks the document's, so an editor writes the
 * object's own option. */
typedef enum litryn_publishing_object_part
{
    LITRYN_PUBLISHING_OBJECT_INSET,
    LITRYN_PUBLISHING_OBJECT_GUTTER,
    LITRYN_PUBLISHING_OBJECT_COLUMNS,
    LITRYN_PUBLISHING_OBJECT_OVERPRINT,
    LITRYN_PUBLISHING_OBJECT_OPACITY,
    LITRYN_PUBLISHING_OBJECT_BLEND,
    LITRYN_PUBLISHING_OBJECT_SHADOW,
    LITRYN_PUBLISHING_OBJECT_GLOW,
    LITRYN_PUBLISHING_OBJECT_FEATHER,
    LITRYN_PUBLISHING_OBJECT_WRAP,
    LITRYN_PUBLISHING_OBJECT_WRAP_GAP,
    LITRYN_PUBLISHING_OBJECT_WRAP_SIDE,
    LITRYN_PUBLISHING_OBJECT_ROUTE,
    LITRYN_PUBLISHING_OBJECT_TURN_AT,
    LITRYN_PUBLISHING_OBJECT_LABEL_AT,
    LITRYN_PUBLISHING_OBJECT_LABEL_SIDE,
    LITRYN_PUBLISHING_OBJECT_LABEL_STYLE,
    LITRYN_PUBLISHING_OBJECT_PARTS
} litryn_publishing_object_part;

typedef struct litryn_publishing_style_object
{
    unsigned set;
    litryn_publishing_edges inset;
    litryn_quantity_length gutter;
    unsigned columns;
    unsigned char overprint;
    litryn_publishing_effect effect;
    litryn_publishing_wrap wrap;
    bool elbow; /* A line's `route` and `turn-at` (litryn_publishing_line_ends). */
    litryn_quantity_length turn_at;
    litryn_publishing_label_place label; /* Its label's place, and its label's text style. */
    const char *label_style;
} litryn_publishing_style_object;

typedef enum litryn_publishing_arrange
{
    LITRYN_PUBLISHING_ARRANGE_NONE,
    LITRYN_PUBLISHING_ARRANGE_ROW,
    LITRYN_PUBLISHING_ARRANGE_COLUMN,
    LITRYN_PUBLISHING_ARRANGE_GRID
} litryn_publishing_arrange;

/* The blend modes PDF (ISO 32000-1 11.3.5) and CSS (Compositing and Blending Level 1) share, with
 * one definition; their source names are the CSS keywords, in this order. */
typedef enum litryn_publishing_blend
{
    LITRYN_PUBLISHING_BLEND_NORMAL,
    LITRYN_PUBLISHING_BLEND_MULTIPLY,
    LITRYN_PUBLISHING_BLEND_SCREEN,
    LITRYN_PUBLISHING_BLEND_OVERLAY,
    LITRYN_PUBLISHING_BLEND_DARKEN,
    LITRYN_PUBLISHING_BLEND_LIGHTEN,
    LITRYN_PUBLISHING_BLEND_COLOR_DODGE,
    LITRYN_PUBLISHING_BLEND_COLOR_BURN,
    LITRYN_PUBLISHING_BLEND_HARD_LIGHT,
    LITRYN_PUBLISHING_BLEND_SOFT_LIGHT,
    LITRYN_PUBLISHING_BLEND_DIFFERENCE,
    LITRYN_PUBLISHING_BLEND_EXCLUSION,
    LITRYN_PUBLISHING_BLEND_HUE,
    LITRYN_PUBLISHING_BLEND_SATURATION,
    LITRYN_PUBLISHING_BLEND_COLOR,
    LITRYN_PUBLISHING_BLEND_LUMINOSITY,
    LITRYN_PUBLISHING_BLEND_COUNT
} litryn_publishing_blend;

/* Whether it has a shadow, a glow or a feather: an effect drawn from its coverage. */
bool litryn_publishing_effect_shaded(const litryn_publishing_effect *);

/* No scope: nothing about it reaches paint. */
bool litryn_publishing_effect_is_neutral(const litryn_publishing_effect *);
/* Neutral, except perhaps for a translation: its children can carry its meaning themselves. */
bool litryn_publishing_effect_is_translation(const litryn_publishing_effect *);

/* A node in the default document layer records this marker; a document declares fewer layers. */
#define LITRYN_PUBLISHING_LAYER_DEFAULT 0xffffffffu

typedef struct litryn_publishing_node
{
    /* Empty for a use, a group, an image, or a graphic written without one: then `#N`. */
    const char *id;
    litryn_publishing_node_kind kind;
    size_t owner, parent; /* parent is a node, SIZE_MAX directly in the owner's body. */
    size_t end;           /* One past its last descendant. */
    unsigned depth;       /* Zero directly in the owner's body. */
    size_t object;        /* Declared row of a leaf object, SIZE_MAX otherwise. */
    size_t leaves;        /* Placed objects in its subtree, itself included. */
    /* Its own effect, one more than its row in the view's `effects` (litryn_publishing_node_effect
     * reads it); zero for the neutral effect, which a node with no effect of its own shares, as a
     * position leaf does. */
    size_t effect;
    litryn_publishing_pages_on on; /* A decoration: which of its owner's pages it paints on. */
    /* A decoration that is its owner's header or footer (LANGUAGE §7 "Headers and footers"), an
     * unnamed artwork holding its text: on the owner's own pages alone, never on a page taking the
     * owner's decorations, which resolves its own. */
    bool margin_text;
    /* Its document layer (`layer:` on a top-level child, LANGUAGE §7), a nested node its
     * parent's; LITRYN_PUBLISHING_LAYER_DEFAULT for the default layer. */
    unsigned layer;
    litryn_affine world;   /* Page from its local coordinates, through itself. */
    litryn_affine content; /* Page from its children's: world, then a group's fit. */
    /* A group's or a use's text wrap (LANGUAGE §5): around what its children or its
     * artwork show; none for any other node (a drawn shape's and an image's are their rows'). One
     * more than its row in the view's `wraps`; zero for none written
     * (litryn_publishing_node_wrap reads any object's). */
    size_t wrap;
    litryn_authored_handle call; /* As its source writes it; a decoration's is its placement's. */
    /* The object's own style, one plus its style row, zero when
     * absent. Its value alone changes on replacement, its binding goes on clear. */
    size_t own_style;
    litryn_authored_origin style_value;
    litryn_authored_origin style_binding;
    litryn_authored_origin whole, declaration, id_origin, body; /* body empty without braces. */
    /* Drawn from a Lua command's visual (LANGUAGE §9): the call's group and what it holds,
     * every origin the call's; no edit names it. */
    bool generated;
    bool label; /* A line's label: the line is its parent, and its call the line's. */
} litryn_publishing_node;

typedef enum litryn_publishing_owner_kind
{
    LITRYN_PUBLISHING_OWNER_PAGE,
    LITRYN_PUBLISHING_OWNER_FLOW,
    LITRYN_PUBLISHING_OWNER_ARTWORK /* \\artwork: an unpainted composition, paints only by use. */
} litryn_publishing_owner_kind;

typedef struct litryn_publishing_owner
{
    litryn_publishing_owner_kind kind;
    const char *id;    /* The page, flow or artwork. */
    size_t sequence;   /* The flow of a FLOW owner, else SIZE_MAX. */
    size_t first, end; /* Nodes of this body, in order. */
    litryn_authored_origin whole, declaration, body, id_origin;
    /* An ARTWORK's natural size (LANGUAGE §5 "\artwork"): from its origin, or where it draws
     * above or left of that from there, to the far corner of what its top-level nodes show, its
     * lines and their labels too, exactly, with the inputs it is drawn with. An object showing it
     * in text has that size, its origin `before` right of and below the object's top left. `sized`
     * is false when no exact box is known or the corner is not right of and below the origin. */
    bool sized;
    litryn_quantity_length natural[2], before[2];
    /* A drawn picture (LANGUAGE §5, §8): a shape written in text or as a figure's picture is
     * drawn as this unnamed ARTWORK, holding that shape alone, and found by this key
     * (litryn_publishing_drawn_key); empty for every other owner. `called` when it is a visual
     * command's call there (§9a): it holds the group its Lua's visual is drawn in, empty while
     * the call has no answer. `used` when it is a use of a declared artwork written in text with
     * inputs (§3, §5): it holds that use alone. */
    const char *drawn;
    bool called, used;
    /* An ARTWORK drawn with one set of inputs a use gives (LANGUAGE §12 "Inputs"): its declared
     * artwork's nodes, each read with those inputs where its names stand. It shares the declared
     * artwork's id, which owns it, and no source names it. */
    bool instance;
    /* A page's or a paginate's header (0) and footer (1) by page class (a bit of a node's `on`):
     * zero where no level writes one, else 1 + level * LITRYN_PUBLISHING_MARGIN_SLOTS + slot, the
     * level the document (0), the paginate a page is written in (1) or the owner itself (2), and
     * the slot of that level's litryn_publishing_margin_written. */
    unsigned char margin_shown[2][6];
} litryn_publishing_owner;

/* A drawn picture's key: '*', which starts no name, and the first 31 bytes of the SHA-256 of the
 * shape's exact spelling (`origin`, read from its own file's Source), in hex. Two shapes spelled
 * alike mean one picture in one document, so they share one key and one owner, and a paragraph
 * keeps its key wherever the text before it moves. Appended to `out`; a failure leaves it as it
 * was. */
litryn_result litryn_publishing_drawn_key(litryn_allocator allocator,
                                          const litryn_authored_result *authored,
                                          const litryn_authored_origin *origin,
                                          litryn_source_id source_id, const litryn_source *source,
                                          litryn_spelling *out);

/* Whether `option` composes the group (`group`) or the image written in text or as a figure's
 * picture that writes it (LANGUAGE §5 "Anchored objects"): a group's arrangement, transform, mask,
 * opacity, blend and effects, an image's PDF page and box. Such an object is drawn as an unnamed
 * artwork holding it, as a drawn shape is, read as the same object in an artwork. */
bool litryn_publishing_composing_option(const char *option, bool group);

/* Whether an ARTWORK owner is the one a picture names: a declared artwork by its name, a drawn
 * picture by its key. */
bool litryn_publishing_artwork_is(const litryn_publishing_owner *owner, const char *name);

/* One row of a resolved page's flattened paint order, earliest first. A leaf's `paint` is
 * its position; a group or heading row only structures the panel. */
typedef enum litryn_publishing_layer_kind
{
    LITRYN_PUBLISHING_LAYER_GROUP,
    LITRYN_PUBLISHING_LAYER_FRAME,
    LITRYN_PUBLISHING_LAYER_GRAPHIC,
    LITRYN_PUBLISHING_LAYER_IMAGE,
    LITRYN_PUBLISHING_LAYER_REGION,  /* Body text of this occurrence: object is its frame. */
    LITRYN_PUBLISHING_LAYER_ITEM,    /* One repeated text: object is its instance. */
    LITRYN_PUBLISHING_LAYER_INSTANCE /* A placed artwork: its text follows as items. */
} litryn_publishing_layer_kind;

typedef struct litryn_publishing_layer
{
    size_t owner;
    size_t node;   /* SIZE_MAX for an implicit position or a parent item. */
    size_t object; /* Row in the kind's table on this page, SIZE_MAX if none. */
    litryn_publishing_layer_kind kind;
    unsigned depth, paint;
    bool non_printing; /* In a non-printing document layer: laid out, shown, never output. */
    /* An INSTANCE row (and its ITEM rows) of an artwork painting on several document layers
     * (LANGUAGE §7): the one layer whose top-level children of the artwork it paints, each
     * layer's part painted in that layer; LITRYN_PUBLISHING_LAYER_DEFAULT: all of it. */
    unsigned part;
} litryn_publishing_layer;

/* One placed use of an artwork: its node carries position and visual fields, as a group's does.
 * What it paints is its artwork drawn with the inputs it gives (`artwork`). */
typedef struct litryn_publishing_placement
{
    const char *artwork_id;
    size_t artwork; /* The artwork's owner: the declared one, or its instance with these inputs. */
    size_t node;
    size_t first_override, override_count;
    litryn_authored_origin artwork_origin;
    /* A use, `\\name(x: ..., y: ...){body}` (LANGUAGE §3), rather than a decoration: its
     * `x` and `y` (zero when absent) with their value origins, and its body, shown where
     * the artwork's frames' text writes `\\body`; null without one. */
    bool use;
    litryn_quantity_length at[2];
    litryn_authored_origin at_origins[2];
    litryn_authored_handle body;
    litryn_authored_handle call; /* A use's own call, read again once its artwork is known. */
    /* A use's `width:` or `height:` (LANGUAGE §5 "Placed pictures size alike"): `sized` bit 0 for
     * width, bit 1 for height, the one written, `size_value` its value's bytes; `size` the box its
     * artwork is scaled to in proportion, both axes, by `scale`, once its natural size is known
     * (`scaled`). */
    unsigned char sized;
    bool scaled;
    litryn_quantity_rational scale[2];
    litryn_quantity_length size[2];
    litryn_authored_origin size_value;
    /* A use, or a decoration written as a call: its option list, or the empty point after its
     * name, where the editor writes its wrap or an input; empty for a bare name, whose
     * `artwork_origin` it is. */
    litryn_authored_origin options;
    /* A decoration's, or a spread's own children's, document layers (LANGUAGE §7): those its
     * artwork's top-level children are on, each painted in its layer, as `layer_count` rows of the
     * view's `placement_layers` from `first_layer`, lowest first; none without layers, and for a
     * use, which paints whole in its own `layer:`. */
    size_t first_layer, layer_count;
    /* A spread's own children over one of its pages (`@spreadN`, a use with no call). */
    bool spread;
    /* A use's options are checked before its artwork is known: a refusal waits here, and stands
     * only when the artwork does (otherwise the name itself is unknown) and doesn't take them
     * (`options_read`). */
    bool refused, options_read;
    litryn_publishing_outcome refused_outcome;
    litryn_publishing_hint refused_hint;
    litryn_authored_origin refused_origin;
} litryn_publishing_placement;

/* What an artwork input holds (LANGUAGE §12 "Inputs"): the kind of value its default is, or the
 * type a required one names. */
typedef enum litryn_publishing_input_kind
{
    LITRYN_PUBLISHING_INPUT_LENGTH,
    LITRYN_PUBLISHING_INPUT_COLOR,  /* A colour of any space, a tint or a spot. */
    LITRYN_PUBLISHING_INPUT_PAINT,  /* A colour or a gradient. */
    LITRYN_PUBLISHING_INPUT_STRING, /* Text, also shown where a frame's text writes its name. */
    LITRYN_PUBLISHING_INPUT_LIST,   /* A list, as written. */
    LITRYN_PUBLISHING_INPUT_CHOICE, /* One of the values or words its `\\choice` lists. */
    LITRYN_PUBLISHING_INPUT_ANGLE,
    LITRYN_PUBLISHING_INPUT_PERCENTAGE,
    LITRYN_PUBLISHING_INPUT_NUMBER,  /* A number, a fraction among them. */
    LITRYN_PUBLISHING_INPUT_INTEGER, /* A whole number. */
    LITRYN_PUBLISHING_INPUT_BOOLEAN, /* `true` or `false`. */
    LITRYN_PUBLISHING_INPUT_GEOMETRY /* An outline. */
} litryn_publishing_input_kind;

/* An artwork's input (LANGUAGE §12 "Inputs"): a name its artwork reads wherever a value of its
 * kind is read, standing for the value each use gives, else its default; a required one (a type
 * name, `tone: color`) has none, and every use gives it. */
typedef struct litryn_publishing_input
{
    size_t owner; /* The artwork's owner row. */
    const char *id;
    unsigned char kind; /* litryn_publishing_input_kind */
    bool required;
    size_t string; /* A string's default, decoded UTF-8, at this offset in the view's `strings`. */
    litryn_authored_origin declaration;
    litryn_authored_origin spelled; /* Its default as written, or the type a required one names. */
    char text[128]; /* Those bytes for the use inspector; empty when they do not fit. */
} litryn_publishing_input;

/* The type name that declares an input of a kind; `choice` for one of words. */
const char *litryn_publishing_input_type(unsigned char kind);

/* An entry of an input's `\\choice`, as the declared name, word or value it reads as. */
typedef struct litryn_publishing_choice
{
    size_t input;              /* The input's row in the view's `inputs`. */
    const char *as;            /* Held in the graph's names. */
    litryn_authored_origin at; /* As written. */
} litryn_publishing_choice;

/* A value one use gives one of its artwork's inputs (LANGUAGE §3), as written in its call:
 * what the use inspector shows and replaces. */
typedef struct litryn_publishing_use_argument
{
    size_t placement; /* The use's placement row. */
    size_t input;     /* The input's row in the view's `inputs`. */
    litryn_authored_origin value;
    char text[128]; /* Its bytes for an editing control; empty when they do not fit. */
} litryn_publishing_use_argument;

/* The string a use or a decoration written as a call gives a string input (LANGUAGE §3),
 * decoded: what its artwork's frames show where their text writes the input's name. */
typedef struct litryn_publishing_input_string
{
    size_t placement; /* The use's or decoration's placement row. */
    size_t input;     /* The input's row in the view's `inputs`. */
    size_t string;    /* Its offset in the view's `strings`. */
} litryn_publishing_input_string;

/* A decoration's own box for one leaf of its artwork with `area:` (LANGUAGE §7): the x, y, width
 * and height (bits 0..3 of `specified`) the page or paginate it decorates gives that leaf. */
typedef struct litryn_publishing_placement_override
{
    size_t target; /* The artwork leaf's node row. */
    size_t placement;
    unsigned specified;
    litryn_quantity_length lengths[4];
    litryn_authored_origin whole, declaration;
    /* Where the page's side decides the box: it applies only on pages of this
     * litryn_publishing_side; NONE on every page. */
    unsigned char side;
} litryn_publishing_placement_override;

/* Whether override `o` applies on a page of side `side` (litryn_publishing_side). */
static inline bool litryn_publishing_override_on(const litryn_publishing_placement_override *o,
                                                 unsigned side)
{
    return o->side == LITRYN_PUBLISHING_SIDE_NONE || o->side == side;
}

/* A resolved `\use(house, file: "styles/house.litryn")`. */
typedef struct litryn_publishing_use
{
    const char *library;
    const char *path;         /* Held by the graph, whole. */
    bool pinned;              /* sha256 is authored: an immutable dependency. Otherwise writable. */
    unsigned char digest[32]; /* The resolved bytes, equal to the pin when pinned. */
    const litryn_library_module *module; /* Retained by the graph. */
    litryn_authored_origin whole, declaration;
    /* The source entry its `\\artwork` declarations stand at, which composition spliced after
     * this `\\use` (LANGUAGE §7 "Project-local libraries"); UINT32_MAX when it declares none. */
    litryn_u32 artworks;
} litryn_publishing_use;

/* The library whose artwork holds bytes at `at`, as `house` in `house.header`: a name written there
 * reads in that library's names. NULL for the document's own bytes. */
const char *litryn_publishing_library_at(const litryn_publishing *, litryn_authored_origin at);
/* The document's `\\lua`, the first child of its root that is one; null for none. Its graph knows
 * it; without one (NULL) it is looked for among the root's. */
litryn_result litryn_publishing_setup(const litryn_publishing *,
                                      const litryn_authored_result *authored,
                                      litryn_authored_handle *out);
/* What is declared where a graph's names are: the document's commands (`k` 0), or those of the
 * library of its use `k` - 1. NULL for none, as where a declaration is refused. */
const struct litryn_command_manifest *litryn_publishing_commands(const litryn_publishing *,
                                                                 size_t k);
/* A declared name written at `at`, as the document names it: in a library's artwork a one-segment
 * `name` (no dot) becomes `house.name`; elsewhere it stays. A failure leaves it as it was. */
litryn_result litryn_publishing_library_name(const litryn_publishing *, litryn_authored_origin at,
                                             litryn_spelling *name);

typedef struct litryn_publishing_view
{
    const litryn_publishing_placement *placements;
    size_t placement_count;
    const litryn_publishing_placement_override *placement_overrides;
    size_t placement_override_count;
    const litryn_publishing *order; /* Current page and frame order. */
    /* Page indices for occurrences.after, in source order across all paginates. */
    const size_t *insertions;
    size_t insertion_count;
    /* One row per written text, the single stories first. The story_count
     * placed texts, including all page copies, use litryn_publishing_story_at. */
    const litryn_publishing_story *stories;
    const litryn_publishing_style *styles;
    const litryn_publishing_furniture *furniture;
    const litryn_publishing_instance *instances;
    const litryn_publishing_copy_run *copy_runs;
    const litryn_publishing_graphic *graphics;
    size_t graphic_count;
    /* What frames paint of their own (LANGUAGE §5): each a rectangle's fill, stroke and corner
     * as a drawn rectangle holds them, painted in its frame's box behind its text. Its geometry
     * is its frame's: lengths 0 to 3 are not read. */
    const litryn_publishing_graphic *frame_paints;
    size_t frame_paint_count;
    /* Boxes' strokes written by edge, which graphics and frame paints point at. */
    const litryn_publishing_stroke_edges *box_edges;
    size_t box_edge_count;
    /* A library's styles' other object properties (litryn_publishing_style.object). */
    const litryn_publishing_style_object *style_objects;
    size_t style_object_count;
    /* The rare parts of graphics and frame paints (litryn_publishing_parts), which they point
     * at; litryn_publishing_graphic_parts reads them. */
    const litryn_publishing_gradients *gradients;
    size_t gradient_count;
    const litryn_publishing_line_part *line_parts;
    size_t line_part_count;
    const litryn_publishing_corner_part *corner_parts;
    size_t corner_part_count;
    const litryn_publishing_line_ends *line_ends;
    size_t line_end_count;
    /* The lists its lines' dashes and its gradients name (litryn_line_value.dash,
     * litryn_gradient.stops), litryn_publishing_stop_lists's. */
    const litryn_stop_table *stops;
    const litryn_publishing_image *images;
    size_t image_count;
    size_t page_count, style_count;
    /* Single stories, then the copies of repeated texts; the written and generated frames,
     * then the copies'. */
    size_t story_count, frame_count;
    size_t document_style; /* The `\\document` call's own style as a style index; SIZE_MAX without
                              one. */
    litryn_authored_origin document_style_origin; /* Its name in source. */
    const litryn_publishing_sequence *sequences;
    size_t sequence_count;
    const litryn_publishing_resource *resources;
    size_t resource_count;
    size_t written_story_count;   /* Length of stories. */
    size_t single_story_count;    /* Non-repeating prefix. */
    size_t source_frame_count;    /* Authored prefix. */
    size_t generated_frame_count; /* After source frames, before instances. */
    size_t grown_count;           /* Sizes frames omit (litryn_publishing_frame_fit). */
    /* Uses of an artwork holding text written in text (`used` owners'), whose places composition
     * finds (litryn_publishing_text_place), and the places this graph was built with and kept. */
    size_t text_uses;
    const litryn_publishing_text_place *places;
    size_t place_count;
    /* The places of objects in text with a wrap this graph was built with
     * (litryn_publishing_occurrences.anchor_wraps), those past its pages too: a graph of the same
     * document with more pages is built with them all. */
    const litryn_publishing_anchor_wrap *anchor_wraps;
    size_t anchor_wrap_count;
    size_t furniture_count, instance_count, copy_run_count, copy_count;
    const litryn_publishing_use *uses;
    size_t use_count;
    const litryn_library_bank *libraries; /* The bank this graph resolved against, borrowed. */
    const litryn_publishing_owner *owners;
    size_t owner_count;
    const litryn_publishing_node *nodes;
    size_t node_count;
    /* The nodes' own effects, and the wraps of nodes and drawn shapes (litryn_publishing_node's
     * effect and wrap, litryn_publishing_graphic's wrap). */
    const litryn_publishing_effect *effects;
    size_t effect_count;
    const litryn_publishing_wrap *wraps;
    size_t wrap_count;
    litryn_publishing_wrap_sources wrap_sources; /* Objects and anchored blocks. */
    const litryn_publishing_layer *layer_rows;   /* Local to the page. Read with layer_at. */
    size_t layer_row_count, layer_count; /* Stored and resolved. Both zero in a sizing graph. */
    /* The document's layers, bottom first, and the default's index (none without them). */
    const char *const *document_layers;
    size_t document_layer_count, default_layer;
    /* `\\document(non-printing: [...])`: one flag a document layer, set for one listed. Its
     * content lays out, but is not painted in output, not tagged and no reference target
     * (LANGUAGE §7, §12). */
    const bool *non_printing_layers;
    /* The placements' document layers (litryn_publishing_placement.first_layer). */
    const unsigned *placement_layers;
    size_t placement_layer_count;
    /* The document's identity, \\document(title:, author:, description:, keywords: [...])
     * (LANGUAGE §7): UTF-8, keywords joined with ", "; empty when absent. Written into PDF. */
    const char *identity[4];
    size_t identity_length[4];
    /* \\document(date:) (LANGUAGE "\\today"): what \\today prints, as litryn_date_read reads
     * it; zero when it is not written. */
    litryn_u32 date;
    /* Where they are written, for PDF/X-4's refusals: the whole `\\document` declaration and
     * each identity field's value; empty (zero length) when absent. */
    litryn_authored_origin document_origin, identity_origin[4];
    litryn_publishing_margin_written document_margins[2]; /* Its `header:` and `footer:`. */
    /* `\\document(hyphenate-exceptions:)` (LANGUAGE §6), canonical: for each language that
     * lists words, its tag, then each word as written (a hyphen where it may break), each
     * NUL-terminated, the list ended by an empty string; empty without exceptions. */
    const unsigned char *hyphenate_exceptions;
    size_t hyphenate_exceptions_length;
    /* The baseline grid (\document(baseline-grid:, baseline-grid-start:), LANGUAGE §4): its
     * increment, positive, zero without a grid; its first line's distance below each frame's
     * columns' top, nonnegative. */
    litryn_quantity_length baseline_grid, baseline_grid_start;
    size_t source_graphic_count, source_image_count; /* Prefix before a flow body's copies. */
    const litryn_publishing_shape *shapes;
    size_t shape_count;
    const litryn_path_segment *path_segments; /* Resolved geometry the shapes index. */
    size_t path_segment_count;
    const uint32_t *outline_spans; /* The resources' alpha outlines (outline_first). */
    size_t outline_span_count;
    const litryn_publishing_font *fonts;
    size_t font_count;
    /* What the document asks its host for, whatever is left out of it (PUBLISHING "What the host
     * is asked for"): each value its nodes write for a `font-family`, and each for a `math-font`,
     * as strings, once, a list's names in order with LITRYN_FONT_FAMILY_SEPARATOR between them;
     * every name of the former where it is written; each language a `language` names, a string or a
     * word, as typography reads it, once; and what its nodes hold (LITRYN_PUBLISHING_HOLDS_). A
     * library's file has its own in its own graph (litryn_library_next_asking). */
    const char *const *families, *const *math_fonts;
    size_t family_count, math_font_count;
    const litryn_publishing_family_name *family_names;
    size_t family_name_count;
    const char *const *languages;
    size_t language_count;
    unsigned holds;
    const litryn_publishing_value *values;
    size_t value_count;
    /* Artworks' inputs, each artwork's together in declaration order, and the values uses give
     * them (LANGUAGE §3), in placement order. */
    const litryn_publishing_input *inputs;
    size_t input_count;
    const litryn_publishing_choice *choices; /* Each input's together, in the order written. */
    size_t choice_count;
    const litryn_publishing_use_argument *use_arguments;
    size_t use_argument_count;
    /* The strings uses and decorations give string inputs, in placement order. */
    const litryn_publishing_input_string *input_strings;
    size_t input_string_count;
    /* Every string value's decoded UTF-8, each ended by a NUL, which a value, an input or an input
     * string names by its offset; offset zero is the empty string. A string holds as many bytes as
     * its source writes, with no NUL of its own. */
    const char *strings;
    /* Each record's fields as values of their own, `card.width` and a library's
     * `house.card.width` (LANGUAGE §12 "Names"), so every reader finds a field by its name. A
     * field that no value reads as is absent, and read where it is written. */
    const litryn_publishing_value *fields;
    size_t field_count;
    const litryn_publishing_value_use *value_uses;
    size_t value_use_count;
    const litryn_publishing_lua_reading *lua_readings; /* In source order of their calls. */
    size_t lua_reading_count;
    litryn_publishing_outside outside;
    const litryn_publishing_warning *warnings; /* In source order of what they stand on. */
    size_t warning_count;
    /* The problems left out to build the rest, in the order they were found; none in a document
     * without problems outside its text. */
    const litryn_publishing_problem *problems;
    size_t problem_count;
    /* Each file the document names that the bank does not hold (MISSING) or whose bytes differ
     * from its pin (PIN), once, in the order found: what names it stands in, a problem of its own
     * (LANGUAGE "Problems and their stand-ins"). A host supplies what it can from this list first
     * and builds again; what it cannot supply stays missing. */
    const litryn_publishing_dependency *missing;
    size_t missing_count;
    const litryn_publishing_value_binding *value_bindings;
    size_t value_binding_count;
    /* The document's spot inks (LANGUAGE §5), each name once, in the order they are read: one by
     * its first record, a library's all at its \use. A spot colour's ink names one by its digest.
     * `spots_disputed`: a record gives one of the names another fallback (or is another ink of
     * one's digest), and refuses where it is read as a colour, so what an earlier graph read may
     * refuse in this one. */
    const litryn_spot_ink *spots;
    size_t spot_count;
    bool spots_disputed;
    /* `\document(cmyk-profile: "file.icc")`: the CMYK ICC profile its CMYK colours are in, and
     * its bytes' digest at this build; an empty path without one (device CMYK). */
    const char *cmyk_profile; /* Held by the graph; "" without one. */
    unsigned char cmyk_profile_digest[32];
    litryn_authored_origin cmyk_profile_origin; /* The option's value; empty without one. */
    /* `\document(paper-color:)` (LANGUAGE §5): the paper's colour, which the editor's preview
     * paints under each page and the paint `paper` stands for; `paper_set` false without one
     * (white). Output never paints the paper: `paper` prints as no ink. `paper_origin` and
     * `slug_origin` are the options' values, empty without them; `paper_name` the colour's name
     * when it is one, empty otherwise. */
    bool paper_set;
    litryn_u32 paper_rgb;
    litryn_authored_origin paper_origin, slug_origin;
    const char *paper_name;
    /* The size a paginate or page that writes none takes (PUBLISHING "Paginate and page
     * order"): `\document`'s `size:` or `width:` and `height:`, else A4. */
    litryn_quantity_length page_width, page_height;
    litryn_source_id source_id;
    litryn_u64 revision;
} litryn_publishing_view;

/* The natural size of an object showing ARTWORK `owner` in text, false with none: the owner's, or
 * of a call with no visual yet (untrusted, or its Lua unanswered), whose group draws nothing, a
 * length's stand-in, an inch square (SCRIPTING "Lua-valued options"), with warning 4010 at it. */
bool litryn_publishing_artwork_size(const litryn_publishing_view *view,
                                    const litryn_publishing_owner *owner,
                                    litryn_quantity_length out[2]);

/* A body row denotes this occurrence's frame. Repeated text denotes the
 * copy by its position on this page. */
static inline litryn_publishing_layer
litryn_publishing_layer_bind(const litryn_publishing_sequence *flows,
                             const litryn_publishing_page_view *p, litryn_publishing_layer row)
{
    if (row.kind == LITRYN_PUBLISHING_LAYER_REGION)
    {
        row.object = flows[p->definition->sequence].first_frame + (p->occurrence - 1);
    }
    else if (row.kind == LITRYN_PUBLISHING_LAYER_ITEM)
    {
        row.object += p->first_copy;
    }
    return row;
}

/* Layer k of a page, k < page->layer_count. */
static inline litryn_publishing_layer litryn_publishing_layer_at(const litryn_publishing_view *view,
                                                                 size_t page, size_t k)
{
    const litryn_publishing_page_view p = litryn_publishing_page_at(view->order, page);
    return litryn_publishing_layer_bind(view->sequences, &p, view->layer_rows[p.first_layer + k]);
}

/* A copy of a repeated text: the text's row, and the page, the story and the frame that are the
 * copy's own. */
typedef struct litryn_publishing_copy
{
    const litryn_publishing_instance *text; /* NULL past the copies. */
    size_t page, story, frame;
} litryn_publishing_copy;

litryn_publishing_copy litryn_publishing_copy_at(const litryn_publishing *, size_t copy);

/* A story by occurrence number. Single stories come first, then copies of repeated stories. */
typedef struct litryn_publishing_story_view
{
    const litryn_publishing_story *definition; /* NULL out of range. */
    const litryn_publishing_thread_columns *columns;
    size_t written;              /* Its number in stories and the semantic index. */
    const char *id;              /* Its name, a page copy's suffix. */
    size_t first_frame;          /* SIZE_MAX for an unplaced story. */
    litryn_publishing_copy copy; /* Its `text` is NULL for a single story. */
} litryn_publishing_story_view;

litryn_publishing_story_view litryn_publishing_story_at(const litryn_publishing *, size_t story);
/* Its id appended: a single story's own, a copy's `@page/artwork/item`, or `@page/artwork:k/item`
 * for the k-th use of that artwork on the page. A copy's holds a separator that cannot occur in a
 * written id. */
litryn_result litryn_publishing_story_id(const litryn_publishing *, size_t story,
                                         litryn_spelling *out);
/* The number of the story whose id is these bytes, SIZE_MAX for none. */
size_t litryn_publishing_story_named(const litryn_publishing *, const char *id, size_t length);

/* The page tree and decoration selectors decide where this node stands. */
bool litryn_publishing_node_on_page(const litryn_publishing *, size_t node, size_t page);

/* The physical side for inside and outside alignment when known before composition.
 * Unbound pages all align like right pages. NONE means the line's page must decide. */
litryn_publishing_side litryn_publishing_alignment_side(const litryn_publishing_view *,
                                                        size_t story);
/* Whether the story is a frame's own whose width is its widest line's
 * (litryn_publishing_frame_fit.wide). */
bool litryn_publishing_story_fitted(const litryn_publishing_view *, size_t story);

/* The header (field 0) or footer (1) page `page` shows (LANGUAGE "Headers and footers"), as
 * litryn_publishing_owner's margin_shown: the level writing it and its slot, a slot holding `none`
 * among them; zero where no level writes one, or on a blank page. */
unsigned litryn_publishing_margin_shown(const litryn_publishing_view *, size_t page,
                                        unsigned field);
/* Whether repeated text story `story` is the header or footer its page shows written in braces at
 * that `header:` or `footer:` (or at its key there) itself, which typing on the page edits (EDITING
 * "Headers and footers on the page"); not one a name stands for, or a shared value. */
bool litryn_publishing_margin_text_written(const litryn_publishing_view *, size_t story);

typedef struct litryn_publishing_report
{
    litryn_publishing_outcome outcome;
    litryn_publishing *result;               /* Only READY. */
    litryn_authored_origin origin;           /* Of what is refused: zero when READY. */
    litryn_publishing_hint hint;             /* The problem a refusal names, or none. */
    const struct litryn_value_row *option;   /* With WORD_NAME: the one whose word it is. */
    litryn_publishing_dependency dependency; /* Set with DEPENDENCY; its texts held in `text`. */
    litryn_held_text text;
    /* Collector visits and missing-node scans (walked), text items built,
     * charged graph records, semantic entries, insertion positions and page range boundaries
     * (made), accumulated across attempts when standing in for a problem. */
    litryn_stage_count work;
    size_t text_items_made;  /* Text subset of work.made, including discarded attempts. */
    size_t entries_numbered; /* Its semantic subset, also across attempts. */
    /* How often the document was read: once, and again without what each reading left out. */
    size_t builds;
} litryn_publishing_report;

static inline void litryn_publishing_work_add(litryn_stage_work *work,
                                              const litryn_publishing_report *graph)
{
    litryn_stage_count_add(&work->stage[LITRYN_STAGE_GRAPH], &graph->work);
    work->graph_text_made = litryn_stage_sum(work->graph_text_made, graph->text_items_made);
    work->graph_entries_numbered =
        litryn_stage_sum(work->graph_entries_numbered, graph->entries_numbered);
}

/* Gives back its graph and the texts it holds, and leaves it empty; a copy of a report is
 * destroyed once. */
void litryn_publishing_report_destroy(litryn_publishing_report *);

/* For a library file: `path:` values wait for the document using it, whose bank locates them. */
litryn_result litryn_publishing_build_module(litryn_allocator, const litryn_source *,
                                             litryn_source_id, const litryn_authored_result *,
                                             litryn_publishing_report *);

/* Names for an expression read after the graph, in Content or a style: exact values only, so it
 * never reaches layout. A NULL graph gives no resolver, and any name a refusal. The scope borrows
 * everything it is given and lives for the evaluation. */
/* How deep a value's evaluation may go, calls in arguments and parentheses alike: the graph's
 * depth quota (DEVELOPMENT "No artificial limits"), a bound of memory, not of the language. */
#define LITRYN_PUBLISHING_EVALUATION_DEPTH 128u

typedef struct litryn_publishing_names
{
    size_t depth; /* Calls being evaluated, one inside another's arguments. */
    const litryn_publishing *graph;
    const litryn_source *source;
    litryn_source_id id;
    const litryn_authored_result *authored;
    litryn_quantity_names names;
    litryn_color_names colors;       /* The graph's `\\let` colours, by name. */
    litryn_line_names lines;         /* Its `\\let` lines. */
    litryn_gradient_names gradients; /* Its `\\let` gradients. */
} litryn_publishing_names;

const litryn_quantity_names *litryn_publishing_names_init(litryn_publishing_names *scope,
                                                          const litryn_publishing *graph,
                                                          const litryn_source *source,
                                                          litryn_source_id id,
                                                          const litryn_authored_result *authored);

/* A declared command's colour, paint, outline or list argument in this scope (LANGUAGE §12
 * "Inputs"): whether `value` is one, by name (a `\\let` value, a record's field or a built-in
 * colour) or written out (a colour or gradient). A colour written out says whether it is RGB, and
 * its 0xRRGGBB; a list by name gives its expression, and for a library's (`house.marks`) the
 * library's own graph, source and authored result that hold it, whose names its items read. */
typedef enum litryn_publishing_argument_kind
{
    LITRYN_PUBLISHING_ARGUMENT_COLOR,
    LITRYN_PUBLISHING_ARGUMENT_PAINT,
    LITRYN_PUBLISHING_ARGUMENT_GEOMETRY,
    LITRYN_PUBLISHING_ARGUMENT_LIST
} litryn_publishing_argument_kind;

typedef struct litryn_publishing_argument
{
    bool admitted, rgb_colour;
    litryn_u32 rgb;
    litryn_authored_handle list;
    /* A library's list: where `list` is; all NULL for the document's own. */
    const litryn_publishing *list_graph;
    const litryn_source *list_source;
    litryn_source_id list_id;
    const litryn_authored_result *list_authored;
} litryn_publishing_argument;

litryn_result litryn_publishing_names_argument(litryn_publishing_names *scope,
                                               litryn_authored_handle value,
                                               litryn_publishing_argument_kind kind,
                                               litryn_publishing_argument *out);

/* Same graph with caller-resolved occurrence counts, one per flow in view
 * order; each must be at least that flow's minimum count (NULL counts, with count zero: each
 * flow's minimum, as with no occurrences). furniture
 * false omits parent instances (a sizing graph whose body regions are unchanged).
 * Exceeding page/frame/story ceilings is LITRYN_ERROR_LIMIT. */
typedef struct litryn_publishing_occurrences
{
    const unsigned *counts;
    size_t count;
    bool omit_furniture;
    /* For each page written inside a paginate's text, in source order: the occurrence it
     * follows. NULL, or zero for one, places it after the flow's last occurrence. */
    const unsigned *after;
    size_t after_count;
    /* The occurrences composition found a break to decide, ordered by flow and occurrence; NULL
     * for none. An occurrence not listed is neither opened nor blank. */
    const litryn_publishing_page_mark *marks;
    size_t mark_count;
    /* Each size a frame omits, by its ordinal (litryn_publishing_frame_fit), as its text's extent
     * in layout units: measured when zero or more (one unit at least); below zero a height is
     * provisional, minus the value, and a width the room there is. NULL, or one past grown_count,
     * takes minus LITRYN_PUBLISHING_GROW_PROVISIONAL. */
    const int64_t *grown;
    size_t grown_count;
    /* Where composition set each copy of a use of an artwork holding text written in text,
     * place_count of them in the order composition found them (litryn_publishing_text_place).
     * A place naming no such use, no page or no frame of that page's text is not kept. */
    const litryn_publishing_text_place *places;
    size_t place_count;
    /* Where composition stood each object written in text with a wrap
     * (litryn_publishing_anchor_wrap), in the order it found them: all are kept, and each one
     * naming a frame of this graph wraps its page's text. NULL: none, the first composition's. */
    const litryn_publishing_anchor_wrap *anchor_wraps;
    size_t anchor_wrap_count;
} litryn_publishing_occurrences;

/* Whether two ordered lists hold the same marks. */
bool litryn_publishing_page_marks_equal(const litryn_publishing_page_mark *, size_t,
                                        const litryn_publishing_page_mark *, size_t);

/* Compare only flows, page insertions and marks during page sizing. */
bool litryn_publishing_flows_equal(const litryn_publishing_occurrences *a,
                                   const litryn_publishing_occurrences *b);

/* The values of the Lua-valued calls in a document's options (LANGUAGE §9): a call to a
 * `\\command` with a Lua body that `returns:` a number, length, percentage or angle. The build
 * runs no Lua: it reads each call's value here, keyed by the command's library, its name and the
 * exact values of the bound call, and records every call it finds none for as a miss, carrying
 * the bound call for whoever runs it. A graph with a miss is never READY. One table serves any
 * number of builds that read the same Lua; it owns its keys, values and misses. */
typedef struct litryn_publishing_lua_values litryn_publishing_lua_values;

/* A host reviewing proposed bytes can keep the opening run's text and refusals as well.
 * A frozen table answers the same question any number of times, without recording misses. */
void litryn_publishing_lua_record(litryn_publishing_lua_values *);
void litryn_publishing_lua_freeze(litryn_publishing_lua_values *);
bool litryn_publishing_lua_recording(const litryn_publishing_lua_values *);
bool litryn_publishing_lua_frozen(const litryn_publishing_lua_values *);
struct litryn_content_value;

/* Only the evaluator interprets these outcome codes. No source handles survive a trial. */
typedef struct litryn_publishing_lua_error
{
    const char *message;
    size_t length;
    unsigned outcome, invocation, content;
} litryn_publishing_lua_error;

typedef struct litryn_publishing_lua_text
{
    const litryn_source *source;
    const litryn_authored_result *authored;
    litryn_source_id id;
    litryn_authored_origin whole;
    const char *library, *label;
    const struct litryn_command_binding *bound; /* NULL asks about the library's setup. */
    const struct litryn_content_value *content; /* Given to record, returned on a frozen read. */
    litryn_publishing_lua_error error;
    bool decoration; /* In a header or footer, where a page number yields text. */
    bool page_field; /* The command asked for a field in running text. */
    bool page_label; /* The command asked for its page label. */
} litryn_publishing_lua_text;

litryn_result litryn_publishing_lua_content(litryn_publishing_lua_values *,
                                            litryn_publishing_lua_text *);

typedef enum litryn_publishing_lua_answer
{
    LITRYN_PUBLISHING_LUA_VALUE,  /* The call's value, of the kind its `returns:` declares. */
    LITRYN_PUBLISHING_LUA_KIND,   /* Lua returned another kind of value. */
    LITRYN_PUBLISHING_LUA_FAILED, /* Lua stopped with an error. */
    LITRYN_PUBLISHING_LUA_LIMIT   /* Lua met a limit of one call. */
} litryn_publishing_lua_answer;

typedef struct litryn_publishing_lua_miss
{
    /* The call: in the built document's authored result, at `origin`. */
    litryn_authored_handle invocation;
    litryn_authored_origin origin;
    /* The declaring library's qualifier (`house`), empty for the document's own command, and
     * the command's name. */
    const char *library;
    const char *command;
    const litryn_library_module *module; /* The declaring library's; NULL for the document's. */
    const struct litryn_command_binding *bound; /* Owned by the table. */
    /* What `returns:` declares: a number (`integer` a whole one), length, percentage or angle;
     * a visual (`visual`); or a value of another kind (`spelled`: a string, boolean, word,
     * colour, paint, outline or list). A visual and a spelled value are answered with their
     * spelling (litryn_publishing_lua_values_draw). */
    litryn_quantity_kind kind;
    bool integer;
    bool visual;
    bool spelled;
} litryn_publishing_lua_miss;

litryn_result litryn_publishing_lua_values_create(litryn_allocator,
                                                  litryn_publishing_lua_values **);
void litryn_publishing_lua_values_destroy(litryn_publishing_lua_values *);
/* Calls the last build found no value for, in the order it met them, each once. */
size_t litryn_publishing_lua_values_misses(const litryn_publishing_lua_values *);
/* Whether miss `index` waits for an answer: once a call met a limit, the misses of its command
 * after it are not run (SCRIPTING "Limits of one call"). */
bool litryn_publishing_lua_values_waiting(const litryn_publishing_lua_values *, size_t index);
litryn_result litryn_publishing_lua_values_miss(const litryn_publishing_lua_values *, size_t index,
                                                litryn_publishing_lua_miss *);
/* Gives miss `index` its answer (`value` read for LUA_VALUE only); once none waits for one, the
 * misses are cleared and the next build reads them. */
litryn_result litryn_publishing_lua_values_answer(litryn_publishing_lua_values *, size_t index,
                                                  litryn_publishing_lua_answer,
                                                  litryn_quantity value);
/* Gives visual or spelled miss `index` its answer: for LUA_VALUE, the source spelling Lua's result
 * leaves as (copied): one built-in visual command as a doc constructor spells it, or a value as
 * source writes it. The graph reads it as source where the call stands, its rows read-only and
 * located at the call (LANGUAGE §9). */
litryn_result litryn_publishing_lua_values_draw(litryn_publishing_lua_values *, size_t index,
                                                litryn_publishing_lua_answer,
                                                const unsigned char *spelling, size_t length);
/* Untrusted preview: from now on a call without a value takes a stand-in of its kind (one, an inch,
 * all of the basis, no turn) and the build warns NEEDS_TRUST at it instead of refusing; misses
 * are still recorded. Never set where Lua could run or output is written. */
void litryn_publishing_lua_values_stand_in(litryn_publishing_lua_values *);
/* Calls answered so far. */
size_t litryn_publishing_lua_values_count(const litryn_publishing_lua_values *);

/* A visual Lua in text made (LANGUAGE §5, §9): the spelling a doc constructor built, standing
 * in generated text (`in_text`) or as a generated figure's picture. The graph draws it as the same
 * visual written in source is drawn there, a shape as an unnamed artwork found by its key
 * (litryn_publishing_drawn_key) and an image's file as a resource, unless source already drew
 * one spelled alike; its rows are located at `call` and read-only. */
typedef struct litryn_publishing_picture
{
    const unsigned char *spelling;
    size_t length;
    litryn_authored_origin call; /* What made it, its `occurrence` the row's number, from 1. */
    bool in_text;                /* Some call set it in text, where it stands is typography's. */
} litryn_publishing_picture;

/* Borrowed for one build: for each spelling, in the order the first call that made it is written,
 * a row for each call that did, by their places, which share the spelling's bytes. Every place the
 * graph gives what it draws of one is at its call, with its number: what is refused there is that
 * picture's, at every call. */
typedef struct litryn_publishing_pictures
{
    const litryn_publishing_picture *items;
    size_t count;
} litryn_publishing_pictures;

/* The items of one text a graph reads (PUBLISHING "The graph's text chunks"): root child
 * `root_child`'s Content argument, whose children, and those of a long block or list among them
 * after it, are the chunks of `items`, each known by its node's identity (handle + 1) and made
 * from it and from the nodes in it the graph reads; `made` of them made by the build that holds
 * them, the rest taken from the graph it derived from, by `change_count` changes of that build's
 * from `first_change` on. Held by its graph; litryn_driver_sequence_hold keeps it past the
 * graph. */
typedef struct litryn_publishing_text_chunks
{
    size_t root_child;
    litryn_authored_handle body;
    struct litryn_driver_sequence *items;
    size_t made, first_change, change_count;
    bool derived;
} litryn_publishing_text_chunks;

/* One splice inside a story's text that the authored update stated
 * (litryn_authored_update_measurement.body_spans), in the numbering before the edits: body items
 * [first, first + was) of the text, holding every source byte it changed in [start, end), became
 * `made` items of `length` bytes, each at its place moved by the growth of the splices before it.
 * A list of splices is in order and apart: each begins at or past the one before it ends, in items
 * and in bytes. */
typedef struct litryn_content_splice
{
    size_t first, was, made;
    size_t start, end, length;
} litryn_content_splice;

/* The preceding graph. Supply either a borrow in last, valid until the build
 * returns, or the address of an owned graph in give, after its borrowed views
 * and rows have gone. Keep its source alive throughout. A caller offering
 * ownership also keeps its file bank alive throughout. A graph of this very
 * revision, made from all else that is given now, is the result itself, held
 * once more. The build may take an unshared graph, clearing *give
 * before changing it, even on failure. Otherwise it only reads it. A graph
 * from another source or another numbering cannot supply rows for an edit.
 * Under verify the same input is also read without the preceding graph. */
typedef struct litryn_publishing_derivation
{
    const litryn_publishing *last;
    litryn_publishing **give;
    bool verify;
} litryn_publishing_derivation;

/* Closed admission of the one source language, with no count limit: a style's `base:` chain is
 * of any length, a cycle refused. Quantities use a bounded flow budget. Semantic refusals publish
 * a diagnostic, never a partial graph. Operational failures leave *out unchanged.
 * Every flow gets its minimum occurrences (one first page), or those `occurrences` (optional)
 * resolved. Root admission is decided here from the nodes alone: text, Content or calls with no
 * receiver refuse, located, with nothing evaluated. Empty source is a ready graph with no story,
 * page or frame. Each \use resolves in the caller's bank: NULL has no libraries, so any \use
 * stands out as MISSING, and each \include that took no file in as the caller's book says (NULL:
 * none did not). The bank need stay alive only while further builds name it.
 * Lua-valued calls are read from `values`; NULL refuses each such call as untrusted, and with
 * misses the report is the refusal LUA_TRUST at the first. It draws `pictures` too (NULL draws
 * none), and derives its graph from `from` (NULL: made whole). */
litryn_result litryn_publishing_build_values(
    litryn_allocator, const litryn_source *, litryn_source_id, const litryn_authored_result *,
    const litryn_publishing_occurrences *, const litryn_library_bank *, const litryn_library_book *,
    litryn_publishing_lua_values *, const litryn_publishing_pictures *,
    const litryn_publishing_derivation *derive, litryn_publishing_report *);
/* Test hook: litryn_publishing_build_values with no book, values, pictures or derivation. */
litryn_result litryn_publishing_build_libraries(litryn_allocator, const litryn_source *,
                                                litryn_source_id, const litryn_authored_result *,
                                                const litryn_publishing_occurrences *,
                                                const litryn_library_bank *,
                                                litryn_publishing_report *);

/* The graph keeps anchor_wraps in composition order. This sparse directory
 * addresses the same records by physical page, preserving order within a page.
 * next is the next page with anchors, SIZE_MAX past the last one. */
typedef struct litryn_publishing_anchor_entry
{
    size_t page, row;
} litryn_publishing_anchor_entry;

typedef struct litryn_publishing_anchor_range
{
    const litryn_publishing_anchor_entry *entries;
    size_t count, next;
} litryn_publishing_anchor_range;

litryn_publishing_anchor_range litryn_publishing_page_anchors(const litryn_publishing *,
                                                              size_t page);

/* A range repeats its first period records through count pages. Paper reads
 * width, height, bleed and slug. Body reads frame geometry and wraps, advancing
 * the page, frame and occurrence by one each time. Written and spread pages
 * stand alone. Start boundary at zero and pass it on across successive ranges
 * of the same kind for a flow or the whole graph. Zero count means invalid. */
typedef enum litryn_publishing_geometry_kind
{
    LITRYN_PUBLISHING_PAPER_GEOMETRY,
    LITRYN_PUBLISHING_BODY_GEOMETRY
} litryn_publishing_geometry_kind;

typedef struct litryn_publishing_geometry_range
{
    unsigned count, period;
} litryn_publishing_geometry_range;

litryn_publishing_geometry_range litryn_publishing_geometry_at(const litryn_publishing *,
                                                               litryn_publishing_geometry_kind kind,
                                                               size_t page, size_t *boundary);
/* The text chunks of a ready graph, held by it: *count of them. */
const litryn_publishing_text_chunks *litryn_publishing_text_chunks_of(const litryn_publishing *,
                                                                      size_t *count);

/* A text of a ready graph, the body of a call at the root, or a child of one that has a call which
 * is no part of a text's own words: a page or a spread, which a paginate's may hold (LANGUAGE §4
 * rule 3), a frame on a page, and by mistake that of a command with no place there, as a
 * declaration where a body before it is still open. */
typedef struct litryn_publishing_text_origin
{
    litryn_authored_origin at;
    size_t children; /* Those of a text, listed behind it. */
} litryn_publishing_text_origin;

/* Appends every text of the graph, in the order of their calls at the root, each with those of its
 * children behind it, left out or not. `authored` is what the graph is made of. */
litryn_result litryn_publishing_text_origins(const litryn_publishing *,
                                             const litryn_authored_result *authored,
                                             litryn_vector *out);
/* Pages the flow could occupy with every other flow unchanged. */
unsigned litryn_publishing_sequence_capacity(const litryn_publishing_view *, size_t sequence_index);
/* The same for a flow of `occurrences` in a graph of `page_count` pages. */
unsigned litryn_publishing_flow_capacity(unsigned current, size_t page_count);
/* The graph for one holder more: it stands until each has destroyed it. */
litryn_publishing *litryn_publishing_retain(litryn_publishing *);
void litryn_publishing_destroy(litryn_publishing *);
/* The stage-2 semantic index of this graph's source; lives with the graph. */
const litryn_semantic_index *litryn_publishing_semantics(const litryn_publishing *);
/* The tab stop lists its paragraph records name by handle (litryn_publishing_paragraph.tab_stops);
 * lives with the graph. */
const litryn_tab_table *litryn_publishing_tab_lists(const litryn_publishing *);
/* The lists its lines' dashes and gradients name by handle. */
const litryn_stop_table *litryn_publishing_stop_lists(const litryn_publishing *);
/* The same, for its owner to add to while nothing else reads it: a library's styles. */
litryn_stop_table *litryn_publishing_stop_lists_grown(litryn_publishing *);
litryn_result litryn_publishing_get(const litryn_publishing *, litryn_publishing_view *);
/* The nearest style setting `property` in the chain of style `at`, itself and what it builds on
 * (`base:`); NULL for none, or for an `at` that is no style (SIZE_MAX). */
const litryn_publishing_style *litryn_publishing_style_sets(const litryn_publishing_view *,
                                                            size_t at,
                                                            litryn_presentation_property property);
/* A path frame's column is its one line unbent: from its bounds'
 * top left, along_end - along_start wide and this high (64 inches), so a line of any size fits;
 * glyph geometry bends the line onto the path (litryn_publishing_frame_path). */
#define LITRYN_PUBLISHING_ALONG_EXTENT (INT64_C(64) << 32)

/* A frame's column as the graph materialized it when it was built: its edges in absolute page
 * coordinates (Q31.32 inches), its page and that page's side, or the refusal that materializing
 * it met (`status`, the edges then unset). page_geometry.h litryn_publishing_column_materialize
 * states the rule; each column is computed once per graph, not at each query. */
typedef struct litryn_publishing_column_edges
{
    int64_t left, top, right, bottom;
    size_t page;
    unsigned char side;
    litryn_result status;
} litryn_publishing_column_edges;

/* From a story's first_frame, visit one frame per column set for measures
 * only. Placement and page identity always use the physical frame chain. */
size_t litryn_publishing_next_column_frame(const litryn_publishing *, size_t frame);

/* A frame's column width, exact before any rounding: its width less its insets and gutters, over
 * its columns. Frames whose columns are as wide have equal ones. */
litryn_result litryn_publishing_column_width(const litryn_publishing *, size_t frame,
                                             litryn_quantity *out);

/* The span of the frame's paint, including the inset. A shaped frame
 * spans its outline at its placed origin. Four zeroes when collapsed
 * or unrepresentable. The graph owns the returned left, top, right, bottom. */
const int64_t *litryn_publishing_frame_bounds(const litryn_publishing *, size_t frame);

/* Column `column` of frame `frame`; INVALID_ARGUMENT past the frames or the frame's columns. */
litryn_result litryn_publishing_column_edges_at(const litryn_publishing *, size_t frame,
                                                size_t column, litryn_publishing_column_edges *);
/* A node's effect: its own row, else the neutral effect (the identity map, no clip, mask, opacity,
 * blend, shade, box, fit or arrangement) every node with none of its own shares. */
const litryn_publishing_effect *litryn_publishing_node_effect(const litryn_publishing_view *,
                                                              const litryn_publishing_node *);
/* What node `n`, of effect `e`, is scaled by on each axis where the effect says it is: as written,
 * or for a use given a width or height what makes its artwork that size. */
const litryn_quantity_rational *
litryn_publishing_node_scale(const litryn_publishing_placement *placements,
                             const litryn_publishing_node *n, const litryn_publishing_effect *e);
/* The document layer of node `n`: its own, or of a decoration, which paints on its artwork's, the
 * lowest of those. LITRYN_PUBLISHING_LAYER_DEFAULT for the default layer. */
unsigned litryn_publishing_node_layer(const litryn_publishing_view *,
                                      const litryn_publishing_node *);
/* An object's text wrap, whatever its kind: none, as written by nothing, where it has none. */
const litryn_publishing_wrap *litryn_publishing_node_wrap(const litryn_publishing_view *,
                                                          const litryn_publishing_node *);
/* Whether text can follow node `at`'s outline (LANGUAGE "Text wrap", 3158): a drawn shape's, a
 * picture's with pixels or a group's of these, in a page's tree and under no clip or mask. */
bool litryn_publishing_outline_followed(const litryn_publishing *, size_t at);
/* Node `at`'s wrap gap as an option writes it, with its NUL: one length for four sides alike,
 * else the record of its edges (`(top: 2pt, left: 3mm)`), each in the unit the object's options
 * use (litryn_form_unit); empty for none. */
litryn_result litryn_publishing_wrap_gap_text(const litryn_publishing *, size_t at, char *out,
                                              size_t size);
/* A drawn shape's text wrap: its own row, else none, as written by nothing. */
const litryn_publishing_wrap *litryn_publishing_shape_wrap(const litryn_publishing_view *,
                                                           const litryn_publishing_graphic *);
/* A drawn shape's or a frame paint's rare parts: its rows, each the neutral part where it has
 * none. */
litryn_publishing_part_view litryn_publishing_graphic_parts(const litryn_publishing_view *,
                                                            const litryn_publishing_graphic *);
/* The segments the graphic is drawn along, `*count` of the view's path table from `*first`,
 * relative to its x and y: a path's own, a line's with a turn, or its declared outline's. *along is
 * false for any other, whose lengths are all of its geometry. */
litryn_result litryn_publishing_graphic_segments(const litryn_publishing_view *,
                                                 const litryn_publishing_graphic *, bool *along,
                                                 size_t *first, size_t *count);
/* The parts held beside a graphic, as read. */
litryn_publishing_part_view litryn_publishing_parts_read(const litryn_publishing_parts *);
/* Exact original source and authored owner association; no same-byte substitute.
 * The original inputs must still be alive for this operation. */
litryn_result litryn_publishing_check_source(const litryn_publishing *, const litryn_source *,
                                             litryn_source_id, const litryn_authored_result *);
litryn_result litryn_publishing_bind(const litryn_publishing *, const litryn_source *,
                                     litryn_source_id, const litryn_authored_result *, size_t story,
                                     litryn_authored_handle *);

/* Whether `node` is the `\\body` of story `story`'s text (LANGUAGE §3, "Inside an artwork's
 * story or frame: the text of the use being drawn"): a bare `\\body` call written anywhere in the
 * own text of an artwork's frame, never in the use's body it shows (a `\\body` there stays
 * unknown). It is a scope that changes nothing, whose one body `*shown` is the use's body; null
 * for a use or decoration without one, which shows nothing there. `source` holds the text's
 * bytes (its name is read there). */
litryn_result litryn_publishing_text_body(const litryn_publishing *, const litryn_source *,
                                          litryn_source_id, const litryn_authored_result *,
                                          size_t story, litryn_authored_handle node, bool *out,
                                          litryn_authored_handle *shown);

/* Whether `node` is a string input's name written in story `story`'s text (LANGUAGE §3): a bare
 * call named like a string input of the artwork whose frame repeats that text, written in the
 * frame's own text. `*text` is then the string its use or decoration gives it, else its default,
 * borrowed from the graph. */
litryn_result litryn_publishing_text_input(const litryn_publishing *, const litryn_source *,
                                           litryn_source_id, const litryn_authored_result *,
                                           size_t story, litryn_authored_handle node, bool *out,
                                           const char **text);

/* Resolve a current named Style: *style is its row in the view. Its chain, nearest first, is that
 * row and each `base` row after it, acyclic and of any length; each row's `properties` is its
 * borrowed property record, null for a library's style (read its typed values through the view's
 * chain instead). The optional paragraph output copies inherited leading and spacing values.
 * Requires the original source/authored association. No evaluation/allocation.
 * Missing names and stale owners refuse with unchanged caller outputs. */
litryn_result litryn_publishing_named_style(const litryn_publishing *, const litryn_source *,
                                            litryn_source_id, const litryn_authored_result *,
                                            const char *name, size_t *style,
                                            litryn_publishing_paragraph *paragraph);

/* Set or clear a text owner's starting style, its `text-style:` (LANGUAGE §6): written after
 * the owner's other options, replaced, or removed with its comma. Empty style means none; an
 * equal one is a no-op. The text stays byte-exact. */
litryn_result litryn_publishing_story_style(const litryn_publishing *, const litryn_source *,
                                            litryn_source_id, litryn_u64 revision,
                                            const char *object, const char *style, char *bytes,
                                            size_t capacity, litryn_source_edit out[2],
                                            size_t *count);

/* The problem code (LITRYN_PUBLISHING_HINT_PROBLEM_BASE + hint) a named paper was refused with on
 * paginate `sequence`: a comment in the `width:` or `height:` it replaces; zero for none. */
unsigned litryn_publishing_paper_problem(const litryn_publishing *, const litryn_source *,
                                         litryn_u64 revision, const char *sequence);

/* Change one flow length (sequence_field order; `columns` its typed unit, litryn_publishing_unit,
 * as for a bleed edge) or, with field ==
 * LITRYN_PUBLISHING_SEQUENCE_LENGTHS, its column count, or with that field + 1 its
 * `column-balance`, on when `columns` is 1 (written true) and off when 0 (removed), or with that
 * field + 2 to + 5 one edge of its own `bleed:` (top, right, bottom, left; LANGUAGE §7), an
 * edge an inside or outside entry decides refused, or with that field + 6 its `size:`, `columns`
 * a named paper 1 to 8 (a3, a4, a5, a6, b5, letter, legal, tabloid) or 0 to remove it; where the
 * paginate writes `width:` or `height:` (which stand beside no `size:`) a paper replaces them in
 * one edit, a comment in them refused (litryn_publishing_paper_problem). The
 * whole body must stay positive. Replaces the value, or inserts the field when it was an omitted
 * default. */
litryn_result litryn_publishing_sequence_set(const litryn_publishing *, const litryn_source *,
                                             litryn_source_id, litryn_u64 revision,
                                             const char *sequence, unsigned field,
                                             litryn_quantity_length value, unsigned columns,
                                             char *bytes, size_t capacity, litryn_source_edit *);

/* A new style's starting values, each written only when its bit is in `written`: the size and the
 * three paragraph lengths as positive exact absolute lengths (space before and after may be zero),
 * a weight from 1 to 1000, italic, a language tag, break-before (as
 * litryn_publishing_style_paragraph's choice), keep-with-next (any count), orphans and widows
 * (0 to 8), then
 * the composition options, already spelled by litryn_composition_options_text (compact). */
typedef enum litryn_publishing_style_value
{
    LITRYN_PUBLISHING_STYLE_SIZE,
    LITRYN_PUBLISHING_STYLE_LANGUAGE,
    LITRYN_PUBLISHING_STYLE_WEIGHT,
    LITRYN_PUBLISHING_STYLE_ITALIC,
    LITRYN_PUBLISHING_STYLE_LEADING,
    LITRYN_PUBLISHING_STYLE_SPACE_BEFORE,
    LITRYN_PUBLISHING_STYLE_SPACE_AFTER,
    LITRYN_PUBLISHING_STYLE_BREAK_BEFORE,
    LITRYN_PUBLISHING_STYLE_KEEP_WITH_NEXT,
    LITRYN_PUBLISHING_STYLE_ORPHANS,
    LITRYN_PUBLISHING_STYLE_WIDOWS,
    LITRYN_PUBLISHING_STYLE_VALUE_COUNT
} litryn_publishing_style_value;

typedef struct litryn_publishing_style_values
{
    unsigned written; /* 1 << litryn_publishing_style_value */
    litryn_quantity_length size, leading, space_before, space_after;
    unsigned weight, break_before, keep_with_next, orphans, widows;
    bool italic;
    const unsigned char *language;
    size_t language_length;
    const char *composition; /* NUL-terminated; empty or NULL writes none */
} litryn_publishing_style_values;

/* Only an unused direct named style, with complete symbol evidence and no selector. */
litryn_result litryn_publishing_delete_style(const litryn_publishing *, const litryn_source *,
                                             litryn_source_id, litryn_u64 revision,
                                             const char *style, litryn_source_edit *);

/* Duplicate a direct named style without a selector. The declaration's exact bytes with
 * a fresh suffix on its name and a separating line ending fit in its length plus 32 bytes. */
litryn_result litryn_publishing_duplicate_style(const litryn_publishing *, const litryn_source *,
                                                litryn_source_id, litryn_u64 revision,
                                                const char *style, char *bytes, size_t capacity,
                                                litryn_source_edit *);

/* A new named style's whole declaration, `\\style(...)` as given, placed as
 * litryn_publishing_create_style places one, with the line endings around it in `bytes`, which
 * needs room for the declaration and four line endings. A name that is no identifier, or is
 * declared, refuses. */
litryn_result litryn_publishing_style_declare(const litryn_publishing *, const litryn_source *,
                                              litryn_source_id, litryn_u64 revision,
                                              const char *style, const char *declaration,
                                              size_t length, char *bytes, size_t capacity,
                                              litryn_source_edit *);

/* Create one document-local named style holding exactly the given values; everything else, the
 * font family among them, inherits. Existing names refuse. Exact source association and quota
 * checks precede output. */
litryn_result litryn_publishing_create_style(const litryn_publishing *, const litryn_source *,
                                             litryn_source_id, litryn_u64 revision,
                                             const char *style,
                                             const litryn_publishing_style_values *, char *, size_t,
                                             litryn_source_edit *, bool compact);

typedef struct litryn_publishing_style_plan
{
    litryn_source_edit edits[2]; /* Selected binding/value plus one owned separator. */
    size_t count;
} litryn_publishing_style_plan;

/* Private shared record-span planner for the publishing/schema owners. Callers
 * must first establish original source/authored association and supply certified
 * local record/value/binding/comma origins, never inherited suppliers. This
 * creates edits only; it grants no authority and commits nothing. */
/* The styles whose `for:` matches an element of `command` (with its level, 0 if none, and kind,
 * "" if none): most specific first, then the document's own before a library's, then later
 * declarations first. At most `capacity` indices; *count is the number that match. */
litryn_result litryn_publishing_for_styles(const litryn_publishing *, const char *command,
                                           unsigned level, const char *kind, size_t *out,
                                           size_t capacity, size_t *count);

/* Property options written on an element (LANGUAGE §6, resolution step 1): the paragraph
 * properties a \\heading, \\list, \\item, \\caption, \\quote or \\block writes among its own
 * options, and the `indent-next` of a \\figure, \\table, \\equation, \\verbatim or \\contents,
 * read as a style's are when the graph is built. True with *out set when `node` wrote
 * any; typography reads the element's text, box and composition options from its call. */
bool litryn_publishing_element_paragraph(const litryn_publishing *, litryn_authored_handle node,
                                         litryn_publishing_paragraph *out);

/* One field of a record written as `name: spelling`, or removed for `inherit`: at most two edits,
 * what they insert written into `bytes`, which holds `capacity` bytes and is the caller's room for
 * the spelling however long (LITRYN_ERROR_LIMIT when it is too small). */
litryn_result litryn_publishing_record_plan(
    const litryn_source *, litryn_u64 revision, litryn_authored_origin owner,
    litryn_authored_origin record, const litryn_authored_origin *values,
    const litryn_authored_origin *bindings, size_t fields, unsigned specified, size_t field,
    bool inherit, bool quoted, const char *record_name, const char *name, const char *spelling,
    char *bytes, size_t capacity, litryn_publishing_style_plan *);

typedef struct litryn_publishing_property_change
{
    litryn_presentation_property field;
    bool inherit, boolean;
    litryn_quantity_length size; /* UI assignment uses positive exact absolute size. */
    const unsigned char *text;   /* Family/language, strict UTF-8, of any length. */
    size_t length;
    unsigned unit; /* The size's unit as typed (litryn_publishing_unit), DERIVED for none. */
} litryn_publishing_property_change;

/* A text property's value as a style or a paragraph writes it (LANGUAGE §5, §6), checked as
 * litryn_publishing_style_property checks it: a size in inches, a colour as a record or a paint's
 * name, a family or language quoted (a `font-family` list of several as a list of them), every
 * other value as its spelling. Appended to `spelling` whole, however long; a refusal leaves it as
 * it was. */
litryn_result litryn_publishing_property_spelling(litryn_publishing_property_change,
                                                  litryn_spelling *spelling);

/* Checked literal property assignment/reset. Uses existing property validation;
 * family/language are safely quoted, never interpreted as source. Unchanged
 * canonical spelling is a no-op; other equivalent spellings may canonicalize
 * the selected value once. Comments outside the changed binding stay exact. */
litryn_result litryn_publishing_style_property(const litryn_publishing *, const litryn_source *,
                                               litryn_source_id, litryn_u64 revision,
                                               const char *style, litryn_publishing_property_change,
                                               char *bytes, size_t capacity,
                                               litryn_publishing_style_plan *);

/* Name a style's first-line style (LANGUAGE §4), `first-line-style: named`, or remove it
 * (named NULL), as litryn_publishing_style_paragraph writes a value: refused for a library's style,
 * and for a name that is no declared style the first line can take. One record edit. */
litryn_result litryn_publishing_style_first_line(const litryn_publishing *, const litryn_source *,
                                                 litryn_source_id, litryn_u64 revision,
                                                 const char *style_id, const char *named,
                                                 char *bytes, size_t capacity,
                                                 litryn_publishing_style_plan *out);
/* A paragraph field's option name, `space-before`; NULL for none. */
const char *litryn_publishing_paragraph_field_name(litryn_publishing_paragraph_field);

/* A first line's style as a paragraph writes it (LANGUAGE §4, §6): `named`, a declared style that
 * sets only text the line can take, as litryn_publishing_style_first_line checks it, appended
 * to *spelling whole. */
litryn_result litryn_publishing_first_line_spelling(const litryn_publishing *, const char *named,
                                                    litryn_spelling *spelling);

/* A paragraph field's value as a style or a paragraph writes it (LANGUAGE §4, §6), checked as
 * litryn_publishing_style_paragraph checks it: a length in the unit it was typed in (a length's
 * `choice` is that litryn_publishing_unit, DERIVED for none), a count, a break or a Boolean.
 * Leading also takes a pure positive em length, choice DERIVED, kept relative to the paragraph.
 * Tab stops, a drop cap's style, the first line's style and a list's marker are refused: each is
 * written elsewhere. NUL-terminated. */
litryn_result litryn_publishing_paragraph_spelling(const litryn_publishing *,
                                                   litryn_publishing_paragraph_field,
                                                   litryn_quantity_length value, unsigned choice,
                                                   char spelling[64]);
/* Set one declaration-local paragraph value, or remove its override to inherit.
 * The changed value/binding must be comment-free; unrelated comments and bytes
 * remain exact. Missing records/fields are inserted without serializing a style.
 * An explicit value equal to an inherited value still creates an override; an
 * equal already-declared value is a no-op. No script, allocation or commitment.
 * Original Source/id/revision must match; outputs/storage are unchanged on errors. */
litryn_result litryn_publishing_style_paragraph(const litryn_publishing *, const litryn_source *,
                                                litryn_source_id, litryn_u64 revision,
                                                const char *style,
                                                litryn_publishing_paragraph_field field,
                                                bool inherit, litryn_quantity_length value,
                                                unsigned choice, char *bytes, size_t capacity,
                                                litryn_publishing_style_plan *);

typedef struct litryn_publishing_geometry_plan
{
    litryn_source_edit edit; /* Of its options, from the first that changes to the last. */
    size_t count;            /* 1, or 0 where nothing changes. */
} litryn_publishing_geometry_plan;

/* Source-only geometry intention. Expected original source/id/revision must match
 * the graph; identity is not visual authority. Selected exact values are validated
 * together, so a resize need not pass through invalid intermediate geometry.
 * The edit (litryn_options_plan's) borrows caller byte storage. Equal
 * values produce none. Caller commits it through its existing journal.
 * No source is changed here. Comment-bearing changed expressions refuse.
 * `fields` selects lengths, by litryn_publishing_frame_field, in its low sixteen bits; the bits
 * above are their typed unit (litryn_publishing_unit). An inset's edges are given all four alike,
 * written as one length, or one alone, written as litryn_options_edge_side writes it. All outputs,
 * including caller byte storage, remain unchanged on failure. */
litryn_result litryn_publishing_frame_geometry(
    const litryn_publishing *, const litryn_source *, litryn_source_id, litryn_u64 revision,
    const char *object, unsigned fields,
    const litryn_quantity_length asked[LITRYN_PUBLISHING_FRAME_LENGTHS], char *bytes,
    size_t capacity, litryn_publishing_geometry_plan *, litryn_form_given);

typedef struct litryn_publishing_page_plan
{
    litryn_source_edit *edits; /* One per moved unit at most, owned like bytes. */
    size_t count, capacity;
    unsigned char *bytes;
    size_t length;
    litryn_allocator allocator;
    /* Refused because a unit to move is declared in another file of a book (LANGUAGE §7): only
     * the session's own file's units move, among their own places; the others stand. */
    bool included;
} litryn_publishing_page_plan;

/* Complete permutation of page-order units (declared page and declared flow
 * IDs, as page_units lists them), with exact source records copied before any
 * mutation. Record-internal comments move; separator gaps remain byte-exact.
 * Stable IDs, frame references and story/thread order are unchanged. The plan
 * owns its insertion arena until destroy; edits are in original source order.
 * Original Source/revision and a complete unique permutation are required even
 * for a no-op. Failure leaves *out unchanged, except `included` (another file's unit
 * would move). Apply through the shared journal;
 * page indices and publication-bound authority must be derived anew afterward. */
litryn_result litryn_publishing_reorder_pages(litryn_allocator, const litryn_publishing *,
                                              const litryn_source *, litryn_source_id,
                                              litryn_u64 revision, const char *const *order,
                                              size_t count, litryn_publishing_page_plan *);
void litryn_publishing_page_plan_destroy(litryn_publishing_page_plan *);

typedef struct litryn_publishing_arrange_plan
{
    litryn_vector edits, bytes;
    /* In a book (LANGUAGE §7), the other files' edits a rename of the session's own record
     * makes with it, in one book transaction: litryn_source_edit by file, then offset, with each
     * one's source entry (litryn_u32) parallel in `file_entries`; both empty in one file. Their
     * inserted bytes are in `bytes`. */
    litryn_vector file_edits, file_entries;
} litryn_publishing_arrange_plan;

void litryn_publishing_arrange_plan_destroy(litryn_publishing_arrange_plan *);

/* The checked tree actions behind the Layers panel and SDK. One complete plan, one Undo step;
 * a refusal names its reason and changes nothing. Unrelated bytes are exact. */
typedef enum litryn_publishing_tree_action_kind
{
    LITRYN_PUBLISHING_TREE_MOVE,      /* ids[0] into `target` (empty: its body) before `before`. */
    LITRYN_PUBLISHING_TREE_GROUP,     /* Contiguous direct siblings into a new group; no name. */
    LITRYN_PUBLISHING_TREE_UNGROUP,   /* ids[0]: children replace it, in order. */
    LITRYN_PUBLISHING_TREE_RENAME,    /* ids[0] to `name`, with next and before references. */
    LITRYN_PUBLISHING_TREE_TRANSLATE, /* (dx, dy) to each placed object selected, once. */
    LITRYN_PUBLISHING_TREE_DELETE,    /* The selected subtrees; frame links repaired. */
    LITRYN_PUBLISHING_TREE_FRONT,     /* ids[0] last among its siblings. */
    LITRYN_PUBLISHING_TREE_BACK,      /* ids[0] first among its siblings. */
    LITRYN_PUBLISHING_TREE_SET,       /* ids[0]: set one composition field; see tree_field. */
    LITRYN_PUBLISHING_TREE_MATERIALIZE, /* ids[0]: a boolean outline's rings as a \\path. */
    /* ids[0], a drawn shape or image: copy its own bytes, every option kept, moving (dx, dy)
     * as TRANSLATE would. Insert just after the leaf, outside its own fit or crop window. */
    LITRYN_PUBLISHING_TREE_COPY,
    /* The mask tool (LANGUAGE §10): ids[0] painted through artwork `name`. A group takes
     * `mask:`; a leaf its group's, when that group holds it alone, else a new `\\group(mask:)`
     * wrapping it. `clear` removes the mask from the group so found. */
    LITRYN_PUBLISHING_TREE_MASK,
    /* A master page applied (LANGUAGE §4, GUI only): designed page ids[0]'s content copied
     * into designed page `target`, each copied id made unique, a frame of a story joining the
     * end of its `through:`; its own `decorations:` becomes the target's. */
    LITRYN_PUBLISHING_TREE_PAGE_COPY,
    /* Detach a decoration copy (LANGUAGE §7): artwork `name`, the last decoration of designed
     * page `target`, becomes the page's own content where it painted, and leaves its list. */
    LITRYN_PUBLISHING_TREE_DETACH,
    /* A page deleted (the Pages panel's Delete Page): designed page `target` and everything it
     * holds go with its whole declaration; a frame on it leaves its story's `through:` list as a
     * deleted frame does, the story's text running on through its other frames. A generated or
     * blank page is derived; one of a spread's only two pages is refused. */
    LITRYN_PUBLISHING_TREE_PAGE_DELETE,
    /* Transform or apply a visual effect to one frame, graphic or image. Reuse its
     * single-child group or put a new one around it. The field and value are as for SET. */
    LITRYN_PUBLISHING_TREE_TRANSFORM,
    /* Where a line starts and ends (LANGUAGE "Lines between objects"), ids[0]'s or, with no id, a
     * new one's on page `target`: of `specified` bit 0 its start, `name` the object it is tied to
     * as the option spells it (`check.left`, `#4.left` for node 4), or empty for the place dx, dy;
     * bit 1 its end, `before` or the place width, height; a new line is given both. Places are in
     * the coordinates the line stands in, and an end left out stays where it is. An object without
     * a name takes one, its command's with a number, and a new line between two objects is written
     * in the nearest group round both. */
    LITRYN_PUBLISHING_TREE_TIE,
    /* The image tools (litryn_publishing_image_frame): image ids[0]'s group, or a new one wrapping
     * it. FIT_ONCE writes its fitted group's fit as the image's own x, y and width; CROP gives
     * the group the box dx, dy, width, height with clip: bounds and no fit, and the image
     * `placed` (x, y, width), all in crop space; FIT sets `name` (contain, cover, stretch) with
     * `content_align`, or `clear` removes them. */
    LITRYN_PUBLISHING_TREE_IMAGE_FIT_ONCE,
    LITRYN_PUBLISHING_TREE_IMAGE_CROP,
    LITRYN_PUBLISHING_TREE_IMAGE_FIT
} litryn_publishing_tree_action_kind;

/* Wire values: the editor words each one. */
typedef enum litryn_publishing_tree_refusal
{
    LITRYN_PUBLISHING_TREE_ACCEPTED,
    LITRYN_PUBLISHING_TREE_UNKNOWN,       /* No such node in this revision. */
    LITRYN_PUBLISHING_TREE_DERIVED,       /* A derived or read-only member: edit its source. */
    LITRYN_PUBLISHING_TREE_NOT_GROUP,     /* The node or target must be a group. */
    LITRYN_PUBLISHING_TREE_CROSS_OWNER,   /* Another page, occurrence or shared tree. */
    LITRYN_PUBLISHING_TREE_CYCLE,         /* A group into its own subtree. */
    LITRYN_PUBLISHING_TREE_NOT_SIBLINGS,  /* The selection or `before` has another parent. */
    LITRYN_PUBLISHING_TREE_NONCONTIGUOUS, /* Something paints between the selected siblings. */
    LITRYN_PUBLISHING_TREE_ANCESTOR,      /* A node together with its ancestor. */
    LITRYN_PUBLISHING_TREE_DUPLICATE,     /* A node listed twice. */
    LITRYN_PUBLISHING_TREE_DEPTH,         /* Past the group depth bound. */
    LITRYN_PUBLISHING_TREE_REFERENCED,    /* Something else names it, where no rename reaches. */
    LITRYN_PUBLISHING_TREE_NAME_INVALID,  /* Not a valid id. */
    LITRYN_PUBLISHING_TREE_NAME_TAKEN,    /* Another object or group has the name. */
    LITRYN_PUBLISHING_TREE_COMMENT,       /* A value to replace or remove holds a comment. */
    LITRYN_PUBLISHING_TREE_GEOMETRY,      /* A member would have invalid geometry. */
    LITRYN_PUBLISHING_TREE_EMPTY,         /* No selection, or more than the action takes. */
    LITRYN_PUBLISHING_TREE_STALE,         /* Not the graph of this source revision. */
    LITRYN_PUBLISHING_TREE_EFFECT,      /* Its transform, clip, mask or opacity has no flat form. */
    LITRYN_PUBLISHING_TREE_COORDINATES, /* The two spaces differ by more than a translation. */
    LITRYN_PUBLISHING_TREE_NOT_SHARED,  /* Not a leaf this action applies to. */
    LITRYN_PUBLISHING_TREE_RELATIONSHIP,  /* The field reads a shared value: change it or fix it. */
    LITRYN_PUBLISHING_TREE_VALUE_INVALID, /* The proposed definition would not resolve. */
    LITRYN_PUBLISHING_TREE_NO_FIT,        /* Fit once: no group fits the image in proportion. */
    /* The document includes files (LANGUAGE §7): its preview edits nothing until each edit is
     * known to stay in the main file; edit the main file in Source, an included file alone. */
    LITRYN_PUBLISHING_TREE_INCLUDED,
    /* A copy (master page, detach) would leave the source it reads: an artwork's inputs or
     * `\\body`, a frame of the artwork's own story, an id it cannot rename. Copy it in Source. */
    LITRYN_PUBLISHING_TREE_NOT_COPYABLE,
    /* Detach: a later decoration paints over this one; detach that one first. */
    LITRYN_PUBLISHING_TREE_DECORATION_ORDER,
    /* `layer:` is written on the object itself, so no group may wrap it here. */
    LITRYN_PUBLISHING_TREE_LAYERED,
    /* A spread holds two or more pages: one of its only two is not deleted alone. */
    LITRYN_PUBLISHING_TREE_SPREAD
} litryn_publishing_tree_refusal;

typedef enum litryn_publishing_tree_field
{
    LITRYN_PUBLISHING_TREE_FIELD_POSITION,
    LITRYN_PUBLISHING_TREE_FIELD_ROTATION,
    LITRYN_PUBLISHING_TREE_FIELD_SCALE,
    LITRYN_PUBLISHING_TREE_FIELD_ORIGIN,
    LITRYN_PUBLISHING_TREE_FIELD_CLIP,
    LITRYN_PUBLISHING_TREE_FIELD_MASK,
    LITRYN_PUBLISHING_TREE_FIELD_OPACITY,
    LITRYN_PUBLISHING_TREE_FIELD_MATRIX, /* Only ever cleared: a matrix is written by reparenting.
                                          */
    LITRYN_PUBLISHING_TREE_FIELD_BOX,    /* A group's width and height, together. */
    LITRYN_PUBLISHING_TREE_FIELD_FIT,
    LITRYN_PUBLISHING_TREE_FIELD_CONTENT_ALIGN,
    LITRYN_PUBLISHING_TREE_FIELD_BLEND, /* `name` a blend mode's (litryn_publishing_blend_name). */
    /* A shadow's or a glow's part (LANGUAGE §5), `specified` which: 0 paint (`name` a colour's
     * name, or empty for `rgb` as an (r:, g:, b:) record), 1 offset (dx, dy; a shadow's only), 2
     * blur (`width`, positive), 3 opacity (`ratio[0]`, 0 to 1), each merged into the written
     * option as a stroke part is, `clear` taking the part back to its default; 4 the effect
     * itself: set adds it with its defaults where it is not written, clear removes it. */
    LITRYN_PUBLISHING_TREE_FIELD_SHADOW,
    LITRYN_PUBLISHING_TREE_FIELD_GLOW,
    LITRYN_PUBLISHING_TREE_FIELD_FEATHER, /* A positive length in `width`. */
    /* An object's or a decoration's text wrap (LANGUAGE "Text wrap"), written as an object's in
     * text is (litryn_object_options_plan): `name` its kind, its gap's length or its side as
     * spelled, and `clear` what it has when it writes none. A gap is all round it, or at the edge
     * `specified` counts from 1 (litryn_publishing_edge_name). Whether the object
     * takes it is the language's to say: the edited source has a problem there. */
    LITRYN_PUBLISHING_TREE_FIELD_WRAP,
    LITRYN_PUBLISHING_TREE_FIELD_WRAP_GAP,
    LITRYN_PUBLISHING_TREE_FIELD_WRAP_SIDE,
    /* `skew:` x and y angles (LANGUAGE §5) in `ratio`, counter-clockwise degrees below 90 in
     * magnitude. A zero y angle writes x alone. `clear` removes the entire field. */
    LITRYN_PUBLISHING_TREE_FIELD_SKEW,
    /* `arrange:` (LANGUAGE §5), `name` row, column or grid: a grid with no count is written
     * `columns: 2` too, and a row or column loses the count; `clear` removes it with its count
     * and gap. `columns:` and `rows:` a grid's count, a whole number from 1 in `ratio[0]`, each
     * written in place of the other; a count is never cleared alone. `gap:` a length of zero or
     * more in `width`; `clear` removes it. Each needs what it belongs to. */
    LITRYN_PUBLISHING_TREE_FIELD_ARRANGE,
    LITRYN_PUBLISHING_TREE_FIELD_COLUMNS,
    LITRYN_PUBLISHING_TREE_FIELD_ROWS,
    LITRYN_PUBLISHING_TREE_FIELD_GAP,
    /* The named object style of a frame, drawn shape, image, group or artwork use. */
    LITRYN_PUBLISHING_TREE_FIELD_STYLE,
    /* An authored frame ignores wraps. Clear removes the flag. */
    LITRYN_PUBLISHING_TREE_FIELD_WRAP_IGNORE,
    /* Page image alt text: name is UTF-8, empty for decoration, clear for unspecified. */
    LITRYN_PUBLISHING_TREE_FIELD_ALT,
    /* How a line goes and where its label stands (LANGUAGE "Lines with right angles",
     * "Labels on lines"), written as a line's in text is (litryn_object_options_plan): `name` as
     * spelled, and `clear` takes the option out. Whether the line takes it is the language's to
     * say. */
    LITRYN_PUBLISHING_TREE_FIELD_ROUTE,
    LITRYN_PUBLISHING_TREE_FIELD_TURN_AT,
    LITRYN_PUBLISHING_TREE_FIELD_CORNER,
    LITRYN_PUBLISHING_TREE_FIELD_LABEL_AT,
    LITRYN_PUBLISHING_TREE_FIELD_LABEL_SIDE,
    LITRYN_PUBLISHING_TREE_FIELD_LABEL_STYLE,
    /* A label on a line that has none, its text empty; `clear` takes a line's label with the
     * options that say where it stands. */
    LITRYN_PUBLISHING_TREE_FIELD_LABEL,
    /* Which sizes a frame takes from its text, `name` none, width, height or both: a size so taken
     * is written by no option, and one no longer taken as it stands. The edge it grows from stays:
     * `name` up its bottom, and `clear` its top. */
    LITRYN_PUBLISHING_TREE_FIELD_AUTO_SIZE,
    LITRYN_PUBLISHING_TREE_FIELD_GROW,
    LITRYN_PUBLISHING_TREE_FIELD_COUNT
} litryn_publishing_tree_field;

typedef struct litryn_publishing_tree_request
{
    litryn_publishing_tree_action_kind action;
    const char *const *ids; /* An id, or #N: the Nth node of this revision. */
    size_t count;
    const char *target, *before, *name; /* NULL as empty; any length. */
    litryn_quantity_length dx, dy;      /* Signed, absolute. */
    bool compact;                       /* Generated source format, as other generation planners. */
    litryn_form_given given;            /* TRANSLATE, COPY and IMAGE_CROP: how dx, dy and the crop's
                                         * lengths came. TIE: as any, its places are written to the
                                         * nearest step of their unit. */
    /* TREE_SET: one composition field of a group, or `clear` to remove it. dx, dy carry translate
     * and origin, and with width, height an inline rectangular clip; width, height alone the box;
     * `name` a named clip or mask, `bounds` for the box as clip, a fit (`contain`, `cover`,
     * `stretch`), a content-align position or a blend mode; `ratio` rotate and skew (degrees),
     * scale (x, y) and opacity; for `shadow` and `glow`, `specified` is the part (0 paint, 1
     * offset, 2 blur, 3 opacity, 4 the option itself) and `rgb` a paint given as channels; `clear`
     * removes the field or that part. */
    litryn_publishing_tree_field field;
    bool clear;
    litryn_quantity_rational ratio[2];
    litryn_quantity_length width, height;
    unsigned specified;
    unsigned rgb[3];
    litryn_quantity_length placed[3]; /* TREE_IMAGE_CROP: the image's x, y and width. */
    unsigned content_align;           /* TREE_IMAGE_FIT: a position 0 to 8 (4 the centre). */
    /* In a book, its other files' Sources by source entry (entry k at k - 1), which a rename
     * reads and edits with the session's own file; an entry without one refuses `included`. */
    const litryn_source *const *files;
    size_t file_count;
    /* What the graph was made from: a rename follows the \\ref and \\link that lead to the object,
     * and refuses a name they or an element of the text have. NULL follows none. */
    const struct litryn_authored_result *authored;
} litryn_publishing_tree_request;

/* An exact value's readable spelling, for an explanation; never parsed back. */
int litryn_publishing_value_spell(const litryn_quantity *value, char *out, size_t size);
/* A number as `%g` spells it, NUL-terminated within `size`, with a full stop for its point in
 * every locale; its length, or -1. */
int litryn_publishing_number_text(char *out, size_t size, double value);
/* Takes the next bytes of a text; false stops its writer. */
typedef bool (*litryn_publishing_text_fn)(void *user, const void *bytes, size_t length);
/* A shared value as the editor shows it, whole, in pieces: a quantity as it spells, a colour as
 * its record, `(r: 180, g: 80, b: 40)`, a gradient as CSS draws it,
 * `linear-gradient(0deg, #1f4e79 0%, #decba4 100%)`, its angle turned to CSS's, its stops read in
 * `stops`, its graph's. False when `write` refused a piece. */
bool litryn_publishing_value_write(const litryn_stop_table *stops,
                                   const litryn_publishing_value *value,
                                   litryn_publishing_text_fn write, void *user);

/* Whether these bytes read a shared value. No planner overwrites such a field: it refuses, and
 * the author chooses between changing the definition and replacing the relationship. */
bool litryn_publishing_reads_value(const litryn_publishing *, litryn_authored_origin field);

/* A face a new \\font declares: its family, its file's project path, and `weight:` (100 to 900)
 * and `width:` (thousandths of the normal width) where written, zero where not, and `italic:
 * true` where italic (litryn_font_file_describe gives a file's own). */
typedef struct litryn_publishing_new_face
{
    const char *family, *path;
    unsigned weight, width;
    bool italic;
    /* The face of a collection (`.ttc`, `.otc`), whose \font always says `index:`. */
    litryn_u32 index;
} litryn_publishing_new_face;

/* One \\font for each face, in order, one to a line, after the last declaration: one edit. The
 * caller supplies each file at its path and proves the result resolves. */
litryn_result litryn_publishing_font_add(const litryn_publishing *, const litryn_source *,
                                         litryn_source_id, litryn_u64 revision,
                                         const litryn_publishing_new_face *faces, size_t count,
                                         char *bytes, size_t capacity, litryn_source_edit *out);

/* Change the shared definition: the value's expression, or a new \\let after the last
 * declaration when `value_id` names none. A library's refuses: it is edited in the library. The
 * caller proves the result still resolves. An unchanged spelling is an empty edit. */
litryn_result litryn_publishing_value_set(const litryn_publishing *, const litryn_source *,
                                          litryn_source_id, litryn_u64 revision,
                                          const char *value_id, const char *expression,
                                          size_t expression_length, char *bytes, size_t capacity,
                                          litryn_source_edit *out);

/* The value the field whose expression starts at `start` gives now, as a fixed value is written
 * (a length in the unit its call uses, litryn_form_length): a field the graph reads by a
 * shared value or a value function, or any option's value written as an expression, a text
 * property's too, evaluated with the graph's values. `*at` is the expression's bytes. A literal,
 * a comment in the expression, or a value with no single literal refuses. */
litryn_result litryn_publishing_value_given(const litryn_publishing *, const litryn_source *,
                                            litryn_source_id, litryn_u64 revision, size_t start,
                                            char *out, size_t size, litryn_authored_origin *at);

/* Replace one relationship with a local fixed value: the field whose expression starts at
 * `start` takes the exact value it has now (litryn_publishing_value_given). Nothing moves; the
 * declaration stays. */
litryn_result litryn_publishing_value_fix(const litryn_publishing *, const litryn_source *,
                                          litryn_source_id, litryn_u64 revision, size_t start,
                                          char *bytes, size_t capacity, litryn_source_edit *out);

litryn_result litryn_publishing_tree_action(litryn_allocator, const litryn_publishing *,
                                            const litryn_source *, litryn_source_id,
                                            litryn_u64 revision,
                                            const litryn_publishing_tree_request *,
                                            litryn_publishing_arrange_plan *,
                                            litryn_publishing_tree_refusal *);

typedef struct litryn_publishing_thread_plan
{
    litryn_source_edit
        *edits; /* Owned, one per frame at most: litryn_publishing_thread_plan_destroy. */
    size_t count, capacity;
    litryn_allocator allocator;
} litryn_publishing_thread_plan;

void litryn_publishing_thread_plan_destroy(litryn_publishing_thread_plan *);

/* Reorder all existing frames of exactly one story in one source transaction.
 * The order must be a complete permutation: no missing, duplicate or foreign
 * frame. Page/paint order and story bytes do not change. Empty unplaced stories
 * accept an empty no-op. Like geometry, output/storage are untouched on refusal;
 * edits are in source order and borrow caller storage until journal commitment. The plan's edit
 * list is allocated with the graph's allocator and owned by the caller on success. */
litryn_result litryn_publishing_thread(const litryn_publishing *, const litryn_source *,
                                       litryn_source_id, litryn_u64 revision, const char *story,
                                       const char *const *order, size_t count, char *bytes,
                                       size_t capacity, litryn_publishing_thread_plan *);

typedef struct litryn_publishing_frame_create
{
    /* NULL as empty. Empty id chooses the first free frameN. Empty story creates an empty
     * storyN in this same plan and requires empty after. Otherwise an empty after inserts
     * at the named story's head. */
    const char *id, *page, *story, *after;
    litryn_quantity_length lengths[LITRYN_PUBLISHING_FRAME_LENGTHS];
    unsigned columns;
    unsigned unit; /* The lengths' typed unit (litryn_publishing_unit), DERIVED for none. */
    litryn_form_given given;
} litryn_publishing_frame_create;

typedef struct litryn_publishing_frame_plan
{
    litryn_source_edit edits[5];
    size_t count;
} litryn_publishing_frame_plan;

/* Create one canonical readable record and splice it into its story thread: its width and height,
 * its x and y where not zero, and its inset, gutter and columns where not 0in, 0in and 1 (all three
 * when a `for: \\frame` style may give a frame its own).
 * Existing record formatting/comments and Content remain exact. Duplication uses
 * the same operation with explicit copied properties and a new ID. Delete removes
 * only the selected record (including its own comments), necessary punctuation
 * and predecessor link. Deleting the final frame leaves its story unplaced.
 * Neither operation executes code. The original Source/revision must match.
 * As above, failure leaves plan and caller byte storage untouched. */
litryn_result litryn_publishing_create_frame(const litryn_publishing *, const litryn_source *,
                                             litryn_source_id, litryn_u64 revision,
                                             const litryn_publishing_frame_create *, char *bytes,
                                             size_t capacity, litryn_publishing_frame_plan *,
                                             bool compact);
/* Change a source frame's column count and `column-balance` without serializing its
 * declaration: balance on writes `column-balance:true`, off removes the option. */
litryn_result litryn_publishing_frame_properties(const litryn_publishing *, const litryn_source *,
                                                 litryn_source_id, litryn_u64 revision,
                                                 const char *object, unsigned columns, bool balance,
                                                 char *, size_t, litryn_publishing_frame_plan *);

/* Explicitly add a page with no id on the reference page's paper and bleed, written only where
 * they are not what a page takes (the document's paper, else A4, and the document's bleed), with
 * its decorations as written. Local overrides and objects are not duplicated. */
litryn_result litryn_publishing_create_page(const litryn_publishing *, const litryn_source *,
                                            litryn_source_id, litryn_u64 revision,
                                            const char *reference, char *, size_t,
                                            litryn_publishing_frame_plan *, bool compact);

/* A field at the end of an artwork frame's text (LANGUAGE §8): field 0 a running head,
 * `\\ref(\\heading(level: k))` (level 0 any; which 1 first, 2 last; show 1 number, 2 title, 0
 * the label), field 1 `\\page-count`. `frame` names the artwork's text frame, empty for its
 * first; a `\\body` is text like any. Refuses a missing artwork or frame and text not in braces.
 * bytes owns the insert for the edit's lifetime. */
litryn_result litryn_publishing_decoration_field(const litryn_publishing *, const litryn_source *,
                                                 litryn_source_id, litryn_u64 revision,
                                                 const char *artwork, const char *frame,
                                                 unsigned field, unsigned level, unsigned which,
                                                 unsigned show, char *bytes, size_t capacity,
                                                 litryn_source_edit *);

/* One input of a use, node `#N` (LANGUAGE §3): `expression` replaces the value the use gives
 * input `input`, or is written into its options (with their own parentheses when it has none);
 * an empty expression removes that value, so the artwork's default applies. `input` may also be
 * `width` or `height`, the use's own size (LANGUAGE §5 "Placed pictures size alike"): written while
 * the other is, it replaces that binding, and empty, the use is its natural size again. Refuses a
 * node that is no use, an input its artwork lacks, a comment inside what changes and a use in
 * another file of a book. The caller proves the result still resolves (a value of another kind, or
 * a required input left out, refuses there). An unchanged spelling is an empty edit. */
litryn_result litryn_publishing_use_input(const litryn_publishing *, const litryn_source *,
                                          litryn_source_id, litryn_u64 revision, const char *node,
                                          const char *input, const char *expression,
                                          size_t expression_length, char *bytes, size_t capacity,
                                          litryn_source_edit *out, bool compact);

/* A use of artwork `artwork` (LANGUAGE §3) placed on declared page `page` (NUL-terminated
 * within its id), at the end of its body: `\\name`, at the origin its artwork is drawn from, or
 * `\\name(input: expression, …)` giving the inputs `inputs` names, pairs of an input and its
 * expression, each NUL-terminated, in order (a required input among them; `compact` writes
 * `input:expression,`). Refuses an artwork no declaration names, an input it lacks or given
 * twice, an empty expression, and a page that is generated, blank or another file's. The caller
 * proves the result still resolves (a required input left out, or a value of another kind,
 * refuses there). */
litryn_result litryn_publishing_use_place(const litryn_publishing *, const litryn_source *,
                                          litryn_source_id, litryn_u64 revision, const char *page,
                                          const char *artwork, const char *inputs, size_t length,
                                          char *bytes, size_t capacity, litryn_source_edit *out,
                                          bool compact);

/* Source-only decorations of a declared page or a flow: `decorations: [a, b]`, each a declared
 * artwork, written over its value or inserted first among its options; none writes `none`. */
/* Write `header:` (field 0) or `footer:` (field 1) of `owner`, a designed page or a paginate, or
 * the document when it is empty (LANGUAGE "Headers and footers"). By slot as
 * litryn_publishing_margin_written has them, each a litryn_publishing_margin_kind, NONE or TEXT
 * (`texts` its source, one line with balanced braces) or UNSET: slot 0 alone writes the value,
 * the keys a record, and none at all removes the option. An unchanged value is no edit. */
litryn_result litryn_publishing_margin_text_edit(
    const litryn_publishing *, const litryn_source *, litryn_source_id, litryn_u64 revision,
    const char *owner, unsigned field, const unsigned char *kinds, const char *const *texts,
    const size_t *lengths, char *bytes, size_t capacity, litryn_source_edit *out);

/* Text typed on page `page` where its header (field 0) or footer (1) shows none or nothing
 * (EDITING "Headers and footers on the page"): `text`, typed text as source spells it, becomes the
 * value that page shows, written where it shows `none` (the value or the key), else on the
 * document, at the key of the page's kind (first or rest) where the document writes keys. The other
 * keys keep their values; one written otherwise than as text or `none` refuses, as does a page
 * showing text.
 * `*at` is the source position after the text once edited. */
litryn_result litryn_publishing_margin_text_typed(const litryn_publishing *, const litryn_source *,
                                                  litryn_source_id, litryn_u64 revision,
                                                  size_t page, unsigned field, const char *text,
                                                  size_t length, char *bytes, size_t capacity,
                                                  litryn_source_edit *out, size_t *at);

/* Write a page producer's `numbering:` (field 0: arabic, roman, upper-roman, alpha, upper-alpha,
 * symbols, none, or a page format such as `A-{n}`) or `start:` (field 1: a whole number from 1).
 * `owner` names a designed page or a paginate. An unchanged value is no edit. */
litryn_result litryn_publishing_page_numbering(const litryn_publishing *, const litryn_source *,
                                               litryn_source_id, litryn_u64 revision,
                                               const char *owner, unsigned field, const char *value,
                                               size_t length, char *bytes, size_t capacity,
                                               litryn_source_edit *);

/* A counter option of the elements a `for:` style selects (LANGUAGE §8), written into the first
 * such style or a new one declared for it: `command` 1 headings of `level` (1-6), 2 figures of
 * `kind` ("" every kind), 3 numbered lists of `level` (0 any), 4 tables, 5 footnotes, 6 endnotes,
 * 7 equations, 8 captions. `field` 0 is `numbering:` (arabic, roman, upper-roman, alpha,
 * upper-alpha, symbols, none, or a format such as `Chapter {n}`), 1 `reset-at:` (`none`, or `1` to
 * `6` for `\heading(level: k)`), 2 `mark-style:` (a declared style's name; notes only), 3
 * `label-style:` (a declared style's name), 4 `label-separator:` (a String of at most
 * LITRYN_COUNTER_SEPARATOR_MAX bytes; captions only, and captions take nothing else). An empty
 * value removes the option and declares nothing; an unchanged value is no edit; a value the
 * elements take without the option (from another `for:` style, else the kind's own: none for
 * headings and equations, ". " for a caption's separator, arabic for the rest) writes nothing and
 * removes the style's own. */
/* How many counter options litryn_publishing_counter_style's `field` numbers. */
#define LITRYN_PUBLISHING_COUNTER_FIELDS 5u

/* The command litryn_publishing_counter_style numbers `command` ("heading" for 1 to "caption" for
 * 8), NULL for any other. */
const char *litryn_publishing_counted_command(unsigned command);

/* The style litryn_publishing_counter_style writes a counter option of `command`, `level` and
 * `kind` into: the first `for:` style selecting them, NULL when none does (it declares one). */
const litryn_publishing_style *litryn_publishing_counter_style_chosen(const litryn_publishing *,
                                                                      unsigned command,
                                                                      unsigned level,
                                                                      const char *kind);

litryn_result litryn_publishing_counter_style(const litryn_publishing *, const litryn_source *,
                                              litryn_source_id, litryn_u64 revision,
                                              unsigned command, unsigned level, const char *kind,
                                              unsigned field, const char *value, size_t length,
                                              char *bytes, size_t capacity, litryn_source_edit *);

/* Paint a drawn shape with a named colour (LANGUAGE §5): `color` names a `\\let` colour or
 * gradient, or a built-in colour, or is a CMYK record as source writes it, `(c: 80%, m: 10%, y:
 * 0%, k: 20%)`, each share a whole or at most two decimals from 0 to 100; written as the whole
 * `fill:` of a rectangle, ellipse or shape, or the paint of a line's `stroke:`, added where none is
 * written. `none` takes a shape's own fill out, or is written where a style would give one; a line
 * refuses it. The shape is its `#N`. An unchanged value is no edit. */
litryn_result litryn_publishing_graphic_paint(const litryn_publishing *, const litryn_source *,
                                              litryn_source_id, litryn_u64 revision,
                                              const char *graphic, const char *color, char *bytes,
                                              size_t capacity, litryn_source_edit *);

/* A drawn shape's `overprint:` (LANGUAGE §5), `none`, `fill`, `stroke` or `both` (a line's
 * none or stroke): written, replacing the one written, or removed for `none`. The shape is its
 * `#N`. An unchanged value is no edit. */
litryn_result litryn_publishing_graphic_overprint(const litryn_publishing *, const litryn_source *,
                                                  litryn_source_id, litryn_u64 revision,
                                                  const char *graphic, const char *value,
                                                  char *bytes, size_t capacity,
                                                  litryn_source_edit *);

/* A rectangle's or ellipse's text wrap (LANGUAGE §5), its `#N`: `field` 0 its `wrap:`, `none`
 * (removing it, with its `wrap-gap:` and `wrap-side:`), `bounds`, `jump` or `jump-column`; 1 its
 * `wrap-gap:` as one length in points, `6` written `6pt`, `0` removing it, on a shape with a wrap.
 * Written, replacing the one written, or removed: at most three edits in source order in out[],
 * *count of them; none when unchanged. A comment in what changes, or a shape W1 does not wrap, is
 * invalid. */
/* A frame's shape from the frame inspector (LANGUAGE §5): `value` `rectangle` (its box's width
 * and height, no shape), `ellipse` (`shape: \\ellipse(width:, height:)` of its box), a declared
 * outline's name (`shape: name`) or `along:` and one (`along: name`, text on that path). Its
 * `width:` and `height:`, or its `shape:`, give way to the new spelling, and every option written
 * on it that the new shape refuses goes with them (an inset on a path, a `path-side` off one). One
 * edit (litryn_options_plan's), none when it already is that. Refused for a frame with
 * `area:`, a generated or repeated one, one not in a page's tree (its groups admitted), a name no
 * outline has, and a comment in what changes. */
litryn_result litryn_publishing_frame_shape(const litryn_publishing *, const litryn_source *,
                                            litryn_source_id, litryn_u64 revision,
                                            const char *frame, const char *value, char *bytes,
                                            size_t capacity, litryn_source_edit *out,
                                            size_t *count);
/* A path frame's option from the frame inspector: `field` 0 its
 * `path-side` (`top` or `bottom`), 1 its `path-align` (`baseline`, `center`, `ascender` or
 * `descender`), 2 its `path-effect` (`rainbow`, `skew`, `ribbon`, `stair` or `gravity`). The
 * default (top, baseline, rainbow) removes the option; another value is written,
 * replacing the one written or after the last option. One edit, none when unchanged. Refused for a
 * frame not on a path, a generated or repeated one, a value the field has not, and a comment in
 * what changes. */
litryn_result litryn_publishing_frame_path_option(const litryn_publishing *, const litryn_source *,
                                                  litryn_source_id, litryn_u64 revision,
                                                  const char *frame, unsigned field,
                                                  const char *value, char *bytes, size_t capacity,
                                                  litryn_source_edit *out, size_t *count);
/* A frame's text placement from the frame inspector:
 * `field` 0 its `vertical-align` (`top`, `center`, `bottom` or `justify`), 1 its `first-baseline`
 * (`ascent`, `cap-height`, `x-height`, `leading`, or a length in points such as `12` or `7.5`).
 * The default (top, ascent) removes the option; another value replaces the one written or is added
 * after the frame's last option. One edit, none when unchanged. Refused for a frame not of this
 * file's source, a generated or repeated one, a frame on a path, a value the field has not, a value
 * reading a shared value, and a comment in what changes. A value the frame refuses (a shaped
 * frame's center) is written: its problem is located there. */
litryn_result litryn_publishing_frame_text_option(const litryn_publishing *, const litryn_source *,
                                                  litryn_source_id, litryn_u64 revision,
                                                  const char *frame, unsigned field,
                                                  const char *value, char *bytes, size_t capacity,
                                                  litryn_publishing_graphic_plan *, bool compact);
/* Write one field of the document's identity (0 title, 1 author, 2 description, 3 keywords,
 * given as "a, b"), its CMYK profile (4 `cmyk-profile`, a project path ending in .icc or .icm,
 * LANGUAGE §5) or its baseline grid (5 `baseline-grid`, 6 `baseline-grid-start`, LANGUAGE
 * §4: points to six decimals, `12.5`, written `12.5pt`), its paper's colour (7 `paper`, a declared
 * colour's name or a built-in other than `paper`, LANGUAGE §5) or its slug (8 `slug`, decimal
 * inches written `0.5in` on every edge, LANGUAGE §7) into \\document, adding the field, or a
 * \\document, when absent. An unchanged value is no edit; an empty profile or grid refuses
 * (remove it in Source); an empty identity field (keywords of commas and spaces alone), paper or
 * slug removes the option. Field 9 declares `value`, a
 * `\\document(hyphenate-exceptions: …)` as litryn_exceptions_plan spells it (LANGUAGE §6), of any
 * length, where the source has no \\document; with one it refuses (that plan writes its parts). */
litryn_result litryn_publishing_document_identity(const litryn_publishing *, const litryn_source *,
                                                  litryn_source_id, litryn_u64 revision,
                                                  unsigned field, const char *value, size_t length,
                                                  char *bytes, size_t capacity,
                                                  litryn_source_edit *);

/* Write `\\document(non-printing: [...])`: the `count` document layers `layers` names by index,
 * each once, in any order, spelled bottom first. None removes the field. The document must declare
 * layers. An unchanged set is no edit. */
litryn_result litryn_publishing_document_non_printing(const litryn_publishing *,
                                                      const litryn_source *, litryn_source_id,
                                                      litryn_u64 revision, const size_t *layers,
                                                      size_t count, char *bytes, size_t capacity,
                                                      litryn_source_edit *);

litryn_result litryn_publishing_owner_decorations(const litryn_publishing *, const litryn_source *,
                                                  litryn_source_id, litryn_u64 revision,
                                                  const char *owner, const char *const *artworks,
                                                  size_t count, char *, size_t,
                                                  litryn_publishing_frame_plan *);
/* Last frame of the finite thread containing `frame`: the source frame with no next,
 * reached by following next links. SIZE_MAX when the frame is not a source frame. */
size_t litryn_publishing_thread_tail(const litryn_publishing_view *, const char *frame);

/* Most pages one Extend transaction adds. */
#define LITRYN_PUBLISHING_EXTEND_PAGES 16u

typedef struct litryn_publishing_extend_plan
{
    litryn_vector edits, bytes;
} litryn_publishing_extend_plan;

/* Continue the finite thread ending in `tail` over `count` new explicit pages: each
 * \page copies the paper and bleed of the tail's page where they are not the document's and is
 * inserted directly after it, each \frame copies the tail's box (x and y where not zero) and, as
 * written, its own inset, gutter, columns, column balance, fill, stroke, corner, overprint, column
 * rule and style (a comment in one refuses), and next links chain tail -> first -> ... -> last.
 * IDs are the first free page<N> and frame<N>. Nothing else is rewritten or removed.
 * A tail on a generated page, a story with a flow, and a page, frame or story ceiling
 * refuse. One complete plan; failure leaves *out unchanged. Edits borrow plan bytes. */
litryn_result litryn_publishing_extend_thread(litryn_allocator, const litryn_publishing *,
                                              const litryn_source *, litryn_source_id,
                                              litryn_u64 revision, const char *tail, unsigned count,
                                              bool compact, litryn_publishing_extend_plan *);
void litryn_publishing_extend_plan_destroy(litryn_publishing_extend_plan *);

#endif
