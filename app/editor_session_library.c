/* The project's library and output: library state and assets, files, facts, preflight, licensed
 * embedding and proofs. */
#include "command_manifest.h"
#include "editor_session_internal.h"
#include "font_resources.h"
#include "image_colour.h"
#include "jpeg.h"
#include "library.h"
#include "litryn/vector.h"
#include "math_layout.h"
#include "pdf.h"
#include "svg.h"
#include "tiff.h"
#include <stdio.h>
#include <string.h>

/* A bounded JSON listing for a host's Dependencies panel: declared data and byte identities
 * only; nothing runs and no trust is needed. */
static litryn_result json_append(litryn_vector *out, size_t cap, const char *text, int n,
                                 size_t capacity)
{
    if (n < 0 || (size_t)n >= capacity || (size_t)n > cap - out->length)
    {
        return LITRYN_ERROR_LIMIT;
    }
    return litryn_vector_append(out, text, (size_t)n);
}

#define JSON_PUT(...) \
    json_append(out, cap, text, snprintf(text, sizeof(text), __VA_ARGS__), sizeof(text))

/* `length` bytes as they are, within the listing's `cap`. */
static litryn_result json_put_bytes(litryn_vector *out, size_t cap, const char *bytes,
                                    size_t length)
{
    if (length > cap - out->length)
    {
        return LITRYN_ERROR_LIMIT;
    }
    return length ? litryn_vector_append(out, bytes, length) : LITRYN_OK;
}

/* A string, whole however long, its quote, backslash and control bytes escaped: names, paths and
 * problem messages. Its other bytes are written as they are, runs at a time. */
static litryn_result json_put_string(litryn_vector *out, size_t cap, const char *string)
{
    litryn_result r = json_put_bytes(out, cap, "\"", 1);
    const char *run = string;
    for (const char *c = string; r == LITRYN_OK; ++c)
    {
        const unsigned char b = (unsigned char)*c;
        if (b && b != '"' && b != '\\' && b >= 0x20)
        {
            continue;
        }
        r = json_put_bytes(out, cap, run, (size_t)(c - run));
        if (!b)
        {
            break;
        }
        char escaped[8];
        const int n = b == '"' || b == '\\' ? snprintf(escaped, sizeof(escaped), "\\%c", b)
                                            : snprintf(escaped, sizeof(escaped), "\\u%04x", b);
        r = r == LITRYN_OK ? json_put_bytes(out, cap, escaped, (size_t)n) : r;
        run = c + 1;
    }
    return r == LITRYN_OK ? json_put_bytes(out, cap, "\"", 1) : r;
}

static litryn_result library_state_assets(litryn_editor_session *s, litryn_u64 revision, size_t cap,
                                          litryn_vector *out);

litryn_result litryn_editor_session_library_state(litryn_editor_session *s, litryn_u64 revision,
                                                  size_t cap, litryn_vector *out)
{
    char text[640];
    if (!s || !out || !cap)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (revision != litryn_live_get(s->live).revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    litryn_result r = litryn_live_frontend_prepare(s->live);
    const litryn_authored_result *authored = litryn_live_authored(s->live);
    litryn_authored_source_entry entry;
    if (r == LITRYN_OK)
    {
        r = litryn_authored_result_source(authored, 0, &entry);
    }
    litryn_vector use_list = {0};
    litryn_held_text use_names;
    litryn_held_text_init(&use_names, s->allocator);
    const litryn_library_bank *bank = litryn_live_libraries(s->live);
    if (r == LITRYN_OK)
    {
        r = litryn_library_declared_uses(s->allocator, litryn_live_source(s->live), entry.id,
                                         authored, bank, &use_list, &use_names);
    }
    const litryn_library_use *uses = use_list.data;
    const size_t count = use_list.length;
    /* The files the document includes (LANGUAGE §7): each composed one, or the one that
     * stopped composition and why. */
    const litryn_library_book *book = litryn_live_book(s->live);
    const litryn_publishing_report *refused = litryn_live_book_refusal(s->live);
    /* A refusal the graph locates in an included file: its own line and column there. */
    litryn_publishing_report graph = {0};
    if (r == LITRYN_OK && book && !refused)
    {
        r = litryn_editor_session_publishing(s, revision, &graph);
    }
    const litryn_library_include *located = graph.outcome != LITRYN_PUBLISHING_READY
                                                ? litryn_library_book_file(book, graph.origin)
                                                : NULL;
    /* A library's own session: the document refuses the library at its \\use, and the problem
     * is in this session's own bytes (EDITOR_APP "Library sessions"). */
    litryn_publishing_dependency own_problem = {0};
    if (book && book->library && graph.outcome != LITRYN_PUBLISHING_READY &&
        graph.dependency.kind == LITRYN_PUBLISHING_DEPENDENCY_LIBRARY && graph.dependency.line)
    {
        const char *main = NULL;
        const char *own = NULL;
        litryn_live_book_paths(s->live, &main, &own);
        if (own && !strcmp(own, graph.dependency.path))
        {
            own_problem = graph.dependency;
            located = NULL;
        }
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(out, s->allocator, 1, 1);
    }
    if (r == LITRYN_OK)
    {
        /* A library's own session (EDITOR_APP "Library sessions"): its file is a library the
         * document at its book context uses, not one the document includes. */
        const litryn_library_book *composed = litryn_live_book(s->live);
        r = JSON_PUT("{\"trustRequired\":%s,%s\"luaFiles\":[",
                     litryn_editor_session_authorized(s) ? "false" : "true",
                     composed && composed->library ? "\"ownLibrary\":true," : "");
        if (r == LITRYN_OK)
        {
            r = litryn_editor_session_lua_files(s, out, cap);
        }
        if (r == LITRYN_OK)
        {
            r = JSON_PUT("],\"uses\":[");
        }
    }
    static const char *const statuses[] = {"ready", "invalid-path", "missing", "pin-differs",
                                           "refused"};
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        const litryn_library_use *u = &uses[i];
        r = JSON_PUT("%s{\"library\":", i ? "," : "");
        r = r == LITRYN_OK ? json_put_string(out, cap, u->library) : r;
        r = r == LITRYN_OK ? JSON_PUT(",\"path\":") : r;
        r = r == LITRYN_OK ? json_put_string(out, cap, u->path) : r;
        r = r == LITRYN_OK ? JSON_PUT(",\"status\":\"%s\",\"writable\":%s", statuses[u->status],
                                      u->pinned ? "false" : "true")
                           : r;
        if (r == LITRYN_OK && u->module)
        {
            const litryn_library_view library = litryn_library_module_view(u->module);
            char hex[65];
            for (size_t b = 0; b < 32; ++b)
            {
                (void)snprintf(hex + 2 * b, 3, "%02x", library.digest[b]);
            }
            r = JSON_PUT(",\"sha256\":\"%s\",\"size\":%zu,\"lua\":%s,\"commands\":%zu", hex,
                         litryn_source_length(library.source),
                         litryn_authored_handle_is_valid(library.setup) ||
                                 litryn_command_manifest_has_lua(library.manifest)
                             ? "true"
                             : "false",
                         library.manifest ? litryn_command_manifest_count(library.manifest) : 0);
            /* The library's own problem, or the document's refusal of its artwork as used. */
            size_t line = library.problem.line;
            size_t column = library.problem.column;
            const char *message = library.problem.message;
            if (library.problem.outcome == LITRYN_LIBRARY_VALID && located && located->used &&
                located->module == u->module)
            {
                litryn_library_position(located->module, graph.origin.start, &line, &column);
                message = litryn_publishing_hint_message(graph.hint);
                message =
                    message ? message : litryn_publishing_hint_message(LITRYN_PUBLISHING_HINT_FORM);
            }
            if (r == LITRYN_OK && (library.problem.outcome != LITRYN_LIBRARY_VALID ||
                                   (located && located->used && located->module == u->module)))
            {
                r = JSON_PUT(",\"problem\":{\"line\":%zu,\"column\":%zu,\"message\":", line,
                             column);
                if (r == LITRYN_OK)
                {
                    r = json_put_string(out, cap, message);
                }
                if (r == LITRYN_OK)
                {
                    r = JSON_PUT("}");
                }
            }
            litryn_publishing_view declared = {0};
            if (r == LITRYN_OK && library.graph)
            {
                r = litryn_publishing_get(library.graph, &declared);
            }
            if (r == LITRYN_OK)
            {
                r = JSON_PUT(",\"styles\":[");
            }
            for (size_t k = 0; r == LITRYN_OK && k < declared.style_count; ++k)
            {
                /* `library.style`, each name whole. */
                r = JSON_PUT("%s\"", k ? "," : "");
                r = r == LITRYN_OK ? json_put_bytes(out, cap, u->library, strlen(u->library)) : r;
                r = r == LITRYN_OK ? json_put_bytes(out, cap, ".", 1) : r;
                r = r == LITRYN_OK ? json_put_bytes(out, cap, declared.styles[k].id,
                                                    strlen(declared.styles[k].id))
                                   : r;
                r = r == LITRYN_OK ? json_put_bytes(out, cap, "\"", 1) : r;
            }
            if (r == LITRYN_OK)
            {
                r = JSON_PUT("]");
            }
        }
        if (r == LITRYN_OK)
        {
            r = JSON_PUT("}");
        }
    }
    if (r == LITRYN_OK)
    {
        r = JSON_PUT("],\"includes\":[");
    }
    size_t listed = 0;
    for (size_t i = 0; r == LITRYN_OK && book && !refused && i < book->count; ++i)
    {
        if (book->files[i].used)
        {
            continue; /* A library's artworks, listed with its use above. */
        }
        r = JSON_PUT("%s{\"path\":", listed++ ? "," : "");
        r = r == LITRYN_OK ? json_put_string(out, cap, book->files[i].path) : r;
        r = r == LITRYN_OK
                ? JSON_PUT(",\"status\":\"%s\"", located == book->files + i ? "refused" : "ready")
                : r;
        /* The book's main file, in an included file's session; a file another one includes. */
        const litryn_library_include *f = book->files + i;
        const litryn_library_include *parent = litryn_library_book_file(book, f->whole);
        if (r == LITRYN_OK && f->parent == LITRYN_AUTHORED_SPLICE_ROOT)
        {
            r = JSON_PUT(",\"book\":true");
        }
        else if (r == LITRYN_OK && parent)
        {
            r = JSON_PUT(",\"via\":");
            r = r == LITRYN_OK ? json_put_string(out, cap, parent->path) : r;
        }
        if (r == LITRYN_OK && located == book->files + i)
        {
            size_t line = 0;
            size_t column = 0;
            litryn_library_position(located->module, graph.origin.start, &line, &column);
            const char *message = litryn_publishing_hint_message(graph.hint);
            r = JSON_PUT(",\"problem\":{\"line\":%zu,\"column\":%zu,\"message\":", line, column);
            if (r == LITRYN_OK)
            {
                r = json_put_string(
                    out, cap,
                    message ? message
                            : litryn_publishing_hint_message(LITRYN_PUBLISHING_HINT_FORM));
            }
            if (r == LITRYN_OK)
            {
                r = JSON_PUT("}");
            }
        }
        if (r == LITRYN_OK)
        {
            r = JSON_PUT("}");
        }
    }
    litryn_publishing_report_destroy(&graph);
    if (r == LITRYN_OK && refused && refused->dependency.include && refused->dependency.path &&
        refused->dependency.path[0])
    {
        const litryn_publishing_dependency *d = &refused->dependency;
        r = JSON_PUT("{\"path\":");
        r = r == LITRYN_OK ? json_put_string(out, cap, d->path) : r;
        r = r == LITRYN_OK
                ? JSON_PUT(",\"status\":\"%s\"",
                           d->kind == LITRYN_PUBLISHING_DEPENDENCY_MISSING ? "missing"
                           : d->kind == LITRYN_PUBLISHING_DEPENDENCY_PATH  ? "invalid-path"
                                                                           : "refused")
                : r;
        if (r == LITRYN_OK && d->kind == LITRYN_PUBLISHING_DEPENDENCY_INCLUDED)
        {
            r = JSON_PUT(",\"problem\":{\"line\":%zu,\"column\":%zu,\"message\":", d->line,
                         d->column);
            if (r == LITRYN_OK)
            {
                r = json_put_string(out, cap, d->message);
            }
            if (r == LITRYN_OK && d->chain && d->chain[0]) /* A cycle's files, in order. */
            {
                r = JSON_PUT(",\"chain\":");
                if (r == LITRYN_OK)
                {
                    r = json_put_string(out, cap, d->chain);
                }
            }
            if (r == LITRYN_OK)
            {
                r = JSON_PUT("}");
            }
        }
        if (r == LITRYN_OK)
        {
            r = JSON_PUT("}");
        }
    }
    if (r == LITRYN_OK && own_problem.line)
    {
        r = JSON_PUT("],\"ownProblem\":{\"line\":%zu,\"column\":%zu,\"message\":", own_problem.line,
                     own_problem.column);
        if (r == LITRYN_OK)
        {
            r = json_put_string(out, cap,
                                own_problem.message
                                    ? own_problem.message
                                    : litryn_publishing_hint_message(LITRYN_PUBLISHING_HINT_FORM));
        }
        if (r == LITRYN_OK)
        {
            r = JSON_PUT("},\"files\":[");
        }
    }
    else if (r == LITRYN_OK)
    {
        r = JSON_PUT("],\"files\":[");
    }
    for (size_t i = 0; r == LITRYN_OK && i < litryn_library_bank_count(bank); ++i)
    {
        const char *path;
        const litryn_library_module *module;
        r = litryn_library_bank_at(bank, i, &path, &module);
        if (r == LITRYN_OK)
        {
            r = i ? json_put_bytes(out, cap, ",", 1) : LITRYN_OK;
            r = r == LITRYN_OK ? json_put_string(out, cap, path) : r;
        }
    }
    if (r == LITRYN_OK)
    {
        r = JSON_PUT("]");
    }
    if (r == LITRYN_OK)
    {
        r = library_state_assets(s, revision, cap, out);
    }
    if (r == LITRYN_OK)
    {
        r = JSON_PUT("}");
    }
    litryn_vector_destroy(&use_list);
    litryn_held_text_destroy(&use_names);
    return r;
}

/* An image file's facts for the Dependencies image list, read by the engine's own readers: its
 * format, pixels as shown, natural resolution, colour, orientation, the problem it is held refused
 * with, and, when the publication is current (`uses`), how often it is placed and its lowest
 * effective resolution as placed on a printing page (LITRYN_PUBLISHING_LOW_PPI warns). */
static litryn_result image_facts(litryn_editor_session *s, litryn_u64 revision,
                                 const litryn_library_asset *asset, bool cmyk, size_t cap,
                                 litryn_vector *out)
{
    char text[640];
    const unsigned char *b = asset->bytes;
    const size_t n = asset->length;
    const bool jpeg = litryn_jpeg_signature(b, n);
    const bool pdf = litryn_pdf_signature(b, n);
    const bool svg = litryn_svg_signature(b, n);
    const bool tiff = litryn_tiff_signature(b, n);
    litryn_result r = JSON_PUT(",\"image\":{\"format\":\"%s\"", jpeg   ? "JPEG"
                                                                : pdf  ? "PDF"
                                                                : svg  ? "SVG"
                                                                : tiff ? "TIFF"
                                                                       : "PNG");
    litryn_publishing_resource file = {0};
    if (r == LITRYN_OK && !svg &&
        litryn_publishing_resource_read(s->allocator, b, n, &file) == LITRYN_OK && !pdf)
    {
        const double ppi[2] = {(double)file.ppi[0].numerator /
                                   (double)(file.ppi[0].denominator ? file.ppi[0].denominator : 1),
                               (double)file.ppi[1].numerator /
                                   (double)(file.ppi[1].denominator ? file.ppi[1].denominator : 1)};
        char number[2][32];
        (void)litryn_publishing_number_text(number[0], sizeof(number[0]), ppi[0]);
        (void)litryn_publishing_number_text(number[1], sizeof(number[1]), ppi[1]);
        r = JSON_PUT(",\"pixels\":[%u,%u],\"ppi\":[%s,%s]", (unsigned)file.pixels[0],
                     (unsigned)file.pixels[1], number[0], number[1]);
    }
    litryn_image_colour colour = {0};
    litryn_image_colour_refusal why;
    if (r == LITRYN_OK && !pdf && !svg &&
        litryn_image_colour_read(s->allocator, b, n, &colour, &why) == LITRYN_OK)
    {
        /* A PNG's colour type is IHDR's tenth byte (file offset 25). */
        const unsigned type = !jpeg && !tiff && n > 25 ? b[25] : 2;
        const char *samples = jpeg || tiff             ? (colour.components == 1   ? "Grey"
                                                          : colour.components == 4 ? "CMYK"
                                                                                   : "RGB")
                              : type == 0 || type == 4 ? "Grey"
                              : type == 3              ? "RGB palette"
                                                       : "RGB";
        r = JSON_PUT(",\"colour\":\"%s, %s\",\"orientation\":%u", samples,
                     colour.space == LITRYN_IMAGE_ICC          ? "embedded ICC profile"
                     : colour.space == LITRYN_IMAGE_CALIBRATED ? "calibrated (gAMA)"
                     : colour.srgb                             ? "sRGB"
                                                               : "untagged (printed as sRGB)",
                     colour.orientation ? colour.orientation : 1);
        if (r == LITRYN_OK && colour.space == LITRYN_IMAGE_ICC)
        {
            r = JSON_PUT(",\"profileBytes\":%u", (unsigned)colour.profile_bytes);
        }
    }
    if (r == LITRYN_OK && svg && cmyk)
    {
        r = JSON_PUT(",\"blackK100\":true");
    }
    if (r == LITRYN_OK && asset->refusal != LITRYN_PUBLISHING_HINT_NONE)
    {
        r = JSON_PUT(",\"problem\":%u",
                     LITRYN_PUBLISHING_HINT_PROBLEM_BASE + (unsigned)asset->refusal);
    }
    size_t count = 0;
    uint32_t least = UINT32_MAX;
    if (r == LITRYN_OK &&
        litryn_live_image_placed(s->live, revision, asset->digest, &count, &least) == LITRYN_OK)
    {
        r = JSON_PUT(",\"uses\":%zu", count);
        if (r == LITRYN_OK && least != UINT32_MAX)
        {
            r = JSON_PUT(",\"placedPpi\":%u,\"low\":%s", (unsigned)least,
                         least < LITRYN_PUBLISHING_LOW_PPI ? "true" : "false");
        }
    }
    return r == LITRYN_OK ? JSON_PUT("}") : r;
}

/* What a font file says of itself (litryn_font_file_describe): the face a \\font added from it
 * declares, `family`, `weight` and `width` (its `font-weight:` and `font-width:`, zero where
 * unwritten) and `italic`, and its licence's `embedding`: installable, editable, preview (preview
 * and print) or restricted. A collection has its `faces` and the most restrictive of their
 * embeddings; a file that describes no face, only its embedding. */
static const char *const embedding_names[] = {"installable", "editable", "preview", "restricted"};

static litryn_result font_file_facts(const litryn_library_asset *asset, size_t cap,
                                     litryn_vector *out)
{
    char text[640];
    litryn_font_file_face face;
    const size_t faces = litryn_font_file_face_count(asset->bytes, asset->length);
    if (faces > 1)
    {
        litryn_font_embedding most = LITRYN_FONT_EMBEDDING_INSTALLABLE;
        for (size_t i = 0; i < faces; ++i)
        {
            const litryn_font_embedding e =
                litryn_font_file_embedding(asset->bytes, asset->length, i);
            most = e > most ? e : most;
        }
        return JSON_PUT(",\"font\":{\"embedding\":\"%s\",\"faces\":%zu", embedding_names[most],
                        faces);
    }
    if (!litryn_font_file_describe(asset->bytes, asset->length, 0, &face))
    {
        return JSON_PUT(
            ",\"font\":{\"embedding\":\"%s\"",
            embedding_names[litryn_font_file_embedding(asset->bytes, asset->length, 0)]);
    }
    char *family = NULL;
    litryn_result r = litryn_allocate(out->allocator, face.family_length + 1, 1, (void **)&family);
    if (r == LITRYN_OK)
    {
        litryn_font_file_family(&face, family);
        r = JSON_PUT(",\"font\":{\"embedding\":\"%s\",\"family\":",
                     embedding_names[face.embedding]);
    }
    r = r == LITRYN_OK ? json_put_string(out, cap, family) : r;
    litryn_deallocate(out->allocator, family, family ? face.family_length + 1 : 0, 1);
    return r == LITRYN_OK ? JSON_PUT(",\"weight\":%u,\"width\":%u,\"italic\":%s", face.weight,
                                     face.width, face.italic ? "true" : "false")
                          : r;
}

/* A font file's instances in use for the Dependencies list: each weight and width (thousandths) its
 * declared faces' text is drawn at in the current publication (litryn_live_face_uses), each once in
 * face-value order; a static face's are its declared ones, 400 and 100% where it declares none. */
static litryn_result font_facts(const litryn_publishing_view *view, const litryn_vector *uses,
                                const char *path, size_t cap, litryn_vector *out)
{
    char text[640];
    litryn_result r = JSON_PUT(",\"instances\":[");
    const litryn_u64 *face = uses->data;
    bool first = true;
    for (size_t i = 0; r == LITRYN_OK && i < uses->length; ++i)
    {
        const litryn_u64 id = litryn_font_face_id(face[i]);
        if (!id || id > view->font_count || strcmp(view->fonts[id - 1].path, path))
        {
            continue; /* Another file's, or the release's maths face. */
        }
        const litryn_publishing_font *declared = view->fonts + id - 1;
        const litryn_u32 code = litryn_font_face_instance(face[i]);
        const unsigned weight = code & 1023u       ? code & 1023u
                                : declared->weight ? declared->weight
                                                   : 400u;
        const unsigned width = code >> 10 ? code >> 10 : declared->width ? declared->width : 1000u;
        r = JSON_PUT("%s[%u,%u]", first ? "" : ",", weight, width);
        first = false;
    }
    return r == LITRYN_OK ? JSON_PUT("]") : r;
}

/* Whether any face of a font file has an OpenType MATH table: the faces `math-font` can name
 * (LANGUAGE §6). */
static bool math_table(const unsigned char *bytes, size_t length)
{
    bool math = false;
    for (size_t i = 0; i < litryn_font_file_face_count(bytes, length) && !math; ++i)
    {
        math = litryn_font_file_has_table(bytes, length, i, "MATH");
    }
    return math;
}

/* The families the document declares in a font file with a MATH table, each once, for Edit
 * Style's Maths font list. */
static litryn_result maths_families(const litryn_publishing_view *view,
                                    const litryn_library_asset *file, size_t cap,
                                    litryn_vector *out)
{
    char text[16];
    const char *const path = file->path;
    litryn_result r = JSON_PUT(",\"maths\":[");
    bool first = true;
    for (size_t i = 0; r == LITRYN_OK && i < view->font_count; ++i)
    {
        const litryn_publishing_font *f = view->fonts + i;
        bool seen = strcmp(f->path, path) != 0 ||
                    !litryn_font_file_has_table(file->bytes, file->length, f->index, "MATH");
        for (size_t k = 0; k < i && !seen; ++k)
        {
            seen = !strcmp(view->fonts[k].path, path) &&
                   view->fonts[k].family_length == f->family_length &&
                   !memcmp(view->fonts[k].family, f->family, f->family_length);
        }
        for (size_t b = 0; b < f->family_length && !seen; ++b)
        {
            seen = (unsigned char)f->family[b] < 0x20; /* Never a JSON control character. */
        }
        if (seen)
        {
            continue;
        }
        r = first ? LITRYN_OK : JSON_PUT(",");
        r = r == LITRYN_OK ? json_put_string(out, cap, f->family) : r;
        first = false;
    }
    return r == LITRYN_OK ? JSON_PUT("]") : r;
}

/* The release's faces the document uses, which a portable project carries (PUBLISHING
 * "Source-first project bytes"): each catalogue family it names, by name in catalogue order, and
 * whether it holds maths, so sets the release's maths face; and each release fallback family its
 * text needs, with how many characters it sets and the first of them (LANGUAGE "Selection"). */
static litryn_result release_uses(litryn_editor_session *s, const litryn_publishing_view *view,
                                  size_t cap, litryn_vector *out)
{
    char text[64];
    size_t count = 0, fallbacks = 0;
    bool maths = false;
    litryn_result r =
        litryn_live_release_uses(s->live, view, NULL, 0, &count, &maths, NULL, 0, &fallbacks);
    const char **names = NULL;
    litryn_live_fallback_use *uses = NULL;
    if (r == LITRYN_OK && count)
    {
        r = litryn_allocate(s->allocator, count * sizeof(*names), _Alignof(const char *),
                            (void **)&names);
    }
    if (r == LITRYN_OK && fallbacks)
    {
        r = litryn_allocate(s->allocator, fallbacks * sizeof(*uses),
                            _Alignof(litryn_live_fallback_use), (void **)&uses);
    }
    const size_t named = count, used = fallbacks;
    if (r == LITRYN_OK && (count || fallbacks))
    {
        r = litryn_live_release_uses(s->live, view, names, named, &count, &maths, uses, used,
                                     &fallbacks);
    }
    if (r == LITRYN_OK)
    {
        r = JSON_PUT(",\"release\":{\"catalogue\":[");
    }
    for (size_t f = 0; r == LITRYN_OK && f < count && f < named; ++f)
    {
        r = f ? JSON_PUT(",") : LITRYN_OK;
        r = r == LITRYN_OK ? json_put_string(out, cap, names[f]) : r;
    }
    if (r == LITRYN_OK)
    {
        r = JSON_PUT("],\"maths\":%s,\"fallback\":[", maths ? "true" : "false");
    }
    for (size_t f = 0; r == LITRYN_OK && f < fallbacks && f < used; ++f)
    {
        r = JSON_PUT("%s{\"family\":", f ? "," : "");
        r = r == LITRYN_OK ? json_put_string(out, cap, uses[f].family) : r;
        r = r == LITRYN_OK ? JSON_PUT(",\"characters\":%zu,\"sample\":", uses[f].characters) : r;
        r = r == LITRYN_OK ? json_put_string(out, cap, uses[f].sample) : r;
        r = r == LITRYN_OK ? JSON_PUT("}") : r;
    }
    if (r == LITRYN_OK)
    {
        r = JSON_PUT("]}");
    }
    if (names)
    {
        litryn_deallocate(s->allocator, names, named * sizeof(*names), _Alignof(const char *));
    }
    if (uses)
    {
        litryn_deallocate(s->allocator, uses, used * sizeof(*uses),
                          _Alignof(litryn_live_fallback_use));
    }
    return r;
}

/* The files images, \\font declarations and the CMYK profile locate: what the bank holds, which the
 * current graph reads, and the one located file the graph could not resolve, since it stops at the
 * first. */
static litryn_result library_state_assets(litryn_editor_session *s, litryn_u64 revision, size_t cap,
                                          litryn_vector *out)
{
    char text[640];
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, revision, &report);
    litryn_publishing_view view = {0};
    if (r == LITRYN_OK && report.result)
    {
        r = litryn_publishing_get(report.result, &view);
    }
    const litryn_library_bank *bank = litryn_live_libraries(s->live);
    /* The faces the current publication's text is drawn in, when it is current. */
    litryn_vector faces = {0};
    const bool drawn = r == LITRYN_OK && view.font_count &&
                       litryn_live_face_uses(s->live, revision, &faces) == LITRYN_OK;
    /* The release's maths face, which `math-font` names without a \\font (LANGUAGE §6). */
    if (r == LITRYN_OK && litryn_live_release_maths(s->live))
    {
        r = JSON_PUT(",\"releaseMaths\":\"%s\"", LITRYN_MATH_RELEASE_FAMILY);
    }
    if (r == LITRYN_OK && report.result)
    {
        r = release_uses(s, &view, cap, out);
    }
    if (r == LITRYN_OK)
    {
        r = JSON_PUT(",\"assets\":[");
    }
    for (size_t i = 0; r == LITRYN_OK && i < litryn_library_bank_asset_count(bank); ++i)
    {
        const litryn_library_asset asset = litryn_library_bank_asset_at(bank, i);
        /* A source that does not resolve, or whose problems leave something out, may read what
         * is not read yet: keep the closure it may need. */
        bool used = !report.result || view.problem_count;
        for (size_t k = 0; k < view.resource_count && !used; ++k)
        {
            used = !strcmp(view.resources[k].path, asset.path);
        }
        for (size_t k = 0; k < view.font_count && !used; ++k)
        {
            used = !strcmp(view.fonts[k].path, asset.path);
        }
        used = used || !strcmp(view.cmyk_profile, asset.path) ||
               litryn_live_composed_reads(s->live, revision, asset.path);
        char hex[65];
        for (size_t b = 0; b < 32; ++b)
        {
            (void)snprintf(hex + 2 * b, 3, "%02x", asset.digest[b]);
        }
        r = JSON_PUT("%s{\"path\":", i ? "," : "");
        r = r == LITRYN_OK ? json_put_string(out, cap, asset.path) : r;
        r = r == LITRYN_OK ? JSON_PUT(",\"sha256\":\"%s\",\"size\":%zu,\"used\":%s", hex,
                                      asset.length, used ? "true" : "false")
                           : r;
        if (r == LITRYN_OK &&
            litryn_resource_path_valid((const unsigned char *)asset.path, strlen(asset.path)))
        {
            r = image_facts(s, revision, &asset, view.cmyk_profile && view.cmyk_profile[0], cap,
                            out);
        }
        else if (r == LITRYN_OK &&
                 litryn_font_path_valid((const unsigned char *)asset.path, strlen(asset.path)))
        {
            r = font_file_facts(&asset, cap, out);
            r = r == LITRYN_OK && drawn ? font_facts(&view, &faces, asset.path, cap, out) : r;
            r = r == LITRYN_OK ? JSON_PUT("}") : r;
        }
        if (r == LITRYN_OK && report.result &&
            litryn_font_path_valid((const unsigned char *)asset.path, strlen(asset.path)) &&
            math_table(asset.bytes, asset.length))
        {
            r = maths_families(&view, &asset, cap, out);
        }
        r = r == LITRYN_OK ? JSON_PUT("}") : r;
    }
    if (r == LITRYN_OK)
    {
        r = JSON_PUT("]");
    }
    /* Each file still missing or differing from its pin, its users standing in (LANGUAGE
     * "Problems and their stand-ins"): the graph's, then those only Lua in text names, found once
     * that Lua has run, by the composition; or the one that stopped the graph. */
    const litryn_publishing_dependency *composed = NULL;
    const size_t composed_count = report.outcome == LITRYN_PUBLISHING_READY
                                      ? litryn_live_composed_missing(s->live, revision, &composed)
                                      : 0;
    size_t listed = 0;
    for (size_t k = 0; r == LITRYN_OK && k < view.missing_count + composed_count + 1; ++k)
    {
        const litryn_publishing_dependency *d =
            k < view.missing_count                    ? view.missing + k
            : k < view.missing_count + composed_count ? composed + (k - view.missing_count)
            : report.outcome == LITRYN_PUBLISHING_DEPENDENCY &&
                    (report.dependency.asset ||
                     (report.dependency.include &&
                      report.dependency.kind == LITRYN_PUBLISHING_DEPENDENCY_MISSING))
                ? &report.dependency
                : NULL;
        /* A library's is its use's status; an asset is listed once. */
        bool seen = !d || !(d->asset || d->include);
        for (size_t e = 0; e < view.missing_count && k >= view.missing_count && !seen; ++e)
        {
            seen = !strcmp(view.missing[e].path, d->path);
        }
        if (seen)
        {
            continue;
        }
        r = JSON_PUT("%s{\"path\":", listed ? "," : ",\"unresolved\":[");
        r = r == LITRYN_OK ? json_put_string(out, cap, d->path) : r;
        r = r == LITRYN_OK
                ? JSON_PUT(",\"status\":\"%s\"}",
                           d->kind == LITRYN_PUBLISHING_DEPENDENCY_PIN ? "pin-differs" : "missing")
                : r;
        ++listed;
    }
    if (r == LITRYN_OK && listed)
    {
        r = JSON_PUT("]");
    }
    litryn_vector_destroy(&faces);
    litryn_publishing_report_destroy(&report);
    return r;
}

litryn_result litryn_editor_session_library_get(litryn_editor_session *s, size_t index,
                                                litryn_vector *bytes, litryn_live_resource *out)
{
    const char *path;
    const litryn_library_module *module;
    if (!s || !bytes || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_library_bank *bank = litryn_live_libraries(s->live);
    /* After the libraries, in bank order, come the files declarations locate. */
    if (index >= litryn_library_bank_count(bank) &&
        index - litryn_library_bank_count(bank) < litryn_library_bank_asset_count(bank))
    {
        const litryn_library_asset asset =
            litryn_library_bank_asset_at(bank, index - litryn_library_bank_count(bank));
        litryn_result copied = litryn_vector_init(bytes, s->allocator, 1, 1);
        if (copied == LITRYN_OK)
        {
            copied = litryn_vector_append(bytes, asset.bytes, asset.length);
        }
        if (copied != LITRYN_OK)
        {
            litryn_vector_destroy(bytes);
            return copied;
        }
        *out = (litryn_live_resource){.bytes = bytes->data, .length = bytes->length};
        memcpy(out->digest, asset.digest, sizeof(out->digest));
        return LITRYN_OK;
    }
    litryn_result r = litryn_library_bank_at(bank, index, &path, &module);
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(bytes, s->allocator, 1, 1);
    }
    if (r != LITRYN_OK)
    {
        return r;
    }
    const litryn_library_view library = litryn_library_module_view(module);
    const size_t length = litryn_source_length(library.source);
    r = litryn_vector_reserve(bytes, length + 1);
    if (r == LITRYN_OK && length)
    {
        r = litryn_source_copy(library.source, litryn_source_revision(library.source), 0, length,
                               bytes->data);
    }
    if (r == LITRYN_OK)
    {
        bytes->length = length;
        *out = (litryn_live_resource){.bytes = bytes->data, .length = length};
        memcpy(out->digest, library.digest, sizeof(out->digest));
    }
    return r;
}

litryn_result litryn_editor_session_facts(litryn_editor_session *s, litryn_u64 revision,
                                          litryn_u64 publication, size_t cap, litryn_vector *out)
{
    if (!s || !litryn_editor_session_authorized(s))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return litryn_live_facts(s->live, litryn_live_get(s->live).epoch, revision, publication, cap,
                             out);
}

/* Whether the document has a problem: Problems lists an error, not a warning, wherever it was
 * found, in the text's syntax as in its composition. The one question preflight and every export
 * ask (OUTPUT "Preflight and proof"), so the one blocks where the others refuse. */
static bool has_problem(const litryn_editor_session *s)
{
    litryn_editor_problem problems[64];
    for (size_t at = 0, got = 64; got == 64; at += got)
    {
        got = litryn_editor_session_problems_from(s, NULL, at, problems, 64);
        for (size_t i = 0; i < got; ++i)
        {
            if (problems[i].code < LITRYN_PUBLISHING_WARNING_BASE)
            {
                return true;
            }
        }
    }
    return false;
}

litryn_result litryn_editor_session_preflight(litryn_editor_session *s, litryn_u64 revision,
                                              litryn_u64 publication, litryn_native_preflight *out)
{
    if (!s || !litryn_editor_session_authorized(s))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_result r =
        litryn_live_preflight(s->live, litryn_live_get(s->live).epoch, revision, publication, out);
    /* The scene knows its own texts' problems, not a syntax error or a declaration left out. */
    if (r == LITRYN_OK && out->stories && has_problem(s))
    {
        out->blocked += !out->flags[0];
        out->flags[0] |= LITRYN_NATIVE_PROOF_PROBLEM;
    }
    return r;
}

static void put_word(unsigned char *at, litryn_u64 value)
{
    for (size_t i = 0; i < 8; ++i)
    {
        at[i] = (unsigned char)(value >> (56 - 8 * i));
    }
}

/* An output's refusal reason's or warning's place in this source as UTF-16 offsets, both SIZE_MAX
 * where it has none. */
static void output_place(const litryn_editor_session *s, litryn_u64 current,
                         litryn_authored_origin at, size_t *from, size_t *to)
{
    if (at.start == SIZE_MAX || at.source_entry || at.start > s->text->length ||
        at.length > s->text->length - at.start ||
        litryn_source_projection_to_utf16(s->projection, current, at.start, from) != LITRYN_OK ||
        litryn_source_projection_to_utf16(s->projection, current, at.start + at.length, to) !=
            LITRYN_OK)
    {
        *from = *to = SIZE_MAX;
    }
}

litryn_result litryn_editor_session_embedding_licensed(litryn_editor_session *s,
                                                       const unsigned char *digests, size_t count)
{
    if (!s || (count && !digests) || count > SIZE_MAX / 32)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_vector next = {0};
    litryn_result r = litryn_vector_init(&next, s->allocator, 1, 1);
    r = r == LITRYN_OK && count ? litryn_vector_append(&next, digests, 32 * count) : r;
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&next);
        return r;
    }
    litryn_vector_destroy(&s->licensed);
    s->licensed = next;
    return LITRYN_OK;
}

/* A proof's answer (litryn_editor_session_proof, _proof_pdfx): the file, the file after X-4's
 * warnings, or the refusal with its reasons. problems writes a document with problems as it
 * composes (litryn_live_proof_output). */
static litryn_result proof_answer(litryn_editor_session *s, litryn_u64 revision,
                                  litryn_u64 publication, bool pdf, size_t page, bool x4,
                                  int64_t time, size_t cap, bool problems, litryn_vector *out)
{
    if (!s || !litryn_editor_session_authorized(s) || !out || (!problems && has_problem(s)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_hint hints[64];
    litryn_authored_origin origins[64];
    litryn_publishing_warning warnings[64];
    uint32_t versions[64];
    litryn_live_output form = {.x4 = x4,
                               .time = time,
                               .licensed = s->licensed.data,
                               .licensed_count = s->licensed.length / 32,
                               .hints = hints,
                               .origins = origins,
                               .reasons = 64,
                               .warnings = warnings,
                               .versions = versions,
                               .warning_room = x4 ? 64 : 0};
    litryn_vector file = {0};
    litryn_result r = litryn_live_proof_output(s->live, litryn_live_get(s->live).epoch, revision,
                                               publication, pdf, page, cap, &form, problems, &file);
    const litryn_u64 current = litryn_live_get(s->live).revision;
    if (r == LITRYN_OK && !form.warning_count)
    {
        *out = file;
        return LITRYN_OK;
    }
    if (r == LITRYN_OK)
    {
        /* The file after its warnings, each at its place in this source where it has one. */
        const size_t count = form.warning_count < 64 ? form.warning_count : 64,
                     head = 16 + count * 32;
        unsigned char bytes[16 + 64 * 32] = "LTXW1";
        put_word(bytes + 8, (litryn_u64)count);
        for (size_t i = 0; i < count; ++i)
        {
            size_t from = SIZE_MAX, to = SIZE_MAX;
            output_place(s, current, warnings[i].origin, &from, &to);
            unsigned char *at = bytes + 16 + i * 32;
            put_word(at, LITRYN_PUBLISHING_WARNING_BASE + (litryn_u64)warnings[i].kind);
            put_word(at + 8, from == SIZE_MAX ? UINT64_MAX : (litryn_u64)from);
            put_word(at + 16, to == SIZE_MAX ? UINT64_MAX : (litryn_u64)to);
            put_word(at + 24, versions[i]);
        }
        litryn_vector answer;
        r = litryn_vector_init(&answer, s->allocator, 1, 1);
        r = r == LITRYN_OK && file.length > SIZE_MAX - head ? LITRYN_ERROR_LIMIT : r;
        r = r == LITRYN_OK ? litryn_vector_reserve_exact(&answer, head + file.length) : r;
        r = r == LITRYN_OK ? litryn_vector_append(&answer, bytes, head) : r;
        r = r == LITRYN_OK ? litryn_vector_append(&answer, file.data, file.length) : r;
        litryn_vector_destroy(&file);
        if (r != LITRYN_OK)
        {
            litryn_vector_destroy(&answer);
            return r;
        }
        *out = answer;
        return LITRYN_OK;
    }
    if (r != LITRYN_ERROR_INVALID_ARGUMENT || !form.count)
    {
        return r;
    }
    /* The refusal, each reason at its place in this source where it has one. */
    const size_t count = form.count < 64 ? form.count : 64;
    unsigned char bytes[8 + 64 * 24] = "LTXR1";
    for (size_t i = 0; i < count; ++i)
    {
        size_t from = SIZE_MAX, to = SIZE_MAX;
        output_place(s, current, origins[i], &from, &to);
        put_word(bytes + 8 + i * 24, LITRYN_PUBLISHING_HINT_PROBLEM_BASE + (litryn_u64)hints[i]);
        put_word(bytes + 16 + i * 24, from == SIZE_MAX ? UINT64_MAX : (litryn_u64)from);
        put_word(bytes + 24 + i * 24, to == SIZE_MAX ? UINT64_MAX : (litryn_u64)to);
    }
    litryn_vector refusal;
    r = litryn_vector_init(&refusal, s->allocator, 1, 1);
    if (r == LITRYN_OK)
    {
        r = litryn_vector_append(&refusal, bytes, 8 + count * 24);
    }
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&refusal);
        return r;
    }
    *out = refusal;
    return LITRYN_OK;
}

litryn_result litryn_editor_session_proof(litryn_editor_session *s, litryn_u64 revision,
                                          litryn_u64 publication, bool pdf, size_t page, size_t cap,
                                          bool problems, litryn_vector *out)
{
    return proof_answer(s, revision, publication, pdf, page, false, 0, cap, problems, out);
}

litryn_result litryn_editor_session_proof_pdfx(litryn_editor_session *s, litryn_u64 revision,
                                               litryn_u64 publication, int64_t time, size_t cap,
                                               bool problems, litryn_vector *out)
{
    return proof_answer(s, revision, publication, true, SIZE_MAX, true, time, cap, problems, out);
}

litryn_result litryn_editor_session_proof_reflowable(litryn_editor_session *s, litryn_u64 revision,
                                                     litryn_u64 publication, bool epub,
                                                     int64_t time, const char *title, size_t cap,
                                                     bool problems, litryn_vector *out)
{
    if (!s || !litryn_editor_session_authorized(s) || !out || (!problems && has_problem(s)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t as_text = 0;
    litryn_vector file = {0};
    litryn_result r =
        litryn_live_reflowable(s->live, litryn_live_get(s->live).epoch, revision, publication, epub,
                               time, title, cap, problems, &as_text, &file);
    if (r != LITRYN_OK)
    {
        return r;
    }
    /* The archive after what it holds as text only, so no picture is lost unsaid. */
    unsigned char head[16] = "LTXA1";
    put_word(head + 8, (litryn_u64)as_text);
    litryn_vector answer;
    r = litryn_vector_init(&answer, s->allocator, 1, 1);
    r = r == LITRYN_OK && file.length > SIZE_MAX - sizeof(head) ? LITRYN_ERROR_LIMIT : r;
    r = r == LITRYN_OK ? litryn_vector_reserve_exact(&answer, sizeof(head) + file.length) : r;
    r = r == LITRYN_OK ? litryn_vector_append(&answer, head, sizeof(head)) : r;
    r = r == LITRYN_OK ? litryn_vector_append(&answer, file.data, file.length) : r;
    litryn_vector_destroy(&file);
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&answer);
        return r;
    }
    *out = answer;
    return LITRYN_OK;
}
