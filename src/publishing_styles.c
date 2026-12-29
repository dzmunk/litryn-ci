/* Styles declared: text wrappers, note areas, stories, hyphenation, paragraph styles, style
 * selectors and rows. */
#include "authored_value.h"
#include "color_value.h"
#include "litryn/vector.h"
#include "parser_cursor.h"
#include "presentation_value.h"
#include "publishing_internal.h"
#include <limits.h>
#include <string.h>

/* The \\block that wraps all of a text owner's text, if one does; blank text around it is no
 * text. Typography applies it as any block; the editor's story style control rewrites its
 * subject here and the story composition control its own options (LANGUAGE §6: a text owner
 * takes no style). */
litryn_result litryn_publish_text_wrapper(collector *c, litryn_publishing_story *s)
{
    s->text_wrapper = s->text_style_node = litryn_authored_handle_null();
    TRY(litryn_publish_whole(c, s->body, &s->text));
    litryn_authored_node_info n;
    TRY(node(c, s->body, &n));
    litryn_authored_handle block = litryn_authored_handle_null();
    for (size_t i = 0; i < n.child_count; ++i)
    {
        litryn_authored_handle child;
        litryn_authored_node_info info;
        TRY(litryn_authored_result_child(c->authored, s->body, i, &child));
        if (omitted(c, child))
        {
            continue; /* Left out: as if not written. */
        }
        TRY(node(c, child, &info));
        const size_t items = info.kind == LITRYN_AUTHORED_PARAGRAPH ? info.child_count : 1;
        for (size_t j = 0; j < items; ++j)
        {
            litryn_authored_handle item = child;
            if (info.kind == LITRYN_AUTHORED_PARAGRAPH)
            {
                TRY(litryn_authored_result_child(c->authored, child, j, &item));
            }
            bool blank = false;
            TRY(litryn_authored_blank_text(c->model->source, c->model->id, c->authored, item,
                                           &blank));
            if (blank)
            {
                continue;
            }
            litryn_authored_node_info one;
            TRY(node(c, item, &one));
            const char *command = "";
            bool simple = false;
            if (one.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
            {
                TRY(litryn_publish_simple_name(c, item, &command, &simple));
            }
            if (litryn_authored_handle_is_valid(block) || !simple || strcmp(command, "block"))
            {
                return LITRYN_OK; /* Other text, or a second block: no wrapper. */
            }
            block = item;
        }
    }
    if (!litryn_authored_handle_is_valid(block))
    {
        return LITRYN_OK;
    }
    litryn_authored_node_info b;
    TRY(node(c, block, &b));
    litryn_authored_origin options = {0};
    litryn_authored_origin body = {0};
    for (size_t i = 0; i < b.origin_count; ++i)
    {
        litryn_authored_origin o;
        TRY(litryn_authored_result_origin(c->authored, block, i, &o));
        if (o.role == LITRYN_AUTHORED_ORIGIN_ARGUMENT_LIST)
        {
            options = o;
        }
    }
    const char *style_id = "";
    for (size_t i = 0; i < b.entry_count; ++i)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(c->authored, block, i, &e));
        if (omitted(c, e.target))
        {
            continue; /* Left out: as if not written. */
        }
        litryn_authored_node_info target;
        TRY(node(c, e.target, &target));
        if (e.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
        {
            TRY(litryn_publish_whole(c, e.target, &body));
        }
        else if (e.kind == LITRYN_AUTHORED_ENTRY_ARGUMENT &&
                 target.kind == LITRYN_AUTHORED_POSITIONAL_ARGUMENT && target.entry_count == 1)
        {
            litryn_authored_entry inner;
            TRY(litryn_authored_result_entry(c->authored, e.target, 0, &inner));
            TRY(litryn_publish_qualified_symbol(c, inner.target, &style_id));
        }
    }
    if (!options.length || !body.length)
    {
        return LITRYN_OK; /* No argument list to rewrite: the controls wrap it again. */
    }
    TRY(litryn_publish_whole(c, block, &s->text_block));
    s->text_options = options;
    s->text_body = body;
    s->text_wrapper = block;
    s->wrapper_style = style_id;
    return LITRYN_OK;
}

/* A text owner's `text-style:` (LANGUAGE §4, §6), `value` null without one: the style its text
 * starts in, as a \block of it round all of its text would. `h` is the owner's call. */
litryn_result litryn_publish_text_style_option(collector *c, litryn_authored_handle h,
                                               litryn_authored_handle value,
                                               litryn_publishing_story *s)
{
    s->text_style_node = value;
    litryn_authored_node_info n;
    TRY(node(c, h, &n));
    litryn_authored_origin name = {0};
    for (size_t i = 0; i < n.origin_count; ++i)
    {
        litryn_authored_origin o;
        TRY(litryn_authored_result_origin(c->authored, h, i, &o));
        if (o.role == LITRYN_AUTHORED_ORIGIN_ARGUMENT_LIST)
        {
            s->owner_options = o;
        }
        else if (o.role == LITRYN_AUTHORED_ORIGIN_NAME)
        {
            name = o;
        }
    }
    if (!s->owner_options.length)
    {
        /* No options, `\\paginate{…}`: a first one opens a list right after its name. */
        s->owner_options = (litryn_authored_origin){.start = name.start + name.length};
    }
    if (!litryn_authored_handle_is_valid(value))
    {
        return LITRYN_OK;
    }
    TRY(litryn_publish_qualified_symbol(c, value, &s->text_style));
    return litryn_publish_field_binding(c, h, "text-style", &s->text_style_value,
                                        &s->text_style_binding);
}

/* The language's footnote area (LANGUAGE "Notes"): a black 0.5pt (1/144in) rule 30mm (150/127in)
 * long, 4pt (1/18in) above the notes, which stand 8pt (1/9in) below the text. */
litryn_publishing_note_area litryn_publish_note_defaults(void)
{
    litryn_publishing_note_area d = {
        .set = LITRYN_PUBLISHING_NOTE_RULE | LITRYN_PUBLISHING_NOTE_PAINT |
               LITRYN_PUBLISHING_NOTE_WIDTH | LITRYN_PUBLISHING_NOTE_LENGTH |
               LITRYN_PUBLISHING_NOTE_GAP | LITRYN_PUBLISHING_NOTE_SPACE,
        .width = {.absolute = {1, 144, false}, .em = {0, 1, false}},
        .length = {.absolute = {150, 127, false}, .em = {0, 1, false}},
        .gap = {.absolute = {1, 18, false}, .em = {0, 1, false}},
        .space = {.absolute = {1, 9, false}, .em = {0, 1, false}}};
    (void)litryn_color_builtin("black", &d.rgb, &d.ink);
    return d;
}

/* The parts `over` writes, over `under`'s (a record merges by part; `none` drops the rule). */
void litryn_publish_note_area_over(litryn_publishing_note_area *under,
                                   const litryn_publishing_note_area *over)
{
    if (over->set & LITRYN_PUBLISHING_NOTE_RULE)
    {
        under->unruled = over->unruled;
    }
    if (over->set & LITRYN_PUBLISHING_NOTE_PAINT)
    {
        under->rgb = over->rgb;
        under->ink = over->ink;
    }
    if (over->set & LITRYN_PUBLISHING_NOTE_WIDTH)
    {
        under->width = over->width;
    }
    if (over->set & LITRYN_PUBLISHING_NOTE_LENGTH)
    {
        under->length = over->length;
        under->column = over->column;
    }
    if (over->set & LITRYN_PUBLISHING_NOTE_GAP)
    {
        under->gap = over->gap;
    }
    if (over->set & LITRYN_PUBLISHING_NOTE_SPACE)
    {
        under->space = over->space;
    }
    under->set |= over->set;
}

/* A text's footnote area: its owner's `own` over the document's over the defaults. */
litryn_publishing_note_area litryn_publish_note_area_of(const litryn_publishing *m,
                                                        const litryn_publishing_note_area *own)
{
    litryn_publishing_note_area area = m->document_notes;
    litryn_publish_note_area_over(&area, own);
    return area;
}

/* A footnote area's length, an absolute one of zero or more (more with `positive`), or a shared
 * value's name holding one; 3366 at it otherwise. */
static litryn_result note_length(collector *c, litryn_authored_handle h, bool positive,
                                 litryn_quantity_length *out)
{
    litryn_authored_origin at;
    TRY(litryn_publish_whole(c, h, &at));
    litryn_quantity_evaluation q;
    TRY(litryn_publish_evaluate_field(c, h, &q));
    const litryn_quantity_length l = q.value.as.length;
    if (q.outcome != LITRYN_QUANTITY_EVALUATED || q.contextual_units ||
        q.value.kind != LITRYN_QUANTITY_LENGTH || l.absolute.negative || l.em.numerator ||
        (positive && !l.absolute.numerator))
    {
        return hinted(c, at, LITRYN_PUBLISHING_HINT_FOOTNOTE_AREA);
    }
    TRY(litryn_publish_value_bound(c, &q));
    *out = l;
    return LITRYN_OK;
}

/* A text owner's or \\document's `footnote-rule:` and `footnote-space:` (LANGUAGE "Notes"), each
 * null when not written, into `out`, which holds the parts they write. `footnote-rule:` is
 * `none`, a colour (its paint) or a record of `paint`, `width`, `length` (or `column`, the
 * column's measure) and `gap`, written in place or named with \\let; 3366 at what is wrong. */
litryn_result litryn_publish_note_area_field(collector *c, litryn_authored_handle rule,
                                             litryn_authored_handle space,
                                             litryn_publishing_note_area *out)
{
    *out = (litryn_publishing_note_area){0};
    if (litryn_authored_handle_is_valid(space))
    {
        TRY(note_length(c, space, false, &out->space));
        out->set |= LITRYN_PUBLISHING_NOTE_SPACE;
    }
    if (!litryn_authored_handle_is_valid(rule))
    {
        return LITRYN_OK;
    }
    out->set |= LITRYN_PUBLISHING_NOTE_RULE;
    TRY(litryn_publish_none_value(c, rule, &out->unruled));
    if (out->unruled)
    {
        return LITRYN_OK;
    }
    litryn_authored_handle record;
    TRY(litryn_publish_named_record(c, rule, &record));
    litryn_authored_node_info n;
    TRY(node(c, record, &n));
    litryn_color_evaluation color;
    TRY(litryn_publish_color_field(c, rule, &color));
    if (n.kind != LITRYN_AUTHORED_RECORD || color.outcome == LITRYN_COLOR_EVALUATED)
    {
        /* A colour alone, `(r: …)` too, is the rule's paint; a name no value has is located as
         * one. */
        if (color.outcome != LITRYN_COLOR_EVALUATED && n.kind != LITRYN_AUTHORED_SYMBOL)
        {
            litryn_authored_origin at;
            TRY(litryn_publish_whole(c, rule, &at));
            return hinted(c, at, LITRYN_PUBLISHING_HINT_FOOTNOTE_AREA);
        }
        TRY(litryn_publish_color_required(c, rule, &color));
        out->rgb = color.rgb;
        out->ink = color.ink;
        out->set |= LITRYN_PUBLISHING_NOTE_PAINT;
        return LITRYN_OK;
    }
    static const char *const parts[4] = {"paint", "width", "length", "gap"};
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(c->authored, record, i, &e));
        if (omitted(c, e.target))
        {
            continue; /* Left out: as if not written. */
        }
        litryn_authored_origin at;
        TRY(litryn_publish_whole(c, e.target, &at));
        litryn_authored_node_info target;
        TRY(node(c, e.target, &target));
        if (target.kind != LITRYN_AUTHORED_BINDING)
        {
            return hinted(c, at, LITRYN_PUBLISHING_HINT_FOOTNOTE_AREA);
        }
        litryn_authored_handle part;
        TRY(litryn_publish_binding_value(c, e, LITRYN_AUTHORED_ENTRY_FIELD, &part));
        const char *spelled;
        TRY(litryn_publish_name(c, e.target, &spelled));
        size_t k = 0;
        while (k < 4 && strcmp(parts[k], spelled))
        {
            ++k;
        }
        const unsigned bit = (unsigned)LITRYN_PUBLISHING_NOTE_PAINT << k;
        if (k == 4 || (out->set & bit))
        {
            return hinted(c, at, LITRYN_PUBLISHING_HINT_FOOTNOTE_AREA);
        }
        out->set |= bit;
        if (k == 0)
        {
            litryn_color_evaluation paint;
            TRY(litryn_publish_color_required(c, part, &paint));
            out->rgb = paint.rgb;
            out->ink = paint.ink;
        }
        else if (k == 2)
        {
            litryn_authored_node_info word;
            TRY(node(c, part, &word));
            const char *column = "";
            if (word.kind == LITRYN_AUTHORED_SYMBOL)
            {
                TRY(litryn_publish_name(
                    c, part, &column)); /* The word, as box-width's (litryn_publish_value_word). */
            }
            out->column = !strcmp(column, "column");
            if (!out->column)
            {
                TRY(note_length(c, part, true, &out->length));
            }
        }
        else
        {
            TRY(note_length(c, part, k == 1, k == 1 ? &out->width : &out->gap));
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_publish_story(collector *c, litryn_authored_handle h)
{
    const char *const names[] = {"*id",        "body",          "through",
                                 "text-style", "footnote-rule", "footnote-space"};
    litryn_authored_handle v[6];
    TRY(litryn_publish_fields(c, h, names, 6, 2, v));
    litryn_publishing_story s = {.id = "",
                                 .text_style = "",
                                 .wrapper_style = "",
                                 .first_frame = SIZE_MAX,
                                 .sequence = SIZE_MAX};
    s.composition = litryn_authored_handle_null();
    s.route = v[2];
    TRY(litryn_publish_symbol(c, v[0], &s.id));
    litryn_authored_node_info n;
    TRY(litryn_publish_kind(c, v[1], LITRYN_AUTHORED_CONTENT, &n));
    s.body = v[1];
    TRY(litryn_publish_declaration_origins(c, h, &s.whole, &s.declaration));
    /* A story runs through the frames it names (LANGUAGE §4); `through: []` places it
     * nowhere yet. */
    if (!litryn_authored_handle_is_valid(v[2]))
    {
        return hinted(c, s.whole, LITRYN_PUBLISHING_HINT_STORY_THROUGH);
    }
    litryn_authored_list through;
    TRY(litryn_publish_list(c, v[2], &through));
    TRY(litryn_publish_whole(c, v[2], &s.through));
    TRY(litryn_publish_text_wrapper(c, &s));
    TRY(litryn_publish_text_style_option(c, h, v[3], &s));
    litryn_publishing_note_area notes;
    TRY(litryn_publish_note_area_field(c, v[4], v[5], &notes));
    s.notes = litryn_publish_note_area_of(c->model, &notes);
    return litryn_vector_append(&c->model->stories, &s, 1);
}

/* Hyphenation's word rules (LANGUAGE §6), each in its range (3261 where it is not). A limit is
 * any count: one past every line a paragraph can hold bars nothing more, so a larger one is held
 * as UINT32_MAX, which no run of lines reaches. */
static litryn_result hyphenation_rules(collector *c, const litryn_authored_handle *values,
                                       litryn_publishing_paragraph *out)
{
    static const unsigned counts[] = {
        LITRYN_PUBLISHING_HYPHENATE_MIN_WORD, LITRYN_PUBLISHING_HYPHENATE_BEFORE,
        LITRYN_PUBLISHING_HYPHENATE_AFTER, LITRYN_PUBLISHING_HYPHENATE_LIMIT};
    unsigned *const into[] = {&out->hyphenate_min_word, &out->hyphenate_before,
                              &out->hyphenate_after, &out->hyphenate_limit};
    for (size_t k = 0; k < sizeof(counts) / sizeof(*counts); ++k)
    {
        const litryn_authored_handle value = values[counts[k]];
        if (!litryn_authored_handle_is_valid(value))
        {
            continue;
        }
        litryn_authored_origin at;
        TRY(litryn_publish_whole(c, value, &at));
        c->report.origin = at;
        litryn_quantity q = {0};
        TRY(litryn_publish_quantity(c, value, &q));
        const bool limit = counts[k] == LITRYN_PUBLISHING_HYPHENATE_LIMIT;
        const unsigned lowest = limit ? 0u : 1u;
        const unsigned highest = limit                                               ? UINT32_MAX
                                 : counts[k] == LITRYN_PUBLISHING_HYPHENATE_MIN_WORD ? 32u
                                                                                     : 16u;
        if (q.kind != LITRYN_QUANTITY_SCALAR || q.as.scalar.negative ||
            q.as.scalar.denominator != 1 || q.as.scalar.numerator < lowest ||
            (!limit && q.as.scalar.numerator > highest))
        {
            return hinted(c, at, LITRYN_PUBLISHING_HINT_HYPHENATE_RULE);
        }
        *into[k] = q.as.scalar.numerator > highest ? highest : (unsigned)q.as.scalar.numerator;
        out->specified |= 1u << counts[k];
    }
    const litryn_authored_handle capitals = values[LITRYN_PUBLISHING_HYPHENATE_CAPITALIZED];
    if (litryn_authored_handle_is_valid(capitals))
    {
        litryn_authored_origin at;
        TRY(litryn_publish_whole(c, capitals, &at));
        litryn_authored_node_info n;
        TRY(node(c, capitals, &n));
        if (n.kind != LITRYN_AUTHORED_BOOLEAN_LITERAL)
        {
            return hinted(c, at, LITRYN_PUBLISHING_HINT_HYPHENATE_RULE);
        }
        litryn_u32 boolean;
        TRY(litryn_authored_result_scalar(c->authored, capitals, &boolean));
        out->hyphenate_capitals_whole = boolean == 0;
        out->specified |= 1u << LITRYN_PUBLISHING_HYPHENATE_CAPITALIZED;
    }
    const litryn_authored_handle zone = values[LITRYN_PUBLISHING_HYPHENATE_ZONE];
    if (litryn_authored_handle_is_valid(zone))
    {
        litryn_authored_origin at;
        TRY(litryn_publish_whole(c, zone, &at));
        c->report.origin = at;
        /* A length of zero or more, absolute or an em, which layout resolves against the
         * paragraph's own font size. */
        litryn_quantity_evaluation e;
        TRY(litryn_publish_evaluate_field(c, zone, &e));
        if (e.outcome != LITRYN_QUANTITY_EVALUATED)
        {
            return litryn_publish_named_refusal(c, &e);
        }
        TRY(litryn_publish_value_bound(c, &e));
        const litryn_quantity q = e.value;
        if (q.kind != LITRYN_QUANTITY_LENGTH || q.as.length.absolute.negative ||
            q.as.length.em.negative || (q.as.length.em.numerator && q.as.length.absolute.numerator))
        {
            return hinted(c, at, LITRYN_PUBLISHING_HINT_HYPHENATE_RULE);
        }
        out->hyphenate_zone = q.as.length;
        out->specified |= 1u << LITRYN_PUBLISHING_HYPHENATE_ZONE;
    }
    return LITRYN_OK;
}

/* The paragraph-class values a style declares, by field; the caller located their bindings. */
litryn_result litryn_publish_paragraph_style(collector *c, const litryn_authored_handle *values,
                                             litryn_publishing_style *style)
{
    litryn_publishing_paragraph *out = &style->paragraph;
    for (size_t i = 0; i < LITRYN_PUBLISHING_PARAGRAPH_LENGTHS; ++i)
    {
        if (litryn_authored_handle_is_valid(values[i]))
        {
            /* Leading and the space before and after may be relative (LANGUAGE §6): `1.4em`
             * resolves against each paragraph's own font size, inherited as written. Never
             * negative; leading above zero. */
            litryn_quantity q = {0};
            TRY(litryn_publish_relative_quantity(c, values[i], &q));
            if (q.kind != LITRYN_QUANTITY_LENGTH || q.as.length.absolute.negative ||
                q.as.length.em.negative ||
                (i == LITRYN_PUBLISHING_LEADING && !q.as.length.absolute.numerator &&
                 !q.as.length.em.numerator))
            {
                return inadmissible(c);
            }
            out->lengths[i] = q.as.length;
            out->specified |= 1u << i;
        }
    }
    if (litryn_authored_handle_is_valid(values[LITRYN_PUBLISHING_BREAK_BEFORE]))
    {
        const litryn_authored_handle value = values[LITRYN_PUBLISHING_BREAK_BEFORE];
        litryn_authored_node_info n;
        TRY(node(c, value, &n));
        if (n.kind == LITRYN_AUTHORED_SENTINEL_LITERAL)
        {
            litryn_u32 sentinel;
            TRY(litryn_authored_result_scalar(c->authored, value, &sentinel));
            if (sentinel != LITRYN_AUTHORED_SENTINEL_NONE)
            {
                return refuse(c, LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_VALUE_KIND);
            }
        }
        else
        {
            const char *name = "";
            TRY(litryn_publish_symbol(c, value, &name));
            /* A word past `none`, which is the sentinel read above. */
            out->break_before = 0;
            for (unsigned k = 1; k < PARAGRAPH_BREAKS && !out->break_before; ++k)
            {
                out->break_before = strcmp(name, paragraph_break_names[k]) ? 0U : k;
            }
            if (!out->break_before)
            {
                return refuse(c, LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_VALUE_KIND);
            }
        }
        out->specified |= 1u << LITRYN_PUBLISHING_BREAK_BEFORE;
    }
    if (litryn_authored_handle_is_valid(values[LITRYN_PUBLISHING_KEEP_WITH_NEXT]))
    {
        /* A line count (LANGUAGE §6), any whole number. */
        TRY(litryn_publish_integer(c, values[LITRYN_PUBLISHING_KEEP_WITH_NEXT], UINT_MAX,
                                   &out->keep_with_next));
        out->specified |= 1u << LITRYN_PUBLISHING_KEEP_WITH_NEXT;
    }
    if (litryn_authored_handle_is_valid(values[LITRYN_PUBLISHING_KEEP_TOGETHER]))
    {
        TRY(litryn_publish_flag(c, values[LITRYN_PUBLISHING_KEEP_TOGETHER], &out->keep_together));
        out->specified |= 1u << LITRYN_PUBLISHING_KEEP_TOGETHER;
    }
    if (litryn_authored_handle_is_valid(values[LITRYN_PUBLISHING_INDENT_AFTER]))
    {
        TRY(litryn_publish_flag(c, values[LITRYN_PUBLISHING_INDENT_AFTER], &out->indent_after));
        out->specified |= 1u << LITRYN_PUBLISHING_INDENT_AFTER;
    }
    if (litryn_authored_handle_is_valid(values[LITRYN_PUBLISHING_BALANCE_LINES]))
    {
        TRY(litryn_publish_flag(c, values[LITRYN_PUBLISHING_BALANCE_LINES], &out->balance_lines));
        out->specified |= 1u << LITRYN_PUBLISHING_BALANCE_LINES;
    }
    if (litryn_authored_handle_is_valid(values[LITRYN_PUBLISHING_HYPHENATE_ACROSS]))
    {
        /* `true`, `false` or `spread` (LANGUAGE §6). */
        const litryn_authored_handle value = values[LITRYN_PUBLISHING_HYPHENATE_ACROSS];
        litryn_authored_node_info n;
        TRY(node(c, value, &n));
        const char *name = "";
        if (n.kind == LITRYN_AUTHORED_SYMBOL)
        {
            TRY(litryn_publish_symbol(c, value, &name));
        }
        bool across = true;
        if (strcmp(name, "spread"))
        {
            TRY(litryn_publish_flag(c, value, &across));
        }
        const char *const written = !strcmp(name, "spread") ? name : across ? "true" : "false";
        unsigned k = 0;
        while (strcmp(written, hyphenate_across_names[k]))
        {
            ++k; /* Each of the three is one of the table's. */
        }
        out->hyphenate_across = (unsigned char)k;
        out->specified |= 1u << LITRYN_PUBLISHING_HYPHENATE_ACROSS;
    }
    for (size_t i = LITRYN_PUBLISHING_ORPHANS; i <= LITRYN_PUBLISHING_WIDOWS; ++i)
    {
        if (litryn_authored_handle_is_valid(values[i]))
        {
            TRY(litryn_publish_integer(
                c, values[i], 8, i == LITRYN_PUBLISHING_ORPHANS ? &out->orphans : &out->widows));
            out->specified |= 1u << i;
        }
    }
    /* Indents (LANGUAGE §4): absolute lengths, the first one signed. */
    static const unsigned indents[] = {LITRYN_PUBLISHING_START_INDENT,
                                       LITRYN_PUBLISHING_FIRST_INDENT,
                                       LITRYN_PUBLISHING_END_INDENT};
    for (size_t k = 0; k < sizeof(indents) / sizeof(*indents); ++k)
    {
        const unsigned field = indents[k];
        if (litryn_authored_handle_is_valid(values[field]))
        {
            litryn_quantity_length *into =
                field == LITRYN_PUBLISHING_START_INDENT   ? &out->start_indent
                : field == LITRYN_PUBLISHING_FIRST_INDENT ? &out->first_indent
                                                          : &out->end_indent;
            litryn_quantity q = {0};
            TRY(litryn_publish_relative_quantity(c, values[field], &q));
            /* An indent may be in em (LANGUAGE §6), of the paragraph's own font size; a
             * first indent's two parts take one sign. */
            const litryn_quantity_length l = q.as.length;
            const bool negative =
                (l.absolute.negative && l.absolute.numerator) || (l.em.negative && l.em.numerator);
            if (q.kind != LITRYN_QUANTITY_LENGTH ||
                (negative && field != LITRYN_PUBLISHING_FIRST_INDENT) ||
                (negative && l.absolute.numerator && l.em.numerator &&
                 l.absolute.negative != l.em.negative))
            {
                litryn_authored_origin at;
                TRY(litryn_publish_whole(c, values[field], &at));
                return hinted(c, at, LITRYN_PUBLISHING_HINT_INDENT);
            }
            *into = q.as.length;
            out->specified |= 1u << field;
        }
    }
    if (litryn_authored_handle_is_valid(values[LITRYN_PUBLISHING_TAB_SIZE]))
    {
        TRY(litryn_publish_length(c, values[LITRYN_PUBLISHING_TAB_SIZE], &out->tab_size));
        if (!out->tab_size.absolute.numerator)
        {
            return inadmissible(c); /* A size of nothing places no stop. */
        }
        out->specified |= 1u << LITRYN_PUBLISHING_TAB_SIZE;
    }
    if (litryn_authored_handle_is_valid(values[LITRYN_PUBLISHING_TAB_STOPS]))
    {
        TRY(litryn_publish_tab_stops(c, values[LITRYN_PUBLISHING_TAB_STOPS], out));
        out->specified |= 1u << LITRYN_PUBLISHING_TAB_STOPS;
    }
    /* A drop cap (LANGUAGE §4): 1 to 10 lines deep, of 1 to 8 letters, in a named style. */
    for (size_t i = LITRYN_PUBLISHING_DROP_CAP; i <= LITRYN_PUBLISHING_DROP_CAP_LETTERS; ++i)
    {
        if (litryn_authored_handle_is_valid(values[i]))
        {
            unsigned *field =
                i == LITRYN_PUBLISHING_DROP_CAP ? &out->drop_cap : &out->drop_cap_letters;
            const unsigned most = i == LITRYN_PUBLISHING_DROP_CAP ? 10 : 8;
            litryn_quantity q = {0};
            TRY(litryn_publish_quantity(c, values[i], &q));
            if (q.kind != LITRYN_QUANTITY_SCALAR || q.as.scalar.negative ||
                q.as.scalar.denominator != 1 || !q.as.scalar.numerator ||
                q.as.scalar.numerator > most)
            {
                litryn_authored_origin at;
                TRY(litryn_publish_whole(c, values[i], &at));
                return hinted(c, at, LITRYN_PUBLISHING_HINT_DROP_CAP);
            }
            *field = (unsigned)q.as.scalar.numerator;
            out->specified |= 1u << i;
        }
    }
    if (litryn_authored_handle_is_valid(values[LITRYN_PUBLISHING_DROP_CAP_STYLE]))
    {
        TRY(litryn_publish_paragraph_style_name(c, values[LITRYN_PUBLISHING_DROP_CAP_STYLE],
                                                &out->drop_cap_style));
        out->specified |= 1u << LITRYN_PUBLISHING_DROP_CAP_STYLE;
    }
    /* A span (LANGUAGE §4): `all` its frame's columns, or 2 or more of them. */
    if (litryn_authored_handle_is_valid(values[LITRYN_PUBLISHING_SPAN]))
    {
        const litryn_authored_handle value = values[LITRYN_PUBLISHING_SPAN];
        litryn_authored_node_info n;
        TRY(node(c, value, &n));
        unsigned span = 0;
        const char *name = "";
        if (n.kind == LITRYN_AUTHORED_SYMBOL)
        {
            TRY(litryn_publish_symbol(c, value, &name));
        }
        if (!strcmp(name, "all"))
        {
            span = LITRYN_PUBLISHING_SPAN_ALL;
        }
        else /* A number, written or through a shared value. */
        {
            litryn_quantity q = {0};
            TRY(litryn_publish_quantity(c, value, &q));
            span = q.kind == LITRYN_QUANTITY_SCALAR && !q.as.scalar.negative &&
                           q.as.scalar.denominator == 1 && q.as.scalar.numerator >= 2 &&
                           q.as.scalar.numerator <= LITRYN_PUBLISHING_COLUMNS_MAX
                       ? (unsigned)q.as.scalar.numerator
                       : 0;
        }
        if (!span)
        {
            litryn_authored_origin at;
            TRY(litryn_publish_whole(c, value, &at));
            return hinted(c, at, LITRYN_PUBLISHING_HINT_SPAN);
        }
        out->span = span;
        out->specified |= 1u << LITRYN_PUBLISHING_SPAN;
    }
    /* On the baseline grid (LANGUAGE §4): true or false. */
    if (litryn_authored_handle_is_valid(values[LITRYN_PUBLISHING_BASELINE_GRID_ALIGN]))
    {
        const litryn_authored_handle value = values[LITRYN_PUBLISHING_BASELINE_GRID_ALIGN];
        litryn_authored_node_info n;
        TRY(node(c, value, &n));
        if (n.kind != LITRYN_AUTHORED_BOOLEAN_LITERAL)
        {
            litryn_authored_origin at;
            TRY(litryn_publish_whole(c, value, &at));
            return hinted(c, at, LITRYN_PUBLISHING_HINT_BASELINE_GRID);
        }
        litryn_u32 boolean;
        TRY(litryn_authored_result_scalar(c->authored, value, &boolean));
        out->baseline_grid_align = boolean != 0;
        out->specified |= 1u << LITRYN_PUBLISHING_BASELINE_GRID_ALIGN;
    }
    /* Lanes (LANGUAGE §4): 2 or more, a nonnegative length or em apart. */
    for (size_t i = LITRYN_PUBLISHING_SPLIT; i <= LITRYN_PUBLISHING_SPLIT_GUTTER; ++i)
    {
        if (!litryn_authored_handle_is_valid(values[i]))
        {
            continue;
        }
        /* The gutter may be an em, which layout resolves against the paragraph's font size. */
        litryn_quantity_evaluation e;
        TRY(litryn_publish_evaluate_field(c, values[i], &e));
        if (e.outcome != LITRYN_QUANTITY_EVALUATED)
        {
            return litryn_publish_named_refusal(c, &e);
        }
        TRY(litryn_publish_value_bound(c, &e));
        const litryn_quantity q = e.value;
        const bool lanes = i == LITRYN_PUBLISHING_SPLIT;
        if (lanes ? q.kind != LITRYN_QUANTITY_SCALAR || q.as.scalar.negative ||
                        q.as.scalar.denominator != 1 || q.as.scalar.numerator < 2 ||
                        q.as.scalar.numerator > LITRYN_PUBLISHING_COLUMNS_MAX
                  : q.kind != LITRYN_QUANTITY_LENGTH || q.as.length.absolute.negative ||
                        q.as.length.em.negative)
        {
            litryn_authored_origin at;
            TRY(litryn_publish_whole(c, values[i], &at));
            return hinted(c, at, LITRYN_PUBLISHING_HINT_SPLIT);
        }
        if (lanes)
        {
            out->split = (unsigned)q.as.scalar.numerator;
        }
        else
        {
            out->split_gutter = q.as.length;
        }
        out->specified |= 1u << i;
    }
    if (litryn_authored_handle_is_valid(values[LITRYN_PUBLISHING_FIRST_LINE_STYLE]))
    {
        TRY(litryn_publish_paragraph_style_name(c, values[LITRYN_PUBLISHING_FIRST_LINE_STYLE],
                                                &out->first_line_style));
        out->specified |= 1u << LITRYN_PUBLISHING_FIRST_LINE_STYLE;
    }
    if (litryn_authored_handle_is_valid(values[LITRYN_PUBLISHING_MARKER]))
    {
        /* A list item's marker (LANGUAGE §6): a string, "•" or "–", of 1 to 15 bytes. */
        const litryn_authored_handle value = values[LITRYN_PUBLISHING_MARKER];
        litryn_authored_origin at;
        TRY(litryn_publish_whole(c, value, &at));
        litryn_authored_node_info n;
        TRY(node(c, value, &n));
        bool valid = false;
        if (n.kind == LITRYN_AUTHORED_STRING_LITERAL && !n.flags && !n.issue_count)
        {
            litryn_vector text = {0};
            TRY(litryn_vector_init(&text, c->model->allocator, 1, 1));
            size_t read = 0;
            bool decoded = false;
            const litryn_result r =
                litryn_authored_decode_string(c->model->source, c->model->id, c->authored, value,
                                              &c->budget, &text, &read, &decoded);
            valid = r == LITRYN_OK && decoded && text.length && text.length < sizeof(out->marker) &&
                    litryn_presentation_valid_text(text.data, text.length, false, NULL);
            if (valid)
            {
                memcpy(out->marker, text.data, text.length);
                out->marker[text.length] = 0;
            }
            litryn_vector_destroy(&text);
            TRY(r);
            if (!decoded)
            {
                TRY(malformed_value(c, value));
            }
        }
        if (!valid)
        {
            return hinted(c, at, LITRYN_PUBLISHING_HINT_MARKER);
        }
        out->specified |= 1u << LITRYN_PUBLISHING_MARKER;
    }
    if (litryn_authored_handle_is_valid(values[LITRYN_PUBLISHING_MARKER_GAP]))
    {
        /* An em, which layout resolves against the item's font size. */
        const litryn_authored_handle value = values[LITRYN_PUBLISHING_MARKER_GAP];
        litryn_quantity_evaluation e;
        TRY(litryn_publish_evaluate_field(c, value, &e));
        if (e.outcome != LITRYN_QUANTITY_EVALUATED)
        {
            return litryn_publish_named_refusal(c, &e);
        }
        TRY(litryn_publish_value_bound(c, &e));
        const litryn_quantity q = e.value;
        litryn_authored_origin at;
        TRY(litryn_publish_whole(c, value, &at));
        if (q.kind != LITRYN_QUANTITY_LENGTH || q.as.length.absolute.negative ||
            q.as.length.em.negative)
        {
            return hinted(c, at, LITRYN_PUBLISHING_HINT_MARKER);
        }
        out->marker_gap = q.as.length;
        out->specified |= 1u << LITRYN_PUBLISHING_MARKER_GAP;
    }
    TRY(hyphenation_rules(c, values, out));
    return LITRYN_OK;
}

/* The comma that leaves with a removed option of an argument list: the one after it, else the
 * one before it; SIZE_MAX when neither exists. Refuses an option not followed by `,` or `)`. */
litryn_result litryn_publish_option_comma(const litryn_source *source, litryn_u64 revision,
                                          litryn_authored_origin list,
                                          litryn_authored_origin binding, size_t *comma)
{
    litryn_parser_cursor cursor;
    TRY(litryn_parser_cursor_init(source, revision, &cursor));
    TRY(litryn_parser_cursor_seek(&cursor, binding.start + binding.length));
    TRY(litryn_publish_frame_trivia(&cursor));
    const size_t end = list.start + list.length - 1;
    if (cursor.position < end && litryn_parser_peek(&cursor, 0) == ',')
    {
        *comma = cursor.position;
        return LITRYN_OK;
    }
    if (cursor.position != end)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *comma = SIZE_MAX;
    unsigned char held[64];
    const size_t span =
        binding.start - list.start < sizeof(held) ? binding.start - list.start : sizeof(held);
    TRY(litryn_source_copy(source, revision, binding.start - span, span, held));
    for (size_t i = span; i-- > 0;)
    {
        if (held[i] != ' ' && held[i] != '\t' && held[i] != '\r' && held[i] != '\n')
        {
            *comma = held[i] == ',' ? binding.start - span + i : SIZE_MAX;
            break;
        }
    }
    return LITRYN_OK;
}

static litryn_result flat_comma(collector *c, litryn_authored_origin list,
                                litryn_authored_origin binding, size_t *comma)
{
    /* In the bytes of the file declaring it: an included file's style is read in its own. */
    const litryn_source *own =
        litryn_authored_result_origin_source(c->authored, &binding, c->model->id, c->model->source);
    if (!own || list.source_entry != binding.source_entry)
    {
        return refuse(c, LITRYN_PUBLISHING_STRUCTURE, LITRYN_PUBLISHING_HINT_FORM);
    }
    const litryn_result r =
        litryn_publish_option_comma(own, litryn_source_revision(own), list, binding, comma);
    return r == LITRYN_ERROR_INVALID_ARGUMENT
               ? refuse(c, LITRYN_PUBLISHING_STRUCTURE, LITRYN_PUBLISHING_HINT_FORM)
               : r;
}

/* `for: \heading(level: 2)`: the command a style styles by default and the identifying options
 * that select among its elements (LANGUAGE §6). Lowering made the call a selector, never an
 * element. Only identifying options are admitted; a target that is not yet styled this way is
 * refused where it is written rather than ignored. */
static litryn_result style_selector(collector *c, litryn_authored_handle h,
                                    litryn_publishing_style *s)
{
    litryn_authored_node_info n;
    TRY(node(c, h, &n));
    TRY(litryn_publish_whole(c, h, &s->for_origin));
    c->report.origin = s->for_origin;
    if (n.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        return refuse(c, LITRYN_PUBLISHING_STRUCTURE, LITRYN_PUBLISHING_HINT_FORM);
    }
    const char *command = "";
    TRY(litryn_publish_name(c, h, &command));

    /* Each target with the identifying options it admits. */
    static const struct
    {
        const char *command;
        bool level, kind;
    } targets[] = {{"heading", true, false},
                   {"list", true, true},
                   /* An item is more specific than its list (litryn_publishing_for_styles). */
                   {"item", false, false},
                   /* Emphasis and importance: their native looks below every declared style. */
                   {"emph", false, false},
                   {"strong", false, false},
                   {"caption", false, false},
                   {"link", false, false},
                   {"verb", false, false},
                   {"verbatim", false, false},
                   {"contents", true, false},
                   {"quote", false, false},
                   {"title", false, false},
                   {"author", false, false},
                   {"figure", false, true},
                   {"footnote", false, false},
                   {"endnote", false, false},
                   {"equation", false, false},
                   /* Options, not commands: a page's header and footer (LANGUAGE §7). */
                   {"header", false, false},
                   {"footer", false, false},
                   /* Objects (LANGUAGE §6): matched by name alone, their object style. */
                   {"frame", false, false},
                   {"rectangle", false, false},
                   {"ellipse", false, false},
                   {"line", false, false},
                   {"path", false, false},
                   {"union", false, false},
                   {"intersect", false, false},
                   {"subtract", false, false},
                   {"group", false, false},
                   {"image", false, false},
                   /* A table and its rows (LANGUAGE §8): their box and their text's settings. */
                   {"table", false, false},
                   {"row", false, false},
                   {"cell", false, false}};

    size_t t = 0;
    while (t < sizeof(targets) / sizeof(*targets) && strcmp(targets[t].command, command))
    {
        ++t;
    }
    if (t == sizeof(targets) / sizeof(*targets))
    {
        return hinted(c, s->for_origin, LITRYN_PUBLISHING_HINT_SELECTOR_TARGET);
    }
    memcpy(s->for_command, command, strlen(command) + 1);
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        litryn_authored_entry e;
        litryn_authored_node_info target;
        TRY(litryn_authored_result_entry(c->authored, h, i, &e));
        if (omitted(c, e.target))
        {
            continue; /* Left out: as if not written. */
        }
        TRY(node(c, e.target, &target));
        if (e.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT || target.kind != LITRYN_AUTHORED_BINDING)
        {
            return refuse(c, LITRYN_PUBLISHING_STRUCTURE, LITRYN_PUBLISHING_HINT_FORM);
        }
        litryn_authored_handle value;
        TRY(litryn_publish_binding_value(c, e, LITRYN_AUTHORED_ENTRY_ARGUMENT, &value));
        const char *key = "";
        TRY(litryn_publish_name(c, e.target, &key));
        litryn_authored_origin spelled;
        TRY(litryn_publish_whole(c, e.target, &spelled));
        if (!strcmp(key, "level") && targets[t].level && !s->for_level)
        {
            litryn_quantity q = {0};
            litryn_authored_origin at;
            TRY(litryn_publish_whole(c, value, &at));
            c->report.origin = at;
            TRY(litryn_publish_quantity(c, value, &q));
            if (q.kind != LITRYN_QUANTITY_SCALAR || q.as.scalar.negative ||
                q.as.scalar.denominator != 1 || q.as.scalar.numerator < 1 ||
                q.as.scalar.numerator > 6)
            {
                return hinted(c, at, LITRYN_PUBLISHING_HINT_SELECTOR_VALUE);
            }
            s->for_level = (unsigned)q.as.scalar.numerator;
        }
        else if (!strcmp(key, "kind") && targets[t].kind && !s->for_kind[0])
        {
            litryn_authored_origin at;
            TRY(litryn_publish_whole(c, value, &at));
            c->report.origin = spelled;
            TRY(litryn_publish_symbol(c, value, &s->for_kind));
            if (!strcmp(command, "list") && strcmp(s->for_kind, "bulleted") != 0 &&
                strcmp(s->for_kind, "numbered") != 0)
            {
                return hinted(c, at, LITRYN_PUBLISHING_HINT_VALUE_KIND);
            }
            if (!strcmp(command, "figure") && !strcmp(s->for_kind, "figure"))
            {
                s->for_kind = ""; /* The default kind: as `for: \\figure` alone, specificity 0. */
                continue;
            }
        }
        else
        {
            /* Not an identifying option of this command (or written twice). */
            return hinted(c, spelled, LITRYN_PUBLISHING_HINT_SELECTOR_OPTION);
        }
        ++s->specificity;
    }
    return LITRYN_OK;
}

static litryn_result style_box(collector *c, litryn_authored_handle h,
                               const litryn_authored_handle box[LITRYN_PUBLISHING_BOX_PROPERTIES],
                               litryn_publishing_style *s)
{
    TRY(litryn_publish_frame_paint(c, h, box, NULL, NULL, SIZE_MAX, SIZE_MAX, &s->paint_box, NULL));
    if (litryn_authored_handle_is_valid(box[LITRYN_PUBLISHING_BOX_INSET]))
    {
        litryn_publishing_edges sides;
        litryn_authored_origin origins[4] = {0};
        bool record = false;
        c->report.origin = s->box_values[LITRYN_PUBLISHING_BOX_INSET];
        /* Written in place or named with \\let (LANGUAGE §3), read as typography reads it. */
        litryn_authored_handle inset;
        TRY(litryn_publish_named_record(c, box[LITRYN_PUBLISHING_BOX_INSET], &inset));
        TRY(litryn_publish_insets(c, inset, &sides, origins, &record));
        if (sides.set & 0x30u)
        {
            return hinted(c, s->box_values[LITRYN_PUBLISHING_BOX_INSET],
                          LITRYN_PUBLISHING_HINT_INSETS);
        }
    }
    const litryn_authored_handle width = box[LITRYN_PUBLISHING_BOX_WIDTH];
    if (litryn_authored_handle_is_valid(width))
    {
        litryn_authored_node_info n;
        TRY(node(c, width, &n));
        bool valid = false;
        const char *word = "";
        if (n.kind == LITRYN_AUTHORED_SYMBOL)
        {
            TRY(litryn_publish_name(c, width, &word));
            valid = !strcmp(word, "column") || !strcmp(word, "text");
        }
        if (!valid)
        {
            /* A length, or a shared value's name holding one. */
            c->report.origin = s->box_values[LITRYN_PUBLISHING_BOX_WIDTH];
            litryn_quantity q = {0};
            const litryn_result read = litryn_publish_quantity(c, width, &q);
            if (read == LITRYN_ERROR_INVALID_ARGUMENT &&
                c->report.outcome != LITRYN_PUBLISHING_READY)
            {
                return hinted(c, s->box_values[LITRYN_PUBLISHING_BOX_WIDTH],
                              LITRYN_PUBLISHING_HINT_BOX_WIDTH);
            }
            TRY(read);
            valid = q.kind == LITRYN_QUANTITY_LENGTH && !q.as.length.absolute.negative &&
                    q.as.length.absolute.numerator && !q.as.length.em.numerator;
        }
        if (!valid)
        {
            return hinted(c, s->box_values[LITRYN_PUBLISHING_BOX_WIDTH],
                          LITRYN_PUBLISHING_HINT_BOX_WIDTH);
        }
    }
    return LITRYN_OK;
}

/* Whether `for: \\command` styles an element taking `indent-after` (LANGUAGE §4). */
static bool indent_after_command(const char *command)
{
    static const char *const takers[] = {"heading",  "block",    "quote",   "title",
                                         "author",   "list",     "figure",  "table",
                                         "equation", "verbatim", "contents"};
    for (size_t i = 0; i < sizeof(takers) / sizeof(*takers); ++i)
    {
        if (!strcmp(command, takers[i]))
        {
            return true;
        }
    }
    return false;
}

/* A binding's name when it is one plain segment, else "". */
litryn_result litryn_publish_option_key(collector *c, litryn_authored_handle binding,
                                        const char **out)
{
    bool simple = false;
    *out = "";
    TRY(litryn_publish_simple_name(c, binding, out, &simple));
    if (!simple)
    {
        *out = "";
    }
    return LITRYN_OK;
}

/* LANGUAGE §6: a style setting an identifying or element-only option is an error, located at
 * that option; `id` is the style's own subject, read by `fields`. */
static litryn_result style_option_classes(collector *c, litryn_authored_handle h)
{
    litryn_authored_node_info call;
    TRY(node(c, h, &call));
    for (size_t i = 0; i < call.entry_count; ++i)
    {
        litryn_authored_entry entry;
        litryn_authored_node_info target;
        TRY(litryn_authored_result_entry(c->authored, h, i, &entry));
        if (omitted(c, entry.target))
        {
            continue; /* Left out: as if not written. */
        }
        TRY(node(c, entry.target, &target));
        if (entry.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT || target.kind != LITRYN_AUTHORED_BINDING)
        {
            continue;
        }
        const char *key = "";
        TRY(litryn_publish_option_key(c, entry.target, &key));
        if (key[0] && strcmp(key, "id") &&
            litryn_option_class_of((const unsigned char *)key, strlen(key)) != LITRYN_OPTION_OTHER)
        {
            litryn_authored_origin spelled;
            TRY(litryn_publish_whole(c, entry.target, &spelled));
            return hinted(c, spelled, LITRYN_PUBLISHING_HINT_STYLE_OPTION_CLASS);
        }
    }
    return LITRYN_OK;
}

bool litryn_publishing_property_inherits(const char *name)
{
    const litryn_property_class kind =
        litryn_property_class_of((const unsigned char *)name, strlen(name));
    if (kind != LITRYN_PROPERTY_PARAGRAPH)
    {
        return kind == LITRYN_PROPERTY_TEXT || kind == LITRYN_PROPERTY_COMPOSITION;
    }
    for (unsigned field = 0; field < LITRYN_PUBLISHING_PARAGRAPH_FIELDS; ++field)
    {
        if (!strcmp(style_paragraph_names[field], name))
        {
            return !(LITRYN_PUBLISHING_PARAGRAPH_OWN & (1u << field));
        }
    }
    return false;
}

bool litryn_publishing_document_option(const char *name)
{
    static const char *const options[] = {"reading-order",
                                          "size",
                                          "width",
                                          "height",
                                          "margin",
                                          "bleed",
                                          "slug",
                                          "paper",
                                          "columns",
                                          "gutter",
                                          "decorations",
                                          "header",
                                          "footer",
                                          "column-rule",
                                          "layers",
                                          "default-layer",
                                          "binding",
                                          "numbering",
                                          "first-page",
                                          "title",
                                          "author",
                                          "description",
                                          "keywords",
                                          "date",
                                          "non-printing",
                                          "cmyk-profile",
                                          "baseline-grid",
                                          "baseline-grid-start",
                                          "hyphenate-exceptions",
                                          "footnote-rule",
                                          "footnote-space",
                                          "style"};
    for (size_t i = 0; i < sizeof(options) / sizeof(options[0]); ++i)
    {
        if (!strcmp(options[i], name))
        {
            return true;
        }
    }
    return false;
}

/* Every dotted name `h` holds reads a library or a record (LANGUAGE §12, "Names"): one whose first
 * segment names neither a held `\\use` nor a value is no shared value (3029), located at that
 * name, so that its option is left out (LANGUAGE "Problems and their stand-ins") and a missing
 * library's names stand in at each use. */
static litryn_result qualified_names_held(collector *c, litryn_authored_handle h)
{
    litryn_authored_node_info n;
    TRY(node(c, h, &n));
    if (n.kind == LITRYN_AUTHORED_SYMBOL)
    {
        litryn_authored_name written;
        size_t count;
        TRY(litryn_authored_result_name(c->authored, h, &written));
        TRY(litryn_authored_result_name_segment_count(c->authored, written, &count));
        if (count < 2)
        {
            return LITRYN_OK;
        }
        const char *spelled = "";
        TRY(litryn_publish_held_segments(c, written, count, &spelled));
        const size_t first = (size_t)(strchr(spelled, '.') - spelled);
        const litryn_publishing_use *uses = c->model->uses.data;
        for (size_t i = 0; i < c->model->uses.length; ++i)
        {
            if (!strncmp(uses[i].library, spelled, first) && !uses[i].library[first])
            {
                return LITRYN_OK;
            }
        }
        if (litryn_publish_value_called(c, spelled, first) != SIZE_MAX)
        {
            return LITRYN_OK;
        }
        litryn_authored_origin at;
        TRY(litryn_publish_whole(c, h, &at));
        return hinted(c, at, LITRYN_PUBLISHING_HINT_VALUE_UNKNOWN);
    }
    for (size_t i = 0; i < n.child_count; ++i)
    {
        litryn_authored_handle child;
        TRY(litryn_authored_result_child(c->authored, h, i, &child));
        TRY(qualified_names_held(c, child));
    }
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        litryn_authored_entry entry;
        TRY(litryn_authored_result_entry(c->authored, h, i, &entry));
        if (!omitted(c, entry.target))
        {
            TRY(qualified_names_held(c, entry.target));
        }
    }
    return LITRYN_OK;
}

/* A `\\style` declaration `h`, or with `document` the `\\document` call `h`, which is the
 * document's style (LANGUAGE §6): its properties that inherit, built on the style its `style:`
 * (`document_base`) names; its other options are the document's own. */
litryn_result litryn_publish_style_row(collector *c, litryn_authored_handle h, bool document,
                                       litryn_authored_handle document_base)
{
    litryn_authored_handle v[96];
    if (document)
    {
        v[0] = v[2] = litryn_authored_handle_null();
        v[1] = document_base;
    }
    else
    {
        TRY(style_option_classes(c, h));
        const char *names[96] = {"*id", "base", "for"};
        size_t count = 3;
        for (litryn_property_class kind = LITRYN_PROPERTY_TEXT; kind <= LITRYN_PROPERTY_OBJECT;
             ++kind)
        {
            for (size_t i = 0; litryn_property_name(kind, i) && count < 96; ++i)
            {
                names[count++] = litryn_property_name(kind, i);
            }
        }
        TRY(litryn_publish_fields(c, h, names, count, 0, v));
    }
    if (!document && !litryn_authored_handle_is_valid(v[0]) &&
        !litryn_authored_handle_is_valid(v[2]))
    {
        litryn_authored_origin call;
        TRY(litryn_publish_whole(c, h, &call));
        return hinted(c, call, LITRYN_PUBLISHING_HINT_STYLE_NAME);
    }
    litryn_publishing_style s = {.id = "",
                                 .base_id = "",
                                 .for_kind = "",
                                 .mark_style = "",
                                 .label_style = "",
                                 .base = SIZE_MAX,
                                 .call = h,
                                 .properties = litryn_authored_handle_null(),
                                 .composition = litryn_authored_handle_null()};
    for (size_t i = 0; i < LITRYN_PUBLISHING_PARAGRAPH_FIELDS; ++i)
    {
        s.paragraph_commas[i] = SIZE_MAX;
    }
    for (size_t i = 0; i < LITRYN_PRESENTATION_PROPERTY_COUNT; ++i)
    {
        s.property_commas[i] = SIZE_MAX;
    }
    for (size_t i = 0; i < LITRYN_PUBLISHING_BOX_PROPERTIES; ++i)
    {
        s.box_commas[i] = SIZE_MAX;
    }
    if (litryn_authored_handle_is_valid(v[0]))
    {
        TRY(litryn_publish_symbol(c, v[0], &s.id));
        TRY(litryn_publish_whole(c, v[0], &s.name_origin));
    }
    else if (document)
    {
        s.id = LITRYN_PUBLISHING_DOCUMENT_STYLE;
    }
    else
    {
        /* No name a source can spell: `#` and the declaration's place among the styles. */
        TRY(litryn_publish_held_numbered(c->model, "#", c->model->styles.length, &s.id));
    }
    if (litryn_authored_handle_is_valid(v[1]))
    {
        TRY(litryn_publish_qualified_symbol(c, v[1], &s.base_id));
        TRY(litryn_publish_whole(c, v[1], &s.base_origin));
    }
    if (litryn_authored_handle_is_valid(v[2]))
    {
        TRY(style_selector(c, v[2], &s));
    }
    TRY(litryn_publish_declaration_origins(c, h, &s.whole, &s.declaration));
    s.property_record = s.paragraph_record = s.whole;
    const char *const *paragraph_names = style_paragraph_names;
    litryn_authored_handle paragraph[LITRYN_PUBLISHING_PARAGRAPH_FIELDS];
    for (size_t i = 0; i < LITRYN_PUBLISHING_PARAGRAPH_FIELDS; ++i)
    {
        paragraph[i] = litryn_authored_handle_null();
    }
    litryn_authored_handle box[LITRYN_PUBLISHING_BOX_PROPERTIES];
    for (size_t i = 0; i < LITRYN_PUBLISHING_BOX_PROPERTIES; ++i)
    {
        box[i] = litryn_authored_handle_null();
    }
    bool has_paragraph = false;
    unsigned char reset_at = 0;
    litryn_authored_handle object[LITRYN_STYLE_OBJECT_OPTIONS];
    for (size_t i = 0; i < LITRYN_STYLE_OBJECT_OPTIONS; ++i)
    {
        object[i] = litryn_authored_handle_null();
    }
    litryn_authored_handle overprint = litryn_authored_handle_null();
    litryn_authored_node_info call;
    TRY(node(c, h, &call));
    for (size_t i = 0; i < call.entry_count; ++i)
    {
        litryn_authored_entry entry;
        TRY(litryn_authored_result_entry(c->authored, h, i, &entry));
        if (omitted(c, entry.target))
        {
            continue; /* Left out: as if not written. */
        }
        litryn_authored_node_info target;
        TRY(node(c, entry.target, &target));
        if (entry.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT || target.kind != LITRYN_AUTHORED_BINDING)
        {
            continue; /* The subject. */
        }
        litryn_authored_handle value;
        TRY(litryn_publish_binding_value(c, entry, LITRYN_AUTHORED_ENTRY_ARGUMENT, &value));
        const char *key = "";
        TRY(litryn_publish_name(c, entry.target, &key));
        const litryn_property_class kind =
            litryn_property_class_of((const unsigned char *)key, strlen(key));
        if (document &&
            (litryn_publishing_document_option(key) || !litryn_publishing_property_inherits(key)))
        {
            continue; /* The document's own option, or none it takes (document_configuration). */
        }
        if (!strcmp(key, "indent-after") && s.for_command[0] &&
            !indent_after_command(s.for_command))
        {
            /* Its element's own (LANGUAGE §4): never for: one without it. */
            litryn_authored_origin spelled;
            TRY(litryn_publish_whole(c, entry.target, &spelled));
            return hinted(c, spelled, LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION);
        }
        if (strcmp(key, "base") && strcmp(key, "for"))
        {
            TRY(qualified_names_held(c, value));
        }
        if (kind == LITRYN_PROPERTY_OBJECT && c->module)
        {
            /* A library's: read where it declares them (litryn_publish_style_object). */
            for (size_t k = 0; k < LITRYN_STYLE_OBJECT_OPTIONS; ++k)
            {
                object[k] = !strcmp(litryn_property_name(kind, k), key) ? value : object[k];
            }
        }
        if (!strcmp(key, "overprint"))
        {
            overprint = value; /* A text property a drawn shape reads as its own. */
        }
        if (kind == LITRYN_PROPERTY_UNKNOWN || kind == LITRYN_PROPERTY_OBJECT)
        {
            continue; /* `base`, read above; an object's properties, where each object is read. */
        }
        litryn_authored_origin binding;
        litryn_authored_origin spelled;
        size_t comma;
        TRY(litryn_publish_whole(c, entry.target, &binding));
        TRY(litryn_publish_whole(c, value, &spelled));
        TRY(flat_comma(c, s.whole, binding, &comma));
        if (kind == LITRYN_PROPERTY_TEXT)
        {
            const litryn_presentation_property property =
                litryn_presentation_property_name((const unsigned char *)key, strlen(key));
            s.property_bindings[property] = binding;
            s.property_values[property] = spelled;
            s.property_commas[property] = comma;
            s.property_specified |= 1u << property;
            litryn_authored_node_info value_info;
            TRY(node(c, value, &value_info));
            if (value_info.kind == LITRYN_AUTHORED_STRING_LITERAL && !value_info.flags &&
                !value_info.issue_count)
            {
                s.property_strings |= 1u << property;
            }
            s.properties = h;
        }
        else if (kind == LITRYN_PROPERTY_COUNTER && !strcmp(key, "reset-at"))
        {
            /* Where its counter restarts (LANGUAGE §8): `\\heading(level: k)` or `none`;
             * `page` waits for numbering by the page a mark is set on. */
            litryn_authored_node_info written;
            TRY(node(c, value, &written));
            unsigned reset = 0;
            if (written.kind == LITRYN_AUTHORED_SENTINEL_LITERAL)
            {
                litryn_u32 sentinel;
                TRY(litryn_authored_result_scalar(c->authored, value, &sentinel));
                reset = sentinel == LITRYN_AUTHORED_SENTINEL_NONE ? LITRYN_SEMANTIC_RESET_NONE : 0;
            }
            else if (written.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION && !written.flags &&
                     !written.issue_count && written.entry_count == 1)
            {
                const char *command = "";
                bool simple = false;
                TRY(litryn_publish_simple_name(c, value, &command, &simple));
                litryn_authored_entry level;
                litryn_authored_node_info level_binding;
                TRY(litryn_authored_result_entry(c->authored, value, 0, &level));
                TRY(node(c, level.target, &level_binding));
                const char *key_name = "";
                if (level_binding.kind == LITRYN_AUTHORED_BINDING)
                {
                    TRY(litryn_publish_option_key(c, level.target, &key_name));
                }
                if (simple && !strcmp(command, "heading") && !strcmp(key_name, "level"))
                {
                    litryn_authored_handle at;
                    TRY(litryn_publish_binding_value(c, level, LITRYN_AUTHORED_ENTRY_ARGUMENT,
                                                     &at));
                    litryn_quantity q = {0};
                    c->report.origin = spelled;
                    TRY(litryn_publish_quantity(c, at, &q));
                    reset = q.kind == LITRYN_QUANTITY_SCALAR && !q.as.scalar.negative &&
                                    q.as.scalar.denominator == 1 && q.as.scalar.numerator >= 1 &&
                                    q.as.scalar.numerator <= 6
                                ? (unsigned)q.as.scalar.numerator
                                : 0;
                }
            }
            if (!reset)
            {
                return hinted(c, spelled, LITRYN_PUBLISHING_HINT_RESET_AT);
            }
            reset_at = (unsigned char)reset;
            s.reset_at_origin = spelled;
            s.counter_bindings[1] = binding;
        }
        else if (kind == LITRYN_PROPERTY_COUNTER && !strcmp(key, "mark-style"))
        {
            /* The style of a note's reference mark (LANGUAGE §8), a declared style's name. */
            c->report.origin = spelled;
            TRY(litryn_publish_qualified_symbol(c, value, &s.mark_style));
            s.mark_style_origin = spelled;
            s.counter_bindings[2] = binding;
        }
        else if (kind == LITRYN_PROPERTY_COUNTER && !strcmp(key, "label-style"))
        {
            /* The style of a numbered element's label (LANGUAGE §8), a declared style's name. */
            c->report.origin = spelled;
            TRY(litryn_publish_qualified_symbol(c, value, &s.label_style));
            s.label_style_origin = spelled;
            s.counter_bindings[3] = binding;
        }
        else if (kind == LITRYN_PROPERTY_COUNTER && !strcmp(key, "label-separator"))
        {
            /* The text between a caption's label and its text (LANGUAGE §8). */
            TRY(litryn_publish_label_separator(c, value, spelled, &s.label_separator));
            s.label_separator_origin = spelled;
            s.counter_bindings[4] = binding;
        }
        else if (kind == LITRYN_PROPERTY_COUNTER)
        {
            /* `numbering:` for the elements the style applies to (LANGUAGE §8). */
            litryn_authored_node_info written;
            TRY(node(c, value, &written));
            bool valid = false;
            if (written.kind == LITRYN_AUTHORED_SENTINEL_LITERAL)
            {
                litryn_u32 sentinel;
                TRY(litryn_authored_result_scalar(c->authored, value, &sentinel));
                valid = sentinel == LITRYN_AUTHORED_SENTINEL_NONE;
                s.numbering.style = LITRYN_COUNTER_NONE;
            }
            else if (written.kind == LITRYN_AUTHORED_SYMBOL)
            {
                const char *named = "";
                TRY(litryn_publish_name(c, value, &named));
                valid = litryn_semantic_numbering_read(named, strlen(named), false, &s.numbering);
            }
            else if (written.kind == LITRYN_AUTHORED_STRING_LITERAL)
            {
                litryn_vector text = {0};
                TRY(litryn_vector_init(&text, c->model->allocator, 1, 1));
                size_t read = 0;
                bool decoded = false;
                litryn_result r =
                    litryn_authored_decode_string(c->model->source, c->model->id, c->authored,
                                                  value, &c->budget, &text, &read, &decoded);
                /* A placeholder the styled elements do not take, or a brace opening or
                 * closing none, is located at its bytes (LANGUAGE §8): a style for no kind may
                 * number a list. */
                const bool list = !s.for_command[0] || !strcmp(s.for_command, "list");
                size_t fault = 0;
                const size_t at =
                    r == LITRYN_OK && decoded
                        ? litryn_counter_format_fault(text.data, text.length,
                                                      list ? LITRYN_COUNTER_TAKES_LIST
                                                           : LITRYN_COUNTER_TAKES_ELEMENT,
                                                      &fault)
                        : text.length;
                litryn_authored_origin place = spelled;
                if (at < text.length || (r == LITRYN_OK && decoded && !text.length))
                {
                    r = litryn_authored_string_span(c->authored, value, at, fault, &place);
                    valid = false;
                }
                else
                {
                    valid =
                        r == LITRYN_OK && decoded &&
                        litryn_semantic_numbering_read(text.data, text.length, true, &s.numbering);
                }
                /* A format is held whole in the graph's names, however long. */
                r = valid ? held_name(c->model, s.numbering.format, s.numbering.length,
                                      &s.numbering.format)
                          : r;
                const bool format = r == LITRYN_OK && decoded && !valid;
                litryn_vector_destroy(&text);
                TRY(r);
                if (!decoded)
                {
                    TRY(malformed_value(c, value));
                }
                if (format)
                {
                    return hinted(c, place,
                                  list ? LITRYN_PUBLISHING_HINT_LIST_FORMAT
                                       : LITRYN_PUBLISHING_HINT_NUMBERING_FORMAT);
                }
            }
            if (!valid)
            {
                return hinted(c, spelled, LITRYN_PUBLISHING_HINT_COUNTER);
            }
            s.numbering_origin = spelled;
            s.counter_bindings[0] = binding;
        }
        else if (kind == LITRYN_PROPERTY_BOX)
        {
            size_t k = 0;
            while (strcmp(litryn_property_name(LITRYN_PROPERTY_BOX, k), key))
            {
                ++k; /* The registry named it. */
            }
            s.box_bindings[k] = binding;
            s.box_values[k] = spelled;
            s.box_commas[k] = comma;
            s.box_specified |= 1u << k;
            box[k] = value;
            s.properties = h; /* Typography reads the box from the style's own options. */
        }
        else if (kind == LITRYN_PROPERTY_PARAGRAPH)
        {
            size_t field = 0;
            while (strcmp(paragraph_names[field], key))
            {
                ++field; /* The registry and this table name the same fields. */
            }
            paragraph[field] = value;
            s.paragraph_bindings[field] = binding;
            s.paragraph_values[field] = spelled;
            s.paragraph_commas[field] = comma;
            has_paragraph = true;
        }
        else
        {
            s.composition = h;
        }
    }
    s.numbering.reset = reset_at;
    /* A figure's style holds its counter options; nothing sets a figure's text or paragraph yet. */
    if (!strcmp(s.for_command, "figure") &&
        (s.property_specified || has_paragraph || s.box_specified ||
         litryn_authored_handle_is_valid(s.composition)))
    {
        return hinted(c, s.for_origin, LITRYN_PUBLISHING_HINT_FIGURE_STYLE);
    }
    if (has_paragraph)
    {
        TRY(litryn_publish_paragraph_style(c, paragraph, &s));
    }
    if (s.box_specified)
    {
        TRY(style_box(c, h, box, &s));
    }
    if (c->module)
    {
        TRY(litryn_publish_style_object(c, h, object, overprint, box[LITRYN_PUBLISHING_BOX_INSET],
                                        &s));
    }
    return litryn_vector_append(&c->model->styles, &s, 1);
}

litryn_result litryn_publish_named_style(collector *c, litryn_authored_handle h)
{
    return litryn_publish_style_row(c, h, false, litryn_authored_handle_null());
}

/* Where an object refuses what its style gives it: its `style:`'s value, or the object itself when
 * a `for:` style gives it. */
litryn_result litryn_publish_style_at(collector *c, litryn_authored_handle h,
                                      litryn_authored_origin *at)
{
    litryn_authored_origin binding;
    TRY(litryn_publish_field_binding(c, h, "style", at, &binding));
    if (!at->length)
    {
        TRY(litryn_publish_whole(c, h, at));
    }
    return LITRYN_OK;
}
