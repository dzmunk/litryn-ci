#include "authored_edit.h"
#include "document_config.h"
#include "language_find.h"
#include "language_offers.h"
#include "semantic_index.h"
#include "source_change.h"
#include "syntax_internal.h"
#include <stdio.h>
#include <string.h>

/* What mends a problem (LANGUAGE "Problems and their stand-ins"), for the client to do: each is one
 * change, planned by what writes the editor's own commands, and left out where that refuses. */

/* The problems that more can be done about than to write the name that is meant. */
enum
{
    UNKNOWN_COMMAND = 2000 + LITRYN_SEMANTIC_UNKNOWN_COMMAND,
    UNNUMBERED_TARGET = 2000 + LITRYN_SEMANTIC_UNNUMBERED_TARGET,
    UNTITLED_TARGET = 2000 + LITRYN_SEMANTIC_UNTITLED_TARGET,
    MISPLACED_COMMAND = LITRYN_PUBLISHING_HINT_PROBLEM_BASE + LITRYN_PUBLISHING_HINT_COMMAND_PLACE,
    UNKNOWN_OPTION = LITRYN_PUBLISHING_HINT_PROBLEM_BASE + LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION,
    EMPTY_BODY = LITRYN_PUBLISHING_WARNING_BASE + LITRYN_PUBLISHING_WARNING_EMPTY_BODY
};

typedef struct fixes
{
    const litryn_language_view *view; /* With what the document declares. */
    const litryn_json *json;
    litryn_json_writer *w;
    size_t only;       /* The kinds the client asks for; LITRYN_JSON_NONE for any. */
    size_t problem;    /* The one that is answered, as the client has it, */
    size_t start, end; /* and its bytes. */
    bool any;          /* A fix was written. */
} fixes;

typedef struct fix
{
    const char *kind;         /* `rename` of `quickfix.rename`. */
    const char *title, *name; /* What it is called: these words, and a name after them. */
    size_t name_length;
    bool best; /* It is what is most likely meant. */
} fix;

/* Whether the client asks for fixes of a kind, by its own name or by one that holds it. */
static bool asked_for(const fixes *f, const char *kind)
{
    if (litryn_json_kind_of(f->json, f->only) != LITRYN_JSON_ARRAY)
    {
        return true;
    }
    for (size_t value = litryn_json_first(f->json, f->only); value != LITRYN_JSON_NONE;
         value = litryn_json_next(f->json, f->only, value))
    {
        if (litryn_json_is(f->json, value, "") || litryn_json_is(f->json, value, "quickfix") ||
            litryn_json_is(f->json, value, kind))
        {
            return true;
        }
    }
    return false;
}

/* A fix that makes `edits`, ascending and apart, in the text `of`. */
static litryn_result put_fix(fixes *f, const fix *what, const litryn_language_text *of,
                             const litryn_source_edit *edits, size_t count)
{
    char kind[32];
    litryn_language_other in;
    size_t length = 0;
    litryn_json_writer *w = f->w;
    const char *problem = litryn_json_written(f->json, f->problem, &length);
    (void)snprintf(kind, sizeof(kind), "quickfix.%s", what->kind);
    if (!count || !asked_for(f, kind))
    {
        return LITRYN_OK;
    }
    litryn_result r = litryn_language_other_init(&in, f->view, of);
    (void)litryn_json_put(w, "%s{\"title\":\"", f->any ? "," : "");
    (void)litryn_json_part(w, what->title, strlen(what->title));
    (void)litryn_json_part(w, what->name ? what->name : "", what->name_length);
    (void)litryn_json_put(w, "\",\"kind\":\"%s\",\"diagnostics\":[", kind);
    (void)litryn_json_bytes(w, problem, length);
    (void)litryn_json_put(w, "],%s\"edit\":{\"changes\":{",
                          what->best ? "\"isPreferred\":true," : "");
    (void)litryn_json_quoted(w, of->uri);
    (void)litryn_json_put(w, ":[");
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        (void)litryn_json_put(w, "%s{\"range\":", i ? "," : "");
        r = litryn_language_put_range(&in.view, w, edits[i].start,
                                      edits[i].start + edits[i].delete_length);
        (void)litryn_json_put(w, ",\"newText\":");
        (void)litryn_json_string(w, edits[i].insert, edits[i].insert_length);
        (void)litryn_json_put(w, "}");
    }
    (void)litryn_json_put(w, "]}}}");
    litryn_language_other_destroy(&in);
    f->any = true;
    return r == LITRYN_OK ? w->status : r;
}

/* What a plan came to: one that refuses is no fix, and no failure. */
static bool planned(litryn_result *r)
{
    const bool made = *r == LITRYN_OK;
    *r = *r == LITRYN_ERROR_OUT_OF_MEMORY ? *r : LITRYN_OK;
    return made;
}

/* The bytes [start, end) go, their line with them where nothing else stands on it. */
static litryn_result take_away(fixes *f, const fix *what, size_t start, size_t end)
{
    const litryn_language_view *view = f->view;
    const litryn_u64 revision = litryn_source_revision(view->source);
    const litryn_language_text of = litryn_language_own_text(f->view);
    litryn_source_change change;
    bool own = false;
    litryn_result r = litryn_source_change_init(view->allocator, &change);
    r = r == LITRYN_OK
            ? litryn_form_own_line(view->source, revision, start, end, &own, &start, &end)
            : r;
    r = r == LITRYN_OK ? litryn_source_change_put(&change, start, end, NULL, 0) : r;
    r = r == LITRYN_OK ? litryn_source_change_finish(&change, view->allocator, view->source,
                                                     revision, view->syntax, view->authored)
                       : r;
    r = planned(&r) ? put_fix(f, what, &of, change.edits.data, change.edits.length) : r;
    litryn_source_change_destroy(&change);
    return r;
}

/* The lines of a call's text, [from, until), go out as far as the call stands in. */
static litryn_result bring_out(const fixes *f, size_t start, size_t from, size_t until,
                               litryn_source_change *change)
{
    const litryn_language_view *view = f->view;
    const litryn_u64 revision = litryn_source_revision(view->source);
    litryn_form_lines lines = {.from = from, .until = until};
    bool first = false;
    litryn_result r = litryn_form_indent_width(view->source, revision, start, &lines.kept, &first);
    r = r == LITRYN_OK
            ? litryn_form_indent_width(view->source, revision, from, &lines.width, &first)
            : r;
    lines.was = from - lines.width;
    return r == LITRYN_OK && first && lines.kept < lines.width
               ? litryn_source_change_move(change, lines)
               : r;
}

/* A call goes from round its text, `text` that body's bytes between its braces. Where the call
 * stands on lines of its own, so does its text: at the indentation of the call. */
static litryn_result unwrap(fixes *f, const fix *what, litryn_language_bytes whole,
                            litryn_language_bytes text)
{
    const litryn_language_view *view = f->view;
    const litryn_u64 revision = litryn_source_revision(view->source);
    const litryn_language_text of = litryn_language_own_text(f->view);
    const size_t end = whole.start + whole.length;
    size_t from = text.start;
    size_t until = text.start + text.length;
    size_t lines[2];
    unsigned endings;
    bool own = false;
    litryn_source_change change;
    litryn_result r = litryn_source_change_init(view->allocator, &change);
    r = r == LITRYN_OK ? litryn_form_own_line(view->source, revision, whole.start, end, &own,
                                              &lines[0], &lines[1])
                       : r;
    if (r == LITRYN_OK && own)
    {
        r = litryn_form_blanks(view->source, revision, from, 1, until, &from, &endings);
        r = r == LITRYN_OK
                ? litryn_form_blanks(view->source, revision, until, -1, from, &until, &endings)
                : r;
        r = r == LITRYN_OK ? bring_out(f, whole.start, from, until, &change) : r;
    }
    r = r == LITRYN_OK ? litryn_source_change_put(&change, whole.start, from, NULL, 0) : r;
    r = r == LITRYN_OK ? litryn_source_change_put(&change, until, end, NULL, 0) : r;
    r = r == LITRYN_OK ? litryn_source_change_finish(&change, view->allocator, view->source,
                                                     revision, view->syntax, view->authored)
                       : r;
    r = planned(&r) ? put_fix(f, what, &of, change.edits.data, change.edits.length) : r;
    litryn_source_change_destroy(&change);
    return r;
}

/* A call to no command, or to one that has no place there, goes, its text staying where one can
 * stand. */
static litryn_result fix_command(fixes *f)
{
    static const fix alone = {.kind = "remove-command", .title = "Remove the command"};
    static const fix round = {.kind = "remove-command",
                              .title = "Remove the command and keep its text"};
    const litryn_language_view *view = f->view;
    const litryn_syntax_tree *syntax = view->syntax;
    litryn_language_call call;
    litryn_language_command known;
    litryn_language_place place;
    litryn_command_place standing = {0};
    litryn_syntax_node_info body;
    if (!litryn_language_call_from(syntax, f->start, &call) ||
        !litryn_language_closed(syntax, &call))
    {
        return LITRYN_OK;
    }
    litryn_result r = litryn_language_command_named(view, call.name, &known);
    r = r == LITRYN_OK
            ? litryn_language_place_at(view->allocator, view->source, syntax, f->start + 1, &place)
            : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    r = litryn_language_standing(view, &place, false, &standing);
    const litryn_built_in_command *command = known.built_in;
    const bool text = (standing.stands & LITRYN_STANDS_INLINE) &&
                      (!command || ((unsigned)command->holds & LITRYN_STANDS_INLINE));
    const bool goes = r == LITRYN_OK && place.spot == LITRYN_LANGUAGE_COMMAND &&
                      (command ? !(standing.stands & (unsigned)command->stands) : !known.declared);
    litryn_language_place_release(&place);
    const size_t end = call.whole.start + call.whole.length;
    if (!goes || litryn_syntax_tree_node(syntax, call.body, &body) != LITRYN_OK)
    {
        return goes ? take_away(f, &alone, call.whole.start, end) : r;
    }
    const litryn_language_bytes within = {body.start + 1, body.length - 2};
    size_t held = 0;
    unsigned endings;
    r = litryn_form_blanks(view->source, litryn_source_revision(view->source), within.start, 1,
                           within.start + within.length, &held, &endings);
    if (r != LITRYN_OK || held == within.start + within.length)
    {
        return r == LITRYN_OK ? take_away(f, &alone, call.whole.start, end) : r;
    }
    /* What is written exactly as it is would read otherwise without its marks. */
    return text && body.kind == LITRYN_SYNTAX_CONTENT ? unwrap(f, &round, call.whole, within)
                                                      : LITRYN_OK;
}

/* A format with nothing in its braces goes. */
static litryn_result fix_empty(fixes *f)
{
    static const fix what = {.kind = "remove", .title = "Remove"};
    const litryn_syntax_tree *syntax = f->view->syntax;
    litryn_syntax_node_info info;
    size_t node = litryn_syntax_tree_root(syntax);
    while (litryn_syntax_tree_node(syntax, node, &info) == LITRYN_OK && info.start <= f->start &&
           info.start + info.length >= f->end)
    {
        if (info.start == f->start && info.start + info.length == f->end)
        {
            return take_away(f, &what, f->start, f->end);
        }
        node = litryn_syntax_child_reaching(syntax, node, f->start + 1);
    }
    return LITRYN_OK;
}

/* One option of the call at byte `start` of a text written, or taken out. */
static litryn_result put_option(fixes *f, const fix *what, const litryn_language_text *of,
                                size_t start, const litryn_option_change *change)
{
    const litryn_allocator allocator = f->view->allocator;
    litryn_authored_handle call;
    litryn_vector bytes;
    litryn_source_edit edit = {0};
    if (!of->authored)
    {
        return LITRYN_OK;
    }
    litryn_result r = litryn_vector_init(&bytes, allocator, 1, 1);
    r = r == LITRYN_OK ? litryn_edit_call_at(of->authored, start, &call) : r;
    r = r == LITRYN_OK && litryn_authored_handle_is_valid(call)
            ? litryn_options_plan(allocator, of->source, of->source_id,
                                  litryn_source_revision(of->source), of->authored, call, NULL,
                                  change, 1, &bytes, &edit, false)
            : r;
    r = planned(&r) && (edit.delete_length || edit.insert_length) ? put_fix(f, what, of, &edit, 1)
                                                                  : r;
    litryn_vector_destroy(&bytes);
    return r;
}

/* An option its command does not take goes. */
static litryn_result fix_option(fixes *f)
{
    static const fix what = {.kind = "remove-option", .title = "Remove the option"};
    litryn_language_caret c;
    litryn_language_word word;
    litryn_result r = litryn_language_caret_at(f->view, f->start + 1, &c);
    if (r != LITRYN_OK)
    {
        return r;
    }
    r = litryn_language_caret_word(&c, &word);
    if (r == LITRYN_OK && c.labelled && !word.row)
    {
        const litryn_language_text of = litryn_language_own_text(f->view);
        const litryn_option_change gone = {.name = c.option.bytes};
        r = put_option(f, &what, &of, c.place.call.whole.start, &gone);
    }
    litryn_language_caret_release(&c);
    return r;
}

/* The names that the one there may be meant to be. */
static litryn_result fix_name(fixes *f, unsigned code)
{
    litryn_language_meant meant;
    litryn_result r = litryn_language_meant_at(f->view, code, f->start, &meant);
    if (r != LITRYN_OK)
    {
        return r;
    }
    size_t count = 0;
    const litryn_language_text of = litryn_language_own_text(f->view);
    const litryn_close_found *found = litryn_close_name_found(&meant.search, &count);
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        const fix what = {.kind = "rename",
                          .title = meant.called ? "Use \\" : "Use ",
                          .name = found[i].name,
                          .name_length = found[i].length,
                          .best = !i};
        const litryn_source_edit edit = {.start = meant.word.start,
                                         .delete_length = meant.word.length,
                                         .insert = (const unsigned char *)found[i].name,
                                         .insert_length = found[i].length};
        r = put_fix(f, &what, &of, &edit, 1);
    }
    litryn_language_meant_release(&meant);
    return r;
}

/* The call that declares what a reference is to, `*found` false where it is not in the texts. */
static litryn_result target_of(const fixes *f, const litryn_language_call *reference,
                               litryn_language_declaration *out, bool *found)
{
    const litryn_language_view *view = f->view;
    const litryn_language_bytes id =
        litryn_language_value(view->source, view->syntax, reference, NULL);
    litryn_language_caret c;
    litryn_language_bytes part;
    litryn_vector places = {0};
    *found = false;
    litryn_result r =
        id.length ? litryn_language_caret_at(view, id.start + id.length, &c) : LITRYN_OK;
    if (r != LITRYN_OK || !id.length)
    {
        return r;
    }
    r = litryn_vector_init(&places, view->allocator, sizeof(*out),
                           _Alignof(litryn_language_declaration));
    r = r == LITRYN_OK ? litryn_language_find(&c, &part, &places) : r;
    if (r == LITRYN_OK && places.length)
    {
        *out = *(const litryn_language_declaration *)places.data;
        *found = true;
    }
    litryn_vector_destroy(&places);
    litryn_language_caret_release(&c);
    return r;
}

/* Whether an element has a title: a heading's words, a figure's or a table's caption. */
static bool has_title(const litryn_language_declaration *d)
{
    litryn_language_calls calls = litryn_language_calls_in(d->text.syntax, d->call.body);
    litryn_language_call call;
    bool titled = litryn_language_spells(d->text.source, d->call.name, "heading");
    while (!titled && litryn_language_next_call(&calls, &call))
    {
        titled = litryn_language_spells(d->text.source, call.name, "caption");
    }
    return titled;
}

/* Every element of the target's kind numbered, by the style for them that is declared or a new one:
 * the headings of its level, the figures of its kind. One with a numbering of its own keeps it. */
static litryn_result number_all(fixes *f, const litryn_language_declaration *target)
{
    enum
    {
        HEADING = 1,
        FIGURE = 2,
        LIST = 3,
        CAPTION = 8
    };

    const litryn_language_view *view = f->view;
    const litryn_language_text *in = &target->text;
    const litryn_language_bytes level =
        litryn_language_value(in->source, in->syntax, &target->call, "level");
    const litryn_language_bytes kind =
        litryn_language_value(in->source, in->syntax, &target->call, "kind");
    unsigned command = 1;
    const char *name;
    while ((name = litryn_publishing_counted_command(command)) != NULL &&
           !litryn_language_spells(in->source, target->call.name, name))
    {
        ++command;
    }
    char digit[2] = "1";
    if (!name || command == LIST || command == CAPTION || !view->host.graph ||
        litryn_language_value(in->source, in->syntax, &target->call, "numbering").length ||
        (command == HEADING && level.length &&
         (level.length > 1 ||
          litryn_source_copy(in->source, litryn_source_revision(in->source), level.start, 1,
                             digit) != LITRYN_OK ||
          digit[0] < '1' || digit[0] > '6')))
    {
        return LITRYN_OK;
    }
    const bool of_kind =
        command == FIGURE && kind.length && !litryn_language_spells(in->source, kind, "figure");
    char title[40];
    (void)snprintf(title, sizeof(title), "Number all %s%s%ss%s", command == HEADING ? "level " : "",
                   command == HEADING ? digit : "", command == HEADING ? " heading" : name,
                   of_kind ? " of kind " : "");
    litryn_language_text of = {0};
    const litryn_publishing *graph = NULL;
    litryn_spelling selected;
    litryn_spelling room;
    char *bytes = NULL;
    const size_t space = 512;
    litryn_source_edit edit = {0};
    litryn_spelling_init(&selected, view->allocator);
    litryn_spelling_init(&room, view->allocator);
    litryn_result r = view->host.graph(view->host.user, &of, &graph);
    r = r == LITRYN_OK && of_kind ? litryn_language_spell(in->source, kind, &selected) : r;
    r = r == LITRYN_OK ? litryn_spelling_extend(&room, space + selected.length, &bytes) : r;
    if (r == LITRYN_OK && graph)
    {
        r = litryn_publishing_counter_style(
            graph, of.source, of.source_id, litryn_source_revision(of.source), command,
            command == HEADING ? (unsigned)(digit[0] - '0') : 0, selected.bytes, 0, "arabic",
            strlen("arabic"), bytes, space + selected.length, &edit);
        const fix what = {.kind = "number-all",
                          .title = title,
                          .name = selected.bytes,
                          .name_length = selected.length};
        r = planned(&r) && (edit.delete_length || edit.insert_length)
                ? put_fix(f, &what, &of, &edit, 1)
                : r;
    }
    litryn_spelling_destroy(&room);
    litryn_spelling_destroy(&selected);
    return r;
}

/* A reference that asks its target for a number or a title it has not: the target is given a
 * number, or the reference asks for what there is. */
static litryn_result fix_reference(fixes *f, bool numbered)
{
    static const fix one = {.kind = "number-one", .title = "Number this one"};
    static const fix title = {.kind = "show-title", .title = "Show its title instead"};
    static const fix page = {.kind = "show-page", .title = "Show its page instead"};
    static const litryn_option_change arabic = {
        .name = "numbering", .spelling = (const unsigned char *)"arabic", .length = 6};
    static const litryn_option_change to_title = {
        .name = "show", .spelling = (const unsigned char *)"title", .length = 5};
    static const litryn_option_change to_page = {
        .name = "show", .spelling = (const unsigned char *)"page", .length = 4};
    const litryn_language_text own = litryn_language_own_text(f->view);
    litryn_language_call call;
    litryn_language_declaration target;
    bool found = false;
    if (!litryn_language_call_from(own.syntax, f->start, &call) ||
        !litryn_language_spells(own.source, call.name, "ref"))
    {
        return LITRYN_OK;
    }
    litryn_result r = numbered ? target_of(f, &call, &target, &found) : LITRYN_OK;
    if (r == LITRYN_OK && found)
    {
        const litryn_built_in_command *command =
            litryn_language_built_in(target.text.source, target.call.name);
        r = command && litryn_command_option(command->name, command->length, "numbering")
                ? put_option(f, &one, &target.text, target.call.whole.start, &arabic)
                : r;
        r = r == LITRYN_OK ? number_all(f, &target) : r;
    }
    const bool titled = found && has_title(&target);
    return r == LITRYN_OK ? put_option(f, titled ? &title : &page, &own, f->start,
                                       titled ? &to_title : &to_page)
                          : r;
}

/* What can be done about one problem, a Diagnostic of this server. */
static litryn_result mend(fixes *f)
{
    const litryn_json *json = f->json;
    const size_t range = litryn_json_member(json, f->problem, "range");
    const size_t source = litryn_json_member(json, f->problem, "source");
    size_t code = 0;
    if ((source != LITRYN_JSON_NONE && !litryn_json_is(json, source, "litryn")) ||
        !litryn_json_whole(json, litryn_json_member(json, f->problem, "code"), &code))
    {
        return LITRYN_OK;
    }
    litryn_result r = litryn_language_position(f->view, json,
                                               litryn_json_member(json, range, "start"), &f->start);
    r = r == LITRYN_OK ? litryn_language_position(f->view, json,
                                                  litryn_json_member(json, range, "end"), &f->end)
                       : r;
    if (r != LITRYN_OK || f->end > litryn_source_length(f->view->source))
    {
        return r == LITRYN_ERROR_OUT_OF_MEMORY ? r : LITRYN_OK;
    }
    r = code == UNKNOWN_COMMAND || code == MISPLACED_COMMAND ? fix_command(f)
        : code == UNKNOWN_OPTION                             ? fix_option(f)
        : code == EMPTY_BODY                                 ? fix_empty(f)
        : code == UNNUMBERED_TARGET || code == UNTITLED_TARGET
            ? fix_reference(f, code == UNNUMBERED_TARGET)
            : LITRYN_OK;
    /* A name that names nothing is what a problem of the document is about, not one of its syntax
     * or a warning. */
    return r == LITRYN_OK && code >= 2000 && code < LITRYN_PUBLISHING_WARNING_BASE
               ? fix_name(f, (unsigned)code)
               : r;
}

litryn_result litryn_language_fixes(const litryn_language_view *asked, const litryn_json *json,
                                    size_t params, litryn_json_writer *w)
{
    litryn_language_view view;
    const size_t context = litryn_json_member(json, params, "context");
    const size_t problems = litryn_json_member(json, context, "diagnostics");
    fixes f = {
        .view = &view, .json = json, .w = w, .only = litryn_json_member(json, context, "only")};
    if (litryn_json_kind_of(json, problems) != LITRYN_JSON_ARRAY)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result r = litryn_language_with_names(asked, &view);
    (void)litryn_json_put(w, "[");
    for (f.problem = litryn_json_first(json, problems);
         r == LITRYN_OK && f.problem != LITRYN_JSON_NONE;
         f.problem = litryn_json_next(json, problems, f.problem))
    {
        r = mend(&f);
    }
    (void)litryn_json_put(w, "]");
    return r == LITRYN_OK ? w->status : r;
}
