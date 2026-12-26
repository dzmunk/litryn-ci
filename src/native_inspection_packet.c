#include "native_inspection_packet.h"
#include "native_packet_bindings.h"
#include "turn_map.h"
#include <stddef.h>
#include <string.h>

#define HEADER 136u
#define LINE_BOX 56u
#define PAGE 64u
#define CELL 96u
#define BEND 64u /* A turned cell's bend: axes, place and anchor, eight i64. */
#define BENT_FLAG 1024u
#define CONTINUATION_FLAG 2048u
#define CONTINUED_FLAG 4096u
#define OPENING_FLAG 8192u
#define JOINED_BEFORE_FLAG 16384u
#define JOINED_AFTER_FLAG 32768u
#define UNITS_SHIFT 16u /* litryn_native_edit_cell.units, four bits. */
#define PARAGRAPH_START_FLAG (1u << 20)
#define REGION 104u
#define TRY(x) \
    do \
    { \
        litryn_result s_ = (x); \
        if (s_ != LITRYN_OK) \
            return s_; \
    } while (0)

static void put(unsigned char *p, litryn_u64 v)
{
    for (unsigned i = 0; i < 8; ++i)
    {
        p[i] = (unsigned char)(v & 255u);
        v >>= 8;
    }
}

static litryn_u64 get(const unsigned char *p)
{
    litryn_u64 v = 0;
    for (unsigned i = 8; i; --i)
    {
        v = (v << 8) | p[i - 1];
    }
    return v;
}

static litryn_i64 signed_value(litryn_u64 v)
{
    return v <= INT64_MAX ? (litryn_i64)v : -1 - (litryn_i64)(UINT64_MAX - v);
}

static void put_bend(unsigned char *p, const litryn_native_edit_bend *b)
{
    const litryn_i64 v[8] = {b->axes[0],  b->axes[1],  b->axes[2],   b->axes[3],
                             b->place[0], b->place[1], b->anchor[0], b->anchor[1]};
    for (size_t k = 0; k < 8; ++k)
    {
        put(p + k * 8, (litryn_u64)v[k]);
    }
}

static void get_bend(const unsigned char *p, litryn_native_edit_bend *b)
{
    for (size_t k = 0; k < 4; ++k)
    {
        b->axes[k] = signed_value(get(p + k * 8));
    }
    for (size_t k = 0; k < 2; ++k)
    {
        b->place[k] = signed_value(get(p + 32 + k * 8));
        b->anchor[k] = signed_value(get(p + 48 + k * 8));
    }
}

static litryn_result add(size_t *n, size_t count, size_t width, size_t limit)
{
    if (*n > limit || count > (limit - *n) / width)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *n += count * width;
    return LITRYN_OK;
}

/* The records the encoders read, in the inspection's and the index's chunks, and the page entries
 * their line box reads walked past (litryn_page_lines_find). */
typedef struct readers
{
    litryn_inspection_reader inspection;
    litryn_native_edit_reader edit;
    size_t walked;
} readers;

/* Line `line`'s box: the descriptors' own, or from their page lines, sought from page `near`
 * (the line's page when the caller knows it, so the box is read without a search). */
static litryn_line_box line_box(const litryn_inspection_descriptors *d, readers *rd, size_t line,
                                size_t near)
{
    if (d->line_boxes)
    {
        return d->line_boxes[line];
    }
    const litryn_page_lines *e =
        litryn_page_lines_find(d->page_lines, d->pages, line, &near, &rd->walked);
    return litryn_page_lines_box(e, near, line - e->first_line);
}

static litryn_result packet_size(const litryn_inspection_descriptors *d,
                                 const litryn_native_edit_descriptors *e, size_t bent, size_t cap,
                                 size_t *length)
{
    size_t n = HEADER;
    TRY(add(&n, d->pages, PAGE, cap));
    TRY(add(&n, d->framed ? d->lines : 0, LINE_BOX, cap));
    TRY(add(&n, d->component_count, 16, cap));
    TRY(add(&n, d->region_count, REGION, cap));
    TRY(add(&n, d->contributor_count, 8, cap));
    TRY(add(&n, e->count, CELL, cap));
    TRY(add(&n, bent, BEND, cap));
    *length = n;
    return LITRYN_OK;
}

/* The packet's descriptors and length. The two indexes hold one box chunk per page (the
 * display's), so their boxes are not compared; verify's cold build checks them. */
static litryn_result packet_descriptors(const litryn_native_inspection *v,
                                        const litryn_native_edit *edit, size_t cap,
                                        litryn_inspection_descriptors *d,
                                        litryn_native_edit_descriptors *e, size_t *bent,
                                        size_t *length)
{
    *bent = 0;
    litryn_inspection_work w;
    litryn_inspection_view view;
    TRY(litryn_native_inspection_get(v, &view, &w));
    /* The records stay in the inspection's chunks, read through a litryn_inspection_reader. */
    *d = (litryn_inspection_descriptors){.identity = view.identity,
                                         .pages = view.pages,
                                         .lines = view.lines,
                                         .clusters = view.clusters,
                                         .components = view.components,
                                         .component_count = view.component_count,
                                         .region_count = view.region_count,
                                         .contributor_count = view.contributor_count,
                                         .edit_target_count = view.edit_target_count,
                                         .page_boxes = view.page_boxes,
                                         .framed = view.framed,
                                         .page_lines = view.page_lines};

    if (edit)
    {
        litryn_native_edit_view cells;
        TRY(litryn_native_edit_get(edit, &cells));
        /* The cells stay in the index's chunks, read through a litryn_native_edit_reader. */
        *e = (litryn_native_edit_descriptors){.identity = cells.identity,
                                              .targets = cells.targets,
                                              .pages = cells.pages,
                                              .lines = cells.lines,
                                              .clusters = cells.clusters,
                                              .count = cells.count,
                                              .page_boxes = cells.page_boxes,
                                              .framed = cells.framed};
        *bent = cells.bent;
        if (e->identity.frame != d->identity.frame ||
            e->identity.resources != d->identity.resources ||
            e->identity.evaluation != d->identity.evaluation ||
            e->identity.source != d->identity.source ||
            e->identity.revision != d->identity.revision ||
            e->identity.source_length != d->identity.source_length || e->pages != d->pages ||
            e->lines != d->lines || e->clusters != d->clusters ||
            e->targets != d->edit_target_count || e->framed != d->framed)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (edit)
    {
        for (size_t i = 0; i < d->pages; ++i)
        {
            if (!litryn_page_box_equal(d->page_boxes[i], e->page_boxes[i]))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
    }
    return packet_size(d, e, *bent, cap, length);
}

static litryn_result packet_emit(litryn_inspection_descriptors d, readers *rd,
                                 litryn_native_edit_descriptors e, size_t n,
                                 litryn_native_packet_visitor visit, void *user)
{
    unsigned char p[HEADER] = {0};
    memcpy(p, "LNI\020LE\0\0", 8);
    const litryn_u64 h[] = {n,
                            d.identity.frame,
                            d.identity.resources,
                            d.identity.evaluation,
                            d.identity.source,
                            d.identity.revision,
                            d.identity.source_length,
                            d.pages,
                            d.lines,
                            d.clusters,
                            d.component_count,
                            d.region_count,
                            d.contributor_count,
                            d.edit_target_count,
                            e.count,
                            d.framed ? 1u : 0u};
    for (size_t i = 0; i < 16; ++i)
    {
        put(p + 8 + i * 8, h[i]);
    }
    TRY(visit(user, p, HEADER));
    size_t at = 0;
    for (size_t i = 0; i < d.pages; ++i)
    {
        litryn_page_box bpage = d.page_boxes[i];
        const litryn_u64 fields[] = {(litryn_u64)bpage.paper_width,
                                     (litryn_u64)bpage.paper_height,
                                     (litryn_u64)bpage.body_left,
                                     (litryn_u64)bpage.body_top,
                                     (litryn_u64)bpage.body_right,
                                     (litryn_u64)bpage.body_bottom,
                                     (litryn_u64)bpage.consumed_flow_extent,
                                     (bpage.source_page ? 1u : 0u) | (bpage.blank ? 2u : 0u) |
                                         (bpage.overfull ? 4u : 0u)};
        for (size_t j = 0; j < 8; ++j)
        {
            put(p + at + j * 8, fields[j]);
        }
        TRY(visit(user, p, PAGE));
    }

    size_t near = 0;
    for (size_t i = 0; d.framed && i < d.lines; ++i)
    {
        const litryn_line_box box = line_box(&d, rd, i, near);
        near = box.page;
        const litryn_u64 fields[] = {(litryn_u64)box.left,
                                     (litryn_u64)box.top,
                                     (litryn_u64)box.right,
                                     (litryn_u64)box.bottom,
                                     box.page,
                                     box.order,
                                     box.frame};
        for (size_t j = 0; j < 7; ++j)
        {
            put(p + j * 8, fields[j]);
        }
        TRY(visit(user, p, LINE_BOX));
    }
    for (size_t i = 0; i < d.component_count; ++i)
    {
        put(p + at, d.components[i].parent == SIZE_MAX ? UINT64_MAX : d.components[i].parent);
        put(p + at + 8, d.components[i].end);
        TRY(visit(user, p, 16));
    }
    for (size_t i = 0; i < d.region_count; ++i)
    {
        litryn_inspection_region r;
        TRY(litryn_inspection_read_region(&rd->inspection, i, &r));
        const litryn_u64 fields[] = {(litryn_u64)r.left,
                                     (litryn_u64)r.top,
                                     (litryn_u64)r.right,
                                     (litryn_u64)r.bottom,
                                     r.page,
                                     r.line,
                                     r.cluster == SIZE_MAX ? UINT64_MAX : r.cluster,
                                     r.first_contributor,
                                     r.contributor_count,
                                     (litryn_u64)r.kind,
                                     (r.ordinary ? 1u : 0u) | (r.layout_generated ? 2u : 0u) |
                                         (r.direct_source ? 4u : 0u),
                                     (litryn_u64)r.edit_state,
                                     r.edit_target};
        for (size_t j = 0; j < 13; ++j)
        {
            put(p + at + j * 8, fields[j]);
        }
        TRY(visit(user, p, REGION));
    }
    for (size_t i = 0; i < d.contributor_count; ++i)
    {
        size_t contributor;
        TRY(litryn_inspection_read_contributor(&rd->inspection, i, &contributor));
        put(p + at, contributor);
        TRY(visit(user, p, 8));
    }
    for (size_t i = 0; i < e.count; ++i)
    {
        litryn_native_edit_cell cell;
        TRY(litryn_native_edit_read(&rd->edit, i, &cell));
        const litryn_native_edit_cell *c = &cell;
        const litryn_u64 fields[] = {
            c->target,
            c->page,
            c->line,
            c->cluster == SIZE_MAX ? UINT64_MAX : c->cluster,
            c->start,
            c->length,
            (litryn_u64)c->left,
            (litryn_u64)c->top,
            (litryn_u64)c->right,
            (litryn_u64)c->bottom,
            (c->rtl ? 1u : 0u) | (c->suppressed ? 2u : 0u) | (((litryn_u64)c->kind & 3u) << 2) |
                (((litryn_u64)c->kind >> 2) << 9) | (c->singleton_right ? 16u : 0u) |
                ((litryn_u64)c->logical_before_word << 5) |
                ((litryn_u64)c->logical_after_word << 7) | (c->bent ? BENT_FLAG : 0u) |
                (c->continuation ? CONTINUATION_FLAG : 0u) | (c->continued ? CONTINUED_FLAG : 0u) |
                (c->opening ? OPENING_FLAG : 0u) | (c->joined_before ? JOINED_BEFORE_FLAG : 0u) |
                (c->joined_after ? JOINED_AFTER_FLAG : 0u) |
                (c->paragraph_start ? PARAGRAPH_START_FLAG : 0u) |
                ((litryn_u64)(c->units & 15u) << UNITS_SHIFT),
            c->navigation_group};
        for (size_t j = 0; j < 12; ++j)
        {
            put(p + at + j * 8, fields[j]);
        }
        TRY(visit(user, p, CELL));
    }
    /* Then each turned cell's bend, in cell order. */
    for (size_t i = 0; i < e.count; ++i)
    {
        litryn_native_edit_cell cell;
        TRY(litryn_native_edit_read(&rd->edit, i, &cell));
        if (cell.bent)
        {
            litryn_native_edit_bend b;
            TRY(litryn_native_edit_bend_get(rd->edit.index, i, &b));
            put_bend(p, &b);
            TRY(visit(user, p, BEND));
        }
    }
    return LITRYN_OK;
}

static litryn_result packet_append(void *user, const unsigned char *p, size_t n)
{
    return litryn_vector_append(user, p, n);
}

static litryn_result packet_encode(litryn_allocator a, litryn_inspection_descriptors d, readers *rd,
                                   litryn_native_edit_descriptors e, size_t n, litryn_vector *out)
{
    litryn_vector b = {0};
    TRY(litryn_vector_init(&b, a, 1, 1));
    litryn_result s = litryn_vector_reserve(&b, n);
    if (s == LITRYN_OK)
    {
        s = packet_emit(d, rd, e, n, packet_append, &b);
    }
    if (s != LITRYN_OK)
    {
        litryn_vector_destroy(&b);
        return s;
    }
    *out = b;
    return LITRYN_OK;
}

litryn_result litryn_native_inspection_encode(litryn_allocator a, const litryn_native_inspection *v,
                                              const litryn_native_edit *edit, size_t cap,
                                              litryn_vector *out)
{
    if (!out || !cap)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_inspection_descriptors d;
    litryn_native_edit_descriptors e = {0};
    size_t n;
    size_t bent;
    TRY(packet_descriptors(v, edit, cap, &d, &e, &bent, &n));
    readers reader = {.inspection = {.inspection = v}, .edit = {.index = edit}};
    return packet_encode(a, d, &reader, e, n, out);
}

static litryn_result size_value(const unsigned char *p, size_t *out)
{
    litryn_u64 n = get(p);
    if (n > SIZE_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = (size_t)n;
    return LITRYN_OK;
}

/* A region's 32-bit index (litryn_inspection_region): refused past the width. */
static litryn_result index_value(const unsigned char *p, litryn_u32 *out)
{
    litryn_u64 n = get(p);
    if (n >= UINT32_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = (litryn_u32)n;
    return LITRYN_OK;
}

static litryn_result unpack(const unsigned char *p, litryn_inspection_descriptors *d,
                            litryn_inspection_component *c, litryn_inspection_region *r,
                            size_t *contributors, litryn_page_box *pages, litryn_line_box *boxes)
{
    size_t at = HEADER;
    for (size_t i = 0; i < d->pages; ++i)
    {
        litryn_i64 *fields[] = {&pages[i].paper_width,         &pages[i].paper_height,
                                &pages[i].body_left,           &pages[i].body_top,
                                &pages[i].body_right,          &pages[i].body_bottom,
                                &pages[i].consumed_flow_extent};
        for (size_t j = 0; j < 7; ++j)
        {
            litryn_u64 value = get(p + at + j * 8);
            if (value > INT64_MAX)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            *fields[j] = (litryn_i64)value;
        }
        litryn_u64 flags = get(p + at + 56);
        if (flags > 7)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        pages[i].source_page = (flags & 1u) != 0;
        pages[i].blank = (flags & 2u) != 0;
        pages[i].overfull = (flags & 4u) != 0;
        if (!litryn_page_box_valid(pages[i]))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        at += PAGE;
    }
    d->page_boxes = pages;
    d->line_boxes = boxes;
    for (size_t i = 0; d->framed && i < d->lines; ++i)
    {
        boxes[i] = (litryn_line_box){.left = signed_value(get(p + at)),
                                     .top = signed_value(get(p + at + 8)),
                                     .right = signed_value(get(p + at + 16)),
                                     .bottom = signed_value(get(p + at + 24))};
        TRY(size_value(p + at + 32, &boxes[i].page));
        TRY(size_value(p + at + 40, &boxes[i].order));
        TRY(size_value(p + at + 48, &boxes[i].frame));
        at += LINE_BOX;
    }
    for (size_t i = 0; i < d->component_count; ++i)
    {
        if (get(p + at) == UINT64_MAX)
        {
            c[i].parent = SIZE_MAX;
        }
        else
        {
            TRY(size_value(p + at, &c[i].parent));
        }
        TRY(size_value(p + at + 8, &c[i].end));
        at += 16;
    }
    for (size_t i = 0; i < d->region_count; ++i)
    {
        r[i] = (litryn_inspection_region){.left = signed_value(get(p + at)),
                                          .top = signed_value(get(p + at + 8)),
                                          .right = signed_value(get(p + at + 16)),
                                          .bottom = signed_value(get(p + at + 24))};
        TRY(index_value(p + at + 32, &r[i].page));
        TRY(index_value(p + at + 40, &r[i].line));
        if (get(p + at + 48) == UINT64_MAX)
        {
            r[i].cluster = SIZE_MAX;
        }
        else
        {
            TRY(size_value(p + at + 48, &r[i].cluster));
        }
        TRY(index_value(p + at + 56, &r[i].first_contributor));
        TRY(index_value(p + at + 64, &r[i].contributor_count));
        litryn_u64 kind = get(p + at + 72);
        litryn_u64 flags = get(p + at + 80);
        if ((kind < 1 || kind > 4) || flags > 7)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_u64 edit = get(p + at + 88);
        if (edit > LITRYN_INSPECTION_EDIT_MIXED)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        r[i].edit_state = (litryn_inspection_edit_state)edit;
        TRY(size_value(p + at + 96, &r[i].edit_target));
        r[i].kind = (litryn_inspection_region_kind)kind;
        r[i].ordinary = (flags & 1u) != 0;
        r[i].layout_generated = (flags & 2u) != 0;
        r[i].direct_source = (flags & 4u) != 0;
        at += REGION;
    }
    for (size_t i = 0; i < d->contributor_count; ++i)
    {
        TRY(size_value(p + at, &contributors[i]));
        at += 8;
    }
    d->components = c;
    d->regions = r;
    d->contributors = contributors;
    return LITRYN_OK;
}

/* Flat cells (v14) from p: cell_count of them, into cells. */
static litryn_result unpack_cells(const unsigned char *p, size_t cell_count,
                                  litryn_native_edit_cell *cells)
{
    litryn_result s = LITRYN_OK;
    for (size_t i = 0; s == LITRYN_OK && i < cell_count; ++i)
    {
        const unsigned char *at = p + i * CELL;
        litryn_native_edit_cell *k = &cells[i];
        /* Target, cluster and start at full width; page, line and length in 32 bits. */
        s = size_value(at, &k->target);
        if (s == LITRYN_OK)
        {
            s = index_value(at + 8, &k->page);
        }
        if (s == LITRYN_OK)
        {
            s = index_value(at + 16, &k->line);
        }
        if (s == LITRYN_OK && get(at + 24) == UINT64_MAX)
        {
            k->cluster = SIZE_MAX;
        }
        else if (s == LITRYN_OK)
        {
            s = size_value(at + 24, &k->cluster);
        }
        if (s == LITRYN_OK)
        {
            s = size_value(at + 32, &k->start);
        }
        if (s == LITRYN_OK)
        {
            s = index_value(at + 40, &k->length);
        }
        if (s == LITRYN_OK)
        {
            s = size_value(at + 88, &k->navigation_group);
        }
        k->left = signed_value(get(at + 48));
        k->top = signed_value(get(at + 56));
        k->right = signed_value(get(at + 64));
        k->bottom = signed_value(get(at + 72));
        if (get(at + 80) >> (UNITS_SHIFT + 5u))
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        k->joined_before = (get(at + 80) & JOINED_BEFORE_FLAG) != 0;
        k->joined_after = (get(at + 80) & JOINED_AFTER_FLAG) != 0;
        k->units = (unsigned char)((get(at + 80) >> UNITS_SHIFT) & 15u);
        k->paragraph_start = (get(at + 80) & PARAGRAPH_START_FLAG) != 0;
        k->bent = (get(at + 80) & BENT_FLAG) != 0;
        k->continuation = (get(at + 80) & CONTINUATION_FLAG) != 0;
        k->continued = (get(at + 80) & CONTINUED_FLAG) != 0;
        k->opening = (get(at + 80) & OPENING_FLAG) != 0;
        k->logical_before_word = (litryn_native_word_edge)((get(at + 80) >> 5) & 3u);
        k->logical_after_word = (litryn_native_word_edge)((get(at + 80) >> 7) & 3u);
        k->kind = (litryn_native_edit_cell_kind)(((get(at + 80) >> 2) & 3u) |
                                                 (((get(at + 80) >> 9) & 1u) << 2));
        k->singleton_right = (get(at + 80) & 16u) != 0;
        k->rtl = (get(at + 80) & 1u) != 0;
        k->suppressed = (get(at + 80) & 2u) != 0;
    }
    return s;
}

/* The bends (`bends` records at p, in cell order) of the turned cells among cells, into out (a
 * bend per cell; unread where none is bent): one for each and no more. */
static litryn_result unpack_bends(const unsigned char *p, size_t bends,
                                  const litryn_native_edit_cell *cells, size_t cell_count,
                                  litryn_native_edit_bend *out)
{
    size_t taken = 0;
    for (size_t i = 0; i < cell_count; ++i)
    {
        if (cells[i].bent)
        {
            if (taken == bends || !out)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            get_bend(p + taken++ * BEND, &out[i]);
        }
        else if (out)
        {
            out[i] = (litryn_native_edit_bend){0};
        }
    }
    return taken == bends ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* Whether a cell of cells[i]'s cluster with stops, of text `target` (SIZE_MAX: any), stands among
 * those beside it, on its line, a hard break's between them passed over. */
static bool cluster_cell(const litryn_native_edit_cell *cells, size_t n, size_t i, size_t target)
{
    for (int side = 0; side < 2; ++side)
    {
        for (size_t j = i; side ? j + 1 < n : j > 0;)
        {
            j = side ? j + 1 : j - 1;
            const litryn_native_edit_cell *const c = &cells[j];
            if (c->line != cells[i].line ||
                (c->kind != LITRYN_NATIVE_EDIT_SOURCE_BREAK && c->cluster != cells[i].cluster))
            {
                break;
            }
            if (!c->suppressed && (target == SIZE_MAX || c->target == target))
            {
                return true;
            }
        }
    }
    return false;
}

/* The cells a cluster is cut into (litryn_cluster_cut) lie side by side, those of one text over its
 * region: from cells[i] on, *right receives where that text's end and `past` the number after the
 * last of them. False where they do not. */
static bool text_cells(const litryn_native_edit_cell *cells, const litryn_native_edit_bend *bends,
                       size_t n, size_t i, litryn_i64 *right, size_t *past)
{
    const litryn_native_edit_cell *const k = &cells[i];
    *right = k->right;
    *past = i + 1;
    for (size_t j = i + 1; k->kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER && j < n; ++j)
    {
        const litryn_native_edit_cell *const c = &cells[j];
        if (c->line != k->line ||
            (c->kind != LITRYN_NATIVE_EDIT_SOURCE_BREAK && c->cluster != k->cluster))
        {
            break;
        }
        if (c->suppressed)
        {
            continue; /* It shows nothing: a hard break's, a soft hyphen's. */
        }
        if (c->target != k->target)
        {
            break;
        }
        if (c->left != *right || c->bent != k->bent ||
            (c->bent && (!bends || memcmp(&bends[j], &bends[i], sizeof(*bends)) != 0)))
        {
            return false;
        }
        *right = c->right;
        *past = j + 1;
    }
    return true;
}

/* Each placed cell has the region of its cluster with its geometry and target, and each line's
 * regions one page and vertical extent: records in line order, a page's or a packet's. A band of
 * repeated table rows recorded on a line (a blank, read-only region: litryn_inspection_band) has
 * its own extent. */
static litryn_result associate(const litryn_inspection_region *r, size_t region_count,
                               const litryn_native_edit_cell *cells,
                               const litryn_native_edit_bend *bends, size_t cell_count)
{
    litryn_result s = LITRYN_OK;
    size_t region_cursor = 0;
    size_t bounds_cursor = 0;
    size_t bounds_line = SIZE_MAX;
    size_t bounds_page = SIZE_MAX;
    litryn_i64 bounds_top = 0;
    litryn_i64 bounds_bottom = 0;
    size_t past = 0; /* The cells before this have their region. */
    for (size_t i = 0; s == LITRYN_OK && i < cell_count; ++i)
    {
        const litryn_native_edit_cell *k = &cells[i];
        /* No region/cluster belongs to a source-only bridge. Its strict adjacent
         * cell association is checked by native_edit_create below. */
        if (k->kind == LITRYN_NATIVE_EDIT_SOURCE_BREAK)
        {
            continue;
        }
        if (k->line != bounds_line)
        {
            bounds_line = k->line;
            bounds_page = SIZE_MAX;
            while (bounds_cursor < region_count && r[bounds_cursor].line <= k->line)
            {
                const litryn_inspection_region *b = &r[bounds_cursor++];
                if (b->line == k->line && b->kind != LITRYN_INSPECTION_OUTLINE &&
                    !(b->kind == LITRYN_INSPECTION_BLANK &&
                      b->edit_state == LITRYN_INSPECTION_EDIT_REPEATED))
                {
                    if (bounds_page != SIZE_MAX &&
                        (bounds_page != b->page || bounds_top != b->top ||
                         bounds_bottom != b->bottom))
                    {
                        s = LITRYN_ERROR_INVALID_ARGUMENT;
                    }
                    bounds_page = b->page;
                    bounds_top = b->top;
                    bounds_bottom = b->bottom;
                }
            }
        }
        if (k->kind == LITRYN_NATIVE_EDIT_VACANT_GAP &&
            (bounds_page != k->page || bounds_top != k->top || bounds_bottom != k->bottom))
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        if (k->kind == LITRYN_NATIVE_EDIT_VACANT_GAP && k->left == k->right)
        {
            continue;
        }
        while (region_cursor < region_count && (r[region_cursor].line < k->line ||
                                                (r[region_cursor].line == k->line &&
                                                 (r[region_cursor].cluster < k->cluster ||
                                                  (k->kind == LITRYN_NATIVE_EDIT_VACANT_GAP &&
                                                   r[region_cursor].kind == LITRYN_INSPECTION_GAP &&
                                                   r[region_cursor].edit_target < k->target)))))
        {
            ++region_cursor;
        }
        if (k->suppressed)
        {
            /* A suppressed cell has no stops: its cluster has no region but generated ones (the
             * hyphen of a taken soft hyphen), never an edit target's, unless it is the part of a
             * ligature that shows nothing. */
            for (size_t j = region_cursor;
                 j < region_count && r[j].line == k->line && r[j].cluster == k->cluster &&
                 !cluster_cell(cells, cell_count, i, SIZE_MAX);
                 ++j)
            {
                if (!r[j].layout_generated || r[j].edit_state == LITRYN_INSPECTION_EDIT_TARGET)
                {
                    s = LITRYN_ERROR_INVALID_ARGUMENT;
                    break;
                }
            }
            continue;
        }
        if (i < past)
        {
            continue;
        }
        litryn_i64 right;
        if (!text_cells(cells, bends, cell_count, i, &right, &past))
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        bool associated = false;
        size_t own = SIZE_MAX; /* The cell's first region. */
        for (size_t j = region_cursor;
             j < region_count && r[j].line == k->line && r[j].cluster == k->cluster; ++j)
        {
            const litryn_inspection_region *region = &r[j];
            if (k->kind == LITRYN_NATIVE_EDIT_VACANT_GAP && region->edit_target != k->target)
            {
                break;
            }
            /* An empty hard line's cell on a turned line: its line's blank
             * region stands one unit high at the line's unturned top and takes no edit target
             * (an upright cell where it lies keeps its own); its bend places its caret. */
            if (k->bent && k->kind == LITRYN_NATIVE_EDIT_HARDLINE)
            {
                if (region->kind != LITRYN_INSPECTION_BLANK || region->page != k->page ||
                    region->layout_generated || region->edit_state == LITRYN_INSPECTION_EDIT_TARGET)
                {
                    s = LITRYN_ERROR_INVALID_ARGUMENT;
                    break;
                }
                associated = true;
                continue;
            }
            /* A cluster several texts hold has a region for each, beside its cells. */
            if (region->edit_state == LITRYN_INSPECTION_EDIT_TARGET &&
                region->edit_target != k->target &&
                cluster_cell(cells, cell_count, i, region->edit_target))
            {
                continue;
            }
            if (region->edit_state != LITRYN_INSPECTION_EDIT_TARGET ||
                region->edit_target != k->target || region->page != k->page ||
                region->line != k->line || region->layout_generated)
            {
                s = LITRYN_ERROR_INVALID_ARGUMENT;
                break;
            }
            own = own == SIZE_MAX ? j : own;
            /* A turned cell's first region is an outline: its cell turned (litryn_turn_bounds). */
            if (k->bent && j != own)
            {
                continue; /* Its glyphs' turned outlines. */
            }
            if (k->bent)
            {
                int64_t q[4];
                if (!bends || region->kind != LITRYN_INSPECTION_OUTLINE ||
                    litryn_turn_bounds(bends[i].axes, bends[i].place, bends[i].anchor, k->left,
                                       k->top, right, k->bottom, q) != LITRYN_OK)
                {
                    s = LITRYN_ERROR_INVALID_ARGUMENT;
                    break;
                }
                associated |= region->left == q[0] && region->top == q[1] &&
                              region->right == q[2] && region->bottom == q[3];
                continue;
            }
            /* A blank region is its line's whole box; the cell's left is where the caret stands. */
            const bool blank = k->kind == LITRYN_NATIVE_EDIT_BLANK_PARAGRAPH ||
                               k->kind == LITRYN_NATIVE_EDIT_HARDLINE;
            if (region->kind == (blank ? LITRYN_INSPECTION_BLANK
                                 : k->kind == LITRYN_NATIVE_EDIT_VACANT_GAP
                                     ? LITRYN_INSPECTION_GAP
                                     : LITRYN_INSPECTION_CELL) &&
                (blank ? region->left <= k->left : region->left == k->left) &&
                region->right == right && region->top == k->top && region->bottom == k->bottom)
            {
                associated = true;
            }
            if (k->left == k->right && region->kind == LITRYN_INSPECTION_OUTLINE)
            {
                associated = true;
            }
        }
        /* Two text cells of no width show nothing and have no region, their page and height held to
         * their line's by litryn_native_edit_create: the first of a line, of a character that
         * opens its paragraph (a soft hyphen, a joiner), and the last after others, of the space
         * a soft wrap hangs there (litryn_native_edit_hanging). */
        if (!associated && own == SIZE_MAX && k->kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER &&
            k->left == k->right)
        {
            const bool first = i == 0 || cells[i - 1].line != k->line;
            const bool last = i + 1 == cell_count || cells[i + 1].line != k->line;
            associated = first || (last && !k->rtl && !k->bent);
        }
        if (!associated)
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    return s;
}

litryn_result litryn_native_inspection_decode(litryn_allocator a, const void *bytes, size_t n,
                                              size_t cap, litryn_inspection_limits limits,
                                              litryn_native_inspection **out,
                                              litryn_native_edit **edit)
{
    if (!bytes || !out || n < HEADER || !cap)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (n > cap)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const unsigned char *p = bytes;
    if (memcmp(p, "LNI\020LE\0\0", 8) || get(p + 8) != n)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_inspection_descriptors d = {
        .identity = {get(p + 16), get(p + 24), get(p + 32), get(p + 40), get(p + 48), get(p + 56)}};
    TRY(size_value(p + 64, &d.pages));
    TRY(size_value(p + 72, &d.lines));
    TRY(size_value(p + 80, &d.clusters));
    TRY(size_value(p + 88, &d.component_count));
    TRY(size_value(p + 96, &d.region_count));
    TRY(size_value(p + 104, &d.contributor_count));
    TRY(size_value(p + 112, &d.edit_target_count));
    size_t cell_count;
    TRY(size_value(p + 120, &cell_count));
    if (get(p + 128) > 1)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    d.framed = get(p + 128) != 0;
    if (cell_count > limits.records / 2 || d.edit_target_count > limits.records)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (cell_count && !edit)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t required = HEADER;
    size_t storage = 0;
    TRY(add(&required, d.pages, PAGE, n));
    TRY(add(&required, d.framed ? d.lines : 0, LINE_BOX, n));
    TRY(add(&storage, d.framed ? d.lines : 0, sizeof(litryn_line_box), limits.storage_bytes));
    TRY(add(&storage, d.pages, sizeof(litryn_page_box), limits.storage_bytes));
    TRY(add(&required, d.component_count, 16, n));
    TRY(add(&required, d.region_count, REGION, n));
    TRY(add(&required, d.contributor_count, 8, n));
    size_t cell_offset = required;
    TRY(add(&required, cell_count, CELL, n));
    /* Then a bend for each turned cell (its flag). */
    size_t bent = 0;
    for (size_t i = 0; i < cell_count; ++i)
    {
        bent += (get(p + cell_offset + i * CELL + 80) & BENT_FLAG) != 0;
    }
    const size_t bend_offset = required;
    TRY(add(&required, bent, BEND, n));
    if (required != n)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(add(&storage, bent ? cell_count : 0, sizeof(litryn_native_edit_bend),
            limits.storage_bytes));
    TRY(add(&storage, d.component_count, sizeof(litryn_inspection_component),
            limits.storage_bytes));
    TRY(add(&storage, d.region_count, sizeof(litryn_inspection_region), limits.storage_bytes));
    TRY(add(&storage, d.contributor_count, sizeof(size_t), limits.storage_bytes));
    TRY(add(&storage, cell_count, sizeof(litryn_native_edit_cell), limits.storage_bytes));
    if (storage >= limits.storage_bytes)
    {
        return LITRYN_ERROR_LIMIT;
    }
    /* These record types share size_t/int64 alignment; separate typed allocations
     * avoid depending on a packet alignment or a wasm32 structure layout. */
    litryn_inspection_component *c = NULL;
    litryn_inspection_region *r = NULL;
    size_t *cs = NULL;
    litryn_native_edit_cell *cells = NULL;
    litryn_native_edit_bend *bends = NULL;
    litryn_page_box *pages = NULL;
    litryn_line_box *boxes = NULL;
    litryn_native_inspection *view = NULL;
    litryn_native_edit *geometry = NULL;
    litryn_result s = LITRYN_OK;
#define ALLOC(ptr, count, T) \
    if (s == LITRYN_OK && (count)) \
    s = litryn_allocate(a, (count) * sizeof(T), _Alignof(T), (void **)&(ptr))
    ALLOC(pages, d.pages, litryn_page_box);
    ALLOC(boxes, d.framed ? d.lines : 0, litryn_line_box);
    ALLOC(c, d.component_count, litryn_inspection_component);
    ALLOC(r, d.region_count, litryn_inspection_region);
    ALLOC(cs, d.contributor_count, size_t);
    ALLOC(cells, cell_count, litryn_native_edit_cell);
    ALLOC(bends, bent ? cell_count : 0, litryn_native_edit_bend);
#undef ALLOC
    if (s == LITRYN_OK)
    {
        s = unpack(p, &d, c, r, cs, pages, boxes);
    }
    if (s == LITRYN_OK)
    {
        limits.storage_bytes -= storage;
        s = litryn_native_inspection_create(a, &d, limits, &view);
    }
    if (s == LITRYN_OK && ((cell_count && !cells) || (d.region_count && !r)))
    {
        s = LITRYN_ERROR_OUT_OF_MEMORY; /* Allocated above for every cell and region. */
    }
    if (s == LITRYN_OK)
    {
        s = unpack_cells(p + cell_offset, cell_count, cells);
    }
    if (s == LITRYN_OK)
    {
        s = unpack_bends(p + bend_offset, bent, cells, cell_count, bends);
    }
    if (s == LITRYN_OK)
    {
        s = associate(r, d.region_count, cells, bends, cell_count);
    }
    if (s == LITRYN_OK && edit)
    {
        litryn_native_edit_descriptors e = {
            d.identity, d.edit_target_count, d.pages,  d.lines,      d.clusters, cells,
            cell_count, d.page_boxes,        d.framed, d.line_boxes, bends,      d.page_lines};
        litryn_inspection_work w;
        litryn_inspection_view unused;
        s = litryn_native_inspection_get(view, &unused, &w);
        if (s == LITRYN_OK && w.storage_bytes >= limits.storage_bytes)
        {
            s = LITRYN_ERROR_LIMIT;
        }
        if (s == LITRYN_OK)
        {
            s = litryn_native_edit_create(
                a, &e,
                (litryn_native_edit_limits){
                    limits.records, limits.records, limits.records,
                    limits.storage_bytes - w.storage_bytes, limits.query_visits, limits.coverage,
                    limits.records > SIZE_MAX / 32u    ? SIZE_MAX
                    : limits.records > 64000000u / 32u ? limits.records * 32u
                                                       : 64000000u,
                    limits.records, limits.records, limits.records, limits.deferred,
                    limits.deferred},
                &geometry);
        }
    }
    if (s == LITRYN_OK)
    {
        *out = view;
        if (edit)
        {
            *edit = geometry;
        }
    }
    else
    {
        litryn_native_inspection_destroy(view);
        litryn_native_edit_destroy(geometry);
    }
    litryn_deallocate(a, boxes, (d.framed ? d.lines : 0) * sizeof(*boxes),
                      _Alignof(litryn_line_box));
    litryn_deallocate(a, pages, d.pages * sizeof(*pages), _Alignof(litryn_page_box));
    litryn_deallocate(a, cells, cell_count * sizeof(*cells), _Alignof(litryn_native_edit_cell));
    if (bends)
    {
        litryn_deallocate(a, bends, cell_count * sizeof(*bends), _Alignof(litryn_native_edit_bend));
    }
    litryn_deallocate(a, c, d.component_count * sizeof(*c), _Alignof(litryn_inspection_component));
    litryn_deallocate(a, r, d.region_count * sizeof(*r), _Alignof(litryn_inspection_region));
    litryn_deallocate(a, cs, d.contributor_count * sizeof(*cs), _Alignof(size_t));
    return s;
}

/* Packet v19 (OUTPUT, publication packet). All integers are little-endian.
 * Its first unit is the 152-byte head: the v12 header fields at 8..136, the flat length at 136 and
 * the turned-cell count at 144. Then:
 *   components: 16 bytes each, exactly as in v12
 *   per page, its head unit: the 64-byte page box, u32 line and run counts, the page's bindings
 *             (reading order, then cluster, target, group, component and logical bases) as six i64
 *             differences from the previous page's (the first page's from zero), per run its
 *             bindings as six u64 relative to the page's, u32 line count per run, then per line
 *             its line box when framed (four i64 bounds, u32 reading order relative to its run's,
 *             u32 frame), its extent (four i64: the smallest left and top and largest right and
 *             bottom of its regions and cells; its line box, or zeros, without any), its bases
 *             relative to its run's (u32 cluster, target, group, component and logical start: the
 *             smallest of each among its records, zero without any) and u32 region, contributor
 *             and cell counts;
 *   then each line's own unit: its regions (52), u32 contributors, cells (56), every bound
 *   relative to the extent and every number to the line's bases.
 * A run is a maximal range of a page's lines with consecutive reading order: one story's stretch,
 * so the stories of a page shift independently. Unframed publications have one run per page. A
 * run's binding is the smallest of its lines' (a reading order, its first line's); a page's, the
 * smallest of its runs' that have it (a reading order, its first run's), else the previous page's.
 * A run's reading order is a signed difference from its page's, its bases offsets. So a page whose
 * records moved alike keeps its head unit unless the page before it moved otherwise, and a line
 * keeps its unit wherever it stands. */
#define SEGMENT_HEAD LITRYN_NATIVE_PACKET_HEAD
#define PAGE_BINDINGS LITRYN_NATIVE_PACKET_BINDINGS
#define RUN_BINDINGS LITRYN_NATIVE_PACKET_RUN
#define LINE_FRAMED 40u
#define LINE_ENTRY 68u
#define LINE_REGION 52u
#define LINE_CELL 56u
#define PAGE_HEAD (PAGE + 8u)
#define RUNS_AT (PAGE_HEAD + PAGE_BINDINGS)
#define NONE32 UINT32_MAX

static void put32(unsigned char *p, litryn_u32 v)
{
    p[0] = (unsigned char)(v & 255u);
    p[1] = (unsigned char)((v >> 8) & 255u);
    p[2] = (unsigned char)((v >> 16) & 255u);
    p[3] = (unsigned char)(v >> 24);
}

static litryn_u32 get32(const unsigned char *p)
{
    return (litryn_u32)p[0] | ((litryn_u32)p[1] << 8) | ((litryn_u32)p[2] << 16) |
           ((litryn_u32)p[3] << 24);
}

static litryn_result put_relative(unsigned char *p, litryn_u64 value, litryn_u64 base)
{
    if (value < base)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (value - base >= NONE32)
    {
        return LITRYN_ERROR_LIMIT;
    }
    put32(p, (litryn_u32)(value - base));
    return LITRYN_OK;
}

static void put_page_box(unsigned char *p, litryn_page_box box)
{
    const litryn_u64 fields[] = {(litryn_u64)box.paper_width,
                                 (litryn_u64)box.paper_height,
                                 (litryn_u64)box.body_left,
                                 (litryn_u64)box.body_top,
                                 (litryn_u64)box.body_right,
                                 (litryn_u64)box.body_bottom,
                                 (litryn_u64)box.consumed_flow_extent,
                                 (box.source_page ? 1u : 0u) | (box.blank ? 2u : 0u) |
                                     (box.overfull ? 4u : 0u)};
    for (size_t j = 0; j < 8; ++j)
    {
        put(p + j * 8, fields[j]);
    }
}

static litryn_u64 cell_flags(const litryn_native_edit_cell *c)
{
    return (c->rtl ? 1u : 0u) | (c->suppressed ? 2u : 0u) | (((litryn_u64)c->kind & 3u) << 2) |
           (((litryn_u64)c->kind >> 2) << 9) | (c->singleton_right ? 16u : 0u) |
           ((litryn_u64)c->logical_before_word << 5) | ((litryn_u64)c->logical_after_word << 7) |
           (c->bent ? BENT_FLAG : 0u) | (c->continuation ? CONTINUATION_FLAG : 0u) |
           (c->continued ? CONTINUED_FLAG : 0u) | (c->opening ? OPENING_FLAG : 0u) |
           (c->joined_before ? JOINED_BEFORE_FLAG : 0u) |
           (c->joined_after ? JOINED_AFTER_FLAG : 0u) |
           (c->paragraph_start ? PARAGRAPH_START_FLAG : 0u) |
           ((litryn_u64)(c->units & 15u) << UNITS_SHIFT);
}

typedef struct page_cursor
{
    size_t line, region, contributor, cell;
    /* The page's first inspection and editing segments (SIZE_MAX none), when found by segment,
     * and how many of each it has (several where lines moved onto it). */
    size_t inspection_segment, edit_segment, inspection_segments, edit_segments;
    size_t bent; /* Turned cells (their bends) before it. */
    size_t runs; /* At a page's start: its reading-order runs. */
} page_cursor;

/* Framed records: a page's records are its segments' (records are page-major, a segment per page
 * with records) and its lines are those whose boxes are on it: `lines` of them when known (a kept
 * page's), proved by the boxes at its ends (line boxes ascend by page), else found box by box
 * (SIZE_MAX). */
static litryn_result page_segments_extent(const litryn_inspection_descriptors *d, readers *rd,
                                          const litryn_native_inspection *v,
                                          const litryn_native_edit *edit, size_t page, size_t lines,
                                          page_cursor at, page_cursor *end, size_t *ik, size_t *ek)
{
    page_cursor next = at;
    next.inspection_segment = next.edit_segment = SIZE_MAX;
    if (lines != SIZE_MAX)
    {
        if (lines > d->lines - at.line ||
            (lines && (line_box(d, rd, at.line, page).page != page ||
                       line_box(d, rd, at.line + lines - 1, page).page != page)) ||
            (at.line + lines < d->lines && line_box(d, rd, at.line + lines, page).page == page))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        next.line += lines;
    }
    while (lines == SIZE_MAX && next.line < d->lines &&
           line_box(d, rd, next.line, page).page == page)
    {
        ++next.line;
    }
    litryn_inspection_view iv;
    litryn_inspection_work iw;
    TRY(litryn_native_inspection_get(v, &iv, &iw));
    litryn_inspection_segment g;
    next.inspection_segments = 0;
    while (*ik < iv.segment_count)
    {
        TRY(litryn_native_inspection_segment(v, *ik, &g));
        if (g.page != page)
        {
            break;
        }
        if (g.first_region != next.region || g.first_contributor != next.contributor)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        next.region += g.region_count;
        next.contributor += g.contributor_count;
        if (!next.inspection_segments++)
        {
            next.inspection_segment = *ik;
        }
        ++*ik;
    }
    if (edit)
    {
        litryn_native_edit_view ev;
        TRY(litryn_native_edit_get(edit, &ev));
        litryn_native_edit_segment e;
        next.edit_segments = 0;
        while (*ek < ev.segment_count)
        {
            TRY(litryn_native_edit_segment_get(edit, *ek, &e));
            if (e.page != page)
            {
                break;
            }
            if (e.first_cell != next.cell)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            next.cell += e.count;
            next.bent += e.extent.bent;
            if (!next.edit_segments++)
            {
                next.edit_segment = *ek;
            }
            ++*ek;
        }
    }
    *end = next;
    return LITRYN_OK;
}

/* The records of one page: every record kind is page-major in a publication. */
static litryn_result page_extent(const litryn_inspection_descriptors *d, readers *rd,
                                 const litryn_native_edit_descriptors *e, size_t page,
                                 page_cursor at, page_cursor *end)
{
    page_cursor next = at;
    size_t previous_line = 0;
    if (d->framed)
    {
        while (next.line < d->lines && line_box(d, rd, next.line, page).page == page)
        {
            ++next.line;
        }
    }
    while (next.region < d->region_count)
    {
        litryn_inspection_region region;
        TRY(litryn_inspection_read_region(&rd->inspection, next.region, &region));
        if (region.page != page)
        {
            break;
        }
        const litryn_inspection_region *r = &region;
        if (r->line < at.line || (d->framed && r->line >= next.line) ||
            r->first_contributor != next.contributor ||
            r->contributor_count > d->contributor_count - next.contributor ||
            (next.region > at.region && r->line < previous_line))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        previous_line = r->line;
        next.contributor += r->contributor_count;
        if (!d->framed && r->line >= next.line)
        {
            next.line = r->line + 1;
        }
        ++next.region;
    }
    size_t previous_cell_line = 0;
    while (next.cell < e->count)
    {
        litryn_native_edit_cell cell;
        TRY(litryn_native_edit_read(&rd->edit, next.cell, &cell));
        if (cell.page != page)
        {
            break;
        }
        const litryn_native_edit_cell *c = &cell;
        if (c->line < at.line || (d->framed && c->line >= next.line) ||
            (next.cell > at.cell && c->line < previous_cell_line))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        previous_cell_line = c->line;
        if (!d->framed && c->line >= next.line)
        {
            next.line = c->line + 1;
        }
        next.bent += c->bent;
        ++next.cell;
    }
    if (!d->framed && page + 1 == d->pages)
    {
        next.line = d->lines;
    }
    if (next.line > d->lines)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *end = next;
    return LITRYN_OK;
}

/* One line's place: its record counts, extent, bases and which bases it has records for. */
typedef struct line_scan
{
    size_t regions, contributors, cells, bends;
    litryn_i64 extent[4];
    litryn_u64 bases[BASES];
    unsigned has; /* Bit k: some record has base k. */
} line_scan;

static void extent_add(litryn_i64 e[4], bool *any, litryn_i64 left, litryn_i64 top,
                       litryn_i64 right, litryn_i64 bottom)
{
    if (!*any)
    {
        e[0] = left;
        e[1] = top;
        e[2] = right;
        e[3] = bottom;
        *any = true;
        return;
    }
    e[0] = left < e[0] ? left : e[0];
    e[1] = top < e[1] ? top : e[1];
    e[2] = right > e[2] ? right : e[2];
    e[3] = bottom > e[3] ? bottom : e[3];
}

/* line_measure from the chunks' line tables, unread: false when a table does not hold the line's
 * records whole (a part of them in another segment, or no table), or they break the order the read
 * checks. */
static litryn_result measured(readers *rd, page_cursor c, page_cursor end, size_t line,
                              line_scan *s, litryn_u64 b[BASES], bool *any, bool *done)
{
    *done = false;
    if (c.region < end.region)
    {
        TRY(litryn_inspection_reader_seek(&rd->inspection, c.region, false));
        const litryn_inspection_segment *g = rd->inspection.regions;
        const size_t at = c.region - g->first_region;
        if (litryn_inspection_segment_line(g, at) == line)
        {
            litryn_inspection_line_run run;
            if (!litryn_inspection_segment_line_run(g, at, &run) || !run.tiled ||
                run.first_contributor != c.contributor ||
                run.contributor_count > end.contributor - c.contributor)
            {
                return LITRYN_OK;
            }
            const size_t count = run.end - at;
            if (count > end.region - c.region)
            {
                return LITRYN_OK;
            }
            if (run.end == g->region_count && count < end.region - c.region)
            {
                /* The next segment may hold more of the line. */
                litryn_inspection_region next;
                TRY(litryn_inspection_read_region(&rd->inspection, c.region + count, &next));
                if (next.line == line)
                {
                    return LITRYN_OK;
                }
            }
            extent_add(s->extent, any, run.left, run.top, run.right, run.bottom);
            if (run.has_cluster)
            {
                lowest(&b[BASE_CLUSTER], run.min_cluster);
            }
            if (run.has_target)
            {
                lowest(&b[BASE_TARGET], run.min_target);
            }
            if (run.has_component)
            {
                lowest(&b[BASE_COMPONENT], run.min_component);
            }
            s->regions = count;
            s->contributors = run.contributor_count;
        }
    }
    if (c.cell < end.cell)
    {
        TRY(litryn_native_edit_reader_seek(&rd->edit, c.cell));
        const litryn_native_edit_segment *g = rd->edit.current;
        const size_t at = c.cell - g->first_cell;
        if (litryn_native_edit_segment_cell(g, at).line == line)
        {
            litryn_native_edit_line_measure m;
            if (!litryn_native_edit_segment_line_measure(g, at, &m))
            {
                return LITRYN_OK;
            }
            const size_t count = m.end - at;
            if (count > end.cell - c.cell)
            {
                return LITRYN_OK;
            }
            if (m.end == g->count && count < end.cell - c.cell)
            {
                litryn_native_edit_cell next;
                TRY(litryn_native_edit_read(&rd->edit, c.cell + count, &next));
                if (next.line == line)
                {
                    return LITRYN_OK;
                }
            }
            extent_add(s->extent, any, m.left, m.top, m.right, m.bottom);
            if (m.has_cluster)
            {
                lowest(&b[BASE_CLUSTER], m.min_cluster);
            }
            lowest(&b[BASE_TARGET], m.min_target);
            lowest(&b[BASE_GROUP], m.min_group);
            lowest(&b[BASE_LOGICAL], m.min_start);
            s->cells = count;
            s->bends = m.bends;
        }
    }
    *done = true;
    return LITRYN_OK;
}

/* The records of line `line` from cursor c: its regions while theirs is this line, their
 * contributors (which follow the regions in order), then its cells. A page's records are in line
 * order, so its lines take every one of them. */
static litryn_result line_measure(const litryn_inspection_descriptors *d, readers *rd, size_t page,
                                  page_cursor c, page_cursor end, size_t line, line_scan *out)
{
    line_scan s = {0};
    litryn_u64 b[BASES];
    for (size_t k = 0; k < BASES; ++k)
    {
        b[k] = UINT64_MAX;
    }
    bool any = false;
    /* From the line tables when they hold the line whole; else read, from nothing. */
    bool done = false;
    TRY(measured(rd, c, end, line, &s, b, &any, &done));
    if (!done)
    {
        s = (line_scan){0};
        any = false;
        for (size_t k = 0; k < BASES; ++k)
        {
            b[k] = UINT64_MAX;
        }
    }
    for (size_t i = c.region; !done && i < end.region; ++i)
    {
        litryn_inspection_region r;
        TRY(litryn_inspection_read_region(&rd->inspection, i, &r));
        if (r.line != line)
        {
            break;
        }
        if (r.first_contributor != c.contributor + s.contributors ||
            r.contributor_count > end.contributor - c.contributor - s.contributors)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        extent_add(s.extent, &any, r.left, r.top, r.right, r.bottom);
        if (r.cluster != SIZE_MAX)
        {
            lowest(&b[BASE_CLUSTER], r.cluster);
        }
        if (r.edit_state == LITRYN_INSPECTION_EDIT_TARGET)
        {
            lowest(&b[BASE_TARGET], r.edit_target);
        }
        for (size_t k = 0; k < r.contributor_count; ++k)
        {
            size_t component;
            TRY(litryn_inspection_read_contributor(&rd->inspection, r.first_contributor + k,
                                                   &component));
            lowest(&b[BASE_COMPONENT], component);
        }
        s.contributors += r.contributor_count;
        ++s.regions;
    }
    for (size_t i = c.cell; !done && i < end.cell; ++i)
    {
        litryn_native_edit_cell k;
        TRY(litryn_native_edit_read(&rd->edit, i, &k));
        if (k.line != line)
        {
            break;
        }
        extent_add(s.extent, &any, k.left, k.top, k.right, k.bottom);
        if (k.cluster != SIZE_MAX)
        {
            lowest(&b[BASE_CLUSTER], k.cluster);
        }
        lowest(&b[BASE_TARGET], k.target);
        lowest(&b[BASE_GROUP], k.navigation_group);
        lowest(&b[BASE_LOGICAL], k.start);
        ++s.cells;
        s.bends += k.bent;
    }
    if (!any && d->framed)
    {
        const litryn_line_box box = line_box(d, rd, line, page);
        s.extent[0] = box.left;
        s.extent[1] = box.top;
        s.extent[2] = box.right;
        s.extent[3] = box.bottom;
    }
    for (size_t k = 0; k < BASES; ++k)
    {
        s.has |= b[k] == UINT64_MAX ? 0u : 1u << k;
        s.bases[k] = b[k] == UINT64_MAX ? 0 : b[k];
    }
    if (s.regions >= NONE32 || s.contributors >= NONE32 || s.cells >= NONE32)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = s;
    return LITRYN_OK;
}

static size_t line_entry(bool framed)
{
    return (framed ? LINE_FRAMED : 0u) + LINE_ENTRY;
}

static size_t line_bytes(size_t regions, size_t contributors, size_t cells, size_t bends)
{
    return regions * LINE_REGION + contributors * 4u + cells * LINE_CELL + bends * BEND;
}

/* A run's bindings: its first line's reading order and, per base, the smallest of its lines'
 * (UINT64_MAX while encoding: no line has one). */
typedef struct run_bindings
{
    litryn_u64 order, bases[BASES];
} run_bindings;

static size_t run_end(const litryn_inspection_descriptors *d, readers *rd, size_t page, size_t line,
                      size_t page_end)
{
    if (!d->framed)
    {
        return page_end;
    }
    size_t end = line + 1;
    while (end < page_end &&
           line_box(d, rd, end, page).order == line_box(d, rd, end - 1, page).order + 1)
    {
        ++end;
    }
    return end;
}

static size_t page_runs(const litryn_inspection_descriptors *d, readers *rd, size_t page,
                        page_cursor at, page_cursor end)
{
    size_t runs = 0;
    for (size_t line = at.line; line < end.line; line = run_end(d, rd, page, line, end.line))
    {
        ++runs;
    }
    return runs;
}

/* A run's bindings from its lines' scans. */
static run_bindings run_of(const litryn_inspection_descriptors *d, readers *rd, size_t page,
                           size_t first, const line_scan *s, size_t count)
{
    run_bindings r = {.order = d->framed ? line_box(d, rd, first, page).order : 0};
    for (size_t k = 0; k < BASES; ++k)
    {
        litryn_u64 low = UINT64_MAX;
        for (size_t i = 0; i < count; ++i)
        {
            if (s[i].has & (1u << k))
            {
                lowest(&low, s[i].bases[k]);
            }
        }
        r.bases[k] = low;
    }
    return r;
}

/* A line's head entry: its box when framed, extent, bases relative to its run's and counts. */
static litryn_result put_line_entry(unsigned char *w, const litryn_inspection_descriptors *d,
                                    readers *rd, size_t page, size_t line, const line_scan *s,
                                    const run_bindings *run)
{
    if (d->framed)
    {
        const litryn_line_box box = line_box(d, rd, line, page);
        if (box.frame >= NONE32)
        {
            return LITRYN_ERROR_LIMIT;
        }
        put(w, (litryn_u64)box.left);
        put(w + 8, (litryn_u64)box.top);
        put(w + 16, (litryn_u64)box.right);
        put(w + 24, (litryn_u64)box.bottom);
        TRY(put_relative(w + 32, box.order, run->order));
        put32(w + 36, (litryn_u32)box.frame);
        w += LINE_FRAMED;
    }
    for (size_t k = 0; k < 4; ++k)
    {
        put(w + k * 8, (litryn_u64)s->extent[k]);
    }
    for (size_t k = 0; k < BASES; ++k)
    {
        if (s->has & (1u << k))
        {
            TRY(put_relative(w + 32 + k * 4, s->bases[k], run->bases[k]));
        }
        else
        {
            put32(w + 32 + k * 4, 0);
        }
    }
    put32(w + 52, (litryn_u32)s->regions);
    put32(w + 56, (litryn_u32)s->contributors);
    put32(w + 60, (litryn_u32)s->cells);
    put32(w + 64, (litryn_u32)s->bends);
    return LITRYN_OK;
}

/* Bounds relative to an extent: left and top less its own, its right and bottom less theirs.
 * Arithmetic is modulo 2^64, which the decoder inverts exactly. */
static void put_bounds(unsigned char *w, const litryn_i64 e[4], litryn_i64 left, litryn_i64 top,
                       litryn_i64 right, litryn_i64 bottom)
{
    put(w, (litryn_u64)left - (litryn_u64)e[0]);
    put(w + 8, (litryn_u64)top - (litryn_u64)e[1]);
    put(w + 16, (litryn_u64)e[2] - (litryn_u64)right);
    put(w + 24, (litryn_u64)e[3] - (litryn_u64)bottom);
}

static void get_bounds(const unsigned char *p, const litryn_i64 e[4], litryn_i64 out[4])
{
    out[0] = signed_value((litryn_u64)e[0] + get(p));
    out[1] = signed_value((litryn_u64)e[1] + get(p + 8));
    out[2] = signed_value((litryn_u64)e[2] - get(p + 16));
    out[3] = signed_value((litryn_u64)e[3] - get(p + 24));
}

/* One line's unit: its regions, contributors and cells relative to its extent and bases. */
static litryn_result encode_line(unsigned char *w, readers *rd, page_cursor c, const line_scan *s)
{
    const litryn_u64 *b = s->bases;
    unsigned char *contributor = w + s->regions * LINE_REGION;
    for (size_t i = 0; i < s->regions; ++i)
    {
        litryn_inspection_region r;
        TRY(litryn_inspection_read_region(&rd->inspection, c.region + i, &r));
        put_bounds(w, s->extent, r.left, r.top, r.right, r.bottom);
        if (r.cluster == SIZE_MAX)
        {
            put32(w + 32, NONE32);
        }
        else
        {
            TRY(put_relative(w + 32, r.cluster, b[BASE_CLUSTER]));
        }
        TRY(put_relative(w + 36, r.first_contributor, c.contributor));
        TRY(put_relative(w + 40, r.contributor_count, 0));
        const bool targeted = r.edit_state == LITRYN_INSPECTION_EDIT_TARGET;
        TRY(put_relative(w + 44, targeted ? r.edit_target : b[BASE_TARGET], b[BASE_TARGET]));
        const litryn_u32 flags =
            (r.ordinary ? 1u : 0u) | (r.layout_generated ? 2u : 0u) | (r.direct_source ? 4u : 0u);
        put32(w + 48, (litryn_u32)r.kind | (flags << 8) | ((litryn_u32)r.edit_state << 16));
        w += LINE_REGION;
    }
    for (size_t i = 0; i < s->contributors; ++i)
    {
        size_t component;
        TRY(litryn_inspection_read_contributor(&rd->inspection, c.contributor + i, &component));
        TRY(put_relative(contributor, component, b[BASE_COMPONENT]));
        contributor += 4u;
    }
    w = contributor;
    for (size_t i = 0; i < s->cells; ++i)
    {
        litryn_native_edit_cell k;
        TRY(litryn_native_edit_read(&rd->edit, c.cell + i, &k));
        TRY(put_relative(w, k.target, b[BASE_TARGET]));
        if (k.cluster == SIZE_MAX)
        {
            put32(w + 4, NONE32);
        }
        else
        {
            TRY(put_relative(w + 4, k.cluster, b[BASE_CLUSTER]));
        }
        TRY(put_relative(w + 8, k.start, b[BASE_LOGICAL]));
        TRY(put_relative(w + 12, k.length, 0));
        TRY(put_relative(w + 16, k.navigation_group, b[BASE_GROUP]));
        put32(w + 20, (litryn_u32)cell_flags(&k));
        put_bounds(w + 24, s->extent, k.left, k.top, k.right, k.bottom);
        w += LINE_CELL;
    }
    /* Then its turned cells' bends, in order: place and anchor relative to the extent's left and
     * top (modulo 2^64, as bounds are), axes as they are. */
    for (size_t i = 0; i < s->cells; ++i)
    {
        litryn_native_edit_cell k;
        TRY(litryn_native_edit_read(&rd->edit, c.cell + i, &k));
        if (k.bent)
        {
            litryn_native_edit_bend e;
            TRY(litryn_native_edit_bend_get(rd->edit.index, c.cell + i, &e));
            for (size_t j = 0; j < 2; ++j)
            {
                e.place[j] = (litryn_i64)((litryn_u64)e.place[j] - (litryn_u64)s->extent[j]);
                e.anchor[j] = (litryn_i64)((litryn_u64)e.anchor[j] - (litryn_u64)s->extent[j]);
            }
            put_bend(w, &e);
            w += BEND;
        }
    }
    return LITRYN_OK;
}

/* A page's size from its counts alone: its head unit and the summed length of its line units. */
static litryn_result page_size(const litryn_inspection_descriptors *d, page_cursor at,
                               page_cursor end, size_t runs, size_t *head, size_t *body)
{
    const size_t lines = end.line - at.line;
    if (lines >= NONE32 || runs >= NONE32)
    {
        return LITRYN_ERROR_LIMIT;
    }
    /* Every count is bounded by the checked flat length, so these cannot wrap. */
    *head = RUNS_AT + runs * (RUN_BINDINGS + 4u) + lines * line_entry(d->framed);
    *body = line_bytes(end.region - at.region, end.contributor - at.contributor, end.cell - at.cell,
                       end.bent - at.bent);
    return LITRYN_OK;
}

/* A page's bindings: its first run's reading order and, per base, the smallest of its runs' that
 * have one; without either, the previous page's. */
static run_bindings page_bindings(const run_bindings *runs, size_t count,
                                  const run_bindings *previous)
{
    run_bindings p = {.order = count ? runs[0].order : previous->order};
    for (size_t k = 0; k < BASES; ++k)
    {
        p.bases[k] = UINT64_MAX;
    }
    for (size_t r = 0; r < count; ++r)
    {
        for (size_t k = 0; k < BASES; ++k)
        {
            lowest(&p.bases[k], runs[r].bases[k]);
        }
    }
    for (size_t k = 0; k < BASES; ++k)
    {
        p.bases[k] = p.bases[k] == UINT64_MAX ? previous->bases[k] : p.bases[k];
    }
    return p;
}

/* now - was as an i64 (modulo 2^64): a difference past the i64 range refuses. */
static litryn_result put_difference(unsigned char *p, litryn_u64 now, litryn_u64 was)
{
    if (now >= was ? now - was > (litryn_u64)INT64_MAX : was - now > (litryn_u64)INT64_MAX + 1u)
    {
        return LITRYN_ERROR_LIMIT;
    }
    put(p, now - was);
    return LITRYN_OK;
}

/* A head's bindings (at RUNS_AT less PAGE_HEAD): the page's as differences from the previous
 * page's, then each run's relative to the page's: its reading order as a difference, each base it
 * has as an offset (zero for a base no line of the run has). */
static litryn_result put_page_bindings(unsigned char *w, const run_bindings *page,
                                       const run_bindings *previous, const run_bindings *runs,
                                       size_t count)
{
    TRY(put_difference(w, page->order, previous->order));
    for (size_t k = 0; k < BASES; ++k)
    {
        TRY(put_difference(w + 8 + k * 8, page->bases[k], previous->bases[k]));
    }
    for (size_t r = 0; r < count; ++r)
    {
        unsigned char *t = w + PAGE_BINDINGS + r * RUN_BINDINGS;
        TRY(put_difference(t, runs[r].order, page->order));
        for (size_t k = 0; k < BASES; ++k)
        {
            put(t + 8 + k * 8,
                runs[r].bases[k] == UINT64_MAX ? 0 : runs[r].bases[k] - page->bases[k]);
        }
    }
    return LITRYN_OK;
}

/* A page's head unit at w from its lines' scans: box, counts, bindings (`bindings`, made by
 * put_page_bindings), each run's line count and each line's entry. */
static litryn_result put_head(unsigned char *w, const litryn_inspection_descriptors *d, readers *rd,
                              size_t page, page_cursor at, page_cursor end, const line_scan *s,
                              const run_bindings *runs, size_t run_count,
                              const unsigned char *bindings)
{
    const size_t lines = end.line - at.line;
    put_page_box(w, d->page_boxes[page]);
    put32(w + PAGE, (litryn_u32)lines);
    put32(w + PAGE + 4, (litryn_u32)run_count);
    memcpy(w + PAGE_HEAD, bindings, PAGE_BINDINGS + run_count * RUN_BINDINGS);
    unsigned char *counts = w + RUNS_AT + run_count * RUN_BINDINGS;
    unsigned char *entries = counts + run_count * 4u;
    size_t run = 0;
    for (size_t line = at.line; line < end.line; ++run)
    {
        const size_t stop = run_end(d, rd, page, line, end.line);
        for (size_t i = line; i < stop; ++i)
        {
            TRY(put_line_entry(entries + (i - at.line) * line_entry(d->framed), d, rd, page, i,
                               &s[i - at.line], &runs[run]));
        }
        put32(counts + run * 4u, (litryn_u32)(stop - line));
        line = stop;
    }
    return LITRYN_OK;
}

/* Each line's scan, and the page's records checked to be its lines' exactly. */
static litryn_result page_scans(const litryn_inspection_descriptors *d, readers *rd, size_t page,
                                page_cursor at, page_cursor end, litryn_vector *scans,
                                line_scan **out)
{
    const size_t lines = end.line - at.line;
    TRY(litryn_vector_reserve(scans, lines));
    line_scan *s = scans->data;
    page_cursor c = at;
    for (size_t i = 0; i < lines; ++i)
    {
        TRY(line_measure(d, rd, page, c, end, at.line + i, &s[i]));
        c.region += s[i].regions;
        c.contributor += s[i].contributors;
        c.cell += s[i].cells;
    }
    if (c.region != end.region || c.contributor != end.contributor || c.cell != end.cell)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = s;
    return LITRYN_OK;
}

/* Where an encoding stands: the previous page's bindings, scratch for scans, runs and a head's
 * bindings, and the bytes and unit ends made. */
typedef struct page_encoder
{
    run_bindings previous;
    litryn_vector scans, runs, bindings;
    litryn_vector *out, *ends;
    litryn_vector *bound; /* Every page's bindings, when asked for (litryn_packet_pages). */
    size_t *bound_ends;
    size_t logical; /* The whole packet's length so far, kept units counted. */
    bool restoring;
    litryn_stage_count counted; /* litryn_packet_pages.counted */
} page_encoder;

/* One page: its head unit and each line's unit appended to `out` (unless kept) and their ends to
 * `ends`. A kept page's units are the caller's: its lengths give their ends, its bindings come from
 * its segments and the reading order of its line boxes. Its head unit is still made when its
 * bindings differ from those of the head it gives
 * (`kept->head`, else `kept->bindings`), or it gives neither: the given head with these bindings,
 * or one from its records (*written). Restoring, a kept page is only bound. */
static litryn_result encode_page(const litryn_inspection_descriptors *d, readers *rd, size_t page,
                                 page_cursor at, page_cursor end, const litryn_packet_kept *kept,
                                 const size_t *kept_lines, page_encoder *pe, bool *written)
{
    const size_t lines = end.line - at.line;
    const size_t runs = at.runs;
    size_t head;
    size_t body;
    TRY(page_size(d, at, end, runs, &head, &body));
    *written = false;
    litryn_vector *out = pe->out;
    if (kept)
    {
        if (!kept->lengths || kept->count != lines + 1 || kept->lengths[0] != head)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* Its units' ends, written in place. */
        TRY(litryn_vector_reserve(pe->ends, pe->ends->length + kept->count));
        size_t *to = (size_t *)pe->ends->data + pe->ends->length;
        size_t sum = 0;
        size_t logical = pe->logical;
        for (size_t i = 0; i < kept->count; ++i)
        {
            if (i && kept->lengths[i] > body - sum)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            sum += i ? kept->lengths[i] : 0;
            logical += kept->lengths[i];
            to[i] = logical;
        }
        if (sum != body)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        pe->counted.walked += kept->count;
        pe->ends->length += kept->count;
        pe->logical = logical;
    }
    TRY(litryn_vector_reserve(&pe->runs, runs ? runs : 1));
    TRY(litryn_vector_reserve(&pe->bindings, PAGE_BINDINGS + runs * RUN_BINDINGS));
    run_bindings *rb = pe->runs.data;
    line_scan *s = NULL;
    const bool bare =
        at.region == end.region && at.contributor == end.contributor && at.cell == end.cell;
    if (kept && (bare || (at.inspection_segment != SIZE_MAX &&
                          (at.edit_segment != SIZE_MAX || end.cell == at.cell))))
    {
        /* Follow reading order through the same segments that put the records
         * on this page. Only a segment spanning runs needs to be sliced. */
        litryn_packet_binding_cursor cursor = {.inspection = rd->inspection.inspection,
                                               .edit = rd->edit.index,
                                               .region_segment = at.inspection_segment,
                                               .regions_left = bare ? 0 : at.inspection_segments,
                                               .cell_segment = at.edit_segment,
                                               .cells_left = bare ? 0 : at.edit_segments};
        size_t line = at.line;
        const bool whole = runs == 1 && !bare;
        pe->counted.walked += whole ? 0 : lines;
        for (size_t run = 0; run < runs; ++run)
        {
            if (line == end.line)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const size_t stop = whole ? end.line : run_end(d, rd, page, line, end.line);
            rb[run].order = d->framed ? line_box(d, rd, line, page).order : 0;
            TRY(litryn_packet_binding_read(&cursor, stop, rb[run].bases));
            line = stop;
        }
        if (line != end.line || cursor.regions_left || cursor.cells_left)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    else
    {
        TRY(page_scans(d, rd, page, at, end, &pe->scans, &s));
        pe->counted.walked += lines;
        size_t run = 0;
        for (size_t line = at.line; line < end.line; ++run)
        {
            const size_t stop = run_end(d, rd, page, line, end.line);
            rb[run] = run_of(d, rd, page, line, s + (line - at.line), stop - line);
            line = stop;
        }
    }
    const run_bindings base = page_bindings(rb, runs, &pe->previous);
    unsigned char *bindings = pe->bindings.data;
    TRY(put_page_bindings(bindings, &base, &pe->previous, rb, runs));
    pe->previous = base;
    const size_t bound = PAGE_BINDINGS + runs * RUN_BINDINGS;
    if (pe->bound)
    {
        /* Reserved for every page before the first. */
        TRY(litryn_vector_append(pe->bound, bindings, bound));
        pe->bound_ends[page] = pe->bound->length;
    }
    if (kept)
    {
        const unsigned char *was = kept->head ? kept->head + PAGE_HEAD : kept->bindings;
        const size_t was_length = kept->head ? bound : kept->bindings_length;
        pe->counted.compared += !pe->restoring && was;
        if (pe->restoring || (was && was_length == bound && !memcmp(was, bindings, bound)))
        {
            return LITRYN_OK;
        }
        /* Its head again: the given one with these bindings, or made from its records. */
        if (!kept->head && !s)
        {
            TRY(page_scans(d, rd, page, at, end, &pe->scans, &s));
            pe->counted.walked += lines;
        }
        /* Beyond what the other pages' units were reserved. */
        if (head > SIZE_MAX - out->capacity)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        TRY(litryn_vector_reserve_exact(out, out->capacity + head));
        unsigned char *w = (unsigned char *)out->data + out->length;
        if (kept->head)
        {
            memcpy(w, kept->head, head);
            memcpy(w + PAGE_HEAD, bindings, bound);
        }
        else
        {
            TRY(put_head(w, d, rd, page, at, end, s, rb, runs, bindings));
        }
        out->length += head;
        ++pe->counted.encoded;
        *written = true;
        return LITRYN_OK;
    }
    /* Lines whose units the caller holds: their bytes are left out. */
    size_t held = 0;
    for (size_t i = 0; kept_lines && i < lines; ++i)
    {
        const size_t n = kept_lines[at.line + i];
        if (n != SIZE_MAX)
        {
            if (n != line_bytes(s[i].regions, s[i].contributors, s[i].cells, s[i].bends))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            held += n;
        }
    }
    if (head + body - held > out->capacity - out->length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    unsigned char *w = (unsigned char *)out->data + out->length;
    TRY(put_head(w, d, rd, page, at, end, s, rb, runs, bindings));
    ++pe->counted.encoded;
    pe->logical += head;
    TRY(litryn_vector_append(pe->ends, &pe->logical, 1));
    w += head;
    page_cursor c = at;
    for (size_t i = 0; i < lines; ++i)
    {
        const size_t n = line_bytes(s[i].regions, s[i].contributors, s[i].cells, s[i].bends);
        if (!kept_lines || kept_lines[at.line + i] == SIZE_MAX)
        {
            TRY(encode_line(w, rd, c, &s[i]));
            ++pe->counted.encoded;
            w += n;
        }
        pe->logical += n;
        TRY(litryn_vector_append(pe->ends, &pe->logical, 1));
        c.region += s[i].regions;
        c.contributor += s[i].contributors;
        c.cell += s[i].cells;
    }
    out->length += head + body - held;
    return LITRYN_OK;
}

static litryn_result segments(litryn_allocator a, const litryn_native_inspection *v,
                              const litryn_native_edit *edit, const litryn_packet_kept *kept,
                              const size_t *kept_lines, size_t restore_pages, size_t restore_lines,
                              size_t cap, litryn_vector *out, litryn_vector *ends,
                              litryn_packet_pages *placed)
{
    if (!out || !ends || !cap)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_inspection_descriptors d;
    litryn_native_edit_descriptors e = {0};
    size_t flat;
    size_t bent;
    TRY(packet_descriptors(v, edit, cap, &d, &e, &bent, &flat));
    const bool restoring = restore_pages != 0;
    if (restoring &&
        (d.pages != restore_pages || (kept_lines ? d.lines != restore_lines : restore_lines != 0)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    readers reader = {.inspection = {.inspection = v}, .edit = {.index = edit}};
    if (d.pages > SIZE_MAX / sizeof(page_cursor) - 1)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    /* First every page's extent, runs and size, so the packet is reserved once and every unit is
     * encoded in place (a kept page's head made again is added to it). */
    page_cursor *cursors = NULL;
    TRY(litryn_allocate(a, (d.pages + 1) * sizeof(*cursors), _Alignof(page_cursor),
                        (void **)&cursors));
    litryn_vector bytes = {0};
    litryn_vector offsets = {0};
    page_encoder pe = {.out = &bytes, .ends = &offsets, .restoring = restoring};
    litryn_result s = litryn_vector_init(&bytes, a, 1, 1);
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&offsets, a, sizeof(size_t), _Alignof(size_t));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&pe.scans, a, sizeof(line_scan), _Alignof(line_scan));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&pe.runs, a, sizeof(run_bindings), _Alignof(run_bindings));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&pe.bindings, a, 1, 1);
    }
    page_cursor at = {.inspection_segment = SIZE_MAX, .edit_segment = SIZE_MAX};
    size_t ik = 0;
    size_t ek = 0;
    size_t units = 0;      /* Page bytes: every page's head and lines. */
    size_t kept_total = 0; /* Units of kept pages, left out of the bytes. */
    size_t unit = 0;       /* Page units so far. */
    for (size_t page = 0; s == LITRYN_OK && page < d.pages; ++page)
    {
        page_cursor end = at;
        /* A kept page counted by its head reads no line. */
        const litryn_packet_kept *held = kept && kept[page].count ? &kept[page] : NULL;
        const bool counted = d.framed && held && held->counted;
        s = d.framed
                ? page_segments_extent(&d, &reader, v, edit, page,
                                       counted ? held->count - 1 : SIZE_MAX, at, &end, &ik, &ek)
                : page_extent(&d, &reader, &e, page, at, &end);
        const size_t runs = s != LITRYN_OK ? 0
                            : counted      ? held->runs
                                           : page_runs(&d, &reader, page, at, end);
        pe.counted.walked += 1 + (counted ? 0 : end.line - at.line);
        if (s == LITRYN_OK && counted &&
            (end.line == at.line ? runs != 0 : !runs || runs > end.line - at.line))
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        size_t head = 0;
        size_t lines = 0;
        if (s == LITRYN_OK)
        {
            s = page_size(&d, at, end, runs, &head, &lines);
        }
        if (s == LITRYN_OK)
        {
            s = add(&units, head + lines, 1, cap);
        }
        if (s == LITRYN_OK && held)
        {
            kept_total += head + lines;
        }
        size_t remaining = lines;
        for (size_t i = at.line;
             s == LITRYN_OK && kept_lines && !held && i < end.line && i < d.lines; ++i)
        {
            if (kept_lines[i] != SIZE_MAX)
            {
                if (kept_lines[i] > remaining)
                {
                    s = LITRYN_ERROR_INVALID_ARGUMENT;
                    break;
                }
                remaining -= kept_lines[i];
                kept_total += kept_lines[i];
            }
        }
        if (placed && placed->first)
        {
            placed->first[page] = unit;
        }
        unit += 1 + (end.line - at.line);
        /* The page's start, with the segments its extent found (the binding cursor reads them). */
        cursors[page] = at;
        cursors[page].runs = runs;
        cursors[page].inspection_segment = end.inspection_segment;
        cursors[page].edit_segment = end.edit_segment;
        cursors[page].inspection_segments = end.inspection_segments;
        cursors[page].edit_segments = end.edit_segments;
        at = end;
        at.inspection_segment = at.edit_segment = SIZE_MAX;
    }
    if (placed && placed->first)
    {
        placed->first[d.pages] = unit;
    }
    cursors[d.pages] = at;
    if (s == LITRYN_OK && (at.line != d.lines || at.region != d.region_count ||
                           at.contributor != d.contributor_count || at.cell != e.count))
    {
        s = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t body = SEGMENT_HEAD;
    if (s == LITRYN_OK)
    {
        s = add(&body, d.component_count, 16u, cap);
    }
    size_t total = body;
    if (s == LITRYN_OK)
    {
        s = add(&total, units, 1, cap);
    }
    /* Keep the same admission and offsets as a whole packet. A restore reserves
     * only its page units, not a second copy of the head and component units. */
    const size_t omitted = restoring ? body : 0;
    if (s == LITRYN_OK)
    {
        s = litryn_vector_reserve_exact(&bytes, total - kept_total - omitted);
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_reserve_exact(&offsets, 2u + d.pages + d.lines);
    }
    if (s == LITRYN_OK && restoring)
    {
        const size_t prefix[2] = {SEGMENT_HEAD, body};
        s = litryn_vector_append(&offsets, prefix, 2);
    }
    else if (s == LITRYN_OK)
    {
        unsigned char *p = bytes.data;
        memset(p, 0, SEGMENT_HEAD);
        memcpy(p, "LNI\023LE\0\0", 8);
        const litryn_u64 h[] = {total,
                                d.identity.frame,
                                d.identity.resources,
                                d.identity.evaluation,
                                d.identity.source,
                                d.identity.revision,
                                d.identity.source_length,
                                d.pages,
                                d.lines,
                                d.clusters,
                                d.component_count,
                                d.region_count,
                                d.contributor_count,
                                d.edit_target_count,
                                e.count,
                                d.framed ? 1u : 0u,
                                flat,
                                bent};
        for (size_t i = 0; i < sizeof(h) / sizeof(*h); ++i)
        {
            put(p + 8 + i * 8, h[i]);
        }
        size_t w = SEGMENT_HEAD;
        s = litryn_vector_append(&offsets, &w, 1);
        pe.counted.encoded += 1 + d.component_count;
        for (size_t i = 0; i < d.component_count; ++i)
        {
            put(p + w, d.components[i].parent == SIZE_MAX ? UINT64_MAX : d.components[i].parent);
            put(p + w + 8, d.components[i].end);
            w += 16u;
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_append(&offsets, &w, 1);
        }
        bytes.length = body;
    }
    pe.logical = body;
    if (s == LITRYN_OK && placed && placed->bindings)
    {
        /* Every page's bindings, reserved once: the page's, and a run's each. */
        size_t bound = 0;
        for (size_t page = 0; s == LITRYN_OK && page < d.pages; ++page)
        {
            s = add(&bound, 1, PAGE_BINDINGS, SIZE_MAX);
            s = s == LITRYN_OK ? add(&bound, cursors[page].runs, RUN_BINDINGS, SIZE_MAX) : s;
        }
        placed->bindings->length = 0;
        s = s == LITRYN_OK && !placed->binding_ends && d.pages ? LITRYN_ERROR_INVALID_ARGUMENT : s;
        s = s == LITRYN_OK ? litryn_vector_reserve_exact(placed->bindings, bound) : s;
        pe.bound = placed->bindings;
        pe.bound_ends = placed->binding_ends;
    }
    size_t remade = 0; /* Kept pages' heads made again. */
    for (size_t page = 0; s == LITRYN_OK && page < d.pages; ++page)
    {
        bool written = false;
        const litryn_packet_kept *held = kept && kept[page].count ? &kept[page] : NULL;
        s = encode_page(&d, &reader, page, cursors[page], cursors[page + 1], held, kept_lines, &pe,
                        &written);
        remade += written ? held->lengths[0] : 0;
        if (placed && placed->written)
        {
            placed->written[page] = written;
        }
    }
    litryn_deallocate(a, cursors, (d.pages + 1) * sizeof(*cursors), _Alignof(page_cursor));
    if (s == LITRYN_OK && placed && placed->counted)
    {
        pe.counted.walked = litryn_stage_sum(pe.counted.walked, reader.walked);
        litryn_stage_count_add(placed->counted, &pe.counted);
    }
    litryn_vector_destroy(&pe.scans);
    litryn_vector_destroy(&pe.runs);
    litryn_vector_destroy(&pe.bindings);
    if (s == LITRYN_OK &&
        (bytes.length != total - kept_total - omitted + remade || pe.logical != total))
    {
        s = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (s != LITRYN_OK)
    {
        litryn_vector_destroy(&bytes);
        litryn_vector_destroy(&offsets);
        return s;
    }
    *out = bytes;
    *ends = offsets;
    return LITRYN_OK;
}

bool litryn_native_packet_head(const unsigned char *head, size_t length, size_t *lines,
                               size_t *runs)
{
    if (!head || length < PAGE_HEAD)
    {
        return false;
    }
    *lines = get32(head + PAGE);
    *runs = get32(head + PAGE + 4);
    return true;
}

bool litryn_native_packet_heads_alike(const unsigned char *a, size_t a_length,
                                      const unsigned char *b, size_t b_length)
{
    if (!a || !b || a_length != b_length || a_length < RUNS_AT || memcmp(a, b, PAGE_HEAD))
    {
        return false;
    }
    const size_t runs = get32(a + PAGE + 4);
    if (runs > (a_length - RUNS_AT) / RUN_BINDINGS)
    {
        return false;
    }
    const size_t rest = RUNS_AT + runs * RUN_BINDINGS;
    return !memcmp(a + rest, b + rest, a_length - rest);
}

litryn_result
litryn_native_inspection_segments(litryn_allocator a, const litryn_native_inspection *v,
                                  const litryn_native_edit *edit, const litryn_packet_kept *kept,
                                  const size_t *kept_lines, size_t cap, litryn_vector *out,
                                  litryn_vector *ends, litryn_packet_pages *pages)
{
    return segments(a, v, edit, kept, kept_lines, 0, 0, cap, out, ends, pages);
}

litryn_result litryn_native_inspection_restore_units(litryn_allocator a,
                                                     const litryn_native_inspection *v,
                                                     const litryn_native_edit *edit,
                                                     const litryn_packet_kept *kept, size_t pages,
                                                     litryn_packet_kept lines, size_t cap,
                                                     litryn_vector *out, litryn_vector *ends)
{
    if (!pages || !kept)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return segments(a, v, edit, kept, lines.lengths, pages, lines.count, cap, out, ends, NULL);
}

bool litryn_native_inspection_is_segmented(const void *bytes, size_t n)
{
    return bytes && n >= 8 && !memcmp(bytes, "LNI\023LE\0\0", 8);
}

static litryn_result rebind(litryn_u64 base, litryn_u32 relative, litryn_u64 *out)
{
    if (relative == NONE32 || (litryn_u64)relative > UINT64_MAX - base)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = base + relative;
    return LITRYN_OK;
}

/* Cursors over the flat record arrays being reconstructed. */
typedef struct flat_writer
{
    unsigned char *page, *box, *region, *contributor, *cell, *bend;
} flat_writer;

/* A line as the head states it: where its records stand and what they are relative to. */
typedef struct line_head
{
    litryn_i64 extent[4];
    litryn_u64 bases[BASES];
    litryn_u64 order;
    size_t regions, contributors, cells, bends;
} line_head;

#define REQUIRE(test) \
    do \
    { \
        if (!(test)) \
            return LITRYN_ERROR_INVALID_ARGUMENT; \
    } while (0)

/* A page's head unit as read: its line and run counts, its size and its bindings made absolute. */
typedef struct page_head
{
    size_t lines, runs, size;
    run_bindings base;
} page_head;

/* was plus an i64 difference (modulo 2^64): a sum past the u64 range refuses. */
static litryn_result add_difference(litryn_u64 was, litryn_u64 difference, litryn_u64 *out)
{
    const litryn_u64 now = was + difference;
    REQUIRE((difference >> 63) ? now < was : now >= was);
    *out = now;
    return LITRYN_OK;
}

/* A page's head unit at hp (n bytes left), checked: its line and run counts (at most lines_left
 * lines, every run holding some), its size, and its bindings made absolute from the previous
 * page's. */
static litryn_result page_head_read(const unsigned char *hp, size_t n, bool framed,
                                    size_t lines_left, const run_bindings *previous, page_head *h)
{
    REQUIRE(n >= RUNS_AT);
    h->lines = get32(hp + PAGE);
    h->runs = get32(hp + PAGE + 4);
    REQUIRE(h->lines <= lines_left && h->runs <= h->lines && (h->runs || !h->lines));
    h->size = RUNS_AT;
    TRY(add(&h->size, h->runs, RUN_BINDINGS + 4u, n));
    TRY(add(&h->size, h->lines, line_entry(framed), n));
    const unsigned char *counts = hp + RUNS_AT + h->runs * RUN_BINDINGS;
    size_t sum = 0;
    for (size_t r = 0; r < h->runs; ++r)
    {
        const size_t lines = get32(counts + r * 4u);
        REQUIRE(lines && lines <= h->lines - sum);
        sum += lines;
    }
    REQUIRE(sum == h->lines);
    TRY(add_difference(previous->order, get(hp + PAGE_HEAD), &h->base.order));
    for (size_t k = 0; k < BASES; ++k)
    {
        TRY(add_difference(previous->bases[k], get(hp + PAGE_HEAD + 8 + k * 8), &h->base.bases[k]));
    }
    return LITRYN_OK;
}

/* Run r of a head read by page_head_read: its bindings made absolute, and its line count. */
static litryn_result head_run(const unsigned char *hp, const page_head *h, size_t r,
                              run_bindings *out, size_t *lines)
{
    const unsigned char *t = hp + RUNS_AT + r * RUN_BINDINGS;
    TRY(add_difference(h->base.order, get(t), &out->order));
    for (size_t k = 0; k < BASES; ++k)
    {
        const litryn_u64 v = get(t + 8 + k * 8);
        REQUIRE(v <= UINT64_MAX - h->base.bases[k]);
        out->bases[k] = h->base.bases[k] + v;
    }
    *lines = get32(hp + RUNS_AT + h->runs * RUN_BINDINGS + r * 4u);
    return LITRYN_OK;
}

/* Line i's entry in a head read by page_head_read. */
static const unsigned char *head_entry(const unsigned char *hp, const page_head *h, size_t i,
                                       bool framed)
{
    return hp + RUNS_AT + h->runs * (RUN_BINDINGS + 4u) + i * line_entry(framed);
}

/* A line's head entry made absolute by its run's bindings. */
static litryn_result read_line_head(const unsigned char *entry, bool framed,
                                    const run_bindings *run, line_head *h)
{
    h->order = 0;
    if (framed)
    {
        REQUIRE(get32(entry + 32) != NONE32 &&
                (litryn_u64)get32(entry + 32) <= UINT64_MAX - run->order);
        h->order = run->order + get32(entry + 32);
    }
    const unsigned char *p = entry + (framed ? LINE_FRAMED : 0u);
    for (size_t k = 0; k < 4; ++k)
    {
        h->extent[k] = signed_value(get(p + k * 8));
    }
    for (size_t k = 0; k < BASES; ++k)
    {
        TRY(rebind(run->bases[k], get32(p + 32 + k * 4), &h->bases[k]));
    }
    h->regions = get32(p + 52);
    h->contributors = get32(p + 56);
    h->cells = get32(p + 60);
    h->bends = get32(p + 64);
    return h->bends <= h->cells ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* One line's flat records from its unit: page, global line and first contributor given. */
static litryn_result flatten_line(flat_writer *w, const unsigned char *u, const line_head *h,
                                  size_t page, size_t line, size_t first_contributor)
{
    const litryn_u64 *b = h->bases;
    size_t taken = 0; /* Contributors of the line's regions so far. */
    size_t bent = 0;  /* Its turned cells so far. */
    const unsigned char *contributor = u + h->regions * LINE_REGION;
    for (size_t i = 0; i < h->regions; ++i, u += LINE_REGION)
    {
        litryn_i64 bounds[4];
        get_bounds(u, h->extent, bounds);
        for (size_t k = 0; k < 4; ++k)
        {
            put(w->region + k * 8, (litryn_u64)bounds[k]);
        }
        put(w->region + 32, page);
        put(w->region + 40, line);
        if (get32(u + 32) == NONE32)
        {
            put(w->region + 48, UINT64_MAX);
        }
        else
        {
            litryn_u64 value;
            TRY(rebind(b[BASE_CLUSTER], get32(u + 32), &value));
            put(w->region + 48, value);
        }
        const litryn_u32 first = get32(u + 36);
        const litryn_u32 count = get32(u + 40);
        const litryn_u32 packed = get32(u + 48);
        if (first != taken || count > h->contributors - taken || packed > 0xffffffu)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_u64 target = 0;
        if (((packed >> 16) & 255u) == (litryn_u32)LITRYN_INSPECTION_EDIT_TARGET)
        {
            TRY(rebind(b[BASE_TARGET], get32(u + 44), &target));
        }
        else if (get32(u + 44))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        put(w->region + 56, (litryn_u64)first_contributor + first);
        put(w->region + 64, count);
        put(w->region + 72, packed & 255u);
        put(w->region + 80, (packed >> 8) & 255u);
        put(w->region + 88, (packed >> 16) & 255u);
        put(w->region + 96, target);
        w->region += REGION;
        taken += count;
    }
    if (taken != h->contributors)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < h->contributors; ++i, contributor += 4u)
    {
        litryn_u64 id;
        TRY(rebind(b[BASE_COMPONENT], get32(contributor), &id));
        put(w->contributor, id);
        w->contributor += 8;
    }
    u = contributor;
    for (size_t i = 0; i < h->cells; ++i, u += LINE_CELL)
    {
        litryn_u64 value;
        TRY(rebind(b[BASE_TARGET], get32(u), &value));
        put(w->cell, value);
        put(w->cell + 8, page);
        put(w->cell + 16, line);
        if (get32(u + 4) == NONE32)
        {
            put(w->cell + 24, UINT64_MAX);
        }
        else
        {
            TRY(rebind(b[BASE_CLUSTER], get32(u + 4), &value));
            put(w->cell + 24, value);
        }
        TRY(rebind(b[BASE_LOGICAL], get32(u + 8), &value));
        put(w->cell + 32, value);
        put(w->cell + 40, get32(u + 12));
        litryn_i64 bounds[4];
        get_bounds(u + 24, h->extent, bounds);
        for (size_t k = 0; k < 4; ++k)
        {
            put(w->cell + 48 + k * 8, (litryn_u64)bounds[k]);
        }
        put(w->cell + 80, get32(u + 20));
        TRY(rebind(b[BASE_GROUP], get32(u + 16), &value));
        put(w->cell + 88, value);
        w->cell += CELL;
        bent += (get32(u + 20) & BENT_FLAG) != 0;
    }
    /* Its turned cells' bends, made absolute (encode_line). */
    if (bent != h->bends)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < h->bends; ++i, u += BEND)
    {
        litryn_native_edit_bend e;
        get_bend(u, &e);
        for (size_t j = 0; j < 2; ++j)
        {
            e.place[j] = (litryn_i64)((litryn_u64)e.place[j] + (litryn_u64)h->extent[j]);
            e.anchor[j] = (litryn_i64)((litryn_u64)e.anchor[j] + (litryn_u64)h->extent[j]);
        }
        put_bend(w->bend, &e);
        w->bend += BEND;
    }
    return LITRYN_OK;
}

/* A framed line's box from its head entry, as the flat form holds it. */
static void flatten_box(flat_writer *w, const unsigned char *entry, size_t page, litryn_u64 order)
{
    memcpy(w->box, entry, 32);
    put(w->box + 32, page);
    put(w->box + 40, order);
    put(w->box + 48, get32(entry + 36));
    w->box += LINE_BOX;
}

/* Where the reader's pages and lines stand in a packet and in its decoded records. */
typedef struct page_info
{
    size_t first_line, lines, first_region, regions, first_contributor, contributors;
    size_t first_cell, cells;
    size_t inspection_segment, edit_segment;
} page_info;

typedef struct line_info
{
    line_head head;
    size_t page, first_region, first_contributor, first_cell;
} line_info;

/* A publication packet's header: its counts, where its components and pages start. */
typedef struct segmented_head
{
    litryn_inspection_descriptors d;
    size_t cells, flat, components_at, pages_at;
    size_t bent; /* Turned cells: their bends follow the cells in the flat form. */
} segmented_head;

static litryn_result segmented_head_read(const unsigned char *p, size_t n, size_t cap,
                                         segmented_head *h)
{
    if (n < SEGMENT_HEAD || memcmp(p, "LNI\023LE\0\0", 8))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *h = (segmented_head){.d.identity = {get(p + 16), get(p + 24), get(p + 32), get(p + 40),
                                         get(p + 48), get(p + 56)}};
    litryn_inspection_descriptors *d = &h->d;
    litryn_native_edit_descriptors e = {0};
    TRY(size_value(p + 64, &d->pages));
    TRY(size_value(p + 72, &d->lines));
    TRY(size_value(p + 80, &d->clusters));
    TRY(size_value(p + 88, &d->component_count));
    TRY(size_value(p + 96, &d->region_count));
    TRY(size_value(p + 104, &d->contributor_count));
    TRY(size_value(p + 112, &d->edit_target_count));
    TRY(size_value(p + 120, &h->cells));
    if (get(p + 128) > 1)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(size_value(p + 144, &h->bent));
    d->framed = get(p + 128) != 0;
    e.count = h->cells;
    size_t declared;
    TRY(size_value(p + 136, &declared));
    if (h->bent > h->cells)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(packet_size(d, &e, h->bent, cap, &h->flat));
    if (declared != h->flat)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    h->components_at = SEGMENT_HEAD;
    h->pages_at = h->components_at;
    TRY(add(&h->pages_at, d->component_count, 16u, n));
    return LITRYN_OK;
}

/* The flat form's layout for these counts, writer cursors at its record arrays. */
static flat_writer flat_layout(unsigned char *f, const litryn_inspection_descriptors *d,
                               size_t cells)
{
    flat_writer w = {.page = f + HEADER};
    w.box = w.page + d->pages * PAGE;
    const size_t boxes = d->framed ? d->lines * LINE_BOX : 0u;
    w.region = w.box + boxes + d->component_count * 16u;
    w.contributor = w.region + d->region_count * REGION;
    w.cell = w.contributor + d->contributor_count * 8u;
    w.bend = w.cell + cells * CELL;
    return w;
}

/* One page's head unit and line units at p (n bytes left), checked against the packet's remaining
 * counts, its bindings from the previous page's (*base, which becomes its own); its flat records
 * written and its lines recorded when asked. */
static litryn_result flatten_page(size_t page, const unsigned char *p, size_t n, bool framed,
                                  flat_writer *w, page_cursor *at, const page_cursor *limit,
                                  run_bindings *base, page_info *info, line_info *lines,
                                  size_t *used)
{
    page_head ph;
    TRY(page_head_read(p, n, framed, limit->line - at->line, base, &ph));
    *base = ph.base;
    memcpy(w->page, p, PAGE);
    w->page += PAGE;
    const page_cursor first = *at;
    const unsigned char *u = p + ph.size;
    size_t left = n - ph.size;
    size_t line = 0;
    for (size_t r = 0; r < ph.runs; ++r)
    {
        run_bindings run;
        size_t run_lines;
        TRY(head_run(p, &ph, r, &run, &run_lines));
        for (size_t i = 0; i < run_lines; ++i, ++line)
        {
            const unsigned char *e = head_entry(p, &ph, line, framed);
            line_head h;
            TRY(read_line_head(e, framed, &run, &h));
            if (h.regions > limit->region - at->region ||
                h.contributors > limit->contributor - at->contributor ||
                h.cells > limit->cell - at->cell || h.bends > limit->bent - at->bent ||
                line_bytes(h.regions, h.contributors, h.cells, h.bends) > left)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            if (framed)
            {
                flatten_box(w, e, page, h.order);
            }
            TRY(flatten_line(w, u, &h, page, at->line, at->contributor));
            if (lines)
            {
                lines[at->line] = (line_info){h, page, at->region, at->contributor, at->cell};
            }
            const size_t bytes = line_bytes(h.regions, h.contributors, h.cells, h.bends);
            u += bytes;
            left -= bytes;
            ++at->line;
            at->region += h.regions;
            at->contributor += h.contributors;
            at->cell += h.cells;
            at->bent += h.bends;
        }
    }
    if (line != ph.lines)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (info)
    {
        *info = (page_info){first.line,        ph.lines,
                            first.region,      at->region - first.region,
                            first.contributor, at->contributor - first.contributor,
                            first.cell,        at->cell - first.cell,
                            SIZE_MAX,          SIZE_MAX};
    }
    *used = (size_t)(u - p);
    return LITRYN_OK;
}

/* The whole packet flattened; with info and lines, its pages and lines recorded too. */
static litryn_result flatten_all(litryn_allocator a, const unsigned char *p, size_t n,
                                 const segmented_head *h, litryn_vector *flat, page_info *info,
                                 line_info *lines)
{
    if (get(p + 8) != n || h->pages_at > n)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_inspection_descriptors *d = &h->d;
    litryn_vector out = {0};
    TRY(litryn_vector_init(&out, a, 1, 1));
    litryn_result s = litryn_vector_reserve(&out, h->flat);
    if (s == LITRYN_OK)
    {
        unsigned char *f = out.data;
        memcpy(f, "LNI\020LE\0\0", 8);
        put(f + 8, h->flat);
        memcpy(f + 16, p + 16, HEADER - 16);
        flat_writer w = flat_layout(f, d, h->cells);
        if (d->component_count)
        {
            memcpy(w.region - d->component_count * 16u, p + h->components_at,
                   d->component_count * 16u);
        }
        size_t cursor = h->pages_at;
        run_bindings base = {0};
        page_cursor at = {0};
        const page_cursor limit = {.line = d->lines,
                                   .region = d->region_count,
                                   .contributor = d->contributor_count,
                                   .cell = h->cells,
                                   .inspection_segment = SIZE_MAX,
                                   .edit_segment = SIZE_MAX,
                                   .bent = h->bent};
        for (size_t page = 0; s == LITRYN_OK && page < d->pages; ++page)
        {
            size_t used = 0;
            s = flatten_page(page, p + cursor, n - cursor, d->framed, &w, &at, &limit, &base,
                             info ? &info[page] : NULL, lines, &used);
            cursor += used;
        }
        if (s == LITRYN_OK &&
            (cursor != n || at.line != limit.line || at.region != limit.region ||
             at.contributor != limit.contributor || at.cell != limit.cell || at.bent != limit.bent))
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (s != LITRYN_OK)
    {
        litryn_vector_destroy(&out);
        return s;
    }
    out.length = h->flat;
    *flat = out;
    return LITRYN_OK;
}

litryn_result litryn_native_inspection_flatten(litryn_allocator a, const void *bytes, size_t n,
                                               size_t cap, litryn_vector *flat)
{
    if (!flat || !cap || !litryn_native_inspection_is_segmented(bytes, n))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    segmented_head h;
    TRY(segmented_head_read(bytes, n, cap, &h));
    return flatten_all(a, bytes, n, &h, flat, NULL, NULL);
}

/* What a reader keeps of a publication packet to decode the next one's changed lines only: each
 * page's and line's place in the records and each line's head (extent, bases, counts), and the
 * segments each page's records became in each index (SIZE_MAX: none). */
struct litryn_native_inspection_pages
{
    litryn_allocator allocator;
    size_t page_count, line_count;
    page_info *pages;
    line_info *lines;
};

void litryn_native_inspection_pages_destroy(litryn_native_inspection_pages *k)
{
    if (k)
    {
        litryn_deallocate(k->allocator, k->pages, k->page_count * sizeof(page_info),
                          _Alignof(page_info));
        litryn_deallocate(k->allocator, k->lines, k->line_count * sizeof(line_info),
                          _Alignof(line_info));
        litryn_deallocate(k->allocator, k, sizeof(*k), _Alignof(litryn_native_inspection_pages));
    }
}

/* The base's segment k is on which page: maps page to segment for both indexes. */
static void segments_by_page(const litryn_native_inspection *v, const litryn_native_edit *e,
                             page_info *info, size_t pages)
{
    for (size_t i = 0; i < pages; ++i)
    {
        info[i].inspection_segment = info[i].edit_segment = SIZE_MAX;
    }
    litryn_inspection_view iv;
    litryn_inspection_work w;
    if (litryn_native_inspection_get(v, &iv, &w) == LITRYN_OK)
    {
        for (size_t k = 0; k < iv.segment_count; ++k)
        {
            litryn_inspection_segment g;
            if (litryn_native_inspection_segment(v, k, &g) == LITRYN_OK && g.page < pages)
            {
                info[g.page].inspection_segment = k;
            }
        }
    }
    litryn_native_edit_view ev;
    if (e && litryn_native_edit_get(e, &ev) == LITRYN_OK)
    {
        for (size_t k = 0; k < ev.segment_count; ++k)
        {
            litryn_native_edit_segment g;
            if (litryn_native_edit_segment_get(e, k, &g) == LITRYN_OK && g.page < pages)
            {
                info[g.page].edit_segment = k;
            }
        }
    }
}

/* Records a decoded packet's pages and lines (taking both arrays). */
static litryn_result pages_record(litryn_allocator a, size_t page_count, size_t line_count,
                                  page_info **info, line_info **lines,
                                  litryn_native_inspection_pages **out)
{
    litryn_native_inspection_pages *k = NULL;
    TRY(litryn_allocate(a, sizeof(*k), _Alignof(litryn_native_inspection_pages), (void **)&k));
    *k = (litryn_native_inspection_pages){.allocator = a,
                                          .page_count = page_count,
                                          .line_count = line_count,
                                          .pages = *info,
                                          .lines = *lines};
    *info = NULL;
    *lines = NULL;
    *out = k;
    return LITRYN_OK;
}

#define ALLOC(ptr, count, T) \
    if (s == LITRYN_OK && (count)) \
    s = (count) > SIZE_MAX / sizeof(T) \
            ? LITRYN_ERROR_LIMIT \
            : litryn_allocate(a, (count) * sizeof(T), _Alignof(T), (void **)&(ptr))

litryn_result litryn_native_inspection_decode_publication(litryn_allocator a, const void *bytes,
                                                          size_t n, size_t cap,
                                                          litryn_inspection_limits limits,
                                                          litryn_native_inspection **out,
                                                          litryn_native_edit **edit,
                                                          litryn_native_inspection_pages **pages)
{
    if (!bytes || !out || !edit || !pages)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const unsigned char *p = bytes;
    segmented_head h;
    TRY(segmented_head_read(p, n, cap, &h));
    page_info *info = NULL;
    line_info *lines = NULL;
    litryn_result s = LITRYN_OK;
    ALLOC(info, h.d.pages, page_info);
    ALLOC(lines, h.d.lines, line_info);
    litryn_vector flat = {0};
    if (s == LITRYN_OK)
    {
        s = flatten_all(a, p, n, &h, &flat, info, lines);
    }
    litryn_native_inspection *v = NULL;
    litryn_native_edit *e = NULL;
    if (s == LITRYN_OK)
    {
        s = litryn_native_inspection_decode(a, flat.data, flat.length, cap, limits, &v, &e);
    }
    litryn_vector_destroy(&flat);
    if (s == LITRYN_OK)
    {
        segments_by_page(v, e, info, h.d.pages);
        s = pages_record(a, h.d.pages, h.d.lines, &info, &lines, pages);
    }
    if (s == LITRYN_OK)
    {
        *out = v;
        *edit = e;
    }
    else
    {
        litryn_native_inspection_destroy(v);
        litryn_native_edit_destroy(e);
    }
    litryn_deallocate(a, info, h.d.pages * sizeof(*info), _Alignof(page_info));
    litryn_deallocate(a, lines, h.d.lines * sizeof(*lines), _Alignof(line_info));
    return s;
}

static litryn_result size_value_u64(litryn_u64 v, size_t *out)
{
    REQUIRE(v <= SIZE_MAX);
    *out = (size_t)v;
    return LITRYN_OK;
}

/* new = old + (now - was), each a full-width number: refuses what leaves the size range. */
static litryn_result shifted(size_t old, litryn_u64 now, litryn_u64 was, size_t *out)
{
    if (now >= was)
    {
        const litryn_u64 up = now - was;
        if (up > (litryn_u64)SIZE_MAX - old)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        *out = old + (size_t)up;
        return LITRYN_OK;
    }
    const litryn_u64 down = was - now;
    if (down > old)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = old - (size_t)down;
    return LITRYN_OK;
}

/* A number relative to one base, made relative to another: what the line's unit holds is the
 * same, so the result is what decoding that unit at the new base gives. */
static litryn_result rebase(litryn_u64 value, litryn_u64 was, litryn_u64 now, litryn_u64 *out)
{
    REQUIRE(value >= was && value - was < NONE32 && value - was <= UINT64_MAX - now);
    *out = now + (value - was);
    return LITRYN_OK;
}

/* A base line's flat records, moved to where the new head places them: the line's unit is the
 * base line's, so each record's relative fields are the base record's. */
static litryn_result move_line(flat_writer *w, readers *base, size_t was_line,
                               const line_info *from, const line_head *to, size_t page, size_t line,
                               size_t first_contributor)
{
    const litryn_i64 *x = from->head.extent;
    const litryn_i64 *y = to->extent;
    const litryn_u64 *bx = from->head.bases;
    const litryn_u64 *by = to->bases;
    litryn_u64 value;
    for (size_t i = 0; i < to->regions; ++i)
    {
        litryn_inspection_region r;
        TRY(litryn_inspection_read_region(&base->inspection, from->first_region + i, &r));
        REQUIRE(r.line == was_line && r.first_contributor >= from->first_contributor);
        put(w->region, (litryn_u64)y[0] + ((litryn_u64)r.left - (litryn_u64)x[0]));
        put(w->region + 8, (litryn_u64)y[1] + ((litryn_u64)r.top - (litryn_u64)x[1]));
        put(w->region + 16, (litryn_u64)y[2] - ((litryn_u64)x[2] - (litryn_u64)r.right));
        put(w->region + 24, (litryn_u64)y[3] - ((litryn_u64)x[3] - (litryn_u64)r.bottom));
        put(w->region + 32, page);
        put(w->region + 40, line);
        if (r.cluster == SIZE_MAX)
        {
            put(w->region + 48, UINT64_MAX);
        }
        else
        {
            TRY(rebase(r.cluster, bx[BASE_CLUSTER], by[BASE_CLUSTER], &value));
            put(w->region + 48, value);
        }
        put(w->region + 56,
            (litryn_u64)first_contributor + (r.first_contributor - from->first_contributor));
        put(w->region + 64, r.contributor_count);
        put(w->region + 72, (litryn_u64)r.kind);
        put(w->region + 80,
            (r.ordinary ? 1u : 0u) | (r.layout_generated ? 2u : 0u) | (r.direct_source ? 4u : 0u));
        put(w->region + 88, (litryn_u64)r.edit_state);
        value = 0;
        if (r.edit_state == LITRYN_INSPECTION_EDIT_TARGET)
        {
            TRY(rebase(r.edit_target, bx[BASE_TARGET], by[BASE_TARGET], &value));
        }
        put(w->region + 96, value);
        w->region += REGION;
    }
    for (size_t i = 0; i < to->contributors; ++i)
    {
        size_t component;
        TRY(litryn_inspection_read_contributor(&base->inspection, from->first_contributor + i,
                                               &component));
        TRY(rebase(component, bx[BASE_COMPONENT], by[BASE_COMPONENT], &value));
        put(w->contributor, value);
        w->contributor += 8;
    }
    for (size_t i = 0; i < to->cells; ++i)
    {
        litryn_native_edit_cell k;
        TRY(litryn_native_edit_read(&base->edit, from->first_cell + i, &k));
        REQUIRE(k.line == was_line && !k.bent);
        TRY(rebase(k.target, bx[BASE_TARGET], by[BASE_TARGET], &value));
        put(w->cell, value);
        put(w->cell + 8, page);
        put(w->cell + 16, line);
        if (k.cluster == SIZE_MAX)
        {
            put(w->cell + 24, UINT64_MAX);
        }
        else
        {
            TRY(rebase(k.cluster, bx[BASE_CLUSTER], by[BASE_CLUSTER], &value));
            put(w->cell + 24, value);
        }
        TRY(rebase(k.start, bx[BASE_LOGICAL], by[BASE_LOGICAL], &value));
        put(w->cell + 32, value);
        put(w->cell + 40, k.length);
        put(w->cell + 48, (litryn_u64)y[0] + ((litryn_u64)k.left - (litryn_u64)x[0]));
        put(w->cell + 56, (litryn_u64)y[1] + ((litryn_u64)k.top - (litryn_u64)x[1]));
        put(w->cell + 64, (litryn_u64)y[2] - ((litryn_u64)x[2] - (litryn_u64)k.right));
        put(w->cell + 72, (litryn_u64)y[3] - ((litryn_u64)x[3] - (litryn_u64)k.bottom));
        put(w->cell + 80, cell_flags(&k));
        TRY(rebase(k.navigation_group, bx[BASE_GROUP], by[BASE_GROUP], &value));
        put(w->cell + 88, value);
        w->cell += CELL;
    }
    return LITRYN_OK;
}

/* How a page taken whole from a base page moves: one difference per binding for all its lines. */
typedef struct page_shift
{
    litryn_u64 target[2], group[2], component[2], logical[2], cluster[2];
} page_shift;

/* Whether a page (its head at hp, read as ph; its lines at current) is base page j
 * entire, its lines in order with the same geometry and counts, every binding moved alike: then the
 * base page's chunks stand for it, moved by m. A line with no record of a kind holds its run's
 * binding for it, which moves as the run does, so every line takes part. Keep checked boxes in
 * staging. If a later line fails the check, decoding the page replaces all of them. */
static bool whole_page(const unsigned char *hp, const page_head *ph, const line_info *current,
                       litryn_line_box *placed, const size_t *reused,
                       const litryn_native_inspection_pages *base, const litryn_page_box *boxes,
                       const litryn_native_inspection *base_inspection, size_t *page_out,
                       page_shift *m)
{
    const size_t count = ph->lines;
    if (!count || reused[0] == SIZE_MAX || reused[0] >= base->line_count)
    {
        return false;
    }
    const line_info *first = &base->lines[reused[0]];
    const page_info *g = first->page < base->page_count ? &base->pages[first->page] : NULL;
    if (!g || g->first_line != reused[0] || g->lines != count)
    {
        return false;
    }
    unsigned char was[PAGE];
    put_page_box(was, boxes[first->page]);
    if (memcmp(hp, was, PAGE))
    {
        return false;
    }
    litryn_u64 *pairs[BASES] = {m->cluster, m->target, m->group, m->component, m->logical};
    for (size_t i = 0; i < count; ++i)
    {
        if (reused[i] != reused[0] + i)
        {
            return false;
        }
        const line_info *b = &base->lines[reused[0] + i];
        const line_head *h = &current[i].head;
        /* The caller checked the counts and bends of every reused line. */
        if (memcmp(h->extent, b->head.extent, sizeof(h->extent)))
        {
            return false;
        }
        for (size_t k = 0; k < BASES; ++k)
        {
            if (!i)
            {
                pairs[k][0] = h->bases[k];
                pairs[k][1] = b->head.bases[k];
            }
            else if (h->bases[k] - b->head.bases[k] != pairs[k][0] - pairs[k][1])
            {
                return false;
            }
        }
        if (placed)
        {
            const unsigned char *e = head_entry(hp, ph, i, true);
            litryn_line_box x;
            size_t hint = first->page;
            if (litryn_native_inspection_line_box(base_inspection, reused[0] + i, &hint, &x) !=
                LITRYN_OK)
            {
                return false;
            }
            if (signed_value(get(e)) != x.left || signed_value(get(e + 8)) != x.top ||
                signed_value(get(e + 16)) != x.right || signed_value(get(e + 24)) != x.bottom ||
                get32(e + 36) != x.frame)
            {
                return false;
            }
            placed[i] = x;
        }
    }
    *page_out = first->page;
    return true;
}

/* The encoded records fit the declared packet. Allow separately for
 * alignment and the typed records used when rebuilding one page. */
static litryn_result page_scratch_size(size_t *bytes, size_t regions, size_t contributors,
                                       size_t cells, size_t boxes, size_t bends)
{
    TRY(add(bytes, _Alignof(max_align_t) - 1, 1, SIZE_MAX));
    TRY(add(bytes, regions, sizeof(litryn_inspection_region), SIZE_MAX));
    TRY(add(bytes, contributors, sizeof(size_t), SIZE_MAX));
    TRY(add(bytes, cells, sizeof(litryn_native_edit_cell), SIZE_MAX));
    TRY(add(bytes, boxes, sizeof(litryn_line_box), SIZE_MAX));
    return add(bytes, bends ? cells : 0, sizeof(litryn_native_edit_bend), SIZE_MAX);
}

litryn_result litryn_native_inspection_decode_changed(
    litryn_allocator a, const void *bytes, size_t n, const size_t *reused, size_t line_count,
    const litryn_native_inspection_pages *base_pages, const litryn_native_inspection *base,
    const litryn_native_edit *base_edit, size_t cap, litryn_inspection_limits limits,
    litryn_native_inspection **out, litryn_native_edit **edit,
    litryn_native_inspection_pages **pages)
{
    if (!bytes || !out || !edit || !pages || !base_pages || !base || !base_edit ||
        !limits.deferred || (line_count && !reused))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const unsigned char *p = bytes;
    segmented_head h;
    TRY(segmented_head_read(p, n, cap, &h));
    litryn_inspection_descriptors d = h.d;
    REQUIRE(line_count == d.lines && h.pages_at <= n);
    litryn_inspection_view bv;
    litryn_inspection_work bw;
    TRY(litryn_native_inspection_get(base, &bv, &bw));
    REQUIRE(bv.pages == base_pages->page_count && bv.lines == base_pages->line_count &&
            bv.framed == d.framed && (!bv.lines || base_pages->lines));
    for (size_t i = 0; i < line_count; ++i)
    {
        REQUIRE(reused[i] == SIZE_MAX || reused[i] < base_pages->line_count);
    }
    readers from = {.inspection = {.inspection = base}, .edit = {.index = base_edit}};
    page_info *info = NULL;
    line_info *linfo = NULL;
    litryn_page_box *boxes = NULL;
    litryn_line_box *lines = NULL;
    litryn_inspection_component *components = NULL;
    litryn_inspection_segment *isegments = NULL;
    litryn_native_edit_segment *esegments = NULL;
    const litryn_native_inspection **isources = NULL;
    const litryn_native_edit **esources = NULL;
    size_t *ifrom = NULL;
    size_t *efrom = NULL;
    unsigned char *scratch = NULL;
    size_t scratch_bytes = 0;
    size_t icount = 0;
    size_t ecount = 0;
    litryn_result s = LITRYN_OK;
    ALLOC(info, d.pages, page_info);
    ALLOC(linfo, d.lines, line_info);
    ALLOC(boxes, d.pages, litryn_page_box);
    ALLOC(lines, d.framed ? d.lines : 0, litryn_line_box);
    ALLOC(components, d.component_count, litryn_inspection_component);
    ALLOC(isegments, d.pages, litryn_inspection_segment);
    ALLOC(esegments, d.pages, litryn_native_edit_segment);
    ALLOC(isources, d.pages, const litryn_native_inspection *);
    ALLOC(esources, d.pages, const litryn_native_edit *);
    ALLOC(ifrom, d.pages, size_t);
    ALLOC(efrom, d.pages, size_t);
    /* Components, as the flat form holds them. */
    for (size_t i = 0; s == LITRYN_OK && i < d.component_count; ++i)
    {
        const unsigned char *c = p + h.components_at + i * 16u;
        if (get(c) == UINT64_MAX)
        {
            components[i].parent = SIZE_MAX;
        }
        else
        {
            s = size_value(c, &components[i].parent);
        }
        if (s == LITRYN_OK)
        {
            s = size_value(c + 8, &components[i].end);
        }
    }
    const page_cursor limit = {.line = d.lines,
                               .region = d.region_count,
                               .contributor = d.contributor_count,
                               .cell = h.cells,
                               .inspection_segment = SIZE_MAX,
                               .edit_segment = SIZE_MAX,
                               .bent = h.bent};
    page_cursor at = {0};
    size_t cursor = h.pages_at;
    run_bindings base_bindings = {0};
    for (size_t page = 0; s == LITRYN_OK && page < d.pages; ++page)
    {
        page_head ph;
        if (cursor > n)
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        const unsigned char *hp = p + cursor;
        s = page_head_read(hp, n - cursor, d.framed, limit.line - at.line, &base_bindings, &ph);
        if (s != LITRYN_OK)
        {
            break;
        }
        const size_t count = ph.lines;
        if ((count || ph.runs) && !linfo)
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        /* Each line's head made absolute into its line_info, then its place. */
        for (size_t i = 0, line = 0; s == LITRYN_OK && i < ph.runs; ++i)
        {
            run_bindings run;
            size_t run_lines = 0;
            s = head_run(hp, &ph, i, &run, &run_lines);
            for (size_t k = 0; s == LITRYN_OK && k < run_lines; ++k, ++line)
            {
                s = read_line_head(head_entry(hp, &ph, line, d.framed), d.framed, &run,
                                   &linfo[at.line + line].head);
            }
        }
        if (s != LITRYN_OK)
        {
            break;
        }
        base_bindings = ph.base;
        cursor += ph.size;
        page_info *f = &info[page];
        *f = (page_info){.first_line = at.line,
                         .lines = count,
                         .first_region = at.region,
                         .first_contributor = at.contributor,
                         .first_cell = at.cell,
                         .inspection_segment = SIZE_MAX,
                         .edit_segment = SIZE_MAX};
        /* Every count bounded before anything is read. */
        size_t regions = 0;
        size_t contributors = 0;
        size_t cells = 0;
        size_t bends = 0;
        size_t arrived = 0; /* Bytes of the page's lines that follow its head. */
        for (size_t i = 0; s == LITRYN_OK && i < count; ++i)
        {
            line_info *l = &linfo[at.line + i];
            l->page = page;
            if (l->head.regions > limit.region - at.region - regions ||
                l->head.contributors > limit.contributor - at.contributor - contributors ||
                l->head.cells > limit.cell - at.cell - cells ||
                l->head.bends > limit.bent - at.bent - bends)
            {
                s = LITRYN_ERROR_INVALID_ARGUMENT;
                break;
            }
            l->first_region = at.region + regions;
            l->first_contributor = at.contributor + contributors;
            l->first_cell = at.cell + cells;
            regions += l->head.regions;
            contributors += l->head.contributors;
            cells += l->head.cells;
            bends += l->head.bends;
            const line_info *b =
                reused[at.line + i] == SIZE_MAX ? NULL : &base_pages->lines[reused[at.line + i]];
            /* A turned line is built again each time, so no reused line has a bend. */
            if (b && (b->head.regions != l->head.regions ||
                      b->head.contributors != l->head.contributors ||
                      b->head.cells != l->head.cells || b->head.bends || l->head.bends))
            {
                s = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            arrived +=
                b ? 0
                  : line_bytes(l->head.regions, l->head.contributors, l->head.cells, l->head.bends);
        }
        if (s != LITRYN_OK || arrived > n - cursor)
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        f->regions = regions;
        f->contributors = contributors;
        f->cells = cells;
        size_t j;
        page_shift m;
        if (count && whole_page(hp, &ph, linfo + at.line, d.framed ? lines + at.line : NULL,
                                reused + at.line, base_pages, bv.page_boxes, base, &j, &m))
        {
            /* The base page's chunks, moved by the new bindings. */
            const page_info *g = &base_pages->pages[j];
            boxes[page] = bv.page_boxes[j];
            for (size_t i = 0; d.framed && s == LITRYN_OK && i < count; ++i)
            {
                litryn_line_box *box = &lines[at.line + i];
                box->page = page;
                s = size_value_u64(linfo[at.line + i].head.order, &box->order);
            }
            const litryn_u64 line_now = at.line;
            const litryn_u64 line_was = g->first_line;
            if (s == LITRYN_OK && g->inspection_segment != SIZE_MAX)
            {
                litryn_inspection_segment x;
                s = litryn_native_inspection_segment(base, g->inspection_segment, &x);
                if (s == LITRYN_OK && (x.page != j || x.region_count != g->regions))
                {
                    s = LITRYN_ERROR_INVALID_ARGUMENT;
                }
                x.page = page;
                x.first_region = at.region;
                x.first_contributor = at.contributor;
                if (s == LITRYN_OK)
                {
                    s = shifted(x.line, line_now, line_was, &x.line);
                }
                if (s == LITRYN_OK)
                {
                    s = shifted(x.cluster, m.cluster[0], m.cluster[1], &x.cluster);
                }
                if (s == LITRYN_OK)
                {
                    s = shifted(x.component, m.component[0], m.component[1], &x.component);
                }
                if (s == LITRYN_OK)
                {
                    s = shifted(x.target, m.target[0], m.target[1], &x.target);
                }
                isources[icount] = base;
                ifrom[icount] = g->inspection_segment;
                f->inspection_segment = icount;
                isegments[icount++] = x;
            }
            else if (s == LITRYN_OK && regions)
            {
                s = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            if (s == LITRYN_OK && g->edit_segment != SIZE_MAX)
            {
                litryn_native_edit_segment x;
                s = litryn_native_edit_segment_get(base_edit, g->edit_segment, &x);
                if (s == LITRYN_OK && (x.page != j || x.count != g->cells))
                {
                    s = LITRYN_ERROR_INVALID_ARGUMENT;
                }
                x.page = page;
                x.first_cell = at.cell;
                if (s == LITRYN_OK)
                {
                    s = shifted(x.target, m.target[0], m.target[1], &x.target);
                }
                if (s == LITRYN_OK)
                {
                    s = shifted(x.line, line_now, line_was, &x.line);
                }
                if (s == LITRYN_OK)
                {
                    s = shifted(x.cluster, m.cluster[0], m.cluster[1], &x.cluster);
                }
                if (s == LITRYN_OK)
                {
                    s = shifted(x.start, m.logical[0], m.logical[1], &x.start);
                }
                if (s == LITRYN_OK)
                {
                    s = shifted(x.navigation_group, m.group[0], m.group[1], &x.navigation_group);
                }
                esources[ecount] = base_edit;
                efrom[ecount] = g->edit_segment;
                f->edit_segment = ecount;
                esegments[ecount++] = x;
            }
            else if (s == LITRYN_OK && cells)
            {
                s = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            at.line += count;
            at.region += regions;
            at.contributor += contributors;
            at.cell += cells;
            at.bent += bends;
            continue;
        }
        if (s != LITRYN_OK)
        {
            break;
        }
        /* Otherwise the page is made whole: each line from its unit or from its base line, read
         * and checked as the flat decoder reads and checks a packet, then made into chunks. */
        const size_t box_bytes = d.framed ? count * LINE_BOX : 0u;
        const size_t region_offset = HEADER + PAGE + box_bytes;
        const size_t contributor_offset = region_offset + regions * REGION;
        const size_t cell_offset = contributor_offset + contributors * 8u;
        const size_t bend_offset = cell_offset + cells * CELL;
        const size_t record_bytes = bend_offset + bends * BEND;
        size_t needed = record_bytes;
        s = page_scratch_size(&needed, regions, contributors, cells, d.framed ? count : 0, bends);
        if (s != LITRYN_OK)
        {
            break;
        }
        if (!scratch || needed > scratch_bytes)
        {
            litryn_deallocate(a, scratch, scratch_bytes, _Alignof(max_align_t));
            scratch = NULL;
            scratch_bytes = needed;
            s = litryn_allocate(a, scratch_bytes, _Alignof(max_align_t), (void **)&scratch);
            if (s != LITRYN_OK)
            {
                scratch_bytes = 0;
                break;
            }
        }
        flat_writer w = {.page = scratch + HEADER,
                         .box = scratch + HEADER + PAGE,
                         .region = scratch + region_offset,
                         .contributor = scratch + contributor_offset,
                         .cell = scratch + cell_offset,
                         .bend = scratch + bend_offset};
        memcpy(w.page, hp, PAGE);
        for (size_t i = 0; s == LITRYN_OK && i < count; ++i)
        {
            const unsigned char *e = head_entry(hp, &ph, i, d.framed);
            const line_info *l = &linfo[at.line + i];
            if (d.framed)
            {
                flatten_box(&w, e, page, l->head.order);
            }
            const size_t j2 = reused[at.line + i];
            if (j2 == SIZE_MAX)
            {
                s = flatten_line(&w, p + cursor, &l->head, page, at.line + i, l->first_contributor);
                cursor +=
                    line_bytes(l->head.regions, l->head.contributors, l->head.cells, l->head.bends);
            }
            else
            {
                s = move_line(&w, &from, j2, &base_pages->lines[j2], &l->head, page, at.line + i,
                              l->first_contributor);
            }
        }
        unsigned char *typed_at = scratch + (record_bytes + _Alignof(max_align_t) - 1) /
                                                _Alignof(max_align_t) * _Alignof(max_align_t);
        litryn_inspection_region *r = (litryn_inspection_region *)(void *)typed_at;
        size_t *cs = (size_t *)(void *)(r + regions);
        litryn_native_edit_cell *cl = (litryn_native_edit_cell *)(void *)(cs + contributors);
        litryn_line_box *lb = (litryn_line_box *)(void *)(cl + cells);
        litryn_native_edit_bend *bd =
            bends ? (litryn_native_edit_bend *)(void *)(lb + (d.framed ? count : 0u)) : NULL;
        litryn_inspection_descriptors one = {.pages = 1,
                                             .lines = count,
                                             .framed = d.framed,
                                             .region_count = regions,
                                             .contributor_count = contributors};
        if (s == LITRYN_OK)
        {
            s = unpack(scratch, &one, NULL, r, cs, &boxes[page], lb);
        }
        if (s == LITRYN_OK)
        {
            s = unpack_cells(scratch + cell_offset, cells, cl);
        }
        if (s == LITRYN_OK)
        {
            s = unpack_bends(scratch + bend_offset, bends, cl, cells, bd);
        }
        if (s == LITRYN_OK)
        {
            s = associate(r, regions, cl, bd, cells);
        }
        for (size_t i = 0; d.framed && s == LITRYN_OK && i < count; ++i)
        {
            lines[at.line + i] = lb[i];
        }
        if (s == LITRYN_OK && regions)
        {
            s = litryn_inspection_chunk_build(a, r, regions, cs, at.contributor,
                                              &isegments[icount]);
            if (s == LITRYN_OK)
            {
                isegments[icount].first_region = at.region;
                isegments[icount].first_contributor = at.contributor;
                isources[icount] = NULL;
                ifrom[icount] = SIZE_MAX;
                f->inspection_segment = icount++;
            }
        }
        if (s == LITRYN_OK && cells)
        {
            s = litryn_native_edit_chunk_build(a, cl, bd, cells, &esegments[ecount]);
            if (s == LITRYN_OK)
            {
                esegments[ecount].first_cell = at.cell;
                esources[ecount] = NULL;
                efrom[ecount] = SIZE_MAX;
                f->edit_segment = ecount++;
            }
        }
        at.line += count;
        at.region += regions;
        at.contributor += contributors;
        at.cell += cells;
        at.bent += bends;
    }
    if (s == LITRYN_OK &&
        (cursor != n || at.line != limit.line || at.region != limit.region ||
         at.contributor != limit.contributor || at.cell != limit.cell || at.bent != limit.bent))
    {
        s = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_native_inspection *view = NULL;
    litryn_native_edit *geometry = NULL;
    if (s == LITRYN_OK)
    {
        d.components = components;
        d.page_boxes = boxes;
        d.line_boxes = d.framed ? lines : NULL;
        s = litryn_native_inspection_assemble(a, &d, isegments, isources, ifrom, icount, limits,
                                              &view);
    }
    litryn_inspection_work w;
    litryn_inspection_view unused;
    if (s == LITRYN_OK)
    {
        s = litryn_native_inspection_get(view, &unused, &w);
    }
    if (s == LITRYN_OK && w.storage_bytes >= limits.storage_bytes)
    {
        s = LITRYN_ERROR_LIMIT;
    }
    if (s == LITRYN_OK)
    {
        const litryn_native_edit_descriptors e = {
            d.identity, d.edit_target_count, d.pages,  d.lines,      d.clusters, NULL,
            h.cells,    d.page_boxes,        d.framed, d.line_boxes, NULL,       d.page_lines};
        s = litryn_native_edit_assemble_pages(
            a, &e, esegments, esources, efrom, ecount, NULL,
            (litryn_native_edit_limits){limits.records, limits.records, limits.records,
                                        limits.storage_bytes - w.storage_bytes, limits.query_visits,
                                        limits.coverage,
                                        limits.records > SIZE_MAX / 32u    ? SIZE_MAX
                                        : limits.records > 64000000u / 32u ? limits.records * 32u
                                                                           : 64000000u,
                                        limits.records, limits.records, limits.records, true, true},
            &geometry);
    }
    if (s == LITRYN_OK)
    {
        s = pages_record(a, d.pages, d.lines, &info, &linfo, pages);
    }
    /* The new chunks' first references are this function's: the indexes hold their own. */
    for (size_t k = 0; k < icount; ++k)
    {
        if (!isources[k])
        {
            litryn_inspection_chunk_release(isegments[k].chunk);
        }
    }
    for (size_t k = 0; k < ecount; ++k)
    {
        if (!esources[k])
        {
            litryn_native_edit_chunk_release(esegments[k].chunk);
        }
    }
    if (s == LITRYN_OK)
    {
        *out = view;
        *edit = geometry;
    }
    else
    {
        litryn_native_inspection_destroy(view);
        litryn_native_edit_destroy(geometry);
    }
    litryn_deallocate(a, scratch, scratch_bytes, _Alignof(max_align_t));
    litryn_deallocate(a, info, d.pages * sizeof(*info), _Alignof(page_info));
    litryn_deallocate(a, linfo, d.lines * sizeof(*linfo), _Alignof(line_info));
    litryn_deallocate(a, boxes, d.pages * sizeof(*boxes), _Alignof(litryn_page_box));
    litryn_deallocate(a, lines, (d.framed ? d.lines : 0) * sizeof(*lines),
                      _Alignof(litryn_line_box));
    litryn_deallocate(a, components, d.component_count * sizeof(*components),
                      _Alignof(litryn_inspection_component));
    litryn_deallocate(a, isegments, d.pages * sizeof(*isegments),
                      _Alignof(litryn_inspection_segment));
    litryn_deallocate(a, esegments, d.pages * sizeof(*esegments),
                      _Alignof(litryn_native_edit_segment));
    litryn_deallocate(a, (void *)isources, d.pages * sizeof(*isources),
                      _Alignof(const litryn_native_inspection *));
    litryn_deallocate(a, (void *)esources, d.pages * sizeof(*esources),
                      _Alignof(const litryn_native_edit *));
    litryn_deallocate(a, ifrom, d.pages * sizeof(*ifrom), _Alignof(size_t));
    litryn_deallocate(a, efrom, d.pages * sizeof(*efrom), _Alignof(size_t));
    return s;
}

#undef ALLOC
