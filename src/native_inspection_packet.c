#include "native_packet_internal.h"
#include "turn_map.h"
#include <stddef.h>
#include <string.h>

/* The flat packet's records. */
#define HEADER 136u
#define LINE_BOX 56u
#define CELL 96u
#define REGION 104u

#define BENT_FLAG 1024u
#define CONTINUATION_FLAG 2048u
#define CONTINUED_FLAG 4096u
#define OPENING_FLAG 8192u
#define JOINED_BEFORE_FLAG 16384u
#define JOINED_AFTER_FLAG 32768u
#define UNITS_SHIFT 16u /* litryn_native_edit_cell.units, four bits. */
#define PARAGRAPH_START_FLAG (1u << 20)

void litryn_packet_put_box(unsigned char *p, const litryn_page_box *box)
{
    const litryn_u64 fields[] = {(litryn_u64)box->paper_width,
                                 (litryn_u64)box->paper_height,
                                 (litryn_u64)box->body_left,
                                 (litryn_u64)box->body_top,
                                 (litryn_u64)box->body_right,
                                 (litryn_u64)box->body_bottom,
                                 (litryn_u64)box->consumed_flow_extent,
                                 (box->source_page ? 1u : 0u) | (box->blank ? 2u : 0u) |
                                     (box->overfull ? 4u : 0u)};
    for (size_t j = 0; j < 8; ++j)
    {
        put(p + j * 8, fields[j]);
    }
}

litryn_result litryn_packet_get_box(const unsigned char *p, litryn_page_box *box)
{
    litryn_i64 *fields[] = {
        &box->paper_width, &box->paper_height, &box->body_left,           &box->body_top,
        &box->body_right,  &box->body_bottom,  &box->consumed_flow_extent};
    for (size_t j = 0; j < 7; ++j)
    {
        const litryn_u64 value = get(p + j * 8);
        REQUIRE(value <= INT64_MAX);
        *fields[j] = (litryn_i64)value;
    }
    const litryn_u64 flags = get(p + 56);
    REQUIRE(flags <= 7);
    box->source_page = (flags & 1u) != 0;
    box->blank = (flags & 2u) != 0;
    box->overfull = (flags & 4u) != 0;
    REQUIRE(litryn_page_box_valid(*box));
    return LITRYN_OK;
}

litryn_u64 litryn_packet_cell_flags(const litryn_native_edit_cell *c)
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

bool litryn_packet_cell_marks(litryn_u64 flags, litryn_native_edit_cell *k)
{
    if (flags >> (UNITS_SHIFT + 5u))
    {
        return false;
    }
    k->rtl = (flags & 1u) != 0;
    k->suppressed = (flags & 2u) != 0;
    k->kind = (litryn_native_edit_cell_kind)(((flags >> 2) & 3u) | (((flags >> 9) & 1u) << 2));
    k->singleton_right = (flags & 16u) != 0;
    k->logical_before_word = (litryn_native_word_edge)((flags >> 5) & 3u);
    k->logical_after_word = (litryn_native_word_edge)((flags >> 7) & 3u);
    k->bent = (flags & BENT_FLAG) != 0;
    k->continuation = (flags & CONTINUATION_FLAG) != 0;
    k->continued = (flags & CONTINUED_FLAG) != 0;
    k->opening = (flags & OPENING_FLAG) != 0;
    k->joined_before = (flags & JOINED_BEFORE_FLAG) != 0;
    k->joined_after = (flags & JOINED_AFTER_FLAG) != 0;
    k->paragraph_start = (flags & PARAGRAPH_START_FLAG) != 0;
    k->units = (unsigned char)((flags >> UNITS_SHIFT) & 15u);
    return true;
}

litryn_u32 litryn_packet_region_flags(const litryn_inspection_region *r)
{
    return (r->ordinary ? 1u : 0u) | (r->layout_generated ? 2u : 0u) | (r->direct_source ? 4u : 0u);
}

bool litryn_packet_region_marks(litryn_u64 kind, litryn_u64 flags, litryn_u64 edit,
                                litryn_inspection_region *r)
{
    if (kind < 1 || kind > 4 || flags > 7 || edit > LITRYN_INSPECTION_EDIT_MIXED)
    {
        return false;
    }
    r->kind = (litryn_inspection_region_kind)kind;
    r->ordinary = (flags & 1u) != 0;
    r->layout_generated = (flags & 2u) != 0;
    r->direct_source = (flags & 4u) != 0;
    r->edit_state = (litryn_inspection_edit_state)edit;
    return true;
}

/* The records the encoder reads, in the inspection's and the index's chunks. */
typedef struct readers
{
    litryn_inspection_reader inspection;
    litryn_native_edit_reader edit;
} readers;

litryn_result litryn_packet_flat_length(const litryn_inspection_descriptors *d, size_t cells,
                                        size_t bent, size_t cap, size_t *length)
{
    size_t n = HEADER;
    TRY(add(&n, d->pages, PAGE_BOX, cap));
    TRY(add(&n, d->framed ? d->lines : 0, LINE_BOX, cap));
    TRY(add(&n, d->component_count, 16, cap));
    TRY(add(&n, d->region_count, REGION, cap));
    TRY(add(&n, d->contributor_count, 8, cap));
    TRY(add(&n, cells, CELL, cap));
    TRY(add(&n, bent, BEND, cap));
    *length = n;
    return LITRYN_OK;
}

/* The two indexes hold one box chunk per page (the display's), so their boxes are not compared;
 * verify's cold build checks them. */
litryn_result litryn_packet_descriptors(const litryn_native_inspection *v,
                                        const litryn_native_edit *edit, size_t cap,
                                        litryn_inspection_descriptors *d,
                                        litryn_native_edit_view *e, size_t *length)
{
    litryn_inspection_work w;
    litryn_inspection_view view;
    TRY(litryn_native_inspection_get(v, &view, &w));
    /* A packet has every line it numbers: a text's own index may pass over those of its pending
     * pages, a publication's numbers those it has. */
    REQUIRE(!view.framed || !view.lines || view.rows->held == view.lines);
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
                                         .rows = view.rows,
                                         .texts = view.texts,
                                         .text_count = view.text_count};
    *e = (litryn_native_edit_view){0};
    if (edit)
    {
        TRY(litryn_native_edit_get(edit, e));
        REQUIRE(e->identity.frame == d->identity.frame &&
                e->identity.resources == d->identity.resources &&
                e->identity.evaluation == d->identity.evaluation &&
                e->identity.source == d->identity.source &&
                e->identity.revision == d->identity.revision &&
                e->identity.source_length == d->identity.source_length && e->pages == d->pages &&
                e->lines == d->lines && e->clusters == d->clusters &&
                e->targets == d->edit_target_count && e->framed == d->framed);
        for (size_t i = 0; i < d->pages; ++i)
        {
            REQUIRE(litryn_page_box_equal(d->page_boxes[i], e->page_boxes[i]));
        }
    }
    return litryn_packet_flat_length(d, e->count, e->bent, cap, length);
}

static litryn_result packet_emit(litryn_inspection_descriptors d, readers *rd,
                                 litryn_native_edit_view e, size_t n,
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
        litryn_packet_put_box(p, &d.page_boxes[i]);
        TRY(visit(user, p, PAGE_BOX));
    }

    size_t near = 0;
    for (size_t i = 0; d.framed && i < d.lines; ++i)
    {
        const litryn_line_box box = litryn_page_rows_box(d.rows, i, &near, NULL);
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
                                     litryn_packet_region_flags(&r),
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
        const litryn_u64 fields[] = {c->target,
                                     c->page,
                                     c->line,
                                     c->cluster == SIZE_MAX ? UINT64_MAX : c->cluster,
                                     c->start,
                                     c->length,
                                     (litryn_u64)c->left,
                                     (litryn_u64)c->top,
                                     (litryn_u64)c->right,
                                     (litryn_u64)c->bottom,
                                     litryn_packet_cell_flags(c),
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
                                   litryn_native_edit_view e, size_t n, litryn_vector *out)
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
    litryn_native_edit_view e;
    size_t n;
    TRY(litryn_packet_descriptors(v, edit, cap, &d, &e, &n));
    readers reader = {.inspection = {.inspection = v}, .edit = {.index = edit}};
    return packet_encode(a, d, &reader, e, n, out);
}

/* Empty arrays have no storage. Each decoder requires its array as
 * soon as it has a record to store or read. */
static litryn_result unpack(const unsigned char *p, litryn_inspection_descriptors *d,
                            litryn_inspection_component *c, litryn_inspection_region *r,
                            size_t *contributors, litryn_page_box *pages, litryn_line_box *boxes)
{
    size_t at = HEADER;
    for (size_t i = 0; i < d->pages; ++i)
    {
        REQUIRE(pages);
        TRY(litryn_packet_get_box(p + at, &pages[i]));
        at += PAGE_BOX;
    }
    d->page_boxes = pages;
    d->line_boxes = boxes;
    for (size_t i = 0; d->framed && i < d->lines; ++i)
    {
        REQUIRE(boxes);
        boxes[i] = (litryn_line_box){.left = signed_value(get(p + at)),
                                     .top = signed_value(get(p + at + 8)),
                                     .right = signed_value(get(p + at + 16)),
                                     .bottom = signed_value(get(p + at + 24))};
        TRY(size_value(get(p + at + 32), &boxes[i].page));
        TRY(size_value(get(p + at + 40), &boxes[i].order));
        TRY(size_value(get(p + at + 48), &boxes[i].frame));
        at += LINE_BOX;
    }
    for (size_t i = 0; i < d->component_count; ++i)
    {
        REQUIRE(c);
        if (get(p + at) == UINT64_MAX)
        {
            c[i].parent = SIZE_MAX;
        }
        else
        {
            TRY(size_value(get(p + at), &c[i].parent));
        }
        TRY(size_value(get(p + at + 8), &c[i].end));
        at += 16;
    }
    for (size_t i = 0; i < d->region_count; ++i)
    {
        REQUIRE(r);
        r[i] = (litryn_inspection_region){.left = signed_value(get(p + at)),
                                          .top = signed_value(get(p + at + 8)),
                                          .right = signed_value(get(p + at + 16)),
                                          .bottom = signed_value(get(p + at + 24))};
        TRY(index_value(get(p + at + 32), &r[i].page));
        TRY(index_value(get(p + at + 40), &r[i].line));
        if (get(p + at + 48) == UINT64_MAX)
        {
            r[i].cluster = SIZE_MAX;
        }
        else
        {
            TRY(size_value(get(p + at + 48), &r[i].cluster));
        }
        TRY(index_value(get(p + at + 56), &r[i].first_contributor));
        TRY(index_value(get(p + at + 64), &r[i].contributor_count));
        REQUIRE(litryn_packet_region_marks(get(p + at + 72), get(p + at + 80), get(p + at + 88),
                                           &r[i]));
        TRY(size_value(get(p + at + 96), &r[i].edit_target));
        at += REGION;
    }
    for (size_t i = 0; i < d->contributor_count; ++i)
    {
        REQUIRE(contributors);
        TRY(size_value(get(p + at), &contributors[i]));
        at += 8;
    }
    d->components = c;
    d->regions = r;
    d->contributors = contributors;
    return LITRYN_OK;
}

/* The flat packet's cells from p: cell_count of them, into cells. */
static litryn_result unpack_cells(const unsigned char *p, size_t cell_count,
                                  litryn_native_edit_cell *cells)
{
    litryn_result s = LITRYN_OK;
    for (size_t i = 0; s == LITRYN_OK && i < cell_count; ++i)
    {
        REQUIRE(cells);
        const unsigned char *at = p + i * CELL;
        litryn_native_edit_cell *k = &cells[i];
        /* Target, cluster and start at full width; page, line and length in 32 bits. */
        s = size_value(get(at), &k->target);
        if (s == LITRYN_OK)
        {
            s = index_value(get(at + 8), &k->page);
        }
        if (s == LITRYN_OK)
        {
            s = index_value(get(at + 16), &k->line);
        }
        if (s == LITRYN_OK && get(at + 24) == UINT64_MAX)
        {
            k->cluster = SIZE_MAX;
        }
        else if (s == LITRYN_OK)
        {
            s = size_value(get(at + 24), &k->cluster);
        }
        if (s == LITRYN_OK)
        {
            s = size_value(get(at + 32), &k->start);
        }
        if (s == LITRYN_OK)
        {
            s = index_value(get(at + 40), &k->length);
        }
        if (s == LITRYN_OK)
        {
            s = size_value(get(at + 88), &k->navigation_group);
        }
        k->left = signed_value(get(at + 48));
        k->top = signed_value(get(at + 56));
        k->right = signed_value(get(at + 64));
        k->bottom = signed_value(get(at + 72));
        if (s == LITRYN_OK && !litryn_packet_cell_marks(get(at + 80), k))
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
        }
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
        REQUIRE(cells);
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

/* Whether cells[i] opens its paragraph or the line behind a hard break, wherever its line shows it.
 */
static bool opens_line(const litryn_native_edit_cell *cells, size_t i)
{
    return cells[i].paragraph_start || (i && cells[i - 1].kind == LITRYN_NATIVE_EDIT_SOURCE_BREAK);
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

litryn_result litryn_packet_associate(const litryn_inspection_region *r, size_t region_count,
                                      const litryn_native_edit_cell *cells,
                                      const litryn_native_edit_bend *bends, size_t cell_count)
{
    REQUIRE(!region_count || r);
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
        REQUIRE(cells);
        const litryn_native_edit_cell *k = &cells[i];
        REQUIRE(!k->bent || bends);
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
            /* A soft hyphen at the start of a line can have both stops and a generated glyph.
             * Its paint has no target or contributors. Check its page and bounds as for text. */
            const bool matches = region->layout_generated
                                     ? region->edit_state == LITRYN_INSPECTION_EDIT_NONE &&
                                           !region->contributor_count &&
                                           k->kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER &&
                                           opens_line(cells, i)
                                     : region->edit_state == LITRYN_INSPECTION_EDIT_TARGET &&
                                           region->edit_target == k->target;
            if (!matches || region->page != k->page || region->line != k->line ||
                (own != SIZE_MAX && r[own].layout_generated != region->layout_generated))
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
                if (region->kind != LITRYN_INSPECTION_OUTLINE ||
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
         * their line's by litryn_native_edit_create: that of a character that opens its paragraph
         * or a hard break's line (a soft hyphen, a joiner), and the last of a line after others, of
         * the space a soft wrap hangs there (litryn_native_edit_hanging). */
        if (!associated && own == SIZE_MAX && k->kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER &&
            k->left == k->right)
        {
            const bool first = i == 0 || cells[i - 1].line != k->line;
            const bool last = i + 1 == cell_count || cells[i + 1].line != k->line;
            associated = first || opens_line(cells, i) || (last && !k->rtl && !k->bent);
        }
        if (!associated)
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    return s;
}

litryn_native_edit_limits litryn_packet_edit_limits(const litryn_inspection_limits *l, size_t used)
{
    return (litryn_native_edit_limits){l->records,
                                       l->records,
                                       l->records,
                                       l->storage_bytes - used,
                                       l->query_visits,
                                       l->records > SIZE_MAX / 32u    ? SIZE_MAX
                                       : l->records > 64000000u / 32u ? l->records * 32u
                                                                      : 64000000u,
                                       l->records,
                                       l->records,
                                       l->records,
                                       l->deferred,
                                       l->deferred};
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
    TRY(size_value(get(p + 64), &d.pages));
    TRY(size_value(get(p + 72), &d.lines));
    TRY(size_value(get(p + 80), &d.clusters));
    TRY(size_value(get(p + 88), &d.component_count));
    TRY(size_value(get(p + 96), &d.region_count));
    TRY(size_value(get(p + 104), &d.contributor_count));
    TRY(size_value(get(p + 112), &d.edit_target_count));
    size_t cell_count;
    TRY(size_value(get(p + 120), &cell_count));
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
    TRY(add(&required, d.pages, PAGE_BOX, n));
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
        s = litryn_packet_associate(r, d.region_count, cells, bends, cell_count);
    }
    if (s == LITRYN_OK && edit)
    {
        litryn_inspection_work w;
        litryn_inspection_view held = {0};
        s = litryn_native_inspection_get(view, &held, &w);
        /* It holds the inspection's rows. */
        const litryn_native_edit_descriptors e = {
            d.identity, d.edit_target_count, d.pages,  d.lines, d.clusters, cells,
            cell_count, d.page_boxes,        d.framed, NULL,    bends,      held.rows};
        if (s == LITRYN_OK && w.storage_bytes >= limits.storage_bytes)
        {
            s = LITRYN_ERROR_LIMIT;
        }
        if (s == LITRYN_OK)
        {
            s = litryn_native_edit_create(
                a, &e, litryn_packet_edit_limits(&limits, w.storage_bytes), &geometry);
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
