#ifndef LITRYN_PUBLISHING_H
#define LITRYN_PUBLISHING_H
#include "affine.h"
#include "color_value.h"
#include "image_colour.h"
#include "jpeg.h"
#include "litryn/vector.h"
#include "path_geometry.h"
#include "png_header.h"
#include "presentation_value.h"
#include "quantity.h"
#include "semantic_index.h"
#include "tab_align.h"
#include "tiff.h"

/* Generation planners take an explicit compact flag: false prints readable new
 * declarations, true prints compact options. This never reformats retained source,
 * Content or field replacements. The caller captures the choice per transaction. */

/* Private source-derived declarations. No evaluation, layout or independent mutation.
 * Borrowed source/authored inputs must stay alive and unchanged during build. */
#define LITRYN_PUBLISHING_VERSION UINT32_C(1)
#define LITRYN_PUBLISHING_ID_BYTES 64
/* Page numbers and flow occurrences are 32-bit: a representation width, not a page ceiling
 * (ROADMAP D11). */
#define LITRYN_PUBLISHING_PAGE_NUMBERS UINT32_MAX
#define LITRYN_PUBLISHING_FAMILY_BYTES 128
#define LITRYN_PUBLISHING_PATH_BYTES 256
#define LITRYN_PUBLISHING_STYLE_DEPTH 16
/* The ordered page tree: every group and leaf in one document, and its bodies. */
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
    LITRYN_PUBLISHING_DEPENDENCY /* A \use cannot resolve; see the report's dependency. */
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
    LITRYN_PUBLISHING_DEPENDENCY_LIBRARY, /* The library's own bytes are refused. */
    LITRYN_PUBLISHING_DEPENDENCY_INCLUDED /* An included file's own bytes are refused. */
} litryn_publishing_dependency_kind;

/* A refused \use or \include, copied so it outlives the bank. LIBRARY and INCLUDED locate a
 * problem in that file's own bytes, never in the document's. */
typedef struct litryn_publishing_dependency
{
    litryn_publishing_dependency_kind kind;
    bool asset;   /* A file an \\image or \\font locates, not a library. */
    bool include; /* A file an \\include names: a `.litryn` module as a library is. */
    char path[LITRYN_PUBLISHING_PATH_BYTES];
    size_t start, length, line, column;       /* One-based line and column; LIBRARY, INCLUDED. */
    const char *message;                      /* Static; LIBRARY, INCLUDED. */
    char chain[LITRYN_PUBLISHING_PATH_BYTES]; /* A cycle's files, "a > b > a"; else "". */
} litryn_publishing_dependency;

/* Why a removed spelling was refused; the current language has one way to say it.
 * Wire problem codes add this to LITRYN_PUBLISHING_HINT_PROBLEM_BASE. */
typedef enum litryn_publishing_hint
{
    LITRYN_PUBLISHING_HINT_NONE,
    LITRYN_PUBLISHING_HINT_LIBRARY_PATH,
    LITRYN_PUBLISHING_HINT_LIBRARY_MISSING,
    LITRYN_PUBLISHING_HINT_LIBRARY_PIN,
    LITRYN_PUBLISHING_HINT_LIBRARY_REFUSED,
    LITRYN_PUBLISHING_HINT_ROOT_TEXT,
    LITRYN_PUBLISHING_HINT_ROOT_CONTENT,
    LITRYN_PUBLISHING_HINT_ROOT_CALL,
    LITRYN_PUBLISHING_HINT_ROOT_SETUP,
    LITRYN_PUBLISHING_HINT_OBJECT_ROOT,    /* An object or group outside a page tree. */
    LITRYN_PUBLISHING_HINT_TREE_CHILD,     /* Something a page tree body cannot hold. */
    LITRYN_PUBLISHING_HINT_GROUP_DEPTH,    /* Groups nested past the bound. */
    LITRYN_PUBLISHING_HINT_ARTWORK_TEXT,   /* A frame in an artwork. */
    LITRYN_PUBLISHING_HINT_IMAGE_FORM,     /* An image with both width and height. */
    LITRYN_PUBLISHING_HINT_GRAPHIC_FORM,   /* A drawn shape missing its geometry. */
    LITRYN_PUBLISHING_HINT_SHAPE_FORM,     /* A geometry value that describes no outline. */
    LITRYN_PUBLISHING_HINT_GEOMETRY_PAINT, /* A paint or placement option in a geometry value. */
    LITRYN_PUBLISHING_HINT_SHAPE_LIMIT,    /* A boolean past its bounds. */
    LITRYN_PUBLISHING_HINT_UNKNOWN_FIELD,  /* A field this declaration does not have. */
    LITRYN_PUBLISHING_HINT_NESTED_TEXT,    /* An artwork with text placed inside another artwork. */
    LITRYN_PUBLISHING_HINT_IMAGE_FILE,     /* An image naming no file. */
    LITRYN_PUBLISHING_HINT_IMAGE_PATH,     /* An image's file leaves the project, or is not a
                                            * PNG or JPEG. */
    LITRYN_PUBLISHING_HINT_IMAGE_MISSING,  /* No file at that path. */
    LITRYN_PUBLISHING_HINT_IMAGE_PIN,      /* Bytes at the path differ from the sha256 given. */
    LITRYN_PUBLISHING_HINT_FONT_FORM,      /* A \\font's family or face that cannot be used. */
    LITRYN_PUBLISHING_HINT_FONT_PATH,      /* A path that leaves the project or is no font file. */
    LITRYN_PUBLISHING_HINT_FONT_MISSING,   /* No file at that path. */
    LITRYN_PUBLISHING_HINT_FONT_PIN,       /* Bytes at the path differ from the sha256 given. */
    LITRYN_PUBLISHING_HINT_FONT_REFUSED,   /* The file there is not a usable static font. */
    LITRYN_PUBLISHING_HINT_VALUE_UNKNOWN,  /* A name in arithmetic no \\let declares. */
    LITRYN_PUBLISHING_HINT_VALUE_CYCLE,    /* A value that reaches itself. */
    LITRYN_PUBLISHING_HINT_VALUE_FORM,     /* A \\let value that is not a quantity expression. */
    LITRYN_PUBLISHING_HINT_VALUE_TYPE,     /* Named arithmetic over kinds with no result. */
    LITRYN_PUBLISHING_HINT_VALUE_OVERFLOW, /* Named arithmetic past the exact domain. */
    LITRYN_PUBLISHING_HINT_VALUE_CONTEXT,  /* An em or percent value with nothing to measure it. */
    LITRYN_PUBLISHING_HINT_VALUE_KIND,     /* A value of a kind this field does not admit. */
    LITRYN_PUBLISHING_HINT_COMMAND_UNKNOWN, /* A call in a value no \\command declares. */
    LITRYN_PUBLISHING_HINT_COMMAND_KIND,    /* A call in a value to a command with a Lua body. */
    LITRYN_PUBLISHING_HINT_COMMAND_CALL,    /* A value function's call its signature refuses. */
    LITRYN_PUBLISHING_HINT_COMMAND_DEPTH,   /* Calls in arguments nest deeper than the limit. */
    LITRYN_PUBLISHING_HINT_NESTED_LUA,      /* A \\lua island anywhere but the file root. */
    LITRYN_PUBLISHING_HINT_STYLE_NAME,      /* A \\style with neither a name nor `for:`. */
    LITRYN_PUBLISHING_HINT_SELECTOR_TARGET, /* `for:` names a command it cannot select yet. */
    LITRYN_PUBLISHING_HINT_SELECTOR_OPTION, /* A `for:` option that identifies no element. */
    LITRYN_PUBLISHING_HINT_SELECTOR_VALUE,  /* A `for:` level outside 1-6. */
    LITRYN_PUBLISHING_HINT_DECORATION_KEY,  /* A decorations key the owner cannot have. */
    LITRYN_PUBLISHING_HINT_STORY_THROUGH,   /* A \story naming no frames it runs through. */
    LITRYN_PUBLISHING_HINT_FRAME_OWNER,     /* A frame in no story's through:, or in two. */
    LITRYN_PUBLISHING_HINT_ARTWORK_NAME,    /* An artwork named like a built-in command. */
    LITRYN_PUBLISHING_HINT_INPUT_FORM,      /* An input that is no length with its default. */
    LITRYN_PUBLISHING_HINT_INPUT_PLACE,     /* An input read anywhere but a leaf's geometry. */
    LITRYN_PUBLISHING_HINT_SIZE,            /* An unknown paper size, or one beside width/height. */
    LITRYN_PUBLISHING_HINT_INSETS,          /* A margin that is no length or edge record. */
    LITRYN_PUBLISHING_HINT_AREA,            /* An area: no box, beside geometry, or on no box. */
    LITRYN_PUBLISHING_HINT_LAYERS,          /* A layer undeclared, nested or out of order. */
    LITRYN_PUBLISHING_HINT_SPREAD,          /* A spread of fewer than two pages, or misplaced. */
    LITRYN_PUBLISHING_HINT_NUMBERING,       /* A page numbering no style or page format. */
    LITRYN_PUBLISHING_HINT_COUNTER,         /* A style's numbering no style or format. */
    LITRYN_PUBLISHING_HINT_FIGURE_STYLE,    /* A `for: \figure` style setting text or paragraph. */
    LITRYN_PUBLISHING_HINT_COLOR,           /* No colour, or a colour's part out of range. */
    LITRYN_PUBLISHING_HINT_COLOR_NUMBER,    /* A colour value read as a number. */
    LITRYN_PUBLISHING_HINT_GRADIENT,        /* A gradient written wrongly, or as a stroke. */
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
    LITRYN_PUBLISHING_HINT_PROFILE_PATH,     /* A cmyk-profile leaving the project, or no .icc. */
    LITRYN_PUBLISHING_HINT_PROFILE_MISSING,  /* No file at that path. */
    LITRYN_PUBLISHING_HINT_PROFILE_FORM,     /* The file there is no CMYK ICC profile. */
    LITRYN_PUBLISHING_HINT_PAGE_SETTLE,      /* A page reference unsettled after four passes. */
    LITRYN_PUBLISHING_HINT_TAB_STOPS,        /* Tab stops not increasing lengths, or too many. */
    LITRYN_PUBLISHING_HINT_DROP_CAP,         /* A drop cap's lines or letters out of range. */
    LITRYN_PUBLISHING_HINT_INDENT,           /* An indent no absolute length, or a negative one. */
    LITRYN_PUBLISHING_HINT_SPLIT,            /* Lanes out of range, or a gutter no length. */
    LITRYN_PUBLISHING_HINT_SPLIT_COLUMNS,    /* Lanes in columns of unequal or too little width. */
    LITRYN_PUBLISHING_HINT_SPLIT_PARAGRAPH,  /* Lanes with a drop cap, in a list or a table. */
    LITRYN_PUBLISHING_HINT_SPAN,             /* A span neither all nor 2 to 16. */
    LITRYN_PUBLISHING_HINT_SPAN_COLUMNS,     /* A span in a thread of unlike frames. */
    LITRYN_PUBLISHING_HINT_SPAN_PARAGRAPH,   /* A span split, with a drop cap, in a list. */
    LITRYN_PUBLISHING_HINT_FIRST_LINE_STYLE, /* A first line's style with no text it can set. */
    LITRYN_PUBLISHING_HINT_BASELINE_GRID, /* A grid no positive length, an alignment no Boolean. */
    LITRYN_PUBLISHING_HINT_TABLE_ROWS,    /* Header and footer rows leaving a column no room. */
    LITRYN_PUBLISHING_HINT_FOOTNOTE_FLOW, /* A footnote where its area cannot be set. */
    LITRYN_PUBLISHING_HINT_UNPLACED,      /* Text no more pages could place. */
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
    LITRYN_PUBLISHING_HINT_MARGIN_NOTE, /* A margin note leaving its page or its margin. */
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
    /* Maths (LANGUAGE_12 §12, math_parse.h), each at its bytes inside the notation: a name maths
     * does not have (3150), a malformed argument, brace, \\left, \\right or \\end (3151), & or
     * \\\\ outside an equation's top level and a matrix (3152), and a maths face with no MATH
     * table, no maths provider or no glyph for a character (3153); at the maths, a `math-font`
     * naming no declared face or one with no MATH table (3154). */
    LITRYN_PUBLISHING_HINT_MATH_NAME = 150,
    LITRYN_PUBLISHING_HINT_MATH_FORM,
    LITRYN_PUBLISHING_HINT_MATH_ALIGN,
    LITRYN_PUBLISHING_HINT_MATH_FACE,
    LITRYN_PUBLISHING_HINT_MATH_FONT,
    /* A turned table cell with what it cannot turn yet (3155). */
    LITRYN_PUBLISHING_HINT_CELL_TURN,
    /* Books: past LITRYN_LIBRARY_INCLUDE_DEPTH or _FILES (3156); an included file's session whose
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
    /* A style setting an identifying or element-only option (LANGUAGE_12 §6) (3167). */
    LITRYN_PUBLISHING_HINT_STYLE_OPTION_CLASS,
    /* A declaration named like another: `\\let`, `\\style`, `\\artwork`, `\\command` and `\\use`
     * share one namespace (LANGUAGE_12 §12 "Names") (3168). */
    LITRYN_PUBLISHING_HINT_DECLARATION_NAME,
    /* Two `for:` styles of one specificity, neither built on the other, setting one property on
     * one object (LANGUAGE_12 §6 "Matching") (3169). */
    LITRYN_PUBLISHING_HINT_OBJECT_STYLE,
    /* An object's `style:` naming no declared style (3170). */
    LITRYN_PUBLISHING_HINT_STYLE_UNKNOWN,
    /* `reset-at:` neither `\\heading(level: 1 to 6)` nor `none`, or `page` (3171). */
    LITRYN_PUBLISHING_HINT_RESET_AT,
    /* A `marker:` that is no string of 1 to 15 bytes, or a `marker-gap:` no absolute length of
     * zero or more (3172). */
    LITRYN_PUBLISHING_HINT_MARKER,
    /* `name.field` naming no field of a declared record, or reading one that is no record (3173);
     * a shared value named like a \use's library (3174, LANGUAGE_12 §12 "Names"). */
    LITRYN_PUBLISHING_HINT_VALUE_FIELD,
    LITRYN_PUBLISHING_HINT_VALUE_USE,
    /* A group's `arrange:` none of row, column and grid; `columns:` or `rows:` no whole number
     * from 1 to 65535, both given, or without grid; `gap:` without arrange (3185). */
    LITRYN_PUBLISHING_HINT_GROUP_ARRANGE = 185,
    /* `clip: outline` on a group whose children have no outline with an area (only lines, or
     * nothing), or one that holds a use of an artwork or text, whose outline the graph does not
     * know, or a group with its own clip; or an outline beyond the shape limits (3186). */
    LITRYN_PUBLISHING_HINT_CLIP_OUTLINE,
    /* A library's spot ink named like an earlier library's, with another fallback (3195,
     * LANGUAGE_12 §5: each spot name has one fallback; the document's own colours, read after, are
     * COLOR). */
    LITRYN_PUBLISHING_HINT_LIBRARY_SPOT = 195,
    /* A use, or a decoration, that does not give an input its artwork requires (a type name,
     * `tone: color`: LANGUAGE_12 §12 "Inputs") (3196). */
    LITRYN_PUBLISHING_HINT_INPUT_REQUIRED = 196,
    /* A call in an option to a command whose value comes from Lua (LANGUAGE_12 §9a), with an
     * argument that is not literal data or a name of a value reading no such call, or holds em or
     * percent, or to a command taking Content, a colour, a paint, an outline or a list (3197). */
    LITRYN_PUBLISHING_HINT_LUA_ARGUMENT = 197,
    /* Such a call where no Lua runs: the document is not trusted (3198). */
    LITRYN_PUBLISHING_HINT_LUA_TRUST,
    /* Such a call whose Lua stopped with an error or a limit before giving its value (3199). */
    LITRYN_PUBLISHING_HINT_LUA_FAILED,
    /* Such a call in a library's own value, which no document's trust covers (3200). */
    LITRYN_PUBLISHING_HINT_LUA_LIBRARY,
    /* `break-before: left` or `right` in a document with no binding, where pages have no sides
     * (LANGUAGE_12 §4 rule 7) (3175). */
    LITRYN_PUBLISHING_HINT_SIDE_BREAK = 175,
    /* Auto-size (`grow`, LANGUAGE_12 §5; STATUS "Frame alignment and growth") (3176): `grow` with
     * `shape`, `along` or `area`, with both sizes written, or another word than `down` or `up`; an
     * omitted `height` on a frame that is not its route's last; and what auto-size does not do
     * yet: an omitted `width`, `columns` above 1 and `column-balance`. Located at the option, or
     * at the frame. */
    LITRYN_PUBLISHING_HINT_FRAME_GROW = 176,
    /* Image files (G10 owns 3215 to 3224): bytes ending before the picture does (3215), damaged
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
    /* PDF/X-4 export (problems 3225 to 3234; LIVE_PUBLISHING "PDF/X-4"), a tool setting's
     * refusals, never the graph's (litryn_native_scene_pdfx): no `\document(cmyk-profile:)`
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
} litryn_publishing_hint;

#define LITRYN_PUBLISHING_HINT_PROBLEM_BASE 3000u

/* Warnings (LANGUAGE_12 §12, "Errors and warnings"): what a ready graph holds that is likely a
 * mistake. A warning never blocks output; each is located where it stands, and travels as problem
 * LITRYN_PUBLISHING_WARNING_BASE + kind. */
typedef enum litryn_publishing_warning_kind
{
    LITRYN_PUBLISHING_WARNING_SHAPE_PAINT = 1, /* A drawn shape with no fill and no stroke. */
    LITRYN_PUBLISHING_WARNING_UNUSED_STYLE,    /* A style no name and no `for:` applies. */
    LITRYN_PUBLISHING_WARNING_FRAME_BLEED,     /* A page's frame reaching past its bleed. */
    LITRYN_PUBLISHING_WARNING_EMPTY_FRAME,     /* A frame whose story holds no text. */
    /* A blank page inserted so that a root spread starts on a left page (LANGUAGE_12 §4 rule 3). */
    LITRYN_PUBLISHING_WARNING_SPREAD_BLANK = 5,
    /* An auto-size frame on its page that its text grew past the page's bleed (4006). */
    LITRYN_PUBLISHING_WARNING_FRAME_GROWN = 6,
    /* A PNG or JPEG placed so that it prints at fewer than LITRYN_PUBLISHING_LOW_PPI pixels per
     * inch along an axis, through every map above it: found in the composed scene, not the graph,
     * located at the first \image naming its file. */
    LITRYN_PUBLISHING_WARNING_LOW_RESOLUTION = 15,
    /* Untrusted (LANGUAGE_12 §9a): this option's value comes from Lua, which has not run; the
     * page shows a stand-in of its kind (litryn_publishing_lua_values_stand_in). */
    LITRYN_PUBLISHING_WARNING_NEEDS_TRUST = 10,
    /* PDF/X-4 export only (LIVE_PUBLISHING "PDF/X-4", litryn_native_scene_pdfx): an ICC profile of
     * version 4.3 or 4.4, newer than the 4.2 X-4 is read as citing, which is written all the same
     * (the maintainer's decision): the output intent, at the `cmyk-profile:` option; an image's own
     * profile, or one a placed PDF page reaches, at the \image naming it. */
    LITRYN_PUBLISHING_WARNING_PDFX_ICC_VERSION = 20,
} litryn_publishing_warning_kind;

/* The effective resolution below which a placed picture is warned of. */
#define LITRYN_PUBLISHING_LOW_PPI 150u

#define LITRYN_PUBLISHING_WARNING_BASE 4000u

typedef struct litryn_publishing_warning
{
    litryn_publishing_warning_kind kind;
    litryn_authored_origin origin;
} litryn_publishing_warning;

/* A warning's sentence, as litryn compile and the editor give it; NULL for an unknown kind. */
const char *litryn_publishing_warning_message(litryn_publishing_warning_kind kind);
#define LITRYN_PUBLISHING_SPAN_ALL 255u

/* Static current-language message, or NULL for NONE. */
const char *litryn_publishing_hint_message(litryn_publishing_hint);

/* `corner:` (LANGUAGE_12 §5, §12) on a rectangle, drawn or as a value, and on a frame: one
 * length for every corner, or a record of `top-left`, `top-right`, `bottom-right` and
 * `bottom-left` merging by part with the default, zero (square). Radii are absolute, zero or
 * more, in that order; each is limited where it is drawn to half the box's shorter side. `form`
 * is 0 when not written (the radii are then not read), 1 one length, 2 a record. */
typedef struct litryn_publishing_corner
{
    unsigned char form;
    litryn_quantity_length radius[4];
} litryn_publishing_corner;

/* A box's stroke written by edge (LANGUAGE_12 §5, §12): `(top:, right:, bottom:, left:)`, each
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

typedef enum litryn_publishing_shape_kind
{
    LITRYN_PUBLISHING_SHAPE_RECTANGLE,
    LITRYN_PUBLISHING_SHAPE_ELLIPSE,
    LITRYN_PUBLISHING_SHAPE_PATH,
    LITRYN_PUBLISHING_SHAPE_COMBINE,
    LITRYN_PUBLISHING_SHAPE_USE /* An operand naming a declared outline, `\\lens(x:, y:)`. */
} litryn_publishing_shape_kind;

/* An outline (LANGUAGE_12 §5): a geometry call written where a value is expected, which paints
 * nothing by itself. A `\\let` names one (`id`, at `id_origin`); a clip's call, a drawn boolean's
 * own outline and an operand of a boolean body have none. Each is in its own coordinates offset
 * by its x and y (zero unless written): a rectangle's or ellipse's box, a path's segments
 * (materialized with the offset added exactly), a boolean's result or a named outline's.
 * Non-zero fill. A boolean keeps its operands: its segments are derived on every build. Segments
 * index the view's path table. */
typedef struct litryn_publishing_shape
{
    char id[LITRYN_PUBLISHING_ID_BYTES];     /* Empty unless a \\let names it. */
    char use_id[LITRYN_PUBLISHING_ID_BYTES]; /* The outline a USE operand names. */
    litryn_publishing_shape_kind kind;
    litryn_path_combine_kind combine;
    size_t use;    /* The outline a USE operand names, once resolved. */
    size_t parent; /* The COMBINE this is an operand of, or SIZE_MAX. */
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

/* A page's side, with a binding (LANGUAGE_12 §7); none without one. */
typedef enum litryn_publishing_side
{
    LITRYN_PUBLISHING_SIDE_NONE,
    LITRYN_PUBLISHING_SIDE_LEFT,
    LITRYN_PUBLISHING_SIDE_RIGHT
} litryn_publishing_side;

/* One `margin:` record's edges, as written: top, right, bottom, left, inside, outside, with a bit
 * for each edge it names. inside and outside map to left or right by the page's side. */
typedef struct litryn_publishing_edges
{
    unsigned set;
    litryn_quantity_length v[6];
} litryn_publishing_edges;

/* An object's text wrap (LANGUAGE_12 §5, §12 "Wrap"): `kind` none, its box (`bounds`), the whole
 * width beside it (`jump`), the rest of the column (`jump-column`) or its outline (`outline`, W3);
 * `gap` its `wrap-gap` as written (inside and outside resolved by the page's side); `side` which
 * side the text takes. W1 wraps a rectangle, ellipse or image written directly in a page's body
 * (STATUS "Text wrap"). */
typedef enum litryn_publishing_wrap_kind
{
    LITRYN_PUBLISHING_WRAP_NONE,
    LITRYN_PUBLISHING_WRAP_BOUNDS,
    LITRYN_PUBLISHING_WRAP_JUMP,
    LITRYN_PUBLISHING_WRAP_JUMP_COLUMN,
    LITRYN_PUBLISHING_WRAP_OUTLINE /* W3: its drawn outline across each line's band. */
} litryn_publishing_wrap_kind;

typedef enum litryn_publishing_wrap_side
{
    LITRYN_PUBLISHING_WRAP_LARGEST,
    LITRYN_PUBLISHING_WRAP_LEFT,
    LITRYN_PUBLISHING_WRAP_RIGHT,
    LITRYN_PUBLISHING_WRAP_TOWARDS_SPINE,
    LITRYN_PUBLISHING_WRAP_AWAY_FROM_SPINE,
    LITRYN_PUBLISHING_WRAP_BOTH /* Text on both sides: the box blocks only itself. */
} litryn_publishing_wrap_side;

typedef struct litryn_publishing_wrap
{
    unsigned char kind, side;
    litryn_publishing_edges gap;
    /* `wrap:`'s value and binding, `wrap-gap:`'s and `wrap-side:`'s, as written; empty without. */
    litryn_authored_origin value, binding, gap_value, gap_binding, side_value, side_binding;
} litryn_publishing_wrap;

/* Page numbering (LANGUAGE_12 §7, the counter options of §8): a style, or a format with text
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

#define LITRYN_PUBLISHING_LABEL_BYTES 64u
#define LITRYN_PUBLISHING_PREFIX_BYTES 48u
/* The largest `start:`. */
#define LITRYN_PUBLISHING_START_MAX 99999u

typedef struct litryn_publishing_numbering
{
    unsigned char style;         /* litryn_publishing_numbering_style. */
    unsigned char prefix_length; /* A format's text before the number. */
    bool format;                 /* Written as a format string. */
    unsigned start;              /* `start:`, the count's value here; zero without one. */
    char prefix[LITRYN_PUBLISHING_PREFIX_BYTES];
    litryn_authored_origin origin, start_origin; /* The written values, empty when absent. */
} litryn_publishing_numbering;

#define LITRYN_PUBLISHING_PAGE_OPENED 1u
#define LITRYN_PUBLISHING_PAGE_BLANK 2u

/* A paginate's occurrence a break decides, found by composition (litryn_publishing_page.opening):
 * flow `sequence`, its occurrence (one-based), and LITRYN_PUBLISHING_PAGE_OPENED or _BLANK. */
typedef struct litryn_publishing_page_mark
{
    unsigned sequence, occurrence, kind;
} litryn_publishing_page_mark;

/* Pages in resolved page order. A generated page is occurrence N (1-based) of
 * flow `sequence`; its derived ID is @flow/N and it has no source record. */
typedef struct litryn_publishing_page
{
    char id[LITRYN_PUBLISHING_ID_BYTES];
    litryn_quantity_length width, height;
    /* Beyond its trim, top, right, bottom, left (LANGUAGE_12 §7): its bleed (its own `bleed:`,
     * else its paginate's, else the document's, by edge, inside and outside by its side) and
     * the document's slug, both measured from the trim. */
    litryn_quantity_length bleed[4], slug[4];
    litryn_publishing_edges bleed_edges; /* Its own `bleed:` as written. */
    litryn_authored_origin whole, declaration;
    litryn_authored_origin body_origin;        /* Its body, empty without braces. */
    litryn_authored_origin decorations_origin; /* Its `decorations:` value, empty without one. */
    size_t sequence;     /* SIZE_MAX for a declared page; otherwise flow index. */
    unsigned occurrence; /* One-based occurrence of a generated page, else zero. */
    size_t owner;        /* The tree owner of a declared page, or of the page's flow. */
    /* A page written inside a paginate's text (LANGUAGE_12 §4 rule 3): 1 + that flow's index,
     * else zero. It follows the occurrence on which `anchor`, its call's start, falls. */
    size_t inserted, anchor;
    /* Its margins, top, right, bottom, left: its own `margin:`, else its paginate's for a page
     * written in one, else the language default (LANGUAGE_12 §4 rule 6). */
    litryn_quantity_length margins[4];
    litryn_publishing_edges margin_edges; /* Its own `margin:`, resolved by side once ordered. */
    unsigned char side; /* litryn_publishing_side, from its place in page order. */
    /* What a break made of it (LANGUAGE_12 §4 rules 3 and 7, §7): LITRYN_PUBLISHING_PAGE_OPENED,
     * a paginate's page a `break-before` page break opens, which takes `first:` decorations; or
     * LITRYN_PUBLISHING_PAGE_BLANK, the blank page a side break inserts (one of its paginate's
     * occurrences) or one inserted so that a root spread starts on a left page (no sequence, id
     * `@blankN`, the spread's first page's paper): it carries nothing, decorations included, and
     * nothing is written on it. Zero otherwise. Never source and never history. */
    unsigned char opening;
    /* The spread call a page starts, at the root or in a paginate's text (LANGUAGE_12 §7), empty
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
     * NUL-terminated and begins with the format's prefix. */
    unsigned number;
    unsigned char label_style, label_prefix;
    char label[LITRYN_PUBLISHING_LABEL_BYTES];
} litryn_publishing_page;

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
    char id[LITRYN_PUBLISHING_ID_BYTES];
    char story_id[LITRYN_PUBLISHING_ID_BYTES];
    litryn_quantity_length lengths[LITRYN_PUBLISHING_SEQUENCE_LENGTHS];
    /* Its generated pages' bleed, top, right, bottom, left, as on a right page (or with no
     * binding), and its own `bleed:` as written (LANGUAGE_12 §7: Insets, merged by edge). */
    litryn_quantity_length bleed[4];
    litryn_publishing_edges bleed_edges;
    litryn_authored_origin bleed_origins[4]; /* Each edge's value in its own `bleed:`. */
    litryn_authored_handle decorations;      /* Its own `decorations:`, null without one. */
    bool bleed_record;                       /* Its `bleed:` is a record. */
    litryn_authored_origin bleed_origin;     /* Its `bleed:` value; empty without one. */
    /* Its margins on a left page (`lengths` holds them on a right page, or with no binding), and
     * its own `margin:` as written. */
    litryn_quantity_length margins_left[4];
    litryn_publishing_edges margin_edges;
    unsigned columns;
    bool column_balance; /* `column-balance: true` (LANGUAGE_12 §5): its last page's columns. */
    /* `column-rule:` (LANGUAGE_12 §5), a line in each gutter of each page's text area: one more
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
    /* Where its occurrence k is among all pages: `occurrence_pages[page_map + k - 1]` of the
     * graph. Pages written inside its text may stand between its occurrences. */
    size_t page_map;
} litryn_publishing_sequence;

#define LITRYN_PUBLISHING_TAB_STOP_COUNT 12u

typedef enum litryn_publishing_paragraph_field
{
    LITRYN_PUBLISHING_LEADING,
    LITRYN_PUBLISHING_SPACE_BEFORE,
    LITRYN_PUBLISHING_SPACE_AFTER,
    LITRYN_PUBLISHING_PARAGRAPH_LENGTHS,
    LITRYN_PUBLISHING_COMPOSER = LITRYN_PUBLISHING_PARAGRAPH_LENGTHS,
    LITRYN_PUBLISHING_BREAK_BEFORE,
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
    LITRYN_PUBLISHING_MARKER,     /* A bulleted list item's marker (LANGUAGE_12 §6 "Lists"). */
    LITRYN_PUBLISHING_MARKER_GAP, /* From a list item's marker to its text. */
    LITRYN_PUBLISHING_PARAGRAPH_FIELDS
} litryn_publishing_paragraph_field;

/* Exact story paragraph defaults. A clear bit retains the native default.
 * Leading is a positive minimum line extent, never a font-metric clip. */
typedef struct litryn_publishing_paragraph
{
    unsigned specified;
    litryn_quantity_length lengths[LITRYN_PUBLISHING_PARAGRAPH_LENGTHS];
    bool line_oriented;
    /* 0 none, 1 column, 2 frame, 3 page, 4 left page, 5 right page, in thread order. */
    unsigned break_before;
    bool keep_with_next;
    unsigned orphans, widows; /* 0/1 unrestricted; at most 8 physical lines per split segment. */
    litryn_quantity_length start_indent; /* Nonnegative; narrows the measure at the start edge. */
    /* Its first line's indent (LANGUAGE_12 §4), signed, added to the start indent of that line
     * alone (negative: a hanging indent, never past the start edge); its end indent, nonnegative,
     * narrowing every line at the end edge. Absolute lengths. */
    litryn_quantity_length first_indent, end_indent;
    /* Tabs (LANGUAGE_12 §4): stops at these increasing positions from the line's content start,
     * then every tab_size (zero: four spaces of the tab's own font). Absolute lengths. */
    litryn_quantity_length tab_size;
    litryn_quantity_length tab_stops[LITRYN_PUBLISHING_TAB_STOP_COUNT];
    /* Each stop's alignment (LITRYN_TAB_ALIGN_*): where the text after its tab starts, ends or
     * is centred; `at: end`, the line's end, is a last stop with no length. */
    unsigned char tab_align[LITRYN_PUBLISHING_TAB_STOP_COUNT];
    bool tab_at_end[LITRYN_PUBLISHING_TAB_STOP_COUNT];
    /* Each stop's leader, repeated across the gap its tab opens (LITRYN_TAB_LEADER_BYTES). */
    char tab_leader[LITRYN_PUBLISHING_TAB_STOP_COUNT][LITRYN_TAB_LEADER_BYTES];
    unsigned tab_stop_count;
    /* Its drop cap (LANGUAGE_12 §4): its first drop_cap_letters (1 to 8, default 1) grapheme
     * clusters set drop_cap lines deep (1 to 10; zero: none), in the style named drop_cap_style
     * ("" for none). drop_cap_context is typography's: one more than the context that style gives
     * the cap in this scope, zero without one. Not a style field: it never inherits. */
    unsigned drop_cap, drop_cap_letters;
    char drop_cap_style[LITRYN_PUBLISHING_ID_BYTES];
    size_t drop_cap_context;
    /* Its lanes (`split`, LANGUAGE_12 §4): split (2 to 16; zero: none) lanes side by side in its
     * column, split_gutter apart, a nonnegative length or em (1 em of its own font size when
     * omitted). */
    unsigned split;
    litryn_quantity_length split_gutter;
    /* The columns it spans (`span`, LANGUAGE_12 §4): 2 to 16, LITRYN_PUBLISHING_SPAN_ALL every
     * one of its frame's; zero: none. */
    unsigned span;
    /* Its first line's style (LANGUAGE_12 §4): the style named first_line_style ("" for none)
     * sets the text of the paragraph's first line, as composition breaks it. first_line_context
     * is typography's: one more than the context that style gives this scope's text (each inline
     * context inside the scope has its own, litryn_typography_context.first_line), zero without
     * one. Not a style field: it never inherits. */
    char first_line_style[LITRYN_PUBLISHING_ID_BYTES];
    size_t first_line_context;
    /* Its lines stand on the document's baseline grid (`baseline-grid-align`, LANGUAGE_12 §4). */
    bool baseline_grid_align;
    /* A list item's `marker:` (LANGUAGE_12 §6), UTF-8 and NUL-terminated, for a bulleted list's
     * items only; it never inherits. `marker-gap:` an absolute length of zero or more, from the
     * marker's end to its item's text (6pt unless set). */
    char marker[16];
    litryn_quantity_length marker_gap;
    /* Its paragraph box (LANGUAGE_12 §6), resolved by typography for its block scope: one more
     * than its row in that typography result's boxes (litryn_typography_box_at), the innermost
     * enclosing scope's that has one, or zero. Not a style field: it never inherits. */
    size_t box;
} litryn_publishing_paragraph;

/* A paragraph's `tab-size` and `tab-stops` as each of its tabs carries them (LANGUAGE_12 §4):
 * exact absolute lengths and each stop's alignment and leader; nothing unless specified. */
static inline void litryn_publishing_tab_stops(const litryn_publishing_paragraph *p,
                                               litryn_tab_stops *out)
{
    *out = (litryn_tab_stops){0};
    if (p->specified & (1u << LITRYN_PUBLISHING_TAB_SIZE))
    {
        out->size_numerator = p->tab_size.absolute.numerator;
        out->size_denominator = p->tab_size.absolute.denominator;
    }
    if (p->specified & (1u << LITRYN_PUBLISHING_TAB_STOPS))
    {
        const unsigned count =
            p->tab_stop_count < LITRYN_TAB_STOP_COUNT ? p->tab_stop_count : LITRYN_TAB_STOP_COUNT;
        for (unsigned i = 0; i < count; ++i)
        {
            out->align[i] = p->tab_align[i];
            out->end[i] = p->tab_at_end[i];
            /* `at: end` is its line's measure, known only there; an equation's centre stop is a
             * share of it (tab_stop.h), which no source writes. */
            if (!out->end[i] || p->tab_stops[i].absolute.numerator)
            {
                out->at_numerator[i] = p->tab_stops[i].absolute.numerator;
                out->at_denominator[i] = p->tab_stops[i].absolute.denominator;
            }
            for (unsigned k = 0; k < LITRYN_TAB_LEADER_BYTES; ++k)
            {
                out->leader[i][k] = p->tab_leader[i][k];
            }
        }
        out->count = count;
    }
}

/* The paragraph box's properties (LANGUAGE_12 §6), in the registry's order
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

/* Where a `composer:` sits in a composition record, for planners. */
typedef struct litryn_publishing_composer_site
{
    litryn_authored_origin record, value, binding; /* record empty without a composition record. */
    size_t comma, previous_comma;                  /* Commas after it and before it, or SIZE_MAX. */
    bool present, others;                          /* others: fields besides composer. */
} litryn_publishing_composer_site;

typedef struct litryn_publishing_story
{
    char id[LITRYN_PUBLISHING_ID_BYTES];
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
    size_t instance;    /* Zero for source stories; otherwise parent instance index + 1. */
    size_t first_frame; /* SIZE_MAX for an unplaced story, never discarded. */
    bool line_oriented; /* Authored story default; false is paragraph-wide. */
    litryn_authored_handle composition; /* Its own composition record, or null. */
    litryn_publishing_composer_site composer;
    char style_id[LITRYN_PUBLISHING_ID_BYTES];
    size_t style; /* SIZE_MAX uses document defaults. */
    litryn_authored_origin style_origin;
    litryn_publishing_paragraph paragraph; /* Resolved nearest-first style inheritance. */
    /* A text owner takes no style (LANGUAGE_12 §6): its starting style is a \block wrapping
     * all of its text. `text_block` is that block, empty without one; its argument list, body,
     * subject (`text_style`, "" without one) and `composer:` value are what the editor's style
     * and composer controls rewrite. */
    litryn_authored_origin text, text_block, text_options, text_body, text_style_origin,
        text_composer; /* `text` is the owner's own body, braces included. */
    char text_style[LITRYN_PUBLISHING_ID_BYTES];
    bool text_line; /* With a wrapper: its composer, its style's, else the story's, is line. */
} litryn_publishing_story;

/* Source-owned named presentation. Properties use the existing Style vocabulary;
 * the nearest declaration overrides its base, then local Style arguments win. */
typedef struct litryn_publishing_style
{
    char id[LITRYN_PUBLISHING_ID_BYTES], base_id[LITRYN_PUBLISHING_ID_BYTES];
    size_t base;
    /* `for:` (LANGUAGE_12 §6): the elements this style styles by default, `for_command` empty
     * without one, with the identifying options its selector names (level 0 and kind "" mean
     * unnamed); specificity is their count. A style with no name of its own has the id `#N`. */
    char for_command[16], for_kind[LITRYN_PUBLISHING_ID_BYTES];
    unsigned for_level, specificity;
    litryn_semantic_numbering numbering;     /* `numbering:`, for the elements it applies to. */
    litryn_authored_origin numbering_origin; /* Its value as written; empty without one. */
    /* `mark-style:` (LANGUAGE_12 §8): the style of a note's reference mark, "" without one. */
    char mark_style[LITRYN_PUBLISHING_ID_BYTES];
    litryn_authored_origin mark_style_origin;
    litryn_authored_origin for_origin;
    /* A style a \use brought in, with the qualified id `house.body`. Its handles are null and
     * its origins are that \use: its values live in the library, and no planner edits it. */
    const litryn_library_style *library;
    /* Its declaration's call, whose own options an object style reads (LANGUAGE_12 §6); null for
     * a library's. */
    litryn_authored_handle call;
    litryn_authored_handle properties;
    litryn_authored_handle composition; /* Optional existing composition-schema overrides. */
    litryn_publishing_composer_site composer;
    litryn_publishing_paragraph paragraph; /* Only this declaration's values. */
    litryn_authored_origin whole, declaration;
    /* Source-only mutation locations; detached reads never dereference authored handles. */
    litryn_authored_origin paragraph_record;
    litryn_authored_origin paragraph_values[LITRYN_PUBLISHING_PARAGRAPH_FIELDS],
        paragraph_bindings[LITRYN_PUBLISHING_PARAGRAPH_FIELDS];
    size_t paragraph_commas[LITRYN_PUBLISHING_PARAGRAPH_FIELDS]; /* SIZE_MAX if the binding has no
                                                                    following comma. */
    litryn_authored_origin property_record;
    litryn_authored_origin property_values[LITRYN_PRESENTATION_PROPERTY_COUNT];
    litryn_authored_origin property_bindings[LITRYN_PRESENTATION_PROPERTY_COUNT];
    size_t property_commas[LITRYN_PRESENTATION_PROPERTY_COUNT];
    unsigned property_specified, property_strings;
    /* Its paragraph box (LANGUAGE_12 §6): bit k of `box_specified` when property k is written,
     * with its binding, its value and the comma after it (SIZE_MAX without one). Typography reads
     * the values from the style's own options; they never inherit. */
    litryn_authored_origin box_bindings[LITRYN_PUBLISHING_BOX_PROPERTIES],
        box_values[LITRYN_PUBLISHING_BOX_PROPERTIES];
    size_t box_commas[LITRYN_PUBLISHING_BOX_PROPERTIES];
    unsigned box_specified;
    /* Its box's fill, stroke and corner as read where declared: one more than its row in the
     * view's frame_paints, zero without them. */
    size_t paint_box;
} litryn_publishing_style;

typedef enum litryn_publishing_frame_field
{
    LITRYN_PUBLISHING_X,
    LITRYN_PUBLISHING_Y,
    LITRYN_PUBLISHING_WIDTH,
    LITRYN_PUBLISHING_HEIGHT,
    LITRYN_PUBLISHING_INSET,
    LITRYN_PUBLISHING_GUTTER,
    LITRYN_PUBLISHING_FRAME_LENGTHS
} litryn_publishing_frame_field;

/* Which of its owner's pages a decoration paints on. */

/* `grow:` of an auto-size frame (LANGUAGE_12 §5): which edge stays where `y` puts it. */
typedef enum litryn_publishing_grow
{
    LITRYN_PUBLISHING_GROW_NONE,
    LITRYN_PUBLISHING_GROW_DOWN, /* `y` is its top edge (the default). */
    LITRYN_PUBLISHING_GROW_UP    /* `y` is its bottom edge. */
} litryn_publishing_grow;

/* An auto-size frame's provisional text area before its text is measured: its text composes as
 * in a column with no foot. Sizing doubles it while the text fills it and is still overset, up
 * to LITRYN_PUBLISHING_GROW_MOST. */
#define LITRYN_PUBLISHING_GROW_PROVISIONAL (INT64_C(64) << 32)
#define LITRYN_PUBLISHING_GROW_MOST (INT64_C(65536) << 32)

/* `area:` on a leaf (LANGUAGE_12 §5): which box of its page gives its geometry. */
typedef enum litryn_publishing_area
{
    LITRYN_PUBLISHING_AREA_NONE,
    LITRYN_PUBLISHING_AREA_PAGE,
    LITRYN_PUBLISHING_AREA_BLEED,
    LITRYN_PUBLISHING_AREA_MARGINS
} litryn_publishing_area;

/* Text on a path (LANGUAGE_12 §5, STATUS "Text on a path"). `path-align`: the line of the text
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

/* `vertical-align` (LANGUAGE_12 §5): where a frame's composed text stands in its box. CENTER and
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

/* `first-baseline` (LANGUAGE_12 §5): how far below a column's top its first line's baseline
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

typedef struct litryn_publishing_frame
{
    char id[LITRYN_PUBLISHING_ID_BYTES];
    char page_id[LITRYN_PUBLISHING_ID_BYTES];
    char story_id[LITRYN_PUBLISHING_ID_BYTES];
    unsigned char area; /* litryn_publishing_area: its geometry is that box, not authored. */
    char next_id[LITRYN_PUBLISHING_ID_BYTES]; /* Empty means none. */
    size_t page, story, next;
    size_t instance;     /* Zero for source frames; otherwise parent instance index + 1. */
    size_t sequence;     /* Flow of a generated body frame or of a retained page. */
    unsigned occurrence; /* One-based retained/generated occurrence, zero otherwise. */
    bool generated;      /* Derived flow body frame: no source record. */
    unsigned columns;
    /* `column-balance: true` (LANGUAGE_12 §5): when it holds its text's last line, with nothing
     * overset, its columns are set to the least extent holding them. A generated frame takes its
     * paginate's. */
    bool column_balance;
    bool wrap_ignore; /* `wrap-ignore: true`: no wrap reaches its text (LANGUAGE_12 §12). */
    /* `vertical-align` (LANGUAGE_12 §5; STATUS "Frame alignment and growth"):
     * litryn_publishing_vertical_align, top when omitted, with its value and its whole binding
     * as written (else empty). Pagination moves the frame's placed lines; composition is
     * unchanged. */
    unsigned char vertical_align;
    litryn_authored_origin align_value, align_binding;
    /* `first-baseline` (LANGUAGE_12 §5): litryn_publishing_first_baseline, ascent when omitted,
     * the length for LENGTH, its value and its whole binding as written (else empty). */
    unsigned char first_baseline;
    litryn_quantity_length first_baseline_length;
    litryn_authored_origin baseline_value, baseline_binding;
    /* Auto-size (LANGUAGE_12 §5; STATUS "Frame alignment and growth"): an omitted `height` on a
     * rectangular frame that holds its own text or is its route's last. grow is
     * litryn_publishing_grow, NONE for a frame with its height written; grown its ordinal among
     * the graph's auto-size frames in source order (litryn_publishing_occurrences.grown). Its
     * height, and with `grow: up` its y (its top), are derived: from its text's measured extent
     * when grow_measured, else a provisional box its text cannot fill, which only sizing composes.
     * written_y is `y` as written, the bottom edge with `up`; grow_value and grow_binding are
     * `grow:`'s value and whole binding as written, else empty. Never written to source. */
    unsigned char grow;
    bool grow_measured;
    size_t grown;
    litryn_quantity_length written_y;
    litryn_authored_origin grow_value, grow_binding;
    unsigned paint;    /* Position in its page's flattened tree; derived, never authored. */
    bool non_printing; /* On a non-printing document layer: its text lays out, never output. */
    size_t node;       /* Its tree node; SIZE_MAX for a generated frame. */
    /* Its own paint (LANGUAGE_12 §5): one more than its row in the view's frame_paints, which a
     * copy of it shares; zero when it paints nothing of its own. */
    size_t paint_box;
    /* `column-rule:` (LANGUAGE_12 §5): a line down the middle of each gutter between its
     * columns, from its inset box's top to its bottom, painted after its own paint and before
     * its text; one more than its row in frame_paints (a line's stroke), zero for none. A
     * generated frame takes its paginate's. */
    size_t rule_box;
    litryn_authored_origin rule_value; /* `column-rule:`'s value as written, else empty. */
    litryn_quantity_length lengths[LITRYN_PUBLISHING_FRAME_LENGTHS];
    litryn_authored_origin origins[LITRYN_PUBLISHING_FRAME_LENGTHS];
    /* `shape:` (LANGUAGE_12 §5), when `shaped`: its outline row; shape_id names a
     * declared one. x and y place the outline's own origin; width and height are its bounds' size
     * and shape_box those bounds from the origin (left, top, right, bottom), set when it resolves:
     * its box is the bounds where they stand. */
    bool shaped;
    size_t shape;
    char shape_id[LITRYN_PUBLISHING_ID_BYTES];
    int64_t shape_box[4]; /* Q31.32 inches. */
    litryn_authored_origin shape_origin, shape_binding;
    litryn_authored_origin size_bindings[2]; /* `width:` and `height:` as written, else empty. */
    /* `along:` (T1, LANGUAGE_12 §5; STATUS "Text on a path"), with `shaped`: its geometry in
     * `shape` and shape_origin, its box its bounds. Its text takes one line, along_end -
     * along_start wide, set along the path from along_start (path-side: top) or back from
     * along_end (bottom: path_bottom), distances along it, along_length its whole length, Q31.32
     * inches, set when it resolves. path_set says path-start and path-end are written, in
     * path_lengths, at path_origins. path_align is `path-align` (litryn_publishing_path_align),
     * path_effect `path-effect` (litryn_publishing_path_effect). */
    bool along, path_bottom;
    unsigned char path_align, path_effect;
    bool path_written; /* Some path option is written. */
    /* `path-side`, `path-align`, `path-effect`, `path-start` and `path-end` as written (each its
     * whole `name: value`), else empty. */
    litryn_authored_origin path_bindings[5];
    bool path_set[2];
    litryn_quantity_length path_lengths[2];
    litryn_authored_origin path_origins[2];
    int64_t along_start, along_end, along_length;
    /* `listed`: this frame's entry in its story's `through:` list; empty when unlisted. */
    litryn_authored_origin whole, declaration, listed, columns_origin, balance_origin,
        balance_binding;
    litryn_authored_origin style_value; /* Its own `style:` as written, else empty. */
} litryn_publishing_frame;

typedef enum litryn_publishing_graphic_kind
{
    LITRYN_PUBLISHING_RECTANGLE,
    LITRYN_PUBLISHING_LINE,
    LITRYN_PUBLISHING_ELLIPSE,
    LITRYN_PUBLISHING_PATH
} litryn_publishing_graphic_kind;

/* What a drawn shape paints (LANGUAGE_12 §5): `fill` and `stroke` default to none, a line's stroke
 * to black; a shape painting neither paints nothing. */
enum
{
    LITRYN_PUBLISHING_FILLED = 1u,
    LITRYN_PUBLISHING_STROKED = 2u
};

/* The width of a stroke written without one (LANGUAGE_12 §5): 1pt, 1/72 inch. */
#define LITRYN_PUBLISHING_STROKE_WIDTH_DENOMINATOR 72u

/* A drawn shape, in its parent's coordinates, not text-body relative: `\rectangle` and
 * `\ellipse` (the ellipse inscribed in that box) with x, y and a positive width and height,
 * `\line` from x, y by `to`, its end in its own coordinates (lengths 2 and 3, never both zero),
 * `\path` drawing its own segments with their origin at x, y (lengths 2 and 3 zero), or an
 * outline drawn with its origin at x, y (kind RECTANGLE with `shape` set): a declared one written
 * as a command, `\lens(x:, y:, fill:)`, or a boolean, `\union(fill:){...}`. Coordinates may be
 * negative. A drawn shape has no id (LANGUAGE_12 §3): `id` is empty in a graph's row, and in an
 * edit request the shape's `#N`, or empty to create one. Shapes and source/derived text frames
 * share the 512-object ceiling. */
typedef struct litryn_publishing_graphic
{
    char id[LITRYN_PUBLISHING_ID_BYTES], page_id[LITRYN_PUBLISHING_ID_BYTES];
    size_t page, sequence; /* sequence: flow of a retained occurrence. */
    unsigned occurrence;
    size_t node; /* Its tree node. */
    litryn_publishing_graphic_kind kind;
    unsigned char area;   /* litryn_publishing_area: its geometry is that box, not authored. */
    unsigned char paints; /* LITRYN_PUBLISHING_FILLED and LITRYN_PUBLISHING_STROKED. */
    /* x, y; a box's width and height or a line's end; the stroke's width (1pt unless written). */
    litryn_quantity_length lengths[5];
    unsigned rgb[3];            /* The fill; a line's stroke. */
    unsigned stroke_rgb[3];     /* A rectangle's or ellipse's stroke. */
    litryn_ink ink, stroke_ink; /* What rgb and stroke_rgb print as (LANGUAGE_12 §5). */
    /* `overprint:` (LANGUAGE_12 §5): LITRYN_PUBLISHING_FILLED for `fill` and
     * LITRYN_PUBLISHING_STROKED for `stroke`, both for `both`: which paints print over what is
     * under them rather than knocking it out; a line's stroke, and arrowheads, are its stroke. */
    unsigned char overprint;
    litryn_authored_origin overprint_value, overprint_binding; /* Empty when not written. */
    unsigned paint; /* Position in its page's flattened tree; derived, never authored. */
    litryn_publishing_wrap wrap; /* Its text wrap (LANGUAGE_12 §5). */
    size_t shape; /* Its outline, or SIZE_MAX for a rectangle, ellipse, line or path. */
    /* A path's outline in the view's path table, materialized relative to x, y: subpaths that
     * each start with MOVE, any of them open; empty for every other kind. */
    size_t segments, segment_count;
    /* origins: each length's value (a line's end's x and y; the stroke's `width:` part, if
     * written); color_origins: the channels of `rgb`'s colour when written as a record; name: a
     * declared outline's name written as the command, which its rename rewrites. */
    litryn_authored_origin whole, declaration, origins[5], color_origins[3], name;
    /* The whole paint `rgb` holds, however written (`fill:`, or a line's `stroke:` paint), and the
     * whole `stroke:` value, a paint or a line record; empty when not written. */
    litryn_authored_origin color_value, stroke_value;
    /* A gradient fill (count zero for none), rgb its first; a line's gradient stroke. */
    litryn_gradient gradient;
    /* A shape's or a frame's gradient stroke (count zero for none), stroke_rgb its first stop:
     * it spans the stroke's painted box, the outline's bounds grown by half its drawn width. */
    litryn_gradient stroke_gradient;
    /* Its stroke's line (LANGUAGE_12 §5) beyond its paint and width, which rgb or stroke_rgb and
     * lengths[4] hold: dash, cap, join, align and arrowheads, the default where not written. */
    litryn_line_value line;
    /* A `stroke:` record's parts as written, in part order: each part's binding and its value;
     * empty where not written, and when the stroke is a paint or a line's name (`stroke_named`,
     * which with `edges` says the edges' record is named with \\let). */
    litryn_authored_origin stroke_bindings[LITRYN_LINE_PARTS], stroke_parts[LITRYN_LINE_PARTS];
    bool stroke_named;
    /* A rectangle's `corner:`, the whole value written (empty when not), and a record's
     * corners as written, top-left, top-right, bottom-right, bottom-left: each one's binding and
     * its value, empty where not written (and for a record named with \\let). */
    litryn_publishing_corner corner;
    litryn_authored_origin corner_value, corner_bindings[4], corner_parts[4];
    /* Its fill and its stroke's paint when written as a bare name, for the editor's choices:
     * 0 not a name, 1 to 4 black, white, paper, registration, 5 + k shared value k. */
    size_t fill_name, stroke_name;
    /* A rectangle's or a frame's stroke written by edge: one more than its row in the view's
     * box_edges, which a copy shares; zero when the stroke is one line or not written. Then
     * `stroke_value` is the whole edge record, STROKED says some edge paints, and `line`,
     * `stroke_rgb` and lengths[4] are the default line's, never painted. */
    size_t edges;
    /* What a frame or a drawn shape takes from its object style (LANGUAGE_12 §6), whose origins
     * are empty here: LITRYN_PUBLISHING_STYLED_FILL, _STROKE and _CORNER; and one more than
     * this paint's row as written there, in the publication's own styled paints, from which an
     * editor writes the object's own option (litryn_publishing_box_edit); zero for none. */
    unsigned char styled_options;
    size_t styled;
} litryn_publishing_graphic;

enum
{
    LITRYN_PUBLISHING_STYLED_FILL = 1u,
    LITRYN_PUBLISHING_STYLED_STROKE = 2u,
    LITRYN_PUBLISHING_STYLED_CORNER = 4u
};

/* How a group fits its children into its box (LANGUAGE_12 §5). */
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
    /* An image has no id (LANGUAGE_12 §3): id is empty in a graph's row, and in an edit request
     * the image's `#N`, or empty to create one. page_id, page and sequence as a graphic's. */
    char id[LITRYN_PUBLISHING_ID_BYTES], page_id[LITRYN_PUBLISHING_ID_BYTES];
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
    litryn_publishing_wrap wrap;       /* Its text wrap (LANGUAGE_12 §5). */
    /* An edit request acquiring bytes: what they are, for the path they are given
     * (litryn_publishing_resource_path). */
    litryn_publishing_file_format format;
    /* `file` is the subject's String; `pin` and `pin_binding` its `sha256:`, or empty. */
    litryn_authored_origin whole, declaration, origins[4], bindings[4], file, pin, pin_binding;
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
 * filled with `rgb`, or a `\\line` stroked with it, at lengths[4] when that is not 1pt. A line's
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
                                             bool compact);

/* One part of a drawn shape's stroke (LANGUAGE_12 §5), `#N` as for litryn_publishing_graphic_edit:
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

/* A box's own paint and corners (LANGUAGE_12 §5), one option at a time: `box` is a source frame's
 * id, a rectangle's `#N` for its corner and edges, or a rectangle's or an ellipse's `#N` for its
 * stroke's paint (field 1); with `field` 16 + f, `box` names a style (none of a
 * library's) and option f is its paragraph box's (LANGUAGE_12 §6), the fields below plus 12, its
 * inset as one length in points (`0` removes it), and 13, its box-width: `column` (removing it),
 * `text` or a positive length in points. `field` 0 is a frame's `fill:` and 1 its stroke's
 * paint, each a colour declared with \\let (or a gradient) or a built-in colour by name,
 * or `none`, which removes the option; the paint merges into a written stroke as the shape
 * inspector's parts do (replaced, or added first in a record without one). 2 is a frame's stroke
 * width in points, as litryn_publishing_graphic_line's part 1. 3 is `corner:`, one radius in
 * points written as a width is, `0` removing it; a corner reading a shared value is the
 * relationship's. 4 + k is edge k's paint (top, right, bottom, left; a colour or `none`) and
 * 8 + k its width in points, on a frame or a rectangle (LANGUAGE_12 §12): an edge record's edge
 * changes as a stroke does, `none` removing the edge (the stroke with its last edge) and a paint
 * adding an edge not written; a stroke that is one line becomes the record of its four edges,
 * each that line as written and the chosen one changed; a stroke painting nothing becomes the
 * record of that edge. A width needs the edge painted. A stroke by edge refuses fields 1 and 2;
 * corners and edges go together (an edge's line runs along a rounded corner's arc). A comment in
 * what changes refuses;
 * an unchanged value is no edit. */
litryn_result litryn_publishing_box_edit(const litryn_publishing *, const litryn_source *,
                                         litryn_source_id, litryn_u64 revision, const char *box,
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
    LITRYN_PUBLISHING_IMAGE_FIT
} litryn_publishing_image_operation;

typedef struct litryn_publishing_image_plan
{
    litryn_source_edit edits[14]; /* Placement values, file and pin, or a relocation. */
    size_t count;
} litryn_publishing_image_plan;

/* An image row by its `#N` (node N of this graph: an image has no id); SIZE_MAX when there is
 * none. Any other key names nothing. */
size_t litryn_publishing_image_named(const litryn_publishing *, const char *key);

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
                                           bool compact);

/* One-level source-owned repeated text furniture. Exact source origins remain
 * declarations/overrides, never per-instance visual editing authority. */

/* An artwork frame's `shape:` or `along:` (S2, T2d; LANGUAGE_12 §5), each field as the frame's of
 * the same name (litryn_publishing_frame), resolved once for the artwork (its geometry reads no
 * input) and given to each instance frame. */
typedef struct litryn_publishing_outline_fields
{
    bool shaped, along, path_bottom, path_written;
    size_t shape;
    char shape_id[LITRYN_PUBLISHING_ID_BYTES];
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
    char id[LITRYN_PUBLISHING_ID_BYTES], style_id[LITRYN_PUBLISHING_ID_BYTES];
    litryn_authored_handle body;
    litryn_quantity_length lengths[4]; /* x, y, width, height; one column, no inset. */
    unsigned specified;                /* bits0..3 geometry, 4 body, 5 style. */
    litryn_authored_origin whole, declaration;
    litryn_authored_origin values[4]; /* x/y/width/height local values for checked overrides. */
    size_t node;                      /* Its text node in the artwork: its groups wrap it. */
    bool from_use;      /* Its whole text is `\\body`: each use's body, and nothing without one. */
    unsigned char area; /* litryn_publishing_area: each decoration's page gives its box. */
    size_t paint_box;   /* Its own paint, as a frame's. */
    /* Its shape or path, when outline.shaped: its width and height are then its bounds' size. */
    litryn_publishing_outline_fields outline;
} litryn_publishing_furniture;

typedef struct litryn_publishing_instance
{
    size_t story, frame; /* Resolved child rows, never independently editable source objects. */
    size_t page, item;
    size_t placement; /* The artwork use or decoration it repeats text for. */
    litryn_publishing_furniture resolved;
    size_t style; /* SIZE_MAX uses document defaults. */
} litryn_publishing_instance;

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

/* A string value's decoded bytes, at most this many less one (its NUL). */
#define LITRYN_PUBLISHING_STRING_BYTES 256

typedef struct litryn_publishing_value
{
    char id[LITRYN_PUBLISHING_ID_BYTES];
    litryn_quantity value;
    bool contextual;
    /* What it is (LANGUAGE_12 §5, §12): a quantity, `value`; a colour, `rgb` its sRGB 0xRRGGBB;
     * a gradient, `gradient`; an outline, its row `shape`; a line, `line`, a record whose
     * first part is a line's, its paint resolved and its parts as written; a string, `string`
     * decoded; or any other record or a list, as written, its fields also among the view's
     * `fields` as `name.field`. */
    litryn_publishing_value_kind kind;
    size_t shape;
    litryn_line_value line;
    litryn_u32 rgb;
    litryn_ink ink; /* A colour's print value; its spot ink indexes the view's spots. */
    char spot_name[LITRYN_INK_NAME_BYTES]; /* A spot colour's ink's name; empty for others. */
    litryn_gradient gradient;
    litryn_authored_handle expression; /* Null for a library's. */
    litryn_authored_origin spelled;    /* Its expression's bytes; empty for a library's. */
    char text[128]; /* Those bytes for an editing control; empty when they do not fit. */
    char string[LITRYN_PUBLISHING_STRING_BYTES]; /* A string value's decoded UTF-8. */
    /* A record's field (the view's `fields`): the record among the values, whose read it is. */
    size_t record;
    litryn_authored_origin whole, declaration;
    unsigned state; /* During collection: unvisited, visiting or resolved. */
    bool fielded;   /* During collection: a record whose fields are among the values. */
    bool lua;       /* Resolving it read a Lua-valued call (LANGUAGE_12 §9a). */
} litryn_publishing_value;

/* One name read as a value, at its own bytes: the dependency graph's edges, in authored order. A
 * Symbol that merely shares a value's name counts too, which can only recompute more. */
typedef struct litryn_publishing_value_use
{
    size_t value;
    litryn_authored_origin origin;
} litryn_publishing_value_use;

/* A field whose expression reads a value: a relationship no planner overwrites quietly. `value`
 * is what the whole expression resolved to, which is what Use fixed value writes. */
typedef struct litryn_publishing_value_binding
{
    litryn_authored_origin origin; /* The field's whole expression. */
    litryn_quantity value;
    size_t first_value; /* The first value it reads; SIZE_MAX when it reads only calls. */
    char field[32];     /* The field's own name, as written beside the expression; or empty. */
    char owner[LITRYN_PUBLISHING_ID_BYTES]; /* The object holding it; or empty. */
} litryn_publishing_value_binding;

/* One file the document's images name, `\\image("images/river.png")`, a JPEG or a PDF's page,
 * once however many name it: `path` locates the bytes and `digest` is what the path held at this
 * build. `pinned` when an image naming it gives `sha256:`, which every other bytes at the path
 * refuse. A PDF has one row for each page and box its images show. A figure's picture names its
 * row by path (a PDF's first page and crop box). */
typedef struct litryn_publishing_resource
{
    char path[LITRYN_PUBLISHING_PATH_BYTES];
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

/* One \\font: a face of a family, located and optionally pinned like an image's file. Regular is
 * the face a family states first; a document declaring any uses declared faces alone. */
typedef struct litryn_publishing_font
{
    char family[LITRYN_PUBLISHING_FAMILY_BYTES];
    size_t family_length;
    unsigned bold, italic;
    char path[LITRYN_PUBLISHING_PATH_BYTES];
    bool pinned;
    unsigned char digest[32];
    litryn_authored_origin whole, declaration;
} litryn_publishing_font;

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

/* A group's shadow or glow (LANGUAGE_12 §5): its paint (sRGB, from RGB or grey), offset (a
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
    bool has_translate, has_rotate, has_scale, has_origin, has_matrix;
    litryn_quantity_length translate[2], origin[2];
    litryn_quantity_rational rotate, scale[2];
    /* `skew:` (LANGUAGE_12 §5): x's and y's Angles in degrees, counter-clockwise, each below 90 in
     * magnitude; one Angle is x's alone, as InDesign's shear angle. */
    bool has_skew;
    litryn_quantity_rational skew[2];
    litryn_authored_origin skew_binding;
    /* `matrix:`, instead of the named operations: a b c d as Scalars, e f as Lengths. */
    litryn_quantity_rational linear[4];
    litryn_quantity_length offset[2];
    litryn_affine matrix; /* parent = matrix * local. */
    size_t clip;          /* An outline row, or SIZE_MAX; clip_id names a declared one. */
    char clip_id[LITRYN_PUBLISHING_ID_BYTES];
    size_t mask; /* An \\artwork owner row, or SIZE_MAX. */
    char mask_id[LITRYN_PUBLISHING_ID_BYTES];
    bool mask_inline; /* `mask:` holds its artwork; mask_id stays empty. */
    litryn_authored_handle mask_body;
    bool has_opacity;
    litryn_quantity_rational opacity;
    int64_t opacity_fixed; /* Q31.32 in [0, 1]. */
    /* `blend:` (LANGUAGE_12 §5), last in processing order: how the finished, transformed group
     * composites into what is beneath it. A litryn_publishing_blend; NORMAL is source-over. */
    unsigned blend;
    /* `shadow:` and `glow:` (LANGUAGE_12 §5), after the transform, before opacity and blend:
     * each drawn from the group's coverage inside `shade_bounds` (left, top, right, bottom, Q31.32
     * in its parent's coordinates, which are the page's moved by a translation), every outline it
     * paints within them; `shade_bounds` is all zero when it paints nothing. `shade_text`: it
     * holds a frame, whose text's ink paint adds to those bounds once the text is set (the graph
     * knows the frame, not where its glyphs reach). */
    litryn_publishing_shade shade[LITRYN_PUBLISHING_SHADES];
    int64_t shade_bounds[4];
    bool shade_text;
    /* `shade_device`: in an artwork (each use an occurrence), a flow's page, or under a parent
     * whose map is more than a translation: paint draws each occurrence's effects in page space
     * (its device space) from what it paints there, with no bounds from the graph. */
    bool shade_device;
    /* `feather:` (LANGUAGE_12 §5), a positive length: the group drawn through a soft mask made
     * from the same coverage (litryn_effect_render_feather), materialized once; `feather_binding`
     * its whole `feather: …`. */
    bool has_feather;
    litryn_quantity_length feather;
    int64_t feather_units;
    litryn_authored_origin feather_binding;
    /* A group's box (LANGUAGE_12 §5): (0, 0, width, height) in its own coordinates, before its
     * transform. `fit` scales its children's bounds into it, placed by `content_align`, a position
     * 0 to 8 row by row from top-left (4 the centre). `clip_bounds`: `clip` is the box's own
     * rectangle row. `clip_outline`: `clip` is a path row holding the union of its children's
     * outlines in those coordinates, made once their maps are known. */
    bool has_box, clip_bounds, clip_outline;
    litryn_quantity_length box[2];
    /* `area:` (LANGUAGE_12 §5), a litryn_publishing_area: the box and the place are that box of
     * its page, not authored; in an artwork, of the pages it decorates (one box for all). */
    unsigned char area;
    litryn_authored_origin area_origin;
    litryn_publishing_image_fit fit;
    unsigned content_align;
    /* Derived from the children's bounds: children = fit_matrix * child, exactly
     * T(fit_offset) * S(fit_scale), materialized once; identity without `fit`. */
    litryn_quantity_rational fit_scale[2];
    litryn_quantity_length fit_offset[2];
    litryn_affine fit_matrix;
    /* `arrange:` (LANGUAGE_12 §5), first in processing order: a litryn_publishing_arrange. Its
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

/* A blend mode's source name, or NULL past the last. */
const char *litryn_publishing_blend_name(unsigned blend);

/* A group's shadow and glow defaults (LANGUAGE_12 §5), for `LITRYN_PUBLISHING_SHADOW` or `_GLOW`.
 */
litryn_publishing_shade litryn_publishing_shade_default(unsigned which);
/* Whether it has a shadow, a glow or a feather: an effect drawn from its coverage. */
bool litryn_publishing_effect_shaded(const litryn_publishing_effect *);

/* No scope: nothing about it reaches paint. */
bool litryn_publishing_effect_is_neutral(const litryn_publishing_effect *);
/* Neutral, except perhaps for a translation: its children can carry its meaning themselves. */
bool litryn_publishing_effect_is_translation(const litryn_publishing_effect *);

/* At most this many document layers; a node in the default layer records this marker. */
#define LITRYN_PUBLISHING_LAYERS 16u
#define LITRYN_PUBLISHING_LAYER_DEFAULT 0xffffffffu

typedef struct litryn_publishing_node
{
    /* Empty for a use, a group, an image, or a graphic written without one: then `#N`. */
    char id[LITRYN_PUBLISHING_ID_BYTES];
    litryn_publishing_node_kind kind;
    size_t owner, parent;            /* parent is a node, SIZE_MAX directly in the owner's body. */
    size_t end;                      /* One past its last descendant. */
    unsigned depth;                  /* Zero directly in the owner's body. */
    size_t object;                   /* Declared row of a leaf object, SIZE_MAX otherwise. */
    size_t leaves;                   /* Placed objects in its subtree, itself included. */
    litryn_publishing_effect effect; /* Its own; neutral for a position leaf. */
    litryn_publishing_pages_on on;   /* A decoration: which of its owner's pages it paints on. */
    /* Its document layer (`layer:` on a top-level child, LANGUAGE_12 §7), a nested node its
     * parent's; LITRYN_PUBLISHING_LAYER_DEFAULT for the default layer. */
    unsigned layer;
    litryn_affine world;   /* Page from its local coordinates, through itself. */
    litryn_affine content; /* Page from its children's: world, then a group's fit. */
    /* A group's or a use's text wrap (LANGUAGE_12 §5, W2c, W2d): around what its children or its
     * artwork show; none for any other node (a drawn shape's and an image's are their rows'). */
    litryn_publishing_wrap wrap;
    litryn_authored_origin whole, declaration, id_origin, body; /* body empty without braces. */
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
    char id[LITRYN_PUBLISHING_ID_BYTES]; /* The page, flow or artwork. */
    size_t sequence;                     /* The flow of a FLOW owner, else SIZE_MAX. */
    size_t first, end;                   /* Nodes of this body, in order. */
    litryn_authored_origin whole, declaration, body, id_origin;
    /* An ARTWORK's natural size (LANGUAGE_12 §5, "from its bounds"): the far corner, from its
     * origin, of what its top-level nodes occupy, exactly, at its inputs' own values, so an
     * object showing it in text is drawn from its box's top left as a sized one is. `sized` is
     * false when no exact box is known or the corner is not right of and below the origin. */
    bool sized;
    litryn_quantity_length natural[2];
} litryn_publishing_owner;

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
    size_t page, owner;
    size_t node;   /* SIZE_MAX for an implicit position or a parent item. */
    size_t object; /* Row in the kind's table on this page, SIZE_MAX if none. */
    litryn_publishing_layer_kind kind;
    unsigned depth, paint;
    bool non_printing; /* In a non-printing document layer: laid out, shown, never output. */
    /* An INSTANCE row (and its ITEM rows) of an artwork painting on several document layers
     * (LANGUAGE_12 §7): the one layer whose top-level children of the artwork it paints, each
     * layer's part painted in that layer; LITRYN_PUBLISHING_LAYER_DEFAULT: all of it. */
    unsigned part;
} litryn_publishing_layer;

/* One placed use of an artwork: its node carries position and visual fields, as a group's does.
 * What it paints stays declared in the artwork; only its overrides are local. */
typedef struct litryn_publishing_placement
{
    char artwork_id[LITRYN_PUBLISHING_ID_BYTES];
    size_t artwork; /* The artwork's owner. */
    size_t node;
    size_t first_override, override_count;
    litryn_authored_origin artwork_origin;
    /* A use, `\\name(x: ..., y: ...){body}` (LANGUAGE_12 §3), rather than a decoration: its
     * `x` and `y` (zero when absent) with their value origins, and its body, shown by the
     * artwork's frames whose whole text is `\\body`; null without one. */
    bool use;
    litryn_quantity_length at[2];
    litryn_authored_origin at_origins[2];
    litryn_authored_handle body;
    litryn_authored_handle call; /* A use's own call, read again once its artwork is known. */
    /* A use, or a decoration written as a call: its option list, or the empty point after its
     * name, where the editor writes its wrap (W2e) or an input; empty for a bare name, whose
     * `artwork_origin` it is. */
    litryn_authored_origin options;
    /* A decoration's, or a spread's own children's, document layers (LANGUAGE_12 §7): bit k when
     * its artwork has a top-level child on layer k, each painted in its layer; zero without
     * layers, and for a use, which paints whole in its own `layer:`. */
    unsigned layers;
    /* A spread's own children over one of its pages (`@spreadN`, a use with no call). */
    bool spread;
    /* A use's options are checked before its artwork is known: a refusal waits here, and stands
     * only when the artwork does (otherwise the name itself is unknown). */
    bool refused;
    litryn_publishing_outcome refused_outcome;
    litryn_publishing_hint refused_hint;
    litryn_authored_origin refused_origin;
} litryn_publishing_placement;

/* What an artwork input holds (LANGUAGE_12 §3, §12 "Inputs"): its default's type, or the type a
 * required input names. */
typedef enum litryn_publishing_input_kind
{
    LITRYN_PUBLISHING_INPUT_LENGTH,
    LITRYN_PUBLISHING_INPUT_COLOR, /* A colour of any space, a tint or a spot. */
    LITRYN_PUBLISHING_INPUT_PAINT  /* A colour or a gradient. */
} litryn_publishing_input_kind;

/* An artwork's input (LANGUAGE_12 §3): a length, a colour or a paint, with the default a use may
 * replace; a required one (a type name, `tone: color`) has none, and every use gives it. */
typedef struct litryn_publishing_input
{
    size_t owner; /* The artwork's owner row. */
    char id[LITRYN_PUBLISHING_ID_BYTES];
    unsigned char kind; /* litryn_publishing_input_kind */
    bool required;
    litryn_quantity_length value;
    /* A colour's or paint's default (black for a required one, which no use paints with): a
     * gradient when `gradient.count`, else `rgb` printing as `ink`. */
    litryn_u32 rgb;
    litryn_ink ink;
    litryn_gradient gradient;
    litryn_authored_origin declaration;
    litryn_authored_origin spelled; /* Its default as written, or the type a required one names. */
    char text[128]; /* Those bytes for the use inspector; empty when they do not fit. */
} litryn_publishing_input;

/* A value one use gives one of its artwork's inputs (LANGUAGE_12 §3), as written in its call:
 * what the use inspector shows and replaces. */
typedef struct litryn_publishing_use_argument
{
    size_t placement; /* The use's placement row. */
    size_t input;     /* The input's row in the view's `inputs`. */
    litryn_authored_origin value;
    char text[128]; /* Its bytes for an editing control; empty when they do not fit. */
} litryn_publishing_use_argument;

/* A leaf of an artwork whose x, y, width or height (field 0..3) is exactly one of its inputs, or
 * whose paint is (field 4 its fill, or a line's stroke; field 5 a shape's stroke paint). */
typedef struct litryn_publishing_input_binding
{
    size_t owner, input;
    size_t leaf; /* The leaf's node row: a leaf needs no id. */
    unsigned field;
} litryn_publishing_input_binding;

/* One use's own value for one leaf of its artwork: what its inputs give that leaf. */
typedef struct litryn_publishing_placement_override
{
    size_t target; /* The artwork leaf's node row. */
    size_t placement;
    /* bits 0..3 x, y, width, height; 4 the fill (a line's stroke): rgb, ink and gradient; 5 a
     * shape's stroke paint: stroke_rgb, stroke_ink and stroke_gradient; 6 body. A gradient's count
     * is zero for a colour. */
    unsigned specified;
    litryn_quantity_length lengths[4];
    unsigned rgb[3], stroke_rgb[3];
    litryn_ink ink, stroke_ink;
    litryn_gradient gradient, stroke_gradient;
    litryn_authored_handle body;
    litryn_authored_origin whole, declaration, values[4];
    /* A decoration's `area:` box where the page's side decides it (LANGUAGE_12 §7): it applies
     * only on pages of this litryn_publishing_side; NONE on every page. */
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
    char library[LITRYN_PUBLISHING_ID_BYTES];
    char path[LITRYN_PUBLISHING_PATH_BYTES];
    bool pinned;              /* sha256 is authored: an immutable dependency. Otherwise writable. */
    unsigned char digest[32]; /* The resolved bytes, equal to the pin when pinned. */
    const litryn_library_module *module; /* Retained by the graph. */
    litryn_authored_origin whole, declaration;
} litryn_publishing_use;

typedef struct litryn_publishing_view
{
    const litryn_publishing_placement *placements;
    size_t placement_count;
    const litryn_publishing_placement_override *placement_overrides;
    size_t placement_override_count;
    const litryn_publishing_page *pages;
    const litryn_publishing_story *stories;
    const litryn_publishing_frame *frames;
    const litryn_publishing_style *styles;
    const litryn_publishing_furniture *furniture;
    const litryn_publishing_instance *instances;
    const litryn_publishing_graphic *graphics;
    size_t graphic_count;
    /* What frames paint of their own (LANGUAGE_12 §5): each a rectangle's fill, stroke and corner
     * as a drawn rectangle holds them, painted in its frame's box behind its text. Its geometry
     * is its frame's: lengths 0 to 3 are not read. */
    const litryn_publishing_graphic *frame_paints;
    size_t frame_paint_count;
    /* Boxes' strokes written by edge, which graphics and frame paints point at. */
    const litryn_publishing_stroke_edges *box_edges;
    size_t box_edge_count;
    const litryn_publishing_image *images;
    size_t image_count;
    size_t page_count, story_count, frame_count, style_count;
    size_t document_style; /* `\\document(style:)` as a style index; SIZE_MAX without one. */
    litryn_authored_origin document_style_origin; /* Its name in source. */
    const litryn_publishing_sequence *sequences;
    size_t sequence_count;
    const litryn_publishing_resource *resources;
    size_t resource_count;
    size_t source_story_count, source_frame_count; /* Prefix before resolved parent instances. */
    size_t grown_count; /* Auto-size frames (litryn_publishing_frame.grown). */
    size_t furniture_count, instance_count;
    const litryn_publishing_use *uses;
    size_t use_count;
    const litryn_library_bank *libraries; /* The bank this graph resolved against, borrowed. */
    const litryn_publishing_owner *owners;
    size_t owner_count;
    const litryn_publishing_node *nodes;
    size_t node_count;
    const litryn_publishing_layer *layers; /* Page by page; empty in a sizing graph. */
    size_t layer_count;
    /* The document's layers, bottom first, and the default's index (none without them). */
    const char (*document_layers)[LITRYN_PUBLISHING_ID_BYTES];
    size_t document_layer_count, default_layer;
    /* `\\document(non-printing: [...])`: bit k for document layer k. Its content lays out, but is
     * not painted in output, not tagged and no reference target (LANGUAGE_12 §7, §12). */
    unsigned non_printing;
    /* The document's identity, \\document(title:, author:, description:, keywords: [...])
     * (LANGUAGE_12 §7): UTF-8, keywords joined with ", "; empty when absent. Written into PDF. */
    const char *identity[4];
    size_t identity_length[4];
    /* Where they are written, for PDF/X-4's refusals: the whole `\\document` declaration and
     * each identity field's value; empty (zero length) when absent. */
    litryn_authored_origin document_origin, identity_origin[4];
    /* The baseline grid (\document(baseline-grid:, baseline-grid-start:), LANGUAGE_12 §4): its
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
    const litryn_publishing_value *values;
    size_t value_count;
    /* Artworks' inputs, each artwork's together in declaration order, and the values uses give
     * them (LANGUAGE_12 §3), in placement order. */
    const litryn_publishing_input *inputs;
    size_t input_count;
    const litryn_publishing_use_argument *use_arguments;
    size_t use_argument_count;
    /* Each record's fields as values of their own, `card.width` and a library's
     * `house.card.width` (LANGUAGE_12 §12 "Names"), so every reader finds a field by its name. A
     * field that no value reads as is absent, and read where it is written. */
    const litryn_publishing_value *fields;
    size_t field_count;
    const litryn_publishing_value_use *value_uses;
    size_t value_use_count;
    const litryn_publishing_warning *warnings; /* In source order of what they stand on. */
    size_t warning_count;
    const litryn_publishing_value_binding *value_bindings;
    size_t value_binding_count;
    /* The document's spot inks (LANGUAGE_12 §5), each name once, in the order its first spot
     * record stands in source; a spot colour's ink indexes them. */
    const litryn_spot_ink *spots;
    size_t spot_count;
    /* `\document(cmyk-profile: "file.icc")`: the CMYK ICC profile its CMYK colours are in, and
     * its bytes' digest at this build; an empty path without one (device CMYK). */
    char cmyk_profile[LITRYN_PUBLISHING_PATH_BYTES];
    unsigned char cmyk_profile_digest[32];
    litryn_authored_origin cmyk_profile_origin; /* The option's value; empty without one. */
    /* `\document(paper:)` (LANGUAGE_12 §5): the paper's colour, which the editor's preview paints
     * under each page and the paint `paper` stands for; `paper_set` false without one (white).
     * Output never paints the paper: `paper` prints as no ink. `paper_origin` and `slug_origin`
     * are the options' values, empty without them; `paper_name` the colour's name when it is
     * one, empty otherwise. */
    bool paper_set;
    litryn_u32 paper_rgb;
    litryn_authored_origin paper_origin, slug_origin;
    char paper_name[LITRYN_PUBLISHING_ID_BYTES];
    litryn_source_id source_id;
    litryn_u64 revision;
} litryn_publishing_view;

typedef struct litryn_publishing_report
{
    litryn_publishing_outcome outcome;
    litryn_publishing *result; /* Only READY; caller destroys. */
    litryn_authored_origin origin;
    litryn_publishing_hint hint;             /* Set with UNSUPPORTED for a removed spelling. */
    litryn_publishing_dependency dependency; /* Set with DEPENDENCY. */
} litryn_publishing_report;

/* Closed admission of the one source language: at most 32 resolved pages, 128
 * stories, 512 frames, 128 styles with inheritance depth 16, 1 MiB source and 65536
 * authored nodes. Quantities use a bounded flow budget. Semantic refusals publish a
 * diagnostic, never a partial graph. Operational failures leave *out unchanged.
 * Every flow gets its minimum occurrences (one first page). Root admission is decided here from the
 * nodes alone: text, Content or calls with no receiver refuse, located, with
 * nothing evaluated. Empty source is a ready graph with no story, page or frame. */
litryn_result litryn_publishing_build(litryn_allocator, const litryn_source *, litryn_source_id,
                                      const litryn_authored_result *, litryn_publishing_report *);

/* For a library file: `path:` values wait for the document using it, whose bank locates them. */
litryn_result litryn_publishing_build_module(litryn_allocator, const litryn_source *,
                                             litryn_source_id, const litryn_authored_result *,
                                             litryn_publishing_report *);

/* Names for an expression read after the graph, in Content or a style: exact values only, so it
 * never reaches layout. A NULL graph gives no resolver, and any name a refusal. The scope borrows
 * everything it is given and lives for the evaluation. */
/* How deep calls may nest in one value, each in the next's arguments. */
#define LITRYN_PUBLISHING_CALL_DEPTH 8u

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

/* A declared command's colour, paint, outline or list argument in this scope (LANGUAGE_12 §12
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
 * order; each must be at least that flow's minimum count. furniture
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
    /* Each auto-size frame's text area, by its ordinal (litryn_publishing_frame.grown), in layout
     * units: its measured extent when zero or more (one unit at least), a provisional one of minus
     * the value when below zero. NULL, or a frame past grown_count, takes
     * LITRYN_PUBLISHING_GROW_PROVISIONAL. */
    const int64_t *grown;
    size_t grown_count;
} litryn_publishing_occurrences;

litryn_result litryn_publishing_build_resolved(litryn_allocator, const litryn_source *,
                                               litryn_source_id, const litryn_authored_result *,
                                               const litryn_publishing_occurrences *,
                                               litryn_publishing_report *);
/* The same build, resolving each \use in the caller's bank. NULL has no libraries, so any \use
 * refuses as MISSING. The bank need stay alive only while further builds name it. */
litryn_result litryn_publishing_build_libraries(litryn_allocator, const litryn_source *,
                                                litryn_source_id, const litryn_authored_result *,
                                                const litryn_publishing_occurrences *,
                                                const litryn_library_bank *,
                                                litryn_publishing_report *);
/* The values of the Lua-valued calls in a document's options (LANGUAGE_12 §9a): a call to a
 * `\\command` with a Lua body that `returns:` a number, length, percentage or angle. The build
 * runs no Lua: it reads each call's value here, keyed by the command's library, its name and the
 * exact values of the bound call, and records every call it finds none for as a miss, carrying
 * the bound call for whoever runs it. A graph with a miss is never READY. One table serves one
 * source's builds; it owns its keys, values and misses. */
typedef struct litryn_publishing_lua_values litryn_publishing_lua_values;

typedef enum litryn_publishing_lua_answer
{
    LITRYN_PUBLISHING_LUA_VALUE,    /* The call's value, of the kind its `returns:` declares. */
    LITRYN_PUBLISHING_LUA_KIND,     /* Lua returned another kind of value. */
    LITRYN_PUBLISHING_LUA_FAILED,   /* Lua stopped with an error or a limit. */
    LITRYN_PUBLISHING_LUA_UNTRUSTED /* No Lua may run. */
} litryn_publishing_lua_answer;

typedef struct litryn_publishing_lua_miss
{
    /* The call: in the built document's authored result, at `origin`. */
    litryn_authored_handle invocation;
    litryn_authored_origin origin;
    /* The declaring library's qualifier (`house`), empty for the document's own command, and
     * the command's name. */
    char library[LITRYN_PUBLISHING_ID_BYTES];
    char command[LITRYN_PUBLISHING_ID_BYTES];
    const litryn_library_module *module; /* The declaring library's; NULL for the document's. */
    const struct litryn_command_binding *bound; /* Owned by the table. */
    /* What `returns:` declares: a number (`integer` a whole one), length, percentage or angle. */
    litryn_quantity_kind kind;
    bool integer;
} litryn_publishing_lua_miss;

litryn_result litryn_publishing_lua_values_create(litryn_allocator,
                                                  litryn_publishing_lua_values **);
void litryn_publishing_lua_values_destroy(litryn_publishing_lua_values *);
/* Calls without a value since the last answer, in the order the build met them, each once. */
size_t litryn_publishing_lua_values_misses(const litryn_publishing_lua_values *);
litryn_result litryn_publishing_lua_values_miss(const litryn_publishing_lua_values *, size_t index,
                                                litryn_publishing_lua_miss *);
/* Gives miss `index` its answer (`value` read for LUA_VALUE only); once every miss has one, the
 * misses are cleared and the next build reads them. */
litryn_result litryn_publishing_lua_values_answer(litryn_publishing_lua_values *, size_t index,
                                                  litryn_publishing_lua_answer,
                                                  litryn_quantity value);
/* Untrusted preview: from now on a call without a value takes a stand-in of its kind (one, an inch,
 * all of the basis, no turn) and the build warns NEEDS_TRUST at it instead of refusing; misses
 * are still recorded. Never set where Lua could run or output is written. */
void litryn_publishing_lua_values_stand_in(litryn_publishing_lua_values *);
/* Values the table holds; calls answered so far. */
size_t litryn_publishing_lua_values_count(const litryn_publishing_lua_values *);

/* litryn_publishing_build_libraries reading Lua-valued calls from `values`; NULL refuses each
 * such call as untrusted. With misses the report is the refusal LUA_TRUST at the first. */
litryn_result litryn_publishing_build_values(litryn_allocator, const litryn_source *,
                                             litryn_source_id, const litryn_authored_result *,
                                             const litryn_publishing_occurrences *,
                                             const litryn_library_bank *,
                                             litryn_publishing_lua_values *,
                                             litryn_publishing_report *);
/* Pages the flow could occupy with every other flow unchanged. */
unsigned litryn_publishing_sequence_capacity(const litryn_publishing_view *, size_t sequence_index);
/* True when root Content child `index` is a declaration, configuration or setup. */
void litryn_publishing_destroy(litryn_publishing *);
/* The stage-2 semantic index of this graph's source; lives with the graph. */
const litryn_semantic_index *litryn_publishing_semantics(const litryn_publishing *);
litryn_result litryn_publishing_get(const litryn_publishing *, litryn_publishing_view *);
/* Exact original source and authored owner association; no same-byte substitute.
 * The original inputs must still be alive for this operation. */
litryn_result litryn_publishing_bind(const litryn_publishing *, const litryn_source *,
                                     litryn_source_id, const litryn_authored_result *, size_t story,
                                     litryn_authored_handle *);

/* Resolve a current named Style to borrowed property records, nearest first. A style from a
 * library has a null record: read its typed values through the view's chain instead.
 * The optional paragraph output copies inherited leading/spacing/composer values.
 * Requires the original source/authored association. No evaluation/allocation.
 * Missing names and stale owners refuse with unchanged caller outputs. */
litryn_result
litryn_publishing_named_style(const litryn_publishing *, const litryn_source *, litryn_source_id,
                              const litryn_authored_result *, const char *name,
                              litryn_authored_handle records[LITRYN_PUBLISHING_STYLE_DEPTH],
                              size_t *count, litryn_publishing_paragraph *paragraph);

/* A text owner's composer: the `composer:` of the \block wrapping all of its text, added to
 * that block or to a new one around the text. No automatic budget fallback. Equal semantics
 * are a no-op; failure leaves caller storage and output untouched. */
litryn_result litryn_publishing_story_composer(const litryn_publishing *, const litryn_source *,
                                               litryn_source_id, litryn_u64 revision,
                                               const char *object, bool line_oriented, char *bytes,
                                               size_t capacity, litryn_source_edit out[2],
                                               size_t *count);

/* Set or clear a text owner's starting style: the subject of the \block wrapping all of its
 * text, wrapping the text in one or unwrapping it when nothing else remains (LANGUAGE_12 §6).
 * Empty style means none; an equal one is a no-op. The text inside stays byte-exact. */
litryn_result litryn_publishing_story_style(const litryn_publishing *, const litryn_source *,
                                            litryn_source_id, litryn_u64 revision,
                                            const char *object, const char *style, char *bytes,
                                            size_t capacity, litryn_source_edit out[2],
                                            size_t *count);

/* Change one flow length (sequence_field order) or, with field ==
 * LITRYN_PUBLISHING_SEQUENCE_LENGTHS, its column count, or with that field + 1 its
 * `column-balance`, on when `columns` is 1 (written true) and off when 0 (removed), or with that
 * field + 2 to + 5 one edge of its own `bleed:` (top, right, bottom, left; LANGUAGE_12 §7), an
 * edge an inside or outside entry decides refused, or with that field + 6 its `size:`, `columns`
 * a named paper 1 to 8 (a3, a4, a5, a6, b5, letter, legal, tabloid) or 0 to remove it, refused
 * where the paginate writes `width:` or `height:` (the two are source's, beside no `size:`). The
 * whole body must stay positive. Replaces the value, or inserts the field when it was an omitted
 * default. */
litryn_result litryn_publishing_sequence_set(const litryn_publishing *, const litryn_source *,
                                             litryn_source_id, litryn_u64 revision,
                                             const char *sequence, unsigned field,
                                             litryn_quantity_length value, unsigned columns,
                                             char *bytes, size_t capacity, litryn_source_edit *);

/* Create one document-local named style from an explicit starter recipe.
 * recipe: 0 Book body, 1 Narrow column, 2 Display heading. All typography values
 * are stored in the new declaration; no preset identity survives resolution.
 * Existing names refuse. Exact source association and quota checks precede output. */
litryn_result litryn_publishing_create_style(const litryn_publishing *, const litryn_source *,
                                             litryn_source_id, litryn_u64 revision,
                                             const char *style, unsigned recipe, char *, size_t,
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

/* Property options written on an element (LANGUAGE_12 §6, resolution step 1): the paragraph
 * properties a \\heading, \\list, \\item, \\caption, \\quote or \\block writes among its own
 * options, read as a style's are when the graph is built. True with *out set when `node` wrote
 * any; typography reads the element's text, box and composition options from its call. */
bool litryn_publishing_element_paragraph(const litryn_publishing *, litryn_authored_handle node,
                                         litryn_publishing_paragraph *out);

litryn_result litryn_publishing_record_plan(
    const litryn_source *, litryn_u64 revision, litryn_authored_origin owner,
    litryn_authored_origin record, const litryn_authored_origin *values,
    const litryn_authored_origin *bindings, const size_t *commas, size_t fields, unsigned specified,
    size_t field, bool inherit, bool quoted, const char *record_name, const char *name,
    const char *spelling, char *bytes, size_t capacity, litryn_publishing_style_plan *);

typedef struct litryn_publishing_property_change
{
    litryn_presentation_property field;
    bool inherit, boolean;
    litryn_quantity_length size; /* UI assignment uses positive exact absolute size. */
    const unsigned char *text;   /* Family/language, strict UTF-8, at most 255 bytes. */
    size_t length;
} litryn_publishing_property_change;

/* Checked literal property assignment/reset. Uses existing property validation;
 * family/language are safely quoted, never interpreted as source. Unchanged
 * canonical spelling is a no-op; other equivalent spellings may canonicalize
 * the selected value once. Comments outside the changed binding stay exact. */
litryn_result litryn_publishing_style_property(const litryn_publishing *, const litryn_source *,
                                               litryn_source_id, litryn_u64 revision,
                                               const char *style, litryn_publishing_property_change,
                                               char *bytes, size_t capacity,
                                               litryn_publishing_style_plan *);

/* Name a style's first-line style (LANGUAGE_12 §4), `first-line-style: named`, or remove it
 * (named NULL), as litryn_publishing_style_paragraph writes a value: refused for a library's style,
 * and for a name that is no declared style the first line can take. One record edit. */
litryn_result litryn_publishing_style_first_line(const litryn_publishing *, const litryn_source *,
                                                 litryn_source_id, litryn_u64 revision,
                                                 const char *style_id, const char *named,
                                                 char *bytes, size_t capacity,
                                                 litryn_publishing_style_plan *out);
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
    litryn_source_edit edits[LITRYN_PUBLISHING_FRAME_LENGTHS]; /* Ascending byte order. */
    size_t count;
} litryn_publishing_geometry_plan;

/* Source-only geometry intention. Expected original source/id/revision must match
 * the graph; identity is not visual authority. Selected exact values are validated
 * together, so a resize need not pass through invalid intermediate geometry.
 * One nonoverlapping edit per changed field borrows caller byte storage. Equal
 * values produce no edits. Caller commits the batch through its existing journal.
 * No source is changed here. Comment-bearing changed expressions refuse.
 * All outputs, including caller byte storage, remain unchanged on failure. */
litryn_result litryn_publishing_frame_geometry(
    const litryn_publishing *, const litryn_source *, litryn_source_id, litryn_u64 revision,
    const char *object, unsigned fields,
    const litryn_quantity_length values[LITRYN_PUBLISHING_FRAME_LENGTHS], char *bytes,
    size_t capacity, litryn_publishing_geometry_plan *);

typedef struct litryn_publishing_object_id
{
    char bytes[LITRYN_PUBLISHING_ID_BYTES];
} litryn_publishing_object_id;

typedef struct litryn_publishing_page_plan
{
    litryn_source_edit *edits; /* One per moved unit at most, owned like bytes. */
    size_t count, capacity;
    unsigned char *bytes;
    size_t length;
    litryn_allocator allocator;
} litryn_publishing_page_plan;

/* Complete permutation of page-order units (declared page and declared flow
 * IDs, as page_units lists them), with exact source records copied before any
 * mutation. Record-internal comments move; separator gaps remain byte-exact.
 * Stable IDs, frame references and story/thread order are unchanged. The plan
 * owns its insertion arena until destroy; edits are in original source order.
 * Original Source/revision and a complete unique permutation are required even
 * for a no-op. Failure leaves *out unchanged. Apply through the shared journal;
 * page indices and publication-bound authority must be derived anew afterward. */
litryn_result litryn_publishing_reorder_pages(litryn_allocator, const litryn_publishing *,
                                              const litryn_source *, litryn_source_id,
                                              litryn_u64 revision,
                                              const litryn_publishing_object_id *order,
                                              size_t count, litryn_publishing_page_plan *);
void litryn_publishing_page_plan_destroy(litryn_publishing_page_plan *);

typedef struct litryn_publishing_arrange_plan
{
    litryn_vector edits, bytes;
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
    /* ids[0], a drawn shape: a copy of its own bytes just after it, every option kept, moved
     * (dx, dy) in its parent's coordinates as TRANSLATE would move it. */
    LITRYN_PUBLISHING_TREE_COPY,
    /* The mask tool (LANGUAGE_12 §9): ids[0] painted through artwork `name`. A group takes
     * `mask:`; a leaf its group's, when that group holds it alone, else a new `\\group(mask:)`
     * wrapping it. `clear` removes the mask from the group so found. */
    LITRYN_PUBLISHING_TREE_MASK,
    /* A master page applied (LANGUAGE_12 §4, GUI only): designed page ids[0]'s content copied
     * into designed page `target`, each copied id made unique, a frame of a story joining the
     * end of its `through:`; its own `decorations:` becomes the target's. */
    LITRYN_PUBLISHING_TREE_PAGE_COPY,
    /* Detach a decoration copy (LANGUAGE_12 §7): artwork `name`, the last decoration of designed
     * page `target`, becomes the page's own content where it painted, and leaves its list. */
    LITRYN_PUBLISHING_TREE_DETACH,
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
    LITRYN_PUBLISHING_TREE_SHARED_CLIP, /* A move would have to edit a shape others may use. */
    LITRYN_PUBLISHING_TREE_NOT_SHARED,  /* Not a leaf this action applies to. */
    LITRYN_PUBLISHING_TREE_RELATIONSHIP,  /* The field reads a shared value: change it or fix it. */
    LITRYN_PUBLISHING_TREE_VALUE_INVALID, /* The proposed definition would not resolve. */
    LITRYN_PUBLISHING_TREE_NO_FIT,        /* Fit once: no group fits the image in proportion. */
    /* The document includes files (LANGUAGE_12 §7): its preview edits nothing until each edit is
     * known to stay in the main file; edit the main file in Source, an included file alone. */
    LITRYN_PUBLISHING_TREE_INCLUDED,
    /* A copy (master page, detach) would leave the source it reads: an artwork's inputs or
     * `\\body`, a frame of the artwork's own story, an id it cannot rename. Copy it in Source. */
    LITRYN_PUBLISHING_TREE_NOT_COPYABLE,
    /* Detach: a later decoration paints over this one; detach that one first. */
    LITRYN_PUBLISHING_TREE_DECORATION_ORDER,
    /* `layer:` is written on the object itself, so no group may wrap it here. */
    LITRYN_PUBLISHING_TREE_LAYERED
} litryn_publishing_tree_refusal;

typedef enum litryn_publishing_tree_field
{
    LITRYN_PUBLISHING_TREE_FIELD_TRANSLATE,
    LITRYN_PUBLISHING_TREE_FIELD_ROTATE,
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
    /* A shadow's or a glow's part (LANGUAGE_12 §5), `specified` which: 0 paint (`name` a colour's
     * name, or empty for `rgb` as an (r:, g:, b:) record), 1 offset (dx, dy; a shadow's only), 2
     * blur (`width`, positive), 3 opacity (`ratio[0]`, 0 to 1), each merged into the written
     * option as a stroke part is, `clear` taking the part back to its default; 4 the effect
     * itself: set adds it with its defaults where it is not written, clear removes it. */
    LITRYN_PUBLISHING_TREE_FIELD_SHADOW,
    LITRYN_PUBLISHING_TREE_FIELD_GLOW,
    LITRYN_PUBLISHING_TREE_FIELD_FEATHER, /* A positive length in `width`. */
    /* A group's text wrap (W2c, LANGUAGE_12 §5), on a page: `name` `bounds`, `jump` or
     * `jump-column`, `none` or `clear` removing it with its gap and side; its gap, a length of
     * zero or more in `width` written in points, `clear` or zero removing it; its side, `name`
     * `left`, `right`, `both` and with a binding `towards-spine`, `away-from-spine`, `largest` or
     * `clear` removing it. A gap or side needs the wrap. */
    LITRYN_PUBLISHING_TREE_FIELD_WRAP,
    LITRYN_PUBLISHING_TREE_FIELD_WRAP_GAP,
    LITRYN_PUBLISHING_TREE_FIELD_WRAP_SIDE,
    /* `skew:` x's angle (LANGUAGE_12 §5) in `ratio[0]`, counter-clockwise degrees below 90 in
     * magnitude, written as one Angle in place of what is written; `clear` removes it. */
    LITRYN_PUBLISHING_TREE_FIELD_SKEW,
    /* `arrange:` (LANGUAGE_12 §5), `name` row, column or grid: a grid with no count is written
     * `columns: 2` too, and a row or column loses the count; `clear` removes it with its count
     * and gap. `columns:` and `rows:` a grid's count, a whole number from 1 in `ratio[0]`, each
     * written in place of the other; a count is never cleared alone. `gap:` a length of zero or
     * more in `width`; `clear` removes it. Each needs what it belongs to. */
    LITRYN_PUBLISHING_TREE_FIELD_ARRANGE,
    LITRYN_PUBLISHING_TREE_FIELD_COLUMNS,
    LITRYN_PUBLISHING_TREE_FIELD_ROWS,
    LITRYN_PUBLISHING_TREE_FIELD_GAP
} litryn_publishing_tree_field;

typedef struct litryn_publishing_tree_request
{
    litryn_publishing_tree_action_kind action;
    const litryn_publishing_object_id *ids; /* An id, or #N: the Nth node of this revision. */
    size_t count;
    char target[LITRYN_PUBLISHING_ID_BYTES], before[LITRYN_PUBLISHING_ID_BYTES];
    char name[LITRYN_PUBLISHING_ID_BYTES];
    litryn_quantity_length dx, dy; /* Signed, absolute. */
    bool compact;                  /* Generated source format, as other generation planners. */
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
} litryn_publishing_tree_request;

/* The project path the editor gives an image it acquires: stable for its bytes, `.png`, `.jpg`,
 * `.pdf`, `.svg` or `.tif` by its format. */
void litryn_publishing_resource_path(const unsigned char digest[32],
                                     litryn_publishing_file_format format, char *out, size_t size);

/* An exact value's readable spelling, for an explanation; never parsed back. */
int litryn_publishing_value_spell(const litryn_quantity *value, char *out, size_t size);
/* A shared value as the editor shows it, NUL-terminated within `size`: a quantity as it spells,
 * a colour as its record, `(r: 180, g: 80, b: 40)`, a gradient as CSS draws it,
 * `linear-gradient(0deg, #1f4e79 0%, #decba4 100%)`, its angle turned to CSS's. */
int litryn_publishing_value_text(const litryn_publishing_value *value, char *out, size_t size);

/* Whether these bytes read a shared value. No planner overwrites such a field: it refuses, and
 * the author chooses between changing the definition and replacing the relationship. */
bool litryn_publishing_reads_value(const litryn_publishing *, litryn_authored_origin field);

/* A new \\font after the last declaration. The caller supplies the file at `path` and proves the
 * result resolves. */
litryn_result litryn_publishing_font_add(const litryn_publishing *, const litryn_source *,
                                         litryn_source_id, litryn_u64 revision, const char *family,
                                         unsigned face, const char *path, char *bytes,
                                         size_t capacity, litryn_source_edit *out);

/* Change the shared definition: the value's expression, or a new \\let after the last
 * declaration when `value_id` names none. A library's refuses: it is edited in the library. The
 * caller proves the result still resolves. An unchanged spelling is an empty edit. */
litryn_result litryn_publishing_value_set(const litryn_publishing *, const litryn_source *,
                                          litryn_source_id, litryn_u64 revision,
                                          const char *value_id, const char *expression,
                                          size_t expression_length, char *bytes, size_t capacity,
                                          litryn_source_edit *out);

/* Replace one relationship with a local fixed value: the field whose expression starts at
 * `start` takes the exact value it has now. Nothing moves; the declaration stays. */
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
                                       const litryn_publishing_object_id *order, size_t count,
                                       char *bytes, size_t capacity,
                                       litryn_publishing_thread_plan *);

typedef struct litryn_publishing_frame_create
{
    litryn_publishing_object_id id, page, story, after; /* Empty after inserts at story head. */
    litryn_quantity_length lengths[LITRYN_PUBLISHING_FRAME_LENGTHS];
    unsigned columns;
} litryn_publishing_frame_create;

typedef struct litryn_publishing_frame_plan
{
    litryn_source_edit edits[5];
    size_t count;
} litryn_publishing_frame_plan;

/* Create one canonical readable record and splice it into its story thread.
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

/* Readable-surface creation. Empty id is mandatory; native allocation chooses
 * a collision-free stable frame name. Empty story also creates a real blankline
 * story in the SAME plan; otherwise thread into that existing source story.
 * No existing name, Content or quota is changed. */
litryn_result litryn_publishing_create_frame_auto(const litryn_publishing *, const litryn_source *,
                                                  litryn_source_id, litryn_u64 revision,
                                                  const litryn_publishing_frame_create *, char *,
                                                  size_t, litryn_publishing_frame_plan *,
                                                  bool compact);
/* Explicitly add a page using a source page's exact paper/parent settings.
 * Local overrides and objects are not duplicated. New native page name is stable. */
litryn_result litryn_publishing_create_page(const litryn_publishing *, const litryn_source *,
                                            litryn_source_id, litryn_u64 revision,
                                            const char *reference, char *, size_t,
                                            litryn_publishing_frame_plan *, bool compact);

/* A field at the end of an artwork frame's text (LANGUAGE_12 §8): field 0 a running head,
 * `\\ref(\\heading(level: k))` (level 0 any; which 1 first, 2 last; show 1 number, 2 title, 0
 * the label), field 1 `\\page-count`. `frame` names the artwork's text frame, empty for its
 * first. Refuses a missing artwork or frame, `\\body` text and text not in braces. bytes owns
 * the insert for the edit's lifetime. */
litryn_result litryn_publishing_decoration_field(const litryn_publishing *, const litryn_source *,
                                                 litryn_source_id, litryn_u64 revision,
                                                 const char *artwork, const char *frame,
                                                 unsigned field, unsigned level, unsigned which,
                                                 unsigned show, char *bytes, size_t capacity,
                                                 litryn_source_edit *);

/* One input of a use, node `#N` (LANGUAGE_12 §3): `expression` replaces the value the use gives
 * input `input`, or is written into its options (with their own parentheses when it has none);
 * an empty expression removes that value, so the artwork's default applies. Refuses a node that
 * is no use, an input its artwork lacks, a comment inside what changes and a use in another file
 * of a book. The caller proves the result still resolves (a value of another kind, or a required
 * input left out, refuses there). An unchanged spelling is an empty edit. */
litryn_result litryn_publishing_use_input(const litryn_publishing *, const litryn_source *,
                                          litryn_source_id, litryn_u64 revision, const char *node,
                                          const char *input, const char *expression,
                                          size_t expression_length, char *bytes, size_t capacity,
                                          litryn_source_edit *out, bool compact);

/* Source-only decorations of a declared page or a flow: `decorations: [a, b]`, each a declared
 * artwork, written over its value or inserted first among its options; none writes `[]`. */
/* Write a page producer's `numbering:` (field 0: arabic, roman, upper-roman, alpha, upper-alpha,
 * symbols, none, or a page format such as `A-{n}`) or `start:` (field 1: a whole number from 1).
 * `owner` names a designed page or a paginate. An unchanged value is no edit. */
litryn_result litryn_publishing_page_numbering(const litryn_publishing *, const litryn_source *,
                                               litryn_source_id, litryn_u64 revision,
                                               const char *owner, unsigned field, const char *value,
                                               size_t length, char *bytes, size_t capacity,
                                               litryn_source_edit *);

/* Write `numbering:` for headings of one level (command 1), figures (2) or numbered lists (3, level
 * zero for any) into the `for:` style selecting them, declaring one when there is none. `value`
 * is arabic, roman, upper-roman, alpha, upper-alpha, symbols, none, or a format such as
 * `Chapter {n}`. An unchanged value is no edit. */
litryn_result litryn_publishing_counter_style(const litryn_publishing *, const litryn_source *,
                                              litryn_source_id, litryn_u64 revision,
                                              unsigned command, unsigned level, const char *value,
                                              size_t length, char *bytes, size_t capacity,
                                              litryn_source_edit *);

/* Paint a drawn shape with a named colour (LANGUAGE_12 §5): `color` names a `\\let` colour or
 * gradient, or a built-in colour, or is a CMYK record as source writes it, `(c: 80%, m: 10%, y:
 * 0%, k: 20%)`, each share a whole or at most two decimals from 0 to 100; written as the whole
 * `fill:` of a rectangle, ellipse or shape, or the paint of a line's `stroke:`, added where none is
 * written. The shape is its `#N`. An unchanged value is no edit. */
litryn_result litryn_publishing_graphic_paint(const litryn_publishing *, const litryn_source *,
                                              litryn_source_id, litryn_u64 revision,
                                              const char *graphic, const char *color, char *bytes,
                                              size_t capacity, litryn_source_edit *);

/* A drawn shape's `overprint:` (LANGUAGE_12 §5), `none`, `fill`, `stroke` or `both` (a line's
 * none or stroke): written, replacing the one written, or removed for `none`. The shape is its
 * `#N`. An unchanged value is no edit. */
litryn_result litryn_publishing_graphic_overprint(const litryn_publishing *, const litryn_source *,
                                                  litryn_source_id, litryn_u64 revision,
                                                  const char *graphic, const char *value,
                                                  char *bytes, size_t capacity,
                                                  litryn_source_edit *);

/* A rectangle's or ellipse's text wrap (LANGUAGE_12 §5), its `#N`: `field` 0 its `wrap:`, `none`
 * (removing it, with its `wrap-gap:` and `wrap-side:`), `bounds`, `jump` or `jump-column`; 1 its
 * `wrap-gap:` as one length in points, `6` written `6pt`, `0` removing it, on a shape with a wrap.
 * Written, replacing the one written, or removed: at most three edits in source order in out[],
 * *count of them; none when unchanged. A comment in what changes, or a shape W1 does not wrap, is
 * invalid. */
/* A frame's shape from the frame inspector (LANGUAGE_12 §5): `value` `rectangle` (its box's width
 * and height, no shape), `ellipse` (`shape: \\ellipse(width:, height:)` of its box), a declared
 * outline's name (`shape: name`) or `along:` and one (`along: name`, text on that path, T1). Its
 * `width:` and `height:`, or its `shape:`, give way to the new spelling; a frame leaving its path
 * loses every path option written on it too (T2e), each removal with its comma. At most seven
 * edits in byte order, one transaction; nothing when it already is that. Refused for a frame with
 * `area:`, a generated or repeated one, one not in a page's tree (its groups admitted), a name no
 * outline has, and a comment in what changes. */
litryn_result litryn_publishing_frame_shape(const litryn_publishing *, const litryn_source *,
                                            litryn_source_id, litryn_u64 revision,
                                            const char *frame, const char *value, char *bytes,
                                            size_t capacity, litryn_source_edit out[7],
                                            size_t *count);
/* A path frame's option from the frame inspector (STATUS "Text on a path"): `field` 0 its
 * `path-side` (`top` or `bottom`), 1 its `path-align` (`baseline`, `center`, `ascender` or
 * `descender`), 2 its `path-effect` (`rainbow`, `skew`, `ribbon`, `stair` or `gravity`). The
 * default (top, baseline, rainbow) removes the option; another value is written,
 * replacing the one written or after its `along:`. One edit, none when unchanged. Refused for a
 * frame not on a path, a generated or repeated one, a value the field has not, and a comment in
 * what changes. */
litryn_result litryn_publishing_frame_path_option(const litryn_publishing *, const litryn_source *,
                                                  litryn_source_id, litryn_u64 revision,
                                                  const char *frame, unsigned field,
                                                  const char *value, char *bytes, size_t capacity,
                                                  litryn_source_edit *out, size_t *count);
/* A frame's text placement from the frame inspector (STATUS "Frame alignment and growth"):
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
/* A shape's text wrap from the shape inspector (W1, STATUS "Text wrap"): `field` 0 its `wrap:`
 * (`none` removes it with its gap and side), 1 its `wrap-gap:` in points (0 removes it), 2 its
 * `wrap-side:` (`largest`, the default, removes it; `left`, `right`, `both`, and with a binding
 * `towards-spine`, `away-from-spine`), written after its `wrap:` or replacing the one written. At
 * most three edits; none when unchanged. Refused for a shape W1 and W2 do not wrap (one in an
 * artwork or a flow), a gap or side without a wrap, and a comment in what changes. */
litryn_result litryn_publishing_graphic_wrap(const litryn_publishing *, const litryn_source *,
                                             litryn_source_id, litryn_u64 revision,
                                             const char *graphic, unsigned field, const char *value,
                                             char *bytes, size_t capacity,
                                             litryn_source_edit out[3], size_t *count);

/* The longest value of one identity field, in bytes. */
#define LITRYN_PUBLISHING_IDENTITY_BYTES 1024u

/* Write one field of the document's identity (0 title, 1 author, 2 description, 3 keywords,
 * given as "a, b"), its CMYK profile (4 `cmyk-profile`, a project path ending in .icc or .icm,
 * LANGUAGE_12 §5) or its baseline grid (5 `baseline-grid`, 6 `baseline-grid-start`, LANGUAGE_12
 * §4: points to six decimals, `12.5`, written `12.5pt`), its paper's colour (7 `paper`, a declared
 * colour's name or a built-in other than `paper`, LANGUAGE_12 §5) or its slug (8 `slug`, decimal
 * inches written `0.5in` on every edge, LANGUAGE_12 §7) into \\document, adding the field, or a
 * \\document, when absent. An unchanged value is no edit; an empty profile or grid refuses
 * (remove it in Source); an empty paper or slug removes the option. */
litryn_result litryn_publishing_document_identity(const litryn_publishing *, const litryn_source *,
                                                  litryn_source_id, litryn_u64 revision,
                                                  unsigned field, const char *value, size_t length,
                                                  char *bytes, size_t capacity,
                                                  litryn_source_edit *);

/* Write `\\document(non-printing: [...])`: bit k names document layer k. None removes the field.
 * The document must declare layers. An unchanged set is no edit. */
litryn_result litryn_publishing_document_non_printing(const litryn_publishing *,
                                                      const litryn_source *, litryn_source_id,
                                                      litryn_u64 revision, unsigned layers,
                                                      char *bytes, size_t capacity,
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
 * \page copies the paper of the tail's page and is inserted directly after it, each
 * \frame copies the tail's box and, as written, its own fill, stroke, corner, overprint,
 * column rule and style (a comment in one refuses), and next links chain tail -> first -> ... ->
 * last.
 * IDs are the first free page<N> and frame<N>. Nothing else is rewritten or removed.
 * A tail on a generated page, a story with a flow, and a page, frame or story ceiling
 * refuse. One complete plan; failure leaves *out unchanged. Edits borrow plan bytes. */
litryn_result litryn_publishing_extend_thread(litryn_allocator, const litryn_publishing *,
                                              const litryn_source *, litryn_source_id,
                                              litryn_u64 revision, const char *tail, unsigned count,
                                              bool compact, litryn_publishing_extend_plan *);
void litryn_publishing_extend_plan_destroy(litryn_publishing_extend_plan *);

#endif
