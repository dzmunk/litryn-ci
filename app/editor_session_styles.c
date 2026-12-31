/* Commands on styles and composition: story, paragraph and character styles, written properties,
 * counted kinds, paragraph fields, formats, languages and composition settings. */
#include "authored_value.h"
#include "counter_format.h"
#include "document_config.h"
#include "editor_session_internal.h"
#include "library.h"
#include "litryn/vector.h"
#include "presentation_value.h"
#include "semantic_flow.h"
#include "source_edits.h"
#include <stdio.h>
#include <string.h>

static bool composition_admits(const litryn_composition_resolution *now,
                               litryn_composition_field field, long value, bool inherit);

/* The style a text owner's top scope resolves its composition through: its wrapping \\block's
 * subject, else its own `text-style:` (LANGUAGE §6); NULL for neither. */
static const char *scope_style(const litryn_publishing_story *t)
{
    return t->wrapper_style[0] ? t->wrapper_style : t->text_style[0] ? t->text_style : NULL;
}

/* A declared text owner's starting composition (LANGUAGE §6): its wrapping \\block's style
 * and own options over the story's and the document's, as a paragraph at the top of its text
 * resolves it; *out_story is its index. A frame's own text and another file's are refused, as
 * the story style's planner refuses them. */
static litryn_result story_composition_resolve(litryn_editor_session *s,
                                               const litryn_publishing *graph,
                                               const litryn_publishing_view *view, const char *id,
                                               const litryn_publishing_story **out_story,
                                               litryn_composition_resolution *out)
{
    size_t story = SIZE_MAX;
    for (size_t i = 0; i < view->single_story_count; ++i)
    {
        if (!strcmp(view->stories[i].id, id))
        {
            story = i;
        }
    }
    if (story == SIZE_MAX || view->stories[story].own || view->stories[story].text.source_entry)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_publishing_story *t = &view->stories[story];
    litryn_flow_budget budget = {.max_visits = 100000, .max_bytes = 1000000};
    *out_story = t;
    return litryn_composition_resolve_scope(s->allocator, litryn_live_source(s->live),
                                            view->source_id, litryn_live_authored(s->live), &budget,
                                            graph, story, scope_style(t), t->text_wrapper, out);
}

/* One composition field of a text owner's text (LANGUAGE §6): written among the options of
 * the \\block wrapping all of it, or a new `\\block(field:value){…}` round the text; a reset
 * removes the field, and the wrapper with it when nothing else remains. A value the text already
 * resolves, or a reset of a field the wrapper does not set, changes nothing. */
litryn_result litryn_editor_session_story_composition_command(litryn_editor_session *s,
                                                              const litryn_editor_command *c,
                                                              litryn_live_update *out)
{
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_spelling id;
    litryn_spelling_init(&id, s->allocator);
    r = r == LITRYN_OK ? litryn_editor_session_text_name(&id, c) : r;
    const litryn_publishing_story *t = NULL;
    litryn_composition_resolution now;
    if (r == LITRYN_OK)
    {
        r = story_composition_resolve(s, report.result, &view, id.bytes, &t, &now);
    }
    if (r == LITRYN_OK && (!t || now.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED ||
                           !composition_admits(&now, c->composition_field, c->composition_amount,
                                               c->composition_inherit)))
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    char bytes[640];
    litryn_source_edit edits[2];
    size_t count = 0;
    const bool local =
        r == LITRYN_OK && now.scopes[c->composition_field] == LITRYN_COMPOSITION_LOCAL_SCOPE;
    /* Nothing to do: a reset of an inherited field, or a value the text resolves already. */
    const bool same =
        r == LITRYN_OK && !local &&
        (c->composition_inherit ||
         litryn_composition_value(&now.spec, c->composition_field) == c->composition_amount);
    if (r == LITRYN_OK && !same && litryn_authored_handle_is_valid(t->text_wrapper))
    {
        litryn_publishing_style_plan plan;
        r = litryn_composition_scope_plan(s->allocator, litryn_live_source(s->live), view.source_id,
                                          litryn_live_authored(s->live), c->revision,
                                          t->text_wrapper, c->composition_field,
                                          c->composition_amount, c->composition_inherit,
                                          c->compact_source, bytes, sizeof(bytes), &plan);
        /* The wrapper's last option gone, the wrapper goes too: its `\\block(…){` and `}`. */
        const bool bare = r == LITRYN_OK && plan.count == 1 &&
                          plan.edits[0].start == t->text_options.start &&
                          plan.edits[0].delete_length == t->text_options.length &&
                          !plan.edits[0].insert_length && !t->wrapper_style[0];
        if (bare)
        {
            edits[0] =
                (litryn_source_edit){.start = t->text_block.start,
                                     .delete_length = t->text_body.start + 1 - t->text_block.start};
            edits[1] = (litryn_source_edit){.start = t->text_body.start + t->text_body.length - 1,
                                            .delete_length = 1};
            count = 2;
        }
        else if (r == LITRYN_OK && plan.count <= 2)
        {
            memcpy(edits, plan.edits, plan.count * sizeof(*edits));
            count = plan.count;
        }
        else if (r == LITRYN_OK)
        {
            r = LITRYN_ERROR_LIMIT;
        }
    }
    else if (r == LITRYN_OK && !same)
    {
        /* `\\block(field: value){` after the text's `{`, its `}` before the text's own. */
        static const char prefix[] = "\\block";
        size_t length = 0;
        memcpy(bytes, prefix, sizeof(prefix) - 1);
        r = litryn_composition_field_record(c->composition_field, c->composition_amount,
                                            c->compact_source, bytes + sizeof(prefix) - 1,
                                            sizeof(bytes) - sizeof(prefix) - 2, &length);
        if (r == LITRYN_OK)
        {
            length += sizeof(prefix) - 1;
            bytes[length] = '{';
            bytes[length + 1] = '}';
            edits[0] = (litryn_source_edit){.start = t->text.start + 1,
                                            .insert = (const unsigned char *)bytes,
                                            .insert_length = length + 1};
            edits[1] = (litryn_source_edit){.start = t->text.start + t->text.length - 1,
                                            .insert = (const unsigned char *)bytes + length + 1,
                                            .insert_length = 1};
            count = 2;
        }
    }
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, edits, count, out);
    }
    litryn_publishing_report_destroy(&report);
    litryn_spelling_destroy(&id);
    return r;
}

litryn_result litryn_editor_session_story_style_command(litryn_editor_session *s,
                                                        const litryn_editor_command *c,
                                                        litryn_live_update *out)
{
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_spelling id;
    litryn_spelling_init(&id, s->allocator);
    r = r == LITRYN_OK ? litryn_editor_session_text_name(&id, c) : r;
    litryn_spelling room;
    litryn_spelling_init(&room, s->allocator);
    char *bytes = NULL;
    size_t capacity = 0;
    r = r == LITRYN_OK
            ? litryn_editor_session_edit_room(&room, strlen(c->style), 48, &bytes, &capacity)
            : r;
    litryn_source_edit edits[2];
    size_t count = 0;
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_story_style(report.result, litryn_live_source(s->live),
                                          view.source_id, c->revision, id.bytes, c->style, bytes,
                                          capacity, edits, &count);
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, edits, count, out);
    }
    litryn_spelling_destroy(&room);
    litryn_spelling_destroy(&id);
    return r;
}

/* Whether setting one composition field over a valid merged record keeps it valid: a range keeps
 * min <= desired <= max (LANGUAGE §6), so a part past another is refused before any edit. A
 * reset, or a record that is already refused, is left to its located diagnostic. */
static bool composition_admits(const litryn_composition_resolution *now,
                               litryn_composition_field field, long value, bool inherit)
{
    if (inherit || now->outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED)
    {
        return true;
    }
    litryn_composition_spec spec = now->spec;
    return litryn_composition_set(&spec, field, value) == LITRYN_DOCUMENT_CONFIG_RESOLVED &&
           litryn_composition_validate(&spec) == LITRYN_DOCUMENT_CONFIG_RESOLVED;
}

/* What a new style with no `base:` has where it writes nothing (LANGUAGE §6): the document's
 * style, `\\document`'s own options and then the chain its `style:` names, over the engine's (the
 * session's baseline text, a paragraph's native defaults, litryn_composition_defaults). A value
 * that holds without context is `known`; one this reader cannot decide without its paragraph (a
 * length layout chooses, an expression naming more than numbers) is not, and a preset writes its
 * own value there. */
typedef struct style_inherited
{
    unsigned known; /* 1 << litryn_publishing_style_value */
    litryn_quantity_length size;
    unsigned char language[256];
    size_t language_length;
    unsigned weight;
    bool italic;
    litryn_publishing_paragraph paragraph;
    litryn_composition_resolution composition;
} style_inherited;

/* The value bound to text property `property` in a document style's own options (`call`), null
 * when they do not write it. */
static litryn_result written_property(const litryn_authored_result *authored,
                                      const litryn_source *source, litryn_source_id id,
                                      const litryn_publishing *graph, litryn_authored_handle call,
                                      litryn_presentation_property property,
                                      litryn_authored_handle *out)
{
    *out = litryn_authored_handle_null();
    const char *wanted = litryn_property_name(LITRYN_PROPERTY_TEXT, (size_t)property);
    litryn_authored_node_info info;
    litryn_result r = litryn_authored_result_node(authored, call, &info);
    for (size_t i = 0; r == LITRYN_OK && i < info.entry_count; ++i)
    {
        litryn_authored_entry field;
        litryn_authored_node_info binding;
        r = litryn_authored_result_entry(authored, call, i, &field);
        r = r == LITRYN_OK ? litryn_authored_result_node(authored, field.target, &binding) : r;
        if (r != LITRYN_OK || field.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT ||
            binding.kind != LITRYN_AUTHORED_BINDING || !binding.entry_count ||
            litryn_publishing_omits(graph, authored, field.target))
        {
            continue; /* The subject, or left out: as if not written. */
        }
        litryn_authored_name name;
        litryn_authored_origin spelled;
        char key[32] = {0};
        r = litryn_authored_result_name(authored, field.target, &name);
        r = r == LITRYN_OK ? litryn_authored_result_name_segment(authored, name, 0, &spelled) : r;
        if (r != LITRYN_OK || spelled.length >= sizeof(key))
        {
            continue;
        }
        r = litryn_authored_result_copy_origin(authored, &spelled, id, source, key);
        if (r == LITRYN_OK && !strcmp(key, wanted))
        {
            litryn_authored_entry value;
            r = litryn_authored_result_entry(authored, field.target, 0, &value);
            *out = r == LITRYN_OK ? value.target : *out;
            return r;
        }
    }
    return r;
}

/* One text property's value as a document style writes it, read as a library's style is
 * (litryn_library_style): a size (its em part kept), a language tag, a weight or italic as a
 * litryn_content_italic. *readable is false for a value that needs its context. */
static litryn_result written_text(litryn_editor_session *s, litryn_source_id id,
                                  const litryn_publishing *graph, litryn_authored_handle value,
                                  litryn_content_property *out, unsigned char *language,
                                  bool *readable)
{
    const litryn_authored_result *authored = litryn_live_authored(s->live);
    const litryn_source *source = litryn_live_source(s->live);
    litryn_authored_node_info n;
    litryn_result r = litryn_authored_result_node(authored, value, &n);
    *readable = false;
    if (r != LITRYN_OK || n.issue_count)
    {
        return r;
    }
    if (out->kind == LITRYN_PRESENTATION_SIZE || out->kind == LITRYN_PRESENTATION_STRONG)
    {
        litryn_flow_budget budget = {.max_visits = 100000, .max_bytes = 1000000};
        litryn_publishing_names scope;
        litryn_quantity_evaluation evaluated;
        r = litryn_quantity_evaluate_named(
            s->allocator, source, id, authored, value,
            litryn_publishing_names_init(&scope, graph, source, id, authored), &budget, &evaluated);
        const litryn_quantity_rational *w = &evaluated.value.as.scalar;
        *readable = r == LITRYN_OK && evaluated.outcome == LITRYN_QUANTITY_EVALUATED &&
                    (out->kind == LITRYN_PRESENTATION_SIZE
                         ? evaluated.value.kind == LITRYN_QUANTITY_LENGTH
                         : evaluated.value.kind == LITRYN_QUANTITY_SCALAR && !w->negative &&
                               w->denominator == 1 && w->numerator && w->numerator <= 1000);
        if (*readable && out->kind == LITRYN_PRESENTATION_SIZE)
        {
            out->as.size = evaluated.value;
        }
        else if (*readable)
        {
            out->as.choice = (unsigned)w->numerator;
        }
        return r;
    }
    if (out->kind == LITRYN_PRESENTATION_EMPHASIS)
    {
        litryn_u32 scalar = 0;
        if (n.kind == LITRYN_AUTHORED_BOOLEAN_LITERAL && !n.flags)
        {
            r = litryn_authored_result_scalar(authored, value, &scalar);
            *readable = r == LITRYN_OK;
            out->as.choice = scalar ? LITRYN_CONTENT_ITALIC : LITRYN_CONTENT_UPRIGHT;
        }
        else if (n.kind == LITRYN_AUTHORED_SYMBOL)
        {
            /* `toggle`: italic over upright text, upright inside italic. */
            litryn_authored_name symbol;
            litryn_authored_origin word;
            char spelled[7] = {0};
            r = litryn_authored_result_name(authored, value, &symbol);
            r = r == LITRYN_OK ? litryn_authored_result_name_segment(authored, symbol, 0, &word)
                               : r;
            if (r == LITRYN_OK && word.length == 6)
            {
                r = litryn_authored_result_copy_origin(authored, &word, id, source, spelled);
            }
            *readable = r == LITRYN_OK && !strcmp(spelled, "toggle");
            out->as.choice = LITRYN_CONTENT_ITALIC_TOGGLE;
        }
        return r;
    }
    /* The language: a String, or a Symbol of one segment. */
    size_t length = 0;
    if (n.kind == LITRYN_AUTHORED_STRING_LITERAL)
    {
        litryn_vector text;
        litryn_vector_init(&text, s->allocator, 1, 1);
        size_t copied = 0;
        bool valid = false;
        r = litryn_authored_decode_string(source, id, authored, value, NULL, &text, &copied,
                                          &valid);
        if (r == LITRYN_OK && valid && text.length && text.length < 256)
        {
            memcpy(language, text.data, text.length);
            length = text.length;
        }
        litryn_vector_destroy(&text);
    }
    else if (n.kind == LITRYN_AUTHORED_SYMBOL)
    {
        litryn_authored_name symbol;
        litryn_authored_origin segment;
        size_t segments = 0;
        r = litryn_authored_result_name(authored, value, &symbol);
        r = r == LITRYN_OK ? litryn_authored_result_name_segment_count(authored, symbol, &segments)
                           : r;
        r = r == LITRYN_OK && segments == 1
                ? litryn_authored_result_name_segment(authored, symbol, 0, &segment)
                : r;
        if (r == LITRYN_OK && segments == 1 && segment.length && segment.length < 256)
        {
            r = litryn_authored_result_copy_origin(authored, &segment, id, source, language);
            length = segment.length;
        }
    }
    *readable = r == LITRYN_OK && length && litryn_presentation_language(language, length);
    out->as.text.data = language;
    out->as.text.length = *readable ? length : 0;
    return r;
}

static const litryn_presentation_property style_text_properties[] = {
    [LITRYN_PUBLISHING_STYLE_SIZE] = LITRYN_PRESENTATION_SIZE,
    [LITRYN_PUBLISHING_STYLE_LANGUAGE] = LITRYN_PRESENTATION_LANGUAGE,
    [LITRYN_PUBLISHING_STYLE_WEIGHT] = LITRYN_PRESENTATION_STRONG,
    [LITRYN_PUBLISHING_STYLE_ITALIC] = LITRYN_PRESENTATION_EMPHASIS};

static bool same_length(litryn_quantity_length a, litryn_quantity_length b)
{
    bool equal = false;
    return litryn_quantity_equal((litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = a},
                                 (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = b},
                                 &equal) == LITRYN_OK &&
           equal;
}

static litryn_result style_inherited_read(litryn_editor_session *s, const litryn_publishing *graph,
                                          const litryn_publishing_view *view, style_inherited *out)
{
    const litryn_typography_baseline *baseline = litryn_live_baseline(s->live);
    *out = (style_inherited){.known = (1u << LITRYN_PUBLISHING_STYLE_SIZE) |
                                      (1u << LITRYN_PUBLISHING_STYLE_WEIGHT) |
                                      (1u << LITRYN_PUBLISHING_STYLE_ITALIC),
                             .size = baseline->font_size,
                             .weight = litryn_typography_weight_number(baseline->weight),
                             .italic = baseline->style == LITRYN_TYPOGRAPHY_ITALIC};
    if (baseline->language_length && baseline->language_length < sizeof(out->language))
    {
        memcpy(out->language, baseline->language, baseline->language_length);
        out->language_length = baseline->language_length;
        if (litryn_presentation_language(out->language, out->language_length))
        {
            out->known |= 1u << LITRYN_PUBLISHING_STYLE_LANGUAGE;
        }
    }
    /* The document's style chain, nearest first, of any length (the graph refuses a cycle). */
    size_t depth = 0;
    for (size_t at = view->document_style; at != SIZE_MAX && depth < view->style_count;
         at = view->styles[at].base)
    {
        ++depth;
    }
    size_t *chain = NULL;
    litryn_result r = depth ? litryn_allocate(s->allocator, depth * sizeof(size_t),
                                              _Alignof(size_t), (void **)&chain)
                            : LITRYN_OK;
    if (r != LITRYN_OK)
    {
        return r;
    }
    size_t held = 0;
    for (size_t at = view->document_style; at != SIZE_MAX && held < depth;
         at = view->styles[at].base)
    {
        chain[held++] = at;
    }
    /* Text inherits from the farthest in: a nearer style's value replaces, an em size scales and
     * `toggle` flips what it stands on. */
    for (size_t k = depth; r == LITRYN_OK && k-- > 0;)
    {
        const litryn_publishing_style *style = &view->styles[chain[k]];
        for (size_t v = 0;
             r == LITRYN_OK && v < sizeof(style_text_properties) / sizeof(*style_text_properties);
             ++v)
        {
            const litryn_presentation_property property = style_text_properties[v];
            litryn_content_property typed = {.kind = property};
            unsigned char language[256];
            bool written = false, readable = false;
            if (style->library)
            {
                for (size_t t = 0; t < style->library->typed_count; ++t)
                {
                    if (style->library->typed[t].kind == property)
                    {
                        typed = style->library->typed[t];
                        written = readable = true;
                    }
                }
            }
            else if (style->property_specified & (1u << property))
            {
                written = true;
                litryn_authored_handle value = litryn_authored_handle_null();
                if (!style->whole.source_entry) /* Another file's is read in its own session. */
                {
                    r = written_property(litryn_live_authored(s->live), litryn_live_source(s->live),
                                         view->source_id, graph, style->properties, property,
                                         &value);
                }
                if (r == LITRYN_OK && litryn_authored_handle_is_valid(value))
                {
                    r = written_text(s, view->source_id, graph, value, &typed, language, &readable);
                }
            }
            if (!written || r != LITRYN_OK)
            {
                continue;
            }
            const unsigned bit = 1u << v;
            if (readable && property == LITRYN_PRESENTATION_SIZE)
            {
                const litryn_quantity_length size = typed.as.size.as.length;
                litryn_quantity_outcome outcome = LITRYN_QUANTITY_EVALUATED;
                litryn_quantity_length resolved = size;
                if (size.em.numerator && (out->known & bit))
                {
                    r = litryn_quantity_resolve_em(size, out->size, &outcome, &resolved);
                }
                readable = r == LITRYN_OK && outcome == LITRYN_QUANTITY_EVALUATED &&
                           (!size.em.numerator || (out->known & bit));
                out->size = resolved;
            }
            else if (readable && property == LITRYN_PRESENTATION_LANGUAGE &&
                     typed.as.text.length < sizeof(out->language))
            {
                memcpy(out->language, typed.as.text.data, typed.as.text.length);
                out->language_length = typed.as.text.length;
                readable = litryn_presentation_language(out->language, out->language_length);
            }
            else if (property == LITRYN_PRESENTATION_LANGUAGE)
            {
                readable = false;
            }
            else if (readable && property == LITRYN_PRESENTATION_STRONG)
            {
                out->weight = typed.as.choice;
            }
            else if (readable)
            {
                readable = typed.as.choice != LITRYN_CONTENT_ITALIC_TOGGLE || (out->known & bit);
                out->italic = typed.as.choice == LITRYN_CONTENT_ITALIC_TOGGLE
                                  ? !out->italic
                                  : typed.as.choice == LITRYN_CONTENT_ITALIC;
            }
            out->known = readable ? out->known | bit : out->known & ~bit;
        }
    }
    /* A paragraph field is the nearest style's that writes it; unwritten, the native default a
     * clear bit keeps, and for a length layout's (litryn_publishing_paragraph_default) where it is
     * one whatever the paragraph's role: a heading's space before is its own. */
    static const size_t paragraph_values[][2] = {
        {LITRYN_PUBLISHING_STYLE_LEADING, LITRYN_PUBLISHING_LEADING},
        {LITRYN_PUBLISHING_STYLE_SPACE_BEFORE, LITRYN_PUBLISHING_SPACE_BEFORE},
        {LITRYN_PUBLISHING_STYLE_SPACE_AFTER, LITRYN_PUBLISHING_SPACE_AFTER},
        {LITRYN_PUBLISHING_STYLE_BREAK_BEFORE, LITRYN_PUBLISHING_BREAK_BEFORE},
        {LITRYN_PUBLISHING_STYLE_KEEP_WITH_NEXT, LITRYN_PUBLISHING_KEEP_WITH_NEXT},
        {LITRYN_PUBLISHING_STYLE_ORPHANS, LITRYN_PUBLISHING_ORPHANS},
        {LITRYN_PUBLISHING_STYLE_WIDOWS, LITRYN_PUBLISHING_WIDOWS}};
    for (size_t v = 0; v < sizeof(paragraph_values) / sizeof(*paragraph_values); ++v)
    {
        const size_t field = paragraph_values[v][1];
        bool found = field >= LITRYN_PUBLISHING_PARAGRAPH_LENGTHS;
        for (size_t k = 0; k < depth; ++k)
        {
            const litryn_publishing_paragraph *written = &view->styles[chain[k]].paragraph;
            if (written->specified & (1u << field))
            {
                if (field < LITRYN_PUBLISHING_PARAGRAPH_LENGTHS)
                {
                    out->paragraph.lengths[field] = written->lengths[field];
                }
                out->paragraph.break_before = field == LITRYN_PUBLISHING_BREAK_BEFORE
                                                  ? written->break_before
                                                  : out->paragraph.break_before;
                out->paragraph.keep_with_next = field == LITRYN_PUBLISHING_KEEP_WITH_NEXT
                                                    ? written->keep_with_next
                                                    : out->paragraph.keep_with_next;
                out->paragraph.orphans =
                    field == LITRYN_PUBLISHING_ORPHANS ? written->orphans : out->paragraph.orphans;
                out->paragraph.widows =
                    field == LITRYN_PUBLISHING_WIDOWS ? written->widows : out->paragraph.widows;
                found = true;
                break;
            }
        }
        const litryn_publishing_paragraph_field length_field =
            (litryn_publishing_paragraph_field)field;
        litryn_quantity_length text;
        litryn_quantity_length heading;
        if (!found && litryn_publishing_paragraph_default(length_field, 0, &text) &&
            litryn_publishing_paragraph_default(length_field, 1, &heading) &&
            same_length(text, heading))
        {
            out->paragraph.lengths[field] = text;
            found = true;
        }
        out->known |= found ? 1u << paragraph_values[v][0] : 0;
    }
    if (chain)
    {
        litryn_deallocate(s->allocator, chain, depth * sizeof(size_t), _Alignof(size_t));
    }
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_flow_budget budget = {.max_visits = 100000, .max_bytes = 1000000};
    return litryn_composition_resolve_scope(
        s->allocator, litryn_live_source(s->live), view->source_id, litryn_live_authored(s->live),
        &budget, graph, SIZE_MAX, NULL, litryn_authored_handle_null(), &out->composition);
}

/* Two paragraph lengths alike for text of `size` (NULL when unknown): an em of it resolved, so a
 * written 0.5em and an inherited 6pt are one value at 12pt. */
static bool same_length_at(litryn_quantity_length a, litryn_quantity_length b,
                           const litryn_quantity_length *size)
{
    if (same_length(a, b))
    {
        return true;
    }
    litryn_quantity_outcome at = LITRYN_QUANTITY_EVALUATED;
    litryn_quantity_outcome bt = LITRYN_QUANTITY_EVALUATED;
    litryn_quantity_length ra;
    litryn_quantity_length rb;
    return size && (a.em.numerator || b.em.numerator) &&
           litryn_quantity_resolve_em(a, *size, &at, &ra) == LITRYN_OK &&
           litryn_quantity_resolve_em(b, *size, &bt, &rb) == LITRYN_OK &&
           at == LITRYN_QUANTITY_EVALUATED && bt == LITRYN_QUANTITY_EVALUATED &&
           same_length(ra, rb);
}

/* The command's values less those the new style would have without them. */
static unsigned style_values_changed(const style_inherited *inherited,
                                     const litryn_publishing_style_values *values)
{
    unsigned written = values->written;
    /* The new style's font size: its own, an em of it over what it inherits, else that. */
    const unsigned sized = 1u << LITRYN_PUBLISHING_STYLE_SIZE;
    litryn_quantity_length own = inherited->size;
    litryn_quantity_outcome outcome = LITRYN_QUANTITY_EVALUATED;
    bool size_known = (inherited->known & sized) != 0;
    if (written & sized)
    {
        own = values->size;
        size_known = !values->size.em.numerator ||
                     (size_known &&
                      litryn_quantity_resolve_em(values->size, inherited->size, &outcome, &own) ==
                          LITRYN_OK &&
                      outcome == LITRYN_QUANTITY_EVALUATED);
    }
    const litryn_quantity_length *size = size_known ? &own : NULL;
    for (unsigned k = 0; k < LITRYN_PUBLISHING_STYLE_VALUE_COUNT; ++k)
    {
        if (!(written & inherited->known & (1u << k)))
        {
            continue;
        }
        const litryn_publishing_paragraph *p = &inherited->paragraph;
        unsigned char language[256];
        bool same = false;
        switch ((litryn_publishing_style_value)k)
        {
            case LITRYN_PUBLISHING_STYLE_SIZE:
                same = same_length(inherited->size, values->size);
                break;
            case LITRYN_PUBLISHING_STYLE_LANGUAGE:
                same = values->language && values->language_length == inherited->language_length &&
                       values->language_length <= sizeof(language) &&
                       (memcpy(language, values->language, values->language_length),
                        litryn_presentation_language(language, values->language_length)) &&
                       !memcmp(language, inherited->language, values->language_length);
                break;
            case LITRYN_PUBLISHING_STYLE_WEIGHT:
                same = values->weight == inherited->weight;
                break;
            case LITRYN_PUBLISHING_STYLE_ITALIC:
                same = values->italic == inherited->italic;
                break;
            case LITRYN_PUBLISHING_STYLE_LEADING:
                same = same_length_at(p->lengths[LITRYN_PUBLISHING_LEADING], values->leading, size);
                break;
            case LITRYN_PUBLISHING_STYLE_SPACE_BEFORE:
                same = same_length_at(p->lengths[LITRYN_PUBLISHING_SPACE_BEFORE],
                                      values->space_before, size);
                break;
            case LITRYN_PUBLISHING_STYLE_SPACE_AFTER:
                same = same_length_at(p->lengths[LITRYN_PUBLISHING_SPACE_AFTER],
                                      values->space_after, size);
                break;
            case LITRYN_PUBLISHING_STYLE_BREAK_BEFORE:
                same = values->break_before == p->break_before;
                break;
            case LITRYN_PUBLISHING_STYLE_KEEP_WITH_NEXT:
                same = values->keep_with_next == p->keep_with_next;
                break;
            case LITRYN_PUBLISHING_STYLE_ORPHANS:
                same = values->orphans == p->orphans;
                break;
            case LITRYN_PUBLISHING_STYLE_WIDOWS:
                same = values->widows == p->widows;
                break;
            case LITRYN_PUBLISHING_STYLE_VALUE_COUNT:
                break;
        }
        written &= same ? ~(1u << k) : ~0u;
    }
    return written;
}

/* The composition fields of `count` given whose value differs from what the target, inheriting
 * `inherited`, would have, kept in their order; all of them when `inherited` is refused. */
static size_t composition_changed(const litryn_composition_resolution *inherited,
                                  const litryn_composition_field *fields, const long *values,
                                  size_t count, litryn_composition_field *kept_fields,
                                  long *kept_values)
{
    size_t kept = 0;
    for (size_t i = 0; i < count; ++i)
    {
        /* What the target has for this field with the set's others written: a value one field
         * resolves by another (the hyphen penalty a style leaves unset follows its alignment,
         * litryn_composition_settle) is read as the target would then resolve it. */
        litryn_composition_spec target = inherited->spec;
        for (size_t j = 0; j < count; ++j)
        {
            if (j != i)
            {
                (void)litryn_composition_set(&target, fields[j], values[j]);
            }
        }
        if (inherited->outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED ||
            litryn_composition_value(&target, fields[i]) != values[i])
        {
            kept_fields[kept] = fields[i];
            kept_values[kept++] = values[i];
        }
    }
    return kept;
}

litryn_result litryn_editor_session_style_copy_or_delete(litryn_editor_session *s,
                                                         const litryn_editor_command *c,
                                                         litryn_live_update *out)
{
    if (!c->style || !c->style[0])
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_spelling room;
    litryn_spelling_init(&room, s->allocator);
    litryn_source_edit edit;
    if (r == LITRYN_OK && c->kind == LITRYN_EDITOR_STYLE_DELETE)
    {
        r = litryn_publishing_delete_style(report.result, litryn_live_source(s->live),
                                           view.source_id, c->revision, c->style, &edit);
    }
    else if (r == LITRYN_OK)
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
        for (size_t i = 0; i < view.style_count; ++i)
        {
            if (!strcmp(c->style, view.styles[i].id))
            {
                char *bytes = NULL;
                size_t capacity = 0;
                r = litryn_editor_session_edit_room(&room, view.styles[i].declaration.length, 32,
                                                    &bytes, &capacity);
                if (r == LITRYN_OK)
                {
                    r = litryn_publishing_duplicate_style(
                        report.result, litryn_live_source(s->live), view.source_id, c->revision,
                        c->style, bytes, capacity, &edit);
                }
                break;
            }
        }
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK)
    {
        r = litryn_live_apply_structural(s->live, litryn_live_get(s->live).epoch, c->revision,
                                         &edit, 1, out);
    }
    litryn_spelling_destroy(&room);
    return r;
}

/* A new named style holding the command's values that change what it would otherwise have: one
 * source declaration, one Undo step. */
litryn_result litryn_editor_session_style_create_command(litryn_editor_session *s,
                                                         const litryn_editor_command *c,
                                                         litryn_live_update *out)
{
    if (!c->style_values || c->composition_count > LITRYN_COMPOSITION_FIELD_COUNT)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    style_inherited inherited;
    r = r == LITRYN_OK ? style_inherited_read(s, report.result, &view, &inherited) : r;
    litryn_publishing_style_values values = *c->style_values;
    char composition[640] = {0};
    if (r == LITRYN_OK)
    {
        values.written = style_values_changed(&inherited, &values);
        litryn_composition_field fields[LITRYN_COMPOSITION_FIELD_COUNT];
        long amounts[LITRYN_COMPOSITION_FIELD_COUNT];
        const size_t count =
            composition_changed(&inherited.composition, c->composition_fields,
                                c->composition_values, c->composition_count, fields, amounts);
        /* Every given field is checked as given, then only the changes are written. */
        litryn_composition_spec spec;
        r = c->composition_count
                ? litryn_composition_options_text(c->composition_fields, c->composition_values,
                                                  c->composition_count, false, &spec, composition,
                                                  sizeof(composition))
                : LITRYN_OK;
        composition[0] = 0;
        r = r == LITRYN_OK && count
                ? litryn_composition_options_text(fields, amounts, count, false, &spec, composition,
                                                  sizeof(composition))
                : r;
    }
    values.composition = composition;
    litryn_spelling room;
    litryn_spelling_init(&room, s->allocator);
    char *bytes = NULL;
    size_t capacity = 0;
    /* The style's id and its language's tag, however long, beside its other values. */
    const size_t named = strlen(c->style);
    r = r != LITRYN_OK ? r
        : values.language_length > SIZE_MAX / 4 - named
            ? LITRYN_ERROR_OVERFLOW
            : litryn_editor_session_edit_room(&room, named + values.language_length, 2048, &bytes,
                                              &capacity);
    litryn_source_edit edit;
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_create_style(report.result, litryn_live_source(s->live),
                                           view.source_id, c->revision, c->style, &values, bytes,
                                           capacity, &edit, c->compact_source);
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK)
    {
        r = litryn_live_apply_structural(s->live, litryn_live_get(s->live).epoch, c->revision,
                                         &edit, 1, out);
    }
    litryn_spelling_destroy(&room);
    return r;
}

static litryn_result document_style_first(litryn_editor_session *s, const litryn_editor_command *c,
                                          bool *handled, litryn_live_update *out);

litryn_result litryn_editor_session_style_declaration_command(litryn_editor_session *s,
                                                              const litryn_editor_command *c,
                                                              litryn_live_update *out)
{
    /* The document's style, `\\document`'s own options (LANGUAGE §6), as any style once it has
     * an option list. */
    const char *named = c->kind == LITRYN_EDITOR_STYLE_PARAGRAPH ? c->text : c->style;
    const size_t named_length =
        c->kind == LITRYN_EDITOR_STYLE_PARAGRAPH ? c->length : strlen(c->style);
    if (named && named_length == sizeof(LITRYN_PUBLISHING_DOCUMENT_STYLE) - 1 &&
        !memcmp(named, LITRYN_PUBLISHING_DOCUMENT_STYLE, named_length))
    {
        bool handled = false;
        const litryn_result first = document_style_first(s, c, &handled, out);
        if (first != LITRYN_OK || handled)
        {
            return first;
        }
    }
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_spelling room;
    litryn_spelling_init(&room, s->allocator);
    char *bytes = NULL;
    size_t capacity = 0;
    /* A property's text spelled takes at most four bytes a byte (a family list's separator
     * becoming `", "`). */
    const size_t text = c->kind == LITRYN_EDITOR_STYLE_PROPERTY ? c->property.length : 0;
    r = r == LITRYN_OK && text > SIZE_MAX / 8 ? LITRYN_ERROR_OVERFLOW : r;
    r = r == LITRYN_OK ? litryn_editor_session_edit_room(&room, strlen(c->style) + 4 * text, 640,
                                                         &bytes, &capacity)
                       : r;
    litryn_publishing_style_plan plan;
    if (r == LITRYN_OK && c->kind == LITRYN_EDITOR_STYLE_COMPOSITION && !c->composition_inherit)
    {
        /* The style as the document's style and its own chain merge it. */
        litryn_flow_budget budget = {.max_visits = 100000, .max_bytes = 1000000};
        litryn_composition_resolution now;
        r = litryn_composition_resolve_scope(s->allocator, litryn_live_source(s->live),
                                             view.source_id, litryn_live_authored(s->live), &budget,
                                             report.result, SIZE_MAX, c->style,
                                             litryn_authored_handle_null(), &now);
        if (r == LITRYN_OK &&
            !composition_admits(&now, c->composition_field, c->composition_amount, false))
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (r == LITRYN_OK && c->kind == LITRYN_EDITOR_STYLE_COMPOSITION)
    {
        r = litryn_composition_style_plan(s->allocator, litryn_live_source(s->live), view.source_id,
                                          litryn_live_authored(s->live), report.result, c->revision,
                                          c->style, c->composition_field, c->composition_amount,
                                          c->composition_inherit, bytes, capacity, &plan);
    }
    else if (r == LITRYN_OK && c->kind == LITRYN_EDITOR_STYLE_PROPERTY)
    {
        r = litryn_publishing_style_property(report.result, litryn_live_source(s->live),
                                             view.source_id, c->revision, c->style, c->property,
                                             bytes, capacity, &plan);
    }
    else if (r == LITRYN_OK)
    {
        litryn_spelling id;
        litryn_spelling_init(&id, s->allocator);
        r = litryn_editor_session_text_name(&id, c);
        /* A first line's style is a style's name (LANGUAGE §4), the command's style. */
        r = r != LITRYN_OK ? r
            : c->paragraph_field == LITRYN_PUBLISHING_FIRST_LINE_STYLE
                ? litryn_publishing_style_first_line(
                      report.result, litryn_live_source(s->live), view.source_id, c->revision,
                      id.bytes, c->paragraph_inherit ? NULL : c->style, bytes, capacity, &plan)
                : litryn_publishing_style_paragraph(
                      report.result, litryn_live_source(s->live), view.source_id, c->revision,
                      id.bytes, c->paragraph_field, c->paragraph_inherit, c->paragraph_length,
                      c->paragraph_choice, bytes, capacity, &plan);
        litryn_spelling_destroy(&id);
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, plan.edits, plan.count,
                                         out);
    }
    litryn_spelling_destroy(&room);
    return r;
}

/* One option of the \\list round the paragraph (LITRYN_EDITOR_PARAGRAPH_FIELDS writing 4): its
 * marker, marker gap or numbering written as given, or removed; the edited source must still
 * form a graph. One edit, one Undo step; the same value changes nothing. The selection stays on
 * the same text: the list's header comes before its items. */
/* Whether `text` is a numbered element's own option as the semantic index reads it (LANGUAGE §8):
 * `numbering:` a name or a format string, `start:` a whole number from 1 of at most seven digits,
 * `style:` a style's name, a library's as `library.name` (LANGUAGE §6), whose declaration the
 * edited source's graph then finds. An empty value removes the option. */
static bool counted_value(unsigned option, const char *text, size_t length)
{
    if (!length)
    {
        return true;
    }
    if (option >= 2)
    {
        bool start = true; /* Each part of the name starts with a letter. */
        for (size_t i = 0; i < length; ++i)
        {
            const unsigned char c = (unsigned char)text[i];
            const bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
            if (c == '.' ? start || i + 1 == length
                         : !letter && (start || !((c >= '0' && c <= '9') || c == '-' || c == '_')))
            {
                return false;
            }
            start = c == '.';
        }
        return true;
    }
    litryn_semantic_numbering numbering;
    if (option == 0)
    {
        return length >= 2 && text[0] == '"' && text[length - 1] == '"'
                   ? !memchr(text + 1, '\\', length - 2) &&
                         litryn_semantic_numbering_read(text + 1, length - 2, true, &numbering)
                   : litryn_semantic_numbering_read(text, length, false, &numbering);
    }
    if (length > 7 || text[0] == '0')
    {
        return false;
    }
    for (size_t i = 0; i < length; ++i)
    {
        if (text[i] < '0' || text[i] > '9')
        {
            return false;
        }
    }
    return true;
}

/* The options a paragraph change names by number (editor_session_internal.h), which the host
 * names from these lists (tools/editor_protocol.py): a list's, a numbered element's, and the parts
 * of its box's stroke after the box's own options, each with its litryn_publishing_scope_box_edit
 * field. */
static const char *const paragraph_list_options[] = {"marker", "marker-gap", "numbering",
                                                     "label-style"};
static const char *const paragraph_counted_options[] = {"numbering", "start", "style",
                                                        "label-style"};

static const struct
{
    const char *name;
    unsigned part;
} paragraph_box_strokes[] = {{"stroke", 1},         {"stroke-width", 2}, {"rule-top", 4},
                             {"rule-top-width", 8}, {"rule-bottom", 6},  {"rule-bottom-width", 10}};

#define COUNT(array) (sizeof(array) / sizeof(*(array)))

#define FIRST_INSET_SIDE (LITRYN_PUBLISHING_BOX_OPTIONS + (unsigned)COUNT(paragraph_box_strokes))

unsigned litryn_editor_session_paragraph_options(unsigned what)
{
    const char *const paragraph_inset_sides[] = {"inset-top", "inset-right", "inset-bottom",
                                                 "inset-left"};

    return what == 3   ? FIRST_INSET_SIDE + (unsigned)COUNT(paragraph_inset_sides)
           : what == 4 ? (unsigned)COUNT(paragraph_list_options)
           : what == 5 ? (unsigned)COUNT(paragraph_counted_options)
           : what == 6 ? LITRYN_PUBLISHING_COUNTER_FIELDS
                       : 0;
}

/* An option of the kind of the numbered element round the paragraph, in the kind's `for:` style
 * or a new one (litryn_publishing_counter_style): planned into `room`, which the caller
 * initialized, however long the value and the kind. A style another file of the book declares is
 * refused `included`, in `receipt`. */
static litryn_result counted_kind_edit(litryn_editor_session *s, const litryn_editor_command *c,
                                       litryn_spelling *room, litryn_source_edit *edit,
                                       litryn_editor_receipt *receipt)
{
    litryn_publishing_report graph = {0};
    litryn_publishing_view view = {0};
    litryn_source_id id = {0};
    litryn_authored_handle counted = litryn_authored_handle_null();
    const litryn_semantic_entry *entry = NULL;
    litryn_result r =
        litryn_editor_session_counted_entry(s, c->target, &graph, &view, &id, &counted, &entry);
    if (r == LITRYN_OK && !entry)
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT; /* The paragraph stands in no numbered element. */
    }
    /* A caption's `label-separator:` (field 4) is its `for: \\caption` style's. */
    litryn_authored_handle caption = litryn_authored_handle_null();
    if (r == LITRYN_OK && c->frame_columns == 4)
    {
        r = litryn_live_paragraph_caption(s->live, c->target, &id, &caption);
        r = r == LITRYN_OK && !litryn_authored_handle_is_valid(caption)
                ? LITRYN_ERROR_INVALID_ARGUMENT
                : r;
    }
    if (r == LITRYN_OK)
    {
        unsigned command = 0;
        unsigned level = 0;
        const char *kind = litryn_editor_session_counted_kind(entry, &command, &level);
        if (c->frame_columns == 4)
        {
            command = 8;
            level = 0;
            kind = NULL;
        }
        const litryn_publishing_style *const holds =
            litryn_publishing_counter_style_chosen(graph.result, command, level, kind);
        if (holds && holds->whole.source_entry)
        {
            receipt->tree_refusal = LITRYN_PUBLISHING_TREE_INCLUDED;
        }
        /* Each byte of the value written at most twice (escaped), beside the kind's name. */
        const size_t named = kind ? strlen(kind) : 0;
        char *bytes = NULL;
        size_t capacity = 0;
        r = c->length > SIZE_MAX / 4 || named > SIZE_MAX / 4
                ? LITRYN_ERROR_OVERFLOW
                : litryn_editor_session_edit_room(room, 2 * c->length + named, 512, &bytes,
                                                  &capacity);
        r = r == LITRYN_OK
                ? litryn_publishing_counter_style(graph.result, litryn_live_source(s->live),
                                                  view.source_id, c->revision, command, level, kind,
                                                  c->frame_columns, (const char *)c->text,
                                                  c->length, bytes, capacity, edit)
                : r;
    }
    litryn_publishing_report_destroy(&graph);
    return r;
}

/* Whether the graph of `revision` declares a style named `name` (a library's as `library.name`):
 * a name no style has is a problem at the element, never written by the editor. */
static litryn_result style_declared(litryn_editor_session *s, litryn_u64 revision, const char *name,
                                    size_t length)
{
    litryn_publishing_report report = {0};
    litryn_publishing_view view = {0};
    litryn_result r = litryn_editor_session_publishing(s, revision, &report);
    if (r == LITRYN_OK && report.outcome != LITRYN_PUBLISHING_READY)
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_get(report.result, &view);
    }
    bool found = false;
    for (size_t i = 0; r == LITRYN_OK && i < view.style_count && !found; ++i)
    {
        found = strlen(view.styles[i].id) == length && !memcmp(view.styles[i].id, name, length);
    }
    litryn_publishing_report_destroy(&report);
    return r == LITRYN_OK && !found ? LITRYN_ERROR_INVALID_ARGUMENT : r;
}

/* The option `name` of `element` written on it as the command's text, or taken away for none:
 * `edit`, with its bytes in `bytes`. */
static litryn_result element_option(litryn_editor_session *s, const litryn_editor_command *c,
                                    litryn_source_id id, litryn_authored_handle element,
                                    const char *name, litryn_vector *bytes,
                                    litryn_source_edit *edit)
{
    const litryn_option_change change = {
        .name = name, .spelling = c->length ? c->text : NULL, .length = c->length};
    const litryn_result r = litryn_vector_init(bytes, s->allocator, 1, 1);
    return r == LITRYN_OK ? litryn_options_plan(s->allocator, litryn_live_source(s->live), id,
                                                c->revision, litryn_live_authored(s->live), element,
                                                NULL, &change, 1, bytes, edit, c->compact_source)
                          : r;
}

/* An element's option written where the document takes it, and what the page has selected kept:
 * else the problem the graph names (a style setting nothing the element takes), or an invalid
 * value. */
static litryn_result element_option_made(litryn_editor_session *s, const litryn_editor_command *c,
                                         const litryn_source_edit *edit,
                                         litryn_editor_receipt *receipt)
{
    if (!edit->delete_length && !edit->insert_length)
    {
        return LITRYN_OK;
    }
    bool resolves = false;
    unsigned problem = 0;
    const litryn_result r = litryn_editor_session_proposal_resolves(s, edit, &resolves, &problem);
    if (r != LITRYN_OK || !resolves)
    {
        receipt->refusal_problem = problem;
        receipt->tree_refusal =
            problem ? LITRYN_PUBLISHING_TREE_ACCEPTED : LITRYN_PUBLISHING_TREE_VALUE_INVALID;
        return r != LITRYN_OK ? r : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return litryn_live_config_apply_edits(s->live, c->revision, edit, 1,
                                          c->format_visual ? &c->target : NULL, &receipt->update);
}

static litryn_result owner_field_command(litryn_editor_session *s, const litryn_editor_command *c,
                                         litryn_editor_receipt *receipt)
{
    const bool list = c->frame_fields == 4;
    litryn_source_id id = {0};
    litryn_authored_handle owner = litryn_authored_handle_null();
    litryn_vector bytes = {0};
    litryn_spelling kind_room;
    litryn_spelling_init(&kind_room, s->allocator);
    litryn_source_edit edit = {0};
    litryn_result r =
        c->frame_fields == 6 ? counted_kind_edit(s, c, &kind_room, &edit, receipt)
        : c->frame_columns >= litryn_editor_session_paragraph_options(c->frame_fields) ||
                (!list && !counted_value(c->frame_columns, c->text, c->length)) ||
                (list && c->frame_columns == 3 && !counted_value(3, c->text, c->length))
            ? LITRYN_ERROR_INVALID_ARGUMENT
        : list ? litryn_live_paragraph_list(s->live, c->target, &id, &owner)
               : litryn_live_paragraph_counted(s->live, c->target, &id, &owner);
    if (r == LITRYN_OK && c->frame_fields != 6 && !litryn_authored_handle_is_valid(owner))
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT; /* The paragraph stands in no such element. */
    }
    /* A style's name, written only when a style has it: the element's, or its label's. */
    if (r == LITRYN_OK && c->frame_fields != 6 && c->frame_columns >= (list ? 3u : 2u) && c->length)
    {
        r = style_declared(s, c->revision, c->text, c->length);
    }
    if (r == LITRYN_OK && c->frame_fields != 6)
    {
        r = element_option(s, c, id, owner,
                           list ? paragraph_list_options[c->frame_columns]
                                : paragraph_counted_options[c->frame_columns],
                           &bytes, &edit);
    }
    r = r == LITRYN_OK ? element_option_made(s, c, &edit, receipt) : r;
    litryn_vector_destroy(&bytes);
    litryn_spelling_destroy(&kind_room);
    return r;
}

litryn_result litryn_editor_session_element_style_command(litryn_editor_session *s,
                                                          const litryn_editor_command *c,
                                                          litryn_editor_receipt *receipt)
{
    litryn_live_format_selection selection;
    litryn_source_id id = {0};
    litryn_authored_edit_selection at = {0};
    litryn_authored_handle element = litryn_authored_handle_null();
    litryn_vector bytes = {0};
    litryn_source_edit edit = {0};
    litryn_result r = c->length && (!c->text || memchr(c->text, 0, c->length))
                          ? LITRYN_ERROR_INVALID_ARGUMENT
                          : litryn_editor_session_selected(s, c, &selection);
    if (r == LITRYN_OK)
    {
        r = litryn_live_element_round(s->live, selection, &id, &at, &element);
        if (r != LITRYN_OK)
        {
            litryn_editor_session_named_refusal(s, receipt);
        }
    }
    r = r == LITRYN_OK && c->length ? style_declared(s, c->revision, c->text, c->length) : r;
    r = r == LITRYN_OK ? element_option(s, c, id, element, "style", &bytes, &edit) : r;
    r = r == LITRYN_OK ? element_option_made(s, c, &edit, receipt) : r;
    if (r == LITRYN_OK)
    {
        const size_t start = litryn_edits_place(&edit, 1, at.start);
        const size_t end = litryn_edits_place(&edit, 1, at.start + at.length);
        litryn_editor_session_named_range(s, litryn_live_get(s->live).revision, start, end - start,
                                          receipt);
    }
    litryn_vector_destroy(&bytes);
    return r;
}

/* Whether `b` is an ASCII letter or digit. */
static bool alphanumeric(char b)
{
    return (b >= 'a' && b <= 'z') || (b >= 'A' && b <= 'Z') || (b >= '0' && b <= '9');
}

/* Whether `b` is one of `set`'s bytes; NUL never is. */
static bool one_of(char b, const char *set)
{
    return b && strchr(set, b);
}

/* Whether `bytes` are an expression an option may be written as: names, numbers with their
 * units, arithmetic and balanced parentheses, nothing that could end the option's argument. */
static bool bound_expression(const char *bytes, size_t length)
{
    size_t depth = 0;
    for (size_t i = 0; i < length; ++i)
    {
        const char b = bytes[i];
        if (b == '(')
        {
            ++depth;
        }
        else if (b == ')' ? !depth-- : !alphanumeric(b) && !one_of(b, "_.-+*/% "))
        {
            return false;
        }
    }
    return !depth;
}

/* Whether the expression `bytes` reads the shared value named `id`: a name standing alone, not
 * a number's unit (`12pt`), a record's field (`.width`) or part of a longer name. */
static bool bound_reads(const char *bytes, size_t length, const char *id)
{
    const size_t n = strlen(id);
    for (size_t i = 0; i + n <= length; ++i)
    {
        const bool before = i && (alphanumeric(bytes[i - 1]) || one_of(bytes[i - 1], "_.-"));
        const bool after =
            i + n < length && (alphanumeric(bytes[i + n]) || one_of(bytes[i + n], "_-"));
        if (!before && !after && !memcmp(bytes + i, id, n))
        {
            return true;
        }
    }
    return false;
}

/* The lengths of the name before `:` in a bound field's text and of the expression after it; false
 * where it is not such. */
static bool bound_parts(const char *bytes, size_t length, size_t *name, size_t *expression)
{
    const char *const colon = memchr(bytes, ':', length);
    *name = colon ? (size_t)(colon - bytes) : 0;
    *expression = colon ? length - *name - 1 : 0;
    return *name && *expression && !memchr(bytes, 0, length) &&
           bound_expression(colon + 1, *expression);
}

/* A field bound to a shared value (LITRYN_EDITOR_PARAGRAPH_FIELDS writing 7): c->text is the
 * option's name, `:`, and an expression reading at least one value a `\\let` declares (`gutter`,
 * `gutter * 2`), which the option is then written as; the name is copied to `name` and the
 * expression to `spelling`; `name`, which the caller initialized, holds the name whole. Whether
 * the field takes what it gives, the planned commitment's own check decides (a colour where a
 * length belongs is a problem, and a plan adding one is refused). */
static litryn_result bound_field(litryn_editor_session *s, const litryn_editor_command *c,
                                 litryn_spelling *name, litryn_spelling *spelling)
{
    size_t named;
    size_t read;
    if (!bound_parts(c->text, c->length, &named, &read))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const char *const bytes = c->text;
    litryn_result r = litryn_spelling_append(name, bytes, named);
    r = r == LITRYN_OK ? litryn_spelling_append(spelling, bytes + named + 1, read) : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_publishing_report report = {0};
    r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    bool reads = false;
    for (size_t i = 0; r == LITRYN_OK && !reads && i < view.value_count; ++i)
    {
        reads = bound_reads(spelling->bytes, read, view.values[i].id);
    }
    litryn_publishing_report_destroy(&report);
    return r == LITRYN_OK && !reads ? LITRYN_ERROR_INVALID_ARGUMENT : r;
}

/* A bound field's proposal (litryn_live_paragraph_fields admits): the session, and the problem a
 * refused one names. */
typedef struct bound_check
{
    litryn_editor_session *session;
    unsigned problem;
    bool refused;
} bound_check;

/* Whether a bound field's planned edits leave a graph: an expression giving a kind its option
 * does not take is refused, nothing written. */
static litryn_result bound_admits(void *context, const litryn_source_edit *edits, size_t count,
                                  bool *admitted)
{
    bound_check *check = context;
    const litryn_result r = litryn_editor_session_proposal_edits_resolve(
        check->session, edits, count, admitted, &check->problem);
    check->refused = r == LITRYN_OK && !*admitted;
    return r;
}

/* A `protrusion-amounts` list spelled from c->text, the editor's entries
 * (litryn_protrusion_amounts_spell), appended; none refuses. */
static litryn_result amounts_spelling(litryn_editor_session *s, const litryn_editor_command *c,
                                      litryn_spelling *out)
{
    litryn_vector list;
    litryn_result r = litryn_vector_init(&list, s->allocator, 1, 1);
    r = r == LITRYN_OK ? litryn_protrusion_amounts_spell(c->text, c->length, &list) : r;
    r = r == LITRYN_OK && !list.length ? LITRYN_ERROR_INVALID_ARGUMENT : r;
    r = r == LITRYN_OK ? litryn_spelling_append(out, list.data, list.length) : r;
    litryn_vector_destroy(&list);
    return r;
}

/* A paragraph value's spelling (litryn_publishing_paragraph_spelling), appended. */
static litryn_result paragraph_spelling(const litryn_publishing *graph,
                                        const litryn_editor_command *c, litryn_spelling *out)
{
    char spelled[64] = {0};
    const litryn_result r = litryn_publishing_paragraph_spelling(
        graph, c->paragraph_field, c->paragraph_length, c->paragraph_choice, spelled);
    return r == LITRYN_OK ? litryn_spelling_add(out, spelled) : r;
}

/* A paragraph's own fields (LITRYN_EDITOR_PARAGRAPH_FIELDS): a SET's value spelled and checked
 * as a style's would be, then the change planned and committed as one edit. */
static litryn_result
paragraph_fields_command(litryn_editor_session *s, const litryn_editor_command *c,
                         litryn_live_format_selection selection, litryn_live_format_info *info,
                         litryn_live_update *update, litryn_authored_edit_post_selection *post,
                         unsigned *problem)
{
    litryn_live_paragraph_fields fields = {
        .action = (litryn_live_paragraph_action)c->furniture_field, .compact = c->compact_source};
    /* The value written, whole however long; a box option's value and its spelling, a paint's
     * name among them. */
    litryn_spelling spelling;
    litryn_spelling value;
    litryn_spelling box;
    litryn_spelling_init(&spelling, s->allocator);
    litryn_spelling_init(&value, s->allocator);
    litryn_spelling_init(&box, s->allocator);
    /* A bound field's option name, whole. */
    litryn_spelling name;
    litryn_spelling_init(&name, s->allocator);
    bound_check check = {.session = s};
    litryn_result r = LITRYN_OK;
    if (fields.action == LITRYN_LIVE_PARAGRAPH_NEW_STYLE)
    {
        fields.style = c->style;
    }
    else if (fields.action == LITRYN_LIVE_PARAGRAPH_SET && c->frame_fields == 7)
    {
        r = bound_field(s, c, &name, &spelling);
        fields.name = name.bytes;
        fields.admits = bound_admits;
        fields.context = &check;
    }
    else if (fields.action == LITRYN_LIVE_PARAGRAPH_SET && c->frame_fields == 8)
    {
        /* A `protrusion-amounts` list from the editor's entries, checked by the graph as a bound
         * field is. */
        fields.name = "protrusion-amounts";
        r = amounts_spelling(s, c, &spelling);
        fields.admits = bound_admits;
        fields.context = &check;
    }
    else if (fields.action == LITRYN_LIVE_PARAGRAPH_SET && c->frame_fields == 1)
    {
        fields.name = litryn_property_name(LITRYN_PROPERTY_TEXT, (size_t)c->property.field);
        r = !fields.name          ? LITRYN_ERROR_INVALID_ARGUMENT
            : c->property.inherit ? LITRYN_OK
                                  : litryn_publishing_property_spelling(c->property, &spelling);
    }
    else if (fields.action == LITRYN_LIVE_PARAGRAPH_SET)
    {
        litryn_publishing_report report = {0};
        r = litryn_editor_session_publishing(s, c->revision, &report);
        if (r == LITRYN_OK && report.outcome != LITRYN_PUBLISHING_READY)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (r == LITRYN_OK && c->frame_fields == 2)
        {
            fields.name = litryn_publishing_paragraph_field_name(c->paragraph_field);
            /* A first line's style is a style's name, the command's style. */
            r = !fields.name || c->paragraph_inherit
                    ? (fields.name ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT)
                : c->paragraph_field == LITRYN_PUBLISHING_FIRST_LINE_STYLE
                    ? litryn_publishing_first_line_spelling(report.result, c->style, &box)
                    : paragraph_spelling(report.result, c, &spelling);
            /* A style that sets what a first line cannot take names that problem. */
            *problem =
                r != LITRYN_OK && fields.name && !c->paragraph_inherit &&
                        c->paragraph_field == LITRYN_PUBLISHING_FIRST_LINE_STYLE
                    ? LITRYN_PUBLISHING_HINT_PROBLEM_BASE + LITRYN_PUBLISHING_HINT_FIRST_LINE_STYLE
                    : 0;
        }
        else if (r == LITRYN_OK && c->frame_columns >= FIRST_INSET_SIDE)
        {
            /* A side of its inset: a length in points or `0`, written `0pt`; empty, the
             * paragraph's own side taken away. */
            r = litryn_editor_session_text_name(&value, c);
            r = r == LITRYN_OK ? litryn_publishing_box_spelling(report.result, 2, value.bytes,
                                                                &fields.name, &box)
                               : r;
            fields.side = c->frame_columns - FIRST_INSET_SIDE + 1;
        }
        else if (r == LITRYN_OK && c->frame_columns >= LITRYN_PUBLISHING_BOX_OPTIONS)
        {
            /* A part of its box's stroke; a paint by name or `none`, a width in points. Empty
             * removes the paragraph's own part. */
            fields.box =
                paragraph_box_strokes[c->frame_columns - LITRYN_PUBLISHING_BOX_OPTIONS].part;
            fields.name = "stroke";
            /* The paint's name or the width, written as typed, whole; a paint is checked as a
             * fill's would be. */
            r = litryn_editor_session_text_name(&box, c);
            const char *typed = box.bytes;
            const bool width = fields.box == 2 || fields.box >= 8;
            bool digits = c->length != 0;
            for (size_t i = 0; r == LITRYN_OK && i < c->length; ++i)
            {
                digits = digits && ((typed[i] >= '0' && typed[i] <= '9') ||
                                    (typed[i] == '.' && i && i + 1 < c->length));
            }
            const char *named = NULL;
            if (r == LITRYN_OK)
            {
                r = !c->length ? LITRYN_OK
                    : width
                        ? (digits ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT)
                        : litryn_publishing_box_spelling(report.result, 0, typed, &named, &value);
            }
            if (r != LITRYN_OK && !width && c->length)
            {
                *problem = litryn_editor_session_fill_problem(report.result, true, typed);
            }
        }
        else if (r == LITRYN_OK)
        {
            r = litryn_editor_session_text_name(&value, c);
            r = r == LITRYN_OK ? litryn_publishing_box_spelling(report.result, c->frame_columns,
                                                                value.bytes, &fields.name, &box)
                               : r;
            if (r != LITRYN_OK)
            {
                *problem = litryn_editor_session_fill_problem(report.result, c->frame_columns == 0,
                                                              value.bytes);
            }
        }
        litryn_publishing_report_destroy(&report);
    }
    if (r == LITRYN_OK)
    {
        const litryn_spelling *text = box.length ? &box : &spelling;
        fields.spelling = text->length ? (const unsigned char *)text->bytes : NULL;
        fields.length = text->length;
        r = litryn_live_paragraph_fields_apply(s->live, selection, &fields, info, update, post);
    }
    litryn_spelling_destroy(&name);
    litryn_spelling_destroy(&box);
    litryn_spelling_destroy(&value);
    litryn_spelling_destroy(&spelling);
    if (r == LITRYN_OK && check.refused)
    {
        /* The problem the graph names: a value of another kind than the option takes. */
        *problem = check.problem;
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return r;
}

/* One format chosen for typed text as it is written, its bytes kept in `text`. */
static litryn_result typing_format_spelled(const litryn_editor_typing_format *f,
                                           litryn_held_text *text, litryn_spelling *spelling,
                                           litryn_live_typing_format *out)
{
    size_t name;
    size_t value;
    *out = (litryn_live_typing_format){.mark = f->wrapper, .on = f->on};
    switch (f->kind)
    {
        case LITRYN_EDITOR_TYPING_MARK:
            return f->wrapper <= LITRYN_AUTHORED_WRAPPER_UNDERLINE ? LITRYN_OK
                                                                   : LITRYN_ERROR_INVALID_ARGUMENT;
        case LITRYN_EDITOR_TYPING_PROPERTY:
        {
            out->property = litryn_property_name(LITRYN_PROPERTY_TEXT, (size_t)f->property.field);
            if (!out->property || f->property.inherit)
            {
                return out->property ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const litryn_result r = litryn_publishing_property_spelling(f->property, spelling);
            out->length = spelling->length;
            return r == LITRYN_OK ? litryn_held_text_copy(text, spelling->bytes, &out->value) : r;
        }
        case LITRYN_EDITOR_TYPING_BOUND:
        {
            if (!bound_parts(f->text, f->length, &name, &value) ||
                litryn_property_class_of(f->text, name) != LITRYN_PROPERTY_TEXT)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const litryn_result r = litryn_held_text_hold(text, f->text, name, &out->property);
            out->length = value;
            return r == LITRYN_OK ? litryn_held_text_hold(text, (const char *)f->text + name + 1,
                                                          value, &out->value)
                                  : r;
        }
        case LITRYN_EDITOR_TYPING_STYLE:
            if (!f->length || memchr(f->text, 0, f->length))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            out->property = "style";
            out->length = f->length;
            return litryn_held_text_hold(text, f->text, f->length, &out->value);
        case LITRYN_EDITOR_TYPING_KEPT:
            break; /* The first alone, which is no change of what stands there. */
    }
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

litryn_result litryn_editor_session_typing_formats(litryn_editor_session *s,
                                                   const litryn_editor_command *c,
                                                   litryn_editor_typing_formats *out)
{
    const bool kept = c->format_count && c->formats->kind == LITRYN_EDITOR_TYPING_KEPT;
    litryn_held_text_init(&out->text, s->allocator);
    litryn_result r =
        litryn_vector_init(&out->formats, s->allocator, sizeof(litryn_live_typing_format),
                           _Alignof(litryn_live_typing_format));
    for (size_t i = kept; r == LITRYN_OK && i < c->format_count; ++i)
    {
        litryn_live_typing_format format;
        litryn_spelling spelling;
        litryn_spelling_init(&spelling, s->allocator);
        r = typing_format_spelled(&c->formats[i], &out->text, &spelling, &format);
        litryn_spelling_destroy(&spelling);
        r = r == LITRYN_OK ? litryn_vector_append(&out->formats, &format, 1) : r;
    }
    if (r == LITRYN_OK)
    {
        litryn_live_typing_formats(s->live, kept ? c->formats->revision : 0, out->formats.data,
                                   out->formats.length, c->compact_source);
    }
    return r;
}

void litryn_editor_session_typing_formats_end(litryn_editor_session *s,
                                              litryn_editor_typing_formats *f)
{
    litryn_live_typing_formats(s->live, 0, NULL, 0, false);
    litryn_vector_destroy(&f->formats);
    litryn_held_text_destroy(&f->text);
}

litryn_result litryn_editor_session_format_command(litryn_editor_session *s,
                                                   const litryn_editor_command *c, bool apply,
                                                   litryn_editor_receipt *receipt)
{
    litryn_live_format_selection selection;
    litryn_result r = litryn_editor_session_selected(s, c, &selection);
    litryn_authored_edit_post_selection post = {0};
    if (r == LITRYN_OK && c->kind == LITRYN_EDITOR_PARAGRAPH_COMPOSITION && c->format_visual &&
        !c->composition_inherit)
    {
        litryn_live_composition_state now;
        r = litryn_live_paragraph_settings(s->live, c->target, &now);
        if (r == LITRYN_OK && !composition_admits(&now.resolution, c->composition_field,
                                                  c->composition_amount, false))
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    /* An option of the list or numbered element round the paragraph, written on it, or of that
     * element's kind, written in its `for:` style. */
    const bool list =
        c->kind == LITRYN_EDITOR_PARAGRAPH_FIELDS && c->frame_fields >= 4 && c->frame_fields <= 6;
    if (r == LITRYN_OK && list)
    {
        r = owner_field_command(s, c, receipt);
    }
    else if (r == LITRYN_OK && c->kind == LITRYN_EDITOR_PARAGRAPH_FIELDS)
    {
        r = paragraph_fields_command(s, c, selection, &receipt->format, &receipt->update, &post,
                                     &receipt->refusal_problem);
    }
    else if (r == LITRYN_OK)
    {
        r = c->kind == LITRYN_EDITOR_PARAGRAPH_COMPOSITION
                ? litryn_live_paragraph_composition(
                      s->live, selection,
                      (litryn_live_composition_change){c->composition_field, c->composition_amount,
                                                       c->composition_inherit, c->compact_source},
                      &receipt->format, &receipt->update, &post)
            : c->kind == LITRYN_EDITOR_PARAGRAPH_STYLE
                ? litryn_live_paragraph_style(s->live, selection, c->style, &receipt->format,
                                              &receipt->update, &post)
            : c->kind == LITRYN_EDITOR_PARAGRAPH_KIND
                ? litryn_live_paragraph_kind_apply(s->live, selection, c->paragraph_kind, c->level,
                                                   c->compact_source, apply, &receipt->format,
                                                   &receipt->update, &post)
            : c->kind == LITRYN_EDITOR_TEXT_STYLE
                ? litryn_live_named_style(s->live, selection, c->style, c->compact_source,
                                          &receipt->format, &receipt->update, &post)
                : litryn_live_format(s->live, selection, c->wrapper, apply, c->wrapper_state,
                                     c->compact_source, &receipt->format, &receipt->update, &post);
    }
    if (r == LITRYN_OK &&
        (c->kind == LITRYN_EDITOR_TEXT_STYLE || c->kind == LITRYN_EDITOR_PARAGRAPH_STYLE ||
         c->kind == LITRYN_EDITOR_PARAGRAPH_KIND ||
         c->kind == LITRYN_EDITOR_PARAGRAPH_COMPOSITION ||
         c->kind == LITRYN_EDITOR_PARAGRAPH_FIELDS) &&
        !list && !receipt->format.set_on)
    {
        /* What it would be where the paragraph stands. */
        receipt->refusal_problem = receipt->format.problem;
        if (c->kind == LITRYN_EDITOR_PARAGRAPH_KIND)
        {
            litryn_editor_session_named_refusal(s, receipt);
        }
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r == LITRYN_OK && post.source_id.value &&
        post.revision == litryn_live_get(s->live).revision)
    {
        litryn_editor_session_named_range(s, post.revision, post.start, post.length, receipt);
    }
    return r;
}

static litryn_result settings_origin(const litryn_authored_result *authored,
                                     litryn_authored_handle handle,
                                     litryn_authored_origin_role role, litryn_authored_origin *out);

litryn_result litryn_editor_session_composition(litryn_editor_session *s, litryn_u64 revision,
                                                litryn_editor_composition_state *out)
{
    if (!s || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (revision != litryn_live_get(s->live).revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    document_settings d;
    litryn_result r = litryn_editor_session_document_acquire(s, revision, &d);
    if (r != LITRYN_OK)
    {
        return r;
    }
    const litryn_composition_resolution resolution = d.resolution;
    litryn_editor_composition_state state = {.revision = revision,
                                             .spec = resolution.spec,
                                             .outcome = resolution.outcome,
                                             .specified = resolution.specified};
    for (size_t i = 0; i < LITRYN_COMPOSITION_FIELD_COUNT; ++i)
    {
        const litryn_authored_origin o = resolution.origins[i];
        if ((resolution.specified & (1u << i)) && !o.source_entry &&
            litryn_source_projection_to_utf16(s->projection, revision, o.start, &state.from[i]) ==
                LITRYN_OK &&
            litryn_source_projection_to_utf16(s->projection, revision, o.start + o.length,
                                              &state.to[i]) == LITRYN_OK)
        {
            state.revealable |= 1u << i;
        }
    }
    r = litryn_editor_session_language_acquire(s, &d, &state.language);
    litryn_editor_session_document_release(&d);
    if (r != LITRYN_OK)
    {
        return r;
    }
    const litryn_authored_origin language_origin = state.language.origin;
    state.language_revealable =
        state.language.present && language_origin.length &&
        litryn_source_projection_to_utf16(s->projection, revision, language_origin.start,
                                          &state.language_from) == LITRYN_OK &&
        litryn_source_projection_to_utf16(s->projection, revision,
                                          language_origin.start + language_origin.length,
                                          &state.language_to) == LITRYN_OK;
    *out = state;
    return LITRYN_OK;
}

void litryn_editor_composition_state_destroy(litryn_editor_composition_state *state)
{
    if (state)
    {
        litryn_document_language_destroy(&state->language);
    }
}

static void composition_origins(litryn_editor_session *s, litryn_u64 revision,
                                const litryn_composition_resolution *resolution,
                                litryn_editor_composition_state *state)
{
    state->revision = revision;
    state->spec = resolution->spec;
    state->outcome = resolution->outcome;
    state->specified = resolution->specified;
    for (size_t i = 0; i < LITRYN_COMPOSITION_FIELD_COUNT; ++i)
    {
        state->scopes[i] = resolution->scopes[i];
        const litryn_authored_origin o = resolution->origins[i];
        /* An included file's value is no range of this source (LANGUAGE §7). */
        if ((resolution->specified & (1u << i)) && !(state->scope_mixed & (1u << i)) &&
            !o.source_entry &&
            litryn_source_projection_to_utf16(s->projection, revision, o.start, &state->from[i]) ==
                LITRYN_OK &&
            litryn_source_projection_to_utf16(s->projection, revision, o.start + o.length,
                                              &state->to[i]) == LITRYN_OK)
        {
            state->revealable |= 1u << i;
        }
    }
}

litryn_result litryn_editor_session_paragraph_settings(litryn_editor_session *s,
                                                       litryn_live_edit_target target,
                                                       litryn_editor_composition_state *out)
{
    if (!s || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_live_composition_state resolved;
    litryn_result r = litryn_live_paragraph_settings(s->live, target, &resolved);
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_editor_composition_state state = {.paragraphs = resolved.paragraphs,
                                             .style = resolved.style,
                                             .mixed = resolved.mixed,
                                             .scope_mixed = resolved.scope_mixed,
                                             .style_mixed = resolved.style_mixed};
    composition_origins(s, target.revision, &resolved.resolution, &state);
    state.specified = 0;
    for (size_t i = 0; i < LITRYN_COMPOSITION_FIELD_COUNT; ++i)
    {
        if (resolved.resolution.scopes[i] == LITRYN_COMPOSITION_LOCAL_SCOPE)
        {
            state.specified |= 1u << i;
        }
    }
    *out = state;
    return LITRYN_OK;
}

litryn_result litryn_editor_session_style_settings(litryn_editor_session *s, litryn_u64 revision,
                                                   const char *style,
                                                   litryn_editor_composition_state *out)
{
    if (!s || !out || !style)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_report graph = {0};
    litryn_result r = litryn_editor_session_publishing(s, revision, &graph);
    litryn_authored_source_entry entry;
    if (r == LITRYN_OK)
    {
        r = litryn_authored_result_source(litryn_live_authored(s->live), 0, &entry);
    }
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = graph.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(graph.result, &view)
                                                     : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_composition_resolution resolved;
    litryn_flow_budget budget = {.max_visits = 100000, .max_bytes = 1000000};
    /* The document's style before there is a `\\document` is the document's defaults. */
    const bool unwritten =
        r == LITRYN_OK && !strcmp(style, LITRYN_PUBLISHING_DOCUMENT_STYLE) &&
        (view.document_style == SIZE_MAX || strcmp(view.styles[view.document_style].id, style));
    if (r == LITRYN_OK)
    {
        r = litryn_composition_resolve_scope(s->allocator, litryn_live_source(s->live), entry.id,
                                             litryn_live_authored(s->live), &budget, graph.result,
                                             SIZE_MAX, unwritten ? NULL : style,
                                             litryn_authored_handle_null(), &resolved);
    }
    if (r == LITRYN_OK)
    {
        litryn_editor_composition_state state = {0};
        composition_origins(s, revision, &resolved, &state);
        state.specified = 0;
        for (size_t i = 0; i < view.style_count; ++i)
        {
            if (!strcmp(style, view.styles[i].id))
            {
                state.style = i + 1;
                if (litryn_authored_handle_is_valid(view.styles[i].composition))
                {
                    for (size_t field = 0; field < LITRYN_COMPOSITION_FIELD_COUNT; ++field)
                    {
                        if (litryn_authored_handle_equal(resolved.records[field],
                                                         view.styles[i].composition))
                        {
                            state.specified |= 1u << field;
                        }
                    }
                }
            }
        }
        *out = state;
    }
    litryn_publishing_report_destroy(&graph);
    return r;
}

litryn_result litryn_editor_session_story_settings(litryn_editor_session *s, litryn_u64 revision,
                                                   const char *story,
                                                   litryn_editor_composition_state *out)
{
    if (!s || !out || !story)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_report graph = {0};
    litryn_result r = litryn_editor_session_publishing(s, revision, &graph);
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = graph.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(graph.result, &view)
                                                     : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_composition_resolution resolved;
    const litryn_publishing_story *text = NULL;
    if (r == LITRYN_OK)
    {
        r = story_composition_resolve(s, graph.result, &view, story, &text, &resolved);
    }
    if (r == LITRYN_OK)
    {
        /* The fields its wrapper sets, and the wrapper's style as a paragraph's. */
        litryn_editor_composition_state state = {0};
        composition_origins(s, revision, &resolved, &state);
        state.specified = 0;
        for (size_t field = 0; field < LITRYN_COMPOSITION_FIELD_COUNT; ++field)
        {
            if (resolved.scopes[field] == LITRYN_COMPOSITION_LOCAL_SCOPE)
            {
                state.specified |= 1u << field;
            }
        }
        const char *style = scope_style(text);
        for (size_t i = 0; style && i < view.style_count; ++i)
        {
            if (!strcmp(style, view.styles[i].id))
            {
                state.style = i + 1;
            }
        }
        *out = state;
    }
    litryn_publishing_report_destroy(&graph);
    return r;
}

static litryn_result settings_origin(const litryn_authored_result *authored,
                                     litryn_authored_handle handle,
                                     litryn_authored_origin_role role, litryn_authored_origin *out)
{
    litryn_authored_node_info node;
    litryn_result r = litryn_authored_result_node(authored, handle, &node);
    if (r != LITRYN_OK)
    {
        return r;
    }
    bool found = false;
    for (size_t i = 0; i < node.origin_count; ++i)
    {
        litryn_authored_origin o;
        r = litryn_authored_result_origin(authored, handle, i, &o);
        if (r != LITRYN_OK)
        {
            return r;
        }
        if (o.role == role)
        {
            if (found || o.source_entry)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            found = true;
            *out = o;
        }
    }
    return found ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

litryn_result litryn_editor_session_language_command(litryn_editor_session *s,
                                                     const litryn_editor_command *c,
                                                     litryn_live_update *out)
{
    /* A tag is letters and digits in subtags joined by hyphens, of any length: held whole. */
    if (!c->length || !c->text || c->length > SIZE_MAX / 2 - 64)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    unsigned char *tag = NULL;
    litryn_result r = litryn_allocate(s->allocator, c->length + 1, 1, (void **)&tag);
    if (r != LITRYN_OK)
    {
        return r;
    }
    memcpy(tag, c->text, c->length);
    tag[c->length] = 0;
    /* Room for what the planners write: the tag quoted, and the document's option list with it
     * when that list is rewritten whole. */
    const size_t capacity = 2 * c->length + 64 + s->text->length;
    char *bytes = NULL;
    r = !litryn_presentation_language(tag, c->length)
            ? LITRYN_ERROR_INVALID_ARGUMENT
            : litryn_allocate(s->allocator, capacity, 1, (void **)&bytes);
    document_settings d = {0};
    bool acquired = false;
    if (r == LITRYN_OK)
    {
        r = litryn_editor_session_document_acquire(s, c->revision, &d);
        acquired = r == LITRYN_OK;
    }
    litryn_document_language language = {0};
    if (r == LITRYN_OK)
    {
        r = d.config.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED ||
                    litryn_live_syntax_problem_count(s->live)
                ? LITRYN_ERROR_INVALID_ARGUMENT
                : litryn_editor_session_language_acquire(s, &d, &language);
    }
    if (r == LITRYN_OK && language.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED)
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const bool same = r == LITRYN_OK && language.present && language.length == c->length &&
                      !memcmp(language.text, tag, c->length);
    litryn_document_language_destroy(&language);
    /* The language is set on the document's style itself, over any base or library value. */
    litryn_source_edit edits[2];
    size_t count = 0;
    if (r == LITRYN_OK && !same && d.style && !d.style->library &&
        !litryn_editor_session_document_bare(&d))
    {
        litryn_publishing_style_plan plan;
        const litryn_publishing_property_change change = {
            .field = LITRYN_PRESENTATION_LANGUAGE, .text = tag, .length = c->length};
        r = litryn_publishing_style_property(d.graph.result, litryn_live_source(s->live), d.id,
                                             c->revision, d.style->id, change, bytes, capacity,
                                             &plan);
        if (r == LITRYN_OK)
        {
            memcpy(edits, plan.edits, plan.count * sizeof(*edits));
            count = plan.count;
        }
    }
    else if (r == LITRYN_OK && !same)
    {
        litryn_spelling option;
        litryn_spelling_init(&option, s->allocator);
        r = litryn_spelling_add(&option, "language: \"");
        r = r == LITRYN_OK ? litryn_spelling_append(&option, tag, c->length) : r;
        r = r == LITRYN_OK ? litryn_spelling_add(&option, "\"") : r;
        r = r == LITRYN_OK ? litryn_editor_session_document_options(
                                 s, &d, c->revision, option.bytes, bytes, capacity, edits, &count)
                           : r;
        litryn_spelling_destroy(&option);
    }
    if (acquired)
    {
        litryn_editor_session_document_release(&d);
    }
    if (r == LITRYN_OK && count)
    {
        r = litryn_live_config_apply_edits(s->live, c->revision, edits, count,
                                           c->format_visual ? &c->target : NULL, out);
    }
    else if (r == LITRYN_OK)
    {
        *out = (litryn_live_update){.revision = c->revision};
    }
    litryn_deallocate(s->allocator, bytes, bytes ? capacity : 0, 1);
    litryn_deallocate(s->allocator, tag, c->length + 1, 1);
    return r;
}

/* The document style's argument list with its composition-class options replaced by `options`
 * (NULL removes them), as one edit of the whole list. */
static litryn_result record_options_list(litryn_editor_session *s, const document_settings *d,
                                         const char *options, char *bytes, size_t capacity,
                                         litryn_source_edit *edit)
{
    const litryn_authored_result *authored = litryn_live_authored(s->live);
    const litryn_authored_origin list = d->style->whole;
    if (list.source_entry || list.start > s->text->length ||
        list.length > s->text->length - list.start || list.length < 2 || list.length >= capacity)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    memcpy(bytes, s->text->bytes + list.start, list.length);
    size_t length = list.length;
    litryn_authored_node_info call;
    litryn_result r = litryn_authored_result_node(authored, d->style->composition, &call);
    for (size_t i = call.entry_count; r == LITRYN_OK && i-- > 0;)
    {
        litryn_authored_entry entry;
        litryn_authored_node_info target;
        r = litryn_authored_result_entry(authored, d->style->composition, i, &entry);
        if (r == LITRYN_OK)
        {
            r = litryn_authored_result_node(authored, entry.target, &target);
        }
        if (r != LITRYN_OK || entry.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT ||
            target.kind != LITRYN_AUTHORED_BINDING)
        {
            continue;
        }
        litryn_authored_origin binding;
        r = settings_origin(authored, entry.target, LITRYN_AUTHORED_ORIGIN_WHOLE, &binding);
        if (r != LITRYN_OK)
        {
            break;
        }
        size_t from = binding.start - list.start;
        size_t to = from + binding.length;
        size_t key = from;
        while (key < to && bytes[key] != ':' && bytes[key] != ' ')
        {
            ++key;
        }
        if (litryn_property_class_of((const unsigned char *)bytes + from, key - from) !=
            LITRYN_PROPERTY_COMPOSITION)
        {
            continue;
        }
        size_t after = to;
        while (after < length && (bytes[after] == ' ' || bytes[after] == '\t'))
        {
            ++after;
        }
        if (after < length && bytes[after] == ',')
        {
            to = after + 1;
            while (to < length && bytes[to] == ' ')
            {
                ++to;
            }
        }
        else
        {
            size_t before = from;
            while (before > 1 && (bytes[before - 1] == ' ' || bytes[before - 1] == '\t' ||
                                  bytes[before - 1] == '\r' || bytes[before - 1] == '\n'))
            {
                --before;
            }
            if (before > 1 && bytes[before - 1] == ',')
            {
                from = before - 1;
            }
        }
        for (size_t k = from; k + 1 < to; ++k)
        {
            if (bytes[k] == '-' && bytes[k + 1] == '-')
            {
                return LITRYN_ERROR_INVALID_ARGUMENT; /* A comment is never removed. */
            }
        }
        memmove(bytes + from, bytes + to, length - to);
        length -= to - from;
    }
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (!strcmp(d->style->id, LITRYN_PUBLISHING_DOCUMENT_STYLE))
    {
        /* The `\\document` call has no subject: the options lead its list, and a list left
         * empty goes with its parentheses, a bare `\\document`. */
        const bool empty = length == 2;
        const size_t n = options ? strlen(options) : 0;
        const size_t added = !options ? 0 : empty ? n : n + 2;
        if (length + added >= capacity)
        {
            return LITRYN_ERROR_LIMIT;
        }
        if (!options && empty)
        {
            length = 0;
        }
        else if (options)
        {
            memmove(bytes + 1 + added, bytes + 1, length - 1);
            memcpy(bytes + 1, options, n);
            if (!empty)
            {
                memcpy(bytes + 1 + n, ", ", 2);
            }
            length += added;
        }
    }
    else if (options)
    {
        /* After the subject: before `)` as `, options`, else after its comma as ` options,`. */
        size_t at = 1;
        while (at < length && bytes[at] != ',' && bytes[at] != ')')
        {
            ++at;
        }
        const size_t n = strlen(options);
        const bool closing = at < length && bytes[at] == ')';
        const size_t added = n + 2;
        if (at >= length || length + added >= capacity)
        {
            return LITRYN_ERROR_LIMIT;
        }
        const size_t place = closing ? at : at + 1;
        memmove(bytes + place + added, bytes + place, length - place);
        if (closing)
        {
            memcpy(bytes + place, ", ", 2);
            memcpy(bytes + place + 2, options, n);
        }
        else
        {
            bytes[place] = ' ';
            memcpy(bytes + place + 1, options, n);
            bytes[place + 1 + n] = ',';
        }
        length += added;
    }
    *edit = (litryn_source_edit){list.start, list.length, bytes, length};
    return LITRYN_OK;
}

/* The document style's composition record from typed fields, or removed with none: one
 * transaction, one Undo step. The editor's shortcuts write their values through it. The record
 * replaces `\\document`'s own composition options, so a field it would inherit without them, from
 * the style its `style:` names or the engine's defaults, is left out. */
litryn_result litryn_editor_session_composition_record(litryn_editor_session *s,
                                                       const litryn_editor_command *c,
                                                       litryn_live_update *out)
{
    const bool given = c->composition_count != 0;
    char options[400] = {0};
    litryn_composition_spec desired = litryn_composition_defaults();
    if (given)
    {
        /* Every given field is checked as given. */
        litryn_result r = litryn_composition_options_text(
            c->composition_fields, c->composition_values, c->composition_count, true, &desired,
            options, sizeof(options));
        if (r != LITRYN_OK || c->composition_count > LITRYN_COMPOSITION_FIELD_COUNT)
        {
            return r != LITRYN_OK ? r : LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    document_settings d;
    litryn_result r = litryn_editor_session_document_acquire(s, c->revision, &d);
    if (r != LITRYN_OK)
    {
        return r;
    }
    const litryn_composition_resolution resolution = d.resolution;
    litryn_composition_resolution inherited = {.outcome = LITRYN_DOCUMENT_CONFIG_RESOLVED,
                                               .spec = litryn_composition_defaults()};
    if (given && d.graph.outcome == LITRYN_PUBLISHING_READY && d.style && d.style->base != SIZE_MAX)
    {
        litryn_flow_budget budget = {.max_visits = 100000, .max_bytes = 1000000};
        const litryn_composition_spec engine = litryn_composition_defaults();
        r = litryn_composition_resolve_over(s->allocator, litryn_live_source(s->live), d.id,
                                            litryn_live_authored(s->live), &budget, d.graph.result,
                                            &engine, d.view.styles[d.style->base].id,
                                            litryn_authored_handle_null(), &inherited);
    }
    litryn_editor_session_document_release(&d);
    if (r != LITRYN_OK || resolution.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED ||
        litryn_live_syntax_problem_count(s->live))
    {
        return r != LITRYN_OK ? r : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_composition_field fields[LITRYN_COMPOSITION_FIELD_COUNT];
    long amounts[LITRYN_COMPOSITION_FIELD_COUNT];
    const size_t kept =
        composition_changed(&inherited, c->composition_fields, c->composition_values,
                            c->composition_count, fields, amounts);
    const bool written = kept != 0;
    if (given)
    {
        /* What the document has once the record stands alone over what it inherits. */
        desired = inherited.spec;
        for (size_t i = 0; i < kept; ++i)
        {
            (void)litryn_composition_set(&desired, fields[i], amounts[i]);
        }
        options[0] = 0;
        litryn_composition_spec spec;
        r = written ? litryn_composition_options_text(fields, amounts, kept, true, &spec, options,
                                                      sizeof(options))
                    : LITRYN_OK;
        if (r != LITRYN_OK)
        {
            return r;
        }
    }
    const litryn_composition_spec old = resolution.spec;
    bool same = old.present == desired.present;
    if (given)
    {
        /* Each spec's hyphen penalty is settled, by alignment where it is not written. */
        same = !memcmp(old.scoring, desired.scoring, sizeof(old.scoring)) &&
               old.justify == desired.justify && old.placement == desired.placement &&
               old.hyphenation == desired.hyphenation && old.protrusion == desired.protrusion &&
               old.direction == desired.direction && old.composer == desired.composer &&
               old.protrusion_amounts == desired.protrusion_amounts &&
               !memcmp(old.word_spacing, desired.word_spacing, sizeof(old.word_spacing)) &&
               !memcmp(old.glyph_scaling, desired.glyph_scaling, sizeof(old.glyph_scaling)) &&
               !memcmp(old.letter_spacing, desired.letter_spacing, sizeof(old.letter_spacing));
    }
    if (same)
    {
        *out = (litryn_live_update){.revision = c->revision};
        return LITRYN_OK;
    }
    /* The record is the document style's composition options, flat in `\\document`: its own
     * composition options are removed, last first so each takes the comma that separates it, and
     * the record's lead the list; other options and every comment stay exact. */
    r = litryn_editor_session_document_acquire(s, c->revision, &d);
    if (r != LITRYN_OK)
    {
        return r;
    }
    char bytes[2048];
    litryn_source_edit edits[2];
    size_t count = 0;
    const bool styled = d.style && litryn_authored_handle_is_valid(d.style->composition);
    if (d.graph.outcome != LITRYN_PUBLISHING_READY || (styled && d.style->library))
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT; /* The document's style is read through its graph. */
    }
    else if (!styled)
    {
        r = written ? litryn_editor_session_document_options(s, &d, c->revision, options, bytes,
                                                             sizeof(bytes), edits, &count)
                    : LITRYN_OK;
    }
    else
    {
        r = record_options_list(s, &d, written ? options : NULL, bytes, sizeof(bytes), edits);
        count = r == LITRYN_OK ? 1 : 0;
    }
    litryn_editor_session_document_release(&d);
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (!count)
    {
        *out = (litryn_live_update){.revision = c->revision};
        return LITRYN_OK;
    }
    return litryn_live_config_apply_edits(s->live, c->revision, edits, count,
                                          c->format_visual ? &c->target : NULL, out);
}

/* A composition field as `\\document` writes it, `hyphenate: false` or, for a part of a record,
 * `word-spacing: (desired: 90%)`; false when `value` is not one the field takes. */
static bool composition_option(litryn_composition_field field_id, long value_number,
                               char option[128])
{
    /* The record a part is written in, by its field's index; NULL for a field of its own. */
    static const char *const records[LITRYN_COMPOSITION_FIELD_COUNT] = {
        [LITRYN_COMPOSITION_WORD_SPACING_MIN] = "word-spacing",
        [LITRYN_COMPOSITION_WORD_SPACING_DESIRED] = "word-spacing",
        [LITRYN_COMPOSITION_WORD_SPACING_MAX] = "word-spacing",
        [LITRYN_COMPOSITION_GLYPH_SCALING_MIN] = "glyph-scaling",
        [LITRYN_COMPOSITION_GLYPH_SCALING_DESIRED] = "glyph-scaling",
        [LITRYN_COMPOSITION_GLYPH_SCALING_MAX] = "glyph-scaling",
        [LITRYN_COMPOSITION_LETTER_SPACING_MIN] = "letter-spacing",
        [LITRYN_COMPOSITION_LETTER_SPACING_DESIRED] = "letter-spacing",
        [LITRYN_COMPOSITION_LETTER_SPACING_MAX] = "letter-spacing",
        [LITRYN_COMPOSITION_LINE_PENALTY] = "scoring",
        [LITRYN_COMPOSITION_AUTOMATIC_PENALTY] = "scoring"};
    char value[64];
    char label[48];
    if (field_id >= LITRYN_COMPOSITION_FIELD_COUNT || field_id < 0 ||
        litryn_composition_value_text(field_id, value_number, value) != LITRYN_OK)
    {
        return false;
    }
    litryn_composition_field_label(field_id, label);
    const char *name = strchr(label, '.') ? strchr(label, '.') + 1 : label;
    const int n = records[field_id]
                      ? snprintf(option, 128, "%s: (%s: %s)", records[field_id], name, value)
                      : snprintf(option, 128, "%s: %s", name, value);
    return n > 0 && n < 128;
}

/* A style's `protrusion-amounts` written as the editor's entries (LITRYN_EDITOR_STYLE_COMPOSITION
 * of that field with text, litryn_protrusion_amounts_spell): the document's (`#document`) among
 * \document's own options, a \document declared or given its list when it has none, or a
 * declared style's in its own call. One source edit, one Undo step; a list the graph refuses
 * names its problem. */
litryn_result litryn_editor_session_amounts_style_command(litryn_editor_session *s,
                                                          const litryn_editor_command *c,
                                                          litryn_editor_receipt *receipt)
{
    if (c->composition_field != LITRYN_COMPOSITION_PROTRUSION_AMOUNTS || c->composition_inherit)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    static const char head[] = "protrusion-amounts: ";
    litryn_spelling option;
    litryn_spelling room;
    litryn_spelling_init(&option, s->allocator);
    litryn_spelling_init(&room, s->allocator);
    litryn_vector bytes = {0};
    litryn_result r = litryn_spelling_add(&option, head);
    r = r == LITRYN_OK ? amounts_spelling(s, c, &option) : r;
    r = r == LITRYN_OK ? litryn_vector_init(&bytes, s->allocator, 1, 1) : r;
    document_settings d = {0};
    r = r == LITRYN_OK ? litryn_editor_session_document_acquire(s, c->revision, &d) : r;
    const bool document = !strcmp(c->style, LITRYN_PUBLISHING_DOCUMENT_STYLE);
    litryn_source_edit edits[2];
    size_t count = 0;
    if (r == LITRYN_OK && document && (!d.style || litryn_editor_session_document_bare(&d)))
    {
        char *text = NULL;
        size_t capacity = 0;
        r = litryn_editor_session_edit_room(&room, option.length, 64, &text, &capacity);
        r = r == LITRYN_OK ? litryn_editor_session_document_options(
                                 s, &d, c->revision, option.bytes, text, capacity, edits, &count)
                           : r;
    }
    else if (r == LITRYN_OK)
    {
        const litryn_publishing_style *style = NULL;
        for (size_t i = 0; !style && i < d.view.style_count; ++i)
        {
            style = !strcmp(d.view.styles[i].id, c->style) ? &d.view.styles[i] : NULL;
        }
        /* A library's or another file's style is not this file's to write. */
        r = !style || style->library || style->whole.source_entry ||
                    !litryn_authored_handle_is_valid(style->call)
                ? LITRYN_ERROR_INVALID_ARGUMENT
                : LITRYN_OK;
        const litryn_option_change change = {.name = "protrusion-amounts",
                                             .spelling = (const unsigned char *)option.bytes +
                                                         sizeof(head) - 1,
                                             .length = option.length - (sizeof(head) - 1)};
        r = r == LITRYN_OK
                ? litryn_options_plan(s->allocator, litryn_live_source(s->live), d.id, c->revision,
                                      litryn_live_authored(s->live), style->call, NULL, &change, 1,
                                      &bytes, edits, c->compact_source)
                : r;
        count = r == LITRYN_OK && (edits[0].delete_length || edits[0].insert_length);
    }
    litryn_editor_session_document_release(&d);
    if (r == LITRYN_OK && count)
    {
        bool resolves = false;
        unsigned problem = 0;
        r = litryn_editor_session_proposal_edits_resolve(s, edits, count, &resolves, &problem);
        if (r == LITRYN_OK && !resolves)
        {
            receipt->refusal_problem = problem;
            receipt->tree_refusal =
                problem ? LITRYN_PUBLISHING_TREE_ACCEPTED : LITRYN_PUBLISHING_TREE_VALUE_INVALID;
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (r == LITRYN_OK && count)
    {
        r = litryn_live_apply_structural(s->live, litryn_live_get(s->live).epoch, c->revision,
                                         edits, count, &receipt->update);
    }
    else if (r == LITRYN_OK)
    {
        receipt->update = (litryn_live_update){.revision = c->revision};
    }
    litryn_vector_destroy(&bytes);
    litryn_spelling_destroy(&room);
    litryn_spelling_destroy(&option);
    return r;
}

/* An option of the document's style (LANGUAGE §6) while there is no `\\document`, or one with no
 * options: written by litryn_editor_session_document_options, which writes `\\document(…)` or its
 * option list. A reset there removes nothing. *handled is false when the style's own options are
 * planned as any style's are. */
static litryn_result document_style_first(litryn_editor_session *s, const litryn_editor_command *c,
                                          bool *handled, litryn_live_update *out)
{
    *handled = false;
    document_settings d;
    litryn_result r = litryn_editor_session_document_acquire(s, c->revision, &d);
    if (r != LITRYN_OK || (d.style && !litryn_editor_session_document_bare(&d)))
    {
        litryn_editor_session_document_release(&d);
        return r;
    }
    *handled = true;
    /* The value and the option written, whole however long. */
    litryn_spelling spelling;
    litryn_spelling option;
    litryn_spelling_init(&spelling, s->allocator);
    litryn_spelling_init(&option, s->allocator);
    char composed[128];
    const char *name = NULL;
    bool reset = false;
    if (c->kind == LITRYN_EDITOR_STYLE_PROPERTY)
    {
        name = litryn_property_name(LITRYN_PROPERTY_TEXT, (size_t)c->property.field);
        reset = c->property.inherit;
        r = !name   ? LITRYN_ERROR_INVALID_ARGUMENT
            : reset ? LITRYN_OK
                    : litryn_publishing_property_spelling(c->property, &spelling);
    }
    else if (c->kind == LITRYN_EDITOR_STYLE_PARAGRAPH)
    {
        reset = c->paragraph_inherit;
        name = litryn_publishing_paragraph_field_name(c->paragraph_field);
        if (!name)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        else if (!reset && c->paragraph_field == LITRYN_PUBLISHING_FIRST_LINE_STYLE)
        {
            /* A style's name: one the document declares (litryn_publishing_style_first_line). */
            size_t i = 0;
            while (i < d.view.style_count && strcmp(d.view.styles[i].id, c->style))
            {
                ++i;
            }
            r = i == d.view.style_count || d.view.styles[i].id[0] == '#'
                    ? LITRYN_ERROR_INVALID_ARGUMENT
                    : litryn_spelling_add(&spelling, c->style);
        }
        else if (!reset)
        {
            r = d.graph.outcome == LITRYN_PUBLISHING_READY
                    ? paragraph_spelling(d.graph.result, c, &spelling)
                    : LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    else
    {
        reset = c->composition_inherit;
        litryn_composition_spec desired = d.resolution.spec;
        desired.present = desired.optimized = true;
        r = !reset && (d.resolution.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED ||
                       litryn_composition_set(&desired, c->composition_field,
                                              c->composition_amount) !=
                           LITRYN_DOCUMENT_CONFIG_RESOLVED ||
                       litryn_composition_validate(&desired) != LITRYN_DOCUMENT_CONFIG_RESOLVED ||
                       !composition_option(c->composition_field, c->composition_amount, composed))
                ? LITRYN_ERROR_INVALID_ARGUMENT
                : litryn_spelling_add(&option, composed);
    }
    if (r == LITRYN_OK && name && !reset)
    {
        r = litryn_spelling_add(&option, name);
        r = r == LITRYN_OK ? litryn_spelling_add(&option, ": ") : r;
        r = r == LITRYN_OK ? litryn_spelling_append(&option, spelling.bytes, spelling.length) : r;
    }
    /* Room for the edit: the option with a \\document round it, or its separators. */
    litryn_spelling room;
    litryn_spelling_init(&room, s->allocator);
    char *bytes = NULL;
    size_t capacity = 0;
    litryn_source_edit edits[2];
    size_t count = 0;
    if (r == LITRYN_OK && !reset)
    {
        r = litryn_editor_session_edit_room(&room, option.length, 64, &bytes, &capacity);
        r = r == LITRYN_OK ? litryn_editor_session_document_options(
                                 s, &d, c->revision, option.bytes, bytes, capacity, edits, &count)
                           : r;
    }
    litryn_editor_session_document_release(&d);
    litryn_spelling_destroy(&option);
    litryn_spelling_destroy(&spelling);
    if (r == LITRYN_OK && !count)
    {
        *out = (litryn_live_update){.revision = c->revision};
    }
    else if (r == LITRYN_OK)
    {
        r = litryn_live_apply_structural(s->live, litryn_live_get(s->live).epoch, c->revision,
                                         edits, count, out);
    }
    litryn_spelling_destroy(&room);
    return r;
}

litryn_result litryn_editor_session_composition_command(litryn_editor_session *s,
                                                        const litryn_editor_command *c,
                                                        litryn_live_update *out)
{
    const litryn_composition_field field_id = c->composition_field;
    const long value_number = c->composition_amount;
    if (field_id >= LITRYN_COMPOSITION_FIELD_COUNT || field_id < 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    document_settings d;
    litryn_result r = litryn_editor_session_document_acquire(s, c->revision, &d);
    if (r != LITRYN_OK)
    {
        return r;
    }
    const litryn_composition_resolution resolution = d.resolution;
    litryn_editor_session_document_release(&d);
    if (resolution.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED ||
        litryn_live_syntax_problem_count(s->live))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Any composition option makes the record present, and a present record is optimized. */
    litryn_composition_spec desired = resolution.spec;
    desired.present = desired.optimized = true;
    const long previous = litryn_composition_value(&desired, field_id);
    char field[128];
    /* A record field (word-spacing, scoring, ...) has no value of its own: refused here. */
    if (litryn_composition_set(&desired, field_id, value_number) !=
            LITRYN_DOCUMENT_CONFIG_RESOLVED ||
        !composition_option(field_id, value_number, field) ||
        litryn_composition_validate(&desired) != LITRYN_DOCUMENT_CONFIG_RESOLVED)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if ((resolution.specified & (1u << field_id)) && previous == value_number)
    {
        *out = (litryn_live_update){.revision = c->revision};
        return LITRYN_OK;
    }
    /* The setting is the document style's own option, in `\\document`: planned there by the
     * style planner, or written alone when no composition is set yet, or in a new
     * `\\document(…)`. */
    r = litryn_editor_session_document_acquire(s, c->revision, &d);
    if (r != LITRYN_OK)
    {
        return r;
    }
    char bytes[640];
    litryn_source_edit edits[2];
    size_t count = 0;
    if (resolution.spec.present && d.style && !d.style->library &&
        !litryn_editor_session_document_bare(&d))
    {
        litryn_publishing_style_plan plan;
        r = litryn_composition_style_plan(s->allocator, litryn_live_source(s->live), d.id,
                                          litryn_live_authored(s->live), d.graph.result,
                                          c->revision, d.style->id, field_id, value_number, false,
                                          bytes, sizeof(bytes), &plan);
        if (r == LITRYN_OK)
        {
            memcpy(edits, plan.edits, plan.count * sizeof(*edits));
            count = plan.count;
        }
    }
    else
    {
        r = litryn_editor_session_document_options(s, &d, c->revision, field, bytes, sizeof(bytes),
                                                   edits, &count);
    }
    litryn_editor_session_document_release(&d);
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (!count)
    {
        *out = (litryn_live_update){.revision = c->revision};
        return LITRYN_OK;
    }
    return litryn_live_config_apply_edits(s->live, c->revision, edits, count,
                                          c->format_visual ? &c->target : NULL, out);
}

litryn_result litryn_editor_session_format_query(litryn_editor_session *s,
                                                 const litryn_editor_command *c,
                                                 litryn_editor_receipt *out)
{
    if (!s || !c || !out || c->revision != litryn_live_get(s->live).revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    litryn_editor_receipt receipt = {0};
    const litryn_result r = litryn_editor_session_format_command(s, c, false, &receipt);
    if (r == LITRYN_OK)
    {
        *out = receipt;
    }
    return r;
}
