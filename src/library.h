#ifndef LITRYN_LIBRARY_H
#define LITRYN_LIBRARY_H
#include "authored_reuse.h"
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
    LITRYN_LIBRARY_SYNTAX,     /* Written wrong: its syntax, or a command that has no place. */
    LITRYN_LIBRARY_ADMISSION,  /* Prose, pages, frames, stories, \document, \use or 2nd \lua. */
    LITRYN_LIBRARY_DECLARATION /* A declaration the graph refuses. */
} litryn_library_outcome;

/* Located in the module's own bytes. message is static text. */
typedef struct litryn_library_problem
{
    litryn_library_outcome outcome;
    size_t start, length, line, column; /* One-based line and column of start. */
    const char *message;
} litryn_library_problem;

/* Facts about one declared style: its values live in the module, so a dependent reads them
 * with no authored handle crossing a source boundary; its box's handles are the module's own,
 * read only against the module's view. */
struct litryn_library_style
{
    /* Each text property as typed[k], in the library's own names: OpenType words and sets
     * (`choice`), `tracking` an em length (`size`) and `math-font` a family name, besides the
     * first eight. Its `color` prints as `ink`, or paints `gradient`; `underline`, `overline` and
     * `strike` (lines[0] to [2]) written as a line are that line, its paint resolved, and Booleans
     * otherwise; `text-stroke` (lines[3]) is a line, or `none` (false, not `lined`); `overprint`
     * is a choice, 0 to 3 for `none`, `fill`, `stroke` and `both`. */
    litryn_content_property typed[LITRYN_PRESENTATION_PROPERTY_COUNT];
    litryn_ink ink;
    /* A `color:` that is a gradient (LANGUAGE §5), `count` stops held in the library's graph's
     * lists (`typed`'s colour its first stop). */
    litryn_gradient gradient;
    litryn_line_value lines[4];
    bool lined[4];
    size_t typed_count;
    /* Its paragraph box (LANGUAGE §6): bit k of `box_set` when box property k (a
     * litryn_publishing_box_property) is written, `box[k]` its value in the module's authored
     * result, which only a reader of the module's own view (its source, authored result and graph,
     * so its own names) reads. The library's graph admitted each when it was built. */
    unsigned box_set;
    litryn_authored_handle box[LITRYN_PUBLISHING_BOX_PROPERTIES];
    const litryn_library_module *module;
    litryn_authored_handle composition; /* In the module's authored result; null if absent. */
};

typedef struct litryn_library_view
{
    const litryn_source *source;
    const litryn_syntax_tree *syntax;
    litryn_source_id source_id; /* From the digest with the top bit set; never a document's. */
    const litryn_authored_result *authored;
    const litryn_publishing *graph;          /* Library's own declarations; NULL for no library. */
    const litryn_command_manifest *manifest; /* The graph's; NULL without one. */
    litryn_authored_handle setup;            /* Null without \lua. */
    /* Its root children that are \\artwork declarations: a document using it composes with them. */
    const size_t *artworks;
    size_t artwork_count;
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
/* The next of the graphs that say what a document asks its host for (litryn_publishing_view.
 * families): its own, `graph`, then that of each library it uses, read into `library`; NULL after
 * the last. *next is 0 for the first. */
const litryn_publishing_view *litryn_library_next_asking(const litryn_publishing_view *graph,
                                                         size_t *next,
                                                         litryn_publishing_view *library);

/* Relative, `/`-separated ASCII segments of letters, digits, `.`, `_` and `-`, ending in
 * `.litryn`. No empty, `.` or `..` segment, no leading `/`, no backslash, at most 255
 * bytes. Syntactic only: a host reading a directory still refuses symbolic links. */
bool litryn_library_path_valid(const unsigned char *path, size_t length);
/* The same path rule, ending in `.png`, `.jpg`, `.jpeg`, `.tif`, `.tiff`, `.pdf` or `.svg`. */
bool litryn_resource_path_valid(const unsigned char *path, size_t length);
/* The same path rule, ending in `.ttf` or `.otf`, or `.ttc` or `.otc` for a collection. */
bool litryn_font_path_valid(const unsigned char *path, size_t length);
/* The same path rule, ending in `.icc` or `.icm`: a CMYK profile (LANGUAGE §5). */
bool litryn_profile_path_valid(const unsigned char *path, size_t length);

/* How many faces a font file holds: one for a single face's file, its count for a collection
 * (`ttcf`) whose offset table lies within the file, else zero. */
size_t litryn_font_file_face_count(const unsigned char *bytes, size_t length);

/* Whether face `index`'s table directory lists table `tag` lying within the file. */
bool litryn_font_file_has_table(const unsigned char *bytes, size_t length, size_t index,
                                const char tag[4]);

/* Face `index`'s embedding permission (litryn_font_embedding): its OS/2 fsType's. A face this does
 * not read (no such face, or no table directory within the file) is installable here; composition
 * refuses it on its own terms. */
litryn_font_embedding litryn_font_file_embedding(const unsigned char *bytes, size_t length,
                                                 size_t index);

/* What one face's file says of itself, as a \\font declaring it writes it (LANGUAGE "Fonts"): its
 * family, the typographic family name (OpenType name ID 16, else 1, Windows Unicode first, else
 * Macintosh ASCII), `family_length` bytes of UTF-8 that litryn_font_file_family writes from the
 * name record `name` (within the file's bytes, which must outlive it); `weight` its OS/2
 * usWeightClass within 100 to 900 and `width` its usWidthClass in thousandths, each zero where it
 * is 400 or 100% or where a variable axis (`wght`, `wdth`) covers it; italic where OS/2
 * fsSelection marks it italic or oblique (else head macStyle); and its embedding permission. */
typedef struct litryn_font_file_face
{
    const unsigned char *name;
    size_t name_length;
    bool wide; /* UTF-16BE, else ASCII. */
    size_t family_length;
    unsigned weight, width;
    bool italic;
    litryn_font_embedding embedding;
} litryn_font_file_face;

/* Face `index` of a font file (zero for a single face's). False, *out unchanged, when the bytes
 * hold no such face's table directory, or it has no family name. */
bool litryn_font_file_describe(const unsigned char *bytes, size_t length, size_t index,
                               litryn_font_file_face *out);

/* A described face's family name: `family_length` bytes of UTF-8 into `family`, then NUL. */
void litryn_font_file_family(const litryn_font_file_face *face, char *family);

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
    const char *library;          /* Held in the caller's names, whole; "" for none. */
    const char *path;             /* Held there too, whole. */
    litryn_authored_origin whole; /* The \\use, in the bytes read. */
    bool pinned;
    litryn_library_use_status status;
    const litryn_library_module *module; /* In the bank, while it stays unchanged; or NULL. */
} litryn_library_use;

litryn_result litryn_library_declared_uses(litryn_allocator, const litryn_source *,
                                           litryn_source_id, const litryn_authored_result *,
                                           const litryn_library_bank *, litryn_vector *out,
                                           litryn_held_text *names);

litryn_result litryn_library_bank_create(litryn_allocator, litryn_library_bank **out);
void litryn_library_bank_destroy(litryn_library_bank *);
/* Identical bytes keep the parsed module, also across paths: a digest match re-parses
 * nothing. Different bytes replace the entry atomically. Failure leaves the bank unchanged. */
litryn_result litryn_library_bank_supply(litryn_library_bank *, const char *path, const void *bytes,
                                         size_t length);
/* A module for new bytes of a file the bank holds, made without changing the bank (a book's
 * transaction stages each of its files before commitment, LANGUAGE §7): a module of the bank
 * with the same bytes, retained, or a new one. INVALID_ARGUMENT when the bank holds no file at
 * that path. The caller installs it or releases it. */
litryn_result litryn_library_bank_stage(const litryn_library_bank *, const char *path,
                                        const void *bytes, size_t length,
                                        litryn_library_module **out);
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
 * naming it still opens, every \image naming the file that problem where it stands, left out
 * (LANGUAGE "Problems and their stand-ins"), until other bytes replace it (PUBLISHING
 * "Immutable image paint"). NONE is litryn_library_bank_supply_asset. */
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

/* Reserve a new image and its outline for a source transaction. No other change to the bank
 * until finish: install it if the source change committed, otherwise release all its storage.
 * Until then the bank and its generation are unchanged. */
typedef struct litryn_library_addition litryn_library_addition;
litryn_result litryn_library_bank_stage_image(const litryn_library_bank *, const char *path,
                                              const void *bytes, size_t length,
                                              const uint32_t *spans, size_t rows,
                                              litryn_library_addition **out);
/* The files for checking the proposed source, including the image it will acquire if any. */
const litryn_library_bank *litryn_library_bank_for_trial(const litryn_library_bank *,
                                                         const litryn_library_addition *);

void litryn_library_bank_finish_image(litryn_library_bank *, litryn_library_addition *,
                                      bool committed);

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

/* Books (LANGUAGE §7, Includes): `\include("chapters/one.litryn")` at a file's root splices
 * that project file's page producers, stories and declarations in place, and an included file
 * may \include in turn. An included file is a `.litryn` module of the bank, as a library is;
 * which declaration names a file decides what it may hold. Each file keeps its own Source and
 * SourceId: the composed result's source entry 0 is the session's own file and entry k + 1 is
 * files[k], depth first in reading order, every origin in its own file. */
#define LITRYN_LIBRARY_INCLUDE_DEPTH 16 /* Files below the main file, at most. */

typedef struct litryn_library_include
{
    const char *path; /* Held by the book, whole. */
    /* The \include naming it, in its parent's bytes (whole.source_entry is the parent's entry);
     * zero for the book's main file in an included file's session. */
    litryn_authored_origin whole;
    litryn_u32 parent; /* Entry of that file; LITRYN_AUTHORED_BOOK_MAIN for the main file. */
    const litryn_library_module *module; /* Retained by the book. */
    /* A library a file of the book `\\use`s that declares artworks (LANGUAGE §7 "Project-local
     * libraries"): composed for its `\\artwork` declarations alone, after that `\\use` (`whole`),
     * and no file of the book. */
    bool used;
} litryn_library_include;

/* An \include that takes no file in (LANGUAGE "Problems and their stand-ins"): the graph leaves it
 * out, and everything else of the book stands. */
typedef struct litryn_library_unread
{
    litryn_authored_origin whole; /* The \include, in the file it is written in. */
    litryn_authored_origin at;    /* What is wrong of it: all of it, or bytes of its path. */
    litryn_publishing_outcome outcome;
    litryn_publishing_hint hint;
    /* The path it names, "" for none, and whether that is missing or no path there can be; a
     * cycle's `chain`. Its texts are the book's. */
    litryn_publishing_dependency dependency;
} litryn_library_unread;

struct litryn_library_book
{
    litryn_allocator allocator;
    litryn_authored_result *authored; /* Composed; NULL when the book has no other file. */
    /* The session's own file's result with what the composed one shares of the book's other files
     * (litryn_authored_reuse_book), where the one given is none: the next edit is made to it. */
    litryn_authored_result *own;
    litryn_library_include *files;
    size_t count;
    /* The \includes that take no file in (litryn_library_unread), in reading order. */
    litryn_vector unread;
    litryn_held_text paths; /* Its files' paths, and what `unread` names. */
    /* The session's own file is no file of the book but a library one of its files \use's
     * (EDITOR_APP "Library sessions"): nothing of it is composed (its entry is detached), and
     * the session supplies its bytes to the bank at its path for the \use to read. */
    bool library;
};

/* Reads the root \include declarations of `authored` (the session's own file lowered alone) and
 * of every file they name, depth first, and lowers the book into one result. With `book` and
 * `own` NULL the session's file is the main file. Otherwise it is the file at project path `own`
 * within the book whose main file the bank holds at `book`: the walk starts there, reads the
 * main file and its other files from the bank and never edits them, and takes the session's
 * Source wherever `own` is named; when no file includes `own` but one \use's it (read as
 * litryn_library_declared_uses reads), the book composes without it (out->library). An \include
 * that takes no file in (malformed, an invalid path, a file the bank lacks or one included before,
 * a cycle, past the depth) is listed in out->unread, and the book composes without it; so does a
 * file with problems of its own. A refusal (a main file the bank lacks, `own` not in its book)
 * returns OK with the report saying why and an empty book. The book borrows the session's Source
 * and syntax only during the call; it keeps the modules' Sources, which the composed result reads.
 * Operational failure leaves *out empty. */
litryn_result litryn_library_book_compose(
    litryn_allocator, const litryn_source *, const litryn_syntax_tree *, litryn_source_id,
    const litryn_authored_result *, const litryn_library_bank *, const char *book, const char *own,
    const litryn_library_book *last, litryn_library_book *out, litryn_publishing_report *report);
void litryn_library_book_destroy(litryn_library_book *);
/* The file of the book an origin stands in, or NULL for the session's own file's bytes. */
const litryn_library_include *litryn_library_book_file(const litryn_library_book *,
                                                       litryn_authored_origin);
/* Where a problem at an origin stands in the session's own file: the origin itself there; else
 * at the \include leading to its file, or at the file's start when none does (the main file's
 * or a sibling's, in an included file's session). */
litryn_authored_origin litryn_library_book_place(const litryn_library_book *,
                                                 litryn_authored_origin);

/* A visual a Lua command returned (LANGUAGE §9 "Results"): its spelling, one built-in visual
 * command, read as source under its own Source and authored result, never the document's, for the
 * graph to read where the call stands. Parsing runs no Lua. `valid` is false when the spelling has
 * a syntax problem; the fragment is then still owned and destroyed by the caller. */
typedef struct litryn_library_fragment
{
    litryn_allocator allocator;
    litryn_source *source;
    struct litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
    litryn_authored_result *authored;
    bool valid;
} litryn_library_fragment;

litryn_result litryn_library_fragment_parse(litryn_allocator, const void *bytes, size_t length,
                                            litryn_source_id, litryn_library_fragment *out);
void litryn_library_fragment_destroy(litryn_library_fragment *);
#endif
