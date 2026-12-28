/* The tables of the publishing graph and of its collector: made, let go of, and cut back to where a
 * refused reading began (litryn_publish_unit). Each table is named once, here. */
#include "library.h"
#include "litryn/vector.h"
#include "publishing_internal.h"
#include <stddef.h>
#include <string.h>

/* Where a table stands in what holds it, and its rows. */
typedef struct table
{
    size_t at, size, alignment;
} table;

#define ROWS(owner, field, type) {offsetof(owner, field), sizeof(type), _Alignof(type)}

static const table graph_tables[] = {
    ROWS(litryn_publishing, papers, litryn_publishing_paper),
    ROWS(litryn_publishing, pages, litryn_publishing_page),
    ROWS(litryn_publishing, stories, litryn_publishing_story),
    ROWS(litryn_publishing, body_frames, litryn_publishing_frame),
    ROWS(litryn_publishing, frames, litryn_publishing_frame),
    ROWS(litryn_publishing, styles, litryn_publishing_style),
    ROWS(litryn_publishing, furniture, litryn_publishing_furniture),
    ROWS(litryn_publishing, instances, litryn_publishing_instance),
    ROWS(litryn_publishing, places, litryn_publishing_text_place),
    ROWS(litryn_publishing, anchor_wraps, litryn_publishing_anchor_wrap),
    ROWS(litryn_publishing, anchor_pages, litryn_publishing_anchor_entry),
    ROWS(litryn_publishing, graphics, litryn_publishing_graphic),
    ROWS(litryn_publishing, frame_paints, litryn_publishing_graphic),
    ROWS(litryn_publishing, styled_paints, litryn_publishing_graphic),
    ROWS(litryn_publishing, box_edges, litryn_publishing_stroke_edges),
    ROWS(litryn_publishing, style_objects, litryn_publishing_style_object),
    ROWS(litryn_publishing, images, litryn_publishing_image),
    ROWS(litryn_publishing, uses, litryn_publishing_use),
    ROWS(litryn_publishing, resources, litryn_publishing_resource),
    ROWS(litryn_publishing, sequences, litryn_publishing_sequence),
    ROWS(litryn_publishing, declarations, size_t),
    ROWS(litryn_publishing, owners, litryn_publishing_owner),
    ROWS(litryn_publishing, nodes, litryn_publishing_node),
    ROWS(litryn_publishing, effects, litryn_publishing_effect),
    ROWS(litryn_publishing, wraps, litryn_publishing_wrap),
    ROWS(litryn_publishing, gradients, litryn_publishing_gradients),
    ROWS(litryn_publishing, line_parts, litryn_publishing_line_part),
    ROWS(litryn_publishing, corner_parts, litryn_publishing_corner_part),
    ROWS(litryn_publishing, shapes, litryn_publishing_shape),
    ROWS(litryn_publishing, path_segments, litryn_path_segment),
    ROWS(litryn_publishing, outline_spans, uint32_t),
    ROWS(litryn_publishing, placements, litryn_publishing_placement),
    ROWS(litryn_publishing, placement_overrides, litryn_publishing_placement_override),
    ROWS(litryn_publishing, inputs, litryn_publishing_input),
    ROWS(litryn_publishing, use_arguments, litryn_publishing_use_argument),
    ROWS(litryn_publishing, input_strings, litryn_publishing_input_string),
    ROWS(litryn_publishing, strings, char),
    ROWS(litryn_publishing, input_reads, litryn_authored_origin),
    ROWS(litryn_publishing, column_sets, column_set),
    ROWS(litryn_publishing, column_edges, litryn_publishing_column_edges),
    ROWS(litryn_publishing, lua_readings, litryn_publishing_lua_reading),
    ROWS(litryn_publishing, layer_runs, litryn_publishing_layer_run),
    ROWS(litryn_publishing, copy_runs, litryn_publishing_copy_run),
    ROWS(litryn_publishing, page_boundaries, page_boundary),
    ROWS(litryn_publishing, insertions, size_t),
    ROWS(litryn_publishing, identity, char),
    ROWS(litryn_publishing, hyphenate_exceptions, char),
    ROWS(litryn_publishing, element_paragraphs, element_paragraph),
    ROWS(litryn_publishing, spots, litryn_spot_ink),
    ROWS(litryn_publishing, layers, litryn_publishing_layer),
    ROWS(litryn_publishing, document_layers, const char *),
    ROWS(litryn_publishing, layer_names, layer_name),
    ROWS(litryn_publishing, non_printing, bool),
    ROWS(litryn_publishing, placement_layers, unsigned),
    ROWS(litryn_publishing, fonts, litryn_publishing_font),
    ROWS(litryn_publishing, values, litryn_publishing_value),
    ROWS(litryn_publishing, value_uses, litryn_publishing_value_use),
    ROWS(litryn_publishing, value_bindings, litryn_publishing_value_binding),
    ROWS(litryn_publishing, warnings, litryn_publishing_warning),
    ROWS(litryn_publishing, problems, litryn_publishing_problem),
    ROWS(litryn_publishing, missing, litryn_publishing_dependency)};

static const table collector_tables[] = {ROWS(collector, figure_sites, figure_site),
                                         ROWS(collector, spot_sites, spot_site),
                                         ROWS(collector, drawn_sites, litryn_authored_handle),
                                         ROWS(collector, tree_calls, litryn_authored_handle),
                                         ROWS(collector, use_sites, litryn_authored_handle),
                                         ROWS(collector, use_bodies, litryn_authored_origin),
                                         ROWS(collector, fragments, litryn_library_fragment),
                                         ROWS(collector, generated_uses, generated_use),
                                         ROWS(collector, spelled_reads, spelled_read),
                                         ROWS(collector, element_sites, litryn_authored_handle),
                                         ROWS(collector, style_offsets, size_t),
                                         ROWS(collector, style_marks, char),
                                         ROWS(collector, style_seen, char),
                                         ROWS(collector, object_read, char),
                                         ROWS(collector, margin_text_uses, margin_text_use),
                                         ROWS(collector, instances, artwork_instance),
                                         ROWS(collector, bound, bound_input),
                                         ROWS(collector, choices, choice_entry),
                                         ROWS(collector, given_reads, given_read),
                                         ROWS(collector, left_out_places, left_out_place),
                                         ROWS(collector, standing, litryn_publishing_problem),
                                         ROWS(collector, missing, litryn_publishing_dependency),
                                         ROWS(collector, value_reads, value_read)};

#undef ROWS

#define GRAPH_TABLES (sizeof(graph_tables) / sizeof(*graph_tables))
#define COLLECTOR_TABLES (sizeof(collector_tables) / sizeof(*collector_tables))

_Static_assert(GRAPH_TABLES + COLLECTOR_TABLES == LITRYN_PUBLISH_TABLES,
               "LITRYN_PUBLISH_TABLES is every table's number");

static litryn_vector *rows_at(void *owner, size_t at)
{
    return (litryn_vector *)(void *)((unsigned char *)owner + at);
}

/* Table `t` of a graph being collected: the graph's, then its collector's. */
static litryn_vector *table_of(collector *c, size_t t)
{
    return t < GRAPH_TABLES ? rows_at(c->model, graph_tables[t].at)
                            : rows_at(c, collector_tables[t - GRAPH_TABLES].at);
}

/* Lets go of what the rows from `from` on hold themselves. */
static void uses_release(litryn_publishing *m, size_t from)
{
    const litryn_publishing_use *uses = m->uses.data;
    for (size_t i = from; i < m->uses.length; ++i)
    {
        litryn_library_module_release((litryn_library_module *)uses[i].module);
    }
}

static void fragments_release(collector *c, size_t from)
{
    litryn_library_fragment *fragments = c->fragments.data;
    for (size_t i = from; i < c->fragments.length; ++i)
    {
        litryn_library_fragment_destroy(fragments + i);
    }
}

litryn_result litryn_publish_tables_init(collector *c)
{
    for (size_t t = 0; t < LITRYN_PUBLISH_TABLES; ++t)
    {
        const table *rows =
            t < GRAPH_TABLES ? graph_tables + t : collector_tables + (t - GRAPH_TABLES);
        TRY(litryn_vector_init(table_of(c, t), c->model->allocator, rows->size, rows->alignment));
    }
    return LITRYN_OK;
}

void litryn_publish_tables_destroy(litryn_publishing *m)
{
    uses_release(m, 0);
    for (size_t t = 0; t < GRAPH_TABLES; ++t)
    {
        litryn_vector_destroy(rows_at(m, graph_tables[t].at));
    }
}

void litryn_publish_collector_destroy(collector *c)
{
    fragments_release(c, 0);
    for (size_t t = 0; t < COLLECTOR_TABLES; ++t)
    {
        litryn_vector_destroy(rows_at(c, collector_tables[t].at));
    }
    for (size_t t = 0; t < sizeof(c->ids) / sizeof(*c->ids); ++t)
    {
        if (c->ids[t].slots)
        {
            litryn_deallocate(c->model->allocator, c->ids[t].slots,
                              c->ids[t].capacity * sizeof(size_t), _Alignof(size_t));
        }
    }
}

/* The tables whose rows are found by name (litryn_publish_cfind), as the collector's `ids` index
 * them. */
static const size_t indexed[] = {
    offsetof(litryn_publishing, pages),     offsetof(litryn_publishing, stories),
    offsetof(litryn_publishing, frames),    offsetof(litryn_publishing, styles),
    offsetof(litryn_publishing, sequences), offsetof(litryn_publishing, graphics),
    offsetof(litryn_publishing, images),    offsetof(litryn_publishing, values)};

#define INDEXED (sizeof(indexed) / sizeof(*indexed))

_Static_assert(INDEXED == sizeof(((collector *)0)->ids) / sizeof(*((collector *)0)->ids),
               "one index a table");

static size_t id_hash(const char *id)
{
    size_t h = (size_t)14695981039346656037ULL;
    for (; *id; ++id)
    {
        h = (h ^ (unsigned char)*id) * (size_t)1099511628211ULL;
    }
    return h;
}

/* The index of table `v`'s names; NULL for one without. */
static struct id_index *index_of(collector *c, const litryn_vector *v)
{
    for (size_t t = 0; t < INDEXED; ++t)
    {
        if (rows_at(c->model, indexed[t]) == v)
        {
            return &c->ids[t];
        }
    }
    return NULL;
}

/* `find` after collection: the first row with this name, through a hash of the table's names that
 * grows as rows are appended, so resolving every reference stays linear in the document
 * (DEVELOPMENT "No artificial limits"). Rows are only appended once named, and dropped by
 * litryn_publish_drop_rows. Without memory it falls back to the scan. */
size_t litryn_publish_cfind(collector *c, const litryn_vector *v, const char *id)
{
    const litryn_publishing *m = c->model;
    struct id_index *x = index_of(c, v);
    if (!c->indexing || !x || !id[0] || v->length < 16)
    {
        return find(v, id);
    }
    if (v->length > x->capacity / 2)
    {
        size_t capacity = 32;
        while (capacity / 2 < v->length && capacity <= SIZE_MAX / 4 / sizeof(size_t))
        {
            capacity *= 2;
        }
        size_t *slots = NULL;
        if (capacity / 2 < v->length ||
            litryn_allocate(m->allocator, capacity * sizeof(size_t), _Alignof(size_t),
                            (void **)&slots) != LITRYN_OK)
        {
            return find(v, id);
        }
        memset(slots, 0, capacity * sizeof(size_t));
        if (x->slots)
        {
            litryn_deallocate(m->allocator, x->slots, x->capacity * sizeof(size_t),
                              _Alignof(size_t));
        }
        *x = (struct id_index){.slots = slots, .capacity = capacity};
    }
    const size_t mask = x->capacity - 1;
    for (; x->indexed < v->length; ++x->indexed)
    {
        const char *name = row_id(v, x->indexed);
        size_t at = id_hash(name) & mask;
        while (x->slots[at] && strcmp(row_id(v, x->slots[at] - 1), name))
        {
            at = (at + 1) & mask;
        }
        if (!x->slots[at])
        {
            x->slots[at] = x->indexed + 1; /* A later duplicate keeps the first row. */
        }
    }
    for (size_t at = id_hash(id) & mask; x->slots[at]; at = (at + 1) & mask)
    {
        const size_t row = x->slots[at] - 1;
        if (!strcmp(row_id(v, row), id))
        {
            return row;
        }
    }
    return SIZE_MAX;
}

/* Drops table `v`'s rows from `from` on. Their names leave its index in the opposite order they
 * came in, which leaves it as it was before them. */
void litryn_publish_drop_rows(collector *c, litryn_vector *v, size_t from)
{
    struct id_index *x = index_of(c, v);
    while (x && x->indexed > from)
    {
        const char *name = row_id(v, --x->indexed);
        const size_t mask = x->capacity - 1;
        size_t at = id_hash(name) & mask;
        while (x->slots[at] && strcmp(row_id(v, x->slots[at] - 1), name))
        {
            at = (at + 1) & mask;
        }
        if (x->slots[at] == x->indexed + 1)
        {
            x->slots[at] = 0;
        }
    }
    v->length = from < v->length ? from : v->length;
}

/* What a reading sets in the collector besides its tables: the fields from `spelling` to
 * `libraries`, which stand together there for this. */
#define READING_FIRST offsetof(collector, spelling)
#define READING_BYTES (offsetof(collector, libraries) + sizeof(size_t) - READING_FIRST)

_Static_assert(READING_BYTES <= LITRYN_PUBLISH_READING_BYTES,
               "LITRYN_PUBLISH_READING_BYTES holds what a reading sets");

void litryn_publish_mark(collector *c, graph_mark *out)
{
    const litryn_publishing *m = c->model;
    for (size_t t = 0; t < LITRYN_PUBLISH_TABLES; ++t)
    {
        out->rows[t] = table_of(c, t)->length;
    }
    memcpy(out->reading, (const unsigned char *)c + READING_FIRST, READING_BYTES);
    out->origin = c->report.origin;
    out->field_count = m->field_count;
    out->grown_count = m->grown_count;
    out->copy_count = m->copy_count;
    out->text_uses = m->text_uses;
    out->spots_disputed = m->spots_disputed;
    out->source = m->source;
    out->authored = m->authored;
    out->id = m->id;
    out->revision = m->revision;
}

void litryn_publish_go_back(collector *c, const graph_mark *to)
{
    litryn_publishing *m = c->model;
    memcpy((unsigned char *)c + READING_FIRST, to->reading, READING_BYTES);
    m->field_count = to->field_count;
    m->grown_count = to->grown_count;
    m->copy_count = to->copy_count;
    m->text_uses = to->text_uses;
    m->spots_disputed = to->spots_disputed;
    m->source = to->source;
    m->authored = to->authored;
    m->id = to->id;
    m->revision = to->revision;
    /* A refusal said nothing yet but where it stands. */
    c->report.outcome = LITRYN_PUBLISHING_READY;
    c->report.hint = LITRYN_PUBLISHING_HINT_NONE;
    c->report.origin = to->origin;
    c->report.dependency = (litryn_publishing_dependency){0};
    const size_t read = c->value_reads.length;
    for (size_t t = 0; t < LITRYN_PUBLISH_TABLES; ++t)
    {
        litryn_vector *rows = table_of(c, t);
        const size_t kept = to->rows[t];
        if (rows->length <= kept)
        {
            continue;
        }
        if (rows == &m->uses)
        {
            uses_release(m, kept);
        }
        else if (rows == &c->fragments)
        {
            fragments_release(c, kept);
        }
        litryn_publish_drop_rows(c, rows, kept);
    }
    /* A shared value read since is unread, and a record's fields read since are not among the
     * values. */
    const value_read *reads = c->value_reads.data;
    for (size_t i = c->value_reads.length; i < read; ++i)
    {
        if (reads[i].at >= m->values.length)
        {
            continue;
        }
        litryn_publishing_value *v = (litryn_publishing_value *)m->values.data + reads[i].at;
        if (reads[i].fields)
        {
            v->fielded = false;
            continue;
        }
        const litryn_publishing_value was = *v;
        *v = (litryn_publishing_value){.id = was.id,
                                       .expression = was.expression,
                                       .spelled = was.spelled,
                                       .record = was.record,
                                       .whole = was.whole,
                                       .declaration = was.declaration,
                                       .state = VALUE_UNVISITED,
                                       .fielded = was.fielded};
        memcpy(v->text, was.text, sizeof(v->text));
    }
}
