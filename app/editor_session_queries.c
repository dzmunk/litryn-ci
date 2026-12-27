/* Read-only answers about the document: the command schema, paragraph fields, given values, the
 * outline, objects in text and explanations. */
#include "command_manifest.h"
#include "document_config.h"
#include "editor_session_internal.h"
#include "library.h"
#include "litryn/vector.h"
#include "semantic_flow.h"
#include "source_length.h"
#include "utf8.h"
#include <stdio.h>
#include <string.h>

litryn_result litryn_editor_session_command_schema(litryn_editor_session *s, litryn_u64 revision,
                                                   size_t cap, litryn_vector *out)
{
    if (!s || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (litryn_live_get(s->live).revision != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    litryn_result r = litryn_live_frontend_prepare(s->live);
    const litryn_authored_result *authored = litryn_live_authored(s->live);
    litryn_authored_source_entry entry;
    if (r == LITRYN_OK)
    {
        r = litryn_authored_result_source(authored, 0, &entry);
    }
    litryn_command_manifest_report report = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_command_manifest_collect(s->allocator, litryn_live_source(s->live), entry.id,
                                            authored, litryn_live_command_limits(), &report);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(out, s->allocator, 1, 1);
    }
    /* Used libraries' declarations are data too: qualified, with no setup run. */
    litryn_vector use_list = {0};
    litryn_vector library_list = {0};
    litryn_held_text use_names;
    litryn_held_text_init(&use_names, s->allocator);
    if (r == LITRYN_OK)
    {
        r = litryn_library_declared_uses(s->allocator, litryn_live_source(s->live), entry.id,
                                         authored, litryn_live_libraries(s->live), &use_list,
                                         &use_names);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&library_list, s->allocator, sizeof(litryn_command_manifest_library),
                               _Alignof(litryn_command_manifest_library));
    }
    const litryn_library_use *uses = use_list.data;
    for (size_t i = 0; r == LITRYN_OK && i < use_list.length; ++i)
    {
        if (uses[i].status == LITRYN_LIBRARY_USE_READY && uses[i].library[0])
        {
            const litryn_command_manifest_library library = {
                .qualifier = uses[i].library,
                .manifest = litryn_library_module_view(uses[i].module).manifest};
            r = litryn_vector_append(&library_list, &library, 1);
        }
    }
    if (r == LITRYN_OK)
    {
        r = litryn_command_manifest_json_libraries(&report, library_list.data, library_list.length,
                                                   cap, out);
    }
    litryn_vector_destroy(&library_list);
    litryn_vector_destroy(&use_list);
    litryn_held_text_destroy(&use_names);
    litryn_command_manifest_destroy(report.result);
    return r;
}

/* Story `story`'s id (litryn_publishing_story_id). */
static litryn_result json_story(litryn_json_writer *w, const litryn_publishing_view *view,
                                size_t story)
{
    litryn_spelling id;
    litryn_spelling_init(&id, w->out->allocator);
    litryn_result r = litryn_publishing_story_id(view->order, story, &id);
    r = r == LITRYN_OK ? litryn_json_string(w, id.bytes, id.length) : r;
    litryn_spelling_destroy(&id);
    return r;
}

/* A title's plain text, as the outline (and bookmarks, search) read it: its maths as the TeX it is
 * written in, the marks round it left out. */
static litryn_result json_title(litryn_json_writer *w, const char *title)
{
    static const char marks[] = {LITRYN_SEMANTIC_MATH_OPEN, LITRYN_SEMANTIC_MATH_CLOSE, 0};
    litryn_json_bytes(w, "\"", 1);
    for (size_t n = strcspn(title, marks);; n = strcspn(title, marks))
    {
        litryn_json_part(w, title, n);
        if (!title[n])
        {
            return litryn_json_bytes(w, "\"", 1);
        }
        title += n + 1;
    }
}

static litryn_result json_origin(const litryn_editor_session *s, litryn_u64 revision,
                                 litryn_json_writer *w, const char *name,
                                 litryn_authored_origin origin)
{
    size_t from = 0;
    size_t to = 0;
    /* In an included file (LANGUAGE §7): its \\include here, and which file holds it. */
    const litryn_library_include *file =
        litryn_library_book_file(litryn_live_book(s->live), origin);
    if (file)
    {
        origin = litryn_library_book_place(litryn_live_book(s->live), origin);
        litryn_result named = litryn_json_put(w, ",\"%sFile\":", name);
        if (named == LITRYN_OK)
        {
            named = litryn_json_quoted(w, file->path);
        }
        if (named != LITRYN_OK)
        {
            return named;
        }
    }
    else if (origin.source_entry)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result r =
        litryn_source_projection_to_utf16(s->projection, revision, origin.start, &from);
    if (r == LITRYN_OK)
    {
        r = litryn_source_projection_to_utf16(s->projection, revision, origin.start + origin.length,
                                              &to);
    }
    return r == LITRYN_OK ? litryn_json_put(w, ",\"%s\":[%zu,%zu]", name, from, to) : r;
}

/* A list's own options shown in Properties (LANGUAGE §6 "Lists", §8): its kind, marker, marker
 * gap and numbering. */
static bool list_option(const char *name, bool cell)
{
    (void)cell;
    return !strcmp(name, "kind") || !strcmp(name, "marker") || !strcmp(name, "marker-gap") ||
           !strcmp(name, "numbering") || !strcmp(name, "label-style");
}

/* A numbered element's own counter options (LANGUAGE §8): `numbering:`, `start:` and the
 * `style:` it names. */
static bool counted_option(const char *name, bool cell)
{
    (void)cell;
    return !strcmp(name, "numbering") || !strcmp(name, "start") || !strcmp(name, "style") ||
           !strcmp(name, "label-style");
}

/* A `for:` style's counter options. */
static bool counter_option(const char *name, bool cell)
{
    (void)cell;
    return !strcmp(name, "numbering") || !strcmp(name, "reset-at") || !strcmp(name, "mark-style") ||
           !strcmp(name, "label-style");
}

/* A `for: \\caption` style's label option. */
static bool caption_option(const char *name, bool cell)
{
    (void)cell;
    return !strcmp(name, "label-separator");
}

/* The value written at `origin` as JSON text, null when it is no UTF-8 text, appended to *out. */
static litryn_result written_json(const litryn_editor_session *s, litryn_source_id id,
                                  const litryn_authored_result *authored,
                                  const litryn_authored_origin *origin, litryn_json_writer *w)
{
    char *bytes = NULL;
    litryn_result r = origin->length
                          ? litryn_allocate(s->allocator, origin->length, 1, (void **)&bytes)
                          : LITRYN_OK;
    r = r == LITRYN_OK && origin->length
            ? litryn_authored_result_copy_origin(authored, origin, id, litryn_live_source(s->live),
                                                 bytes)
            : r;
    litryn_utf8_decoder decoder = {.valid = true};
    for (size_t b = 0; r == LITRYN_OK && b < origin->length && decoder.valid; ++b)
    {
        litryn_utf8_decode_byte(&decoder, (unsigned char)bytes[b]);
    }
    if (r == LITRYN_OK)
    {
        r = decoder.valid && !decoder.need ? litryn_json_string(w, bytes, origin->length)
                                           : litryn_json_put(w, "null");
    }
    if (bytes)
    {
        litryn_deallocate(s->allocator, bytes, origin->length, 1);
    }
    return r;
}

/* The options `call` writes itself that `admit` names, as JSON pairs of name and value as written
 * (null when it is no UTF-8 text), appended to *out. */
static litryn_result written_options_json(litryn_editor_session *s, litryn_source_id id,
                                          litryn_authored_handle call,
                                          bool (*admit)(const char *, bool), bool cell,
                                          litryn_vector *options, litryn_json_writer *w)
{
    options->length = 0;
    litryn_result r = litryn_options_read(litryn_live_source(s->live), id,
                                          litryn_live_authored(s->live), call, options);
    const litryn_option_written *own = options->data;
    bool first = true;
    for (size_t k = 0; r == LITRYN_OK && k < options->length; ++k)
    {
        if (!admit(own[k].name, cell))
        {
            continue;
        }
        r = litryn_json_put(w, "%s[\"%s\",", first ? "" : ",", own[k].name);
        first = false;
        r = r == LITRYN_OK ? written_json(s, id, litryn_live_authored(s->live), &own[k].value, w)
                           : r;
        /* Where its value starts, which a fixed value replaces (litryn_publishing_value_given). */
        if (r == LITRYN_OK)
        {
            r = litryn_json_put(w, ",%zu]", own[k].value.start);
        }
    }
    return r;
}

static bool paragraph_field(const char *name, bool cell)
{
    return litryn_live_paragraph_field(name, cell);
}

/* The numbered element round the paragraph at `target` (a heading, a caption's figure, a cell's
 * table, a note, an equation) in its revision's publishing graph: `entry` null when it stands in
 * none. The caller destroys `graph->result`. Asking for the graph may compose the book afresh, so
 * the element is found again in the result it leaves. */
litryn_result
litryn_editor_session_counted_entry(litryn_editor_session *s, litryn_live_edit_target target,
                                    litryn_publishing_report *graph, litryn_publishing_view *view,
                                    litryn_source_id *id, litryn_authored_handle *counted,
                                    const litryn_semantic_entry **entry)
{
    *entry = NULL;
    litryn_result r = litryn_editor_session_publishing(s, target.revision, graph);
    if (r == LITRYN_OK && graph->result)
    {
        r = litryn_live_paragraph_counted(s->live, target, id, counted);
    }
    if (r != LITRYN_OK || !graph->result || !litryn_authored_handle_is_valid(*counted) ||
        graph->outcome != LITRYN_PUBLISHING_READY ||
        litryn_publishing_get(graph->result, view) != LITRYN_OK)
    {
        return r;
    }
    const litryn_semantic_index *x = litryn_publishing_semantics(graph->result);
    litryn_semantic_cursor entries = litryn_semantic_from(x, 0, 0);
    for (const litryn_semantic_entry *e; !*entry && (e = litryn_semantic_next(&entries)) != NULL;)
    {
        *entry = !e->generated && litryn_authored_handle_equal(e->node, *counted) &&
                         (e->kind == LITRYN_SEMANTIC_HEADING || e->kind == LITRYN_SEMANTIC_FIGURE ||
                          e->kind == LITRYN_SEMANTIC_TABLE || e->kind == LITRYN_SEMANTIC_NOTE ||
                          e->kind == LITRYN_SEMANTIC_EQUATION)
                     ? e
                     : NULL;
    }
    return LITRYN_OK;
}

/* A numbered element's kind as the counter style planner selects it: the command (an index of
 * litryn_publishing_counted_command), the level (headings) and the figure kind, "" for the default
 * `figure`, selected as `for: \figure` alone. */
const char *litryn_editor_session_counted_kind(const litryn_semantic_entry *entry,
                                               unsigned *command, unsigned *level)
{
    *command = entry->kind == LITRYN_SEMANTIC_HEADING  ? 1
               : entry->kind == LITRYN_SEMANTIC_FIGURE ? 2
               : entry->kind == LITRYN_SEMANTIC_TABLE  ? 4
               : entry->kind == LITRYN_SEMANTIC_NOTE   ? 4 + entry->level
                                                       : 7;
    *level = *command == 1 ? entry->level : 0;
    return strcmp(entry->figure_kind, "figure") ? entry->figure_kind : "";
}

/* The numbered element round a paragraph (LANGUAGE §8) as Properties shows it, `,"counted":`
 * then null or its kind (`element`, a figure's `kind`), its label (`number`), the
 * counter options it writes itself (`own`), those of the `for:` style that sets its kind's
 * options (`style`, null when none does; the planner writes there,
 * litryn_publishing_counter_style), and in a caption its `for: \\caption` style's separator
 * (`caption`). A generated element, or one the graph does not index, is null. */
static litryn_result counted_json(litryn_editor_session *s, litryn_live_edit_target target,
                                  litryn_authored_handle counted, litryn_vector *options,
                                  litryn_json_writer *w)
{
    const litryn_semantic_entry *entry = NULL;
    litryn_publishing_view view = {0};
    litryn_publishing_report graph = {0};
    litryn_source_id id = {0};
    /* The graph is asked for only in a numbered element, which is found again in the authored
     * result it leaves. */
    litryn_result r =
        litryn_authored_handle_is_valid(counted)
            ? litryn_editor_session_counted_entry(s, target, &graph, &view, &id, &counted, &entry)
            : LITRYN_OK;
    if (r != LITRYN_OK || !entry)
    {
        litryn_publishing_report_destroy(&graph);
        return r == LITRYN_OK ? litryn_json_put(w, ",\"counted\":null") : r;
    }
    unsigned command = 0;
    unsigned level = 0;
    const char *selected = litryn_editor_session_counted_kind(entry, &command, &level);
    r = litryn_json_put(w, ",\"counted\":{\"element\":\"%s\",\"kind\":",
                        litryn_publishing_counted_command(command));
    if (r == LITRYN_OK)
    {
        r = litryn_json_quoted(w, entry->figure_kind);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_json_put(w, ",\"number\":");
    }
    if (r == LITRYN_OK)
    {
        r = litryn_json_quoted(w, entry->number);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_json_put(w, ",\"own\":[");
    }
    if (r == LITRYN_OK)
    {
        r = written_options_json(s, id, counted, counted_option, false, options, w);
    }
    /* The style the planner writes: the first `for:` style of this kind (and level or kind). */
    const litryn_publishing_style *style =
        r == LITRYN_OK
            ? litryn_publishing_counter_style_chosen(graph.result, command, level, selected)
            : NULL;
    if (r == LITRYN_OK)
    {
        r = litryn_json_put(w, style && litryn_authored_handle_is_valid(style->call)
                                   ? "],\"style\":["
                                   : "],\"style\":null");
    }
    if (r == LITRYN_OK && style && litryn_authored_handle_is_valid(style->call))
    {
        r = written_options_json(s, id, style->call, counter_option, false, options, w);
        if (r == LITRYN_OK)
        {
            r = litryn_json_put(w, "]");
        }
    }
    /* In a caption, its `for: \\caption` style's separator (`caption`, [] when no style writes
     * one; null outside a caption): the planner writes into the first such style. */
    litryn_authored_handle caption = litryn_authored_handle_null();
    litryn_source_id caption_id = {0};
    r = r == LITRYN_OK ? litryn_live_paragraph_caption(s->live, target, &caption_id, &caption) : r;
    const litryn_publishing_style *captions = NULL;
    for (size_t i = 0; r == LITRYN_OK && i < view.style_count && !captions; ++i)
    {
        const litryn_publishing_style *t = view.styles + i;
        captions = !strcmp(t->for_command, "caption") && litryn_authored_handle_is_valid(t->call)
                       ? t
                       : NULL;
    }
    if (r == LITRYN_OK)
    {
        r = litryn_json_put(w, !litryn_authored_handle_is_valid(caption) ? ",\"caption\":null}"
                                                                         : ",\"caption\":[");
    }
    if (r == LITRYN_OK && litryn_authored_handle_is_valid(caption))
    {
        r = captions
                ? written_options_json(s, id, captions->call, caption_option, false, options, w)
                : LITRYN_OK;
        r = r == LITRYN_OK ? litryn_json_put(w, "]}") : r;
    }
    litryn_publishing_report_destroy(&graph);
    return r;
}

/* The options what text or a paragraph resolves to stands for, by field. */
static const char *const resolved_names[LITRYN_LIVE_RESOLVED_FIELDS] = {
    "font-family",  "font-weight", "tracking",     "font-size",    "baseline-shift", "leading",
    "space-before", "space-after", "start-indent", "first-indent", "end-indent"};

/* A field as Properties shows it: a length in points, tracking in ems, none, all zero, as `0pt` or
 * `0em`. False for a length with a share of the line (em), which has no one absolute value, and
 * for the family. */
static bool resolved_spelling(const litryn_live_resolved *v, unsigned field, char *out, size_t size)
{
    if (field == LITRYN_LIVE_RESOLVED_FAMILY || field == LITRYN_LIVE_RESOLVED_WEIGHT)
    {
        return field == LITRYN_LIVE_RESOLVED_WEIGHT &&
               snprintf(out, size, "%u", v->weight) < (int)size;
    }
    const bool tracking = field == LITRYN_LIVE_RESOLVED_TRACKING;
    litryn_quantity_length length = v->lengths[field];
    if (tracking)
    {
        /* A coefficient of the text's size: as points it is one over 72. */
        length = (litryn_quantity_length){.absolute = v->tracking};
        if (length.absolute.denominator > UINT64_MAX / 72)
        {
            return false;
        }
        length.absolute.denominator *= 72;
    }
    if (!length.absolute.denominator && !length.absolute.numerator && !length.em.numerator)
    {
        return snprintf(out, size, "%s", tracking ? "0em" : "0pt") < (int)size;
    }
    if (litryn_form_length(out, size, length, LITRYN_PUBLISHING_UNIT_DERIVED,
                           LITRYN_PUBLISHING_UNIT_DERIVED) != LITRYN_OK)
    {
        return false;
    }
    const size_t n = strlen(out);
    if (tracking && (n < 3 || strcmp(out + n - 2, "pt") != 0))
    {
        return false;
    }
    if (tracking)
    {
        memcpy(out + n - 2, "em", 2);
    }
    return true;
}

/* The fields `v` has, by their options' names: `{"font-size":"12pt",…}`. A family list is its
 * families joined by ", ". */
static litryn_result resolved_json(const litryn_live_resolved *v, litryn_json_writer *w)
{
    litryn_result r = litryn_json_put(w, "{");
    const char *before = "";
    for (unsigned f = 0; r == LITRYN_OK && f < LITRYN_LIVE_RESOLVED_FIELDS; ++f)
    {
        char spelled[64];
        const bool family = f == LITRYN_LIVE_RESOLVED_FAMILY;
        if (!((v->has >> f) & 1) || !(family || resolved_spelling(v, f, spelled, sizeof(spelled))))
        {
            continue;
        }
        r = litryn_json_put(w, "%s\"%s\":\"%s", before, resolved_names[f], family ? "" : spelled);
        for (size_t i = 0, run = 0; r == LITRYN_OK && family && i <= v->font_family_length; ++i)
        {
            const bool last = i == v->font_family_length;
            if (last || v->font_family[i] == LITRYN_FONT_FAMILY_SEPARATOR)
            {
                r = litryn_json_part(w, v->font_family + run, i - run);
                r = r == LITRYN_OK && !last ? litryn_json_bytes(w, ", ", 2) : r;
                run = i + 1;
            }
        }
        r = r == LITRYN_OK ? litryn_json_put(w, "\"") : r;
        before = ",";
    }
    return r == LITRYN_OK ? litryn_json_put(w, "}") : r;
}

/* What the paragraphs resolve to (litryn_live_paragraph_resolve), which a field nothing round them
 * writes shows: `"effective":{…}`, what they have alike, and `"differ":[…]`, the others' names. */
static litryn_result effective_json(litryn_editor_session *s, litryn_live_edit_target target,
                                    litryn_json_writer *w)
{
    litryn_live_paragraph_values v;
    litryn_result r = litryn_live_paragraph_resolve(s->live, target, &v);
    if (r == LITRYN_OK && v.paragraphs == 1)
    {
        r = litryn_json_put(w, ",\"boxPainted\":%s", v.box_painted ? "true" : "false");
    }
    r = r == LITRYN_OK ? litryn_json_put(w, ",\"effective\":") : r;
    r = r == LITRYN_OK ? resolved_json(&v.shared, w) : r;
    r = r == LITRYN_OK ? litryn_json_put(w, ",\"differ\":[") : r;
    const char *before = "";
    for (unsigned f = 0; r == LITRYN_OK && f < LITRYN_LIVE_RESOLVED_FIELDS; ++f)
    {
        if ((v.differ >> f) & 1)
        {
            r = litryn_json_put(w, "%s\"%s\"", before, resolved_names[f]);
            before = ",";
        }
    }
    return r == LITRYN_OK ? litryn_json_put(w, "]") : r;
}

/* One of the words' values as [name, value as written, where that starts, whether a command round
 * the words writes it], the value null for a built-in look's and the start where no one place in
 * this source has it. */
static litryn_result text_value_json(litryn_editor_session *s, litryn_source_id id, size_t property,
                                     const litryn_live_text_value *of, litryn_json_writer *w)
{
    litryn_result r =
        litryn_json_put(w, "[\"%s\",", litryn_property_name(LITRYN_PROPERTY_TEXT, property));
    if (r == LITRYN_OK)
    {
        r = of->chosen ? litryn_json_string(w, of->chosen, of->chosen_length)
            : of->written.length
                ? written_json(s, id, litryn_live_authored(s->live), &of->written, w)
            : of->fixed ? litryn_json_put(w, "\"%s\"", of->fixed)
                        : litryn_json_put(w, "null");
    }
    if (r == LITRYN_OK)
    {
        r = of->written.length && !of->written.source_entry && !of->several
                ? litryn_json_put(w, ",%zu", of->written.start)
                : litryn_json_put(w, ",null");
    }
    return r == LITRYN_OK ? litryn_json_put(w, ",%s]", of->own ? "true" : "false") : r;
}

/* The text properties of the selected words, or of text typed at a caret
 * (litryn_live_text_values_get): `"text":{…}`, or null where there are none. `mixed` names those
 * the words differ in; `given` has each one something nearer the words than their paragraph gives
 * (text_value_json); `effective` is what the words resolve to alike. A caret's has its `marks`,
 * whether its paragraph is `empty` and which formats chosen there are `idle`, changing nothing;
 * or, where one cannot be written, only why, `refused`, or the `problem` it is. */
static litryn_result text_json(litryn_editor_session *s, litryn_source_id id,
                               const litryn_live_text_values *v, litryn_json_writer *w)
{
    if (v->refused || v->problem)
    {
        return litryn_json_put(w, ",\"text\":{\"caret\":true,\"refused\":%u,\"problem\":%u}",
                               v->refused, v->problem);
    }
    if (!v->known)
    {
        return litryn_json_put(w, ",\"text\":null");
    }
    litryn_result r = litryn_json_put(w, ",\"text\":{\"mixed\":[");
    const char *before = "";
    for (size_t p = 0; r == LITRYN_OK && p < LITRYN_PRESENTATION_PROPERTY_COUNT; ++p)
    {
        if (v->of[p].mixed)
        {
            r = litryn_json_put(w, "%s\"%s\"", before,
                                litryn_property_name(LITRYN_PROPERTY_TEXT, p));
            before = ",";
        }
    }
    r = r == LITRYN_OK ? litryn_json_put(w, "],\"given\":[") : r;
    before = "";
    for (size_t p = 0; r == LITRYN_OK && p < LITRYN_PRESENTATION_PROPERTY_COUNT; ++p)
    {
        if (v->of[p].nearer)
        {
            r = litryn_json_put(w, "%s", before);
            r = r == LITRYN_OK ? text_value_json(s, id, p, &v->of[p], w) : r;
            before = ",";
        }
    }
    r = r == LITRYN_OK ? litryn_json_put(w, "],\"effective\":") : r;
    r = r == LITRYN_OK ? resolved_json(&v->resolved, w) : r;
    if (r == LITRYN_OK && v->caret)
    {
        r = litryn_json_put(w, ",\"caret\":true,\"empty\":%s,\"marks\":%u,\"idle\":[",
                            v->empty ? "true" : "false", v->marks);
        before = "";
        for (size_t f = 0; r == LITRYN_OK && f < v->formats; ++f)
        {
            if (!v->changes[f])
            {
                r = litryn_json_put(w, "%s%zu", before, f);
                before = ",";
            }
        }
        r = r == LITRYN_OK ? litryn_json_put(w, "]") : r;
    }
    return r == LITRYN_OK ? litryn_json_put(w, "}") : r;
}

static litryn_result text_values_json(litryn_editor_session *s, litryn_source_id id,
                                      const litryn_editor_command *c, litryn_json_writer *w)
{
    litryn_editor_typing_formats formats;
    litryn_live_text_values v = {0};
    litryn_result r = litryn_editor_session_typing_formats(s, c, &formats);
    r = r == LITRYN_OK ? litryn_live_text_values_get(s->live, c->target, &v) : r;
    r = r == LITRYN_OK ? text_json(s, id, &v, w) : r;
    litryn_live_text_values_destroy(&v);
    litryn_editor_session_typing_formats_end(s, &formats);
    return r;
}

/* What is written round the words, or the caret: `,"link":` null or the nearest link's target as
 * written (`target`), and where that (`value`), its text with what encloses it (`body`) and the
 * whole (`call`) stand (litryn_live_text_link); and `,"table":` null or, of the table the table
 * commands act on, whether it has header rows (`header`). */
static litryn_result round_words_json(litryn_editor_session *s, litryn_live_edit_target target,
                                      litryn_json_writer *w)
{
    const litryn_authored_result *authored = litryn_live_authored(s->live);
    litryn_source_id id;
    litryn_authored_held_body link;
    litryn_live_table_state table = {0};
    litryn_authored_node_info call = {0};
    litryn_authored_handle value;
    litryn_result r = litryn_live_text_link(s->live, target, &id, &link);
    const bool linked = r == LITRYN_OK && litryn_authored_handle_is_valid(link.call);
    r = linked ? litryn_authored_result_node(authored, link.call, &call) : r;
    r = linked && r == LITRYN_OK
            ? litryn_semantic_options_read(litryn_live_source(s->live), id, authored, link.call,
                                           call.entry_count, &value, NULL, 0)
            : r;
    r = r == LITRYN_OK ? litryn_json_put(w, linked ? ",\"link\":{" : ",\"link\":null") : r;
    if (linked && r == LITRYN_OK)
    {
        const char *const names[] = {"value", "body", "call"};
        const litryn_authored_handle nodes[] = {value, link.body, link.call};
        litryn_authored_origin places[3];
        for (size_t i = 0; r == LITRYN_OK && i < 3; ++i)
        {
            r = litryn_edit_node_whole(authored, nodes[i], &places[i]);
        }
        r = r == LITRYN_OK ? litryn_json_put(w, "\"target\":") : r;
        r = r == LITRYN_OK ? written_json(s, id, authored, &places[0], w) : r;
        for (size_t i = 0; r == LITRYN_OK && i < 3; ++i)
        {
            r = json_origin(s, target.revision, w, names[i], places[i]);
        }
        r = r == LITRYN_OK ? litryn_json_put(w, "}") : r;
    }
    r = r == LITRYN_OK ? litryn_live_table_state_get(s->live, target, &table) : r;
    return r != LITRYN_OK ? r
           : table.found
               ? litryn_json_put(w, ",\"table\":{\"header\":%s}", table.headed ? "true" : "false")
               : litryn_json_put(w, ",\"table\":null");
}

/* What the paragraphs are and can be made (litryn_live_paragraph_kinds_get), `,"kinds":` with
 * `level`, that of headings all of one level or 0, `problem`, `named`, and `now` and `can`, each
 * kind by the name the change to it has. */
static litryn_result kinds_json(litryn_editor_session *s, litryn_live_edit_target target,
                                litryn_json_writer *w)
{
    static const char *const names[] = {"heading", "list", "numbered-list", "quote", "body"};
    static const char *const sets[] = {"now", "can"};
    litryn_live_paragraph_kinds kinds;
    const litryn_result r = litryn_live_paragraph_kinds_get(s->live, target, &kinds);
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_json_put(w, ",\"kinds\":{\"level\":%u,\"problem\":%u,\"named\":%s", kinds.level,
                    kinds.problem, kinds.named ? "true" : "false");
    for (unsigned set = 0; set < 2; ++set)
    {
        const char *before = "";
        litryn_json_put(w, ",\"%s\":[", sets[set]);
        for (unsigned kind = 0; kind < sizeof(names) / sizeof(*names); ++kind)
        {
            if ((set ? kinds.can : kinds.now) >> kind & 1u)
            {
                litryn_json_put(w, "%s\"%s\"", before, names[kind]);
                before = ",";
            }
        }
        litryn_json_put(w, "]");
    }
    return litryn_json_put(w, "}");
}

litryn_result litryn_editor_session_paragraph_fields(litryn_editor_session *s,
                                                     const litryn_editor_command *c, size_t cap,
                                                     litryn_vector *out)
{
    if (!s || !c || !out || !cap || (c->format_count && !c->formats))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_live_edit_target target = c->target;
    litryn_json_writer writer = {.out = out, .limit = cap};
    litryn_json_writer *w = &writer;
    litryn_vector scopes = {0};
    size_t indents = 0;
    litryn_vector options = {0};
    litryn_source_id id = {0};
    litryn_authored_handle list = litryn_authored_handle_null();
    litryn_authored_handle counted = litryn_authored_handle_null();
    litryn_result r = litryn_vector_init(&scopes, s->allocator, sizeof(litryn_live_paragraph_scope),
                                         _Alignof(litryn_live_paragraph_scope));
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&options, s->allocator, sizeof(litryn_option_written),
                               _Alignof(litryn_option_written));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(out, s->allocator, 1, 1);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_live_paragraph_scopes(s->live, target, &id, &scopes, &indents);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_live_paragraph_list(s->live, target, &id, &list);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_live_paragraph_counted(s->live, target, &id, &counted);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_json_put(w, "{\"scopes\":[");
    }
    const litryn_live_paragraph_scope *scope = scopes.data;
    for (size_t i = 0; r == LITRYN_OK && i < scopes.length; ++i)
    {
        r = litryn_json_put(w, "%s{\"own\":%s,\"cell\":%s,\"after\":%s,\"style\":", i ? "," : "",
                            scope[i].own ? "true" : "false", scope[i].cell ? "true" : "false",
                            scope[i].after == 1   ? "true"
                            : scope[i].after == 2 ? "false"
                                                  : "null");
        if (r == LITRYN_OK)
        {
            r = litryn_json_quoted(w, scope[i].style);
        }
        if (r == LITRYN_OK)
        {
            r = litryn_json_put(w, ",\"fields\":[");
        }
        if (r == LITRYN_OK)
        {
            r = written_options_json(s, id, scope[i].call, paragraph_field, scope[i].cell, &options,
                                     w);
        }
        if (r == LITRYN_OK)
        {
            r = litryn_json_put(w, "]}");
        }
    }
    /* The list round the paragraph: the options it writes itself, or null. */
    if (r == LITRYN_OK)
    {
        r = litryn_json_put(w, "],\"indents\":%zu,\"list\":%s", indents,
                            litryn_authored_handle_is_valid(list) ? "[" : "null");
    }
    if (r == LITRYN_OK && litryn_authored_handle_is_valid(list))
    {
        r = written_options_json(s, id, list, list_option, false, &options, w);
        if (r == LITRYN_OK)
        {
            r = litryn_json_put(w, "]");
        }
    }
    if (r == LITRYN_OK)
    {
        r = kinds_json(s, target, w);
    }
    if (r == LITRYN_OK)
    {
        r = round_words_json(s, target, w);
    }
    if (r == LITRYN_OK)
    {
        r = counted_json(s, target, counted, &options, w);
    }
    if (r == LITRYN_OK)
    {
        r = effective_json(s, target, w);
    }
    if (r == LITRYN_OK)
    {
        r = text_values_json(s, id, c, w);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_json_put(w, "}");
    }
    litryn_vector_destroy(&scopes);
    litryn_vector_destroy(&options);
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(out);
    }
    return r;
}

litryn_result litryn_editor_session_value_given(litryn_editor_session *s, litryn_u64 revision,
                                                const unsigned char *starts, size_t length,
                                                size_t cap, litryn_vector *out)
{
    if (!s || !out || !cap || !starts || !length || length % 8)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (revision != litryn_live_get(s->live).revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    litryn_publishing_report report = {0};
    litryn_publishing_view view = {0};
    litryn_result r = litryn_editor_session_publishing(s, revision, &report);
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_json_writer writer = {.out = out, .limit = cap};
    litryn_json_writer *w = &writer;
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(out, s->allocator, 1, 1);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_json_put(w, "{\"given\":[");
    }
    for (size_t f = 0; r == LITRYN_OK && f < length / 8; ++f)
    {
        litryn_u64 start = 0;
        for (size_t i = 0; i < 8; ++i)
        {
            start = start << 8 | starts[f * 8 + i];
        }
        char spelling[128];
        litryn_authored_origin at = {0};
        size_t from = 0;
        size_t to = 0;
        /* Any refusal is a field with no fixed value: null, as the page shows it. */
        const bool given =
            start <= SIZE_MAX &&
            litryn_publishing_value_given(report.result, litryn_live_source(s->live),
                                          view.source_id, revision, (size_t)start, spelling,
                                          sizeof(spelling), &at) == LITRYN_OK &&
            litryn_source_projection_to_utf16(s->projection, revision, at.start, &from) ==
                LITRYN_OK &&
            litryn_source_projection_to_utf16(s->projection, revision, at.start + at.length, &to) ==
                LITRYN_OK;
        r = litryn_json_put(w, f ? "," : "");
        if (r == LITRYN_OK && given)
        {
            r = litryn_json_put(w, "[");
            if (r == LITRYN_OK)
            {
                r = litryn_json_quoted(w, spelling);
            }
            if (r == LITRYN_OK)
            {
                r = litryn_json_put(w, ",%zu,%zu]", from, to);
            }
        }
        else if (r == LITRYN_OK)
        {
            r = litryn_json_put(w, "null");
        }
    }
    if (r == LITRYN_OK)
    {
        r = litryn_json_put(w, "]}");
    }
    litryn_publishing_report_destroy(&report);
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(out);
    }
    return r;
}

static litryn_u64 word_at(const unsigned char *bytes)
{
    litryn_u64 v = 0;
    for (size_t i = 0; i < 8; ++i)
    {
        v = v << 8 | bytes[i];
    }
    return v;
}

litryn_result litryn_editor_session_find(litryn_editor_session *s, litryn_u64 revision,
                                         const unsigned char *ranges, size_t length, size_t cap,
                                         litryn_vector *out)
{
    if (!s || !out || !cap || !ranges || !length || length % 16 ||
        length / 16 > SIZE_MAX / (2 * sizeof(size_t) + sizeof(litryn_live_found)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (revision != litryn_live_get(s->live).revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    const size_t count = length / 16;
    size_t *bytes = NULL;
    litryn_live_found *found = NULL;
    litryn_result r = litryn_allocate(s->allocator, count * 2 * sizeof(size_t), _Alignof(size_t),
                                      (void **)&bytes);
    r = r == LITRYN_OK ? litryn_allocate(s->allocator, count * sizeof(litryn_live_found),
                                         _Alignof(litryn_live_found), (void **)&found)
                       : r;
    for (size_t i = 0; r == LITRYN_OK && i < count * 2; ++i)
    {
        const litryn_u64 at = word_at(ranges + i * 8);
        r = at > SIZE_MAX
                ? LITRYN_ERROR_INVALID_ARGUMENT
                : litryn_source_projection_to_byte(s->projection, revision, (size_t)at, &bytes[i]);
    }
    litryn_json_writer writer = {.out = out, .limit = cap};
    litryn_json_writer *w = &writer;
    litryn_u64 publication = 0;
    r = r == LITRYN_OK ? litryn_live_find(s->live, bytes, count, found, &publication) : r;
    r = r == LITRYN_OK ? litryn_vector_init(out, s->allocator, 1, 1) : r;
    r = r == LITRYN_OK ? litryn_json_put(w, "{\"publication\":\"%llu\",\"found\":[",
                                         (unsigned long long)publication)
                       : r;
    const char *comma = "";
    for (size_t k = 0; r == LITRYN_OK && k < count; ++k)
    {
        const litryn_live_found *f = &found[k];
        if (!f->counted)
        {
            continue;
        }
        const bool stops = f->anchor != SIZE_MAX;
        r = litryn_json_put(
            w, "%s[%zu,%lld,%lld,%lld,%lld]", comma, k,
            f->page == SIZE_MAX ? -1LL : (long long)f->page, stops ? (long long)f->target : -1LL,
            stops ? (long long)f->anchor : -1LL, stops ? (long long)f->focus : -1LL);
        comma = ",";
    }
    r = r == LITRYN_OK ? litryn_json_put(w, "]}") : r;
    if (bytes)
    {
        litryn_deallocate(s->allocator, bytes, count * 2 * sizeof(size_t), _Alignof(size_t));
    }
    if (found)
    {
        litryn_deallocate(s->allocator, found, count * sizeof(litryn_live_found),
                          _Alignof(litryn_live_found));
    }
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(out);
    }
    return r;
}

/* A figure's own anchor, align and span and its picture's option values, as authored; absent
 * options are absent here. */
static litryn_result outline_figure(const litryn_editor_session *s,
                                    const litryn_authored_result *authored, litryn_source_id id,
                                    const litryn_semantic_entry *e, litryn_json_writer *w)
{
    static const char *const keys[] = {"anchor", "align", "span", "file", "width", "height", "alt"};
    litryn_authored_handle visual = litryn_authored_handle_null();
    litryn_result r = litryn_semantic_figure_visual(authored, e->node, &visual);
    for (size_t k = 0; r == LITRYN_OK && (k < 3 || litryn_authored_handle_is_valid(visual)) &&
                       k < sizeof(keys) / sizeof(keys[0]);
         ++k)
    {
        litryn_authored_origin origin;
        r = litryn_semantic_option_origin(litryn_live_source(s->live), id, authored,
                                          k < 3 ? e->node : visual, keys[k], &origin);
        if (r != LITRYN_OK || !origin.length)
        {
            continue;
        }
        r = litryn_json_put(w, ",\"%s\":", keys[k]);
        r = r == LITRYN_OK ? written_json(s, id, authored, &origin, w) : r;
    }
    return r;
}

/* Every element a reference can name (LANGUAGE §8 "References"), in reading order: a heading, a
 * figure, a table or an equation, which take an id when they have none, and any other element
 * with an id, as `{"kind","label","number","title","generated"}` with its call's `source`. An
 * element on a non-printing layer is no target. */
static litryn_result outline_targets(const litryn_editor_session *s, litryn_u64 revision,
                                     const litryn_semantic_index *x,
                                     const litryn_publishing_view *view, litryn_json_writer *w)
{
    static const char *const kinds[] = {
        [LITRYN_SEMANTIC_HEADING] = "heading", [LITRYN_SEMANTIC_FIGURE] = "figure",
        [LITRYN_SEMANTIC_ITEM] = "item",       [LITRYN_SEMANTIC_CAPTION] = NULL,
        [LITRYN_SEMANTIC_TABLE] = "table",     [LITRYN_SEMANTIC_NOTE] = "note",
        [LITRYN_SEMANTIC_ENDNOTES] = NULL,     [LITRYN_SEMANTIC_EQUATION] = "equation",
    };
    const char *comma = "";
    litryn_result r = LITRYN_OK;
    litryn_semantic_cursor entries = litryn_semantic_from(x, 0, 0);
    for (const litryn_semantic_entry *e;
         r == LITRYN_OK && (e = litryn_semantic_next(&entries)) != NULL;)
    {
        const bool named = e->kind == LITRYN_SEMANTIC_HEADING ||
                           e->kind == LITRYN_SEMANTIC_FIGURE || e->kind == LITRYN_SEMANTIC_TABLE ||
                           e->kind == LITRYN_SEMANTIC_EQUATION;
        if (e->story >= view->written_story_count || view->stories[e->story].repeated ||
            (size_t)e->kind >= sizeof(kinds) / sizeof(*kinds) || !kinds[e->kind] ||
            e->non_printing || (!named && !e->label[0]))
        {
            continue;
        }
        r = litryn_json_put(w, "%s{\"kind\":\"%s\",\"label\":", comma, kinds[e->kind]);
        comma = ",";
        if (r == LITRYN_OK)
        {
            r = litryn_json_quoted(w, e->label);
        }
        if (r == LITRYN_OK)
        {
            r = litryn_json_put(w, ",\"number\":");
        }
        if (r == LITRYN_OK)
        {
            r = litryn_json_quoted(w, e->number);
        }
        if (r == LITRYN_OK)
        {
            r = litryn_json_put(w, ",\"title\":");
        }
        if (r == LITRYN_OK)
        {
            r = json_title(w, e->title);
        }
        if (r == LITRYN_OK)
        {
            r = litryn_json_put(w, ",\"generated\":%s", e->generated ? "true" : "false");
        }
        if (r == LITRYN_OK)
        {
            r = json_origin(s, revision, w, "source", litryn_semantic_origin(x, e));
        }
        if (r == LITRYN_OK)
        {
            r = litryn_json_put(w, "}");
        }
    }
    return r;
}

static bool text_object_written(const char *name, bool cell)
{
    (void)cell;
    return litryn_editor_session_text_object_option(name);
}

/* Whether the shape written at `at` draws the default line (LANGUAGE §5): no stroke is written, on
 * it or by its style, and it is a line or has no fill. */
static bool default_outline(const litryn_publishing_view *view, const litryn_authored_origin *at)
{
    for (size_t i = 0; i < view->graphic_count; ++i)
    {
        const litryn_publishing_graphic *g = view->graphics + i;
        if (!g->declaration.source_entry && g->declaration.start == at->start &&
            g->declaration.length == at->length)
        {
            return (g->paints & LITRYN_PUBLISHING_STROKED) && !g->stroke_value.length &&
                   !(g->styled_options & LITRYN_PUBLISHING_STYLED_STROKE);
        }
    }
    return false;
}

/* A \\figure's picture: `at` its call, `name` its command's name. All empty without one. */
typedef struct pictured
{
    litryn_authored_handle call;
    litryn_authored_origin at, name;
} pictured;

static litryn_result picture_of(const litryn_authored_result *authored,
                                litryn_authored_handle figure, pictured *out)
{
    *out = (pictured){.call = litryn_authored_handle_null()};
    litryn_authored_node_info info = {0};
    litryn_result r = litryn_semantic_figure_visual(authored, figure, &out->call);
    r = r == LITRYN_OK && litryn_authored_handle_is_valid(out->call)
            ? litryn_authored_result_node(authored, out->call, &info)
            : r;
    for (size_t i = 0; r == LITRYN_OK && i < info.origin_count; ++i)
    {
        litryn_authored_origin at;
        r = litryn_authored_result_origin(authored, out->call, i, &at);
        out->at = r == LITRYN_OK && !i ? at : out->at;
        out->name = r == LITRYN_OK && at.role == LITRYN_AUTHORED_ORIGIN_NAME ? at : out->name;
    }
    return r;
}

/* An object a call made, which no source writes (litryn_live_listed_object_next): its key and
 * page as a written one's, `generated`, the command of the call that made it and that call's bytes
 * as `source` where the call stands in this session's own file; in another file of the book, its
 * command alone. */
static litryn_result made_json(const litryn_editor_session *s, litryn_u64 revision,
                               const litryn_publishing_view *view, size_t story, size_t figure,
                               size_t frame, litryn_authored_origin call, litryn_json_writer *w)
{
    const litryn_library_include *file = litryn_library_book_file(litryn_live_book(s->live), call);
    const litryn_source *source =
        file ? litryn_library_module_view(file->module).source : litryn_live_source(s->live);
    char head[48] = {0};
    const size_t read = call.length < sizeof(head) - 1 ? call.length : sizeof(head) - 1;
    litryn_result r =
        source ? litryn_source_copy(source, file ? litryn_source_revision(source) : revision,
                                    call.start, read, head)
               : LITRYN_ERROR_INVALID_ARGUMENT;
    const size_t named = head[0] == '\\' ? strcspn(head + 1, "({ \t\r\n") : 0;
    const size_t page =
        frame < view->frame_count ? litryn_publishing_frame_at(view->order, frame).page : SIZE_MAX;
    r = r == LITRYN_OK ? litryn_json_put(w, "{\"story\":") : r;
    r = r == LITRYN_OK ? json_story(w, view, story) : r;
    r = r == LITRYN_OK
            ? litryn_json_put(w, ",\"figure\":%zu,\"page\":%lld,\"generated\":true,\"command\":",
                              figure, page == SIZE_MAX ? -1LL : (long long)page)
            : r;
    r = r == LITRYN_OK ? litryn_json_string(w, head + 1, named) : r;
    r = r == LITRYN_OK && !file ? json_origin(s, revision, w, "source", call) : r;
    return r == LITRYN_OK ? litryn_json_put(w, "}") : r;
}

litryn_result litryn_editor_session_text_objects(litryn_editor_session *s, litryn_u64 revision,
                                                 size_t cap, litryn_vector *out)
{
    if (!s || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_report report = {0};
    litryn_publishing_view view = {0};
    litryn_result r = litryn_editor_session_publishing(s, revision, &report);
    r = r == LITRYN_OK && report.outcome != LITRYN_PUBLISHING_READY ? LITRYN_ERROR_INVALID_ARGUMENT
        : r == LITRYN_OK ? litryn_publishing_get(report.result, &view)
                         : r;
    litryn_vector v = {0};
    litryn_json_writer writer = {.out = &v, .limit = cap};
    litryn_json_writer *w = &writer;
    litryn_vector options = {0};
    r = r == LITRYN_OK ? litryn_vector_init(&v, s->allocator, 1, 1) : r;
    r = r == LITRYN_OK ? litryn_vector_init(&options, s->allocator, sizeof(litryn_option_written),
                                            _Alignof(litryn_option_written))
                       : r;
    r = r == LITRYN_OK ? litryn_json_put(w, "{\"objects\":[") : r;
    const char *comma = "";
    for (size_t story = 0; r == LITRYN_OK && story < view.story_count; ++story)
    {
        for (litryn_live_object_cursor cursor = {0}; r == LITRYN_OK; ++cursor.index)
        {
            litryn_live_text_object o = {0};
            litryn_live_made_by by = {0};
            const litryn_result found =
                litryn_live_listed_object_next(s->live, revision, story, &cursor, &o, &by);
            if (found == LITRYN_ERROR_INVALID_ARGUMENT)
            {
                break;
            }
            const size_t figure = cursor.index;
            if (found == LITRYN_OK && by.made)
            {
                r = litryn_json_put(w, "%s", comma);
                r = r == LITRYN_OK
                        ? made_json(s, revision, &view, story, figure, o.frame, by.call, w)
                        : r;
                comma = ",";
                continue;
            }
            pictured picture = {0};
            r = found == LITRYN_OK && o.figure
                    ? picture_of(litryn_live_authored(s->live), o.command, &picture)
                    : found;
            const litryn_authored_origin at = {.start = o.at, .length = o.length};
            /* Its command's name: `rectangle`, `group`, `image`, an artwork's or a command's. */
            char head[48] = {0};
            const size_t read = o.length < sizeof(head) - 1 ? o.length : sizeof(head) - 1;
            r = r == LITRYN_OK
                    ? litryn_source_copy(litryn_live_source(s->live), revision, o.at, read, head)
                    : r;
            const size_t named = head[0] == '\\' ? strcspn(head + 1, "({ \t\r\n") : 0;
            const size_t page = o.frame < view.frame_count
                                    ? litryn_publishing_frame_at(view.order, o.frame).page
                                    : SIZE_MAX;
            r = r == LITRYN_OK ? litryn_json_put(w, "%s{\"story\":", comma) : r;
            r = r == LITRYN_OK ? json_story(w, &view, story) : r;
            r = r == LITRYN_OK
                    ? litryn_json_put(w, ",\"figure\":%zu,\"page\":%lld,\"command\":", figure,
                                      page == SIZE_MAX ? -1LL : (long long)page)
                    : r;
            r = r == LITRYN_OK ? litryn_json_string(w, head + 1, named) : r;
            r = r == LITRYN_OK
                    ? litryn_json_put(
                          w, ",\"free\":%s,\"inLine\":%s,\"sized\":%s,\"outlined\":%s",
                          o.free ? "true" : "false", o.in_line ? "true" : "false",
                          o.sized ? "true" : "false",
                          !o.list && default_outline(&view, o.figure ? &picture.at : &at) ? "true"
                                                                                          : "false")
                    : r;
            r = r == LITRYN_OK ? json_origin(s, revision, w, "source", at) : r;
            r = r == LITRYN_OK ? litryn_json_put(w, ",\"options\":[") : r;
            r = r == LITRYN_OK && !o.list
                    ? written_options_json(s, view.source_id, o.command, text_object_written, false,
                                           &options, w)
                    : r;
            r = r == LITRYN_OK ? litryn_json_put(w, "]") : r;
            /* A figure's picture is a call of its own, with the size, text and paints it writes. */
            if (r == LITRYN_OK && picture.name.length)
            {
                r = litryn_json_put(w, ",\"picture\":{\"command\":");
                r = r == LITRYN_OK ? written_json(s, view.source_id, litryn_live_authored(s->live),
                                                  &picture.name, w)
                                   : r;
                r = r == LITRYN_OK ? litryn_json_put(w, ",\"options\":[") : r;
                r = r == LITRYN_OK ? written_options_json(s, view.source_id, picture.call,
                                                          text_object_written, false, &options, w)
                                   : r;
                r = r == LITRYN_OK ? litryn_json_put(w, "]}") : r;
            }
            r = r == LITRYN_OK ? litryn_json_put(w, "}") : r;
            comma = ",";
        }
    }
    r = r == LITRYN_OK ? litryn_json_put(w, "]}") : r;
    litryn_vector_destroy(&options);
    litryn_publishing_report_destroy(&report);
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&v);
        return r;
    }
    *out = v;
    return LITRYN_OK;
}

litryn_result litryn_editor_session_outline(litryn_editor_session *s, litryn_u64 revision,
                                            size_t cap, litryn_vector *out)
{
    if (!s || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, revision, &report);
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_vector v = {0};
    litryn_json_writer writer = {.out = &v, .limit = cap};
    litryn_json_writer *w = &writer;
    r = litryn_vector_init(&v, s->allocator, 1, 1);
    if (r == LITRYN_OK && report.outcome != LITRYN_PUBLISHING_READY)
    {
        /* Refused graph: the outline is unavailable; Problems locate why. */
        r = litryn_json_put(
            w, "{\"available\":false,\"entries\":[],\"references\":[],\"targets\":[]}");
    }
    else if (r == LITRYN_OK)
    {
        const litryn_authored_result *authored = litryn_live_authored(s->live);
        litryn_publishing_view view;
        r = litryn_publishing_get(report.result, &view);
        /* What the last composition of exactly this revision found; before that, or without
         * trust, the source alone answers and generated entries are not yet known. */
        const litryn_semantic_index *evaluated = litryn_live_semantics(s->live, revision);
        const litryn_semantic_index *x =
            evaluated ? evaluated : litryn_publishing_semantics(report.result);
        const char *comma = "";
        if (r == LITRYN_OK)
        {
            r = litryn_json_put(w, "{\"available\":true,\"entries\":[");
        }
        litryn_semantic_cursor entries =
            litryn_semantic_from(x, 0,
                                 1u << LITRYN_SEMANTIC_HEADING | 1u << LITRYN_SEMANTIC_FIGURE |
                                     1u << LITRYN_SEMANTIC_TABLE);
        for (const litryn_semantic_entry *e;
             r == LITRYN_OK && (e = litryn_semantic_next(&entries)) != NULL;)
        {
            if (e->story >= view.written_story_count || view.stories[e->story].repeated)
            {
                continue; /* A repeated heading belongs to no page of the outline. */
            }
            const bool figure = e->kind == LITRYN_SEMANTIC_FIGURE;
            r = litryn_json_put(w, "%s{\"kind\":\"%s\",\"level\":%u,\"number\":", comma,
                                figure                             ? "figure"
                                : e->kind == LITRYN_SEMANTIC_TABLE ? "table"
                                                                   : "heading",
                                e->level);
            comma = ",";
            if (r == LITRYN_OK)
            {
                r = litryn_json_quoted(w, e->number);
            }
            if (r == LITRYN_OK)
            {
                r = litryn_json_put(w, ",\"title\":");
            }
            if (r == LITRYN_OK)
            {
                r = json_title(w, e->title);
            }
            if (r == LITRYN_OK)
            {
                r = litryn_json_put(w, ",\"label\":");
            }
            if (r == LITRYN_OK)
            {
                r = litryn_json_quoted(w, e->label);
            }
            if (r == LITRYN_OK)
            {
                r = litryn_json_put(w, ",\"story\":");
            }
            if (r == LITRYN_OK)
            {
                r = json_story(w, &view, e->story);
            }
            if (r == LITRYN_OK)
            {
                r = litryn_json_put(w, ",\"reading\":%s,\"numbered\":%s,\"generated\":%s",
                                    e->reading ? "true" : "false", e->numbered ? "true" : "false",
                                    e->generated ? "true" : "false");
            }
            if (r == LITRYN_OK)
            {
                r = json_origin(s, revision, w, "source", litryn_semantic_origin(x, e));
            }
            if (r == LITRYN_OK)
            {
                r = json_origin(
                    s, revision, w, "reveal",
                    litryn_semantic_written(x, e->item,
                                            e->text_in_item.length ? e->text_in_item : e->in_item));
            }
            if (r == LITRYN_OK && e->pictureless)
            {
                r = litryn_json_put(w, ",\"pictureless\":true");
            }
            if (r == LITRYN_OK && figure && !e->generated)
            {
                r = outline_figure(s, authored, view.source_id, e, w);
            }
            if (r == LITRYN_OK)
            {
                r = litryn_json_put(w, "}");
            }
        }
        if (r == LITRYN_OK)
        {
            r = litryn_json_put(w, "],\"references\":[");
        }
        litryn_semantic_records_cursor references = {0};
        const litryn_semantic_reference *q;
        for (bool any = false;
             r == LITRYN_OK && (q = litryn_semantic_next_reference(x, &references)) != NULL;
             any = true)
        {
            r = litryn_json_put(w, "%s{\"kind\":\"%s\",\"label\":", any ? "," : "",
                                q->link ? "link" : "ref");
            if (r == LITRYN_OK)
            {
                r = litryn_json_quoted(w, q->label);
            }
            if (r == LITRYN_OK)
            {
                r = litryn_json_put(w, ",\"url\":%s", q->url ? "true" : "false");
            }
            if (r == LITRYN_OK)
            {
                r = json_origin(s, revision, w, "source",
                                litryn_semantic_written(x, q->item, q->in_item));
            }
            if (r == LITRYN_OK)
            {
                r = json_origin(s, revision, w, "target",
                                litryn_semantic_written(x, q->item, q->target_in_item));
            }
            if (r == LITRYN_OK)
            {
                r = litryn_json_put(w, "}");
            }
        }
        if (r == LITRYN_OK)
        {
            r = litryn_json_put(w, "],\"targets\":[");
        }
        r = r == LITRYN_OK ? outline_targets(s, revision, x, &view, w) : r;
        if (r == LITRYN_OK)
        {
            r = litryn_json_put(w, "]}");
        }
    }
    litryn_publishing_report_destroy(&report);
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&v);
        return r;
    }
    *out = v;
    return LITRYN_OK;
}

static const char *explanation_reason(const litryn_native_explanation *e)
{
    static const char *const keeps[] = {"none", "keep-with-next", "orphans", "widows",
                                        "keep-together"};
    static const char *const transitions[] = {"none",      "next-column",    "next-frame",
                                              "next-page", "next-left-page", "next-right-page"};
    static const char *const overset[] = {"region-ran-out", "flow-limit"};
    switch (e->kind)
    {
        case LITRYN_NATIVE_EXPLAIN_KEEP:
            return keeps[e->reason];
        case LITRYN_NATIVE_EXPLAIN_BREAK_BEFORE:
            return transitions[e->reason];
        case LITRYN_NATIVE_EXPLAIN_OVERSET:
            return overset[e->reason];
        default:
            return "region-full";
    }
}

static litryn_result explain_events(const litryn_editor_session *s, litryn_u64 revision,
                                    const litryn_publishing_view *view, const litryn_vector *events,
                                    litryn_json_writer *w)
{
    static const char *const kinds[] = {"keep", "break-before", "region-full", "overset"};
    litryn_result r = litryn_json_put(w, "\"events\":[");
    const litryn_native_explanation *list = events->data;
    for (size_t i = 0; r == LITRYN_OK && i < events->length; ++i)
    {
        const litryn_native_explanation *e = &list[i];
        const litryn_authored_origin source = {.start = e->source, .length = e->length};
        r = litryn_json_put(w, "%s{\"kind\":\"%s\",\"reason\":\"%s\",\"minimum\":%u,\"page\":",
                            i ? "," : "", kinds[e->kind], explanation_reason(e), e->minimum);
        if (r == LITRYN_OK)
        {
            r = e->page == SIZE_MAX ? litryn_json_put(w, "null")
                                    : litryn_json_put(w, "%zu", e->page + 1);
        }
        if (r == LITRYN_OK)
        {
            r = litryn_json_put(w, ",\"story\":");
        }
        if (r == LITRYN_OK)
        {
            r = json_story(w, view, e->story);
        }
        if (r == LITRYN_OK)
        {
            r = json_origin(s, revision, w, "source", source);
        }
        if (r == LITRYN_OK && e->cause_length)
        {
            const litryn_authored_origin cause = {.start = e->cause_source,
                                                  .length = e->cause_length};
            r = json_origin(s, revision, w, "cause", cause);
        }
        if (r == LITRYN_OK)
        {
            r = litryn_json_put(w, "}");
        }
    }
    return r == LITRYN_OK ? litryn_json_put(w, "]") : r;
}

/* Declared field names, in the paragraph record's order. */
static const char *const placement_fields[LITRYN_PUBLISHING_PARAGRAPH_FIELDS] = {
    "leading",
    "space-before",
    "space-after",
    "break-before",
    "keep-with-next",
    "orphans",
    "widows",
    "start-indent",
    "tab-size",
    "tab-stops",
    "drop-cap",
    "drop-cap-letters",
    "drop-cap-style",
    "first-indent",
    "end-indent",
    "split",
    "split-gutter",
    "span",
    "first-line-style",
    "baseline-grid-align",
    "marker",
    "marker-gap",
    "hyphenate-min-word",
    "hyphenate-before",
    "hyphenate-after",
    "hyphenate-limit",
    "hyphenate-capitalized",
    "hyphenate-zone",
    "keep-together",
    "indent-after",
    "balance-lines",
    "hyphenate-across",
};

static litryn_result explain_suppliers(const litryn_editor_session *s, litryn_u64 revision,
                                       const litryn_publishing_view *view,
                                       const litryn_live_paragraph_chain *c, litryn_json_writer *w)
{
    static const char *const scopes[LITRYN_COMPOSITION_SCOPE_COUNT] = {
        [LITRYN_COMPOSITION_ENGINE_SCOPE] = "engine",
        [LITRYN_COMPOSITION_DOCUMENT_SCOPE] = "document",
        [LITRYN_COMPOSITION_PARAGRAPH_SCOPE] = "named-style",
        [LITRYN_COMPOSITION_LOCAL_SCOPE] = "local",
        [LITRYN_COMPOSITION_ENCLOSING_SCOPE] = "enclosing"};
    litryn_result r = litryn_json_put(w, ",\"paragraph\":{\"role\":");
    char role[32] = "";
    if (c->heading_level)
    {
        (void)snprintf(role, sizeof(role), "heading-%u", c->heading_level);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_json_quoted(w, role);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_json_put(w, ",\"named\":");
    }
    if (r == LITRYN_OK)
    {
        r = litryn_json_quoted(w, c->named);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_json_put(w, ",\"composition\":[");
    }
    const char *comma = "";
    for (size_t f = 0; r == LITRYN_OK && f < LITRYN_COMPOSITION_FIELD_COUNT; ++f)
    {
        if (!c->chain.present[f])
        {
            continue;
        }
        char label[48];
        litryn_composition_field_label((litryn_composition_field)f, label);
        r = litryn_json_put(w, "%s{\"field\":\"%s\",\"suppliers\":[", comma, label);
        comma = ",";
        const char *inner = "";
        /* Nearest first: the first supplier is the effective one. */
        for (size_t rank = 0; r == LITRYN_OK && rank < LITRYN_COMPOSITION_SCOPE_RANKS; ++rank)
        {
            const size_t scope = litryn_composition_scope_nearness(rank);
            if (!(c->chain.present[f] & (1u << scope)))
            {
                continue;
            }
            r = litryn_json_put(w, "%s{\"scope\":\"%s\"", inner, scopes[scope]);
            inner = ",";
            if (r == LITRYN_OK)
            {
                r = json_origin(s, revision, w, "source", c->chain.origins[f][scope]);
            }
            if (r == LITRYN_OK)
            {
                r = litryn_json_put(w, "}");
            }
        }
        if (r == LITRYN_OK)
        {
            r = litryn_json_put(w, "]}");
        }
    }
    if (r == LITRYN_OK)
    {
        r = litryn_json_put(w, "],\"placement\":[");
    }
    /* Paragraph placement fields come from the named style and its bases, and otherwise from
     * the role or engine default. */
    comma = "";
    for (size_t f = 0; r == LITRYN_OK && f < LITRYN_PUBLISHING_PARAGRAPH_FIELDS; ++f)
    {
        size_t supplier = SIZE_MAX;
        size_t named = SIZE_MAX;
        for (size_t i = 0; c->named[0] && i < view->style_count; ++i)
        {
            named = !strcmp(view->styles[i].id, c->named) ? i : named;
        }
        /* An acyclic chain of any length. */
        for (size_t at = named; at != SIZE_MAX; at = view->styles[at].base)
        {
            if (view->styles[at].paragraph.specified & (1u << f))
            {
                supplier = at;
                break;
            }
        }
        const bool role_keep = c->heading_level && f == LITRYN_PUBLISHING_KEEP_WITH_NEXT;
        if (supplier == SIZE_MAX && !role_keep)
        {
            continue;
        }
        r = litryn_json_put(w, "%s{\"field\":\"%s\",\"supplier\":", comma, placement_fields[f]);
        comma = ",";
        if (r == LITRYN_OK)
        {
            r = supplier == SIZE_MAX ? litryn_json_string(w, "role-default", 12)
                                     : litryn_json_quoted(w, view->styles[supplier].id);
        }
        if (r == LITRYN_OK && supplier != SIZE_MAX)
        {
            r = json_origin(s, revision, w, "source", view->styles[supplier].paragraph_values[f]);
        }
        if (r == LITRYN_OK)
        {
            r = litryn_json_put(w, "}");
        }
    }
    return r == LITRYN_OK ? litryn_json_put(w, "]}") : r;
}

litryn_result litryn_editor_session_explain(litryn_editor_session *s, litryn_u64 revision,
                                            litryn_u64 publication,
                                            const litryn_live_edit_target *target, size_t cap,
                                            litryn_vector *out)
{
    if (!s || !out || !revision || revision != litryn_live_get(s->live).revision)
    {
        return s && out ? LITRYN_ERROR_REVISION_MISMATCH : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_vector events = {0};
    litryn_result r = litryn_live_explain(s->live, litryn_live_get(s->live).epoch, revision,
                                          publication, &events);
    litryn_publishing_report report = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_editor_session_publishing(s, revision, &report);
    }
    if (r == LITRYN_OK && report.outcome != LITRYN_PUBLISHING_READY)
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_view view = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_get(report.result, &view);
    }
    litryn_vector v = {0};
    litryn_json_writer writer = {.out = &v, .limit = cap};
    litryn_json_writer *w = &writer;
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&v, s->allocator, 1, 1);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_json_put(w, "{");
    }
    if (r == LITRYN_OK)
    {
        r = explain_events(s, revision, &view, &events, w);
    }
    if (r == LITRYN_OK && target)
    {
        /* A selection without a proved paragraph simply has no supplier chain. */
        litryn_live_paragraph_chain chain;
        if (litryn_live_paragraph_suppliers(s->live, *target, &chain) == LITRYN_OK)
        {
            r = explain_suppliers(s, revision, &view, &chain, w);
        }
    }
    if (r == LITRYN_OK)
    {
        r = litryn_json_put(w, "}");
    }
    litryn_publishing_report_destroy(&report);
    litryn_vector_destroy(&events);
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&v);
        return r;
    }
    *out = v;
    return LITRYN_OK;
}

litryn_result litryn_editor_session_lua_files(const litryn_editor_session *s, litryn_json_writer *w)
{
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
    bool uses = false;
    size_t listed = 0;
    litryn_result r = LITRYN_OK;
    if (litryn_editor_session_bytes_hold_lua(bytes, length, &uses))
    {
        r = litryn_json_put(w, "\"\"");
        ++listed;
    }
    const litryn_library_bank *bank =
        uses || litryn_live_book(s->live) ? litryn_live_libraries(s->live) : NULL;
    for (size_t i = 0; r == LITRYN_OK && i < litryn_library_bank_count(bank); ++i)
    {
        const char *path;
        const litryn_library_module *module;
        r = litryn_library_bank_at(bank, i, &path, &module);
        const litryn_library_view view =
            r == LITRYN_OK ? litryn_library_module_view(module) : (litryn_library_view){0};
        bool held = r == LITRYN_OK && (litryn_authored_handle_is_valid(view.setup) ||
                                       litryn_command_manifest_has_lua(view.manifest));
        const size_t file_length = r == LITRYN_OK ? litryn_source_length(view.source) : 0;
        unsigned char *file = NULL;
        if (!held && file_length &&
            litryn_allocate(s->allocator, file_length, 1, (void **)&file) == LITRYN_OK)
        {
            bool nested = false;
            held = litryn_source_copy(view.source, litryn_source_revision(view.source), 0,
                                      file_length, file) == LITRYN_OK &&
                   litryn_editor_session_bytes_hold_lua(file, file_length, &nested);
            litryn_deallocate(s->allocator, file, file_length, 1);
        }
        if (r == LITRYN_OK && held)
        {
            litryn_json_put(w, listed++ ? "," : "");
            r = litryn_json_quoted(w, path);
        }
    }
    return r;
}
