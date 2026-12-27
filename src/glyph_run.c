#include "glyph_run.h"
#include <string.h>

#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)
#define REQUIRE(test) \
    do \
    { \
        if (!(test)) \
            return LITRYN_ERROR_INVALID_ARGUMENT; \
    } while (0)

/* Packing in one pass into a scratch's room (litryn_glyph_run_scratch): the packed records and
 * what they keep beside them, spacing and wide records, faces and scales, numbered as written. */
typedef struct packer
{
    size_t spacing, wide_clusters, wide_glyphs, faces, scales, last_face, last_scale;
    litryn_u64 face[LITRYN_GLYPH_RUN_TABLE];
    litryn_u64 scale[2 * LITRYN_GLYPH_RUN_TABLE];
    litryn_glyph_run_cluster *clusters;
    litryn_glyph_run_glyph *glyphs;
    litryn_glyph_run_spacing *spacing_at;
    litryn_glyph_geometry_cluster *wide_clusters_at;
    litryn_glyph_geometry_glyph *wide_glyphs_at;
} packer;

static bool narrow32(litryn_layout_unit v)
{
    return v >= INT32_MIN && v <= INT32_MAX;
}

/* Whether v is a 40-bit signed number: a high byte and a low word. */
static bool narrow40(litryn_layout_unit v)
{
    return v >= -(INT64_C(1) << 39) && v < (INT64_C(1) << 39);
}

static litryn_u32 low32(litryn_layout_unit v)
{
    return (litryn_u32)((litryn_u64)v & UINT32_MAX);
}

static signed char high8(litryn_layout_unit v)
{
    return (signed char)((v - (litryn_layout_unit)low32(v)) / INT64_C(4294967296));
}

static litryn_result difference(litryn_layout_unit a, litryn_layout_unit b, litryn_layout_unit *out)
{
    if ((b > 0 && a < INT64_MIN + b) || (b < 0 && a > INT64_MAX + b))
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = a - b;
    return LITRYN_OK;
}

/* The entry of a face in the packer's table, added when new; SIZE_MAX when the table is full. */
static size_t face_entry(packer *k, litryn_u64 face)
{
    if (k->last_face < k->faces && k->face[k->last_face] == face)
    {
        return k->last_face;
    }
    for (size_t i = 0; i < k->faces; ++i)
    {
        if (k->face[i] == face)
        {
            return k->last_face = i;
        }
    }
    if (k->faces == LITRYN_GLYPH_RUN_TABLE)
    {
        return SIZE_MAX;
    }
    k->face[k->faces] = face;
    return k->last_face = k->faces++;
}

/* The entry of a horizontal scale in the packer's table, as face_entry. */
static size_t scale_entry(packer *k, litryn_u64 numerator, litryn_u64 denominator)
{
    if (k->last_scale < k->scales && k->scale[2 * k->last_scale] == numerator &&
        k->scale[2 * k->last_scale + 1] == denominator)
    {
        return k->last_scale;
    }
    for (size_t i = 0; i < k->scales; ++i)
    {
        if (k->scale[2 * i] == numerator && k->scale[2 * i + 1] == denominator)
        {
            return k->last_scale = i;
        }
    }
    if (k->scales == LITRYN_GLYPH_RUN_TABLE)
    {
        return SIZE_MAX;
    }
    k->scale[2 * k->scales] = numerator;
    k->scale[2 * k->scales + 1] = denominator;
    return k->last_scale = k->scales++;
}

/* Cluster x of a line placed at `at`, made relative and packed at `out`, kept whole when it must
 * be. */
static litryn_result pack_cluster(packer *k, const litryn_glyph_geometry_cluster *x,
                                  const litryn_glyph_run_place *at, size_t source,
                                  litryn_glyph_run_cluster *out)
{
    REQUIRE(x->page == at->page && x->line == at->line && x->source_cluster >= source &&
            x->first_glyph >= at->first_glyph);
    litryn_glyph_geometry_cluster rel = *x;
    TRY(difference(x->inline_start, at->inline_origin, &rel.inline_start));
    TRY(difference(x->inline_end, at->inline_origin, &rel.inline_end));
    rel.source_cluster = (litryn_u32)(x->source_cluster - source);
    rel.first_glyph = (litryn_u32)(x->first_glyph - at->first_glyph);
    rel.page = rel.line = 0;
    litryn_layout_unit width = 0;
    const bool narrow = narrow40(rel.inline_start) && narrow32(x->shape_advance) &&
                        difference(rel.inline_end, rel.inline_start, &width) == LITRYN_OK &&
                        narrow32(width) && rel.visual_ordinal <= UINT16_MAX &&
                        rel.first_glyph <= UINT16_MAX && rel.glyph_count <= UINT16_MAX;
    if (!narrow)
    {
        k->wide_clusters_at[k->wide_clusters] = rel;
        *out = (litryn_glyph_run_cluster){.flags = LITRYN_GLYPH_RUN_WIDE,
                                          .extra = (litryn_u32)k->wide_clusters++};
        return LITRYN_OK;
    }
    const bool spaced = x->word_space_delta || x->tracking_delta || x->fixed_tracking ||
                        x->desired_word_space || x->desired_letter_spacing || x->math_glue_delta;
    *out = (litryn_glyph_run_cluster){
        .inline_start = low32(rel.inline_start),
        .inline_start_high = high8(rel.inline_start),
        .width = (int32_t)width,
        .shape_advance = (int32_t)x->shape_advance,
        .source_cluster = rel.source_cluster,
        .extra = spaced ? (litryn_u32)k->spacing : 0,
        .visual_ordinal = (uint16_t)rel.visual_ordinal,
        .first_glyph = (uint16_t)rel.first_glyph,
        .glyph_count = (uint16_t)rel.glyph_count,
        .flags = (unsigned char)((x->suppressed ? LITRYN_GLYPH_RUN_SUPPRESSED : 0u) |
                                 (x->display_empty ? LITRYN_GLYPH_RUN_EMPTY : 0u) |
                                 (spaced ? LITRYN_GLYPH_RUN_SPACING : 0u))};
    if (spaced)
    {
        k->spacing_at[k->spacing++] =
            (litryn_glyph_run_spacing){.word_space_delta = x->word_space_delta,
                                       .tracking_delta = x->tracking_delta,
                                       .fixed_tracking = x->fixed_tracking,
                                       .desired_word_space = x->desired_word_space,
                                       .desired_letter_spacing = x->desired_letter_spacing,
                                       .math_glue_delta = x->math_glue_delta};
    }
    return LITRYN_OK;
}

/* Glyph x of a line placed at `at`, as pack_cluster packs a cluster. */
static litryn_result pack_glyph(packer *k, const litryn_glyph_geometry_glyph *x,
                                const litryn_glyph_run_place *at, size_t source_cluster,
                                size_t source_glyph, litryn_glyph_run_glyph *out)
{
    REQUIRE(x->page == at->page && x->line == at->line && x->source_cluster >= source_cluster &&
            x->source_glyph >= source_glyph && x->cluster >= at->first_cluster);
    litryn_layout_unit inline_origin;
    litryn_layout_unit block_origin;
    TRY(difference(x->inline_origin, at->inline_origin, &inline_origin));
    TRY(difference(x->block_origin, at->baseline, &block_origin));
    const litryn_u32 cluster = (litryn_u32)(x->cluster - at->first_cluster);
    const size_t face = face_entry(k, x->face.value);
    const size_t scaled =
        scale_entry(k, x->horizontal_scale_numerator, x->horizontal_scale_denominator);
    const bool narrow = face != SIZE_MAX && scaled != SIZE_MAX && narrow40(inline_origin) &&
                        narrow40(block_origin) && narrow32(x->inline_advance) &&
                        narrow32(x->block_advance) && cluster <= UINT16_MAX;
    if (!narrow)
    {
        litryn_glyph_geometry_glyph rel = *x;
        rel.inline_origin = inline_origin;
        rel.block_origin = block_origin;
        rel.source_cluster = (litryn_u32)(x->source_cluster - source_cluster);
        rel.source_glyph = (litryn_u32)(x->source_glyph - source_glyph);
        rel.cluster = cluster;
        rel.page = rel.line = 0;
        k->wide_glyphs_at[k->wide_glyphs] = rel;
        *out = (litryn_glyph_run_glyph){.face = LITRYN_GLYPH_RUN_TABLE,
                                        .source_glyph = (litryn_u32)k->wide_glyphs++};
        return LITRYN_OK;
    }
    *out =
        (litryn_glyph_run_glyph){.inline_origin = low32(inline_origin),
                                 .inline_origin_high = high8(inline_origin),
                                 .block_origin = low32(block_origin),
                                 .block_origin_high = high8(block_origin),
                                 .inline_advance = (int32_t)x->inline_advance,
                                 .block_advance = (int32_t)x->block_advance,
                                 .source_glyph = (litryn_u32)(x->source_glyph - source_glyph),
                                 .source_cluster = (litryn_u32)(x->source_cluster - source_cluster),
                                 .glyph = x->glyph,
                                 .cluster = (uint16_t)cluster,
                                 .face = (unsigned char)face,
                                 .scale = (unsigned char)scaled};
    return LITRYN_OK;
}

/* Bytes for `n` records of `size` at `alignment` after `*at` bytes, added to *at. */
static litryn_result place(size_t *at, size_t n, size_t size, size_t alignment, size_t *offset)
{
    const size_t aligned = (*at + alignment - 1) / alignment * alignment;
    if (aligned < *at || (size && n > (SIZE_MAX - aligned) / size))
    {
        return LITRYN_ERROR_LIMIT;
    }
    *offset = aligned;
    *at = aligned + n * size;
    return LITRYN_OK;
}

/* The scratch's room for runs of `clusters` and `glyphs` records, grown when short; the packer
 * pointing into it. */
static litryn_result room(litryn_glyph_run_scratch *x, size_t clusters, size_t glyphs, packer *k)
{
    size_t bytes = 0;
    size_t at[5];
    TRY(place(&bytes, clusters, sizeof(litryn_glyph_run_cluster),
              _Alignof(litryn_glyph_run_cluster), &at[0]));
    TRY(place(&bytes, glyphs, sizeof(litryn_glyph_run_glyph), _Alignof(litryn_glyph_run_glyph),
              &at[1]));
    TRY(place(&bytes, clusters, sizeof(litryn_glyph_run_spacing),
              _Alignof(litryn_glyph_run_spacing), &at[2]));
    TRY(place(&bytes, clusters, sizeof(litryn_glyph_geometry_cluster),
              _Alignof(litryn_glyph_geometry_cluster), &at[3]));
    TRY(place(&bytes, glyphs, sizeof(litryn_glyph_geometry_glyph),
              _Alignof(litryn_glyph_geometry_glyph), &at[4]));
    if (bytes > x->bytes)
    {
        litryn_glyph_run_scratch_release(x);
        TRY(litryn_allocate(x->allocator, bytes, _Alignof(litryn_glyph_geometry_cluster),
                            (void **)&x->room));
        x->bytes = bytes;
    }
    k->clusters = (void *)(x->room + at[0]);
    k->glyphs = (void *)(x->room + at[1]);
    k->spacing_at = (void *)(x->room + at[2]);
    k->wide_clusters_at = (void *)(x->room + at[3]);
    k->wide_glyphs_at = (void *)(x->room + at[4]);
    return LITRYN_OK;
}

void litryn_glyph_run_scratch_release(litryn_glyph_run_scratch *x)
{
    litryn_deallocate(x->allocator, x->room, x->bytes, _Alignof(litryn_glyph_geometry_cluster));
    x->room = NULL;
    x->bytes = 0;
}

/* Copies `n` records of `size` to `offset` in block, when there are any. */
static void put(unsigned char *block, size_t offset, const void *from, size_t n, size_t size)
{
    if (n)
    {
        memcpy(block + offset, from, n * size);
    }
}

litryn_result litryn_glyph_run_make(litryn_allocator a, litryn_record_ids *ids,
                                    const litryn_glyph_run_input *lines, size_t count, bool turned,
                                    litryn_glyph_run_scratch *scratch, litryn_glyph_run **out)
{
    REQUIRE(lines && out && scratch && count && count <= LITRYN_GLYPH_RUN_LINES &&
            litryn_allocator_is_valid(a) && litryn_allocator_is_valid(scratch->allocator));
    size_t clusters = 0;
    size_t glyphs = 0;
    const size_t source_cluster = lines[0].place.source_cluster;
    const size_t source_glyph = lines[0].place.source_glyph;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_glyph_run_input *in = &lines[i];
        REQUIRE((!in->cluster_count || in->clusters) && (!in->glyph_count || in->glyphs) &&
                (!turned || !in->glyph_count || in->turns) &&
                in->place.source_cluster == source_cluster &&
                in->place.source_glyph == source_glyph);
        if (in->cluster_count > UINT32_MAX - clusters || in->glyph_count > UINT32_MAX - glyphs)
        {
            return LITRYN_ERROR_LIMIT;
        }
        clusters += in->cluster_count;
        glyphs += in->glyph_count;
    }
    packer k = {.last_face = SIZE_MAX, .last_scale = SIZE_MAX};
    TRY(room(scratch, clusters, glyphs, &k));
    for (size_t i = 0, c_at = 0, g_at = 0; i < count; ++i)
    {
        const litryn_glyph_run_input *in = &lines[i];
        for (size_t c = 0; c < in->cluster_count; ++c)
        {
            TRY(pack_cluster(&k, &in->clusters[c], &in->place, source_cluster,
                             &k.clusters[c_at++]));
        }
        for (size_t g = 0; g < in->glyph_count; ++g)
        {
            TRY(pack_glyph(&k, &in->glyphs[g], &in->place, source_cluster, source_glyph,
                           &k.glyphs[g_at++]));
        }
    }
    size_t bytes = sizeof(litryn_glyph_run);
    size_t at[9];
    TRY(place(&bytes, count, sizeof(litryn_glyph_run_line), _Alignof(litryn_glyph_run_line),
              &at[0]));
    TRY(place(&bytes, clusters, sizeof(litryn_glyph_run_cluster),
              _Alignof(litryn_glyph_run_cluster), &at[1]));
    TRY(place(&bytes, glyphs, sizeof(litryn_glyph_run_glyph), _Alignof(litryn_glyph_run_glyph),
              &at[2]));
    TRY(place(&bytes, k.spacing, sizeof(litryn_glyph_run_spacing),
              _Alignof(litryn_glyph_run_spacing), &at[3]));
    TRY(place(&bytes, k.wide_clusters, sizeof(litryn_glyph_geometry_cluster),
              _Alignof(litryn_glyph_geometry_cluster), &at[4]));
    TRY(place(&bytes, k.wide_glyphs, sizeof(litryn_glyph_geometry_glyph),
              _Alignof(litryn_glyph_geometry_glyph), &at[5]));
    TRY(place(&bytes, k.faces, sizeof(litryn_u64), _Alignof(litryn_u64), &at[6]));
    TRY(place(&bytes, 2 * k.scales, sizeof(litryn_u64), _Alignof(litryn_u64), &at[7]));
    TRY(place(&bytes, turned ? glyphs : 0, sizeof(litryn_glyph_turn), _Alignof(litryn_glyph_turn),
              &at[8]));
    if (ids && ids->next == UINT64_MAX)
    {
        return LITRYN_ERROR_LIMIT; /* Refused before anything is made. */
    }
    unsigned char *block = NULL;
    TRY(litryn_allocate(a, bytes, _Alignof(litryn_glyph_run), (void **)&block));
    litryn_u64 id = 0;
    (void)litryn_record_id_take(ids, &id); /* Cannot refuse: checked above. */
    litryn_glyph_run *r = (litryn_glyph_run *)(void *)block;
    *r = (litryn_glyph_run){.allocator = a,
                            .references = 1,
                            .bytes = bytes,
                            .id = id,
                            .line_count = count,
                            .cluster_count = clusters,
                            .glyph_count = glyphs,
                            .shape = litryn_glyph_run_shape(lines, count),
                            .lines = (const void *)(block + at[0]),
                            .clusters = (const void *)(block + at[1]),
                            .glyphs = (const void *)(block + at[2]),
                            .spacing = (const void *)(block + at[3]),
                            .wide_clusters = (const void *)(block + at[4]),
                            .wide_glyphs = (const void *)(block + at[5]),
                            .faces = (const void *)(block + at[6]),
                            .scales = (const void *)(block + at[7]),
                            .turns = turned ? (const void *)(block + at[8]) : NULL,
                            .spacing_count = k.spacing,
                            .wide_clusters_count = k.wide_clusters,
                            .wide_glyphs_count = k.wide_glyphs,
                            .face_count = k.faces,
                            .scale_count = k.scales};
    put(block, at[1], k.clusters, clusters, sizeof(litryn_glyph_run_cluster));
    put(block, at[2], k.glyphs, glyphs, sizeof(litryn_glyph_run_glyph));
    put(block, at[3], k.spacing_at, k.spacing, sizeof(litryn_glyph_run_spacing));
    put(block, at[4], k.wide_clusters_at, k.wide_clusters, sizeof(litryn_glyph_geometry_cluster));
    put(block, at[5], k.wide_glyphs_at, k.wide_glyphs, sizeof(litryn_glyph_geometry_glyph));
    put(block, at[6], k.face, k.faces, sizeof(litryn_u64));
    put(block, at[7], k.scale, 2 * k.scales, sizeof(litryn_u64));
    litryn_glyph_run_line *line = (litryn_glyph_run_line *)(void *)(block + at[0]);
    size_t first_cluster = 0;
    size_t first_glyph = 0;
    for (size_t i = 0; i < count; ++i)
    {
        line[i] = (litryn_glyph_run_line){.first_cluster = (litryn_u32)first_cluster,
                                          .cluster_count = (litryn_u32)lines[i].cluster_count,
                                          .first_glyph = (litryn_u32)first_glyph,
                                          .glyph_count = (litryn_u32)lines[i].glyph_count};
        if (turned)
        {
            put(block, at[8] + first_glyph * sizeof(litryn_glyph_turn), lines[i].turns,
                lines[i].glyph_count, sizeof(litryn_glyph_turn));
        }
        first_cluster += lines[i].cluster_count;
        first_glyph += lines[i].glyph_count;
    }
    *out = r;
    return LITRYN_OK;
}

void litryn_glyph_run_retain(litryn_glyph_run *r)
{
    ++r->references;
}

static litryn_u64 mix(litryn_u64 h, litryn_u64 x)
{
    h ^= x + UINT64_C(0x9e3779b97f4a7c15) + (h << 6) + (h >> 2);
    return h;
}

litryn_u64 litryn_glyph_run_shape(const litryn_glyph_run_input *lines, size_t count)
{
    litryn_u64 h = count;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_glyph_run_input *in = &lines[i];
        h = mix(h, in->cluster_count);
        h = mix(h, in->glyph_count);
        if (in->glyph_count)
        {
            h = mix(h, in->glyphs[0].glyph);
            h = mix(h, in->glyphs[in->glyph_count - 1].glyph);
        }
        if (in->cluster_count)
        {
            h = mix(h, (litryn_u64)(in->clusters[in->cluster_count - 1].inline_end -
                                    in->place.inline_origin));
        }
    }
    return h;
}

static bool same_cluster(const litryn_glyph_geometry_cluster *x,
                         const litryn_glyph_geometry_cluster *y)
{
    return x->source_cluster == y->source_cluster && x->page == y->page && x->line == y->line &&
           x->visual_ordinal == y->visual_ordinal && x->inline_start == y->inline_start &&
           x->inline_end == y->inline_end && x->shape_advance == y->shape_advance &&
           x->word_space_delta == y->word_space_delta && x->math_glue_delta == y->math_glue_delta &&
           x->tracking_delta == y->tracking_delta && x->fixed_tracking == y->fixed_tracking &&
           x->desired_word_space == y->desired_word_space &&
           x->desired_letter_spacing == y->desired_letter_spacing &&
           x->suppressed == y->suppressed && x->display_empty == y->display_empty &&
           x->first_glyph == y->first_glyph && x->glyph_count == y->glyph_count;
}

static bool same_glyph(const litryn_glyph_geometry_glyph *x, const litryn_glyph_geometry_glyph *y)
{
    return x->source_glyph == y->source_glyph && x->source_cluster == y->source_cluster &&
           x->page == y->page && x->line == y->line && x->cluster == y->cluster &&
           x->glyph == y->glyph && x->face.value == y->face.value &&
           x->horizontal_scale_numerator == y->horizontal_scale_numerator &&
           x->horizontal_scale_denominator == y->horizontal_scale_denominator &&
           x->inline_origin == y->inline_origin && x->block_origin == y->block_origin &&
           x->inline_advance == y->inline_advance && x->block_advance == y->block_advance;
}

static bool same_turn(litryn_glyph_turn x, litryn_glyph_turn y)
{
    return !memcmp(&x, &y, sizeof(x));
}

bool litryn_glyph_run_equal(const litryn_glyph_run *a, const litryn_glyph_run *b)
{
    if (a->line_count != b->line_count || a->shape != b->shape ||
        (a->turns != NULL) != (b->turns != NULL))
    {
        return false;
    }
    const litryn_glyph_run_place at = {0};
    for (size_t k = 0; k < a->line_count; ++k)
    {
        if (a->lines[k].cluster_count != b->lines[k].cluster_count ||
            a->lines[k].glyph_count != b->lines[k].glyph_count)
        {
            return false;
        }
        for (size_t i = 0; i < a->lines[k].cluster_count; ++i)
        {
            const litryn_glyph_geometry_cluster x = litryn_glyph_run_cluster_at(a, k, i, at);
            const litryn_glyph_geometry_cluster y = litryn_glyph_run_cluster_at(b, k, i, at);
            if (!same_cluster(&x, &y))
            {
                return false;
            }
        }
        for (size_t i = 0; i < a->lines[k].glyph_count; ++i)
        {
            const litryn_glyph_geometry_glyph x = litryn_glyph_run_glyph_at(a, k, i, at);
            const litryn_glyph_geometry_glyph y = litryn_glyph_run_glyph_at(b, k, i, at);
            if (!same_glyph(&x, &y) || (a->turns && !same_turn(litryn_glyph_run_turn_at(a, k, i),
                                                               litryn_glyph_run_turn_at(b, k, i))))
            {
                return false;
            }
        }
    }
    return true;
}

void litryn_glyph_run_release(litryn_glyph_run *r)
{
    if (r && !--r->references)
    {
        litryn_deallocate(r->allocator, r, r->bytes, _Alignof(litryn_glyph_run));
    }
}
