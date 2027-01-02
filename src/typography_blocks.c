/* Blocks collected from the text: headings, colours, breaks and no-break runs, quotes, lists and
 * items, literal commands and equations. */
#include "document_config.h"
#include "listing_indent.h"
#include "presentation_value.h"
#include "typography_internal.h"
#include <string.h>

/* \\heading(id, level: 1..6, numbering:, start:){inline}, the id its subject. Level, id and
 * numbering are semantics; appearance is the heading-N paragraph style or the
 * native role defaults, never a local property. */
litryn_result litryn_typography_collect_heading(builder *b, litryn_authored_handle node, shape *out)
{
    const litryn_authored_node_info info = out->info;
    char spelling[16] = {0};
    bool fits = false;
    TRY(litryn_typography_name(b, node, spelling, sizeof(spelling), &fits));
    if (!fits || strcmp(spelling, "heading") != 0)
    {
        return structure_error(b, node);
    }
    out->style = out->paragraph = true;
    out->own_classes = OWN_ALL;
    out->takes_indent_next = true;
    bool seen[7] = {false};
    size_t arguments = 0;
    litryn_authored_handle label = litryn_authored_handle_null();
    for (size_t i = 0; i < info.entry_count; ++i)
    {
        litryn_authored_entry entry;
        TRY(litryn_authored_result_entry(b->request->authored, node, i, &entry));
        if (left_out(b, entry.target))
        {
            continue; /* Left out by the graph: as if not written. */
        }
        if (entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
        {
            if (out->body_entry != LITRYN_TYPOGRAPHY_NONE)
            {
                return structure_error(b, node);
            }
            out->body_entry = i;
            out->body = entry.target;
            continue;
        }
        litryn_authored_node_info argument;
        TRY(litryn_authored_result_node(b->request->authored, entry.target, &argument));
        /* The id is the subject: `\\heading(method, level: 2){…}`. */
        const bool positional = entry.kind == LITRYN_AUTHORED_ENTRY_ARGUMENT &&
                                argument.kind == LITRYN_AUTHORED_POSITIONAL_ARGUMENT &&
                                arguments == 0;
        ++arguments;
        if ((entry.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT ||
             argument.kind != LITRYN_AUTHORED_BINDING) &&
            !positional)
        {
            return structure_error(b, entry.target);
        }
        if (own_issue(argument) || argument.entry_count != 1)
        {
            return structure_error(b, entry.target);
        }
        char key[32] = {0};
        bool key_fits = false;
        if (!positional)
        {
            TRY(litryn_typography_name(b, entry.target, key, sizeof(key), &key_fits));
        }
        const size_t field = positional                    ? 1
                             : !key_fits                   ? 7
                             : !strcmp(key, "level")       ? 0
                             : !strcmp(key, "numbering")   ? 2
                             : !strcmp(key, "style")       ? 3
                             : !strcmp(key, "contents")    ? 4
                             : !strcmp(key, "start")       ? 5
                             : !strcmp(key, "label-style") ? 6
                                                           : 7;
        if (field == 7 && key_fits && litryn_typography_own_property(out, node, key))
        {
            continue; /* A property written on the heading (litryn_typography_collect_for_id reads
                         it). */
        }
        if (field == 7)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, entry.target,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        if (seen[field])
        {
            return refuse(b, LITRYN_TYPOGRAPHY_AMBIGUOUS_CONTRIBUTION, entry.target,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        seen[field] = true;
        litryn_authored_entry value;
        TRY(litryn_authored_result_entry(b->request->authored, entry.target, 0, &value));
        litryn_authored_node_info v;
        TRY(litryn_authored_result_node(b->request->authored, value.target, &v));
        if (field == 2 || field == 5)
        {
            if (value.kind != LITRYN_AUTHORED_ENTRY_VALUE || own_issue(v))
            {
                return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, value.target,
                              LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
            }
            TRY(litryn_typography_counter_value(b, value.target, field == 5));
            if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
            {
                return LITRYN_OK;
            }
            continue;
        }
        const litryn_authored_kind expected = field == 0   ? LITRYN_AUTHORED_NUMBER_LITERAL
                                              : field == 4 ? LITRYN_AUTHORED_BOOLEAN_LITERAL
                                                           : LITRYN_AUTHORED_SYMBOL;
        if (value.kind != LITRYN_AUTHORED_ENTRY_VALUE || v.kind != expected || own_issue(v))
        {
            return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, value.target,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        if (field == 0)
        {
            litryn_quantity_evaluation q;
            TRY(litryn_typography_evaluate_named(b, value.target, &q));
            if (q.outcome != LITRYN_QUANTITY_EVALUATED || q.value.kind != LITRYN_QUANTITY_SCALAR ||
                q.value.as.scalar.negative || q.value.as.scalar.denominator != 1 ||
                q.value.as.scalar.numerator < 1 || q.value.as.scalar.numerator > 6)
            {
                return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, value.target,
                              LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
            }
            out->heading_level = (unsigned)q.value.as.scalar.numerator;
        }
        if (field == 3)
        {
            out->own_style = value.target;
        }
        if (field == 6)
        {
            label = value.target;
        }
    }
    if (!out->heading_level)
    {
        out->heading_level = 1; /* LANGUAGE §3: the level defaults to 1. */
    }
    if (out->body_entry == LITRYN_TYPOGRAPHY_NONE)
    {
        return structure_error(b, node);
    }
    litryn_authored_node_info body;
    TRY(litryn_authored_result_node(b->request->authored, out->body, &body));
    if (body.kind != LITRYN_AUTHORED_CONTENT || body.entry_count != 0 ||
        body.reference_count != 0 || own_issue(body))
    {
        return structure_error(b, out->body);
    }
    /* One inline paragraph: a blank-line separator splits it and refuses. */
    for (size_t i = 0; i < body.child_count; ++i)
    {
        litryn_authored_handle child;
        litryn_authored_node_info child_info;
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
        TRY(litryn_authored_result_child(b->request->authored, out->body, i, &child));
        if (left_out(b, child))
        {
            continue; /* Left out by the graph: as if not written. */
        }
        TRY(litryn_authored_result_node(b->request->authored, child, &child_info));
        if (child_info.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR ||
            (child_info.kind == LITRYN_AUTHORED_PARAGRAPH && body.child_count != 1))
        {
            return structure_error(b, child);
        }
    }
    if (b->request->publishing)
    {
        const litryn_semantic_entry *entry = litryn_semantic_find_node(index_of(b), node);
        out->reads = entry ? LITRYN_TYPOGRAPHY_READS_NUMBER : LITRYN_TYPOGRAPHY_READS_NONE;
        TRY(entry ? litryn_typography_label_text(b, out, entry, " ", "") : LITRYN_OK);
        if (out->label_length)
        {
            TRY(litryn_typography_label_style(b, node, out->own_style, label,
                                              (counted_kind){"heading", out->heading_level, ""},
                                              out));
            if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
            {
                return LITRYN_OK;
            }
        }
        else if (litryn_authored_handle_is_valid(label))
        {
            const char *unused;
            TRY(litryn_typography_style_reference(b, label,
                                                  &unused)); /* A style's name, numbered or not. */
        }
    }
    return litryn_typography_heading_styles(b, node, out);
}

/* \\color(value){…}: the short form of \\format(color: value) (LANGUAGE §2), one property and no
 * other options. */
litryn_result litryn_typography_collect_color(builder *b, litryn_authored_handle node, shape *out)
{
    const litryn_authored_node_info info = out->info;
    out->style = true;
    litryn_authored_handle subject = litryn_authored_handle_null();
    litryn_authored_handle argument = litryn_authored_handle_null();
    bool parts = false;
    for (size_t i = 0; i < info.entry_count; ++i)
    {
        litryn_authored_entry entry;
        TRY(litryn_authored_result_entry(b->request->authored, node, i, &entry));
        if (left_out(b, entry.target))
        {
            continue; /* Left out by the graph: as if not written. */
        }
        if (entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
        {
            if (out->body_entry != LITRYN_TYPOGRAPHY_NONE)
            {
                return structure_error(b, node);
            }
            out->body_entry = i;
            out->body = entry.target;
            continue;
        }
        litryn_authored_node_info a;
        TRY(litryn_authored_result_node(b->request->authored, entry.target, &a));
        /* Its colour, or that colour's parts written as its options (LANGUAGE §8). */
        static const char *const colour_parts[] = {"r", "g", "b", "c",    "m",    "y",
                                                   "k", "l", "a", "gray", "spot", "fallback"};
        bool part = false;
        if (entry.kind == LITRYN_AUTHORED_ENTRY_ARGUMENT && a.kind == LITRYN_AUTHORED_BINDING &&
            a.entry_count == 1 && !own_issue(a))
        {
            char key[16] = {0};
            bool fits = false;
            TRY(litryn_typography_name(b, entry.target, key, sizeof(key), &fits));
            for (size_t k = 0; fits && !part && k < sizeof(colour_parts) / sizeof(*colour_parts);
                 ++k)
            {
                part = !strcmp(key, colour_parts[k]);
            }
        }
        if (part && !litryn_authored_handle_is_valid(subject))
        {
            parts = true;
            argument = litryn_authored_handle_is_valid(argument) ? argument : entry.target;
            continue;
        }
        if (entry.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT ||
            a.kind != LITRYN_AUTHORED_POSITIONAL_ARGUMENT || parts ||
            litryn_authored_handle_is_valid(subject) || a.entry_count != 1 || own_issue(a))
        {
            /* Another option, or a second value: it takes only its one property. */
            return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, entry.target,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        litryn_authored_entry value;
        TRY(litryn_authored_result_entry(b->request->authored, entry.target, 0, &value));
        subject = value.target;
        argument = entry.target;
    }
    if (parts)
    {
        subject = node; /* The call is the colour its parts write (color_value.c). */
    }
    if (out->body_entry == LITRYN_TYPOGRAPHY_NONE || !litryn_authored_handle_is_valid(subject))
    {
        return structure_error(b, node);
    }
    litryn_authored_node_info body;
    TRY(litryn_authored_result_node(b->request->authored, out->body, &body));
    if (body.kind != LITRYN_AUTHORED_CONTENT || body.entry_count != 0 ||
        body.reference_count != 0 || own_issue(body))
    {
        return structure_error(b, out->body);
    }
    /* Resolved as a written `color:` value is, with this call as its supplier. */
    return litryn_typography_append_candidate(
        b, LITRYN_TYPOGRAPHY_TEXT_COLOR, LITRYN_TYPOGRAPHY_STYLE_CONTRIBUTION, argument, subject);
}

/* \\nobreak{…} (LANGUAGE §8): its text stays on one line, and `\\nobreak{10 mm}` is how a
 * non-breaking space is written. It takes no options; its spaces still stretch. */
litryn_result litryn_typography_collect_nobreak(builder *b, litryn_authored_handle node, shape *out)
{
    static const char *const keys[] = {NULL};
    litryn_authored_handle values[1];
    TRY(litryn_typography_native_options(b, node, out, keys, values, true));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    if (out->body_entry == LITRYN_TYPOGRAPHY_NONE)
    {
        return structure_error(b, node);
    }
    litryn_authored_node_info body;
    TRY(litryn_authored_result_node(b->request->authored, out->body, &body));
    if (body.kind != LITRYN_AUTHORED_CONTENT || body.entry_count != 0 ||
        body.reference_count != 0 || own_issue(body))
    {
        return structure_error(b, out->body);
    }
    out->style = true;
    out->nobreak = true;
    return LITRYN_OK;
}

/* \\break(kind) (LANGUAGE "\\break"): bodiless, its one subject the place the next paragraph
 * starts, written alone or as `kind:`; page when left out. */
litryn_result litryn_typography_collect_break(builder *b, litryn_authored_handle node, shape *out)
{
    static const char *const kinds[] = {"column", "frame", "page", "left", "right"};
    const litryn_authored_node_info info = out->info;
    litryn_authored_handle subject = litryn_authored_handle_null();
    for (size_t i = 0; i < info.entry_count; ++i)
    {
        litryn_authored_entry entry;
        TRY(litryn_authored_result_entry(b->request->authored, node, i, &entry));
        if (left_out(b, entry.target))
        {
            continue; /* Left out by the graph: as if not written. */
        }
        litryn_authored_node_info a;
        TRY(litryn_authored_result_node(b->request->authored, entry.target, &a));
        bool named = false;
        if (entry.kind == LITRYN_AUTHORED_ENTRY_ARGUMENT && a.kind == LITRYN_AUTHORED_BINDING &&
            a.entry_count == 1 && !own_issue(a))
        {
            char key[8] = {0};
            bool fits = false;
            TRY(litryn_typography_name(b, entry.target, key, sizeof(key), &fits));
            named = fits && !strcmp(key, "kind");
        }
        if (entry.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT ||
            (a.kind != LITRYN_AUTHORED_POSITIONAL_ARGUMENT && !named) ||
            litryn_authored_handle_is_valid(subject) || a.entry_count != 1 || own_issue(a))
        {
            /* A body, another option or a second kind: it takes its one kind alone. */
            return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, entry.target,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        litryn_authored_entry value;
        TRY(litryn_authored_result_entry(b->request->authored, entry.target, 0, &value));
        subject = value.target;
    }
    if (!litryn_authored_handle_is_valid(subject))
    {
        out->break_kind = 3; /* `\\break` alone: a page break. */
        out->leaf = true;
        return LITRYN_OK;
    }
    const char *kind = "";
    TRY(litryn_typography_value_symbol(b, subject, &kind));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    for (size_t k = 0; k < sizeof(kinds) / sizeof(*kinds); ++k)
    {
        if (!strcmp(kind, kinds[k]))
        {
            out->break_kind = (unsigned char)(k + 1);
            out->leaf = true;
            return LITRYN_OK;
        }
    }
    return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, subject,
                  LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
}

/* \\quote{…} (LANGUAGE §4): a block quotation, a paragraph scope whose paragraphs take its
 * `for: \\quote` styles and own `style:`. Like a list item it nests block scopes and indents by
 * a step, 0.25in unless a style sets `start-indent`; in PDF it is a BlockQuote. */
litryn_result litryn_typography_collect_quote(builder *b, litryn_authored_handle node, shape *out)
{
    static const char *const keys[] = {"style", NULL};
    litryn_authored_handle values[1];
    out->own_classes = OWN_ALL;
    out->takes_indent_next = true;
    TRY(litryn_typography_native_options(b, node, out, keys, values, true));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    out->own_style = values[0];
    if (out->body_entry == LITRYN_TYPOGRAPHY_NONE)
    {
        return structure_error(b, node);
    }
    litryn_authored_node_info body;
    TRY(litryn_authored_result_node(b->request->authored, out->body, &body));
    if (body.kind != LITRYN_AUTHORED_CONTENT || body.entry_count != 0 ||
        body.reference_count != 0 || own_issue(body))
    {
        return structure_error(b, out->body);
    }
    out->style = out->paragraph = out->list_item = true;
    out->semantic = LITRYN_TYPOGRAPHY_SEMANTIC_QUOTE;
    TRY(litryn_typography_collect_for(b, "quote", 0, "", node, out->own_style,
                                      &out->paragraph_defaults, &out->paragraph_style, NULL));
    return litryn_typography_indent_next_of(b, node, "quote", 0, "", out->own_style, NULL, out);
}

/* \\title{…} and \\author{…} (LANGUAGE "\\title, \\author"): a block, as \\block is, whose
 * paragraphs take its `for: \\title` or `for: \\author` styles and own `style:`, and what they
 * leave unset its built-in look: centred, a title at twice the inherited size with 12pt after it,
 * an author with 4pt; the last of a title block has 24pt after it (layout reads `title_after`). */
litryn_result litryn_typography_collect_title(builder *b, litryn_authored_handle node, bool author,
                                              shape *out)
{
    static const char *const keys[] = {"style", NULL};
    litryn_authored_handle values[1];
    out->own_classes = OWN_ALL;
    out->takes_indent_next = true;
    TRY(litryn_typography_native_options(b, node, out, keys, values, true));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    out->own_style = values[0];
    if (out->body_entry == LITRYN_TYPOGRAPHY_NONE)
    {
        return structure_error(b, node);
    }
    litryn_authored_node_info body;
    TRY(litryn_authored_result_node(b->request->authored, out->body, &body));
    if (body.kind != LITRYN_AUTHORED_CONTENT || body.entry_count != 0 ||
        body.reference_count != 0 || own_issue(body))
    {
        return structure_error(b, out->body);
    }
    const char *command = author ? "author" : "title";
    out->style = out->paragraph = out->container = true;
    out->semantic = author ? LITRYN_TYPOGRAPHY_SEMANTIC_AUTHOR : LITRYN_TYPOGRAPHY_SEMANTIC_TITLE;
    TRY(litryn_typography_collect_for(b, command, 0, "", node, out->own_style,
                                      &out->paragraph_defaults, &out->paragraph_style,
                                      out->look_set));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    if (!author)
    {
        out->look = (litryn_typography_look){.size = {2, 1}};
    }
    const unsigned after = 1u << LITRYN_PUBLISHING_SPACE_AFTER;
    out->title_after = !(out->paragraph_defaults.specified & after);
    /* In parts of an inch (litryn_typography_space_look): 12pt after a title, 4pt after an author.
     */
    litryn_typography_space_look(&out->paragraph_defaults, 0, author ? 18 : 6);
    if (!out->align_written && b->request->publishing)
    {
        TRY(litryn_typography_composition_of(b, out));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
        out->paragraph_composition.justify = false;
        out->paragraph_composition.placement = LITRYN_COMPOSITION_PLACE_CENTER;
        litryn_composition_settle(&out->paragraph_composition);
    }
    return litryn_typography_indent_next_of(b, node, command, 0, "", out->own_style, NULL, out);
}

/* \\list(kind:, start:, numbering:, style:){\\item{...} ...}. Numbering lives in the index; its
 * style and its own property options are its items' (litryn_typography_collect_item). */
litryn_result litryn_typography_collect_list(builder *b, litryn_authored_handle node, shape *out)
{
    static const char *const keys[] = {"kind", "start", "numbering", "style", "label-style", NULL};
    litryn_authored_handle values[5];
    out->own_classes = OWN_ALL;
    out->takes_indent_next = true;
    TRY(litryn_typography_native_options(b, node, out, keys, values, true));
    out->own_count = 0; /* Read by each item. */
    if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
        litryn_authored_handle_is_valid(values[2]))
    {
        TRY(litryn_typography_counter_value(b, values[2],
                                            false)); /* Its items' labels (LANGUAGE §8). */
    }
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    bool numbered = false;
    if (litryn_authored_handle_is_valid(values[0]))
    {
        /* `kind:` is `bulleted` (the default) or `numbered`. */
        char kind[WORD_BYTES];
        TRY(litryn_typography_value_word(b, values[0], kind));
        if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED && strcmp(kind, "bulleted") != 0 &&
            strcmp(kind, "numbered") != 0)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, values[0],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        numbered = b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED && !strcmp(kind, "numbered");
    }
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    /* A list's kind says whether it is numbered; `numbering:` says how its numbers look
     * (LANGUAGE "Lists"). A bulleted list has no counter, so its own `numbering:` and `start:`
     * are problems, as `marker:` on a numbered one is; a style setting what its kind does not use
     * is ignored, as styles are. */
    for (size_t k = 1; !numbered && k < 5; ++k)
    {
        if (k != 3 && litryn_authored_handle_is_valid(values[k]))
        {
            return refuse(b, LITRYN_TYPOGRAPHY_LIST_COUNTER, values[k],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
    }
    litryn_authored_handle marker = litryn_authored_handle_null();
    TRY(litryn_typography_written_binding(b, node, "marker", &marker));
    if (numbered && litryn_authored_handle_is_valid(marker))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_LIST_MARKER, marker, LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
        litryn_authored_handle_is_valid(values[1]))
    {
        TRY(litryn_typography_counter_value(b, values[1],
                                            true)); /* Every counter's start (LANGUAGE §8). */
    }
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    /* Its level as `for: \\list(level: n)` selects it: one deeper than the list it stands in. */
    const litryn_typography_context *up = litryn_typography_made(b->result->store, b->parent);
    TRY(litryn_typography_indent_next_of(b, node, "list", up->list_depth + 1,
                                         numbered ? "numbered" : "bulleted", values[3], NULL, out));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    out->style = out->list = out->node_read = true;
    out->body_of = LITRYN_TYPOGRAPHY_BODY_LIST;
    return LITRYN_OK;
}

/* The list an item stands in: the nearest enclosing context owned by a \\list, else null. */
static litryn_result enclosing_list(builder *b, litryn_authored_handle *out)
{
    *out = litryn_authored_handle_null();
    size_t at = b->parent;
    for (unsigned steps = 0; steps < 8 && at < litryn_typography_store_count(b->result->store);
         ++steps)
    {
        const litryn_typography_context *c = litryn_typography_made(b->result->store, at);
        const litryn_authored_handle owner = c->owner;
        litryn_authored_node_info info;
        if (c->identity.domain == LITRYN_FLOW_AUTHORED && litryn_authored_handle_is_valid(owner) &&
            litryn_authored_result_node(b->request->authored, owner, &info) == LITRYN_OK &&
            info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            litryn_authored_construct_info construct;
            TRY(litryn_authored_result_construct(b->request->authored, owner, &construct));
            if (construct.core_form == LITRYN_AUTHORED_CORE_LIST)
            {
                *out = owner;
                return LITRYN_OK;
            }
            if (construct.core_form == LITRYN_AUTHORED_CORE_ITEM)
            {
                return LITRYN_OK;
            }
        }
        const size_t parent = litryn_typography_parent(b->result->store, c, at);
        if (parent == at)
        {
            break;
        }
        at = parent;
    }
    return LITRYN_OK;
}

/* An item's list's `style:` and own property options, after the item's own (LANGUAGE §6). */
static litryn_result list_options(builder *b, litryn_authored_handle list, shape *out)
{
    litryn_authored_node_info call;
    TRY(litryn_authored_result_node(b->request->authored, list, &call));
    bool properties = false;
    for (size_t i = 0; i < call.entry_count; ++i)
    {
        litryn_authored_entry entry;
        TRY(litryn_authored_result_entry(b->request->authored, list, i, &entry));
        if (left_out(b, entry.target))
        {
            continue; /* Left out by the graph: as if not written. */
        }
        litryn_authored_node_info binding;
        TRY(litryn_authored_result_node(b->request->authored, entry.target, &binding));
        if (entry.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT || binding.kind != LITRYN_AUTHORED_BINDING)
        {
            continue;
        }
        char key[32] = {0};
        bool fits = false;
        TRY(litryn_typography_name(b, entry.target, key, sizeof(key), &fits));
        if (fits && !strcmp(key, "style") && binding.entry_count == 1)
        {
            litryn_authored_entry value;
            TRY(litryn_authored_result_entry(b->request->authored, entry.target, 0, &value));
            out->list_style = value.target;
            out->list_style_set = true;
        }
        properties = properties ||
                     (fits && litryn_property_class_of((const unsigned char *)key, strlen(key)) !=
                                  LITRYN_PROPERTY_UNKNOWN);
    }
    if (properties)
    {
        out->own_nodes[out->own_count] = list;
        out->own_count += 1;
    }
    return LITRYN_OK;
}

litryn_result litryn_typography_item(builder *b, litryn_authored_handle node,
                                     litryn_authored_handle list,
                                     const litryn_semantic_entry *entry, shape *out)
{
    out->reads = LITRYN_TYPOGRAPHY_READS_NUMBER;
    TRY(litryn_typography_label_marker(b, out, entry));
    if (entry->numbered)
    {
        /* Its label's style is its list's (LANGUAGE §8). */
        litryn_authored_handle written = litryn_authored_handle_null();
        litryn_authored_handle own = litryn_authored_handle_null();
        if (litryn_authored_handle_is_valid(list))
        {
            TRY(litryn_typography_written_value(b, list, "label-style", &written));
            TRY(litryn_typography_written_value(b, list, "style", &own));
        }
        TRY(litryn_typography_label_style(b, list, own, written,
                                          (counted_kind){"list", entry->level, "numbered"}, out));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
    }
    out->style = out->paragraph = out->list_item = true;
    /* An item takes its list's styles: `for: \\list(kind:, level:)`, level its nesting depth. */
    TRY(litryn_typography_collect_for(
        b, "list", entry->level, entry->numbered ? "numbered" : "bulleted", node, out->own_style,
        &out->paragraph_defaults, &out->paragraph_style, NULL));
    if (!entry->numbered && (out->paragraph_defaults.specified & (1u << LITRYN_PUBLISHING_MARKER)))
    {
        /* Its `marker:` (LANGUAGE §6) replaces the bullet; a numbered item keeps its own. */
        const char *marker = out->paragraph_defaults.marker;
        TRY(litryn_typography_marker_hold(b, out, marker, strlen(marker))); /* NUL-terminated. */
        out->label_length = 0;
    }
    return LITRYN_OK;
}

/* \\item(id, style:){blocks}: one paragraph scope whose generated marker hangs in its indent;
 * its id makes it a reference's target (the semantic index's). */
litryn_result litryn_typography_collect_item(builder *b, litryn_authored_handle node, shape *out)
{
    static const char *const keys[] = {"style", "id", NULL};
    litryn_authored_handle values[2];
    out->own_classes = OWN_ALL;
    TRY(litryn_typography_native_options(b, node, out, keys, values, true));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    out->own_style = values[0];
    litryn_authored_handle list;
    TRY(enclosing_list(b, &list));
    if (litryn_authored_handle_is_valid(list))
    {
        TRY(list_options(b, list, out));
    }
    const litryn_semantic_index *index = index_of(b);
    const litryn_semantic_entry *entry = index ? litryn_semantic_find_node(index, node) : NULL;
    const litryn_typography_context *up = litryn_typography_made(b->result->store, b->parent);
    if (!entry && up && up->list_depth > LITRYN_SEMANTIC_MAX_LIST_DEPTH)
    {
        /* Its list nests too deep to be numbered (2002): the list stands as its bytes. */
        return refuse(b, LITRYN_TYPOGRAPHY_LIST_DEPTH,
                      litryn_authored_handle_is_valid(list) ? list : node,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    return entry ? litryn_typography_item(b, node, list, entry, out) : structure_error(b, node);
}

/* Whether body is the Content of a literal: without a child, or its lines, Texts of one verbatim
 * fragment, as its first is (authored_lower.c, lower_literal_line). */
static litryn_result literal_body(builder *b, litryn_authored_handle body, bool *out)
{
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(b->request->authored, body, &info));
    *out = false;
    if (info.kind != LITRYN_AUTHORED_CONTENT || info.entry_count != 0 ||
        info.reference_count != 0 || own_issue(info))
    {
        return LITRYN_OK;
    }
    if (info.child_count == 0)
    {
        *out = true;
        return LITRYN_OK;
    }
    litryn_authored_handle line;
    litryn_authored_node_info text;
    TRY(litryn_authored_result_child(b->request->authored, body, 0, &line));
    TRY(litryn_authored_result_node(b->request->authored, line, &text));
    if (text.kind == LITRYN_AUTHORED_TEXT && !own_issue(text))
    {
        litryn_authored_text_fragment fragment;
        TRY(litryn_authored_result_text_fragment(b->request->authored, line, 0, &fragment));
        *out = fragment.kind == LITRYN_AUTHORED_TEXT_VERBATIM;
    }
    return LITRYN_OK;
}

litryn_result litryn_typography_listing_indent(const litryn_authored_result *authored,
                                               litryn_authored_handle body,
                                               const litryn_source *source, litryn_source_id id,
                                               size_t *shared)
{
    litryn_authored_node_info info;
    litryn_authored_origin lines = {0};
    litryn_result r = litryn_authored_result_node(authored, body, &info);
    *shared = 0;
    for (size_t i = 0;
         r == LITRYN_OK && lines.role != LITRYN_AUTHORED_ORIGIN_BODY && i < info.origin_count; ++i)
    {
        r = litryn_authored_result_origin(authored, body, i, &lines);
    }
    const litryn_source *own =
        r == LITRYN_OK && lines.role == LITRYN_AUTHORED_ORIGIN_BODY
            ? litryn_authored_result_origin_source(authored, &lines, id, source)
            : NULL;
    size_t first;
    return r != LITRYN_OK ? r
           : own          ? litryn_listing_indent(own, lines.start, lines.length, &first, shared)
                          : LITRYN_ERROR_INVALID_ARGUMENT;
}

litryn_result litryn_typography_collect_literal_command(builder *b, litryn_authored_handle node,
                                                        shape *out, bool listing)
{
    char spelling[16] = {0};
    bool fits = false;
    TRY(litryn_typography_name(b, node, spelling, sizeof(spelling), &fits));
    if (!fits || strcmp(spelling, listing ? "verbatim" : "verb") != 0)
    {
        return structure_error(b, node);
    }
    /* Its options are its own style and text properties; the body is one literal group. */
    static const char *const keys[] = {"style", NULL};
    litryn_authored_handle values[1];
    out->own_classes = OWN_TEXT;
    out->takes_indent_next = listing;
    TRY(litryn_typography_native_options(b, node, out, keys, values, true));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    out->own_style = values[0];
    bool literal = false;
    if (out->body_entry != LITRYN_TYPOGRAPHY_NONE)
    {
        TRY(literal_body(b, out->body, &literal));
    }
    if (!literal)
    {
        return structure_error(b, out->body_entry == LITRYN_TYPOGRAPHY_NONE ? node : out->body);
    }
    TRY(listing
            ? litryn_typography_listing_indent(b->request->authored, out->body, b->request->source,
                                               b->request->source_id, &out->listing_indent)
            : LITRYN_OK);
    return litryn_typography_literal_scope(b, node, listing, true, out);
}

/* Verb's or verbatim's shape, for its source form (`node`) or doc.verb and doc.verbatim (a null
 * `node`, no own style): the `verb` text style, or the `verbatim` paragraph scope. Without `code`
 * its bytes stand literal in the text's own style: no code's look, and no style for code. */
litryn_result litryn_typography_literal_scope(builder *b, litryn_authored_handle node, bool listing,
                                              bool code, shape *out)
{
    out->style = true;
    out->literal = listing ? LITRYN_TYPOGRAPHY_LITERAL_LISTING
                   : code  ? LITRYN_TYPOGRAPHY_LITERAL_CODE
                           : LITRYN_TYPOGRAPHY_LITERAL_STAND_IN;
    out->paragraph = listing;
    if (code)
    {
        out->look = (litryn_typography_look){.size = {17, 20}, .code = true};
        TRY(litryn_typography_collect_for(b, listing ? "verbatim" : "verb", 0, "", node,
                                          out->own_style, listing ? &out->paragraph_defaults : NULL,
                                          listing ? &out->paragraph_style : NULL, out->look_set));
    }
    if (!listing)
    {
        return LITRYN_OK;
    }
    if (code)
    {
        TRY(litryn_typography_indent_next_of(b, node, "verbatim", 0, "", out->own_style, NULL,
                                             out));
    }
    const bool declared = out->paragraph_style && out->paragraph_style[0];
    const char *id = out->paragraph_style;
    if (b->request->publishing)
    {
        litryn_composition_resolution resolved;
        TRY(litryn_typography_scope_composition(b, declared ? id : NULL,
                                                litryn_authored_handle_null(), &resolved));
        if (resolved.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, resolved.subject,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        out->paragraph_composition = resolved.spec;
        out->paragraph_composition.present = out->paragraph_composition.optimized = true;
        out->paragraph_composition.justify = out->paragraph_composition.hyphenation = false;
        out->paragraph_composition.placement = LITRYN_COMPOSITION_PLACE_START;
        out->paragraph_composition.protrusion = false;
        litryn_composition_settle(&out->paragraph_composition);
    }
    return LITRYN_OK;
}

/* An \\equation (LANGUAGE §3, §12): its id, style, numbering and start (the semantic index's),
 * and one literal body, its notation. A paragraph scope of its own, set as TeX displays: its maths
 * centred on a stop at half the measure, its number, if numbered, ending at the measure, neither
 * justified nor hyphenated, with no first-line indent. */
litryn_result litryn_typography_collect_equation(builder *b, litryn_authored_handle node,
                                                 shape *out)
{
    static const char *const keys[] = {"id",    "style", "numbering",   "start", "anchor",
                                       "align", "span",  "label-style", NULL};
    litryn_authored_handle values[8];
    out->takes_indent_next = true;
    TRY(litryn_typography_native_options(b, node, out, keys, values, true));
    for (size_t k = 2; k < 4 && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED; ++k)
    {
        if (litryn_authored_handle_is_valid(values[k]))
        {
            TRY(litryn_typography_counter_value(b, values[k], k == 3));
        }
    }
    unsigned char anchor = 0;
    if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
        litryn_authored_handle_is_valid(values[4]))
    {
        /* `above`, where it is written, as a table's (LANGUAGE §8 "Numbered elements"). */
        TRY(litryn_typography_anchor_word(b, values[4], 1u << ANCHOR_ABOVE, &anchor));
    }
    litryn_typography_place stands = {.align = 1, .value = values[5]};
    if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
        litryn_authored_handle_is_valid(values[5]))
    {
        TRY(litryn_typography_align_value(b, values[5], &stands.align));
    }
    unsigned span = 0;
    if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
        litryn_authored_handle_is_valid(values[6]))
    {
        TRY(litryn_typography_span_value(b, values[6], &span));
    }
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    out->own_style = values[1];
    if (!litryn_authored_handle_is_valid(values[5]))
    {
        TRY(litryn_typography_styled_align(b, node, "equation", "", values[1], NULL, &stands));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
    }
    bool literal = false;
    if (out->body_entry != LITRYN_TYPOGRAPHY_NONE)
    {
        TRY(literal_body(b, out->body, &literal));
    }
    if (!literal)
    {
        return structure_error(b, out->body_entry == LITRYN_TYPOGRAPHY_NONE ? node : out->body);
    }
    /* A heading's, a caption's or a prose script's text does not hold an equation yet (its title
     * or script is inline text): refused where it is written. A note's, a list item's and a
     * quote's take it as a block of their own. */
    for (size_t at = b->parent; at != LITRYN_TYPOGRAPHY_NONE;)
    {
        const litryn_typography_context *c = litryn_typography_made(b->result->store, at);
        litryn_authored_construct_info scope = {0};
        litryn_authored_node_info scope_node = {0};
        if (litryn_authored_handle_is_valid(c->owner))
        {
            TRY(litryn_authored_result_node(b->request->authored, c->owner, &scope_node));
        }
        if (scope_node.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            TRY(litryn_authored_result_construct(b->request->authored, c->owner, &scope));
        }
        if (c->values->position != LITRYN_TYPOGRAPHY_POSITION_NORMAL ||
            scope.core_form == LITRYN_AUTHORED_CORE_HEADING ||
            scope.core_form == LITRYN_AUTHORED_CORE_CAPTION)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_MATH_SITE, node, LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        at = litryn_typography_parent(b->result->store, c, at);
    }
    TRY(litryn_typography_equation_paragraph(b, node, NULL, out));
    bool numbered = false;
    if (b->request->publishing)
    {
        const litryn_semantic_entry *entry = litryn_semantic_find_node(index_of(b), node);
        out->reads = entry ? LITRYN_TYPOGRAPHY_READS_NUMBER : LITRYN_TYPOGRAPHY_READS_NONE;
        TRY(entry ? litryn_typography_label_text(b, out, entry, "", "") : LITRYN_OK);
        if (out->label_length)
        {
            numbered = true;
            TRY(litryn_typography_label_style(b, node, values[1], values[7],
                                              (counted_kind){"equation", 0, ""}, out));
            if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
            {
                return LITRYN_OK;
            }
        }
    }
    TRY(litryn_typography_equation_place(b, &stands, numbered, out));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    if (span)
    {
        out->paragraph_defaults.span = span;
        out->paragraph_defaults.specified |= 1u << LITRYN_PUBLISHING_SPAN;
    }
    return LITRYN_OK;
}

/* An equation stands at `at` across its column, its paragraph scope
 * (litryn_typography_equation_paragraph) collected. */
litryn_result litryn_typography_equation_place(builder *b, const litryn_typography_place *at,
                                               bool numbered, shape *out)
{
    unsigned char align = at->align;
    if (numbered)
    {
        const litryn_typography_resolution before = b->resolution;
        TRY(litryn_typography_spine_align(
            b, at->value, out->paragraph_composition.direction == LITRYN_COMPOSITION_RTL, &align));
        const bool taken = b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED || align == 2;
        if (taken && at->around)
        {
            /* The number stands there, or may: what stands round it does not ask this of it. */
            b->resolution = before;
            align = 1;
        }
        else if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
        else if (taken)
        {
            /* The number occupies the end of the line (3345). */
            return refuse(b, LITRYN_TYPOGRAPHY_EQUATION_END, at->value,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
    }
    if (align != 1)
    {
        /* No tab before the maths. The only stop is the number's. Without a
         * number the formula stands alone, placed on the page it reaches. */
        out->equation_start = true;
        out->paragraph_defaults.tab_stops = LITRYN_TAB_LIST_LINE_END;
        out->paragraph_composition.placement = litryn_typography_align_placement(align);
    }
    return LITRYN_OK;
}

/* An equation's paragraph scope, authored (`node`, its own `style:` in out->own_style) or
 * generated (`own_id`, its `style` setting's name): its `for: \\equation` styles, and the TeX
 * display's centred stop, end stop, no indent, justification or hyphenation. */
litryn_result litryn_typography_equation_paragraph(builder *b, litryn_authored_handle node,
                                                   const char *own_id, shape *out)
{
    out->style = out->paragraph = out->equation = out->leaf = true;
    TRY(litryn_typography_collect_for_id(b, "equation", 0, "", node, out->own_style, own_id,
                                         &out->paragraph_defaults, &out->paragraph_style, NULL));
    TRY(litryn_typography_indent_next_of(b, node, "equation", 0, "", out->own_style, own_id, out));
    litryn_publishing_paragraph *p = &out->paragraph_defaults;
    litryn_typography_space_look(p, 12, 6);
    p->specified |= 1u << LITRYN_PUBLISHING_TAB_STOPS | 1u << LITRYN_PUBLISHING_FIRST_INDENT;
    p->first_indent = (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
    /* An end stop's length is a share of the measure: half of it for the maths (tab_stop.h). */
    p->tab_stops = LITRYN_TAB_LIST_EQUATION;
    if (b->request->publishing)
    {
        litryn_composition_resolution resolved;
        TRY(litryn_typography_scope_composition(
            b, out->paragraph_style && out->paragraph_style[0] ? out->paragraph_style : NULL,
            litryn_authored_handle_null(), &resolved));
        if (resolved.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, resolved.subject,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        out->paragraph_composition = resolved.spec;
        out->paragraph_composition.present = out->paragraph_composition.optimized = true;
        out->paragraph_composition.justify = out->paragraph_composition.hyphenation = false;
        out->paragraph_composition.placement = LITRYN_COMPOSITION_PLACE_START;
        out->paragraph_composition.protrusion = false;
        litryn_composition_settle(&out->paragraph_composition);
    }
    return LITRYN_OK;
}
