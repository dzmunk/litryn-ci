#include "composed_problems.h"
#include "document_problems.h"
#include <stdlib.h>
#include <string.h>

#define TRY(x) \
    do \
    { \
        const litryn_result try_status_ = (x); \
        if (try_status_ != LITRYN_OK) \
            return try_status_; \
    } while (0)

static const litryn_authored_origin nowhere = {.start = SIZE_MAX};

/* Keeps of what is told once in a document the first (litryn_publishing_problem.once): how many
 * stay. */
static size_t once_each(litryn_publishing_problem *problems, size_t count)
{
    size_t kept = 0;
    for (size_t i = 0; i < count; ++i)
    {
        size_t k = problems[i].once ? 0 : kept;
        while (k < kept && problems[k].once != problems[i].once)
        {
            ++k;
        }
        if (k == kept)
        {
            problems[kept++] = problems[i];
        }
    }
    return kept;
}

/* What the pages stood in for. */
static litryn_result stood_in(litryn_allocator allocator, const litryn_publishing_view *graph,
                              const litryn_native_publication *publication, litryn_vector *out)
{
    litryn_vector stood;
    TRY(litryn_vector_init(&stood, allocator, sizeof(litryn_publishing_problem),
                           _Alignof(litryn_publishing_problem)));
    litryn_result r = litryn_native_publication_stand_ins(publication, &stood);
    stood.length = once_each(stood.data, stood.length);
    r = r == LITRYN_OK ? litryn_problems_left_out(graph, stood.data, stood.length, out) : r;
    litryn_vector_destroy(&stood);
    return r;
}

static litryn_result meant(const litryn_vector *issues, litryn_vector *out)
{
    const litryn_semantic_issue *issue = issues->data;
    for (size_t i = 0; i < issues->length; ++i)
    {
        TRY(litryn_problems_meant(&issue[i], out));
    }
    return LITRYN_OK;
}

static litryn_result of_texts(litryn_allocator allocator,
                              const litryn_native_publication *publication, litryn_vector *out)
{
    litryn_vector issues;
    TRY(litryn_vector_init(&issues, allocator, sizeof(litryn_semantic_issue),
                           _Alignof(litryn_semantic_issue)));
    litryn_result r = litryn_native_publication_issues(publication, &issues);
    r = r == LITRYN_OK ? meant(&issues, out) : r;
    litryn_vector_destroy(&issues);
    return r;
}

/* The graph warned of authored figures without a picture: a generated one belongs to its call. */
static litryn_result pictureless(const litryn_semantic_index *semantics, litryn_vector *out)
{
    litryn_semantic_cursor figures =
        litryn_semantic_from(semantics, 0, 1u << LITRYN_SEMANTIC_FIGURE);
    const litryn_semantic_entry *figure =
        semantics->pictureless ? litryn_semantic_next(&figures) : NULL;
    for (; figure; figure = litryn_semantic_next(&figures))
    {
        if (figure->generated && figure->pictureless)
        {
            TRY(litryn_problems_warned(
                (litryn_publishing_warning){.kind = LITRYN_PUBLISHING_WARNING_NO_PICTURE,
                                            .origin = litryn_semantic_origin(semantics, figure)},
                out));
        }
    }
    return LITRYN_OK;
}

/* What a placement prints a picture at along the axis it prints less at, where that is not sharp;
 * SIZE_MAX for any other, and for one left out of output. */
static size_t unsharp_ppi(const litryn_native_image_use *use)
{
    const litryn_u32 least = use->ppi[0] < use->ppi[1] ? use->ppi[0] : use->ppi[1];
    return use->omitted || least >= LITRYN_PUBLISHING_LOW_PPI ? SIZE_MAX : least;
}

/* By file, and of one file the placement that prints it at least, the first of those in the order
 * of the pages. */
static int by_file(const void *left, const void *right)
{
    const litryn_native_image_use *a = left;
    const litryn_native_image_use *b = right;
    const int file = memcmp(a->digest, b->digest, sizeof(a->digest));
    const size_t x[] = {unsharp_ppi(a), a->page, a->source};
    const size_t y[] = {unsharp_ppi(b), b->page, b->source};
    size_t i = 0;
    while (i < sizeof(x) / sizeof(x[0]) - 1 && x[i] == y[i])
    {
        ++i;
    }
    return file ? file : (x[i] > y[i]) - (x[i] < y[i]);
}

/* Keeps of the pictures placed those printed past what their pixels print sharply
 * (LITRYN_PUBLISHING_LOW_PPI), each file once, at its lowest placement: how many, in the order of
 * their digests. */
static size_t unsharp_files(litryn_native_image_use *uses, size_t count)
{
    size_t low = 0;
    for (size_t i = 0; i < count; ++i)
    {
        uses[low] = uses[i];
        low += unsharp_ppi(&uses[i]) != SIZE_MAX;
    }
    if (low)
    {
        qsort(uses, low, sizeof(*uses), by_file);
    }
    size_t files = 0;
    for (size_t i = 0; i < low; ++i)
    {
        if (!files || memcmp(uses[files - 1].digest, uses[i].digest, sizeof(uses->digest)))
        {
            uses[files++] = uses[i];
        }
    }
    return files;
}

static int of_file(const void *digest, const void *use)
{
    return memcmp(digest, ((const litryn_native_image_use *)use)->digest,
                  sizeof(((const litryn_native_image_use *)use)->digest));
}

/* Which of `count` files in the order of their digests `digest` is; `count` for none. */
static size_t file_among(const litryn_native_image_use *files, size_t count,
                         const unsigned char *digest)
{
    const litryn_native_image_use *file = bsearch(digest, files, count, sizeof(*files), of_file);
    return file ? (size_t)(file - files) : count;
}

/* Tells of each of `count` files what it prints at, its path and where it is named: at the \image
 * of its lowest placement, when that is a page tree's, else at the first that names it. Nowhere for
 * one only a figure shows. */
static void name_files(const litryn_publishing_view *graph, const litryn_native_image_use *files,
                       size_t count, litryn_document_problem *told)
{
    for (size_t i = 0; i < count; ++i)
    {
        told[i].ppi = (litryn_u32)unsharp_ppi(&files[i]);
    }
    for (size_t k = 0; k < graph->image_count; ++k)
    {
        const litryn_publishing_image *image = &graph->images[k];
        const size_t i = file_among(files, count, graph->resources[image->resource].digest);
        if (i < count && image->file.length &&
            (told[i].at == SIZE_MAX || files[i].source == graph->graphic_count + k))
        {
            told[i].origin = image->file;
            told[i].at = image->file.start;
            told[i].length = image->file.length;
        }
    }
    for (size_t k = 0; k < graph->resource_count; ++k)
    {
        const size_t i = file_among(files, count, graph->resources[k].digest);
        if (i < count && !told[i].label[0] && !graph->resources[k].pdf_page)
        {
            told[i].label = graph->resources[k].path;
        }
    }
}

/* Warns of each file printed past what its pixels print sharply. */
static litryn_result unsharp(litryn_allocator allocator, const litryn_native_scene *scene,
                             const litryn_publishing_view *graph, litryn_vector *out)
{
    litryn_vector uses = {0};
    TRY(litryn_native_scene_image_uses(scene, allocator, 0, SIZE_MAX, &uses));
    const size_t count = unsharp_files(uses.data, uses.length);
    const size_t first = out->length;
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        r = litryn_problems_warned(
            (litryn_publishing_warning){.kind = LITRYN_PUBLISHING_WARNING_LOW_RESOLUTION,
                                        .origin = nowhere},
            out);
    }
    if (r == LITRYN_OK && count)
    {
        name_files(graph, uses.data, count, (litryn_document_problem *)out->data + first);
    }
    litryn_vector_destroy(&uses);
    return r;
}

/* Warns at each of `count` places the layout tells; one without bytes is of no text written. */
static litryn_result warn_at(litryn_publishing_warning_kind kind,
                             const litryn_authored_origin *places, size_t count, litryn_vector *out)
{
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_publishing_warning warning = {
            .kind = kind, .origin = places[i].length ? places[i] : nowhere};
        TRY(litryn_problems_warned(warning, out));
    }
    return LITRYN_OK;
}

/* What the layout of the texts met. */
static litryn_result laid_out(const litryn_text_layout_report *laid, litryn_vector *out)
{
    /* Runs not hyphenated for want of patterns, each where it stands: none in the release, or none
     * to be had until the host retries. */
    TRY(warn_at(LITRYN_PUBLISHING_WARNING_NO_PATTERNS, laid->unpatterned_origins,
                laid->unpatterned_origin_count, out));
    TRY(warn_at(LITRYN_PUBLISHING_WARNING_PATTERNS_UNAVAILABLE, laid->unloaded_origins,
                laid->unloaded_origin_count, out));
    /* Text whose script's word list could not be had, at its script's first run. */
    TRY(warn_at(LITRYN_PUBLISHING_WARNING_UNDIVIDED, laid->undivided_origins,
                laid->undivided_origin_count, out));
    /* Han text set in the default region's face, at each run. */
    TRY(warn_at(LITRYN_PUBLISHING_WARNING_REGION_DEFAULT, laid->regional_origins,
                laid->regional_origin_count, out));
    TRY(warn_at(LITRYN_PUBLISHING_WARNING_ALIGNMENT_UNSETTLED, &laid->unsettled_alignment,
                laid->unsettled_alignment.length != 0, out));
    /* Paragraphs set with lines beyond their tolerance, at a line of each. */
    for (size_t i = 0; i < laid->tolerance_line_count; ++i)
    {
        const litryn_tolerance_line *line = &laid->tolerance_lines[i];
        TRY(warn_at(line->overfull ? LITRYN_PUBLISHING_WARNING_OVERFULL
                                   : LITRYN_PUBLISHING_WARNING_TOLERANCE,
                    &line->origin, 1, out));
    }
    return LITRYN_OK;
}

litryn_result litryn_problems_composed(litryn_allocator allocator,
                                       const litryn_publication_compiled *compiled,
                                       const litryn_publication_compile_report *report,
                                       litryn_vector *out)
{
    const litryn_semantic_index *semantics = litryn_publication_semantics(compiled);
    litryn_publishing_view graph;
    TRY(litryn_publishing_get(compiled->graph, &graph));
    TRY(litryn_problems_of_graph(&graph, semantics, out));
    TRY(stood_in(allocator, &graph, compiled->publication, out));
    TRY(of_texts(allocator, compiled->publication, out));
    TRY(meant(&report->unlabelled, out));
    TRY(pictureless(semantics, out));
    TRY(unsharp(allocator, litryn_native_publication_scene(compiled->publication), &graph, out));
    TRY(laid_out(&report->produced.total.layout, out));
    /* Objects in text whose wraps did not settle: the last composition is shown. */
    return warn_at(LITRYN_PUBLISHING_WARNING_WRAP_UNSETTLED, &report->unsettled,
                   report->wraps_unsettled, out);
}
