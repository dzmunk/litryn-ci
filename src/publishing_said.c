/* What the graph's walks of every node read of one (PUBLISHING "The graph's text chunks"): its
 * name, the names its options give, its own paragraph properties and whether it is in error or a
 * picture. It is read once, with the text it stands in, and hangs on nothing the graph declares;
 * the walks ask what is declared by those names. */
#include "command_names.h"
#include "litryn/vector.h"
#include "publishing_internal.h"
#include <string.h>

litryn_result litryn_publish_said_init(said_list *list, litryn_allocator allocator)
{
    TRY(litryn_vector_init(&list->nodes, allocator, sizeof(said_node), _Alignof(said_node)));
    TRY(litryn_vector_init(&list->styles, allocator, sizeof(said_style), _Alignof(said_style)));
    TRY(litryn_vector_init(&list->own, allocator, sizeof(said_paragraph),
                           _Alignof(said_paragraph)));
    return litryn_vector_init(&list->bytes, allocator, 1, 1);
}

void litryn_publish_said_clear(said_list *list)
{
    list->nodes.length = list->styles.length = list->own.length = list->bytes.length = 0;
}

void litryn_publish_said_destroy(said_list *list)
{
    litryn_vector_destroy(&list->nodes);
    litryn_vector_destroy(&list->styles);
    litryn_vector_destroy(&list->own);
    litryn_vector_destroy(&list->bytes);
}

said_values litryn_publish_said_of(const said_list *list)
{
    return (said_values){.nodes = list->nodes.data,
                         .styles = list->styles.data,
                         .own = list->own.data,
                         .bytes = list->bytes.data,
                         .count = list->nodes.length,
                         .style_count = list->styles.length,
                         .own_count = list->own.length,
                         .length = list->bytes.length};
}

/* The bytes of `origin` after the list's own. */
static litryn_result bytes_add(collector *c, litryn_authored_origin origin, said_list *to)
{
    const size_t at = to->bytes.length;
    if (origin.length > SIZE_MAX - at)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    TRY(litryn_vector_reserve(&to->bytes, at + origin.length));
    TRY(origin.length
            ? litryn_authored_result_copy_origin(c->authored, &origin, c->model->id,
                                                 c->model->source, (char *)to->bytes.data + at)
            : LITRYN_OK);
    to->bytes.length = at + origin.length;
    return LITRYN_OK;
}

/* The name of `h`, its `*parts` joined by dots, and its place in the bytes; none where a part is
 * not written. */
static litryn_result name_add(collector *c, litryn_authored_handle h, said_list *to, size_t *parts,
                              litryn_u32 *out)
{
    litryn_authored_name name;
    const size_t at = to->bytes.length;
    *out = LITRYN_PUBLISH_UNSAID;
    TRY(litryn_authored_result_name(c->authored, h, &name));
    TRY(litryn_authored_result_name_segment_count(c->authored, name, parts));
    bool written = *parts != 0;
    for (size_t i = 0; written && i < *parts; ++i)
    {
        litryn_authored_origin part;
        TRY(litryn_authored_result_name_segment(c->authored, name, i, &part));
        TRY(i ? litryn_vector_append(&to->bytes, ".", 1) : LITRYN_OK);
        TRY(bytes_add(c, part, to));
        written = part.length != 0;
    }
    TRY(litryn_vector_append(&to->bytes, "", 1));
    if (!written || at >= LITRYN_PUBLISH_UNSAID)
    {
        to->bytes.length = at;
        return written ? LITRYN_ERROR_OVERFLOW : LITRYN_OK;
    }
    *out = (litryn_u32)at;
    return LITRYN_OK;
}

/* Whether `h` is a value nothing declared has a say in. */
static litryn_result literal(collector *c, litryn_authored_handle h, bool *out)
{
    litryn_authored_node_info n;
    TRY(node(c, h, &n));
    *out = n.kind == LITRYN_AUTHORED_NUMBER_LITERAL || n.kind == LITRYN_AUTHORED_BOOLEAN_LITERAL ||
           n.kind == LITRYN_AUTHORED_SENTINEL_LITERAL;
    return LITRYN_OK;
}

/* Reads the own paragraph properties among the options of `h`, an element of form `core`, where it
 * has any: told whatever is declared, where each is a number, a word of truth or the name of a
 * style, and read from the node by the walk that needs them where not. */
static litryn_result paragraph_add(collector *c, litryn_authored_handle h,
                                   const litryn_authored_node_info *n,
                                   litryn_authored_core_form core, said_list *to, said_node *row)
{
    said_paragraph own = {.drop_cap_style = LITRYN_PUBLISH_UNSAID,
                          .first_line_style = LITRYN_PUBLISH_UNSAID};
    const size_t bytes = to->bytes.length;
    bool told = true;
    for (size_t i = 0; i < n->entry_count; ++i)
    {
        litryn_authored_entry e;
        bool is = false;
        TRY(litryn_authored_result_entry(c->authored, h, i, &e));
        TRY(e.kind == LITRYN_AUTHORED_ENTRY_ARGUMENT && litryn_authored_handle_is_valid(e.target)
                ? litryn_publish_element_option(c, core, e.target, &is)
                : LITRYN_OK);
        if (!is)
        {
            continue;
        }
        row->says |= SAID_PARAGRAPH;
        litryn_authored_node_info option;
        litryn_authored_entry value = {0};
        litryn_authored_origin written;
        TRY(node(c, e.target, &option));
        TRY(option.entry_count == 1 ? litryn_authored_result_entry(c->authored, e.target, 0, &value)
                                    : LITRYN_OK);
        char key[LITRYN_PROPERTY_NAME_ROOM];
        size_t parts;
        TRY(litryn_publish_property_named(c, e.target, key));
        told = told && option.entry_count == 1 && !option.flags && !option.issue_count &&
               value.kind == LITRYN_AUTHORED_ENTRY_VALUE &&
               litryn_property_class_of((const unsigned char *)key, strlen(key)) !=
                   LITRYN_PROPERTY_BOX; /* Paint, a row of the graph's. */
        if (!told)
        {
            continue;
        }
        litryn_u32 *style = !strcmp(key, "drop-cap-style")     ? &own.drop_cap_style
                            : !strcmp(key, "first-line-style") ? &own.first_line_style
                                                               : NULL;
        litryn_authored_node_info named = {0};
        TRY(style ? node(c, value.target, &named) : literal(c, value.target, &told));
        TRY(style && named.kind == LITRYN_AUTHORED_SYMBOL
                ? name_add(c, value.target, to, &parts, style)
                : LITRYN_OK);
        told = told && (!style || *style != LITRYN_PUBLISH_UNSAID);
        /* What it says is as its bytes are. */
        TRY(litryn_publish_whole(c, e.target, &written));
        TRY(bytes_add(c, written, to));
        TRY(litryn_vector_append(&to->bytes, "", 1));
    }
    told = told && (row->says & SAID_PARAGRAPH) != 0;
    if (told)
    {
        /* What its reader keeps, a name or a refusal, is the walk's to keep. */
        const litryn_publishing_report held = c->report;
        const litryn_held_names names = c->model->names;
        const size_t names_read = c->names_read;
        const size_t first_name = c->first_name;
        element_paragraph read;
        litryn_held_names_init(&c->model->names, c->model->allocator);
        const litryn_result r = litryn_publish_element_paragraph_read(c, h, &read);
        litryn_held_names_destroy(&c->model->names);
        c->model->names = names;
        told = r == LITRYN_OK && c->report.outcome == held.outcome;
        c->report = held;
        c->names_read = names_read;
        c->first_name = first_name;
        TRY(r == LITRYN_ERROR_INVALID_ARGUMENT ? LITRYN_OK : r);
        own.paragraph = read.paragraph;
        own.paragraph.drop_cap_style = own.paragraph.first_line_style = NULL;
        own.at = bytes;
        own.length = to->bytes.length - bytes;
    }
    if (!told)
    {
        to->bytes.length = bytes;
        return LITRYN_OK;
    }
    TRY(litryn_vector_append(&to->own, &own, 1));
    row->own = (litryn_u32)to->own.length;
    return LITRYN_OK;
}

/* The options of `h`, a call of `command`, that are a name alone, and which style's properties each
 * asks for. */
static litryn_result styles_add(collector *c, litryn_authored_handle h,
                                const litryn_authored_node_info *n, const char *command,
                                said_list *to, said_node *row)
{
    for (size_t i = 0; i < n->entry_count; ++i)
    {
        litryn_authored_entry e;
        litryn_authored_entry value;
        litryn_authored_node_info option;
        litryn_authored_node_info named;
        size_t parts;
        TRY(litryn_authored_result_entry(c->authored, h, i, &e));
        if (e.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT || !litryn_authored_handle_is_valid(e.target))
        {
            continue;
        }
        TRY(itself(c, e.target, &option));
        const bool binding = option.kind == LITRYN_AUTHORED_BINDING;
        if (option.entry_count != 1 ||
            (!binding && option.kind != LITRYN_AUTHORED_POSITIONAL_ARGUMENT))
        {
            continue;
        }
        TRY(litryn_authored_result_entry(c->authored, e.target, 0, &value));
        TRY(value.kind == LITRYN_AUTHORED_ENTRY_VALUE ? itself(c, value.target, &named)
                                                      : LITRYN_OK);
        if (value.kind != LITRYN_AUTHORED_ENTRY_VALUE || named.kind != LITRYN_AUTHORED_SYMBOL)
        {
            continue;
        }
        said_style s = {.option = e.target, .value = value.target};
        const size_t bytes = to->bytes.length;
        litryn_u32 key = LITRYN_PUBLISH_UNSAID;
        TRY(binding ? name_add(c, e.target, to, &parts, &key) : LITRYN_OK);
        s.reader = (unsigned char)litryn_publish_style_reader(
            command, !binding ? NULL
                     : key == LITRYN_PUBLISH_UNSAID || parts != 1
                         ? ""
                         : (const char *)to->bytes.data + key);
        to->bytes.length = bytes;
        TRY(name_add(c, value.target, to, &parts, &s.name));
        TRY(s.name == LITRYN_PUBLISH_UNSAID ? LITRYN_OK : litryn_vector_append(&to->styles, &s, 1));
    }
    row->style_count = (litryn_u32)(to->styles.length - row->styles);
    return LITRYN_OK;
}

litryn_result litryn_publish_say(collector *c, litryn_authored_handle h,
                                 const litryn_authored_node_info *n, litryn_authored_core_form core,
                                 said_list *to)
{
    const bool faulty =
        (n->flags & ~LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES) != 0 || n->issue_count != 0;
    if (to->styles.length > UINT32_MAX || to->own.length >= UINT32_MAX)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    said_node row = {.node = h,
                     .name = LITRYN_PUBLISH_UNSAID,
                     .styles = (litryn_u32)to->styles.length,
                     .kind = (unsigned char)n->kind,
                     .says = faulty ? SAID_FAULTY : 0};
    size_t parts = 0;
    if (n->kind == LITRYN_AUTHORED_RECORD)
    {
        bool spot = false;
        TRY(litryn_spot_written(c->model->source, c->model->id, c->authored, h, &spot));
        row.says |= spot ? SAID_SPOT : 0;
    }
    else if (n->kind == LITRYN_AUTHORED_SYMBOL && !n->flags)
    {
        TRY(name_add(c, h, to, &parts, &row.name));
        row.says |= parts != 1 ? SAID_PARTS : 0;
    }
    else if (n->kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        litryn_authored_construct_info call;
        TRY(litryn_authored_result_construct(c->authored, h, &call));
        const size_t bytes = to->bytes.length;
        const litryn_built_in_command *built = NULL;
        TRY(call.has_name ? name_add(c, h, to, &parts, &row.name) : LITRYN_OK);
        const bool one = row.name != LITRYN_PUBLISH_UNSAID && parts == 1;
        if (one)
        {
            const unsigned char *name = (const unsigned char *)to->bytes.data + row.name;
            built = litryn_command_find(name, strlen((const char *)name));
        }
        if (core != LITRYN_AUTHORED_CORE_NONE)
        {
            row.name = LITRYN_PUBLISH_UNSAID;
            to->bytes.length = bytes;
        }
        TRY(one ? styles_add(c, h, n, built ? built->name : "", to, &row) : LITRYN_OK);
        row.says |=
            core == LITRYN_AUTHORED_CORE_FIGURE_VISUAL || core == LITRYN_AUTHORED_CORE_ANCHORED
                ? SAID_PICTURE
                : 0;
        row.says |= core == LITRYN_AUTHORED_CORE_BREAK ? SAID_PARAGRAPH : 0; /* Its side. */
        TRY(core == LITRYN_AUTHORED_CORE_BREAK ? LITRYN_OK
                                               : paragraph_add(c, h, n, core, to, &row));
    }
    return litryn_vector_append(&to->nodes, &row, 1);
}

/* Whether names `a` and `b` of two lists are alike, or neither is one. */
static bool name_equal(const said_values *of, litryn_u32 a, const said_values *with, litryn_u32 b)
{
    return a == LITRYN_PUBLISH_UNSAID || b == LITRYN_PUBLISH_UNSAID
               ? a == b
               : !strcmp(of->bytes + a, with->bytes + b);
}

bool litryn_publish_said_equal(const said_values *of, size_t i, const said_values *with, size_t k)
{
    const said_node *a = of->nodes + i;
    const said_node *b = with->nodes + k;
    bool same = litryn_authored_handle_equal(a->node, b->node) && a->kind == b->kind &&
                a->says == b->says && a->style_count == b->style_count && !a->own == !b->own &&
                name_equal(of, a->name, with, b->name);
    for (size_t s = 0; same && s < a->style_count; ++s)
    {
        const said_style *x = of->styles + a->styles + s;
        const said_style *y = with->styles + b->styles + s;
        same = litryn_authored_handle_equal(x->option, y->option) &&
               litryn_authored_handle_equal(x->value, y->value) && x->reader == y->reader &&
               name_equal(of, x->name, with, y->name);
    }
    if (same && a->own)
    {
        const said_paragraph *x = of->own + (a->own - 1);
        const said_paragraph *y = with->own + (b->own - 1);
        same = x->length == y->length && !memcmp(of->bytes + x->at, with->bytes + y->at, x->length);
    }
    return same;
}

/* Whether the graph `c` reads declares a value or a style called `name`. */
static bool declares(collector *c, const char *name)
{
    return litryn_held_names_find(&c->model->names, name) &&
           (litryn_publish_cfind(c, &c->model->values, name) != SIZE_MAX ||
            litryn_publish_cfind(c, &c->model->styles, name) != SIZE_MAX);
}

litryn_result litryn_publish_said_gives(collector *c, const said_values *of, size_t i, bool *out)
{
    const said_node *n = of->nodes + i;
    const char *name = said_name(of, n->name);
    *out = (n->says & ~SAID_PARTS) != 0 || n->kind == LITRYN_AUTHORED_LUA ||
           n->kind == LITRYN_AUTHORED_MISSING;
    if (!*out && n->kind == LITRYN_AUTHORED_SYMBOL)
    {
        *out = (n->says & SAID_PARTS) || (name && declares(c, name));
    }
    else if (!*out && name)
    {
        /* A command's or an artwork's; one of a library has more parts, or stands in it. */
        litryn_command_manifest_entry entry;
        TRY(litryn_publish_visual_entry(c, name, &entry, out));
        *out = *out || c->model->uses.length ||
               litryn_publish_artwork_named(c->model, name) != SIZE_MAX;
    }
    for (size_t s = 0; !*out && s < n->style_count; ++s)
    {
        const said_style *style = of->styles + n->styles + s;
        const char *used = said_name(of, style->name);
        *out = !used || strchr(used, '.') || declares(c, used);
    }
    return LITRYN_OK;
}
