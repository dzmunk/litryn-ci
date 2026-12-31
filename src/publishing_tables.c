/* The tables of the publishing graph and of its collector: made, let go of, and cut back to where a
 * refused reading began (litryn_publish_unit). Each table is named once, here. */
#include "library.h"
#include "litryn/vector.h"
#include "publishing_internal.h"
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

/* The locations a row owns. A member can be one origin, one position
 * in the main source, an array of either, or a record containing them.
 * Both the graph and its table rows use their declared member offsets.
 * The count and stride of an array come from the declaration. */
typedef struct location
{
    size_t at, count, stride;
    const struct location *inside;
    bool byte;
} location;

/* A member and a type are named, neither of which can stand in parentheses. */
/* NOLINTBEGIN(bugprone-macro-parentheses) */
#define AT(member) offsetof(ROW, member)
#define LENGTH(member) (sizeof(((ROW *)0)->member) / sizeof(((ROW *)0)->member[0]))
#define STRIDE(member, type) _Generic(&((ROW *)0)->member, type *: sizeof(type))
#define ORIGIN(member) {AT(member), 1, STRIDE(member, litryn_authored_origin), NULL, false}
#define ORIGINS(member) \
    {AT(member), LENGTH(member), STRIDE(member[0], litryn_authored_origin), NULL, false}
#define PART(member, fields) {AT(member), 1, STRIDE(member, fields##_type), fields, false}
#define EACH(member, fields) \
    {AT(member), LENGTH(member), STRIDE(member[0], fields##_type), fields, false}
#define BYTE(member) {AT(member), 1, STRIDE(member, size_t), NULL, true}
#define BYTES(member) {AT(member), LENGTH(member), STRIDE(member[0], size_t), NULL, true}
/* NOLINTEND(bugprone-macro-parentheses) */

#define LOCATIONS(fields) \
    typedef ROW fields##_type; \
    static const location fields[]

typedef litryn_authored_origin origin_fields_type;
static const location origin_fields[] = {{0, 1, sizeof(litryn_authored_origin), NULL, false}, {0}};

#define ROW litryn_publishing_margin_written
LOCATIONS(margin_written_fields) = {ORIGIN(value), ORIGINS(texts), {0}};
#undef ROW

#define ROW litryn_publishing_numbering
LOCATIONS(numbering_fields) = {ORIGIN(origin), ORIGIN(start_origin), ORIGINS(bindings), {0}};
#undef ROW

#define ROW litryn_publishing_page
LOCATIONS(page_fields) = {ORIGIN(own_origin),
                          ORIGIN(declaration),
                          ORIGIN(body_origin),
                          ORIGIN(decorations_origin),
                          ORIGINS(margin_text_origins),
                          EACH(margin_written, margin_written_fields),
                          BYTE(anchor),
                          ORIGIN(spread),
                          PART(numbering, numbering_fields),
                          {0}};
#undef ROW

#define ROW litryn_publishing_story
LOCATIONS(story_fields) = {ORIGIN(through),
                           ORIGIN(whole),
                           ORIGIN(declaration),
                           ORIGIN(text),
                           ORIGIN(text_block),
                           ORIGIN(text_options),
                           ORIGIN(text_body),
                           ORIGIN(owner_options),
                           ORIGIN(text_style_value),
                           ORIGIN(text_style_binding),
                           {0}};
#undef ROW

#define ROW litryn_publishing_frame
LOCATIONS(frame_fields) = {ORIGIN(wrap_ignore_value),
                           ORIGIN(wrap_ignore_binding),
                           ORIGIN(align_value),
                           ORIGIN(align_binding),
                           ORIGIN(baseline_value),
                           ORIGIN(baseline_binding),
                           ORIGIN(grow_value),
                           ORIGIN(grow_binding),
                           ORIGIN(rule_value),
                           ORIGINS(origins),
                           ORIGIN(shape_origin),
                           ORIGIN(shape_binding),
                           ORIGINS(size_bindings),
                           ORIGINS(path_bindings),
                           ORIGINS(path_origins),
                           ORIGIN(own_origin),
                           ORIGIN(declaration),
                           ORIGIN(listed),
                           ORIGIN(columns_origin),
                           ORIGIN(balance_origin),
                           ORIGIN(balance_binding),
                           ORIGIN(style_value),
                           {0}};
#undef ROW

#define ROW litryn_publishing_style
LOCATIONS(style_fields) = {ORIGIN(name_origin),
                           ORIGIN(base_origin),
                           ORIGIN(numbering_origin),
                           ORIGIN(reset_at_origin),
                           ORIGINS(counter_bindings),
                           ORIGIN(mark_style_origin),
                           ORIGIN(label_style_origin),
                           ORIGIN(label_separator_origin),
                           ORIGIN(for_origin),
                           ORIGIN(whole),
                           ORIGIN(declaration),
                           ORIGIN(paragraph_record),
                           ORIGINS(paragraph_values),
                           ORIGINS(paragraph_bindings),
                           BYTES(paragraph_commas),
                           ORIGIN(property_record),
                           ORIGINS(property_values),
                           ORIGINS(property_bindings),
                           BYTES(property_commas),
                           ORIGINS(box_bindings),
                           ORIGINS(box_values),
                           BYTES(box_commas),
                           {0}};
#undef ROW

#define ROW litryn_publishing_outline_fields
LOCATIONS(outline_fields_fields) = {ORIGIN(shape_origin),
                                    ORIGIN(shape_binding),
                                    ORIGINS(path_bindings),
                                    ORIGINS(path_origins),
                                    {0}};
#undef ROW

#define ROW litryn_publishing_furniture
LOCATIONS(furniture_fields) = {ORIGINS(values),
                               ORIGIN(align_value),
                               PART(outline, outline_fields_fields),
                               {0}};
#undef ROW

#define ROW litryn_publishing_instance
LOCATIONS(instance_fields) = {PART(resolved, furniture_fields), {0}};
#undef ROW

#define ROW litryn_publishing_wrap
LOCATIONS(wrap_fields) = {ORIGIN(value),
                          ORIGIN(binding),
                          ORIGIN(gap_value),
                          ORIGIN(gap_binding),
                          ORIGIN(side_value),
                          ORIGIN(side_binding),
                          {0}};
#undef ROW

#define ROW litryn_publishing_graphic
LOCATIONS(graphic_fields) = {ORIGIN(overprint_value),
                             ORIGIN(overprint_binding),
                             ORIGIN(whole),
                             ORIGIN(declaration),
                             ORIGINS(origins),
                             ORIGINS(color_origins),
                             ORIGIN(name),
                             ORIGIN(color_value),
                             ORIGIN(stroke_value),
                             {0}};
#undef ROW

#define ROW litryn_publishing_stroke_edge
LOCATIONS(
    stroke_edge_fields) = {ORIGIN(value), ORIGIN(binding), ORIGINS(bindings), ORIGINS(parts), {0}};
#undef ROW

#define ROW litryn_publishing_stroke_edges
LOCATIONS(stroke_edges_fields) = {EACH(edge, stroke_edge_fields), {0}};
#undef ROW

#define ROW litryn_publishing_shade
LOCATIONS(shade_fields) = {ORIGIN(paint_at), ORIGIN(binding), ORIGIN(value), ORIGINS(parts), {0}};
#undef ROW

#define ROW litryn_publishing_effect
LOCATIONS(effect_fields) = {ORIGIN(skew_binding),       EACH(shade, shade_fields),
                            ORIGIN(feather_binding),    ORIGIN(area_origin),
                            ORIGIN(arrange_binding),    ORIGIN(columns_binding),
                            ORIGIN(rows_binding),       ORIGIN(gap_binding),
                            ORIGINS(translate_origins), ORIGIN(x_binding),
                            ORIGIN(y_binding),          ORIGIN(rotate_binding),
                            ORIGIN(scale_binding),      ORIGIN(origin_binding),
                            ORIGIN(matrix_binding),     ORIGIN(clip_origin),
                            ORIGIN(clip_binding),       ORIGIN(mask_origin),
                            ORIGIN(mask_binding),       ORIGIN(opacity_binding),
                            ORIGIN(width_binding),      ORIGIN(height_binding),
                            ORIGIN(fit_binding),        ORIGIN(content_align_binding),
                            ORIGIN(blend_binding),      {0}};
#undef ROW

#define ROW litryn_publishing_style_object
LOCATIONS(style_object_fields) = {PART(effect, effect_fields), PART(wrap, wrap_fields), {0}};
#undef ROW

#define ROW litryn_publishing_image
LOCATIONS(image_fields) = {PART(wrap, wrap_fields),
                           ORIGIN(whole),
                           ORIGIN(declaration),
                           ORIGINS(origins),
                           ORIGINS(bindings),
                           ORIGIN(file),
                           ORIGIN(pin),
                           ORIGIN(pin_binding),
                           ORIGIN(alt_value),
                           ORIGIN(alt_binding),
                           {0}};
#undef ROW

#define ROW litryn_publishing_use
LOCATIONS(use_fields) = {ORIGIN(whole), ORIGIN(declaration), {0}};
#undef ROW

#define ROW litryn_publishing_sequence
LOCATIONS(sequence_fields) = {ORIGINS(bleed_origins),
                              EACH(margin_written, margin_written_fields),
                              ORIGIN(bleed_origin),
                              ORIGIN(whole),
                              ORIGIN(declaration),
                              ORIGINS(origins),
                              ORIGIN(columns_origin),
                              ORIGIN(story_origin),
                              ORIGIN(decorations_origin),
                              ORIGIN(margin_origin),
                              ORIGIN(size_origin),
                              ORIGIN(size_binding),
                              ORIGIN(balance_origin),
                              ORIGIN(balance_binding),
                              PART(numbering, numbering_fields),
                              {0}};
#undef ROW

#define ROW litryn_publishing_owner
LOCATIONS(
    owner_fields) = {ORIGIN(whole), ORIGIN(declaration), ORIGIN(body), ORIGIN(id_origin), {0}};
#undef ROW

#define ROW litryn_publishing_node
LOCATIONS(node_fields) = {ORIGIN(style_value),
                          ORIGIN(style_binding),
                          ORIGIN(whole),
                          ORIGIN(declaration),
                          ORIGIN(id_origin),
                          ORIGIN(body),
                          {0}};
#undef ROW

#define ROW litryn_publishing_line_part
LOCATIONS(line_part_fields) = {ORIGINS(bindings), ORIGINS(parts), {0}};
#undef ROW

#define ROW litryn_publishing_corner_part
LOCATIONS(corner_part_fields) = {ORIGIN(value), ORIGINS(bindings), ORIGINS(parts), {0}};
#undef ROW

#define ROW litryn_publishing_shape
LOCATIONS(shape_fields) = {ORIGIN(whole),     ORIGIN(declaration), ORIGINS(origins),
                           ORIGIN(id_origin), ORIGIN(use_origin),  {0}};
#undef ROW

#define ROW litryn_publishing_placement
LOCATIONS(placement_fields) = {ORIGIN(artwork_origin), ORIGINS(at_origins),    ORIGIN(size_value),
                               ORIGIN(options),        ORIGIN(refused_origin), {0}};
#undef ROW

#define ROW litryn_publishing_placement_override
LOCATIONS(placement_override_fields) = {ORIGIN(whole), ORIGIN(declaration), {0}};
#undef ROW

#define ROW litryn_publishing_input
LOCATIONS(input_fields) = {ORIGIN(declaration), ORIGIN(spelled), {0}};
#undef ROW

#define ROW litryn_publishing_choice
LOCATIONS(choice_fields) = {ORIGIN(at), {0}};
#undef ROW

#define ROW litryn_publishing_use_argument
LOCATIONS(use_argument_fields) = {ORIGIN(value), {0}};
#undef ROW

#define ROW litryn_publishing_lua_reading
LOCATIONS(lua_reading_fields) = {ORIGIN(call), {0}};
#undef ROW

#define ROW litryn_publishing_font
LOCATIONS(font_fields) = {ORIGIN(whole), ORIGIN(declaration), {0}};
#undef ROW

#define ROW litryn_publishing_value
LOCATIONS(value_fields) = {ORIGIN(spelled), ORIGIN(whole), ORIGIN(declaration), {0}};
#undef ROW

#define ROW litryn_publishing_value_use
LOCATIONS(value_use_fields) = {ORIGIN(origin), {0}};
#undef ROW

#define ROW litryn_publishing_value_binding
LOCATIONS(value_binding_fields) = {ORIGIN(origin), {0}};
#undef ROW

#define ROW litryn_publishing_warning
LOCATIONS(warning_fields) = {ORIGIN(origin), {0}};
#undef ROW

#define ROW litryn_publishing_problem
LOCATIONS(problem_fields) = {ORIGIN(origin), ORIGIN(left_out), {0}};
#undef ROW

#define ROW litryn_publishing
LOCATIONS(document_fields) = {ORIGIN(hyphenate_exceptions_origin),
                              ORIGIN(cmyk_profile_origin),
                              PART(document_numbering, numbering_fields),
                              ORIGIN(document_record),
                              ORIGINS(identity_origin),
                              ORIGIN(document_whole),
                              EACH(document_margins, margin_written_fields),
                              ORIGINS(baseline_grid_origin),
                              ORIGIN(document_style_origin),
                              ORIGIN(non_printing_origin),
                              ORIGIN(non_printing_binding),
                              ORIGIN(paper_origin),
                              ORIGIN(slug_origin),
                              ORIGIN(paper_binding),
                              ORIGIN(slug_binding),
                              {0}};
#undef ROW

#undef LOCATIONS
#undef BYTES
#undef BYTE
#undef EACH
#undef PART
#undef ORIGINS
#undef ORIGIN
#undef STRIDE
#undef LENGTH
#undef AT

/* Where a table stands in what holds it, and its rows. */
typedef struct table
{
    size_t at, size, alignment;
    const location *fields;
} table;

/* Every new table must name its row's locations, or explicitly have none. */
#define GRAPH(field, type, fields) \
    {offsetof(litryn_publishing, field), _Generic((type *)0, fields##_type *: sizeof(type)), \
     _Alignof(type), fields}
#define PLAIN(field, type) {offsetof(litryn_publishing, field), sizeof(type), _Alignof(type), NULL}

static const table graph_tables[] = {
    PLAIN(papers, litryn_publishing_paper), GRAPH(pages, litryn_publishing_page, page_fields),
    GRAPH(stories, litryn_publishing_story, story_fields),
    GRAPH(body_frames, litryn_publishing_frame, frame_fields),
    GRAPH(frames, litryn_publishing_frame, frame_fields),
    GRAPH(styles, litryn_publishing_style, style_fields),
    GRAPH(furniture, litryn_publishing_furniture, furniture_fields),
    GRAPH(instances, litryn_publishing_instance, instance_fields),
    PLAIN(places, litryn_publishing_text_place),
    /* Their wrap origins are supplied by the composer. layout_equal checks
     * those exact locations before these rows can stay. */
    PLAIN(anchor_wraps, litryn_publishing_anchor_wrap),
    PLAIN(anchor_pages, litryn_publishing_anchor_entry),
    GRAPH(graphics, litryn_publishing_graphic, graphic_fields),
    GRAPH(frame_paints, litryn_publishing_graphic, graphic_fields),
    GRAPH(styled_paints, litryn_publishing_graphic, graphic_fields),
    GRAPH(box_edges, litryn_publishing_stroke_edges, stroke_edges_fields),
    GRAPH(style_objects, litryn_publishing_style_object, style_object_fields),
    GRAPH(images, litryn_publishing_image, image_fields),
    GRAPH(uses, litryn_publishing_use, use_fields), PLAIN(resources, litryn_publishing_resource),
    GRAPH(sequences, litryn_publishing_sequence, sequence_fields), PLAIN(declarations, size_t),
    GRAPH(owners, litryn_publishing_owner, owner_fields),
    GRAPH(nodes, litryn_publishing_node, node_fields),
    GRAPH(effects, litryn_publishing_effect, effect_fields),
    GRAPH(wraps, litryn_publishing_wrap, wrap_fields),
    PLAIN(gradients, litryn_publishing_gradients),
    GRAPH(line_parts, litryn_publishing_line_part, line_part_fields),
    GRAPH(corner_parts, litryn_publishing_corner_part, corner_part_fields),
    GRAPH(shapes, litryn_publishing_shape, shape_fields), PLAIN(path_segments, litryn_path_segment),
    PLAIN(outline_spans, uint32_t),
    GRAPH(placements, litryn_publishing_placement, placement_fields),
    GRAPH(placement_overrides, litryn_publishing_placement_override, placement_override_fields),
    GRAPH(inputs, litryn_publishing_input, input_fields),
    GRAPH(choices, litryn_publishing_choice, choice_fields),
    GRAPH(use_arguments, litryn_publishing_use_argument, use_argument_fields),
    PLAIN(input_strings, litryn_publishing_input_string), PLAIN(strings, char),
    GRAPH(input_reads, litryn_authored_origin, origin_fields), PLAIN(column_sets, column_set),
    PLAIN(column_edges, litryn_publishing_column_edges),
    GRAPH(lua_readings, litryn_publishing_lua_reading, lua_reading_fields),
    PLAIN(layer_runs, litryn_publishing_layer_run), PLAIN(copy_runs, litryn_publishing_copy_run),
    PLAIN(page_boundaries, page_boundary), PLAIN(insertions, size_t), PLAIN(identity, char),
    PLAIN(hyphenate_exceptions, char), PLAIN(element_paragraphs, element_paragraph),
    PLAIN(spots, litryn_spot_ink), PLAIN(layers, litryn_publishing_layer),
    PLAIN(document_layers, const char *), PLAIN(layer_names, layer_name), PLAIN(non_printing, bool),
    PLAIN(placement_layers, unsigned), GRAPH(fonts, litryn_publishing_font, font_fields),
    PLAIN(families, const char *), PLAIN(math_fonts, const char *),
    PLAIN(family_names, litryn_publishing_family_name), PLAIN(languages, const char *),
    GRAPH(values, litryn_publishing_value, value_fields),
    GRAPH(value_uses, litryn_publishing_value_use, value_use_fields),
    GRAPH(value_bindings, litryn_publishing_value_binding, value_binding_fields),
    GRAPH(warnings, litryn_publishing_warning, warning_fields),
    GRAPH(problems, litryn_publishing_problem, problem_fields),
    PLAIN(missing, litryn_publishing_dependency)};

#undef PLAIN
#undef GRAPH
#define ROWS(owner, field, type) {offsetof(owner, field), sizeof(type), _Alignof(type), NULL}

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
                                         ROWS(collector, asking_sites, litryn_authored_handle),
                                         ROWS(collector, style_offsets, size_t),
                                         ROWS(collector, style_marks, char),
                                         ROWS(collector, style_seen, char),
                                         ROWS(collector, object_read, char),
                                         ROWS(collector, margin_text_uses, margin_text_use),
                                         ROWS(collector, instances, artwork_instance),
                                         ROWS(collector, bound, bound_input),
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

/* A place a row holds: an origin, or one position in the main source. */
typedef struct row_place
{
    litryn_authored_origin *origin; /* NULL for a position. */
    size_t *byte;
} row_place;

static size_t place_end(row_place at)
{
    return at.origin ? at.origin->start + at.origin->length : *at.byte;
}

static int place_order(const void *a, const void *b)
{
    const size_t x = place_end(*(const row_place *)a);
    const size_t y = place_end(*(const row_place *)b);
    return (x > y) - (x < y);
}

typedef struct moving
{
    const litryn_authored_followed *reading;
    bool apply;
    size_t *visited;
    litryn_publishing *collect;
    litryn_result status;
} moving;

static bool move_origin(void *user, litryn_authored_origin *at, const litryn_authored_origin *cold)
{
    if (cold)
    {
        return litryn_authored_origin_same(*at, *cold);
    }
    moving *m = user;
    if (m->collect)
    {
        if (litryn_authored_origin_local(*at))
        {
            m->status =
                litryn_vector_append(&m->collect->row_places, &(row_place){.origin = at}, 1);
        }
        return m->status == LITRYN_OK;
    }
    *m->visited = litryn_stage_sum(*m->visited, 1);
    litryn_authored_origin next = *at;
    if (!litryn_authored_followed_origin(m->reading, &next))
    {
        return false;
    }
    if (m->apply)
    {
        *at = next;
    }
    return true;
}

static bool move_byte(moving *m, size_t *at, const size_t *cold)
{
    if (cold)
    {
        return *at == *cold;
    }
    /* Neither the anchor of a page within a text nor the comma after an
     * option can stand at zero. Zero and SIZE_MAX are absent positions. */
    size_t next = *at;
    if (m->collect)
    {
        if (next && next != SIZE_MAX)
        {
            m->status = litryn_vector_append(&m->collect->row_places, &(row_place){.byte = at}, 1);
        }
        return m->status == LITRYN_OK;
    }
    *m->visited = litryn_stage_sum(*m->visited, 1);
    if (!litryn_authored_followed_position(m->reading, &next))
    {
        return false;
    }
    if (m->apply)
    {
        *at = next;
    }
    return true;
}

/* The depth is that of the statically declared records, independent of input. */
static bool move_fields(moving *m, const location *fields, void *row, const void *cold)
{
    for (const location *f = fields; f->count; ++f)
    {
        unsigned char *start = (unsigned char *)row + f->at;
        for (size_t i = 0; i < f->count; ++i)
        {
            void *member = start + i * f->stride;
            const void *expected =
                cold ? (const unsigned char *)cold + f->at + i * f->stride : NULL;
            const bool known = f->inside ? move_fields(m, f->inside, member, expected)
                               : f->byte ? move_byte(m, member, expected)
                                         : move_origin(m, member, expected);
            if (!known)
            {
                return false;
            }
        }
    }
    return true;
}

/* Every fixed table is walked once, at collection, to find its present
 * origins. A verifier instead compares every slot against the fresh rows,
 * including absent slots, and the lengths of tables with no origins. */
static bool locations(litryn_publishing *graph, const litryn_publishing *cold, moving *m)
{
    if (!move_fields(m, document_fields, graph, cold) ||
        (cold && (!graph->commands != !cold->commands)) ||
        (graph->commands && !litryn_command_manifest_origins(
                                graph->commands, cold ? cold->commands : NULL, move_origin, m)))
    {
        return false;
    }
    for (size_t t = 0; t < GRAPH_TABLES; ++t)
    {
        const table *which = graph_tables + t;
        litryn_vector *rows = rows_at(graph, which->at);
        const litryn_vector *check = cold ? rows_at((litryn_publishing *)cold, which->at) : NULL;
        if (check && rows->length != check->length)
        {
            return false;
        }
        if (!which->fields || (!check && rows == &graph->warnings))
        {
            continue;
        }
        if (!check)
        {
            *m->visited = litryn_stage_sum(*m->visited, rows->length);
        }
        for (size_t k = 0; k < rows->length; ++k)
        {
            void *row = (unsigned char *)rows->data + k * which->size;
            const void *expected =
                check ? (const unsigned char *)check->data + k * which->size : NULL;
            if (!move_fields(m, which->fields, row, expected))
            {
                return false;
            }
        }
    }
    return true;
}

litryn_result litryn_publish_locations(litryn_publishing *p, size_t *visited)
{
    TRY(litryn_vector_init(&p->row_places, p->allocator, sizeof(row_place), _Alignof(row_place)));
    moving m = {.visited = visited, .collect = p};
    if (!locations(p, NULL, &m))
    {
        return m.status == LITRYN_OK ? LITRYN_ERROR_INVALID_ARGUMENT : m.status;
    }
    *visited = litryn_stage_sum(*visited, p->row_places.length);
    if (p->row_places.length)
    {
        qsort(p->row_places.data, p->row_places.length, sizeof(row_place), place_order);
    }
    return LITRYN_OK;
}

bool litryn_publish_positions(litryn_publishing *graph, const litryn_authored_followed *followed,
                              bool apply, size_t *visited)
{
    moving m = {.reading = followed, .apply = apply, .visited = visited};
    row_place *places = graph->row_places.data;
    size_t first = 0;
    for (size_t past = graph->row_places.length; first < past;)
    {
        const size_t middle = first + (past - first) / 2;
        if (litryn_authored_followed_before(followed, place_end(places[middle])))
        {
            first = middle + 1;
        }
        else
        {
            past = middle;
        }
    }
    for (size_t i = first; i < graph->row_places.length; ++i)
    {
        const row_place at = places[i];
        if (at.origin ? !move_origin(&m, at.origin, NULL) : !move_byte(&m, at.byte, NULL))
        {
            return false;
        }
        /* Two that ended together can end apart now. */
        size_t k = i;
        for (; apply && k > first && place_end(places[k - 1]) > place_end(at); --k)
        {
            places[k] = places[k - 1];
        }
        places[k] = at;
    }
    /* The semantic pass emits and sorts warnings on every build. No
     * address in this table survives, so visit the current rows in order. */
    litryn_publishing_warning *warnings = graph->warnings.data;
    size_t kept = 0;
    for (size_t k = 0; k < graph->warnings.length; ++k)
    {
        litryn_publishing_warning *w = warnings + k;
        if (w->kind == LITRYN_PUBLISHING_WARNING_EMPTY_BODY ||
            w->kind == LITRYN_PUBLISHING_WARNING_NO_PICTURE)
        {
            continue;
        }
        if (!move_fields(&m, warning_fields, w, NULL))
        {
            return false;
        }
        if (apply && kept != k)
        {
            warnings[kept] = *w;
        }
        ++kept;
    }
    if (apply)
    {
        graph->warnings.length = kept;
    }
    return true;
}

/* Whether two graphs leave out the same nodes for the same problems. One kept over an edit has no
 * mark for a node made since, which is then in. */
static bool same_left_out(const litryn_publishing *a, const litryn_publishing *b)
{
    const litryn_publishing_problem *x = a->problems.data;
    const litryn_publishing_problem *y = b->problems.data;
    bool same = a->problems.length == b->problems.length;
    for (size_t i = 0; same && i < a->problems.length; ++i)
    {
        same = x[i].outcome == y[i].outcome && x[i].hint == y[i].hint &&
               x[i].marked == y[i].marked && !memcmp(x[i].mark, y[i].mark, sizeof(x[i].mark));
    }
    for (size_t i = 0; same && (i < a->left_out_count || i < b->left_out_count); ++i)
    {
        same =
            (i < a->left_out_count && a->left_out[i]) == (i < b->left_out_count && b->left_out[i]);
    }
    return same;
}

static bool same_strings(const litryn_vector *a, const litryn_vector *b)
{
    bool same = a->length == b->length;
    for (size_t i = 0; same && i < a->length; ++i)
    {
        same = !strcmp(row_id(a, i), row_id(b, i));
    }
    return same;
}

/* Whether two graphs ask the host for the same. */
static bool same_asked(const litryn_publishing *a, const litryn_publishing *b)
{
    const litryn_publishing_family_name *x = a->family_names.data;
    const litryn_publishing_family_name *y = b->family_names.data;
    bool same = a->holds == b->holds && a->holds_outside == b->holds_outside &&
                same_strings(&a->families, &b->families) &&
                same_strings(&a->math_fonts, &b->math_fonts) &&
                same_strings(&a->languages, &b->languages) &&
                a->family_names.length == b->family_names.length;
    for (size_t i = 0; same && i < a->family_names.length; ++i)
    {
        same = litryn_authored_handle_equal(x[i].node, y[i].node) && x[i].value == y[i].value &&
               x[i].at == y[i].at && x[i].length == y[i].length;
    }
    return same;
}

bool litryn_publish_same_rows(litryn_publishing *a, const litryn_publishing *b)
{
    return b && same_left_out(a, b) && same_asked(a, b) && a->has_lua == b->has_lua &&
           litryn_authored_handle_equal(a->setup[0], b->setup[0]) &&
           litryn_authored_handle_equal(a->setup[1], b->setup[1]) &&
           a->outside.lua_stands_in == b->outside.lua_stands_in && a->copy_count == b->copy_count &&
           a->page_count == b->page_count && a->field_count == b->field_count &&
           a->frames_close == b->frames_close && a->graphics_close == b->graphics_close &&
           a->single_story_count == b->single_story_count &&
           a->source_frame_count == b->source_frame_count &&
           a->source_graphic_count == b->source_graphic_count &&
           a->source_image_count == b->source_image_count && a->layer_count == b->layer_count &&
           a->generated_frame_count == b->generated_frame_count &&
           a->grown_count == b->grown_count && litryn_held_names_equal(&a->names, &b->names) &&
           litryn_semantic_index_equal(&a->semantics, &b->semantics) &&
           locations(a, b, &(moving){0});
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

litryn_result litryn_publish_tables_init(collector *c, bool kept)
{
    for (size_t t = kept ? GRAPH_TABLES : 0; t < LITRYN_PUBLISH_TABLES; ++t)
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
    offsetof(litryn_publishing, images),    offsetof(litryn_publishing, values),
    offsetof(litryn_publishing, families),  offsetof(litryn_publishing, math_fonts),
    offsetof(litryn_publishing, languages)};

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
