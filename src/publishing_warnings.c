/* Diagnostics and style reads of the assembled publishing graph. */
#include "library.h"
#include "litryn/vector.h"
#include "presentation_value.h"
#include "publishing_internal.h"
#include <string.h>

litryn_result litryn_publish_warn(collector *c, litryn_publishing_warning_kind kind,
                                  litryn_authored_origin origin)
{
    if (origin.source_entry || !origin.length)
    {
        return LITRYN_OK; /* An included file's or a library's: its own document warns. */
    }
    const litryn_publishing_warning *seen = c->model->warnings.data;
    for (size_t i = 0; i < c->model->warnings.length; ++i)
    {
        if (seen[i].kind == kind && seen[i].origin.start == origin.start)
        {
            return LITRYN_OK; /* A decoration repeats its shape on every page: one warning. */
        }
    }
    const litryn_publishing_warning w = {.kind = kind, .origin = origin};
    return litryn_vector_append(&c->model->warnings, &w, 1);
}

/* A script names a style as a string, `style = 'note'`: a style quoted in the main file's Lua (a
 * \\command's body or a \\lua island) is used, as far as a warning can tell without running
 * anything. Quoted anywhere else (`title: "accent"`) it is text, which applies no style. Read only
 * while some style is not named otherwise. */
static litryn_result quoted_body(collector *c, litryn_authored_origin o, unsigned char *used)
{
    litryn_publishing *m = c->model;
    const litryn_publishing_style *styles = m->styles.data;
    if (o.length < 3)
    {
        return LITRYN_OK;
    }
    void *bytes = NULL;
    TRY(litryn_flow_charge(&c->budget, LITRYN_FLOW_LIMIT_BYTES, o.length));
    TRY(litryn_allocate(m->allocator, o.length, 1, &bytes));
    const litryn_result status =
        litryn_source_copy(m->source, m->revision, o.start, o.length, bytes);
    const unsigned char *text = bytes;
    for (size_t i = 0; status == LITRYN_OK && i < m->styles.length; ++i)
    {
        const size_t id = strlen(styles[i].id);
        if (!used[i] && id && id <= o.length - 2)
        {
            for (size_t at = 0; !used[i] && at <= o.length - 2 - id; ++at)
            {
                used[i] = (text[at] == '\'' || text[at] == '"') && text[at + id + 1] == text[at] &&
                          !memcmp(text + at + 1, styles[i].id, id);
            }
        }
    }
    litryn_deallocate(m->allocator, bytes, o.length, 1);
    return status;
}

static litryn_result quoted_styles(collector *c, unsigned char *used)
{
    const size_t length = litryn_source_length(c->model->source);
    const size_t main_entry = litryn_authored_result_main_entry(c->authored);
    /* Both Lua islands and command declarations are graph inputs. */
    graph_node_walk walk = graph_nodes_begin(c);
    for (litryn_authored_handle h; graph_nodes_next(c, &walk, &h);)
    {
        litryn_authored_node_info n;
        TRY(node(c, h, &n));
        for (size_t k = 0; k < n.origin_count; ++k)
        {
            litryn_authored_origin o;
            TRY(litryn_authored_result_origin(c->authored, h, k, &o));
            if (o.role == LITRYN_AUTHORED_ORIGIN_LUA_BODY && o.source_entry == main_entry &&
                o.start <= length && o.length <= length - o.start)
            {
                TRY(quoted_body(c, o, used));
            }
        }
    }
    return LITRYN_OK;
}

/* In source order, then by kind: few, so an insertion sort. */
void litryn_publish_sort_warnings(litryn_publishing *m)
{
    litryn_publishing_warning *w = m->warnings.data;
    for (size_t i = 1; i < m->warnings.length; ++i)
    {
        const litryn_publishing_warning held = w[i];
        size_t k = i;
        while (k && (w[k - 1].origin.start > held.origin.start ||
                     (w[k - 1].origin.start == held.origin.start && w[k - 1].kind > held.kind)))
        {
            w[k] = w[k - 1];
            --k;
        }
        w[k] = held;
    }
}

/* Whether a < b, both absolute lengths. */
bool litryn_publish_length_before(litryn_quantity_length a, litryn_quantity_length b)
{
    litryn_quantity_order order;
    return litryn_quantity_compare(
               (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = a},
               (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = b},
               &order) == LITRYN_OK &&
           order.outcome == LITRYN_QUANTITY_EVALUATED && order.order < 0;
}

litryn_quantity_length litryn_publish_length_sum(litryn_quantity_length a, litryn_quantity_length b,
                                                 bool subtract, bool *ok)
{
    litryn_quantity out = {0};
    litryn_quantity_outcome outcome = LITRYN_QUANTITY_INVALID_VALUE;
    *ok = litryn_quantity_binary((litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = a},
                                 (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = b},
                                 subtract ? LITRYN_AUTHORED_OPERATOR_SUBTRACT
                                          : LITRYN_AUTHORED_OPERATOR_ADD,
                                 &outcome, &out) == LITRYN_OK &&
          outcome == LITRYN_QUANTITY_EVALUATED && out.kind == LITRYN_QUANTITY_LENGTH;
    return out.as.length;
}

/* Whether an element reading `classes`, and of the box and object classes only the names in
 * `only` (NULL-terminated; NULL for every one), reads the property `key` of class `kind`. */
static bool reads_property(unsigned classes, const char *const *only, litryn_property_class kind,
                           const char *key)
{
    if (!(classes & (1u << kind)))
    {
        return false;
    }
    if (!only || (kind != LITRYN_PROPERTY_BOX && kind != LITRYN_PROPERTY_OBJECT))
    {
        return true;
    }
    for (; *only; ++only)
    {
        if (!strcmp(*only, key))
        {
            return true;
        }
    }
    return false;
}

/* Whether an object reading its options `names` (`count` of them) reads `key` as an object. */
static bool object_reads(const char *const *names, size_t count, const char *key)
{
    for (size_t n = 0; n < count; ++n)
    {
        if (!strcmp(names[n], key) && litryn_publish_object_property(key))
        {
            return true;
        }
    }
    return false;
}

/* Whether a library's style `t` sets anything its element reads: an element reading `classes`
 * (`only` as for reads_property), or an object reading `names`. Its values hold no handle into
 * this source: it is read by what it sets, as its library read it (text and paragraph
 * properties, its composition, the paragraph box, litryn_publish_style_object's other object
 * properties). */
static bool library_applies(const collector *c, const litryn_publishing_style *t, unsigned classes,
                            const char *const *only, const char *const *names, size_t count)
{
    const litryn_library_style *l = t->library;
    const litryn_publishing_style_object *rows = c->model->style_objects.data;
    /* Its other object properties; its inset (a box property) and overprint (a text property)
     * are read with those classes. */
    const unsigned object =
        t->object ? rows[t->object - 1].set & ~((1u << LITRYN_PUBLISHING_OBJECT_INSET) |
                                                (1u << LITRYN_PUBLISHING_OBJECT_OVERPRINT))
                  : 0u;
    if (names)
    {
        for (size_t k = 0; k < l->typed_count; ++k)
        {
            if (l->typed[k].kind == LITRYN_PRESENTATION_OVERPRINT &&
                object_reads(names, count, "overprint"))
            {
                return true;
            }
        }
        for (unsigned k = 0; k < LITRYN_PUBLISHING_BOX_PROPERTIES; ++k)
        {
            if ((l->box_set & (1u << k)) &&
                object_reads(names, count, litryn_property_name(LITRYN_PROPERTY_BOX, k)))
            {
                return true;
            }
        }
        for (unsigned k = 0; k < LITRYN_PUBLISHING_OBJECT_PARTS; ++k)
        {
            if (((object >> k) & 1u) && object_reads(names, count, object_parts[k]))
            {
                return true;
            }
        }
        return false;
    }
    if ((l->typed_count && (classes & (1u << LITRYN_PROPERTY_TEXT))) ||
        (t->paragraph.specified && (classes & (1u << LITRYN_PROPERTY_PARAGRAPH))) ||
        (litryn_authored_handle_is_valid(l->composition) &&
         (classes & (1u << LITRYN_PROPERTY_COMPOSITION))))
    {
        return true;
    }
    for (unsigned k = 0; k < LITRYN_PUBLISHING_BOX_PROPERTIES; ++k)
    {
        if ((l->box_set & (1u << k)) &&
            reads_property(classes, only, LITRYN_PROPERTY_BOX,
                           litryn_property_name(LITRYN_PROPERTY_BOX, k)))
        {
            return true;
        }
    }
    for (unsigned k = 0; k < LITRYN_PUBLISHING_OBJECT_PARTS; ++k)
    {
        if (((object >> k) & 1u) &&
            reads_property(classes, only, LITRYN_PROPERTY_OBJECT, object_parts[k]))
        {
            return true;
        }
    }
    return false;
}

/* Room in the style reads (collector.style_marks) for every style declared so far: a byte for
 * each option of a document style's own call, and whether a use reaches it. */
litryn_result litryn_publish_style_mark_room(collector *c)
{
    const litryn_publishing_style *styles = c->model->styles.data;
    for (size_t i = c->style_offsets.length; i < c->model->styles.length; ++i)
    {
        size_t entries = 0;
        if (!styles[i].library && litryn_authored_handle_is_valid(styles[i].call))
        {
            litryn_authored_node_info call;
            TRY(node(c, styles[i].call, &call));
            entries = call.entry_count;
        }
        const size_t offset = c->style_marks.length;
        if (entries > SIZE_MAX - offset)
        {
            return LITRYN_ERROR_LIMIT;
        }
        TRY(litryn_vector_reserve(&c->style_marks, offset + entries));
        if (entries)
        {
            memset((unsigned char *)c->style_marks.data + offset, 0, entries);
        }
        c->style_marks.length = offset + entries;
        TRY(litryn_vector_append(&c->style_offsets, &offset, 1));
        const unsigned char unseen = 0;
        TRY(litryn_vector_append(&c->style_seen, &unseen, 1));
    }
    return LITRYN_OK;
}

/* What one use of the style `at` applies on its element (LANGUAGE §6): an element reading
 * `classes` (of the box and object classes only `only`), or, with `names` (`count` of them), an
 * object reading those options as an object (litryn_publish_object_property), through the style's
 * `base:` chain. *any says whether it applies anything at all, or sets nothing: a style of no
 * property (one whose last was just taken away) applies nothing anywhere, which is no property in
 * the wrong place. Each document style of the chain is seen, and each of its own options the
 * element reads is marked read (style_warnings). */
litryn_result litryn_publish_style_applies(collector *c, size_t at, unsigned classes,
                                           const char *const *only, const char *const *names,
                                           size_t count, bool *any)
{
    *any = false;
    bool sets = false;
    TRY(litryn_publish_style_mark_room(c));
    const litryn_publishing_style *styles = c->model->styles.data;
    for (size_t steps = 0; at < c->model->styles.length && steps < c->model->styles.length; ++steps)
    {
        const litryn_publishing_style *t = styles + at;
        ((unsigned char *)c->style_seen.data)[at] = 1;
        if (t->library)
        {
            sets = true;
            *any = *any || library_applies(c, t, classes, only, names, count);
        }
        else if (litryn_authored_handle_is_valid(t->call))
        {
            litryn_authored_node_info call;
            TRY(node(c, t->call, &call));
            /* A call with no entries owns no marks, and the store may still be empty (null). */
            unsigned char *marks = call.entry_count
                                       ? (unsigned char *)c->style_marks.data +
                                             ((const size_t *)c->style_offsets.data)[at]
                                       : NULL;
            for (size_t i = 0; i < call.entry_count; ++i)
            {
                litryn_authored_entry e;
                litryn_authored_node_info target;
                TRY(litryn_authored_result_entry(c->authored, t->call, i, &e));
                if (omitted(c, e.target))
                {
                    continue; /* Left out: as if not written. */
                }
                TRY(node(c, e.target, &target));
                if (e.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT ||
                    target.kind != LITRYN_AUTHORED_BINDING)
                {
                    continue;
                }
                const char *key = "";
                TRY(litryn_publish_option_key(c, e.target, &key));
                const litryn_property_class k =
                    litryn_property_class_of((const unsigned char *)key, strlen(key));
                if (k == LITRYN_PROPERTY_UNKNOWN)
                {
                    continue;
                }
                sets = true;
                if (names ? object_reads(names, count, key) : reads_property(classes, only, k, key))
                {
                    /* A wrap option is read where its object wraps (wrap_supplied). */
                    *any = true;
                    marks[i] = marks[i] || !litryn_publish_wrap_family(key);
                }
            }
        }
        at = t->base_id[0] ? find(&c->model->styles, t->base_id) : SIZE_MAX;
    }
    *any = *any || !sets;
    return LITRYN_OK;
}

/* The property classes each styled element reads (LANGUAGE §6 "Option classes"). */
#define TEXT_ONLY (1u << LITRYN_PROPERTY_TEXT)
#define ROW_CLASSES \
    (TEXT_ONLY | (1u << LITRYN_PROPERTY_PARAGRAPH) | (1u << LITRYN_PROPERTY_COMPOSITION) | \
     (1u << LITRYN_PROPERTY_BOX))
#define TABLE_CLASSES (ROW_CLASSES | (1u << LITRYN_PROPERTY_COUNTER))
#define BLOCK_CLASSES TABLE_CLASSES
#define FIGURE_CLASSES ((1u << LITRYN_PROPERTY_COUNTER) | (1u << LITRYN_PROPERTY_OBJECT))
/* Of the box and object classes, what a row, a table, a cell and a figure read. */
static const char *const row_box[] = {"fill", "stroke", NULL};
static const char *const table_box[] = {"fill", "stroke", "corner", NULL};
static const char *const cell_box[] = {"fill", "stroke", "corner", "inset", NULL};
static const char *const figure_object[] = {"wrap", "wrap-gap", "wrap-side", NULL};
/* Every class an object reads by name somewhere (litryn_publish_object_style holds each object's
 * names). */
#define OBJECT_CLASSES ((1u << LITRYN_PROPERTY_BOX) | (1u << LITRYN_PROPERTY_OBJECT))

static const struct
{
    const char *command;
    unsigned classes;
    bool subject;            /* Its subject is its style, as `\\format(name)`'s is. */
    const char *const *only; /* Of the box and object classes, these names alone; NULL: all. */
} styled_elements[] = {
    {"format", TEXT_ONLY, true, NULL},
    {"emph", TEXT_ONLY, false, NULL},
    {"strong", TEXT_ONLY, false, NULL},
    {"link", TEXT_ONLY, false, NULL},
    {"verb", TEXT_ONLY, false, NULL},
    {"block", BLOCK_CLASSES, true, NULL},
    {"heading", BLOCK_CLASSES, false, NULL},
    {"quote", BLOCK_CLASSES, false, NULL},
    {"title", BLOCK_CLASSES, false, NULL},
    {"author", BLOCK_CLASSES, false, NULL},
    {"list", BLOCK_CLASSES, false, NULL},
    {"item", BLOCK_CLASSES, false, NULL},
    {"caption", BLOCK_CLASSES, false, NULL},
    {"verbatim", BLOCK_CLASSES, false, NULL},
    {"footnote", BLOCK_CLASSES, false, NULL},
    {"endnote", BLOCK_CLASSES, false, NULL},
    {"equation", BLOCK_CLASSES, false, NULL},
    {"table", TABLE_CLASSES, false, table_box},
    {"row", ROW_CLASSES, false, row_box},
    {"cell", ROW_CLASSES, false, cell_box},
    {"figure", FIGURE_CLASSES, false, figure_object},
    {"frame", OBJECT_CLASSES, false, NULL},
    {"rectangle", OBJECT_CLASSES, false, NULL},
    {"ellipse", OBJECT_CLASSES, false, NULL},
    {"line", OBJECT_CLASSES, false, NULL},
    {"path", OBJECT_CLASSES, false, NULL},
    {"union", OBJECT_CLASSES, false, NULL},
    {"intersect", OBJECT_CLASSES, false, NULL},
    {"subtract", OBJECT_CLASSES, false, NULL},
    {"group", OBJECT_CLASSES, false, NULL},
    {"image", OBJECT_CLASSES, false, NULL},
};

/* A page's header and footer are options (LANGUAGE §7), named by `for:` alone, not elements. */
static bool margin_text_target(const char *command)
{
    return !strcmp(command, "header") || !strcmp(command, "footer");
}

/* The first object entry, `\\frame`'s: an object's own style is read where its options are
 * (litryn_publish_object_style). */
static size_t object_elements(void)
{
    size_t n = 0;
    while (strcmp(styled_elements[n].command, "frame"))
    {
        ++n;
    }
    return n;
}

#define OBJECT_ELEMENTS object_elements()

/* Options naming a style whose text properties apply (LANGUAGE §4, §8): a first line's, a
 * drop cap's and a note's reference mark's, on an element or in a style. */
static const char *const text_style_options[] = {"first-line-style", "drop-cap-style", "mark-style",
                                                 "label-style"};

/* The style a symbol `h` names, or SIZE_MAX (a name no style has is refused where it is read). */
static litryn_result style_named(collector *c, litryn_authored_handle h, size_t *at)
{
    *at = SIZE_MAX;
    litryn_authored_node_info symbol;
    TRY(node(c, h, &symbol));
    if (symbol.kind != LITRYN_AUTHORED_SYMBOL)
    {
        return LITRYN_OK;
    }
    const char *id = "";
    const litryn_publishing_report held = c->report;
    if (litryn_publish_qualified_symbol(c, h, &id) != LITRYN_OK)
    {
        c->report = held;
        return LITRYN_OK;
    }
    *at = find(&c->model->styles, id);
    return LITRYN_OK;
}

/* One use of a style in the document's own text (LANGUAGE §6, §12): an element naming a style
 * that applies nothing on it is an error at the style's name in the call (3280), and what it
 * applies is marked read. A `\\format`, a `\\link` and a `\\verb` take text properties alone; a
 * block element (`\\block`, heading, quote, list, item, caption, `\\verbatim`), a note and an
 * equation every class but an object's; a table (its `style`, and its `header-style` read as a
 * row's), a row and a cell text, paragraph, composition and the box properties each reads (a
 * row `fill` and `stroke`, a table `corner` too, a cell `inset` too), and a table its counter;
 * a figure its counter and its wrap; a first line's, a drop cap's and a note mark's style its text
 * properties. An object's style is read with its options (litryn_publish_object_style). */
static litryn_result style_use(collector *c, litryn_authored_handle value, unsigned classes,
                               const char *const *only)
{
    size_t at;
    TRY(style_named(c, value, &at));
    if (at == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    bool any = false;
    TRY(litryn_publish_style_applies(c, at, classes, only, NULL, 0, &any));
    if (!any)
    {
        litryn_authored_origin o;
        TRY(litryn_publish_whole(c, value, &o));
        return hinted(c, o, LITRYN_PUBLISHING_HINT_STYLE_APPLIES_NOTHING);
    }
    return LITRYN_OK;
}

static litryn_result in_text_style(collector *c, litryn_authored_handle option, bool image)
{
    static const char *const use_options[] = {"x",    "y",        "body",      "layer",
                                              "wrap", "wrap-gap", "wrap-side", "style"};
    litryn_authored_entry value;
    TRY(litryn_authored_result_entry(c->authored, option, 0, &value));
    size_t at = SIZE_MAX;
    if (value.kind == LITRYN_AUTHORED_ENTRY_VALUE)
    {
        TRY(style_named(c, value.target, &at));
    }
    if (at == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    bool any = false;
    TRY(litryn_publish_style_applies(c, at, 0, NULL, image ? image_options : use_options,
                                     image ? 13 : 8, &any));
    if (!any)
    {
        litryn_authored_origin o;
        TRY(litryn_publish_whole(c, value.target, &o));
        return hinted(c, o, LITRYN_PUBLISHING_HINT_STYLE_APPLIES_NOTHING);
    }
    return LITRYN_OK;
}

static litryn_result element_style_uses(collector *c)
{
    graph_node_walk walk = graph_nodes_begin(c);
    for (litryn_authored_handle h; graph_nodes_next(c, &walk, &h);)
    {
        if (omitted(c, h))
        {
            continue; /* Left out: as if not written. */
        }
        litryn_authored_node_info n;
        TRY(node(c, h, &n));
        if (n.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION || n.flags || n.issue_count)
        {
            continue;
        }
        const char *command = "";
        bool simple = false;
        TRY(litryn_publish_simple_name(c, h, &command, &simple));
        if (!simple)
        {
            continue;
        }
        size_t which = 0;
        while (which < OBJECT_ELEMENTS && strcmp(command, styled_elements[which].command))
        {
            ++which;
        }
        for (size_t k = 0; k < n.entry_count; ++k)
        {
            unsigned classes = which < OBJECT_ELEMENTS ? styled_elements[which].classes : 0;
            const char *const *only = which < OBJECT_ELEMENTS ? styled_elements[which].only : NULL;
            litryn_authored_entry e;
            litryn_authored_node_info argument;
            TRY(litryn_authored_result_entry(c->authored, h, k, &e));
            if (omitted(c, e.target))
            {
                continue; /* Left out: as if not written. */
            }
            TRY(node(c, e.target, &argument));
            if (e.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT || argument.entry_count != 1)
            {
                continue;
            }
            if (argument.kind == LITRYN_AUTHORED_BINDING)
            {
                const char *key = "";
                TRY(litryn_publish_option_key(c, e.target, &key));
                bool text = false;
                for (size_t t = 0; t < sizeof(text_style_options) / sizeof(*text_style_options);
                     ++t)
                {
                    text = text || !strcmp(key, text_style_options[t]);
                }
                /* A table's header rows' style is read as a row's. */
                const bool header = !strcmp(command, "table") && !strcmp(key, "header-style");
                if (text)
                {
                    classes = TEXT_ONLY;
                    only = NULL;
                }
                else if (header)
                {
                    classes = ROW_CLASSES;
                    only = row_box;
                }
                else if (!strcmp(key, "style") &&
                         !(h.index < c->object_read.length &&
                           ((const unsigned char *)c->object_read.data)[h.index]) &&
                         (!strcmp(command, "image") ||
                          litryn_publish_artwork_named(c->model, command) != SIZE_MAX))
                {
                    /* An image or an artwork's use written in text, placed by typography: its
                     * style applies what it reads of the object's options, and its wrap wraps
                     * nothing (LANGUAGE §6). */
                    TRY(in_text_style(c, e.target, !strcmp(command, "image")));
                    continue;
                }
                else if (strcmp(key, "style") || which == OBJECT_ELEMENTS)
                {
                    continue;
                }
            }
            else if (argument.kind != LITRYN_AUTHORED_POSITIONAL_ARGUMENT ||
                     which == OBJECT_ELEMENTS || !styled_elements[which].subject)
            {
                continue;
            }
            litryn_authored_entry value;
            TRY(litryn_authored_result_entry(c->authored, e.target, 0, &value));
            if (value.kind == LITRYN_AUTHORED_ENTRY_VALUE)
            {
                TRY(style_use(c, value.target, classes, only));
            }
        }
    }
    return LITRYN_OK;
}

/* A `for:` style of the document's own (LANGUAGE §6) is used by every element it names: one
 * applying nothing to them is an error at its `for:` (3280), and what it applies is marked read.
 * An object's `for:` style is held to the classes some object reads, a shape's `overprint`, the
 * text class's name, its own; a Lua command's (`for: \\note`) reads what its result does and is
 * not checked. */
static litryn_result for_style_uses(collector *c)
{
    for (size_t i = 0; i < c->model->styles.length; ++i)
    {
        const litryn_publishing_style *t =
            (const litryn_publishing_style *)c->model->styles.data + i;
        size_t which = 0;
        while (which < sizeof(styled_elements) / sizeof(*styled_elements) &&
               strcmp(t->for_command, styled_elements[which].command))
        {
            ++which;
        }
        const bool margin_text = margin_text_target(t->for_command);
        if (t->library || !litryn_authored_handle_is_valid(t->call) ||
            (which == sizeof(styled_elements) / sizeof(*styled_elements) && !margin_text))
        {
            continue;
        }
        static const char *const shape_overprint[] = {"overprint"};
        const litryn_authored_origin selector = t->for_origin;
        bool any = false, overprint = false;
        TRY(litryn_publish_style_applies(
            c, i, margin_text ? ROW_CLASSES : styled_elements[which].classes,
            margin_text ? NULL : styled_elements[which].only, NULL, 0, &any));
        if (!margin_text && which >= OBJECT_ELEMENTS)
        {
            TRY(litryn_publish_style_applies(c, i, 0, NULL, shape_overprint, 1, &overprint));
        }
        if (!any && !overprint)
        {
            return hinted(c, selector, LITRYN_PUBLISHING_HINT_STYLE_APPLIES_NOTHING);
        }
    }
    return LITRYN_OK;
}

/* A property of a document's style that no use of the style applies (LANGUAGE §6, §12
 * warnings: "a style property no use applies"): warning 4047, once, at the property as written.
 * Its uses are the elements naming it or a style built on it, an object's among them
 * (litryn_publish_object_style), and the elements a `for:` style names. A style no use reaches has
 * the unused style's warning instead, and a style a script may name (quoted, quoted_styles) or a
 * library's is not judged by this document's uses. */
static litryn_result unapplied_property(collector *c, size_t style, size_t k, bool *unapplied,
                                        litryn_authored_handle *binding)
{
    const litryn_publishing_style *t =
        (const litryn_publishing_style *)c->model->styles.data + style;
    *unapplied = false;
    litryn_authored_entry e;
    litryn_authored_node_info target;
    TRY(litryn_authored_result_entry(c->authored, t->call, k, &e));
    TRY(node(c, e.target, &target));
    const unsigned char *marks =
        (const unsigned char *)c->style_marks.data + ((const size_t *)c->style_offsets.data)[style];
    if (marks[k] || e.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT ||
        target.kind != LITRYN_AUTHORED_BINDING || omitted(c, e.target))
    {
        return LITRYN_OK; /* A property left out is its problem's alone. */
    }
    const char *key = "";
    TRY(litryn_publish_option_key(c, e.target, &key));
    *unapplied = litryn_property_class_of((const unsigned char *)key, strlen(key)) !=
                 LITRYN_PROPERTY_UNKNOWN;
    *binding = e.target;
    return LITRYN_OK;
}

static litryn_result style_warnings(collector *c)
{
    TRY(litryn_publish_style_mark_room(c));
    const litryn_publishing_style *styles = c->model->styles.data;
    litryn_vector quoted = {0};
    litryn_result s = LITRYN_OK;
    for (size_t i = 0; s == LITRYN_OK && i < c->model->styles.length; ++i)
    {
        const litryn_publishing_style *t = styles + i;
        if (t->library || !litryn_authored_handle_is_valid(t->call) ||
            !((const unsigned char *)c->style_seen.data)[i])
        {
            continue;
        }
        litryn_authored_node_info call;
        s = node(c, t->call, &call);
        for (size_t k = 0; s == LITRYN_OK && k < call.entry_count; ++k)
        {
            bool unapplied = false;
            litryn_authored_handle binding;
            s = unapplied_property(c, i, k, &unapplied, &binding);
            if (s != LITRYN_OK || !unapplied)
            {
                continue;
            }
            if (!quoted.data)
            {
                /* Read once, when some property is unapplied. */
                s = litryn_vector_init(&quoted, c->model->allocator, 1, 1);
                s = s == LITRYN_OK ? litryn_vector_reserve(&quoted, c->model->styles.length) : s;
                if (s == LITRYN_OK)
                {
                    memset(quoted.data, 0, c->model->styles.length);
                    quoted.length = c->model->styles.length;
                    s = quoted_styles(c, quoted.data);
                }
            }
            if (s == LITRYN_OK && !((const unsigned char *)quoted.data)[i])
            {
                litryn_authored_origin o = {0};
                s = litryn_publish_whole(c, binding, &o);
                s = s == LITRYN_OK
                        ? litryn_publish_warn(c, LITRYN_PUBLISHING_WARNING_STYLE_PROPERTY, o)
                        : s;
            }
        }
    }
    litryn_vector_destroy(&quoted);
    return s;
}

#undef TEXT_ONLY
#undef ROW_CLASSES
#undef TABLE_CLASSES
#undef BLOCK_CLASSES
#undef FIGURE_CLASSES
#undef OBJECT_CLASSES
#undef OBJECT_ELEMENTS

/* A page's output box in layout units: its paper out to its bleed or its slug by edge, whichever
 * is farther, as left, top, right and bottom; false when it is past what units hold. */
static bool output_box(const litryn_publishing_page *p, int64_t box[4])
{
    int64_t edge[4];
    for (size_t k = 0; k < 4; ++k)
    {
        int64_t bleed;
        int64_t slug;
        if (litryn_publish_signed_units(p->paper->bleed[k], &bleed) != LITRYN_OK ||
            litryn_publish_signed_units(p->paper->slug[k], &slug) != LITRYN_OK)
        {
            return false;
        }
        edge[k] = bleed > slug ? bleed : slug;
    }
    int64_t width;
    int64_t height;
    if (litryn_publish_signed_units(p->paper->width, &width) != LITRYN_OK ||
        litryn_publish_signed_units(p->paper->height, &height) != LITRYN_OK ||
        width > INT64_MAX - edge[1] || height > INT64_MAX - edge[2])
    {
        return false;
    }
    box[0] = -edge[3];
    box[1] = -edge[0];
    box[2] = width + edge[1];
    box[3] = height + edge[2];
    return true;
}

/* Whether two pages have the same paper, bleed and slug, as they are written. */
static bool same_output_box(const litryn_publishing_page *a, const litryn_publishing_page *b)
{
    bool same = litryn_quantity_length_same(a->paper->width, b->paper->width) &&
                litryn_quantity_length_same(a->paper->height, b->paper->height);
    for (size_t i = 0; same && i < sizeof(a->paper->bleed) / sizeof(*a->paper->bleed); ++i)
    {
        same = litryn_quantity_length_same(a->paper->bleed[i], b->paper->bleed[i]) &&
               litryn_quantity_length_same(a->paper->slug[i], b->paper->slug[i]);
    }
    return same;
}

/* Whether node `at`, its coordinates' parent mapped to the page by `map`, may stand on the page's
 * output box: a leaf's box through every map meets it, and a group, a use or a decoration when
 * something it holds does. What has no exact box here (an `area:`, a shaped frame, a box not yet
 * measured, an empty group) counts as on it, so no warning guesses. */
static litryn_result may_stand_on(collector *c, size_t at, const litryn_affine *map,
                                  const int64_t page[4], bool *on)
{
    const litryn_publishing *m = c->model;
    const litryn_publishing_node *nodes = m->nodes.data;
    const litryn_publishing_node *n = nodes + at;
    *on = true;
    TRY(litryn_flow_charge(&c->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
    if (n->kind == LITRYN_PUBLISHING_NODE_GROUP)
    {
        bool any = n->end == at + 1;
        for (size_t k = at + 1; k < n->end && !any; k = nodes[k].end)
        {
            TRY(may_stand_on(c, k, map, page, &any));
        }
        *on = any;
        return LITRYN_OK;
    }
    if (n->kind == LITRYN_PUBLISHING_NODE_INSTANCE)
    {
        if (n->object == SIZE_MAX)
        {
            return LITRYN_OK;
        }
        const litryn_publishing_placement *use =
            (const litryn_publishing_placement *)m->placements.data + n->object;
        litryn_affine inner;
        if (use->artwork == SIZE_MAX ||
            litryn_affine_multiply(map, &n->content, &inner) != LITRYN_OK)
        {
            return LITRYN_OK;
        }
        const litryn_publishing_owner *artwork =
            (const litryn_publishing_owner *)m->owners.data + use->artwork;
        bool any = artwork->first == artwork->end;
        for (size_t k = artwork->first; k < artwork->end && !any; k = nodes[k].end)
        {
            TRY(may_stand_on(c, k, &inner, page, &any));
        }
        *on = any;
        return LITRYN_OK;
    }
    litryn_quantity_length at_xy[2];
    litryn_quantity_length size[2];
    int64_t reach = 0;
    int64_t box[4] = {INT64_MAX, INT64_MAX, INT64_MIN, INT64_MIN};
    exact_box extent = {0};
    if (n->kind == LITRYN_PUBLISHING_NODE_FRAME)
    {
        const litryn_publishing_frame *f =
            (const litryn_publishing_frame *)m->frames.data + n->object;
        if (f->area || f->shaped || (f->grow && !f->grow_measured))
        {
            return LITRYN_OK;
        }
        memcpy(at_xy, f->lengths + LITRYN_PUBLISHING_X, sizeof(at_xy));
        memcpy(size, f->lengths + LITRYN_PUBLISHING_WIDTH, sizeof(size));
    }
    else if (n->kind == LITRYN_PUBLISHING_NODE_TEXT)
    {
        const litryn_publishing_furniture *f =
            (const litryn_publishing_furniture *)m->furniture.data + n->object;
        if (f->area || f->outline.shaped)
        {
            return LITRYN_OK;
        }
        memcpy(at_xy, f->lengths, sizeof(at_xy));
        memcpy(size, f->lengths + 2, sizeof(size));
    }
    else
    {
        if (n->kind == LITRYN_PUBLISHING_NODE_GRAPHIC)
        {
            const litryn_publishing_graphic *g =
                (const litryn_publishing_graphic *)m->graphics.data + n->object;
            if (g->area || ((g->paints & LITRYN_PUBLISHING_STROKED) &&
                            !litryn_publish_stroke_reach(m, g, &reach)))
            {
                return LITRYN_OK;
            }
        }
        TRY(litryn_publish_leaf_extent(c, nodes, at, &extent));
        if (!extent.any)
        {
            return LITRYN_OK;
        }
    }
    for (size_t q = 0; q < 4; ++q)
    {
        int64_t v[2];
        for (size_t axis = 0; axis < 2; ++axis)
        {
            const bool far = q >> axis & 1u;
            int64_t extra = 0;
            if (extent.any)
            {
                const litryn_quantity edge = far ? extent.hi[axis] : extent.lo[axis];
                if (litryn_publish_signed_units(edge.as.length, &v[axis]) != LITRYN_OK)
                {
                    return LITRYN_OK;
                }
                extra = far ? reach : -reach;
            }
            else if (litryn_publish_signed_units(at_xy[axis], &v[axis]) != LITRYN_OK ||
                     (far && litryn_publish_signed_units(size[axis], &extra) != LITRYN_OK))
            {
                return LITRYN_OK;
            }
            if (extra > 0 ? v[axis] > INT64_MAX - extra : v[axis] < INT64_MIN - extra)
            {
                return LITRYN_OK;
            }
            v[axis] += extra;
        }
        litryn_affine whole;
        int64_t x;
        int64_t y;
        if (litryn_affine_multiply(map, &n->world, &whole) != LITRYN_OK ||
            litryn_affine_apply(&whole, v[0], v[1], &x, &y) != LITRYN_OK)
        {
            return LITRYN_OK;
        }
        box[0] = x < box[0] ? x : box[0];
        box[1] = y < box[1] ? y : box[1];
        box[2] = x > box[2] ? x : box[2];
        box[3] = y > box[3] ? y : box[3];
    }
    *on = box[0] <= page[2] && box[2] >= page[0] && box[1] <= page[3] && box[3] >= page[1];
    return LITRYN_OK;
}

/* What stands wholly off a page it is on (4005), once at each object: a page's own top-level
 * objects, and each of a decoration artwork's, which another paper can leave below or beside the
 * page. Nothing on a non-printing layer, which may hold notes beside the page, and nothing of a
 * spread's own, which may stand on its other page. `read` holds, for each node, the last page it
 * was read on, plus one: a page of the same output box says the same. */
static litryn_result off_page_warnings(collector *c)
{
    const litryn_publishing *m = c->model;
    const litryn_publishing_layer *rows = m->layers.data;
    const litryn_publishing_page *pages = m->pages.data;
    const litryn_publishing_node *nodes = m->nodes.data;
    if (!m->layers.length || !m->nodes.length)
    {
        return LITRYN_OK;
    }
    litryn_vector read;
    TRY(litryn_vector_init(&read, m->allocator, sizeof(size_t), _Alignof(size_t)));
    litryn_result s = litryn_vector_reserve(&read, m->nodes.length);
    if (s == LITRYN_OK)
    {
        memset(read.data, 0, m->nodes.length * sizeof(size_t));
        read.length = m->nodes.length;
    }
    const litryn_affine identity = litryn_affine_identity();
    for (size_t at = 0; s == LITRYN_OK && at < m->pages.length; ++at)
    {
        const litryn_publishing_page *page = pages + at;
        for (size_t i = 0; s == LITRYN_OK && i < page->layer_count; ++i)
        {
            const litryn_publishing_layer *row = rows + page->first_layer + i;
            if (row->non_printing || row->depth || row->node >= m->nodes.length)
            {
                continue;
            }
            size_t *last = (size_t *)read.data + row->node;
            if (*last && *last - 1 != at && same_output_box(pages + *last - 1, page))
            {
                continue;
            }
            *last = at + 1;
            int64_t box[4];
            if (!output_box(page, box))
            {
                continue;
            }
            const litryn_publishing_node *n = nodes + row->node;
            const litryn_publishing_placement *use =
                n->kind == LITRYN_PUBLISHING_NODE_INSTANCE && n->object != SIZE_MAX
                    ? (const litryn_publishing_placement *)m->placements.data + n->object
                    : NULL;
            if (use && use->spread)
            {
                continue;
            }
            bool on = true;
            if (!use || use->use)
            {
                s = may_stand_on(c, row->node, &identity, box, &on);
                s = s == LITRYN_OK && !on
                        ? litryn_publish_warn(c, LITRYN_PUBLISHING_WARNING_OFF_PAGE, n->whole)
                        : s;
                continue;
            }
            if (use->artwork == SIZE_MAX)
            {
                continue;
            }
            const litryn_publishing_owner *artwork =
                (const litryn_publishing_owner *)m->owners.data + use->artwork;
            for (size_t k = artwork->first; s == LITRYN_OK && k < artwork->end; k = nodes[k].end)
            {
                if (row->part != LITRYN_PUBLISHING_LAYER_DEFAULT &&
                    layer_of(m, nodes[k].layer) != row->part)
                {
                    continue;
                }
                s = may_stand_on(c, k, &identity, box, &on);
                s = s == LITRYN_OK && !on
                        ? litryn_publish_warn(c, LITRYN_PUBLISHING_WARNING_OFF_PAGE, nodes[k].whole)
                        : s;
            }
        }
    }
    litryn_vector_destroy(&read);
    return s;
}

/* Whether the object written at `origin` is warned of as standing wholly off its page. */
static bool warned_off_page(const litryn_publishing *m, litryn_authored_origin origin)
{
    const litryn_publishing_warning *w = m->warnings.data;
    for (size_t i = 0; i < m->warnings.length; ++i)
    {
        if (w[i].kind == LITRYN_PUBLISHING_WARNING_OFF_PAGE && w[i].origin.start == origin.start)
        {
            return true;
        }
    }
    return false;
}

litryn_result litryn_publish_collect_warnings(collector *c)
{
    litryn_publishing *m = c->model;
    TRY(off_page_warnings(c));
    const litryn_publishing_graphic *g = m->graphics.data;
    for (size_t i = 0; i < m->graphics.length; ++i)
    {
        /* Its fill and its stroke both given, and both none: a shape given only `stroke: none`
         * is drawn unpainted on purpose, as one that only wraps text is. */
        const bool fill =
            g[i].color_value.length || (g[i].styled_options & LITRYN_PUBLISHING_STYLED_FILL);
        const bool stroke =
            g[i].stroke_value.length || (g[i].styled_options & LITRYN_PUBLISHING_STYLED_STROKE);
        if (g[i].kind != LITRYN_PUBLISHING_LINE && fill && stroke &&
            !(g[i].paints & (LITRYN_PUBLISHING_FILLED | LITRYN_PUBLISHING_STROKED)) &&
            parts_of(m, &g[i]).gradients->fill.count == 0)
        {
            TRY(litryn_publish_warn(c, LITRYN_PUBLISHING_WARNING_SHAPE_PAINT, g[i].whole));
        }
    }
    const litryn_publishing_frame *f = m->frames.data;
    const litryn_publishing_page *pages = m->pages.data;
    const litryn_publishing_node *nodes = m->nodes.data;
    const litryn_publishing_story *stories = m->stories.data;
    for (size_t i = 0; i < m->frames.length; ++i)
    {
        if (f[i].instance || f[i].generated || f[i].node >= m->nodes.length)
        {
            continue;
        }
        const size_t story = litryn_publish_cfind(c, &m->stories, f[i].story_id);
        litryn_authored_node_info body = {.child_count = 1};
        if (story != SIZE_MAX && litryn_authored_handle_is_valid(stories[story].body))
        {
            TRY(node(c, stories[story].body, &body));
        }
        if (!body.child_count)
        {
            TRY(litryn_publish_warn(c, LITRYN_PUBLISHING_WARNING_EMPTY_FRAME, f[i].own_origin));
        }
        if (f[i].page >= m->pages.length || nodes[f[i].node].depth || f[i].area ||
            (f[i].grow && !f[i].grow_measured) || warned_off_page(m, f[i].own_origin))
        {
            continue; /* A provisional box is not where its frame stands. */
        }
        const litryn_publishing_page *p = &pages[f[i].page];
        /* The page's output reaches its bleed or its slug by edge, whichever is farther. */
        litryn_quantity_length reach[4];
        for (size_t k = 0; k < 4; ++k)
        {
            reach[k] = litryn_publish_length_before(p->paper->bleed[k], p->paper->slug[k])
                           ? p->paper->slug[k]
                           : p->paper->bleed[k];
        }
        bool ok = true, sum = true;
        const litryn_quantity_length zero = {{0, 1, false}, {0, 1, false}};
        const litryn_quantity_length left = litryn_publish_length_sum(zero, reach[3], true, &ok);
        const litryn_quantity_length top = litryn_publish_length_sum(zero, reach[0], true, &sum);
        ok = ok && sum;
        const litryn_quantity_length right =
            litryn_publish_length_sum(p->paper->width, reach[1], false, &sum);
        ok = ok && sum;
        const litryn_quantity_length bottom =
            litryn_publish_length_sum(p->paper->height, reach[2], false, &sum);
        ok = ok && sum;
        const litryn_quantity_length end = litryn_publish_length_sum(
            f[i].lengths[LITRYN_PUBLISHING_X], f[i].lengths[LITRYN_PUBLISHING_WIDTH], false, &sum);
        ok = ok && sum;
        const litryn_quantity_length foot = litryn_publish_length_sum(
            f[i].lengths[LITRYN_PUBLISHING_Y], f[i].lengths[LITRYN_PUBLISHING_HEIGHT], false, &sum);
        ok = ok && sum;
        if (ok && (litryn_publish_length_before(f[i].lengths[LITRYN_PUBLISHING_X], left) ||
                   litryn_publish_length_before(f[i].lengths[LITRYN_PUBLISHING_Y], top) ||
                   litryn_publish_length_before(right, end) ||
                   litryn_publish_length_before(bottom, foot)))
        {
            TRY(litryn_publish_warn(c,
                                    f[i].grow ? LITRYN_PUBLISHING_WARNING_FRAME_GROWN
                                              : LITRYN_PUBLISHING_WARNING_FRAME_BLEED,
                                    f[i].own_origin));
        }
    }
    if (m->styles.length)
    {
        TRY(for_style_uses(c));
        TRY(element_style_uses(c));
        TRY(style_warnings(c));
    }
    /* A style is used where its name is written (a symbol: `\\block(name)`, `style:`, `base:`,
     * `numbering:`) or by `for:`; text a script builds may name one too, which this cannot see. */
    litryn_publishing_style *styles = m->styles.data;
    /* Share the symbol walk with the warning. A warning can tolerate an unseen use. Deletion
     * needs positive evidence of the name's own symbol, every other symbol inspected and no
     * dynamic names, library or unexamined file. Count even an unrelated homonym. */
    bool complete = litryn_authored_result_source_count(c->authored) == 1 && !m->uses.length &&
                    (!m->commands || !litryn_command_manifest_count(m->commands));
    size_t unnamed = 0;
    for (size_t i = 0; i < m->styles.length; ++i)
    {
        unnamed += !styles[i].for_command[0] && !styles[i].library;
    }
    if (!unnamed)
    {
        litryn_publish_sort_warnings(m);
        return LITRYN_OK;
    }
    litryn_vector used;
    TRY(litryn_vector_init(&used, m->allocator, 1, 1));
    litryn_result s = litryn_vector_reserve(&used, m->styles.length);
    if (s != LITRYN_OK)
    {
        litryn_vector_destroy(&used);
        return s;
    }
    memset(used.data, 0, m->styles.length);
    used.length = m->styles.length;
    litryn_spelling spelled;
    litryn_spelling_init(&spelled, m->allocator);
    graph_node_walk walk = graph_nodes_begin(c);
    for (litryn_authored_handle h; s == LITRYN_OK && graph_nodes_next(c, &walk, &h);)
    {
        if (omitted(c, h))
        {
            complete = false;
            continue; /* Left out: as if not written. */
        }
        litryn_authored_node_info n;
        s = node(c, h, &n);
        if (s == LITRYN_OK && (n.flags || n.issue_count || n.kind == LITRYN_AUTHORED_LUA))
        {
            complete = false;
        }
        if (s != LITRYN_OK || n.kind != LITRYN_AUTHORED_SYMBOL || n.flags)
        {
            continue;
        }
        litryn_authored_origin o;
        s = litryn_publish_whole(c, h, &o);
        if (s != LITRYN_OK || !o.length)
        {
            complete = false;
            continue;
        }
        char *at_bytes = NULL;
        litryn_spelling_cut(&spelled, 0);
        s = litryn_spelling_extend(&spelled, o.length, &at_bytes);
        if (s == LITRYN_OK)
        {
            s = litryn_authored_result_copy_origin(c->authored, &o, m->id, m->source, at_bytes);
        }
        const size_t at =
            s == LITRYN_OK ? litryn_publish_cfind(c, &m->styles, spelled.bytes) : SIZE_MAX;
        if (at != SIZE_MAX && complete)
        {
            const litryn_authored_origin name = styles[at].name_origin;
            if (o.source_entry == name.source_entry && o.start == name.start &&
                o.length == name.length)
            {
                styles[at].references_known = true;
            }
            else
            {
                ++styles[at].name_references;
            }
        }
        if (at != SIZE_MAX &&
            (o.source_entry != styles[at].declaration.source_entry ||
             o.start < styles[at].declaration.start ||
             o.start >= styles[at].declaration.start + styles[at].declaration.length))
        {
            ((unsigned char *)used.data)[at] = 1;
        }
    }
    litryn_spelling_destroy(&spelled);
    bool unread = false;
    for (size_t i = 0; s == LITRYN_OK && i < m->styles.length; ++i)
    {
        if (!complete || styles[i].library || styles[i].for_command[0])
        {
            styles[i].references_known = false;
            styles[i].name_references = 0;
        }
        unread |= !((unsigned char *)used.data)[i] && !styles[i].for_command[0] &&
                  !styles[i].library && i != m->document_style;
    }
    if (s == LITRYN_OK && unread)
    {
        s = quoted_styles(c, used.data);
    }
    for (size_t i = 0; s == LITRYN_OK && i < m->styles.length; ++i)
    {
        if (!((unsigned char *)used.data)[i] && !styles[i].for_command[0] && !styles[i].library &&
            i != m->document_style)
        {
            s = litryn_publish_warn(c, LITRYN_PUBLISHING_WARNING_UNUSED_STYLE,
                                    styles[i].declaration);
        }
    }
    litryn_vector_destroy(&used);
    litryn_publish_sort_warnings(m);
    return s;
}
