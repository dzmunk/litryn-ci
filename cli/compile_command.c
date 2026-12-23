#include "compile_command.h"
#include "authored_lower.h"
#include "command_manifest.h"
#include "compatibility.h"
#include "date_names.h"
#include "editor_protocol.h"
#include "font_catalogue.h"
#include "host_publication.h"
#include "library.h"
#include "litryn/lexer.h"
#include "litryn/syntax.h"
#include "live_session.h"
#include "math_parse.h"
#include "native_policy.h"
#include "plan_stores.h"
#include "platform.h"
#include "preview_policy.h"
#include "problem_text.h"
#include "project_reader.h"
#include "publication_compile.h"
#include "resource_digest.h"
#include "scope_names.h"
#include "source_excerpt.h"
#include "utf8.h"
#include "watch.h"
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum
{
    EXIT_DONE = 0,
    EXIT_OPERATIONAL = 1,
    EXIT_USAGE = 2,
    EXIT_LANGUAGE = 3,
    EXIT_GEOMETRY = 4,
    EXIT_DEPENDENCY = 5,
    EXIT_WORK = 6,
    EXIT_BLOCKED = 7,
    EXIT_NO_PAGES = 8
};

#define NO_OFFSET SIZE_MAX
/* No fixed allowance, like the interactive worker (DEVELOPMENT "No artificial limits"): a file's
 * bytes are read as they are, and the host's quota (job.memory.limit) is the memory the platform
 * has, so a document past it is refused rather than ended by the system. */
#define HOST_BYTES SIZE_MAX

/* The help, in parts: each string literal stays within C's guaranteed length. */
static const char help[] =
    "Usage: litryn compile FILE [options]\n"
    "\n"
    "Typeset FILE, a .litryn document or a .litryn-project, and write it beside FILE as PDF:\n"
    "notes.litryn becomes notes.pdf. FILE itself is never changed. A run that succeeds prints\n"
    "nothing; each problem or warning prints as FILE:LINE:COLUMN (the column counted in bytes)\n"
    "with its line and a caret under the place, and a name that names nothing suggests the\n"
    "closest one.\n"
    "\n"
    "Output:\n"
    "  -o OUTPUT            Write OUTPUT instead; - writes to standard output, in the format\n"
    "                       given\n"
    "  --format FORMAT      pdf, svg (a single page), facts (the canonical layout facts,\n"
    "                       binary LTF1LE with the fonts used, for comparing layouts exactly),\n"
    "                       html (reflowable: a folder, FILE-html beside FILE, holding\n"
    "                       index.html, style.css and images) or epub (an EPUB 3 book);\n"
    "                       otherwise from OUTPUT's .pdf, .svg, .ltf or .epub, or pdf\n"
    "  --check              Typeset and check, writing nothing\n"
    "  --watch              Typeset again on each save of FILE or of a file it read, saying\n"
    "                       one line a run, until stopped (Ctrl+C)\n"
    "  --allow-problems     Write a document with problems as it typesets, each problem left\n"
    "                       as its source text and reported as a warning\n"
    "  --pdf-standard x4    Write PDF/X-4 for print, the document's cmyk-profile its output\n"
    "                       intent; dated by SOURCE_DATE_EPOCH when set, otherwise now\n"
    "  --pdf-uncompressed   Leave the PDF's streams and images uncompressed, to read them\n"
    "  --date YYYY-MM-DD    The date \\today prints where the document writes no date:;\n"
    "                       otherwise SOURCE_DATE_EPOCH's day when set, otherwise today\n"
    "\n";
static const char help_fonts[] =
    "Fonts:\n"
    "  A document declaring no \\font is set in Tinos, and a family of the bundled catalogue\n"
    "  (Source Serif 4, EB Garamond, ...) is found by its name: no option is needed. Fonts\n"
    "  installed on the computer are never used.\n"
    "  --font-dir DIR       Read Tinos-{Regular,Bold,Italic,BoldItalic}.ttf from DIR instead\n"
    "  --font-catalogue DIR Read the bundled catalogue's families from DIR instead\n"
    "  --font-bundle DIR    Read the fallback fonts from DIR instead: the Noto family for each\n"
    "                       script, setting text the document's own fonts cannot\n"
    "  --math-font FILE     Set maths in FILE, an OpenType maths font, instead of STIX Two Math\n"
    "  --embedding-licensed SHA256\n"
    "                       Embed the font file of this SHA-256 though its licence forbids\n"
    "                       embedding, as you hold a licence that allows it; repeatable, for\n"
    "                       this run only\n"
    "  --hyphenation DIR    Read the hyphenation patterns from DIR instead, a file for each\n"
    "                       language such as en-US.hyph; text in a language without one is\n"
    "                       not hyphenated, with a warning\n"
    "\n";
static const char help_trust[] =
    "Trust:\n"
    "  --evaluate           Let the document and the libraries it uses run their Lua; nothing\n"
    "                       in a file can allow it\n"
    "  --library-root DIR   The folder every \\use, \\include, \\image and \\font path is read\n"
    "                       in, never leaving it or following a symbolic link; default\n"
    "                       FILE's folder\n"
    "  --memory SIZE        The most memory typesetting may use, in bytes or with K, M, G or\n"
    "                       T; default what the computer has free when the run starts. A\n"
    "                       document needing more is refused (exit 6)\n"
    "\n"
    "Reproducibility and proof:\n"
    "  --release NAME       The Litryn release whose bundled fonts, hyphenation and line\n"
    "                       breaking typeset (default this build's newest); never written\n"
    "                       in the document\n"
    "  --expect-language N      The language version the document was written for\n"
    "  --expect-layout ID       The layout a proof was made with, as --json reports it\n"
    "  --expect-resources HEX   The digest of the fonts, images and data a proof used\n"
    "  --expect-build HEX       The digest of the build a proof was made with\n"
    "  --require-exact-proof    Refuse rather than warn when one of these differs; needs\n"
    "                           --expect-layout, --expect-resources and --expect-build\n"
    "\n";
static const char help_notes[] =
    "Diagnostics:\n"
    "  --verbose            Also say what the run used: its family, page, pages and output\n"
    "  --json               Print the report, its digests and the problems as one JSON object\n"
    "  --explain            Say why each paragraph broke and moved where it did, and where\n"
    "                       each of its settings came from\n"
    "  --help               Show this help\n"
    "\n"
    "A .litryn-project carries its own fonts, images and libraries, each checked against the\n"
    "digest it records, and takes no --font-dir or --library-root.\n"
    "\n";
static const char help_status[] =
    "Exit status:\n"
    "  0  Success\n"
    "  1  The computer failed: reading or writing a file, or out of memory\n"
    "  2  Usage: an unknown or invalid option, Lua without --evaluate, OUTPUT naming an\n"
    "     input, a damaged project file, svg of several pages\n"
    "  3  The document: its syntax, a name that names nothing, a value, Lua that stopped;\n"
    "     a document with problems, unless --allow-problems\n"
    "  4  Layout: a placement or page structure that cannot be made\n"
    "  5  Something missing: a font, an image, a library; a file not the bytes it is\n"
    "     pinned to; a proof that differs, with --require-exact-proof\n"
    "  6  Too much work: memory, page numbers too wide, Lua past its limits\n"
    "  7  Not fit for output: text that does not fit (overset, unplaced, overfull);\n"
    "     what PDF/X-4 cannot take\n"
    "  8  No pages: the document places nothing, and pdf and svg need a page\n";

#ifndef LITRYN_BUILD_INPUTS
#define LITRYN_BUILD_INPUTS "unknown"
#endif
#define PROVIDER_STRING(x) #x
#define PROVIDER_FLAG(x) PROVIDER_STRING(x)

typedef enum output_format
{
    FORMAT_NONE,
    FORMAT_PDF,
    FORMAT_SVG,
    FORMAT_FACTS,
    FORMAT_HTML,
    FORMAT_EPUB
} output_format;

static const char *const format_names[] = {"none", "pdf", "svg", "facts", "html", "epub"};

typedef struct options
{
    const char *input, *output, *font_dir, *library_root, *math_font, *release, *pdf_standard;
    const char *hyphenation, *font_catalogue, *font_bundle;
    const char *memory;
    const char *date; /* --date: the date \\today prints where the document writes none. */
    output_format format;
    bool evaluate, check, json, explain, require_exact, pdf_uncompressed, allow_problems, verbose;
    bool watch;
    const char *expect_language, *expect_layout, *expect_resources, *expect_build;
    /* Each --embedding-licensed digest, read from argv where it stands. */
    char **argv;
    int argc;
    size_t licensed_count;
    /* With no -o and no --check, INPUT's name with its format's extension, beside it. */
    char named_output[4096];
} options;

typedef struct quota
{
    size_t live, peak, limit;
    bool limited;
} quota;

/* Each text held whole in the job's texts. */
typedef struct diagnostic
{
    size_t line, column; /* Zero when the message has no source location. */
    const char *file;    /* An included file's project path; "" for INPUT. */
    const char *message;
} diagnostic;

/* What actually governed this run: host baseline, and what source settings chose. */
typedef struct effective
{
    double baseline_pt, page_width_pt, page_height_pt;
    bool page_known, line_composer;
    const char *language;
    size_t language_length;
} effective;

typedef struct job
{
    options o;
    quota memory;
    litryn_allocator allocator;
    litryn_vector diagnostics; /* diagnostic, however many the run reports. */
    /* The diagnostics' texts and the paths a run tried, whole, for the run. */
    litryn_held_text texts;
    /* The document's problems, each standing in where it is (LANGUAGE "Problems and their
     * stand-ins"): composition goes on, and output is refused unless --allow-problems. `meaning`
     * counts the rest of its meaning's issues (a reference with no target, a duplicate label),
     * which block output likewise. */
    size_t problems, meaning;
    litryn_vector input;
    litryn_platform_status input_stat;
    /* With --watch, every file this run reads, so that a save of one runs it again. */
    litryn_watch *watching;
    litryn_source *source;
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
    litryn_authored_result *authored; /* The book's composed result when INPUT includes files. */
    litryn_authored_result *lowered;  /* INPUT alone. */
    litryn_library_book book;
    litryn_font_opentype *fonts;
    struct litryn_hyphenation_liang_registry *hyphenation; /* The release's packs, read on use. */
#if LITRYN_NATIVE_RASTER
    litryn_raster_image **resources; /* In digest order, grown as they load. */
    size_t resource_capacity;
#endif
    size_t resource_count;
    /* Minimum graph: names stories and resources, until compose hands it to the composition as
     * its own (it is that graph: the same source, authored result, libraries and trust). What the
     * route reads of it after that is kept: each source story's first byte (`story_starts`), the
     * used libraries (`uses`) and the profile it gives the summary when composition gives none. */
    litryn_publishing *declared;
    litryn_vector story_starts, uses;
    litryn_held_text use_names; /* The kept uses' library names, held again here. */
    effective declared_profile;
    /* The publication graph of the source, its authored result and its libraries, built once
     * when the libraries are settled (load_libraries) and read by every gate after it
     * (declared_graph); graph_declared takes its result as `declared`. */
    litryn_publishing_report graph;
    litryn_publication_compiled compiled;
    litryn_publication_compile_report report;
    litryn_plan_stores plans; /* Until the document is composed (compose). */
    litryn_document_request policy;
    litryn_native_preflight preflight;
    litryn_library_bank *libraries;
    litryn_project project;
    size_t output_bytes;
    unsigned char source_digest[32], output_digest[32];
    unsigned char (
        *font_digests)[32]; /* One per face, sized to them (DEVELOPMENT "No artificial limits"). */
    size_t font_digest_count;
    size_t math_digest;
    /* Where the maths face came from, for messages: its file, or the project. */
    const char *math_from;
    /* The --embedding-licensed digests, 32 bytes each (LANGUAGE "Fonts"), once read. */
    unsigned char *licensed;
    char resources_identity[65], build_identity[65];
    litryn_compatibility_report compatibility;
    litryn_vector explanations;
    uint32_t date;        /* The date given to the composition (given_date). */
    bool diagnostic_lost; /* One could not be recorded: the run fails as out of memory. */
    /* The output cannot take the publication, whatever its problems: a drawn face whose licence
     * keeps it out of output, or what PDF/X-4 cannot take. */
    bool output_refused;
    bool declared_kept;
    bool graph_built;
    bool from_project;
    bool preflighted, wrote, source_hashed;
    bool fonts_hashed;
    /* Which loaded faces are the release's (LANGUAGE §7): the default family's four at the
     * start of font_digests, and the maths face's at math_digest (SIZE_MAX when none). */
    bool default_family;
    bool compatibility_checked;
} job;

static bool font_digests_reserve(job *j, size_t count);

static void *allocate(void *user, size_t size, size_t alignment)
{
    quota *q = user;
    if (size > q->limit - q->live)
    {
        q->limited = true;
        return NULL;
    }
    void *p = NULL;
    if (litryn_allocate(litryn_allocator_system(), size, alignment, &p) != LITRYN_OK)
    {
        return NULL;
    }
    q->live += size;
    if (q->live > q->peak)
    {
        q->peak = q->live;
    }
    return p;
}

static void release(void *user, void *p, size_t size, size_t alignment)
{
    quota *q = user;
    if (p)
    {
        q->live -= size;
        litryn_deallocate(litryn_allocator_system(), p, size, alignment);
    }
}

/* Lines end at LF, CR or CRLF, as in the language; columns count bytes. */
static void locate(const job *j, size_t offset, size_t *line, size_t *column)
{
    const unsigned char *bytes = j->input.data;
    const size_t end = offset < j->input.length ? offset : j->input.length;
    size_t start = 0;
    *line = 1;
    for (size_t i = 0; i < end; ++i)
    {
        if (bytes[i] == '\n' ||
            (bytes[i] == '\r' && (i + 1 == j->input.length || bytes[i + 1] != '\n')))
        {
            ++*line;
            start = i + 1;
        }
    }
    *column = end - start + 1;
}

/* An included file's path as INPUT's directory reaches it. */
/* An included file's project path as the terminal names it: in INPUT's directory. */
static void print_included(const job *j, const char *path)
{
    const char *slash = litryn_platform_last_separator(j->o.input);
    if (slash)
    {
        fwrite(j->o.input, 1, (size_t)(slash - j->o.input) + 1, stderr);
    }
    fputs(path, stderr);
}

/* A message spelled whole, however long, held in the job's texts; NULL when it cannot be. */
#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 2, 0)))
#endif
static const char *held_message(job *j, const char *format, va_list arguments)
{
    va_list measured;
    va_copy(measured, arguments);
    const int n = vsnprintf(NULL, 0, format, measured);
    va_end(measured);
    if (n <= 0)
    {
        return n ? NULL : "";
    }
    char *text = NULL;
    if (litryn_held_text_make(&j->texts, (size_t)n, &text) != LITRYN_OK)
    {
        return NULL;
    }
    (void)vsnprintf(text, (size_t)n + 1, format, arguments);
    return text;
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 2, 3)))
#endif
static const char *held_messagef(job *j, const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    const char *text = held_message(j, format, arguments);
    va_end(arguments);
    return text;
}

/* Kept for --json; one that cannot be held fails the run as out of memory. */
static void record(job *j, diagnostic d)
{
    if (!d.message || !d.file || litryn_vector_append(&j->diagnostics, &d, 1) != LITRYN_OK)
    {
        j->diagnostic_lost = true;
    }
}

/* The located line under its message, from INPUT's bytes or the included file's (LANGUAGE §7,
 * Includes). */
static void excerpt(job *j, const litryn_library_include *file, litryn_authored_origin origin,
                    size_t line)
{
    const size_t end = origin.start + origin.length;
    if (!file)
    {
        litryn_source_excerpt(stderr, j->input.data, j->input.length, line, origin.start, end);
        return;
    }
    const litryn_source *source = litryn_library_module_view(file->module).source;
    const size_t length = litryn_source_length(source);
    unsigned char *bytes = NULL;
    if (length && litryn_allocate(j->allocator, length, 1, (void **)&bytes) == LITRYN_OK)
    {
        if (litryn_source_copy(source, litryn_source_revision(source), 0, length, bytes) ==
            LITRYN_OK)
        {
            litryn_source_excerpt(stderr, bytes, length, line, origin.start, end);
        }
        litryn_deallocate(j->allocator, bytes, length, 1);
    }
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 3, 0)))
#endif
static void report_located(job *j, litryn_authored_origin origin, const char *format,
                           va_list arguments)
{
    diagnostic d = {.file = ""};
    d.message = held_message(j, format, arguments);
    const litryn_library_include *file = litryn_library_book_file(&j->book, origin);
    const bool located = file || (origin.source_entry == 0 && origin.start != NO_OFFSET);
    if (file)
    {
        /* Its own bytes: never a position in INPUT. */
        litryn_library_position(file->module, origin.start, &d.line, &d.column);
        /* Held by the run: a later round composes its book again. */
        if (litryn_held_text_copy(&j->texts, file->path, &d.file) != LITRYN_OK)
        {
            d.file = NULL;
        }
    }
    else if (located)
    {
        locate(j, origin.start, &d.line, &d.column);
    }
    record(j, d);
    if (!d.message)
    {
        fputs("litryn compile: out of memory\n", stderr);
        return;
    }
    /* A note says what the run used, not what went wrong: only --verbose prints it, and --json
     * lists it with the rest. */
    if (!j->o.verbose && !strncmp(d.message, "note: ", 6))
    {
        return;
    }
    if (!located)
    {
        fprintf(stderr, "litryn compile: %s\n", d.message);
        return;
    }
    if (file)
    {
        print_included(j, file->path);
    }
    else
    {
        fputs(j->o.input, stderr);
    }
    fprintf(stderr, ":%zu:%zu: %s\n", d.line, d.column, d.message);
    excerpt(j, file, origin, d.line);
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 3, 4)))
#endif
static void report_at(job *j, size_t offset, const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    report_located(j, (litryn_authored_origin){.start = offset}, format, arguments);
    va_end(arguments);
}

/* At an origin of the document, in whichever file holds it. */
#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 3, 4)))
#endif
static void report_in(job *j, litryn_authored_origin origin, const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    report_located(j, origin, format, arguments);
    va_end(arguments);
}

/* Offers one name, held in the job's texts when it is the closest so far: `name` may be read
 * from declarations freed before the search ends. One that cannot be held is offered no more,
 * and the run fails as out of memory. */
static void offer_kept(job *j, litryn_close_name *search, const char *name, size_t length)
{
    const char *before = search->found;
    litryn_close_name_offer(search, name, length);
    if (search->found != before &&
        litryn_held_text_hold(&j->texts, name, length, &search->found) != LITRYN_OK)
    {
        search->found = NULL;
        search->found_length = 0;
        j->diagnostic_lost = true;
    }
}

/* A growing message: bytes appended, held once whole. */
typedef struct growing_message
{
    litryn_vector bytes;
    bool lost;
} growing_message;

static void message_put(growing_message *m, const void *bytes, size_t length)
{
    if (length && !m->lost && litryn_vector_append(&m->bytes, bytes, length) != LITRYN_OK)
    {
        m->lost = true;
    }
}

static void message_puts(growing_message *m, const char *text)
{
    message_put(m, text, strlen(text));
}

/* The message held in the job's texts, NULL when it was empty or could not be (the run then
 * fails as out of memory); the builder is released. */
static const char *message_held(job *j, growing_message *m)
{
    const char *held = NULL;
    if (m->lost || (m->bytes.length && litryn_held_text_hold(&j->texts, m->bytes.data,
                                                             m->bytes.length, &held) != LITRYN_OK))
    {
        j->diagnostic_lost = true;
        held = NULL;
    }
    litryn_vector_destroy(&m->bytes);
    return held;
}

/* One walk of the declared commands: offers each one's name, or the inputs of `owner`, or names
 * each that takes the option `option`. */
typedef struct declared_walk
{
    litryn_close_name *search;
    const unsigned char *owner, *option;
    size_t owner_length, option_length;
    /* The takers of `option`: how many, the first three by name, held in the job's texts. */
    size_t takers;
    const char *taker[3];
} declared_walk;

static bool same_bytes(const unsigned char *a, size_t n, const void *b, size_t m)
{
    return n == m && !memcmp(a, b, n);
}

/* Walks the commands `\command` declares in `manifest`, each spelled `qualifier.name` for a used
 * library's. */
static void walk_manifest(job *j, declared_walk *walk, const litryn_command_manifest *manifest,
                          const char *qualifier)
{
    /* Each name spelled whole in one growing buffer, of any length. */
    litryn_vector spelled;
    if (litryn_vector_init(&spelled, j->allocator, 1, 1) != LITRYN_OK)
    {
        j->diagnostic_lost = true;
        return;
    }
    const size_t prefix = qualifier ? strlen(qualifier) : 0;
    for (size_t i = 0; manifest && i < litryn_command_manifest_count(manifest); ++i)
    {
        litryn_command_manifest_entry entry;
        if (litryn_command_manifest_entry_at(manifest, i, &entry) != LITRYN_OK)
        {
            continue;
        }
        litryn_vector_clear(&spelled);
        if ((prefix && (litryn_vector_append(&spelled, qualifier, prefix) != LITRYN_OK ||
                        litryn_vector_append(&spelled, ".", 1) != LITRYN_OK)) ||
            (entry.id.length &&
             litryn_vector_append(&spelled, entry.id.data, entry.id.length) != LITRYN_OK))
        {
            j->diagnostic_lost = true;
            break;
        }
        const char *name = spelled.data;
        const size_t n = spelled.length;
        if (!n)
        {
            continue;
        }
        if (!walk->owner && !walk->option)
        {
            offer_kept(j, walk->search, name, n);
            continue;
        }
        if (walk->owner && !same_bytes(walk->owner, walk->owner_length, name, n))
        {
            continue;
        }
        /* Its inputs; the body a call attaches is no option. */
        for (size_t k = 0; k < litryn_command_signature_count(entry.signature); ++k)
        {
            litryn_command_field field;
            if (litryn_command_signature_field(entry.signature, k, &field) != LITRYN_OK ||
                field.ordered)
            {
                continue;
            }
            if (walk->owner)
            {
                offer_kept(j, walk->search, (const char *)field.name.data, field.name.length);
            }
            else if (same_bytes(walk->option, walk->option_length, field.name.data,
                                field.name.length))
            {
                if (walk->takers < 3 &&
                    litryn_held_text_hold(&j->texts, name, n, &walk->taker[walk->takers]) !=
                        LITRYN_OK)
                {
                    j->diagnostic_lost = true;
                    walk->taker[walk->takers] = "";
                }
                ++walk->takers;
                break;
            }
        }
    }
    litryn_vector_destroy(&spelled);
}

/* Walks the commands the document and the libraries it uses declare, as the editor's command
 * schema lists them. */
static void walk_declared(job *j, declared_walk *walk)
{
    const litryn_command_manifest_limits limits = {.commands = SIZE_MAX,
                                                   .schema = {.fields = 1024,
                                                              .bytes = 1048576,
                                                              .visits = 1048576,
                                                              .depth = 1024,
                                                              .storage_bytes = 4194304}};
    litryn_command_manifest_report report = {0};
    if (j->source && j->lowered &&
        litryn_command_manifest_collect(j->allocator, j->source, (litryn_source_id){11103},
                                        j->lowered, limits, &report) == LITRYN_OK)
    {
        walk_manifest(j, walk, report.result, NULL);
        litryn_command_manifest_destroy(report.result);
    }
    litryn_vector uses = {0};
    litryn_held_text names;
    litryn_held_text_init(&names, j->allocator);
    if (j->source && j->authored &&
        litryn_library_declared_uses(j->allocator, j->source, (litryn_source_id){11103},
                                     j->authored, j->libraries, &uses, &names) == LITRYN_OK)
    {
        const litryn_library_use *use = uses.data;
        for (size_t i = 0; i < uses.length; ++i)
        {
            if (use[i].status == LITRYN_LIBRARY_USE_READY && use[i].library[0])
            {
                walk_manifest(j, walk, litryn_library_module_view(use[i].module).manifest,
                              use[i].library);
            }
        }
    }
    litryn_vector_destroy(&uses);
    litryn_held_text_destroy(&names);
}

/* Which commands other than the one it is written on take the option bytes[from, to), held:
 * "`font-weight` is an option of `\block`, `\format` and `\style`", built-in ones in byte
 * order, then declared ones, at most three named; NULL for none. */
static const char *option_takers(job *j, const unsigned char *bytes, size_t from, size_t to,
                                 const unsigned char *owner, size_t owner_length)
{
    const char *built_in[3];
    const size_t built_ins =
        litryn_scope_option_takers(bytes + from, to - from, owner, owner_length, built_in, 3);
    declared_walk walk = {.option = bytes + from, .option_length = to - from};
    walk_declared(j, &walk);
    const size_t count = built_ins + walk.takers;
    if (!count)
    {
        return NULL;
    }
    growing_message note = {0};
    (void)litryn_vector_init(&note.bytes, j->allocator, 1, 1);
    message_puts(&note, "`");
    message_put(&note, bytes + from, to - from);
    message_puts(&note, "` is an option of ");
    for (size_t i = 0; i < count && i < 3; ++i)
    {
        message_puts(&note, i == 0 ? "" : (i + 1 == count && count <= 3) ? " and " : ", ");
        message_puts(&note, "`\\");
        message_puts(&note, i < built_ins ? built_in[i] : walk.taker[i - built_ins]);
        message_puts(&note, "`");
    }
    if (count > 3)
    {
        message_puts(&note, " and others");
    }
    return message_held(j, &note);
}

/* The character Windows-1252, whose first half is Latin-1's, gives `byte` (0x80 and above), in
 * UTF-8: its byte count, 0 for one it leaves undefined. */
static size_t windows_1252(unsigned char byte, unsigned char out[4])
{
    static const unsigned short high[32] = {
        0x20ac, 0,      0x201a, 0x0192, 0x201e, 0x2026, 0x2020, 0x2021, 0x02c6, 0x2030, 0x0160,
        0x2039, 0x0152, 0,      0x017d, 0,      0,      0x2018, 0x2019, 0x201c, 0x201d, 0x2022,
        0x2013, 0x2014, 0x02dc, 0x2122, 0x0161, 0x203a, 0x0153, 0,      0x017e, 0x0178};
    const litryn_u32 scalar = byte < 0xa0u ? high[byte - 0x80u] : byte;
    return scalar ? litryn_utf8_encode_scalar(scalar, out) : 0;
}

/* What malformed bytes[from, to) read as, when the file was saved as Latin-1 or Windows-1252,
 * held: "did you mean `é`?"; NULL when a byte reads as nothing there. */
static const char *malformed_note(job *j, const unsigned char *bytes, size_t from, size_t to)
{
    growing_message note = {0};
    (void)litryn_vector_init(&note.bytes, j->allocator, 1, 1);
    message_puts(&note, "did you mean `");
    for (size_t i = from; i < to; ++i)
    {
        unsigned char utf8[4];
        const size_t n = bytes[i] >= 0x80u ? windows_1252(bytes[i], utf8) : 0;
        if (!n)
        {
            litryn_vector_destroy(&note.bytes);
            return NULL;
        }
        message_put(&note, utf8, n);
    }
    if (from == to)
    {
        litryn_vector_destroy(&note.bytes);
        return NULL;
    }
    message_puts(&note, "`?");
    return message_held(j, &note);
}

/* A problem's text (protocol/problems.txt) and, where it names nothing by a name written in the
 * document, the closest current name in scope (app/scope_names.h), as the editor's Problems list
 * offers it: "did you mean `\\strong`?". An option no name close to it renames says which commands
 * take it; a value its option refuses, what the option takes (its value matrix row); text that is
 * not UTF-8 says what its bytes read as in Latin-1. The text is held in the job, whole, until the
 * run ends; one that cannot be held is said as `text`, and the run fails as out of memory. */
static const char *said(job *j, unsigned code, const char *text, litryn_authored_origin origin)
{
    text = text ? text : "";
    litryn_scope_kind kind = litryn_scope_kind_of(code);
    const bool malformed =
        code == LITRYN_PUBLISHING_HINT_PROBLEM_BASE + LITRYN_PUBLISHING_HINT_MALFORMED_TEXT;
    /* A value its option refuses says what the option takes. */
    const bool valued =
        code == LITRYN_PUBLISHING_HINT_PROBLEM_BASE + LITRYN_PUBLISHING_HINT_VALUE_KIND ||
        code == LITRYN_PUBLISHING_HINT_PROBLEM_BASE + LITRYN_PUBLISHING_HINT_VALUE_CONTEXT;
    const litryn_library_include *file = litryn_library_book_file(&j->book, origin);
    if ((kind == LITRYN_SCOPE_NONE && !malformed && !valued) || origin.start == NO_OFFSET ||
        (!file && origin.source_entry != 0))
    {
        return text;
    }
    /* The name is read in the file that holds it: INPUT, or an included file's own bytes. */
    const unsigned char *bytes = j->input.data;
    size_t length = j->input.length;
    unsigned char *copy = NULL;
    if (file)
    {
        const litryn_source *source = litryn_library_module_view(file->module).source;
        length = litryn_source_length(source);
        if (!length || litryn_allocate(j->allocator, length, 1, (void **)&copy) != LITRYN_OK)
        {
            j->diagnostic_lost |= length != 0;
            return text;
        }
        if (litryn_source_copy(source, litryn_source_revision(source), 0, length, copy) !=
            LITRYN_OK)
        {
            length = 0;
        }
        bytes = copy;
    }
    /* A call in a value to no command (`color: \tnit(black, 50%)`) names a command. */
    if (kind == LITRYN_SCOPE_PAINT && origin.start < length && bytes[origin.start] == '\\')
    {
        kind = LITRYN_SCOPE_COMMAND;
    }
    size_t from = 0;
    size_t to = 0;
    const char *found = NULL;
    const char *note = NULL;
    if (malformed && origin.start < length && origin.length <= length - origin.start)
    {
        note = malformed_note(j, bytes, origin.start, origin.start + origin.length);
    }
    else if (litryn_scope_written(kind, bytes, length, origin.start, &from, &to))
    {
        litryn_close_name search;
        if (litryn_close_name_start(&search, j->allocator, bytes + from, to - from) != LITRYN_OK)
        {
            j->diagnostic_lost = true;
        }
        if (kind == LITRYN_SCOPE_MATH)
        {
            found = litryn_math_close_name(bytes + from, to - from);
        }
        else
        {
            litryn_scope_offer(&search, kind, bytes, length, origin.start);
            size_t owner = 0;
            size_t owner_end = 0;
            const bool owned =
                kind == LITRYN_SCOPE_OPTION &&
                litryn_scope_option_owner(bytes, length, origin.start, &owner, &owner_end);
            if (kind == LITRYN_SCOPE_COMMAND || owned)
            {
                declared_walk walk = {.search = &search,
                                      .owner = owned ? bytes + owner : NULL,
                                      .owner_length = owner_end - owner};
                walk_declared(j, &walk);
            }
            size_t found_length = 0;
            found = litryn_close_name_found(&search, &found_length);
            /* Read from the bytes freed below: held, as offer_kept holds a declared one. */
            if (found && litryn_held_text_hold(&j->texts, found, found_length, &found) != LITRYN_OK)
            {
                j->diagnostic_lost = true;
                found = NULL;
            }
            if (!found && owned)
            {
                note = option_takers(j, bytes, from, to, bytes + owner, owner_end - owner);
            }
        }
        litryn_close_name_finish(&search);
    }
    /* What a value matrix row's Expected says: the matrix's own text. */
    char takes[LITRYN_SCOPE_NOTE_BYTES];
    if (valued && !found && !note &&
        litryn_scope_option_takes(bytes, length, origin.start, takes, sizeof(takes)))
    {
        note = takes;
    }
    if (copy)
    {
        litryn_deallocate(j->allocator, copy,
                          litryn_source_length(litryn_library_module_view(file->module).source), 1);
    }
    const char *whole = text;
    if (found)
    {
        const bool called = kind == LITRYN_SCOPE_COMMAND || kind == LITRYN_SCOPE_MATH;
        whole = held_messagef(j, "%s; did you mean `%s%s`?", text, called ? "\\" : "", found);
    }
    else if (note && note[0])
    {
        whole = held_messagef(j, "%s; %s", text, note);
    }
    if (!whole)
    {
        j->diagnostic_lost = true;
        whole = text;
    }
    return whole;
}

/* A semantic issue's text and the id it is about, with the close name it suggests. */
static const char *issue_said(job *j, const litryn_semantic_issue *issue)
{
    const unsigned code = litryn_semantic_issue_code(issue);
    const char *label = issue->label;
    const char *text = held_messagef(j, "%s%s%s%s", litryn_problem_text(code), label[0] ? " (" : "",
                                     label, label[0] ? ")" : "");
    if (!text)
    {
        j->diagnostic_lost = true;
        text = litryn_problem_text(code);
    }
    return said(j, code, text, issue->origin);
}

static const char *hint_said(job *j, litryn_publishing_hint hint, litryn_authored_origin origin)
{
    return said(j, LITRYN_PUBLISHING_HINT_PROBLEM_BASE + (unsigned)hint,
                litryn_publishing_hint_message(hint), origin);
}

/* How a problem is said: an error, or with --allow-problems a warning (LANGUAGE "Problems and
 * their stand-ins"). */
static const char *problem_said(const job *j)
{
    return j->o.allow_problems ? "warning: " : "";
}

static const char *format_extension(output_format format)
{
    return format == FORMAT_PDF    ? ".pdf"
           : format == FORMAT_SVG  ? ".svg"
           : format == FORMAT_HTML ? "-html"
           : format == FORMAT_EPUB ? ".epub"
                                   : ".ltf";
}

static bool has_extension(const char *path, const char *extension)
{
    const size_t n = strlen(path);
    const size_t m = strlen(extension);
    return n >= m && !strcmp(path + n - m, extension);
}

static output_format format_named(const char *name)
{
    for (size_t i = FORMAT_PDF; i <= FORMAT_EPUB; ++i)
    {
        if (!strcmp(name, format_names[i]))
        {
            return (output_format)i;
        }
    }
    return FORMAT_NONE;
}

static int usage_refusal(const char *message, const char *subject)
{
    fprintf(stderr, "litryn compile: %s%s%s\nTry: litryn compile --help\n", message,
            subject ? " " : "", subject ? subject : "");
    return EXIT_USAGE;
}

/* A SHA-256 as 64 hexadecimal digits, either case. */
static bool hex_digest(const char *text, unsigned char out[32])
{
    if (strlen(text) != 64)
    {
        return false;
    }
    for (size_t i = 0; i < 64; ++i)
    {
        const char c = text[i];
        const int v = c >= '0' && c <= '9'   ? c - '0'
                      : c >= 'a' && c <= 'f' ? c - 'a' + 10
                      : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                             : -1;
        if (v < 0)
        {
            return false;
        }
        out[i / 2] = (unsigned char)(i % 2 ? out[i / 2] | v : v << 4);
    }
    return true;
}

/* INPUT's name beside it with the output format's extension in place of `.litryn` or
 * `.litryn-project` (added to any other name): `notes.litryn` writes `notes.pdf`. */
static bool name_output(options *o)
{
    const output_format format = o->format ? o->format : FORMAT_PDF;
    const char *slash = litryn_platform_last_separator(o->input);
    const char *base = slash ? slash + 1 : o->input;
    size_t keep = strlen(o->input);
    if (has_extension(base, ".litryn"))
    {
        keep -= strlen(".litryn");
    }
    else if (has_extension(base, ".litryn-project"))
    {
        keep -= strlen(".litryn-project");
    }
    const int n = snprintf(o->named_output, sizeof(o->named_output), "%.*s%s", (int)keep, o->input,
                           format_extension(format));
    if (n < 0 || (size_t)n >= sizeof(o->named_output) || keep == (size_t)(base - o->input))
    {
        return false;
    }
    o->format = format;
    o->output = o->named_output;
    return true;
}

/* Returns -1 to continue; otherwise the process exit code. */
static int parse(int argc, char **argv, options *o)
{
    *o = (options){.argv = argv, .argc = argc};
    const char *format = NULL;
    for (int i = 0; i < argc; ++i)
    {
        const char *a = argv[i];
        /* A font file licensed for embedding by the person running this (LANGUAGE "Fonts"):
         * its SHA-256, 64 hexadecimal digits, repeatable. */
        if (!strcmp(a, "--embedding-licensed"))
        {
            unsigned char digest[32];
            if (i + 1 == argc || !argv[i + 1][0])
            {
                return usage_refusal("missing value for", a);
            }
            if (!hex_digest(argv[++i], digest))
            {
                return usage_refusal("--embedding-licensed takes a font file's SHA-256, 64 "
                                     "hexadecimal digits:",
                                     argv[i]);
            }
            ++o->licensed_count;
            continue;
        }
        const char **value = !strcmp(a, "-o")                   ? &o->output
                             : !strcmp(a, "--format")           ? &format
                             : !strcmp(a, "--pdf-standard")     ? &o->pdf_standard
                             : !strcmp(a, "--font-dir")         ? &o->font_dir
                             : !strcmp(a, "--math-font")        ? &o->math_font
                             : !strcmp(a, "--hyphenation")      ? &o->hyphenation
                             : !strcmp(a, "--font-catalogue")   ? &o->font_catalogue
                             : !strcmp(a, "--font-bundle")      ? &o->font_bundle
                             : !strcmp(a, "--release")          ? &o->release
                             : !strcmp(a, "--memory")           ? &o->memory
                             : !strcmp(a, "--date")             ? &o->date
                             : !strcmp(a, "--library-root")     ? &o->library_root
                             : !strcmp(a, "--expect-language")  ? &o->expect_language
                             : !strcmp(a, "--expect-layout")    ? &o->expect_layout
                             : !strcmp(a, "--expect-resources") ? &o->expect_resources
                             : !strcmp(a, "--expect-build")     ? &o->expect_build
                                                                : NULL;
        if (!strcmp(a, "--help"))
        {
            fputs(help, stdout);
            fputs(help_fonts, stdout);
            fputs(help_trust, stdout);
            fputs(help_notes, stdout);
            fputs(help_status, stdout);
            return EXIT_DONE;
        }
        if (!strcmp(a, "--evaluate") || !strcmp(a, "--check") || !strcmp(a, "--json") ||
            !strcmp(a, "--explain") || !strcmp(a, "--require-exact-proof") ||
            !strcmp(a, "--pdf-uncompressed") || !strcmp(a, "--allow-problems") ||
            !strcmp(a, "--verbose") || !strcmp(a, "--watch"))
        {
            bool *flag = !strcmp(a, "--explain")            ? &o->explain
                         : !strcmp(a, "--watch")            ? &o->watch
                         : !strcmp(a, "--pdf-uncompressed") ? &o->pdf_uncompressed
                         : !strcmp(a, "--allow-problems")   ? &o->allow_problems
                         : !strcmp(a, "--verbose")          ? &o->verbose
                         : a[2] == 'r'                      ? &o->require_exact
                         : a[2] == 'e'                      ? &o->evaluate
                         : a[2] == 'c'                      ? &o->check
                                                            : &o->json;
            if (*flag)
            {
                return usage_refusal("duplicate option", a);
            }
            *flag = true;
            continue;
        }
        if (value)
        {
            if (i + 1 == argc || !argv[i + 1][0])
            {
                return usage_refusal("missing value for", a);
            }
            if (*value)
            {
                return usage_refusal("duplicate option", a);
            }
            *value = argv[++i];
            continue;
        }
        if (a[0] == '-' && a[1])
        {
            return usage_refusal("unknown option", a);
        }
        if (o->input)
        {
            return usage_refusal("more than one input:", a);
        }
        o->input = a;
    }
    if (!o->input)
    {
        return usage_refusal("no input document", NULL);
    }
    if (format)
    {
        o->format = format_named(format);
        if (o->format == FORMAT_NONE)
        {
            return usage_refusal("unknown format (use pdf, svg, facts, html or epub):", format);
        }
    }
    if (o->output && !strcmp(o->output, "-") && (!o->format || o->format == FORMAT_HTML))
    {
        return usage_refusal("-o - writes to standard output and needs --format pdf, svg, facts or "
                             "epub",
                             NULL);
    }
    if (o->output && !strcmp(o->output, "-") && o->json)
    {
        return usage_refusal("--json reports on standard output, where -o - writes the document",
                             NULL);
    }
    if (o->watch && ((o->output && !strcmp(o->output, "-")) || o->json))
    {
        return usage_refusal("--watch says one line a run, and writes no document or report on "
                             "standard output: omit -o - and --json",
                             NULL);
    }
#ifdef __EMSCRIPTEN__
    if (o->watch)
    {
        return usage_refusal("--watch needs the native litryn: this one cannot wait on files",
                             NULL);
    }
#endif
    if (!o->check && !o->output && !name_output(o))
    {
        return usage_refusal("cannot name an output after INPUT; use -o:", o->input);
    }
    if (o->release && !litryn_release_named(o->release))
    {
        fprintf(stderr,
                "litryn compile: unknown release %s: this build carries the data of release %s\n"
                "Try: litryn compile --help\n",
                o->release, litryn_release_current()->name);
        return EXIT_USAGE;
    }
    if (o->require_exact && (!o->expect_layout || !o->expect_resources || !o->expect_build))
    {
        return usage_refusal("--require-exact-proof needs --expect-layout, --expect-resources "
                             "and --expect-build",
                             NULL);
    }
    if (o->expect_language)
    {
        char *end = NULL;
        const unsigned long stated = strtoul(o->expect_language, &end, 10);
        if (!*o->expect_language || *end || !stated || stated > 1000000)
        {
            return usage_refusal("--expect-language takes a positive whole number:",
                                 o->expect_language);
        }
    }
    if (o->output && o->format == FORMAT_NONE)
    {
        static const output_format known[] = {FORMAT_PDF, FORMAT_SVG, FORMAT_FACTS, FORMAT_EPUB};
        for (size_t k = 0; k < sizeof(known) / sizeof(known[0]); ++k)
        {
            const output_format f = known[k];
            if (has_extension(o->output, format_extension(f)))
            {
                o->format = f;
            }
        }
        if (o->format == FORMAT_NONE && !o->check)
        {
            return usage_refusal("cannot infer a format from the output name; use --format:",
                                 o->output);
        }
    }
    if (o->pdf_standard && strcmp(o->pdf_standard, "x4"))
    {
        return usage_refusal("unknown PDF standard (use x4):", o->pdf_standard);
    }
    if (o->pdf_standard && o->format != FORMAT_PDF && (o->output || o->format != FORMAT_NONE))
    {
        return usage_refusal("--pdf-standard needs pdf output", NULL);
    }
    if (o->pdf_uncompressed && o->format != FORMAT_PDF && (o->output || o->format != FORMAT_NONE))
    {
        return usage_refusal("--pdf-uncompressed needs pdf output", NULL);
    }
    return -1;
}

static bool project_input(const job *j)
{
    /* A renamed project must not compose its transport JSON as prose. */
    static const char transfer[] = "{\n  \"format\": \"litryn-project-transfer\"";
    return j->input.length >= sizeof(transfer) - 1 &&
           !memcmp(j->input.data, transfer, sizeof(transfer) - 1);
}

/* With --watch, a file this run read, as it stood when read (NULL: it could not be). */
static void noted(job *j, const char *path, const litryn_platform_status *status)
{
    if (j->watching)
    {
        (void)litryn_watch_note(j->watching, path, status);
    }
}

/* The project's own closure replaces every external input the options would name. */
static litryn_result supply_file(job *j, const char *path, const void *bytes, size_t length,
                                 bool asset);

static int read_project(job *j)
{
    const options *o = &j->o;
    if (o->font_dir || o->library_root)
    {
        report_at(j, NO_OFFSET,
                  "a project carries its own fonts, files and libraries; "
                  "omit --font-dir and --library-root");
        return EXIT_USAGE;
    }
    litryn_vector transport = {0};
    const litryn_result project_read = litryn_platform_read_file(
        j->allocator, o->input, LITRYN_PROJECT_BYTES, &transport, &j->input_stat);
    noted(j, o->input, project_read == LITRYN_OK ? &j->input_stat : NULL);
    if (project_read != LITRYN_OK)
    {
        report_at(j, NO_OFFSET, "cannot read %s", o->input);
        return EXIT_OPERATIONAL;
    }
    litryn_project_report report;
    litryn_result r =
        litryn_project_read(j->allocator, transport.data, transport.length, &j->project, &report);
    litryn_vector_destroy(&transport);
    if (r != LITRYN_OK)
    {
        litryn_project_report_release(&report);
        return r == LITRYN_ERROR_OUT_OF_MEMORY ? EXIT_OPERATIONAL : EXIT_USAGE;
    }
    if (report.outcome != LITRYN_PROJECT_READ)
    {
        report_at(j, NO_OFFSET, "%s%s%s", report.message, report.subject[0] ? ": " : "",
                  report.subject);
        litryn_project_report_release(&report);
        return report.outcome == LITRYN_PROJECT_IDENTITY ? EXIT_DEPENDENCY
               : report.outcome == LITRYN_PROJECT_LIMIT  ? EXIT_WORK
                                                         : EXIT_USAGE;
    }
    litryn_project_report_release(&report);
    j->from_project = true;
    r = litryn_vector_init(&j->input, j->allocator, 1, 1);
    if (r == LITRYN_OK)
    {
        r = litryn_vector_append(&j->input, j->project.source->bytes, j->project.source->length);
    }
    for (size_t i = 0; r == LITRYN_OK && i < j->project.library_count; ++i)
    {
        const litryn_project_library *library = &j->project.libraries[i];
        r = litryn_library_bank_supply(j->libraries, library->path, library->entry->bytes,
                                       library->entry->length);
    }
    for (size_t i = 0; r == LITRYN_OK && i < j->project.asset_count; ++i)
    {
        const litryn_project_library *asset = &j->project.assets[i];
        r = supply_file(j, asset->path, asset->entry->bytes, asset->entry->length, true);
    }
    if (r != LITRYN_OK)
    {
        return EXIT_OPERATIONAL;
    }
    memcpy(j->source_digest, j->project.source->digest, sizeof(j->source_digest));
    j->source_hashed = true;
    if (o->output && litryn_host_same_file(&j->input_stat, o->output))
    {
        report_at(j, NO_OFFSET, "output would overwrite the input: %s", o->output);
        return EXIT_USAGE;
    }
    return EXIT_DONE;
}

static int read_input(job *j)
{
    litryn_platform_status st;
    if (!litryn_platform_status_of(j->o.input, &st))
    {
        report_at(j, NO_OFFSET, "cannot read %s: %s", j->o.input, strerror(errno));
        return EXIT_OPERATIONAL;
    }
    if (st.kind != LITRYN_PLATFORM_REGULAR)
    {
        report_at(j, NO_OFFSET, "input is not a regular file: %s", j->o.input);
        return EXIT_USAGE;
    }
    if (has_extension(j->o.input, ".litryn-project"))
    {
        return read_project(j);
    }
    const litryn_result input_read = litryn_platform_read_file(
        j->allocator, j->o.input, LITRYN_PUBLICATION_SOURCE_BYTES, &j->input, &j->input_stat);
    noted(j, j->o.input, input_read == LITRYN_OK ? &j->input_stat : NULL);
    if (input_read != LITRYN_OK)
    {
        report_at(j, NO_OFFSET, "cannot read %s", j->o.input);
        return EXIT_OPERATIONAL;
    }
    if (project_input(j))
    {
        report_at(j, NO_OFFSET, "a project needs the .litryn-project extension: %s", j->o.input);
        return EXIT_USAGE;
    }
    if (litryn_resource_digest(j->input.data, j->input.length, j->source_digest) != LITRYN_OK)
    {
        return EXIT_OPERATIONAL;
    }
    j->source_hashed = true;
    if (j->o.output && litryn_host_same_file(&j->input_stat, j->o.output))
    {
        report_at(j, NO_OFFSET, "output would overwrite the input: %s", j->o.output);
        return EXIT_USAGE;
    }
    return EXIT_DONE;
}

static int operational(job *j, const char *stage, litryn_result r);

/* One component at a time: never leaves the root and follows no symbolic link, so a path
 * the language admitted cannot be redirected by what the directory holds. */
static litryn_result project_file(job *j, const char *path, size_t limit, litryn_vector *out,
                                  litryn_platform_status *found)
{
    /* The library root, or INPUT's directory: "/" at the top, "." for none. */
    const char *root = j->o.library_root;
    size_t root_length = root ? strlen(root) : 0;
    if (!root)
    {
        const char *slash = litryn_platform_last_separator(j->o.input);
        root = slash ? (slash > j->o.input ? j->o.input : "/") : ".";
        root_length = slash && slash > j->o.input ? (size_t)(slash - j->o.input) : 1;
    }
    /* The root, then each segment: room for the whole path, however long. */
    const size_t path_length = strlen(path);
    if (root_length > SIZE_MAX - 2 - path_length)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const size_t size = root_length + path_length + 2;
    char *walked = NULL;
    const litryn_result room = litryn_allocate(j->allocator, size, 1, (void **)&walked);
    if (room != LITRYN_OK)
    {
        return room;
    }
    memcpy(walked, root, root_length);
    size_t at = root_length;
    for (const char *segment = path;;)
    {
        const char *end = strchr(segment, '/');
        const size_t length = end ? (size_t)(end - segment) : strlen(segment);
        walked[at++] = '/';
        memcpy(walked + at, segment, length);
        at += length;
        walked[at] = 0;
        litryn_platform_status st;
        if (!litryn_platform_link_status(walked, &st) ||
            st.kind != (end ? LITRYN_PLATFORM_DIRECTORY : LITRYN_PLATFORM_REGULAR))
        {
            /* A file not there yet runs the document again when it is saved. */
            if (!end)
            {
                noted(j, walked, NULL);
            }
            litryn_deallocate(j->allocator, walked, size, 1);
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (!end)
        {
            break;
        }
        segment = end + 1;
    }
    const litryn_result read = litryn_platform_read_file(j->allocator, walked, limit, out, found);
    noted(j, walked, read == LITRYN_OK ? found : NULL);
    litryn_deallocate(j->allocator, walked, size, 1);
    return read;
}

static int dependency_refusal(job *j, const litryn_publishing_dependency *d,
                              litryn_authored_origin origin);
static size_t report_lowering(job *j, const litryn_authored_result *authored, bool included);

/* The files INPUT includes, composed with it into one authored result (LANGUAGE §7,
 * Includes); a refusal is reported where it stands. */
static int compose_book(job *j, litryn_publishing_report *refusal)
{
    const litryn_result r =
        litryn_library_book_compose(j->allocator, j->source, j->syntax, (litryn_source_id){11103},
                                    j->lowered, j->libraries, NULL, NULL, &j->book, refusal);
    if (r != LITRYN_OK)
    {
        return operational(j, "composing the included files", r);
    }
    j->authored = j->book.authored ? j->book.authored : j->lowered;
    return EXIT_DONE;
}

static int book_refusal(job *j, const litryn_publishing_report *refusal)
{
    if (refusal->outcome == LITRYN_PUBLISHING_DEPENDENCY)
    {
        return dependency_refusal(j, &refusal->dependency, refusal->origin);
    }
    report_in(j, refusal->origin, "%s", hint_said(j, refusal->hint, refusal->origin));
    return EXIT_LANGUAGE;
}

/* A file's bytes into the bank at `path`: a font file that is no usable font is held with its
 * problem, so each face naming it stands in (LANGUAGE "Problems and their stand-ins"). */
static litryn_result supply_file(job *j, const char *path, const void *bytes, size_t length,
                                 bool asset)
{
    if (!asset)
    {
        return litryn_library_bank_supply(j->libraries, path, bytes, length);
    }
    litryn_publishing_hint problem = LITRYN_PUBLISHING_HINT_NONE;
    if (litryn_font_path_valid((const unsigned char *)path, strlen(path)))
    {
        const litryn_result read = litryn_publication_font_hint(bytes, length, &problem);
        if (read != LITRYN_OK)
        {
            return read;
        }
    }
    return litryn_library_bank_hold_asset(j->libraries, path, bytes, length, problem);
}

/* Reads one file a graph found missing into the bank, as the graph names it. A file that cannot
 * be read is refused there, unless `standing`: then it stays missing, its problem standing in
 * (LANGUAGE "Problems and their stand-ins"), and *read is false. */
static int supply_dependency(job *j, const litryn_publishing_dependency *d,
                             litryn_authored_origin origin, bool standing, bool *read)
{
    const bool asset = d->asset;
    const char *const what = d->include ? "included file" : asset ? "file" : "library";
    litryn_vector bytes = {0};
    litryn_platform_status st;
    *read = project_file(j, d->path, SIZE_MAX, &bytes, &st) == LITRYN_OK;
    if (!*read && standing)
    {
        return EXIT_DONE;
    }
    if (!*read)
    {
        report_in(j, origin,
                  "missing %s: cannot read %s inside the project without following a symbolic "
                  "link",
                  what, d->path);
        return EXIT_DEPENDENCY;
    }
    if (j->o.output && litryn_host_same_file(&st, j->o.output))
    {
        litryn_vector_destroy(&bytes);
        report_at(j, NO_OFFSET, "output would overwrite a %s: %s", what, j->o.output);
        return EXIT_USAGE;
    }
    const litryn_result supplied = supply_file(j, d->path, bytes.data, bytes.length, asset);
    litryn_vector_destroy(&bytes);
    if (supplied != LITRYN_OK)
    {
        return operational(j, asset ? "reading a project file" : "reading a library", supplied);
    }
    return EXIT_DONE;
}

/* Reads each file `view` lists missing that this run has not tried (`tried`, paths), into the
 * bank: *more when one was read. One that cannot be read stays missing, `standing` in; else it is
 * refused at `origin`. */
static int supply_missing(job *j, const litryn_publishing_view *view, bool standing,
                          litryn_authored_origin origin, litryn_vector *tried, bool *more)
{
    *more = false;
    for (size_t k = 0; k < view->missing_count; ++k)
    {
        const litryn_publishing_dependency *d = view->missing + k;
        bool seen = d->kind != LITRYN_PUBLISHING_DEPENDENCY_MISSING;
        for (size_t t = 0; t < tried->length && !seen; ++t)
        {
            seen = !strcmp(((const char *const *)tried->data)[t], d->path);
        }
        if (seen)
        {
            continue;
        }
        const char *path = NULL;
        if (litryn_held_text_copy(&j->texts, d->path, &path) != LITRYN_OK ||
            litryn_vector_append(tried, &path, 1) != LITRYN_OK)
        {
            return operational(j, "reading a project file", LITRYN_ERROR_OUT_OF_MEMORY);
        }
        bool read = false;
        const int supplied = supply_dependency(j, d, origin, standing, &read);
        if (supplied != EXIT_DONE)
        {
            return supplied;
        }
        *more = *more || read;
    }
    return EXIT_DONE;
}

/* The graph says what is missing: each round reads the files a \\use, an \\image, a \\font or a
 * profile names that the graph lists missing, or the one an \\include names, each tried once;
 * what cannot be read stays missing, standing in. Each names a path in one of the files, so their
 * lengths bound the rounds. */
static int load_files(job *j, litryn_vector *tried);

static int load_libraries(job *j)
{
    litryn_vector tried;
    if (litryn_vector_init(&tried, j->allocator, sizeof(const char *), _Alignof(const char *)) !=
        LITRYN_OK)
    {
        return operational(j, "reading a project file", LITRYN_ERROR_OUT_OF_MEMORY);
    }
    const int loaded = load_files(j, &tried);
    litryn_vector_destroy(&tried);
    return loaded;
}

static int load_files(job *j, litryn_vector *tried)
{
    for (size_t round = 0;; ++round)
    {
        size_t bound = litryn_source_length(j->source);
        for (size_t i = 0; i < j->book.count; ++i)
        {
            bound +=
                litryn_source_length(litryn_library_module_view(j->book.files[i].module).source);
        }
        if (round > bound)
        {
            return EXIT_DONE;
        }
        /* Composed again each round: a library read in the last one may hold artworks, which
         * compose into the document (litryn_library_book_compose). */
        litryn_publishing_report graph = {0};
        litryn_library_book_destroy(&j->book);
        const int composed = compose_book(j, &graph);
        if (composed != EXIT_DONE)
        {
            return composed;
        }
        bool built = false;
        if (graph.outcome == LITRYN_PUBLISHING_READY)
        {
            litryn_publishing_report_destroy(&graph); /* Its texts: the build writes it anew. */
            const litryn_result r =
                litryn_preview_graph(j->allocator, j->source, (litryn_source_id){11103},
                                     j->authored, NULL, j->libraries, j->o.evaluate, &graph);
            if (r != LITRYN_OK)
            {
                return operational(j, "the publication graph", r);
            }
            built = true;
        }
        else if (graph.outcome != LITRYN_PUBLISHING_DEPENDENCY ||
                 graph.dependency.kind != LITRYN_PUBLISHING_DEPENDENCY_MISSING || j->from_project)
        {
            const int refused = book_refusal(j, &graph);
            litryn_publishing_report_destroy(&graph);
            return refused;
        }
        bool more = false;
        if (built && graph.outcome == LITRYN_PUBLISHING_READY && !j->from_project)
        {
            litryn_publishing_view view;
            const int supplied =
                litryn_publishing_get(graph.result, &view) == LITRYN_OK
                    ? supply_missing(j, &view, true, (litryn_authored_origin){0}, tried, &more)
                    : EXIT_OPERATIONAL;
            if (supplied != EXIT_DONE)
            {
                litryn_publishing_report_destroy(&graph);
                return supplied;
            }
        }
        if (!more &&
            (graph.outcome != LITRYN_PUBLISHING_DEPENDENCY ||
             graph.dependency.kind != LITRYN_PUBLISHING_DEPENDENCY_MISSING || j->from_project))
        {
            /* The route reports anything else with its other refusals. The libraries are
             * settled: this graph is the one every later gate reads, and the problems lowering
             * found in the included files are said once. */
            if (built)
            {
                j->graph = graph;
                j->graph_built = true;
            }
            if (j->book.authored)
            {
                j->problems += report_lowering(j, j->book.authored, true);
            }
            return EXIT_DONE;
        }
        /* The dependency is read from the report: it is destroyed once that is supplied. */
        bool read = false;
        const int supplied =
            more ? EXIT_DONE : supply_dependency(j, &graph.dependency, graph.origin, false, &read);
        litryn_publishing_report_destroy(&graph);
        if (supplied != EXIT_DONE)
        {
            return supplied;
        }
    }
}

/* The publication graph every gate after load_libraries reads, built once (job.graph); the job
 * owns it, so a caller never destroys its result. */
static litryn_result declared_graph(job *j, litryn_publishing_report *out)
{
    if (!j->graph_built)
    {
        const litryn_result r =
            litryn_preview_graph(j->allocator, j->source, (litryn_source_id){11103}, j->authored,
                                 NULL, j->libraries, j->o.evaluate, &j->graph);
        if (r != LITRYN_OK)
        {
            return r;
        }
        j->graph_built = true;
    }
    *out = j->graph;
    return LITRYN_OK;
}

/* A document declaring a \\font uses declared faces alone, on every host and route: what composes
 * cannot depend on what else a directory or a project happens to hold. */
static int default_family(job *j, bool hashed, litryn_font_opentype **out);

static int load_declared_fonts(job *j, const litryn_publishing_view *view)
{
    /* A face whose file cannot be used is set in the default family's (LANGUAGE "Problems and
     * their stand-ins"). */
    litryn_font_opentype *standing = NULL;
    for (size_t i = 0; i < view->font_count && !standing; ++i)
    {
        if (view->fonts[i].stand_in != LITRYN_PUBLISHING_HINT_NONE)
        {
            const int family = default_family(j, false, &standing);
            if (family != EXIT_DONE)
            {
                return family;
            }
        }
    }
    size_t failed = SIZE_MAX;
    litryn_font_opentype_reason reason = LITRYN_FONT_OPENTYPE_USABLE;
    const litryn_result r = litryn_publication_declared_fonts(
        j->allocator, 1, view, j->libraries, standing, &failed, &reason, &j->fonts);
    litryn_font_opentype_destroy(standing);
    if (r == LITRYN_ERROR_OUT_OF_MEMORY || r == LITRYN_ERROR_LIMIT)
    {
        return operational(j, "loading fonts", r);
    }
    if (r != LITRYN_OK)
    {
        const litryn_publishing_font *f = failed < view->font_count ? view->fonts + failed : NULL;
        const litryn_authored_origin at =
            f ? f->whole : (litryn_authored_origin){.start = NO_OFFSET};
        if (reason == LITRYN_FONT_OPENTYPE_COLOUR || reason == LITRYN_FONT_OPENTYPE_AXIS)
        {
            /* Refused precisely (3250, 3251). */
            report_in(j, at, "font refused: %s: %s", f ? f->path : "a declared face",
                      litryn_publishing_hint_message(reason == LITRYN_FONT_OPENTYPE_COLOUR
                                                         ? LITRYN_PUBLISHING_HINT_FONT_COLOUR
                                                         : LITRYN_PUBLISHING_HINT_FONT_AXIS));
        }
        else
        {
            report_in(j, at, "font refused: %s is not a usable font file",
                      f ? f->path : "a declared face");
        }
        return EXIT_DEPENDENCY;
    }
    if (!font_digests_reserve(j, view->font_count))
    {
        report_at(j, NO_OFFSET, "font refused: out of memory");
        return EXIT_DEPENDENCY;
    }
    for (size_t i = 0; i < view->font_count; ++i)
    {
        memcpy(j->font_digests[i], view->fonts[i].digest, 32);
    }
    j->fonts_hashed = true;
    return EXIT_DONE;
}

#ifndef LITRYN_HYPHENATION_PACKS
#define LITRYN_HYPHENATION_PACKS "dependencies/hyphenation/packs"
#endif

/* The release's hyphenation packs, each read the first time text in its language hyphenates
 * (litryn_native_hyphenation_create): `--hyphenation DIR`, which must be a directory, or this
 * build's own. */
static int load_hyphenation(job *j)
{
    litryn_platform_status st;
    if (j->o.hyphenation &&
        (!litryn_platform_status_of(j->o.hyphenation, &st) || st.kind != LITRYN_PLATFORM_DIRECTORY))
    {
        report_at(j, NO_OFFSET, "missing hyphenation packs: %s is not a directory",
                  j->o.hyphenation);
        return EXIT_DEPENDENCY;
    }
    const litryn_result r = litryn_native_hyphenation_create(
        j->allocator, j->o.hyphenation ? j->o.hyphenation : LITRYN_HYPHENATION_PACKS,
        &j->hyphenation);
    if (r != LITRYN_OK)
    {
        report_at(j, NO_OFFSET, "hyphenation packs refused: %s", litryn_result_string(r));
        return EXIT_OPERATIONAL;
    }
    return EXIT_DONE;
}

/* Where the release's font catalogue and maths face are when no --font-catalogue or --math-font
 * names them: this build's own (cmake/NativeHosts.cmake). */
#ifndef LITRYN_FONT_CATALOGUE
#define LITRYN_FONT_CATALOGUE "dependencies/fonts"
#endif
#ifndef LITRYN_FONT_BUNDLE
#define LITRYN_FONT_BUNDLE "font-bundle"
#endif
#ifndef LITRYN_MATH_FONT
#define LITRYN_MATH_FONT "dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf"
#endif
/* The release's default family, for a document declaring no \font, when no --font-dir names
 * another directory: this build's own. */
#ifndef LITRYN_DEFAULT_FAMILY
#define LITRYN_DEFAULT_FAMILY "dependencies/fonts/tinos"
#endif

static bool lua_command(const job *j, litryn_authored_handle node, litryn_authored_node_info info);
static int library_lua(job *j, bool *out);

/* Whether the document sets maths: written in it, or possibly generated by Lua it runs
 * (`doc.math`, `doc.equation`), its own or a library's. */
static int holds_maths(job *j, bool *out)
{
    bool math = false;
    const size_t count = litryn_authored_result_node_count(j->authored);
    for (size_t i = 0; i < count && !math; ++i)
    {
        litryn_authored_node_info info;
        const litryn_authored_handle h = {(litryn_u32)i};
        litryn_authored_construct_info construct = {0};
        if (litryn_authored_result_node(j->authored, h, &info) != LITRYN_OK)
        {
            continue;
        }
        math = info.kind == LITRYN_AUTHORED_MATH ||
               (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION &&
                litryn_authored_result_construct(j->authored, h, &construct) == LITRYN_OK &&
                construct.core_form == LITRYN_AUTHORED_CORE_EQUATION) ||
               (j->o.evaluate && (info.kind == LITRYN_AUTHORED_LUA || lua_command(j, h, info)));
    }
    *out = math;
    return !math && j->o.evaluate ? library_lua(j, out) : EXIT_DONE;
}

/* Appends a release face's digest to the resources identity, after the faces before it: the one
 * given (lowercase hex, the release's pin its bytes were checked against), else its bytes'. */
static bool digest_append(job *j, const unsigned char *bytes, size_t length, const char *pinned)
{
    unsigned char digest[32];
    const size_t before = j->font_digest_count;
    if (before >= SIZE_MAX / 32)
    {
        return false;
    }
    unsigned char (*kept)[32] = NULL;
    bool done = true;
    for (size_t i = 0; pinned && i < 32; ++i)
    {
        unsigned value = 0;
        done = done && sscanf(pinned + 2 * i, "%2x", &value) == 1;
        digest[i] = (unsigned char)value;
    }
    done = pinned ? done : litryn_resource_digest(bytes, length, digest) == LITRYN_OK;
    if (done && before)
    {
        done = litryn_allocate(j->allocator, before * 32, 1, (void **)&kept) == LITRYN_OK;
        if (done)
        {
            memcpy(kept, j->font_digests, before * 32);
        }
    }
    done = done && font_digests_reserve(j, before + 1);
    if (done)
    {
        if (before)
        {
            memcpy(j->font_digests, kept, before * 32);
        }
        memcpy(j->font_digests[before], digest, 32);
    }
    if (kept)
    {
        litryn_deallocate(j->allocator, kept, before * 32, 1);
    }
    return done;
}

/* The release face a project carries at `path` with exactly `sha256` (lowercase hex), this
 * release's bytes: a portable project needs no catalogue directory or maths file for it. NULL when
 * the project carries none there; *differs names the carried face when its bytes are another
 * release's (PUBLISHING "Source-first project bytes"). */
static const litryn_project_release *carried_face(const job *j, const char *path,
                                                  const char *sha256,
                                                  const litryn_project_release **differs)
{
    for (size_t i = 0; j->project.catalogue && i < j->project.catalogue_count; ++i)
    {
        const litryn_project_release *face = &j->project.catalogue[i];
        if (strcmp(face->path, path))
        {
            continue;
        }
        char digest[65];
        for (size_t b = 0; b < 32; ++b)
        {
            (void)snprintf(digest + 2 * b, 3, "%02x", face->entry->digest[b]);
        }
        if (!strcmp(digest, sha256))
        {
            return face;
        }
        *differs = face;
    }
    return NULL;
}

/* A family's faces from the project when it carries them all as this release's bytes, into
 * faces[first…first+count) as allocator-owned copies, as litryn_font_catalogue_read gives them. */
static litryn_result carried_family(job *j, size_t family, litryn_font_resource *faces, bool *all)
{
    const litryn_font_catalogue_family *f = litryn_font_catalogue_family_at(family);
    const litryn_project_release *differs = NULL;
    *all = j->project.catalogue_count != 0;
    for (size_t i = 0; *all && i < f->count; ++i)
    {
        const litryn_font_catalogue_face *face = litryn_font_catalogue_face_at(f->first + i);
        *all = carried_face(j, face->path, face->sha256, &differs) != NULL;
    }
    if (differs)
    {
        report_at(j, NO_OFFSET,
                  "warning: the project carries %s %s, which this release does not have: this "
                  "release's %s %s is used",
                  differs->family, differs->version, f->name, f->version);
    }
    for (size_t i = 0; *all && i < f->count; ++i)
    {
        const litryn_font_catalogue_face *face = litryn_font_catalogue_face_at(f->first + i);
        const litryn_project_release *carried = carried_face(j, face->path, face->sha256, &differs);
        /* A collection's faces share its file's one copy. */
        size_t shared = 0;
        while (shared < i &&
               strcmp(litryn_font_catalogue_face_at(f->first + shared)->path, face->path))
        {
            ++shared;
        }
        if (shared < i)
        {
            faces[f->first + i] = faces[f->first + shared];
            faces[f->first + i].face_index = face->index;
            continue;
        }
        void *copy = NULL;
        const litryn_result r = litryn_allocate(j->allocator, carried->entry->length, 1, &copy);
        if (r != LITRYN_OK)
        {
            litryn_font_catalogue_release(j->allocator, faces);
            return r;
        }
        memcpy(copy, carried->entry->bytes, carried->entry->length);
        faces[f->first + i] = (litryn_font_resource){
            .bytes = copy, .length = carried->entry->length, .face_index = face->index};
    }
    return LITRYN_OK;
}

/* The release's faces a document uses join its own, after them, so every other document's faces
 * and output stay what they were: each catalogue family it names (docs/LANGUAGE.md "Font
 * catalogue"), in catalogue order, then the maths face (LANGUAGE §7) when it holds maths. */
static int load_release_fonts(job *j)
{
    if (!j->fonts)
    {
        return EXIT_DONE;
    }
    litryn_publishing_report declared = {0};
    litryn_publishing_view view = {0};
    if (declared_graph(j, &declared) != LITRYN_OK ||
        (declared.result && litryn_publishing_get(declared.result, &view) != LITRYN_OK))
    {
        return EXIT_OPERATIONAL;
    }
    const size_t families = litryn_font_catalogue_family_count();
    const size_t slots = litryn_font_catalogue_face_count();
    bool *named = NULL;
    litryn_font_resource *faces = NULL;
    bool any = false, math = false;
    litryn_result r =
        litryn_allocate(j->allocator, families * sizeof(bool), _Alignof(bool), (void **)&named);
    if (r == LITRYN_OK)
    {
        r = litryn_allocate(j->allocator, slots * sizeof(*faces), _Alignof(litryn_font_resource),
                            (void **)&faces);
    }
    if (r == LITRYN_OK)
    {
        memset(faces, 0, slots * sizeof(*faces));
        r = litryn_font_catalogue_named(j->allocator, j->authored, j->source, j->libraries,
                                        view.font_count ? &view : NULL,
                                        LITRYN_PUBLICATION_CODE_FAMILY, named, &any);
    }
    bool fallback = false;
    if (r == LITRYN_OK)
    {
        /* The release fallback's families the text needs after its lists (LANGUAGE "Selection"). */
        litryn_font_catalogue_set *sets = NULL;
        r = litryn_allocate(j->allocator, families * sizeof(*sets),
                            _Alignof(litryn_font_catalogue_set), (void **)&sets);
        r = r == LITRYN_OK
                ? litryn_font_catalogue_fallback(j->allocator, j->authored, j->fonts,
                                                 LITRYN_PUBLICATION_BASELINE_FAMILY,
                                                 strlen(LITRYN_PUBLICATION_BASELINE_FAMILY),
                                                 j->source, j->libraries, named, sets, &fallback)
                : r;
        any = any || fallback;
        /* Each fallback family used, with the characters it sets (LANGUAGE "Selection"). */
        for (size_t f = 0; r == LITRYN_OK && f < families; ++f)
        {
            if (!sets[f].count)
            {
                continue;
            }
            char sample[LITRYN_FONT_CATALOGUE_SAMPLE * 4 + 1];
            size_t n = 0;
            for (size_t i = 0; i < sets[f].count && i < LITRYN_FONT_CATALOGUE_SAMPLE; ++i)
            {
                n += litryn_utf8_encode_scalar(sets[f].first[i], (unsigned char *)sample + n);
            }
            sample[n] = 0;
            report_at(j, NO_OFFSET,
                      "note: the release fallback's %s sets %zu characters no listed family "
                      "holds: %s%s",
                      litryn_font_catalogue_family_at(f)->name, sets[f].count, sample,
                      sets[f].count > LITRYN_FONT_CATALOGUE_SAMPLE ? "..." : "");
        }
        if (sets)
        {
            litryn_deallocate(j->allocator, sets, families * sizeof(*sets),
                              _Alignof(litryn_font_catalogue_set));
        }
    }
    int status = r == LITRYN_OK ? EXIT_DONE : operational(j, "the font catalogue", r);
    /* The maths face, as the catalogue's families are found: --math-font's file, else the one the
     * project carries as this release's, else this build's own. */
    const litryn_release *release = litryn_release_current();
    const litryn_project_release *maths_differs = NULL;
    const litryn_project_release *carried_maths =
        j->o.math_font ? NULL
                       : carried_face(j, "stix-two-math/STIXTwoMath-Regular.otf",
                                      release->math.sha256, &maths_differs);
    if (maths_differs && !carried_maths)
    {
        report_at(j, NO_OFFSET,
                  "warning: the project carries %s %s, which this release does not have: this "
                  "release's maths face, %s, is used",
                  maths_differs->family, maths_differs->version, release->math.name);
    }
    j->math_from = carried_maths    ? "the project's"
                   : j->o.math_font ? j->o.math_font
                                    : LITRYN_MATH_FONT;
    if (status == EXIT_DONE)
    {
        status = holds_maths(j, &math);
    }
    for (size_t f = 0; status == EXIT_DONE && any && f < families; ++f)
    {
        const char *const directory = litryn_font_catalogue_directory(
            f, j->o.font_catalogue ? j->o.font_catalogue : LITRYN_FONT_CATALOGUE,
            j->o.font_bundle ? j->o.font_bundle : LITRYN_FONT_BUNDLE);
        const bool bundled =
            litryn_font_catalogue_family_at(f)->kind == LITRYN_FONT_CATALOGUE_FALLBACK;
        size_t failed = SIZE_MAX;
        bool carried = false;
        r = named[f] ? carried_family(j, f, faces, &carried) : LITRYN_OK;
        r = r == LITRYN_OK && named[f] && !carried
                ? litryn_font_catalogue_read(j->allocator, directory, f, faces, &failed)
                : r;
        if (r == LITRYN_ERROR_INVALID_ARGUMENT)
        {
            report_at(j, NO_OFFSET,
                      bundled ? "missing font: the release fallback family %s needs %s/%s, the "
                                "font bundle's bytes (tools/font_catalogue.py fetch)"
                              : "missing font: the catalogue family %s needs %s/%s, the release's "
                                "bytes",
                      litryn_font_catalogue_family_at(f)->name, directory,
                      litryn_font_catalogue_face_at(failed)->path);
            status = EXIT_DEPENDENCY;
        }
        else if (r != LITRYN_OK)
        {
            status = operational(j, "loading the font catalogue", r);
        }
        for (size_t i = 0;
             status == EXIT_DONE && named[f] && i < litryn_font_catalogue_family_at(f)->count; ++i)
        {
            const litryn_font_resource *face =
                &faces[litryn_font_catalogue_family_at(f)->first + i];
            /* A collection's file once, for its first face. */
            bool again = false;
            for (size_t k = 0; k < i && !again; ++k)
            {
                again = faces[litryn_font_catalogue_family_at(f)->first + k].bytes == face->bytes;
            }
            status = again || digest_append(j, face->bytes, face->length,
                                            litryn_font_catalogue_face_at(
                                                litryn_font_catalogue_family_at(f)->first + i)
                                                ->sha256)
                         ? EXIT_DONE
                         : operational(j, "loading the font catalogue", LITRYN_ERROR_OUT_OF_MEMORY);
        }
    }
    litryn_vector bytes = {0};
    if (status == EXIT_DONE && math && carried_maths)
    {
        if (litryn_vector_init(&bytes, j->allocator, 1, 1) != LITRYN_OK ||
            litryn_vector_append(&bytes, carried_maths->entry->bytes,
                                 carried_maths->entry->length) != LITRYN_OK ||
            !digest_append(j, bytes.data, bytes.length, NULL))
        {
            status = operational(j, "loading the maths font", LITRYN_ERROR_OUT_OF_MEMORY);
        }
        else
        {
            j->math_digest = j->font_digest_count - 1;
        }
    }
    else if (status == EXIT_DONE && math)
    {
        if (litryn_platform_read_file(j->allocator, j->math_from, HOST_BYTES, &bytes, NULL) !=
            LITRYN_OK)
        {
            report_at(j, NO_OFFSET, "missing font: the maths face needs %s", j->math_from);
            status = EXIT_DEPENDENCY;
        }
        /* The maths face is part of the resources identity, after the faces before it. */
        else if (digest_append(j, bytes.data, bytes.length, NULL))
        {
            j->math_digest = j->font_digest_count - 1;
        }
        else
        {
            status = operational(j, "loading the maths font", LITRYN_ERROR_OUT_OF_MEMORY);
        }
    }
    if (status == EXIT_DONE && (any || math))
    {
        litryn_font_opentype *with = NULL;
        r = litryn_font_catalogue_provider(
            j->allocator, litryn_font_resources_namespace(litryn_font_opentype_resources(j->fonts)),
            j->fonts, named, faces,
            (litryn_font_resource){.bytes = bytes.data, .length = math ? bytes.length : 0}, &with);
        if (r == LITRYN_OK)
        {
            litryn_font_opentype_destroy(j->fonts);
            j->fonts = with;
        }
        else if (r == LITRYN_ERROR_OUT_OF_MEMORY)
        {
            status = operational(j, "loading the release's faces", r);
        }
        else
        {
            report_at(j, NO_OFFSET, "the release's faces are refused: %s%s%s%s",
                      litryn_result_string(r), math ? " (maths face " : "",
                      math ? j->math_from : "", math ? ")" : "");
            status = EXIT_DEPENDENCY;
        }
    }
    litryn_vector_destroy(&bytes);
    if (faces)
    {
        litryn_font_catalogue_release(j->allocator, faces);
        litryn_deallocate(j->allocator, faces, slots * sizeof(*faces),
                          _Alignof(litryn_font_resource));
    }
    if (named)
    {
        litryn_deallocate(j->allocator, named, families * sizeof(bool), _Alignof(bool));
    }
    return status;
}

/* Where the default family's four faces are read: --font-dir, else the release's own. */
static const char *font_dir(const job *j)
{
    return j->o.font_dir ? j->o.font_dir : LITRYN_DEFAULT_FAMILY;
}

static int load_fonts(job *j)
{
    litryn_publishing_report declared = {0};
    const litryn_result built = declared_graph(j, &declared);
    if (built != LITRYN_OK)
    {
        return operational(j, "the publication graph", built);
    }
    litryn_publishing_view view = {0};
    if (declared.result && litryn_publishing_get(declared.result, &view) != LITRYN_OK)
    {
        return EXIT_OPERATIONAL;
    }
    if (view.font_count)
    {
        return load_declared_fonts(j, &view);
    }
    if (!font_digests_reserve(j, LITRYN_PUBLICATION_FAMILY_FACES))
    {
        report_at(j, NO_OFFSET, "font refused: out of memory");
        return EXIT_DEPENDENCY;
    }
    const int family = default_family(j, true, &j->fonts);
    j->default_family = family == EXIT_DONE;
    return family;
}

/* The release's default family (LANGUAGE "One rule on every host"): the project's, else the one
 * --font-dir names, else this build's own; with `hashed`, its faces' digests are the resources
 * identity (font_digests). */
static int default_family(job *j, bool hashed, litryn_font_opentype **out)
{
    static const char *const faces[LITRYN_PUBLICATION_FAMILY_FACES] = {"Regular", "Bold", "Italic",
                                                                       "BoldItalic"};
    const char *const family = LITRYN_PUBLICATION_BASELINE_FAMILY;
    if (j->from_project)
    {
        litryn_font_resource resources[LITRYN_PUBLICATION_FAMILY_FACES];
        for (size_t i = 0; i < LITRYN_PUBLICATION_FAMILY_FACES; ++i)
        {
            resources[i] = (litryn_font_resource){.bytes = j->project.fonts[i]->bytes,
                                                  .length = j->project.fonts[i]->length};
        }
        const litryn_result fonts = litryn_font_opentype_create(
            j->allocator, 1, family, strlen(family), resources,
            (litryn_font_resource_limits){LITRYN_PUBLICATION_FAMILY_FACES, SIZE_MAX, SIZE_MAX},
            out);
        if (fonts != LITRYN_OK)
        {
            report_at(j, NO_OFFSET, "the project's font family is refused: %s",
                      litryn_result_string(fonts));
            return EXIT_DEPENDENCY;
        }
        /* The project's pinned face bytes are the resources identity, as for a directory. */
        j->fonts_hashed = hashed;
        for (size_t i = 0; i < LITRYN_PUBLICATION_FAMILY_FACES && j->fonts_hashed; ++i)
        {
            j->fonts_hashed =
                litryn_resource_digest(j->project.fonts[i]->bytes, j->project.fonts[i]->length,
                                       j->font_digests[i]) == LITRYN_OK;
        }
        return EXIT_DONE;
    }
    char names[LITRYN_PUBLICATION_FAMILY_FACES][4096];
    const char *paths[LITRYN_PUBLICATION_FAMILY_FACES];
    for (size_t i = 0; i < LITRYN_PUBLICATION_FAMILY_FACES; ++i)
    {
        const int n =
            snprintf(names[i], sizeof(names[i]), "%s/Tinos-%s.ttf", font_dir(j), faces[i]);
        if (n < 0 || (size_t)n >= sizeof(names[i]))
        {
            report_at(j, NO_OFFSET, "font directory path is too long: %s", font_dir(j));
            return EXIT_USAGE;
        }
        paths[i] = names[i];
        litryn_platform_status st;
        if (j->o.output && litryn_platform_status_of(names[i], &st) &&
            litryn_host_same_file(&st, j->o.output))
        {
            report_at(j, NO_OFFSET, "output would overwrite a font: %s", j->o.output);
            return EXIT_USAGE;
        }
    }
    size_t failed = SIZE_MAX;
    const litryn_result r = litryn_publication_fonts(j->allocator, family, paths, &failed, out);
    if (r == LITRYN_OK)
    {
        /* Pinned face bytes are part of the resources identity, as loaded. */
        j->fonts_hashed = hashed;
        for (size_t i = 0; i < LITRYN_PUBLICATION_FAMILY_FACES && j->fonts_hashed; ++i)
        {
            litryn_vector bytes = {0};
            j->fonts_hashed =
                litryn_platform_read_file(j->allocator, names[i], HOST_BYTES, &bytes, NULL) ==
                    LITRYN_OK &&
                litryn_resource_digest(bytes.data, bytes.length, j->font_digests[i]) == LITRYN_OK;
            litryn_vector_destroy(&bytes);
        }
        return EXIT_DONE;
    }
    if (failed != SIZE_MAX)
    {
        report_at(j, NO_OFFSET, "missing font: cannot read %s", names[failed]);
    }
    else
    {
        report_at(j, NO_OFFSET, "font family %s refused from %s: %s", family, font_dir(j),
                  litryn_result_string(r));
    }
    return EXIT_DEPENDENCY;
}

#if LITRYN_NATIVE_RASTER
/* Where the document first names `path` as a String, the image naming its file; NO_OFFSET when
 * it does not (a library's, or a path written with escapes). */
static size_t named_at(const job *j, const char *path)
{
    const size_t n = strlen(path);
    const char *text = j->input.data;
    for (size_t i = 0; text && i + n + 2 <= j->input.length; ++i)
    {
        if (text[i] == '"' && !memcmp(text + i + 1, path, n) && text[i + n + 1] == '"')
        {
            return i;
        }
    }
    return NO_OFFSET;
}

/* The problem a reader's refusal of an image file is: a PDF's and an SVG's refusals are their
 * problems in the readers' order. NONE for a refusal with no problem of its own. */
static litryn_publishing_hint image_problem(litryn_raster_refusal refusal, litryn_result r)
{
    if (refusal.svg != LITRYN_SVG_ADMITTED && refusal.svg <= LITRYN_SVG_BOUND)
    {
        return LITRYN_PUBLISHING_HINT_SVG_STRUCTURE + (refusal.svg - 1);
    }
    if (refusal.pdf != LITRYN_PDF_ADMITTED && refusal.pdf <= LITRYN_PDF_UNSUPPORTED)
    {
        return LITRYN_PUBLISHING_HINT_PDF_STRUCTURE + (refusal.pdf - 1);
    }
    return litryn_publication_image_hint(refusal, r);
}

/* One located image file, decoded. Two paths can hold the same bytes: they paint as one. A file
 * its reader refuses with a problem is held refused: each image naming it is that problem, left
 * out where it stands (LANGUAGE "Problems and their stand-ins"). */
static int resource_add(job *j, const unsigned char *bytes, size_t length, const char *name)
{
    litryn_raster_image *image = NULL;
    litryn_raster_refusal why = {.jpeg = LITRYN_JPEG_ADMITTED,
                                 .pdf = LITRYN_PDF_ADMITTED,
                                 .svg = LITRYN_SVG_ADMITTED,
                                 .png = LITRYN_PNG_ADMITTED,
                                 .tiff = LITRYN_TIFF_ADMITTED,
                                 .colour = LITRYN_IMAGE_COLOUR_ADMITTED};
    const litryn_result r = litryn_raster_image_create(
        j->allocator, bytes, length, litryn_publication_resource_limits(), NULL, &image, &why);
    if (r != LITRYN_OK)
    {
        const litryn_publishing_hint problem = image_problem(why, r);
        if (problem == LITRYN_PUBLISHING_HINT_NONE ||
            problem == LITRYN_PUBLISHING_HINT_IMAGE_MEMORY)
        {
            report_at(j, named_at(j, name), "image file refused: %s: %s", name,
                      problem != LITRYN_PUBLISHING_HINT_NONE
                          ? litryn_publishing_hint_message(problem)
                          : litryn_result_string(r));
            return EXIT_DEPENDENCY;
        }
        const litryn_result held =
            litryn_library_bank_hold_asset(j->libraries, name, bytes, length, problem);
        if (held != LITRYN_OK)
        {
            return operational(j, "holding a refused image", held);
        }
        /* A graph built before the file was held read it as admitted: the next reader builds
         * one that refuses it. */
        if (j->graph_built)
        {
            litryn_publishing_report_destroy(&j->graph);
            j->graph = (litryn_publishing_report){0};
            j->graph_built = false;
        }
        return EXIT_DONE;
    }
    const litryn_raster_view view = litryn_raster_image_view(image);
    for (size_t k = 0; k < j->resource_count; ++k)
    {
        if (!memcmp(litryn_raster_image_view(j->resources[k]).digest, view.digest, 32))
        {
            litryn_raster_image_destroy(image);
            return EXIT_DONE;
        }
    }
    if (j->resource_count == j->resource_capacity)
    {
        const size_t grown = j->resource_capacity ? j->resource_capacity * 2 : 8;
        litryn_raster_image **next = NULL;
        if (j->resource_capacity > SIZE_MAX / 2 / sizeof(*next) ||
            litryn_allocate(j->allocator, grown * sizeof(*next), _Alignof(litryn_raster_image *),
                            (void **)&next) != LITRYN_OK)
        {
            litryn_raster_image_destroy(image);
            report_at(j, NO_OFFSET, "image file refused: %s: out of memory", name);
            return EXIT_DEPENDENCY;
        }
        if (j->resource_count)
        {
            memcpy(next, j->resources, j->resource_count * sizeof(*next));
            litryn_deallocate(j->allocator, j->resources, j->resource_capacity * sizeof(*next),
                              _Alignof(litryn_raster_image *));
        }
        j->resources = next;
        j->resource_capacity = grown;
    }
    /* In digest order, so the resources identity does not depend on how they arrived. */
    size_t at = j->resource_count++;
    while (at && memcmp(litryn_raster_image_view(j->resources[at - 1]).digest, view.digest, 32) > 0)
    {
        j->resources[at] = j->resources[at - 1];
        --at;
    }
    j->resources[at] = image;
    return EXIT_DONE;
}
#endif

#if LITRYN_NATIVE_RASTER
/* A located image file, decoded for paint, with its alpha outline for `wrap: outline`. */
static int resource_asset(job *j, litryn_library_asset asset)
{
    if (!litryn_resource_path_valid((const unsigned char *)asset.path, strlen(asset.path)))
    {
        return EXIT_DONE;
    }
    const int status = resource_add(j, asset.bytes, asset.length, asset.path);
    if (status != EXIT_DONE)
    {
        return status;
    }
    /* Two paths may share one decode. */
    for (size_t k = 0; k < j->resource_count; ++k)
    {
        if (!memcmp(litryn_raster_image_view(j->resources[k]).digest, asset.digest, 32))
        {
            size_t rows = 0;
            const uint32_t *outline = litryn_publication_outline(j->resources[k], &rows);
            const litryn_result r =
                outline
                    ? litryn_library_bank_supply_outline(j->libraries, asset.path, outline, rows)
                    : LITRYN_OK;
            if (r != LITRYN_OK)
            {
                return operational(j, "reading an image's outline", r);
            }
            break;
        }
    }
    return EXIT_DONE;
}
#endif

/* The image files the graph's images located, in this project or directory, decoded for paint. */
static int load_resources(job *j)
{
#if LITRYN_NATIVE_RASTER
    for (size_t i = 0; i < litryn_library_bank_asset_count(j->libraries); ++i)
    {
        const int status = resource_asset(j, litryn_library_bank_asset_at(j->libraries, i));
        if (status != EXIT_DONE)
        {
            return status;
        }
    }
#else
    (void)j;
#endif
    return EXIT_DONE;
}

static int operational(job *j, const char *stage, litryn_result r)
{
    if (j->memory.limited || r == LITRYN_ERROR_LIMIT)
    {
        report_at(j, NO_OFFSET, "%s exhausted its capacity", stage);
        return EXIT_WORK;
    }
    report_at(j, NO_OFFSET, "%s failed: %s", stage, litryn_result_string(r));
    return EXIT_OPERATIONAL;
}

static const char *syntax_message(litryn_syntax_diagnostic_code code)
{
    const char *text = litryn_problem_text((unsigned)code);
    return text ? text : litryn_syntax_diagnostic_name(code);
}

static int frontend(job *j)
{
    litryn_result r =
        litryn_source_create(j->allocator, j->input.data, j->input.length, &j->source);
    if (r == LITRYN_OK)
    {
        r = litryn_token_stream_create(j->allocator, &j->tokens);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_syntax_tree_create(j->allocator, &j->syntax);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_token_stream_lex(j->tokens, j->source, litryn_source_revision(j->source));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_syntax_tree_parse(j->syntax, j->source, j->tokens,
                                     litryn_source_revision(j->source));
    }
    if (r != LITRYN_OK)
    {
        return operational(j, "parsing", r);
    }
    const size_t problems = litryn_syntax_tree_diagnostic_count(j->syntax);
    size_t previous_start = SIZE_MAX;
    litryn_syntax_diagnostic_code previous_code = LITRYN_SYNTAX_DIAG_MISSING;
    for (size_t i = 0; i < problems; ++i)
    {
        litryn_syntax_diagnostic d;
        if (litryn_syntax_tree_diagnostic(j->syntax, i, &d) == LITRYN_OK &&
            (d.start != previous_start || d.code != previous_code))
        {
            report_at(j, d.start, "%s%s", problem_said(j), syntax_message(d.code));
            ++j->problems;
            previous_start = d.start;
            previous_code = d.code;
        }
    }
    r = litryn_authored_lower_full(j->allocator, j->source, j->syntax, (litryn_source_id){11103},
                                   &j->lowered);
    j->authored = j->lowered;
    if (r != LITRYN_OK)
    {
        return operational(j, "lowering", r);
    }
    /* Each problem lowering found stands in where it is, as syntax's do. */
    j->problems += report_lowering(j, j->lowered, false);
    return EXIT_DONE;
}

/* A \\command declaration whose braces hold Lua. */
static bool lua_command(const job *j, litryn_authored_handle node, litryn_authored_node_info info)
{
    bool declaration = false;
    if (info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION ||
        litryn_command_manifest_is_declaration(j->source, (litryn_source_id){11103}, j->authored,
                                               node, &declaration) != LITRYN_OK ||
        !declaration)
    {
        return false;
    }
    for (size_t i = 0; i < info.origin_count; ++i)
    {
        litryn_authored_origin origin;
        if (litryn_authored_result_origin(j->authored, node, i, &origin) == LITRYN_OK &&
            origin.role == LITRYN_AUTHORED_ORIGIN_LUA_BODY)
        {
            return true;
        }
    }
    return false;
}

/* Whether a library the document uses holds Lua (its setup or a command's body). */
static int library_lua(job *j, bool *out)
{
    *out = false;
    litryn_publishing_report graph = {0};
    const litryn_result r = declared_graph(j, &graph);
    if (r != LITRYN_OK)
    {
        return operational(j, "the publication graph", r);
    }
    litryn_publishing_view view = {0};
    if (graph.result && litryn_publishing_get(graph.result, &view) == LITRYN_OK)
    {
        for (size_t i = 0; i < view.use_count && !*out; ++i)
        {
            const litryn_library_view library = litryn_library_module_view(view.uses[i].module);
            *out = litryn_authored_handle_is_valid(library.setup) ||
                   litryn_command_manifest_has_lua(library.manifest);
        }
    }
    return EXIT_DONE;
}

/* Lua anywhere in the document needs the caller's authorization. Nothing the
 * document says can grant it, and parsing and lowering have executed nothing. */
static int trust_gate(job *j)
{
    if (j->o.evaluate)
    {
        return EXIT_DONE;
    }
    /* Reported at the first Lua in the source. */
    const size_t count = litryn_authored_result_node_count(j->authored);
    /* Any file of a book: the first in file order (entry), then in its bytes. */
    litryn_authored_origin first = {.source_entry = UINT32_MAX, .start = SIZE_MAX};
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_authored_handle node = {(litryn_u32)i};
        litryn_authored_node_info info;
        if (litryn_authored_result_node(j->authored, node, &info) == LITRYN_OK &&
            (info.kind == LITRYN_AUTHORED_LUA || lua_command(j, node, info)))
        {
            litryn_authored_origin origin = {0};
            (void)litryn_authored_result_origin(j->authored, node, 0, &origin);
            if (origin.source_entry < first.source_entry ||
                (origin.source_entry == first.source_entry && origin.start < first.start))
            {
                first = origin;
            }
        }
    }
    if (first.source_entry != UINT32_MAX)
    {
        report_in(j, first, "document contains Lua; pass --evaluate to authorize running it");
        return EXIT_USAGE;
    }
    /* One grant covers the closure: a used library's Lua runs with the document's. */
    litryn_publishing_report graph = {0};
    const litryn_result r = declared_graph(j, &graph);
    if (r != LITRYN_OK)
    {
        return operational(j, "the publication graph", r);
    }
    litryn_publishing_view view = {0};
    int status = EXIT_DONE;
    if (graph.outcome != LITRYN_PUBLISHING_READY && graph.hint == LITRYN_PUBLISHING_HINT_LUA_TRUST)
    {
        /* An option's value comes from a used library's Lua (LANGUAGE §9), unrun so far. */
        report_in(j, graph.origin,
                  "this value comes from a library's Lua; pass --evaluate to authorize running it");
        status = EXIT_USAGE;
    }
    if (graph.result && litryn_publishing_get(graph.result, &view) == LITRYN_OK)
    {
        for (size_t i = 0; i < view.use_count && status == EXIT_DONE; ++i)
        {
            const litryn_library_view library = litryn_library_module_view(view.uses[i].module);
            if (litryn_authored_handle_is_valid(library.setup) ||
                litryn_command_manifest_has_lua(library.manifest))
            {
                report_in(j, view.uses[i].declaration,
                          "library %s contains Lua; pass --evaluate to authorize running it",
                          view.uses[i].library);
                status = EXIT_USAGE;
            }
        }
    }
    return status;
}

static effective profile_of(const job *j, const litryn_publishing *graph);

/* What the route reads of the declared graph once compose has taken it (job.declared). */
static litryn_result keep_declared(job *j, const litryn_publishing_view *view)
{
    litryn_result r =
        litryn_vector_init(&j->story_starts, j->allocator, sizeof(size_t), _Alignof(size_t));
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&j->uses, j->allocator, sizeof(litryn_publishing_use),
                               _Alignof(litryn_publishing_use));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_reserve_exact(&j->story_starts, view->source_story_count);
    }
    for (size_t i = 0; r == LITRYN_OK && i < view->source_story_count; ++i)
    {
        r = litryn_vector_append(&j->story_starts, &view->stories[i].whole.start, 1);
    }
    if (r == LITRYN_OK && view->use_count)
    {
        r = litryn_vector_reserve_exact(&j->uses, view->use_count);
    }
    litryn_held_text_init(&j->use_names, j->allocator);
    for (size_t i = 0; r == LITRYN_OK && i < view->use_count; ++i)
    {
        litryn_publishing_use use = view->uses[i];
        /* Its names are the graph's, which goes before the listing: held here. */
        r = litryn_held_text_copy(&j->use_names, use.library, &use.library);
        r = r == LITRYN_OK ? litryn_held_text_copy(&j->use_names, use.path, &use.path) : r;
        r = r == LITRYN_OK ? litryn_vector_append(&j->uses, &use, 1) : r;
    }
    j->declared_profile = profile_of(j, j->declared);
    j->declared_kept = true;
    return r;
}

/* The minimum graph the route names stories by. Every image's file was located by the graph and
 * decoded by load_resources; a build without the image provider says so at the image. */
static bool lowering_found(const job *j, litryn_authored_origin origin,
                           litryn_publishing_hint hint);

static int graph_declared(job *j)
{
    litryn_publishing_report graph = {0};
    const litryn_result r = declared_graph(j, &graph);
    if (r != LITRYN_OK)
    {
        return operational(j, "the publication graph", r);
    }
    /* Taken from the job's graph and destroyed once, as `declared`; a later reader would build
     * the graph afresh, never read a taken one. */
    j->declared = graph.result;
    j->graph = (litryn_publishing_report){0};
    j->graph_built = false;
    /* Its texts name only what a refusal depends on, which the route reads from the
     * composition's own. */
    litryn_held_text_destroy(&graph.text);
    litryn_publishing_view view;
    if (graph.result && litryn_publishing_get(graph.result, &view) == LITRYN_OK)
    {
        const litryn_result kept = keep_declared(j, &view);
        if (kept != LITRYN_OK)
        {
            return operational(j, "the publication graph", kept);
        }
    }
    if (graph.outcome != LITRYN_PUBLISHING_READY)
    {
        /* The route reports this with the rest of its refusals, from the composition's own. */
        litryn_publishing_destroy(j->declared);
        j->declared = NULL;
        return EXIT_DONE;
    }
    if (litryn_publishing_get(graph.result, &view) != LITRYN_OK)
    {
        return EXIT_OPERATIONAL;
    }
    /* What the graph left out to build the rest is a problem each, standing in (LANGUAGE "Problems
     * and their stand-ins"). */
    for (size_t i = 0; i < view.problem_count; ++i)
    {
        /* Syntax and lowering said one they located already, and counted it. */
        if (view.problems[i].hint != LITRYN_PUBLISHING_HINT_NONE &&
            !lowering_found(j, view.problems[i].origin, view.problems[i].hint))
        {
            report_in(j, view.problems[i].origin, "%s%s", problem_said(j),
                      hint_said(j, view.problems[i].hint, view.problems[i].origin));
            ++j->problems;
        }
    }
    /* Warnings never block (LANGUAGE §12): each is said where it stands, and output goes on. */
    for (size_t i = 0; i < view.warning_count; ++i)
    {
        report_in(j, view.warnings[i].origin, "warning: %s",
                  litryn_publishing_warning_message(view.warnings[i].kind));
    }
#if LITRYN_NATIVE_RASTER
    (void)view;
    return EXIT_DONE;
#else
    for (size_t i = 0; i < view.image_count; ++i)
    {
        report_in(j, view.images[i].whole,
                  "this build has no image provider: this image cannot paint");
    }
    return view.image_count ? EXIT_DEPENDENCY : EXIT_DONE;
#endif
}

/* Library file and offset rather than a document one: its own bytes own the problem. */
static int dependency_refusal(job *j, const litryn_publishing_dependency *d,
                              litryn_authored_origin origin)
{
    switch (d->kind)
    {
        case LITRYN_PUBLISHING_DEPENDENCY_LIBRARY:
            report_in(j, origin, "library %s:%zu:%zu: %s", d->path, d->line, d->column, d->message);
            return EXIT_LANGUAGE;
        case LITRYN_PUBLISHING_DEPENDENCY_INCLUDED:
        {
            /* Its own syntax problem, in its own bytes: the first, as INPUT's are reported. */
            const litryn_library_module *m = litryn_library_bank_find(j->libraries, d->path);
            litryn_syntax_diagnostic first;
            const char *message =
                m && litryn_syntax_tree_diagnostic(litryn_library_module_view(m).syntax, 0,
                                                   &first) == LITRYN_OK
                    ? syntax_message(first.code)
                    : d->message;
            const char *chain = d->chain ? d->chain : "";
            diagnostic located = {.line = d->line, .column = d->column};
            /* Both held by the run: the book report's texts do not outlive it. */
            (void)litryn_held_text_copy(&j->texts, d->path, &located.file);
            /* A cycle names its files: "a.litryn > b.litryn > a.litryn". */
            located.message = held_messagef(j, "%s%s%s%s", message, chain[0] ? " (" : "", chain,
                                            chain[0] ? ")" : "");
            print_included(j, d->path);
            fprintf(stderr, ":%zu:%zu: %s\n", d->line, d->column,
                    located.message ? located.message : message);
            record(j, located);
            (void)origin;
            return EXIT_LANGUAGE;
        }
        case LITRYN_PUBLISHING_DEPENDENCY_PATH:
            report_in(j, origin, "%s",
                      litryn_publishing_hint_message(LITRYN_PUBLISHING_HINT_LIBRARY_PATH));
            return EXIT_LANGUAGE;
        case LITRYN_PUBLISHING_DEPENDENCY_PIN:
            report_in(j, origin, "%s %s: %s", d->asset ? "file" : "library", d->path,
                      litryn_publishing_hint_message(LITRYN_PUBLISHING_HINT_FILE_PIN));
            return EXIT_DEPENDENCY;
        default:
            report_in(j, origin, "missing %s: %s",
                      d->include ? "included file"
                      : d->asset ? "file"
                                 : "library",
                      d->path);
            return EXIT_DEPENDENCY;
    }
}

/* Malformed declarations are language refusals; well-formed ones that cannot form
 * a graph or fit its geometry are graph refusals. */
static int graph_exit(litryn_publishing_outcome outcome)
{
    return outcome == LITRYN_PUBLISHING_STRUCTURE || outcome == LITRYN_PUBLISHING_UNSUPPORTED
               ? EXIT_LANGUAGE
               : EXIT_GEOMETRY;
}

static const char *document_limit_name(litryn_document_limit limit)
{
    static const char *const names[] = {"unspecified",   "storage",     "payload",  "instruction",
                                        "native",        "table",       "registry", "binding",
                                        "content graph", "content flow"};
    return (size_t)limit < sizeof(names) / sizeof(names[0]) ? names[limit] : "unspecified";
}

/* Whether lowering located the problem `hint` at `origin`: frontend said it already. */
static bool lowering_found(const job *j, litryn_authored_origin origin, litryn_publishing_hint hint)
{
    const size_t count = litryn_authored_result_node_count(j->authored);
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_authored_handle node = {(litryn_u32)i};
        litryn_authored_node_info info;
        if (litryn_authored_result_node(j->authored, node, &info) != LITRYN_OK)
        {
            continue;
        }
        for (size_t k = 0; k < info.issue_count; ++k)
        {
            litryn_authored_issue issue;
            if (litryn_authored_result_issue(j->authored, node, k, &issue) == LITRYN_OK &&
                issue.domain == LITRYN_AUTHORED_ISSUE_LOWERING && issue.has_origin &&
                litryn_publishing_lowering_hint(issue.code) == hint &&
                issue.origin.start == origin.start &&
                issue.origin.source_entry == origin.source_entry)
            {
                return true;
            }
        }
    }
    return false;
}

/* Every issue lowering located in `authored`, each a problem of its own (LANGUAGE "Problems and
 * their stand-ins"): with `included`, only those in the files INPUT includes (its own were
 * reported before they were composed). How many there are. */
static size_t report_lowering(job *j, const litryn_authored_result *authored, bool included)
{
    size_t found = 0;
    const size_t count = litryn_authored_result_node_count(authored);
    const size_t main_entry = litryn_authored_result_main_entry(authored);
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_authored_handle node = {(litryn_u32)i};
        litryn_authored_node_info info;
        if (litryn_authored_result_node(authored, node, &info) != LITRYN_OK)
        {
            continue;
        }
        for (size_t k = 0; k < info.issue_count; ++k)
        {
            litryn_authored_issue issue;
            if (litryn_authored_result_issue(authored, node, k, &issue) == LITRYN_OK &&
                issue.domain == LITRYN_AUTHORED_ISSUE_LOWERING && issue.has_origin &&
                (!included || issue.origin.source_entry != main_entry))
            {
                /* A name that names nothing says the close one, as the editor's quick fix
                 * offers. */
                report_in(j, issue.origin, "%s%s", problem_said(j),
                          hint_said(j, litryn_publishing_lowering_hint(issue.code), issue.origin));
                ++found;
            }
        }
    }
    return found;
}

/* A located refusal's own text, with the close name a problem naming nothing suggests. */
static const char *located_said(job *j, const litryn_document_report *d, const char *text)
{
    return d->library
               ? text
               : said(j, LITRYN_PUBLISHING_HINT_PROBLEM_BASE + (unsigned)d->hint, text, d->origin);
}

/* A refusal with no more exact cause says what the editor says at the same phase: the catalogue's
 * text for 1000 + the live phase (protocol/problems.txt). */
static int document_refusal(job *j, const litryn_document_report *d)
{
    const char *evaluation_refused = litryn_problem_text(1000u + LITRYN_LIVE_EVALUATION);
    const litryn_authored_origin at =
        d->route_count ? d->route[0].whole : (litryn_authored_origin){.start = NO_OFFSET};
    /* The diagnostic whole, each control character a space, held as the job's messages are. */
    const size_t length = d->runtime.diagnostic_length;
    char *made = NULL;
    if (length && litryn_held_text_make(&j->texts, length, &made) == LITRYN_OK)
    {
        for (size_t i = 0; i < length; ++i)
        {
            const unsigned char c = d->diagnostic[i];
            made[i] = c < 0x20 || c == 0x7f ? ' ' : (char)c;
        }
    }
    else if (length)
    {
        j->diagnostic_lost = true;
    }
    const char *const text = made ? made : "";
    switch (d->outcome)
    {
        case LITRYN_DOCUMENT_SETUP:
            if (d->library)
            {
                /* Its offsets belong to that library's own bytes. Its name is its \\use's in the
                 * graph the evaluation read, the job's. */
                const litryn_publishing_use *kept = j->uses.data;
                litryn_publishing_view view = {0};
                const char *name =
                    j->declared_kept && d->library <= j->uses.length ? kept[d->library - 1].library
                    : j->graph.result &&
                            litryn_publishing_get(j->graph.result, &view) == LITRYN_OK &&
                            d->library <= view.use_count
                        ? view.uses[d->library - 1].library
                        : "";
                report_in(j, at, "library %s Lua setup refused: %s", name, text);
                break;
            }
            report_in(j, d->assembly.setup_origin, "Lua setup refused: %s", text);
            break;
        case LITRYN_DOCUMENT_CALL:
            if (d->has_origin)
            {
                report_in(j, d->origin, "%s", located_said(j, d, text));
                break;
            }
            report_in(j, at, "command evaluation refused: %s", text);
            break;
        case LITRYN_DOCUMENT_MANIFEST:
            /* A \\command declaration refused before Lua runs, at its part in error. */
            report_in(j, d->origin, "%s", located_said(j, d, text));
            break;
        case LITRYN_DOCUMENT_ASSEMBLY:
            if (d->has_origin)
            {
                report_in(j, d->origin, "%s", located_said(j, d, text));
                break;
            }
            report_in(j,
                      d->assembly.outcome == LITRYN_ASSEMBLY_MULTIPLE_SETUP
                          ? d->assembly.second_setup_origin
                          : at,
                      "%s", evaluation_refused);
            break;
        case LITRYN_DOCUMENT_REALIZATION:
            if (d->has_origin)
            {
                report_in(j, d->origin, "%s", located_said(j, d, text));
                break;
            }
            report_in(j, at, "%s", evaluation_refused);
            break;
        case LITRYN_DOCUMENT_LIMIT:
            report_in(j, at, "evaluation exhausted its %s limit", document_limit_name(d->limit));
            return EXIT_WORK;
        case LITRYN_DOCUMENT_COMPOSITION:
            /* A value its option refuses says that problem's text, as a \\block's does. */
            report_in(j, d->composition.origin, "%s",
                      d->has_origin
                          ? located_said(j, d,
                                         litryn_problem_text(LITRYN_PUBLISHING_HINT_PROBLEM_BASE +
                                                             (unsigned)d->hint))
                          : evaluation_refused);
            break;
        case LITRYN_DOCUMENT_CONTEXT:
        case LITRYN_DOCUMENT_EVALUATED:
        default:
            report_in(j, at, "%s", evaluation_refused);
            break;
    }
    return d->limit != LITRYN_DOCUMENT_LIMIT_NONE ? EXIT_WORK : EXIT_LANGUAGE;
}

static size_t story_offset(const job *j, size_t story)
{
    return story < j->story_starts.length ? ((const size_t *)j->story_starts.data)[story]
                                          : NO_OFFSET;
}

/* Classifies a refusal of the shared route. The report names the stage reached. */
static int route_refusal(job *j, litryn_result r)
{
    const litryn_publication_compile_report *c = &j->report;
    if (c->stage == LITRYN_PUBLICATION_COMPILE_GRAPH && c->graph == LITRYN_PUBLISHING_DEPENDENCY)
    {
        return dependency_refusal(j, &c->dependency, c->origin);
    }
    if (c->stage == LITRYN_PUBLICATION_COMPILE_GRAPH && c->graph != LITRYN_PUBLISHING_READY)
    {
        const char *hint = litryn_publishing_hint_message(c->hint);
        if (!hint || !lowering_found(j, c->origin, c->hint))
        {
            report_in(j, c->origin, "%s",
                      hint ? hint_said(j, c->hint, c->origin)
                           : litryn_problem_text(1000 + LITRYN_LIVE_FRONTEND));
        }
        return graph_exit(c->graph);
    }
    if (c->flow.evaluation_refused)
    {
        return document_refusal(j, &c->flow.document);
    }
    const bool produced = c->stage >= LITRYN_PUBLICATION_COMPILE_PRODUCE;
    if (produced && c->produced.document.outcome != LITRYN_DOCUMENT_EVALUATED)
    {
        return document_refusal(j, &c->produced.document);
    }
    if (c->flow.unavailable_policy)
    {
        report_in(j, c->flow.policy_origin,
                  "the selected composition is unavailable in this build");
        return EXIT_LANGUAGE;
    }
    if (j->memory.limited || r == LITRYN_ERROR_LIMIT)
    {
        return operational(j, "composition", LITRYN_ERROR_LIMIT);
    }
    if (r == LITRYN_ERROR_OUT_OF_MEMORY)
    {
        return operational(j, "composition", r);
    }
    const litryn_native_report *native =
        c->flow.layout_refused ? &c->flow.layout : &c->produced.native;
    const size_t story = story_offset(j, c->produced.story);
    if (native->layout.unavailable_policy)
    {
        report_in(j, native->has_origin ? native->origin : (litryn_authored_origin){.start = story},
                  "the selected composition is unavailable in this build");
        return EXIT_LANGUAGE;
    }
    if (native->layout.shaping.outcome == LITRYN_TYPESETTING_FONT_UNAVAILABLE)
    {
        const litryn_authored_origin at =
            native->has_origin ? native->origin : (litryn_authored_origin){.start = story};
        report_in(j, at, "%s", hint_said(j, LITRYN_PUBLISHING_HINT_MISSING_FONT, at));
        return EXIT_DEPENDENCY;
    }
    if (produced && native->phase == LITRYN_NATIVE_INSPECTION &&
        native->hint == LITRYN_PUBLISHING_HINT_NONE)
    {
        report_at(j, story, "the publication scene could not be assembled");
        return EXIT_GEOMETRY;
    }
    if (native->hint != LITRYN_PUBLISHING_HINT_NONE)
    {
        const litryn_authored_origin at =
            native->has_origin ? native->origin : (litryn_authored_origin){.start = story};
        report_in(j, at, "%s", hint_said(j, native->hint, at));
        return EXIT_LANGUAGE;
    }
    report_in(j, native->has_origin ? native->origin : (litryn_authored_origin){.start = story},
              "%s", litryn_problem_text(1000u + LITRYN_LIVE_NATIVE_LAYOUT));
    return EXIT_LANGUAGE;
}

/* Each pass of this compile takes the plans of the one before: one store a story for both sizing
 * and production, since neither comes back to its own (litryn_publication_stores.acquire). */
static litryn_result job_stores(void *user, const litryn_publishing_view *graph, bool sizing,
                                litryn_paragraph_reuse **out)
{
    (void)sizing;
    job *j = user;
    return litryn_plan_stores_take(&j->plans, graph, j->fonts, false, out);
}

static litryn_result compile_route(job *j)
{
    /* The declared graph is the composition's minimum graph: the same source, authored result,
     * libraries and trust (with Lua unauthorized, trust_gate admitted none), so it is handed over
     * rather than built again beside it. A later round builds its own. */
    litryn_publishing_report minimum = {.result = j->declared, .outcome = LITRYN_PUBLISHING_READY};
    j->declared = NULL;
    const litryn_publication_compile_request q = {
        .document = j->policy,
        .syntax = j->syntax,
        .publication = 1,
        .fonts = j->fonts,
        .hyphenation = j->hyphenation,
        .projection = litryn_publication_projection_limits(),
        .storage_bytes = LITRYN_PUBLICATION_STORAGE_BYTES,
#if LITRYN_NATIVE_RASTER
        .resources = j->resource_count ? j->resources : NULL,
#endif
        .resource_count = j->resource_count,
        .stores = {.user = j, .acquire = job_stores, .reuse = true},
        .libraries = j->libraries,
        .minimum = minimum.result ? &minimum : NULL};
    const litryn_result r = litryn_publication_compile(j->allocator, &q, &j->compiled, &j->report);
    litryn_publishing_report_destroy(&minimum); /* NULL once the composition took it. */
    return r;
}

static int compose(job *j)
{
    j->policy = litryn_preview_policy(j->source, j->authored);
    j->policy.baseline.font_family = LITRYN_PUBLICATION_BASELINE_FAMILY;
    j->policy.baseline.font_family_length = strlen(LITRYN_PUBLICATION_BASELINE_FAMILY);
    j->policy.baseline.code_family = j->fonts ? LITRYN_PUBLICATION_CODE_FAMILY : NULL;
    j->policy.baseline.date = j->date;
    litryn_result r = compile_route(j);
    /* A file only Lua in text names is found missing once that Lua has run (LANGUAGE §9): each
     * round reads those the composed graph lists, or the one that stopped it, each tried once,
     * so the files its pictures name bound the rounds. What the graph lists and cannot be read
     * stands in; the one that stopped it is refused there. */
    litryn_vector tried;
    if (litryn_vector_init(&tried, j->allocator, sizeof(const char *), _Alignof(const char *)) !=
        LITRYN_OK)
    {
        return EXIT_OPERATIONAL;
    }
    while (!j->from_project)
    {
        litryn_publishing_view view = {0};
        const litryn_publishing_dependency *stopped =
            r != LITRYN_OK && j->report.stage == LITRYN_PUBLICATION_COMPILE_GRAPH &&
                    j->report.graph == LITRYN_PUBLISHING_DEPENDENCY && j->report.dependency.asset
                ? &j->report.dependency
                : NULL;
        if (stopped)
        {
            view = (litryn_publishing_view){.missing = stopped, .missing_count = 1};
        }
        else if (r != LITRYN_OK || !j->compiled.graph ||
                 litryn_publishing_get(j->compiled.graph, &view) != LITRYN_OK)
        {
            break;
        }
        const size_t before = litryn_library_bank_asset_count(j->libraries);
        bool more = false;
        int supplied = supply_missing(j, &view, !stopped, j->report.origin, &tried, &more);
#if LITRYN_NATIVE_RASTER
        for (size_t i = before;
             supplied == EXIT_DONE && i < litryn_library_bank_asset_count(j->libraries); ++i)
        {
            supplied = resource_asset(j, litryn_library_bank_asset_at(j->libraries, i));
        }
#else
        (void)before;
#endif
        if (supplied != EXIT_DONE)
        {
            litryn_vector_destroy(&tried);
            return supplied;
        }
        if (!more)
        {
            break;
        }
        litryn_publication_compiled_destroy(&j->compiled);
        j->compiled = (litryn_publication_compiled){0};
        litryn_publication_compile_report_release(&j->report);
        r = compile_route(j);
    }
    litryn_vector_destroy(&tried);
    if (r != LITRYN_OK)
    {
        return route_refusal(j, r);
    }
    /* A frame grown past its page's bleed is known once its text is measured: the published
     * graph says it, where the declared graph (said above) held a provisional box. */
    litryn_publishing_view view;
    if (j->compiled.graph && litryn_publishing_get(j->compiled.graph, &view) == LITRYN_OK)
    {
        for (size_t i = 0; i < view.warning_count; ++i)
        {
            if (view.warnings[i].kind == LITRYN_PUBLISHING_WARNING_FRAME_GROWN)
            {
                report_in(j, view.warnings[i].origin, "warning: %s",
                          litryn_publishing_warning_message(view.warnings[i].kind));
            }
        }
    }
    return EXIT_DONE;
}

/* What PDF/X-4 cannot take (litryn_native_scene_pdfx), each located where it has a place, and
 * what it writes with a warning, which never blocks. */
static int pdfx_check(job *j, const litryn_native_scene *scene)
{
    /* Counted first, then each one read: every problem and warning, however many. */
    size_t count = 0;
    size_t warned = 0;
    if (litryn_native_scene_pdfx(scene, j->compiled.graph, j->allocator, NULL, 0, &count, NULL, 0,
                                 &warned) != LITRYN_OK)
    {
        return EXIT_OPERATIONAL;
    }
    litryn_native_output_problem *problems = NULL;
    litryn_native_pdfx_warning *warnings = NULL;
    const size_t asked = count;
    const size_t warnings_asked = warned;
    litryn_result r = LITRYN_OK;
    if (asked)
    {
        r = asked > SIZE_MAX / sizeof(*problems)
                ? LITRYN_ERROR_OVERFLOW
                : litryn_allocate(j->allocator, asked * sizeof(*problems),
                                  _Alignof(litryn_native_output_problem), (void **)&problems);
    }
    if (r == LITRYN_OK && warnings_asked)
    {
        r = warnings_asked > SIZE_MAX / sizeof(*warnings)
                ? LITRYN_ERROR_OVERFLOW
                : litryn_allocate(j->allocator, warnings_asked * sizeof(*warnings),
                                  _Alignof(litryn_native_pdfx_warning), (void **)&warnings);
    }
    if (r == LITRYN_OK && (asked || warnings_asked))
    {
        r = litryn_native_scene_pdfx(scene, j->compiled.graph, j->allocator, problems, asked,
                                     &count, warnings, warnings_asked, &warned);
    }
    if (r != LITRYN_OK)
    {
        count = warned = 0;
    }
    for (size_t i = 0; i < count && i < asked; ++i)
    {
        report_in(j, problems[i].origin, "%s", litryn_publishing_hint_message(problems[i].hint));
    }
    for (size_t i = 0; i < warned && i < warnings_asked; ++i)
    {
        const uint32_t version = warnings[i].version;
        report_in(j, warnings[i].warning.origin, "warning: %s (ICC version %u.%u)",
                  litryn_publishing_warning_message(warnings[i].warning.kind),
                  (unsigned)(version >> 24), (unsigned)(version >> 20 & 0xFu));
    }
    if (problems)
    {
        litryn_deallocate(j->allocator, problems, asked * sizeof(*problems),
                          _Alignof(litryn_native_output_problem));
    }
    if (warnings)
    {
        litryn_deallocate(j->allocator, warnings, warnings_asked * sizeof(*warnings),
                          _Alignof(litryn_native_pdfx_warning));
    }
    if (r != LITRYN_OK)
    {
        return operational(j, "checking PDF/X-4", r);
    }
    j->output_refused |= count != 0;
    return count ? EXIT_BLOCKED : EXIT_DONE;
}

/* A PDF or SVG refuses each drawn face whose licence keeps its outlines out of output (LANGUAGE
 * "Fonts"), at its \\font, unless --embedding-licensed names its file; a digest naming no
 * restricted face the document declares is a warning. */
static int embedding_check(job *j, const litryn_native_scene *scene)
{
    size_t count = 0;
    if (j->o.licensed_count && !j->licensed)
    {
        if (litryn_allocate(j->allocator, 32 * j->o.licensed_count, 1, (void **)&j->licensed) !=
            LITRYN_OK)
        {
            return operational(j, "the embedding licences", LITRYN_ERROR_OUT_OF_MEMORY);
        }
        size_t at = 0;
        for (int i = 0; i + 1 < j->o.argc; ++i)
        {
            if (!strcmp(j->o.argv[i], "--embedding-licensed") &&
                hex_digest(j->o.argv[i + 1], j->licensed + 32 * at))
            {
                ++at;
                ++i;
            }
        }
    }
    litryn_publishing_view view = {0};
    if (j->o.licensed_count && litryn_publishing_get(j->compiled.graph, &view) == LITRYN_OK)
    {
        for (size_t k = 0; k < j->o.licensed_count; ++k)
        {
            bool restricted = false;
            for (size_t i = 0; i < view.font_count && !restricted; ++i)
            {
                restricted = view.fonts[i].embedding == LITRYN_FONT_EMBEDDING_RESTRICTED &&
                             !memcmp(view.fonts[i].digest, j->licensed + 32 * k, 32);
            }
            if (!restricted)
            {
                char hex[65];
                for (size_t b = 0; b < 32; ++b)
                {
                    (void)snprintf(hex + 2 * b, 3, "%02x", j->licensed[32 * k + b]);
                }
                report_at(j, NO_OFFSET,
                          "warning: --embedding-licensed %s names no font file this document "
                          "declares whose licence forbids embedding",
                          hex);
            }
        }
    }
    /* Counted first, then each one read: every face refused, however many. */
    const size_t licensed = j->licensed ? j->o.licensed_count : 0;
    if (litryn_native_scene_embedding(scene, j->compiled.graph, j->allocator, j->licensed, licensed,
                                      NULL, 0, &count) != LITRYN_OK)
    {
        return EXIT_OPERATIONAL;
    }
    const size_t asked = count;
    litryn_native_output_problem *problems = NULL;
    litryn_result r = LITRYN_OK;
    if (asked)
    {
        r = asked > SIZE_MAX / sizeof(*problems)
                ? LITRYN_ERROR_OVERFLOW
                : litryn_allocate(j->allocator, asked * sizeof(*problems),
                                  _Alignof(litryn_native_output_problem), (void **)&problems);
        r = r == LITRYN_OK
                ? litryn_native_scene_embedding(scene, j->compiled.graph, j->allocator, j->licensed,
                                                licensed, problems, asked, &count)
                : r;
    }
    for (size_t i = 0; r == LITRYN_OK && i < count && i < asked; ++i)
    {
        report_in(j, problems[i].origin, "%s", litryn_publishing_hint_message(problems[i].hint));
    }
    if (problems)
    {
        litryn_deallocate(j->allocator, problems, asked * sizeof(*problems),
                          _Alignof(litryn_native_output_problem));
    }
    if (r != LITRYN_OK)
    {
        return operational(j, "checking embedding licences", r);
    }
    j->output_refused |= count != 0;
    return count ? EXIT_BLOCKED : EXIT_DONE;
}

/* When a PDF/X-4 file is made: SOURCE_DATE_EPOCH when set (reproducible builds), otherwise now. */
static bool pdfx_time(int64_t *out)
{
    const char *epoch = getenv("SOURCE_DATE_EPOCH");
    if (!epoch)
    {
        const time_t now = time(NULL);
        *out = now < 0 ? 0 : (int64_t)now;
        return now != (time_t)-1;
    }
    char *end = NULL;
    errno = 0;
    const long long seconds = strtoll(epoch, &end, 10);
    *out = seconds;
    return *epoch >= '0' && *epoch <= '9' && !*end && !errno && seconds <= 253402300799LL;
}

/* The date \\today prints where the document writes no `date:` (LANGUAGE "\\today"): --date,
 * else SOURCE_DATE_EPOCH's day in UTC (reproducible builds), else today where this runs; zero for
 * a --date or SOURCE_DATE_EPOCH that names no day. */
static uint32_t given_date(const char *written)
{
    if (written)
    {
        return litryn_date_read(written, strlen(written));
    }
    int64_t seconds = 0;
    if (getenv("SOURCE_DATE_EPOCH"))
    {
        return pdfx_time(&seconds) ? litryn_date_of_epoch(seconds) : 0;
    }
    return litryn_platform_today();
}

/* "header" or "footer" for the text of a page's header or footer, whose story ids end in the
 * frame `@headerN` or `@footerN` that sets it; NULL for any other. */
static const char *margin_story(const char *id)
{
    const char *last = strrchr(id, '/');
    last = last ? last + 1 : id;
    return strncmp(last, "@header", 7) == 0   ? "header"
           : strncmp(last, "@footer", 7) == 0 ? "footer"
                                              : NULL;
}

static int check(job *j)
{
    const litryn_native_scene *scene = litryn_native_publication_scene(j->compiled.publication);
    const litryn_result r =
        litryn_publication_proof(scene, j->source, j->authored, j->compiled.graph, j->allocator,
                                 false, SIZE_MAX, 0, NULL, false, false, &j->preflight, NULL);
    if (r != LITRYN_OK)
    {
        return operational(j, "preflight", r);
    }
    j->preflighted = true;
    litryn_publishing_view view;
    if (litryn_publishing_get(j->compiled.graph, &view) != LITRYN_OK)
    {
        return EXIT_OPERATIONAL;
    }
    int status = EXIT_DONE;
    if (j->preflight.blocked)
    {
        status = EXIT_BLOCKED;
    }
    for (size_t i = 0; i < j->preflight.stories; ++i)
    {
        const unsigned f = j->preflight.flags[i] & ~(unsigned)LITRYN_NATIVE_PROOF_SEMANTIC;
        const char *margin = margin_story(view.stories[i].id);
        if (f && margin)
        {
            report_in(j, view.stories[i].whole,
                      "this %s blocks output: taller than its page's margin; shorten it, or "
                      "enlarge the margin",
                      margin);
        }
        else if (f)
        {
            report_in(j, view.stories[i].whole, "story %s blocks output:%s%s%s", view.stories[i].id,
                      f & LITRYN_NATIVE_PROOF_OVERSET ? " overset" : "",
                      f & LITRYN_NATIVE_PROOF_UNPLACED ? " unplaced" : "",
                      f & LITRYN_NATIVE_PROOF_OVERFULL ? " overfull" : "");
        }
    }
    const litryn_semantic_index *semantics = litryn_publication_semantics(&j->compiled);
    litryn_semantic_cursor figures =
        litryn_semantic_from(semantics, 0, 1u << LITRYN_SEMANTIC_FIGURE);
    const litryn_semantic_entry *figure;
    while (semantics->pictureless && (figure = litryn_semantic_next(&figures)) != NULL)
    {
        if (figure->generated && figure->pictureless)
        {
            report_in(j, litryn_semantic_origin(semantics, figure), "warning: %s",
                      litryn_publishing_warning_message(LITRYN_PUBLISHING_WARNING_NO_PICTURE));
        }
    }
    const size_t issues = litryn_semantic_issue_count(semantics);
    for (size_t i = 0; i < issues; ++i)
    {
        const litryn_semantic_issue issue = litryn_semantic_issue_at(semantics, i);
        /* The catalogue's text, then the id it is about. A call to no command is a language
         * problem, which refuses output as syntax does; the rest block it (EXIT_BLOCKED). */
        j->problems += issue.kind == LITRYN_SEMANTIC_UNKNOWN_COMMAND;
        j->meaning += issue.kind != LITRYN_SEMANTIC_UNKNOWN_COMMAND;
        report_in(j, issue.origin, "%s%s", problem_said(j), issue_said(j, &issue));
    }
    /* `hyphenate` on where the text's language has no patterns: that text is not hyphenated,
     * which a warning says at each first such run (LANGUAGE §6, "Hyphenation"; never blocks). */
    const litryn_text_layout_report *laid = &j->report.produced.total.layout;
    for (size_t i = 0; i < laid->unpatterned_origin_count; ++i)
    {
        report_in(j, laid->unpatterned_origins[i], "warning: %s",
                  litryn_publishing_warning_message(LITRYN_PUBLISHING_WARNING_NO_PATTERNS));
    }
    if (laid->unpatterned_runs > laid->unpatterned_origin_count)
    {
        report_at(j, NO_OFFSET,
                  "warning: %zu more runs of text are in a language with no "
                  "hyphenation patterns",
                  laid->unpatterned_runs - laid->unpatterned_origin_count);
    }
    /* Text whose script's word list could not be had: it breaks only at its spaces. */
    for (size_t i = 0; i < laid->undivided_origin_count; ++i)
    {
        report_in(j, laid->undivided_origins[i], "warning: %s",
                  litryn_publishing_warning_message(LITRYN_PUBLISHING_WARNING_UNDIVIDED));
    }
    /* Han text set in the default region's face for want of a language naming one. */
    for (size_t i = 0; i < laid->regional_origin_count; ++i)
    {
        report_in(j, laid->regional_origins[i], "warning: %s",
                  litryn_publishing_warning_message(LITRYN_PUBLISHING_WARNING_REGION_DEFAULT));
    }
    if (laid->regional_runs > laid->regional_origin_count)
    {
        report_at(j, NO_OFFSET,
                  "warning: %zu more runs of Han text have a language naming no region",
                  laid->regional_runs - laid->regional_origin_count);
    }
    /* Text whose language's pack is in the release but could not be read: set unhyphenated. */
    for (size_t i = 0; i < laid->unloaded_origin_count; ++i)
    {
        report_in(
            j, laid->unloaded_origins[i], "warning: %s",
            litryn_publishing_warning_message(LITRYN_PUBLISHING_WARNING_PATTERNS_UNAVAILABLE));
    }
    if (laid->unloaded_runs > laid->unloaded_origin_count)
    {
        report_at(j, NO_OFFSET,
                  "warning: %zu more runs of text have hyphenation patterns that could not be "
                  "loaded",
                  laid->unloaded_runs - laid->unloaded_origin_count);
    }
    if (laid->unsettled_alignment.length)
    {
        report_in(j, laid->unsettled_alignment, "warning: %s",
                  litryn_publishing_warning_message(LITRYN_PUBLISHING_WARNING_ALIGNMENT_UNSETTLED));
    }
    /* Paragraphs set with lines beyond their tolerance (PARAGRAPH_OPTIMIZATION "Tolerance
     * passes"), at each first such line: never blocks. */
    for (size_t i = 0; i < laid->tolerance_origin_count; ++i)
    {
        report_in(j, laid->tolerance_origins[i], "warning: %s",
                  litryn_publishing_warning_message(LITRYN_PUBLISHING_WARNING_TOLERANCE));
    }
    if (laid->tolerance_paragraphs > laid->tolerance_origin_count)
    {
        report_at(j, NO_OFFSET, "warning: %zu more paragraphs set lines beyond their tolerance",
                  laid->tolerance_paragraphs - laid->tolerance_origin_count);
    }
    /* Objects in text whose wraps did not settle (LANGUAGE "Text wrap"): the last composition is
     * written. */
    if (j->report.wraps_unsettled)
    {
        report_in(j, j->report.unsettled, "warning: %s",
                  litryn_publishing_warning_message(LITRYN_PUBLISHING_WARNING_WRAP_UNSETTLED));
    }
    /* A picture placed past what its pixels print sharply (LANGUAGE §12): never blocks. */
    size_t low = 0;
    if (litryn_publication_resolution_warnings(scene, j->compiled.graph, j->allocator, NULL, NULL,
                                               NULL, 0, &low) != LITRYN_OK)
    {
        return EXIT_OPERATIONAL;
    }
    if (low)
    {
        const size_t n = low;
        litryn_publishing_warning *warnings = NULL;
        uint32_t *ppi = NULL;
        const char **paths = NULL;
        if (n > SIZE_MAX / sizeof(*warnings) ||
            litryn_allocate(j->allocator, n * sizeof(*warnings),
                            _Alignof(litryn_publishing_warning), (void **)&warnings) != LITRYN_OK ||
            litryn_allocate(j->allocator, n * sizeof(*ppi), _Alignof(uint32_t), (void **)&ppi) !=
                LITRYN_OK ||
            litryn_allocate(j->allocator, n * sizeof(*paths), _Alignof(const char *),
                            (void **)&paths) != LITRYN_OK ||
            litryn_publication_resolution_warnings(scene, j->compiled.graph, j->allocator, warnings,
                                                   ppi, paths, n, &low) != LITRYN_OK)
        {
            status = EXIT_OPERATIONAL;
            low = 0;
        }
        for (size_t i = 0; i < low && i < n; ++i)
        {
            const char *message = litryn_publishing_warning_message(warnings[i].kind);
            if (warnings[i].origin.length)
            {
                report_in(j, warnings[i].origin, "warning: %s (%s, %u ppi)", message, paths[i],
                          (unsigned)ppi[i]);
            }
            else
            {
                report_at(j, NO_OFFSET, "warning: %s (a figure's %s, %u ppi)", message, paths[i],
                          (unsigned)ppi[i]);
            }
        }
        litryn_deallocate(j->allocator, warnings, warnings ? n * sizeof(*warnings) : 0,
                          _Alignof(litryn_publishing_warning));
        litryn_deallocate(j->allocator, ppi, ppi ? n * sizeof(*ppi) : 0, _Alignof(uint32_t));
        litryn_deallocate(j->allocator, paths, paths ? n * sizeof(*paths) : 0,
                          _Alignof(const char *));
    }
    if (j->o.format == FORMAT_PDF || j->o.format == FORMAT_SVG)
    {
        const int refused = embedding_check(j, scene);
        status = status == EXIT_DONE ? refused : status;
    }
    if (j->o.pdf_standard)
    {
        const int refused = pdfx_check(j, scene);
        status = status == EXIT_DONE ? refused : status;
    }
    if (j->report.continuing && j->report.flow.outcome == LITRYN_NATIVE_FLOW_LIMIT)
    {
        report_at(
            j, NO_OFFSET,
            "the flow reached the most pages a page number can count with text still overset");
        status = EXIT_WORK;
    }
    return status;
}

/* INPUT's file name without its `.litryn` or `.litryn-project`, in `out`. */
static void input_title(const char *input, char out[256])
{
    const char *slash = litryn_platform_last_separator(input);
    const char *base = slash ? slash + 1 : input;
    size_t keep = strlen(base);
    keep -= has_extension(base, ".litryn")           ? strlen(".litryn")
            : has_extension(base, ".litryn-project") ? strlen(".litryn-project")
                                                     : 0;
    keep = keep < 255 ? keep : 255;
    memcpy(out, base, keep);
    out[keep] = '\0';
}

/* The HTML's files in the folder OUTPUT, made when it is not there: its pictures and faces (each in
 * its folder, made when first written into), its style sheet, then its document, each written
 * whole beside its name and renamed over it, so the document is never one whose files are not yet
 * there. */
static bool write_html_folder(job *j, const litryn_native_html *html)
{
    const litryn_native_html_file *files = html->files.data;
    litryn_vector path = {0};
    bool ok = litryn_vector_init(&path, j->allocator, 1, 1) == LITRYN_OK &&
              litryn_platform_make_directory(j->o.output);
    const char *folder = NULL;
    size_t folder_length = 0;
    for (size_t k = 0; ok && k < html->files.length; ++k)
    {
        /* Pictures and faces first (from the third file), the document (the first) last. */
        const size_t i = k + 2 < html->files.length ? k + 2 : html->files.length - 1 - k;
        const char *name = i ? files[i].path : "index.html";
        const char *slash = strchr(name, '/');
        path.length = 0;
        ok = litryn_vector_append(&path, j->o.output, strlen(j->o.output)) == LITRYN_OK &&
             litryn_vector_append(&path, "/", 1) == LITRYN_OK;
        if (ok && slash &&
            (!folder || folder_length != (size_t)(slash - name) ||
             memcmp(folder, name, folder_length)))
        {
            folder = name;
            folder_length = (size_t)(slash - name);
            ok = litryn_vector_append(&path, name, folder_length) == LITRYN_OK &&
                 litryn_vector_append(&path, "", 1) == LITRYN_OK &&
                 litryn_platform_make_directory(path.data);
            path.length -= folder_length + 1;
        }
        ok = ok && litryn_vector_append(&path, name, strlen(name) + 1) == LITRYN_OK &&
             litryn_host_publish(path.data, &j->input_stat, &files[i].bytes);
    }
    litryn_vector_destroy(&path);
    return ok;
}

/* The reflowable output (OUTPUT "HTML and EPUB"): a folder of HTML, or an EPUB 3 book. */
static int write_reflowable(job *j, bool problems)
{
    const litryn_native_scene *scene = litryn_native_publication_scene(j->compiled.publication);
    int64_t time = 0;
    if (j->o.format == FORMAT_EPUB && !pdfx_time(&time))
    {
        report_at(j, NO_OFFSET, "SOURCE_DATE_EPOCH is not a whole number of seconds up to 9999");
        return EXIT_USAGE;
    }
    char title[256];
    input_title(j->o.input, title);
    litryn_native_html html = {0};
    litryn_native_preflight checked = {0};
    litryn_result r =
        litryn_publication_reflowable(scene, j->source, j->authored, j->compiled.graph,
                                      j->allocator, problems, title, SIZE_MAX, &checked, &html);
    litryn_native_preflight_release(&checked);
    litryn_vector bytes = {0};
    if (r == LITRYN_OK && j->o.format == FORMAT_EPUB)
    {
        r = litryn_vector_init(&bytes, j->allocator, 1, 1);
        r = r == LITRYN_OK ? litryn_native_html_epub(&html, time, SIZE_MAX, &bytes) : r;
    }
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&bytes);
        litryn_native_html_release(&html);
        return operational(j, "output", r);
    }
    const litryn_native_html_file *files = html.files.data;
    const litryn_vector *digested = j->o.format == FORMAT_EPUB ? &bytes : &files[0].bytes;
    int status = EXIT_DONE;
    bool ok =
        litryn_resource_digest(digested->data, digested->length, j->output_digest) == LITRYN_OK;
    if (ok && j->o.format == FORMAT_EPUB)
    {
        ok = strcmp(j->o.output, "-")
                 ? litryn_host_publish(j->o.output, &j->input_stat, &bytes)
                 : fwrite(bytes.data, 1, bytes.length, stdout) == bytes.length &&
                       fflush(stdout) == 0;
    }
    else if (ok)
    {
        ok = write_html_folder(j, &html);
    }
    if (!ok)
    {
        report_at(j, NO_OFFSET, "cannot write %s: %s", j->o.output, strerror(errno));
        status = EXIT_OPERATIONAL;
    }
    else
    {
        j->wrote = true;
        j->output_bytes = j->o.format == FORMAT_EPUB ? bytes.length : html.bytes;
        if (html.pictures_as_text)
        {
            report_at(j, NO_OFFSET,
                      "warning: %zu figure%s whose picture is no image file %s written as %s "
                      "alternative text",
                      html.pictures_as_text, html.pictures_as_text == 1 ? "" : "s",
                      html.pictures_as_text == 1 ? "is" : "are",
                      html.pictures_as_text == 1 ? "its" : "their");
        }
    }
    litryn_vector_destroy(&bytes);
    litryn_native_html_release(&html);
    return status;
}

/* Writes the output; with `problems`, a document with problems as it composes. */
static int write_output(job *j, bool problems)
{
    /* Facts report zero pages truthfully; a paged format has nothing to hold. */
    if (j->o.format != FORMAT_FACTS && !j->preflight.pages)
    {
        report_at(j, NO_OFFSET,
                  "no pages: this document places nothing, so there is no %s to write; declare a "
                  "\\page or a \\paginate",
                  format_names[j->o.format]);
        return EXIT_NO_PAGES;
    }
    if (j->o.format == FORMAT_SVG && j->preflight.pages != 1)
    {
        report_at(j, NO_OFFSET,
                  "svg output holds one page and this document has %zu; use --format pdf",
                  j->preflight.pages);
        return EXIT_USAGE;
    }
    if (j->o.format == FORMAT_HTML || j->o.format == FORMAT_EPUB)
    {
        return write_reflowable(j, problems);
    }
    const litryn_native_scene *scene = litryn_native_publication_scene(j->compiled.publication);
    litryn_vector bytes = {0};
    litryn_native_preflight checked = {0};
    litryn_publication_output form = {.x4 = j->o.pdf_standard,
                                      .licensed = j->licensed,
                                      .licensed_count = j->licensed ? j->o.licensed_count : 0};
    if (j->o.pdf_standard && !pdfx_time(&form.time))
    {
        report_at(j, NO_OFFSET, "SOURCE_DATE_EPOCH is not a whole number of seconds up to 9999");
        return EXIT_USAGE;
    }
    const litryn_result r =
        j->o.format == FORMAT_FACTS
            ? litryn_native_scene_facts(scene, j->source, j->authored, j->compiled.graph,
                                        j->allocator, SIZE_MAX, &bytes)
            : litryn_publication_proof(scene, j->source, j->authored, j->compiled.graph,
                                       j->allocator, j->o.format == FORMAT_PDF,
                                       j->o.format == FORMAT_PDF ? SIZE_MAX : 0, SIZE_MAX, &form,
                                       j->o.pdf_uncompressed, problems, &checked, &bytes);
    litryn_native_preflight_release(&checked);
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&bytes);
        return operational(j, "output", r);
    }
    int status = EXIT_DONE;
    if (litryn_resource_digest(bytes.data, bytes.length, j->output_digest) != LITRYN_OK ||
        !(strcmp(j->o.output, "-")
              ? litryn_host_publish(j->o.output, &j->input_stat, &bytes)
              : fwrite(bytes.data, 1, bytes.length, stdout) == bytes.length && fflush(stdout) == 0))
    {
        report_at(j, NO_OFFSET, "cannot write %s: %s", j->o.output, strerror(errno));
        status = EXIT_OPERATIONAL;
    }
    else
    {
        j->wrote = true;
        j->output_bytes = bytes.length;
    }
    litryn_vector_destroy(&bytes);
    return status;
}

static void hex(const unsigned char digest[32], char out[65])
{
    for (size_t i = 0; i < 32; ++i)
    {
        (void)snprintf(out + 2 * i, 3, "%02x", digest[i]);
    }
}

static const char providers_identity[] =
    "raster=" PROVIDER_FLAG(LITRYN_NATIVE_RASTER) ",liang=" PROVIDER_FLAG(
        LITRYN_TEXT_LIANG) ",optimizer=" PROVIDER_FLAG(LITRYN_TEXT_OPTIMIZER);

/* Hash of a host-assembled text: one digest per identity, never a reported fragment. */
static bool identity_digest(job *j, litryn_vector *text, char out[65])
{
    unsigned char digest[32];
    const bool ok = litryn_resource_digest(text->data, text->length, digest) == LITRYN_OK;
    litryn_vector_destroy(text);
    if (ok)
    {
        hex(digest, out);
    }
    (void)j;
    return ok;
}

/* Fonts as loaded, declared image digests in digest order of arrival, and the providers
 * this build selected. Hyphenation data is pinned through the build's input digest. */
static bool resources_digest(job *j)
{
    litryn_vector text = {0};
    bool ok = litryn_vector_init(&text, j->allocator, 1, 1) == LITRYN_OK;
    for (size_t i = 0; ok && i < j->font_digest_count; ++i)
    {
        ok = litryn_vector_append(&text, j->font_digests[i], 32) == LITRYN_OK;
    }
#if LITRYN_NATIVE_RASTER
    for (size_t i = 0; ok && i < j->resource_count; ++i)
    {
        ok = litryn_vector_append(&text, litryn_raster_image_view(j->resources[i]).digest, 32) ==
             LITRYN_OK;
    }
#endif
    ok = ok &&
         litryn_vector_append(&text, providers_identity, sizeof(providers_identity)) == LITRYN_OK;
    if (!ok)
    {
        litryn_vector_destroy(&text);
        return false;
    }
    return identity_digest(j, &text, j->resources_identity);
}

static bool build_digest(job *j)
{
    static const char inputs[] = LITRYN_BUILD_INPUTS;
#ifdef __VERSION__
    static const char compiler[] = __VERSION__;
#else
    static const char compiler[] = "unknown";
#endif
    litryn_vector text = {0};
    const bool ok = litryn_vector_init(&text, j->allocator, 1, 1) == LITRYN_OK &&
                    litryn_vector_append(&text, inputs, sizeof(inputs)) == LITRYN_OK &&
                    litryn_vector_append(&text, compiler, sizeof(compiler)) == LITRYN_OK;
    if (!ok)
    {
        litryn_vector_destroy(&text);
        return false;
    }
    return identity_digest(j, &text, j->build_identity);
}

/* A chosen release (LANGUAGE §7): the default family and maths face it composes with are its
 * own bytes, so the same source and release give the same pages on every machine. A document's
 * declared faces are its own resources, never the release's. */
static int release_gate(job *j)
{
    const litryn_release *release = litryn_release_named(j->o.release);
    if (!release || !j->fonts_hashed)
    {
        return EXIT_DONE;
    }
    char digest[65];
    for (size_t i = 0; j->default_family && i < 4; ++i)
    {
        hex(j->font_digests[i], digest);
        if (strcmp(digest, release->family[i].sha256))
        {
            report_at(j, NO_OFFSET,
                      "%s differs from release %s's: sha256 %s, the release's %s; pass its file "
                      "or choose the release these bytes belong to",
                      release->family[i].name, release->name, digest, release->family[i].sha256);
            return EXIT_DEPENDENCY;
        }
    }
    if (j->math_digest != SIZE_MAX)
    {
        hex(j->font_digests[j->math_digest], digest);
        if (strcmp(digest, release->math.sha256))
        {
            report_at(j, NO_OFFSET,
                      "the maths face %s differs from release %s's: sha256 %s, the release's %s",
                      j->math_from, release->name, digest, release->math.sha256);
            return EXIT_DEPENDENCY;
        }
    }
    return EXIT_DONE;
}

/* An unsupported language refuses before any layout; the bytes stay exactly as they
 * are and nothing is rewritten. */
static int language_gate(job *j)
{
    if (!j->o.expect_language)
    {
        return EXIT_DONE;
    }
    const unsigned stated = (unsigned)strtoul(j->o.expect_language, NULL, 10);
    if (stated >= LITRYN_LANGUAGE_MINIMUM && stated <= LITRYN_LANGUAGE_VERSION)
    {
        return EXIT_DONE;
    }
    report_at(j, NO_OFFSET,
              "source language version %u is not supported by this build (it reads %u to %u); "
              "%s is unchanged and readable as text, and nothing was migrated",
              stated, LITRYN_LANGUAGE_MINIMUM, LITRYN_LANGUAGE_VERSION, j->o.input);
    return EXIT_LANGUAGE;
}

/* Layout, resources and build: a warning unless exact proof reproduction was asked. */
static int identity_gate(job *j)
{
    if (!resources_digest(j) || !build_digest(j))
    {
        return operational(j, "identity", LITRYN_ERROR_OUT_OF_MEMORY);
    }
    const litryn_compatibility_identity current = {LITRYN_LANGUAGE_VERSION, LITRYN_LAYOUT_PROFILE,
                                                   j->resources_identity, j->build_identity};
    const litryn_compatibility_identity stated = {
        j->o.expect_language ? (unsigned)strtoul(j->o.expect_language, NULL, 10) : 0,
        j->o.expect_layout, j->o.expect_resources, j->o.expect_build};
    j->compatibility =
        litryn_compatibility_check(&current, &stated, LITRYN_LANGUAGE_MINIMUM, j->o.require_exact);
    j->compatibility_checked = true;
    static const char *const names[] = {"layout profile", "pinned resources", "build"};
    const litryn_compatibility_state states[] = {
        j->compatibility.layout, j->compatibility.resources, j->compatibility.build};
    const char *const had[] = {j->o.expect_layout, j->o.expect_resources, j->o.expect_build};
    const char *const now[] = {current.layout, current.resources, current.build};
    for (size_t i = 0; i < 3; ++i)
    {
        if (states[i] == LITRYN_COMPATIBILITY_MISMATCH)
        {
            report_at(j, NO_OFFSET, "%s: %s differs: stated %s, this run %s%s",
                      j->o.require_exact ? "refused" : "warning", names[i], had[i], now[i],
                      j->o.require_exact ? "; exact proof reproduction was required"
                                         : "; the source is accepted but output may differ");
        }
    }
    return j->compatibility.refused ? EXIT_DEPENDENCY : EXIT_DONE;
}

/* What composition recorded, and which records supplied each story's values. */
static const char *explanation_kind(const litryn_native_explanation *e)
{
    static const char *const keeps[] = {"", "keep-with-next", "orphans", "widows", "keep-together"};
    static const char *const transitions[] = {"",          "next-column",    "next-frame",
                                              "next-page", "next-left-page", "next-right-page"};
    static const char *const oversets[] = {"region-ran-out", "line-taller-than-region",
                                           "flow-limit"};
    return e->kind == LITRYN_NATIVE_EXPLAIN_KEEP           ? keeps[e->reason]
           : e->kind == LITRYN_NATIVE_EXPLAIN_BREAK_BEFORE ? transitions[e->reason]
           : e->kind == LITRYN_NATIVE_EXPLAIN_OVERSET      ? oversets[e->reason]
                                                           : "region-full";
}

static int explain(job *j)
{
    const litryn_native_scene *scene = litryn_native_publication_scene(j->compiled.publication);
    litryn_result r =
        litryn_vector_init(&j->explanations, j->allocator, sizeof(litryn_native_explanation),
                           _Alignof(litryn_native_explanation));
    if (r == LITRYN_OK)
    {
        r = litryn_native_scene_explain(scene, j->source, j->authored, j->compiled.graph,
                                        (unsigned)j->report.flow.outcome, j->report.flow.failed,
                                        &j->explanations);
    }
    if (r != LITRYN_OK)
    {
        return operational(j, "explanation", r);
    }
    if (j->o.json)
    {
        return EXIT_DONE;
    }
    litryn_publishing_view view;
    if (litryn_publishing_get(j->compiled.graph, &view) != LITRYN_OK)
    {
        return EXIT_OPERATIONAL;
    }
    const litryn_native_explanation *list = j->explanations.data;
    for (size_t i = 0; i < j->explanations.length; ++i)
    {
        const litryn_native_explanation *e = &list[i];
        size_t line;
        size_t column;
        locate(j, e->source, &line, &column);
        printf("%s:%zu:%zu: story %s", j->o.input, line, column, view.stories[e->story].id);
        if (e->page != SIZE_MAX)
        {
            printf(" page %zu", e->page + 1);
        }
        switch (e->kind)
        {
            case LITRYN_NATIVE_EXPLAIN_KEEP:
                printf(": moved by %s", explanation_kind(e));
                if (e->minimum)
                {
                    printf(" (at least %u lines)", e->minimum);
                }
                break;
            case LITRYN_NATIVE_EXPLAIN_BREAK_BEFORE:
                printf(": break-before %s", explanation_kind(e));
                break;
            case LITRYN_NATIVE_EXPLAIN_REGION_FULL:
                printf(": the previous region had no room for this line");
                break;
            default:
                printf(": overset, %s", explanation_kind(e));
                break;
        }
        if (e->cause_length)
        {
            locate(j, e->cause_source, &line, &column);
            printf(", constrained by the paragraph at %zu:%zu", line, column);
        }
        putchar('\n');
    }
    /* Composition suppliers by scope: each story, then each declared paragraph style. */
    static const char *const scopes[LITRYN_COMPOSITION_SCOPE_COUNT] = {
        [LITRYN_COMPOSITION_ENGINE_SCOPE] = "engine",
        [LITRYN_COMPOSITION_DOCUMENT_SCOPE] = "document",
        [LITRYN_COMPOSITION_PARAGRAPH_SCOPE] = "named style",
        [LITRYN_COMPOSITION_LOCAL_SCOPE] = "local",
        [LITRYN_COMPOSITION_ENCLOSING_SCOPE] = "enclosing scope"};
    for (size_t s = 0; s < view.story_count + view.style_count; ++s)
    {
        const bool story = s < view.story_count;
        if (story && view.stories[s].instance)
        {
            continue;
        }
        const char *named = story ? NULL : view.styles[s - view.story_count].id;
        litryn_flow_budget budget = {.max_visits = 100000, .max_bytes = 1000000};
        litryn_composition_resolution resolved;
        litryn_composition_chain chain;
        r = litryn_composition_resolve_chain(
            j->allocator, j->source, view.source_id, j->authored, &budget, j->compiled.graph,
            story ? s : 0, NULL, 0, named, litryn_authored_handle_null(), NULL, &resolved, &chain);
        if (r != LITRYN_OK || resolved.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED)
        {
            continue;
        }
        for (size_t f = 0; f < LITRYN_COMPOSITION_FIELD_COUNT; ++f)
        {
            for (size_t rank = 0; chain.present[f] && rank < LITRYN_COMPOSITION_SCOPE_RANKS; ++rank)
            {
                const size_t scope = litryn_composition_scope_nearness(rank);
                if (chain.present[f] & (1u << scope))
                {
                    size_t line;
                    size_t column;
                    char label[48];
                    litryn_composition_field_label((litryn_composition_field)f, label);
                    locate(j, chain.origins[f][scope].start, &line, &column);
                    printf("%s:%zu:%zu: %s %s: %s from %s\n", j->o.input, line, column,
                           story ? "story" : "style", story ? view.stories[s].id : named, label,
                           scopes[scope]);
                }
            }
        }
    }
    return EXIT_DONE;
}

/* Reports each call to no command the publication met that the semantic index does not list, and
 * returns how many it met so. */
static size_t unindexed_unknown(job *j)
{
    const litryn_native_publication_report *p = &j->report.produced;
    const litryn_semantic_index *semantics =
        j->compiled.publication ? litryn_publication_semantics(&j->compiled) : NULL;
    const size_t listed = litryn_semantic_issue_count(semantics);
    size_t found = 0;
    for (size_t i = 0; i < p->unknown_count; ++i)
    {
        const litryn_semantic_issue *issue =
            i < sizeof(p->unknown) / sizeof(p->unknown[0]) ? &p->unknown[i] : NULL;
        bool indexed = false;
        for (size_t k = 0; issue && !indexed && k < listed; ++k)
        {
            const litryn_semantic_issue held = litryn_semantic_issue_at(semantics, k);
            indexed = held.kind == issue->kind &&
                      held.origin.source_entry == issue->origin.source_entry &&
                      held.origin.start == issue->origin.start;
        }
        if (indexed)
        {
            continue;
        }
        ++found;
        if (issue)
        {
            report_in(j, issue->origin, "%s%s", problem_said(j), issue_said(j, issue));
        }
    }
    return found;
}

static int run(job *j)
{
    if (litryn_library_bank_create(j->allocator, &j->libraries) != LITRYN_OK)
    {
        return EXIT_OPERATIONAL;
    }
    int status = read_input(j);
    if (status == EXIT_DONE)
    {
        status = language_gate(j);
    }
    if (status == EXIT_DONE)
    {
        status = frontend(j);
    }
    if (status == EXIT_DONE)
    {
        status = load_libraries(j);
    }
    if (status == EXIT_DONE)
    {
        status = trust_gate(j);
    }
    if (status == EXIT_DONE)
    {
        status = load_fonts(j);
    }
    if (status == EXIT_DONE)
    {
        status = load_release_fonts(j);
    }
    if (status == EXIT_DONE)
    {
        status = load_hyphenation(j);
    }
    if (status == EXIT_DONE)
    {
        status = release_gate(j);
    }
    if (status == EXIT_DONE)
    {
        status = load_resources(j);
    }
    if (status == EXIT_DONE)
    {
        status = graph_declared(j);
    }
    if (status == EXIT_DONE)
    {
        status = identity_gate(j);
    }
    if (status == EXIT_DONE)
    {
        litryn_plan_stores_init(&j->plans, j->allocator);
        status = compose(j);
        /* Nothing composes again: the output is written without their memory. */
        litryn_plan_stores_destroy(&j->plans);
    }
    if (status == EXIT_DONE)
    {
        status = check(j);
    }
    if (j->o.explain && j->compiled.publication)
    {
        const int explained = explain(j);
        status = status == EXIT_DONE ? explained : status;
    }
    /* A call to no command in text no story's index reaches (an artwork's) is named here; any
     * other stand-in a listed problem does not account for still counts. */
    j->problems += unindexed_unknown(j);
    /* A paragraph composition set without lanes or a span it cannot take (LANGUAGE "Problems and
     * their stand-ins"). */
    if (j->compiled.publication)
    {
        litryn_vector stood = {0};
        litryn_result r =
            litryn_vector_init(&stood, j->allocator, sizeof(litryn_publishing_problem),
                               _Alignof(litryn_publishing_problem));
        r = r == LITRYN_OK ? litryn_native_publication_stand_ins(j->compiled.publication, &stood)
                           : r;
        const litryn_publishing_problem *problems = stood.data;
        for (size_t i = 0; r == LITRYN_OK && i < stood.length; ++i)
        {
            report_in(j, problems[i].origin, "%s%s", problem_said(j),
                      hint_said(j, problems[i].hint, problems[i].origin));
            ++j->problems;
        }
        litryn_vector_destroy(&stood);
        if (r != LITRYN_OK)
        {
            return operational(j, "the composition's problems", r);
        }
    }
    /* A page number read of a page that has none (LANGUAGE §7), found once references settled:
     * it stands as `?`. */
    for (size_t i = 0; i < j->report.unlabelled_count; ++i)
    {
        ++j->problems;
        if (i < sizeof(j->report.unlabelled) / sizeof(j->report.unlabelled[0]))
        {
            const litryn_semantic_issue *issue = &j->report.unlabelled[i];
            report_in(j, issue->origin, "%s%s", problem_said(j), issue_said(j, issue));
        }
    }
    if (j->report.produced.problems > j->problems)
    {
        j->problems = j->report.produced.problems;
    }
    /* What blocks output with no stand-in: overset, unplaced or overfull text. */
    bool unset = false;
    for (size_t i = 0; j->preflighted && i < j->preflight.stories; ++i)
    {
        unset |= (j->preflight.flags[i] & ~(unsigned)LITRYN_NATIVE_PROOF_SEMANTIC) != 0;
    }
    const size_t found = j->problems + j->meaning;
    if (j->o.allow_problems && found && !unset && j->preflighted && !j->output_refused &&
        (status == EXIT_DONE || status == EXIT_BLOCKED))
    {
        /* Asked for, the document is written as it composes, each problem standing in, with the
         * problems reported as warnings (LANGUAGE "Problems and their stand-ins"). */
        report_at(j, NO_OFFSET, "warning: %zu problem%s, each standing in where %s", found,
                  found == 1 ? "" : "s", found == 1 ? "it is" : "they are");
        return j->o.check ? EXIT_DONE : write_output(j, true);
    }
    if (j->problems && !j->o.allow_problems && (status == EXIT_DONE || status == EXIT_BLOCKED))
    {
        /* Composed with each problem standing in, the document is not written unless asked for
         * (LANGUAGE "Problems and their stand-ins"). */
        report_at(j, NO_OFFSET,
                  "%zu problem%s: the document composes with each standing in, and is not "
                  "written without --allow-problems",
                  j->problems, j->problems == 1 ? "" : "s");
        return EXIT_LANGUAGE;
    }
    if (status == EXIT_DONE && !j->o.check)
    {
        status = write_output(j, false);
    }
    return status;
}

static void json_string(const char *s)
{
    putchar('"');
    for (const unsigned char *p = (const unsigned char *)s; p && *p; ++p)
    {
        if (*p == '"' || *p == '\\')
        {
            printf("\\%c", *p);
        }
        else if (*p < 0x20 || *p >= 0x7f)
        {
            printf("\\u%04x", (unsigned)*p);
        }
        else
        {
            putchar(*p);
        }
    }
    putchar('"');
}

static double points(const litryn_quantity_length *length)
{
    return (double)length->absolute.numerator * 72.0 / (double)length->absolute.denominator;
}

static effective profile_of(const job *j, const litryn_publishing *graph)
{
    const litryn_document_request policy = litryn_preview_policy(NULL, NULL);
    effective e = {.baseline_pt = points(&policy.baseline.font_size),
                   .language = policy.baseline.language,
                   .language_length = policy.baseline.language_length};
    litryn_publishing_view view;
    if (graph && litryn_publishing_get(graph, &view) == LITRYN_OK && view.page_count)
    {
        e.page_known = true;
        e.page_width_pt =
            points(&litryn_publishing_page_definition_at(view.order, 0)->paper->width);
        e.page_height_pt =
            points(&litryn_publishing_page_definition_at(view.order, 0)->paper->height);
        /* A document-wide report: true only when every story agrees, none speaks for all. */
        e.line_composer = view.source_story_count != 0;
        for (size_t i = 0; e.line_composer && i < view.source_story_count; ++i)
        {
            /* Its composition's composer (LANGUAGE §6): its story's, else the document's. */
            litryn_flow_budget budget = {.max_visits = 100000, .max_bytes = 1000000};
            litryn_composition_resolution resolved;
            e.line_composer = j->authored &&
                              litryn_composition_resolve_publishing(
                                  j->allocator, j->source, view.source_id, j->authored, &budget,
                                  graph, i, &resolved) == LITRYN_OK &&
                              resolved.outcome == LITRYN_DOCUMENT_CONFIG_RESOLVED &&
                              resolved.spec.composer == LITRYN_COMPOSER_LINE;
        }
    }
    return e;
}

/* The composition's graph, else the declared graph's profile, kept when compose took it. */
static effective effective_profile(const job *j)
{
    return j->compiled.graph  ? profile_of(j, j->compiled.graph)
           : j->declared_kept ? j->declared_profile
                              : profile_of(j, NULL);
}

static void trailer(const job *j, const effective *e, int status)
{
    fprintf(stderr, "litryn compile: exit=%d family=%s baseline=%gpt language=%.*s evaluate=%s",
            status, LITRYN_PUBLICATION_BASELINE_FAMILY, e->baseline_pt, (int)e->language_length,
            e->language, j->o.evaluate ? "on" : "off");
    if (e->page_known)
    {
        fprintf(stderr, " page=%gx%gpt composer=%s", e->page_width_pt, e->page_height_pt,
                e->line_composer ? "line" : "paragraph");
    }
    if (j->preflighted)
    {
        fprintf(stderr, " pages=%zu stories=%zu blocked=%zu", j->preflight.pages,
                j->preflight.stories, j->preflight.blocked);
    }
    if (j->report.page_passes > 1)
    {
        /* Page references settled after more than one composition (LANGUAGE §12). */
        fprintf(stderr, " page-passes=%u", j->report.page_passes);
    }
    if (j->report.wrap_passes > 1)
    {
        fprintf(stderr, " wrap-passes=%u", j->report.wrap_passes);
    }
    if (j->wrote)
    {
        fprintf(stderr, " format=%s bytes=%zu", format_names[j->o.format], j->output_bytes);
    }
    fputc('\n', stderr);
}

/* --json: the report, digests and located diagnostics, one object on stdout. */
static void report_json(const job *j, const effective *e, int status)
{
    char digest[65];
    printf("{\"exit\":%d,\"input\":", status);
    json_string(j->o.input);
    printf(",\"output\":");
    if (j->wrote)
    {
        json_string(j->o.output);
    }
    else
    {
        printf("null");
    }
    printf(",\"format\":\"%s\",\"check\":%s", format_names[j->o.format],
           j->o.check ? "true" : "false");
    if (j->o.pdf_standard)
    {
        printf(",\"pdfStandard\":\"x4\"");
    }
    printf(",\"profile\":{\"family\":");
    json_string(LITRYN_PUBLICATION_BASELINE_FAMILY);
    printf(",\"fontDir\":");
    json_string(j->default_family && !j->from_project ? font_dir(j) : j->o.font_dir);
    printf(",\"baselinePt\":%g,\"language\":\"%.*s\",\"evaluate\":%s", e->baseline_pt,
           (int)e->language_length, e->language, j->o.evaluate ? "true" : "false");
    /* The date \\today prints where the document writes none. */
    printf(",\"date\":\"%04u-%02u-%02u\"", (unsigned)(j->date / 10000),
           (unsigned)(j->date / 100 % 100), (unsigned)(j->date % 100));
    if (e->page_known)
    {
        printf(",\"pageWidthPt\":%g,\"pageHeightPt\":%g,\"composer\":\"%s\"", e->page_width_pt,
               e->page_height_pt, e->line_composer ? "line" : "paragraph");
    }
    printf("}");
    if (j->preflighted)
    {
        printf(",\"pages\":%zu,\"stories\":%zu,\"blocked\":%zu", j->preflight.pages,
               j->preflight.stories, j->preflight.blocked);
    }
    if (j->source_hashed)
    {
        hex(j->source_digest, digest);
        printf(",\"sourceSha256\":\"%s\"", digest);
    }
    const litryn_publishing_use *uses = j->uses.data;
    if (j->uses.length)
    {
        printf(",\"libraries\":[");
        for (size_t i = 0; i < j->uses.length; ++i)
        {
            hex(uses[i].digest, digest);
            printf("%s{\"library\":", i ? "," : "");
            json_string(uses[i].library);
            printf(",\"path\":");
            json_string(uses[i].path);
            printf(",\"sha256\":\"%s\",\"pinned\":%s}", digest, uses[i].pinned ? "true" : "false");
        }
        printf("]");
    }
    if (j->wrote)
    {
        hex(j->output_digest, digest);
        printf(",\"outputBytes\":%zu,\"outputSha256\":\"%s\"", j->output_bytes, digest);
    }
    /* The four identities, and how a stated expectation compared. */
    static const char *const states[] = {"unstated", "match", "mismatch"};
    printf(",\"identities\":{\"language\":{\"version\":%u,\"minimum\":%u},"
           "\"layout\":{\"profile\":\"%s\"},\"resources\":{\"sha256\":\"%s\","
           "\"providers\":\"%s\",\"fonts\":[",
           LITRYN_LANGUAGE_VERSION, LITRYN_LANGUAGE_MINIMUM, LITRYN_LAYOUT_PROFILE,
           j->resources_identity, providers_identity);
    for (size_t i = 0; j->fonts_hashed && i < j->font_digest_count; ++i)
    {
        hex(j->font_digests[i], digest);
        printf("%s\"%s\"", i ? "," : "", digest);
    }
    printf("]},\"build\":{\"sha256\":\"%s\",\"inputs\":\"%s\"}", j->build_identity,
           LITRYN_BUILD_INPUTS);
    /* The release whose data composed, and whether it was chosen or the build's default. */
    const litryn_release *release =
        j->o.release ? litryn_release_named(j->o.release) : litryn_release_current();
    printf(",\"release\":{\"name\":\"%s\",\"chosen\":%s,\"hyphenation\":\"%s\","
           "\"shaping\":\"%s\",\"lineBreaking\":\"%s\",\"unicode\":\"%s\",\"family\":[",
           release->name, j->o.release ? "true" : "false", release->hyphenation, release->shaping,
           release->line_breaking, release->unicode);
    for (size_t i = 0; i < 4; ++i)
    {
        printf("%s{\"file\":\"%s\",\"sha256\":\"%s\"}", i ? "," : "", release->family[i].name,
               release->family[i].sha256);
    }
    printf("],\"math\":{\"file\":\"%s\",\"sha256\":\"%s\"},\"catalogue\":[", release->math.name,
           release->math.sha256);
    /* Its font catalogue, then its fallback (the font bundle): each family's version and each
     * file's bytes, a collection's once. */
    for (int fallback = 0; fallback < 2; ++fallback)
    {
        printf("%s", fallback ? "],\"fallback\":[" : "");
        bool first = true;
        for (size_t f = 0; f < litryn_font_catalogue_family_count(); ++f)
        {
            const litryn_font_catalogue_family *family = litryn_font_catalogue_family_at(f);
            if ((family->kind == LITRYN_FONT_CATALOGUE_FALLBACK) != (fallback != 0))
            {
                continue;
            }
            printf("%s{\"family\":\"%s\",\"version\":\"%s\",\"faces\":[", first ? "" : ",",
                   family->name, family->version);
            first = false;
            for (size_t i = 0; i < family->count; ++i)
            {
                const litryn_font_catalogue_face *face =
                    litryn_font_catalogue_face_at(family->first + i);
                if (i &&
                    !strcmp(litryn_font_catalogue_face_at(family->first + i - 1)->path, face->path))
                {
                    continue;
                }
                printf("%s{\"file\":\"%s\",\"sha256\":\"%s\"}", i ? "," : "", face->path,
                       face->sha256);
            }
            printf("]}");
        }
    }
    printf("]}}");
    printf(",\"compatibility\":{\"checked\":%s,\"languageSupported\":%s,\"layout\":\"%s\","
           "\"resources\":\"%s\",\"build\":\"%s\",\"exactProofRequired\":%s,\"refused\":%s}",
           j->compatibility_checked ? "true" : "false",
           !j->compatibility_checked || j->compatibility.language_supported ? "true" : "false",
           states[j->compatibility.layout], states[j->compatibility.resources],
           states[j->compatibility.build], j->o.require_exact ? "true" : "false",
           j->compatibility.refused ? "true" : "false");
    if (j->o.explain)
    {
        printf(",\"explanations\":[");
        const litryn_native_explanation *list = j->explanations.data;
        static const char *const kinds[] = {"keep", "break-before", "region-full", "overset"};
        for (size_t i = 0; i < j->explanations.length; ++i)
        {
            size_t line;
            size_t column;
            locate(j, list[i].source, &line, &column);
            printf("%s{\"kind\":\"%s\",\"reason\":\"%s\",\"line\":%zu,\"column\":%zu", i ? "," : "",
                   kinds[list[i].kind], explanation_kind(&list[i]), line, column);
            if (list[i].page != SIZE_MAX)
            {
                printf(",\"page\":%zu", list[i].page + 1);
            }
            printf("}");
        }
        printf("]");
    }
    printf(",\"diagnostics\":[");
    const diagnostic *recorded = j->diagnostics.data;
    for (size_t i = 0; i < j->diagnostics.length; ++i)
    {
        const diagnostic *d = &recorded[i];
        printf("%s{", i ? "," : "");
        if (d->file[0])
        {
            printf("\"file\":");
            json_string(d->file);
            putchar(',');
        }
        if (d->line)
        {
            printf("\"line\":%zu,\"column\":%zu,", d->line, d->column);
        }
        printf("\"message\":");
        json_string(d->message);
        printf("}");
    }
    printf("]}\n");
}

/* What governed the run, with --verbose: a run that succeeds otherwise prints nothing. */
static void summarize(const job *j, int status)
{
    const effective e = effective_profile(j);
    if (j->o.verbose)
    {
        trailer(j, &e, status);
    }
    if (j->o.json)
    {
        report_json(j, &e, status);
    }
}

/* Room for `count` face digests, replacing any before. */
static bool font_digests_reserve(job *j, size_t count)
{
    if (j->font_digests)
    {
        litryn_deallocate(j->allocator, j->font_digests, j->font_digest_count * 32, 1);
        j->font_digests = NULL;
    }
    j->font_digest_count = 0;
    if (!count)
    {
        return true;
    }
    if (count > SIZE_MAX / 32 ||
        litryn_allocate(j->allocator, count * 32, 1, (void **)&j->font_digests) != LITRYN_OK)
    {
        return false;
    }
    j->font_digest_count = count;
    return true;
}

static void cleanup(job *j)
{
    if (j->licensed)
    {
        litryn_deallocate(j->allocator, j->licensed, 32 * j->o.licensed_count, 1);
    }
    font_digests_reserve(j, 0);
    litryn_native_preflight_release(&j->preflight);
    litryn_publication_compile_report_release(&j->report);
    litryn_vector_destroy(&j->explanations);
    litryn_publication_compiled_destroy(&j->compiled);
    litryn_publishing_destroy(j->declared);
    litryn_vector_destroy(&j->story_starts);
    litryn_vector_destroy(&j->uses);
    litryn_held_text_destroy(&j->use_names);
    litryn_vector_destroy(&j->diagnostics);
    litryn_held_text_destroy(&j->texts);
    litryn_publishing_report_destroy(&j->graph);
#if LITRYN_NATIVE_RASTER
    for (size_t i = 0; i < j->resource_count; ++i)
    {
        litryn_raster_image_destroy(j->resources[i]);
    }
    if (j->resources)
    {
        litryn_deallocate(j->allocator, j->resources, j->resource_capacity * sizeof(*j->resources),
                          _Alignof(litryn_raster_image *));
    }
#endif
    litryn_font_opentype_destroy(j->fonts);
    litryn_native_hyphenation_destroy(j->hyphenation);
    litryn_library_book_destroy(&j->book); /* Owns the composed result j->authored may name. */
    litryn_authored_result_destroy(j->lowered);
    litryn_syntax_tree_destroy(j->syntax);
    litryn_token_stream_destroy(j->tokens);
    litryn_source_destroy(j->source);
    litryn_vector_destroy(&j->input);
    litryn_library_bank_destroy(j->libraries);
    litryn_project_destroy(&j->project);
}

/* --watch: one line a run, after its problems and warnings, naming what it wrote or why not. */
static void watch_line(const job *j, int status, size_t watched)
{
    const time_t now = time(NULL);
    struct tm local;
    char at[16] = "";
    if (localtime_r(&now, &local))
    {
        (void)strftime(at, sizeof(at), "%H:%M:%S", &local);
    }
    printf("%s %s: ", at, j->o.input);
    if (j->wrote)
    {
        printf("wrote %s", j->o.output);
    }
    else if (status == EXIT_DONE)
    {
        printf("checked");
    }
    else
    {
        printf("not written, exit %d", status);
    }
    if (j->preflighted)
    {
        printf(", %zu page%s", j->preflight.pages, j->preflight.pages == 1 ? "" : "s");
    }
    printf("; watching %zu file%s\n", watched, watched == 1 ? "" : "s");
    fflush(stdout);
}

/* One run of the command over `j`'s parsed options, within its own memory quota. */
static int compile_once(job *j)
{
    int status = -1;
    j->memory.limit = litryn_native_memory_quota();
    if (j->o.memory && !litryn_native_memory_size(j->o.memory, &j->memory.limit))
    {
        return usage_refusal("--memory takes a size: bytes, or a whole number with K, M, G or T:",
                             j->o.memory);
    }
    j->date = given_date(j->o.date);
    const char *epoch = getenv("SOURCE_DATE_EPOCH");
    if (!j->date)
    {
        return j->o.date
                   ? usage_refusal("--date takes a year, month and day, a real day:", j->o.date)
               : epoch ? usage_refusal("SOURCE_DATE_EPOCH is not a whole number of seconds up "
                                       "to 9999:",
                                       epoch)
                       : usage_refusal("today's date cannot be read here; give one:", "--date");
    }
    j->allocator = (litryn_allocator){&j->memory, allocate, release};
    litryn_held_text_init(&j->texts, j->allocator);
    /* Allocates nothing: it cannot fail for a valid allocator. */
    (void)litryn_vector_init(&j->diagnostics, j->allocator, sizeof(diagnostic),
                             _Alignof(diagnostic));
    status = run(j);
    if (j->diagnostic_lost)
    {
        fputs("litryn compile: out of memory recording a diagnostic\n", stderr);
        status = EXIT_OPERATIONAL;
    }
    summarize(j, status);
    if (j->watching)
    {
        watch_line(j, status, litryn_watch_count(j->watching));
    }
    cleanup(j);
    if (j->memory.live)
    {
        fputs("litryn compile: allocation imbalance\n", stderr);
        status = EXIT_OPERATIONAL;
    }
    return status;
}

/* How often --watch reads the files' status. */
#define WATCH_INTERVAL_MS 200

int litryn_compile_command(int argc, char **argv)
{
    /* Too large for the stack alongside the producer's own frames. */
    job *j = NULL;
    if (litryn_allocate(litryn_allocator_system(), sizeof(*j), _Alignof(job), (void **)&j) !=
        LITRYN_OK)
    {
        fputs("litryn compile: out of memory\n", stderr);
        return EXIT_OPERATIONAL;
    }
    *j = (job){.math_digest = SIZE_MAX};
    int status = parse(argc, argv, &j->o);
    if (status < 0 && !j->o.watch)
    {
        status = compile_once(j);
    }
    else if (status < 0)
    {
        /* Until interrupted: each save of a file the last run read runs it again. */
        litryn_watch watching;
        status = litryn_watch_init(&watching, litryn_allocator_system()) == LITRYN_OK
                     ? -1
                     : EXIT_OPERATIONAL;
        while (status < 0 || litryn_watch_wait(&watching, WATCH_INTERVAL_MS))
        {
            litryn_watch_clear(&watching);
            *j = (job){.math_digest = SIZE_MAX, .watching = &watching};
            (void)parse(argc, argv, &j->o);
            status = compile_once(j);
        }
        litryn_watch_destroy(&watching);
    }
    litryn_deallocate(litryn_allocator_system(), j, sizeof(*j), _Alignof(job));
    return status;
}
