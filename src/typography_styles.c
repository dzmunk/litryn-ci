/* The styles text matches: named styles and paragraph fields, own properties, the matched styles
 * of a context, indents after, and the defaults of the root, local scopes and headings. */
#include "authored_value.h"
#include "document_config.h"
#include "library.h"
#include "litryn/vector.h"
#include "presentation_value.h"
#include "typography_build.h"
#include "typography_internal.h"
#include <stdint.h>
#include <string.h>

/* `layer` after the last value the chain being collected set of box property k (tail[k] one more
 * than its row), farther than it. */
static litryn_result chain_layer(builder *b, unsigned k, const litryn_typography_box_layer *layer,
                                 size_t tail[LITRYN_PUBLISHING_BOX_PROPERTIES])
{
    TRY(litryn_vector_append(&b->box_layers, layer, 1));
    const size_t row = b->box_layers.length;
    litryn_typography_box_layer *rows = b->box_layers.data;
    rows[row - 1].next = 0;
    if (tail[k])
    {
        rows[tail[k] - 1].next = row;
    }
    else
    {
        b->chain_layers[k] = row;
    }
    tail[k] = row;
    return LITRYN_OK;
}

static litryn_result collect_named_id_as(builder *b, const char *id, litryn_authored_handle subject,
                                         litryn_publishing_paragraph *paragraph,
                                         litryn_typography_contribution contribution)
{
    b->chain_box_set = 0;
    b->chain_box_library = 0;
    size_t tail[LITRYN_PUBLISHING_BOX_PROPERTIES] = {0};
    for (unsigned k = 0; k < LITRYN_PUBLISHING_BOX_PROPERTIES; ++k)
    {
        b->chain_layers[k] = 0;
    }
    litryn_publishing_view view;
    if (litryn_publishing_get(b->request->publishing, &view) != LITRYN_OK)
    {
        return structure_error(b, subject);
    }
    /* Lookup compares bounded copied IDs; charge its worst-case scan before
     * resolving. Property records and original source reads charge below. */
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 2 * view.style_count));
    size_t declared = 0;
    while (declared < view.style_count && strcmp(view.styles[declared].id, id))
    {
        ++declared;
    }
    if (declared == view.style_count)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_UNKNOWN_STYLE, subject,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    size_t at = SIZE_MAX;
    if (litryn_publishing_named_style(b->request->publishing, b->request->source,
                                      b->request->source_id, b->request->authored, id, &at,
                                      paragraph) != LITRYN_OK)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, subject,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    if (paragraph)
    {
        TRY(litryn_typography_own_tab_stops(b, paragraph));
    }
    litryn_authored_node_info n;
    bool selected[LITRYN_TYPOGRAPHY_PROPERTY_COUNT] = {false};
    /* Nearest first, to the chain's root: acyclic, of any length. */
    while (at != SIZE_MAX)
    {
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
        const litryn_library_style *library = view.styles[at].library;
        const litryn_authored_handle record = view.styles[at].properties;
        TRY(library ? LITRYN_OK : litryn_vector_append(&b->styles_read, &at, 1));
        at = view.styles[at].base;
        if (library)
        {
            /* Text values read once from the library's bytes; its box's handles are read only in
             * the library's own view (box_enter). */
            for (size_t k = 0; k < library->typed_count; ++k)
            {
                const litryn_typography_property property =
                    litryn_typography_typography_property(library->typed[k].kind);
                if (selected[property])
                {
                    continue;
                }
                selected[property] = true;
                TRY(litryn_typography_append_candidate(b, property, contribution,
                                                       litryn_authored_handle_null(),
                                                       litryn_authored_handle_null()));
                candidate *c = &((candidate *)b->candidates.data)[b->candidates.length - 1];
                c->native = true;
                c->typed = library->typed[k];
                c->library = library;
                c->property_index = k;
            }
            /* Its paragraph box, for a block scope: read in the library's own names (box_enter). */
            for (unsigned k = 0; paragraph && k < LITRYN_PUBLISHING_BOX_PROPERTIES; ++k)
            {
                if (library->box_set & (1u << k))
                {
                    const litryn_typography_box_layer layer = {.value = library->box[k],
                                                               .at = subject,
                                                               .module = library->module,
                                                               .library = true};
                    TRY(chain_layer(b, k, &layer, tail));
                }
                if ((library->box_set & (1u << k)) && !(b->chain_box_set & (1u << k)))
                {
                    b->chain_box[k] = library->box[k];
                    b->chain_box_module[k] = library->module;
                    b->chain_box_at[k] = subject;
                    b->chain_box_library |= 1u << k;
                    b->chain_box_set |= 1u << k;
                }
            }
            continue;
        }
        if (!litryn_authored_handle_is_valid(record))
        {
            continue; /* This style sets no text properties; a base still may. */
        }
        /* The style's own flat options: only its text-class bindings are this owner's. */
        TRY(litryn_authored_result_node(b->request->authored, record, &n));
        for (size_t j = 0; j < n.entry_count; ++j)
        {
            litryn_authored_entry entry;
            TRY(litryn_authored_result_entry(b->request->authored, record, j, &entry));
            if (left_out(b, entry.target))
            {
                continue; /* Left out by the graph: as if not written. */
            }
            litryn_authored_node_info binding;
            TRY(litryn_authored_result_node(b->request->authored, entry.target, &binding));
            char key[24] = {0};
            bool fits = false;
            if (binding.kind == LITRYN_AUTHORED_BINDING)
            {
                TRY(litryn_typography_name(b, entry.target, key, sizeof(key), &fits));
            }
            const litryn_property_class kind =
                fits ? litryn_property_class_of((const unsigned char *)key, strlen(key))
                     : LITRYN_PROPERTY_UNKNOWN;
            if (kind == LITRYN_PROPERTY_BOX && paragraph)
            {
                /* The paragraph box, for a block scope: the nearest style in the chain sets each
                 * of its properties, over what the styles under it set. */
                size_t k = 0;
                while (strcmp(litryn_property_name(LITRYN_PROPERTY_BOX, k), key))
                {
                    ++k;
                }
                litryn_authored_entry value;
                TRY(litryn_authored_result_entry(b->request->authored, entry.target, 0, &value));
                const litryn_typography_box_layer layer = {.value = value.target};
                TRY(chain_layer(b, (unsigned)k, &layer, tail));
                if (!(b->chain_box_set & (1u << k)))
                {
                    b->chain_box[k] = value.target;
                    b->chain_box_set |= 1u << k;
                }
                continue;
            }
            if (kind != LITRYN_PROPERTY_TEXT)
            {
                continue;
            }
            TRY(litryn_typography_collect_property(b, entry, LITRYN_AUTHORED_ENTRY_ARGUMENT,
                                                   contribution));
            candidate *items = b->candidates.data;
            const size_t property = items[b->candidates.length - 1].property;
            if (selected[property])
            {
                --b->candidates.length;
            }
            else
            {
                selected[property] = true;
            }
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_typography_collect_named_id(builder *b, const char *id,
                                                 litryn_authored_handle subject,
                                                 litryn_publishing_paragraph *paragraph)
{
    return collect_named_id_as(b, id, subject, paragraph, LITRYN_TYPOGRAPHY_NAMED_CONTRIBUTION);
}

litryn_result litryn_typography_own_tab_stops(builder *b, litryn_publishing_paragraph *paragraph)
{
    return litryn_tab_table_translate(&b->result->store->records->tab_lists,
                                      litryn_publishing_tab_lists(b->request->publishing),
                                      paragraph->tab_stops, &paragraph->tab_stops);
}

/* One paragraph field from `from` into `into`. */
void litryn_typography_paragraph_field(litryn_publishing_paragraph *into,
                                       const litryn_publishing_paragraph *from, unsigned field)
{
    if (field < LITRYN_PUBLISHING_PARAGRAPH_LENGTHS)
    {
        into->lengths[field] = from->lengths[field];
    }
    switch (field)
    {
        case LITRYN_PUBLISHING_BREAK_BEFORE:
            into->break_before = from->break_before;
            break;
        case LITRYN_PUBLISHING_KEEP_WITH_NEXT:
            into->keep_with_next = from->keep_with_next;
            break;
        case LITRYN_PUBLISHING_ORPHANS:
            into->orphans = from->orphans;
            break;
        case LITRYN_PUBLISHING_WIDOWS:
            into->widows = from->widows;
            break;
        case LITRYN_PUBLISHING_START_INDENT:
            into->start_indent = from->start_indent;
            break;
        case LITRYN_PUBLISHING_FIRST_INDENT:
            into->first_indent = from->first_indent;
            break;
        case LITRYN_PUBLISHING_END_INDENT:
            into->end_indent = from->end_indent;
            break;
        case LITRYN_PUBLISHING_TAB_SIZE:
            into->tab_size = from->tab_size;
            break;
        case LITRYN_PUBLISHING_TAB_STOPS:
            into->tab_stops = from->tab_stops;
            break;
        case LITRYN_PUBLISHING_DROP_CAP:
            into->drop_cap = from->drop_cap;
            break;
        case LITRYN_PUBLISHING_DROP_CAP_LETTERS:
            into->drop_cap_letters = from->drop_cap_letters;
            break;
        case LITRYN_PUBLISHING_DROP_CAP_STYLE:
            into->drop_cap_style = from->drop_cap_style;
            break;
        case LITRYN_PUBLISHING_SPLIT:
            into->split = from->split;
            break;
        case LITRYN_PUBLISHING_SPLIT_GUTTER:
            into->split_gutter = from->split_gutter;
            break;
        case LITRYN_PUBLISHING_SPAN:
            into->span = from->span;
            break;
        case LITRYN_PUBLISHING_FIRST_LINE_STYLE:
            into->first_line_style = from->first_line_style;
            break;
        case LITRYN_PUBLISHING_BASELINE_GRID_ALIGN:
            into->baseline_grid_align = from->baseline_grid_align;
            break;
        case LITRYN_PUBLISHING_MARKER:
            memcpy(into->marker, from->marker, sizeof(into->marker));
            break;
        case LITRYN_PUBLISHING_MARKER_GAP:
            into->marker_gap = from->marker_gap;
            break;
        case LITRYN_PUBLISHING_HYPHENATE_MIN_WORD:
        case LITRYN_PUBLISHING_HYPHENATE_MIN_BEFORE:
        case LITRYN_PUBLISHING_HYPHENATE_MIN_AFTER:
        case LITRYN_PUBLISHING_HYPHENATE_LIMIT:
        case LITRYN_PUBLISHING_HYPHENATE_CAPITALIZED:
        case LITRYN_PUBLISHING_HYPHENATE_ZONE:
        case LITRYN_PUBLISHING_HYPHENATE_ACROSS:
            litryn_publishing_paragraph_hyphenation(into, from, 1u << field);
            break;
        case LITRYN_PUBLISHING_KEEP_TOGETHER:
            into->keep_together = from->keep_together;
            break;
        case LITRYN_PUBLISHING_INDENT_NEXT:
            into->indent_next = from->indent_next;
            break;
        case LITRYN_PUBLISHING_BALANCE_LINES:
            into->balance_lines = from->balance_lines;
            break;
        default:
            break;
    }
    into->specified |= 1u << field;
}

/* The style a `style:` value names, `name` or `library.name`, into `id`. */
litryn_result litryn_typography_style_reference(builder *b, litryn_authored_handle value,
                                                const char **id)
{
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(b->request->authored, value, &n));
    if (n.kind != LITRYN_AUTHORED_SYMBOL || own_issue(n))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, value,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    bool fits = false;
    TRY(litryn_typography_declared_name(b, value, id, &fits));
    return fits ? LITRYN_OK : structure_error(b, value);
}

/* Where a style was declared: "" for the document, else its library's qualifier. */
static size_t style_origin(const litryn_publishing_style *style)
{
    if (!style->library)
    {
        return 0;
    }
    const char *dot = strchr(style->id, '.');
    return dot ? (size_t)(dot - style->id) : 0;
}

static bool same_origin(const litryn_publishing_style *a, const litryn_publishing_style *b)
{
    const size_t length = style_origin(a);
    return !a->library == !b->library && length == style_origin(b) && !memcmp(a->id, b->id, length);
}

/* Whether `style` is `ancestor` or builds on it through `base:`. */
static bool derives_from(const litryn_publishing_view *view, size_t style, size_t ancestor)
{
    for (size_t depth = 0; style != SIZE_MAX && depth <= view->style_count; ++depth) /* Acyclic. */
    {
        if (style == ancestor)
        {
            return true;
        }
        style = view->styles[style].base;
    }
    return false;
}

/* What a style does to a property that an earlier one of the element's styles sets too: that one
 * keeps it, or this one refines it, or neither does and the two conflict. */
typedef enum style_order
{
    STYLE_YIELDS,
    STYLE_REFINES,
    STYLE_CONFLICTS
} style_order;

/* The order of matched[m] and the earlier matched[owner], where the first `own` are named by the
 * element itself (LANGUAGE §6 "Matching"). */
static style_order style_over(const litryn_publishing_view *view, const size_t *matched, size_t own,
                              size_t owner, size_t m)
{
    const litryn_publishing_style *style = &view->styles[matched[m]];
    const litryn_publishing_style *earlier = &view->styles[matched[owner]];
    const bool kept = owner < own || earlier->specificity != style->specificity ||
                      !same_origin(earlier, style) ||
                      derives_from(view, matched[owner], matched[m]);
    return kept                                             ? STYLE_YIELDS
           : derives_from(view, matched[m], matched[owner]) ? STYLE_REFINES
                                                            : STYLE_CONFLICTS;
}

/* Whether `key` is a property `out` takes as its own option; the element's call is then the first
 * of its own option sets. */
bool litryn_typography_own_property(shape *out, litryn_authored_handle node, const char *key)
{
    const litryn_property_class kind =
        litryn_property_class_of((const unsigned char *)key, strlen(key));
    if (kind == LITRYN_PROPERTY_PARAGRAPH && !strcmp(key, "indent-next") &&
        (!out->takes_indent_next || !(out->own_classes & (1u << kind))))
    {
        return out->takes_indent_next; /* Read by litryn_typography_indent_next_of where taken. */
    }
    if (kind == LITRYN_PROPERTY_UNKNOWN || !(out->own_classes & (1u << kind)))
    {
        return false;
    }
    out->own_nodes[0] = node;
    out->own_count = out->own_count ? out->own_count : 1;
    return true;
}

/* Which owner set a text property, paragraph field or box property: an element's own options. */
#define OWN_OPTIONS (SIZE_MAX - 1)

/* The registry class of an option binding's name, LITRYN_PROPERTY_UNKNOWN for anything else. */
static litryn_result binding_class(builder *b, litryn_authored_entry entry,
                                   litryn_property_class *out, size_t *property)
{
    *out = LITRYN_PROPERTY_UNKNOWN;
    litryn_authored_node_info binding;
    TRY(litryn_authored_result_node(b->request->authored, entry.target, &binding));
    if (entry.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT || binding.kind != LITRYN_AUTHORED_BINDING)
    {
        return LITRYN_OK;
    }
    char key[32] = {0};
    bool fits = false;
    TRY(litryn_typography_name(b, entry.target, key, sizeof(key), &fits));
    *out = fits ? litryn_property_class_of((const unsigned char *)key, strlen(key))
                : LITRYN_PROPERTY_UNKNOWN;
    *property = 0;
    if (*out == LITRYN_PROPERTY_BOX)
    {
        while (strcmp(litryn_property_name(LITRYN_PROPERTY_BOX, *property), key))
        {
            ++*property;
        }
    }
    return LITRYN_OK;
}

/* The text properties written on the element, then on an item's list (LANGUAGE §6 step 1):
 * each the first among the element's candidates, hiding every style's; one written twice on one
 * element is ambiguous there. */
static litryn_result own_text(builder *b, size_t *text_owner, size_t *text_candidate,
                              bool *text_set)
{
    const litryn_typography_shape *s = b->shape;
    unsigned from[LITRYN_TYPOGRAPHY_PROPERTY_COUNT] = {0};
    for (unsigned k = 0; s && k < s->own_count; ++k)
    {
        litryn_authored_node_info call;
        TRY(litryn_authored_result_node(b->request->authored, s->own_nodes[k], &call));
        for (size_t i = 0; i < call.entry_count; ++i)
        {
            litryn_authored_entry entry;
            TRY(litryn_authored_result_entry(b->request->authored, s->own_nodes[k], i, &entry));
            if (left_out(b, entry.target))
            {
                continue; /* Left out by the graph: as if not written. */
            }
            litryn_property_class kind;
            size_t unused;
            TRY(binding_class(b, entry, &kind, &unused));
            if (kind != LITRYN_PROPERTY_TEXT)
            {
                continue;
            }
            const size_t before = b->candidates.length;
            TRY(litryn_typography_collect_property(b, entry, LITRYN_AUTHORED_ENTRY_ARGUMENT,
                                                   LITRYN_TYPOGRAPHY_NAMED_CONTRIBUTION));
            if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
            {
                return LITRYN_OK;
            }
            const size_t property =
                (size_t)((const candidate *)b->candidates.data)[before].property;
            if (from[property] == k + 1)
            {
                return refuse(b, LITRYN_TYPOGRAPHY_AMBIGUOUS_CONTRIBUTION, entry.target,
                              (litryn_typography_property)property);
            }
            if (from[property])
            {
                b->candidates.length = before; /* The item's own hides its list's. */
                continue;
            }
            from[property] = k + 1;
            text_owner[property] = OWN_OPTIONS;
            text_candidate[property] = before;
            if (text_set)
            {
                text_set[property] = true;
            }
        }
    }
    return LITRYN_OK;
}

/* Whether alignment can use one page side throughout this text, and which. */
static litryn_result page_side(builder *b, bool *known, bool *left)
{
    if (!b->request->publishing)
    {
        *known = true;
        *left = false;
        return LITRYN_OK;
    }
    litryn_publishing_view view;
    TRY(litryn_publishing_get(b->request->publishing, &view));
    const litryn_publishing_side side = litryn_publishing_alignment_side(&view, b->request->story);
    *known = side != LITRYN_PUBLISHING_SIDE_NONE;
    *left = side == LITRYN_PUBLISHING_SIDE_LEFT;
    return LITRYN_OK;
}

litryn_result litryn_typography_spine_align(builder *b, litryn_authored_handle value,
                                            bool right_to_left, unsigned char *align)
{
    if (!litryn_typography_align_by_page(*align))
    {
        *align = (unsigned char)litryn_typography_align_place(*align, false, right_to_left);
        return LITRYN_OK;
    }
    bool known = false;
    bool left = false;
    TRY(page_side(b, &known, &left));
    *align = (unsigned char)litryn_typography_align_place(*align, left, right_to_left);
    return known
               ? LITRYN_OK
               : refuse(b, LITRYN_TYPOGRAPHY_ALIGN_SPINE, value, LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
}

static litryn_result composition_side(builder *b, litryn_composition_resolution *out)
{
    litryn_composition_spec *s = &out->spec;
    if (out->outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED ||
        (s->placement != LITRYN_COMPOSITION_PLACE_OUTSIDE &&
         s->placement != LITRYN_COMPOSITION_PLACE_INSIDE))
    {
        return LITRYN_OK;
    }
    bool known = false;
    return page_side(b, &known, &s->left_page);
}

/* Its `protrusion-amounts` table, held by digest where it is written (an inherited one is), and
 * its page's side. */
static litryn_result composition_amounts(builder *b, litryn_composition_resolution *out)
{
    TRY(composition_side(b, out));
    return out->outcome == LITRYN_DOCUMENT_CONFIG_RESOLVED
               ? litryn_composition_amounts_intern(b->result->allocator, out, b->budget,
                                                   &b->result->store->records->protrusion)
               : LITRYN_OK;
}

/* A paragraph scope's composition (LANGUAGE §6): its style's chain (`style`, NULL for none)
 * with its own options (`local`) over it, each field neither sets taken from the enclosing
 * paragraph scope's composition, else from the story's and the document's. A table's rows and
 * cells take the table's, which takes the enclosing scope's like any paragraph scope. */
litryn_result litryn_typography_scope_composition(builder *b, const char *style,
                                                  litryn_authored_handle local,
                                                  litryn_composition_resolution *out)
{
    const litryn_typography_context *parent = litryn_typography_made(b->result->store, b->parent);
    if (parent->paragraph_scope.held && parent->paragraph_composition.present)
    {
        TRY(litryn_composition_resolve_over(
            b->result->allocator, b->request->source, b->request->source_id, b->request->authored,
            b->budget, b->request->publishing, &parent->paragraph_composition, style, local, out));
    }
    else
    {
        TRY(litryn_composition_resolve_scope(
            b->result->allocator, b->request->source, b->request->source_id, b->request->authored,
            b->budget, b->request->publishing, b->request->story, style, local, out));
    }
    return composition_amounts(b, out);
}

litryn_result litryn_typography_composition_of(builder *b, shape *out)
{
    if (out->paragraph_composition.present)
    {
        return LITRYN_OK;
    }
    litryn_composition_resolution resolved;
    TRY(litryn_typography_scope_composition(b, NULL, litryn_authored_handle_null(), &resolved));
    if (resolved.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, resolved.subject,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    out->paragraph_composition = resolved.spec;
    out->paragraph_composition.present = out->paragraph_composition.optimized = true;
    return LITRYN_OK;
}

/* An element's composition from its styles (graph indices, most specific first, its own
 * `style:` among them), per property (LANGUAGE §6), its own options over them, over the
 * enclosing scope's as litryn_typography_scope_composition; `placed` as
 * litryn_composition_resolve_styles has it. */
static litryn_result styles_composition(builder *b, const size_t *styles, size_t count, bool placed,
                                        litryn_authored_handle local,
                                        litryn_composition_resolution *out)
{
    const litryn_typography_context *parent = litryn_typography_made(b->result->store, b->parent);
    const bool over = parent->paragraph_scope.held && parent->paragraph_composition.present;
    TRY(litryn_composition_resolve_styles(
        b->result->allocator, b->request->source, b->request->source_id, b->request->authored,
        b->budget, b->request->publishing, b->request->story,
        over ? &parent->paragraph_composition : NULL, styles, count, placed, local, out));
    return composition_amounts(b, out);
}

/* The paragraph, box and composition properties written on the element, over everything its
 * styles set: an item's list's first, then the item's own (LANGUAGE §6 step 1). The graph read
 * the paragraph properties (litryn_publishing_element_paragraph); an element with no paragraph of
 * its own admits text properties only. */
static litryn_result own_paragraph(builder *b, litryn_authored_handle node,
                                   litryn_publishing_paragraph *paragraph)
{
    litryn_typography_shape *s = b->shape;
    bool composition = false;
    for (unsigned k = s ? s->own_count : 0; k-- > 0;)
    {
        litryn_authored_node_info call;
        TRY(litryn_authored_result_node(b->request->authored, s->own_nodes[k], &call));
        unsigned boxes = 0;
        for (size_t i = 0; i < call.entry_count; ++i)
        {
            litryn_authored_entry entry;
            TRY(litryn_authored_result_entry(b->request->authored, s->own_nodes[k], i, &entry));
            if (left_out(b, entry.target))
            {
                continue; /* Left out by the graph: as if not written. */
            }
            litryn_property_class kind;
            size_t at = 0;
            TRY(binding_class(b, entry, &kind, &at));
            if (kind == LITRYN_PROPERTY_UNKNOWN || kind == LITRYN_PROPERTY_TEXT ||
                kind == LITRYN_PROPERTY_COUNTER)
            {
                continue;
            }
            if (!paragraph || !b->request->publishing)
            {
                return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, entry.target,
                              LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
            }
            if (kind == LITRYN_PROPERTY_COMPOSITION)
            {
                s->local_composition = s->own_nodes[k];
                composition = true;
            }
            else if (kind == LITRYN_PROPERTY_BOX)
            {
                litryn_authored_entry value;
                TRY(litryn_authored_result_entry(b->request->authored, entry.target, 0, &value));
                if (value.kind != LITRYN_AUTHORED_ENTRY_VALUE || (boxes & (1u << at)))
                {
                    return structure_error(b, entry.target);
                }
                boxes |= 1u << at;
                TRY(litryn_typography_box_own(b, s, (unsigned)at, value.target));
            }
        }
        litryn_publishing_paragraph written;
        if (paragraph &&
            litryn_publishing_element_paragraph(b->request->publishing, s->own_nodes[k], &written))
        {
            TRY(litryn_typography_own_tab_stops(b, &written));
            for (unsigned field = 0; field < LITRYN_PUBLISHING_PARAGRAPH_FIELDS; ++field)
            {
                if (written.specified & (1u << field))
                {
                    litryn_typography_paragraph_field(paragraph, &written, field);
                }
            }
        }
    }
    if (!s || !paragraph || !b->request->publishing)
    {
        return LITRYN_OK;
    }
    if (!composition && b->styled)
    {
        /* Its styles' composition (LANGUAGE §6): a heading's, item's, caption's or quote's, per
         * property from the most specific of its styles that sets it. */
        composition = b->styled_composition;
        if (composition)
        {
            s->local_composition = litryn_authored_handle_null();
        }
    }
    else if (!composition && s->paragraph_style && s->paragraph_style[0])
    {
        /* A style named by the element's builder, as a \\block's subject is. */
        TRY(litryn_composition_style_writes(b->request->source, b->request->source_id,
                                            b->request->authored, b->budget, b->request->publishing,
                                            s->paragraph_style, &composition));
        if (composition)
        {
            s->local_composition = litryn_authored_handle_null();
        }
    }
    if (!composition)
    {
        return LITRYN_OK; /* The enclosing scope's (finish_context). */
    }
    /* Its composition: its style's chain with its own composition options over it, as a
     * \\block's, over the enclosing scope's field by field (litryn_typography_scope_composition).
     */
    litryn_composition_resolution resolved;
    if (b->styled)
    {
        TRY(styles_composition(b, b->styled, b->styled_count, s->table_kind == 1,
                               s->local_composition, &resolved));
    }
    else
    {
        TRY(litryn_typography_scope_composition(
            b, s->paragraph_style && s->paragraph_style[0] ? s->paragraph_style : NULL,
            s->local_composition, &resolved));
    }
    if (resolved.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, resolved.subject,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    s->paragraph_composition = resolved.spec;
    s->paragraph_composition.present = s->paragraph_composition.optimized = true;
    s->align_written = litryn_typography_align_written(&resolved);
    (void)node;
    return LITRYN_OK;
}

/* The `for:` styles matching (command, level, kind), most specific first, from
 * (*matched)[first], `*count` of them, sized by those that match rather than by every style:
 * `small` (room `room`) when they fit, else the builder's scratch, grown once to the most any
 * element matches and kept, so lowering allocates per element at most until it has grown.
 * `*read` false when the graph refuses the query. */
litryn_result litryn_typography_matching_styles(builder *b, const char *command, unsigned level,
                                                const char *kind, size_t first, size_t *small,
                                                size_t room, size_t **matched, size_t *count,
                                                bool *read)
{
    *matched = small;
    *count = 0;
    *read = litryn_publishing_for_styles(b->request->publishing, command, level, kind,
                                         small + first, room - first, count) == LITRYN_OK;
    if (!*read || *count <= room - first)
    {
        return LITRYN_OK;
    }
    const size_t want = *count;
    if (want > SIZE_MAX - first)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    TRY(litryn_vector_reserve(&b->matching, first + want));
    size_t *held = b->matching.data;
    *read = litryn_publishing_for_styles(b->request->publishing, command, level, kind, held + first,
                                         want, count) == LITRYN_OK &&
            *count == want;
    *matched = held;
    return LITRYN_OK;
}

/* The styles an element takes, most specific first, into *styles, `*count` of them: those it names,
 * then its `for:` styles (litryn_typography_matching_styles, with `small` and `room` as there).
 * `named` holds `own` places for the names: the style written at each, or a generated element's
 * `id`; one naming no declared style is refused at the name. */
typedef struct style_name
{
    litryn_authored_handle written;
    const char *id;
} style_name;

static litryn_result element_styles(builder *b, const char *command, unsigned level,
                                    const char *kind, litryn_authored_handle node,
                                    const style_name *named, size_t own, size_t *small, size_t room,
                                    size_t **styles, size_t *count)
{
    bool read = false;
    TRY(litryn_typography_matching_styles(b, command, level, kind, own, small, room, styles, count,
                                          &read));
    if (!read)
    {
        return structure_error(b, node);
    }
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, *count));
    litryn_publishing_view view;
    if (litryn_publishing_get(b->request->publishing, &view) != LITRYN_OK)
    {
        return structure_error(b, node);
    }
    for (size_t n = 0; n < own; ++n)
    {
        const char *id = named[n].id;
        if (litryn_authored_handle_is_valid(named[n].written))
        {
            TRY(litryn_typography_style_reference(b, named[n].written, &id));
        }
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, view.style_count));
        size_t at = 0;
        while (at < view.style_count && strcmp(view.styles[at].id, id))
        {
            ++at;
        }
        if (at == view.style_count)
        {
            /* Not a declared style: located at the name, as for \\format(name). */
            return refuse(b, LITRYN_TYPOGRAPHY_UNKNOWN_STYLE, named[n].written,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        (*styles)[n] = at;
        *count += 1;
    }
    return LITRYN_OK;
}

/* With `own_id` (a generated element's own `style`, NULL or empty for none) in place of `own`;
 * `small` holds `room` rows, the element's matches when they fit
 * (litryn_typography_matching_styles). */
static litryn_result collect_matched(builder *b, const char *command, unsigned level,
                                     const char *kind, litryn_authored_handle node,
                                     litryn_authored_handle own, const char *own_id,
                                     litryn_publishing_paragraph *paragraph, const char **style_id,
                                     bool *text_set, size_t *small, size_t room)
{
    const bool list_named = b->shape && b->shape->list_style_set;
    const bool named = litryn_authored_handle_is_valid(own) || (own_id && own_id[0]);
    /* Which matched style took each text property and paragraph field; SIZE_MAX if none, and
     * OWN_OPTIONS for the element's own options. */
    size_t text_owner[LITRYN_TYPOGRAPHY_PROPERTY_COUNT];
    size_t text_candidate[LITRYN_TYPOGRAPHY_PROPERTY_COUNT];
    for (size_t i = 0; i < LITRYN_TYPOGRAPHY_PROPERTY_COUNT; ++i)
    {
        text_owner[i] = SIZE_MAX;
    }
    if (b->shape && b->shape->own_count && litryn_authored_handle_is_valid(node))
    {
        TRY(own_text(b, text_owner, text_candidate, text_set));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
    }
    if (!b->request->publishing)
    {
        if (named || list_named)
        {
            return structure_error(b, own); /* A named style needs the declarations. */
        }
        return own_paragraph(b, node, paragraph);
    }
    /* matched[0] is the element's own `style:` when it has one (step 2), and an item's list's
     * follows it: each hides every `for:` style per property and never ties with one. */
    style_name names[2];
    size_t first = 0;
    if (named)
    {
        names[first++] = (style_name){.written = own, .id = own_id ? own_id : ""};
    }
    if (list_named)
    {
        names[first++] = (style_name){.written = b->shape->list_style, .id = ""};
    }
    size_t *matched = small;
    size_t count = 0;
    TRY(element_styles(b, command, level, kind, node, names, first, small, room, &matched, &count));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    litryn_publishing_view view;
    TRY(litryn_publishing_get(b->request->publishing, &view));
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, count * (count + 1)));
    size_t field_owner[LITRYN_PUBLISHING_PARAGRAPH_FIELDS];
    size_t box_owner[LITRYN_PUBLISHING_BOX_PROPERTIES];
    size_t composition_owner[LITRYN_COMPOSITION_FIELD_COUNT];
    for (size_t i = 0; i < LITRYN_COMPOSITION_FIELD_COUNT; ++i)
    {
        composition_owner[i] = SIZE_MAX;
    }
    litryn_u32 composed = 0;
    for (size_t i = 0; i < LITRYN_PUBLISHING_BOX_PROPERTIES; ++i)
    {
        box_owner[i] = SIZE_MAX;
    }
    for (size_t i = 0; i < LITRYN_PUBLISHING_PARAGRAPH_FIELDS; ++i)
    {
        field_owner[i] = SIZE_MAX;
    }
    for (size_t m = 0; m < count; ++m)
    {
        const litryn_publishing_style *style = &view.styles[matched[m]];
        if (m == 0 && style_id)
        {
            *style_id = style->id;
        }
        const size_t before = b->candidates.length;
        litryn_publishing_paragraph declared = {0};
        TRY(litryn_typography_collect_named_id(b, style->id, node, paragraph ? &declared : NULL));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
        candidate *items = b->candidates.data;
        size_t kept = before;
        for (size_t c = before; c < b->candidates.length; ++c)
        {
            const size_t property = items[c].property;
            const size_t owner = text_owner[property];
            if (owner == OWN_OPTIONS)
            {
                continue; /* Written on the element itself. */
            }
            if (owner != SIZE_MAX)
            {
                const style_order order = style_over(&view, matched, first, owner, m);
                if (order == STYLE_YIELDS)
                {
                    continue; /* Its own, a more specific, nearer or refining style set it. */
                }
                if (order == STYLE_CONFLICTS)
                {
                    return refuse(b, LITRYN_TYPOGRAPHY_STYLES_CONFLICT, node,
                                  (litryn_typography_property)property);
                }
                /* This style refines the earlier one: its value replaces the earlier's. */
                items[text_candidate[property]] = items[c];
                text_owner[property] = m;
                continue;
            }
            text_owner[property] = m;
            text_candidate[property] = kept;
            if (text_set)
            {
                text_set[property] = true;
            }
            items[kept++] = items[c];
        }
        b->candidates.length = kept;
        const unsigned chain_box = paragraph && b->shape ? b->chain_box_set : 0;
        for (unsigned k = 0; k < LITRYN_PUBLISHING_BOX_PROPERTIES; ++k)
        {
            if (!(chain_box & (1u << k)))
            {
                continue;
            }
            const size_t owner = box_owner[k];
            if (owner != SIZE_MAX)
            {
                const litryn_publishing_style *earlier = &view.styles[matched[owner]];
                if (derives_from(&view, matched[owner], matched[m]))
                {
                    continue; /* Already under the earlier, in its chain. */
                }
                if (owner < first || earlier->specificity != style->specificity ||
                    !same_origin(earlier, style))
                {
                    /* A less specific style's record, which the nearer one's merges with. */
                    litryn_typography_chain_box_under(b, k);
                    continue;
                }
                if (!derives_from(&view, matched[m], matched[owner]))
                {
                    return refuse(b, LITRYN_TYPOGRAPHY_STYLES_CONFLICT, node,
                                  LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
                }
            }
            box_owner[k] = m;
            litryn_typography_chain_box_take(b, k);
        }
        for (unsigned field = 0; paragraph && field < LITRYN_PUBLISHING_PARAGRAPH_FIELDS; ++field)
        {
            if (!(declared.specified & (1u << field)))
            {
                continue;
            }
            const size_t owner = field_owner[field];
            if (owner != SIZE_MAX)
            {
                const style_order order = style_over(&view, matched, first, owner, m);
                if (order == STYLE_YIELDS)
                {
                    continue;
                }
                if (order == STYLE_CONFLICTS)
                {
                    return refuse(b, LITRYN_TYPOGRAPHY_STYLES_CONFLICT, node,
                                  LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
                }
            }
            field_owner[field] = m;
            litryn_typography_paragraph_field(paragraph, &declared, field);
        }
        /* Its composition properties, per property as its paragraph fields: two unrelated
         * styles of one specificity setting one are refused. */
        litryn_u32 fields = 0;
        if (paragraph && b->shape)
        {
            TRY(litryn_composition_style_fields(b->request->source, b->request->source_id,
                                                b->request->authored, b->budget,
                                                b->request->publishing, matched[m], &fields));
        }
        composed |= fields;
        for (unsigned field = 0; fields && field < LITRYN_COMPOSITION_FIELD_COUNT; ++field)
        {
            if (!(fields & (1u << field)))
            {
                continue;
            }
            const size_t owner = composition_owner[field];
            if (owner != SIZE_MAX)
            {
                const style_order order = style_over(&view, matched, first, owner, m);
                if (order == STYLE_YIELDS)
                {
                    continue;
                }
                if (order == STYLE_CONFLICTS)
                {
                    return refuse(b, LITRYN_TYPOGRAPHY_STYLES_CONFLICT, node,
                                  LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
                }
            }
            composition_owner[field] = m;
        }
    }
    b->styled = matched;
    b->styled_count = count;
    b->styled_composition = composed != 0;
    const litryn_result r = own_paragraph(b, node, paragraph);
    b->styled = NULL;
    b->styled_count = 0;
    b->styled_composition = false;
    return r;
}

/* The styles an element matches, as many as there are (litryn_typography_matching_styles). */
litryn_result litryn_typography_collect_for_id(builder *b, const char *command, unsigned level,
                                               const char *kind, litryn_authored_handle node,
                                               litryn_authored_handle own, const char *own_id,
                                               litryn_publishing_paragraph *paragraph,
                                               const char **style_id, bool *text_set)
{
    size_t small[16];
    return collect_matched(b, command, level, kind, node, own, own_id, paragraph, style_id,
                           text_set, small, sizeof(small) / sizeof(*small));
}

litryn_result litryn_typography_collect_for(builder *b, const char *command, unsigned level,
                                            const char *kind, litryn_authored_handle node,
                                            litryn_authored_handle own,
                                            litryn_publishing_paragraph *paragraph,
                                            const char **style_id, bool *text_set)
{
    return litryn_typography_collect_for_id(b, command, level, kind, node, own, NULL, paragraph,
                                            style_id, text_set);
}

/* An `indent-next` written on `node` is a Boolean, which the graph reads (element_paragraphs);
 * text in braces is none. */
litryn_result litryn_typography_indent_next_value(builder *b, litryn_authored_handle node)
{
    litryn_authored_handle binding = litryn_authored_handle_null();
    if (litryn_authored_handle_is_valid(node))
    {
        TRY(litryn_typography_written_binding(b, node, "indent-next", &binding));
    }
    if (litryn_authored_handle_is_valid(binding))
    {
        litryn_authored_entry value;
        TRY(litryn_authored_result_entry(b->request->authored, binding, 0, &value));
        litryn_authored_node_info written;
        TRY(litryn_authored_result_node(b->request->authored, value.target, &written));
        if (value.kind != LITRYN_AUTHORED_ENTRY_VALUE ||
            written.kind == LITRYN_AUTHORED_CONTENT_VALUE)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, value.target,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
    }
    return LITRYN_OK;
}

/* An element's `indent-next` (LANGUAGE §4), into out->indent_next where set: written on it,
 * else in the chain of its own style (`own`, or the style `own_id` names), else in its most
 * specific `for: \\command` style setting it. It never inherits. */
litryn_result litryn_typography_indent_next_of(builder *b, litryn_authored_handle node,
                                               const char *command, unsigned level,
                                               const char *kind, litryn_authored_handle own,
                                               const char *own_id, shape *out)
{
    const unsigned bit = 1u << LITRYN_PUBLISHING_INDENT_NEXT;
    out->takes_indent_next = true;
    out->indent_next_set = false;
    if (!b->request->publishing || b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    TRY(litryn_typography_indent_next_value(b, node));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    litryn_publishing_paragraph written;
    if (litryn_authored_handle_is_valid(node) &&
        litryn_publishing_element_paragraph(b->request->publishing, node, &written) &&
        (written.specified & bit))
    {
        out->indent_next_set = true;
        out->indent_next = written.indent_next;
        return LITRYN_OK;
    }
    size_t small[16];
    size_t *matched = small;
    size_t count = 0;
    const style_name named = {.written = own, .id = own_id ? own_id : ""};
    TRY(element_styles(b, command, level, kind, node, &named,
                       litryn_authored_handle_is_valid(own) || named.id[0], small,
                       sizeof(small) / sizeof(*small), &matched, &count));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    litryn_publishing_view view;
    TRY(litryn_publishing_get(b->request->publishing, &view));
    for (size_t m = 0; m < count; ++m)
    {
        const litryn_publishing_paragraph *declared = &view.styles[matched[m]].paragraph;
        TRY(litryn_vector_append(&b->styles_read, &matched[m], 1));
        if (declared->specified & bit)
        {
            out->indent_next_set = true;
            out->indent_next = declared->indent_next;
            return LITRYN_OK;
        }
    }
    return LITRYN_OK;
}

/* Whether an element's `align` is written on it or by its styles, not inherited: a caption's then
 * places every line (LANGUAGE §8), and a text element's what stands in it. */
bool litryn_typography_align_written(const litryn_composition_resolution *resolved)
{
    const litryn_composition_scope scope = resolved->scopes[LITRYN_COMPOSITION_ALIGNMENT];
    return (resolved->specified & (1u << LITRYN_COMPOSITION_ALIGNMENT)) &&
           (scope == LITRYN_COMPOSITION_PARAGRAPH_SCOPE || scope == LITRYN_COMPOSITION_LOCAL_SCOPE);
}

/* 1 + the align word that places lines as `s` does; zero for a justified text's, which says no
 * place, and for the parts of a header. */
unsigned char litryn_typography_place_said(const litryn_composition_spec *s)
{
    for (unsigned char k = 0; !s->justify && k <= LITRYN_TYPOGRAPHY_ALIGN_RIGHT; ++k)
    {
        if (litryn_typography_align_placement(k) == s->placement)
        {
            return (unsigned char)(1u + k);
        }
    }
    return 0;
}

/* Where an element without an `align` of its own stands across its column (LANGUAGE "Where a
 * table, figure or equation stands"): as its styles say, named as
 * litryn_typography_indent_next_of's (`command` NULL: an object, whose styles say none), else as
 * the nearest element round it does, else in the middle. A justified alignment is the text's, and
 * says no place. */
litryn_result litryn_typography_styled_align(builder *b, litryn_authored_handle node,
                                             const char *command, const char *kind,
                                             litryn_authored_handle own, const char *own_id,
                                             litryn_typography_place *out)
{
    const unsigned char around =
        b->parent < litryn_typography_store_count(b->result->store)
            ? litryn_typography_made(b->result->store, b->parent)->place_around
            : 0;
    *out = (litryn_typography_place){.align = around ? (unsigned char)(around - 1u) : 1u,
                                     .around = around != 0,
                                     .value = litryn_authored_handle_null()};
    if (!command || !b->request->publishing || b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    size_t small[16];
    size_t *matched = small;
    size_t count = 0;
    const style_name named = {.written = own, .id = own_id ? own_id : ""};
    const size_t first = litryn_authored_handle_is_valid(own) || named.id[0];
    TRY(element_styles(b, command, 0, kind, node, &named, first, small,
                       sizeof(small) / sizeof(*small), &matched, &count));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    litryn_publishing_view view;
    TRY(litryn_publishing_get(b->request->publishing, &view));
    size_t owner = SIZE_MAX;
    for (size_t m = 0; m < count; ++m)
    {
        litryn_u32 fields = 0;
        /* An acyclic chain of any length. */
        for (size_t at = matched[m]; at != SIZE_MAX; at = view.styles[at].base)
        {
            TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
            TRY(litryn_vector_append(&b->styles_read, &at, 1));
        }
        TRY(litryn_composition_style_fields(b->request->source, b->request->source_id,
                                            b->request->authored, b->budget, b->request->publishing,
                                            matched[m], &fields));
        const style_order order = !(fields & (1u << LITRYN_COMPOSITION_ALIGNMENT)) ? STYLE_YIELDS
                                  : owner == SIZE_MAX ? STYLE_REFINES
                                                      : style_over(&view, matched, first, owner, m);
        if (order == STYLE_CONFLICTS)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_STYLES_CONFLICT, node,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        owner = order == STYLE_REFINES ? m : owner;
    }
    if (owner == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    litryn_composition_resolution resolved;
    TRY(styles_composition(b, &matched[owner], 1, false, litryn_authored_handle_null(), &resolved));
    if (resolved.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, resolved.subject,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    const unsigned char said = litryn_typography_place_said(&resolved.spec);
    if (said)
    {
        const litryn_authored_handle written = resolved.values[LITRYN_COMPOSITION_ALIGNMENT];
        *out = (litryn_typography_place){.align = (unsigned char)(said - 1u),
                                         .value = litryn_authored_handle_is_valid(written) ? written
                                                                                           : node};
    }
    return LITRYN_OK;
}

/* Headings' sizes by level, as ratios of the text's (LANGUAGE "Built-in looks"). */
static const unsigned char heading_sizes[6][2] = {{3, 2}, {5, 4}, {11, 10}, {1, 1}, {1, 1}, {1, 1}};

/* A heading's styles (LANGUAGE §6): its `for: \\heading` styles, most specific first; the
 * native heading look (bold, a size factor, keep-with-next, no first indent, balanced lines)
 * fills, per property, only what they leave unset, as a built-in style below every declared one.
 */
litryn_result litryn_typography_heading_styles(builder *b, litryn_authored_handle node, shape *out)
{
    litryn_publishing_paragraph declared = {0};
    TRY(litryn_typography_collect_for(b, "heading", out->heading_level, "", node, out->own_style,
                                      &declared, &out->paragraph_style, out->look_set));
    const unsigned keep = 1u << LITRYN_PUBLISHING_KEEP_WITH_NEXT;
    if (!(declared.specified & keep))
    {
        declared.keep_with_next = 1;
        declared.specified |= keep;
    }
    const unsigned first = 1u << LITRYN_PUBLISHING_FIRST_INDENT;
    if (!(declared.specified & first))
    {
        declared.first_indent =
            (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
        declared.specified |= first;
    }
    const unsigned balance = 1u << LITRYN_PUBLISHING_BALANCE_LINES;
    if (!(declared.specified & balance))
    {
        declared.balance_lines = true;
        declared.specified |= balance;
    }
    out->paragraph_defaults = declared;
    const unsigned char *size = heading_sizes[out->heading_level - 1];
    out->look = (litryn_typography_look){.size = {size[0], size[1]}, .bold = true};
    return litryn_typography_indent_next_of(b, node, "heading", out->heading_level, "",
                                            out->own_style, NULL, out);
}

litryn_result litryn_typography_collect_named(builder *b, litryn_authored_handle binding,
                                              litryn_publishing_paragraph *paragraph,
                                              litryn_composition_spec *composition,
                                              const char **style_id)
{
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(b->request->authored, binding, &n));
    /* The style is the scope's subject: a positional argument holding one value. */
    if ((n.kind != LITRYN_AUTHORED_POSITIONAL_ARGUMENT && n.kind != LITRYN_AUTHORED_BINDING) ||
        own_issue(n) || n.entry_count != 1 || n.child_count || n.reference_count ||
        !b->request->publishing)
    {
        return structure_error(b, binding);
    }
    litryn_authored_entry value;
    TRY(litryn_authored_result_entry(b->request->authored, binding, 0, &value));
    TRY(litryn_authored_result_node(b->request->authored, value.target, &n));
    if (value.kind != LITRYN_AUTHORED_ENTRY_VALUE || own_issue(n))
    {
        return structure_error(b, binding);
    }
    return litryn_typography_collect_named_value(b, value.target, paragraph, composition, style_id);
}

litryn_result litryn_typography_collect_scope_style(builder *b, const char *id,
                                                    litryn_authored_handle subject,
                                                    litryn_publishing_paragraph *paragraph,
                                                    litryn_composition_spec *composition,
                                                    const char **style_id)
{
    if (style_id)
    {
        *style_id = id;
    }
    TRY(litryn_typography_collect_named_id(b, id, subject, paragraph));
    if (paragraph && b->shape && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
    {
        /* The scope's style sets its box where its own options do not. */
        for (unsigned k = 0; k < LITRYN_PUBLISHING_BOX_PROPERTIES; ++k)
        {
            if (b->chain_box_set & (1u << k))
            {
                litryn_typography_chain_box_take(b, k);
            }
        }
    }
    if (composition)
    {
        litryn_composition_resolution resolved;
        TRY(litryn_typography_scope_composition(b, id, litryn_authored_handle_null(), &resolved));
        if (resolved.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, resolved.subject,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        *composition = resolved.spec;
        composition->present = composition->optimized = true;
    }
    return LITRYN_OK;
}

litryn_result litryn_typography_collect_named_value(builder *b, litryn_authored_handle value_node,
                                                    litryn_publishing_paragraph *paragraph,
                                                    litryn_composition_spec *composition,
                                                    const char **style_id)
{
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(b->request->authored, value_node, &n));
    if (own_issue(n))
    {
        return structure_error(b, value_node);
    }
    if (n.kind != LITRYN_AUTHORED_SYMBOL)
    {
        /* The subject names a style. */
        return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, value_node,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    const char *id = "";
    bool fits = false;
    TRY(litryn_typography_declared_name(b, value_node, &id, &fits));
    if (!fits)
    {
        return structure_error(b, value_node);
    }
    return litryn_typography_collect_scope_style(b, id, value_node, paragraph, composition,
                                                 style_id);
}

/* The document's style from this source's own chain, leaf first, of any length: its text-class
 * options only. */
static litryn_result local_defaults(builder *b, litryn_authored_handle subject,
                                    const litryn_authored_handle *chain, size_t count)
{
    if (!count)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, subject,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    /* A nearer style's property hides a base's; one style repeating a name stays ambiguous. */
    bool selected[LITRYN_TYPOGRAPHY_PROPERTY_COUNT] = {false};
    for (size_t k = 0; k < count; ++k)
    {
        bool own[LITRYN_TYPOGRAPHY_PROPERTY_COUNT] = {false};
        litryn_authored_node_info n;
        TRY(litryn_authored_result_node(b->request->authored, chain[k], &n));
        for (size_t j = 0; j < n.entry_count; ++j)
        {
            litryn_authored_entry entry;
            litryn_authored_node_info binding;
            TRY(litryn_authored_result_entry(b->request->authored, chain[k], j, &entry));
            if (left_out(b, entry.target))
            {
                continue; /* Left out by the graph: as if not written. */
            }
            TRY(litryn_authored_result_node(b->request->authored, entry.target, &binding));
            char key[24] = {0};
            bool fits = false;
            if (entry.kind == LITRYN_AUTHORED_ENTRY_ARGUMENT &&
                binding.kind == LITRYN_AUTHORED_BINDING)
            {
                TRY(litryn_typography_name(b, entry.target, key, sizeof(key), &fits));
            }
            if (entry.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT ||
                binding.kind != LITRYN_AUTHORED_BINDING)
            {
                continue; /* The style's subject. */
            }
            const litryn_property_class kind =
                fits ? litryn_property_class_of((const unsigned char *)key, strlen(key))
                     : LITRYN_PROPERTY_UNKNOWN;
            if (kind == LITRYN_PROPERTY_UNKNOWN &&
                (!fits || (strcmp(key, "base") && strcmp(key, "for") &&
                           !(k == 0 && litryn_publishing_document_option(key)))))
            {
                /* No property at all, nor the `\\document` call's own option (chain[0]): refused
                 * here as the graph refuses it. */
                return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, entry.target,
                              LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
            }
            if (kind != LITRYN_PROPERTY_TEXT)
            {
                continue;
            }
            TRY(litryn_typography_collect_property(b, entry, LITRYN_AUTHORED_ENTRY_ARGUMENT,
                                                   LITRYN_TYPOGRAPHY_DOCUMENT_CONTRIBUTION));
            candidate *items = b->candidates.data;
            const size_t property = items[b->candidates.length - 1].property;
            if (selected[property])
            {
                --b->candidates.length;
            }
            own[property] = true;
        }
        for (size_t p = 0; p < LITRYN_TYPOGRAPHY_PROPERTY_COUNT; ++p)
        {
            selected[p] = selected[p] || own[p];
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_typography_collect_defaults(builder *b)
{
    if (litryn_authored_handle_equal(b->configuration, litryn_authored_handle_null()))
    {
        return LITRYN_OK;
    }
    const litryn_authored_handle subject =
        litryn_authored_handle_equal(b->style_value, litryn_authored_handle_null())
            ? b->configuration
            : b->style_value;
    litryn_publishing_view view;
    if (b->request->publishing)
    {
        if (litryn_publishing_get(b->request->publishing, &view) != LITRYN_OK ||
            view.document_style == SIZE_MAX)
        {
            return structure_error(b, subject);
        }
        return collect_named_id_as(b, view.styles[view.document_style].id, subject, NULL,
                                   LITRYN_TYPOGRAPHY_DOCUMENT_CONTRIBUTION);
    }
    /* Without a graph: this source's own chain, leaf first, its text-class options only. */
    const litryn_document_config config = {.declaration = b->configuration,
                                           .style_value = b->style_value};
    litryn_vector chain;
    TRY(litryn_vector_init(&chain, b->result->allocator, sizeof(litryn_authored_handle),
                           _Alignof(litryn_authored_handle)));
    litryn_result r =
        litryn_document_style_local_chain(b->request->source, b->request->source_id,
                                          b->request->authored, &config, b->budget, &chain);
    r = r == LITRYN_OK ? local_defaults(b, subject, chain.data, chain.length) : r;
    litryn_vector_destroy(&chain);
    return r;
}

void litryn_typography_space_look(litryn_publishing_paragraph *p, unsigned before, unsigned after)
{
    const unsigned inch[2] = {before, after};
    static const unsigned fields[2] = {LITRYN_PUBLISHING_SPACE_BEFORE,
                                       LITRYN_PUBLISHING_SPACE_AFTER};
    for (size_t k = 0; k < 2; ++k)
    {
        if (!(p->specified & (1u << fields[k])))
        {
            p->lengths[fields[k]] = (litryn_quantity_length){
                .absolute = {inch[k] ? 1 : 0, inch[k] ? inch[k] : 1, false}, .em = {0, 1, false}};
            p->specified |= 1u << fields[k];
        }
    }
}

/* One text property of a built-in look: a style's below every declared one. */
static litryn_result look_property(builder *b, litryn_typography_property property,
                                   litryn_authored_handle supplier, litryn_content_property typed)
{
    TRY(litryn_typography_append_candidate(b, property, LITRYN_TYPOGRAPHY_NAMED_CONTRIBUTION,
                                           supplier, supplier));
    candidate *c = &((candidate *)b->candidates.data)[b->candidates.length - 1];
    c->native = true;
    c->typed = typed;
    return LITRYN_OK;
}

/* The host's code family, then the families of the text around it, which set what it lacks; those
 * alone where it already leads them (code in code). */
static litryn_result code_family(builder *b, size_t parent, litryn_authored_handle supplier)
{
    const char *code = b->request->baseline.code_family;
    const size_t length = strlen(code);
    const litryn_typography_text around =
        litryn_typography_made(b->result->store, parent)->values->font_family;
    const unsigned char *families = litryn_typography_text_in(b->result->store, around);
    if (around.length >= length && !memcmp(families, code, length) &&
        (around.length == length || families[length] == LITRYN_FONT_FAMILY_SEPARATOR))
    {
        return LITRYN_OK;
    }
    litryn_vector list;
    TRY(litryn_vector_init(&list, b->result->allocator, 1, 1));
    const unsigned char separator = LITRYN_FONT_FAMILY_SEPARATOR;
    litryn_result s = litryn_vector_append(&list, code, length);
    s = s == LITRYN_OK ? litryn_vector_append(&list, &separator, 1) : s;
    s = s == LITRYN_OK ? litryn_vector_append(&list, families, around.length) : s;
    const char *held = "";
    s = s == LITRYN_OK ? litryn_held_text_hold(&b->names, list.data, list.length, &held) : s;
    s = s == LITRYN_OK ? look_property(b, LITRYN_TYPOGRAPHY_FONT_FAMILY, supplier,
                                       (litryn_content_property){
                                           .kind = LITRYN_PRESENTATION_FAMILY,
                                           .as.text = {(const unsigned char *)held, list.length}})
                       : s;
    litryn_vector_destroy(&list);
    return s;
}

/* The features of the text around code, its contextual alternates off: a code face's join `!=` and
 * `->` into other signs, and code shows what is typed. */
static litryn_result code_features(builder *b, size_t parent, litryn_authored_handle supplier)
{
    static const unsigned char alternates[LITRYN_PRESENTATION_FEATURE_BYTES] = {'-', 'c', 'a', 'l',
                                                                                't'};
    const litryn_typography_text around =
        litryn_typography_made(b->result->store, parent)->values->features;
    const unsigned char *features = litryn_typography_text_in(b->result->store, around);
    litryn_vector list;
    TRY(litryn_vector_init(&list, b->result->allocator, 1, 1));
    litryn_result s = litryn_vector_append(&list, alternates, sizeof(alternates));
    for (size_t at = 0; s == LITRYN_OK && at < around.length; at += sizeof(alternates))
    {
        const unsigned char *entry = features + at;
        if (memcmp(entry + 1, alternates + 1, sizeof(alternates) - 1))
        {
            s = litryn_vector_append(&list, entry, sizeof(alternates));
        }
    }
    if (s == LITRYN_OK &&
        !litryn_presentation_features_sort(list.data, list.length / sizeof(alternates)))
    {
        s = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const char *held = "";
    s = s == LITRYN_OK ? litryn_held_text_hold(&b->names, list.data, list.length, &held) : s;
    s = s == LITRYN_OK ? look_property(b, LITRYN_TYPOGRAPHY_FEATURES, supplier,
                                       (litryn_content_property){
                                           .kind = LITRYN_PRESENTATION_FEATURES,
                                           .as.text = {(const unsigned char *)held, list.length}})
                       : s;
    litryn_vector_destroy(&list);
    return s;
}

/* An element's built-in text look (LANGUAGE "Built-in looks"), in source and in generated Content:
 * each property its options and styles leave unset (`set`), its size of the inherited size. */
litryn_result litryn_typography_text_look(builder *b, const litryn_typography_look *look,
                                          size_t parent, litryn_authored_handle supplier,
                                          const bool *set)
{
    if (parent >= litryn_typography_store_count(b->result->store))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (look->bold && !set[LITRYN_TYPOGRAPHY_FONT_WEIGHT])
    {
        TRY(look_property(b, LITRYN_TYPOGRAPHY_FONT_WEIGHT, supplier,
                          (litryn_content_property){.kind = LITRYN_PRESENTATION_STRONG,
                                                    .as.choice = LITRYN_TYPOGRAPHY_BOLD}));
    }
    if (look->code && b->request->baseline.code_family && !set[LITRYN_TYPOGRAPHY_FONT_FAMILY])
    {
        TRY(code_family(b, parent, supplier));
    }
    if (look->code && !set[LITRYN_TYPOGRAPHY_FEATURES])
    {
        TRY(code_features(b, parent, supplier));
    }
    if (look->size[1] && !set[LITRYN_TYPOGRAPHY_FONT_SIZE])
    {
        const litryn_typography_context *p = litryn_typography_made(b->result->store, parent);
        const litryn_quantity size = {.kind = LITRYN_QUANTITY_LENGTH,
                                      .as.length = p->values->font_size};
        litryn_quantity factor;
        litryn_quantity scaled;
        litryn_quantity_outcome outcome;
        TRY(litryn_quantity_scalar(look->size[0], look->size[1], false, &outcome, &factor));
        TRY(litryn_quantity_binary(size, factor, LITRYN_AUTHORED_OPERATOR_MULTIPLY, &outcome,
                                   &scaled));
        if (outcome != LITRYN_QUANTITY_EVALUATED)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_OVERFLOW, supplier, LITRYN_TYPOGRAPHY_FONT_SIZE);
        }
        TRY(look_property(
            b, LITRYN_TYPOGRAPHY_FONT_SIZE, supplier,
            (litryn_content_property){.kind = LITRYN_PRESENTATION_SIZE, .as.size = scaled}));
    }
    return LITRYN_OK;
}

/* A shape's generated text: `length` bytes, then the bytes of `after` up to its NUL, held in the
 * builder's arena. */
litryn_result litryn_typography_generated_bytes(builder *b, shape *out, const void *bytes,
                                                size_t length, const char *after)
{
    const size_t tail = strlen(after);
    if (length > SIZE_MAX - tail || b->generated.length > SIZE_MAX - (length + tail))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    TRY(litryn_vector_reserve(&b->generated, b->generated.length + length + tail));
    out->generated_at = b->generated.length;
    if (length)
    {
        TRY(litryn_vector_append(&b->generated, bytes, length));
    }
    if (tail)
    {
        TRY(litryn_vector_append(&b->generated, after, tail));
    }
    out->generated_length = length + tail;
    return LITRYN_OK;
}

litryn_result litryn_typography_generated_text(builder *b, shape *out, const char *first,
                                               const char *after)
{
    return litryn_typography_generated_bytes(b, out, first, strlen(first), after);
}

/* An item's marker: `length` bytes held in the generated bytes. */
litryn_result litryn_typography_marker_hold(builder *b, shape *out, const char *bytes,
                                            size_t length)
{
    out->marker_at = b->generated.length;
    out->marker_length = length;
    return length ? litryn_vector_append(&b->generated, bytes, length) : LITRYN_OK;
}

/* The label of `entry`, whole, put in the generated bytes: a shape's text or marker begins with it.
 */
static litryn_result label_begin(builder *b, shape *out, const litryn_semantic_entry *entry)
{
    const size_t before = b->generated.length;
    TRY(litryn_semantic_label(index_of(b), &b->near, entry, &b->generated, NULL));
    out->label_from = 0;
    out->label_length = b->generated.length - before;
    return LITRYN_OK;
}

litryn_result litryn_typography_label_text(builder *b, shape *out,
                                           const litryn_semantic_entry *entry, const char *after,
                                           const char *without)
{
    const size_t before = b->generated.length;
    TRY(label_begin(b, out, entry));
    const char *const rest = out->label_length ? after : without;
    TRY(litryn_vector_append(&b->generated, rest, strlen(rest)));
    out->generated_at = before;
    out->generated_length = b->generated.length - before;
    return LITRYN_OK;
}

litryn_result litryn_typography_label_marker(builder *b, shape *out,
                                             const litryn_semantic_entry *entry)
{
    out->marker_at = b->generated.length;
    TRY(label_begin(b, out, entry));
    out->marker_length = out->label_length;
    return LITRYN_OK;
}

/* `numbering:` (LANGUAGE §8): a style's name, `none`, or a format string; `start:` a whole
 * number from 1. Anything else is refused at the value. */
litryn_result litryn_typography_counter_value(builder *b, litryn_authored_handle value, bool start)
{
    litryn_authored_node_info v;
    TRY(litryn_authored_result_node(b->request->authored, value, &v));
    bool valid = false;
    if (start && v.kind == LITRYN_AUTHORED_NUMBER_LITERAL)
    {
        litryn_quantity_evaluation q;
        TRY(litryn_typography_evaluate_named(b, value, &q));
        valid = q.outcome == LITRYN_QUANTITY_EVALUATED && q.value.kind == LITRYN_QUANTITY_SCALAR &&
                !q.value.as.scalar.negative && q.value.as.scalar.denominator == 1 &&
                q.value.as.scalar.numerator >= 1 && q.value.as.scalar.numerator <= UINT_MAX;
    }
    else if (!start && v.kind == LITRYN_AUTHORED_SENTINEL_LITERAL)
    {
        litryn_u32 sentinel;
        TRY(litryn_authored_result_scalar(b->request->authored, value, &sentinel));
        valid = sentinel == LITRYN_AUTHORED_SENTINEL_NONE;
    }
    else if (!start &&
             (v.kind == LITRYN_AUTHORED_SYMBOL || v.kind == LITRYN_AUTHORED_STRING_LITERAL))
    {
        litryn_semantic_numbering n;
        if (v.kind == LITRYN_AUTHORED_SYMBOL)
        {
            /* A style's name: `upper-alpha`, the longest, fits; a longer name is none. */
            char text[16] = {0};
            bool fits = false;
            TRY(litryn_typography_name(b, value, text, sizeof(text), &fits));
            valid = fits && litryn_semantic_numbering_read(text, strlen(text), false, &n);
        }
        else
        {
            /* A format, read whole however long. One holding a placeholder its element does not
             * take is the semantic index's problem, at that placeholder. */
            litryn_vector bytes = {0};
            TRY(litryn_vector_init(&bytes, b->result->allocator, 1, 1));
            size_t read = 0;
            litryn_result r = litryn_authored_decode_string(
                b->request->source, b->request->source_id, b->request->authored, value, b->budget,
                &bytes, &read, &valid);
            litryn_vector_destroy(&bytes);
            TRY(r);
        }
    }
    return valid ? LITRYN_OK
                 : refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, value,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
}
