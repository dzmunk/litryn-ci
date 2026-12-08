#ifndef LITRYN_LIBRARY_H
#define LITRYN_LIBRARY_H
#include "authored_lower.h"
#include "command_manifest.h"
#include "content_value.h"
#include "publishing.h"

/* Project-local libraries: `\use(house, file: "styles/house.litryn")`.
 * A module is one exact library file with its own Source, tokens, syntax and authored
 * result under its own SourceId, never concatenated into a document. Reading a module
 * parses and validates data only; no Lua runs. A bank maps project paths to modules.
 * Replacing a path's bytes makes a fresh module and resolution happens on the next graph
 * build, so a dependent recomposes from current bytes. A graph retains the modules it
 * resolved, so an older publication stays readable after a replacement.
 * docs/LANGUAGE.md#project-local-libraries owns the source contract. */

typedef enum litryn_library_outcome
{
    LITRYN_LIBRARY_VALID,
    LITRYN_LIBRARY_SYNTAX,      /* A syntax diagnostic in the library's own bytes. */
    LITRYN_LIBRARY_ADMISSION,   /* Prose, pages, frames, stories, \document, \use or 2nd \lua. */
    LITRYN_LIBRARY_DECLARATION, /* A declaration the graph refuses. */
    LITRYN_LIBRARY_MANIFEST     /* A refused \command declaration. */
} litryn_library_outcome;

/* Located in the module's own bytes. message is static text. */
typedef struct litryn_library_problem
{
    litryn_library_outcome outcome;
    size_t start, length, line, column; /* One-based line and column of start. */
    const char *message;
} litryn_library_problem;

/* What a typed text property of a library's style paints with (LANGUAGE_12 §5): a colour's print
 * value, and its spot ink's name, by which the document using it finds its own ink. */
typedef struct litryn_library_paint
{
    litryn_ink ink;
    char spot[LITRYN_INK_NAME_BYTES];
} litryn_library_paint;

/* Handle-free facts about one declared style: its values live in the module, so a
 * dependent reads them with no authored handle crossing a source boundary. */
struct litryn_library_style
{
    /* Each text property as typed[k], in the library's own names: OpenType words and sets
     * (`choice`), `tracking` an em length (`size`) and `math-font` a family name, besides the
     * first eight. Its `color` prints as `color`, or paints `gradient`; `underline`, `overline` and
     * `strike` (lines[0] to [2]) written as a line are that line, its paint resolved and
     * `line_paint` its ink, and Booleans otherwise; `text-stroke` (lines[3]) is a line, or `none`
     * (false, not `lined`); `overprint` is a choice, 0 to 3 for `none`, `fill`, `stroke` and
     * `both`. */
    litryn_content_property typed[LITRYN_PRESENTATION_PROPERTY_COUNT];
    litryn_library_paint color;
    /* A `color:` that is a gradient (LANGUAGE_12 §5), `count` stops, in the library's own names
     * (`typed`'s colour its first stop), each spot stop's ink named as `color`'s is. */
    litryn_gradient gradient;
    char gradient_spot[LITRYN_GRADIENT_STOPS][LITRYN_INK_NAME_BYTES];
    litryn_line_value lines[4];
    bool lined[4];
    litryn_library_paint line_paint[4];
    size_t typed_count;
    const litryn_library_module *module;
    litryn_authored_handle composition; /* In the module's authored result; null if absent. */
};

typedef struct litryn_library_view
{
    const litryn_source *source;
    const litryn_syntax_tree *syntax;
    litryn_source_id source_id; /* From the digest with the top bit set; never a document's. */
    const litryn_authored_result *authored;
    const litryn_publishing *graph;          /* Library's own declarations; NULL if refused. */
    const litryn_command_manifest *manifest; /* NULL if refused. */
    litryn_authored_handle setup;            /* Null without \lua. */
    size_t style_count;
    const litryn_library_style *styles; /* Parallel to the graph's styles. */
    unsigned char digest[32];
    litryn_library_problem problem;
} litryn_library_view;

/* Semantic refusal keeps a module holding its located problem and returns OK. */
litryn_result litryn_library_module_create(litryn_allocator, const void *bytes, size_t length,
                                           litryn_library_module **out);
void litryn_library_module_retain(litryn_library_module *);
void litryn_library_module_release(litryn_library_module *);
litryn_library_view litryn_library_module_view(const litryn_library_module *);

/* Relative, `/`-separated ASCII segments of letters, digits, `.`, `_` and `-`, ending in
 * `.litryn`. No empty, `.` or `..` segment, no leading `/`, no backslash, at most 255
 * bytes. Syntactic only: a host reading a directory still refuses symbolic links. */
bool litryn_library_path_valid(const unsigned char *path, size_t length);
/* The same path rule, ending in `.png`, `.jpg`, `.jpeg`, `.tif`, `.tiff`, `.pdf` or `.svg`. */
bool litryn_resource_path_valid(const unsigned char *path, size_t length);
/* The same path rule, ending in `.ttf` or `.otf`. */
bool litryn_font_path_valid(const unsigned char *path, size_t length);
/* The same path rule, ending in `.icc` or `.icm`: a CMYK profile (LANGUAGE_12 §5). */
bool litryn_profile_path_valid(const unsigned char *path, size_t length);

typedef enum litryn_library_use_status
{
    LITRYN_LIBRARY_USE_READY,
    LITRYN_LIBRARY_USE_PATH,
    LITRYN_LIBRARY_USE_MISSING,
    LITRYN_LIBRARY_USE_PIN,
    LITRYN_LIBRARY_USE_REFUSED
} litryn_library_use_status;

/* What one \use declares and finds, read tolerantly so a dependency list can show every
 * declaration even when the graph refuses the first. Never authority for composition. */
typedef struct litryn_library_use
{
    char library[LITRYN_PUBLISHING_ID_BYTES];
    char path[LITRYN_PUBLISHING_PATH_BYTES];
    bool pinned;
    litryn_library_use_status status;
    const litryn_library_module *module; /* In the bank, while it stays unchanged; or NULL. */
} litryn_library_use;

litryn_result litryn_library_declared_uses(litryn_allocator, const litryn_source *,
                                           litryn_source_id, const litryn_authored_result *,
                                           const litryn_library_bank *, litryn_vector *out);

litryn_result litryn_library_bank_create(litryn_allocator, litryn_library_bank **out);
void litryn_library_bank_destroy(litryn_library_bank *);
/* Identical bytes keep the parsed module, also across paths: a digest match re-parses
 * nothing. Different bytes replace the entry atomically. Failure leaves the bank unchanged. */
litryn_result litryn_library_bank_supply(litryn_library_bank *, const char *path, const void *bytes,
                                         size_t length);
/* A module for new bytes of a file the bank holds, made without changing the bank (a book's
 * transaction stages each of its files before commitment, LANGUAGE_12 §7): a module of the bank
 * with the same bytes, retained, or a new one. INVALID_ARGUMENT when the bank holds no file at
 * that path. The caller installs it or releases it. */
litryn_result litryn_library_bank_stage(const litryn_library_bank *, const char *path,
                                        const void *bytes, size_t length,
                                        litryn_library_module **staged);
/* Installs a staged module at its path: a pointer swap that allocates nothing and cannot fail;
 * the generation advances when the module differs. A path the bank lost releases it. */
void litryn_library_bank_install(litryn_library_bank *, const char *path,
                                 litryn_library_module *staged);
/* Exact bytes of one project file an \\image, a \\font or a `cmyk-profile:` locates. The bank owns
 * a copy and its digest is the file's identity; different bytes at a path replace it, and take
 * effect at the next graph build. Failure leaves the bank unchanged. */
litryn_result litryn_library_bank_supply_asset(litryn_library_bank *, const char *path,
                                               const void *bytes, size_t length);
/* The same, for an image file its reader refused (`refusal`, not NONE): held so that the document
 * naming it still opens, every \image naming the file refused with that problem where it stands
 * until other bytes replace it (LIVE_PUBLISHING "Immutable image paint"). NONE is
 * litryn_library_bank_supply_asset. */
litryn_result litryn_library_bank_hold_asset(litryn_library_bank *, const char *path,
                                             const void *bytes, size_t length,
                                             litryn_publishing_hint refusal);

/* The alpha outline of the transparent PNG at `path` (litryn_raster_view.outline: per row as
 * shown, the first column whose alpha is not zero and one past the last), which only a host that
 * decodes the file can trace; the bank owns a copy, which other bytes at the path drop. The graph
 * reads it for `wrap: outline`. INVALID_ARGUMENT when the bank holds no file there. */
litryn_result litryn_library_bank_supply_outline(litryn_library_bank *, const char *path,
                                                 const uint32_t *spans, size_t rows);
/* litryn_library_bank_supply_asset with the file's outline (NULL spans: none), as one change: on
 * failure neither is supplied. */
litryn_result litryn_library_bank_supply_image(litryn_library_bank *, const char *path,
                                               const void *bytes, size_t length,
                                               const uint32_t *spans, size_t rows);

/* Forget one file, for a transaction that supplied it and then did not commit. */
void litryn_library_bank_remove_asset(litryn_library_bank *, const char *path);

typedef struct litryn_library_asset
{
    const char *path;
    const unsigned char *digest; /* 32 bytes. */
    const unsigned char *bytes;
    size_t length;
    litryn_publishing_hint refusal; /* Held refused (litryn_library_bank_hold_asset); else NONE. */
    /* A transparent PNG's alpha outline its host supplied, two per row; NULL none. */
    const uint32_t *outline;
    size_t outline_rows;
} litryn_library_asset;

/* False when the bank holds no file at that path, or no bank was given. */
bool litryn_library_bank_asset(const litryn_library_bank *, const char *path,
                               litryn_library_asset *out);
size_t litryn_library_bank_asset_count(const litryn_library_bank *);
litryn_library_asset litryn_library_bank_asset_at(const litryn_library_bank *, size_t index);
/* A bank's module for a path, or NULL. */
litryn_library_module *litryn_library_bank_find(const litryn_library_bank *, const char *path);
size_t litryn_library_bank_count(const litryn_library_bank *);
litryn_result litryn_library_bank_at(const litryn_library_bank *, size_t index, const char **path,
                                     const litryn_library_module **module);
/* Bumps whenever a path's bytes change; a session compares it to mark a publication stale. */
litryn_u64 litryn_library_bank_generation(const litryn_library_bank *);

/* Books (LANGUAGE_12 §7, Includes): `\include("chapters/one.litryn")` at a file's root splices
 * that project file's page producers, stories and declarations in place, and an included file
 * may \include in turn. An included file is a `.litryn` module of the bank, as a library is;
 * which declaration names a file decides what it may hold. Each file keeps its own Source and
 * SourceId: the composed result's source entry 0 is the session's own file and entry k + 1 is
 * files[k], depth first in reading order, every origin in its own file. */
#define LITRYN_LIBRARY_INCLUDE_DEPTH 16  /* Files below the main file, at most. */
#define LITRYN_LIBRARY_INCLUDE_FILES 256 /* Files of one book, the main file among them. */

typedef struct litryn_library_include
{
    char path[LITRYN_PUBLISHING_PATH_BYTES];
    /* The \include naming it, in its parent's bytes (whole.source_entry is the parent's entry);
     * zero for the book's main file in an included file's session. */
    litryn_authored_origin whole;
    litryn_u32 parent; /* Entry of that file; LITRYN_AUTHORED_SPLICE_ROOT for the main file. */
    const litryn_library_module *module; /* Retained by the book. */
} litryn_library_include;

struct litryn_library_book
{
    litryn_allocator allocator;
    litryn_authored_result *authored; /* Composed; NULL when the book has no other file. */
    litryn_library_include *files;
    size_t count;
};

/* Reads the root \include declarations of `authored` (the session's own file lowered alone) and
 * of every file they name, depth first, and lowers the book into one result. With `book` and
 * `own` NULL the session's file is the main file. Otherwise it is the file at project path `own`
 * within the book whose main file the bank holds at `book`: the walk starts there, reads the
 * main file and its other files from the bank and never edits them, and takes the session's
 * Source wherever `own` is named. A refusal (a malformed \include, an invalid path, a file the
 * bank lacks, a file with syntax problems, a file included twice, a cycle, past the depth or
 * file bound, `own` not in its book) returns OK with the report saying why and an empty book:
 * at an \include of the session's own file; at the one leading to another file (or the start of
 * the session's file) with that file's path, line and column. The book borrows the session's
 * Source and syntax only during the call; it keeps the modules' Sources, which the composed
 * result reads. Operational failure leaves *out empty. */
litryn_result litryn_library_book_compose(litryn_allocator, const litryn_source *,
                                          const litryn_syntax_tree *, litryn_source_id,
                                          const litryn_authored_result *,
                                          const litryn_library_bank *, const char *book,
                                          const char *own, litryn_library_book *out,
                                          litryn_publishing_report *report);
void litryn_library_book_destroy(litryn_library_book *);
/* The file of the book an origin stands in, or NULL for the session's own file's bytes. */
const litryn_library_include *litryn_library_book_file(const litryn_library_book *,
                                                       litryn_authored_origin);
/* The file the session's own file includes that leads to an origin's file (itself, or the one
 * whose files hold it), or NULL for the session's own bytes and for a file it does not lead to. */
const litryn_library_include *litryn_library_book_top(const litryn_library_book *,
                                                      litryn_authored_origin);
/* Where a problem at an origin stands in the session's own file: the origin itself there; else
 * at the \include leading to its file, or at the file's start when none does (the main file's
 * or a sibling's, in an included file's session). */
litryn_authored_origin litryn_library_book_place(const litryn_library_book *,
                                                 litryn_authored_origin);
/* One-based line and column of an offset in a module's bytes; any of LF, CR and CRLF ends a
 * line. */
void litryn_library_position(const litryn_library_module *, size_t offset, size_t *line,
                             size_t *column);
#endif
