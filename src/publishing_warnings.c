/* Diagnostics and style reads of the assembled publishing graph. */
#include "library.h"
#include "litryn/vector.h"
#include "presentation_value.h"
#include "publishing_internal.h"
#include <stdlib.h>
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
        litryn_authored_result_copy_origin(c->authored, &o, m->id, m->source, bytes);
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
    size_t walk = 0;
    for (said_ref ref; said_next(c, &walk, &ref);)
    {
        const said_node *said = ref.of->nodes + ref.at;
        const litryn_authored_handle h = said->node;
        const char *name = said_name(ref.of, said->name);
        litryn_authored_node_info n;
        if (said->kind != LITRYN_AUTHORED_LUA &&
            (said->kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION || !name ||
             (strcmp(name, "command") && strcmp(name, "lua"))))
        {
            continue;
        }
        TRY(itself(c, h, &n));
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

/* The class of its own that says a style is read for what inherits from it: the document's. */
#define INHERITING (1u << (LITRYN_PROPERTY_OBJECT + 1))

/* That its `align` places the element, a table, a figure or an equation, and none of its text. */
#define PLACED (INHERITING << 1)

/* Whether an element reading `classes`, and of the box and object classes only the names in
 * `only` (NULL-terminated; NULL for every one), reads the property `key` of class `kind`. A name
 * in `only` is read whatever its class. */
static bool reads_property(unsigned classes, const char *const *only, litryn_property_class kind,
                           const char *key)
{
    if (classes & INHERITING)
    {
        return litryn_publishing_property_inherits(key);
    }
    for (const char *const *name = only; name && *name; ++name)
    {
        if (!strcmp(*name, key))
        {
            return true;
        }
    }
    return (classes & (1u << kind)) &&
           (!only || (kind != LITRYN_PROPERTY_BOX && kind != LITRYN_PROPERTY_OBJECT));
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
        ((t->paragraph.specified & (1u << LITRYN_PUBLISHING_INDENT_NEXT)) &&
         reads_property(classes, only, LITRYN_PROPERTY_PARAGRAPH, "indent-next")) ||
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

static void style_fact_mark(collector *c, const style_fact *f)
{
    if (f->entry == STYLE_BEYOND_TEXT)
    {
        ((litryn_publishing_style *)c->model->styles.data)[f->style].beyond_text = true;
    }
    else if (f->entry == STYLE_SEEN)
    {
        ((unsigned char *)c->style_seen.data)[f->style] = 1;
    }
    else
    {
        ((unsigned char *)c->style_marks.data +
         ((const size_t *)c->style_offsets.data)[f->style])[f->entry] = 1;
    }
}

litryn_result litryn_publish_style_fact(collector *c, size_t at, size_t entry)
{
    const style_fact fact = {.style = at, .entry = entry};
    style_fact_mark(c, &fact);
    const style_fact *facts = c->model->style_facts.data;
    const size_t count = c->model->style_facts.length;
    /* What is no declaration's is read with every graph. */
    return !c->asked || (count && facts[count - 1].style == at && facts[count - 1].entry == entry)
               ? LITRYN_OK
               : litryn_vector_append(&c->model->style_facts, &fact, 1);
}

void litryn_publish_style_facts(collector *c, size_t from)
{
    for (size_t i = from; i < c->model->style_facts.length; ++i)
    {
        style_fact_mark(c, (const style_fact *)c->model->style_facts.data + i);
    }
}

/* Whether the `align` of the binding `at` justifies lines, which says no element's place. */
static litryn_result justified(collector *c, litryn_authored_handle at, bool *out)
{
    static const char word[] = "justify";
    litryn_authored_entry value;
    TRY(litryn_authored_result_entry(c->authored, at, 0, &value));
    litryn_authored_node_info info = {0};
    TRY(value.kind == LITRYN_AUTHORED_ENTRY_VALUE ? node(c, value.target, &info) : LITRYN_OK);
    const char *said = "";
    if (info.kind == LITRYN_AUTHORED_SYMBOL)
    {
        TRY(litryn_publish_symbol(c, value.target, &said));
    }
    const size_t length = strlen(said);
    *out = length >= sizeof(word) - 1 && !strcmp(said + length - (sizeof(word) - 1), word);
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
        TRY(litryn_publish_style_fact(c, at, STYLE_SEEN));
        if (t->library)
        {
            sets = true;
            *any = *any || library_applies(c, t, classes, only, names, count);
        }
        else if (litryn_authored_handle_is_valid(t->call))
        {
            litryn_authored_node_info call;
            TRY(node(c, t->call, &call));
            for (size_t i = 0; i < call.entry_count; ++i)
            {
                litryn_authored_entry e;
                litryn_authored_node_info target;
                TRY(litryn_authored_result_entry(c->authored, t->call, i, &e));
                if (omitted(c, e.target))
                {
                    continue; /* Left out: as if not written. */
                }
                TRY(itself(c, e.target, &target));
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
                bool unplaced = false;
                TRY((classes & PLACED) && !strcmp(key, "align") ? justified(c, e.target, &unplaced)
                                                                : LITRYN_OK);
                if (unplaced)
                {
                    continue; /* A place for no element, and its text's from elsewhere. */
                }
                if (names ? object_reads(names, count, key) : reads_property(classes, only, k, key))
                {
                    /* A wrap option is read where its object wraps (wrap_supplied). */
                    *any = true;
                    TRY(litryn_publish_wrap_family(key) ? LITRYN_OK
                                                        : litryn_publish_style_fact(c, at, i));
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
#define BLOCK_CLASSES (ROW_CLASSES | (1u << LITRYN_PROPERTY_COUNTER))
#define PLACED_CLASSES (BLOCK_CLASSES | PLACED)
#define FIGURE_CLASSES ((1u << LITRYN_PROPERTY_COUNTER) | (1u << LITRYN_PROPERTY_OBJECT) | PLACED)
/* Of the box and object classes, what a row, a table, a cell and a figure read; a figure, of the
 * paragraph class, its `indent-next`, and of the composition class, its `align`. */
static const char *const row_box[] = {"fill", "stroke", NULL};
static const char *const table_box[] = {"fill", "stroke", "corner", NULL};
static const char *const cell_box[] = {"fill", "stroke", "corner", "inset", NULL};
static const char *const figure_own[] = {"wrap",        "wrap-gap", "wrap-side",
                                         "indent-next", "align",    NULL};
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
    {"equation", PLACED_CLASSES, false, NULL},
    {"table", PLACED_CLASSES, false, table_box},
    {"row", ROW_CLASSES, false, row_box},
    {"cell", ROW_CLASSES, false, cell_box},
    {"figure", FIGURE_CLASSES, false, figure_own},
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

/* Options naming a style whose text properties apply (LANGUAGE §4, §8): a first line's, a
 * drop cap's and a note's reference mark's, on an element or in a style. */
static const char *const text_style_options[] = {"first-line-style", "drop-cap-style", "mark-style",
                                                 "label-style"};

/* What of a style an option that names one reads: a text style's own part, a block's for a line's
 * label, which is text of its own (LANGUAGE "Labels on lines"), a table's header rows', an image's
 * or an artwork's use's in text, and from READ_ELEMENT on that of each element of
 * styled_elements. */
enum
{
    READ_NOTHING = 0,
    READ_TEXT,
    READ_LABEL,
    READ_HEADER,
    READ_IMAGE,
    READ_USE,
    READ_ELEMENT
};

unsigned litryn_publish_style_reader(const char *command, const char *key)
{
    const size_t objects = object_elements();
    size_t which = 0;
    while (which < objects && strcmp(command, styled_elements[which].command))
    {
        ++which;
    }
    if (!key)
    {
        return which < objects && styled_elements[which].subject ? READ_ELEMENT + (unsigned)which
                                                                 : READ_NOTHING;
    }
    for (size_t t = 0; t < sizeof(text_style_options) / sizeof(*text_style_options); ++t)
    {
        if (!strcmp(key, text_style_options[t]))
        {
            const bool label = !strcmp(key, "label-style") &&
                               (!strcmp(command, "line") || !strcmp(command, "style"));
            return label ? READ_LABEL : READ_TEXT;
        }
    }
    if (!strcmp(command, "table") && !strcmp(key, "header-style"))
    {
        return READ_HEADER; /* As a row's. */
    }
    return strcmp(key, "style")        ? READ_NOTHING
           : which < objects           ? READ_ELEMENT + (unsigned)which
           : !strcmp(command, "image") ? READ_IMAGE
                                       : READ_USE;
}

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

/* The same by the name an option said; in a library's artwork it may be one of the library's. */
static litryn_result style_said(collector *c, const said_values *of, const said_style *use,
                                size_t *at)
{
    if (c->libraries)
    {
        return style_named(c, use->value, at);
    }
    *at = litryn_publish_cfind(c, &c->model->styles, said_name(of, use->name));
    return LITRYN_OK;
}

/* One use of a style in the document's own text (LANGUAGE §6, §12): an element naming a style
 * that applies nothing on it is an error at the style's name in the call (3280), and what it
 * applies is marked read. A `\\format`, a `\\link` and a `\\verb` take text properties alone; a
 * block element (`\\block`, heading, quote, list, item, caption, `\\verbatim`), a note and an
 * equation every class but an object's; a table (its `style`, and its `header-style` read as a
 * row's), a row and a cell text, paragraph, composition and the box properties each reads (a
 * row `fill` and `stroke`, a table `corner` too, a cell `inset` too), and a table its counter;
 * a figure its counter, its wrap, its `align` and its `indent-next`; a first line's, a drop cap's
 * and a note mark's style its text properties. An object's style is read with its options
 * (litryn_publish_object_style). */
static litryn_result style_use(collector *c, const said_values *of, const said_style *use,
                               litryn_u64 *applied)
{
    const unsigned reader = use->reader;
    const size_t which = reader >= READ_ELEMENT ? reader - READ_ELEMENT : 0;
    const unsigned classes = reader == READ_TEXT     ? TEXT_ONLY
                             : reader == READ_LABEL  ? BLOCK_CLASSES
                             : reader == READ_HEADER ? ROW_CLASSES
                                                     : styled_elements[which].classes;
    const char *const *only = reader == READ_TEXT || reader == READ_LABEL ? NULL
                              : reader == READ_HEADER ? row_box
                                                      : styled_elements[which].only;
    size_t at;
    TRY(style_said(c, of, use, &at));
    if (at == SIZE_MAX || (applied[at] >> reader & 1u))
    {
        return LITRYN_OK; /* None, or its marks are made. */
    }
    bool any = false;
    TRY(litryn_publish_style_applies(c, at, classes, only, NULL, 0, &any));
    if (!any)
    {
        litryn_authored_origin o;
        TRY(litryn_publish_whole(c, use->value, &o));
        return hinted(c, o, LITRYN_PUBLISHING_HINT_STYLE_APPLIES_NOTHING);
    }
    applied[at] |= (litryn_u64)1 << reader;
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

/* An option left out may be so for what the style it names, and those that one is built on, do not
 * give: what stands there then follows them without being made from them. */
static litryn_result left_out_use(collector *c, litryn_authored_handle option)
{
    litryn_authored_node_info n;
    TRY(itself(c, option, &n));
    size_t at = SIZE_MAX;
    if (n.entry_count == 1)
    {
        litryn_authored_entry value;
        TRY(litryn_authored_result_entry(c->authored, option, 0, &value));
        TRY(value.kind == LITRYN_AUTHORED_ENTRY_VALUE ? style_named(c, value.target, &at)
                                                      : LITRYN_OK);
    }
    litryn_publishing_style *styles = c->model->styles.data;
    for (size_t steps = 0; at < c->model->styles.length && steps < c->model->styles.length; ++steps)
    {
        styles[at].beyond_text = true;
        at = styles[at].base_id[0] ? find(&c->model->styles, styles[at].base_id) : SIZE_MAX;
    }
    return LITRYN_OK;
}

static int by_node(const void *a, const void *b)
{
    const litryn_u32 x = ((const litryn_authored_handle *)a)->index;
    const litryn_u32 y = ((const litryn_authored_handle *)b)->index;
    return (x > y) - (x < y);
}

/* The styles the options of one call name. */
static litryn_result node_style_uses(collector *c, const said_ref *ref, litryn_u32 document,
                                     litryn_u64 *applied)
{
    const said_node *said = ref->of->nodes + ref->at;
    litryn_authored_node_info n = {0};
    if (omitted(c, said->node))
    {
        return LITRYN_OK; /* Left out: as if not written. */
    }
    TRY(document & (LITRYN_AUTHORED_NODE_HAS_ISSUES | LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES)
            ? itself(c, said->node, &n)
            : LITRYN_OK);
    if (n.flags || n.issue_count)
    {
        return LITRYN_OK;
    }
    for (size_t k = 0; k < said->style_count; ++k)
    {
        const said_style *use = ref->of->styles + said->styles + k;
        if (omitted(c, use->option))
        {
            TRY(left_out_use(c, use->option)); /* As if not written. */
        }
        else if (use->reader == READ_IMAGE || use->reader == READ_USE)
        {
            /* An image or an artwork's use written in text, placed by typography: its style
             * applies what it reads of the object's options, and its wrap wraps nothing (LANGUAGE
             * §6). */
            const char *name = said_name(ref->of, said->name);
            const bool read =
                c->objects.length && bsearch(&said->node, c->objects.data, c->objects.length,
                                             sizeof(said->node), by_node) != NULL;
            const bool placed =
                !read && (use->reader == READ_IMAGE ||
                          (name && litryn_publish_artwork_named(c->model, name) != SIZE_MAX));
            TRY(placed ? litryn_publish_past(
                             c, in_text_style(c, use->option, use->reader == READ_IMAGE))
                       : LITRYN_OK);
        }
        else if (use->reader != READ_NOTHING)
        {
            TRY(litryn_publish_past(c, style_use(c, ref->of, use, applied)));
        }
    }
    return LITRYN_OK;
}

/* The uses of styles by the elements of the document's own text, and by the document, whose
 * `style:` gives it what inherits (LANGUAGE "The document style"): what it does not take is warned
 * of alone (style_warnings). */
static litryn_result element_style_uses(collector *c)
{
    if (litryn_authored_handle_is_valid(c->document_base))
    {
        size_t at;
        bool any = false;
        TRY(style_named(c, c->document_base, &at));
        if (at != SIZE_MAX)
        {
            TRY(litryn_publish_style_applies(c, at, INHERITING, NULL, NULL, 0, &any));
        }
    }
    litryn_vector_destroy(&c->objects);
    TRY(litryn_publish_sorted(&c->model->object_read, by_node, &c->objects));
    _Static_assert(READ_ELEMENT + sizeof(styled_elements) / sizeof(*styled_elements) <= 64,
                   "a bit for each reader");
    litryn_authored_handle root;
    litryn_authored_node_info document;
    TRY(litryn_authored_result_root_content(c->authored, &root));
    TRY(itself(c, root, &document));
    litryn_vector applied; /* Per style, a bit for each reader its marks are made for. */
    TRY(litryn_vector_init(&applied, c->model->allocator, sizeof(litryn_u64),
                           _Alignof(litryn_u64)));
    litryn_result r = litryn_vector_reserve(&applied, c->model->styles.length);
    if (r == LITRYN_OK && c->model->styles.length)
    {
        memset(applied.data, 0, c->model->styles.length * sizeof(litryn_u64));
    }
    size_t walk = 0;
    for (said_ref ref; r == LITRYN_OK && said_next(c, &walk, &ref);)
    {
        r = ref.of->nodes[ref.at].style_count
                ? node_style_uses(c, &ref, document.flags, applied.data)
                : LITRYN_OK;
    }
    litryn_vector_destroy(&applied);
    return r;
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
        if (!margin_text && which >= object_elements())
        {
            TRY(litryn_publish_style_applies(c, i, 0, NULL, shape_overprint, 1, &overprint));
        }
        if (!any && !overprint)
        {
            TRY(litryn_publish_past(
                c, hinted(c, selector, LITRYN_PUBLISHING_HINT_STYLE_APPLIES_NOTHING)));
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
    TRY(itself(c, e.target, &target));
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

#undef PLACED
#undef INHERITING
#undef TEXT_ONLY
#undef ROW_CLASSES
#undef BLOCK_CLASSES
#undef FIGURE_CLASSES
#undef OBJECT_CLASSES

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
    TRY(litryn_publish_off_page_warnings(c));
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
    const litryn_publishing_node *nodes = m->nodes.data;
    const litryn_publishing_story *stories = m->stories.data;
    for (size_t i = 0; i < m->frames.length; ++i)
    {
        if (f[i].instance || f[i].generated || f[i].node >= m->nodes.length)
        {
            continue;
        }
        const size_t story = f[i].story;
        litryn_authored_node_info body = {.child_count = 1};
        if (story != SIZE_MAX && litryn_authored_handle_is_valid(stories[story].body))
        {
            TRY(itself(c, stories[story].body, &body));
        }
        if (!body.child_count && !nodes[f[i].node].label)
        {
            TRY(litryn_publish_warn(c, LITRYN_PUBLISHING_WARNING_EMPTY_FRAME, f[i].own_origin));
        }
        if (f[i].own_page >= m->page_count || nodes[f[i].node].depth || f[i].area ||
            litryn_publishing_fit_provisional(&f[i].fit) || warned_off_page(m, f[i].own_origin))
        {
            continue; /* A provisional box is not where its frame stands. */
        }
        const litryn_publishing_page *p = litryn_publishing_page_definition_at(m, f[i].own_page);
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
                                    f[i].fit.grow || f[i].fit.wide
                                        ? LITRYN_PUBLISHING_WARNING_FRAME_GROWN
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
    size_t walk = 0;
    for (said_ref ref; s == LITRYN_OK && said_next(c, &walk, &ref);)
    {
        const said_node *said = ref.of->nodes + ref.at;
        const char *name = said_name(ref.of, said->name);
        if (omitted(c, said->node))
        {
            complete = false;
            continue; /* Left out: as if not written. */
        }
        complete = complete && !(said->says & SAID_FAULTY) && said->kind != LITRYN_AUTHORED_LUA;
        if (said->kind != LITRYN_AUTHORED_SYMBOL)
        {
            continue;
        }
        complete = complete && name;
        const size_t at = name ? litryn_publish_cfind(c, &m->styles, name) : SIZE_MAX;
        /* No text is a style's: what is in one names it. */
        bool within = false;
        bool own = false;
        if (at != SIZE_MAX && ref.of == &c->builds->said_outside)
        {
            litryn_authored_origin o;
            s = litryn_publish_whole(c, said->node, &o);
            const litryn_authored_origin declared = styles[at].declaration;
            const litryn_authored_origin id = styles[at].name_origin;
            within = o.source_entry == declared.source_entry && o.start >= declared.start &&
                     o.start < declared.start + declared.length;
            own = o.source_entry == id.source_entry && o.start == id.start && o.length == id.length;
        }
        if (at != SIZE_MAX && complete)
        {
            styles[at].references_known = styles[at].references_known || own;
            styles[at].name_references += !own;
        }
        if (at != SIZE_MAX && !within)
        {
            ((unsigned char *)used.data)[at] = 1;
        }
    }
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
